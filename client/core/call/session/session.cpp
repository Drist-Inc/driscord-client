#include "call/session/session.hpp"
#include "call/peer_sound.hpp"
#include "call/session/previews.hpp"
#include "call/session/roster.hpp"
#include "config.hpp"
#include "media/livekit_tracks.hpp"
#include "media/media_config.hpp"
#include "media/video/camera/capture.hpp"
#include "media/video/screen/stats.hpp"
#include "utils/delayed_worker.hpp"
#include "utils/log.hpp"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <set>

namespace driscord::call {
    namespace {
        using Client = media::LiveKitPort;
        using Clock = utils::MetricsClock;
        using utils::notify;
        media::Kind kind_of(livekit::TrackSource source) {
            if (source == livekit::CAMERA)
                return media::Kind::Camera;
            if (source == livekit::SCREEN_SHARE || source == livekit::SCREEN_SHARE_AUDIO)
                return media::Kind::Screen;
            return media::Kind::Voice;
        }

        std::optional<int64_t> joined_room_age(const livekit::JoinResponse& join, int64_t now_ms) {
            std::optional<int64_t> first_joined;
            const auto observe = [&first_joined](const livekit::ParticipantInfo& participant) {
                if (participant.state() == livekit::ParticipantInfo::DISCONNECTED || participant.sid().empty() ||
                    participant.identity().empty())
                    return;
                const int64_t joined = media::detail::participant_joined_at_ms(participant);
                if (joined > 0 && (!first_joined || joined < *first_joined))
                    first_joined = joined;
            };
            observe(join.participant());
            for (const auto& participant : join.other_participants()) observe(participant);
            return first_joined ? std::optional<int64_t>(std::max<int64_t>(0, now_ms - *first_joined)) : std::nullopt;
        }

        const double kVoiceMeanSquare =
            std::pow(static_cast<double>(media::kInt16FullScale) * std::pow(10.0, media::kRemoteVoiceDbfs / 20.0), 2.0);

        bool voiced(std::span<const int16_t> samples) {
            int64_t sum = 0;
            for (const int16_t sample : samples) sum += sample * sample;
            return !samples.empty() &&
                   static_cast<double>(sum) >= kVoiceMeanSquare * static_cast<double>(samples.size());
        }
    } // namespace

    struct Session::Impl {
        enum class State
        {
            Closed,
            Joining,
            Joined,
            Ready,
            Suspended
        };
        Impl(utils::DelayedWorker& worker,
             Callbacks callbacks,
             RenderTap tap,
             MediaFactory factory,
             std::chrono::milliseconds standby_ready_timeout);
        ~Impl();
        uint64_t connect(const handlers::LiveKitToken& access, handlers::User self);
        uint64_t migrate(const handlers::LiveKitToken& access, handlers::User self);
        std::unique_ptr<MediaContext> make_context(RenderTap tap);
        void disconnect();
        bool in_room() const;
        void configure_client(Client& target, bool apply_subscriptions = true);
        void reconcile_standby_subscriptions();
        void cancel_standby(bool restore_primary = false);
        Client::Callbacks client_callbacks(uint64_t expected);
        void standby_closed(uint64_t expected, std::optional<int> http_status);
        void publish_screen(Client& target);
        void publish_camera(Client& target);
        void decoded_audio(uint64_t expected, const media::LiveKitTrack& track, media::DecodedAudioFrameView frame);
        bool standby_media_ready(Clock::duration waited);
        void reset_standby_media(uint64_t next_attempt);
        void present_standby_screens(uint64_t expected);
        void maybe_commit_standby(uint64_t expected);
        void commit_standby(uint64_t expected);
        void drain_previous();
        void joined(const livekit::JoinResponse& join, bool handoff = false);
        void ready();
        void resumed();
        void participants(const livekit::ParticipantUpdate& update);
        void suspend();
        void closed(std::optional<int> http_status);
        void left(const livekit::LeaveRequest& leave);
        void stream_paused(const media::LiveKitTrack& track, bool paused);
        void quality(const livekit::ConnectionQualityUpdate& update);
        void track_removed(const media::LiveKitTrack& track);
        void preview_demand(bool enabled);
        void preview_token(std::string token);
        void activity_preview_demand(const std::string& activity, bool enabled);
        void set_activity_preview_sources(std::set<std::string> activities);
        void subscription_failed(const media::LiveKitTrack& track);
        void publish_failed(livekit::TrackSource source);
        void report(bool announce = true);
        void reconcile_notifications();
        void expire_notifications(uint64_t expected);
        void notification(media::NotificationSound sound);
        void voice();
        void sharing();
        void camera();
        void sound(const std::string& key);
        void watch(const std::string& key, WatchChange change);
        void set_channel_media(handlers::ChannelMedia value);
        void set_stream_preview(uint64_t owner, const std::string& key);
        void set_video_surface(uint64_t owner, const std::string& key);
        void set_peer_video_disabled(const std::string& key, bool disabled);
        bool peer_video_disabled(const std::string& identity) const;
        void decode_preview(const std::string& identity, const std::string& participant_sid, const std::string& jpeg);
        void unpreview_if(const std::function<bool(const std::string&)>& stop);
        void unwatch_if(const std::function<bool(const std::string&)>& stop);
        void reconcile_streams();
        void speaking();
        void prune_departed_voices();
        void forget_voices();
        void monitor(uint64_t expected);
        void stats(std::function<void(media::VoiceCallStats)> callback);
        std::string self_key() const;

        utils::DelayedWorker& worker;
        const Callbacks callbacks;
        const MediaFactory factory;
        const std::chrono::milliseconds standby_ready_timeout;
        const std::shared_ptr<utils::WorkerInbox> inbox;
        std::unique_ptr<MediaContext> context;
        SessionPreviews previews;
        std::unique_ptr<Client> client;
        std::unique_ptr<Client> previous_client;
        uint64_t previous_attempt = 0;
        bool retry_standby = false;
        bool avoid_hybrid_tile = false;
        struct Migration {
            uint64_t attempt;
            Clock::time_point peer_deadline;
            handlers::LiveKitToken access;
            bool had_peers;
            std::unique_ptr<Client> client;
            std::optional<livekit::JoinResponse> join;
            ParticipantRoster roster;
            std::set<std::string> viewers;
            std::optional<Clock::time_point> waiting_since;
            std::set<std::string> watched;
            std::set<std::string> video_watched;
            std::set<std::string> disabled_cameras;
            std::set<std::string> previewed;
            bool preview_demand = false;
            bool preview_snapshot_requested = false;
            std::set<std::string> activity_preview_demand;
        };
        std::optional<Migration> migration;
        handlers::LiveKitToken access;
        std::string own_sid;
        std::string room_sid;
        std::atomic<State> state{State::Closed};
        bool disconnected = true;
        std::atomic<uint64_t> attempt{0};
        std::atomic<uint64_t> active_attempt{0};
        uint64_t stats_generation = 0;
        std::optional<int64_t> room_age;
        bool announced_connection = false;
        ParticipantRoster roster;
        AdaptiveStream adaptive;
        handlers::User self;
        std::string own_identity;
        std::map<std::string, ParticipantView> shown;
        bool reporting = false;
        bool report_pending = false;
        bool report_pending_announce = false;
        std::map<std::pair<std::string, media::Kind>, std::pair<float, bool>> applied_sounds;
        std::set<std::string> watched;
        std::map<std::string, std::string> rejoin_watches;
        std::string pinned_stream;
        handlers::ChannelMedia channel_media;
        std::map<uint64_t, std::string> video_surfaces;
        std::set<std::string> viewers;
        struct MigrationNotifications {
            std::set<std::string> peers;
            std::set<std::string> streams;
            std::set<std::string> viewers;
            bool promoted = false;
        };
        std::optional<MigrationNotifications> migration_notifications;
        mutable std::mutex voice_mutex;
        struct Heard {
            Clock::time_point voice;
            Clock::time_point screen;
        };
        struct Decoded {
            std::string participant_sid;
            std::string track_sid;
            Clock::time_point last;
            unsigned consecutive = 0;

            bool published(const ParticipantRoster& participants,
                           const std::string& identity,
                           livekit::TrackSource source) const {
                const auto* peer = participants.participant(participant_sid);
                return peer && peer->identity() == identity &&
                       std::ranges::any_of(peer->tracks(), [&](const auto& track) {
                           return track.sid() == track_sid && track.source() == source && !track.muted();
                       });
            }
        };
        // Native taps write these under voice_mutex. Only the worker reads the roster.
        std::map<std::string, Heard> heard;
        uint64_t standby_attempt = 0;
        std::map<std::string, Decoded> standby_voices;
        std::map<std::string, Decoded> standby_screens;
        std::map<std::string, Clock::time_point> rendered_screens;
        struct ScreenFrame : Decoded {
            std::optional<media::VideoFrameView> frame;
        };
        std::map<std::string, ScreenFrame> standby_video;
        std::vector<std::string> announced_speakers;
        media::CallStatsTracker call_stats{participant_key_from_identity};
        mutable std::mutex view_mutex;
        std::set<std::string> disabled_peer_videos;
        std::string own_key;
        std::map<std::string, media::ScreenStreamStats> screen_view;
        PeerSound peer_sound;
    };

