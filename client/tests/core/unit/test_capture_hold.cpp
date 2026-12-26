#include "media/video/screen/capture_hold.hpp"

#include <gtest/gtest.h>

namespace {

    using driscord::media::CaptureHeartbeat;
    using driscord::media::CaptureHold;
    using namespace std::chrono_literals;

    const CaptureHold::Clock::time_point kStart = CaptureHold::Clock::now();

    TEST(CaptureHold, LiveCaptureAsksEveryTickAndRepeatsNothing) {
        CaptureHold hold(kStart);
        for (auto now = kStart; now < kStart + 2s; now += 16ms) {
            hold.on_live(now);
            EXPECT_FALSE(hold.paused());
            EXPECT_TRUE(hold.should_probe(now));
            EXPECT_FALSE(hold.should_repeat(now));
        }
    }

    TEST(CaptureHold, HiddenWindowPausesAtOnceAndRepeatsTheHeldFrame) {
        CaptureHold hold(kStart);
        hold.on_live(kStart);
        hold.on_hidden();
        EXPECT_TRUE(hold.paused());

        EXPECT_TRUE(hold.should_repeat(kStart + 10ms));
        EXPECT_FALSE(hold.should_repeat(kStart + 100ms));
        EXPECT_FALSE(hold.should_repeat(kStart + 509ms));
        EXPECT_TRUE(hold.should_repeat(kStart + 510ms));
        EXPECT_FALSE(hold.should_repeat(kStart + 600ms));
    }

    TEST(CaptureHold, TemporaryFailuresPauseOnlyAfterTheStall) {
        CaptureHold hold(kStart);
        hold.on_live(kStart);
        hold.on_unavailable(kStart + 500ms);
        EXPECT_FALSE(hold.paused());
        hold.on_unavailable(kStart + 999ms);
        EXPECT_FALSE(hold.paused());
        hold.on_unavailable(kStart + 1s);
        EXPECT_TRUE(hold.paused());
    }

    TEST(CaptureHold, FailuresFromTheStartCountAsAStall) {
        CaptureHold hold(kStart);
        hold.on_unavailable(kStart + 200ms);
        EXPECT_FALSE(hold.paused());
        hold.on_unavailable(kStart + 1200ms);
        EXPECT_TRUE(hold.paused());
    }

    TEST(CaptureHold, PausedCaptureAsksTheCapturerOnlyNowAndThen) {
        CaptureHold hold(kStart);
        hold.on_hidden();
        int probes = 0;
        for (auto now = kStart; now < kStart + 2s; now += 16ms) {
            probes += hold.should_probe(now) ? 1 : 0;
        }
        EXPECT_EQ(probes, 4);
    }

    TEST(CaptureHold, LiveFrameEndsThePause) {
        CaptureHold hold(kStart);
        hold.on_hidden();
        EXPECT_TRUE(hold.should_probe(kStart));
        EXPECT_FALSE(hold.should_probe(kStart + 16ms));

        hold.on_live(kStart + 20ms);
        EXPECT_FALSE(hold.paused());
        EXPECT_TRUE(hold.should_probe(kStart + 36ms));
        EXPECT_FALSE(hold.should_repeat(kStart + 36ms));
    }

    TEST(CaptureHold, NextDeadlineIsAbsentWhileLiveAndTracksRetryWhenPaused) {
        CaptureHold hold(kStart);
        EXPECT_FALSE(hold.next_deadline(kStart).has_value());

        hold.on_hidden();
        EXPECT_EQ(hold.next_deadline(kStart + 10ms, false), std::optional(kStart + 10ms));
        ASSERT_TRUE(hold.should_repeat(kStart + 10ms));
        EXPECT_EQ(hold.next_deadline(kStart + 20ms, false), std::optional(kStart + 510ms));
        EXPECT_EQ(hold.next_deadline(kStart + 600ms, false), std::optional(kStart + 600ms));

        CaptureHold stalled(kStart);
        stalled.on_unavailable(kStart + 1s);
        ASSERT_TRUE(stalled.paused());
        ASSERT_TRUE(stalled.should_probe(kStart + 1s));
        ASSERT_TRUE(stalled.should_repeat(kStart + 1100ms));
        EXPECT_EQ(stalled.next_deadline(kStart + 1150ms, true), std::optional(kStart + 1500ms));
        EXPECT_EQ(stalled.next_deadline(kStart + 1150ms, false), std::optional(kStart + 1600ms));
    }

