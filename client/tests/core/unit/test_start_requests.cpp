#include "media/video/start_requests.hpp"

#include <gtest/gtest.h>

namespace {

    using driscord::media::StartRequests;

    TEST(StartRequests, OnlyTheLatestRequestIsNotOvertaken) {
        StartRequests requests;
        EXPECT_EQ(requests.latest(), 0u);
        const auto first = requests.request();
        EXPECT_FALSE(requests.overtaken(first));
        const auto stop = requests.request();
        EXPECT_TRUE(requests.overtaken(first));
        EXPECT_FALSE(requests.overtaken(stop));
        const auto second = requests.request();
        EXPECT_LT(first, stop);
        EXPECT_LT(stop, second);
        EXPECT_EQ(requests.latest(), second);
        EXPECT_FALSE(requests.overtaken(second));
    }

} // namespace