    Session::Impl::Impl(utils::DelayedWorker& worker_value,
                        Callbacks callbacks_value,
                        RenderTap tap,
                        MediaFactory factory_value,
                        std::chrono::milliseconds standby_ready_timeout_value)
        : worker(worker_value)
        , callbacks(std::move(callbacks_value))
        , factory(std::move(factory_value))
        , standby_ready_timeout(standby_ready_timeout_value)
        , inbox(std::make_shared<utils::WorkerInbox>(worker))
        , context(make_context(std::move(tap)))
        , previews(worker,
                   context->runtime(),
                   factory,
                   inbox,
                   {
                       .on_frame = callbacks.media.on_frame,
                       .decode_preview = callbacks.media.decode_preview,
                       .encode_snapshot = callbacks.media.encode_snapshot,
                       .send_snapshot =
                           [this](std::string jpeg) {
                               if (client)
                                   client->submit_preview_snapshot(std::move(jpeg));
                           },
                       .on_activity_preview_demand = callbacks.media.on_activity_preview_demand,
                   })
        , adaptive([this](livekit::UpdateTrackSettings settings) {
            if (client)
                client->update_track_settings(std::move(settings));
        })
        , peer_sound([this](const ParticipantKey& key) { inbox->post([this, key] { sound(to_string(key)); }); }) {}

    std::unique_ptr<MediaContext> Session::Impl::make_context(RenderTap tap) {
        auto audio_callbacks = callbacks.media.audio;
        audio_callbacks.on_own_voice_changed =
            [this, changed = callbacks.media.audio.on_own_voice_changed](auto mode, auto announced) {
                notify(changed, mode, announced);
                inbox->post([this] { voice(); });
            };
        audio_callbacks.on_playback_changed = [this] {
            inbox->post([this] {
                for (const auto& [key, row] : shown)
                    if (!row.self)
                        sound(key);
            });
        };
        audio_callbacks.on_processing_changed = [this](const media::AudioProcessingSettings& settings) {
            inbox->post([this, settings] {
                if (client)
                    client->set_audio_processing(settings);
                else if (migration)
                    migration->client->set_audio_processing(settings);
            });
        };
        auto sharing_callbacks = callbacks.media.sharing;
        sharing_callbacks.ready = [this] { return in_room(); };
        sharing_callbacks.on_changed = [this, changed = callbacks.media.sharing.on_changed](auto state) {
            notify(changed, state);
            inbox->post([this] { sharing(); });
        };
        sharing_callbacks.on_preview = [this](media::PreviewMode mode, const media::VideoFrameView& frame) {
            if (mode == media::PreviewMode::Remote) {
                if (const auto* bgra = std::get_if<media::BgraVideoFrameView>(&frame))
                    previews.prepare_preview(*bgra);
                return;
            }
            notify(callbacks.media.on_frame, media::Kind::Screen, self_key(), frame);
        };
        sharing_callbacks.on_local_frame_removed = [this] {
            notify(callbacks.media.on_frame_removed, media::Kind::Screen, self_key());
        };
        auto camera_callbacks = callbacks.media.camera;
        camera_callbacks.ready = [this] { return in_room(); };
        camera_callbacks.on_changed = [this, changed = callbacks.media.camera.on_changed](auto state) {
            notify(changed, state);
            inbox->post([this] { camera(); });
        };
        return std::make_unique<MediaContext>(
            MediaContext::Callbacks{.sharing = std::move(sharing_callbacks),
                                    .audio = std::move(audio_callbacks),
                                    .camera = std::move(camera_callbacks),
                                    .on_video_bitrate_mode_changed =
                                        [this] {
                                            inbox->post([this] {
                                                if (client)
                                                    client->set_video_bitrate_mode(context->video_bitrate_mode());
                                                if (migration)
                                                    migration->client->set_video_bitrate_mode(
                                                        context->video_bitrate_mode());
                                            });
                                        }},
            std::move(tap));
    }

    Session::Impl::~Impl() {
        assert(!worker.on_worker_thread());
        context->shutdown();
        inbox->close();
        if (!worker.run_and_wait([this] { disconnect(); }))
            disconnect();
        previews.stop_codec();
    }

    uint64_t Session::Impl::connect(const handlers::LiveKitToken& access, handlers::User user) {
        disconnected = false;
        cancel_standby();
        drain_previous();
        const auto expected = ++attempt;
        active_attempt = expected;
        previews.begin_session(context->sharing());
        if (attempt != expected)
            return expected;
        this->access = access;
        own_sid.clear();
        client.reset();
        applied_sounds.clear();
        adaptive.tracks({});
        state = State::Joining;
        self = std::move(user);
        forget_voices();
        speaking();
        if (attempt != expected)
            return expected;
        call_stats.reset_session();
        client = factory(context->runtime(), client_callbacks(expected));
        configure_client(*client);
        sharing();
        if (attempt != expected || !client)
            return expected;
        camera();
        if (attempt != expected || !client)
            return expected;
        client->connect(access.url, access.token);
        monitor(expected);
        return expected;
    }

    void Session::Impl::configure_client(Client& target, bool apply_subscriptions) {
        target.set_activity_preview_sources(previews.activity_sources());
        // Both connections use the same runtime and microphone processor.
        if (apply_subscriptions)
            target.set_audio_processing(context->audio().settings().processing);
        target.set_video_bitrate_mode(context->video_bitrate_mode());
        if (avoid_hybrid_tile)
            target.set_avoid_hybrid_tile(true);
        target.set_channel_media(channel_media);
        target.set_voice_mode(context->audio().local_voice_state().announced());
        target.publish_microphone();
        if (!apply_subscriptions)
            return;
        for (const auto& identity : watched) target.watch(identity, true);
        std::set<std::string> videos;
        for (const auto& [owner, identity] : video_surfaces) videos.insert(identity);
        for (const auto& identity : videos) target.watch_video(identity, true);
        std::set<std::string> disabled_videos;
        {
            std::scoped_lock lock(view_mutex);
            disabled_videos = disabled_peer_videos;
        }
        for (const auto& identity : disabled_videos) target.set_camera_disabled(identity, true);
        for (const auto& identity : previews.desired_remote_previews()) target.preview(identity, true);
    }

    void Session::Impl::reconcile_standby_subscriptions() {
        if (!migration)
            return;
        std::set<std::string> desired_video_watched;
        for (const auto& [owner, identity] : video_surfaces) desired_video_watched.insert(identity);
        std::set<std::string> desired_disabled_cameras;
        {
            std::scoped_lock lock(view_mutex);
            desired_disabled_cameras = disabled_peer_videos;
        }
        const auto desired_previewed = previews.desired_remote_previews();

        const auto sync_set = [](std::set<std::string>& applied, const std::set<std::string>& desired, auto apply) {
            for (const auto& identity : applied)
                if (!desired.contains(identity))
                    apply(identity, false);
            for (const auto& identity : desired)
                if (!applied.contains(identity))
                    apply(identity, true);
            applied = desired;
        };

        sync_set(migration->watched, watched, [this](const std::string& identity, bool enabled) {
            migration->client->watch(identity, enabled);
        });
        sync_set(migration->video_watched, desired_video_watched, [this](const std::string& identity, bool enabled) {
            migration->client->watch_video(identity, enabled);
        });
        sync_set(migration->disabled_cameras,
                 desired_disabled_cameras,
                 [this](const std::string& identity, bool disabled) {
                     migration->client->set_camera_disabled(identity, disabled);
                 });
        sync_set(migration->previewed, desired_previewed, [this](const std::string& identity, bool enabled) {
            migration->client->preview(identity, enabled);
        });
    }

