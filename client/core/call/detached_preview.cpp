#include "call/detached_preview.hpp"

#include "config.hpp"
#include "media/livekit_tracks.hpp"
#include "media/media_config.hpp"
#include "media/video/screen/capture_preview.hpp"
#include "utils/delayed_worker.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <map>
#include <tuple>
#include <utility>

namespace driscord::call {
    struct PreviewVideo::Impl {
        Impl(media::WebRtcRuntime& runtime, media::LiveKitPort::Factory factory, utils::DelayedWorker& worker);
        ~Impl();
        void stop();

        media::WebRtcRuntime& runtime;
        const media::LiveKitPort::Factory factory;
        const std::shared_ptr<utils::WorkerInbox> inbox;
        std::shared_ptr<std::atomic<bool>> alive;
        std::unique_ptr<media::LiveKitPort> client;
    };

    PreviewVideo::Impl::Impl(media::WebRtcRuntime& runtime,
                             media::LiveKitPort::Factory factory,
                             utils::DelayedWorker& worker)
        : runtime(runtime)
        , factory(std::move(factory))
        , inbox(std::make_shared<utils::WorkerInbox>(worker)) {}

    PreviewVideo::Impl::~Impl() {
        inbox->close();
        stop();
    }

    void PreviewVideo::Impl::stop() {
        if (alive)
            *alive = false;
        if (client)
            client->disconnect();
        client.reset();
    }

    PreviewVideo::PreviewVideo(media::WebRtcRuntime& runtime,
                               media::LiveKitPort::Factory factory,
                               utils::DelayedWorker& worker)
        : impl_(std::make_unique<Impl>(runtime, std::move(factory), worker)) {}
    PreviewVideo::~PreviewVideo() = default;

    bool PreviewVideo::connect(handlers::LiveKitToken access, std::string identity, Callbacks callbacks) {
        impl_->stop();
        impl_->alive = std::make_shared<std::atomic<bool>>(true);
        const auto alive = impl_->alive;
        const auto inbox = impl_->inbox;
        media::LiveKitPort::Callbacks media_callbacks;
        media_callbacks.on_video = [alive,
                                    inbox,
                                    identity = std::move(identity),
                                    receive = std::move(callbacks.on_frame)](const media::LiveKitTrack& track,
                                                                             media::VideoFrameView frame) {
            if (!*alive || track.identity != identity || track.info.source() != livekit::CAMERA)
                return;
            inbox->post([alive, receive, frame = std::move(frame)] {
                if (*alive)
                    utils::notify(receive, frame);
            });
        };
        media_callbacks.on_closed = [alive, inbox, closed = std::move(callbacks.on_closed)](std::optional<int>) {
            inbox->post([alive, closed] {
                if (*alive)
                    utils::notify(closed);
            });
        };
        impl_->client = impl_->factory(impl_->runtime, std::move(media_callbacks));
        if (!impl_->client)
            return false;
        impl_->client->set_auxiliary_mode();
        impl_->client->connect(std::move(access.url), std::move(access.token));
        return true;
    }

    struct DetachedPreview::Impl {
        enum class State
        {
            Idle,
            Token,
            Joining,
            Live,
            Parked,
            Ended
        };

        media::WebRtcRuntime& runtime;
        const Callbacks callbacks;
        const MediaFactory factory;
        const std::chrono::milliseconds idle_timeout;
        utils::DelayedWorker worker;
        utils::DelayedWorker codec_worker;
        const std::shared_ptr<utils::WorkerInbox> inbox;
        std::unique_ptr<media::LiveKitPort> client;
        std::unique_ptr<PreviewVideo> video;
        handlers::LiveKitToken access;
        std::optional<DetachedPreviewTarget> target;
        State state = State::Idle;
        uint64_t generation = 0;
        uint64_t request = 0;
        uint64_t idle_serial = 0;
        uint64_t decode_attempts = 0;
        uint64_t decode_rejections = 0;
        std::atomic<bool> codec_busy{false};
        std::shared_ptr<std::atomic<bool>> lifetime;
        std::optional<media::VideoFrameView> last_frame;
        bool video_started = false;
        utils::DelayedWorker::Clock::time_point started_at{};
        utils::DelayedWorker::Clock::time_point first_video_at{};
        uint64_t video_frames = 0;

