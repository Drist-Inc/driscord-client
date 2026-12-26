#include "call/controller.hpp"
#include "call/policy/focus.hpp"
#include "call/policy/reconnect.hpp"
#include "call/pulse.hpp"
#include "call/session/session.hpp"
#include "utils/delayed_worker.hpp"
#include <atomic>

#include "media/context.hpp"
#include "media/media_config.hpp"
#include "utils/log.hpp"
#include "utils/match.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <utility>
#if defined(__linux__) && defined(__GLIBC__)
#include <malloc.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace {
    using namespace driscord;
    using namespace driscord::call;

    int64_t system_now_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    }

    CallJitter uniform_jitter() {
        auto engine = std::make_shared<std::minstd_rand>(std::random_device{}());
        return [engine](Reconnect::ms bound) {
            if (bound <= Reconnect::ms{0}) {
                return Reconnect::ms{0};
            }
            std::uniform_int_distribution<int64_t> spread(0, bound.count() - 1);
            return Reconnect::ms{spread(*engine)};
        };
    }

    bool is_connected(const Phase& phase) { return std::holds_alternative<Connected>(phase); }

    struct Place {
        handlers::ServerId server_id;
        handlers::ChannelId channel_id;
        handlers::User self;
    };

} // namespace

namespace driscord::call {

    struct CallController::Impl {
        using Callbacks = CallController::Callbacks;
        Impl(media::LiveKitPort::Factory factory,
             Callbacks callbacks,
             CallDelays delays,
             CallJitter jitter,
             RenderTap voice_audio_tap);
        ~Impl();

        void shutdown();

        using Clock = Reconnect::Clock;

        struct Call {
            Call(CallId id,
                 handlers::ServerId server,
                 handlers::ChannelId channel,
                 handlers::User self,
                 Reconnect policy,
                 FocusPolicy::Ports focus_ports,
                 CallPulse::Callbacks pulse_callbacks);

            const CallId id;
            const Place place;
            uint64_t attempt = 0;
            uint64_t migration_attempt = 0;
            std::optional<int64_t> room_started_at_ms;
            Reconnect policy;
            FocusPolicy focus;
            CallPulse pulse;
        };

        template<typename Fn>
        void post(CallId call, Fn&& fn);

        void start(CallId id, handlers::ServerId server, handlers::ChannelId channel, handlers::User self);
        void dial(const handlers::LiveKitToken& token);
        void dial_migrate(const handlers::LiveKitToken& token);
        void wake(Reconnect::Timer timer, uint64_t serial, Clock::time_point at);
        void tear_down();
        void stop_media();
        void publish(const Phase& phase);
        void finish();

        template<typename Fn>
        void post_attempt(uint64_t attempt, Fn&& fn);
        template<typename Fn>
        void post_call(Fn&& fn);
        void on_connected(std::optional<int64_t> room_elapsed_ms);

        void schedule_pulse(CallId call, uint64_t serial);
        template<typename Callback, typename... Args>
        void tell(const Callback& callback, const Args&... args) const {
            if (callback) {
                callback(call_->id, args...);
            }
        }
        [[nodiscard]] bool current(CallId call) const noexcept;

        const CallDelays delays_;
        const Callbacks callbacks_;
        CallJitter jitter_;
        utils::DelayedWorker worker_;
        std::unique_ptr<Session> core_;
        enum class Lifecycle
        {
            Running,
            ShutDown
        };
        Lifecycle lifecycle_ = Lifecycle::Running;

        std::optional<Call> call_;
        std::atomic<CallId> last_call_{0};
        std::mutex video_mutex_;
        std::map<std::pair<CallId, std::string>, media::BgraVideoFrameView> video_frames_;
        std::mutex viewport_mutex_;
        std::map<std::pair<CallId, uint64_t>, TileViewport> pending_viewports_;
        bool viewport_flush_scheduled_ = false;
    };

    CallController::Impl::Call::Call(CallId call,
                                     handlers::ServerId server,
                                     handlers::ChannelId channel,
                                     handlers::User self,
                                     Reconnect policy,
                                     FocusPolicy::Ports focus_ports,
                                     CallPulse::Callbacks pulse_callbacks)
        : id(call)
        , place{server, channel, std::move(self)}
        , policy(std::move(policy))
        , focus(std::move(focus_ports))
        , pulse(std::move(pulse_callbacks)) {}

