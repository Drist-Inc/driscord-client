#include "utils/timestamp.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>

using namespace std::chrono_literals;

TEST(Rfc3339Timestamp, ParsesUtcFractionsAndOffsets) {
    using Clock = std::chrono::system_clock;
    EXPECT_EQ(utils::parse_rfc3339("1970-01-01T00:00:00Z"), Clock::time_point{});
    EXPECT_EQ(utils::parse_rfc3339("1970-01-01T01:00:00+01:00"), Clock::time_point{});
    EXPECT_EQ(utils::parse_rfc3339("1970-01-01T00:00:00.1Z"), Clock::time_point{} + 100ms);
    EXPECT_EQ(utils::parse_rfc3339("1970-01-01T01:00:00.000001+01:00"), Clock::time_point{} + 1us);
    EXPECT_EQ(utils::parse_rfc3339("1970-01-01T00:00:00.123456789Z"),
              Clock::time_point{} + std::chrono::duration_cast<Clock::duration>(123456789ns));
}

TEST(Rfc3339Timestamp, RejectsMalformedUnicodeAndOutOfRangeValues) {
    const auto unicode = std::string("1970-01-01T00:00:00Z") + "\xE2\x98\x83";
    for (const std::string text : {"",
                                   "bad",
                                   "1970-01-01T00:00:00",
                                   "1970-01-01T00:00:00Zx",
                                   "0000-01-01T00:00:00Z",
                                   "1970-00-01T00:00:00Z",
                                   "1970-02-30T00:00:00Z",
                                   "1970-01-01T-0:00:00Z",
                                   "1970-01-01T00:-0:00Z",
                                   "1970-01-01T00:00:-0Z",
                                   "1970-01-01T24:00:00Z",
                                   "1970-01-01T00:60:00Z",
                                   "1970-01-01T00:00:60Z",
                                   "1970-01-01T00:00:00.Z",
                                   "1970-01-01T00:00:00.1234567890Z",
                                   "1970-01-01T00:00:00+25:00",
                                   "1970-01-01T00:00:00+01:-0"}) {
        EXPECT_FALSE(utils::parse_rfc3339(text)) << text;
    }
    EXPECT_FALSE(utils::parse_rfc3339(unicode));
}

TEST(Rfc3339Timestamp, ExtremeYearsFollowClockRange) {
    using namespace std::chrono;
    using Clock = system_clock;
    const auto check = [](std::string_view text, sys_seconds instant) {
        const auto parsed = utils::parse_rfc3339(text);
        const bool representable =
            instant > floor<seconds>(Clock::time_point::min()) && instant < floor<seconds>(Clock::time_point::max());
        EXPECT_EQ(parsed.has_value(), representable) << text;
        if (representable) {
            EXPECT_EQ(*parsed, time_point_cast<Clock::duration>(instant)) << text;
        }
    };
    check("0001-01-01T00:00:00Z", sys_days{year{1} / January / 1});
    check("9999-12-31T23:59:59Z", sys_days{year{9999} / December / 31} + 23h + 59min + 59s);
}