        Impl(media::WebRtcRuntime& runtime,
             Callbacks callbacks,
             MediaFactory factory,
             std::chrono::milliseconds idle_timeout);
        ~Impl();
        std::string identity() const;
        std::string sink_key() const;
        void preview(bool enabled);
        void stop(bool remove_frame);
        void park();
        void resume();
        void fail();
        void set_target(std::optional<DetachedPreviewTarget> next);
        void provide_token(uint64_t expected, std::optional<handlers::LiveKitToken> token);
        void joined(const livekit::JoinResponse& joined);
        void participants(const livekit::ParticipantUpdate& update);
        void closed(std::optional<int> http_status);
        void left(const livekit::LeaveRequest& leave);
        bool source_live(const livekit::ParticipantInfo& participant);
        void decode(const std::string& identity, const std::string& participant_sid, const std::string& jpeg);
        void decode_activity(const std::string& identity,
                             const std::string& participant_sid,
                             const std::string& activity,
                             const std::string& jpeg);
        void video_frame(media::VideoFrameView frame);
        void finish_video_sample();
        void present(media::VideoFrameView frame);
        void video_closed(std::optional<int>);
    };

    DetachedPreview::Impl::Impl(media::WebRtcRuntime& runtime_value,
                                Callbacks callbacks_value,
                                MediaFactory factory_value,
                                std::chrono::milliseconds idle_timeout_value)
        : runtime(runtime_value)
        , callbacks(std::move(callbacks_value))
        , factory(std::move(factory_value))
        , idle_timeout(idle_timeout_value)
        , inbox(std::make_shared<utils::WorkerInbox>(worker)) {}

    DetachedPreview::Impl::~Impl() {
        assert(!worker.on_worker_thread());
        inbox->close();
        worker.run_and_wait([this] { stop(false); });
        codec_worker.stop();
        worker.stop();
    }

    std::string DetachedPreview::Impl::identity() const { return std::to_string(target->user.value); }
    std::string DetachedPreview::Impl::sink_key() const {
        return target->activity.empty() ? "preview:" + target->peer.value : "preview:activity:" + target->activity;
    }

    void DetachedPreview::Impl::preview(bool enabled) {
        if (target->activity.empty())
            client->preview(identity(), enabled);
        else
            client->activity_preview(identity(), target->activity, enabled);
    }

    void DetachedPreview::Impl::stop(bool remove_frame) {
        finish_video_sample();
        ++generation;
        ++idle_serial;
        if (lifetime)
            lifetime->store(false);
        lifetime.reset();
        if (video) {
            video.reset();
        }
        if (client) {
            if (target)
                preview(false);
            client->disconnect();
            client.reset();
        }
        last_frame.reset();
        video_started = false;
        if (remove_frame && target && state != State::Ended && callbacks.on_frame_removed)
            callbacks.on_frame_removed(media::Kind::Screen, sink_key());
    }

    void DetachedPreview::Impl::park() {
        finish_video_sample();
        state = State::Parked;
        preview(false);
        const auto serial = ++idle_serial;
        worker.schedule_after(idle_timeout, [this, serial] {
            if (idle_serial != serial || state != State::Parked)
                return;
            stop(true);
            target.reset();
            state = State::Idle;
        });
    }

    void DetachedPreview::Impl::resume() {
        ++idle_serial;
        started_at = utils::DelayedWorker::Clock::now();
        state = State::Live;
        if (last_frame && callbacks.on_frame)
            callbacks.on_frame(media::Kind::Screen, sink_key(), *last_frame);
        preview(true);
    }

    void DetachedPreview::Impl::fail() {
        stop(true);
        state = State::Ended;
    }