    CallController::Impl::Impl(media::LiveKitPort::Factory factory,
                               Callbacks callbacks,
                               CallDelays delays,
                               CallJitter jitter,
                               RenderTap voice_audio_tap)
        : delays_(std::move(delays))
        , callbacks_(std::move(callbacks))
        , jitter_(jitter ? std::move(jitter) : uniform_jitter()) {
        auto media_callbacks = callbacks_.media;
        media_callbacks.on_activity_preview_demand = [this](const std::string& activity, bool enabled) {
            post_call([this, activity, enabled] {
                tell(callbacks_.on_activity_preview_demand, activity, enabled);
                if (callbacks_.media.on_activity_preview_demand)
                    callbacks_.media.on_activity_preview_demand(activity, enabled);
            });
        };
        core_ = std::make_unique<Session>(
            worker_,
            Session::Callbacks{
                .on_connected =
                    [this](uint64_t attempt, std::optional<int64_t> room_elapsed_ms) {
                        post_attempt(attempt, [this, attempt, room_elapsed_ms] {
                            if (call_->migration_attempt == attempt) {
                                const auto now = system_now_ms();
                                const auto old_age = call_->room_started_at_ms ? now - *call_->room_started_at_ms : -1;
                                LOG_INFO() << "Call event=handoff attempt=" << attempt << " old_room_age_ms=" << old_age
                                           << " room_age_ms=" << room_elapsed_ms.value_or(old_age);
                                call_->attempt = attempt;
                                call_->migration_attempt = 0;
                            }
                            on_connected(room_elapsed_ms);
                        });
                    },
                .on_disconnected =
                    [this](uint64_t attempt, std::optional<int> http_status) {
                        post_attempt(attempt,
                                     [this, http_status] { call_->policy.disconnected(http_status, Clock::now()); });
                    },
                .on_leave =
                    [this](uint64_t attempt, livekit::LeaveRequest leave) {
                        post_attempt(attempt, [this, leave] {
                            if (leave.reason() == livekit::DUPLICATE_IDENTITY) {
                                call_->policy.session_replaced();
                                return;
                            }
                            if (leave.reason() == livekit::MIGRATION &&
                                leave.action() == livekit::LeaveRequest::RECONNECT)
                                return call_->policy.rejoin_requested(Clock::now(), Reconnect::RejoinReason::Migration);
                            if (leave.action() == livekit::LeaveRequest::RECONNECT ||
                                leave.reason() == livekit::SERVER_SHUTDOWN)
                                return call_->policy.rejoin_requested(Clock::now());
                            if (leave.action() == livekit::LeaveRequest::RESUME)
                                return call_->policy.resume_requested(Clock::now());
                            if (leave.reason() == livekit::USER_UNAVAILABLE && call_->place.server_id.value > 0)
                                return call_->policy.afk();
                            call_->policy.server_disconnect(leave.reason());
                        });
                    },
                .on_participant_updated =
                    [this](ParticipantView row) {
                        post_call([this, row = std::move(row)] {
                            tell(callbacks_.on_participant_updated, row);
                            call_->focus.row_updated(row);
                        });
                    },
                .on_participant_left =
                    [this](std::string key) {
                        post_call([this, key = std::move(key)] {
                            tell(callbacks_.on_participant_left, key);
                            call_->focus.row_left(key);
                        });
                    },
                .on_watch_rejected =
                    [this](std::string key, driscord::call::WatchRejectReason reason) {
                        post_call([this, key = std::move(key), reason] {
                            tell(callbacks_.on_watch_rejected, key, reason);
                            call_->focus.watch_rejected(key);
                        });
                    },
                .on_peer_video_changed =
                    [this](std::string key, bool disabled) {
                        post_call([this, key = std::move(key), disabled] {
                            tell(callbacks_.on_peer_video_changed, key, disabled);
                        });
                    },
                .on_speaking_changed =
                    [this](std::vector<std::string> keys) {
                        post_call([this, keys = std::move(keys)] { tell(callbacks_.on_speaking_changed, keys); });
                    },
                .media = std::move(media_callbacks),
            },
            std::move(voice_audio_tap),
            std::move(factory));
    }

    CallController::Impl::~Impl() {
        shutdown();
        core_.reset();
    }

    void CallController::Impl::shutdown() {
        worker_.stop();
        decltype(video_frames_) dropped;
        {
            std::scoped_lock lock(video_mutex_);
            dropped.swap(video_frames_);
        }
        {
            std::scoped_lock lock(viewport_mutex_);
            pending_viewports_.clear();
            viewport_flush_scheduled_ = false;
        }
        if (lifecycle_ == Lifecycle::ShutDown || !core_) {
            return;
        }
        lifecycle_ = Lifecycle::ShutDown;
        stop_media();
        core_->disconnect();
    }

