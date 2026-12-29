#include "call/controller.hpp"
#include "call/detached_preview.hpp"
#include "call/peer_sound.hpp"
#include "call/session/roster.hpp"
#include "call/session/session.hpp"
#include "config.hpp"
#include "headless_audio.hpp"
#include "utils/delayed_worker.hpp"
#include "wait_helpers.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <future>
#include <gtest/gtest.h>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace driscord::media::detail {
    struct ScreenSharingTestAccess {
        static void start(ScreenSharing& sharing) {
            {
                std::scoped_lock lock(sharing.mutex_);
                sharing.state_.start(false, false);
            }
            sharing.notify_changed(SharingState::State::Live);
        }

        static void preview(ScreenSharing& sharing, const BgraVideoFrameView& frame) {
            sharing.callbacks_.on_preview(PreviewMode::Remote, frame);
        }
    };
} // namespace driscord::media::detail

namespace {
    using namespace driscord;
    using namespace std::chrono_literals;
    using test_util::discard_audio;

    media::LiveKitTrack stream_track(std::string track_sid,
                                     std::string participant_sid,
                                     std::string identity,
                                     livekit::TrackSource source) {
        livekit::TrackInfo info;
        info.set_sid(std::move(track_sid));
        info.set_source(source);
        return media::LiveKitTrack{std::move(participant_sid), std::move(identity), std::move(info)};
    }
    template<typename Function>
    auto on(utils::DelayedWorker& worker, Function function) {
        using Result = decltype(function());
        if constexpr (std::is_void_v<Result>) {
            worker.run_and_wait([&] { function(); });
        } else {
            std::optional<Result> result;
            worker.run_and_wait([&] { result.emplace(function()); });
            return std::move(*result);
        }
    }
    struct PortState {
        media::LiveKitPort::Callbacks callbacks;
        std::mutex mutex;
        std::vector<std::string> calls;
        std::atomic<size_t> sound_calls{0};
        std::atomic<bool> negotiated{false};
        std::set<livekit::TrackSource> negotiated_sources;
        std::set<std::string> pending_screen_switches;
        std::mutex tap_mutex;
        std::condition_variable tap_cv;
        bool closed = false;
        size_t in_flight_taps = 0;

        bool is_closed() {
            std::scoped_lock lock(tap_mutex);
            return closed;
        }
        void mark_closed() {
            std::scoped_lock lock(tap_mutex);
            closed = true;
        }
        void close_taps() {
            std::unique_lock lock(tap_mutex);
            closed = true;
            tap_cv.wait(lock, [&] { return in_flight_taps == 0; });
        }
        bool deliver_video(const media::LiveKitTrack& track, media::VideoFrameView frame) {
            {
                std::scoped_lock lock(tap_mutex);
                if (closed)
                    return false;
                ++in_flight_taps;
            }
            struct Guard {
                std::mutex& mutex;
                std::condition_variable& cv;
                size_t& count;
                ~Guard() {
                    std::scoped_lock lock(mutex);
                    if (--count == 0)
                        cv.notify_all();
                }
            } guard{tap_mutex, tap_cv, in_flight_taps};
            if (callbacks.on_video)
                callbacks.on_video(track, std::move(frame));
            return true;
        }
        bool deliver_audio(const media::LiveKitTrack& track, media::DecodedAudioFrameView frame) {
            {
                std::scoped_lock lock(tap_mutex);
                if (closed)
                    return false;
                ++in_flight_taps;
            }
            struct Guard {
                std::mutex& mutex;
                std::condition_variable& cv;
                size_t& count;
                ~Guard() {
                    std::scoped_lock lock(mutex);
                    if (--count == 0)
                        cv.notify_all();
                }
            } guard{tap_mutex, tap_cv, in_flight_taps};
            if (callbacks.on_audio)
                callbacks.on_audio(track, frame);
            return true;
        }
        void microphone_negotiated() {
            {
                std::scoped_lock lock(mutex);
                negotiated_sources.insert(livekit::MICROPHONE);
            }
            negotiated = true;
            callbacks.on_connection_state(media::MediaConnectionState::Connected);
        }
        void negotiate_sources(std::set<livekit::TrackSource> sources) {
            {
                std::scoped_lock lock(mutex);
                negotiated_sources = std::move(sources);
            }
            negotiated = true;
            callbacks.on_connection_state(media::MediaConnectionState::Connected);
        }
        media::LiveKitPort::Stats stats;
        void complete_join(const livekit::JoinResponse& join) {
            callbacks.on_joined(join);
            if (callbacks.on_ready)
                callbacks.on_ready();
        }
        void record(std::string value) {
            std::scoped_lock lock(mutex);
            calls.push_back(std::move(value));
        }
        void set_pending_screen_switch(std::string identity, bool pending) {
            std::scoped_lock lock(mutex);
            if (pending)
                pending_screen_switches.insert(std::move(identity));
            else
                pending_screen_switches.erase(identity);
        }
        bool saw(const std::string& value) {
            std::scoped_lock lock(mutex);
            return std::ranges::find(calls, value) != calls.end();
        }
        size_t count(const std::string& value) {
            std::scoped_lock lock(mutex);
            return std::ranges::count(calls, value);
        }
    };
    class Port final : public media::LiveKitPort {
    public:
        explicit Port(std::shared_ptr<PortState> state)
            : state(std::move(state)) {}
        ~Port() override { state->close_taps(); }
        std::shared_ptr<PortState> state;
        void connect(std::string url, std::string) override {
            if (!state->is_closed())
                state->record(url);
        }
        void disconnect() override {
            state->mark_closed();
            state->record("disconnect");
        }
        void set_playback(Playback value) override {
            if (!state->is_closed()) {
                state->record(value == Playback::Active ? "playback-unmuted" : "playback-muted");
                if (value == Playback::StandbyFullIce)
                    state->record("retry-all-interfaces");
            }
        }
        Playback standby_playback() const override { return Playback::StandbyIPv4; }
        bool ready_for_handoff(const std::set<livekit::TrackSource>& required) const override {
            if (state->is_closed())
                return false;
            state->record("check-handoff");
            if (!state->negotiated)
                return false;
            std::scoped_lock lock(state->mutex);
            return std::ranges::includes(state->negotiated_sources, required);
        }
        bool has_pending_screen_switch(std::string_view identity) const override {
            if (state->is_closed())
                return false;
            state->record("check-pending-switch:" + std::string(identity));
            std::scoped_lock lock(state->mutex);
            return state->pending_screen_switches.contains(std::string(identity));
        }
        void resume() override {
            if (!state->is_closed())
                state->record("resume");
        }
        void publish_microphone() override {
            if (!state->is_closed())
                state->record("microphone");
        }
        void publish_screen(const media::ScreenCapture&, media::VideoCodec) override {
            if (state->is_closed())
                return;
            state->record("publish-screen");
            state->negotiated = false;
        }
        void publish_camera(const media::CameraCapture&, media::PublicationProfile profile) override {
            if (state->is_closed())
                return;
            state->record(profile == media::PublicationProfile::ScreenPreview ? "publish-screen-preview"
                                                                              : "publish-camera");
            state->negotiated = false;
        }
        void publish_screen_audio() override {
            if (state->is_closed())
                return;
            state->record("publish-screen-audio");
            state->negotiated = false;
        }
        void unpublish(livekit::TrackSource source) override {
            if (state->is_closed())
                return;
            state->record("unpublish:" + std::to_string(static_cast<int>(source)));
            std::scoped_lock lock(state->mutex);
            state->negotiated_sources.erase(source);
        }
        void set_voice_mode(handlers::VoiceMode mode) override {
            if (!state->is_closed())
                state->record(std::string(handlers::to_string(mode)));
        }
        void set_audio_processing(media::AudioProcessingSettings) override {}
        void set_channel_media(handlers::ChannelMedia media) override {
            if (!state->is_closed())
                state->record("media:" + std::to_string(media.voice_bitrate) + ":" +
                              std::to_string(media.stream_audio_bitrate));
        }
        void set_video_bitrate_mode(media::VideoBitrateMode mode) override {
            if (!state->is_closed())
                state->record(mode == media::VideoBitrateMode::Static ? "static" : "adaptive");
        }
        void set_avoid_hybrid_tile(bool avoid) override {
            if (!state->is_closed())
                state->record(avoid ? "avoid-hybrid-tile:1" : "avoid-hybrid-tile:0");
        }
        void watch(std::string identity, bool on) override {
            if (!state->is_closed())
                state->record(identity + (on ? ":watch" : ":unwatch"));
        }
        void watch_video(std::string identity, bool on) override {
            if (!state->is_closed())
                state->record(identity + (on ? ":video" : ":unvideo"));
        }
        void set_camera_disabled(std::string identity, bool disabled) override {
            if (!state->is_closed())
                state->record(identity + (disabled ? ":camera-disabled" : ":camera-enabled"));
        }
        void preview(std::string identity, bool on) override {
            if (!state->is_closed())
                state->record(identity + (on ? ":preview" : ":unpreview"));
        }
        void submit_preview(std::string) override {}
        void submit_preview_snapshot(std::string jpeg) override { state->record("snapshot:" + jpeg); }
        void activity_preview(std::string identity, std::string activity, bool enabled) override {
            if (!state->is_closed())
                state->record(identity + ":activity:" + activity + (enabled ? ":preview" : ":unpreview"));
        }
        void set_activity_preview_sources(std::set<std::string> activities) override {
            if (state->is_closed())
                return;
            for (const auto& activity : activities) state->record("activity:" + activity);
        }
        void submit_activity_preview(std::string activity, std::string jpeg) override {
            if (!state->is_closed())
                state->record("activity-frame:" + activity + ":" + jpeg);
        }
        void update_track_settings(livekit::UpdateTrackSettings settings) override {
            if (!state->is_closed())
                state->record("settings:" + settings.track_sids(0) + ":" + std::to_string(settings.priority()) + ":" +
                              std::to_string(settings.width()) + ":" + std::to_string(settings.height()) + ":" +
                              std::to_string(settings.disabled()));
        }
        void set_sound(std::string identity, media::Kind kind, float, bool muted) override {
            if (state->is_closed())
                return;
            ++state->sound_calls;
            if (muted)
                state->record(identity + (kind == media::Kind::Voice ? ":mute-voice" : ":mute-screen"));
        }
        void take_stats(std::function<void(Stats)> callback) override {
            if (state->is_closed()) {
                callback({});
                return;
            }
            Stats snapshot;
            {
                std::scoped_lock lock(state->mutex);
                snapshot = state->stats;
            }
            callback(std::move(snapshot));
        }
    };

    TEST(PreviewVideo, FiltersTracksAndDiscardsQueuedAndLateCallbacksAfterReplacement) {
        MediaContext media({}, discard_audio);
        utils::DelayedWorker worker;
        std::vector<std::shared_ptr<PortState>> ports;
        int frames = 0;
        int closed = 0;
        call::PreviewVideo video(
            media.runtime(),
            [&](auto&, auto callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                ports.push_back(state);
                return std::make_unique<Port>(state);
            },
            worker);
        const auto connect = [&] {
            return video.connect({.url = "ws://preview", .token = "token"},
                                 "42",
                                 {.on_frame = [&](auto) { ++frames; }, .on_closed = [&] { ++closed; }});
        };
        ASSERT_TRUE(on(worker, connect));
        auto first = ports.front();
        EXPECT_TRUE(first->saw("ws://preview"));
        const auto camera = stream_track("camera", "peer", "42", livekit::CAMERA);
        first->callbacks.on_video(stream_track("screen", "peer", "42", livekit::SCREEN_SHARE), {});
        first->callbacks.on_video(stream_track("camera", "peer", "43", livekit::CAMERA), {});
        first->callbacks.on_video(camera, {});
        on(worker, [] {});
        EXPECT_EQ(frames, 1);

        ASSERT_TRUE(on(worker, [&] {
            first->callbacks.on_video(camera, {});
            first->callbacks.on_closed(std::nullopt);
            return connect();
        }));
        first->callbacks.on_video(camera, {});
        first->callbacks.on_closed(std::nullopt);
        on(worker, [] {});
        EXPECT_TRUE(first->saw("disconnect"));
        EXPECT_EQ(frames, 1);
        EXPECT_EQ(closed, 0);
        ports.back()->callbacks.on_video(camera, {});
        ports.back()->callbacks.on_closed(std::nullopt);
        on(worker, [] {});
        EXPECT_EQ(frames, 2);
        EXPECT_EQ(closed, 1);
    }