    void DetachedPreview::Impl::set_target(std::optional<DetachedPreviewTarget> next) {
        if (!next && (state == State::Live || state == State::Parked)) {
            if (state == State::Live)
                park();
            return;
        }
        if (next == target && state != State::Ended) {
            if (state == State::Parked)
                resume();
            return;
        }
        stop(next.has_value());
        target = std::move(next);
        state = State::Idle;
        if (!target)
            return;
        if (target->server.value <= 0 || target->channel.value <= 0 || target->user.value <= 0 ||
            target->peer.value.empty() || media::detail::is_preview_identity(target->peer.value) ||
            (!target->activity.empty() && !media::detail::valid_preview_activity(target->activity))) {
            fail();
            return;
        }
        lifetime = std::make_shared<std::atomic<bool>>(true);
        decode_attempts = 0;
        decode_rejections = 0;
        started_at = utils::DelayedWorker::Clock::now();
        state = State::Token;
        const auto expected = ++request;
        LOG_INFO() << "[preview] event=request request=" << expected << " channel=" << target->channel.value;
        const auto attempt = generation;
        worker.schedule_after(client_config::kRequestTimeout, [this, attempt] {
            if (generation == attempt && (state == State::Token || state == State::Joining))
                fail();
        });
        if (callbacks.on_token_needed)
            callbacks.on_token_needed(expected, *target);
        else
            fail();
    }

    void DetachedPreview::Impl::provide_token(uint64_t expected, std::optional<handlers::LiveKitToken> token) {
        if (state != State::Token || request != expected || !target)
            return;
        if (!token) {
            fail();
            return;
        }
        access = *token;
        LOG_INFO() << "[preview] event=token_ready request=" << request << " elapsed_ms="
                   << std::chrono::duration_cast<std::chrono::milliseconds>(utils::DelayedWorker::Clock::now() -
                                                                            started_at)
                          .count();
        const auto attempt = generation;
        const auto post = [this, inbox = inbox, attempt](auto method) {
            return [this, inbox, attempt, method](const auto&... args) {
                inbox->post([this, attempt, method, ... args = args] {
                    if (generation == attempt)
                        (this->*method)(args...);
                });
            };
        };
        media::LiveKitPort::Callbacks media_callbacks;
        media_callbacks.on_joined = post(&Impl::joined);
        media_callbacks.on_participants = post(&Impl::participants);
        media_callbacks.on_closed = post(&Impl::closed);
        media_callbacks.on_leave = post(&Impl::left);
        if (target->activity.empty())
            media_callbacks.on_preview_frame = post(&Impl::decode);
        else
            media_callbacks.on_activity_preview_frame = post(&Impl::decode_activity);
        client = factory(runtime, std::move(media_callbacks));
        if (!client) {
            fail();
            return;
        }
        state = State::Joining;
        client->connect(token->url, token->token);
    }

    bool DetachedPreview::Impl::source_live(const livekit::ParticipantInfo& participant) {
        if (!target || participant.identity() != identity() || participant.sid() != target->peer.value)
            return false;
        return participant.state() != livekit::ParticipantInfo::DISCONNECTED &&
               (!target->activity.empty() || std::ranges::any_of(participant.tracks(), [](const auto& track) {
                   return track.source() == livekit::SCREEN_SHARE;
               }));
    }

    void DetachedPreview::Impl::joined(const livekit::JoinResponse& joined) {
        if (state != State::Joining || !target)
            return;
        if (!media::detail::preview_identity_targets(joined.participant().identity(),
                                                     target->peer.value,
                                                     target->activity)) {
            fail();
            return;
        }
        const bool found =
            std::ranges::any_of(joined.other_participants(), [this](const auto& peer) { return source_live(peer); });
        if (!found) {
            fail();
            return;
        }
        state = State::Live;
        LOG_INFO() << "[preview] event=joined request=" << request << " elapsed_ms="
                   << std::chrono::duration_cast<std::chrono::milliseconds>(utils::DelayedWorker::Clock::now() -
                                                                            started_at)
                          .count();
        preview(true);
        video = std::make_unique<PreviewVideo>(runtime, factory, worker);
        auto video_access = access;
        video_access.url += "/preview-video";
        if (!video->connect(std::move(video_access),
                            identity(),
                            {.on_frame = [this](media::VideoFrameView frame) { video_frame(std::move(frame)); },
                             .on_closed = [this] { video_closed(std::nullopt); }})) {
            fail();
            return;
        }
    }

    void DetachedPreview::Impl::video_frame(media::VideoFrameView frame) {
        if ((state != State::Live && state != State::Parked) || !target)
            return;
        if (state == State::Live) {
            if (video_frames == 0)
                first_video_at = utils::DelayedWorker::Clock::now();
            ++video_frames;
        }
        video_started = true;
        present(std::move(frame));
    }

