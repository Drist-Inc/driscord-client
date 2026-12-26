#include "api/gen/operations.hpp"
#include "api/telemetry/uploader.hpp"
#include "support/api_harness.h"

#include <QDir>
#include <QFile>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

using test_support::ApiHarness;
namespace api = driscord::api;

namespace {

    struct Token {
        explicit Token(
            QString initial,
            std::function<bool()> renewal = [] { return false; })
            : value(std::move(initial))
            , renew(std::move(renewal)) {}

        QString value;
        int refreshes = 0;
        std::function<bool()> renew;

        void authorize(ApiClient& client) {
            client.setAuthorization([this] { return value; },
                                    [this](std::function<void(bool)> done) {
                                        ++refreshes;
                                        done(renew());
                                    });
        }
    };

    std::optional<ApiClient::Reply> sendAndWait(ApiHarness& h, const api::Request& request) {
        std::optional<ApiClient::Reply> result;
        h.api.send(request, [&](const ApiClient::Reply& reply) { result = reply; });
        if (!QTest::qWaitFor([&] { return result.has_value(); }))
            return std::nullopt;
        return result;
    }

    QByteArray noise(int size) {
        QRandomGenerator rng(1234);
        QByteArray data(size, 0);
        for (auto& byte : data) byte = static_cast<char>(rng.generate() & 0xff);
        return data;
    }

    QString writeFile(const QTemporaryDir& dir, const QString& name, const QByteArray& data) {
        const QString path = dir.filePath(name);
        QFile file(path);
        if (file.open(QIODevice::WriteOnly))
            file.write(data);
        return path;
    }

    struct Part {
        QByteArray head;
        QByteArray body;
    };

    std::vector<Part> parts(const test_support::HttpRequest& request) {
        const QByteArray type = request.headers.value("content-type");
        const QByteArray boundary = "--" + type.mid(type.indexOf("boundary=") + 9).replace("\"", "");
        std::vector<Part> out;
        qsizetype at = request.body.indexOf(boundary);
        while (at >= 0) {
            const qsizetype start = at + boundary.size();
            if (request.body.mid(start, 2) == "--")
                break;
            const qsizetype headEnd = request.body.indexOf("\r\n\r\n", start);
            const qsizetype next = headEnd < 0 ? -1 : request.body.indexOf("\r\n" + boundary, headEnd);
            if (next < 0)
                break;
            out.push_back(
                {request.body.mid(start, headEnd - start), request.body.mid(headEnd + 4, next - headEnd - 4)});
            at = next + 2;
        }
        return out;
    }

    api::Request uploadOf(const QString& path, const std::string& name = "big.bin") {
        return {.method = api::Method::Put,
                .path = "/users/me/avatar",
                .file = api::File{.name = name,
                                  .mime_type = "application/octet-stream",
                                  .field_name = "file",
                                  .path = path.toStdString()}};
    }

    api::Request downloadOf() { return {.method = api::Method::Get, .path = "/files/1"}; }

} // namespace

class TestApiClient : public QObject {
    Q_OBJECT

private slots:
    void typedRepliesAreDeliveredAsynchronouslyOnTheClientThread() {
        ApiHarness h;
        h.http.enqueue({.body = "[]"});
        QThread* const owner = h.api.thread();
        auto synchronous = std::make_shared<bool>(true);
        auto completed = std::make_shared<bool>(false);
        api::call(h.api, handlers::ServersList{}, [owner, synchronous, completed](auto answer) {
            QVERIFY(!*synchronous);
            QCOMPARE(QThread::currentThread(), owner);
            QVERIFY(answer.has_value());
            QVERIFY(answer->empty());
            *completed = true;
        });
        *synchronous = false;
        QTRY_VERIFY(*completed);
    }

    void decodingTakesOwnershipOfTheRawBodyAndPostsDeliveryToTheClientThread() {
        ApiHarness h;
        api::Reply reply{.status = 200, .body = std::string(128 * 1024, 'x')};
        const char* storage = reply.body.data();
        QThread* const owner = QThread::currentThread();
        auto completed = std::make_shared<bool>(false);
        h.api.decode(std::move(reply), [storage, owner, completed](api::Reply owned) {
            const bool correctWorker = QThread::currentThread() != owner;
            const bool movedBody = owned.body.data() == storage;
            return [owner, completed, correctWorker, movedBody] {
                QVERIFY(correctWorker);
                QVERIFY(movedBody);
                QCOMPARE(QThread::currentThread(), owner);
                *completed = true;
            };
        });
        QVERIFY(!*completed);
        QTRY_VERIFY(*completed);
    }