    TEST(CaptureHeartbeat, IdleAt120CaptureTicksNeedsOnlyTenRepeatsPerSecond) {
        CaptureHeartbeat heartbeat;
        heartbeat.on_frame(kStart);
        constexpr auto tick = 8333us;
        auto last_frame = kStart;
        int repeated = 0;
        for (auto now = kStart + tick; now < kStart + 2s; now += tick) {
            if (heartbeat.should_repeat(now, tick)) {
                EXPECT_LE(now - last_frame, 100ms);
                heartbeat.on_frame(now);
                last_frame = now;
                ++repeated;
            }
        }
        EXPECT_GE(repeated, 19);
        EXPECT_LE(repeated, 21);
    }

    TEST(CaptureHeartbeat, FreshSixtyFpsFramesDoNotNeedRepeatsWhenPolledAt120Fps) {
        CaptureHeartbeat heartbeat;
        heartbeat.on_frame(kStart);
        constexpr auto tick = 8333us;
        int captured = 0;
        int repeated = 0;
        for (int i = 1; i <= 120; ++i) {
            const auto now = kStart + tick * i;
            if (i % 2 == 0) {
                heartbeat.on_frame(now);
                ++captured;
            } else if (heartbeat.should_repeat(now, tick)) {
                heartbeat.on_frame(now);
                ++repeated;
            }
        }
        EXPECT_EQ(captured, 60);
        EXPECT_EQ(repeated, 0);
    }

    TEST(CaptureHeartbeat, IdleHeartbeatStaysWithin100msAtSupportedCaptureRates) {
        for (const int fps : {10, 15, 30, 60, 120}) {
            SCOPED_TRACE(fps);
            CaptureHeartbeat heartbeat;
            heartbeat.on_frame(kStart);
            const auto tick = std::chrono::microseconds(1'000'000 / fps);
            auto last_frame = kStart;
            int repeated = 0;
            for (auto now = kStart + tick; now < kStart + 2s; now += tick) {
                if (!heartbeat.should_repeat(now, tick))
                    continue;
                EXPECT_LE(now - last_frame, 100ms);
                heartbeat.on_frame(now);
                last_frame = now;
                ++repeated;
            }
            EXPECT_GE(repeated, 19);
            EXPECT_LE(repeated, 30);
        }
    }

    TEST(CaptureHeartbeat, RefreshBypassesDeadlineAndNormalRepeatsRemainLimited) {
        CaptureHeartbeat heartbeat;
        heartbeat.on_frame(kStart);
        EXPECT_FALSE(heartbeat.should_repeat(kStart + 1ms));
        EXPECT_TRUE(heartbeat.should_repeat(kStart + 1ms, 0ms, true));
        heartbeat.on_frame(kStart + 1ms);
        EXPECT_FALSE(heartbeat.should_repeat(kStart + 99ms));
        EXPECT_TRUE(heartbeat.should_repeat(kStart + 101ms));
    }

    TEST(CaptureHeartbeat, AnUnsentRepeatDoesNotPostponeTheNextAttempt) {
        CaptureHeartbeat heartbeat;
        heartbeat.on_frame(kStart);
        EXPECT_TRUE(heartbeat.should_repeat(kStart + 100ms));
        EXPECT_TRUE(heartbeat.should_repeat(kStart + 101ms));
        heartbeat.on_frame(kStart + 102ms);
        EXPECT_FALSE(heartbeat.should_repeat(kStart + 201ms));
        EXPECT_TRUE(heartbeat.should_repeat(kStart + 202ms));
    }

} // namespace