    Client::Callbacks Session::Impl::client_callbacks(uint64_t expected) {
        const auto post_active = [this, inbox = inbox, expected](auto method) {
            return [this, inbox, expected, method](const auto&... args) {
                inbox->post([this, expected, method, ... args = args] {
                    if (active_attempt == expected && state != State::Closed)
                        (this->*method)(args...);
                });
            };
        };

        return Client::Callbacks{
            .on_joined =
                [this, inbox = inbox, expected](const livekit::JoinResponse& join) {
                    inbox->post([this, expected, join]() mutable {
                        if (migration && migration->attempt == expected) {
                            migration->roster.reset(join);
                            migration->viewers = migration->roster.screen_viewers(own_identity);
                            migration->join = std::move(join);
                            maybe_commit_standby(expected);
                        } else if (active_attempt == expected && state != State::Closed) {
                            joined(join);
                        }
                    });
                },
            .on_ready = post_active(&Impl::ready),
            .on_resumed = post_active(&Impl::resumed),
            .on_participants =
                [this, inbox = inbox, expected](const livekit::ParticipantUpdate& update) {
                    inbox->post([this, expected, update] {
                        if (migration && migration->attempt == expected) {
                            for (const auto& peer : update.participants()) migration->roster.update(peer);
                            migration->viewers = migration->roster.screen_viewers(own_identity);
                            maybe_commit_standby(expected);
                        } else if (active_attempt == expected && state != State::Closed) {
                            participants(update);
                        }
                    });
                },
            .on_closed =
                [this, inbox = inbox, expected](std::optional<int> http_status) {
                    inbox->post([this, expected, http_status] {
                        if (migration && migration->attempt == expected) {
                            standby_closed(expected, http_status);
                        } else if (active_attempt == expected && state != State::Closed) {
                            closed(http_status);
                        }
                    });
                },
            .on_token_refreshed =
                [this, inbox = inbox, expected](std::string token) {
                    inbox->post([this, expected, token = std::move(token)]() mutable {
                        if (migration && migration->attempt == expected)
                            migration->access.token = std::move(token);
                        else if (active_attempt == expected && state != State::Closed)
                            preview_token(std::move(token));
                    });
                },
            .on_leave =
                [this, inbox = inbox, expected](const livekit::LeaveRequest& leave) {
                    inbox->post([this, expected, leave] {
                        if (migration && migration->attempt == expected) {
                            cancel_standby(true);
                            if (!client)
                                suspend();
                            if (leave.reason() == livekit::DUPLICATE_IDENTITY ||
                                leave.reason() == livekit::ROOM_DELETED ||
                                leave.reason() == livekit::PARTICIPANT_REMOVED) {
                                notify(callbacks.on_leave, expected, leave);
                            } else {
                                notify(callbacks.on_disconnected, expected, std::nullopt);
                            }
                        } else if (active_attempt == expected && state != State::Closed) {
                            left(leave);
                        }
                    });
                },
            .on_quality = post_active(&Impl::quality),
            .on_track_removed =
                [this, inbox = inbox, expected](const media::LiveKitTrack& track) {
                    inbox->post([this, expected, track] {
                        if (active_attempt == expected && state != State::Closed)
                            return track_removed(track);
                        if (!migration || migration->attempt != expected)
                            return;
                        const auto source = track.info.source();
                        if (source != livekit::SCREEN_SHARE && source != livekit::MICROPHONE &&
                            source != livekit::SCREEN_SHARE_AUDIO)
                            return;
                        const auto remove = [&]<class Tracks>(Tracks& tracks) {
                            // Releasing the last video buffer reference can call into the decoder.
                            typename Tracks::node_type retired;
                            std::scoped_lock lock(voice_mutex);
                            const auto it = tracks.find(track.identity);
                            if (it != tracks.end() && it->second.track_sid == track.info.sid() &&
                                it->second.participant_sid == track.participant_sid)
                                retired = tracks.extract(it);
                        };
                        if (source == livekit::SCREEN_SHARE)
                            remove(standby_video);
                        else
                            remove(source == livekit::MICROPHONE ? standby_voices : standby_screens);
                    });
                },
            .on_stream_paused = post_active(&Impl::stream_paused),
            .on_subscription_failed = post_active(&Impl::subscription_failed),
            .on_connection_state =
                [this, inbox = inbox, expected](media::MediaConnectionState value) {
                    inbox->post([this, expected, value] {
                        if (value == media::MediaConnectionState::Connected)
                            maybe_commit_standby(expected);
                        else if (value == media::MediaConnectionState::Failed)
                            standby_closed(expected, std::nullopt);
                    });
                },
            .on_published = {},
            .on_publish_failed = post_active(&Impl::publish_failed),
            .on_error = {},
            .on_preview_demand =
                [this, inbox = inbox, expected](bool enabled) {
                    inbox->post([this, expected, enabled] {
                        if (migration && migration->attempt == expected) {
                            migration->preview_demand = enabled;
                            if (!enabled)
                                migration->preview_snapshot_requested = false;
                        } else if (active_attempt == expected && state != State::Closed)
                            preview_demand(enabled);
                    });
                },
            .on_preview_snapshot_requested =
                [this, inbox = inbox, expected] {
                    inbox->post([this, expected] {
                        if (migration && migration->attempt == expected)
                            migration->preview_snapshot_requested = migration->preview_demand;
                        else if (active_attempt == expected && state != State::Closed)
                            previews.request_snapshot();
                    });
                },
            .on_preview_frame = post_active(&Impl::decode_preview),
            .on_activity_preview_demand =
                [this, inbox = inbox, expected](const std::string& activity, bool enabled) {
                    inbox->post([this, expected, activity, enabled] {
                        if (migration && migration->attempt == expected) {
                            if (enabled && previews.activity_sources().contains(activity))
                                migration->activity_preview_demand.insert(activity);
                            else
                                migration->activity_preview_demand.erase(activity);
                        } else if (active_attempt == expected && state != State::Closed) {
                            activity_preview_demand(activity, enabled);
                        }
                    });
                },
            .on_activity_preview_frame = {},
            .on_video =
                [this, expected](const media::LiveKitTrack& track, media::VideoFrameView frame) {
                    if (track.info.source() == livekit::SCREEN_SHARE) {
                        bool first = false, standby = false;
                        std::optional<media::VideoFrameView> retired;
                        {
                            std::scoped_lock lock(voice_mutex);
                            if (standby_attempt == expected) {
                                standby = true;
                                auto& decoded = standby_video[track.identity];
                                first = decoded.track_sid != track.info.sid() ||
                                        decoded.participant_sid != track.participant_sid;
                                if (first) {
                                    decoded.participant_sid = track.participant_sid;
                                    decoded.track_sid = track.info.sid();
                                }
                                decoded.last = Clock::now();
                                // Keep one owned buffer reference. A borrowed view cannot outlive this callback.
                                retired.swap(decoded.frame);
                                if (std::visit(
                                        [](const auto& view) {
                                            if constexpr (requires { view.keep_alive; })
                                                return bool(view.keep_alive);
                                            else
                                                return bool(view.frame);
                                        },
                                        frame))
                                    decoded.frame.emplace(std::move(frame));
                            } else if (active_attempt == expected)
                                rendered_screens[track.identity] = Clock::now();
                        }
                        if (first)
                            inbox->post([this, expected] { maybe_commit_standby(expected); });
                        if (standby)
                            return;
                    }
                    if (active_attempt.load(std::memory_order_acquire) == expected) {
                        if (track.info.source() == livekit::CAMERA && peer_video_disabled(track.identity))
                            return;
                        notify(callbacks.media.on_frame,
                               kind_of(track.info.source()),
                               participant_key_from_identity(track.identity),
                               frame);
                    }
                },
            .on_audio = [this, expected](const media::LiveKitTrack& track,
                                         media::DecodedAudioFrameView frame) { decoded_audio(expected, track, frame); },
            .on_hybrid_tile_fallback =
                [this, inbox = inbox, expected] {
                    inbox->post([this, expected] {
                        if (state == State::Closed || disconnected)
                            return;
                        const bool is_active = active_attempt == expected;
                        const bool is_standby = migration && migration->attempt == expected;
                        const bool is_previous = previous_client && previous_attempt == expected;
                        if (!is_active && !is_standby && !is_previous)
                            return;
                        avoid_hybrid_tile = true;
                        if (client && !is_active)
                            client->set_avoid_hybrid_tile(true);
                        if (migration && !is_standby)
                            migration->client->set_avoid_hybrid_tile(true);
                    });
                },
            .attempt = expected,
        };
    }

    void Session::Impl::decoded_audio(uint64_t expected,
                                      const media::LiveKitTrack& track,
                                      media::DecodedAudioFrameView frame) {
        const auto source = track.info.source();
        if ((source != livekit::MICROPHONE && source != livekit::SCREEN_SHARE_AUDIO) || frame.samples.empty())
            return;
        const bool voice = source == livekit::MICROPHONE;
        const bool audible = voiced(frame.samples);
        if (!audible && active_attempt == expected)
            return;
        const auto now = Clock::now();
        {
            std::scoped_lock lock(voice_mutex);
            if (active_attempt == expected) {
                if (audible) {
                    auto& activity = heard[track.participant_sid];
                    (voice ? activity.voice : activity.screen) = now;
                }
                return;
            }
            if (standby_attempt != expected)
                return;

            auto& decoded = (voice ? standby_voices : standby_screens)[track.identity];
            if (decoded.track_sid != track.info.sid() || decoded.participant_sid != track.participant_sid ||
                now - decoded.last > media::kHandoffAudioFresh) {
                decoded.participant_sid = track.participant_sid;
                decoded.track_sid = track.info.sid();
                decoded.consecutive = 0;
            }
            decoded.last = now;
            if (!audible) {
                decoded.consecutive = 0;
                return;
            }
            if (decoded.consecutive == media::kHandoffAudioBlocks)
                return;
            if (++decoded.consecutive != media::kHandoffAudioBlocks)
                return;
        }
        // Wake the worker once when this source becomes ready, never for every block.
        inbox->post([this, expected] { maybe_commit_standby(expected); });
    }