    void DetachedPreview::Impl::finish_video_sample() {
        if (state != State::Live)
            return;
        using namespace std::chrono;
        const auto frames = std::exchange(video_frames, 0);
        const auto first_ms = frames ? duration_cast<milliseconds>(first_video_at - started_at).count() : -1;
        const auto play_ms =
            frames ? duration_cast<milliseconds>(utils::DelayedWorker::Clock::now() - first_video_at).count() : 0;
        const auto fps = play_ms > 0 ? static_cast<double>(frames - 1) * 1000 / static_cast<double>(play_ms) : 0.0;
        LOG_INFO() << "[preview] event=video_summary request=" << request << " first_video_ms=" << first_ms
                   << " frames=" << frames << " play_ms=" << play_ms << " decoded_fps=" << fps;
    }

    void DetachedPreview::Impl::present(media::VideoFrameView frame) {
        if (!last_frame) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(utils::DelayedWorker::Clock::now() - started_at);
            LOG_INFO() << "[preview] event=first_frame request=" << request
                       << " source=" << (video_started ? "video" : "jpeg") << " elapsed_ms=" << elapsed.count();
        }
        last_frame = std::move(frame);
        if (state == State::Live && callbacks.on_frame)
            callbacks.on_frame(media::Kind::Screen, sink_key(), *last_frame);
    }

    void DetachedPreview::Impl::video_closed(std::optional<int>) { fail(); }

    void DetachedPreview::Impl::participants(const livekit::ParticipantUpdate& update) {
        if ((state != State::Live && state != State::Parked) || !target)
            return;
        for (const auto& peer : update.participants())
            if (peer.identity() == identity() && !source_live(peer)) {
                fail();
                return;
            }
    }

    void DetachedPreview::Impl::closed(std::optional<int>) {
        if (state == State::Joining || state == State::Live || state == State::Parked)
            fail();
    }

    void DetachedPreview::Impl::left(const livekit::LeaveRequest&) { fail(); }

    void DetachedPreview::Impl::decode_activity(const std::string& source_identity,
                                                const std::string& participant_sid,
                                                const std::string& activity,
                                                const std::string& jpeg) {
        if (target && !activity.empty() && activity == target->activity)
            decode(source_identity, participant_sid, jpeg);
    }

    void DetachedPreview::Impl::decode(const std::string& source_identity,
                                       const std::string& participant_sid,
                                       const std::string& jpeg) {
        if (video_started)
            return;
        if (state != State::Live || !target || !callbacks.decode_preview || source_identity != identity() ||
            participant_sid != target->peer.value) {
            if (++decode_rejections == 1)
                LOG_INFO() << "[preview] event=frame_rejected request=" << request
                           << " state=" << static_cast<int>(state) << " decoder=" << bool(callbacks.decode_preview);
            return;
        }
        if (codec_busy.exchange(true))
            return;
        const auto attempt = generation;
        const auto decode_attempt = ++decode_attempts;
        const auto jpeg_bytes = jpeg.size();
        const bool jpeg_header = jpeg.size() >= 2 && static_cast<unsigned char>(jpeg[0]) == 0xff &&
                                 static_cast<unsigned char>(jpeg[1]) == 0xd8;
        codec_worker.schedule([this,
                               inbox = inbox,
                               attempt,
                               alive = lifetime,
                               decoder = callbacks.decode_preview,
                               jpeg,
                               decode_attempt,
                               jpeg_bytes,
                               jpeg_header] {
            std::optional<media::BgraVideoFrameView> decoded;
            if (alive->load())
                decoded = decoder(jpeg);
            codec_busy.store(false);
            inbox->post([this, attempt, alive, decoded = std::move(decoded), decode_attempt, jpeg_bytes, jpeg_header] {
                if (generation != attempt)
                    return;
                if (decode_attempt <= 3)
                    LOG_INFO() << "[preview] event=decode_result request=" << request << " attempt=" << decode_attempt
                               << " bytes=" << jpeg_bytes << " jpeg_header=" << jpeg_header
                               << " decoded=" << decoded.has_value()
                               << " valid=" << (decoded && media::detail::preview_frame_valid(*decoded));
                if (video_started || !alive->load() || (state != State::Live && state != State::Parked) || !decoded ||
                    !media::detail::preview_frame_valid(*decoded))
                    return;
                present(std::move(*decoded));
            });
        });
    }

    DetachedPreview::DetachedPreview(media::WebRtcRuntime& runtime,
                                     Callbacks callbacks,
                                     MediaFactory factory,
                                     std::chrono::milliseconds idle_timeout)
        : impl_(std::make_unique<Impl>(runtime, std::move(callbacks), std::move(factory), idle_timeout)) {}
    DetachedPreview::~DetachedPreview() = default;

    void DetachedPreview::set_target(std::optional<DetachedPreviewTarget> target) {
        impl_->worker.schedule(
            [p = impl_.get(), target = std::move(target)]() mutable { p->set_target(std::move(target)); });
    }

    void DetachedPreview::stop() {
        impl_->worker.schedule([p = impl_.get()] {
            p->stop(true);
            p->target.reset();
            p->state = Impl::State::Idle;
        });
    }

    void DetachedPreview::provide_token(uint64_t request, std::optional<handlers::LiveKitToken> token) {
        impl_->worker.schedule([p = impl_.get(), request, token = std::move(token)]() mutable {
            p->provide_token(request, std::move(token));
        });
    }

    struct DetachedPreviews::Impl {
        using Key = std::tuple<int64_t, int64_t, int64_t, std::string, std::string, int64_t, int, int>;
        enum class State
        {
            Opening,
            Live,
            Unavailable
        };
        struct Entry {
            std::unique_ptr<DetachedPreview> preview;
            uint64_t id = 0;
            uint64_t idle = 0;
            State state = State::Opening;
        };
        struct Request {
            Key key;
            uint64_t entry = 0;
            uint64_t local = 0;
        };
        media::WebRtcRuntime& runtime;
        const Callbacks callbacks;
        const MediaFactory factory;
        const std::chrono::milliseconds idle_timeout;
        utils::DelayedWorker worker;
        const std::shared_ptr<utils::WorkerInbox> inbox;
        std::map<Key, Entry> entries;
        std::map<uint64_t, Key> owners;
        std::map<uint64_t, Request> requests;
        uint64_t next_entry = 0;
        uint64_t next_request = 0;

        Impl(media::WebRtcRuntime& runtime, Callbacks callbacks, MediaFactory factory, std::chrono::milliseconds idle)
            : runtime(runtime)
            , callbacks(std::move(callbacks))
            , factory(std::move(factory))
            , idle_timeout(idle)
            , inbox(std::make_shared<utils::WorkerInbox>(worker)) {}
        ~Impl() {
            inbox->close();
            worker.run_and_wait([this] { entries.clear(); });
            worker.stop();
        }
        static Key key(const DetachedPreviewTarget& target) {
            return {target.server.value,
                    target.channel.value,
                    target.user.value,
                    target.peer.value,
                    target.activity,
                    target.space_channel_id,
                    target.space_room_id,
                    target.space_floor};
        }
        bool leased(const Key& key) const {
            return std::ranges::any_of(owners, [&](const auto& entry) { return entry.second == key; });
        }
        static std::string sink_key(const Key& key) {
            return std::get<4>(key).empty() ? "preview:" + std::get<3>(key) : "preview:activity:" + std::get<4>(key);
        }
        void frame(const Key& source,
                   uint64_t id,
                   media::Kind kind,
                   const std::string& sink,
                   const media::VideoFrameView& frame) {
            const auto found = entries.find(source);
            if (found == entries.end() || found->second.id != id || !leased(source))
                return;
            found->second.state = State::Live;
            utils::notify(callbacks.on_frame, kind, sink, frame);
        }
        void frame_removed(const Key& source, uint64_t id, media::Kind kind, const std::string& sink) {
            if (const auto found = entries.find(source); found != entries.end() && found->second.id == id)
                found->second.state = State::Unavailable;
            const bool replacement = std::ranges::any_of(entries, [&](const auto& entry) {
                return entry.second.id != id && entry.second.state == State::Live && leased(entry.first) &&
                       sink_key(entry.first) == sink;
            });
            if (!replacement)
                utils::notify(callbacks.on_frame_removed, kind, sink);
        }
        void release(uint64_t owner, bool stop) {
            const auto found = owners.find(owner);
            if (found == owners.end())
                return;
            const auto key = found->second;
            owners.erase(found);
            if (leased(key))
                return;
            std::erase_if(requests, [&](const auto& entry) { return entry.second.key == key; });
            auto& entry = entries.at(key);
            if (stop) {
                entry.preview->stop();
                entries.erase(key);
                return;
            }
            entry.preview->set_target(std::nullopt);
            const auto serial = ++entry.idle;
            const auto id = entry.id;
            worker.schedule_after(idle_timeout, [this, key, serial, id] {
                const auto found = entries.find(key);
                if (found == entries.end() || found->second.id != id || found->second.idle != serial || leased(key))
                    return;
                found->second.preview->stop();
                entries.erase(found);
            });
        }
        void set_target(uint64_t owner, std::optional<DetachedPreviewTarget> target) {
            const auto old = owners.find(owner);
            if (old != owners.end() && target && old->second == key(*target)) {
                entries.at(old->second).preview->set_target(std::move(target));
                return;
            }
            release(owner, false);
            if (!target)
                return;
            const auto source = key(*target);
            owners.emplace(owner, source);
            auto [found, created] = entries.try_emplace(source);
            auto& entry = found->second;
            ++entry.idle;
            if (created) {
                const auto id = entry.id = ++next_entry;
                auto shared_callbacks = callbacks;
                shared_callbacks.on_frame = [this, inbox = inbox, source, id](media::Kind kind,
                                                                              const std::string& sink,
                                                                              const media::VideoFrameView& value) {
                    inbox->post([this, source, id, kind, sink, value] { frame(source, id, kind, sink, value); });
                };
                shared_callbacks.on_frame_removed = [this, inbox = inbox, source, id](media::Kind kind,
                                                                                      const std::string& sink) {
                    inbox->post([this, source, id, kind, sink] { frame_removed(source, id, kind, sink); });
                };
                shared_callbacks.on_token_needed = [this, inbox = inbox, source, id](uint64_t local,
                                                                                     DetachedPreviewTarget target) {
                    inbox->post([this, source, id, local, target = std::move(target)] {
                        const auto found = entries.find(source);
                        if (found == entries.end() || found->second.id != id || !leased(source))
                            return;
                        std::erase_if(requests, [&](const auto& entry) {
                            return entry.second.key == source && entry.second.entry == id;
                        });
                        const auto request = ++next_request;
                        requests.emplace(request, Request{source, id, local});
                        if (callbacks.on_token_needed)
                            callbacks.on_token_needed(request, target);
                        else
                            provide_token(request, std::nullopt);
                    });
                };
                entry.preview =
                    std::make_unique<DetachedPreview>(runtime, std::move(shared_callbacks), factory, idle_timeout);
            }
            entry.preview->set_target(std::move(target));
        }
        void stop(uint64_t owner) {
            release(owner, true);
            if (owner == 0)
                std::erase_if(entries, [this](const auto& entry) {
                    if (leased(entry.first))
                        return false;
                    entry.second.preview->stop();
                    return true;
                });
        }
        void provide_token(uint64_t request, std::optional<handlers::LiveKitToken> token) {
            const auto found = requests.find(request);
            if (found == requests.end())
                return;
            const auto pending = found->second;
            requests.erase(found);
            const auto entry = entries.find(pending.key);
            if (entry != entries.end() && entry->second.id == pending.entry && leased(pending.key))
                entry->second.preview->provide_token(pending.local, std::move(token));
        }
    };

    DetachedPreviews::DetachedPreviews(media::WebRtcRuntime& runtime,
                                       Callbacks callbacks,
                                       MediaFactory factory,
                                       std::chrono::milliseconds idle_timeout)
        : impl_(std::make_unique<Impl>(runtime, std::move(callbacks), std::move(factory), idle_timeout)) {}
    DetachedPreviews::~DetachedPreviews() = default;
    void DetachedPreviews::set_target(uint64_t owner, std::optional<DetachedPreviewTarget> target) {
        impl_->worker.schedule([p = impl_.get(), owner, target = std::move(target)]() mutable {
            p->set_target(owner, std::move(target));
        });
    }
    void DetachedPreviews::stop(uint64_t owner) {
        impl_->worker.schedule([p = impl_.get(), owner] { p->stop(owner); });
    }
    void DetachedPreviews::provide_token(uint64_t request, std::optional<handlers::LiveKitToken> token) {
        impl_->worker.schedule([p = impl_.get(), request, token = std::move(token)]() mutable {
            p->provide_token(request, std::move(token));
        });
    }
} // namespace driscord::call