    template<typename Fn>
    void CallController::Impl::post(CallId call, Fn&& fn) {
        worker_.schedule([this, call, fn = std::forward<Fn>(fn)]() mutable {
            if (current(call)) {
                fn();
            }
        });
    }

    void CallController::Impl::start(CallId id,
                                     handlers::ServerId server,
                                     handlers::ChannelId channel,
                                     handlers::User self) {
        if (call_) {
            call_->policy.leave();
        }
        core_->media().set_publishing_permissions(true, true, true);
        core_->set_channel_media({});
        Reconnect::Ports ports{
            .token = [this](uint64_t request,
                            api::Freshness freshness) { tell(callbacks_.on_token_needed, request, freshness); },
            .connect = [this](const handlers::LiveKitToken& token) { dial(token); },
            .migrate = [this](const handlers::LiveKitToken& token) { dial_migrate(token); },
            .primary_connected = [this] { return core_->connected(); },
            .resume = [this] { core_->resume(); },
            .disconnect = [this] { core_->disconnect(); },
            .drop_transport =
                [this] {
                    call_->attempt = 0;
                    call_->migration_attempt = 0;
                    core_->drop_transport();
                },
            .wake = [this](Reconnect::Timer timer, uint64_t serial, Clock::time_point at) { wake(timer, serial, at); },
            .end = [this](EndReason) { tear_down(); },
            .changed = [this](const Phase& phase) { publish(phase); },
        };
        call_.emplace(
            id,
            server,
            channel,
            std::move(self),
            Reconnect(delays_, jitter_, std::move(ports)),
            FocusPolicy::Ports{
                .watch = [this](const std::string& key, WatchChange change) { core_->watch(key, change); },
                .changed =
                    [this](const Focus& focus) {
                        core_->set_focus(focus);
                        tell(callbacks_.on_focus_changed, focus);
                    },
            },
            CallPulse::Callbacks{
                .on_stats_changed = [this](CallStatsSnapshot stats) { tell(callbacks_.on_stats_changed, stats); },
            });
        call_->policy.join(Clock::now());
    }

    void CallController::Impl::dial(const handlers::LiveKitToken& token) {
        call_->migration_attempt = 0;
        call_->room_started_at_ms.reset();
        call_->attempt = core_->connect(token, call_->place.self);
    }

    void CallController::Impl::dial_migrate(const handlers::LiveKitToken& token) {
        call_->migration_attempt = core_->migrate(token, call_->place.self);
    }

    void CallController::Impl::wake(Reconnect::Timer timer, uint64_t serial, Clock::time_point at) {
        const auto delay = std::max(Clock::duration::zero(), at - Clock::now());
        worker_.schedule_after(delay, [this, call = call_->id, timer, serial] {
            if (current(call)) {
                call_->policy.timer(timer, serial, Clock::now());
            }
        });
    }

    void CallController::Impl::tear_down() {
        call_->pulse.stop();
        stop_media();
    }

    void CallController::Impl::stop_media() {
        core_->set_activity_preview_sources({});
        auto& media = core_->media();
        media.sharing().request_stop();
        media.camera().request_stop();
    }

    void CallController::Impl::publish(const Phase& phase) {
        if (!is_connected(phase)) {
            call_->pulse.stop();
        }
        tell(callbacks_.on_state_changed,
             phase,
             call_->place.server_id,
             call_->place.channel_id,
             call_->room_started_at_ms);
        utils::Match(
            phase,
            [this](const Connected&) {
                if (const auto serial = call_->pulse.start()) {
                    schedule_pulse(call_->id, *serial);
                }
            },
            [this](const Ended&) { finish(); },
            [](const auto&) {});
    }

    void CallController::Impl::finish() {
        worker_.schedule([this, id = call_->id] {
            if (call_ && call_->id == id) {
                call_.reset();
                core_->media().runtime().release_idle_hardware();
#if defined(__linux__) && defined(__GLIBC__)
                // Return free media pages only after teardown on the controller worker.
                malloc_trim(0);
#elif defined(_WIN32)
                HeapCompact(GetProcessHeap(), 0);
#endif
            }
        });
    }