    void Session::Impl::reset_standby_media(uint64_t next_attempt) {
        decltype(standby_video) retired;
        std::scoped_lock lock(voice_mutex);
        standby_attempt = next_attempt;
        standby_voices.clear();
        standby_screens.clear();
        retired.swap(standby_video);
    }

    void Session::Impl::present_standby_screens(uint64_t expected) {
        // Keep the new decoder gated until its latest frame has reached the existing tile.
        decltype(standby_video) screens;
        {
            std::scoped_lock lock(voice_mutex);
            screens.swap(standby_video);
        }
        for (auto& [identity, decoded] : screens) {
            if (!decoded.frame || Clock::now() - decoded.last > media::kHandoffVideoFresh ||
                (!watched.contains(identity) &&
                 std::ranges::none_of(video_surfaces, [&](const auto& entry) { return entry.second == identity; })) ||
                !decoded.published(roster, identity, livekit::SCREEN_SHARE))
                continue;
            {
                std::scoped_lock lock(voice_mutex);
                auto& last = rendered_screens[identity];
                if (decoded.last <= last)
                    continue;
                last = decoded.last;
            }
            notify(callbacks.media.on_frame,
                   media::Kind::Screen,
                   participant_key_from_identity(identity),
                   std::move(*decoded.frame));
            if (active_attempt != expected || migration)
                return;
        }
        reset_standby_media(0);
    }

    bool Session::Impl::standby_media_ready(Clock::duration waited) {
        if (!client || !active_attempt)
            return true;
        auto now = Clock::now();
        // A quiet room and a standby that nobody else has reached yet need different waits.
        if (now < migration->peer_deadline) {
            if (roster.waiting_for_first_peer(migration->roster))
                return false;
            if (context->sharing().active() && migration_notifications &&
                !std::ranges::includes(migration->viewers, migration_notifications->viewers))
                return false;
        }
        const bool deafened = context->audio().voice() == handlers::VoiceMode::Deafened;
        // Only relax standby video freshness after kHandoffMissingTrackWait for screens
        // actively awaiting a 15 s H.264 codec switch/rollback. Query before taking the
        // final freshness timestamp and voice_mutex so unrelated video/audio cannot expire
        // during the synchronous worker hop.
        std::set<std::string> pending_screen_switches;
        if (waited >= media::kHandoffMissingTrackWait) {
            for (const auto& identity : watched) {
                if (migration->client->has_pending_screen_switch(identity))
                    pending_screen_switches.insert(identity);
            }
            for (const auto& identity : migration->video_watched) {
                if (!watched.contains(identity) && migration->client->has_pending_screen_switch(identity))
                    pending_screen_switches.insert(identity);
            }
            now = Clock::now();
        }
        std::scoped_lock lock(voice_mutex);
        for (const auto& [identity, last] : rendered_screens) {
            if (now - last > media::kScreenStatsStale ||
                (!watched.contains(identity) && !migration->video_watched.contains(identity)))
                continue;
            const auto frame = standby_video.find(identity);
            if (frame == standby_video.end() || now - frame->second.last > media::kHandoffVideoFresh ||
                !frame->second.published(migration->roster, identity, livekit::SCREEN_SHARE)) {
                if (!pending_screen_switches.contains(identity))
                    return false;
            }
        }
        if (deafened)
            return true;
        bool active = false;
        const auto ready =
            [&](const std::string& identity, media::Kind kind, Clock::time_point last, const auto& tracks) {
                if (now - last > media::kRemoteVoiceHold)
                    return true;
                if (const auto it = applied_sounds.find({identity, kind});
                    it != applied_sounds.end() && (it->second.second || it->second.first == 0))
                    return true;
                active = true;
                const auto found = tracks.find(identity);
                return found != tracks.end() && found->second.consecutive >= media::kHandoffAudioBlocks &&
                       found->second.published(migration->roster,
                                               identity,
                                               kind == media::Kind::Voice ? livekit::MICROPHONE
                                                                          : livekit::SCREEN_SHARE_AUDIO) &&
                       now - found->second.last <= media::kHandoffAudioFresh;
            };
        for (const auto& [sid, activity] : heard) {
            const auto* peer = roster.participant(sid);
            if (!peer)
                continue;
            const auto& identity = peer->identity();
            if (!ready(identity, media::Kind::Voice, activity.voice, standby_voices) ||
                (watched.contains(identity) && !ready(identity, media::Kind::Screen, activity.screen, standby_screens)))
                return false;
        }
        if (active || waited >= media::kHandoffMissingTrackWait ||
            (!migration->had_peers && migration->join->other_participants().empty()))
            return true;
        if (waited < media::kHandoffQuietWait || migration->join->other_participants().empty())
            return false;

        // DTX can leave a quiet room without speech. Give missing subscribed tracks extra time.
        for (const auto& [key, row] : shown) {
            const auto* peer = roster.participant(row.peer_id);
            if (row.self || !peer)
                continue;
            for (const auto& track : peer->tracks()) {
                if (track.muted())
                    continue;
                if (track.source() == livekit::MICROPHONE && !standby_voices.contains(peer->identity()))
                    return false;
                if (track.source() == livekit::SCREEN_SHARE_AUDIO && watched.contains(peer->identity()) &&
                    !standby_screens.contains(peer->identity()))
                    return false;
            }
        }
        return true;
    }

    void Session::Impl::cancel_standby(bool restore_primary) {
        reset_standby_media(0);
        if (migration) {
            migration->client->disconnect();
            migration.reset();
        }
        retry_standby = restore_primary && client;
        if (retry_standby)
            expire_notifications(active_attempt.load());
        else
            migration_notifications.reset();
    }

    uint64_t Session::Impl::migrate(const handlers::LiveKitToken& next_access, handlers::User user) {
        if (!client || !in_room())
            return connect(next_access, std::move(user));
        drain_previous();
        if (migration)
            cancel_standby();
        self = std::move(user);
        const auto next_attempt = ++attempt;
        migration.emplace(Migration{
            .attempt = next_attempt,
            .peer_deadline = Clock::now() + standby_ready_timeout - media::kHandoffPublishOverlap,
            .access = next_access,
            .had_peers = shown.size() > 1,
            .client = factory(context->runtime(), client_callbacks(next_attempt)),
            .join = std::nullopt,
        });
        if (!migration_notifications || migration_notifications->promoted)
            migration_notifications = MigrationNotifications{};
        reconcile_notifications();
        reset_standby_media(next_attempt);
        auto& next = *migration->client;
        next.set_playback(retry_standby ? Client::Playback::StandbyFullIce : client->standby_playback());
        configure_client(next, false);
        reconcile_standby_subscriptions();
        publish_screen(next);
        publish_camera(next);
        next.connect(next_access.url, next_access.token);
        worker.schedule_after(standby_ready_timeout, [this, inbox = inbox, next_attempt] {
            inbox->post([this, next_attempt] { standby_closed(next_attempt, std::nullopt); });
        });
        return next_attempt;
    }

    void Session::Impl::maybe_commit_standby(uint64_t expected) {
        if (!migration || migration->attempt != expected || !migration->join)
            return;
        auto& next = *migration;
        if (next.waiting_since && !standby_media_ready(Clock::now() - *next.waiting_since))
            return;

        std::set<livekit::TrackSource> required{livekit::MICROPHONE};
        if (context->sharing().active())
            required.insert(livekit::SCREEN_SHARE);
        if (context->sharing().outgoing() == media::ScreenSharing::Outgoing::ScreenWithAudio)
            required.insert(livekit::SCREEN_SHARE_AUDIO);
        if (context->camera().active())
            required.insert(livekit::CAMERA);
        if (!next.client->ready_for_handoff(required))
            return;

        if (!next.waiting_since)
            next.waiting_since = Clock::now();
        if (standby_media_ready(Clock::now() - *next.waiting_since))
            commit_standby(expected);
    }

    void Session::Impl::standby_closed(uint64_t expected, std::optional<int> http_status) {
        if (!migration || migration->attempt != expected)
            return;
        cancel_standby(true);
        if (!client)
            suspend();
        notify(callbacks.on_disconnected, expected, http_status);
    }

