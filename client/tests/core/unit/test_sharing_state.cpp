#include "media/types.hpp"
#include "media/video/screen/sharing_state.hpp"

#include <gtest/gtest.h>

#include <array>
#include <limits>

namespace {

    using driscord::media::fitting_screen_resolutions;
    using driscord::media::screen_frame_rates;
    using driscord::media::ScreenCodecSupport;
    using driscord::media::ScreenMode;
    using driscord::media::SharingState;
    using driscord::media::VideoCodec;

    TEST(ScreenCodecs, RespectsTheRequestedCodecAndServerSupport) {
        const ScreenCodecSupport all{.av1 = true, .hybrid_tile = true, .h264 = true};
        for (auto codec : {VideoCodec::Av1, VideoCodec::HybridTile, VideoCodec::H264})
            EXPECT_EQ(all.select(codec), codec);

        const ScreenCodecSupport no_av1{.av1 = false, .hybrid_tile = true, .h264 = true};
        EXPECT_EQ(no_av1.select(VideoCodec::Av1), VideoCodec::HybridTile);
        const ScreenCodecSupport standard{.av1 = true, .hybrid_tile = false, .h264 = true};
        EXPECT_EQ(standard.select(VideoCodec::HybridTile), VideoCodec::H264);
        EXPECT_EQ(standard.select(VideoCodec::Av1), VideoCodec::Av1);
        const ScreenCodecSupport h264_only{.av1 = false, .hybrid_tile = false, .h264 = true};
        EXPECT_EQ(h264_only.select(VideoCodec::Av1), VideoCodec::H264);
        const ScreenCodecSupport av1_only{.av1 = true, .hybrid_tile = false, .h264 = false};
        EXPECT_EQ(av1_only.select(VideoCodec::HybridTile), VideoCodec::Av1);
        EXPECT_EQ(av1_only.select(VideoCodec::H264), VideoCodec::Av1);
    }

    TEST(ScreenCodecs, MissingVideoCapabilitiesKeepLegacyAv1AndH264Backup) {
        for (const auto& codecs :
             {ScreenCodecSupport::from_server({}), ScreenCodecSupport::from_server({"audio/opus"})}) {
            EXPECT_EQ(codecs.select(VideoCodec::Av1), VideoCodec::Av1);
            EXPECT_EQ(codecs.fallback_for(VideoCodec::Av1), VideoCodec::H264);
            EXPECT_EQ(codecs.select(VideoCodec::HybridTile), VideoCodec::H264);
            EXPECT_FALSE(codecs.fallback_for(VideoCodec::H264));
        }
    }

    TEST(ScreenCodecs, NoCommonCodecDoesNotDefaultToUnsupportedAv1) {
        auto h264_only = ScreenCodecSupport::from_server({"audio/opus", "video/h264"});
        EXPECT_EQ(h264_only.select(VideoCodec::Av1), VideoCodec::H264);
        h264_only.h264 = false; // No local H.264 encoder.
        const auto vp8_only = ScreenCodecSupport::from_server({"video/vp8"});
        for (auto codec : {VideoCodec::Av1, VideoCodec::HybridTile, VideoCodec::H264}) {
            EXPECT_FALSE(h264_only.select(codec));
            EXPECT_FALSE(vp8_only.select(codec));
        }
    }

    TEST(ScreenCodecs, RejectedHybridOnlyRetriesWithAnAdvertisedCodec) {
        const auto hybrid = ScreenCodecSupport::from_server({"video/hybridtile1"});
        EXPECT_EQ(hybrid.select(VideoCodec::Av1), VideoCodec::HybridTile);
        EXPECT_FALSE(hybrid.fallback_for(VideoCodec::HybridTile));
        const auto av1 = ScreenCodecSupport::from_server({"video/hybridtile1", "video/av1"});
        EXPECT_EQ(av1.fallback_for(VideoCodec::HybridTile), VideoCodec::Av1);
        EXPECT_FALSE(av1.fallback_for(VideoCodec::Av1));
        const auto all = ScreenCodecSupport::from_server({"video/hybridtile1", "video/av1", "video/h264"});
        EXPECT_EQ(all.fallback_for(VideoCodec::HybridTile), VideoCodec::H264);
        EXPECT_EQ(all.fallback_for(VideoCodec::Av1), VideoCodec::H264);
    }