    void rangesKeepAuthorizationAcrossRefreshAndRequireAnExactPartialReply() {
        ApiHarness h;
        Token token("expired");
        token.renew = [&] {
            token.value = "renewed";
            return true;
        };
        token.authorize(h.api);
        h.http.enqueue({.status = 401});
        h.http.enqueue({.status = 206, .body = "abcd", .headers = {{"Content-Range", "bytes 4-7/12"}}});
        std::optional<api::Answer<handlers::DmAttachmentGet>> reply;
        api::call(h.api,
                  handlers::DmAttachmentGet{.user_id = {2}, .attachment_id = {3}},
                  [&](auto answer) { reply = std::move(answer); },
                  {.byte_range = api::ByteRange{4, 4, 12}});
        QTRY_VERIFY(reply.has_value());
        QVERIFY(reply->has_value());
        QCOMPARE(reply->value().bytes, std::string("abcd"));
        QCOMPARE(token.refreshes, 1);
        QCOMPARE(h.http.requests().size(), 2);
        for (const auto& request : h.http.requests()) {
            QCOMPARE(request.headers.value("range"), QByteArray("bytes=4-7"));
            QCOMPARE(request.headers.value("accept-encoding"), QByteArray("identity"));
        }
        QCOMPARE(h.http.requests().last().headers.value("authorization"), QByteArray("Bearer renewed"));
    }

    void invalidPartialResponsesAreRejected_data() {
        QTest::addColumn<QByteArray>("range");
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("wrong-position") << QByteArray("bytes 0-3/12") << QByteArray("abcd");
        QTest::newRow("changed-size") << QByteArray("bytes 4-7/13") << QByteArray("abcd");
        QTest::newRow("missing-header") << QByteArray() << QByteArray("abcd");
        QTest::newRow("short-body") << QByteArray("bytes 4-7/12") << QByteArray("abc");
        QTest::newRow("oversized-body") << QByteArray("bytes 4-7/12") << QByteArray(128 * 1024, 'x');
    }

    void invalidPartialResponsesAreRejected() {
        QFETCH(QByteArray, range);
        QFETCH(QByteArray, body);
        ApiHarness h;
        h.http.enqueue({.status = 206, .body = body, .headers = {{"Content-Range", range}}});
        std::optional<api::Answer<handlers::DmAttachmentGet>> reply;
        api::call(h.api,
                  handlers::DmAttachmentGet{.user_id = {2}, .attachment_id = {3}},
                  [&](auto answer) { reply = std::move(answer); },
                  {.byte_range = api::ByteRange{4, 4, 12}});
        QTRY_VERIFY(reply.has_value());
        QVERIFY(!reply->has_value());
    }

    void getSendsTheBearerToken() {
        ApiHarness h;
        QVERIFY(h.http.listening());
        h.http.enqueue({.body = R"({"ok":true})"});
        Token token("token-1");
        token.authorize(h.api);

        const auto reply = sendAndWait(h, encode(handlers::UsersGet{.user_id = handlers::UserId{42}}));
        QVERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 200);
        QCOMPARE(QByteArray::fromStdString(reply->body), QByteArray(R"({"ok":true})"));