    void Session::Impl::drain_previous() {
        previous_attempt = 0;
        if (!previous_client)
            return;
        const auto started = Clock::now();
        previous_client->disconnect();
        previous_client.reset();
        LOG_INFO() << "Session event=handoff_close attempt=" << active_attempt.load() << " close_ms="
                   << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
    }

    void Session::Impl::commit_standby(uint64_t expected) {
        reconcile_standby_subscriptions();
        previous_client = std::move(client);
        retry_standby = false;
        auto next = std::move(*migration);
        migration.reset();
        client = std::move(next.client);
        const auto previous = active_attempt.exchange(expected);
        previous_attempt = previous_client ? previous : 0;
        access = std::move(next.access);
        const auto still_active = [this, expected] {
            return active_attempt == expected && client && state != State::Closed;
        };
        previews.commit_migration(next.preview_demand, next.activity_preview_demand);
        if (active_attempt != expected || !client)
            return;
        auto& join_resp = *next.join;
        applied_sounds.clear();
        roster = std::move(next.roster);
        adaptive.tracks({});
        const bool same_room = !room_sid.empty() && room_sid == join_resp.room().sid();
        if (migration_notifications)
            migration_notifications->promoted = true;
        joined(join_resp, true);
        if (!still_active())
            return;
        if (next.preview_snapshot_requested)
            previews.request_snapshot();
        if (!migration)
            present_standby_screens(expected);
        if (!still_active())
            return;
        if (migration_notifications && !migration) {
            worker.schedule_after(standby_ready_timeout, [this, inbox = inbox, expected] {
                inbox->post([this, expected] {
                    if (migration_notifications && migration_notifications->promoted)
                        expire_notifications(expected);
                });
            });
        }
        if (same_room)
            room_age.reset();
        ready();
        if (!still_active())
            return;
        // Publications and local controls were mirrored during overlap.
        for (const auto& [key, row] : shown)
            if (!row.self)
                sound(key);
        // The shared mixer selects one session for the entire block before teardown starts.
        client->set_playback(Client::Playback::Active);
        LOG_INFO() << "Session event=handoff attempt=" << expected << " previous_attempt=" << previous;
        // A peer may still be decoding our first blocks or screen keyframe. Keep
        // publishing briefly, with playout already owned by the new connection.
        if (previous && next.had_peers && !migration) {
            worker.schedule_after(media::kHandoffPublishOverlap, [this, inbox = inbox, expected] {
                inbox->post([this, expected] {
                    if (active_attempt == expected)
                        drain_previous();
                });
            });
        } else
            drain_previous();
        if (!still_active())
            return;
        monitor(expected);
    }

    void Session::Impl::disconnect() {
        if (disconnected && !client && !migration && state == State::Closed)
            return;
        disconnected = true;
        avoid_hybrid_tile = false;
        report_pending = false;
        report_pending_announce = false;
        const bool announce_leave = std::exchange(announced_connection, false);
        cancel_standby();
        drain_previous();
        room_age.reset();
        state = State::Closed;
        const auto closed_attempt = ++attempt;
        active_attempt = closed_attempt;
        auto old_client = std::move(client);
        own_sid.clear();
        roster.clear();
        adaptive.clear();
        forget_voices();
        watched.clear();
        rejoin_watches.clear();
        pinned_stream.clear();
        video_surfaces.clear();
        viewers.clear();
        shown.clear();
        applied_sounds.clear();
        announced_speakers.clear();
        {
            std::scoped_lock lock(view_mutex);
            disabled_peer_videos.clear();
            own_key.clear();
            screen_view.clear();
        }
        if (old_client) {
            old_client->disconnect();
            old_client.reset();
        }
        previews.disconnect(context->sharing());
        if (announce_leave && attempt.load() == closed_attempt)
            notification(media::NotificationSound::ChannelLeave);
    }

    bool Session::Impl::in_room() const { return state == State::Joined || state == State::Ready; }

    void Session::Impl::joined(const livekit::JoinResponse& join, bool handoff) {
        const auto expected = active_attempt.load();
        state = State::Joined;
        own_identity = join.participant().identity();
        own_sid = join.participant().sid();
        room_sid = join.room().sid();
        {
            std::scoped_lock lock(view_mutex);
            own_key = participant_key_from_identity(own_identity);
        }
        const auto now =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        room_age = joined_room_age(join, now);
        if (!handoff)
            roster.reset(join);
        prune_departed_voices();
        previews.joined(own_identity, own_sid, access, roster, context->sharing(), client != nullptr);
        if (active_attempt.load() != expected || !client || state != State::Joined)
            return;
        adaptive.tracks(roster.remote_tracks());
        reconcile_streams();
        if (active_attempt.load() != expected || !client || state != State::Joined)
            return;
        if (!announced_connection) {
            announced_connection = true;
            notification(media::NotificationSound::ChannelJoin);
            if (active_attempt.load() != expected || !client || state != State::Joined)
                return;
        }
        report(false);
    }

    void Session::Impl::ready() {
        if (state != State::Joined)
            return;
        state = State::Ready;
        notify(callbacks.on_connected, active_attempt.load(), room_age);
    }

    void Session::Impl::resumed() {
        const auto expected = active_attempt.load();
        state = State::Ready;
        previews.resumed(own_sid, access, roster, context->sharing(), client != nullptr);
        if (active_attempt.load() != expected || !client || state != State::Ready)
            return;
        notify(callbacks.on_connected, expected, std::nullopt);
    }

    void Session::Impl::participants(const livekit::ParticipantUpdate& update) {
        for (const auto& participant : update.participants()) roster.update(participant);
        if (migration_notifications && migration_notifications->promoted) {
            for (const auto& peer : update.participants()) {
                if (peer.state() != livekit::ParticipantInfo::DISCONNECTED || roster.sid_of(peer.identity()))
                    continue;
                const auto key = participant_key_from_identity(peer.identity());
                migration_notifications->peers.erase(key);
                migration_notifications->streams.erase(key);
                migration_notifications->viewers.erase(key);
            }
        }
        prune_departed_voices();
        previews.sync_viewers(roster, access, client != nullptr);
        adaptive.tracks(roster.remote_tracks());
        reconcile_streams();
        report();
        speaking();
    }

    void Session::Impl::suspend() {
        drain_previous();
        migration_notifications.reset();
        ++stats_generation;
        {
            std::scoped_lock lock(view_mutex);
            screen_view.clear();
        }
        state = State::Suspended;
        previews.suspend(context->sharing());
    }

    void Session::Impl::closed(std::optional<int> http_status) {
        if (migration) {
            // A dead primary cannot supply more media. Select a negotiated standby before teardown.
            if (client) {
                active_attempt = 0;
                ++stats_generation;
                maybe_commit_standby(migration->attempt);
                if (active_attempt || !client)
                    return;
                {
                    std::scoped_lock lock(view_mutex);
                    screen_view.clear();
                }
                client->disconnect();
                client.reset();
                previews.on_primary_lost(context->sharing());
            }
            return;
        }
        suspend();
        notify(callbacks.on_disconnected, active_attempt.load(), http_status);
    }

    void Session::Impl::left(const livekit::LeaveRequest& leave) {
        if (leave.reason() == livekit::MIGRATION && leave.action() == livekit::LeaveRequest::RECONNECT) {
            if (in_room() && !migration && (!migration_notifications || migration_notifications->promoted)) {
                migration_notifications = MigrationNotifications{};
                reconcile_notifications();
                const auto expected = active_attempt.load();
                worker.schedule_after(client_config::kTokenTimeout, [this, inbox = inbox, expected] {
                    inbox->post([this, expected] { expire_notifications(expected); });
                });
            }
            // Non-destructive live migration: keep current media 100% active while
            // CallController dials the standby node via Session::migrate().
            notify(callbacks.on_leave, active_attempt.load(), leave);
            return;
        }
        suspend();
        notify(callbacks.on_leave, active_attempt.load(), leave);
    }

    void Session::Impl::stream_paused(const media::LiveKitTrack& track, bool paused) {
        roster.stream_state(track.participant_sid, track.info.sid(), paused);
        report();
    }

    void Session::Impl::quality(const livekit::ConnectionQualityUpdate& update) {
        for (const auto& info : update.updates()) roster.quality(info.participant_sid(), info.quality());
        report();
    }

    void Session::Impl::track_removed(const media::LiveKitTrack& track) {
        if (track.info.source() == livekit::SCREEN_SHARE && migration_notifications &&
            migration_notifications->streams.contains(participant_key_from_identity(track.identity)))
            return;
        if (track.info.type() == livekit::VIDEO)
            notify(callbacks.media.on_frame_removed,
                   kind_of(track.info.source()),
                   participant_key_from_identity(track.identity));
    }

