#include "call/pulse.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace {

    using driscord::call::CallStatsSnapshot;
    using driscord::call::RttHistory;
    using driscord::call::RttSample;
    using driscord::media::VoiceCallStats;

    VoiceCallStats stats(std::optional<int> rtt_ms, int64_t packets_lost = 0, size_t remote_tracks = 0) {
        VoiceCallStats stats;
        stats.connected = true;
        stats.measured = rtt_ms.has_value();
        stats.rtt_ms = rtt_ms;
        stats.packets_lost = packets_lost;
        stats.remote_tracks = remote_tracks;
        return stats;
    }

    TEST(RttHistory, ASampleIsTheLastAndTheAverage) {
        RttHistory history;
        history.add(1'000, stats(20, 3, 2));

        const auto snapshot = history.snapshot();
        EXPECT_EQ(snapshot.last_rtt_ms, 20);
        EXPECT_EQ(snapshot.avg_rtt_ms, 20);
        EXPECT_EQ(snapshot.packets_lost, 3);
        EXPECT_EQ(snapshot.remote_tracks, 2U);
        EXPECT_EQ(snapshot.history, (std::vector<RttSample>{{1'000, 20}}));
    }

    TEST(RttHistory, IncomingAudioRatesBelongOnlyToTheLatestInterval) {
        RttHistory history;
        auto sample = stats(24, 3, 2);
        sample.audio_interval_ms = 2000.0;
        sample.audio_kbps = 96.0;
        sample.audio_jitter_ms = 6.0;
        sample.audio_packets_ps = 99.0;
        sample.audio_lost_ps = 1.0;
        sample.concealed_ps = 480.0;
        history.add(2000, sample);
        const auto snapshot = history.snapshot();
        EXPECT_EQ(snapshot.audio_interval_ms, 2000.0);
        EXPECT_EQ(snapshot.audio_kbps, 96.0);
        EXPECT_EQ(snapshot.audio_jitter_ms, 6.0);
        EXPECT_EQ(snapshot.audio_packets_ps, 99.0);
        EXPECT_EQ(snapshot.audio_lost_ps, 1.0);
        EXPECT_EQ(snapshot.concealed_ps, 480.0);

        history.add(4000, stats(25));
        EXPECT_FALSE(history.snapshot().audio_kbps);
        EXPECT_FALSE(history.snapshot().concealed_ps);
    }

    TEST(RttHistory, TheScreenEncoderFollowsTheLastSampleAndResets) {
        RttHistory history;
        auto sample = stats(20);
        sample.screen_encoder = "NVENC";
        sample.screen_encoder_hardware = true;
        history.add(1'000, sample);
        EXPECT_EQ(history.snapshot().screen_encoder, "NVENC");
        EXPECT_TRUE(history.snapshot().screen_encoder_hardware);

        history.add(2'000, stats(20));
        EXPECT_TRUE(history.snapshot().screen_encoder.empty());
        history.add(3'000, sample);
        history.reset();
        EXPECT_TRUE(history.snapshot().screen_encoder.empty());
        EXPECT_FALSE(history.snapshot().screen_encoder_hardware);
    }

    TEST(RttHistory, TheAverageSkipsUnmeasuredSamples) {
        RttHistory history;
        history.add(0, stats(10));
        EXPECT_EQ(history.snapshot().avg_rtt_ms, 10);

        history.add(2'000, stats(std::nullopt));
        auto snapshot = history.snapshot();
        EXPECT_EQ(snapshot.last_rtt_ms, std::nullopt);
        EXPECT_EQ(snapshot.avg_rtt_ms, 10);

        history.add(4'000, stats(31));
        snapshot = history.snapshot();
        EXPECT_EQ(snapshot.avg_rtt_ms, 20);
        EXPECT_EQ(snapshot.history, (std::vector<RttSample>{{0, 10}, {2'000, std::nullopt}, {4'000, 31}}));
    }

    TEST(RttHistory, RoomAndConnectionRoutesStayDistinctAndReset) {
        RttHistory history;
        auto sample = stats(std::nullopt);
        sample.voice_server_region = "ru";
        sample.connection_server_name = "Frankfurt";
        sample.connection_region = "de";
        sample.connection_server_index = 2;
        history.add(1'000, sample);
        auto snapshot = history.snapshot();
        EXPECT_EQ(snapshot.voice_server_region, "ru");
        EXPECT_EQ(snapshot.connection_server_name, "Frankfurt");
        EXPECT_EQ(snapshot.connection_region, "de");
        EXPECT_EQ(snapshot.connection_server_index, 2);

        sample.voice_server_region = "cz";
        history.add(2'000, sample);
        snapshot = history.snapshot();
        EXPECT_EQ(snapshot.voice_server_region, "cz");
        EXPECT_EQ(snapshot.connection_server_name, "Frankfurt");
        EXPECT_EQ(snapshot.connection_region, "de");
        EXPECT_EQ(snapshot.connection_server_index, 2);

        sample.connection_server_name = "Amsterdam";
        sample.connection_region = "nl";
        sample.connection_server_index = 0;
        history.add(3'000, sample);
        snapshot = history.snapshot();
        EXPECT_EQ(snapshot.voice_server_region, "cz");
        EXPECT_EQ(snapshot.connection_server_name, "Amsterdam");
        EXPECT_EQ(snapshot.connection_region, "nl");
        EXPECT_EQ(snapshot.connection_server_index, 0);

        history.add(4'000, stats(std::nullopt));
        snapshot = history.snapshot();
        EXPECT_TRUE(snapshot.voice_server_region.empty());
        EXPECT_TRUE(snapshot.connection_server_name.empty());
        EXPECT_TRUE(snapshot.connection_region.empty());
        EXPECT_EQ(snapshot.connection_server_index, 0);

        sample.connection_server_index = 2;
        history.add(5'000, sample);
        history.reset();
        snapshot = history.snapshot();
        EXPECT_TRUE(snapshot.voice_server_region.empty());
        EXPECT_TRUE(snapshot.connection_server_name.empty());
        EXPECT_TRUE(snapshot.connection_region.empty());
        EXPECT_EQ(snapshot.connection_server_index, 0);
    }

    TEST(RttHistory, NoMeasuredSampleNoAverage) {
        RttHistory history;
        history.add(0, stats(std::nullopt));
        history.add(2'000, stats(-1));
        const auto snapshot = history.snapshot();
        EXPECT_EQ(snapshot.avg_rtt_ms, std::nullopt);
        EXPECT_EQ(snapshot.last_rtt_ms, std::nullopt);
        EXPECT_EQ(snapshot.history.size(), 2U);
    }

    TEST(RttHistory, TheHistoryKeepsTheLastSixtySamples) {
        RttHistory history;
        for (int i = 0; i < 70; ++i) {
            history.add(i * 2'000, stats(i < 10 ? 1'000 : 5));
        }
        const auto snapshot = history.snapshot();
        ASSERT_EQ(snapshot.history.size(), RttHistory::kSamples);
        EXPECT_EQ(snapshot.history.front().at_ms, 20'000);
        EXPECT_EQ(snapshot.history.back().at_ms, 138'000);
        EXPECT_EQ(snapshot.avg_rtt_ms, 5);
    }

    TEST(RttHistory, ResetForgetsEverything) {
        RttHistory history;
        history.add(0, stats(5, 7, 1));
        history.reset();
        EXPECT_EQ(history.snapshot(), CallStatsSnapshot{});
    }

} // namespace

TEST(CallPulse, StatsHistoryStopsAndRejectsOldTimers) {
    using driscord::call::CallPulse;
    std::vector<CallStatsSnapshot> values;
    CallPulse pulse({.on_stats_changed = [&](auto value) { values.push_back(value); }});
    const auto serial = pulse.start();
    ASSERT_TRUE(serial);
    EXPECT_FALSE(pulse.start());
    pulse.tick(2000, stats(20, 3, 2));
    ASSERT_EQ(values.size(), 1u);
    EXPECT_EQ(values.back().last_rtt_ms, 20);
    pulse.stop();
    EXPECT_EQ(values.back(), CallStatsSnapshot{});
    EXPECT_FALSE(pulse.current(*serial));
    const auto count = values.size();
    pulse.tick(4000, stats(30));
    EXPECT_EQ(values.size(), count);
    EXPECT_GT(*pulse.start(), *serial);
}
