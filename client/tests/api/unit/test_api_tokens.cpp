#include "api/tokens.hpp"
#include "api_fixtures.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <string_view>

namespace {

    using namespace driscord::api;
    using namespace std::chrono_literals;

    using test_support::base64url;
    using test_support::jwt;

    WallClock::time_point at(std::int64_t seconds) { return WallClock::time_point(std::chrono::seconds(seconds)); }

    TEST(ApiTokens, TheExpiryIsTheExpClaim) {
        EXPECT_EQ(token_expiry(jwt(R"({"sub":"42","exp":1700000000,"type":"access"})")), at(1700000000));
    }

    TEST(ApiTokens, PaddingIsOptional) {
        for (const std::string_view claims : {
                 R"({"exp":1700000000})",
                 R"({"exp":1700000000,"a":1})",
                 R"({"exp":1700000000,"ab":1})",
                 R"({"exp":1700000000,"abc":1})",
             }) {
            EXPECT_EQ(token_expiry(jwt(claims)), at(1700000000)) << claims;
            EXPECT_EQ(token_expiry(jwt(claims, true)), at(1700000000)) << claims;
        }
    }

    TEST(ApiTokens, AFractionalExpiryIsTheSecondItFallsIn) {
        EXPECT_EQ(token_expiry(jwt(R"({"exp":1700000000.75})")), at(1700000000));
    }

    TEST(ApiTokens, GarbageHasNoExpiry) {
        EXPECT_FALSE(token_expiry(""));
        EXPECT_FALSE(token_expiry("acc-1"));
        EXPECT_FALSE(token_expiry("a.b.c"));
        EXPECT_FALSE(token_expiry("a.b"));
        EXPECT_FALSE(token_expiry(jwt(R"({"exp":1})") + ".extra"));
        EXPECT_FALSE(token_expiry("x." + base64url(R"({"exp":1})") + "*.y"));
        EXPECT_FALSE(token_expiry("x.A.y"));
        EXPECT_FALSE(token_expiry(jwt("not json")));
        EXPECT_FALSE(token_expiry(jwt("[1700000000]")));
        EXPECT_FALSE(token_expiry(jwt(R"({"sub":"42"})")));
        EXPECT_FALSE(token_expiry(jwt(R"({"exp":"1700000000"})")));
        EXPECT_FALSE(token_expiry(jwt(R"({"exp":null})")));
        EXPECT_FALSE(token_expiry(jwt(R"({"exp":1e300})")));
    }

    TEST(ApiTokens, ATokenIsRenewedWithinTheMarginOfItsExpiry) {
        const auto token = jwt(R"({"exp":1000})");
        EXPECT_FALSE(needs_refresh(token, at(1000) - kRenewAhead - 1s));
        EXPECT_TRUE(needs_refresh(token, at(1000) - kRenewAhead));
        EXPECT_TRUE(needs_refresh(token, at(990)));
        EXPECT_TRUE(needs_refresh(token, at(5000)));
        EXPECT_FALSE(needs_refresh(token, at(900), 10s));
    }

    TEST(ApiTokens, AnUnreadableTokenIsNotRenewedAhead) {
        EXPECT_FALSE(needs_refresh("", at(0)));
        EXPECT_FALSE(needs_refresh("acc-1", at(0)));
    }

} // namespace
