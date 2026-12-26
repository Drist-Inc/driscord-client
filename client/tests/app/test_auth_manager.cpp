#include "support/auth_harness.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

#include <algorithm>
#include <functional>
#include <optional>

using test_support::AuthHarness;
using test_support::fakeJwt;
using test_support::HttpRequest;
using test_support::HttpResponse;
using test_support::storedRefreshToken;
using test_support::storedSession;
using test_support::tokenResponse;
namespace api = driscord::api;

namespace {

    std::optional<int> sendAndWait(AuthHarness& h, const api::Request& request) {
        std::optional<std::optional<int>> status;
        h.api.send(request, [&](const ApiClient::Reply& reply) { status = reply.status; });
        if (!QTest::qWaitFor([&] { return status.has_value(); }))
            return -1;
        return *status;
    }

    api::Request get(const std::string& path) {
        return {.method = api::Method::Get, .path = path, .body = {}, .auth = api::Auth::Bearer};
    }

    bool logIn(AuthHarness& h, const HttpResponse& reply = tokenResponse()) {
        h.enqueue(reply);
        h.auth.login(QStringLiteral("alice"), QStringLiteral("pw"));
        return QTest::qWaitFor([&h] { return h.auth.loggedIn(); });
    }

} // namespace

class TestAuthManager : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("auth-manager-test");
    }

    void init() { session_storage::clear(); }

    void loginSuccessAppliesTokensAndPersistsSession() {
        AuthHarness h;
        h.enqueue(tokenResponse());

        QSignalSpy authChanged(&h.auth, &AuthManager::authChanged);
        QSignalSpy pendingChanged(&h.auth, &AuthManager::authPendingChanged);

        h.auth.login("alice", "hunter2");
        QVERIFY(h.auth.authPending());
        QTRY_VERIFY(h.auth.loggedIn());

        QCOMPARE(h.auth.username(), QStringLiteral("alice"));
        QCOMPARE(h.auth.userId(), 42);
        QVERIFY(h.auth.identity());
        QCOMPARE(h.auth.identity()->display_name.as_optional(), std::optional<std::string>("Neo"));
        QCOMPARE(h.auth.identity()->email, std::optional<std::string>("alice@example.test"));
        QCOMPARE(h.auth.accessToken(), QStringLiteral("acc-1"));
        QVERIFY(!h.auth.authPending());
        QCOMPARE(authChanged.count(), 1);
        QCOMPARE(pendingChanged.count(), 2);
        QCOMPARE(h.http.requests()[1].path, QByteArray("/users/42"));
        QCOMPARE(h.http.requests()[1].headers.value("authorization"), QByteArray("Bearer acc-1"));

        const auto persisted = session_storage::load();
        QVERIFY(persisted.has_value());
        QCOMPARE(*persisted, storedSession("ref-1", "alice", 42));

        const auto& request = h.http.requests().first();
        QCOMPARE(request.path, QByteArray("/auth/login"));
        const auto body = QJsonDocument::fromJson(request.body).object();
        QCOMPARE(body.value("username").toString(), QStringLiteral("alice"));
        QCOMPARE(body.value("password").toString(), QStringLiteral("hunter2"));
    }

    void loginFailureSurfacesServerDetail() {
        AuthHarness h;
        h.enqueue({.status = 401, .body = R"({"detail":"wrong password"})"});

        QSignalSpy loginError(&h.auth, &AuthManager::loginError);

        h.auth.login("alice", "nope");
        QTRY_COMPARE(loginError.count(), 1);
        QCOMPARE(loginError.first().first().toString(), QStringLiteral("wrong password"));
        QCOMPARE(h.auth.formError(), QStringLiteral("wrong password"));
        h.auth.clearFormError();
        QVERIFY(h.auth.formError().isEmpty());
        QVERIFY(!h.auth.loggedIn());
        QVERIFY(!h.auth.authPending());
        QVERIFY(!session_storage::load().has_value());
    }

    void loginFailurePrefersTheServersLocalizedMessage() {
        AuthHarness h;
        h.enqueue(
            {.status = 401,
             .body =
                 R"({"detail":"Invalid credentials","code":"invalid_credentials","message":"Неверное имя пользователя или пароль."})"});

        QSignalSpy loginError(&h.auth, &AuthManager::loginError);

        h.auth.login("alice", "nope");
        QTRY_COMPARE(loginError.count(), 1);
        QCOMPARE(loginError.first().first().toString(), QStringLiteral("Неверное имя пользователя или пароль."));
    }

    void loginFailureWithoutDetailUsesFallbackMessage() {
        AuthHarness h;
        h.enqueue({.status = 500, .body = "gateway exploded", .contentType = "text/plain"});

        QSignalSpy loginError(&h.auth, &AuthManager::loginError);

        h.auth.login("alice", "pw");
        QTRY_COMPARE(loginError.count(), 1);
        QCOMPARE(loginError.first().first().toString(),
                 QStringLiteral("The server is temporarily unavailable. Try again later."));
    }

    void registerUserSuccessLogsIn() {
        AuthHarness h;
        h.enqueue(tokenResponse());
        h.account = test_support::accountResponse(42, QStringLiteral("bob"));

        h.auth.registerUser("bob", "bob@example.com", "secret", "INVITE");
        QTRY_VERIFY(h.auth.loggedIn());
        QCOMPARE(h.auth.username(), QStringLiteral("bob"));

        const auto& request = h.http.requests().first();
        QCOMPARE(request.path, QByteArray("/auth/register"));
        const auto body = QJsonDocument::fromJson(request.body).object();
        QCOMPARE(body.value("email").toString(), QStringLiteral("bob@example.com"));
    }

    void aRefusedFormIsNotSentAndWhatIsSentIsStripped() {
        AuthHarness h;

        h.auth.registerUser("bob", "bob@example.com", "pw", "INVITE");
        h.auth.registerUser("  ", "bob@example.com", "secret", "");
        QVERIFY(!h.auth.authPending());
        QVERIFY(h.http.requests().isEmpty());

        h.enqueue(tokenResponse());
        h.account = test_support::accountResponse(42, QStringLiteral("bob"));
        h.auth.registerUser("  bob ", " bob@example.com\n", "secret", " INVITE\n");
        QTRY_VERIFY(h.auth.loggedIn());
        QCOMPARE(h.auth.username(), QStringLiteral("bob"));
        const auto body = QJsonDocument::fromJson(h.http.requests().first().body).object();
        QCOMPARE(body.value("username").toString(), QStringLiteral("bob"));
        QCOMPARE(body.value("email").toString(), QStringLiteral("bob@example.com"));
        QCOMPARE(body.value("password").toString(), QStringLiteral("secret"));
        QCOMPARE(body.value("invite_code").toString(), QStringLiteral("INVITE"));
    }

    void registrationWithoutEmailOmitsIt() {
        AuthHarness h;
        h.enqueue(tokenResponse());
        h.account = test_support::accountResponse(42, QStringLiteral("bob"));
        h.auth.registerUser("bob", "  ", "secret", "INVITE");
        QTRY_VERIFY(h.auth.loggedIn());
        const auto body = QJsonDocument::fromJson(h.http.requests().first().body).object();
        QVERIFY(!body.contains("email"));
        QCOMPARE(body.value("invite_code").toString(), QStringLiteral("INVITE"));
    }

    void registrationWithoutInviteSucceeds() {
        AuthHarness h;
        h.enqueue(tokenResponse());
        h.account = test_support::accountResponse(42, QStringLiteral("bob"));
        h.auth.registerUser("bob", "bob@example.com", "secret", "  ");
        QTRY_VERIFY(h.auth.loggedIn());
        const auto body = QJsonDocument::fromJson(h.http.requests().first().body).object();
        QVERIFY(!body.contains("invite_code"));
    }

    void registerUserInviteRequiredSurfacesError() {
        AuthHarness h;
        h.enqueue({.status = 403,
                   .body = R"({"code":"invite_required","message":"Daily limit reached. Enter an invite code."})"});

        QSignalSpy loginError(&h.auth, &AuthManager::loginError);
        QSignalSpy inviteRequired(&h.auth, &AuthManager::registrationInviteRequired);

        h.auth.registerUser("bob", "bob@example.com", "secret", "");
        QTRY_COMPARE(loginError.count(), 1);
        QCOMPARE(inviteRequired.count(), 1);
        QCOMPARE(loginError.first().first().toString(), QStringLiteral("Daily limit reached. Enter an invite code."));
        QCOMPARE(h.auth.formError(), QStringLiteral("Daily limit reached. Enter an invite code."));
        QVERIFY(!h.auth.loggedIn());

        h.enqueue({.status = 403, .body = R"({"code":"invite_spent","message":"Invalid invite."})"});
        h.auth.registerUser("bob", "bob@example.com", "secret", "bad-code");
        QTRY_COMPARE(loginError.count(), 2);
        QCOMPARE(inviteRequired.count(), 1);
        QCOMPARE(h.auth.formError(), QStringLiteral("Invalid invite."));

        h.enqueue(tokenResponse());
        h.account = test_support::accountResponse(42, QStringLiteral("bob"));
        h.auth.registerUser("bob", "bob@example.com", "secret", " INVITE ");
        QTRY_VERIFY(h.auth.loggedIn());
        const auto body = QJsonDocument::fromJson(h.http.requests()[2].body).object();
        QCOMPARE(body.value("invite_code").toString(), QStringLiteral("INVITE"));
        QVERIFY(h.auth.formError().isEmpty());
    }

    void registerUserFailureSurfacesDetail() {
        AuthHarness h;
        h.enqueue({.status = 409, .body = R"({"detail":"username taken"})"});

        QSignalSpy loginError(&h.auth, &AuthManager::loginError);

        h.auth.registerUser("bob", "bob@example.com", "secret", "INVITE");
        QTRY_COMPARE(loginError.count(), 1);
        QCOMPARE(loginError.first().first().toString(), QStringLiteral("username taken"));
        QVERIFY(!h.auth.loggedIn());
    }

    void logoutClearsStateTokenAndPersistedSession() {
        AuthHarness h;
        h.enqueue(tokenResponse());

        h.auth.login("alice", "pw");
        QTRY_VERIFY(h.auth.loggedIn());

        QSignalSpy authChanged(&h.auth, &AuthManager::authChanged);
        h.enqueue({.status = 204, .body = ""});
        h.auth.logout();

        QVERIFY(!h.auth.loggedIn());
        QCOMPARE(authChanged.count(), 1);
        QVERIFY(h.auth.accessToken().isEmpty());
        QVERIFY(h.auth.username().isEmpty());
        QCOMPARE(h.auth.userId(), 0);
        QVERIFY(!session_storage::load().has_value());
        QTRY_COMPARE(h.http.requests().size(), 3);
        const auto& revoke = h.http.requests().last();
        QCOMPARE(revoke.path, QByteArray("/auth/logout"));
        QCOMPARE(revoke.headers.value("authorization"), QByteArray("Bearer acc-1"));
        QCOMPARE(QJsonDocument::fromJson(revoke.body).object().value("refresh_token").toString(),
                 QStringLiteral("ref-1"));
    }

    void restoreWithoutStoredSessionFailsWithoutTouchingTheNetwork() {
        AuthHarness h;
        QSignalSpy failed(&h.auth, &AuthManager::sessionRestoreFailed);

        h.auth.tryRestoreSession();
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(h.http.requests().isEmpty());
        QVERIFY(!h.auth.loggedIn());
    }

    void storedIdentityIsAnnouncedBeforeTheNetworkAuthenticatesIt() {
        AuthHarness h;
        h.enqueue(tokenResponse("acc-2", "ref-2"));
        session_storage::save(storedSession("ref-old"));
        QSignalSpy restored(&h.auth, &AuthManager::restorationAvailable);
        std::optional<bool> authenticatedWhenRestored;
        connect(&h.auth, &AuthManager::restorationAvailable, &h.auth, [&] {
            authenticatedWhenRestored = h.auth.loggedIn();
            QCOMPARE(h.auth.restoringUserId(), 42);
            QCOMPARE(h.auth.restoringUsername(), QStringLiteral("alice"));
        });
        h.auth.tryRestoreSession();
        QTRY_VERIFY(h.auth.loggedIn());
        QVERIFY(authenticatedWhenRestored.has_value());
        QVERIFY(!*authenticatedWhenRestored);
        QCOMPARE(restored.count(), 1);
    }

    void cancelingRestoreEnablesManualSignInWithoutDeletingTheRememberedSession() {
        AuthHarness h;
        session_storage::save(storedSession("ref-old"));
        h.auth.tryRestoreSession();
        QVERIFY(h.auth.authPending());
        h.auth.cancelRestore();
        QVERIFY(!h.auth.authPending());
        QCoreApplication::processEvents();
        QVERIFY(h.http.requests().isEmpty());
        QCOMPARE(session_storage::load(), std::optional(storedSession("ref-old")));
    }

    void versionRejectionPreservesTheSavedSessionWithoutWriting() {
        test_support::ApiHarness h;
        auto storage = session_storage::port();
        session_storage::save(storedSession("ref-old"));
        storage.save = [](const auto&, auto) { QFAIL("426 must not rewrite credentials"); };
        AuthManager auth(&h.api, std::move(storage));
        bool updateRequired = false;
        auth.setUpdateAdmission([] { return false; },
                                {},
                                [&] {
                                    updateRequired = true;
                                    return true;
                                });
        h.http.setHandler([](const HttpRequest&) -> HttpResponse {
            return {.status = 426, .body = R"({"code":"client_update_required","minimum_version":"2.0.0"})"};
        });
        QSignalSpy required(&h.api, &ApiClient::clientUpdateRequired);
        QSignalSpy ended(&auth, &AuthManager::sessionRestoreFailed);
        auth.tryRestoreSession();
        QTRY_COMPARE(required.count(), 1);
        QTRY_COMPARE(ended.count(), 1);
        QCOMPARE(storedRefreshToken(), QStringLiteral("ref-old"));
        QVERIFY(updateRequired);
        QVERIFY(!auth.restoringSession());
        QCOMPARE(ended.count(), 1);
    }

    void aRejectionThatDoesNotBlockTheSelectedRouteKeepsTheSession() {
        AuthHarness h;
        QVERIFY(logIn(h));
        h.auth.setUpdateAdmission([] { return false; }, {}, [] { return false; });
        h.enqueue({.status = 426, .body = R"({"code":"client_update_required","minimum_version":"2.0.0"})"});
        std::optional<bool> refreshed;
        h.auth.refreshAccessToken([&](bool ok) { refreshed = ok; });
        QTRY_VERIFY(refreshed.has_value());
        QVERIFY(!*refreshed);
        QVERIFY(h.auth.loggedIn());
        QCOMPARE(storedRefreshToken(), QStringLiteral("ref-1"));
    }

    void restoreSuccessRefreshesWithStoredToken() {
        AuthHarness h;
        h.enqueue(tokenResponse("acc-2", "ref-2"));

        session_storage::save(storedSession("ref-old"));
        QSignalSpy changed(&h.auth, &AuthManager::authChanged);

        h.auth.tryRestoreSession();
        QTRY_COMPARE(changed.count(), 1);
        QVERIFY(h.auth.loggedIn());
        QCOMPARE(h.auth.accessToken(), QStringLiteral("acc-2"));

        const auto& request = h.http.requests().first();
        QCOMPARE(request.path, QByteArray("/auth/refresh"));
        const auto body = QJsonDocument::fromJson(request.body).object();
        QCOMPARE(body.value("refresh_token").toString(), QStringLiteral("ref-old"));

        QCOMPARE(storedRefreshToken(), QStringLiteral("ref-2"));
    }

    void temporaryOutageAllowsManualLoginAndRetriesTheOriginalToken() {
        AuthHarness h;
        h.enqueue({.status = 503});
        h.enqueue(tokenResponse("acc-2", "ref-2"));
        session_storage::save(storedSession("ref-old"));
        QSignalSpy deferred(&h.auth, &AuthManager::sessionRestoreDeferred);
        QSignalSpy failed(&h.auth, &AuthManager::sessionRestoreFailed);

        h.auth.tryRestoreSession();
        QTRY_COMPARE(deferred.count(), 1);
        QVERIFY(!h.auth.authPending());
        QCOMPARE(storedRefreshToken(), QStringLiteral("ref-old"));
        QTRY_VERIFY(h.auth.loggedIn());
        QCOMPARE(failed.count(), 0);
        QCOMPARE(h.http.requests().size(), 3);
        const auto& requests = h.http.requests();
        QCOMPARE(requests[0].path, QByteArray("/auth/refresh"));
        QVERIFY(!QJsonDocument::fromJson(requests[0].body).object().contains("rotation_id"));
        QVERIFY(requests[0].body == requests[1].body);
        QCOMPARE(storedRefreshToken(), QStringLiteral("ref-2"));
    }

    void cancelingDeferredRestoreDropsTheCachedIdentityBeforeAnotherLogin() {
        AuthHarness h;
        h.enqueue({.status = 503});
        session_storage::save(storedSession("ref-old"));
        QSignalSpy deferred(&h.auth, &AuthManager::sessionRestoreDeferred);
        QSignalSpy changed(&h.auth, &AuthManager::authChanged);
        h.auth.tryRestoreSession();
        QTRY_COMPARE(deferred.count(), 1);
        QCOMPARE(h.auth.restoringUserId(), 42);
        h.auth.cancelRestore();
        QCOMPARE(changed.count(), 1);
        QCOMPARE(h.auth.restoringUserId(), 0);
        QVERIFY(!h.auth.authPending());
        QCOMPARE(storedRefreshToken(), QStringLiteral("ref-old"));
    }

    void restoreFailureClearsTheStoredSession() {
        AuthHarness h;
        h.enqueue({.status = 401, .body = R"({"detail":"expired"})"});

        session_storage::save(storedSession("ref-dead"));
        QSignalSpy failed(&h.auth, &AuthManager::sessionRestoreFailed);

        h.auth.tryRestoreSession();
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(!h.auth.loggedIn());
        QVERIFY(h.auth.username().isEmpty());
        QCOMPARE(h.auth.userId(), 0);
        QVERIFY(!session_storage::load().has_value());
    }

    void expiredAccessTokenIsRefreshedAndRequestRetried() {
        AuthHarness h;
        QVERIFY(logIn(h));
        QSignalSpy authChanged(&h.auth, &AuthManager::authChanged);
        h.enqueue({.status = 401, .body = R"({"detail":"expired"})"});
        h.enqueue(tokenResponse("acc-2", "ref-2"));
        h.enqueue({.body = R"({"id":42})"});

        QCOMPARE(sendAndWait(h, get("/servers/7")), std::optional(200));

        const auto& requests = h.http.requests();
        QCOMPARE(requests.size(), 5);
        QCOMPARE(requests[2].headers.value("authorization"), QByteArray("Bearer acc-1"));
        QCOMPARE(requests[3].path, QByteArray("/auth/refresh"));
        QVERIFY(!requests[3].headers.contains("authorization"));
        QCOMPARE(QJsonDocument::fromJson(requests[3].body).object().value("refresh_token").toString(),
                 QStringLiteral("ref-1"));
        QCOMPARE(requests[4].headers.value("authorization"), QByteArray("Bearer acc-2"));
        QCOMPARE(h.auth.accessToken(), QStringLiteral("acc-2"));
        QCOMPARE(storedRefreshToken(), QStringLiteral("ref-2"));
        QCOMPARE(authChanged.count(), 0);
    }

    void concurrentUnauthorizedRequestsShareOneRefresh() {
        AuthHarness h;
        QVERIFY(logIn(h));
        h.http.setHandler([](const HttpRequest& request) -> HttpResponse {
            if (request.path == "/auth/refresh") {
                auto reply = tokenResponse("acc-2", "ref-2");
                reply.delayMs = 50;
                return reply;
            }
            if (request.headers.value("authorization") == "Bearer acc-1")
                return {.status = 401};
            return {.body = R"({"ok":true})"};
        });

        int succeeded = 0;
        for (const char* path : {"/a", "/b", "/c"}) {
            h.api.send(get(path), [&](const ApiClient::Reply& reply) { succeeded += reply.status == 200; });
        }
        QTRY_COMPARE(succeeded, 3);
        const auto refreshes =
            std::count_if(h.http.requests().cbegin(), h.http.requests().cend(), [](const HttpRequest& request) {
                return request.path == "/auth/refresh";
            });
        QCOMPARE(refreshes, 1);
    }

    void rejectedRefreshLogsOutWithAMessage() {
        AuthHarness h;
        QVERIFY(logIn(h));
        QSignalSpy loginError(&h.auth, &AuthManager::loginError);
        h.enqueue({.status = 401});
        h.enqueue({.status = 401, .body = R"({"detail":"Invalid refresh token"})"});

        QCOMPARE(sendAndWait(h, get("/x")), std::optional(401));
        QVERIFY(!h.auth.loggedIn());
        QVERIFY(!session_storage::load().has_value());
        QCOMPARE(loginError.count(), 1);
        QCOMPARE(loginError.first().first().toString(), QStringLiteral("Your session expired. Please sign in again."));
    }

    void anAccountThatCannotBeReadFailsTheLogIn() {
        AuthHarness h;
        h.enqueue(tokenResponse());
        h.account = {.status = 503};
        QSignalSpy loginError(&h.auth, &AuthManager::loginError);

        h.auth.login("alice", "pw");
        QTRY_COMPARE(loginError.count(), 1);
        QVERIFY(!h.auth.loggedIn());
        QVERIFY(!session_storage::load().has_value());
        QTRY_VERIFY(h.http.requests().last().path == QByteArray("/auth/logout"));
    }

    void aRevokedSessionSignsOutWithANotice() {
        AuthHarness h;
        QVERIFY(logIn(h));
        QSignalSpy loginError(&h.auth, &AuthManager::loginError);
        h.auth.sessionRevoked();
        QVERIFY(!h.auth.loggedIn());
        QVERIFY(!session_storage::load().has_value());
        QCOMPARE(loginError.count(), 1);
        QCOMPARE(loginError.first().first().toString(),
                 QStringLiteral("Your session was ended. Please sign in again."));
    }

    void aRenewedTokenIsAnnounced() {
        AuthHarness h;
        QVERIFY(logIn(h));
        QSignalSpy renewed(&h.auth, &AuthManager::accessTokenChanged);
        h.enqueue(tokenResponse("acc-2", "ref-2"));
        std::optional<bool> done;
        h.auth.refreshAccessToken([&](bool ok) { done = ok; });
        QTRY_VERIFY(done.has_value());
        QCOMPARE(renewed.count(), 1);
        QCOMPARE(renewed.first().first().toString(), QStringLiteral("acc-2"));
    }

    void nonJsonLoginReplyIsALoginError() {
        AuthHarness h;
        h.enqueue({.body = "<html>portal</html>", .contentType = "text/html"});
        QSignalSpy loginError(&h.auth, &AuthManager::loginError);

        h.auth.login("alice", "pw");
        QTRY_COMPARE(loginError.count(), 1);
        QVERIFY(!h.auth.loggedIn());
        QVERIFY(h.auth.accessToken().isEmpty());
        QVERIFY(!session_storage::load().has_value());
    }

    void tokenReplyWithoutTokensIsRejected() {
        AuthHarness h;
        h.enqueue({.body = R"({"user_id":42})"});
        QSignalSpy loginError(&h.auth, &AuthManager::loginError);

        h.auth.login("alice", "pw");
        QTRY_COMPARE(loginError.count(), 1);
        QCOMPARE(loginError.first().first().toString(),
                 QStringLiteral("The server returned an unreadable response. Try again later."));
        QVERIFY(!h.auth.loggedIn());
        QVERIFY(!session_storage::load().has_value());
    }

    void nearlyExpiredTokenIsRefreshedBeforeUse() {
        AuthHarness h;
        QVERIFY(logIn(h, tokenResponse(fakeJwt(10), "ref-1")));
        const QString renewed = fakeJwt(3600, QStringLiteral("renewed"));
        h.enqueue(tokenResponse(renewed, "ref-2"));

        std::optional<bool> fresh;
        h.auth.withFreshAccessToken([&](bool ok) { fresh = ok; });
        QVERIFY(!fresh.has_value());
        QTRY_VERIFY(fresh.has_value());
        QVERIFY(*fresh);
        QCOMPARE(h.http.requests().last().path, QByteArray("/auth/refresh"));
        QCOMPARE(h.auth.accessToken(), renewed);

        const auto requests = h.http.requests().size();
        fresh.reset();
        h.auth.withFreshAccessToken([&](bool ok) { fresh = ok; });
        QVERIFY(fresh.has_value() && *fresh);
        QCOMPARE(h.http.requests().size(), requests);
    }

    void unavailablePreviewCompletesWithoutEndingTheSession() {
        AuthHarness h;
        QVERIFY(logIn(h));
        h.enqueue({.status = 404, .body = R"({"detail":"Stream unavailable"})"});
        int completions = 0;
        std::optional<handlers::LiveKitToken> token;
        h.auth.liveKitPreviewToken({1},
                                   {11},
                                   {.target_user_id = {7}, .target_peer_id = {"PA_source"}},
                                   [&](auto result) {
                                       ++completions;
                                       token = std::move(result);
                                   });
        QTRY_COMPARE(completions, 1);
        QVERIFY(!token);
        QVERIFY(h.auth.loggedIn());
        QCOMPARE(h.auth.accessToken(), QStringLiteral("acc-1"));
        QCOMPARE(h.http.requests().last().path, QByteArray("/servers/1/channels/11/preview-token"));
    }
};

QTEST_GUILESS_MAIN(TestAuthManager)
#include "test_auth_manager.moc"