    void Session::Impl::preview_demand(bool enabled) {
        previews.set_preview_demand(enabled, own_sid, access, context->sharing());
    }

    void Session::Impl::preview_token(std::string token) {
        if (!token.empty())
            access.token = std::move(token);
    }

    void Session::Impl::activity_preview_demand(const std::string& activity, bool enabled) {
        previews.set_activity_preview_demand(activity, enabled, own_sid, access, context->sharing().active());
    }

    void Session::Impl::set_activity_preview_sources(std::set<std::string> activities) {
        const auto expected_active = active_attempt.load();
        if (!previews.set_activity_preview_sources(std::move(activities), own_sid, access, context->sharing().active()))
            return;
        if (client && active_attempt.load() == expected_active)
            client->set_activity_preview_sources(previews.activity_sources());
        if (migration) {
            std::erase_if(migration->activity_preview_demand,
                          [&](const std::string& activity) { return !previews.activity_sources().contains(activity); });
            migration->client->set_activity_preview_sources(previews.activity_sources());
        }
    }

    void Session::Impl::subscription_failed(const media::LiveKitTrack& track) {
        if (track.info.source() != livekit::SCREEN_SHARE && track.info.source() != livekit::SCREEN_SHARE_AUDIO)
            return;
        const auto* participant = roster.participant(track.participant_sid);
        if (!participant || participant->identity() != track.identity ||
            std::ranges::none_of(participant->tracks(), [&](const auto& current) {
                return current.sid() == track.info.sid() && current.source() == track.info.source();
            }))
            return;
        const auto& identity = track.identity;
        if (migration_notifications &&
            migration_notifications->streams.contains(participant_key_from_identity(identity)))
            return;
        unpreview_if([&](const std::string& other) { return other == identity; });
        if (!watched.erase(identity))
            return;
        if (pinned_stream == identity)
            pinned_stream.clear();
        if (client)
            client->watch(identity, false);
        reconcile_standby_subscriptions();
        report();
        notify(callbacks.on_watch_rejected, participant_key_from_identity(identity), WatchRejectReason::NotStreaming);
    }

    void Session::Impl::publish_failed(livekit::TrackSource source) {
        if (source == livekit::CAMERA)
            context->camera().request_stop();
        else if (source == livekit::SCREEN_SHARE || source == livekit::SCREEN_SHARE_AUDIO)
            context->sharing().request_stop();
    }

    void Session::Impl::reconcile_notifications() {
        auto& pending = *migration_notifications;
        // Keep the union during overlap. After handoff only missing identities remain pending.
        for (const auto& [key, row] : shown) {
            if (row.self)
                continue;
            if (!pending.promoted)
                pending.peers.insert(key);
            else if (roster.identity_of(key))
                pending.peers.erase(key);
            if (!call::streaming(row.stream))
                continue;
            if (!pending.promoted)
                pending.streams.insert(key);
            else if (const auto identity = identity_from_key(key); identity && roster.streaming(*identity))
                pending.streams.erase(key);
        }
        if (!context->sharing().active())
            pending.viewers.clear();
        else if (!pending.promoted)
            pending.viewers.insert(viewers.begin(), viewers.end());
        else
            for (const auto& key : roster.screen_viewers(own_identity)) pending.viewers.erase(key);

        if (pending.promoted && pending.peers.empty() && pending.streams.empty() && pending.viewers.empty())
            migration_notifications.reset();
    }

    void Session::Impl::expire_notifications(uint64_t expected) {
        if (active_attempt != expected || migration || !migration_notifications || !in_room())
            return;
        auto streams = std::move(migration_notifications->streams);
        migration_notifications.reset();
        for (const auto& key : streams) {
            if (const auto identity = roster.identity_of(key); identity && !roster.streaming(*identity)) {
                notify(callbacks.media.on_frame_removed, media::Kind::Screen, key);
                if (active_attempt != expected || !in_room() || migration_notifications)
                    return;
            }
        }
        prune_departed_voices();
        reconcile_streams();
        if (active_attempt == expected && in_room())
            report();
    }

    void Session::Impl::notification(media::NotificationSound sound) {
        if (context->audio().voice() != handlers::VoiceMode::Deafened &&
            context->runtime().play_notification(sound, context->audio().settings().notification_volume)) {
            LOG_INFO() << "Session event=notification attempt=" << active_attempt.load()
                       << " type=" << static_cast<int>(sound);
            notify(callbacks.on_notification, sound);
        }
    }

    void Session::Impl::report(bool announce) {
        if (reporting) {
            report_pending = true;
            report_pending_announce = report_pending_announce || announce;
            return;
        }
        reporting = true;
        struct ReportingGuard {
            bool& active;
            ~ReportingGuard() { active = false; }
        } reporting_guard{reporting};

        for (;;) {
            const auto expected_active = active_attempt.load();
            const bool announce_streams = announce || migration_notifications.has_value();
            auto rows = roster.rows(watched);
            auto next_viewers = roster.screen_viewers(own_identity);
            if (migration_notifications && context->sharing().active())
                next_viewers.insert(migration_notifications->viewers.begin(), migration_notifications->viewers.end());
            std::map<std::string, ParticipantView> next;
            std::set<media::NotificationSound> notifications;
            const bool was_sharing = std::ranges::any_of(shown, [](const auto& entry) {
                return entry.second.self && call::streaming(entry.second.stream);
            });
            for (auto& row : rows) {
                if (row.self) {
                    row.user = self;
                    row.voice = context->audio().local_voice_state().announced();
                    row.camera = context->camera().active();
                    row.stream = stream_of(context->sharing().active(), false);
                    if (call::streaming(row.stream)) {
                        row.viewers.assign(next_viewers.begin(), next_viewers.end());
                    } else {
                        row.viewers.clear();
                    }
                } else if (const auto identity = roster.identity_of(row.key);
                           identity && peer_video_disabled(*identity)) {
                    row.camera = false;
                }
                next.emplace(row.key, row);
            }
            // A missing publication during the handoff must not end the focused tile
            // or unsubscribe the standby. Other roster fields continue to update.
            if (migration_notifications) {
                for (const auto& key : migration_notifications->peers)
                    if (const auto old = shown.find(key); old != shown.end())
                        next.try_emplace(key, old->second);
                for (const auto& key : migration_notifications->streams) {
                    const auto old = shown.find(key);
                    if (old == shown.end())
                        continue;
                    auto& row = next.try_emplace(key, old->second).first->second;
                    if (const auto identity = identity_from_key(key))
                        row.stream = stream_of(true, watched.contains(*identity));
                }
            }
            std::vector<std::string> left_keys;
            for (const auto& [key, old] : shown) {
                if (!next.contains(key)) {
                    if (const auto identity = identity_from_key(key)) {
                        applied_sounds.erase({*identity, media::Kind::Voice});
                        applied_sounds.erase({*identity, media::Kind::Screen});
                    }
                    if (announce && !old.self) {
                        notifications.insert(media::NotificationSound::ChannelLeave);
                        if (call::streaming(old.stream))
                            notifications.insert(media::NotificationSound::StreamEnd);
                    }
                    left_keys.push_back(key);
                }
            }
            struct UpdateEvent {
                ParticipantView row;
                bool remove_preview = false;
                bool notify_row = false;
                bool apply_sound = false;
            };
            std::vector<UpdateEvent> updates;
            for (const auto& [key, row] : next) {
                const auto old = shown.find(key);
                bool remove_preview = false;
                if (old == shown.end()) {
                    if (announce && !row.self)
                        notifications.insert(media::NotificationSound::ChannelJoin);
                } else {
                    if (call::streaming(row.stream) != call::streaming(old->second.stream)) {
                        if (!call::streaming(row.stream))
                            remove_preview = true;
                        notifications.insert(call::streaming(row.stream) ? media::NotificationSound::StreamStart
                                                                         : media::NotificationSound::StreamEnd);
                    } else if (!row.self && call::watched(row.stream) != call::watched(old->second.stream)) {
                        notifications.insert(call::watched(row.stream) ? media::NotificationSound::StreamJoin
                                                                       : media::NotificationSound::StreamLeave);
                    }
                }
                const bool notify_row = old == shown.end() || row != old->second;
                const bool apply_sound = !row.self && old == shown.end();
                if (remove_preview || notify_row || apply_sound)
                    updates.push_back(UpdateEvent{
                        .row = row,
                        .remove_preview = remove_preview,
                        .notify_row = notify_row,
                        .apply_sound = apply_sound,
                    });
            }
            if (was_sharing && context->sharing().active()) {
                for (const auto& key : next_viewers)
                    if (!viewers.contains(key))
                        notifications.insert(media::NotificationSound::StreamJoin);
                for (const auto& key : viewers)
                    if (!next_viewers.contains(key))
                        notifications.insert(media::NotificationSound::StreamLeave);
            }
            viewers = std::move(next_viewers);
            shown = std::move(next);
            if (migration_notifications)
                reconcile_notifications();

            const auto still_current = [&] { return active_attempt.load() == expected_active && !disconnected; };
            bool aborted = false;
            for (const auto& key : left_keys) {
                if (!still_current()) {
                    aborted = true;
                    break;
                }
                notify(callbacks.on_participant_left, key);
                if (!still_current()) {
                    aborted = true;
                    break;
                }
                notify(callbacks.media.on_frame_removed, media::Kind::Camera, key);
                if (!still_current()) {
                    aborted = true;
                    break;
                }
                notify(callbacks.media.on_frame_removed, media::Kind::Screen, key);
                if (!still_current()) {
                    aborted = true;
                    break;
                }
                notify(callbacks.media.on_frame_removed, media::Kind::Screen, "preview:" + key);
            }
            if (!aborted) {
                for (const auto& event : updates) {
                    if (!still_current()) {
                        aborted = true;
                        break;
                    }
                    if (event.remove_preview) {
                        notify(callbacks.media.on_frame_removed, media::Kind::Screen, "preview:" + event.row.key);
                        if (!still_current()) {
                            aborted = true;
                            break;
                        }
                    }
                    if (event.notify_row) {
                        notify(callbacks.on_participant_updated, event.row);
                        if (!still_current()) {
                            aborted = true;
                            break;
                        }
                    }
                    if (event.apply_sound)
                        sound(event.row.key);
                }
            }
            if (!aborted && announce_streams && in_room()) {
                for (const auto tone : notifications) {
                    if (!still_current() || !in_room())
                        break;
                    notification(tone);
                }
            }
            const bool reenter = std::exchange(report_pending, false);
            const bool next_announce = std::exchange(report_pending_announce, false);
            if (!reenter || disconnected)
                break;
            announce = next_announce;
        }
    }