        QCOMPARE(h.http.requests().size(), 1);
        const auto& request = h.http.requests().first();
        QCOMPARE(request.method, QByteArray("GET"));
        QCOMPARE(request.path, QByteArray("/users/42"));
        QCOMPARE(request.headers.value("authorization"), QByteArray("Bearer token-1"));
    }

    void everyRequestCarriesTheInterfaceLanguage() {
        ApiHarness h;
        QSignalSpy changed(&h.api, &ApiClient::languageChanged);
        // Before a language is set, Qt sends the system locale; ours replaces it.
        h.api.setLanguage(QStringLiteral("ru"));
        h.api.setLanguage(QStringLiteral("ru"));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(h.api.language(), QStringLiteral("ru"));
        QVERIFY(sendAndWait(h, encode(handlers::ServersList{})).has_value());
        QCOMPARE(h.http.requests().last().headers.value("accept-language"), QByteArray("ru, en;q=0.8"));

        h.api.setLanguage(QStringLiteral("en"));
        QCOMPARE(changed.count(), 2);
        QVERIFY(sendAndWait(h, encode(handlers::ServersList{})).has_value());
        QCOMPARE(h.http.requests().last().headers.value("accept-language"), QByteArray("en"));
        QCOMPARE(ApiClient::preferredLanguages(QStringLiteral("ru")), QStringList({"ru", "en"}));
        QCOMPARE(ApiClient::preferredLanguages(QStringLiteral("en")), QStringList({"en"}));
        QVERIFY(ApiClient::preferredLanguages({}).isEmpty());
    }

    void withoutATokenNoAuthorizationIsSent() {
        ApiHarness h;
        QVERIFY(sendAndWait(h, encode(handlers::ServersList{})).has_value());
        QVERIFY(!h.http.requests().first().headers.contains("authorization"));
    }

    void anAnonymousRequestCarriesNoToken() {
        ApiHarness h;
        h.http.enqueue({.status = 401});
        Token token("token", [] { return true; });
        token.authorize(h.api);

        const auto reply = sendAndWait(h, encode(handlers::AuthRefresh{.body = {.refresh_token = "r"}}));
        QVERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 401);
        QCOMPARE(token.refreshes, 0);
        QVERIFY(!h.http.requests().first().headers.contains("authorization"));
    }

    void anErrorStatusComesWithItsBody() {
        ApiHarness h;
        h.http.enqueue({.status = 409, .body = R"({"detail":"Already a member"})"});

        const auto reply = sendAndWait(
            h,
            encode(handlers::ServersMembersAdd{.server_id = handlers::ServerId{1}, .user_id = handlers::UserId{8}}));
        QVERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 409);
        QCOMPARE(QByteArray::fromStdString(reply->body), QByteArray(R"({"detail":"Already a member"})"));
    }

    void anAbruptCloseHasNoStatus() {
        ApiHarness h;
        h.http.enqueue({.closeWithoutResponse = true});
        h.http.enqueue({.closeWithoutResponse = true});

        const auto reply = sendAndWait(h, encode(handlers::UsersGet{.user_id = handlers::UserId{42}}));
        QVERIFY(reply.has_value());
        QVERIFY(!reply->status.has_value());
    }

    void postSendsTheCoresBodyAsJson() {
        ApiHarness h;
        QVERIFY(sendAndWait(h, encode(handlers::ServersCreate{.body = {.name = "room", .description = std::nullopt}}))
                    .has_value());

        const auto& request = h.http.requests().first();
        QCOMPARE(request.method, QByteArray("POST"));
        QCOMPARE(request.path, QByteArray("/servers"));
        QCOMPARE(request.headers.value("content-type"), QByteArray("application/json"));
        QCOMPARE(request.body, QByteArray(R"({"name":"room"})"));
    }

    void patchUsesACustomVerbWithItsBody() {
        ApiHarness h;
        QVERIFY(sendAndWait(h,
                            encode(handlers::UsersMePatch{
                                .body = {.display_name = driscord::api::Nullable<std::string>{"Neo"}}}))
                    .has_value());

        const auto& request = h.http.requests().first();
        QCOMPARE(request.method, QByteArray("PATCH"));
        QCOMPARE(request.path, QByteArray("/users/me"));
        QCOMPARE(request.body, QByteArray(R"({"display_name":"Neo"})"));
    }

    void deleteSendsDelete() {
        ApiHarness h;
        h.http.enqueue({.status = 204, .body = ""});
        const auto reply =
            sendAndWait(h,
                        {.method = api::Method::Delete, .path = "/servers/1", .body = {}, .auth = api::Auth::Bearer});
        QVERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 204);
        QCOMPARE(h.http.requests().first().method, QByteArray("DELETE"));
    }

    void fetchReadsTheReplyIntoTheCoresType() {
        ApiHarness h;
        h.http.enqueue({.body = R"({"id":7,"username":"bob","display_name":"Bob B","avatar_url":null,"version":1})"});
        h.http.enqueue({.body = "<html>portal</html>", .contentType = "text/html"});

        std::optional<ApiResult<handlers::User>> user;
        handlers::RestApi{h.api}.users_get(handlers::UsersGet{.user_id = handlers::UserId{7}},
                                           [&](ApiResult<handlers::User> result) { user = result; });
        QTRY_VERIFY(user.has_value());
        QVERIFY(user->has_value());
        QCOMPARE(QString::fromStdString((*user)->display_name.as_optional().value_or("")), QStringLiteral("Bob B"));

        user.reset();
        handlers::RestApi{h.api}.users_get(handlers::UsersGet{.user_id = handlers::UserId{7}},
                                           [&](ApiResult<handlers::User> result) { user = result; });
        QTRY_VERIFY(user.has_value());
        QVERIFY(!user->has_value());
        QCOMPARE(user->error().fault, api::Fault::NotJson);
    }

    void putFileSendsFormDataWithToken() {
        ApiHarness h;
        Token token("token-2");
        token.authorize(h.api);

        std::optional<ApiClient::Reply> reply;
        h.api.send(encode(handlers::UsersMeAvatarPut{
                       .file = {.name = "avatar.png", .bytes = "\x89PNG-bytes", .mime_type = "image/png"}}),
                   [&](const ApiClient::Reply& answer) { reply = answer; });
        QTRY_VERIFY(reply.has_value());

        const auto& request = h.http.requests().first();
        QCOMPARE(request.method, QByteArray("PUT"));
        QCOMPARE(request.path, QByteArray("/users/me/avatar"));
        QCOMPARE(request.headers.value("authorization"), QByteArray("Bearer token-2"));
        QVERIFY(request.headers.value("content-type").startsWith("multipart/form-data"));
        QVERIFY(request.body.contains("name=\"file\""));
        QVERIFY(request.body.contains("filename=\"avatar.png\""));
        QVERIFY(request.body.contains("PNG-bytes"));
    }

    void unauthorizedRefreshesOnceAndRetries() {
        ApiHarness h;
        Token token("old");
        token.renew = [&token] {
            token.value = "new";
            return true;
        };
        token.authorize(h.api);
        h.http.enqueue({.status = 401, .body = R"({"detail":"expired"})"});
        h.http.enqueue({.body = R"({"ok":true})"});

        const auto reply = sendAndWait(h, encode(handlers::UsersGet{.user_id = handlers::UserId{42}}));
        QVERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 200);
        QCOMPARE(token.refreshes, 1);
        QCOMPARE(h.http.requests().size(), 2);
        QCOMPARE(h.http.requests()[0].headers.value("authorization"), QByteArray("Bearer old"));
        QCOMPARE(h.http.requests()[1].headers.value("authorization"), QByteArray("Bearer new"));
    }

    void diagnosticsAreOnByDefaultAndCanBeDisabled() {
        constexpr auto key = "DRISCORD_API_DIAGNOSTICS";
        const auto previous = qgetenv(key);
        const auto set = [&](const QByteArray& value) {
            if (value.isNull())
                qunsetenv(key);
            else
                qputenv(key, value);
        };
        const auto restore = qScopeGuard([&] { set(previous); });
        for (const auto& value : {QByteArray{}, QByteArray("0"), QByteArray("1")}) {
            set(value);
            ApiHarness h;
            h.http.enqueue({.body = "[]"});
            bool done = false;
            api::call(h.api, handlers::ServersList{}, [&](auto answer) { done = answer.has_value(); });
            QTRY_VERIFY(done);
            QCOMPARE(h.http.requests().size(), 1);
            const auto& headers = h.http.requests().front().headers;
            QCOMPARE(headers.contains("x-yatraceid"), value != "0");
            QCOMPARE(headers.contains("x-yaspanid"), value != "0");
        }
    }

    void telemetryGrantCannotChangeTheSession_data() {
        QTest::addColumn<int>("status");
        QTest::newRow("unauthorized") << 401;
        QTest::newRow("upgrade") << 426;
        QTest::newRow("unavailable") << 503;
        QTest::newRow("stalled") << 0;
    }

    void telemetryGrantCannotChangeTheSession() {
        QFETCH(int, status);
        ApiHarness account, receiver;
        Token token("primary");
        token.authorize(account.api);
        QSignalSpy updates(&account.api, &ApiClient::clientUpdateRequired);
        std::string queue;
        auto delivery = driscord::telemetry::Uploader::start(account.api,
                                                             receiver.api,
                                                             "linux",
                                                             "1.2.3",
                                                             "",
                                                             [&](const auto& data) { queue = data; });
        auto event = account.api.trace("servers_list");
        QVERIFY(event);
        event->begin_attempt();
        event->end_attempt(200, {});
        event->finish({}, false);
        const QByteArray upgrade = R"({"code":"client_update_required","minimum_version":"99.0.0"})";
        account.http.enqueue({.status = status ? status : 200, .body = upgrade, .hold = !status});
        account.http.enqueue({.body = "[]"});
        delivery->pump();
        QTRY_COMPARE(account.http.requests().size(), 1);
        bool done = false;
        api::call(account.api, handlers::ServersList{}, [&](auto answer) { done = answer.has_value(); });
        QTRY_VERIFY(done);
        QCOMPARE(account.http.requests().size(), 2);
        QCOMPARE(account.http.requests().last().headers.value("authorization"), QByteArray("Bearer primary"));
        QVERIFY(!queue.empty());
        QCOMPARE(token.refreshes, 0);
        QCOMPARE(updates.size(), 0);
        QVERIFY(receiver.http.requests().isEmpty());
        delivery->clear();
        QVERIFY(queue.empty());

        account.http.enqueue({.status = 426, .body = upgrade});
        QVERIFY(sendAndWait(account, encode(handlers::ServersList{})).has_value());
        QCOMPARE(updates.size(), 1);
    }

    void telemetryUsesOnlyTheWriteTokenAndDoesNotTraceItself() {
        ApiHarness account, receiver;
        Token token("primary");
        token.authorize(account.api);
        std::string queue;
        auto delivery = driscord::telemetry::Uploader::start(account.api,
                                                             receiver.api,
                                                             "linux",
                                                             "1.2.3",
                                                             "",
                                                             [&](const auto& data) { queue = data; });
        account.http.enqueue({.body = "[]"});
        account.http.enqueue(
            {.body = R"({"write_token":"grant","path":"/v1/batches","expires_in":900,"max_events":32})"});
        receiver.http.enqueue({.status = 429, .headers = {{"Retry-After", "60"}}});
        bool done = false;
        api::call(account.api, handlers::ServersList{}, [&](auto answer) { done = answer.has_value(); });
        QTRY_VERIFY(done);
        delivery->pump();
        QTRY_COMPARE(receiver.http.requests().size(), 1);
        QCOMPARE(account.http.requests().size(), 2);
        const auto& grant = account.http.requests().last();
        QCOMPARE(grant.headers.value("authorization"), QByteArray("Bearer primary"));
        QVERIFY(!grant.headers.contains("x-yatraceid"));
        const auto& post = receiver.http.requests().front();
        QCOMPARE(post.headers.value("authorization"), QByteArray("Bearer grant"));
        QVERIFY(!post.headers.contains("x-yatraceid"));
        QVERIFY(!post.body.contains("primary"));
        QVERIFY(!post.body.contains("grant"));
        const auto batch = api::parse<handlers::TelemetryBatch>(post.body.toStdString());
        QVERIFY(batch.has_value());
        QCOMPARE(batch->events.size(), 2u);
        QCOMPARE(batch->events.front().operation_id, std::string("servers_list"));
        QVERIFY(!queue.empty());
        delivery->clear();
        QVERIFY(queue.empty());
    }

    void diagnosticsCorrelateRealRequestsAndKeepRetryStatus() {
        ApiHarness h;
        Token token("old");
        token.renew = [&] {
            token.value = "new";
            return true;
        };
        token.authorize(h.api);
        std::vector<api::Diagnostic> events;
        h.api.observe([&](const auto& event) { events.push_back(event); });
        h.http.enqueue({.status = 401, .headers = {{"X-Request-ID", "invalid value"}}});
        h.http.enqueue({.body = "[]", .headers = {{"X-Request-ID", "ABCDEFGHIJKLMNOPQRSTUVWXYZ"}}});
        api::call(h.api, handlers::ServersList{}, [](auto answer) { QVERIFY(answer.has_value()); });
        QTRY_COMPARE(events.size(), 3u);
        QCOMPARE(h.http.requests().size(), 2);
        for (int i = 0; i < 2; ++i) {
            const auto& headers = h.http.requests()[i].headers;
            QCOMPARE(headers.value("x-yatraceid"), QByteArray::fromStdString(events.back().trace_id));
            QCOMPARE(headers.value("x-yaspanid"), QByteArray::fromStdString(events[i].span_id));
        }
        QCOMPARE(events[0].status.value_or(0), 401);
        QVERIFY(events[0].request_id.empty());
        QCOMPARE(events[1].status.value_or(0), 200);
        QCOMPARE(events[1].request_id, std::string("ABCDEFGHIJKLMNOPQRSTUVWXYZ"));
        QVERIFY(events[0].span_id != events[1].span_id);
        QCOMPARE(events[2].attempts, 2);
        QVERIFY(!events[2].fault);
    }

    void diagnosticsTrackCancellationWhileWaitingForRefresh() {
        ApiHarness h;
        auto transfer = std::make_shared<api::Transfer>();
        Token token("old", [&] {
            transfer->abort();
            return true;
        });
        token.authorize(h.api);
        std::vector<api::Diagnostic> events;
        h.api.observe([&](const auto& event) { events.push_back(event); });
        h.http.enqueue({.status = 401});
        api::SendOptions options;
        options.transfer = transfer;
        api::call(h.api, handlers::ServersList{}, [](auto answer) { QVERIFY(!answer); }, options);
        QTRY_COMPARE(events.size(), 2u);
        QVERIFY(!events.front().cancelled);
        QVERIFY(events.back().cancelled);
        QCOMPARE(events.back().attempts, 1);
        QCOMPARE(h.http.requests().size(), 1);
    }

    void previousAccountsRequestDoesNotRetryAfterSwitch() {
        ApiHarness h;
        Token token("account-a", [] { return true; });
        token.authorize(h.api);
        h.http.enqueue({.status = 401, .body = R"({"detail":"expired"})", .delayMs = 25});

        std::optional<ApiClient::Reply> reply;
        h.api.send(encode(handlers::UsersGet{.user_id = handlers::UserId{42}}),
                   [&](ApiClient::Reply answer) { reply = std::move(answer); });
        h.api.invalidateAuthorization();
        token.value = "account-b";
        QTRY_VERIFY(reply.has_value());
        QVERIFY(reply->failure.has_value());
        QCOMPARE(reply->failure->fault, api::Fault::Unauthorized);
        QCOMPARE(h.http.requests().size(), 1);
        QCOMPARE(token.refreshes, 0);
    }

    void failedRefreshDeliversTheOriginal401() {
        ApiHarness h;
        Token token("old");
        token.authorize(h.api);
        h.http.enqueue({.status = 401, .body = R"({"detail":"expired"})"});

        const auto reply = sendAndWait(h, encode(handlers::UsersGet{.user_id = handlers::UserId{42}}));
        QVERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 401);
        QCOMPARE(QByteArray::fromStdString(reply->body), QByteArray(R"({"detail":"expired"})"));
        QCOMPARE(token.refreshes, 1);
        QCOMPARE(h.http.requests().size(), 1);
    }

    void multipartIsRebuiltOnRetry() {
        ApiHarness h;
        Token token("old");
        token.renew = [&token] {
            token.value = "new";
            return true;
        };
        token.authorize(h.api);
        h.http.enqueue({.status = 401});
        h.http.enqueue({.body = R"({"ok":true})"});

        std::optional<ApiClient::Reply> reply;
        h.api.send(encode(handlers::UsersMeAvatarPut{
                       .file = {.name = "avatar.png", .bytes = "PNG-bytes", .mime_type = "image/png"}}),
                   [&](const ApiClient::Reply& answer) { reply = answer; });
        QTRY_VERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 200);

        const auto& retry = h.http.requests()[1];
        QCOMPARE(retry.headers.value("authorization"), QByteArray("Bearer new"));
        QVERIFY(retry.body.contains("PNG-bytes"));
    }

    void anExplicitEmptyTokenNeverUsesTheCurrentSession() {
        ApiHarness h;
        Token token("current", [] { return true; });
        token.authorize(h.api);
        std::optional<ApiClient::Reply> reply;
        h.api.send(encode(handlers::AuthLogout{.body = {.refresh_token = "r"}}),
                   [&](const ApiClient::Reply& answer) { reply = answer; },
                   {.bearer_token = ""});
        QTRY_VERIFY(reply.has_value());
        QVERIFY(!h.http.requests().first().headers.contains("authorization"));
        QCOMPARE(token.refreshes, 0);
    }

    void aRevocationCarriesItsOwnTokenAndIsNeverRenewed() {
        ApiHarness h;
        Token token("current", [] { return true; });
        token.authorize(h.api);
        h.http.enqueue({.status = 401});

        std::optional<ApiClient::Reply> reply;
        h.api.send(encode(handlers::AuthLogout{.body = {.refresh_token = "r"}}),
                   [&](const ApiClient::Reply& answer) { reply = answer; },
                   {.bearer_token = "leaving"});
        QTRY_VERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 401);
        QCOMPARE(token.refreshes, 0);
        QCOMPARE(h.http.requests().first().headers.value("authorization"), QByteArray("Bearer leaving"));
        QCOMPARE(h.http.requests().first().path, QByteArray("/auth/logout"));
    }

    void anActivityMutationNeverRetriesWithAnotherAccountsToken_data() {
        QTest::addColumn<bool>("joining");
        QTest::newRow("join") << true;
        QTest::newRow("leave") << false;
    }

    void anActivityMutationNeverRetriesWithAnotherAccountsToken() {
        QFETCH(bool, joining);
        ApiHarness h;
        Token token("account-a", [] { return true; });
        token.authorize(h.api);
        h.http.enqueue({.status = 401, .body = R"({"detail":"expired"})", .delayMs = 25});

        bool completed = false;
        bool succeeded = false;
        std::optional<api::Failure> failure;
        const auto done = [&](auto answer) {
            succeeded = answer.has_value();
            if (!answer)
                failure = answer.error();
            completed = true;
        };
        handlers::RestApi rest{h.api};
        if (joining)
            rest.join_activity({.server_id = handlers::ServerId{1},
                                .channel_id = handlers::ChannelId{10},
                                .body = {.app_id = "board"}},
                               done,
                               {.bearer_token = "account-a"});
        else
            rest.leave_activity({.server_id = handlers::ServerId{1},
                                 .channel_id = handlers::ChannelId{10},
                                 .activity_id = "activity-one"},
                                done,
                                {.bearer_token = "account-a"});
        token.value = "account-b";

        QTRY_VERIFY(completed);
        QVERIFY(!succeeded);
        QVERIFY(failure.has_value());
        QCOMPARE(failure->status.value_or(0), 401);
        QCOMPARE(token.refreshes, 0);
        QCOMPARE(h.http.requests().size(), 1);
        const auto& request = h.http.requests().first();
        QCOMPARE(request.method, joining ? QByteArray("POST") : QByteArray("DELETE"));
        QCOMPARE(request.headers.value("authorization"), QByteArray("Bearer account-a"));
    }

    void aFileGivenByPathIsStreamedAsMultipartAndResentAfterRefresh() {
        ApiHarness h;
        QTemporaryDir dir;
        const QByteArray data = noise(300 * 1024);
        const QString path = writeFile(dir, "big.bin", data);
        Token token("old");
        token.renew = [&token] {
            token.value = "new";
            return true;
        };
        token.authorize(h.api);
        h.http.enqueue({.status = 401});
        h.http.enqueue({.body = R"({"ok":true})"});

        std::optional<ApiClient::Reply> reply;
        h.api.send(uploadOf(path), [&](const ApiClient::Reply& answer) { reply = answer; });
        QTRY_VERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 200);
        QCOMPARE(h.http.requests().size(), 2);
        for (int i = 0; i < 2; ++i) {
            const auto& request = h.http.requests()[i];
            QCOMPARE(request.method, QByteArray("PUT"));
            QCOMPARE(request.headers.value("authorization"),
                     i == 0 ? QByteArray("Bearer old") : QByteArray("Bearer new"));
            const auto sent = parts(request);
            QCOMPARE(sent.size(), size_t(1));
            QVERIFY(sent[0].head.contains("name=\"file\""));
            QVERIFY(sent[0].head.contains("filename=\"big.bin\""));
            QVERIFY(sent[0].body == data);
        }
    }

    void aHostileFilenameCannotBreakTheContentDisposition() {
        ApiHarness h;
        QTemporaryDir dir;
        const QString path = writeFile(dir, "f.bin", "payload");
        std::optional<ApiClient::Reply> reply;
        h.api.send(uploadOf(path, "a\"b\\c\r\nX-Evil: 1.png"), [&](const ApiClient::Reply& answer) { reply = answer; });
        QTRY_VERIFY(reply.has_value());
        const auto sent = parts(h.http.requests().first());
        QCOMPARE(sent.size(), size_t(1));
        QVERIFY(sent[0].head.contains("filename=\"a\\\"b\\\\cX-Evil: 1.png\""));
        QVERIFY(!sent[0].head.contains("\r\nX-Evil"));
        QCOMPARE(sent[0].body, QByteArray("payload"));
    }

    void uploadProgressIsMonotonicAndStopsAtCompletion() {
        ApiHarness h;
        QTemporaryDir dir;
        const QByteArray data = noise(300 * 1024);
        const QString path = writeFile(dir, "big.bin", data);
        std::vector<std::pair<qint64, qint64>> seen;
        bool completed = false;
        h.api.send(uploadOf(path),
                   [&](const ApiClient::Reply&) { completed = true; },
                   {.progress = [&](std::int64_t done, std::int64_t total) {
                       QVERIFY(!completed);
                       seen.emplace_back(done, total);
                   }});
        QTRY_VERIFY(completed);
        const auto count = seen.size();
        QTest::qWait(50);
        QCOMPARE(seen.size(), count);
        QVERIFY(!seen.empty());
        for (size_t i = 1; i < seen.size(); ++i) QVERIFY(seen[i].first >= seen[i - 1].first);
        QCOMPARE(seen.back().first, h.http.requests().first().body.size());
        QCOMPARE(seen.back().second, h.http.requests().first().body.size());
    }

    void anUnreadablePathFailsWithoutSending() {
        ApiHarness h;
        std::optional<ApiClient::Reply> reply;
        bool synchronous = true;
        h.api.send(uploadOf("/nonexistent/dir/none.bin"), [&](const ApiClient::Reply& answer) {
            QVERIFY(!synchronous);
            reply = answer;
        });
        synchronous = false;
        QTRY_VERIFY(reply.has_value());
        QVERIFY(!reply->status.has_value());
        QCOMPARE(h.http.requests().size(), 0);
        const auto failure = api::failure_of(*reply);
        QVERIFY(failure);
        QCOMPARE(failure->code, std::string("file_unreadable"));
    }

    void saveToStoresTheBodyAndCreatesParents() {
        ApiHarness h;
        QTemporaryDir dir;
        const QByteArray data = noise(400 * 1024);
        h.http.enqueue({.body = data, .contentType = "application/octet-stream"});
        const QString target = dir.filePath("a/b/out.bin");
        std::vector<std::pair<qint64, qint64>> seen;
        std::optional<ApiClient::Reply> reply;
        h.api.send(downloadOf(),
                   [&](const ApiClient::Reply& answer) { reply = answer; },
                   {.progress = [&](std::int64_t done, std::int64_t total) { seen.emplace_back(done, total); },
                    .save_to = target.toStdString()});
        QTRY_VERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 200);
        QVERIFY(reply->body.empty());
        QFile file(target);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll() == data);
        QVERIFY(!seen.empty());
        QCOMPARE(seen.back().first, data.size());
        QCOMPARE(seen.back().second, data.size());
    }

    void saveToStreamsLargePayloadAcrossBackpressureWatermark() {
        ApiHarness h;
        QTemporaryDir dir;
        const QByteArray data = noise(5 * 1024 * 1024 + 137);
        h.http.enqueue({.body = data, .contentType = "application/octet-stream"});
        const QString target = dir.filePath("large/out.bin");
        std::optional<ApiClient::Reply> reply;
        h.api.send(downloadOf(),
                   [&](const ApiClient::Reply& answer) { reply = answer; },
                   {.save_to = target.toStdString()});
        QTRY_VERIFY_WITH_TIMEOUT(reply.has_value(), 15000);
        QCOMPARE(reply->status.value_or(0), 200);
        QVERIFY(reply->body.empty());
        QFile file(target);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), data);
    }

    void saveToReplacesAnExistingFile() {
        ApiHarness h;
        QTemporaryDir dir;
        const QString target = writeFile(dir, "out.bin", "old");
        h.http.enqueue({.body = "new content"});
        std::optional<ApiClient::Reply> reply;
        h.api.send(downloadOf(),
                   [&](const ApiClient::Reply& answer) { reply = answer; },
                   {.save_to = target.toStdString()});
        QTRY_VERIFY(reply.has_value());
        QFile file(target);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("new content"));
    }

    void saveToKeepsErrorBodiesInTheReply() {
        ApiHarness h;
        QTemporaryDir dir;
        h.http.enqueue({.status = 404, .body = R"({"detail":"missing"})"});
        const QString target = dir.filePath("x/out.bin");
        std::optional<ApiClient::Reply> reply;
        h.api.send(downloadOf(),
                   [&](const ApiClient::Reply& answer) { reply = answer; },
                   {.save_to = target.toStdString()});
        QTRY_VERIFY(reply.has_value());
        QCOMPARE(reply->status.value_or(0), 404);
        QCOMPARE(QByteArray::fromStdString(reply->body), QByteArray(R"({"detail":"missing"})"));
        QVERIFY(!QFile::exists(target));
        QVERIFY(QDir(dir.path()).isEmpty());
    }

    void interruptedDownloadReportsTheConnectionAndKeepsTheExistingFile() {
        ApiHarness h;
        QTemporaryDir dir;
        const QString target = writeFile(dir, "out.bin", "old content");
        h.http.enqueue({.body = noise(64 * 1024), .unsentTail = 1000, .headers = {{"Content-Length", "66536"}}});
        std::optional<ApiClient::Reply> reply;
        h.api.send(downloadOf(),
                   [&](const ApiClient::Reply& answer) { reply = answer; },
                   {.bearer_token = std::nullopt, .save_to = target.toStdString()});
        auto* networkReply = h.api.bulkNetwork()->findChild<QNetworkReply*>();
        QVERIFY(networkReply);
        QSignalSpy received(networkReply, &QIODevice::readyRead);
        QTRY_VERIFY(!received.isEmpty());
        for (auto* socket : h.http.findChildren<QTcpSocket*>()) socket->abort();
        QTRY_VERIFY(reply.has_value());
        const auto failure = api::failure_of(*reply);
        QVERIFY(failure);
        QCOMPARE(failure->code, std::string("connection_failed"));
        QFile file(target);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("old content"));
    }

    void saveToAnUnwritablePlaceFailsAsTransport() {
        ApiHarness h;
        QTemporaryDir dir;
        const QString blocker = writeFile(dir, "file", "x");
        h.http.enqueue({.body = "data"});
        std::optional<ApiClient::Reply> reply;
        h.api.send(downloadOf(),
                   [&](const ApiClient::Reply& answer) { reply = answer; },
                   {.save_to = (blocker + "/out.bin").toStdString()});
        QTRY_VERIFY(reply.has_value());
        QVERIFY(!reply->status.has_value());
        const auto failure = api::failure_of(*reply);
        QVERIFY(failure);
        QCOMPARE(failure->code, std::string("file_write_failed"));
    }

    void abortDuringAnUploadCompletesOnceAsTransportFailure() {
        ApiHarness h;
        QTemporaryDir dir;
        const QString path = writeFile(dir, "big.bin", noise(300 * 1024));
        h.http.enqueue({.hold = true});
        auto transfer = std::make_shared<api::Transfer>();
        int completions = 0;
        std::optional<ApiClient::Reply> reply;
        h.api.send(uploadOf(path),
                   [&](const ApiClient::Reply& answer) {
                       ++completions;
                       reply = answer;
                   },
                   {.transfer = transfer});
        QVERIFY(transfer->abort);
        QTRY_COMPARE(h.http.requests().size(), 1);
        const auto abort = transfer->abort;
        abort();
        abort();
        QTRY_VERIFY(reply.has_value());
        QTest::qWait(50);
        QCOMPARE(completions, 1);
        QVERIFY(!reply->status.has_value());
        abort();
        QTest::qWait(20);
        QCOMPARE(completions, 1);
    }

    void abortDuringADownloadLeavesNoFile() {
        ApiHarness h;
        QTemporaryDir dir;
        h.http.enqueue({.body = noise(64 * 1024), .unsentTail = 1000});
        const QString target = dir.filePath("out.bin");
        auto transfer = std::make_shared<api::Transfer>();
        int completions = 0;
        std::optional<ApiClient::Reply> reply;
        h.api.send(downloadOf(),
                   [&](const ApiClient::Reply& answer) {
                       ++completions;
                       reply = answer;
                   },
                   {.save_to = target.toStdString(), .transfer = transfer});
        QTRY_COMPARE(h.http.requests().size(), 1);
        QTest::qWait(200);
        const auto abort = transfer->abort;
        abort();
        abort();
        QTRY_VERIFY(reply.has_value());
        QTest::qWait(50);
        QCOMPARE(completions, 1);
        QVERIFY(!reply->status.has_value());
        QVERIFY(QDir(dir.path()).isEmpty());
    }

    void abortAfterCompletionDoesNothing() {
        ApiHarness h;
        auto transfer = std::make_shared<api::Transfer>();
        int completions = 0;
        h.api.send(api::Request{.method = api::Method::Get, .path = "/users/me"},
                   [&](const ApiClient::Reply&) { ++completions; },
                   {.transfer = transfer});
        const auto abort = transfer->abort;
        QVERIFY(abort);
        QTRY_COMPARE(completions, 1);
        QVERIFY(!transfer->abort);
        abort();
        QTest::qWait(20);
        QCOMPARE(completions, 1);
    }

    void abortAfterTheClientIsGoneIsHarmless() {
        test_support::HttpFixture http;
        http.enqueue({.hold = true});
        QNetworkAccessManager network;
        auto client = std::make_unique<ApiClient>(&network);
        client->setBaseUrl(http.baseUrl());
        auto transfer = std::make_shared<api::Transfer>();
        client->send(api::Request{.method = api::Method::Get, .path = "/x"},
                     [](const ApiClient::Reply&) {},
                     {.transfer = transfer});
        const auto abort = transfer->abort;
        QTRY_COMPARE(http.requests().size(), 1);
        client.reset();
        abort();
        QTest::qWait(20);
    }

    void bulkTransfersUseDedicatedNetworkManagerWithoutBlockingInteractiveRequests() {
        ApiHarness h;
        QVERIFY(h.api.bulkNetwork() != nullptr);
        QVERIFY(h.api.bulkNetwork() != h.api.network());
        QTemporaryDir dir;
        const QString path = writeFile(dir, "bulk.bin", noise(64 * 1024));
        h.http.setHandler([](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/users/me/avatar")
                return {.hold = true};
            return {.body = "[]"};
        });

        // Saturate bulk pool with 6 held uploads (the HTTP/1.1 per-host limit on a single NAM).
        std::vector<std::shared_ptr<api::Transfer>> transfers;
        for (int i = 0; i < 6; ++i) {
            auto transfer = std::make_shared<api::Transfer>();
            h.api.send(uploadOf(path), [](const ApiClient::Reply&) {}, {.transfer = transfer});
            transfers.push_back(std::move(transfer));
        }
        QTRY_COMPARE(h.http.requests().size(), 6);

        // An interactive REST request still completes immediately on the interactive NAM.
        const auto interactive = sendAndWait(h, encode(handlers::ServersList{}));
        QVERIFY(interactive.has_value());
        QCOMPARE(interactive->status.value_or(0), 200);

        for (const auto& transfer : transfers) {
            if (transfer->abort)
                transfer->abort();
        }
    }
};

QTEST_GUILESS_MAIN(TestApiClient)
#include "test_api_client.moc"
