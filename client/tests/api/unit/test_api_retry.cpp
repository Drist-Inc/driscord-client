#include "api/retry.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace {

    using namespace driscord::api;

    Failure failure(Fault fault, std::optional<int> status = std::nullopt, std::string detail = {}) {
        return {.fault = fault, .status = status, .detail = detail, .message = detail};
    }

    TEST(ApiRetry, StatusesAreErrorsByKind) {
        EXPECT_EQ(status_fault(200), std::nullopt);
        EXPECT_EQ(status_fault(201), std::nullopt);
        EXPECT_EQ(status_fault(204), std::nullopt);
        EXPECT_EQ(status_fault(401), Fault::Unauthorized);
        EXPECT_EQ(status_fault(403), Fault::Forbidden);
        EXPECT_EQ(status_fault(404), Fault::NotFound);
        EXPECT_EQ(status_fault(409), Fault::Conflict);
        EXPECT_EQ(status_fault(400), Fault::Refused);
        EXPECT_EQ(status_fault(413), Fault::Refused);
        EXPECT_EQ(status_fault(415), Fault::Refused);
        EXPECT_EQ(status_fault(422), Fault::Refused);
        EXPECT_EQ(status_fault(500), Fault::ServerFailed);
        EXPECT_EQ(status_fault(503), Fault::ServerFailed);
        EXPECT_EQ(status_fault(302), Fault::Malformed);
        EXPECT_EQ(status_fault(101), Fault::Malformed);
        EXPECT_EQ(status_fault(0), Fault::Malformed);
    }

    TEST(ApiRetry, NoAnswerIsOffline) {
        EXPECT_EQ(failure_of({.status = std::nullopt, .body = ""}), failure(Fault::Offline));
    }

    TEST(ApiRetry, ALocalTransportFailureKeepsItsReason) {
        const Failure original{.fault = Fault::Refused, .code = "file_unreadable"};
        EXPECT_EQ(failure_of({.failure = original}), original);
    }

    TEST(ApiRetry, AProxyTimeoutHasTheSameReasonAsATransportTimeout) {
        const auto timeout = failure_of({.status = 408, .body = "<html>Request Timeout</html>"});
        ASSERT_TRUE(timeout);
        EXPECT_EQ(timeout->status, 408);
        EXPECT_EQ(timeout->code, "request_timeout");
        const auto named = failure_of({.status = 408, .body = R"({"code":"upstream_timeout"})"});
        ASSERT_TRUE(named);
        EXPECT_EQ(named->code, "upstream_timeout");
    }

    TEST(ApiRetry, ASuccessIsNoFailureWhateverItsBody) {
        EXPECT_EQ(failure_of({.status = 200, .body = "<html>portal</html>"}), std::nullopt);
    }

    TEST(ApiRetry, AFailureCarriesTheApisSentence) {
        EXPECT_EQ(failure_of({.status = 401, .body = R"({"detail":"Invalid credentials"})"}),
                  failure(Fault::Unauthorized, 401, "Invalid credentials"));
        EXPECT_EQ(failure_of({.status = 422, .body = R"({"detail":[{"loc":["body","name"],"msg":"too long"}]})"}),
                  failure(Fault::Refused, 422));
        EXPECT_EQ(failure_of({.status = 500, .body = "boom"}), failure(Fault::ServerFailed, 500));
        EXPECT_EQ(failure_of({.status = 409, .body = ""}), failure(Fault::Conflict, 409));
    }

    TEST(ApiRetry, AnOlderServersDetailNamesTheCodeAndIsTheMessage) {
        const auto taken = failure_of({.status = 409, .body = R"({"detail":"Server username already taken"})"});
        ASSERT_TRUE(taken);
        EXPECT_EQ(taken->code, "server_username_taken");
        EXPECT_EQ(taken->message, "Server username already taken");

        const auto quota = failure_of({.status = 413, .body = R"({"detail":"Upload quota exceeded for today"})"});
        ASSERT_TRUE(quota);
        EXPECT_EQ(quota->code, "upload_quota_exceeded");

        const auto unnamed = failure_of({.status = 404, .body = R"({"detail":"Server not found"})"});
        ASSERT_TRUE(unnamed);
        EXPECT_TRUE(unnamed->code.empty());
        EXPECT_EQ(unnamed->message, "Server not found");
    }

    TEST(ApiRetry, AFailureCarriesTheCodeAndLocalizedMessageBesideTheDetail) {
        const auto taken = failure_of(
            {.status = 409,
             .body =
                 R"({"detail":"Username already taken","code":"username_taken","message":"Это имя пользователя уже занято."})"});
        ASSERT_TRUE(taken);
        EXPECT_EQ(taken->detail, "Username already taken");
        EXPECT_EQ(taken->code, "username_taken");
        EXPECT_EQ(taken->message, "Это имя пользователя уже занято.");

        const auto validation = failure_of(
            {.status = 422,
             .body =
                 R"({"detail":[{"type":"missing","loc":["body","file"],"msg":"Field required"}],"code":"invalid_input","message":"Some of the entered values are invalid."})"});
        ASSERT_TRUE(validation);
        EXPECT_TRUE(validation->detail.empty());
        EXPECT_EQ(validation->code, "invalid_input");
        EXPECT_EQ(validation->message, "Some of the entered values are invalid.");
    }

    TEST(ApiRetry, OnlyARefusalOfCredentialsEndsASession) {
        EXPECT_TRUE(refused_credentials(Fault::Unauthorized));
        EXPECT_TRUE(refused_credentials(Fault::Forbidden));
        EXPECT_FALSE(refused_credentials(Fault::Offline));
        EXPECT_FALSE(refused_credentials(Fault::ServerFailed));
        EXPECT_FALSE(refused_credentials(Fault::NotJson));
        EXPECT_FALSE(refused_credentials(Fault::Malformed));
    }

    TEST(ApiRetry, OnlyAnAnswerOfTheWrongShapeIsUnreadable) {
        EXPECT_TRUE(unreadable(Fault::NotJson));
        EXPECT_TRUE(unreadable(Fault::Malformed));
        EXPECT_FALSE(unreadable(Fault::Offline));
        EXPECT_FALSE(unreadable(Fault::Unauthorized));
        EXPECT_FALSE(unreadable(Fault::Refused));
        EXPECT_FALSE(unreadable(Fault::ServerFailed));
    }

    TEST(ApiRetry, ARefusedTokenIsRenewedOnceAndSentAgain) {
        EXPECT_EQ(after_reply(401, Sent::Token, Attempt::First, TokenNow::Same), Next::RefreshThenSendAgain);
    }

    TEST(ApiRetry, AnythingButA401IsDelivered) {
        for (const auto status :
             {std::optional<int>(200), std::optional<int>(403), std::optional<int>(500), std::optional<int>()}) {
            EXPECT_EQ(after_reply(status, Sent::Token, Attempt::First, TokenNow::Same), Next::Deliver);
        }
    }

    TEST(ApiRetry, AnAnonymousRequestIsNeverRetried) {
        EXPECT_EQ(after_reply(401, Sent::Anonymous, Attempt::First, TokenNow::Same), Next::Deliver);
        EXPECT_EQ(after_reply(401, Sent::Anonymous, Attempt::First, TokenNow::Replaced), Next::Deliver);
    }

    TEST(ApiRetry, ARetriedRequestIsNotRetriedTwice) {
        EXPECT_EQ(after_reply(401, Sent::Token, Attempt::Again, TokenNow::Same), Next::Deliver);
        EXPECT_EQ(after_reply(401, Sent::Token, Attempt::Again, TokenNow::Replaced), Next::Deliver);
    }

    TEST(ApiRetry, NothingIsRetriedOnceSignedOut) {
        EXPECT_EQ(after_reply(401, Sent::Token, Attempt::First, TokenNow::None), Next::Deliver);
    }

    TEST(ApiRetry, ATokenRenewedMeanwhileIsUsedWithoutAnotherRefresh) {
        EXPECT_EQ(after_reply(401, Sent::Token, Attempt::First, TokenNow::Replaced), Next::SendAgain);
    }

} // namespace