    template<typename Fn>
    void CallController::Impl::post_attempt(uint64_t attempt, Fn&& fn) {
        worker_.schedule([this, attempt, fn = std::forward<Fn>(fn)] {
            if (!call_ || !current(call_->id))
                return;
            if (call_->attempt == attempt || (call_->migration_attempt != 0 && call_->migration_attempt == attempt))
                fn();
        });
    }

    template<typename Fn>
    void CallController::Impl::post_call(Fn&& fn) {
        worker_.schedule([this, call = call_ ? call_->id : CallId{}, fn = std::forward<Fn>(fn)] {
            if (current(call))
                fn();
        });
    }

    void CallController::Impl::on_connected(std::optional<int64_t> room_elapsed_ms) {
        if (room_elapsed_ms) {
            const auto candidate = system_now_ms() - *room_elapsed_ms;
            if (!call_->room_started_at_ms || candidate < *call_->room_started_at_ms)
                call_->room_started_at_ms = candidate;
        }
        call_->policy.connected();
    }

    void CallController::Impl::schedule_pulse(CallId call, uint64_t serial) {
        worker_.schedule_after(CallPulse::kTick, [this, call, serial] {
            if (!current(call) || !call_->pulse.current(serial)) {
                return;
            }
            core_->get_stats([this, call, serial](media::VoiceCallStats stats) {
                if (current(call) && call_->pulse.current(serial))
                    call_->pulse.tick(system_now_ms(), stats);
            });
            schedule_pulse(call, serial);
        });
    }

    bool CallController::Impl::current(CallId call) const noexcept {
        return call_ && call_->id == call && !std::holds_alternative<Ended>(call_->policy.phase());
    }

