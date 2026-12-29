#include "media/runtime.hpp"
#include "media/video/screen/sharing.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
    namespace media = driscord::media;
    using namespace std::chrono_literals;

    struct CaptureBackend {
        std::mutex mutex;
        std::condition_variable changed;
        std::vector<int64_t> captured;
        std::vector<int64_t> delivered;
        std::optional<int64_t> blocked;
        bool released = false;
        int listings = 0;
        int starts = 0;
        int local_preview_fps = media::kDefaultLocalPreviewFps;
        media::VideoCodec native_codec = media::VideoCodec::Av1;
        bool h264_available = true;
        std::vector<int64_t> started;
        std::vector<int64_t> failed_starts;
        std::vector<int> failed_start_calls;
        std::optional<int64_t> blocked_start;
        std::vector<media::WindowCaptureMethod> methods;
        std::vector<std::array<int, 3>> shapes;
        int stops = 0;
        bool stop_blocks = false;
        std::vector<media::SharingState::State> states;
        int start_answers = 0;
        std::optional<media::StartResult> result;
        std::vector<std::pair<uint64_t, media::StartResult>> answers;
        std::vector<std::pair<AudioCaptureScope, std::string>> audio_starts;
        bool audio_starts_succeed = true;
        bool audio_own_excluded = false;
        int audio_stops = 0;
        bool failed = false;
        media::ScreenCaptureCallbacks capture_callbacks;

        template<typename Predicate>
        bool wait(Predicate predicate) {
            std::unique_lock lock(mutex);
            return changed.wait_for(lock, 5s, predicate);
        }

        void release() {
            std::scoped_lock lock(mutex);
            released = true;
            changed.notify_all();
        }
    };

    CaptureBackend* backend = nullptr;

    class ScreenSharingTest : public testing::Test {
    protected:
        void SetUp() override {
            backend = &fake;
            sharing = std::make_unique<media::ScreenSharing>(runtime,
                                                             media::ScreenSharing::Callbacks{
                                                                 .ready = [] { return true; },
                                                                 .on_preview = {},
                                                                 .on_local_frame_removed = {},
                                                                 .on_start_finished =
                                                                     [this](uint64_t id, media::StartResult result) {
                                                                         std::scoped_lock lock(fake.mutex);
                                                                         ++fake.start_answers;
                                                                         fake.result = result;
                                                                         fake.answers.emplace_back(id, result);
                                                                         fake.changed.notify_all();
                                                                     },
                                                                 .on_targets_listed =
                                                                     [this](auto, auto) {
                                                                         (void) sharing->active();
                                                                         std::scoped_lock lock(fake.mutex);
                                                                         ++fake.listings;
                                                                         fake.changed.notify_all();
                                                                     },
                                                                 .on_thumbnail =
                                                                     [this](media::CaptureSelection selection, auto) {
                                                                         (void) sharing->active();
                                                                         std::scoped_lock lock(fake.mutex);
                                                                         fake.delivered.push_back(selection.id);
                                                                         fake.changed.notify_all();
                                                                     },
                                                                 .on_changed =
                                                                     [this](media::SharingState::State state) {
                                                                         std::scoped_lock lock(fake.mutex);
                                                                         fake.states.push_back(state);
                                                                         fake.changed.notify_all();
                                                                     },
                                                             });
        }

        void TearDown() override {
            fake.release();
            sharing->shutdown();
            sharing.reset();
            backend = nullptr;
        }

        CaptureBackend fake;
        media::WebRtcRuntime runtime;
        std::unique_ptr<media::ScreenSharing> sharing;
    };

    TEST(ScreenSharingLimits, ChannelCapsLowerTheRequestedResolutionAndFrameRateOnly) {
        const media::SharingRequest request{.max_width = 2560, .max_height = 1440, .fps = 120};
        const auto capped = media::limited_sharing_request(request, 1080, 60);
        EXPECT_EQ(capped.max_width, 1920);
        EXPECT_EQ(capped.max_height, 1080);
        EXPECT_EQ(capped.fps, 60);
        const auto untouched = media::limited_sharing_request(request, 0, 0);
        EXPECT_EQ(untouched.max_width, 2560);
        EXPECT_EQ(untouched.max_height, 1440);
        EXPECT_EQ(untouched.fps, 120);
        const auto roomy = media::limited_sharing_request({.max_width = 1280, .max_height = 720, .fps = 30}, 2160, 240);
        EXPECT_EQ(roomy.max_width, 1280);
        EXPECT_EQ(roomy.max_height, 720);
        EXPECT_EQ(roomy.fps, 30);
        const auto unbounded = media::limited_sharing_request({.fps = 30}, 720, 0);
        EXPECT_EQ(unbounded.max_width, 1280);
        EXPECT_EQ(unbounded.max_height, 720);
    }

    TEST_F(ScreenSharingTest, StartsWithinTheChannelLimitsSetBeforeTheRequest) {
        sharing->set_limits(720, 30);
        (void) sharing->request_start({.selection = {.kind = media::DesktopCaptureKind::Screen, .id = 0},
                                       .max_width = 2560,
                                       .max_height = 1440,
                                       .fps = 144});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        std::scoped_lock lock(fake.mutex);
        ASSERT_EQ(fake.shapes.size(), 1u);
        EXPECT_EQ(fake.shapes[0], (std::array<int, 3>{30, 1280, 720}));
    }

    TEST_F(ScreenSharingTest, AutomaticUsesHybridTileWithANativeH264Encoder) {
        fake.native_codec = media::VideoCodec::H264;
        EXPECT_EQ(sharing->encoder(), media::ScreenEncoder::Automatic);
        (void) sharing->request_start({.selection = {.id = 1}, .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        EXPECT_EQ(sharing->active_codec(), media::VideoCodec::HybridTile);
    }

    TEST_F(ScreenSharingTest, EncoderChangesApplyOnTheNextStartAndSurviveCaptureUpdates) {
        using media::ScreenEncoder;
        using media::VideoCodec;
        const media::SharingRequest request{.selection = {.id = 1}, .fps = 60};
        EXPECT_FALSE(sharing->active_codec());
        (void) sharing->request_start(request);
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        ASSERT_EQ(sharing->active_codec(), VideoCodec::Av1);

        int answers = 1;
        int stops = 0;
        for (const auto& [preference, codec] : {std::pair{ScreenEncoder::H264, VideoCodec::H264},
                                                std::pair{ScreenEncoder::HybridTile, VideoCodec::HybridTile},
                                                std::pair{ScreenEncoder::Av1, VideoCodec::Av1}}) {
            const auto previous = sharing->active_codec();
            sharing->set_encoder(preference);
            EXPECT_EQ(sharing->encoder(), preference);
            EXPECT_EQ(sharing->active_codec(), previous);
            (void) sharing->request_update({.selection = {.id = 2}, .fps = 30});
            ++answers;
            ASSERT_TRUE(fake.wait([&] { return fake.start_answers == answers; }));
            ASSERT_TRUE(sharing->active_request());
            EXPECT_EQ(sharing->active_request()->selection.id, 2);
            EXPECT_EQ(sharing->active_codec(), previous);

            sharing->request_stop();
            ++stops;
            ASSERT_TRUE(fake.wait([&] { return fake.stops == stops; }));
            EXPECT_FALSE(sharing->active_codec());
            (void) sharing->request_start(request);
            ++answers;
            ASSERT_TRUE(fake.wait([&] { return fake.start_answers == answers; }));
            ASSERT_EQ(sharing->active_codec(), codec);
        }
    }

    TEST_F(ScreenSharingTest, UnavailableH264AndHybridTileLeaveTheEncoderChoiceIntact) {
        fake.h264_available = false;
        sharing->set_encoder(media::ScreenEncoder::Av1);
        sharing->set_encoder(media::ScreenEncoder::H264);
        EXPECT_EQ(sharing->encoder(), media::ScreenEncoder::Av1);
        sharing->set_encoder(media::ScreenEncoder::HybridTile);
        EXPECT_EQ(sharing->encoder(), media::ScreenEncoder::Av1);
        (void) sharing->request_start({.selection = {.id = 1}, .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        EXPECT_EQ(sharing->active_codec(), media::VideoCodec::Av1);
    }

    TEST_F(ScreenSharingTest, LocalPreviewFpsSettingDoesNotChangeTheActiveShareRate) {
        (void) sharing->request_start({.selection = {.kind = media::DesktopCaptureKind::Screen, .id = 1},
                                       .max_width = 1920,
                                       .max_height = 1080,
                                       .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));

        sharing->set_local_preview_fps(120);
        ASSERT_TRUE(fake.wait([this] { return fake.local_preview_fps == 120; }));
        const auto active_request = sharing->active_request();
        ASSERT_TRUE(active_request);
        EXPECT_EQ(active_request->fps, 60);
    }

    TEST_F(ScreenSharingTest, UpdatesTheSourceAndLimitsWithoutEndingTheShare) {
        (void) sharing->request_start({.selection = {.kind = media::DesktopCaptureKind::Screen, .id = 1},
                                       .max_width = 1920,
                                       .max_height = 1080,
                                       .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        sharing->set_limits(720, 30);
        (void) sharing->request_update({.selection = {.kind = media::DesktopCaptureKind::Window, .id = 2},
                                        .max_width = 2560,
                                        .max_height = 1440,
                                        .fps = 144});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 2; }));
        ASSERT_TRUE(sharing->active());
        const auto active = sharing->active_request();
        ASSERT_TRUE(active);
        EXPECT_EQ(active->selection.kind, media::DesktopCaptureKind::Window);
        EXPECT_EQ(active->selection.id, 2);
        EXPECT_EQ(active->max_width, 1280);
        EXPECT_EQ(active->max_height, 720);
        EXPECT_EQ(active->fps, 30);
        sharing->shutdown();
        EXPECT_FALSE(sharing->active_request());
        EXPECT_FALSE(sharing->selection());
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.result, media::StartResult::Started);
        EXPECT_EQ(fake.started, (std::vector<int64_t>{1, 2}));
        EXPECT_EQ(fake.shapes.back(), (std::array<int, 3>{30, 1280, 720}));
        EXPECT_EQ(fake.states, (std::vector{media::SharingState::State::Live, media::SharingState::State::Live}));
    }

    TEST_F(ScreenSharingTest, AnUpdateCannotStartAnEndedShare) {
        (void) sharing->request_update({.selection = {.id = 2}, .fps = 30});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        EXPECT_FALSE(sharing->active());
        EXPECT_FALSE(sharing->active_request());
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.starts, 0);
        EXPECT_EQ(fake.result, media::StartResult::Failed);
    }

    TEST_F(ScreenSharingTest, CaptureEndingBeforeTheUpdateDoesNotRestartIt) {
        (void) sharing->request_start({.selection = {.id = 1}, .fps = 30});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        {
            std::scoped_lock lock(fake.mutex);
            fake.failed = true;
        }
        fake.capture_callbacks.on_ended();
        (void) sharing->request_update({.selection = {.id = 2}, .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 2; }));
        EXPECT_FALSE(sharing->active());
        EXPECT_FALSE(sharing->active_request());
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.started, (std::vector<int64_t>{1}));
        EXPECT_EQ(fake.result, media::StartResult::Failed);
    }

    TEST_F(ScreenSharingTest, AFailedUpdateRestoresThePreviousCaptureAndItsMethod) {
        sharing->set_window_capture_method(media::WindowCaptureMethod::Gdi);
        (void) sharing->request_start({.selection = {.id = 1}, .fps = 30});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        {
            std::scoped_lock lock(fake.mutex);
            fake.failed_starts = {2};
        }
        sharing->set_window_capture_method(media::WindowCaptureMethod::Wgc);
        (void) sharing->request_update({.selection = {.id = 2}, .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 2; }));
        ASSERT_TRUE(sharing->active());
        ASSERT_TRUE(sharing->active_request());
        EXPECT_EQ(sharing->active_request()->selection.id, 1);
        EXPECT_EQ(sharing->active_request()->fps, 30);
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.result, media::StartResult::Failed);
        EXPECT_EQ(fake.started, (std::vector<int64_t>{1, 2, 1}));
        EXPECT_EQ(fake.methods,
                  (std::vector{media::WindowCaptureMethod::Gdi,
                               media::WindowCaptureMethod::Wgc,
                               media::WindowCaptureMethod::Gdi}));
        EXPECT_EQ(fake.states, (std::vector{media::SharingState::State::Live, media::SharingState::State::Live}));
    }

    TEST_F(ScreenSharingTest, AFailedRollbackEndsTheShareAndClearsItsSettings) {
        (void) sharing->request_start({.selection = {.id = 1}, .fps = 30});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        {
            std::scoped_lock lock(fake.mutex);
            fake.failed_starts = {1, 2};
        }
        (void) sharing->request_update({.selection = {.id = 2}, .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 2; }));
        EXPECT_FALSE(sharing->active());
        EXPECT_FALSE(sharing->active_request());
        EXPECT_FALSE(sharing->selection());
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.result, media::StartResult::Failed);
        EXPECT_EQ(fake.states, (std::vector{media::SharingState::State::Live, media::SharingState::State::Off}));
    }

    TEST_F(ScreenSharingTest, StopOvertakesAnInFlightUpdateWithoutRestoringTheCapture) {
        (void) sharing->request_start({.selection = {.id = 1}, .fps = 30});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        {
            std::scoped_lock lock(fake.mutex);
            fake.blocked_start = 2;
        }
        const auto update = sharing->request_update({.selection = {.id = 2}, .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.starts == 2; }));
        sharing->request_stop();
        fake.release();
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 2 && fake.states.size() == 2; }));
        EXPECT_FALSE(sharing->active());
        EXPECT_FALSE(sharing->active_request());
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.answers.back(), (std::pair{update, media::StartResult::Overtaken}));
        EXPECT_EQ(fake.started, (std::vector<int64_t>{1, 2}));
        EXPECT_EQ(fake.states.back(), media::SharingState::State::Off);
    }

    TEST_F(ScreenSharingTest, TheNewestUpdateKeepsItsSourceAndAnswersEachRequest) {
        (void) sharing->request_start({.selection = {.id = 1}, .fps = 30});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        {
            std::scoped_lock lock(fake.mutex);
            fake.blocked_start = 2;
        }
        const auto first = sharing->request_update({.selection = {.id = 2}, .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.starts == 2; }));
        const auto latest = sharing->request_update({.selection = {.id = 3}, .fps = 120});
        fake.release();
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 3; }));
        ASSERT_TRUE(sharing->active_request());
        EXPECT_EQ(sharing->active_request()->selection.id, 3);
        EXPECT_EQ(sharing->active_request()->fps, 120);
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.answers[1], (std::pair{first, media::StartResult::Overtaken}));
        EXPECT_EQ(fake.answers[2], (std::pair{latest, media::StartResult::Started}));
        EXPECT_EQ(fake.started, (std::vector<int64_t>{1, 2, 1, 3}));
        EXPECT_EQ(fake.states,
                  (std::vector{media::SharingState::State::Live,
                               media::SharingState::State::Live,
                               media::SharingState::State::Live}));
    }

    TEST_F(ScreenSharingTest, AQueuedRestoreNotificationCannotReviveTheEndedShare) {
        (void) sharing->request_start({.selection = {.id = 1}, .fps = 30});
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        {
            std::scoped_lock lock(fake.mutex);
            fake.blocked_start = 2;
            fake.failed_start_calls = {4, 5};
        }
        (void) sharing->request_update({.selection = {.id = 2}, .fps = 60});
        ASSERT_TRUE(fake.wait([this] { return fake.starts == 2; }));
        (void) sharing->request_update({.selection = {.id = 3}, .fps = 120});
        fake.release();
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 3; }));
        EXPECT_FALSE(sharing->active());
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.started, (std::vector<int64_t>{1, 2, 1, 3, 1}));
        EXPECT_EQ(fake.states, (std::vector{media::SharingState::State::Live, media::SharingState::State::Off}));
    }

    TEST_F(ScreenSharingTest, DeliversEachThumbnailBeforeCapturingTheNextWindow) {
        fake.blocked = 2;
        sharing->refresh_targets(240, 150);
        ASSERT_TRUE(fake.wait([this] { return fake.captured.size() == 2; }));
        {
            std::scoped_lock lock(fake.mutex);
            EXPECT_EQ(fake.listings, 1);
            EXPECT_EQ(fake.delivered, (std::vector<int64_t>{1}));
        }
        fake.release();
        ASSERT_TRUE(fake.wait([this] { return fake.delivered.size() == 3; }));
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.delivered, (std::vector<int64_t>{1, 2, 3}));
    }

    TEST_F(ScreenSharingTest, RefreshDiscardsAnInFlightThumbnailAndTheOldPendingCaptures) {
        fake.blocked = 1;
        sharing->refresh_targets(240, 150);
        ASSERT_TRUE(fake.wait([this] { return fake.captured.size() == 1; }));
        sharing->refresh_targets(240, 150);
        fake.release();
        ASSERT_TRUE(fake.wait([this] { return fake.delivered.size() >= 3; }));
        sharing->shutdown();
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.listings, 2);
        EXPECT_EQ(fake.captured, (std::vector<int64_t>{1, 1, 2, 3}));
        EXPECT_EQ(fake.delivered, (std::vector<int64_t>{1, 2, 3}));
    }

    TEST_F(ScreenSharingTest, StartingTheShareDiscardsInFlightAndPendingThumbnails) {
        fake.blocked = 1;
        sharing->refresh_targets(240, 150);
        ASSERT_TRUE(fake.wait([this] { return fake.captured.size() == 1; }));
        (void) sharing->request_start({.selection = {.kind = media::DesktopCaptureKind::Window, .id = 2}, .fps = 30});
        fake.release();
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        sharing->shutdown();
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.starts, 1);
        EXPECT_EQ(fake.captured, (std::vector<int64_t>{1}));
        EXPECT_TRUE(fake.delivered.empty());
    }

    TEST_F(ScreenSharingTest, StoppingDiscardsInFlightAndPendingThumbnails) {
        fake.blocked = 1;
        sharing->refresh_targets(240, 150);
        ASSERT_TRUE(fake.wait([this] { return fake.captured.size() == 1; }));
        sharing->request_stop();
        fake.release();
        ASSERT_TRUE(fake.wait([this] { return fake.stops > 0; }));
        sharing->shutdown();
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.captured, (std::vector<int64_t>{1}));
        EXPECT_TRUE(fake.delivered.empty());
    }

    struct AudioCase {
        media::SharingRequest request;
        std::optional<std::pair<AudioCaptureScope, std::string>> captured;
        media::StartResult result;
    };

    class ScreenSharingAudioTest
        : public ScreenSharingTest
        , public testing::WithParamInterface<AudioCase> {};

    TEST_P(ScreenSharingAudioTest, CapturesTheSoundTheRequestNamesOrSharesWithoutIt) {
        (void) sharing->request_start(GetParam().request);
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        const bool with_audio = sharing->outgoing() == media::ScreenSharing::Outgoing::ScreenWithAudio;
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.result, GetParam().result);
        EXPECT_EQ(fake.stops, 0) << "the picture must keep going without the sound";
        if (GetParam().captured) {
            EXPECT_EQ(fake.audio_starts, (std::vector{*GetParam().captured}));
        } else {
            EXPECT_TRUE(fake.audio_starts.empty());
        }
        EXPECT_EQ(with_audio, GetParam().result == media::StartResult::Started && GetParam().captured.has_value());
    }

    media::SharingRequest
    share(media::DesktopCaptureKind kind, int64_t id, media::ShareAudio audio, AudioCaptureTarget target = {}) {
        return {.selection = {.kind = kind, .id = id}, .fps = 30, .audio = audio, .audio_target = std::move(target)};
    }

    INSTANTIATE_TEST_SUITE_P(
        Sources,
        ScreenSharingAudioTest,
        testing::Values(AudioCase{share(media::DesktopCaptureKind::Window, 2, media::ShareAudio::Source),
                                  std::pair{AudioCaptureScope::Process, std::string("4242")},
                                  media::StartResult::Started},
                        AudioCase{share(media::DesktopCaptureKind::Screen, 0, media::ShareAudio::Source),
                                  std::pair{AudioCaptureScope::Everything, std::string()},
                                  media::StartResult::Started},
                        AudioCase{share(media::DesktopCaptureKind::Window, 3, media::ShareAudio::Source),
                                  std::nullopt,
                                  media::StartResult::StartedWithoutAudio},
                        AudioCase{share(media::DesktopCaptureKind::Portal, 0, media::ShareAudio::Source),
                                  std::nullopt,
                                  media::StartResult::StartedWithoutAudio},
                        AudioCase{share(media::DesktopCaptureKind::Window, 2, media::ShareAudio::Off),
                                  std::nullopt,
                                  media::StartResult::Started},
                        AudioCase{share(media::DesktopCaptureKind::Portal,
                                        0,
                                        media::ShareAudio::Target,
                                        {.scope = AudioCaptureScope::Application, .id = "firefox"}),
                                  std::pair{AudioCaptureScope::Application, std::string("firefox")},
                                  media::StartResult::Started}));

    TEST_F(ScreenSharingTest, ASoundThatCannotBeCapturedLeavesThePictureOn) {
        fake.audio_starts_succeed = false;
        (void) sharing->request_start(share(media::DesktopCaptureKind::Window, 2, media::ShareAudio::Source));
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        EXPECT_EQ(sharing->outgoing(), media::ScreenSharing::Outgoing::Screen);
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.result, media::StartResult::StartedWithoutAudio);
        EXPECT_EQ(fake.stops, 0);
    }

    TEST_F(ScreenSharingTest, OwnWindowAudioStaysExcludedWithoutReportingACaptureFailure) {
        fake.audio_starts_succeed = false;
        fake.audio_own_excluded = true;
        (void) sharing->request_start(share(media::DesktopCaptureKind::Window, 2, media::ShareAudio::Source));
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        EXPECT_EQ(sharing->outgoing(), media::ScreenSharing::Outgoing::Screen);
        ASSERT_TRUE(sharing->active_request());
        EXPECT_EQ(sharing->active_request()->audio, media::ShareAudio::Off);
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.result, media::StartResult::Started);
        EXPECT_EQ(fake.audio_starts, (std::vector{std::pair{AudioCaptureScope::Process, std::string("4242")}}));
        EXPECT_EQ(fake.stops, 0);
    }

    TEST_F(ScreenSharingTest, AnExplicitAudioTargetFailureIsStillReported) {
        fake.audio_starts_succeed = false;
        fake.audio_own_excluded = true;
        (void) sharing->request_start(share(media::DesktopCaptureKind::Window,
                                            2,
                                            media::ShareAudio::Target,
                                            {.scope = AudioCaptureScope::Process, .id = "4242"}));
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        EXPECT_EQ(sharing->outgoing(), media::ScreenSharing::Outgoing::Screen);
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.result, media::StartResult::StartedWithoutAudio);
        EXPECT_EQ(fake.audio_starts, (std::vector{std::pair{AudioCaptureScope::Process, std::string("4242")}}));
    }

    TEST_F(ScreenSharingTest, UpdatingOnlyVideoPreservesTheActiveSoundAndItsName) {
        const AudioCaptureTarget target{.scope = AudioCaptureScope::Application, .id = "firefox", .name = "Firefox"};
        (void) sharing->request_start(share(media::DesktopCaptureKind::Screen, 1, media::ShareAudio::Target, target));
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        auto update = *sharing->active_request();
        update.selection = {.kind = media::DesktopCaptureKind::Window, .id = 2};
        update.fps = 60;
        (void) sharing->request_update(update);
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 2; }));
        EXPECT_EQ(sharing->outgoing(), media::ScreenSharing::Outgoing::ScreenWithAudio);
        ASSERT_TRUE(sharing->active_request());
        EXPECT_EQ(sharing->active_request()->audio_target.name, "Firefox");
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.audio_starts.size(), 1u);
        EXPECT_EQ(fake.audio_stops, 0);
        EXPECT_EQ(fake.result, media::StartResult::Started);
        EXPECT_EQ(fake.states, (std::vector{media::SharingState::State::Live, media::SharingState::State::Live}));
    }

    TEST_F(ScreenSharingTest, AChangedSourceChangesItsSoundAndUnavailableSoundIsReportedAsOff) {
        (void) sharing->request_start(share(media::DesktopCaptureKind::Screen, 1, media::ShareAudio::Source));
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        (void) sharing->request_update(share(media::DesktopCaptureKind::Window, 2, media::ShareAudio::Source));
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 2; }));
        EXPECT_EQ(sharing->outgoing(), media::ScreenSharing::Outgoing::ScreenWithAudio);
        (void) sharing->request_update(share(media::DesktopCaptureKind::Window, 3, media::ShareAudio::Source));
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 3; }));
        ASSERT_TRUE(sharing->active_request());
        EXPECT_EQ(sharing->active_request()->selection.id, 3);
        EXPECT_EQ(sharing->active_request()->audio, media::ShareAudio::Off);
        EXPECT_EQ(sharing->outgoing(), media::ScreenSharing::Outgoing::Screen);
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.result, media::StartResult::StartedWithoutAudio);
        EXPECT_EQ(fake.audio_starts,
                  (std::vector{std::pair{AudioCaptureScope::Everything, std::string()},
                               std::pair{AudioCaptureScope::Process, std::string("4242")}}));
        EXPECT_EQ(fake.audio_stops, 2);
        EXPECT_EQ(fake.states,
                  (std::vector{media::SharingState::State::Live,
                               media::SharingState::State::Live,
                               media::SharingState::State::Live}));
    }

    TEST_F(ScreenSharingTest, ReportsTheStopBeforeTheCaptureHasStopped) {
        (void) sharing->request_start(share(media::DesktopCaptureKind::Screen, 0, media::ShareAudio::Off));
        ASSERT_TRUE(fake.wait([this] { return fake.start_answers == 1; }));
        {
            std::scoped_lock lock(fake.mutex);
            fake.stop_blocks = true;
        }
        sharing->request_stop();
        ASSERT_TRUE(fake.wait([this] { return fake.stops == 1; }));
        ASSERT_TRUE(fake.wait([this] { return fake.states.size() == 2; }));
        EXPECT_FALSE(sharing->active());
        std::scoped_lock lock(fake.mutex);
        EXPECT_EQ(fake.states.back(), media::SharingState::State::Off);
        EXPECT_FALSE(fake.released) << "the capture is still stopping";
    }

    TEST_F(ScreenSharingTest, ListsAllApplicationsBeforeThePlatformsSounds) {
        std::vector<AudioCaptureTarget> listed;
        sharing.reset();
        sharing = std::make_unique<media::ScreenSharing>(
            runtime,
            media::ScreenSharing::Callbacks{
                .ready = [] { return true; },
                .on_targets_listed =
                    [this, &listed](auto, std::vector<AudioCaptureTarget> audio) {
                        std::scoped_lock lock(fake.mutex);
                        listed = std::move(audio);
                        ++fake.listings;
                        fake.changed.notify_all();
                    },
            });
        sharing->refresh_targets();
        ASSERT_TRUE(fake.wait([this] { return fake.listings == 1; }));
        std::scoped_lock lock(fake.mutex);
        ASSERT_EQ(listed.size(), 2u);
        EXPECT_EQ(listed[0].scope, AudioCaptureScope::Everything);
        EXPECT_EQ(listed[1].scope, AudioCaptureScope::Application);
        EXPECT_EQ(listed[1].id, "firefox");
    }
} // namespace