    TEST(DetachedPreviews, OwnersShareSourcesAndOtherSourcesKeepIndependentTokensAndConnections) {
        MediaContext media({}, discard_audio);
        std::mutex mutex;
        std::map<int64_t, uint64_t> requests;
        std::vector<std::shared_ptr<PortState>> ports;
        call::DetachedPreviews previews(
            media.runtime(),
            {.on_token_needed =
                 [&](uint64_t request, auto target) {
                     std::scoped_lock lock(mutex);
                     requests.emplace(target.user.value, request);
                 },
             .on_frame = {},
             .on_frame_removed = {},
             .decode_preview = {}},
            [&](auto&, auto callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                std::scoped_lock lock(mutex);
                ports.push_back(state);
                return std::make_unique<Port>(state);
            },
            1s);
        const call::DetachedPreviewTarget first{{1}, {2}, {42}, {"PA_first"}};
        const call::DetachedPreviewTarget second{{1}, {3}, {43}, {"PA_second"}};
        previews.set_target(1, first);
        previews.set_target(2, first);
        previews.set_target(3, second);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return requests.size() == 2;
            },
            3s));
        {
            std::scoped_lock lock(mutex);
            EXPECT_NE(requests.at(42), requests.at(43));
            previews.provide_token(requests.at(42), handlers::LiveKitToken{.url = "ws://42", .token = "token"});
            previews.provide_token(requests.at(43), handlers::LiveKitToken{.url = "ws://43", .token = "token"});
        }
        const auto port_for = [&](const std::string& url) {
            std::scoped_lock lock(mutex);
            for (const auto& state : ports)
                if (state->saw(url))
                    return state;
            return std::shared_ptr<PortState>{};
        };
        ASSERT_TRUE(test_util::wait_until([&] { return port_for("ws://42") && port_for("ws://43"); }, 3s));
        auto a = port_for("ws://42"), b = port_for("ws://43");
        const auto joined = [](const auto& target) {
            livekit::JoinResponse join;
            join.mutable_participant()->set_identity("preview:" + target.peer.value +
                                                     ":0123456789abcdef0123456789abcdef");
            auto* source = join.add_other_participants();
            source->set_identity(std::to_string(target.user.value));
            source->set_sid(target.peer.value);
            source->set_state(livekit::ParticipantInfo::ACTIVE);
            source->add_tracks()->set_source(livekit::SCREEN_SHARE);
            return join;
        };
        a->callbacks.on_joined(joined(first));
        b->callbacks.on_joined(joined(second));
        ASSERT_TRUE(test_util::wait_until([&] { return a->saw("42:preview") && b->saw("43:preview"); }, 3s));
        previews.set_target(1, std::nullopt);
        previews.set_target(0, first);
        previews.stop(0);
        previews.set_target(2, first);
        EXPECT_FALSE(a->saw("42:unpreview"));
        previews.set_target(2, std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return a->saw("42:unpreview"); }, 3s));
        EXPECT_FALSE(a->saw("disconnect"));
        EXPECT_FALSE(b->saw("43:unpreview"));
        previews.set_target(4, first);
        ASSERT_TRUE(test_util::wait_until([&] { return a->count("42:preview") == 2; }, 3s));
        {
            std::scoped_lock lock(mutex);
            EXPECT_EQ(ports.size(), 4U);
            EXPECT_EQ(requests.size(), 2U);
        }
        previews.set_target(4, std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return a->saw("disconnect"); }, 4s));
        EXPECT_FALSE(b->saw("disconnect"));
        previews.stop(3);
        ASSERT_TRUE(test_util::wait_until([&] { return b->saw("disconnect"); }, 3s));
    }

    TEST(DetachedPreviews, DepartingActivityProducerCannotClearItsLiveReplacementSink) {
        MediaContext media({}, discard_audio);
        std::mutex mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<unsigned> requested{0}, frames{0}, removed{0};
        call::DetachedPreviews* previews_ptr = nullptr;
        call::DetachedPreviews previews(
            media.runtime(),
            {.on_token_needed =
                 [&](uint64_t request, auto target) {
                     ++requested;
                     previews_ptr->provide_token(
                         request,
                         handlers::LiveKitToken{.url = "ws://" + target.peer.value, .token = "token"});
                 },
             .on_frame =
                 [&](auto, const auto& sink, const auto&) {
                     EXPECT_EQ(sink, "preview:activity:shared");
                     ++frames;
                 },
             .on_frame_removed = [&](auto, const auto&) { ++removed; },
             .decode_preview = [](std::string_view) -> std::optional<media::BgraVideoFrameView> {
                 auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, 7);
                 return media::BgraVideoFrameView{.data = pixels->data(),
                                                  .stride = 16 * 4,
                                                  .width = 16,
                                                  .height = 9,
                                                  .keep_alive = pixels};
             }},
            [&](auto&, auto callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                std::scoped_lock lock(mutex);
                ports.push_back(state);
                return std::make_unique<Port>(state);
            });
        previews_ptr = &previews;
        const call::DetachedPreviewTarget first{{1}, {2}, {42}, {"PA_first"}, "shared"};
        const call::DetachedPreviewTarget second{{1}, {2}, {43}, {"PA_second"}, "shared"};
        previews.set_target(1, first);
        previews.set_target(2, second);
        const auto port_for = [&](const std::string& url) {
            std::scoped_lock lock(mutex);
            for (const auto& state : ports)
                if (state->saw(url))
                    return state;
            return std::shared_ptr<PortState>{};
        };
        ASSERT_TRUE(test_util::wait_until([&] { return port_for("ws://PA_first") && port_for("ws://PA_second"); }, 3s));
        auto a = port_for("ws://PA_first"), b = port_for("ws://PA_second");
        const auto joined = [](const auto& target) {
            livekit::JoinResponse join;
            join.mutable_participant()->set_identity("preview:" + target.peer.value +
                                                     ":0123456789abcdef0123456789abcdef:" + target.activity);
            auto* source = join.add_other_participants();
            source->set_identity(std::to_string(target.user.value));
            source->set_sid(target.peer.value);
            source->set_state(livekit::ParticipantInfo::ACTIVE);
            return join;
        };
        a->callbacks.on_joined(joined(first));
        b->callbacks.on_joined(joined(second));
        ASSERT_TRUE(test_util::wait_until(
            [&] { return a->saw("42:activity:shared:preview") && b->saw("43:activity:shared:preview"); },
            3s));
        a->callbacks.on_activity_preview_frame("42", "PA_first", "shared", "jpeg");
        b->callbacks.on_activity_preview_frame("43", "PA_second", "shared", "jpeg");
        ASSERT_TRUE(test_util::wait_until([&] { return frames == 2; }, 3s));
        previews.stop(1);
        ASSERT_TRUE(test_util::wait_until([&] { return a->saw("disconnect"); }, 3s));
        // The next request is a pool-worker barrier after the old producer's removal.
        previews.set_target(3, call::DetachedPreviewTarget{{1}, {2}, {44}, {"PA_third"}, "other"});
        ASSERT_TRUE(test_util::wait_until([&] { return requested >= 3; }, 3s));
        EXPECT_EQ(removed.load(), 0U);
        EXPECT_FALSE(b->saw("disconnect"));
        previews.stop(2);
        ASSERT_TRUE(test_util::wait_until([&] { return b->saw("disconnect"); }, 3s));
        previews.set_target(4, call::DetachedPreviewTarget{{1}, {2}, {45}, {"PA_fourth"}, "other2"});
        ASSERT_TRUE(test_util::wait_until([&] { return requested >= 4; }, 3s));
        EXPECT_EQ(removed.load(), 1U);
    }

    TEST(DetachedPreview, SameStreamRehoverReusesTheConnectionAndCachedFrame) {
        MediaContext media({}, discard_audio);
        std::atomic<uint64_t> requested{0};
        std::atomic<unsigned> created{0}, delivered{0}, decodes{0}, removed{0};
        auto port = std::make_shared<PortState>();
        call::DetachedPreview preview(
            media.runtime(),
            {.on_token_needed = [&](uint64_t request, auto) { requested.store(request); },
             .on_frame =
                 [&](auto, const auto& key, const auto&) {
                     EXPECT_EQ(key, "preview:PA_source");
                     ++delivered;
                 },
             .on_frame_removed = [&](auto, const auto&) { ++removed; },
             .decode_preview = [&](std::string_view) -> std::optional<media::BgraVideoFrameView> {
                 ++decodes;
                 auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, 7);
                 return media::BgraVideoFrameView{.data = pixels->data(),
                                                  .stride = 16 * 4,
                                                  .width = 16,
                                                  .height = 9,
                                                  .keep_alive = pixels};
             }},
            [&](auto&, auto callbacks) {
                ++created;
                auto state = created == 1 ? port : std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                return std::make_unique<Port>(state);
            });
        const call::DetachedPreviewTarget target{{1}, {2}, {42}, {"PA_source"}};
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested.load() == 1; }, 3s));
        preview.provide_token(1, handlers::LiveKitToken{.url = "ws://preview", .token = "token"});
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("ws://preview"); }, 3s));
        livekit::JoinResponse joined;
        joined.mutable_participant()->set_identity("preview:PA_source:0123456789abcdef0123456789abcdef");
        auto* source = joined.add_other_participants();
        source->set_identity("42");
        source->set_sid("PA_source");
        source->set_state(livekit::ParticipantInfo::ACTIVE);
        source->set_version(1);
        source->add_tracks()->set_source(livekit::SCREEN_SHARE);
        port->callbacks.on_joined(joined);
        ASSERT_TRUE(test_util::wait_until([&] { return port->count("42:preview") == 1; }, 3s));
        port->callbacks.on_preview_frame("42", "PA_source", "first");
        ASSERT_TRUE(test_util::wait_until([&] { return delivered.load() == 1; }, 3s));

        preview.set_target(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return port->count("42:unpreview") == 1; }, 3s));
        EXPECT_FALSE(port->saw("disconnect"));
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return delivered.load() == 2 && port->count("42:preview") == 2; }, 3s));
        EXPECT_EQ(port->count("42:preview"), 2U);
        EXPECT_EQ(requested.load(), 1U);
        EXPECT_EQ(created.load(), 2U);
        EXPECT_EQ(decodes.load(), 1U);
        EXPECT_EQ(removed.load(), 0U);
        EXPECT_FALSE(port->saw("microphone"));
        EXPECT_FALSE(port->saw("42:watch"));
        preview.set_target(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return port->count("42:unpreview") == 2; }, 3s));
        const auto old_callbacks = port->callbacks;
        preview.stop();
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("disconnect") && removed.load() == 1; }, 3s));
        old_callbacks.on_preview_frame("42", "PA_source", "late");
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested.load() == 2; }, 3s));
        EXPECT_EQ(delivered.load(), 2U);
        EXPECT_EQ(decodes.load(), 1U);
    }

    TEST(DetachedPreview, ReceivesOnlyBoundVideoRoomCameraFrames) {
        MediaContext media({}, discard_audio);
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<unsigned> frames{0};
        std::atomic<unsigned> snapshots{0};
        call::DetachedPreview* preview_ptr = nullptr;
        call::DetachedPreview preview(
            media.runtime(),
            {.on_token_needed =
                 [&](uint64_t request, auto) {
                     preview_ptr->provide_token(request,
                                                handlers::LiveKitToken{.url = "ws://preview", .token = "token"});
                 },
             .on_frame =
                 [&](auto, const auto& key, const media::VideoFrameView& frame) {
                     EXPECT_EQ(key, "preview:PA_source");
                     EXPECT_TRUE(std::holds_alternative<media::BgraVideoFrameView>(frame));
                     ++frames;
                 },
             .decode_preview = [&](std::string_view) -> std::optional<media::BgraVideoFrameView> {
                 ++snapshots;
                 auto bgra = std::make_shared<std::vector<uint8_t>>(4, 7);
                 return media::BgraVideoFrameView{.data = bgra->data(),
                                                  .stride = 4,
                                                  .width = 1,
                                                  .height = 1,
                                                  .keep_alive = bgra};
             }},
            [&](auto&, auto callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                {
                    std::scoped_lock lock(ports_mutex);
                    ports.push_back(state);
                }
                return std::make_unique<Port>(state);
            });
        preview_ptr = &preview;
        const auto port_at = [&](size_t index) {
            std::scoped_lock lock(ports_mutex);
            return index < ports.size() ? ports[index] : std::shared_ptr<PortState>{};
        };
        preview.set_target(call::DetachedPreviewTarget{{1}, {2}, {42}, {"PA_source"}});
        ASSERT_TRUE(test_util::wait_until([&] { return bool(port_at(0)); }, 3s));
        auto control = port_at(0);
        livekit::JoinResponse joined;
        joined.mutable_participant()->set_identity("preview:PA_source:0123456789abcdef0123456789abcdef");
        auto* source = joined.add_other_participants();
        source->set_identity("42");
        source->set_sid("PA_source");
        source->set_state(livekit::ParticipantInfo::ACTIVE);
        source->add_tracks()->set_source(livekit::SCREEN_SHARE);
        control->callbacks.on_joined(joined);
        ASSERT_TRUE(test_util::wait_until([&] { return bool(port_at(1)); }, 3s));
        auto video = port_at(1);
        EXPECT_TRUE(video->saw("ws://preview/preview-video"));
        control->callbacks.on_preview_frame("42", "PA_source", "snapshot");
        ASSERT_TRUE(test_util::wait_until([&] { return frames == 1; }, 3s));
        auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, 7);
        media::BgraVideoFrameView frame{.data = pixels->data(),
                                        .stride = 16 * 4,
                                        .width = 16,
                                        .height = 9,
                                        .keep_alive = pixels};
        video->callbacks.on_video(stream_track("TR_camera", "PA_other", "43", livekit::CAMERA), frame);
        video->callbacks.on_video(stream_track("TR_screen", "PA_other", "42", livekit::SCREEN_SHARE), frame);
        video->callbacks.on_video(stream_track("TR_camera", "PA_video", "42", livekit::CAMERA), frame);
        ASSERT_TRUE(test_util::wait_until([&] { return frames == 2; }, 3s));
        control->callbacks.on_preview_frame("42", "PA_source", "late");
        preview.stop();
        ASSERT_TRUE(test_util::wait_until([&] { return video->saw("disconnect"); }, 3s));
        video->callbacks.on_video(stream_track("TR_camera", "PA_video", "42", livekit::CAMERA), frame);
        EXPECT_EQ(snapshots, 1U);
        EXPECT_EQ(frames, 2U);
    }

    TEST(DetachedPreview, ActivityNeedsNoScreenAndKeepsItsSourceAndCachedFrameSeparate) {
        MediaContext media({}, discard_audio);
        std::atomic<uint64_t> requested{0};
        std::atomic<unsigned> delivered{0}, decodes{0}, removed{0};
        auto port = std::make_shared<PortState>();
        call::DetachedPreview preview(
            media.runtime(),
            {.on_token_needed =
                 [&](uint64_t request, auto target) {
                     EXPECT_EQ(target.activity, "activity_a");
                     requested = request;
                 },
             .on_frame =
                 [&](auto, const auto& key, const auto&) {
                     EXPECT_EQ(key, "preview:activity:activity_a");
                     ++delivered;
                 },
             .on_frame_removed = [&](auto, const auto&) { ++removed; },
             .decode_preview = [&](std::string_view) -> std::optional<media::BgraVideoFrameView> {
                 ++decodes;
                 auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, 7);
                 return media::BgraVideoFrameView{.data = pixels->data(),
                                                  .stride = 16 * 4,
                                                  .width = 16,
                                                  .height = 9,
                                                  .keep_alive = pixels};
             }},
            [&](auto&, auto callbacks) {
                auto state = port->callbacks.on_joined ? std::make_shared<PortState>() : port;
                state->callbacks = std::move(callbacks);
                return std::make_unique<Port>(state);
            });
        const call::DetachedPreviewTarget target{{1}, {2}, {42}, {"PA_source"}, "activity_a"};
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested == 1; }, 3s));
        preview.provide_token(1, handlers::LiveKitToken{.url = "ws://preview", .token = "token"});
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("ws://preview"); }, 3s));
        livekit::JoinResponse joined;
        joined.mutable_participant()->set_identity("preview:PA_source:0123456789abcdef0123456789abcdef:activity_a");
        auto* source = joined.add_other_participants();
        source->set_identity("42");
        source->set_sid("PA_source");
        source->set_state(livekit::ParticipantInfo::ACTIVE);
        port->callbacks.on_joined(joined);
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("42:activity:activity_a:preview"); }, 3s));
        EXPECT_FALSE(port->callbacks.on_preview_frame);
        port->callbacks.on_activity_preview_frame("42", "PA_source", "activity_b", "wrong source");
        port->callbacks.on_activity_preview_frame("42", "PA_old", "activity_a", "wrong SID");
        port->callbacks.on_activity_preview_frame("43", "PA_source", "activity_a", "wrong identity");
        port->callbacks.on_activity_preview_frame("42", "PA_source", "activity_a", "frame");
        ASSERT_TRUE(test_util::wait_until([&] { return delivered == 1; }, 3s));
        EXPECT_EQ(decodes, 1U);
        preview.set_target(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("42:activity:activity_a:unpreview"); }, 3s));
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return delivered == 2; }, 3s));
        EXPECT_EQ(decodes, 1U);
        EXPECT_EQ(requested, 1U);
        EXPECT_FALSE(port->saw("42:preview"));
        EXPECT_FALSE(port->saw("microphone"));
        const auto stale = port->callbacks;
        preview.stop();
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("disconnect"); }, 3s));
        stale.on_activity_preview_frame("42", "PA_source", "activity_a", "late");
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested == 2; }, 3s));
        EXPECT_EQ(delivered, 2U);
        EXPECT_EQ(decodes, 1U);
        EXPECT_EQ(removed, 1U);
    }

    TEST(DetachedPreview, AnIdleConnectionExpiresAndRequestsANewToken) {
        constexpr auto idle_timeout = 1s;
        MediaContext media({}, discard_audio);
        std::atomic<uint64_t> requested{0};
        auto port = std::make_shared<PortState>();
        call::DetachedPreview preview(
            media.runtime(),
            {.on_token_needed = [&](uint64_t request, auto) { requested.store(request); },
             .on_frame = {},
             .on_frame_removed = {},
             .decode_preview = {}},
            [&](auto&, auto callbacks) {
                auto state = port->callbacks.on_joined ? std::make_shared<PortState>() : port;
                state->callbacks = std::move(callbacks);
                return std::make_unique<Port>(state);
            },
            idle_timeout);
        const call::DetachedPreviewTarget target{{1}, {2}, {42}, {"PA_source"}};
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested.load() == 1; }, 3s));
        preview.provide_token(1, handlers::LiveKitToken{.url = "ws://preview", .token = "token"});
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("ws://preview"); }, 3s));
        livekit::JoinResponse joined;
        joined.mutable_participant()->set_identity("preview:PA_source:0123456789abcdef0123456789abcdef");
        auto* source = joined.add_other_participants();
        source->set_identity("42");
        source->set_sid("PA_source");
        source->set_state(livekit::ParticipantInfo::ACTIVE);
        source->add_tracks()->set_source(livekit::SCREEN_SHARE);
        port->callbacks.on_joined(joined);
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("42:preview"); }, 3s));
        preview.set_target(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("42:unpreview"); }, 3s));
        EXPECT_FALSE(port->saw("disconnect"));
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("disconnect"); }, idle_timeout + 3s));
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested.load() == 2; }, 3s));
        EXPECT_EQ(port->count("42:preview"), 1U);
    }

    TEST(DetachedPreview, AuthenticatedSourceGenerationCancellationAndParkedSourceReplacement) {
        MediaContext media({}, discard_audio);
        std::atomic<uint64_t> requested{0};
        std::atomic<unsigned> delivered{0}, removed{0}, decodes{0};
        std::atomic<bool> late_decoded{false};
        std::promise<void> pending;
        auto release = pending.get_future().share();
        auto first = std::make_shared<PortState>();
        auto second = std::make_shared<PortState>();
        unsigned created = 0;
        call::DetachedPreview preview(
            media.runtime(),
            {.on_token_needed =
                 [&](uint64_t request, call::DetachedPreviewTarget target) {
                     EXPECT_EQ(target.user.value, 42);
                     requested.store(request);
                 },
             .on_frame =
                 [&](media::Kind kind, const std::string& key, const media::VideoFrameView& frame) {
                     EXPECT_EQ(kind, media::Kind::Screen);
                     EXPECT_EQ(key, "preview:PA_source");
                     const auto& bgra = std::get<media::BgraVideoFrameView>(frame);
                     EXPECT_TRUE(bgra.keep_alive);
                     EXPECT_EQ(bgra.width, 640);
                     ++delivered;
                 },
             .on_frame_removed = [&](auto, const auto&) { ++removed; },
             .decode_preview = [&](std::string_view bytes) -> std::optional<media::BgraVideoFrameView> {
                 ++decodes;
                 if (bytes == "late")
                     late_decoded = true;
                 if (bytes == "pending")
                     release.wait();
                 auto pixels = std::make_shared<std::vector<uint8_t>>(640 * 360 * 4, 7);
                 return media::BgraVideoFrameView{.data = pixels->data(),
                                                  .stride = 640 * 4,
                                                  .width = 640,
                                                  .height = 360,
                                                  .keep_alive = pixels};
             }},
            [&](auto&, auto callbacks) {
                auto state = created == 0 ? first : created == 2 ? second : std::make_shared<PortState>();
                ++created;
                state->callbacks = std::move(callbacks);
                return std::make_unique<Port>(state);
            });
        const std::shared_ptr<void> unblock(nullptr, [&](void*) {
            if (release.wait_for(0ms) != std::future_status::ready)
                pending.set_value();
        });
        const call::DetachedPreviewTarget target{{1}, {2}, {42}, {"PA_source"}};
        auto joined = [] {
            livekit::JoinResponse response;
            response.mutable_participant()->set_identity("preview:PA_source:0123456789abcdef0123456789abcdef");
            auto* source = response.add_other_participants();
            source->set_identity("42");
            source->set_sid("PA_source");
            source->set_state(livekit::ParticipantInfo::ACTIVE);
            source->set_version(2);
            source->add_tracks()->set_source(livekit::SCREEN_SHARE);
            return response;
        }();
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested.load() == 1; }, 3s));
        preview.set_target(std::nullopt);
        preview.provide_token(1, handlers::LiveKitToken{.url = "ws://stale", .token = "token"});
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested.load() == 2; }, 3s));
        EXPECT_FALSE(first->saw("ws://stale"));
        preview.provide_token(2, handlers::LiveKitToken{.url = "ws://first", .token = "token"});
        ASSERT_TRUE(test_util::wait_until([&] { return first->saw("ws://first"); }, 3s));
        first->callbacks.on_joined(joined);
        ASSERT_TRUE(test_util::wait_until([&] { return first->saw("42:preview"); }, 3s));
        first->callbacks.on_preview_frame("43", "PA_other", "other");
        first->callbacks.on_preview_frame("42", "PA_old", "wrong SID");
        first->callbacks.on_preview_frame("42", "PA_source", "first");
        ASSERT_TRUE(test_util::wait_until([&] { return delivered.load() == 1; }, 3s));
        EXPECT_EQ(decodes.load(), 1U);
        first->callbacks.on_preview_frame("42", "PA_source", "pending");
        ASSERT_TRUE(test_util::wait_until([&] { return decodes.load() == 2; }, 3s));
        preview.set_target(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return first->saw("42:unpreview"); }, 3s));
        EXPECT_FALSE(first->saw("disconnect"));
        EXPECT_EQ(removed.load(), 0U);
        first->callbacks.on_closed(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return first->saw("disconnect") && removed.load() == 1; }, 3s));
        pending.set_value();
        preview.set_target(target);
        ASSERT_TRUE(test_util::wait_until([&] { return requested.load() == 3; }, 3s));
        preview.provide_token(3, handlers::LiveKitToken{.url = "ws://next", .token = "token"});
        ASSERT_TRUE(test_util::wait_until([&] { return second->saw("ws://next"); }, 3s));
        second->callbacks.on_joined(joined);
        ASSERT_TRUE(test_util::wait_until([&] { return second->saw("42:preview"); }, 3s));
        first->callbacks.on_preview_frame("42", "PA_source", "late");
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                second->callbacks.on_preview_frame("42", "PA_source", "new");
                return delivered.load() >= 2;
            },
            3s));
        EXPECT_FALSE(late_decoded.load());
        EXPECT_FALSE(first->saw("microphone"));
        EXPECT_FALSE(first->saw("42:watch"));
        preview.set_target(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return second->saw("42:unpreview"); }, 3s));
        livekit::ParticipantUpdate update;
        auto* stopped = update.add_participants();
        *stopped = joined.other_participants(0);
        stopped->clear_tracks();
        stopped->set_version(1);
        second->callbacks.on_participants(update);
        *stopped = joined.other_participants(0);
        stopped->set_version(3);
        stopped->set_sid("PA_replacement");
        second->callbacks.on_participants(update);
        ASSERT_TRUE(test_util::wait_until([&] { return removed.load() == 2; }, 3s));
        EXPECT_TRUE(second->saw("disconnect"));
    }

    TEST(CallSession, PinnedBroadcastSurvivesSwitchAndRejoinButUnpinLeavesPlaybackToNormalWatchIntent) {
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session session(worker, {}, discard_audio, [&](auto&, auto callbacks) {
            auto state = std::make_shared<PortState>();
            state->callbacks = std::move(callbacks);
            ports.push_back(state);
            return std::make_unique<Port>(state);
        });
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_sid("PA_self");
        for (const auto* identity : {"42", "43", "44"}) {
            auto* peer = join.add_other_participants();
            peer->set_identity(identity);
            peer->set_sid(std::string("PA_") + identity);
            peer->set_state(livekit::ParticipantInfo::ACTIVE);
            peer->set_version(1);
            auto* track = peer->add_tracks();
            track->set_source(livekit::SCREEN_SHARE);
            track->set_sid(std::string("TR_") + identity);
        }
        (void) on(worker, [&] { return session.connect({.url = "ws://first", .token = "token"}, {}); });
        auto first = ports.front();
        first->complete_join(join);
        on(worker, [&] {
            session.watch("u:42", call::WatchChange::Add);
            session.watch("u:42", call::WatchChange::Pin);
            session.watch("u:43", call::WatchChange::Switch);
            session.watch("u:44", call::WatchChange::Switch);
        });
        EXPECT_FALSE(first->saw("42:unwatch"));
        EXPECT_TRUE(first->saw("43:unwatch"));
        (void) on(worker, [&] { return session.connect({.url = "ws://second", .token = "token"}, {}); });
        auto second = ports.back();
        EXPECT_TRUE(second->saw("42:watch"));
        on(worker, [&] {
            session.watch("u:42", call::WatchChange::Unpin);
            session.watch("u:42", call::WatchChange::Pin);
        });
        second->complete_join(join);
        on(worker, [&] {
            session.watch("u:43", call::WatchChange::Switch);
            session.watch("u:42", call::WatchChange::Unpin);
        });
        EXPECT_FALSE(second->saw("42:unwatch"));
        on(worker, [&] { session.watch("u:44", call::WatchChange::Switch); });
        EXPECT_TRUE(second->saw("42:unwatch"));
        const auto previous_stops = second->count("43:unwatch");
        on(worker, [&] {
            session.watch("u:43", call::WatchChange::Add);
            session.watch("u:43", call::WatchChange::Pin);
            session.watch("u:42", call::WatchChange::Unpin);
            session.watch("u:44", call::WatchChange::Switch);
        });
        EXPECT_EQ(second->count("43:unwatch"), previous_stops);
        on(worker, [&] { session.watch("u:43", call::WatchChange::Leave); });
        EXPECT_EQ(second->count("43:unwatch"), previous_stops + 1);

        on(worker, [&] {
            session.watch("u:42", call::WatchChange::Add);
            session.watch("u:42", call::WatchChange::Pin);
        });
        second->callbacks.on_subscription_failed(stream_track("TR_42", "PA_42", "42", livekit::SCREEN_SHARE));
        on(worker, [] {});
        const auto stopped = second->count("42:unwatch");
        on(worker, [&] {
            session.watch("u:42", call::WatchChange::Add);
            session.watch("u:44", call::WatchChange::Switch);
        });
        EXPECT_EQ(second->count("42:unwatch"), stopped + 1);
        on(worker, [&] {
            session.watch("u:42", call::WatchChange::Add);
            session.watch("u:42", call::WatchChange::Pin);
        });
        (void) on(worker, [&] { return session.connect({.url = "ws://third", .token = "token"}, {}); });
        auto third = ports.back();
        on(worker, [&] { session.watch("u:42", call::WatchChange::Leave); });
        EXPECT_TRUE(third->saw("42:unwatch"));
        (void) on(worker, [&] { return session.connect({.url = "ws://fourth", .token = "token"}, {}); });
        EXPECT_FALSE(ports.back()->saw("42:watch"));
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, VideoSurfacesShareSilentSubscriptionsAndDoNotOwnAnOpenedStreamsAudio) {
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session session(worker, {}, discard_audio, [&](auto&, auto callbacks) {
            auto state = std::make_shared<PortState>();
            state->callbacks = std::move(callbacks);
            ports.push_back(state);
            return std::make_unique<Port>(state);
        });
        (void) on(worker, [&] { return session.connect({.url = "ws://first", .token = "token"}, {}); });
        auto first = ports.front();
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_sid("PA_self");
        auto* peer = join.add_other_participants();
        peer->set_identity("42");
        peer->set_sid("PA_source");
        peer->set_state(livekit::ParticipantInfo::ACTIVE);
        peer->add_tracks()->set_source(livekit::SCREEN_SHARE);
        first->complete_join(join);
        on(worker, [&] {
            session.set_video_surface(1, "u:42");
            session.set_video_surface(2, "u:42");
        });
        EXPECT_EQ(first->count("42:video"), 1U);
        EXPECT_FALSE(first->saw("42:watch"));
        on(worker, [&] {
            session.watch("u:42", call::WatchChange::Add);
            session.set_video_surface(1, {});
        });
        EXPECT_TRUE(first->saw("42:watch"));
        EXPECT_FALSE(first->saw("42:unvideo"));
        on(worker, [&] { session.watch("u:42", call::WatchChange::Leave); });
        EXPECT_TRUE(first->saw("42:unwatch"));
        EXPECT_FALSE(first->saw("42:unvideo"));
        (void) on(worker, [&] { return session.connect({.url = "ws://second", .token = "token"}, {}); });
        auto second = ports.back();
        EXPECT_TRUE(second->saw("42:video"));
        EXPECT_FALSE(second->saw("42:watch"));
        on(worker, [&] {
            session.set_video_surface(2, {});
            session.disconnect();
        });
        EXPECT_TRUE(second->saw("42:unvideo"));
    }

    TEST(CallSession, DisabledPeerCameraStopsReceptionAndSurvivesRejoinUntilTheCallEnds) {
        std::vector<std::shared_ptr<PortState>> ports;
        std::map<std::string, call::ParticipantView> rows;
        std::vector<std::pair<std::string, bool>> changes;
        std::atomic<unsigned> frames{0};
        std::atomic<unsigned> removed{0};
        utils::DelayedWorker worker;
        call::Session session(
            worker,
            {
                .on_participant_updated = [&](auto row) { rows[row.key] = std::move(row); },
                .on_peer_video_changed = [&](auto key, bool disabled) { changes.emplace_back(key, disabled); },
                .media =
                    {
                        .on_frame = [&](auto, const auto&, const auto&) { ++frames; },
                        .on_frame_removed =
                            [&](auto kind, const auto& key) {
                                if (kind == media::Kind::Camera && key == "u:42")
                                    ++removed;
                            },
                    },
            },
            discard_audio,
            [&](auto&, auto callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                ports.push_back(state);
                return std::make_unique<Port>(state);
            });
        (void) on(worker, [&] { return session.connect({.url = "ws://first", .token = "token"}, {}); });
        auto first = ports.front();
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_sid("PA_self");
        auto* peer = join.add_other_participants();
        peer->set_identity("42");
        peer->set_sid("PA_source");
        peer->set_state(livekit::ParticipantInfo::ACTIVE);
        auto* camera = peer->add_tracks();
        camera->set_sid("TR_camera");
        camera->set_source(livekit::CAMERA);
        camera->set_type(livekit::VIDEO);
        peer->add_tracks()->set_source(livekit::SCREEN_SHARE);
        first->complete_join(join);
        on(worker, [&] {
            EXPECT_TRUE(rows.at("u:42").camera);
            session.watch("u:42", call::WatchChange::Add);
            session.set_video_surface(1, "u:42");
            session.set_peer_video_disabled("u:1", true);
            session.set_peer_video_disabled("u:42", true);
            session.set_peer_video_disabled("u:42", true);
            EXPECT_FALSE(rows.at("u:42").camera);
        });
        EXPECT_TRUE(first->saw("42:camera-disabled"));
        EXPECT_FALSE(first->saw("1:camera-disabled"));
        EXPECT_FALSE(first->saw("42:unwatch"));
        EXPECT_FALSE(first->saw("42:unvideo"));
        EXPECT_EQ(removed.load(), 1U);
        EXPECT_EQ(changes, (std::vector<std::pair<std::string, bool>>{{"u:42", true}}));
        const auto track = stream_track("TR_camera", "PA_source", "42", livekit::CAMERA);
        first->callbacks.on_video(track, media::BgraVideoFrameView{});
        EXPECT_EQ(frames.load(), 0U);

        (void) on(worker, [&] { return session.connect({.url = "ws://second", .token = "token"}, {}); });
        auto second = ports.back();
        EXPECT_TRUE(second->saw("42:camera-disabled"));
        EXPECT_TRUE(second->saw("42:watch"));
        EXPECT_TRUE(second->saw("42:video"));
        second->complete_join(join);
        on(worker, [&] {
            EXPECT_FALSE(rows.at("u:42").camera);
            session.set_peer_video_disabled("u:42", false);
            EXPECT_TRUE(rows.at("u:42").camera);
        });
        EXPECT_TRUE(second->saw("42:camera-enabled"));
        second->callbacks.on_video(track, media::BgraVideoFrameView{});
        EXPECT_EQ(frames.load(), 1U);
        on(worker, [&] {
            session.set_peer_video_disabled("u:42", true);
            session.disconnect();
        });
        (void) on(worker, [&] { return session.connect({.url = "ws://third", .token = "token"}, {}); });
        EXPECT_FALSE(ports.back()->saw("42:camera-disabled"));
        ports.back()->complete_join(join);
        on(worker, [&] {
            EXPECT_TRUE(rows.at("u:42").camera);
            session.disconnect();
        });
    }

    TEST(CallSession, VideoSurfaceIntentSurvivesParticipantArrivalAndReleasedOwnersStayReleased) {
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session session(worker, {}, discard_audio, [&](auto&, auto callbacks) {
            auto state = std::make_shared<PortState>();
            state->callbacks = std::move(callbacks);
            ports.push_back(state);
            return std::make_unique<Port>(state);
        });
        on(worker, [&] {
            session.set_video_surface(1, "u:42");
            session.set_video_surface(2, "u:43");
            session.set_video_surface(2, {});
        });
        (void) on(worker, [&] { return session.connect({.url = "ws://first", .token = "token"}, {}); });
        auto first = ports.front();
        EXPECT_EQ(first->count("42:video"), 1U);
        EXPECT_FALSE(first->saw("43:video"));
        on(worker, [&] {
            session.set_video_surface(3, "u:44");
            session.set_video_surface(3, {});
        });
        EXPECT_EQ(first->count("44:video"), 1U);
        EXPECT_EQ(first->count("44:unvideo"), 1U);
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_sid("PA_self");
        first->complete_join(join);
        livekit::ParticipantUpdate update;
        for (const auto& identity : {"42", "43", "44"}) {
            auto* peer = update.add_participants();
            peer->set_identity(identity);
            peer->set_sid(std::string("PA_") + identity);
            peer->set_state(livekit::ParticipantInfo::ACTIVE);
            peer->set_version(1);
            auto* screen = peer->add_tracks();
            screen->set_sid(std::string("TR_") + identity);
            screen->set_source(livekit::SCREEN_SHARE);
            screen->set_type(livekit::VIDEO);
        }
        first->callbacks.on_participants(update);
        on(worker, [&] { session.set_video_surface(1, "u:42"); });
        EXPECT_EQ(first->count("42:video"), 1U);
        EXPECT_FALSE(first->saw("42:unvideo"));
        EXPECT_FALSE(first->saw("42:watch"));
        (void) on(worker, [&] { return session.connect({.url = "ws://second", .token = "token"}, {}); });
        auto second = ports.back();
        EXPECT_EQ(second->count("42:video"), 1U);
        EXPECT_FALSE(second->saw("43:video"));
        EXPECT_FALSE(second->saw("44:video"));
        on(worker, [&] {
            session.set_video_surface(1, {});
            session.disconnect();
        });
        EXPECT_EQ(second->count("42:unvideo"), 1U);
    }

    TEST(CallSession, ScreenSnapshotUsesThePrimaryConnectionBeforePreviewVideoJoins) {
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<unsigned> encoded{0};
        call::Session::Callbacks callbacks;
        callbacks.media.encode_snapshot = [&](const auto& frame) {
            ++encoded;
            return std::to_string(frame.data[0]);
        };
        utils::DelayedWorker worker;
        call::Session session(worker, std::move(callbacks), discard_audio, [&](auto&, auto media_callbacks) {
            auto port = std::make_shared<PortState>();
            port->callbacks = std::move(media_callbacks);
            ports.push_back(port);
            return std::make_unique<Port>(port);
        });
        on(worker, [&] { (void) session.connect({.url = "ws://main", .token = "token"}, {}); });
        const auto primary = ports.front();
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("42");
        join.mutable_participant()->set_sid("PA_source");
        primary->complete_join(join);
        using Sharing = media::detail::ScreenSharingTestAccess;
        Sharing::start(session.media().sharing());
        primary->callbacks.on_preview_demand(true);
        primary->callbacks.on_preview_snapshot_requested();
        primary->callbacks.on_preview_snapshot_requested();
        const auto publish = [&](uint8_t pixel) {
            on(worker, [&] {
                auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, pixel);
                Sharing::preview(
                    session.media().sharing(),
                    {.data = pixels->data(), .stride = 16 * 4, .width = 16, .height = 9, .keep_alive = pixels});
            });
        };
        publish(1);
        ASSERT_TRUE(test_util::wait_until([&] { return primary->saw("snapshot:1"); }, 3s));
        ASSERT_EQ(on(worker, [&] { return ports.size(); }), 2U);
        EXPECT_FALSE(ports.back()->saw("snapshot:1"));
        ports.back()->callbacks.on_joined(join);
        on(worker, [] {});
        EXPECT_TRUE(ports.back()->saw("publish-screen-preview"));
        primary->callbacks.on_preview_snapshot_requested();
        publish(2);
        ASSERT_TRUE(test_util::wait_until([&] { return primary->saw("snapshot:2"); }, 3s));
        primary->callbacks.on_preview_demand(false);
        primary->callbacks.on_preview_snapshot_requested();
        publish(3);
        EXPECT_EQ(encoded, 2U);
        EXPECT_FALSE(primary->saw("snapshot:3"));

        const auto standby = on(worker, [&] {
            (void) session.migrate({.url = "ws://standby", .token = "next"}, {});
            return ports.back();
        });
        join.mutable_participant()->set_sid("PA_next");
        standby->callbacks.on_joined(join);
        standby->callbacks.on_preview_demand(true);
        standby->callbacks.on_preview_snapshot_requested();
        publish(4);
        standby->negotiate_sources({livekit::MICROPHONE, livekit::SCREEN_SHARE});
        ASSERT_TRUE(test_util::wait_until([&] { return standby->saw("playback-unmuted"); }, 3s));
        publish(5);
        ASSERT_TRUE(test_util::wait_until([&] { return standby->saw("snapshot:5"); }, 3s));
        EXPECT_EQ(encoded, 3U);
        EXPECT_FALSE(primary->saw("snapshot:5"));
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ActivityPreviewSourceDemandBoundsAndReconnectRejectStaleWork) {
        std::vector<std::shared_ptr<PortState>> ports;
        std::vector<std::pair<std::string, bool>> demand;
        std::atomic<unsigned> decoded{0};
        call::Session::Callbacks callbacks;
        callbacks.media.on_activity_preview_demand = [&](const auto& activity, bool enabled) {
            demand.emplace_back(activity, enabled);
        };
        callbacks.media.decode_preview = [&](std::string_view) -> std::optional<media::BgraVideoFrameView> {
            ++decoded;
            auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, 7);
            return media::BgraVideoFrameView{.data = pixels->data(),
                                             .stride = 16 * 4,
                                             .width = 16,
                                             .height = 9,
                                             .keep_alive = pixels};
        };
        utils::DelayedWorker worker;
        call::Session session(worker, std::move(callbacks), discard_audio, [&](auto&, auto callbacks) {
            auto port = std::make_shared<PortState>();
            port->callbacks = std::move(callbacks);
            ports.push_back(port);
            return std::make_unique<Port>(port);
        });
        on(worker, [&] { session.set_activity_preview_sources({"activity_a"}); });
        (void) on(worker, [&] { return session.connect({.url = "ws://first", .token = "token"}, {}); });
        auto first = ports.front();
        EXPECT_TRUE(first->saw("activity:activity_a"));
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("42");
        join.mutable_participant()->set_sid("PA_source");
        first->complete_join(join);
        first->callbacks.on_activity_preview_demand("activity_a", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return on(worker, [&] {
                    return std::ranges::any_of(ports, [](const auto& port) {
                        return port->saw("ws://first/preview-source/activity/activity_a");
                    });
                });
            },
            3s));
        on(worker, [&] {
            session.submit_activity_preview("activity_a", "jpeg");
            session.submit_activity_preview("activity_b", "wrong");
            session.submit_activity_preview("activity_a", std::string(media::kRemotePreviewJpegMaxBytes + 1, 'x'));
        });
        ASSERT_TRUE(test_util::wait_until([&] { return decoded == 1; }, 3s));
        EXPECT_FALSE(first->saw("activity-frame:activity_a:jpeg"));
        EXPECT_FALSE(first->saw("activity-frame:activity_b:wrong"));
        on(worker, [&] {
            EXPECT_EQ(demand, (std::vector<std::pair<std::string, bool>>{{"activity_a", true}}));
            session.set_activity_preview_sources({"activity_b"});
        });
        first->callbacks.on_activity_preview_demand("activity_a", true);
        on(worker, [&] { session.submit_activity_preview("activity_a", "late"); });
        EXPECT_EQ(decoded, 1U);
        first->callbacks.on_activity_preview_demand("activity_b", true);
        on(worker, [&] { session.submit_activity_preview("activity_b", "fresh"); });
        ASSERT_TRUE(test_util::wait_until([&] { return decoded == 2; }, 3s));
        first->callbacks.on_closed(std::nullopt);
        on(worker, [&] { session.submit_activity_preview("activity_b", "suspended"); });
        EXPECT_EQ(decoded, 2U);
        // A resumed transport can report demand before the call's resume callback.
        first->callbacks.on_activity_preview_demand("activity_b", true);
        first->callbacks.on_resumed();
        on(worker, [&] {
            EXPECT_EQ(demand.back(), (std::pair<std::string, bool>{"activity_b", true}));
            session.submit_activity_preview("activity_b", "resumed");
        });
        ASSERT_TRUE(test_util::wait_until([&] { return decoded == 3; }, 3s));
        (void) on(worker, [&] { return session.connect({.url = "ws://second", .token = "token"}, {}); });
        auto second = *std::ranges::find_if(ports, [](const auto& port) { return port->saw("ws://second"); });
        EXPECT_TRUE(second->saw("activity:activity_b"));
        second->complete_join(join);
        first->callbacks.on_activity_preview_demand("activity_b", true);
        on(worker, [&] { session.submit_activity_preview("activity_b", "stale demand"); });
        EXPECT_EQ(decoded, 3U);
        second->callbacks.on_activity_preview_demand("activity_b", true);
        on(worker, [&] { session.submit_activity_preview("activity_b", "current"); });
        ASSERT_TRUE(test_util::wait_until([&] { return decoded == 4; }, 3s));
        on(worker, [&] {
            session.set_activity_preview_sources({});
            session.submit_activity_preview("activity_b", "stopped");
            session.disconnect();
        });
        EXPECT_FALSE(second->saw("activity-frame:activity_b:stopped"));
    }

    TEST(CallSession, ConcurrentActivityPreviewSourcesKeepSiblingDemandAfterRevocation) {
        std::vector<std::shared_ptr<PortState>> ports;
        std::vector<std::pair<std::string, bool>> demand;
        std::atomic<unsigned> decoded{0};
        call::Session::Callbacks callbacks;
        callbacks.media.on_activity_preview_demand = [&](const auto& activity, bool enabled) {
            demand.emplace_back(activity, enabled);
        };
        callbacks.media.decode_preview = [&](std::string_view) -> std::optional<media::BgraVideoFrameView> {
            ++decoded;
            auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, 7);
            return media::BgraVideoFrameView{.data = pixels->data(),
                                             .stride = 16 * 4,
                                             .width = 16,
                                             .height = 9,
                                             .keep_alive = pixels};
        };
        utils::DelayedWorker worker;
        call::Session session(worker, std::move(callbacks), discard_audio, [&](auto&, auto callbacks) {
            auto port = std::make_shared<PortState>();
            port->callbacks = std::move(callbacks);
            ports.push_back(port);
            return std::make_unique<Port>(port);
        });
        on(worker, [&] { session.set_activity_preview_sources({"activity_a", "activity_b"}); });
        (void) on(worker, [&] { return session.connect({.url = "ws://both", .token = "token"}, {}); });
        auto main = ports.front();
        EXPECT_TRUE(main->saw("activity:activity_a"));
        EXPECT_TRUE(main->saw("activity:activity_b"));
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("42");
        join.mutable_participant()->set_sid("PA_source");
        main->complete_join(join);
        main->callbacks.on_activity_preview_demand("activity_a", true);
        main->callbacks.on_activity_preview_demand("activity_b", true);
        on(worker, [&] {
            EXPECT_EQ(demand, (std::vector<std::pair<std::string, bool>>{{"activity_a", true}, {"activity_b", true}}));
            session.submit_activity_preview("activity_a", "first");
            session.submit_activity_preview("activity_b", "second");
        });
        ASSERT_TRUE(test_util::wait_until([&] { return decoded == 2; }, 3s));
        on(worker, [&] { session.set_activity_preview_sources({"activity_b"}); });
        main->callbacks.on_activity_preview_demand("activity_a", true);
        on(worker, [&] {
            EXPECT_EQ(demand.back(), (std::pair<std::string, bool>{"activity_a", false}));
            session.submit_activity_preview("activity_a", "revoked");
            session.submit_activity_preview("activity_b", "sibling-still-demanded");
        });
        ASSERT_TRUE(test_util::wait_until([&] { return decoded == 3; }, 3s));
        on(worker, [&] {
            session.set_activity_preview_sources({});
            session.submit_activity_preview("activity_b", "revoked-too");
            session.disconnect();
        });
        EXPECT_EQ(decoded, 3U);
    }

    TEST(CallSession, PreviewOwnersLeaveWatchAndRowsUnchangedAndExpireWithTheStream) {
        std::vector<std::shared_ptr<PortState>> ports;
        std::mutex mutex;
        std::map<std::string, call::ParticipantView> rows;
        std::atomic<size_t> rejected{0};
        call::Session::Callbacks callbacks;
        callbacks.on_participant_updated = [&](auto row) {
            std::scoped_lock lock(mutex);
            rows[row.key] = std::move(row);
        };
        callbacks.on_watch_rejected = [&](auto, auto) { ++rejected; };
        utils::DelayedWorker worker;
        call::Session session(worker, std::move(callbacks), discard_audio, [&](auto&, auto callbacks) {
            auto port = std::make_shared<PortState>();
            port->callbacks = std::move(callbacks);
            ports.push_back(port);
            return std::make_unique<Port>(port);
        });
        const auto drain = [&] {
            auto done = std::make_shared<std::promise<void>>();
            auto result = done->get_future();
            on(worker, [&] { session.get_stats([done](auto) { done->set_value(); }); });
            return result.wait_for(3s) == std::future_status::ready;
        };
        const auto stream = [&](const std::string& key) {
            std::scoped_lock lock(mutex);
            return rows.contains(key) ? rows.at(key).stream : call::Stream::Off;
        };
        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("self");
        join.mutable_participant()->set_identity("1");
        for (const auto& identity : {"42", "43"}) {
            auto* peer = join.add_other_participants();
            peer->set_sid(std::string("peer") + identity);
            peer->set_identity(identity);
            peer->set_version(1);
            auto* screen = peer->add_tracks();
            screen->set_sid(std::string("screen") + identity);
            screen->set_source(livekit::SCREEN_SHARE);
            screen->set_type(livekit::VIDEO);
        }
        (void) on(worker, [&] {
            return session.connect({.url = "ws://test", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        auto first = ports.front();
        first->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return session.connected(); }, 3s));
        on(worker, [&] { session.set_stream_preview(1, "u:42"); });
        on(worker, [&] { session.set_stream_preview(2, "u:42"); });
        ASSERT_TRUE(drain());
        auto viewer = on(worker, [&] {
            const auto it = std::ranges::find_if(ports, [](const auto& port) {
                return port->saw("ws://test/channel-preview/42/peer42");
            });
            return it == ports.end() ? std::shared_ptr<PortState>{} : *it;
        });
        ASSERT_TRUE(viewer);
        EXPECT_EQ(first->count("42:preview"), 1U);
        EXPECT_EQ(stream("u:42"), call::Stream::Live);
        EXPECT_FALSE(first->saw("42:watch"));
        on(worker, [&] { session.set_stream_preview(1, {}); });
        ASSERT_TRUE(drain());
        EXPECT_FALSE(first->saw("42:unpreview"));
        on(worker, [&] { session.watch("u:42", call::WatchChange::Add); });
        on(worker, [&] { session.set_stream_preview(2, {}); });
        ASSERT_TRUE(drain());
        EXPECT_EQ(first->count("42:unpreview"), 1U);
        EXPECT_FALSE(first->saw("42:unwatch"));
        EXPECT_EQ(stream("u:42"), call::Stream::Watched);
        on(worker, [&] { session.set_stream_preview(3, "u:42"); });
        on(worker, [&] { session.set_stream_preview(3, "u:43"); });
        on(worker, [&] { session.set_stream_preview(3, "u:missing"); });
        on(worker, [&] { session.set_stream_preview(4, "u:42"); });
        ASSERT_TRUE(drain());
        EXPECT_EQ(first->count("42:unpreview"), 2U);
        EXPECT_EQ(first->count("43:preview"), 1U);
        EXPECT_EQ(first->count("43:unpreview"), 1U);
        (void) on(worker, [&] {
            return session.connect({.url = "ws://next", .token = "next"}, handlers::User{.id = handlers::UserId{1}});
        });
        auto second = ports.back();
        EXPECT_TRUE(second->saw("42:preview"));
        EXPECT_TRUE(second->saw("42:watch"));
        second->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return session.connected(); }, 3s));
        livekit::ParticipantUpdate update;
        auto* stopped = update.add_participants();
        *stopped = join.other_participants(0);
        stopped->clear_tracks();
        stopped->set_version(2);
        second->callbacks.on_participants(update);
        ASSERT_TRUE(drain());
        EXPECT_TRUE(second->saw("42:unpreview"));
        EXPECT_TRUE(second->saw("42:unwatch"));
        *stopped->add_tracks() = join.other_participants(0).tracks(0);
        stopped->set_version(3);
        second->callbacks.on_participants(update);
        ASSERT_TRUE(drain());
        EXPECT_EQ(second->count("42:preview"), 1U);
        EXPECT_EQ(stream("u:42"), call::Stream::Live);
        on(worker, [&] { session.set_stream_preview(5, "u:42"); });
        second->callbacks.on_subscription_failed(stream_track("screen42", "peer42", "42", livekit::SCREEN_SHARE));
        ASSERT_TRUE(drain());
        EXPECT_EQ(second->count("42:unpreview"), 2U);
        EXPECT_EQ(rejected.load(), 0U);
        on(worker, [&] { session.disconnect(); });
        (void) on(worker, [&] {
            return session.connect({.url = "ws://new-room", .token = "new"}, handlers::User{.id = handlers::UserId{1}});
        });
        EXPECT_FALSE(ports.back()->saw("42:preview"));
        EXPECT_FALSE(ports.back()->saw("42:watch"));
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, PreviewCodecUsesAnIsolatedSinkAndCancelsClearedAndOldRequests) {
        std::vector<std::shared_ptr<PortState>> ports;
        std::mutex mutex;
        std::vector<uint8_t> frames;
        std::atomic<size_t> decoded{0};
        std::atomic<bool> blocked_entered{false}, old_entered{false};
        std::promise<void> release_blocked, release_old;
        const auto blocked = release_blocked.get_future().share();
        const auto old = release_old.get_future().share();
        call::Session::Callbacks callbacks;
        callbacks.media.decode_preview = [&](std::string_view jpeg) -> std::optional<media::BgraVideoFrameView> {
            ++decoded;
            if (jpeg == "blocked") {
                blocked_entered = true;
                (void) blocked.wait_for(5s);
            } else if (jpeg == "old") {
                old_entered = true;
                (void) old.wait_for(5s);
            }
            auto pixels = std::make_shared<std::vector<uint8_t>>(media::kRemotePreviewMaxWidth *
                                                                     media::kRemotePreviewMaxHeight * 4,
                                                                 jpeg.front());
            return media::BgraVideoFrameView{.data = pixels->data(),
                                             .stride = media::kRemotePreviewMaxWidth * 4,
                                             .width = media::kRemotePreviewMaxWidth,
                                             .height = media::kRemotePreviewMaxHeight,
                                             .keep_alive = pixels};
        };
        callbacks.media.on_frame = [&](auto kind, const auto& key, const media::VideoFrameView& frame) {
            EXPECT_EQ(kind, media::Kind::Screen);
            EXPECT_EQ(key, "preview:u:42");
            const auto* image = std::get_if<media::BgraVideoFrameView>(&frame);
            ASSERT_NE(image, nullptr);
            EXPECT_TRUE(image->keep_alive);
            EXPECT_EQ(image->width, media::kRemotePreviewMaxWidth);
            EXPECT_EQ(image->height, media::kRemotePreviewMaxHeight);
            std::scoped_lock lock(mutex);
            frames.push_back(image->data[0]);
        };
        utils::DelayedWorker worker;
        call::Session session(worker, std::move(callbacks), discard_audio, [&](auto&, auto callbacks) {
            auto state = std::make_shared<PortState>();
            state->callbacks = std::move(callbacks);
            ports.push_back(state);
            return std::make_unique<Port>(state);
        });
        struct ReleaseOnExit {
            std::promise<void>& first;
            std::promise<void>& second;
            ~ReleaseOnExit() {
                for (auto* gate : {&first, &second}) {
                    try {
                        gate->set_value();
                    } catch (const std::future_error&) {
                    }
                }
            }
        } release_on_exit{release_blocked, release_old};
        const auto drain = [&] {
            auto done = std::make_shared<std::promise<void>>();
            auto result = done->get_future();
            on(worker, [&] { session.get_stats([done](auto) { done->set_value(); }); });
            return result.wait_for(3s) == std::future_status::ready;
        };
        const auto delivered = [&] {
            std::scoped_lock lock(mutex);
            return frames.size();
        };
        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("self");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("peer");
        peer->set_identity("42");
        auto* screen = peer->add_tracks();
        screen->set_sid("screen42");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);
        (void) on(worker, [&] {
            return session.connect({.url = "ws://test", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        auto port = ports.front();
        port->complete_join(join);
        ASSERT_TRUE(drain());
        on(worker, [&] { session.set_stream_preview(1, "u:42"); });
        ASSERT_TRUE(drain());
        port->callbacks.on_preview_frame("42", "", "first");
        ASSERT_TRUE(test_util::wait_until([&] { return delivered() == 1; }, 3s));
        port->callbacks.on_preview_frame("43", "", "unrequested");
        ASSERT_TRUE(drain());
        EXPECT_EQ(decoded.load(), 1U);
        port->callbacks.on_preview_frame("42", "", "blocked");
        ASSERT_TRUE(test_util::wait_until([&] { return blocked_entered.load(); }, 3s));
        on(worker, [&] { session.set_stream_preview(1, {}); });
        ASSERT_TRUE(drain());
        release_blocked.set_value();
        on(worker, [&] { session.set_stream_preview(1, "u:42"); });
        ASSERT_TRUE(drain());
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                if (delivered() >= 2)
                    return true;
                port->callbacks.on_preview_frame("42", "", "renewed");
                return false;
            },
            3s));
        port->callbacks.on_preview_frame("42", "", "old");
        ASSERT_TRUE(test_util::wait_until([&] { return old_entered.load(); }, 3s));
        (void) on(worker, [&] {
            return session.connect({.url = "ws://next", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        auto rejoined = ports.back();
        rejoined->complete_join(join);
        ASSERT_TRUE(drain());
        release_old.set_value();
        rejoined->callbacks.on_preview_frame("42", "", "new");
        ASSERT_TRUE(test_util::wait_until([&] { return delivered() >= 3; }, 3s));
        {
            std::scoped_lock lock(mutex);
            EXPECT_EQ(frames, (std::vector<uint8_t>{'f', 'r', 'n'}));
        }
    }

    TEST(CallSession, ScreenStatsKeepEncodedAndDecodedSizesSeparateAcrossReconnects) {
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<size_t> delivered_frames{0};
        call::Session::Callbacks callbacks;
        callbacks.media.on_frame = [&](auto, auto, auto) { ++delivered_frames; };
        utils::DelayedWorker worker;
        call::Session session(worker, std::move(callbacks), discard_audio, [&](auto&, auto callbacks) {
            auto state = std::make_shared<PortState>();
            state->callbacks = std::move(callbacks);
            ports.push_back(state);
            return std::make_unique<Port>(state);
        });
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_sid("self");
        auto* peer = join.add_other_participants();
        peer->set_sid("peer");
        peer->set_identity("42");
        auto* screen_info = peer->add_tracks();
        screen_info->set_sid("screen");
        screen_info->set_source(livekit::SCREEN_SHARE);
        screen_info->set_type(livekit::VIDEO);
        auto* camera_info = peer->add_tracks();
        camera_info->set_sid("camera");
        camera_info->set_source(livekit::CAMERA);
        camera_info->set_type(livekit::VIDEO);
        const media::LiveKitTrack screen{"peer", "42", *screen_info};
        const media::LiveKitTrack camera{"peer", "42", *camera_info};
        const auto set_stats = [&](const std::shared_ptr<PortState>& port,
                                   uint32_t width,
                                   uint32_t height,
                                   std::optional<media::LiveKitPort::FrameSize> frame = std::nullopt) {
            media::LiveKitPort::Stats stats;
            stats.received.emplace("screen-mid", screen);
            if (frame)
                stats.frames.emplace("screen-mid", *frame);
            media::InboundRtpStream stream;
            stream.mid = "screen-mid";
            stream.id = "screen-rtp";
            stream.codec = "video/AV1";
            media::InboundVideo video;
            video.frames_received = 1;
            video.frames_decoded = 1;
            video.frames_decoded_available = true;
            video.frame_width = width;
            video.frame_height = height;
            video.frames_per_second = 30;
            video.decoder_implementation = "NVDEC";
            video.power_efficient_decoder = true;
            stream.media = std::move(video);
            stats.subscriber.inbound.push_back(std::move(stream));
            std::scoped_lock lock(port->mutex);
            port->stats = std::move(stats);
        };
        const auto refresh_stats = [&] {
            auto done = std::make_shared<std::promise<void>>();
            auto result = done->get_future();
            on(worker, [&] { session.get_stats([done](auto) { done->set_value(); }); });
            return result.wait_for(3s) == std::future_status::ready;
        };
        const auto expect_sizes =
            [&](uint32_t received_width, uint32_t received_height, uint32_t decoded_width, uint32_t decoded_height) {
                const auto stats = session.screen_stats("u:42");
                EXPECT_FALSE(stats.outgoing);
                EXPECT_EQ(stats.video.width, received_width);
                EXPECT_EQ(stats.video.height, received_height);
                EXPECT_EQ(stats.video.decoded_width, decoded_width);
                EXPECT_EQ(stats.video.decoded_height, decoded_height);
            };
        (void) on(worker, [&] {
            return session.connect({.url = "ws://test", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        auto first = ports.front();
        set_stats(first, 1920, 1080);
        first->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return session.connected(); }, 3s));
        on(worker, [&] { session.watch("u:42", call::WatchChange::Add); });
        ASSERT_TRUE(test_util::wait_until([&] { return first->saw("42:watch"); }, 3s));

        set_stats(first,
                  1920,
                  1080,
                  media::LiveKitPort::FrameSize{3840, 2160, 1920, 1080, std::chrono::steady_clock::now()});
        ASSERT_TRUE(refresh_stats());
        expect_sizes(3840, 2160, 1920, 1080);

        (void) on(worker, [&] {
            return session.connect({.url = "ws://next", .token = "next"}, handlers::User{.id = handlers::UserId{1}});
        });
        ASSERT_EQ(ports.size(), 2U);
        auto second = ports.back();
        set_stats(second, 1280, 720);
        second->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return session.connected(); }, 3s));
        ASSERT_TRUE(refresh_stats());
        expect_sizes(1280, 720, 0, 0);

        const auto delivered_before = delivered_frames.load();
        first->callbacks.on_video(screen,
                                  media::DecodedVideoFrameView{.width = 1920, .height = 1080, .keep_alive = {}});
        EXPECT_EQ(delivered_frames.load(), delivered_before);
        second->callbacks.on_video(camera, media::DecodedVideoFrameView{.width = 640, .height = 360, .keep_alive = {}});
        EXPECT_EQ(delivered_frames.load(), delivered_before + 1);
        set_stats(second,
                  1280,
                  720,
                  media::LiveKitPort::FrameSize{2560, 1440, 1280, 720, std::chrono::steady_clock::now()});
        ASSERT_TRUE(refresh_stats());
        expect_sizes(2560, 1440, 1280, 720);

        second->callbacks.on_closed(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return !session.connected(); }, 3s));
        EXPECT_TRUE(session.screen_stats("u:42") == media::ScreenStreamStats{});
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, RosterArrivesBeforeReadinessAndLateReadyCannotConnectAnotherAttempt) {
        std::atomic<unsigned> connected{0};
        std::vector<std::string> rows;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session session(worker,
                              {.on_connected = [&](auto, auto) { ++connected; },
                               .on_participant_updated = [&](const auto& row) { rows.push_back(row.key); }},
                              discard_audio,
                              [&](auto&, auto callbacks) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(callbacks);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(state);
                              });
        const auto connect = [&] {
            return on(worker, [&] {
                return session.connect({.url = "ws://test", .token = "token"},
                                       handlers::User{.id = handlers::UserId{1}});
            });
        };
        (void) connect();
        const auto first = ports.back();
        first->callbacks.on_ready();
        on(worker, [] {});
        EXPECT_EQ(connected.load(), 0u);
        EXPECT_FALSE(session.connected());

        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_sid("self");
        auto* peer = join.add_other_participants();
        peer->set_identity("42");
        peer->set_sid("peer");
        first->callbacks.on_joined(join);
        EXPECT_EQ(on(worker, [&] { return rows; }), (std::vector<std::string>{"u:1", "u:42"}));
        EXPECT_EQ(connected.load(), 0u);
        EXPECT_FALSE(session.connected());
        EXPECT_TRUE(first->saw("microphone"));

        first->callbacks.on_ready();
        first->callbacks.on_ready();
        on(worker, [] {});
        EXPECT_TRUE(session.connected());
        EXPECT_EQ(connected.load(), 1u);
        first->callbacks.on_closed(std::nullopt);
        first->callbacks.on_ready();
        on(worker, [] {});
        EXPECT_FALSE(session.connected());
        EXPECT_EQ(connected.load(), 1u);

        (void) connect();
        first->callbacks.on_joined(join);
        first->callbacks.on_ready();
        on(worker, [] {});
        EXPECT_FALSE(session.connected());
        EXPECT_EQ(connected.load(), 1u);

        const auto second = ports.back();
        join.clear_other_participants();
        second->callbacks.on_joined(join);
        on(worker, [] {});
        EXPECT_FALSE(session.connected());
        session.media().audio().toggle_deafen();
        second->callbacks.on_ready();
        on(worker, [] {});
        EXPECT_TRUE(session.connected());
        EXPECT_EQ(connected.load(), 2u) << "an empty deafened call needs no voice frame or publisher event";
        on(worker, [&] { session.disconnect(); });
        second->callbacks.on_ready();
        on(worker, [] {});
        EXPECT_FALSE(session.connected());
        EXPECT_EQ(connected.load(), 2u);
    }

    TEST(CallSession, JoinedRoomAgeUsesParticipantsInsteadOfRetainedRoomCreation) {
        std::mutex mutex;
        std::vector<std::optional<int64_t>> ages;
        std::shared_ptr<PortState> port;
        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](auto, std::optional<int64_t> age) {
            std::scoped_lock lock(mutex);
            ages.push_back(age);
        };
        utils::DelayedWorker worker;
        call::Session session(worker, std::move(callbacks), discard_audio, [&](auto&, auto callbacks) {
            port = std::make_shared<PortState>();
            port->callbacks = std::move(callbacks);
            return std::make_unique<Port>(port);
        });
        const auto now =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        livekit::JoinResponse join;
        join.mutable_room()->set_sid("room-one");
        join.mutable_room()->set_creation_time(now / 1000 - 86'400);
        auto* self = join.mutable_participant();
        self->set_identity("1");
        self->set_sid("PA_self");
        self->set_state(livekit::ParticipantInfo::JOINED);
        self->set_joined_at(now / 1000 - 60);
        self->set_joined_at_ms(now - 125);

        const auto connected_age = [&](const livekit::JoinResponse& response) {
            size_t count;
            {
                std::scoped_lock lock(mutex);
                count = ages.size();
            }
            on(worker, [&] { session.disconnect(); });
            (void) on(worker, [&] {
                return session.connect({.url = "ws://test", .token = "token"},
                                       handlers::User{.id = handlers::UserId{1}});
            });
            port->complete_join(response);
            const bool connected = test_util::wait_until(
                [&] {
                    std::scoped_lock lock(mutex);
                    return ages.size() > count;
                },
                3s);
            EXPECT_TRUE(connected);
            std::scoped_lock lock(mutex);
            return connected ? ages.back() : std::optional<int64_t>{};
        };
        auto age = connected_age(join);
        ASSERT_TRUE(age);
        EXPECT_GE(*age, 125);
        EXPECT_LT(*age, 3'125);

        const auto migrate = [&](std::string sid) {
            self->set_sid(std::move(sid));
            on(worker, [&] { (void) session.migrate({.url = "ws://next", .token = "token"}, {}); });
            port->callbacks.on_joined(join);
            port->microphone_negotiated();
            on(worker, [] {});
        };
        migrate("replacement");
        join.mutable_room()->set_sid("room-two");
        migrate("new-room");
        {
            std::scoped_lock lock(mutex);
            ASSERT_EQ(ages.size(), 3u);
            EXPECT_FALSE(ages[1]);
            ASSERT_TRUE(ages[2]);
            EXPECT_GE(*ages[2], 125);
        }

        auto* peer = join.add_other_participants();
        peer->set_identity("42");
        peer->set_sid("PA_peer");
        peer->set_state(livekit::ParticipantInfo::ACTIVE);
        peer->set_joined_at(now / 1000 - 90);
        auto* departed = join.add_other_participants();
        departed->set_identity("43");
        departed->set_sid("PA_departed");
        departed->set_state(livekit::ParticipantInfo::DISCONNECTED);
        departed->set_joined_at(now / 1000 - 3600);
        age = connected_age(join);
        ASSERT_TRUE(age);
        EXPECT_GE(*age, 90'000);
        EXPECT_LT(*age, 94'000);

        join.clear_other_participants();
        self->clear_joined_at_ms();
        self->set_joined_at(std::numeric_limits<int64_t>::max());
        EXPECT_FALSE(connected_age(join));
        self->set_joined_at_ms(now + 60'000);
        age = connected_age(join);
        ASSERT_TRUE(age);
        EXPECT_EQ(*age, 0);
    }

    TEST(CallSession, PortEventsRosterVoicePauseAndLateReplies) {
        std::mutex mutex;
        std::vector<call::ParticipantView> rows;
        std::vector<std::string> order;
        std::vector<std::string> speakers;
        std::vector<std::string> rejected;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session session(worker,
                              {
                                  .on_connected =
                                      [&](auto, auto) {
                                          std::scoped_lock lock(mutex);
                                          order.push_back("connected");
                                      },
                                  .on_participant_updated =
                                      [&](auto row) {
                                          std::scoped_lock lock(mutex);
                                          rows.push_back(row);
                                          order.push_back(row.key);
                                      },
                                  .on_watch_rejected =
                                      [&](auto key, auto) {
                                          std::scoped_lock lock(mutex);
                                          rejected.push_back(key);
                                      },
                                  .on_speaking_changed =
                                      [&](auto keys) {
                                          std::scoped_lock lock(mutex);
                                          speakers = keys;
                                      },
                              },
                              discard_audio,
                              [&](auto&, auto callbacks) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(callbacks);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(state);
                              });
        EXPECT_EQ(session.media().video_bitrate_mode(), media::VideoBitrateMode::Static);
        (void) on(worker, [&] {
            return session.connect({.url = "ws://test", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        ASSERT_EQ(ports.size(), 1u);
        auto port = ports.front();
        ASSERT_TRUE(port->saw("microphone"));
        ASSERT_TRUE(port->saw("static"));
        session.media().set_video_bitrate_mode(media::VideoBitrateMode::Adaptive);
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("adaptive"); }, 3s));
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_sid("self");
        auto* peer = join.add_other_participants();
        peer->set_sid("peer");
        peer->set_identity("42");
        auto* screen = peer->add_tracks();
        screen->set_sid("screen");
        screen->set_source(livekit::SCREEN_SHARE);
        auto* camera = peer->add_tracks();
        camera->set_sid("camera");
        camera->set_source(livekit::CAMERA);
        camera->set_type(livekit::VIDEO);
        screen->set_type(livekit::VIDEO);
        port->complete_join(join);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return rows.size() == 2;
            },
            3s));
        on(worker, [] {});
        {
            std::scoped_lock lock(mutex);
            EXPECT_EQ(order.back(), "connected");
        }
        on(worker, [&] { session.set_viewport({1, call::TileKind::Participant, "u:42", 640, 360}); });
        on(worker, [&] { session.set_viewport({2, call::TileKind::Stream, "u:42", 1280, 720}); });
        on(worker,
           [&] { session.set_focus(call::StreamFocus{.key = "u:42", .phase = call::StreamFocus::Phase::Live}); });
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("settings:screen:3:1280:720:0"); }, 3s));
        on(worker, [&] { session.watch("u:42", call::WatchChange::Switch); });
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("42:watch"); }, 3s));
        port->callbacks.on_stream_paused(stream_track("screen", "peer", "42", livekit::SCREEN_SHARE), true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return rows.back().screen_paused;
            },
            3s));
        port->callbacks.on_stream_paused(stream_track("camera", "peer", "42", livekit::CAMERA), true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return rows.back().camera_paused;
            },
            3s));
        port->callbacks.on_stream_paused(stream_track("screen", "peer", "42", livekit::SCREEN_SHARE), false);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return !rows.back().screen_paused;
            },
            3s));
        port->callbacks.on_subscription_failed(stream_track("camera", "peer", "42", livekit::CAMERA));
        port->callbacks.on_subscription_failed(stream_track("screen", "peer", "42", livekit::SCREEN_SHARE));
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return rejected == std::vector<std::string>{"u:42"};
            },
            3s));
        EXPECT_TRUE(port->saw("42:unwatch"));
        on(worker, [&] { session.watch("u:42", call::WatchChange::Switch); });
        session.media().audio().toggle_deafen();
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("deafened"); }, 3s));
        livekit::TrackInfo microphone;
        microphone.set_sid("mic");
        microphone.set_source(livekit::MICROPHONE);
        const std::vector<int16_t> voice(media::kFramesPer10ms, 8000);
        port->callbacks.on_audio(media::LiveKitTrack{"peer", "42", microphone},
                                 media::DecodedAudioFrameView{.samples = voice,
                                                              .sample_rate_hz = media::kSampleRateHz,
                                                              .channels = 1,
                                                              .frames = media::kFramesPer10ms});
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return speakers == std::vector<std::string>{"u:42"};
            },
            3s));
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("settings:camera:4:640:360:0"); }, 3s));
        port->callbacks.on_closed(std::nullopt);
        std::this_thread::sleep_for(100ms);
        {
            std::scoped_lock lock(mutex);
            EXPECT_EQ(speakers, std::vector<std::string>{"u:42"});
        }
        session.media().set_video_bitrate_mode(media::VideoBitrateMode::Static);
        (void) on(worker, [&] {
            return session.connect({.url = "ws://next", .token = "next"}, handlers::User{.id = handlers::UserId{1}});
        });
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return speakers.empty();
            },
            3s));
        EXPECT_TRUE(ports.back()->saw("static"));
        EXPECT_TRUE(ports.back()->saw("42:watch"));
        port->complete_join(join);
        ports.back()->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return session.connected(); }, 3s));
        ASSERT_TRUE(test_util::wait_until([&] { return ports.back()->saw("settings:screen:3:1280:720:0"); }, 3s));
        EXPECT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return std::ranges::count(order, "connected") == 2;
            },
            3s));
        on(worker, [&] { session.disconnect(); });
        ports.back()->complete_join(join);
        EXPECT_FALSE(session.connected());
    }
    TEST(CallSession, WatchSwitchesAddsAndForgetsEndedStreams) {
        std::mutex mutex;
        std::map<std::string, call::Stream> streams;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session session(worker,
                              {
                                  .on_participant_updated =
                                      [&](auto row) {
                                          std::scoped_lock lock(mutex);
                                          streams[row.key] = row.stream;
                                      },
                              },
                              discard_audio,
                              [&](auto&, auto callbacks) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(callbacks);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(state);
                              });
        const auto stream_of = [&](const std::string& key) {
            std::scoped_lock lock(mutex);
            return streams[key];
        };
        const auto peer = [](const std::string& identity, int version, bool streaming) {
            livekit::ParticipantInfo info;
            info.set_sid("sid" + identity);
            info.set_identity(identity);
            info.set_version(version);
            if (streaming) {
                auto* screen = info.add_tracks();
                screen->set_sid("screen" + identity);
                screen->set_source(livekit::SCREEN_SHARE);
                screen->set_type(livekit::VIDEO);
            }
            return info;
        };
        (void) on(worker, [&] {
            return session.connect({.url = "ws://test", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        auto port = ports.front();
        livekit::JoinResponse join;
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_sid("self");
        *join.add_other_participants() = peer("42", 1, true);
        *join.add_other_participants() = peer("43", 1, true);
        port->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return stream_of("u:43") == call::Stream::Live; }, 3s));

        on(worker, [&] { session.watch("u:42", call::WatchChange::Switch); });
        on(worker, [&] { session.watch("u:43", call::WatchChange::Add); });
        ASSERT_TRUE(test_util::wait_until([&] { return stream_of("u:43") == call::Stream::Watched; }, 3s));
        EXPECT_EQ(stream_of("u:42"), call::Stream::Watched);
        EXPECT_FALSE(port->saw("42:unwatch"));

        on(worker, [&] { session.watch("u:42", call::WatchChange::Switch); });
        ASSERT_TRUE(test_util::wait_until([&] { return stream_of("u:43") == call::Stream::Live; }, 3s));
        EXPECT_TRUE(port->saw("43:unwatch"));
        EXPECT_EQ(stream_of("u:42"), call::Stream::Watched);

        livekit::ParticipantUpdate stopped;
        *stopped.add_participants() = peer("42", 2, false);
        port->callbacks.on_participants(stopped);
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("42:unwatch"); }, 3s));
        livekit::ParticipantUpdate restarted;
        *restarted.add_participants() = peer("42", 3, true);
        port->callbacks.on_participants(restarted);
        ASSERT_TRUE(test_util::wait_until([&] { return stream_of("u:42") == call::Stream::Live; }, 3s));
        on(worker, [&] { session.disconnect(); });
    }
    TEST(CallSession, RejoinKeepsParticipantRowsUntilTheNewRoomSnapshot) {
        std::mutex mutex;
        std::vector<std::string> left;
        std::shared_ptr<PortState> port;
        utils::DelayedWorker worker;
        call::Session session(worker,
                              {.on_participant_left =
                                   [&](const std::string& key) {
                                       std::scoped_lock lock(mutex);
                                       left.push_back(key);
                                   }},
                              discard_audio,
                              [&](auto&, auto callbacks) {
                                  port = std::make_shared<PortState>();
                                  port->callbacks = std::move(callbacks);
                                  return std::make_unique<Port>(port);
                              });
        (void) on(worker, [&] {
            return session.connect({.url = "ws://test", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("self");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("peer");
        peer->set_identity("42");
        peer->set_version(1);
        port->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return session.connected(); }, 3s));
        (void) on(worker, [&] {
            return session.connect({.url = "ws://test", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        port->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return session.connected(); }, 3s));
        std::this_thread::sleep_for(200ms);
        std::scoped_lock lock(mutex);
        EXPECT_TRUE(left.empty());
    }

    TEST(CallSession, ChimesFollowMembershipAndWatchChangesButNotSnapshotsOrReconnects) {
        using Sound = media::NotificationSound;
        std::vector<Sound> chimes;
        std::atomic<bool> audible{false};
        std::atomic<size_t> reports{0};
        std::shared_ptr<PortState> port;
        utils::DelayedWorker worker;
        call::Session session(
            worker,
            {.on_participant_updated = [&](auto) { ++reports; },
             .on_notification = [&](Sound sound) { chimes.push_back(sound); }},
            [&](std::span<const int16_t> samples, int, size_t) {
                if (std::ranges::any_of(samples, [](auto sample) { return sample != 0; }))
                    audible = true;
            },
            [&](auto&, auto callbacks) {
                port = std::make_shared<PortState>();
                port->callbacks = std::move(callbacks);
                return std::make_unique<Port>(port);
            });
        session.media().audio().set_master_volume(0);
        (void) on(worker, [&] {
            return session.connect({.url = "ws://test", .token = "token"}, handlers::User{.id = handlers::UserId{1}});
        });
        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("self");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("peer");
        peer->set_identity("42");
        peer->set_version(1);
        auto* screen = peer->add_tracks();
        screen->set_sid("screen");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);
        port->complete_join(join);
        // Drain the session worker after each event, including events that must stay silent.
        const auto take = [&] { return on(worker, [&] { return std::exchange(chimes, {}); }); };
        EXPECT_EQ(take(), std::vector{Sound::ChannelJoin});
        EXPECT_EQ(reports.load(), 2u);
        ASSERT_TRUE(test_util::wait_until([&] { return audible.load(); }, 3s));

        livekit::ParticipantUpdate unchanged;
        *unchanged.add_participants() = *peer;
        port->callbacks.on_participants(unchanged);
        port->callbacks.on_resumed();
        EXPECT_TRUE(take().empty());

        on(worker, [&] { session.watch("u:42", call::WatchChange::Add); });
        EXPECT_EQ(take(), std::vector{Sound::StreamJoin});
        on(worker, [&] { session.watch("u:42", call::WatchChange::Add); });
        port->callbacks.on_stream_paused(stream_track("screen", "peer", "42", livekit::SCREEN_SHARE), true);
        EXPECT_TRUE(take().empty());

        on(worker, [&] { session.watch("u:42", call::WatchChange::Leave); });
        EXPECT_EQ(take(), std::vector{Sound::StreamLeave});
        on(worker, [&] { session.watch("u:42", call::WatchChange::Add); });
        EXPECT_EQ(take(), std::vector{Sound::StreamJoin});
        livekit::ParticipantUpdate stopped;
        auto* stopped_peer = stopped.add_participants();
        *stopped_peer = *peer;
        stopped_peer->clear_tracks();
        stopped_peer->set_version(2);
        port->callbacks.on_participants(stopped);
        EXPECT_EQ(take(), std::vector{Sound::StreamEnd});

        *stopped_peer->add_tracks() = *screen;
        stopped_peer->set_version(3);
        port->callbacks.on_participants(stopped);
        EXPECT_EQ(take(), std::vector{Sound::StreamStart});
        port->callbacks.on_participants(stopped);
        EXPECT_TRUE(take().empty());

        session.media().audio().set_notification_volume(0);
        on(worker, [&] { session.watch("u:42", call::WatchChange::Add); });
        EXPECT_TRUE(take().empty());
        on(worker, [&] { session.watch("u:42", call::WatchChange::Leave); });
        EXPECT_TRUE(take().empty());
        session.media().audio().set_notification_volume(1);

        livekit::ParticipantUpdate arrival;
        auto* newcomer = arrival.add_participants();
        newcomer->set_sid("newcomer");
        newcomer->set_identity("43");
        newcomer->set_version(1);
        port->callbacks.on_participants(arrival);
        EXPECT_EQ(take(), std::vector{Sound::ChannelJoin});
        newcomer->set_state(livekit::ParticipantInfo::DISCONNECTED);
        newcomer->set_version(2);
        port->callbacks.on_participants(arrival);
        EXPECT_EQ(take(), std::vector{Sound::ChannelLeave});

        (void) on(worker, [&] {
            return session.connect({.url = "ws://next", .token = "next"}, handlers::User{.id = handlers::UserId{1}});
        });
        port->complete_join(join);
        EXPECT_TRUE(take().empty());
        EXPECT_TRUE(session.connected());

        on(worker, [&] { session.disconnect(); });
        EXPECT_EQ(take(), std::vector{Sound::ChannelLeave});
        on(worker, [&] { session.disconnect(); });
        EXPECT_TRUE(take().empty());
    }

    class MigrationChimes : public testing::Test {
    protected:
        using Sound = media::NotificationSound;
        std::vector<Sound> chimes;
        std::vector<call::Stream> peer_streams;
        int removed_screens = 0;
        test_util::EventCollector<uint64_t> connected;
        std::shared_ptr<PortState> port;
        utils::DelayedWorker worker;
        call::Session session{worker,
                              {.on_connected = [this](uint64_t attempt, auto) { connected.push(attempt); },
                               .on_participant_updated =
                                   [this](const call::ParticipantView& row) {
                                       if (!row.self)
                                           peer_streams.push_back(row.stream);
                                   },
                               .on_notification = [this](Sound sound) { chimes.push_back(sound); },
                               .media = {.on_frame_removed =
                                             [this](media::Kind kind, const auto& key) {
                                                 if (kind == media::Kind::Screen && key == "u:2")
                                                     ++removed_screens;
                                             }}},
                              discard_audio,
                              [this](auto&, auto callbacks) {
                                  port = std::make_shared<PortState>();
                                  port->callbacks = std::move(callbacks);
                                  return std::make_unique<Port>(port);
                              },
                              1500ms};
        livekit::JoinResponse join;

        auto take() {
            return on(worker, [&] { return std::exchange(chimes, {}); });
        }

        void SetUp() override {
            join.mutable_participant()->set_sid("blue-self");
            join.mutable_participant()->set_identity("1");
            auto* peer = join.add_other_participants();
            peer->set_sid("blue-peer");
            peer->set_identity("2");
            on(worker, [&] { (void) session.connect({.url = "ws://blue", .token = "t1"}, {}); });
            port->complete_join(join);
            EXPECT_EQ(take(), std::vector{Sound::ChannelJoin});
        }

        void update(bool streaming, bool watching) {
            livekit::ParticipantUpdate update;
            auto* peer = update.add_participants();
            *peer = join.other_participants(0);
            if (streaming) {
                auto* screen = peer->add_tracks();
                screen->set_sid("screen-" + peer->sid());
                screen->set_source(livekit::SCREEN_SHARE);
                screen->set_type(livekit::VIDEO);
            }
            if (watching)
                (*peer->mutable_attributes())["watching"] = R"(["1"])";
            port->callbacks.on_participants(update);
        }

        void migrate(bool missing_peer = false) {
            on(worker, [&] { (void) session.migrate({.url = "ws://green", .token = "t2"}, {}); });
            join.mutable_participant()->set_sid("green-self");
            join.mutable_other_participants(0)->set_sid("green-peer");
            auto snapshot = join;
            if (missing_peer)
                snapshot.clear_other_participants();
            port->callbacks.on_joined(snapshot);
            port->negotiate_sources({livekit::MICROPHONE, livekit::SCREEN_SHARE});
            ASSERT_TRUE(connected.wait_for_count(2, 3s));
            EXPECT_TRUE(take().empty());
        }
    };

    TEST_F(MigrationChimes, SilentPeerArrivingAfterHandoffDoesNotRejoinTheChannel) {
        ASSERT_NO_FATAL_FAILURE(migrate(true));
        update(false, false);
        EXPECT_TRUE(take().empty());
    }

    TEST_F(MigrationChimes, PreviousRecoveryDeadlineCannotEndANewMigration) {
        update(true, false);
        on(worker, [&] { session.watch("u:2", call::WatchChange::Add); });
        take();
        ASSERT_NO_FATAL_FAILURE(migrate());
        livekit::LeaveRequest leave;
        leave.set_reason(livekit::MIGRATION);
        leave.set_action(livekit::LeaveRequest::RECONNECT);
        port->callbacks.on_leave(leave);
        auto elapsed = std::make_shared<test_util::EventCollector<bool>>();
        worker.schedule_after(1600ms, [elapsed] { elapsed->push(true); });
        ASSERT_TRUE(elapsed->wait_for_count(1, 3s));
        EXPECT_TRUE(take().empty());
        EXPECT_FALSE(port->saw("2:unwatch"));
        update(true, false);
        EXPECT_TRUE(take().empty());
        EXPECT_EQ(peer_streams.back(), call::Stream::Watched);
    }

    TEST_F(MigrationChimes, ViewerHearsOnlyRealChangesAfterDelayedScreenRecovery) {
        update(true, false);
        EXPECT_EQ(take(), std::vector{Sound::StreamStart});
        on(worker, [&] { session.watch("u:2", call::WatchChange::Add); });
        EXPECT_EQ(take(), std::vector{Sound::StreamJoin});
        ASSERT_NO_FATAL_FAILURE(migrate());
        EXPECT_FALSE(port->saw("2:unwatch"));
        update(true, false);
        EXPECT_TRUE(take().empty());
        EXPECT_EQ(port->count("2:watch"), 1u);
        EXPECT_EQ(peer_streams.back(), call::Stream::Watched);
        EXPECT_EQ(std::ranges::count(peer_streams, call::Stream::Off), 1);

        on(worker, [&] { session.watch("u:2", call::WatchChange::Leave); });
        EXPECT_EQ(take(), std::vector{Sound::StreamLeave});
        update(false, false);
        EXPECT_EQ(take(), std::vector{Sound::StreamEnd});
        update(true, false);
        EXPECT_EQ(take(), std::vector{Sound::StreamStart});
    }

    TEST_F(MigrationChimes, PublisherHearsOnlyRealChangesAfterDelayedViewerRecovery) {
        media::detail::ScreenSharingTestAccess::start(session.media().sharing());
        EXPECT_EQ(take(), std::vector{Sound::StreamStart});
        update(false, true);
        EXPECT_EQ(take(), std::vector{Sound::StreamJoin});
        livekit::LeaveRequest leave;
        leave.set_reason(livekit::MIGRATION);
        leave.set_action(livekit::LeaveRequest::RECONNECT);
        port->callbacks.on_leave(leave);
        livekit::ParticipantUpdate departure;
        auto* viewer = departure.add_participants();
        *viewer = join.other_participants(0);
        viewer->set_state(livekit::ParticipantInfo::DISCONNECTED);
        port->callbacks.on_participants(departure);
        EXPECT_TRUE(take().empty());
        ASSERT_NO_FATAL_FAILURE(migrate(true));
        update(false, true);
        EXPECT_TRUE(take().empty());
        update(false, false);
        EXPECT_EQ(take(), std::vector{Sound::StreamLeave});
        update(false, true);
        EXPECT_EQ(take(), std::vector{Sound::StreamJoin});
    }

    TEST_F(MigrationChimes, MutedPublisherMissingFromStandbyJoinKeepsPreferencesBeforePlayback) {
        update(true, false);
        session.peer_sound().set_muted("u:2", media::Kind::Voice, true);
        session.peer_sound().set_muted("u:2", media::Kind::Screen, true);
        EXPECT_EQ(take(), std::vector{Sound::StreamStart});
        ASSERT_NO_FATAL_FAILURE(migrate(true));
        {
            std::scoped_lock lock(port->mutex);
            const auto unmute = std::ranges::find(port->calls, "playback-unmuted");
            ASSERT_NE(unmute, port->calls.end());
            EXPECT_LT(std::ranges::find(port->calls, "2:mute-voice"), unmute);
            EXPECT_LT(std::ranges::find(port->calls, "2:mute-screen"), unmute);
        }
        update(true, false);
        EXPECT_TRUE(take().empty());
    }

    TEST_F(MigrationChimes, MissingScreenExpiresOnceWithoutDelayingLocalActions) {
        update(true, false);
        EXPECT_EQ(take(), std::vector{Sound::StreamStart});
        on(worker, [&] { session.watch("u:2", call::WatchChange::Add); });
        EXPECT_EQ(take(), std::vector{Sound::StreamJoin});
        ASSERT_NO_FATAL_FAILURE(migrate());
        on(worker, [&] { session.watch("u:2", call::WatchChange::Leave); });
        EXPECT_EQ(take(), std::vector{Sound::StreamLeave});
        media::detail::ScreenSharingTestAccess::start(session.media().sharing());
        EXPECT_EQ(take(), std::vector{Sound::StreamStart});
        ASSERT_TRUE(test_util::wait_until([&] { return on(worker, [&] { return !chimes.empty(); }); }, 3s));
        EXPECT_EQ(take(), std::vector{Sound::StreamEnd});
        EXPECT_EQ(on(worker, [&] { return removed_screens; }), 1);
        update(false, false);
        EXPECT_TRUE(take().empty());
        update(true, false);
        EXPECT_EQ(take(), std::vector{Sound::StreamStart});
        EXPECT_EQ(port->count("2:watch"), 1u);
    }

    TEST_F(MigrationChimes, OverlapRestoresBothSubscriptionsAndCancellationEndsReconciliation) {
        update(true, false);
        on(worker, [&] { session.watch("u:2", call::WatchChange::Add); });
        EXPECT_EQ(take(), (std::vector{Sound::StreamStart, Sound::StreamJoin}));
        const auto primary = port;
        on(worker, [&] { (void) session.migrate({.url = "ws://green", .token = "t2"}, {}); });
        livekit::ParticipantUpdate update;
        auto* peer = update.add_participants();
        *peer = join.other_participants(0);
        primary->callbacks.on_participants(update);
        EXPECT_TRUE(take().empty());
        auto* screen = peer->add_tracks();
        screen->set_sid("replacement-screen");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);
        primary->callbacks.on_participants(update);
        EXPECT_TRUE(take().empty());
        EXPECT_EQ(primary->count("2:watch"), 1u);
        EXPECT_EQ(port->count("2:watch"), 1u);
        EXPECT_FALSE(port->saw("2:unwatch"));
        port->callbacks.on_closed(std::nullopt);
        peer->clear_tracks();
        primary->callbacks.on_participants(update);
        EXPECT_EQ(take(), std::vector{Sound::StreamEnd});
    }

    class CallControllerStreamFocus : public testing::Test {
    protected:
        void SetUp() override {
            controller = std::make_unique<call::CallController>(
                [&](auto&, auto callbacks) {
                    auto state = std::make_shared<PortState>();
                    state->callbacks = std::move(callbacks);
                    std::scoped_lock lock(mutex);
                    port_state = state;
                    return std::make_unique<Port>(state);
                },
                call::CallController::Callbacks{
                    .on_participant_updated =
                        [&](auto, auto row) {
                            std::scoped_lock lock(mutex);
                            rows[row.key] = std::move(row);
                        },
                    .on_participant_left =
                        [&](auto, const auto& key) {
                            std::scoped_lock lock(mutex);
                            rows.erase(key);
                        },
                    .on_focus_changed =
                        [&](auto, const auto& next) {
                            std::scoped_lock lock(mutex);
                            focus = next;
                        },
                    .on_token_needed =
                        [&](auto id, auto request, auto) {
                            controller->provide_token(id,
                                                      request,
                                                      handlers::LiveKitToken{.url = "ws://test", .token = "token"});
                        },
                },
                call::CallDelays{.jitter = 0ms},
                call::CallJitter{},
                discard_audio);
            id = controller->join(handlers::ServerId{1},
                                  handlers::ChannelId{1},
                                  handlers::User{.id = handlers::UserId{1}});
            ASSERT_TRUE(test_util::wait_until([&] { return port() != nullptr; }, 3s));
            livekit::JoinResponse join;
            join.mutable_participant()->set_sid("self");
            join.mutable_participant()->set_identity("1");
            *join.add_other_participants() = peer("42", 1, true);
            *join.add_other_participants() = peer("43", 1, true);
            port()->complete_join(join);
            ASSERT_TRUE(test_util::wait_until([&] { return row("u:43").stream == call::Stream::Live; }, 3s));
            controller->open_stream(id, "u:42");
            ASSERT_TRUE(test_util::wait_until([&] { return row("u:42").stream == call::Stream::Watched; }, 3s));
        }

        void TearDown() override { controller->shutdown(); }

        static livekit::ParticipantInfo peer(const std::string& identity, int version, bool streaming) {
            livekit::ParticipantInfo info;
            info.set_sid("sid" + identity);
            info.set_identity(identity);
            info.set_version(version);
            if (streaming) {
                auto* screen = info.add_tracks();
                screen->set_sid("screen" + identity + "-" + std::to_string(version));
                screen->set_source(livekit::SCREEN_SHARE);
                screen->set_type(livekit::VIDEO);
            }
            return info;
        }

        void publish(bool streaming, int version) { update(peer("42", version, streaming)); }

        void update(livekit::ParticipantInfo participant) {
            livekit::ParticipantUpdate update;
            *update.add_participants() = std::move(participant);
            port()->callbacks.on_participants(update);
        }

        std::shared_ptr<PortState> port() {
            std::scoped_lock lock(mutex);
            return port_state;
        }

        call::ParticipantView row(const std::string& key) {
            std::scoped_lock lock(mutex);
            return rows[key];
        }

        bool focused(call::Focus expected) {
            std::scoped_lock lock(mutex);
            return focus == expected;
        }

        std::mutex mutex;
        std::map<std::string, call::ParticipantView> rows;
        call::Focus focus = call::NoFocus{};
        std::shared_ptr<PortState> port_state;
        std::unique_ptr<call::CallController> controller;
        call::CallId id = 0;
    };

    TEST_F(CallControllerStreamFocus, ProxySwitchReplacesTransportAndKeepsStreamSubscription) {
        const auto original = port();
        controller->route_changed(id, true);
        ASSERT_TRUE(test_util::wait_until([&] { return port() != original && port()->saw("ws://test"); }, 3s));
        EXPECT_TRUE(original->is_closed());
        EXPECT_EQ(original->count("disconnect"), 1u);
        EXPECT_TRUE(port()->saw("42:watch"));
    }

    TEST_F(CallControllerStreamFocus, RestartRewatchesOnceAndPreservesOtherWatches) {
        publish(false, 2);
        ASSERT_TRUE(test_util::wait_until(
            [&] { return focused(call::StreamFocus{.key = "u:42", .phase = call::StreamFocus::Phase::Ended}); },
            3s));
        EXPECT_EQ(port()->count("42:unwatch"), 1u);
        controller->watch(id, "u:43", call::WatchChange::Add);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:43").stream == call::Stream::Watched; }, 3s));
        EXPECT_TRUE(focused(call::StreamFocus{.key = "u:42", .phase = call::StreamFocus::Phase::Ended}));

        publish(true, 3);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return row("u:42").stream == call::Stream::Watched &&
                       focused(call::StreamFocus{.key = "u:42", .phase = call::StreamFocus::Phase::Live});
            },
            3s));
        EXPECT_EQ(row("u:43").stream, call::Stream::Watched);
        publish(true, 3);
        port()->callbacks.on_stream_paused(stream_track("screen42-3", "sid42", "42", livekit::SCREEN_SHARE), true);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:42").screen_paused; }, 3s));
        controller->shutdown();
        EXPECT_EQ(port()->count("42:watch"), 2u);
        EXPECT_EQ(port()->count("43:watch"), 1u);
        EXPECT_FALSE(port()->saw("43:unwatch"));
    }

    TEST_F(CallControllerStreamFocus, ReturningPublishersRestoreOnlyPreviouslyWatchedScreens) {
        controller->set_restore_stream_focus(id, true);
        controller->watch(id, "u:43", call::WatchChange::Add);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:43").stream == call::Stream::Watched; }, 3s));

        publish(false, 2);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:42").stream == call::Stream::Off; }, 3s));
        for (const auto* identity : {"42", "43"}) {
            auto departed = peer(identity, 3, false);
            departed.set_state(livekit::ParticipantInfo::DISCONNECTED);
            update(departed);
        }
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:43").peer_id.empty(); }, 3s));
        EXPECT_EQ(port()->count("42:unwatch"), 1u);
        EXPECT_EQ(port()->count("43:unwatch"), 1u);

        for (const auto* identity : {"42", "43", "44"}) {
            const std::string account(identity);
            const bool previously_watched = account != "44";
            auto returned = peer(identity, 1, false);
            returned.set_sid("returning-" + account);
            auto* camera = returned.add_tracks();
            camera->set_sid("camera-" + account);
            camera->set_source(livekit::CAMERA);
            camera->set_type(livekit::VIDEO);
            update(returned);
            const auto key = "u:" + account;
            ASSERT_TRUE(test_util::wait_until([&] { return row(key).peer_id == returned.sid(); }, 3s));
            EXPECT_EQ(row(key).stream, call::Stream::Off);
            EXPECT_EQ(port()->count(account + ":watch"), previously_watched ? 1u : 0u);

            auto share = peer(identity, 2, true);
            *returned.add_tracks() = share.tracks(0);
            returned.set_version(2);
            update(returned);
            ASSERT_TRUE(test_util::wait_until([&] { return call::streaming(row(key).stream); }, 3s));
            EXPECT_EQ(row(key).stream, previously_watched ? call::Stream::Watched : call::Stream::Live);
            update(returned);
        }
        ASSERT_TRUE(test_util::wait_until([&] { return focused(call::StreamFocus{.key = "u:42"}); }, 3s));
        controller->shutdown();
        EXPECT_EQ(port()->count("42:watch"), 2u);
        EXPECT_EQ(port()->count("43:watch"), 2u);
        EXPECT_FALSE(port()->saw("44:watch"));
    }

    TEST_F(CallControllerStreamFocus, LeavingOrSwitchingWhilePublishersAreAbsentCancelsRestoration) {
        controller->watch(id, "u:43", call::WatchChange::Add);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:43").stream == call::Stream::Watched; }, 3s));
        update(peer("44", 1, true));
        for (const auto* identity : {"42", "43"}) {
            auto departed = peer(identity, 2, false);
            departed.set_state(livekit::ParticipantInfo::DISCONNECTED);
            update(departed);
        }
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:43").peer_id.empty(); }, 3s));

        controller->watch(id, "u:42", call::WatchChange::Leave);
        auto returned = peer("42", 1, true);
        returned.set_sid("returning-42");
        update(returned);
        ASSERT_TRUE(test_util::wait_until([&] { return call::streaming(row("u:42").stream); }, 3s));
        EXPECT_EQ(row("u:42").stream, call::Stream::Live);

        controller->watch(id, "u:44", call::WatchChange::Switch);
        returned = peer("43", 1, true);
        returned.set_sid("returning-43");
        update(returned);
        ASSERT_TRUE(test_util::wait_until([&] { return call::streaming(row("u:43").stream); }, 3s));
        EXPECT_EQ(row("u:43").stream, call::Stream::Live);
        EXPECT_EQ(row("u:44").stream, call::Stream::Watched);
        controller->shutdown();
        EXPECT_EQ(port()->count("42:watch"), 1u);
        EXPECT_EQ(port()->count("43:watch"), 1u);
    }

    TEST_F(CallControllerStreamFocus, LateSubscriptionFailureFromReplacedParticipantKeepsTheCurrentStreamOpen) {
        auto old = peer("42", 1, true);
        auto current = peer("42", 1, true);
        current.set_sid("sid42-next");
        current.set_joined_at(10);
        current.mutable_tracks(0)->set_sid("screen42-next");
        livekit::ParticipantUpdate update;
        *update.add_participants() = current;
        port()->callbacks.on_participants(update);
        ASSERT_TRUE(test_util::wait_until(
            [&] { return row("u:42").peer_id == current.sid() && row("u:42").stream == call::Stream::Watched; },
            3s));

        old.set_version(100);
        old.set_state(livekit::ParticipantInfo::ACTIVE);
        *update.mutable_participants(0) = old;
        port()->callbacks.on_participants(update);
        old.set_version(101);
        old.set_state(livekit::ParticipantInfo::DISCONNECTED);
        *update.mutable_participants(0) = old;
        port()->callbacks.on_participants(update);
        port()->callbacks.on_subscription_failed(stream_track("screen42-1", old.sid(), "42", livekit::SCREEN_SHARE));
        // The second participant's pause is a worker barrier after the late failure.
        port()->callbacks.on_stream_paused(stream_track("screen43-1", "sid43", "43", livekit::SCREEN_SHARE), true);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:43").screen_paused; }, 3s));

        EXPECT_EQ(row("u:42").peer_id, current.sid());
        EXPECT_EQ(row("u:42").stream, call::Stream::Watched);
        EXPECT_TRUE(focused(call::StreamFocus{.key = "u:42", .phase = call::StreamFocus::Phase::Live}));
        EXPECT_FALSE(port()->saw("42:unwatch"));
    }

    TEST_F(CallControllerStreamFocus, LateSubscriptionFailureFromReplacedPublicationKeepsTheCurrentStreamOpen) {
        publish(true, 2);
        port()->callbacks.on_stream_paused(stream_track("screen42-2", "sid42", "42", livekit::SCREEN_SHARE), true);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:42").screen_paused; }, 3s));

        port()->callbacks.on_subscription_failed(stream_track("screen42-1", "sid42", "42", livekit::SCREEN_SHARE));
        port()->callbacks.on_stream_paused(stream_track("screen43-1", "sid43", "43", livekit::SCREEN_SHARE), true);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:43").screen_paused; }, 3s));

        EXPECT_EQ(row("u:42").stream, call::Stream::Watched);
        EXPECT_TRUE(focused(call::StreamFocus{.key = "u:42", .phase = call::StreamFocus::Phase::Live}));
        EXPECT_FALSE(port()->saw("42:unwatch"));
    }

    TEST_F(CallControllerStreamFocus, ChannelMediaReachesThePortAndSurvivesARejoin) {
        EXPECT_TRUE(port()->saw("media:0:0"));
        controller->set_channel_media(id, {.voice_bitrate = 32, .stream_audio_bitrate = 96, .stream_max_height = 720});
        ASSERT_TRUE(test_util::wait_until([&] { return port()->saw("media:32:96"); }, 3s));
        const auto old = port();
        controller->set_publishing_permissions(id, true, true, true, true);
        ASSERT_TRUE(test_util::wait_until([&] { return port() != old && port()->saw("media:32:96"); }, 5s));
    }

    TEST_F(CallControllerStreamFocus, SwitchingWatchesCancelsAutomaticRewatch) {
        publish(false, 2);
        ASSERT_TRUE(test_util::wait_until(
            [&] { return focused(call::StreamFocus{.key = "u:42", .phase = call::StreamFocus::Phase::Ended}); },
            3s));
        controller->watch(id, "u:43", call::WatchChange::Switch);
        ASSERT_TRUE(test_util::wait_until(
            [&] { return focused(call::NoFocus{}) && row("u:43").stream == call::Stream::Watched; },
            3s));
        publish(true, 3);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:42").stream == call::Stream::Live; }, 3s));
        controller->shutdown();
        EXPECT_EQ(port()->count("42:watch"), 1u);
        EXPECT_EQ(row("u:43").stream, call::Stream::Watched);
        EXPECT_TRUE(focused(call::NoFocus{}));
    }

    TEST_F(CallControllerStreamFocus, ClearingFocusCancelsAutomaticRewatch) {
        publish(false, 2);
        ASSERT_TRUE(test_util::wait_until(
            [&] { return focused(call::StreamFocus{.key = "u:42", .phase = call::StreamFocus::Phase::Ended}); },
            3s));
        controller->clear_focus(id);
        ASSERT_TRUE(test_util::wait_until([&] { return focused(call::NoFocus{}); }, 3s));
        publish(true, 3);
        ASSERT_TRUE(test_util::wait_until([&] { return row("u:42").stream == call::Stream::Live; }, 3s));
        controller->shutdown();
        EXPECT_EQ(port()->count("42:watch"), 1u);
        EXPECT_TRUE(focused(call::NoFocus{}));
    }

    TEST(CallController, ServerLeaveActionsAndOldSessionEvents) {
        std::mutex mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::vector<call::Phase> phases;
        std::atomic<int> tokens{0};
        std::unique_ptr<call::CallController> controller;
        controller = std::make_unique<call::CallController>(
            [&](auto&, auto callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                std::scoped_lock lock(mutex);
                ports.push_back(state);
                return std::make_unique<Port>(state);
            },
            call::CallController::Callbacks{
                .on_state_changed =
                    [&](auto, const auto& phase, auto, auto, auto) {
                        std::scoped_lock lock(mutex);
                        phases.push_back(phase);
                    },
                .on_token_needed =
                    [&](auto call, auto request, auto) {
                        ++tokens;
                        controller->provide_token(call,
                                                  request,
                                                  handlers::LiveKitToken{.url = "ws://test", .token = "token"});
                    },
            },
            call::CallDelays{.jitter = 0ms},
            call::CallJitter{},
            discard_audio);
        const auto port_at = [&](size_t index) {
            std::scoped_lock lock(mutex);
            return index < ports.size() ? ports[index] : nullptr;
        };
        const auto connected = [&] {
            std::scoped_lock lock(mutex);
            return std::ranges::count_if(phases, [](const auto& phase) {
                return std::holds_alternative<call::Connected>(phase);
            });
        };
        const auto ended = [&] {
            std::scoped_lock lock(mutex);
            return !phases.empty() && std::holds_alternative<call::Ended>(phases.back());
        };
        (void) controller->join(handlers::ServerId{1}, handlers::ChannelId{1}, {});
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(0) != nullptr; }, 3s));
        auto first = port_at(0);
        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("self");
        join.mutable_participant()->set_identity("1");
        first->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected() == 1; }, 3s));
        livekit::LeaveRequest leave;
        leave.set_action(livekit::LeaveRequest::RESUME);
        first->callbacks.on_leave(leave);
        ASSERT_TRUE(test_util::wait_until([&] { return first->saw("resume"); }, 3s));
        EXPECT_EQ(tokens.load(), 1);
        first->callbacks.on_resumed();
        leave.set_action(livekit::LeaveRequest::RECONNECT);
        first->callbacks.on_leave(leave);
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(1) != nullptr; }, 3s));
        EXPECT_EQ(tokens.load(), 2);
        first->complete_join(join);
        port_at(1)->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected() == 2; }, 3s));
        leave.set_action(livekit::LeaveRequest::DISCONNECT);
        leave.set_reason(livekit::SERVER_SHUTDOWN);
        port_at(1)->callbacks.on_leave(leave);
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(2) != nullptr; }, 3s));
        EXPECT_EQ(tokens.load(), 3);
        EXPECT_FALSE(ended());
        port_at(2)->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected() == 3; }, 3s));
        leave.set_reason(livekit::ROOM_DELETED);
        port_at(2)->callbacks.on_leave(leave);
        ASSERT_TRUE(test_util::wait_until(ended, 3s));
        {
            std::scoped_lock lock(mutex);
            EXPECT_EQ(std::get<call::Ended>(phases.back()).server_reason, livekit::ROOM_DELETED);
        }
        (void) controller->join(handlers::ServerId{1}, handlers::ChannelId{1}, {});
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(3) != nullptr; }, 3s));
        port_at(3)->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected() == 4; }, 3s));
        leave.set_action(livekit::LeaveRequest::RECONNECT);
        leave.set_reason(livekit::DUPLICATE_IDENTITY);
        port_at(3)->callbacks.on_leave(leave);
        ASSERT_TRUE(test_util::wait_until(ended, 3s));
        {
            std::scoped_lock lock(mutex);
            EXPECT_EQ(std::get<call::Ended>(phases.back()).why, call::EndReason::SessionReplaced);
        }
        (void) controller->join(handlers::ServerId{1}, handlers::ChannelId{1}, {});
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(4) != nullptr; }, 3s));
        port_at(4)->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected() == 5; }, 3s));
        leave.set_action(livekit::LeaveRequest::DISCONNECT);
        leave.set_reason(livekit::USER_UNAVAILABLE);
        port_at(4)->callbacks.on_leave(leave);
        ASSERT_TRUE(test_util::wait_until(ended, 3s));
        {
            std::scoped_lock lock(mutex);
            EXPECT_EQ(std::get<call::Ended>(phases.back()).why, call::EndReason::Afk);
        }
        controller->shutdown();
    }

    TEST_F(MigrationChimes, KeepsWatchingWhileTheMigrationTokenIsInFlight) {
        update(true, false);
        on(worker, [&] { session.watch("u:2", call::WatchChange::Add); });
        take();
        const auto primary = port;
        livekit::LeaveRequest leave;
        leave.set_reason(livekit::MIGRATION);
        leave.set_action(livekit::LeaveRequest::RECONNECT);
        primary->callbacks.on_leave(leave);
        update(false, false);
        EXPECT_TRUE(take().empty());
        EXPECT_EQ(peer_streams.back(), call::Stream::Watched);
        EXPECT_FALSE(primary->saw("2:unwatch"));
        ASSERT_NO_FATAL_FAILURE(migrate());
        update(true, false);
        EXPECT_TRUE(take().empty());
        EXPECT_EQ(port->count("2:watch"), 1u);
        EXPECT_FALSE(port->saw("2:unwatch"));
        EXPECT_EQ(peer_streams.back(), call::Stream::Watched);
    }

    TEST_F(MigrationChimes, WaitsForCurrentVoiceAndWatchedAudioDespiteVideoOrOtherSpeakers) {
        update(true, false);
        on(worker, [&] { session.watch("u:2", call::WatchChange::Add); });
        take();
        const auto primary = port;
        std::array<int16_t, media::kFramesPer10ms> pcm{};
        const auto play =
            [&](const auto& source, const media::LiveKitTrack& track, int blocks, int16_t amplitude = 1000) {
                pcm.fill(amplitude);
                for (int i = 0; i < blocks; ++i)
                    source->deliver_audio(
                        track,
                        {.samples = pcm, .sample_rate_hz = media::kSampleRateHz, .channels = 1, .frames = pcm.size()});
            };
        const auto voice = stream_track("old-mic", "blue-peer", "2", livekit::MICROPHONE);
        const auto audio = stream_track("old-audio", "blue-peer", "2", livekit::SCREEN_SHARE_AUDIO);
        play(primary, voice, 1);
        play(primary, audio, 1);
        on(worker, [&] { (void) session.migrate({.url = "ws://green", .token = "t2"}, {}); });
        auto* peer = join.mutable_other_participants(0);
        peer->set_sid("green-peer");
        const auto mic = stream_track("mic", "green-peer", "2", livekit::MICROPHONE);
        const auto share = stream_track("audio", "green-peer", "2", livekit::SCREEN_SHARE_AUDIO);
        const auto video = stream_track("video", "green-peer", "2", livekit::SCREEN_SHARE);
        for (const auto* track : {&mic, &share, &video}) *peer->add_tracks() = track->info;
        port->callbacks.on_joined(join);
        port->microphone_negotiated();
        port->deliver_video(video, {});
        play(port, stream_track("other", "third", "3", livekit::MICROPHONE), 4);
        play(port, share, 3);
        play(port, mic, 2);
        play(port, mic, 1, 0);
        play(port, mic, 2);
        on(worker, [] {});
        EXPECT_FALSE(primary->is_closed());
        EXPECT_FALSE(port->saw("playback-unmuted"));
        port->callbacks.on_track_removed(share);
        play(port, mic, 1);
        on(worker, [] {});
        EXPECT_FALSE(primary->is_closed());
        play(port, share, 3);
        ASSERT_TRUE(connected.wait_for_count(2, 1s));
        EXPECT_TRUE(take().empty());
        EXPECT_TRUE(port->saw("playback-unmuted"));
        EXPECT_FALSE(primary->is_closed());
        ASSERT_TRUE(test_util::wait_until([&] { return primary->is_closed(); }, 2s));
    }

    TEST(CallController, LiveMigrationMakeBeforeBreakHandoff) {
        std::mutex mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::vector<call::Phase> phases;
        std::atomic<int> tokens{0};
        std::unique_ptr<call::CallController> controller;
        controller = std::make_unique<call::CallController>(
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                {
                    std::scoped_lock lock(mutex);
                    ports.push_back(state);
                }
                return std::make_unique<Port>(std::move(state));
            },
            call::CallController::Callbacks{
                .on_state_changed =
                    [&](call::CallId,
                        const call::Phase& phase,
                        handlers::ServerId,
                        handlers::ChannelId,
                        std::optional<int64_t>) {
                        std::scoped_lock lock(mutex);
                        phases.push_back(phase);
                    },
                .on_token_needed =
                    [&](call::CallId call, uint64_t request, api::Freshness) {
                        const int n = ++tokens;
                        controller->provide_token(
                            call,
                            request,
                            handlers::LiveKitToken{.url = n == 1 ? "ws://blue" : "ws://green", .token = "tok"});
                    },
            },
            call::CallDelays{.jitter = 0ms});

        auto port_at = [&](size_t index) -> std::shared_ptr<PortState> {
            std::scoped_lock lock(mutex);
            return index < ports.size() ? ports[index] : nullptr;
        };

        (void) controller->join(handlers::ServerId{1}, handlers::ChannelId{1}, {});
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(0) != nullptr; }, 3s));
        auto blue = port_at(0);

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("self");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("peer-2");
        peer->set_identity("2");
        peer->set_state(livekit::ParticipantInfo::ACTIVE);
        blue->callbacks.on_joined(join);
        blue->callbacks.on_ready();

        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                return !phases.empty() && std::holds_alternative<call::Connected>(phases.back());
            },
            3s));
        {
            std::scoped_lock lock(mutex);
            phases.clear();
        }

        // Server initiates non-destructive live migration on blue
        livekit::LeaveRequest mig;
        mig.set_reason(livekit::MIGRATION);
        mig.set_action(livekit::LeaveRequest::RECONNECT);
        blue->callbacks.on_leave(mig);

        // Standby green port must be dialed with playback muted while blue stays 100% alive
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(1) != nullptr; }, 3s));
        auto green = port_at(1);
        ASSERT_TRUE(test_util::wait_until([&] { return green->saw("ws://green"); }, 3s));
        EXPECT_TRUE(green->saw("playback-muted"));
        EXPECT_FALSE(blue->saw("disconnect"));
        EXPECT_FALSE(blue->saw("playback-muted"));

        // The first participant can finish negotiation before their peer reaches green.
        livekit::JoinResponse empty_green;
        *empty_green.mutable_participant() = join.participant();
        green->callbacks.on_joined(empty_green);
        ASSERT_TRUE(test_util::wait_until([&] { return green->saw("check-handoff"); }, 3s));
        EXPECT_FALSE(blue->saw("disconnect"));

        green->microphone_negotiated();
        livekit::ParticipantUpdate unrelated;
        auto* newcomer = unrelated.add_participants();
        newcomer->set_sid("green-new");
        newcomer->set_identity("3");
        newcomer->set_state(livekit::ParticipantInfo::ACTIVE);
        green->callbacks.on_participants(unrelated);
        EXPECT_FALSE(test_util::wait_until([&] { return green->saw("playback-unmuted"); }, 1500ms));
        EXPECT_FALSE(blue->saw("disconnect"));
        livekit::ParticipantUpdate arrival;
        *arrival.add_participants() = *peer;
        arrival.mutable_participants(0)->set_sid("green-peer");
        green->callbacks.on_participants(arrival);
        std::array<int16_t, 960> pcm{};
        pcm.fill(1000);
        green->callbacks.on_audio(stream_track("trk-audio", "green-peer", "2", livekit::MICROPHONE),
                                  media::DecodedAudioFrameView{.samples = pcm, .sample_rate_hz = 48000, .channels = 1});

        ASSERT_TRUE(test_util::wait_until([&] { return green->saw("playback-unmuted"); }, 3s));
        ASSERT_TRUE(test_util::wait_until([&] { return blue->saw("disconnect"); }, 3s));
        EXPECT_FALSE(blue->saw("playback-muted"));

        // UI phase never regressed to Reconnecting at any point during migration!
        {
            std::scoped_lock lock(mutex);
            for (const auto& phase : phases) {
                EXPECT_TRUE(std::holds_alternative<call::Connected>(phase));
            }
        }

        controller->shutdown();
    }

    TEST(CallController, LiveMigrationEdgeCasesAsyncPeerOldDropStandbyFailAndLeave) {
        // Case A: Async peer migration (green joins before peer arrives -> blue stays alive)
        //         + old blue drops mid-migration -> green still completes cleanly.
        {
            std::mutex mutex;
            std::vector<std::shared_ptr<PortState>> ports;
            std::atomic<int> tokens{0};
            std::unique_ptr<call::CallController> controller;
            controller = std::make_unique<call::CallController>(
                [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks callbacks) {
                    auto state = std::make_shared<PortState>();
                    state->callbacks = std::move(callbacks);
                    std::scoped_lock lock(mutex);
                    ports.push_back(state);
                    return std::make_unique<Port>(std::move(state));
                },
                call::CallController::Callbacks{
                    .on_token_needed =
                        [&](call::CallId call, uint64_t request, api::Freshness) {
                            const int n = ++tokens;
                            controller->provide_token(
                                call,
                                request,
                                handlers::LiveKitToken{.url = n == 1 ? "ws://blue" : "ws://green", .token = "tok"});
                        },
                },
                call::CallDelays{.jitter = 0ms});

            auto port_at = [&](size_t idx) -> std::shared_ptr<PortState> {
                std::scoped_lock lock(mutex);
                return idx < ports.size() ? ports[idx] : nullptr;
            };

            (void) controller->join(handlers::ServerId{1}, handlers::ChannelId{1}, {});
            ASSERT_TRUE(test_util::wait_until([&] { return port_at(0) != nullptr; }, 3s));
            auto blue = port_at(0);

            livekit::JoinResponse blue_join;
            blue_join.mutable_participant()->set_sid("self");
            blue_join.mutable_participant()->set_identity("1");
            auto* peer = blue_join.add_other_participants();
            peer->set_sid("peer-2");
            peer->set_identity("2");
            blue->callbacks.on_joined(blue_join);
            blue->callbacks.on_ready();
            std::this_thread::sleep_for(30ms);

            livekit::LeaveRequest mig;
            mig.set_reason(livekit::MIGRATION);
            mig.set_action(livekit::LeaveRequest::RECONNECT);
            blue->callbacks.on_leave(mig);
            // Duplicate migration trigger must be ignored (no 3rd port created)
            blue->callbacks.on_leave(mig);

            ASSERT_TRUE(test_util::wait_until([&] { return port_at(1) != nullptr; }, 3s));
            auto green = port_at(1);
            ASSERT_TRUE(test_util::wait_until([&] { return green->saw("ws://green"); }, 3s));

            // Green joins BEFORE peer-2 has arrived (other_participants is empty!):
            // blue MUST stay alive because standby_had_peers == true!
            livekit::JoinResponse empty_green_join;
            empty_green_join.mutable_participant()->set_sid("self-g");
            empty_green_join.mutable_participant()->set_identity("1");
            green->callbacks.on_joined(empty_green_join);
            std::this_thread::sleep_for(40ms);
            EXPECT_FALSE(blue->saw("disconnect"));
            EXPECT_EQ(port_at(2), nullptr);

            // Now suppose old blue drops while green is waiting -> green must NOT be cancelled
            blue->callbacks.on_closed(std::nullopt);
            ASSERT_TRUE(test_util::wait_until([&] { return blue->saw("disconnect"); }, 3s));

            // Peer-2 arrives on green, transport + mic ready, and sends first audio -> green commits & unmutes!
            green->microphone_negotiated();
            std::array<int16_t, 960> pcm{};
            pcm.fill(500);
            green->callbacks.on_audio(
                stream_track("trk-a", "peer-2", "2", livekit::MICROPHONE),
                media::DecodedAudioFrameView{.samples = pcm, .sample_rate_hz = 48000, .channels = 1});
            ASSERT_TRUE(test_util::wait_until([&] { return green->saw("playback-unmuted"); }, 3s));
            EXPECT_EQ(port_at(2), nullptr);

            controller->shutdown();
        }

        // Case B: User calls leave() mid-migration -> BOTH blue and green disconnect cleanly.
        {
            std::mutex mutex;
            std::vector<std::shared_ptr<PortState>> ports;
            std::atomic<int> tokens{0};
            std::unique_ptr<call::CallController> controller;
            controller = std::make_unique<call::CallController>(
                [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks callbacks) {
                    auto state = std::make_shared<PortState>();
                    state->callbacks = std::move(callbacks);
                    std::scoped_lock lock(mutex);
                    ports.push_back(state);
                    return std::make_unique<Port>(std::move(state));
                },
                call::CallController::Callbacks{
                    .on_token_needed =
                        [&](call::CallId call, uint64_t request, api::Freshness) {
                            const int n = ++tokens;
                            controller->provide_token(
                                call,
                                request,
                                handlers::LiveKitToken{.url = n == 1 ? "ws://blue" : "ws://green", .token = "tok"});
                        },
                },
                call::CallDelays{.jitter = 0ms});

            auto port_at = [&](size_t idx) -> std::shared_ptr<PortState> {
                std::scoped_lock lock(mutex);
                return idx < ports.size() ? ports[idx] : nullptr;
            };

            const auto call_id = controller->join(handlers::ServerId{1}, handlers::ChannelId{1}, {});
            ASSERT_TRUE(test_util::wait_until([&] { return port_at(0) != nullptr; }, 3s));
            auto blue = port_at(0);
            livekit::JoinResponse join;
            join.mutable_participant()->set_sid("self");
            join.mutable_participant()->set_identity("1");
            blue->callbacks.on_joined(join);
            blue->callbacks.on_ready();
            std::this_thread::sleep_for(30ms);

            livekit::LeaveRequest mig;
            mig.set_reason(livekit::MIGRATION);
            mig.set_action(livekit::LeaveRequest::RECONNECT);
            blue->callbacks.on_leave(mig);
            ASSERT_TRUE(test_util::wait_until([&] { return port_at(1) != nullptr; }, 3s));
            auto green = port_at(1);
            ASSERT_TRUE(test_util::wait_until([&] { return green->saw("ws://green"); }, 3s));

            // User leaves mid-migration
            controller->leave(call_id);
            ASSERT_TRUE(test_util::wait_until([&] { return blue->saw("disconnect") && green->saw("disconnect"); }, 3s));

            controller->shutdown();
        }
    }

    TEST(Session, StandbyMigrationRequiresTransportAndPublicationReadinessAndRetainsWorkingClientOnTimeout) {
        utils::DelayedWorker worker;
        std::mutex mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<uint64_t> disconnected_attempt{0};
        std::atomic<uint64_t> connected_attempt{0};
        call::Session session(
            worker,
            call::Session::Callbacks{
                .on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt.store(attempt); },
                .on_disconnected = [&](uint64_t attempt, std::optional<int>) { disconnected_attempt.store(attempt); },
            },
            [](auto, auto, auto) {},
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                std::scoped_lock lock(mutex);
                ports.push_back(state);
                return std::make_unique<Port>(state);
            },
            150ms);

        auto port_at = [&](size_t idx) -> std::shared_ptr<PortState> {
            std::scoped_lock lock(mutex);
            return idx < ports.size() ? ports[idx] : nullptr;
        };

        const uint64_t blue_attempt =
            on(worker, [&] { return session.connect(handlers::LiveKitToken{.url = "ws://blue", .token = "t1"}, {}); });
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(0) != nullptr; }, 3s));
        auto blue = port_at(0);
        livekit::JoinResponse solo_join;
        solo_join.mutable_participant()->set_sid("self");
        solo_join.mutable_participant()->set_identity("1");
        blue->callbacks.on_joined(solo_join);
        blue->callbacks.on_ready();
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == blue_attempt; }, 3s));

        // 1. Timeout without transport/publication readiness must cancel standby and retain working blue.
        const uint64_t first_mig = on(worker, [&] {
            return session.migrate(handlers::LiveKitToken{.url = "ws://green1", .token = "t2"}, {});
        });
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(1) != nullptr; }, 3s));
        auto green1 = port_at(1);
        green1->callbacks.on_joined(solo_join);
        ASSERT_TRUE(test_util::wait_until([&] { return disconnected_attempt.load() == first_mig; }, 3s));
        EXPECT_TRUE(green1->saw("disconnect"));
        EXPECT_FALSE(blue->saw("disconnect"));
        EXPECT_TRUE(on(worker, [&] { return session.connected(); }));

        // 2. Second migration commits once join + transport connected + microphone published all arrive.
        const uint64_t second_mig = on(worker, [&] {
            return session.migrate(handlers::LiveKitToken{.url = "ws://green2", .token = "t3"}, {});
        });
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(2) != nullptr; }, 3s));
        auto green2 = port_at(2);
        EXPECT_TRUE(green2->saw("retry-all-interfaces"));
        green2->callbacks.on_joined(solo_join);
        on(worker, [] {});
        EXPECT_FALSE(blue->saw("disconnect"));

        green2->callbacks.on_connection_state(media::MediaConnectionState::Connected);
        on(worker, [] {});
        EXPECT_FALSE(blue->saw("disconnect"));

        green2->microphone_negotiated();
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == second_mig; }, 3s));
        ASSERT_TRUE(test_util::wait_until([&] { return blue->saw("disconnect"); }, 3s));
        EXPECT_TRUE(green2->saw("playback-unmuted"));

        on(worker, [&] { session.disconnect(); });
    }

    TEST(Session, StandbyMigrationReconcilesSubscriptionChangesDuringOverlap) {
        utils::DelayedWorker worker;
        std::mutex mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<uint64_t> connected_attempt{0};
        call::Session session(
            worker,
            call::Session::Callbacks{
                .on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt.store(attempt); },
            },
            [](auto, auto, auto) {},
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                std::scoped_lock lock(mutex);
                ports.push_back(state);
                return std::make_unique<Port>(state);
            });

        auto port_at = [&](size_t idx) -> std::shared_ptr<PortState> {
            std::scoped_lock lock(mutex);
            return idx < ports.size() ? ports[idx] : nullptr;
        };

        const uint64_t blue_attempt =
            on(worker, [&] { return session.connect(handlers::LiveKitToken{.url = "ws://blue", .token = "t1"}, {}); });
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(0) != nullptr; }, 3s));
        auto blue = port_at(0);

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("self");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("peer-2");
        peer->set_identity("2");
        peer->set_state(livekit::ParticipantInfo::ACTIVE);
        auto* screen = peer->add_tracks();
        screen->set_sid("TR_screen");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);
        blue->callbacks.on_joined(join);
        blue->callbacks.on_ready();
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == blue_attempt; }, 3s));

        // Watch peer 2 before migration begins.
        on(worker, [&] { session.watch("u:2", call::WatchChange::Add); });
        ASSERT_TRUE(blue->saw("2:watch"));

        const uint64_t mig_attempt =
            on(worker, [&] { return session.migrate(handlers::LiveKitToken{.url = "ws://green", .token = "t2"}, {}); });
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(1) != nullptr; }, 3s));
        auto green = port_at(1);
        ASSERT_TRUE(green->saw("2:watch"));

        // Mutate subscriptions during overlap: stop watching, open video-only surface, disable camera.
        on(worker, [&] {
            session.watch("u:2", call::WatchChange::Leave);
            session.set_video_surface(77, "u:2");
            session.set_peer_video_disabled("u:2", true);
        });

        EXPECT_TRUE(blue->saw("2:unwatch"));
        EXPECT_TRUE(blue->saw("2:video"));
        EXPECT_TRUE(blue->saw("2:camera-disabled"));

        EXPECT_TRUE(green->saw("2:unwatch"));
        EXPECT_TRUE(green->saw("2:video"));
        EXPECT_TRUE(green->saw("2:camera-disabled"));

        on(worker, [&] { session.watch("u:2", call::WatchChange::Add); });
        ASSERT_EQ(green->count("2:watch"), 2u);
        blue->callbacks.on_closed(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return blue->saw("disconnect"); }, 3s));
        blue->callbacks.on_subscription_failed(stream_track("TR_screen", "peer-2", "2", livekit::SCREEN_SHARE));
        on(worker, [&] {
            EXPECT_EQ(green->count("2:unwatch"), 1u);
            session.watch("u:2", call::WatchChange::Leave);
        });
        EXPECT_EQ(green->count("2:unwatch"), 2u);

        green->callbacks.on_joined(join);
        // Losing the primary skips the media wait but still requires negotiated transport.
        green->callbacks.on_connection_state(media::MediaConnectionState::Connected);
        on(worker, [] {});
        std::array<int16_t, 960> pcm{};
        pcm.fill(500);
        green->callbacks.on_audio(stream_track("trk-a", "peer-2", "2", livekit::MICROPHONE),
                                  media::DecodedAudioFrameView{.samples = pcm, .sample_rate_hz = 48000, .channels = 1});
        on(worker, [] {});
        EXPECT_FALSE(green->saw("playback-unmuted"));
        green->microphone_negotiated();
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == mig_attempt; }, 3s));
        EXPECT_EQ(green->count("2:watch"), 2u);

        // A failed migration can also leave both clients absent until the next dial.
        on(worker, [&] {
            session.watch("u:2", call::WatchChange::Add);
            (void) session.migrate(handlers::LiveKitToken{.url = "ws://next", .token = "t3"}, {});
        });
        auto next = port_at(2);
        ASSERT_TRUE(next && next->saw("2:watch"));
        green->callbacks.on_closed(std::nullopt);
        next->callbacks.on_closed(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return next->saw("disconnect"); }, 3s));
        on(worker, [&] {
            session.watch("u:2", call::WatchChange::Leave);
            (void) session.connect(handlers::LiveKitToken{.url = "ws://retry", .token = "t4"}, {});
        });
        auto retry = port_at(3);
        ASSERT_TRUE(retry);
        EXPECT_FALSE(retry->saw("2:watch"));

        on(worker, [&] { session.disconnect(); });
    }

    TEST(Session, MidMigrationPublicationAddAndRemoveBlocksHandoffUntilNegotiated) {
        utils::DelayedWorker worker;
        struct FakeCameraSource final : media::CameraSource {
            void open(uint64_t, const std::string&) override {}
            void close() override {}
        } camera_source;
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        auto port_at = [&](size_t index) -> std::shared_ptr<PortState> {
            std::scoped_lock lock(ports_mutex);
            return index < ports.size() ? ports[index] : nullptr;
        };
        std::atomic<uint64_t> connected_attempt{0};
        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt = attempt; };
        call::Session session(
            worker,
            std::move(callbacks),
            [](auto, auto, auto) {},
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cbs) {
                auto port = std::make_shared<PortState>();
                port->callbacks = std::move(cbs);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(port);
                return std::make_unique<Port>(port);
            });
        session.media().camera().set_source(&camera_source);
        struct DetachCamera {
            call::Session& target;
            ~DetachCamera() { target.media().camera().set_source(nullptr); }
        } detach{session};

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_1");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("PA_2");
        peer->set_identity("2");

        const auto initial =
            on(worker, [&] { return session.connect(handlers::LiveKitToken{.url = "ws://blue", .token = "t1"}, {}); });
        auto blue = port_at(0);
        ASSERT_TRUE(blue);
        blue->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == initial; }, 3s));

        const auto mig =
            on(worker, [&] { return session.migrate(handlers::LiveKitToken{.url = "ws://green", .token = "t2"}, {}); });
        auto green = port_at(1);
        ASSERT_TRUE(green);
        green->callbacks.on_joined(join);
        green->microphone_negotiated();
        on(worker, [] {});

        // Start camera mid-migration before promotion: standby must NOT promote until camera SDP completes.
        session.media().camera().request_start();
        ASSERT_TRUE(
            test_util::wait_until([&] { return session.media().camera().active() && green->saw("publish-camera"); },
                                  3s));
        std::array<int16_t, 960> pcm{};
        pcm.fill(500);
        green->callbacks.on_audio(stream_track("trk-a", "PA_2", "2", livekit::MICROPHONE),
                                  media::DecodedAudioFrameView{.samples = pcm, .sample_rate_hz = 48000, .channels = 1});
        on(worker, [] {});
        EXPECT_FALSE(green->saw("playback-unmuted"));
        EXPECT_EQ(connected_attempt.load(), initial);

        // Even if microphone alone is marked negotiated again, camera is still required.
        green->microphone_negotiated();
        on(worker, [] {});
        EXPECT_FALSE(green->saw("playback-unmuted"));

        // Stop camera mid-migration before camera SDP finishes -> only microphone is required now, so standby promotes.
        session.media().camera().request_stop();
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == mig; }, 3s));
        on(worker, [] {});
        EXPECT_TRUE(green->saw("playback-unmuted"));
        EXPECT_TRUE(test_util::wait_until([&] { return blue->saw("disconnect"); }, 2s));

        on(worker, [&] { session.disconnect(); });
    }

    TEST(Session, PreviewSurvivesFailedMigrationAndRecreatesAfterCommit) {
        utils::DelayedWorker worker;
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        auto port_at = [&](size_t index) -> std::shared_ptr<PortState> {
            std::scoped_lock lock(ports_mutex);
            return index < ports.size() ? ports[index] : nullptr;
        };
        std::atomic<uint64_t> connected_attempt{0};
        std::atomic<size_t> preview_frames{0};
        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt = attempt; };
        callbacks.media.on_frame = [&](media::Kind kind, const std::string& key, media::VideoFrameView) {
            if (kind == media::Kind::Screen && key == "preview:u:2")
                ++preview_frames;
        };
        call::Session session(
            worker,
            std::move(callbacks),
            [](auto, auto, auto) {},
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cbs) {
                auto port = std::make_shared<PortState>();
                port->callbacks = std::move(cbs);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(port);
                return std::make_unique<Port>(port);
            });

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_1");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("PA_2");
        peer->set_identity("2");
        peer->set_state(livekit::ParticipantInfo::ACTIVE);
        auto* screen = peer->add_tracks();
        screen->set_sid("TR_screen");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);

        const auto initial =
            on(worker, [&] { return session.connect(handlers::LiveKitToken{.url = "ws://blue", .token = "t1"}, {}); });
        auto blue = port_at(0);
        ASSERT_TRUE(blue);
        blue->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == initial; }, 3s));

        on(worker, [&] { session.set_stream_preview(1, "u:2"); });
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(1) != nullptr; }, 3s));
        auto preview_port = port_at(1);
        const auto preview_track = stream_track("TR_prev", "PA_2", "2", livekit::CAMERA);
        preview_port->callbacks.on_video(preview_track, {});
        ASSERT_TRUE(test_util::wait_until([&] { return preview_frames.load() == 1; }, 3s));

        // Start a migration that fails: primary stays connected and the existing preview must keep delivering frames.
        (void) on(worker,
                  [&] { return session.migrate(handlers::LiveKitToken{.url = "ws://green-bad", .token = "t2"}, {}); });
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(2) != nullptr; }, 3s));
        auto failed_standby = port_at(2);
        failed_standby->callbacks.on_closed(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return failed_standby->saw("disconnect"); }, 3s));

        preview_port->callbacks.on_video(preview_track, {});
        ASSERT_TRUE(test_util::wait_until([&] { return preview_frames.load() == 2; }, 3s));

        // A succeeding migration recreates the preview viewer against the new active connection.
        const auto mig = on(worker, [&] {
            return session.migrate(handlers::LiveKitToken{.url = "ws://green-good", .token = "t3"}, {});
        });
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(3) != nullptr; }, 3s));
        auto standby = port_at(3);
        standby->callbacks.on_joined(join);
        standby->microphone_negotiated();
        std::array<int16_t, 960> pcm{};
        pcm.fill(500);
        standby->callbacks.on_audio(
            stream_track("trk-a", "PA_2", "2", livekit::MICROPHONE),
            media::DecodedAudioFrameView{.samples = pcm, .sample_rate_hz = 48000, .channels = 1});
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == mig; }, 3s));
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(4) != nullptr; }, 3s));
        auto next_preview = port_at(4);
        next_preview->callbacks.on_video(preview_track, {});
        ASSERT_TRUE(test_util::wait_until([&] { return preview_frames.load() == 3; }, 3s));

        on(worker, [&] { session.disconnect(); });
    }

    TEST(Session, MigrationReconcilesStandbyPreviewDemandAndDropsStaleJpegDecode) {
        utils::DelayedWorker worker;
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        auto port_at = [&](size_t index) -> std::shared_ptr<PortState> {
            std::scoped_lock lock(ports_mutex);
            return index < ports.size() ? ports[index] : nullptr;
        };
        std::atomic<uint64_t> connected_attempt{0};
        std::mutex demand_mutex;
        std::vector<std::pair<std::string, bool>> demand_events;
        std::promise<void> decode_entered;
        std::promise<void> decode_release;
        auto decode_gate = decode_release.get_future().share();
        bool released = false;
        const auto release_decode = [&] {
            if (!std::exchange(released, true))
                decode_release.set_value();
        };
        std::atomic<bool> old_decode_finished{false};
        std::atomic<bool> gate_signaled{false};
        std::mutex delivered_mutex;
        std::vector<uint8_t> delivered_pixels;
        auto old_bgra = std::make_shared<std::vector<uint8_t>>(4 * 4 * 4, 11);
        auto new_bgra = std::make_shared<std::vector<uint8_t>>(4 * 4 * 4, 22);

        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt = attempt; };
        callbacks.media.on_activity_preview_demand = [&](const std::string& activity, bool enabled) {
            std::scoped_lock lock(demand_mutex);
            demand_events.emplace_back(activity, enabled);
        };
        callbacks.media.decode_preview = [&](std::string_view jpeg) -> std::optional<media::BgraVideoFrameView> {
            auto pixels = new_bgra;
            if (jpeg == "old-jpeg") {
                pixels = old_bgra;
                decode_entered.set_value();
                gate_signaled.store(decode_gate.wait_for(3s) == std::future_status::ready);
                old_decode_finished.store(true);
            }
            return media::BgraVideoFrameView{
                .data = pixels->data(),
                .stride = 16,
                .width = 4,
                .height = 4,
                .timestamp_us = 1,
                .keep_alive = pixels,
            };
        };
        callbacks.media.on_frame = [&](media::Kind kind, const std::string& key, const media::VideoFrameView& frame) {
            if (kind == media::Kind::Screen && key == "preview:u:2") {
                const auto* image = std::get_if<media::BgraVideoFrameView>(&frame);
                ASSERT_NE(image, nullptr);
                ASSERT_NE(image->data, nullptr);
                std::scoped_lock lock(delivered_mutex);
                delivered_pixels.push_back(image->data[0]);
            }
        };

        call::Session session(
            worker,
            std::move(callbacks),
            [](auto, auto, auto) {},
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cbs) {
                auto port = std::make_shared<PortState>();
                port->callbacks = std::move(cbs);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(port);
                return std::make_unique<Port>(port);
            });
        // Declare guard after session so early assertion failure releases the blocked decode before session teardown.
        struct ReleaseDecode {
            std::function<void()> fn;
            ~ReleaseDecode() { fn(); }
        } guard{release_decode};

        livekit::JoinResponse join_old;
        join_old.mutable_participant()->set_sid("PA_1");
        join_old.mutable_participant()->set_identity("1");
        auto* peer_old = join_old.add_other_participants();
        peer_old->set_sid("PA_old");
        peer_old->set_identity("2");
        peer_old->set_state(livekit::ParticipantInfo::ACTIVE);
        auto* screen_old = peer_old->add_tracks();
        screen_old->set_sid("TR_screen_old");
        screen_old->set_source(livekit::SCREEN_SHARE);
        screen_old->set_type(livekit::VIDEO);

        livekit::JoinResponse join_new = join_old;
        join_new.mutable_other_participants(0)->set_sid("PA_new");

        on(worker, [&] { session.set_activity_preview_sources({"activity_a", "activity_b"}); });
        const auto initial =
            on(worker, [&] { return session.connect(handlers::LiveKitToken{.url = "ws://blue", .token = "t1"}, {}); });
        auto blue = port_at(0);
        ASSERT_TRUE(blue);
        blue->complete_join(join_old);
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == initial; }, 3s));

        // Primary demands activity_a; also start an in-flight JPEG decode on primary for PA_old.
        blue->callbacks.on_activity_preview_demand("activity_a", true);
        on(worker, [&] { session.set_stream_preview(1, "u:2"); });
        blue->callbacks.on_preview_frame("2", "PA_old", "old-jpeg");
        ASSERT_EQ(decode_entered.get_future().wait_for(3s), std::future_status::ready);

        // Migrate to standby where ONLY activity_b is demanded.
        const auto mig =
            on(worker, [&] { return session.migrate(handlers::LiveKitToken{.url = "ws://green", .token = "t2"}, {}); });
        std::shared_ptr<PortState> green;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                for (const auto& port : ports) {
                    if (port->saw("ws://green")) {
                        green = port;
                        return true;
                    }
                }
                return false;
            },
            3s));
        green->callbacks.on_activity_preview_demand("activity_b", true);
        green->callbacks.on_joined(join_new);
        green->microphone_negotiated();
        std::array<int16_t, 960> pcm{};
        pcm.fill(500);
        green->callbacks.on_audio(stream_track("trk-a", "PA_new", "2", livekit::MICROPHONE),
                                  media::DecodedAudioFrameView{.samples = pcm, .sample_rate_hz = 48000, .channels = 1});
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == mig; }, 3s));
        on(worker, [] {});

        // Queue a fresh JPEG on the new attempt/SID while the old decode is still blocked, then release the old decode:
        // the stale old-jpeg frame (pixel 11) must be dropped and only the fresh new-jpeg frame (pixel 22) delivered.
        green->callbacks.on_preview_frame("2", "PA_new", "new-jpeg");
        on(worker, [] {});
        EXPECT_FALSE(old_decode_finished.load());
        release_decode();
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                if (!old_decode_finished.load())
                    return false;
                std::scoped_lock lock(delivered_mutex);
                return !delivered_pixels.empty();
            },
            3s));
        EXPECT_TRUE(gate_signaled.load());
        on(worker, [] {});
        {
            std::scoped_lock lock(delivered_mutex);
            EXPECT_EQ(delivered_pixels, (std::vector<uint8_t>{22}));
        }

        // Verify activity_b publisher opened on ws://green and activity_a was stopped (not opened on ws://green).
        bool saw_green_a = false;
        bool saw_green_b = false;
        {
            std::scoped_lock lock(ports_mutex);
            for (const auto& port : ports) {
                if (port->saw("ws://green/preview-source/activity/activity_a"))
                    saw_green_a = true;
                if (port->saw("ws://green/preview-source/activity/activity_b"))
                    saw_green_b = true;
            }
        }
        EXPECT_FALSE(saw_green_a);
        EXPECT_TRUE(saw_green_b);
        {
            std::scoped_lock lock(demand_mutex);
            EXPECT_TRUE(std::ranges::find(demand_events, std::pair<std::string, bool>{"activity_a", false}) !=
                        demand_events.end());
            EXPECT_TRUE(std::ranges::find(demand_events, std::pair<std::string, bool>{"activity_b", true}) !=
                        demand_events.end());
        }

        on(worker, [&] { session.disconnect(); });
    }

    TEST(ParticipantRoster, SameSecondReplacementOrdersByJoinedAtMsAndPreservesTombstones) {
        ParticipantRoster roster;
        livekit::ParticipantInfo newer;
        newer.set_sid("PA_new");
        newer.set_identity("42");
        newer.set_version(1);
        newer.set_joined_at(10);
        newer.set_joined_at_ms(10'900);
        newer.set_state(livekit::ParticipantInfo::ACTIVE);
        roster.update(newer);
        ASSERT_EQ(roster.sid_of("42"), std::optional<std::string>("PA_new"));

        // Older same-second connection must be rejected.
        livekit::ParticipantInfo older;
        older.set_sid("PA_old");
        older.set_identity("42");
        older.set_version(5);
        older.set_joined_at(10);
        older.set_joined_at_ms(10'100);
        older.set_state(livekit::ParticipantInfo::ACTIVE);
        roster.update(older);
        EXPECT_EQ(roster.sid_of("42"), std::optional<std::string>("PA_new"));

        // Subsequent update for newer SID must still be accepted.
        newer.set_version(2);
        roster.update(newer);
        ASSERT_NE(roster.participant("PA_new"), nullptr);
        EXPECT_EQ(roster.participant("PA_new")->version(), 2u);

        // Stale version for same SID must be ignored.
        newer.set_version(1);
        roster.update(newer);
        EXPECT_EQ(roster.participant("PA_new")->version(), 2u);

        // Disconnected tombstone must not resurrect.
        newer.set_version(3);
        newer.set_state(livekit::ParticipantInfo::DISCONNECTED);
        roster.update(newer);
        EXPECT_EQ(roster.sid_of("42"), std::nullopt);
        newer.set_version(4);
        newer.set_state(livekit::ParticipantInfo::ACTIVE);
        roster.update(newer);
        EXPECT_EQ(roster.sid_of("42"), std::nullopt);
    }

    TEST(CallController, ResumePreservesRoomStartTimestampAndQualityUpdatesSkipRedundantSounds) {
        std::mutex mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::vector<std::pair<call::Phase, std::optional<int64_t>>> states;
        std::unique_ptr<call::CallController> controller;
        controller = std::make_unique<call::CallController>(
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks callbacks) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(callbacks);
                std::scoped_lock lock(mutex);
                ports.push_back(state);
                return std::make_unique<Port>(std::move(state));
            },
            call::CallController::Callbacks{
                .on_state_changed =
                    [&](call::CallId,
                        const call::Phase& phase,
                        handlers::ServerId,
                        handlers::ChannelId,
                        std::optional<int64_t> started) {
                        std::scoped_lock lock(mutex);
                        states.emplace_back(phase, started);
                    },
                .on_token_needed =
                    [&](call::CallId call, uint64_t request, api::Freshness) {
                        controller->provide_token(call,
                                                  request,
                                                  handlers::LiveKitToken{.url = "ws://test", .token = "tok"});
                    },
            },
            call::CallDelays{.fast = {0ms}, .jitter = 0ms, .resume_notice = 0ms});

        auto port_at = [&](size_t idx) -> std::shared_ptr<PortState> {
            std::scoped_lock lock(mutex);
            return idx < ports.size() ? ports[idx] : nullptr;
        };

        const auto call_id = controller->join(handlers::ServerId{1}, handlers::ChannelId{1}, {});
        ASSERT_TRUE(test_util::wait_until([&] { return port_at(0) != nullptr; }, 3s));
        auto port = port_at(0);

        const auto now_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("self");
        join.mutable_participant()->set_identity("1");
        join.mutable_participant()->set_joined_at_ms(now_ms - 5'000);
        auto* peer = join.add_other_participants();
        peer->set_sid("peer-2");
        peer->set_identity("2");
        peer->set_state(livekit::ParticipantInfo::ACTIVE);
        peer->set_joined_at_ms(now_ms - 5'000);
        port->callbacks.on_joined(join);
        port->callbacks.on_ready();

        std::optional<int64_t> initial_started;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                for (const auto& [phase, started] : states) {
                    if (std::holds_alternative<call::Connected>(phase) && started.has_value()) {
                        initial_started = started;
                        return true;
                    }
                }
                return false;
            },
            3s));

        // B7: Repeated connection quality updates must not re-invoke set_sound.
        const size_t initial_sounds = port->sound_calls.load();
        EXPECT_EQ(initial_sounds, 2u); // Voice + Screen once for peer-2
        for (int i = 0; i < 10; ++i) {
            livekit::ConnectionQualityUpdate q;
            auto* info = q.add_updates();
            info->set_participant_sid("peer-2");
            info->set_quality(i % 2 == 0 ? livekit::GOOD : livekit::EXCELLENT);
            port->callbacks.on_quality(q);
        }
        // Wait for controller worker to process quality updates, then verify sound_calls unchanged.
        std::this_thread::sleep_for(120ms);
        EXPECT_EQ(port->sound_calls.load(), initial_sounds);

        // A13: After a visible reconnect/resume, room_started_at_ms must stay identical (never jump forward).
        port->callbacks.on_closed(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return port->saw("resume"); }, 3s));
        std::this_thread::sleep_for(80ms);
        {
            std::scoped_lock lock(mutex);
            states.clear();
        }
        port->callbacks.on_resumed();
        std::optional<int64_t> resumed_started;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                for (const auto& [phase, started] : states) {
                    if (std::holds_alternative<call::Connected>(phase)) {
                        resumed_started = started;
                        return true;
                    }
                }
                return false;
            },
            3s));
        EXPECT_EQ(resumed_started, initial_started);

        // B4: Coalescing rapid viewport bursts converges to the final dimensions.
        for (int w = 100; w <= 640; w += 20) {
            controller->set_viewport(call_id,
                                     call::TileViewport{.id = 1,
                                                        .kind = call::TileKind::Participant,
                                                        .key = "u:2",
                                                        .width = w,
                                                        .height = 360});
        }
        controller->shutdown();
    }

    TEST(CallSession, MigrationRetainsPreviewDuringPrimaryLossAndResendsAdaptiveSettingsForSameTrackSid) {
        utils::DelayedWorker worker;
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<uint64_t> connected_attempt{0};

        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt = attempt; };

        call::Session session(
            worker,
            std::move(callbacks),
            [](auto, auto, auto) {},
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cbs) {
                auto port = std::make_shared<PortState>();
                port->callbacks = std::move(cbs);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(port);
                return std::make_unique<Port>(port);
            });

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_1");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("PA_2");
        peer->set_identity("2");
        peer->set_state(livekit::ParticipantInfo::ACTIVE);
        auto* cam = peer->add_tracks();
        cam->set_sid("TR_cam_same");
        cam->set_source(livekit::CAMERA);
        cam->set_type(livekit::VIDEO);
        auto* screen = peer->add_tracks();
        screen->set_sid("TR_screen_same");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);

        const auto initial =
            on(worker, [&] { return session.connect(handlers::LiveKitToken{.url = "ws://blue", .token = "t1"}, {}); });
        std::shared_ptr<PortState> blue;
        {
            std::scoped_lock lock(ports_mutex);
            ASSERT_EQ(ports.size(), 1u);
            blue = ports[0];
        }
        on(worker, [&] {
            session.set_viewport(call::TileViewport{.id = 1,
                                                    .kind = call::TileKind::Participant,
                                                    .key = "u:2",
                                                    .width = 640,
                                                    .height = 360});
        });
        blue->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == initial; }, 3s));
        ASSERT_TRUE(test_util::wait_until([&] { return blue->saw("settings:TR_cam_same:5:640:360:0"); }, 3s));

        // Begin migration and drop primary before preview is requested.
        const auto mig =
            on(worker, [&] { return session.migrate(handlers::LiveKitToken{.url = "ws://green", .token = "t2"}, {}); });
        std::shared_ptr<PortState> green;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                if (ports.size() < 2)
                    return false;
                green = ports[1];
                return true;
            },
            3s));

        blue->callbacks.on_closed(std::nullopt);
        on(worker, [] {});

        // Request preview during primary-loss gap: must NOT open against dead ws://blue, MUST mirror to standby.
        on(worker, [&] { session.set_stream_preview(42, "u:2"); });
        EXPECT_TRUE(green->saw("2:preview"));
        {
            std::scoped_lock lock(ports_mutex);
            EXPECT_EQ(ports.size(), 2u);
        }

        // Promote standby with identical track SIDs: adaptive settings MUST be sent to green AND preview viewer opened.
        green->callbacks.on_joined(join);
        green->microphone_negotiated();
        std::array<int16_t, 960> pcm{};
        pcm.fill(500);
        green->callbacks.on_audio(stream_track("trk-a", "PA_2", "2", livekit::MICROPHONE),
                                  media::DecodedAudioFrameView{.samples = pcm, .sample_rate_hz = 48000, .channels = 1});
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == mig; }, 3s));
        on(worker, [] {});

        EXPECT_TRUE(green->saw("settings:TR_cam_same:5:640:360:0"));
        bool saw_green_preview_viewer = false;
        {
            std::scoped_lock lock(ports_mutex);
            for (const auto& port : ports) {
                if (port->saw("ws://green/channel-preview/2/PA_2"))
                    saw_green_preview_viewer = true;
            }
        }
        EXPECT_TRUE(saw_green_preview_viewer);
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, StalePreviewPublisherJoinedDoesNotPublishCameraOnReplacement) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session session(worker,
                              {},
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks callbacks) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(callbacks);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");
        on(worker, [&] {
            session.set_activity_preview_sources({"act_1"});
            (void) session.connect({.url = "ws://test", .token = "tok"}, {.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> main_port;
        {
            std::scoped_lock lock(ports_mutex);
            ASSERT_EQ(ports.size(), 1u);
            main_port = ports[0];
        }
        main_port->complete_join(join);
        on(worker, [] {});

        // Start publisher A for act_1, then remove and re-add act_1 to create publisher B.
        main_port->callbacks.on_activity_preview_demand("act_1", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                return ports.size() == 2u;
            },
            3s));
        std::shared_ptr<PortState> pub_a;
        {
            std::scoped_lock lock(ports_mutex);
            pub_a = ports[1];
        }
        main_port->callbacks.on_activity_preview_demand("act_1", false);
        main_port->callbacks.on_activity_preview_demand("act_1", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                return ports.size() == 3u;
            },
            3s));
        std::shared_ptr<PortState> pub_b;
        {
            std::scoped_lock lock(ports_mutex);
            pub_b = ports[2];
        }

        // Late on_joined from removed publisher A must NOT call publish_camera on replacement publisher B.
        pub_a->callbacks.on_joined(join);
        on(worker, [] {});
        EXPECT_FALSE(pub_b->saw("publish-camera"));

        // Publisher B's own on_joined DOES publish camera on B.
        pub_b->callbacks.on_joined(join);
        ASSERT_TRUE(test_util::wait_until([&] { return pub_b->saw("publish-camera"); }, 3s));
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, DelayedPreviewDecodeChecksParticipantAndTrackSidAndClearsBusyOnSupersede) {
        struct SignalOnce {
            std::promise<void> promise;
            std::atomic<bool> signaled{false};
            std::shared_future<void> future = promise.get_future().share();
            void signal() {
                if (!signaled.exchange(true))
                    promise.set_value();
            }
        };
        struct AutoSignal {
            std::shared_ptr<SignalOnce> gate;
            ~AutoSignal() { gate->signal(); }
        };

        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::mutex frames_mutex;
        std::vector<uint8_t> delivered;
        auto release_old_sid = std::make_shared<SignalOnce>();
        std::atomic<bool> old_sid_entered{false};
        auto release_old_track = std::make_shared<SignalOnce>();
        std::atomic<bool> old_track_entered{false};
        auto release_aba_track = std::make_shared<SignalOnce>();
        std::atomic<bool> aba_track_entered{false};

        call::Session::Callbacks callbacks;
        callbacks.media.on_frame = [&](media::Kind kind, const std::string& key, media::VideoFrameView frame) {
            if (kind != media::Kind::Screen || key != "preview:u:42")
                return;
            if (const auto* bgra = std::get_if<media::BgraVideoFrameView>(&frame); bgra && bgra->data) {
                std::scoped_lock lock(frames_mutex);
                delivered.push_back(bgra->data[0]);
            }
        };
        callbacks.media.decode_preview = [&](std::string_view jpeg) -> std::optional<media::BgraVideoFrameView> {
            if (jpeg == "old-sid") {
                old_sid_entered = true;
                release_old_sid->future.wait();
            } else if (jpeg == "old-track") {
                old_track_entered = true;
                release_old_track->future.wait();
            } else if (jpeg == "aba-stale") {
                aba_track_entered = true;
                release_aba_track->future.wait();
            }
            auto buffer = std::make_shared<std::vector<uint8_t>>(16, static_cast<uint8_t>(jpeg.front()));
            return media::BgraVideoFrameView{
                .data = buffer->data(),
                .stride = 8,
                .width = 2,
                .height = 2,
                .keep_alive = std::move(buffer),
            };
        };

        utils::DelayedWorker worker;
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        AutoSignal guard_old_sid{release_old_sid};
        AutoSignal guard_old_track{release_old_track};
        AutoSignal guard_aba_track{release_aba_track};

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("PA_1");
        peer->set_identity("42");
        peer->set_version(1);
        peer->set_joined_at_ms(1000);
        auto* screen = peer->add_tracks();
        screen->set_sid("TR_1");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);

        on(worker, [&] { (void) session.connect({.url = "ws://test", .token = "tok"}, {.id = handlers::UserId{1}}); });
        std::shared_ptr<PortState> port;
        {
            std::scoped_lock lock(ports_mutex);
            ASSERT_EQ(ports.size(), 1u);
            port = ports[0];
        }
        port->complete_join(join);
        on(worker, [&] { session.set_stream_preview(1, "u:42"); });
        on(worker, [] {});

        // 1) Start decoding for PA_1, then roster updates identity 42 to PA_2 without dropping screen share.
        port->callbacks.on_preview_frame("42", "PA_1", "old-sid");
        ASSERT_TRUE(test_util::wait_until([&] { return old_sid_entered.load(); }, 3s));
        livekit::ParticipantUpdate sid_swap;
        auto* peer2 = sid_swap.add_participants();
        peer2->set_sid("PA_2");
        peer2->set_identity("42");
        peer2->set_version(2);
        peer2->set_joined_at_ms(2000);
        auto* screen2 = peer2->add_tracks();
        screen2->set_sid("TR_2");
        screen2->set_source(livekit::SCREEN_SHARE);
        screen2->set_type(livekit::VIDEO);
        port->callbacks.on_participants(sid_swap);
        on(worker, [] {});

        release_old_sid->signal();
        port->callbacks.on_preview_frame("42", "PA_2", "fresh-sid");
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(frames_mutex);
                return !delivered.empty();
            },
            3s));
        {
            std::scoped_lock lock(frames_mutex);
            EXPECT_EQ(delivered, std::vector<uint8_t>{'f'});
        }

        // 2) Same participant SID (PA_2), but screen track SID changes TR_2 -> TR_3 during decode.
        port->callbacks.on_preview_frame("42", "PA_2", "old-track");
        ASSERT_TRUE(test_util::wait_until([&] { return old_track_entered.load(); }, 3s));
        livekit::ParticipantUpdate track_swap;
        auto* peer2_v3 = track_swap.add_participants();
        peer2_v3->set_sid("PA_2");
        peer2_v3->set_identity("42");
        peer2_v3->set_version(3);
        peer2_v3->set_joined_at_ms(2000);
        auto* screen3 = peer2_v3->add_tracks();
        screen3->set_sid("TR_3");
        screen3->set_source(livekit::SCREEN_SHARE);
        screen3->set_type(livekit::VIDEO);
        port->callbacks.on_participants(track_swap);
        on(worker, [] {});

        release_old_track->signal();
        port->callbacks.on_preview_frame("42", "PA_2", "new-track");
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(frames_mutex);
                return delivered.size() >= 2u;
            },
            3s));
        {
            std::scoped_lock lock(frames_mutex);
            EXPECT_EQ(delivered, (std::vector<uint8_t>{'f', 'n'}));
        }

        // 3) Superseded A -> B -> A track sequence: first decode on TR_3 is superseded by TR_4,
        // then roster returns to TR_3 before first decode finishes; first decode MUST still be rejected.
        port->callbacks.on_preview_frame("42", "PA_2", "aba-stale");
        ASSERT_TRUE(test_util::wait_until([&] { return aba_track_entered.load(); }, 3s));
        livekit::ParticipantUpdate track_b;
        auto* peer2_v4 = track_b.add_participants();
        peer2_v4->set_sid("PA_2");
        peer2_v4->set_identity("42");
        peer2_v4->set_version(4);
        peer2_v4->set_joined_at_ms(2000);
        auto* screen4 = peer2_v4->add_tracks();
        screen4->set_sid("TR_4");
        screen4->set_source(livekit::SCREEN_SHARE);
        screen4->set_type(livekit::VIDEO);
        port->callbacks.on_participants(track_b);
        port->callbacks.on_preview_frame("42", "PA_2", "b-supersede");

        livekit::ParticipantUpdate track_back_a;
        auto* peer2_v5 = track_back_a.add_participants();
        peer2_v5->set_sid("PA_2");
        peer2_v5->set_identity("42");
        peer2_v5->set_version(5);
        peer2_v5->set_joined_at_ms(2000);
        auto* screen3_again = peer2_v5->add_tracks();
        screen3_again->set_sid("TR_3");
        screen3_again->set_source(livekit::SCREEN_SHARE);
        screen3_again->set_type(livekit::VIDEO);
        port->callbacks.on_participants(track_back_a);
        on(worker, [] {});

        release_aba_track->signal();
        port->callbacks.on_preview_frame("42", "PA_2", "c-fresh");
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(frames_mutex);
                return delivered.size() >= 3u;
            },
            3s));
        {
            std::scoped_lock lock(frames_mutex);
            EXPECT_EQ(delivered, (std::vector<uint8_t>{'f', 'n', 'c'}));
        }
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ActivityPreviewDecodeRejectsStaleFrameAfterConsumerSwap) {
        struct SignalOnce {
            std::promise<void> promise;
            std::atomic<bool> signaled{false};
            std::shared_future<void> future = promise.get_future().share();
            void signal() {
                if (!signaled.exchange(true))
                    promise.set_value();
            }
        };
        struct AutoSignal {
            std::shared_ptr<SignalOnce> gate;
            ~AutoSignal() { gate->signal(); }
        };

        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        auto release_decode = std::make_shared<SignalOnce>();
        std::atomic<bool> decode_entered{false};
        std::atomic<int> decode_count{0};
        std::atomic<bool> stale_destroyed{false};
        std::thread::id stale_destroyed_tid{};
        std::atomic<bool> fresh_destroyed{false};
        std::thread::id fresh_destroyed_tid{};

        call::Session::Callbacks callbacks;
        callbacks.media.decode_preview = [&](std::string_view jpeg) -> std::optional<media::BgraVideoFrameView> {
            ++decode_count;
            const bool is_stale = jpeg == "stale-act";
            if (is_stale) {
                decode_entered = true;
                release_decode->future.wait();
            }
            auto* raw = new std::vector<uint8_t>(16, static_cast<uint8_t>(jpeg.front()));
            std::shared_ptr<void> keep_alive(raw, [&, is_stale](std::vector<uint8_t>* ptr) {
                delete ptr;
                if (is_stale) {
                    stale_destroyed_tid = std::this_thread::get_id();
                    stale_destroyed = true;
                } else {
                    fresh_destroyed_tid = std::this_thread::get_id();
                    fresh_destroyed = true;
                }
            });
            return media::BgraVideoFrameView{
                .data = raw->data(),
                .stride = 8,
                .width = 2,
                .height = 2,
                .keep_alive = std::move(keep_alive),
            };
        };

        utils::DelayedWorker worker;
        const auto worker_tid = on(worker, [] { return std::this_thread::get_id(); });
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        AutoSignal guard_decode{release_decode};

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");
        on(worker, [&] {
            session.set_activity_preview_sources({"act_swap"});
            (void) session.connect({.url = "ws://test", .token = "tok"}, {.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> main_port;
        {
            std::scoped_lock lock(ports_mutex);
            main_port = ports[0];
        }
        main_port->complete_join(join);
        main_port->callbacks.on_activity_preview_demand("act_swap", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                return ports.size() == 2u;
            },
            3s));

        on(worker, [&] { session.submit_activity_preview("act_swap", "stale-act"); });
        ASSERT_TRUE(test_util::wait_until([&] { return decode_entered.load(); }, 3s));

        // Remove and re-add the same activity consumer while decode is in flight.
        main_port->callbacks.on_activity_preview_demand("act_swap", false);
        main_port->callbacks.on_activity_preview_demand("act_swap", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                return ports.size() == 3u;
            },
            3s));

        // Release stale-act: rejected on worker thread before offer_frame() to publisher B.
        release_decode->signal();
        ASSERT_TRUE(test_util::wait_until([&] { return stale_destroyed.load(); }, 3s));
        EXPECT_EQ(stale_destroyed_tid, worker_tid);

        // Fresh decode for publisher B IS handed to CameraCapture's conversion thread.
        on(worker, [&] { session.submit_activity_preview("act_swap", "fresh-act"); });
        ASSERT_TRUE(test_util::wait_until([&] { return fresh_destroyed.load(); }, 3s));
        EXPECT_NE(fresh_destroyed_tid, worker_tid);
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, DualPrimaryAndStandbyLossSuspendsSessionAndClearsPreviewState) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<uint64_t> connected_attempt{0};
        std::atomic<uint64_t> disconnected_attempt{0};
        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt = attempt; };
        callbacks.on_disconnected = [&](uint64_t attempt, std::optional<int>) { disconnected_attempt = attempt; };

        utils::DelayedWorker worker;
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("PA_2");
        peer->set_identity("2");
        auto* screen = peer->add_tracks();
        screen->set_sid("TR_screen");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);

        const auto initial = on(worker, [&] {
            return session.connect({.url = "ws://blue", .token = "t1"}, {.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> blue;
        {
            std::scoped_lock lock(ports_mutex);
            blue = ports[0];
        }
        blue->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == initial; }, 3s));

        const auto mig = on(worker, [&] {
            return session.migrate({.url = "ws://green", .token = "t2"}, {.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> green;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                if (ports.size() < 2)
                    return false;
                green = ports[1];
                return true;
            },
            3s));

        // Drop primary, then drop standby too: both clients are now gone.
        blue->callbacks.on_closed(std::nullopt);
        on(worker, [] {});
        green->callbacks.on_closed(std::nullopt);
        ASSERT_TRUE(test_util::wait_until([&] { return disconnected_attempt.load() == mig; }, 3s));
        EXPECT_FALSE(session.connected());

        // Calling set_stream_preview with both clients closed must be safe and open no preview viewer.
        on(worker, [&] { session.set_stream_preview(99, "u:2"); });
        {
            std::scoped_lock lock(ports_mutex);
            EXPECT_EQ(ports.size(), 2u);
        }
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ControllerShutdownDisconnectsOnceAndDestructionSkipsRedundantTeardown) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<uint64_t> token_request{0};
        auto controller = std::make_unique<call::CallController>(
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(cb);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(state);
                return std::make_unique<Port>(std::move(state));
            },
            call::CallController::Callbacks{
                .on_token_needed = [&](call::CallId, uint64_t req, api::Freshness) { token_request = req; },
            },
            call::CallDelays{},
            [](auto) { return std::chrono::milliseconds{0}; },
            discard_audio);

        const auto call_id =
            controller->join(handlers::ServerId{1}, handlers::ChannelId{10}, {.id = handlers::UserId{1}});
        ASSERT_TRUE(test_util::wait_until([&] { return token_request.load() != 0; }, 3s));
        controller->provide_token(call_id,
                                  token_request.load(),
                                  handlers::LiveKitToken{.url = "ws://room", .token = "tok"});
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                return !ports.empty();
            },
            3s));

        controller->shutdown();
        EXPECT_EQ(ports[0]->count("disconnect"), 1u);
        // Second shutdown and subsequent destruction must not trigger a redundant disconnect.
        controller->shutdown();
        controller.reset();
        EXPECT_EQ(ports[0]->count("disconnect"), 1u);
    }

    TEST(CallSession, RepeatedDisconnectDoesNotAdvanceAttemptNumber) {
        utils::DelayedWorker worker;
        call::Session session(worker, {}, discard_audio, [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
            auto state = std::make_shared<PortState>();
            state->callbacks = std::move(cb);
            return std::make_unique<Port>(std::move(state));
        });

        const auto first =
            on(worker, [&] { return session.connect({.url = "ws://a", .token = "t1"}, {.id = handlers::UserId{1}}); });
        EXPECT_EQ(first, 1u);
        // First disconnect advances attempt once (1 -> 2). Repeated disconnects must be no-ops.
        on(worker, [&] {
            session.disconnect();
            session.disconnect();
            session.disconnect();
        });
        const auto second =
            on(worker, [&] { return session.connect({.url = "ws://b", .token = "t2"}, {.id = handlers::UserId{1}}); });
        EXPECT_EQ(second, 3u);
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ReentrantDisconnectDuringReconnectActivityDemandLeavesNoLiveClient) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        bool trigger_disconnect = false;
        std::vector<std::pair<std::string, bool>> demand_events;

        call::Session::Callbacks callbacks;
        callbacks.media.on_activity_preview_demand = [&](std::string activity, bool enabled) {
            demand_events.emplace_back(activity, enabled);
            if (trigger_disconnect && !enabled && session_ptr) {
                trigger_disconnect = false;
                session_ptr->disconnect();
            }
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");

        (void) on(worker, [&] {
            session.set_activity_preview_sources({"act-1"});
            return session.connect({.url = "ws://first", .token = "t1"}, {.id = handlers::UserId{1}});
        });
        ports[0]->complete_join(join);
        ports[0]->callbacks.on_activity_preview_demand("act-1", true);
        on(worker, [] {});

        // Reconnect while activity demand is active; demand-off callback synchronously disconnects.
        const size_t before_reconnect = ports.size();
        trigger_disconnect = true;
        (void) on(worker,
                  [&] { return session.connect({.url = "ws://aborted", .token = "t2"}, {.id = handlers::UserId{1}}); });
        EXPECT_EQ(ports.size(), before_reconnect);
        EXPECT_FALSE(session.connected());

        // A subsequent clean connect and disconnect must succeed normally.
        (void) on(worker,
                  [&] { return session.connect({.url = "ws://clean", .token = "t3"}, {.id = handlers::UserId{1}}); });
        EXPECT_EQ(ports.size(), before_reconnect + 1);
        ports.back()->complete_join(join);
        on(worker, [] {});
        EXPECT_TRUE(session.connected());
        on(worker, [&] { session.disconnect(); });
        EXPECT_EQ(ports.back()->count("disconnect"), 1u);
    }

    TEST(CallSession, PrimaryLossDuringMigrationInvalidatesInFlightPreviewDecodeAndViewer) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::mutex decode_mutex;
        std::condition_variable decode_cv;
        bool decode_started = false;
        bool release_decode = false;
        std::promise<void> decoded_frame_dropped;
        auto decoded_frame_dropped_future = decoded_frame_dropped.get_future();
        std::atomic<size_t> preview_frames{0};

        utils::DelayedWorker worker;
        call::Session::Callbacks callbacks;
        callbacks.media.decode_preview = [&](std::string_view) -> std::optional<media::BgraVideoFrameView> {
            {
                std::unique_lock lock(decode_mutex);
                decode_started = true;
                decode_cv.notify_all();
                decode_cv.wait(lock, [&] { return release_decode; });
            }
            static const std::array<uint8_t, 16> pixels{};
            std::shared_ptr<void> keep_alive(new int(1), [&](int* ptr) {
                delete ptr;
                decoded_frame_dropped.set_value();
            });
            return media::BgraVideoFrameView{
                .data = pixels.data(),
                .stride = 8,
                .width = 2,
                .height = 2,
                .timestamp_us = 0,
                .keep_alive = std::move(keep_alive),
            };
        };
        callbacks.media.on_frame = [&](media::Kind, const std::string& key, const media::VideoFrameView&) {
            if (key.starts_with("preview:"))
                ++preview_frames;
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        struct DecodeGateGuard {
            std::mutex& mutex;
            std::condition_variable& cv;
            bool& release;
            ~DecodeGateGuard() {
                {
                    std::scoped_lock lock(mutex);
                    release = true;
                }
                cv.notify_all();
            }
        } gate_guard{decode_mutex, decode_cv, release_decode};

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("PA_2");
        peer->set_identity("2");
        auto* screen = peer->add_tracks();
        screen->set_sid("TR_screen");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);

        (void) on(worker, [&] {
            session.set_activity_preview_sources({"a1", "a2"});
            return session.connect({.url = "ws://blue", .token = "t1"}, {.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> primary;
        {
            std::scoped_lock lock(ports_mutex);
            ASSERT_EQ(ports.size(), 1u);
            primary = ports[0];
        }
        primary->complete_join(join);
        on(worker, [&] { session.set_stream_preview(1, "u:2"); });
        primary->callbacks.on_activity_preview_demand("a1", true);
        on(worker, [] {});

        std::shared_ptr<PortState> viewer_port;
        {
            std::scoped_lock lock(ports_mutex);
            ASSERT_GE(ports.size(), 3u);
            viewer_port = ports[1];
        }

        // Start a JPEG decode on the primary and block until codec_worker enters decode_preview.
        primary->callbacks.on_preview_frame("2", "PA_2", "jpeg");
        {
            std::unique_lock lock(decode_mutex);
            ASSERT_TRUE(decode_cv.wait_for(lock, 3s, [&] { return decode_started; }));
        }

        // Begin migration, then drop the primary before standby promotes.
        (void) on(worker,
                  [&] { return session.migrate({.url = "ws://green", .token = "t2"}, {.id = handlers::UserId{1}}); });
        primary->callbacks.on_closed(std::nullopt);
        on(worker, [] {});

        size_t ports_after_primary_loss = 0;
        {
            std::scoped_lock lock(ports_mutex);
            ports_after_primary_loss = ports.size();
        }

        // Updating activity sources before standby promotes must NOT reopen a publisher against the retired primary.
        on(worker, [&] { session.set_activity_preview_sources({"a1"}); });
        {
            std::scoped_lock lock(ports_mutex);
            EXPECT_EQ(ports.size(), ports_after_primary_loss);
        }

        // Release blocked JPEG decode and also invoke the old auxiliary viewer's on_video callback.
        {
            std::scoped_lock lock(decode_mutex);
            release_decode = true;
        }
        decode_cv.notify_all();
        ASSERT_EQ(decoded_frame_dropped_future.wait_for(3s), std::future_status::ready);
        media::LiveKitTrack cam_track;
        cam_track.identity = "2";
        cam_track.info.set_source(livekit::CAMERA);
        viewer_port->callbacks.on_video(cam_track, media::BgraVideoFrameView{});
        on(worker, [] {});

        EXPECT_EQ(preview_frames.load(), 0u);
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ReentrantPreviewReacquisitionFromFrameRemovedKeepsPreviewSubscribed) {
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        bool reacquire = false;

        call::Session::Callbacks callbacks;
        callbacks.media.on_frame_removed = [&](media::Kind, const std::string& key) {
            if (reacquire && key == "preview:u:42" && session_ptr) {
                reacquire = false;
                session_ptr->set_stream_preview(7, "u:42");
            }
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");
        auto* peer = join.add_other_participants();
        peer->set_sid("peer42");
        peer->set_identity("42");
        auto* screen = peer->add_tracks();
        screen->set_sid("screen42");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);

        (void) on(worker,
                  [&] { return session.connect({.url = "ws://room", .token = "t1"}, {.id = handlers::UserId{1}}); });
        ports[0]->complete_join(join);
        on(worker, [&] { session.set_stream_preview(7, "u:42"); });
        reacquire = true;
        ports[0]->callbacks.on_subscription_failed(stream_track("screen42", "peer42", "42", livekit::SCREEN_SHARE));
        on(worker, [] {});

        std::string last_preview_cmd;
        {
            std::scoped_lock lock(ports[0]->mutex);
            for (const auto& cmd : ports[0]->calls) {
                if (cmd == "42:preview" || cmd == "42:unpreview")
                    last_preview_cmd = cmd;
            }
        }
        EXPECT_EQ(last_preview_cmd, "42:preview");
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ActivityDemandCallbackCanMutateActivitySourcesSafely) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        bool mutate_on_off = false;
        bool reentrant_mutated = false;
        std::vector<std::string> demands_off;

        call::Session::Callbacks callbacks;
        callbacks.media.on_activity_preview_demand = [&](std::string activity, bool enabled) {
            if (!enabled)
                demands_off.push_back(activity);
            if (mutate_on_off && !enabled && session_ptr) {
                mutate_on_off = false;
                reentrant_mutated = true;
                session_ptr->set_activity_preview_sources({});
            }
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");

        (void) on(worker, [&] {
            session.set_activity_preview_sources({"a1", "a2"});
            return session.connect({.url = "ws://room", .token = "t1"}, {.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> primary;
        {
            std::scoped_lock lock(ports_mutex);
            ASSERT_EQ(ports.size(), 1u);
            primary = ports[0];
        }
        primary->complete_join(join);
        primary->callbacks.on_activity_preview_demand("a1", true);
        primary->callbacks.on_activity_preview_demand("a2", true);
        on(worker, [] {});

        // Dropping a1 triggers demand-off which synchronously clears all activity_sources_.
        mutate_on_off = true;
        on(worker, [&] { session.set_activity_preview_sources({"a2"}); });
        EXPECT_TRUE(reentrant_mutated);
        EXPECT_EQ(demands_off, (std::vector<std::string>{"a1", "a2"}));
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ReentrantDisconnectDuringMigrationCommitDrainsOldClientSafely) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        uint64_t migration_attempt = 0;

        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t attempt, std::optional<int64_t>) {
            if (migration_attempt != 0 && attempt == migration_attempt && session_ptr)
                session_ptr->disconnect();
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");

        (void) on(worker,
                  [&] { return session.connect({.url = "ws://blue", .token = "t1"}, {.id = handlers::UserId{1}}); });
        ports[0]->complete_join(join);
        on(worker, [] {});

        migration_attempt = on(worker, [&] {
            return session.migrate({.url = "ws://green", .token = "t2"}, {.id = handlers::UserId{1}});
        });
        ASSERT_EQ(ports.size(), 2u);
        ports[1]->negotiate_sources({livekit::MICROPHONE});
        ports[1]->callbacks.on_joined(join);
        on(worker, [] {});

        EXPECT_FALSE(session.connected());
        EXPECT_EQ(ports[0]->count("disconnect"), 1u);
        EXPECT_EQ(ports[1]->count("disconnect"), 1u);
    }

    TEST(CallSession, RecursiveDisconnectFromChannelLeaveNotificationIsIdempotent) {
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        int leave_notifications = 0;

        call::Session::Callbacks callbacks;
        callbacks.on_notification = [&](media::NotificationSound sound) {
            if (sound == media::NotificationSound::ChannelLeave) {
                ++leave_notifications;
                if (session_ptr)
                    session_ptr->disconnect();
            }
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");

        const auto first = on(worker, [&] {
            return session.connect({.url = "ws://room", .token = "t1"}, {.id = handlers::UserId{1}});
        });
        ports[0]->complete_join(join);
        on(worker, [] {});

        on(worker, [&] { session.disconnect(); });
        EXPECT_EQ(leave_notifications, 1);
        EXPECT_EQ(ports[0]->count("disconnect"), 1u);

        const auto second = on(worker, [&] {
            return session.connect({.url = "ws://room", .token = "t2"}, {.id = handlers::UserId{1}});
        });
        // One attempt increment for the disconnect, one for the new connect.
        EXPECT_EQ(second, first + 2);
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ReentrantDisconnectFromParticipantCallbacksDuringRosterReplacementIsSafe) {
        for (const bool disconnect_on_left : {true, false}) {
            std::vector<std::shared_ptr<PortState>> ports;
            utils::DelayedWorker worker;
            call::Session* session_ptr = nullptr;
            bool arm = false;
            int left_calls = 0;
            int updated_calls = 0;

            call::Session::Callbacks callbacks;
            callbacks.on_participant_left = [&](const std::string&) {
                ++left_calls;
                if (arm && disconnect_on_left && session_ptr) {
                    arm = false;
                    session_ptr->disconnect();
                }
            };
            callbacks.on_participant_updated = [&](const call::ParticipantView&) {
                ++updated_calls;
                if (arm && !disconnect_on_left && session_ptr) {
                    arm = false;
                    session_ptr->disconnect();
                }
            };
            call::Session session(worker,
                                  std::move(callbacks),
                                  discard_audio,
                                  [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                      auto state = std::make_shared<PortState>();
                                      state->callbacks = std::move(cb);
                                      ports.push_back(state);
                                      return std::make_unique<Port>(std::move(state));
                                  });
            session_ptr = &session;

            livekit::JoinResponse join;
            join.mutable_participant()->set_sid("PA_me");
            join.mutable_participant()->set_identity("1");
            auto* p2 = join.add_other_participants();
            p2->set_sid("PA_2");
            p2->set_identity("2");
            auto* p3 = join.add_other_participants();
            p3->set_sid("PA_3");
            p3->set_identity("3");

            (void) on(worker, [&] {
                return session.connect({.url = "ws://room", .token = "t1"}, {.id = handlers::UserId{1}});
            });
            ports[0]->complete_join(join);
            on(worker, [] {});

            left_calls = 0;
            updated_calls = 0;
            arm = true;

            livekit::ParticipantUpdate update;
            auto* gone2 = update.add_participants();
            gone2->set_sid("PA_2");
            gone2->set_identity("2");
            gone2->set_state(livekit::ParticipantInfo::DISCONNECTED);
            gone2->set_version(2);
            auto* gone3 = update.add_participants();
            gone3->set_sid("PA_3");
            gone3->set_identity("3");
            gone3->set_state(livekit::ParticipantInfo::DISCONNECTED);
            gone3->set_version(2);
            auto* newcomer1 = update.add_participants();
            newcomer1->set_sid("PA_4");
            newcomer1->set_identity("4");
            newcomer1->set_state(livekit::ParticipantInfo::ACTIVE);
            newcomer1->set_version(1);
            auto* newcomer2 = update.add_participants();
            newcomer2->set_sid("PA_5");
            newcomer2->set_identity("5");
            newcomer2->set_state(livekit::ParticipantInfo::ACTIVE);
            newcomer2->set_version(1);

            ports[0]->callbacks.on_participants(update);
            on(worker, [] {});

            EXPECT_FALSE(session.connected());
            if (disconnect_on_left) {
                EXPECT_EQ(left_calls, 1);
                EXPECT_EQ(updated_calls, 0);
            } else {
                EXPECT_EQ(left_calls, 2);
                EXPECT_EQ(updated_calls, 1);
            }
        }
    }

    TEST(CallSession, ReentrantDisconnectFromActivityDemandDuringJoinOrResumeSuppressesStaleNotifications) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        bool disconnect_on_demand = false;
        int connected_calls = 0;
        int channel_join_tones = 0;

        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t, std::optional<int64_t>) { ++connected_calls; };
        callbacks.on_notification = [&](media::NotificationSound sound) {
            if (sound == media::NotificationSound::ChannelJoin)
                ++channel_join_tones;
        };
        callbacks.media.on_activity_preview_demand = [&](std::string, bool enabled) {
            if (disconnect_on_demand && enabled && session_ptr) {
                disconnect_on_demand = false;
                session_ptr->disconnect();
            }
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");

        // 1. Disconnecting synchronously inside previews.resumed() must suppress on_connected.
        (void) on(worker, [&] {
            session.set_activity_preview_sources({"a1"});
            return session.connect({.url = "ws://room", .token = "t1"}, {.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> primary;
        {
            std::scoped_lock lock(ports_mutex);
            ASSERT_EQ(ports.size(), 1u);
            primary = ports[0];
        }
        primary->complete_join(join);
        primary->callbacks.on_activity_preview_demand("a1", true);
        on(worker, [] {});

        connected_calls = 0;
        disconnect_on_demand = true;
        primary->callbacks.on_resumed();
        on(worker, [] {});
        EXPECT_FALSE(session.connected());
        EXPECT_EQ(connected_calls, 0);

        // 2. Disconnecting synchronously inside previews.joined() must suppress ChannelJoin tone.
        channel_join_tones = 0;
        (void) on(worker,
                  [&] { return session.connect({.url = "ws://room", .token = "t2"}, {.id = handlers::UserId{1}}); });
        {
            std::scoped_lock lock(ports_mutex);
            primary = ports.back();
        }
        primary->callbacks.on_activity_preview_demand("a1", true);
        on(worker, [] {});
        disconnect_on_demand = true;
        primary->callbacks.on_joined(join);
        on(worker, [] {});
        EXPECT_FALSE(session.connected());
        EXPECT_EQ(channel_join_tones, 0);
    }

    TEST(CallSession, StartingMigrationInsideParticipantCallbackPreservesRemainingPrimaryRows) {
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        bool start_migration = false;
        std::vector<std::string> updated_keys;

        call::Session::Callbacks callbacks;
        callbacks.on_participant_updated = [&](const call::ParticipantView& row) {
            updated_keys.push_back(row.key);
            if (start_migration && row.key == "u:2" && session_ptr) {
                start_migration = false;
                (void) session_ptr->migrate({.url = "ws://green", .token = "t2"}, {.id = handlers::UserId{1}});
            }
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");
        (void) on(worker,
                  [&] { return session.connect({.url = "ws://blue", .token = "t1"}, {.id = handlers::UserId{1}}); });
        ports[0]->complete_join(join);
        on(worker, [] {});

        updated_keys.clear();
        start_migration = true;
        livekit::ParticipantUpdate update;
        auto* p2 = update.add_participants();
        p2->set_sid("PA_2");
        p2->set_identity("2");
        p2->set_state(livekit::ParticipantInfo::ACTIVE);
        p2->set_version(1);
        auto* p3 = update.add_participants();
        p3->set_sid("PA_3");
        p3->set_identity("3");
        p3->set_state(livekit::ParticipantInfo::ACTIVE);
        p3->set_version(1);
        ports[0]->callbacks.on_participants(update);
        on(worker, [] {});

        EXPECT_EQ(ports.size(), 2u);
        EXPECT_TRUE(std::ranges::find(updated_keys, "u:2") != updated_keys.end());
        EXPECT_TRUE(std::ranges::find(updated_keys, "u:3") != updated_keys.end());
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, NestedReportFromWatchDuringParticipantUpdatePreservesFinalWatchedState) {
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        bool watch_on_p2 = false;
        std::vector<bool> p3_watched_history;

        call::Session::Callbacks callbacks;
        callbacks.on_participant_updated = [&](const call::ParticipantView& row) {
            if (watch_on_p2 && row.key == "u:2" && session_ptr) {
                watch_on_p2 = false;
                session_ptr->watch("u:3", call::WatchChange::Add);
            }
            if (row.key == "u:3")
                p3_watched_history.push_back(call::watched(row.stream));
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_me");
        join.mutable_participant()->set_identity("1");
        (void) on(worker,
                  [&] { return session.connect({.url = "ws://room", .token = "t1"}, {.id = handlers::UserId{1}}); });
        ports[0]->complete_join(join);
        on(worker, [] {});

        watch_on_p2 = true;
        livekit::ParticipantUpdate update;
        auto* p2 = update.add_participants();
        p2->set_sid("PA_2");
        p2->set_identity("2");
        p2->set_state(livekit::ParticipantInfo::ACTIVE);
        p2->set_version(1);
        auto* p3 = update.add_participants();
        p3->set_sid("PA_3");
        p3->set_identity("3");
        p3->set_state(livekit::ParticipantInfo::ACTIVE);
        p3->set_version(1);
        auto* screen3 = p3->add_tracks();
        screen3->set_sid("TR_screen3");
        screen3->set_source(livekit::SCREEN_SHARE);
        screen3->set_type(livekit::VIDEO);
        ports[0]->callbacks.on_participants(update);
        on(worker, [] {});

        ASSERT_FALSE(p3_watched_history.empty());
        EXPECT_TRUE(p3_watched_history.back());
        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, DisconnectFromStreamReconcileDuringJoinSuppressesChannelJoin) {
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        call::Session* session_ptr = nullptr;
        bool disconnect_on_removed = false;
        int channel_join_tones = 0;

        call::Session::Callbacks callbacks;
        callbacks.on_notification = [&](media::NotificationSound sound) {
            if (sound == media::NotificationSound::ChannelJoin)
                ++channel_join_tones;
        };
        callbacks.media.on_frame_removed = [&](media::Kind, const std::string& key) {
            if (disconnect_on_removed && key == "preview:u:2" && session_ptr) {
                disconnect_on_removed = false;
                session_ptr->disconnect();
            }
        };
        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });
        session_ptr = &session;

        livekit::JoinResponse join_with_stream;
        join_with_stream.mutable_participant()->set_sid("PA_me");
        join_with_stream.mutable_participant()->set_identity("1");
        auto* peer = join_with_stream.add_other_participants();
        peer->set_sid("PA_2");
        peer->set_identity("2");
        auto* screen = peer->add_tracks();
        screen->set_sid("TR_screen");
        screen->set_source(livekit::SCREEN_SHARE);
        screen->set_type(livekit::VIDEO);

        (void) on(worker,
                  [&] { return session.connect({.url = "ws://room", .token = "t1"}, {.id = handlers::UserId{1}}); });
        ports[0]->complete_join(join_with_stream);
        on(worker, [&] { session.set_stream_preview(1, "u:2"); });

        // Reconnect while keeping preview owner 1; new join omits peer 2's stream so reconcile_streams()
        // invokes on_frame_removed("preview:u:2"), which synchronously disconnects.
        channel_join_tones = 0;
        (void) on(worker,
                  [&] { return session.connect({.url = "ws://room", .token = "t2"}, {.id = handlers::UserId{1}}); });
        livekit::JoinResponse join_without_stream;
        join_without_stream.mutable_participant()->set_sid("PA_me2");
        join_without_stream.mutable_participant()->set_identity("1");
        disconnect_on_removed = true;
        ports.back()->callbacks.on_joined(join_without_stream);
        on(worker, [] {});

        EXPECT_FALSE(session.connected());
        EXPECT_EQ(channel_join_tones, 0);
    }

    TEST(CallSession, StandbyPreviewDemandBeforeCommitReplacesPrimaryDemandAndPrunesRemovedSources) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::mutex demand_mutex;
        std::vector<std::pair<std::string, bool>> demand_events;
        utils::DelayedWorker worker;
        std::atomic<uint64_t> connected_attempt{0};
        call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt = attempt; };
        callbacks.media.on_activity_preview_demand = [&](const std::string& activity, bool enabled) {
            std::scoped_lock lock(demand_mutex);
            demand_events.emplace_back(activity, enabled);
        };

        call::Session session(worker,
                              std::move(callbacks),
                              discard_audio,
                              [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                                  auto state = std::make_shared<PortState>();
                                  state->callbacks = std::move(cb);
                                  std::scoped_lock lock(ports_mutex);
                                  ports.push_back(state);
                                  return std::make_unique<Port>(std::move(state));
                              });

        const auto count_url = [&](const std::string& url) {
            std::scoped_lock lock(ports_mutex);
            size_t total = 0;
            for (const auto& port : ports)
                if (port->saw(url))
                    ++total;
            return total;
        };
        const auto find_port = [&](const std::string& url) {
            std::shared_ptr<PortState> found;
            test_util::wait_until(
                [&] {
                    std::scoped_lock lock(ports_mutex);
                    for (const auto& port : ports) {
                        if (port->saw(url)) {
                            found = port;
                            return true;
                        }
                    }
                    return false;
                },
                3s);
            return found;
        };

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_1");
        join.mutable_participant()->set_identity("1");

        on(worker, [&] { session.set_activity_preview_sources({"act_a", "act_b"}); });
        const auto first = on(worker, [&] {
            return session.connect({.url = "ws://blue", .token = "t1"}, {.id = handlers::UserId{1}});
        });
        auto blue = find_port("ws://blue");
        ASSERT_TRUE(blue);
        blue->complete_join(join);
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == first; }, 3s));
        blue->callbacks.on_activity_preview_demand("act_a", true);
        on(worker, [] {});
        EXPECT_EQ(count_url("ws://blue/preview-source/activity/act_a"), 1u);

        // Migrate to green: standby receives demand for act_a and act_b, then act_a is removed from sources,
        // a delayed positive standby callback arrives for act_a while absent, and act_a is re-added without fresh
        // demand before commit_standby(). Only act_b should survive into green, with zero duplicates.
        const auto mig1 = on(worker, [&] {
            return session.migrate({.url = "ws://green", .token = "t2"}, {.id = handlers::UserId{1}});
        });
        auto green = find_port("ws://green");
        ASSERT_TRUE(green);
        green->callbacks.on_preview_demand(true);
        green->callbacks.on_activity_preview_demand("act_a", true);
        green->callbacks.on_activity_preview_demand("act_b", true);
        on(worker, [&] { session.set_activity_preview_sources({"act_b"}); });
        green->callbacks.on_activity_preview_demand("act_a", true);
        on(worker, [] {});
        on(worker, [&] { session.set_activity_preview_sources({"act_a", "act_b"}); });
        green->callbacks.on_joined(join);
        green->negotiate_sources({livekit::MICROPHONE});
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == mig1; }, 3s));
        on(worker, [] {});
        EXPECT_EQ(count_url("ws://green/preview-source/activity/act_a"), 0u);
        EXPECT_EQ(count_url("ws://green/preview-source/activity/act_b"), 1u);

        // Migrate to gold with NO standby demand: stale green demand must clear and emit false for act_b.
        {
            std::scoped_lock lock(demand_mutex);
            demand_events.clear();
        }
        const auto mig2 = on(worker, [&] {
            return session.migrate({.url = "ws://gold", .token = "t3"}, {.id = handlers::UserId{1}});
        });
        auto gold = find_port("ws://gold");
        ASSERT_TRUE(gold);
        gold->callbacks.on_preview_demand(false);
        gold->callbacks.on_joined(join);
        gold->negotiate_sources({livekit::MICROPHONE});
        ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == mig2; }, 3s));
        on(worker, [] {});
        EXPECT_EQ(count_url("ws://gold/preview-source/activity/act_a"), 0u);
        EXPECT_EQ(count_url("ws://gold/preview-source/activity/act_b"), 0u);
        {
            std::scoped_lock lock(demand_mutex);
            EXPECT_EQ(demand_events, (std::vector<std::pair<std::string, bool>>{{"act_b", false}}));
        }

        on(worker, [&] { session.disconnect(); });
    }

    TEST(CallSession, ShutdownWaitsForActiveNativeTapBeforeReturning) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        utils::DelayedWorker worker;
        std::promise<void> tap_entered;
        std::promise<void> tap_release;
        std::once_flag release_once;
        auto release_gate = [&] { std::call_once(release_once, [&] { tap_release.set_value(); }); };
        auto gate = tap_release.get_future().share();
        std::atomic<bool> tap_finished{false};
        std::atomic<int> frames_seen{0};

        auto session = std::make_unique<call::Session>(
            worker,
            call::Session::Callbacks{
                .media =
                    {
                        .on_frame =
                            [&](media::Kind, const std::string&, const media::VideoFrameView&) {
                                if (++frames_seen == 1) {
                                    tap_entered.set_value();
                                    gate.wait();
                                    tap_finished.store(true);
                                }
                            },
                    },
            },
            discard_audio,
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(cb);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(state);
                return std::make_unique<Port>(std::move(state));
            });

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_1");
        join.mutable_participant()->set_identity("1");
        (void) on(worker,
                  [&] { return session->connect({.url = "ws://room", .token = "t1"}, {.id = handlers::UserId{1}}); });
        auto port = [&] {
            std::scoped_lock lock(ports_mutex);
            return ports.front();
        }();
        port->complete_join(join);
        on(worker, [] {});

        const auto screen = stream_track("TR_s", "PA_2", "2", livekit::SCREEN_SHARE);
        std::promise<void> close_started;
        std::atomic<bool> destroyed{false};
        std::thread native_thread;
        std::thread teardown_thread;
        struct ThreadGuard {
            std::function<void()> release;
            std::thread& teardown;
            std::thread& native;
            ~ThreadGuard() {
                release();
                if (teardown.joinable())
                    teardown.join();
                if (native.joinable())
                    native.join();
            }
        } guard{release_gate, teardown_thread, native_thread};

        native_thread = std::thread([&] { (void) port->deliver_video(screen, media::BgraVideoFrameView{}); });
        ASSERT_EQ(tap_entered.get_future().wait_for(3s), std::future_status::ready);

        teardown_thread = std::thread([&] {
            close_started.set_value();
            session.reset();
            destroyed.store(true);
        });
        ASSERT_EQ(close_started.get_future().wait_for(3s), std::future_status::ready);
        EXPECT_FALSE(test_util::wait_until([&] { return destroyed.load(); }, 100ms));

        release_gate();
        teardown_thread.join();
        native_thread.join();
        EXPECT_TRUE(tap_finished.load());
        EXPECT_TRUE(destroyed.load());
        EXPECT_FALSE(port->deliver_video(screen, media::BgraVideoFrameView{}));
        EXPECT_EQ(frames_seen.load(), 1);
    }

    TEST(CallControllerTest, ActivityPreviewDemandCarriesActiveCallIdAndDropsEndedCalls) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::mutex events_mutex;
        std::vector<std::tuple<call::CallId, std::string, bool>> demand_events;
        std::atomic<call::CallId> token_call{0};
        std::atomic<uint64_t> token_req{0};

        call::CallController controller(
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(cb);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(state);
                return std::make_unique<Port>(std::move(state));
            },
            call::CallController::Callbacks{
                .on_token_needed =
                    [&](call::CallId id, uint64_t req, api::Freshness) {
                        token_call = id;
                        token_req = req;
                    },
                .on_activity_preview_demand =
                    [&](call::CallId id, std::string activity, bool enabled) {
                        std::scoped_lock lock(events_mutex);
                        demand_events.emplace_back(id, std::move(activity), enabled);
                    },
            });

        const auto call1 = controller.join(handlers::ServerId{1}, handlers::ChannelId{10}, {.id = handlers::UserId{1}});
        ASSERT_TRUE(test_util::wait_until([&] { return token_call.load() == call1 && token_req.load() != 0; }, 3s));
        controller.provide_token(call1, token_req.load(), handlers::LiveKitToken{.url = "ws://c1", .token = "t1"});
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                return !ports.empty();
            },
            3s));
        controller.set_activity_preview_sources(call1, {"act-1"});

        livekit::JoinResponse join;
        join.mutable_participant()->set_sid("PA_1");
        join.mutable_participant()->set_identity("1");
        auto port1 = [&] {
            std::scoped_lock lock(ports_mutex);
            return ports.front();
        }();
        port1->complete_join(join);
        port1->callbacks.on_activity_preview_demand("act-1", true);

        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(events_mutex);
                return !demand_events.empty();
            },
            3s));
        {
            std::scoped_lock lock(events_mutex);
            EXPECT_EQ(std::get<0>(demand_events.front()), call1);
            EXPECT_EQ(std::get<1>(demand_events.front()), "act-1");
            EXPECT_TRUE(std::get<2>(demand_events.front()));
            demand_events.clear();
        }

        // End call1 and establish call2; delayed demand delivered through the retained port1 must be dropped.
        controller.leave(call1);
        const auto call2 = controller.join(handlers::ServerId{1}, handlers::ChannelId{11}, {.id = handlers::UserId{1}});
        ASSERT_NE(call2, call1);
        ASSERT_TRUE(test_util::wait_until([&] { return token_call.load() == call2 && token_req.load() != 0; }, 3s));
        controller.provide_token(call2, token_req.load(), handlers::LiveKitToken{.url = "ws://c2", .token = "t2"});
        std::shared_ptr<PortState> port2;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                for (const auto& candidate : ports) {
                    if (candidate->saw("ws://c2")) {
                        port2 = candidate;
                        return true;
                    }
                }
                return false;
            },
            3s));
        controller.set_activity_preview_sources(call2, {"act-1", "act-2"});

        port2->complete_join(join);
        // Deliver stale demand from retired port1 first, then a distinct probe ("act-2") on port2
        // to establish a FIFO worker barrier proving port1's stale callbacks were processed and dropped.
        port1->callbacks.on_activity_preview_demand("act-1", true);
        port1->callbacks.on_activity_preview_demand("act-1", false);
        port2->callbacks.on_activity_preview_demand("act-2", true);

        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(events_mutex);
                return !demand_events.empty();
            },
            3s));
        {
            std::scoped_lock lock(events_mutex);
            ASSERT_EQ(demand_events.size(), 1u);
            EXPECT_EQ(std::get<0>(demand_events.front()), call2);
            EXPECT_EQ(std::get<1>(demand_events.front()), "act-2");
            EXPECT_TRUE(std::get<2>(demand_events.front()));
            demand_events.clear();
        }

        // Now deliver genuine demand for "act-1" on call2 and verify it arrives tagged with call2.
        port2->callbacks.on_activity_preview_demand("act-1", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(events_mutex);
                return !demand_events.empty();
            },
            3s));
        {
            std::scoped_lock lock(events_mutex);
            ASSERT_EQ(demand_events.size(), 1u);
            EXPECT_EQ(std::get<0>(demand_events.front()), call2);
            EXPECT_EQ(std::get<1>(demand_events.front()), "act-1");
            EXPECT_TRUE(std::get<2>(demand_events.front()));
        }
        controller.leave(call2);
        controller.shutdown();
    }

    TEST(CallControllerTest, MigrationHandoffToNewRoomPreservesRoomStartedAtMs) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::mutex state_mutex;
        std::vector<std::pair<call::Phase, std::optional<int64_t>>> states;
        std::atomic<uint64_t> token_req{0};
        std::atomic<call::CallId> token_call{0};

        call::CallController controller(
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(cb);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(state);
                return std::make_unique<Port>(std::move(state));
            },
            call::CallController::Callbacks{
                .on_state_changed =
                    [&](call::CallId,
                        call::Phase phase,
                        handlers::ServerId,
                        handlers::ChannelId,
                        std::optional<int64_t> started_at_ms) {
                        std::scoped_lock lock(state_mutex);
                        states.emplace_back(std::move(phase), started_at_ms);
                    },
                .on_token_needed =
                    [&](call::CallId call, uint64_t req, api::Freshness) {
                        token_call = call;
                        token_req = req;
                    },
            });

        const auto call_id =
            controller.join(handlers::ServerId{1}, handlers::ChannelId{42}, {.id = handlers::UserId{1}});
        ASSERT_TRUE(test_util::wait_until([&] { return token_call.load() == call_id && token_req.load() == 1; }, 3s));
        controller.provide_token(call_id, 1, handlers::LiveKitToken{.url = "ws://old-region", .token = "t1"});

        std::shared_ptr<PortState> old_port;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                for (const auto& p : ports) {
                    if (p->saw("ws://old-region")) {
                        old_port = p;
                        return true;
                    }
                }
                return false;
            },
            3s));

        const auto now_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        livekit::JoinResponse old_join;
        old_join.mutable_room()->set_sid("RM_old");
        old_join.mutable_participant()->set_identity("1");
        old_join.mutable_participant()->set_sid("PA_old");
        old_join.mutable_participant()->set_state(livekit::ParticipantInfo::ACTIVE);
        old_join.mutable_participant()->set_joined_at_ms(now_ms - 120'000);
        old_port->complete_join(old_join);

        std::optional<int64_t> initial_started;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(state_mutex);
                for (const auto& [phase, started] : states) {
                    if (std::holds_alternative<call::Connected>(phase) && started) {
                        initial_started = started;
                        return true;
                    }
                }
                return false;
            },
            3s));
        ASSERT_TRUE(initial_started);

        // Trigger make-before-break region migration.
        livekit::LeaveRequest migration_leave;
        migration_leave.set_reason(livekit::MIGRATION);
        migration_leave.set_action(livekit::LeaveRequest::RECONNECT);
        old_port->callbacks.on_leave(migration_leave);

        ASSERT_TRUE(test_util::wait_until([&] { return token_req.load() == 2; }, 3s));
        controller.provide_token(call_id, 2, handlers::LiveKitToken{.url = "ws://new-region", .token = "t2"});

        std::shared_ptr<PortState> new_port;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(ports_mutex);
                for (const auto& p : ports) {
                    if (p->saw("ws://new-region")) {
                        new_port = p;
                        return true;
                    }
                }
                return false;
            },
            3s));

        // The new region room was just created (joined_at_ms == now), so room_elapsed_ms ~ 0.
        const auto handoff_now_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        livekit::JoinResponse new_join;
        new_join.mutable_room()->set_sid("RM_new");
        new_join.mutable_participant()->set_identity("1");
        new_join.mutable_participant()->set_sid("PA_new");
        new_join.mutable_participant()->set_state(livekit::ParticipantInfo::ACTIVE);
        new_join.mutable_participant()->set_joined_at_ms(handoff_now_ms);
        new_port->callbacks.on_joined(new_join);
        new_port->microphone_negotiated();

        // Wait until old_port is disconnected after handoff completes.
        ASSERT_TRUE(test_util::wait_until([&] { return old_port->saw("disconnect"); }, 3s));

        // Verify the call stayed Connected (never dropped to Reconnecting) and kept the original start timestamp.
        controller.leave(call_id);
        std::optional<int64_t> ended_started;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(state_mutex);
                for (const auto& [phase, started] : states) {
                    if (std::holds_alternative<call::Ended>(phase)) {
                        ended_started = started;
                        return true;
                    }
                }
                return false;
            },
            3s));
        {
            std::scoped_lock lock(state_mutex);
            for (const auto& [phase, _] : states) EXPECT_FALSE(std::holds_alternative<call::Reconnecting>(phase));
        }
        EXPECT_EQ(ended_started, initial_started);
        controller.shutdown();
    }

    TEST(CallSession, HybridTileFallbackPersistsAcrossMigrationAndReconnectUntilDisconnect) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<uint64_t> token_req{0};
        std::atomic<call::CallId> token_call{0};

        call::CallController controller(
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(cb);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(state);
                return std::make_unique<Port>(std::move(state));
            },
            call::CallController::Callbacks{
                .on_token_needed =
                    [&](call::CallId call, uint64_t req, api::Freshness) {
                        token_call = call;
                        token_req = req;
                    },
            });

        auto wait_port = [&](const std::string& url) {
            std::shared_ptr<PortState> found;
            EXPECT_TRUE(test_util::wait_until(
                [&] {
                    std::scoped_lock lock(ports_mutex);
                    for (const auto& p : ports) {
                        if (p->saw(url)) {
                            found = p;
                            return true;
                        }
                    }
                    return false;
                },
                3s));
            return found;
        };

        auto make_join = [](const char* room_sid, const char* participant_sid) {
            livekit::JoinResponse join;
            join.mutable_room()->set_sid(room_sid);
            join.mutable_participant()->set_identity("1");
            join.mutable_participant()->set_sid(participant_sid);
            join.mutable_participant()->set_state(livekit::ParticipantInfo::ACTIVE);
            return join;
        };

        const auto call1 = controller.join(handlers::ServerId{1}, handlers::ChannelId{42}, {.id = handlers::UserId{1}});
        ASSERT_TRUE(test_util::wait_until([&] { return token_call.load() == call1 && token_req.load() == 1; }, 3s));
        controller.provide_token(call1, 1, handlers::LiveKitToken{.url = "ws://primary", .token = "t1"});
        auto primary = wait_port("ws://primary");
        ASSERT_NE(primary, nullptr);
        EXPECT_FALSE(primary->saw("avoid-hybrid-tile:1"));
        primary->complete_join(make_join("RM_1", "PA_1"));

        // Settled H.264 fallback on primary latches avoid_hybrid_tile in Session.
        ASSERT_TRUE(primary->callbacks.on_hybrid_tile_fallback);
        primary->callbacks.on_hybrid_tile_fallback();

        // 1) Make-before-break migration carries avoid_hybrid_tile to the standby client.
        livekit::LeaveRequest migration_leave;
        migration_leave.set_reason(livekit::MIGRATION);
        migration_leave.set_action(livekit::LeaveRequest::RECONNECT);
        primary->callbacks.on_leave(migration_leave);

        ASSERT_TRUE(test_util::wait_until([&] { return token_req.load() == 2; }, 3s));
        controller.provide_token(call1, 2, handlers::LiveKitToken{.url = "ws://standby", .token = "t2"});
        auto standby = wait_port("ws://standby");
        ASSERT_NE(standby, nullptr);
        EXPECT_TRUE(standby->saw("avoid-hybrid-tile:1"));
        standby->callbacks.on_joined(make_join("RM_2", "PA_2"));
        standby->microphone_negotiated();
        ASSERT_TRUE(test_util::wait_until([&] { return primary->saw("disconnect"); }, 3s));

        // 2) Full reconnect during the same call preserves avoid_hybrid_tile.
        livekit::LeaveRequest reconnect_leave;
        reconnect_leave.set_action(livekit::LeaveRequest::RECONNECT);
        standby->callbacks.on_leave(reconnect_leave);
        ASSERT_TRUE(test_util::wait_until([&] { return token_req.load() >= 3; }, 5s));
        const auto reconnect_req = token_req.load();
        controller.provide_token(call1,
                                 reconnect_req,
                                 handlers::LiveKitToken{.url = "ws://reconnected", .token = "t3"});
        auto reconnected = wait_port("ws://reconnected");
        ASSERT_NE(reconnected, nullptr);
        EXPECT_TRUE(reconnected->saw("avoid-hybrid-tile:1"));
        reconnected->complete_join(make_join("RM_2", "PA_3"));

        // 3) Leaving the call resets avoid_hybrid_tile cleanly for the next call.
        controller.leave(call1);
        ASSERT_TRUE(test_util::wait_until([&] { return reconnected->saw("disconnect"); }, 3s));

        const auto call2 = controller.join(handlers::ServerId{1}, handlers::ChannelId{42}, {.id = handlers::UserId{1}});
        ASSERT_TRUE(test_util::wait_until([&] { return token_call.load() == call2 && token_req.load() == 1; }, 3s));
        controller.provide_token(call2, 1, handlers::LiveKitToken{.url = "ws://fresh-call", .token = "t4"});
        auto fresh = wait_port("ws://fresh-call");
        ASSERT_NE(fresh, nullptr);
        EXPECT_FALSE(fresh->saw("avoid-hybrid-tile:1"));
        controller.shutdown();
    }

    TEST(CallSession, PrimaryFallbackDuringMigrationReconcilesStandbyAndPromotedClient) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<uint64_t> token_req{0};
        std::atomic<call::CallId> token_call{0};

        call::CallController controller(
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(cb);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(state);
                return std::make_unique<Port>(std::move(state));
            },
            call::CallController::Callbacks{
                .on_token_needed =
                    [&](call::CallId call, uint64_t req, api::Freshness) {
                        token_call = call;
                        token_req = req;
                    },
            });

        auto wait_port = [&](const std::string& url) {
            std::shared_ptr<PortState> found;
            EXPECT_TRUE(test_util::wait_until(
                [&] {
                    std::scoped_lock lock(ports_mutex);
                    for (const auto& p : ports) {
                        if (p->saw(url)) {
                            found = p;
                            return true;
                        }
                    }
                    return false;
                },
                3s));
            return found;
        };

        auto make_join = [](const char* room_sid, const char* participant_sid, bool with_peer) {
            livekit::JoinResponse join;
            join.mutable_room()->set_sid(room_sid);
            join.mutable_participant()->set_identity("1");
            join.mutable_participant()->set_sid(participant_sid);
            join.mutable_participant()->set_state(livekit::ParticipantInfo::ACTIVE);
            if (with_peer) {
                auto* peer = join.add_other_participants();
                peer->set_identity("2");
                peer->set_sid("PA_peer");
                peer->set_state(livekit::ParticipantInfo::ACTIVE);
            }
            return join;
        };

        const auto call_id =
            controller.join(handlers::ServerId{1}, handlers::ChannelId{42}, {.id = handlers::UserId{1}});
        ASSERT_TRUE(test_util::wait_until([&] { return token_call.load() == call_id && token_req.load() == 1; }, 3s));
        controller.provide_token(call_id, 1, handlers::LiveKitToken{.url = "ws://primary", .token = "t1"});
        auto primary = wait_port("ws://primary");
        ASSERT_NE(primary, nullptr);
        primary->complete_join(make_join("RM_1", "PA_1", true));

        // Start migration BEFORE primary settles on H.264.
        livekit::LeaveRequest migration_leave;
        migration_leave.set_reason(livekit::MIGRATION);
        migration_leave.set_action(livekit::LeaveRequest::RECONNECT);
        primary->callbacks.on_leave(migration_leave);
        ASSERT_TRUE(test_util::wait_until([&] { return token_req.load() == 2; }, 3s));
        controller.provide_token(call_id, 2, handlers::LiveKitToken{.url = "ws://standby", .token = "t2"});
        auto standby = wait_port("ws://standby");
        ASSERT_NE(standby, nullptr);
        EXPECT_FALSE(standby->saw("avoid-hybrid-tile:1"));

        // Promote standby while primary stays alive briefly in previous_client (had_peers == true).
        standby->callbacks.on_joined(make_join("RM_2", "PA_2", true));
        standby->microphone_negotiated();
        ASSERT_TRUE(test_util::wait_until([&] { return standby->saw("playback-unmuted"); }, 3s));
        EXPECT_FALSE(primary->saw("disconnect"));

        // Primary settles on H.264 right after standby promotion -> must still reconcile active standby client.
        ASSERT_TRUE(primary->callbacks.on_hybrid_tile_fallback);
        primary->callbacks.on_hybrid_tile_fallback();
        ASSERT_TRUE(test_util::wait_until([&] { return standby->saw("avoid-hybrid-tile:1"); }, 3s));
        controller.shutdown();
    }

    TEST(CallSession, StandbyWithSilentInheritedH264ScreenPromotesBeforeStandbyTimeout) {
        std::mutex ports_mutex;
        std::vector<std::shared_ptr<PortState>> ports;
        std::atomic<unsigned> connected{0};
        std::atomic<unsigned> disconnected{0};
        utils::DelayedWorker worker;
        call::Session session(
            worker,
            call::Session::Callbacks{
                .on_connected = [&](auto, auto) { ++connected; },
                .on_disconnected = [&](auto, auto) { ++disconnected; },
            },
            discard_audio,
            [&](media::WebRtcRuntime&, media::LiveKitPort::Callbacks cb) {
                auto state = std::make_shared<PortState>();
                state->callbacks = std::move(cb);
                std::scoped_lock lock(ports_mutex);
                ports.push_back(state);
                return std::make_unique<Port>(std::move(state));
            },
            /*standby_ready_timeout=*/4s);

        auto make_join = [](const char* room_sid, const char* participant_sid) {
            livekit::JoinResponse join;
            join.mutable_room()->set_sid(room_sid);
            join.mutable_participant()->set_identity("1");
            join.mutable_participant()->set_sid(participant_sid);
            join.mutable_participant()->set_state(livekit::ParticipantInfo::ACTIVE);
            for (const auto& [identity, psid, tsid] : std::array<std::tuple<const char*, const char*, const char*>, 2>{
                     {{"2", "PA_peer2", "TR_screen2"}, {"3", "PA_peer3", "TR_screen3"}}}) {
                auto* peer = join.add_other_participants();
                peer->set_identity(identity);
                peer->set_sid(psid);
                peer->set_state(livekit::ParticipantInfo::ACTIVE);
                auto* screen = peer->add_tracks();
                screen->set_sid(tsid);
                screen->set_type(livekit::VIDEO);
                screen->set_source(livekit::SCREEN_SHARE);
            }
            return join;
        };

        (void) on(worker, [&] {
            return session.connect({.url = "ws://primary", .token = "t1"}, handlers::User{.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> primary;
        {
            std::scoped_lock lock(ports_mutex);
            primary = ports.back();
        }
        primary->complete_join(make_join("RM_1", "PA_1"));
        ASSERT_TRUE(test_util::wait_until([&] { return connected.load() == 1; }, 3s));
        on(worker, [&] {
            session.watch("u:2", call::WatchChange::Add);
            session.watch("u:3", call::WatchChange::Add);
        });
        ASSERT_TRUE(test_util::wait_until([&] { return primary->saw("2:watch") && primary->saw("3:watch"); }, 3s));

        // Primary renders frames for both screens and settles on H.264 fallback.
        const auto pixels = std::make_shared<std::vector<uint8_t>>(16u * 16u * 4u, 0xFFu);
        auto make_frame = [&] {
            return media::BgraVideoFrameView{.data = pixels->data(),
                                             .stride = 16 * 4,
                                             .width = 16,
                                             .height = 16,
                                             .keep_alive = pixels};
        };
        primary->callbacks.on_video(stream_track("TR_screen2", "PA_peer2", "2", livekit::SCREEN_SHARE), make_frame());
        primary->callbacks.on_video(stream_track("TR_screen3", "PA_peer3", "3", livekit::SCREEN_SHARE), make_frame());
        primary->callbacks.on_hybrid_tile_fallback();
        on(worker, [] {});

        // Start make-before-break migration: standby inherits avoid_hybrid_tile.
        // Only peer "2" has a pending H.264 switch; peer "3" is an unrelated normal/AV1 screen.
        (void) on(worker, [&] {
            return session.migrate({.url = "ws://standby", .token = "t2"}, handlers::User{.id = handlers::UserId{1}});
        });
        std::shared_ptr<PortState> standby;
        {
            std::scoped_lock lock(ports_mutex);
            standby = ports.back();
        }
        EXPECT_TRUE(standby->saw("avoid-hybrid-tile:1"));
        standby->set_pending_screen_switch("2", true);
        standby->callbacks.on_joined(make_join("RM_2", "PA_2"));
        standby->microphone_negotiated();

        // Past kHandoffMissingTrackWait (1 s), standby queries has_pending_screen_switch for
        // unrelated screen "3" (false) and MUST NOT bypass freshness checks just because avoid_hybrid_tile is true.
        ASSERT_TRUE(test_util::wait_until([&] { return standby->saw("check-pending-switch:3"); }, 3s));
        EXPECT_FALSE(standby->saw("playback-unmuted"));

        // Once unrelated screen "3" delivers a fresh video frame on standby, screen "2" (awaiting
        // its 15 s silent H.264 rollback) must not block promotion past kHandoffMissingTrackWait.
        standby->callbacks.on_video(stream_track("TR_screen3", "PA_peer3", "3", livekit::SCREEN_SHARE), make_frame());
        ASSERT_TRUE(test_util::wait_until([&] { return standby->saw("playback-unmuted"); }, 2s));
        EXPECT_EQ(disconnected.load(), 0U);
        EXPECT_FALSE(standby->saw("disconnect"));
        on(worker, [&] { session.disconnect(); });
    }
} // namespace