    std::vector<std::string_view> labels(int width, int height) {
        std::vector<std::string_view> result;
        for (const auto& preset : fitting_screen_resolutions(std::array{ScreenMode{width, height, 60}})) {
            result.push_back(preset.label);
        }
        return result;
    }

    TEST(ScreenResolutions, OnlyThoseThatFitTheLargestScreenAreOffered) {
        EXPECT_EQ(labels(3840, 2160), (std::vector<std::string_view>{"4K", "2K", "1080p", "720p", "480p", "360p"}));
        EXPECT_EQ(labels(3440, 1440), (std::vector<std::string_view>{"2K", "1080p", "720p", "480p", "360p"}));
        EXPECT_EQ(labels(1920, 1200), (std::vector<std::string_view>{"1080p", "720p", "480p", "360p"}));
        EXPECT_EQ(labels(1366, 768), (std::vector<std::string_view>{"720p", "480p", "360p"}));
        EXPECT_EQ(labels(800, 400), std::vector<std::string_view>{"360p"});
    }

    TEST(ScreenResolutions, WidthAndHeightMustFitTheSameDisplay) {
        const std::array screens{ScreenMode{3840, 1600, 60}, ScreenMode{1440, 2560, 144}};
        const auto presets = fitting_screen_resolutions(screens);
        ASSERT_FALSE(presets.empty());
        EXPECT_EQ(presets.front().label, "2K");
        EXPECT_EQ(screen_frame_rates(presets.front().width, presets.front().height, screens).front(), 60);
        EXPECT_EQ(fitting_screen_resolutions({}).front().label, "360p");
    }

    TEST(ScreenFrameRates, EachResolutionOffersItsSupportedFrameRates) {
        const auto rates = [](int width, int height) {
            const auto allowed = driscord::media::screen_frame_rates(width, height);
            return std::vector<int>(allowed.begin(), allowed.end());
        };
        EXPECT_EQ(rates(3840, 2160), (std::vector<int>{120, 60, 30, 15}));
        EXPECT_EQ(rates(2560, 1440), (std::vector<int>{160, 144, 120, 60, 30, 15}));
        EXPECT_EQ(rates(1920, 1080), (std::vector<int>{240, 160, 144, 120, 60, 30, 15}));
        EXPECT_EQ(rates(1280, 720), (std::vector<int>{240, 160, 144, 120, 60, 30, 15}));
        EXPECT_EQ(rates(854, 480), (std::vector<int>{60, 30, 15}));
        EXPECT_EQ(rates(640, 360), (std::vector<int>{30, 15}));
    }

    TEST(ScreenFrameRates, UsesTheFastestDisplayThatFitsEachResolution) {
        const std::array screens{ScreenMode{3840, 2160, 59.94}, ScreenMode{1920, 1080, 143.98}};
        const auto rates = screen_frame_rates(2560, 1440, screens);
        EXPECT_EQ(std::vector<int>(rates.begin(), rates.end()), (std::vector<int>{60, 30, 15}));
        EXPECT_EQ(screen_frame_rates(3840, 2160, screens).front(), 60);
        EXPECT_EQ(screen_frame_rates(1920, 1080, screens).front(), 144);
        EXPECT_EQ(screen_frame_rates(1280, 720, screens).front(), 144);
        EXPECT_EQ(screen_frame_rates(854, 480, screens).front(), 60);
        EXPECT_EQ(screen_frame_rates(640, 360, screens).front(), 30);
    }

    TEST(ScreenFrameRates, RoundsNominalRefreshAndOnlyOffersExistingPresets) {
        std::array screens{ScreenMode{2560, 1664, 119.88}};
        EXPECT_EQ(screen_frame_rates(2560, 1440, screens).front(), 120);
        screens.front().refresh_hz = 75;
        EXPECT_EQ(screen_frame_rates(2560, 1440, screens).front(), 60);
        screens.front().refresh_hz = 240;
        EXPECT_EQ(screen_frame_rates(2560, 1440, screens).front(), 160);
    }

