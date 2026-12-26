#include "environment.hpp"
#include "media_metrics.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <optional>
#include <vector>

namespace {

    using driscord::media::InboundAudio;
    using driscord::media::InboundRtpStream;
    using driscord::media::InboundVideo;

    TEST(ConcealmentRate, ZeroTotalSamplesIsZeroNotNan) {
        EXPECT_EQ(test_util::concealment_rate(InboundAudio{.concealed_samples = 500}), 0.0);
    }

    TEST(ConcealmentRate, ComputesFractionOfPlayedOutSamples) {
        InboundAudio audio;
        audio.concealed_samples = 4'800;
        audio.total_samples_received = 48'000;
        EXPECT_DOUBLE_EQ(test_util::concealment_rate(audio), 0.1);

        InboundRtpStream voice;
        voice.media = InboundAudio{.total_samples_received = 96'000, .concealed_samples = 960};
        EXPECT_DOUBLE_EQ(test_util::concealment_rate(voice), 0.01);
    }

    TEST(ConcealmentRate, AVideoStreamConcealsNothing) {
        InboundRtpStream video;
        video.media = InboundVideo{.frames_received = 30};
        EXPECT_EQ(test_util::concealment_rate(video), 0.0);
    }

    TEST(HarmonicFramerate, EvenPacingRecoversNominalFps) {
        constexpr double kFrameDelay = 1.0 / 30.0;
        constexpr int kFrames = 300;
        InboundVideo video;
        video.total_inter_frame_delay_seconds = kFrames * kFrameDelay;
        video.total_squared_inter_frame_delay_seconds = kFrames * kFrameDelay * kFrameDelay;
        EXPECT_NEAR(test_util::harmonic_framerate(video), 30.0, 1e-9);
    }

    TEST(HarmonicFramerate, SingleLongGapCollapsesTheValue) {
        constexpr double kFrameDelay = 1.0 / 30.0;
        constexpr int kFrames = 299;
        InboundVideo video;
        video.total_inter_frame_delay_seconds = kFrames * kFrameDelay + 2.0;
        video.total_squared_inter_frame_delay_seconds = kFrames * kFrameDelay * kFrameDelay + 4.0;
        EXPECT_LT(test_util::harmonic_framerate(video), 5.0);
        InboundVideo empty;
        EXPECT_EQ(test_util::harmonic_framerate(empty), 0.0);
    }

    TEST(PlayoutSkew, RequiresBothTracksToHavePlayedOut) {
        InboundRtpStream audio;
        InboundRtpStream video;
        video.media = InboundVideo{};
        EXPECT_FALSE(test_util::playout_skew_ms(audio, video).has_value());
        audio.estimated_playout_timestamp_ms = 1'000.0;
        EXPECT_FALSE(test_util::playout_skew_ms(audio, video).has_value());
        video.estimated_playout_timestamp_ms = 970.0;
        const auto skew = test_util::playout_skew_ms(audio, video);
        ASSERT_TRUE(skew.has_value());
        EXPECT_DOUBLE_EQ(*skew, 30.0);
    }

    TEST(Percentile, NearestRank) {
        std::vector<double> values;
        for (int i = 100; i >= 1; --i) {
            values.push_back(i);
        }
        EXPECT_DOUBLE_EQ(test_util::percentile(values, 50.0), 50.0);
        EXPECT_DOUBLE_EQ(test_util::percentile(values, 95.0), 95.0);
        EXPECT_DOUBLE_EQ(test_util::percentile(values, 100.0), 100.0);
        EXPECT_DOUBLE_EQ(test_util::percentile(values, 0.0), 1.0);
        EXPECT_EQ(test_util::percentile({}, 50.0), 0.0);
    }

    TEST(QualityGate, EnforceModeFailsAndSoftModeLogsOnly) {
        {
            const test_util::ScopedEnv enforce("DRISCORD_QUALITY_ENFORCE", std::nullopt);
            EXPECT_TRUE(test_util::gate_le("unit.pass", 1.0, 2.0));
            EXPECT_FALSE(test_util::gate_le("unit.fail", 3.0, 2.0));
            EXPECT_TRUE(test_util::gate_ge("unit.pass", 2.0, 1.0));
            EXPECT_FALSE(test_util::gate_ge("unit.fail", 0.5, 1.0));
        }
        {
            const test_util::ScopedEnv soft("DRISCORD_QUALITY_ENFORCE", "soft");
            EXPECT_TRUE(test_util::gate_le("unit.soft", 3.0, 2.0));
            EXPECT_TRUE(test_util::gate_ge("unit.soft", 0.5, 1.0));
        }
    }

    TEST(SampleStats, CollectsRequestedCountAndStopsOnFailure) {
        struct FakeSession {
            int calls = 0;
            int fail_at = -1;
            bool get_stats(std::function<void(int)> callback) {
                if (calls == fail_at) {
                    return false;
                }
                callback(calls++);
                return true;
            }
        };

        FakeSession ok;
        const auto samples = test_util::sample_stats<int>(ok, 3, std::chrono::milliseconds{0});
        EXPECT_EQ(samples, (std::vector<int>{0, 1, 2}));

        FakeSession failing;
        failing.fail_at = 1;
        const auto partial = test_util::sample_stats<int>(failing, 3, std::chrono::milliseconds{0});
        EXPECT_EQ(partial, (std::vector<int>{0}));
    }

} // namespace
