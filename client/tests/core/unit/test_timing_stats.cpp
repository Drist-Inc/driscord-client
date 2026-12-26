#include "media/timing_stats.hpp"
#include "utils/metrics.hpp"
#include <chrono>
#include <gtest/gtest.h>

using driscord::media::TimingStats;
using namespace std::chrono_literals;

TEST(TimingStats, BoundedPercentilesAndOverflow) {
    TimingStats stats;
    EXPECT_EQ(stats.average(), 0);
    EXPECT_EQ(stats.percentile(95), 0);
    for (int i = 0; i < 99; ++i) stats.add(1100us);
    stats.add(200ms);
    EXPECT_EQ(stats.count, 100U);
    EXPECT_NEAR(stats.average(), 3.089, 0.0001);
    EXPECT_EQ(stats.percentile(50), 1.25);
    EXPECT_EQ(stats.percentile(99), 1.25);
    EXPECT_EQ(stats.percentile(100), 200);
    EXPECT_EQ(stats.max, 200);
}

TEST(TimingStats, MaximumBoundsTheLastBucketAndResetClearsSamples) {
    TimingStats stats;
    stats.add(10us);
    EXPECT_EQ(stats.percentile(99), 0.01);
    stats = {};
    EXPECT_EQ(stats.count, 0U);
    EXPECT_EQ(stats.percentile(99), 0);
}

TEST(Metrics, SharedSamplesAndScopedTimerRecordOnce) {
    utils::MillisecondSamples milliseconds;
    milliseconds.record(1500us);
    milliseconds.record(2500us);
    EXPECT_EQ(milliseconds.count, 2U);
    EXPECT_DOUBLE_EQ(milliseconds.average(), 2.0);
    EXPECT_DOUBLE_EQ(milliseconds.max, 2.5);

    {
        utils::ScopedDuration duration(&milliseconds);
        duration.finish();
        duration.finish();
    }
    EXPECT_EQ(milliseconds.count, 3U);

    utils::Samples<int64_t> gaps;
    gaps.add(1);
    gaps.add(2);
    EXPECT_DOUBLE_EQ(gaps.average_over(gaps.count), 1.5);
}