    TEST(ScreenFrameRates, KeepsAUsableChoiceForUnknownOrVerySlowDisplays) {
        const std::array unknown{ScreenMode{2560, 1440, 0},
                                 ScreenMode{2560, 1440, std::numeric_limits<double>::quiet_NaN()}};
        EXPECT_EQ(screen_frame_rates(2560, 1440, unknown).front(), 160);
        const std::array slow{ScreenMode{320, 240, 10}};
        const auto rates = screen_frame_rates(640, 360, slow);
        ASSERT_EQ(rates.size(), 1u);
        EXPECT_EQ(rates.front(), 15);
        const std::array smaller{ScreenMode{1920, 1080, 60}};
        EXPECT_EQ(screen_frame_rates(2560, 1440, smaller).front(), 60);
    }

    TEST(ScreenFrameRates, SavedFrameRateIsKeptOrLoweredToAnAllowedValue) {
        using driscord::media::normalized_screen_fps;
        EXPECT_EQ(normalized_screen_fps(3840, 2160, 240), 120);
        EXPECT_EQ(normalized_screen_fps(2560, 1440, 240), 160);
        EXPECT_EQ(normalized_screen_fps(1920, 1080, 144), 144);
        EXPECT_EQ(normalized_screen_fps(854, 480, 144), 60);
        EXPECT_EQ(normalized_screen_fps(640, 360, 60), 30);
        EXPECT_EQ(normalized_screen_fps(1920, 1080, 80), 60);
        EXPECT_EQ(normalized_screen_fps(640, 360, 0), 15);
        EXPECT_EQ(normalized_screen_fps(0, 0, 240), 240);
    }

    using Outgoing = SharingState::Outgoing;

    TEST(SharingState, AShareSendsItsScreenWithTheAudioItAskedFor) {
        SharingState screen;
        screen.start(false, false);
        EXPECT_TRUE(screen.active());
        EXPECT_FALSE(screen.paused());
        EXPECT_EQ(screen.outgoing(), Outgoing::Screen);

        SharingState with_audio;
        with_audio.start(true, false);
        EXPECT_TRUE(with_audio.active());
        EXPECT_EQ(with_audio.outgoing(), Outgoing::ScreenWithAudio);
    }

    TEST(SharingState, AShareFollowsItsCapturesPauseAndStillGoesOut) {
        SharingState state;
        state.start(true, false);
        EXPECT_TRUE(state.follow_capture(true));
        EXPECT_TRUE(state.paused());
        EXPECT_TRUE(state.active());
        EXPECT_EQ(state.outgoing(), Outgoing::ScreenWithAudio);
        EXPECT_FALSE(state.follow_capture(true)) << "the same pause again is no change";
        EXPECT_TRUE(state.follow_capture(false));
        EXPECT_FALSE(state.paused());
        EXPECT_FALSE(state.follow_capture(false));
    }

    TEST(SharingState, ItsStateIsOffLiveOrPaused) {
        using State = SharingState::State;
        SharingState state;
        EXPECT_EQ(state.state(), State::Off);
        state.start(false, false);
        EXPECT_EQ(state.state(), State::Live);
        EXPECT_TRUE(state.follow_capture(true));
        EXPECT_EQ(state.state(), State::Paused);
        EXPECT_TRUE(state.stop());
        EXPECT_EQ(state.state(), State::Off);
    }

    TEST(SharingState, APauseBeforeTheShareIsOnIsNoChangeAndTheShareStartsPaused) {
        SharingState state;
        EXPECT_FALSE(state.follow_capture(true));
        EXPECT_FALSE(state.paused());
        EXPECT_FALSE(state.active());
        state.start(false, true);
        EXPECT_TRUE(state.active());
        EXPECT_TRUE(state.paused());
        EXPECT_EQ(state.outgoing(), Outgoing::Screen);
    }

    TEST(SharingState, StopEndsAPausedShareOnceAndForgetsItsAudio) {
        SharingState state;
        state.start(true, true);
        EXPECT_TRUE(state.stop());
        EXPECT_FALSE(state.active());
        EXPECT_FALSE(state.paused());
        EXPECT_EQ(state.outgoing(), Outgoing::Off);
        EXPECT_FALSE(state.stop()) << "nothing was on";
        EXPECT_FALSE(state.follow_capture(false));

        state.start(false, false);
        EXPECT_EQ(state.outgoing(), Outgoing::Screen);
        EXPECT_FALSE(state.paused()) << "the next share starts as its capture is";
    }

} // namespace