    void Session::Impl::voice() {
        if (previous_client)
            previous_client->set_voice_mode(context->audio().local_voice_state().announced());
        if (client)
            client->set_voice_mode(context->audio().local_voice_state().announced());
        if (migration)
            migration->client->set_voice_mode(context->audio().local_voice_state().announced());
        report();
        speaking();
    }
    void Session::Impl::publish_screen(Client& target) {
        if (const auto codec = context->sharing().active_codec())
            target.publish_screen(context->sharing().capture(), *codec);
        else
            target.unpublish(livekit::SCREEN_SHARE);
        if (context->sharing().outgoing() == media::ScreenSharing::Outgoing::ScreenWithAudio)
            target.publish_screen_audio();
        else
            target.unpublish(livekit::SCREEN_SHARE_AUDIO);
    }
    void Session::Impl::sharing() {
        if (!client && !migration)
            return;
        // A running share can switch windows without leaving the call.
        previews.reset_capture();
        if (client)
            publish_screen(*client);
        if (previous_client) {
            if (!context->sharing().active())
                previous_client->unpublish(livekit::SCREEN_SHARE);
            if (context->sharing().outgoing() != media::ScreenSharing::Outgoing::ScreenWithAudio)
                previous_client->unpublish(livekit::SCREEN_SHARE_AUDIO);
        }
        if (migration) {
            publish_screen(*migration->client);
            maybe_commit_standby(migration->attempt);
        }
        if (!context->sharing().active())
            unpreview_if([this](const std::string& identity) { return identity == own_identity; });
        previews.refresh_local(own_sid, access, context->sharing());
        report();
    }
    void Session::Impl::publish_camera(Client& target) {
        if (context->camera().active())
            target.publish_camera(context->camera());
        else
            target.unpublish(livekit::CAMERA);
    }
    void Session::Impl::camera() {
        if (!client && !migration)
            return;
        if (client)
            publish_camera(*client);
        if (previous_client && !context->camera().active())
            previous_client->unpublish(livekit::CAMERA);
        if (migration) {
            publish_camera(*migration->client);
            maybe_commit_standby(migration->attempt);
        }
        report();
    }
    void Session::Impl::sound(const std::string& key) {
        // A retained row can precede its new SID. Install its preferences before selecting playout.
        const auto identity = shown.contains(key) ? identity_from_key(key) : roster.identity_of(key);
        if (!client || !identity || *identity == own_identity)
            return;
        const float master = context->audio().settings().master_volume;
        for (const auto kind : {media::Kind::Voice, media::Kind::Screen}) {
            const float volume = master * peer_sound.volume(key, kind);
            const bool muted = peer_sound.muted(key, kind);
            const auto [it, inserted] = applied_sounds.try_emplace({*identity, kind}, std::pair{volume, muted});
            if (!inserted && it->second.first == volume && it->second.second == muted)
                continue;
            it->second = {volume, muted};
            client->set_sound(*identity, kind, volume, muted);
        }
    }
    void Session::Impl::watch(const std::string& key, WatchChange change) {
        if (change == WatchChange::Unpin) {
            if (participant_key_from_identity(pinned_stream) == key)
                pinned_stream.clear();
            return;
        }
        auto identity = roster.identity_of(key);
        if (change == WatchChange::Leave) {
            if (auto prior = identity_from_key(key)) {
                rejoin_watches.erase(*prior);
                if (!identity && watched.contains(*prior))
                    identity = std::move(prior);
            }
        }
        if (state == State::Closed || !identity || *identity == own_identity)
            return;
        switch (change) {
            case WatchChange::Switch:
                rejoin_watches.clear();
                unwatch_if([&](const std::string& other) { return other != *identity && other != pinned_stream; });
                [[fallthrough]];
            case WatchChange::Add:
                rejoin_watches.erase(*identity);
                watched.insert(*identity);
                if (client)
                    client->watch(*identity, true);
                reconcile_standby_subscriptions();
                return report();
            case WatchChange::Pin:
                if (watched.contains(*identity))
                    pinned_stream = *identity;
                return;
            case WatchChange::Unpin:
                return;
            case WatchChange::Leave:
                if (pinned_stream == *identity)
                    pinned_stream.clear();
                watched.erase(*identity);
                if (client)
                    client->watch(*identity, false);
                reconcile_standby_subscriptions();
                return report();
        }
        LOG_ERROR() << "Session: unknown watch change " << static_cast<int>(change);
    }
    void Session::Impl::set_channel_media(handlers::ChannelMedia value) {
        channel_media = std::move(value);
        context->sharing().set_limits(static_cast<int>(channel_media.stream_max_height.value_or(0)),
                                      static_cast<int>(channel_media.stream_max_fps.value_or(0)));
        if (client)
            client->set_channel_media(channel_media);
        if (migration)
            migration->client->set_channel_media(channel_media);
    }
    void Session::Impl::unwatch_if(const std::function<bool(const std::string&)>& stop) {
        bool changed = false;
        std::erase_if(watched, [&](const std::string& identity) {
            if (!stop(identity))
                return false;
            if (pinned_stream == identity)
                pinned_stream.clear();
            if (client)
                client->watch(identity, false);
            changed = true;
            return true;
        });
        if (changed)
            reconcile_standby_subscriptions();
    }
    void Session::Impl::set_stream_preview(uint64_t owner, const std::string& key) {
        const auto change = previews.set_stream_preview(owner, key, client || migration, roster, context->sharing());
        if (!change.changed)
            return;
        if (client && !change.removed_remote.empty())
            client->preview(change.removed_remote, false);
        if (client && !change.added_remote.empty())
            client->preview(change.added_remote, true);
        reconcile_standby_subscriptions();
        previews.sync_viewers(roster, access, client != nullptr);
    }
    void Session::Impl::set_video_surface(uint64_t owner, const std::string& key) {
        auto requested = roster.identity_of(key);
        if (!requested)
            requested = identity_from_key(key);
        const auto identity = requested && *requested != own_identity ? *requested : std::string{};
        const auto old = video_surfaces.find(owner);
        if (old != video_surfaces.end()) {
            if (old->second == identity)
                return;
            const auto previous = old->second;
            video_surfaces.erase(old);
            if (std::ranges::none_of(video_surfaces, [&](const auto& entry) { return entry.second == previous; }) &&
                client)
                client->watch_video(previous, false);
        }
        if (identity.empty()) {
            reconcile_standby_subscriptions();
            return;
        }
        disconnected = false;
        const bool existing =
            std::ranges::any_of(video_surfaces, [&](const auto& entry) { return entry.second == identity; });
        video_surfaces.emplace(owner, identity);
        if (!existing && client)
            client->watch_video(identity, true);
        reconcile_standby_subscriptions();
    }
    void Session::Impl::set_peer_video_disabled(const std::string& key, bool disabled) {
        auto identity = roster.identity_of(key);
        if (!identity)
            identity = identity_from_key(key);
        if (state == State::Closed || !identity || identity->empty() || *identity == own_identity ||
            (self.id && identity_user_id(*identity) == self.id))
            return;

        {
            std::scoped_lock lock(view_mutex);
            const bool changed =
                disabled ? disabled_peer_videos.insert(*identity).second : disabled_peer_videos.erase(*identity) != 0;
            if (!changed)
                return;
        }

        if (client)
            client->set_camera_disabled(*identity, disabled);
        reconcile_standby_subscriptions();
        if (disabled)
            notify(callbacks.media.on_frame_removed, media::Kind::Camera, key);
        report();
        notify(callbacks.on_peer_video_changed, key, disabled);
    }
    bool Session::Impl::peer_video_disabled(const std::string& identity) const {
        std::scoped_lock lock(view_mutex);
        return disabled_peer_videos.contains(identity);
    }
    void Session::Impl::unpreview_if(const std::function<bool(const std::string&)>& stop) {
        const auto removed = previews.unpreview_if(stop);
        for (const auto& identity : removed)
            if (client && identity != own_identity)
                client->preview(identity, false);
        if (!removed.empty())
            reconcile_standby_subscriptions();
        previews.update_capture(context->sharing());
        previews.sync_viewers(roster, access, client != nullptr);
        for (const auto& identity : removed)
            notify(callbacks.media.on_frame_removed,
                   media::Kind::Screen,
                   "preview:" + participant_key_from_identity(identity));
    }
    void Session::Impl::decode_preview(const std::string& identity,
                                       const std::string& participant_sid,
                                       const std::string& jpeg) {
        previews.decode_preview(identity, participant_sid, jpeg, roster);
    }
    void Session::Impl::reconcile_streams() {
        const auto streaming = [this](const std::string& identity) {
            return roster.streaming(identity) ||
                   (migration_notifications &&
                    migration_notifications->streams.contains(participant_key_from_identity(identity)));
        };
        unwatch_if([this, &streaming](const std::string& identity) {
            if (streaming(identity))
                return false;
            // Unpublish can arrive before departure. Remember the old SID until the next publication.
            const auto prior = shown.find(participant_key_from_identity(identity));
            if (prior != shown.end() && call::watched(prior->second.stream))
                rejoin_watches.insert_or_assign(identity, prior->second.peer_id);
            return true;
        });
        std::erase_if(rejoin_watches, [this](const auto& pending) {
            const auto& [identity, previous_sid] = pending;
            if (!roster.streaming(identity))
                return false;
            if (roster.sid_of(identity) != previous_sid && watched.insert(identity).second && client)
                client->watch(identity, true);
            return true;
        });
        unpreview_if([this, &streaming](const std::string& identity) {
            return identity == own_identity ? !context->sharing().active() : !streaming(identity);
        });
    }
    void Session::Impl::speaking() {
        std::set<std::string> keys;
        if (in_room() || state == State::Suspended) {
            std::vector<std::string> voices;
            {
                const auto now = Clock::now();
                std::scoped_lock lock(voice_mutex);
                for (auto it = heard.begin(); it != heard.end();) {
                    if (now - it->second.voice <= media::kRemoteVoiceHold)
                        voices.push_back(it->first);
                    if (now - std::max(it->second.voice, it->second.screen) <= media::kRemoteVoiceHold)
                        ++it;
                    else
                        it = heard.erase(it);
                }
            }
            for (const auto& sid : voices) {
                if (const auto key = roster.key_of(sid); key && *key != self_key())
                    keys.insert(*key);
            }
            if (context->audio().speaking() && !self_key().empty())
                keys.insert(self_key());
        }
        std::vector<std::string> next(keys.begin(), keys.end());
        if (next != announced_speakers) {
            adaptive.speaking(next);
            announced_speakers = next;
            notify(callbacks.on_speaking_changed, std::move(next));
        }
    }
    void Session::Impl::prune_departed_voices() {
        std::scoped_lock lock(voice_mutex);
        std::erase_if(heard, [this](const auto& entry) { return !roster.participant(entry.first); });
        std::erase_if(rendered_screens,
                      [this](const auto& entry) { return !roster.streaming(entry.first) && !migration_notifications; });
    }
    void Session::Impl::forget_voices() {
        std::scoped_lock lock(voice_mutex);
        heard.clear();
        rendered_screens.clear();
    }

