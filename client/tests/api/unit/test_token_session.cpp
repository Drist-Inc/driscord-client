#include "api/account/session.hpp"
#include "api/gen/operations.hpp"
#include "api_fixtures.hpp"
#include "fake_api.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

    using namespace driscord::api;
    using namespace driscord::account;
    using namespace std::chrono_literals;
    using test_support::jwt_expiring_at;

    handlers::TokenPair pair(std::string access = "acc-1", std::string refresh = "ref-1", std::int64_t user_id = 42) {
        return {.user_id = handlers::UserId{user_id},
                .access_token = std::move(access),
                .refresh_token = std::move(refresh)};
    }

    handlers::User alice() {
        auto user = test_support::user(42, "alice", 3, "Alice");
        user.email = "alice@example.test";
        return user;
    }

    StoredSession stored(std::string refresh_token) {
        return {.refresh_token = std::move(refresh_token),
                .username = handlers::Username{"alice"},
                .user_id = handlers::UserId{42}};
    }

    WallClock::time_point at(std::int64_t seconds) { return WallClock::time_point(std::chrono::seconds(seconds)); }

    class TokenSessionTest : public testing::Test {
    protected:
        test_support::FakeApi wire;
        handlers::RestApi api{wire};
        std::optional<StoredSession> saved;
        std::vector<std::string> calls;
        std::vector<std::pair<int, bool>> waiters;
        SignInKind failed_kind = SignInKind::LogIn;
        Failure failure{.fault = Fault::Malformed, .status = {}, .detail = {}};
        SignOutReason out = SignOutReason::LoggedOut;
        TokenSession session{api,
                             {
                                 .save =
                                     [this](const StoredSession& value, TokenSession::Waiter done) {
                                         saved = value;
                                         calls.push_back("save");
                                         done(true);
                                     },
                                 .clear =
                                     [this](TokenSession::Waiter done) {
                                         saved.reset();
                                         calls.push_back("clear");
                                         done(true);
                                     },
                                 .load = [this](auto done) { done(saved); },
                             },
                             {.pending = [this] { calls.push_back("pending"); },
                              .signed_in = [this] { calls.push_back("signed in"); },
                              .renewed = [this] { calls.push_back("renewed"); },
                              .signed_out =
                                  [this](SignOutReason why) {
                                      out = why;
                                      calls.push_back("signed out");
                                  },
                              .sign_in_failed =
                                  [this](SignInKind kind, const Failure& why) {
                                      failed_kind = kind;
                                      failure = why;
                                      calls.push_back("failed");
                                  },
                              .restore_failed = [this] { calls.push_back("restore failed"); }}};

        handlers::AuthLogin login(std::string password = "pw") {
            return {.body = {.username = handlers::Username{"alice"}, .password = std::move(password)}};
        }
        handlers::AuthRefresh refresh(std::string token = "ref-1") {
            return {.body = {.refresh_token = std::move(token)}};
        }
        handlers::UsersGet user() { return {.user_id = handlers::UserId{42}}; }
        auto waiter(int id) {
            return [this, id](bool ok) {
                calls.push_back("waiter " + std::to_string(id));
                waiters.emplace_back(id, ok);
            };
        }
        void loading(handlers::TokenPair tokens = pair()) {
            session.log_in(login().body);
            wire.answer(login(), tokens);
            calls.clear();
        }
        void up(handlers::TokenPair tokens = pair()) {
            loading(std::move(tokens));
            wire.answer(user(), alice());
            calls.clear();
        }
    };

    TEST_F(TokenSessionTest, ALogInSendsTheCredentialsAndWaits) {
        session.log_in(login().body);
        EXPECT_EQ(calls, std::vector<std::string>{"pending"});
        EXPECT_EQ(wire.asked<handlers::AuthLogin>(), std::vector{login()});
        EXPECT_TRUE(session.pending());
        EXPECT_FALSE(session.signed_in());
        session.log_in(login().body);
        EXPECT_EQ(wire.count(login()), 1u);
    }

    TEST_F(TokenSessionTest, TheTokensAreKeptAtOnceThenTheAccountIsRead) {
        loading();
        EXPECT_FALSE(saved);
        EXPECT_EQ(wire.asked<handlers::UsersGet>(), std::vector{user()});
        EXPECT_TRUE(session.pending());
        EXPECT_EQ(session.access_token(), "acc-1");
        EXPECT_EQ(session.identity(), nullptr);
        wire.answer(user(), alice());
        EXPECT_EQ(calls, (std::vector<std::string>{"save", "pending", "signed in"}));
        EXPECT_TRUE(session.signed_in());
        ASSERT_NE(session.identity(), nullptr);
        EXPECT_EQ(*session.identity(), alice());
    }

    TEST_F(TokenSessionTest, AnAccountThatCannotBeReadFailsTheLogInAndRevokesIt) {
        loading();
        wire.fail(user());
        EXPECT_EQ(calls, (std::vector<std::string>{"pending", "failed"}));
        EXPECT_EQ(wire.asked<handlers::AuthLogout>(),
                  (std::vector{handlers::AuthLogout{.body = {.refresh_token = "ref-1"}}}));
        EXPECT_FALSE(session.signed_in());
        EXPECT_FALSE(session.pending());
    }

    TEST_F(TokenSessionTest, AnAccountOfSomeoneElseIsMalformed) {
        loading();
        wire.answer(user(), test_support::user(7, "mallory"));
        EXPECT_EQ(failure.fault, Fault::Malformed);
        EXPECT_EQ(calls.back(), "failed");
    }

    TEST_F(TokenSessionTest, ARefusedLogInSaysWhyAndStaysOut) {
        session.log_in(login("bad").body);
        wire.reply(encode(login("bad")), {.status = 401, .body = R"({"detail":"Invalid credentials"})"});
        EXPECT_EQ(failed_kind, SignInKind::LogIn);
        EXPECT_EQ(failure.detail, "Invalid credentials");
        EXPECT_EQ(calls, (std::vector<std::string>{"pending", "pending", "failed"}));
        EXPECT_FALSE(session.pending());
    }

    TEST_F(TokenSessionTest, ATokenPairWithoutTokensIsMalformed) {
        handlers::AuthRegister request{
            .body = {.username = handlers::Username{"alice"}, .email = "a@b.c", .password = "secret"}};
        session.register_account(request.body);
        EXPECT_EQ(wire.asked<handlers::AuthRegister>(), std::vector{request});
        wire.answer(request, pair("", "ref-1"));
        EXPECT_EQ(failure.fault, Fault::Malformed);
        EXPECT_EQ(failed_kind, SignInKind::Register);
    }

    TEST_F(TokenSessionTest, NothingStoredIsNothingToRestore) {
        session.restore(std::nullopt);
        session.restore(stored(""));
        EXPECT_EQ(calls, (std::vector<std::string>{"restore failed", "restore failed"}));
        EXPECT_TRUE(wire.asked().empty());
    }

    TEST_F(TokenSessionTest, RestoreSavesTheRenewedDeadlineBeforeProfile) {
        session.restore(stored("ref-0"));
        EXPECT_EQ(wire.asked<handlers::AuthRefresh>(), std::vector{refresh("ref-0")});
        wire.answer(refresh("ref-0"), pair());
        EXPECT_EQ(saved, stored("ref-1"));
        wire.answer(user(), alice());
        EXPECT_EQ(saved, stored("ref-1"));
        EXPECT_TRUE(session.signed_in());
    }

    TEST_F(TokenSessionTest, AFailedRestoreForgetsOnlyARefusedToken) {
        saved = stored("ref-0");
        session.restore(saved);
        wire.fail(refresh("ref-0"), 401);
        EXPECT_FALSE(saved);
        EXPECT_EQ(calls, (std::vector<std::string>{"pending", "pending", "clear", "restore failed"}));
        calls.clear();
        saved = stored("ref-0");
        session.restore(saved);
        wire.fail(refresh("ref-0"));
        EXPECT_EQ(saved, stored("ref-0"));
        EXPECT_EQ(calls, (std::vector<std::string>{"pending", "pending", "restore failed"}));
        calls.clear();
        session.restore(saved);
        wire.answer(refresh("ref-0"), pair());
        wire.fail(user(), 503);
        EXPECT_EQ(saved, stored("ref-1"));
        EXPECT_TRUE(wire.asked<handlers::AuthLogout>().empty());
        EXPECT_EQ(calls.back(), "restore failed");
    }

    TEST_F(TokenSessionTest, AnUpdateRequiredRestoreKeepsTheSameStoredSessionForTheNextLaunch) {
        saved = stored("ref-0");
        session.restore();
        wire.reply(encode(refresh("ref-0")),
                   {.status = 426, .body = R"({"code":"client_update_required","minimum_version":"2.0.0"})"});

        EXPECT_FALSE(session.pending());
        EXPECT_FALSE(session.signed_in());
        EXPECT_EQ(saved, stored("ref-0"));
        EXPECT_EQ(calls.back(), "restore failed");
        EXPECT_TRUE(wire.asked<handlers::AuthLogout>().empty());
        EXPECT_EQ(wire.count(refresh("ref-0")), 0u);

        session.restore();
        wire.answer(refresh("ref-0"), pair());
        wire.answer(user(), alice());
        EXPECT_TRUE(session.signed_in());
        EXPECT_EQ(saved, stored("ref-1"));
    }

    TEST_F(TokenSessionTest, LoggingOutRevokesTheSessionAndForgetsEverything) {
        up();
        session.log_out();
        EXPECT_EQ(calls, (std::vector<std::string>{"clear", "signed out"}));
        handlers::AuthLogout revoke{.body = {.refresh_token = "ref-1"}};
        EXPECT_EQ(wire.asked<handlers::AuthLogout>(), std::vector{revoke});
        ASSERT_TRUE(wire.options(revoke));
        EXPECT_EQ(wire.options(revoke)->bearer_token, "acc-1");
        EXPECT_EQ(out, SignOutReason::LoggedOut);
        EXPECT_FALSE(session.signed_in());
        EXPECT_EQ(session.access_token(), "");
    }

    TEST_F(TokenSessionTest, CanSuspendAfterRefreshAndKeepTheSavedSession) {
        up();
        session.refresh(waiter(1));
        EXPECT_FALSE(session.suspend());
        EXPECT_TRUE(session.signed_in());

        wire.answer(refresh(), pair("acc-2", "ref-2"));
        ASSERT_TRUE(session.suspend());
        EXPECT_FALSE(session.signed_in());
        EXPECT_TRUE(session.access_token().empty());
        EXPECT_EQ(saved, std::optional(stored("ref-2")));
        EXPECT_TRUE(wire.asked<handlers::AuthLogout>().empty());
    }

    TEST_F(TokenSessionTest, ARevokedSessionEndsWithoutAskingTheApi) {
        up();
        session.revoked();
        EXPECT_TRUE(wire.asked().empty());
        EXPECT_EQ(calls, (std::vector<std::string>{"clear", "signed out"}));
        EXPECT_EQ(out, SignOutReason::Revoked);
        session.revoked();
        EXPECT_EQ(calls.size(), 2u);
    }

    TEST_F(TokenSessionTest, ALateReplyAfterLogOutCannotSignIn) {
        session.log_in(login().body);
        session.log_out();
        calls.clear();
        wire.answer(login(), pair());
        EXPECT_TRUE(calls.empty());
        EXPECT_FALSE(session.signed_in());
        EXPECT_TRUE(wire.asked<handlers::UsersGet>().empty());
    }

    TEST_F(TokenSessionTest, ARefreshIsSentOnceForEveryoneWaiting) {
        up();
        session.refresh(waiter(1));
        session.refresh(waiter(2));
        EXPECT_EQ(wire.asked<handlers::AuthRefresh>(), std::vector{refresh()});
        wire.answer(refresh(), pair("acc-2", "ref-2"));
        EXPECT_EQ(saved, stored("ref-2"));
        EXPECT_EQ(calls, (std::vector<std::string>{"save", "renewed", "waiter 1", "waiter 2"}));
        EXPECT_EQ(waiters, (std::vector<std::pair<int, bool>>{{1, true}, {2, true}}));
        EXPECT_EQ(session.access_token(), "acc-2");
    }

    TEST_F(TokenSessionTest, ARefusedRefreshEndsTheSession) {
        up();
        session.refresh(waiter(1));
        wire.fail(refresh(), 401);
        EXPECT_EQ(calls, (std::vector<std::string>{"clear", "signed out", "waiter 1"}));
        EXPECT_EQ(waiters, (std::vector<std::pair<int, bool>>{{1, false}}));
        EXPECT_EQ(out, SignOutReason::Expired);
        EXPECT_FALSE(session.signed_in());
    }

    TEST_F(TokenSessionTest, FailedRefreshWithoutSchedulerRetainsTheSession) {
        up();
        session.refresh(waiter(1));
        wire.fail(refresh(), 502);
        EXPECT_EQ(calls, (std::vector<std::string>{"waiter 1"}));
        EXPECT_FALSE(waiters.front().second);
        EXPECT_TRUE(session.signed_in());
        EXPECT_EQ(saved, stored("ref-1"));
    }

    TEST_F(TokenSessionTest, AmbiguousFailuresKeepCredentials) {
        for (const auto& reply : {Reply{.status = 426, .body = R"({"code":"maintenance"})"},
                                  Reply{.status = 502, .body = R"({"code":"client_update_required"})"}}) {
            saved = stored("ref-1");
            session.restore(saved);
            wire.reply(encode(refresh()), reply);
            EXPECT_EQ(saved, stored("ref-1"));
            EXPECT_FALSE(session.signed_in());
        }
    }

    TEST_F(TokenSessionTest, AVersionRejectionDuringRefreshPreservesLoginAcrossTheUpdate) {
        up();
        session.refresh(waiter(1));
        wire.reply(encode(refresh()),
                   {.status = 426, .body = R"({"code":"client_update_required","minimum_version":"2.0.0"})"});

        EXPECT_EQ(waiters, (std::vector<std::pair<int, bool>>{{1, false}}));
        EXPECT_FALSE(session.signed_in());
        EXPECT_EQ(saved, stored("ref-1"));
        EXPECT_TRUE(wire.asked<handlers::AuthLogout>().empty());
        EXPECT_EQ(wire.count(refresh()), 0u);

        session.restore();
        wire.answer(refresh(), pair("acc-2", "ref-2"));
        wire.answer(user(), alice());
        EXPECT_TRUE(session.signed_in());
        EXPECT_EQ(saved, stored("ref-2"));
    }

    TEST_F(TokenSessionTest, ARefreshForAnotherAccountIsRefused) {
        up();
        session.refresh(waiter(1));
        wire.answer(refresh(), pair("acc-2", "ref-2", 7));
        EXPECT_EQ(calls, (std::vector<std::string>{"clear", "signed out", "waiter 1"}));
        EXPECT_FALSE(waiters.front().second);
        EXPECT_EQ(session.access_token(), "");
    }

    TEST_F(TokenSessionTest, NoRefreshWithoutASession) {
        session.refresh(waiter(3));
        EXPECT_EQ(waiters, (std::vector<std::pair<int, bool>>{{3, false}}));
        EXPECT_TRUE(wire.asked().empty());
    }

    TEST_F(TokenSessionTest, ATokenAboutToExpireIsRenewedBeforeUse) {
        up(pair(jwt_expiring_at(1000)));
        session.fresh(waiter(1), at(900));
        EXPECT_EQ(waiters, (std::vector<std::pair<int, bool>>{{1, true}}));
        session.fresh(waiter(2), at(950));
        EXPECT_EQ(wire.asked<handlers::AuthRefresh>(), std::vector{refresh()});
    }

    TEST_F(TokenSessionTest, LogoutAnswersWaitersAndDropsALateRefresh) {
        up();
        session.refresh(waiter(1));
        session.log_out();
        EXPECT_EQ(waiters, (std::vector<std::pair<int, bool>>{{1, false}}));
        calls.clear();
        wire.answer(refresh(), pair("acc-2", "ref-2"));
        EXPECT_TRUE(calls.empty());
        EXPECT_EQ(session.access_token(), "");
    }

    TEST_F(TokenSessionTest, AReplyAfterTheServiceIsGoneDoesNothing) {
        auto gone = std::make_unique<TokenSession>(api,
                                                   TokenSession::Storage{},
                                                   TokenSession::Listener{.pending = [] {},
                                                                          .signed_in = {},
                                                                          .renewed = {},
                                                                          .signed_out = {},
                                                                          .sign_in_failed = {},
                                                                          .restore_failed = {}});
        gone->log_in(login().body);
        gone.reset();
        wire.answer(login(), pair());
        EXPECT_TRUE(wire.asked().empty());
    }

    TEST_F(TokenSessionTest, SyntheticUnauthorizedDoesNotEraseCredentials) {
        up();
        session.refresh(waiter(1));
        wire.reply(encode(refresh()), {.failure = Failure{.fault = Fault::Unauthorized}});
        EXPECT_TRUE(session.signed_in());
        EXPECT_EQ(saved, stored("ref-1"));
        EXPECT_FALSE(waiters.front().second);
    }

    TEST_F(TokenSessionTest, UnchangedRefreshNeedsNoWrite) {
        up();
        session.refresh(waiter(1));
        wire.answer(refresh(), pair("acc-2"));
        EXPECT_EQ(calls, (std::vector<std::string>{"renewed", "waiter 1"}));
        EXPECT_EQ(session.access_token(), "acc-2");
    }

    class ResumableSessionTest : public TokenSessionTest {
    protected:
        std::function<void()> retry;
        std::chrono::milliseconds delay{};
        bool writable = true;
        TokenSession desktop{api,
                             {
                                 .save =
                                     [this](const auto& value, auto done) {
                                         if (writable)
                                             saved = value;
                                         done(writable);
                                     },
                                 .clear =
                                     [this](auto done) {
                                         saved.reset();
                                         done(true);
                                     },
                             },
                             {.pending = [] {},
                              .signed_in = [] {},
                              .renewed = [] {},
                              .signed_out = [this](auto) { calls.push_back("signed out"); },
                              .sign_in_failed = [](auto, const auto&) {},
                              .restore_failed = [this] { calls.push_back("restore failed"); },
                              .retry_after =
                                  [this](auto wait, auto task) {
                                      delay = wait;
                                      retry = std::move(task);
                                  }}};
    };

    TEST_F(ResumableSessionTest, LostResponseAndProfileOutageRetryOnlyTheFailedStep) {
        desktop.restore(stored("ref-old"));
        const auto request = refresh("ref-old");
        wire.fail(request);
        ASSERT_TRUE(retry);
        EXPECT_TRUE(desktop.restoring());
        EXPECT_FALSE(desktop.pending());
        EXPECT_TRUE(calls.empty());
        std::exchange(retry, {})();
        wire.fail(request, 429, 60);
        ASSERT_TRUE(retry);
        EXPECT_GE(delay, 60s);
        std::exchange(retry, {})();
        wire.answer(request, pair());
        EXPECT_EQ(saved, stored("ref-1"));
        wire.fail(user(), 503);
        ASSERT_TRUE(retry);
        std::exchange(retry, {})();
        wire.answer(user(), alice());
        EXPECT_TRUE(desktop.signed_in());
        EXPECT_TRUE(calls.empty());

        desktop.refresh(waiter(1));
        const auto next = refresh("ref-1");
        wire.fail(next, 502);
        ASSERT_TRUE(retry);
        EXPECT_TRUE(desktop.refresh_deferred());
        EXPECT_TRUE(desktop.signed_in());
        desktop.refresh(waiter(2));
        EXPECT_TRUE(wire.asked().empty());
        EXPECT_EQ(waiters, (std::vector<std::pair<int, bool>>{{1, false}, {2, false}}));
        std::exchange(retry, {})();
        wire.reply(encode(next), {.status = 200, .body = "{"});
        ASSERT_TRUE(retry);
        EXPECT_TRUE(desktop.signed_in());
        std::exchange(retry, {})();
        wire.answer(next, pair("acc-2", "ref-2"));
        EXPECT_FALSE(desktop.refresh_deferred());
        EXPECT_EQ(desktop.access_token(), "acc-2");
        EXPECT_EQ(saved, stored("ref-2"));
    }

    TEST_F(ResumableSessionTest, RestoreLogOmitsCredentialsAndUntrustedErrorFields) {
        const auto request = refresh("sensitive-credential");
        testing::internal::CaptureStdout();
        desktop.restore(stored("sensitive-credential"));
        wire.reply(encode(request),
                   {.status = 401,
                    .body = R"({"code":"private-code","detail":"private-detail","message":"private-message"})"});
        const auto log = testing::internal::GetCapturedStdout();
        EXPECT_NE(log.find("stage=refresh reason=unauthorized status=401"), std::string::npos);
        EXPECT_EQ(log.find("sensitive-credential"), std::string::npos);
        EXPECT_EQ(log.find("private-"), std::string::npos);
    }

    TEST_F(ResumableSessionTest, ExpiredAccessDuringProfileOutageUsesTheSavedSuccessor) {
        desktop.restore(stored("ref-old"));
        wire.answer(refresh("ref-old"), pair(jwt_expiring_at(1)));
        wire.fail(user(), 401);
        EXPECT_EQ(saved, stored("ref-1"));
        ASSERT_TRUE(retry);
        std::exchange(retry, {})();
        wire.answer(refresh("ref-1"), pair("acc-2", "ref-2"));
        wire.answer(user(), alice());
        EXPECT_EQ(saved, stored("ref-2"));
        EXPECT_TRUE(desktop.signed_in());
    }

    TEST_F(ResumableSessionTest, StorageFailureDoesNotBlockProfileOrActiveRenewal) {
        saved = stored("ref-old");
        desktop.restore(saved);
        writable = false;
        wire.answer(refresh("ref-old"), pair());
        wire.answer(user(), alice());
        ASSERT_TRUE(desktop.signed_in());
        desktop.refresh(waiter(1));
        wire.answer(refresh(), pair("acc-2", "ref-2"));
        EXPECT_TRUE(waiters.front().second);
        EXPECT_EQ(desktop.access_token(), "acc-2");
        EXPECT_EQ(saved, stored("ref-old"));
        EXPECT_FALSE(retry);
    }

    TEST_F(ResumableSessionTest, RevocationWhileWaitingForTheProfileCancelsRecovery) {
        desktop.restore(stored("ref-old"));
        wire.answer(refresh("ref-old"), pair());
        wire.fail(user(), 503);
        ASSERT_TRUE(retry);
        desktop.revoked();
        std::exchange(retry, {})();
        EXPECT_TRUE(wire.asked().empty());
        EXPECT_FALSE(saved);
        EXPECT_FALSE(desktop.restoring());
    }

    TEST_F(ResumableSessionTest, ManualLoginCancelsOfflineRestore) {
        desktop.restore(stored("ref-old"));
        wire.fail(refresh("ref-old"));
        ASSERT_TRUE(retry);
        desktop.log_in(login().body);
        std::exchange(retry, {})();
        EXPECT_TRUE(wire.asked<handlers::AuthRefresh>().empty());
        EXPECT_EQ(wire.count(login()), 1u);
    }

    TEST_F(ResumableSessionTest, LogoutCancelsScheduledRetryAndRefusalClearsSession) {
        desktop.restore(stored("ref-old"));
        wire.fail(refresh("ref-old"), 503);
        ASSERT_TRUE(retry);
        desktop.log_out();
        std::exchange(retry, {})();
        EXPECT_TRUE(wire.asked().empty());
        saved = stored("ref-other");
        desktop.restore(saved);
        wire.fail(refresh("ref-other"), 401);
        EXPECT_FALSE(retry);
        EXPECT_FALSE(saved);
        EXPECT_FALSE(desktop.pending());
        EXPECT_FALSE(desktop.signed_in());
    }

    TEST_F(TokenSessionTest, ALogoutRejectsALateCredentialLoad) {
        TokenSession::StoredDone loaded;
        TokenSession delayed(
            api,
            {.save = {}, .clear = [](auto done) { done(true); }, .load = [&](auto done) { loaded = std::move(done); }},
            {.pending = [] {},
             .signed_in = [] {},
             .renewed = [] {},
             .signed_out = [](auto) {},
             .sign_in_failed = [](auto, const auto&) {},
             .restore_failed = [] {}});
        delayed.restore();
        ASSERT_TRUE(loaded);
        delayed.log_out();
        loaded(stored("ref-old"));
        EXPECT_TRUE(wire.asked().empty());
        EXPECT_FALSE(delayed.pending());
    }

    TEST_F(TokenSessionTest, ALogoutRejectsLateTokenPersistence) {
        TokenSession::Waiter persisted;
        TokenSession delayed(api,
                             {.save = [&](const auto&, auto done) { persisted = std::move(done); },
                              .clear = [](auto done) { done(true); }},
                             {.pending = [] {},
                              .signed_in = [] {},
                              .renewed = [] {},
                              .signed_out = [](auto) {},
                              .sign_in_failed = [](auto, const auto&) {},
                              .restore_failed = [] {}});
        delayed.log_in(login().body);
        wire.answer(login(), pair());
        wire.answer(user(), alice());
        ASSERT_TRUE(persisted);
        EXPECT_TRUE(wire.asked<handlers::UsersGet>().empty());
        delayed.log_out();
        persisted(true);
        EXPECT_TRUE(wire.asked<handlers::UsersGet>().empty());
        EXPECT_FALSE(delayed.signed_in());
    }

    TEST_F(TokenSessionTest, CancelingRestoreAllowsManualSignInWithoutClearingSavedData) {
        saved = stored("ref-old");
        session.restore(saved);
        session.cancel_restore();
        EXPECT_FALSE(session.pending());
        EXPECT_EQ(saved, stored("ref-old"));
        wire.answer(refresh("ref-old"), pair());
        EXPECT_TRUE(wire.asked<handlers::UsersGet>().empty());
        session.log_in(login().body);
        EXPECT_EQ(wire.count(login()), 1u);
    }

    TEST_F(TokenSessionTest, UnavailableSecureStorageAllowsOnlyAnInMemoryManualSession) {
        int unavailable = 0;
        TokenSession local(
            api,
            {.save = [](const auto&, auto done) { done(false); }, .clear = [](auto done) { done(true); }},
            {.pending = [] {},
             .signed_in = [] {},
             .renewed = [] {},
             .signed_out = [](auto) {},
             .sign_in_failed = [](auto, const auto&) {},
             .restore_failed = [] {},
             .storage_failed = [&] { ++unavailable; }});
        local.log_in(login().body);
        wire.answer(login(), pair());
        wire.answer(user(), alice());
        EXPECT_TRUE(local.signed_in());
        EXPECT_EQ(local.access_token(), "acc-1");
        EXPECT_EQ(unavailable, 1);
        EXPECT_FALSE(saved);
    }

    TEST_F(TokenSessionTest, ACanceledLoadCannotAnnounceIdentityDuringANewerRestore) {
        std::vector<TokenSession::StoredDone> loads;
        std::vector<handlers::UserId> announced;
        TokenSession local(api,
                           {.save = [](const auto&, auto done) { done(true); },
                            .clear = [](auto done) { done(true); },
                            .load = [&](auto done) { loads.push_back(std::move(done)); }},
                           {.pending = [] {},
                            .signed_in = [] {},
                            .renewed = [] {},
                            .signed_out = [](auto) {},
                            .sign_in_failed = [](auto, const auto&) {},
                            .restore_failed = [] {},
                            .storage_failed = {},
                            .restoring = [&](const StoredSession& value) { announced.push_back(value.user_id); }});
        local.restore();
        local.cancel_restore();
        local.restore();
        ASSERT_EQ(loads.size(), 2u);
        loads[0](stored("ref-old"));
        EXPECT_TRUE(announced.empty());
        EXPECT_TRUE(wire.asked().empty());
        auto newer = stored("ref-new");
        newer.user_id = handlers::UserId{7};
        loads[1](newer);
        EXPECT_EQ(announced, std::vector{handlers::UserId{7}});
        handlers::AuthRefresh request{.body = {.refresh_token = "ref-new"}};
        EXPECT_EQ(wire.asked<handlers::AuthRefresh>(), std::vector{request});
    }

} // namespace
