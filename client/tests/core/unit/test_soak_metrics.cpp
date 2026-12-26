#include "soak_metrics.hpp"

#include <gtest/gtest.h>

namespace {
    using namespace driscord::media;
    using namespace test_util;

    InboundRtpStream audio_stream(uint64_t packets, int64_t lost, uint64_t samples, uint64_t concealed) {
        InboundRtpStream stream;
        stream.packets_received = packets;
        stream.packets_lost = lost;
        stream.bytes_received = packets * 100;
        stream.jitter_seconds = 0.004;
        stream.jitter_buffer_delay_seconds = 0.02 * static_cast<double>(samples);
        stream.jitter_buffer_emitted_count = samples;
        stream.media = InboundAudio{.total_samples_received = samples, .concealed_samples = concealed};
        return stream;
    }

    InboundRtpStream video_stream(uint64_t packets, int64_t lost, uint32_t decoded, double frozen) {
        InboundRtpStream stream;
        stream.packets_received = packets;
        stream.packets_lost = lost;
        stream.bytes_received = packets * 1000;
        stream.nack_count = static_cast<uint32_t>(lost);
        stream.media = InboundVideo{.frames_decoded = decoded,
                                    .frame_width = 1920,
                                    .frame_height = 1080,
                                    .freeze_count = frozen > 0 ? 1u : 0u,
                                    .total_freezes_duration_seconds = frozen};
        return stream;
    }

    TEST(SoakMetrics, AudioIntervalIsADeltaAndLossIsConcealedOverTotal) {
        const auto before = audio_stream(1000, 0, 480'000, 0);
        const auto after = audio_stream(2000, 10, 960'000, 4'800);
        const auto interval = audio_interval(&before, after, 10.0);
        EXPECT_EQ(interval.total_samples, 480'000u);
        EXPECT_EQ(interval.concealed_samples, 4'800u);
        EXPECT_NEAR(interval.concealed_pct, 1.0, 1e-9);
        EXPECT_EQ(interval.packets_received, 1000u);
        EXPECT_EQ(interval.packets_lost, 10u);
        EXPECT_NEAR(interval.loss_pct, 100.0 * 10 / 1010, 1e-9);
        EXPECT_NEAR(interval.kbps, 8.0 * 100'000 / 10.0 / 1000.0, 1e-9);
        EXPECT_NEAR(interval.jitter_ms, 4.0, 1e-9);
        EXPECT_NEAR(interval.jitter_buffer_ms, 20.0, 1e-6);
    }

    TEST(SoakMetrics, CounterResetStartsFromZeroAndNegativeLossIsIgnored) {
        const auto before = video_stream(5000, 5, 3000, 0.0);
        const auto after = video_stream(100, 0, 60, 0.0);
        const auto reset = video_interval(&before, after, 1.0);
        EXPECT_EQ(reset.frames_decoded, 60u);
        EXPECT_EQ(reset.packets_received, 100u);

        const auto duplicates = video_stream(6000, 2, 3600, 0.0);
        EXPECT_EQ(video_interval(&before, duplicates, 10.0).packets_lost, 0u);
    }

    TEST(SoakMetrics, VideoIntervalReportsFramesFreezesAndResolution) {
        const auto before = video_stream(1000, 0, 600, 0.0);
        const auto after = video_stream(2000, 20, 1200, 0.5);
        const auto interval = video_interval(&before, after, 10.0);
        EXPECT_NEAR(interval.decoded_fps, 60.0, 1e-9);
        EXPECT_EQ(interval.width, 1920u);
        EXPECT_EQ(interval.freeze_count, 1u);
        EXPECT_NEAR(interval.freeze_seconds, 0.5, 1e-9);
        EXPECT_EQ(interval.nack_count, 20u);
        EXPECT_NEAR(interval.kbps, 8.0 * 1'000'000 / 10.0 / 1000.0, 1e-9);
    }

    TEST(SoakMetrics, ToneNeedsEnoughFramesNearTheExpectedFrequency) {
        ToneObservation before;
        ToneObservation after;
        after.frames = 1000;
        after.sample_rate_hz = 48'000;
        after.analyzed_samples = 480'000;
        after.positive_crossings = 4'400;
        EXPECT_TRUE(tone_interval(&before, after, 440.0, 10.0).ok);
        EXPECT_NEAR(tone_interval(&before, after, 440.0, 10.0).hz, 440.0, 1e-9);
        EXPECT_FALSE(tone_interval(&before, after, 880.0, 10.0).ok);
        after.frames = 400;
        EXPECT_FALSE(tone_interval(&before, after, 440.0, 10.0).ok);
        EXPECT_FALSE(tone_interval(nullptr, ToneObservation{}, 440.0, 10.0).ok);
    }

    TEST(SoakMetrics, FailuresNameTheTrackAndTheCause) {
        SoakFindings findings;
        EXPECT_TRUE(soak_failures(findings).empty());
        auto& voice = findings.tracks["soak-sub-1/voice"];
        voice.add(audio_interval(nullptr, audio_stream(100, 0, 1000, 5), 10.0), ToneInterval{.ok = true}, 10.0, 1);
        voice.add(audio_interval(nullptr, audio_stream(100, 0, 1000, 0), 10.0), ToneInterval{.ok = false}, 10.0, 2);
        auto& screen = findings.tracks["soak-sub-1/screen"];
        screen.add(video_interval(nullptr, video_stream(100, 0, 600, 0.3), 10.0), 10.0, 1);
        findings.disconnects = 1;
        const auto failures = soak_failures(findings);
        ASSERT_EQ(failures.size(), 3u);
        EXPECT_EQ(voice.worst_concealed_interval, 1u);
        EXPECT_NEAR(voice.concealed_pct(), 0.25, 1e-9);
        EXPECT_NEAR(screen.freeze_pct(), 3.0, 1e-9);
        EXPECT_EQ(failures[0], "1 disconnects");
        EXPECT_EQ(failures[1], "soak-sub-1/screen: video freeze 3.00% > 1.0%");
        EXPECT_EQ(failures[2], "soak-sub-1/voice: tone not detected in 1 intervals");
    }

    TEST(SoakMetrics, OutboundLayerReportsRateAndLimitation) {
        OutboundRtpStream before;
        OutboundRtpStream after;
        before.bytes_sent = 1'000'000;
        before.packets_sent = 1000;
        after.bytes_sent = 2'250'000;
        after.packets_sent = 2000;
        after.nack_count = 3;
        after.rid = "f";
        after.media = OutboundVideo{.frames_encoded = 600,
                                    .frames_sent = 600,
                                    .total_encode_time_seconds = 3.0,
                                    .frame_width = 1920,
                                    .frame_height = 1080,
                                    .quality_limitation_reason = QualityLimitation::Bandwidth,
                                    .quality_limitation_bandwidth_seconds = 4.0};
        before.media = OutboundVideo{};
        const auto interval = outbound_interval(&before, after, 10.0);
        EXPECT_NEAR(interval.kbps, 8.0 * 1'250'000 / 10.0 / 1000.0, 1e-9);
        EXPECT_NEAR(interval.fps, 60.0, 1e-9);
        EXPECT_NEAR(interval.encode_ms, 5.0, 1e-9);
        EXPECT_EQ(interval.limitation, QualityLimitation::Bandwidth);
        EXPECT_NEAR(interval.limited_bandwidth_seconds, 4.0, 1e-9);
        EXPECT_EQ(interval.nack_count, 3u);
    }
} // namespace