namespace driscord::media {
    WebRtcRuntime::WebRtcRuntime() = default;
    WebRtcRuntime::~WebRtcRuntime() = default;
    VideoCodec WebRtcRuntime::screen_codec() const { return backend->native_codec; }
    bool WebRtcRuntime::screen_h264_available() const { return backend->h264_available; }
    ScreenCapture::ScreenCapture(WebRtcRuntime&, ScreenCaptureCallbacks callbacks, int) {
        backend->capture_callbacks = std::move(callbacks);
    }
    ScreenCapture::~ScreenCapture() = default;
    bool ScreenCapture::portal_available() { return false; }
    std::optional<uint32_t> ScreenCapture::window_process(int64_t window_id) {
        return window_id == 2 ? std::optional<uint32_t>(4242) : std::nullopt;
    }
    std::vector<DesktopCaptureSource> ScreenCapture::sources(DesktopCaptureKind kind) {
        if (kind == DesktopCaptureKind::Window)
            return {{1, "First"}, {2, "Second"}, {3, "Third"}};
        return {};
    }
    DesktopCaptureThumbnail ScreenCapture::thumbnail(DesktopCaptureKind, int64_t id, int, int) {
        std::unique_lock lock(backend->mutex);
        backend->captured.push_back(id);
        backend->changed.notify_all();
        backend->changed.wait(lock, [id] { return backend->blocked != id || backend->released; });
        return {.rgba = {1, 2, 3, 255}, .width = 1, .height = 1};
    }
    bool
    ScreenCapture::start(DesktopCaptureKind, int64_t id, int fps, int width, int height, WindowCaptureMethod method) {
        std::unique_lock lock(backend->mutex);
        ++backend->starts;
        backend->started.push_back(id);
        backend->methods.push_back(method);
        backend->shapes.push_back({fps, width, height});
        const auto call = backend->starts;
        backend->changed.notify_all();
        backend->changed.wait(lock, [id] { return backend->blocked_start != id || backend->released; });
        return std::ranges::find(backend->failed_starts, id) == backend->failed_starts.end() &&
               std::ranges::find(backend->failed_start_calls, call) == backend->failed_start_calls.end();
    }
    void ScreenCapture::stop() noexcept {
        std::unique_lock lock(backend->mutex);
        ++backend->stops;
        backend->changed.notify_all();
        backend->changed.wait(lock, [] { return !backend->stop_blocks || backend->released; });
    }
    bool ScreenCapture::failed() const noexcept {
        std::scoped_lock lock(backend->mutex);
        return backend->failed;
    }
    bool ScreenCapture::paused() const noexcept { return false; }
    void ScreenCapture::set_preview_enabled(bool, bool) {}
    void ScreenCapture::set_local_preview_fps(int fps) {
        std::scoped_lock lock(backend->mutex);
        backend->local_preview_fps = fps;
        backend->changed.notify_all();
    }
    void ScreenCapture::set_remote_preview_enabled(bool) {}
    void WebRtcRuntime::submit_system_audio_10ms(std::span<const int16_t>) {}
} // namespace driscord::media

namespace {
    class FakeSystemAudio final : public SystemAudioCapture {
    public:
        bool start(AudioCaptureScope scope, const std::string& id, AudioCallback) override {
            std::scoped_lock lock(backend->mutex);
            backend->audio_starts.emplace_back(scope, id);
            return backend->audio_starts_succeed;
        }
        bool own_audio_excluded() const override {
            std::scoped_lock lock(backend->mutex);
            return backend->audio_own_excluded;
        }
        void stop() override {
            std::scoped_lock lock(backend->mutex);
            ++backend->audio_stops;
        }
    };
} // namespace

std::vector<AudioCaptureTarget> SystemAudioCapture::list_targets() {
    return {{.scope = AudioCaptureScope::Application, .id = "firefox", .name = "Firefox"}};
}
std::unique_ptr<SystemAudioCapture> SystemAudioCapture::create() { return std::make_unique<FakeSystemAudio>(); }
