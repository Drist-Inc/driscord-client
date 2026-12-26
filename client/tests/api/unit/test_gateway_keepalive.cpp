#include "api/gateway/keepalive.hpp"

#include <gtest/gtest.h>

#include <chrono>

namespace {

    using namespace std::chrono_literals;
    using driscord::gateway::Keepalive;
    using Tick = Keepalive::Tick;

    TEST(Keepalive, PingsTwiceWithinTheServersSilenceTimeout) {
        const Keepalive::Timing timing;
        EXPECT_EQ(timing.connect_timeout, std::chrono::seconds{30});
        EXPECT_EQ(timing.silence_timeout, std::chrono::seconds{30});
        EXPECT_EQ(timing.ping_interval(), 15s);
    }

    TEST(Keepalive, FailsOnceTooManyPingsGoUnanswered) {
        Keepalive keepalive;
        keepalive.opened();
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
        EXPECT_EQ(keepalive.tick(), Tick::Fail);
        EXPECT_EQ(keepalive.tick(), Tick::Fail);
    }

    TEST(Keepalive, APongAnswersEveryPingOutstanding) {
        Keepalive keepalive;
        keepalive.opened();
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
        keepalive.pong();
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
        EXPECT_EQ(keepalive.tick(), Tick::Fail);
    }

    TEST(Keepalive, AnOpenStartsAfresh) {
        Keepalive keepalive;
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
        keepalive.opened();
        EXPECT_EQ(keepalive.tick(), Tick::Ping);
    }

} // namespace