    CallController::CallController(media::LiveKitPort::Factory factory,
                                   Callbacks callbacks,
                                   CallDelays delays,
                                   CallJitter jitter,
                                   RenderTap voice_audio_tap)
        : impl_(std::make_unique<Impl>(std::move(factory),
                                       std::move(callbacks),
                                       std::move(delays),
                                       std::move(jitter),
                                       std::move(voice_audio_tap))) {}
    CallController::~CallController() = default;
    void CallController::shutdown() { impl_->shutdown(); }
    MediaContext& CallController::media() const { return impl_->core_->media(); }
    PeerSound& CallController::peer_sound() const { return impl_->core_->peer_sound(); }
    media::ScreenStreamStats CallController::screen_stats(const std::string& key) const {
        return impl_->core_->screen_stats(key);
    }
    CallId CallController::join(handlers::ServerId server, handlers::ChannelId channel, handlers::User self) {
        auto* p = impl_.get();
        const auto id = ++p->last_call_;
        p->worker_.schedule([p, id, server, channel, self = std::move(self)]() mutable {
            p->start(id, server, channel, std::move(self));
        });
        return id;
    }
    void CallController::leave(CallId call) {
        impl_->post(call, [p = impl_.get()] { p->call_->policy.leave(); });
    }
    void CallController::retry_now(CallId call) {
        impl_->post(call, [p = impl_.get()] { p->call_->policy.retry_now(Impl::Clock::now()); });
    }
    void CallController::network_changed(CallId call) {
        impl_->post(call, [p = impl_.get()] { p->call_->policy.network_changed(Impl::Clock::now()); });
    }
    void CallController::route_changed(CallId call, bool replace_transports) {
        impl_->post(call, [p = impl_.get(), replace_transports] {
            p->call_->policy.rejoin_requested(Impl::Clock::now(),
                                              replace_transports ? Reconnect::RejoinReason::ProxyChanged
                                                                 : Reconnect::RejoinReason::RouteChanged);
        });
    }
    void CallController::set_publishing_permissions(CallId call, bool speak, bool video, bool stream, bool reconnect) {
        impl_->post(call, [p = impl_.get(), speak, video, stream, reconnect] {
            p->core_->media().set_publishing_permissions(speak, video, stream);
            if (reconnect) {
                p->call_->policy.rejoin_requested(Impl::Clock::now());
            }
        });
    }
    void CallController::provide_token(CallId call, uint64_t request, std::optional<handlers::LiveKitToken> token) {
        impl_->post(call, [p = impl_.get(), request, token = std::move(token)] {
            p->call_->policy.token(request, token, Impl::Clock::now());
        });
    }
    void CallController::watch(CallId call, std::string key, WatchChange change) {
        impl_->post(call, [p = impl_.get(), key = std::move(key), change] {
            p->call_->focus.watch_changed(key, change);
            p->core_->watch(key, change);
        });
    }
    void CallController::set_channel_media(CallId call, handlers::ChannelMedia media) {
        impl_->post(call, [p = impl_.get(), media = std::move(media)]() mutable {
            p->core_->set_channel_media(std::move(media));
        });
    }
    void CallController::set_stream_preview(CallId call, uint64_t owner, std::string key) {
        impl_->post(call, [p = impl_.get(), owner, key = std::move(key)] { p->core_->set_stream_preview(owner, key); });
    }
    void CallController::set_video_surface(CallId call, uint64_t owner, std::string key) {
        impl_->post(call, [p = impl_.get(), owner, key = std::move(key)] { p->core_->set_video_surface(owner, key); });
    }
    void CallController::set_peer_video_disabled(CallId call, std::string key, bool disabled) {
        impl_->post(call, [p = impl_.get(), key = std::move(key), disabled] {
            p->core_->set_peer_video_disabled(key, disabled);
        });
    }
    void CallController::set_activity_preview_sources(CallId call, std::set<std::string> activities) {
        impl_->post(call, [p = impl_.get(), activities = std::move(activities)]() mutable {
            p->core_->set_activity_preview_sources(std::move(activities));
        });
    }
    void CallController::submit_activity_preview(CallId call, std::string activity, std::string jpeg) {
        if (jpeg.empty() || jpeg.size() > media::kRemotePreviewJpegMaxBytes)
            return;
        impl_->post(call, [p = impl_.get(), activity = std::move(activity), jpeg = std::move(jpeg)]() mutable {
            p->core_->submit_activity_preview(std::move(activity), std::move(jpeg));
        });
    }
    void CallController::submit_activity_video(CallId call, std::string activity, media::BgraVideoFrameView frame) {
        if (activity.empty() || activity.size() > media::kRemotePreviewActivityMaxIdBytes || !frame.data ||
            !frame.keep_alive || frame.width <= 0 || frame.height <= 0 || frame.width > media::kActivityVideoMaxSide ||
            frame.height > media::kActivityVideoMaxSide ||
            int64_t(frame.width) * frame.height > media::kActivityVideoMaxPixels || frame.stride != frame.width * 4)
            return;

        auto* p = impl_.get();
        const auto key = std::pair{call, std::move(activity)};
        {
            std::scoped_lock lock(p->video_mutex_);
            const auto [slot, inserted] = p->video_frames_.try_emplace(key);
            std::swap(slot->second, frame);
            if (!inserted)
                return;
        }
        p->worker_.schedule([p, key] {
            media::BgraVideoFrameView latest;
            {
                std::scoped_lock lock(p->video_mutex_);
                auto found = p->video_frames_.find(key);
                if (found == p->video_frames_.end())
                    return;
                latest = std::move(found->second);
                p->video_frames_.erase(found);
            }
            if (p->current(key.first))
                p->core_->submit_activity_video(key.second, latest);
        });
    }
    void CallController::open_stream(CallId call, std::string key) {
        impl_->post(call, [p = impl_.get(), key = std::move(key)] { p->call_->focus.open_stream(key); });
    }
    void CallController::toggle_focus(CallId call, TileKind kind, std::string key) {
        impl_->post(call, [p = impl_.get(), kind, key = std::move(key)] { p->call_->focus.toggle(kind, key); });
    }
    void CallController::clear_focus(CallId call) {
        impl_->post(call, [p = impl_.get()] { p->call_->focus.clear(); });
    }
    void CallController::set_restore_stream_focus(CallId call, bool enabled) {
        impl_->post(call, [p = impl_.get(), enabled] { p->call_->focus.set_restore_stream_focus(enabled); });
    }
    void CallController::set_viewport(CallId call, TileViewport viewport) {
        auto* p = impl_.get();
        bool schedule = false;
        {
            std::scoped_lock lock(p->viewport_mutex_);
            p->pending_viewports_.insert_or_assign(std::pair{call, viewport.id}, std::move(viewport));
            if (!p->viewport_flush_scheduled_) {
                p->viewport_flush_scheduled_ = true;
                schedule = true;
            }
        }
        if (schedule) {
            p->worker_.schedule([p] {
                std::map<std::pair<CallId, uint64_t>, TileViewport> batch;
                {
                    std::scoped_lock lock(p->viewport_mutex_);
                    batch.swap(p->pending_viewports_);
                    p->viewport_flush_scheduled_ = false;
                }
                for (auto& [key, vp] : batch) {
                    if (p->current(key.first))
                        p->core_->set_viewport(std::move(vp));
                }
            });
        }
    }

} // namespace driscord::call