    void Session::Impl::monitor(uint64_t expected) {
        worker.schedule_after(client_config::kSpeakingInterval, [this, inbox = inbox, expected] {
            inbox->post([this, expected] {
                if (active_attempt != expected || state == State::Closed)
                    return;
                speaking();
                if (migration && migration->waiting_since)
                    maybe_commit_standby(migration->attempt);
                monitor(expected);
            });
        });
    }
    std::string Session::Impl::self_key() const {
        std::scoped_lock lock(view_mutex);
        return own_key;
    }

    void Session::Impl::stats(std::function<void(media::VoiceCallStats)> callback) {
        if (!client || !in_room()) {
            callback({});
            return;
        }
        client->take_stats(
            [this, inbox = inbox, expected = active_attempt.load(), expected_stats = stats_generation, callback](
                Client::Stats stats) {
                inbox->post([this, expected, expected_stats, callback, stats = std::move(stats)] {
                    if (active_attempt != expected || stats_generation != expected_stats || !in_room())
                        return;
                    const auto sampled_at = stats.collected_at.value_or(utils::MetricsClock::now());
                    auto result = call_stats.consume(std::move(stats), own_key, sampled_at);
                    {
                        std::scoped_lock lock(view_mutex);
                        screen_view = std::move(result.screens);
                    }
                    callback(result.voice);
                });
            });
    }

    Session::Session(utils::DelayedWorker& worker,
                     Callbacks callbacks,
                     RenderTap tap,
                     MediaFactory factory,
                     std::chrono::milliseconds standby_ready_timeout)
        : impl_(std::make_unique<Impl>(worker,
                                       std::move(callbacks),
                                       std::move(tap),
                                       std::move(factory),
                                       standby_ready_timeout)) {}
    Session::~Session() = default;
    MediaContext& Session::media() const { return *impl_->context; }
    PeerSound& Session::peer_sound() const { return impl_->peer_sound; }
    uint64_t Session::connect(const handlers::LiveKitToken& access, handlers::User self) {
        return impl_->connect(access, std::move(self));
    }
    uint64_t Session::migrate(const handlers::LiveKitToken& access, handlers::User self) {
        return impl_->migrate(access, std::move(self));
    }
    void Session::set_viewport(TileViewport viewport) {
        impl_->disconnected = false;
        impl_->adaptive.viewport(std::move(viewport));
    }
    void Session::set_focus(Focus focus) {
        impl_->disconnected = false;
        impl_->adaptive.focus(focus);
    }
    void Session::resume() {
        if (impl_->client)
            impl_->client->resume();
    }
    void Session::drop_transport() {
        // Keep the user's watches, audio settings and capture alive for the next join.
        impl_->active_attempt = ++impl_->attempt;
        impl_->cancel_standby();
        impl_->suspend();
        if (auto old = std::move(impl_->client))
            old->disconnect();
    }
    void Session::disconnect() { impl_->disconnect(); }
    bool Session::connected() const { return impl_->state == Impl::State::Ready; }
    std::string Session::self_key() const { return impl_->self_key(); }
    void Session::watch(const std::string& key, WatchChange change) { impl_->watch(key, change); }
    void Session::set_channel_media(handlers::ChannelMedia media) { impl_->set_channel_media(std::move(media)); }
    void Session::set_stream_preview(uint64_t owner, const std::string& key) { impl_->set_stream_preview(owner, key); }
    void Session::set_video_surface(uint64_t owner, const std::string& key) { impl_->set_video_surface(owner, key); }
    void Session::set_peer_video_disabled(const std::string& key, bool disabled) {
        impl_->set_peer_video_disabled(key, disabled);
    }
    void Session::set_activity_preview_sources(std::set<std::string> activities) {
        impl_->set_activity_preview_sources(std::move(activities));
    }
    void Session::submit_activity_video(const std::string& activity, const media::BgraVideoFrameView& frame) {
        impl_->previews.submit_activity_video(activity, frame);
    }
    void Session::submit_activity_preview(std::string activity, std::string jpeg) {
        impl_->previews.submit_activity_preview(std::move(activity), std::move(jpeg));
    }
    void Session::get_stats(std::function<void(media::VoiceCallStats)> callback) { impl_->stats(std::move(callback)); }
    media::ScreenStreamStats Session::screen_stats(const std::string& key) const {
        std::scoped_lock lock(impl_->view_mutex);
        const auto it = impl_->screen_view.find(key);
        return it == impl_->screen_view.end() ? media::ScreenStreamStats{} : it->second;
    }
} // namespace driscord::call
