#include "app/AppConfig.h"
#include "app/AppearanceSettings.h"
#include "app/Application.h"
#include "app/UiResponsivenessMonitor.h"
#include "data/Directory.h"
#include "data/Messages.h"
#include "driscord/version.hpp"
#include "media/CaptureTargets.h"
#include "media/LocalMedia.h"
#include "media/Soundboard.h"
#include "session/Session.h"
#include "spaces/SpaceEditSession.h"
#include "spaces/SpacesScene.h"
#include "support/auth_harness.h"
#include "support/http_fixture.h"
#include "support/session_storage.h"
#include "testing/TestControlServer.h"

#include <QColor>
#include <QCoreApplication>
#include <QEventLoop>
#include <QGuiApplication>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTest>
#include <QTimer>

#include <chrono>
#include <memory>
#include <vector>

namespace {
    struct HttpReply {
        int status = 0;
        QHash<QByteArray, QByteArray> headers;
        QByteArray body;

        QJsonObject json() const {
            const QJsonDocument doc = QJsonDocument::fromJson(body);
            return doc.isObject() ? doc.object() : QJsonObject{};
        }
    };

    HttpReply sendHttpRequest(quint16 port,
                              const QByteArray& method,
                              const QByteArray& path,
                              const QByteArray& body = {},
                              const QByteArray& authHeader = {}) {
        QTcpSocket socket;
        QEventLoop loop;
        QByteArray raw;
        bool connected = false;

        QObject::connect(&socket, &QTcpSocket::connected, &loop, [&] {
            connected = true;
            QByteArray request;
            request.append(method);
            request.append(' ');
            request.append(path);
            request.append(" HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n");
            if (!authHeader.isEmpty()) {
                request.append("Authorization: ");
                request.append(authHeader);
                request.append("\r\n");
            }
            if (!body.isEmpty()) {
                request.append("Content-Type: application/json\r\nContent-Length: ");
                request.append(QByteArray::number(body.size()));
                request.append("\r\n");
            }
            request.append("\r\n");
            request.append(body);
            socket.write(request);
            socket.flush();
        });
        QObject::connect(&socket, &QTcpSocket::readyRead, &loop, [&] { raw.append(socket.readAll()); });
        QObject::connect(&socket, &QTcpSocket::disconnected, &loop, &QEventLoop::quit);
        QObject::connect(&socket, &QAbstractSocket::errorOccurred, &loop, [&](QAbstractSocket::SocketError error) {
            if (error == QAbstractSocket::RemoteHostClosedError)
                raw.append(socket.readAll());
            loop.quit();
        });

        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(5000);

        socket.connectToHost(QHostAddress::LocalHost, port);
        loop.exec();
        raw.append(socket.readAll());

        HttpReply reply;
        if (!connected)
            return reply;

        const qsizetype headerEnd = raw.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return reply;

        const QList<QByteArray> lines = raw.left(headerEnd).split('\n');
        if (!lines.isEmpty()) {
            const QList<QByteArray> statusParts = lines.first().trimmed().split(' ');
            if (statusParts.size() >= 2)
                reply.status = statusParts.at(1).toInt();
        }
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i).trimmed();
            const qsizetype colon = line.indexOf(':');
            if (colon > 0)
                reply.headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
        }
        reply.body = raw.mid(headerEnd + 4);
        return reply;
    }

    HttpReply sendRawHttp(quint16 port, const QByteArray& rawRequest) {
        QTcpSocket socket;
        QEventLoop loop;
        QByteArray raw;
        bool connected = false;

        QObject::connect(&socket, &QTcpSocket::connected, &loop, [&] {
            connected = true;
            socket.write(rawRequest);
            socket.flush();
        });
        QObject::connect(&socket, &QTcpSocket::readyRead, &loop, [&] { raw.append(socket.readAll()); });
        QObject::connect(&socket, &QTcpSocket::disconnected, &loop, &QEventLoop::quit);
        QObject::connect(&socket, &QAbstractSocket::errorOccurred, &loop, [&](QAbstractSocket::SocketError error) {
            if (error == QAbstractSocket::RemoteHostClosedError)
                raw.append(socket.readAll());
            loop.quit();
        });

        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(5000);

        socket.connectToHost(QHostAddress::LocalHost, port);
        loop.exec();
        raw.append(socket.readAll());

        HttpReply reply;
        if (!connected)
            return reply;

        const qsizetype headerEnd = raw.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return reply;

        const QList<QByteArray> lines = raw.left(headerEnd).split('\n');
        if (!lines.isEmpty()) {
            const QList<QByteArray> statusParts = lines.first().trimmed().split(' ');
            if (statusParts.size() >= 2)
                reply.status = statusParts.at(1).toInt();
        }
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i).trimmed();
            const qsizetype colon = line.indexOf(':');
            if (colon > 0)
                reply.headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
        }
        reply.body = raw.mid(headerEnd + 4);
        return reply;
    }

    struct ScriptedApi {
        ScriptedApi() {
            http.setHandler([this](const test_support::HttpRequest& request) { return respond(request); });
        }

        test_support::HttpResponse respond(const test_support::HttpRequest& request) {
            requests.push_back(request);
            if (request.path == "/auth/refresh")
                return {.status = 401, .body = R"({"detail":"expired"})"};
            if (request.path == "/auth/login")
                return test_support::tokenResponse(QStringLiteral("acc-test"), QStringLiteral("ref-test"), 42);
            if (request.path == "/auth/logout")
                return {.status = 204, .body = ""};
            if (request.path == "/users/42")
                return test_support::accountResponse(42, QStringLiteral("alice"));
            if (request.path == "/servers")
                return {
                    .body =
                        R"([{"id":7,"name":"tst","role":"owner","owner_id":42,"avatar_url":"","version":1},{"id":8,"name":"other","role":"owner","owner_id":42,"avatar_url":"","version":1}])",
                };
            if (request.path == "/servers/7")
                return {
                    .body =
                        R"({"id":7,"name":"tst","description":"","role":"owner","owner_id":42,"avatar_url":"","version":1,"created_at":"2026-12-20T00:00:00Z","channels":[{"id":11,"name":"general","kind":"voice","position":0},{"id":12,"name":"chat","kind":"text","position":1},{"id":13,"name":"office","kind":"space","position":2}],"members":[]})",
                };
            if (request.method == "POST" && request.path == "/servers/7/channels/12/messages/history") {
                QByteArray messagesJson = "[";
                for (int id = 225; id >= 201; --id) {
                    if (id < 225)
                        messagesJson.append(',');
                    messagesJson.append(
                        QStringLiteral(
                            R"({"id":%1,"author_id":42,"content":"msg-%1","created_at":"2026-12-20T10:00:00Z","attachments":[],"server_id":7,"channel_id":12})")
                            .arg(id)
                            .toUtf8());
                }
                messagesJson.append(
                    R"(,{"id":101,"author_id":42,"content":"initial msg","created_at":"2026-12-20T09:59:00Z","attachments":[],"server_id":7,"channel_id":12})");
                messagesJson.append(
                    R"(,{"id":100,"author_id":99,"content":"other author msg","created_at":"2026-12-20T09:58:00Z","attachments":[],"server_id":7,"channel_id":12})");
                messagesJson.append("]");
                return {.body = R"({"messages":)" + messagesJson + R"(,"has_more":false})"};
            }
            if (request.method == "POST" && request.path == "/servers/7/channels/12/messages/browse")
                return {.body = R"({"messages":[],"has_more":false})"};
            if (request.method == "POST" && request.path == "/servers/7/channels/12/messages") {
                if (failNextMessageSend) {
                    failNextMessageSend = false;
                    return {.status = 500, .body = R"({"error":"backend_send_error"})"};
                }
                return {
                    .body =
                        R"({"id":300,"author_id":42,"content":"sent-via-rpc","created_at":"2026-12-20T10:01:00Z","attachments":[],"server_id":7,"channel_id":12})",
                };
            }
            if (request.method == "PATCH" && request.path == "/servers/7/channels/12/messages/101")
                return {
                    .body =
                        R"({"id":101,"author_id":42,"content":"edited-via-rpc","created_at":"2026-12-20T09:59:00Z","edited_at":"2026-12-20T10:02:00Z","attachments":[],"server_id":7,"channel_id":12})",
                };
            if (request.method == "DELETE" && request.path == "/servers/7/channels/12/messages/101")
                return {.status = 204, .body = ""};
            if (request.method == "PATCH" && request.path == "/servers/7/channels/12/messages/201")
                return {
                    .body =
                        R"({"id":201,"author_id":42,"content":"edited-by-id","created_at":"2026-12-20T10:00:00Z","edited_at":"2026-12-20T10:02:00Z","attachments":[],"server_id":7,"channel_id":12})",
                };
            if (request.method == "DELETE" && request.path == "/servers/7/channels/12/messages/201")
                return {.status = 204, .body = ""};
            if (request.method == "POST" && request.path == "/servers/7/invites/configured") {
                const QByteArray code = inviteCreateBodies.empty() ? "aB3dE6gH" : "cD4eF7gH";
                inviteCreateBodies.push_back(request.body);
                const QByteArray item =
                    R"({"code":")" + code +
                    R"(","creator_id":42,"created_at":"2026-12-20T10:00:00Z","expires_at":null,"max_uses":null,"target_channel_id":null,"usage_count_since":"2026-12-20T10:00:00Z","uses_count":"0","status":"active"})";
                createdInvites.push_back(item);
                return {.status = 201, .body = item};
            }
            if (request.method == "GET" &&
                (request.path == "/servers/7/invites/details" || request.path == "/servers/7/invites/own/details")) {
                QByteArray items = "[";
                for (std::size_t i = 0; i < createdInvites.size(); ++i) {
                    if (i > 0)
                        items.append(',');
                    items.append(createdInvites[i]);
                }
                items.append(']');
                return {
                    .body = R"({"server_time":"2026-12-20T10:00:00.000Z","items":)" + items + "}",
                };
            }
            if (request.method == "POST" &&
                (request.path == "/invites/aB3dE6gH/accept" || request.path == "/invites/aB3dE6gH/accept-context"))
                return {
                    .body =
                        R"({"server":{"id":7,"name":"tst","description":"","role":"owner","owner_id":42,"avatar_url":"","version":1,"created_at":"2026-12-20T00:00:00Z","channels":[{"id":11,"name":"general","kind":"voice","position":0},{"id":12,"name":"chat","kind":"text","position":1},{"id":13,"name":"office","kind":"space","position":2}],"members":[]},"target_channel_id":null})",
                };
            return {.body = "[]"};
        }

        bool sawRequest(const QByteArray& method, const QByteArray& path) const {
            return std::ranges::any_of(requests, [&](const test_support::HttpRequest& req) {
                return req.method == method && req.path == path;
            });
        }

        int countRequests(const QByteArray& method, const QByteArray& path) const {
            return static_cast<int>(std::ranges::count_if(requests, [&](const test_support::HttpRequest& req) {
                return req.method == method && req.path == path;
            }));
        }

        test_support::HttpFixture http;
        std::vector<test_support::HttpRequest> requests;
        std::vector<QByteArray> inviteCreateBodies;
        std::vector<QByteArray> createdInvites;
        bool failNextMessageSend = false;
    };
} // namespace

class TestTestControl final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("driscord-test"));
        QCoreApplication::setApplicationName(QStringLiteral("test-control-test"));
        if (QGuiApplication::platformName() == QLatin1StringView("offscreen"))
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    }

    void init() {
        QSettings().setValue(QStringLiteral("interface/language"), QStringLiteral("en"));
        session_storage::clear();
    }

    void parsePortValidatesRange() {
        QVERIFY(!TestControlServer::parsePort(QString()).has_value());
        QVERIFY(!TestControlServer::parsePort(QStringLiteral("0")).has_value());
        QVERIFY(!TestControlServer::parsePort(QStringLiteral("-1")).has_value());
        QVERIFY(!TestControlServer::parsePort(QStringLiteral("65536")).has_value());
        QVERIFY(!TestControlServer::parsePort(QStringLiteral("abc")).has_value());
        QCOMPARE(TestControlServer::parsePort(QStringLiteral("1")).value(), quint16{1});
        QCOMPARE(TestControlServer::parsePort(QStringLiteral("19876")).value(), quint16{19876});
        QCOMPARE(TestControlServer::parsePort(QStringLiteral("65535")).value(), quint16{65535});
    }

    void bindsStrictlyToLoopbackAndEnforcesTokenOnAllEndpoints() {
        TestControlServer server(nullptr, nullptr);
        const auto bound = server.start(0, QStringLiteral("super-secret-token"));
        QVERIFY(bound.has_value());
        QVERIFY(server.isListening());
        QCOMPARE(server.serverAddress(), QHostAddress::LocalHost);

        struct Endpoint {
            QByteArray method;
            QByteArray path;
            QByteArray body;
        };

        const QList<Endpoint> endpoints = {
            {"GET", "/health", {}},
            {"GET", "/state", {}},
            {"GET", "/ui/tree", {}},
            {"GET", "/ui/screenshot", {}},
            {"GET", "/stats/media", {}},
            {"GET", "/stats/ui", {}},
            {"POST", "/stats/ui/reset", "{}"},
            {"POST", "/ui/click", "{}"},
            {"POST", "/ui/type", "{}"},
            {"POST", "/action/login", "{}"},
            {"POST", "/action/logout", "{}"},
            {"POST", "/action/select-server", "{}"},
            {"POST", "/action/create-server", "{}"},
            {"POST", "/action/join-voice", "{}"},
            {"POST", "/action/leave-voice", "{}"},
            {"POST", "/action/set-voice", "{}"},
            {"POST", "/action/play-soundboard", "{}"},
            {"POST", "/action/start-stream", "{}"},
            {"POST", "/action/stop-stream", "{}"},
            {"POST", "/action/watch-stream", "{}"},
            {"POST", "/action/set-camera", "{}"},
            {"POST", "/action/send-message", "{}"},
            {"POST", "/action/edit-message", "{}"},
            {"POST", "/action/delete-message", "{}"},
            {"POST", "/action/create-invite", "{}"},
            {"POST", "/action/join-invite", "{}"},
            {"POST", "/action/open-space", "{}"},
            {"POST", "/action/space-move", "{}"},
            {"POST", "/action/open-activity", "{}"},
            {"POST", "/action/set-appearance", "{}"},
        };

        for (const auto& ep : endpoints) {
            const auto missing = sendHttpRequest(*bound, ep.method, ep.path, ep.body);
            QCOMPARE(missing.status, 401);
            QCOMPARE(missing.json().value(QStringLiteral("ok")).toBool(), false);
            QCOMPARE(missing.json().value(QStringLiteral("error")).toString(), QStringLiteral("unauthorized"));

            const auto wrong = sendHttpRequest(*bound, ep.method, ep.path, ep.body, "Bearer wrong-token");
            QCOMPARE(wrong.status, 401);

            const auto prefixMismatch =
                sendHttpRequest(*bound, ep.method, ep.path, ep.body, "Basic super-secret-token");
            QCOMPARE(prefixMismatch.status, 401);

            const auto nearMatch = sendHttpRequest(*bound, ep.method, ep.path, ep.body, "Bearer super-secret-toke");
            QCOMPARE(nearMatch.status, 401);

            const auto authorized = sendHttpRequest(*bound, ep.method, ep.path, ep.body, "Bearer super-secret-token");
            QVERIFY2(authorized.status != 401 && authorized.status != 0,
                     qPrintable(QStringLiteral("endpoint %1 returned %2")
                                    .arg(QString::fromLatin1(ep.path))
                                    .arg(authorized.status)));
        }

        const auto ok = sendHttpRequest(*bound, "GET", "/health", {}, "Bearer super-secret-token");
        QCOMPARE(ok.status, 200);
        const QJsonObject body = ok.json();
        QCOMPARE(body.value(QStringLiteral("ok")).toBool(), true);
        QCOMPARE(body.value(QStringLiteral("version")).toString(), QString::fromLatin1(driscord::kVersion));
        QCOMPARE(body.value(QStringLiteral("pid")).toVariant().toLongLong(), QCoreApplication::applicationPid());
    }

    void enforcesHeaderBodyLimitsAndMalformedJson() {
        TestControlServer server(nullptr, nullptr);
        const auto bound = server.start(0);
        QVERIFY(bound.has_value());

        const QByteArray oversizedHeaderNoTerm =
            "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Pad: " + QByteArray(17 * 1024, 'a');
        const auto hdrReply1 = sendRawHttp(*bound, oversizedHeaderNoTerm);
        QCOMPARE(hdrReply1.status, 413);
        QCOMPARE(hdrReply1.json().value(QStringLiteral("error")).toString(), QStringLiteral("headers_too_large"));

        const QByteArray oversizedHeaderWithTerm =
            "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Pad: " + QByteArray(17 * 1024, 'b') + "\r\n\r\n";
        const auto hdrReply2 = sendRawHttp(*bound, oversizedHeaderWithTerm);
        QCOMPARE(hdrReply2.status, 413);
        QCOMPARE(hdrReply2.json().value(QStringLiteral("error")).toString(), QStringLiteral("headers_too_large"));

        const QByteArray oversizedBody =
            "POST /action/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 1048577\r\n\r\n";
        const auto bodyReply = sendRawHttp(*bound, oversizedBody);
        QCOMPARE(bodyReply.status, 413);
        QCOMPARE(bodyReply.json().value(QStringLiteral("error")).toString(), QStringLiteral("invalid_content_length"));

        const QByteArray negativeLen = "POST /action/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: -5\r\n\r\n";
        const auto negReply = sendRawHttp(*bound, negativeLen);
        QCOMPARE(negReply.status, 400);
        QCOMPARE(negReply.json().value(QStringLiteral("error")).toString(), QStringLiteral("invalid_content_length"));

        const QByteArray badLen = "POST /action/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: abc\r\n\r\n";
        const auto badLenReply = sendRawHttp(*bound, badLen);
        QCOMPARE(badLenReply.status, 400);
        QCOMPARE(badLenReply.json().value(QStringLiteral("error")).toString(),
                 QStringLiteral("invalid_content_length"));

        const auto badJson = sendHttpRequest(*bound, "POST", "/action/login", "{not valid json");
        QCOMPARE(badJson.status, 400);
        QCOMPARE(badJson.json().value(QStringLiteral("error")).toString(), QStringLiteral("invalid_json"));

        const auto arrayJson = sendHttpRequest(*bound, "POST", "/action/login", "[1, 2, 3]");
        QCOMPARE(arrayJson.status, 400);
        QCOMPARE(arrayJson.json().value(QStringLiteral("error")).toString(), QStringLiteral("invalid_json"));

        const auto wrongMethodGet = sendHttpRequest(*bound, "POST", "/health", "{}");
        QCOMPARE(wrongMethodGet.status, 405);
        QCOMPARE(wrongMethodGet.json().value(QStringLiteral("error")).toString(), QStringLiteral("method_not_allowed"));

        const auto wrongMethodPost = sendHttpRequest(*bound, "GET", "/action/login");
        QCOMPARE(wrongMethodPost.status, 405);
        QCOMPARE(wrongMethodPost.json().value(QStringLiteral("error")).toString(),
                 QStringLiteral("method_not_allowed"));

        const auto notFound = sendHttpRequest(*bound, "GET", "/does-not-exist");
        QCOMPARE(notFound.status, 404);
        QCOMPARE(notFound.json().value(QStringLiteral("error")).toString(), QStringLiteral("not_found"));
    }

    void redactsPasswordFieldsInUiTreeClickAndScreenshot() {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            R"qml(
            import QtQuick
            Window {
                id: win
                width: 320
                height: 240
                visible: true
                color: "#ffffff"
                TextInput {
                    objectName: "userInput"
                    x: 10
                    y: 10
                    width: 140
                    height: 24
                    color: "#000000"
                    text: "alice"
                }
                Rectangle {
                    x: 10
                    y: 50
                    width: 160
                    height: 36
                    color: "#ff0000"
                    TextInput {
                        objectName: "passInput"
                        anchors.fill: parent
                        echoMode: TextInput.Password
                        color: "#00ff00"
                        text: "TopSecretPass!99"
                    }
                }
                Rectangle {
                    x: 10
                    y: 100
                    width: 160
                    height: 36
                    color: "#0000ff"
                    TextInput {
                        objectName: "editEchoInput"
                        anchors.fill: parent
                        echoMode: TextInput.PasswordEchoOnEdit
                        color: "#ffff00"
                        text: "AnotherSecret42"
                    }
                }
                TextInput {
                    objectName: "emptyPassInput"
                    x: 10
                    y: 150
                    width: 120
                    height: 24
                    echoMode: TextInput.Password
                    text: ""
                }
                Rectangle {
                    x: 190
                    y: 10
                    width: 110
                    height: 30
                    color: "#00ff00"
                    TextInput {
                        objectName: "sensitiveHintInput"
                        anchors.fill: parent
                        echoMode: TextInput.Normal
                        inputMethodHints: Qt.ImhSensitiveData
                        text: "HintSecret77"
                    }
                }
                Item {
                    x: 200
                    y: 100
                    width: 60
                    height: 30
                    scale: 1.5
                    transformOrigin: Item.TopLeft
                    Rectangle {
                        anchors.fill: parent
                        color: "#ff8800"
                        TextInput {
                            objectName: "scaledPassInput"
                            anchors.fill: parent
                            echoMode: TextInput.Password
                            text: "ScaledSecret88"
                        }
                    }
                }
                Item {
                    x: 10
                    y: 190
                    width: 40
                    height: 30
                    clip: true
                    Rectangle {
                        width: 120
                        height: 30
                        color: "#ff00ff"
                        TextInput {
                            objectName: "clippedPassInput"
                            anchors.fill: parent
                            echoMode: TextInput.Password
                            text: "ClippedSecret"
                        }
                    }
                }
            }
            )qml",
            QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QQuickWindow> window(qobject_cast<QQuickWindow*>(component.create()));
        QVERIFY(window != nullptr);
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));

        TestControlServer server(nullptr, window.get());
        const auto port = server.start(0);
        QVERIFY(port.has_value());

        const auto treeReply = sendHttpRequest(*port, "GET", "/ui/tree");
        QCOMPARE(treeReply.status, 200);
        QVERIFY(!treeReply.body.contains("TopSecretPass!99"));
        QVERIFY(!treeReply.body.contains("AnotherSecret42"));
        QVERIFY(!treeReply.body.contains("ClippedSecret"));
        QVERIFY(!treeReply.body.contains("HintSecret77"));
        QVERIFY(!treeReply.body.contains("ScaledSecret88"));

        bool sawUser = false;
        bool sawPass = false;
        bool sawEditEcho = false;
        bool sawEmptyPass = false;
        bool sawSensitiveHint = false;
        for (const QJsonValue& value : treeReply.json().value(QStringLiteral("items")).toArray()) {
            const QJsonObject item = value.toObject();
            const QString name = item.value(QStringLiteral("objectName")).toString();
            if (name == QLatin1StringView("userInput")) {
                sawUser = true;
                QCOMPARE(item.value(QStringLiteral("text")).toString(), QStringLiteral("alice"));
                QCOMPARE(item.value(QStringLiteral("redacted")).toBool(), false);
                QCOMPARE(item.value(QStringLiteral("hasText")).toBool(), true);
            } else if (name == QLatin1StringView("passInput")) {
                sawPass = true;
                QCOMPARE(item.value(QStringLiteral("text")).toString(), QStringLiteral("[REDACTED]"));
                QCOMPARE(item.value(QStringLiteral("redacted")).toBool(), true);
                QCOMPARE(item.value(QStringLiteral("hasText")).toBool(), true);
            } else if (name == QLatin1StringView("editEchoInput")) {
                sawEditEcho = true;
                QCOMPARE(item.value(QStringLiteral("text")).toString(), QStringLiteral("[REDACTED]"));
                QCOMPARE(item.value(QStringLiteral("redacted")).toBool(), true);
                QCOMPARE(item.value(QStringLiteral("hasText")).toBool(), true);
            } else if (name == QLatin1StringView("emptyPassInput")) {
                sawEmptyPass = true;
                QCOMPARE(item.value(QStringLiteral("text")).toString(), QString());
                QCOMPARE(item.value(QStringLiteral("redacted")).toBool(), true);
                QCOMPARE(item.value(QStringLiteral("hasText")).toBool(), false);
            } else if (name == QLatin1StringView("sensitiveHintInput")) {
                sawSensitiveHint = true;
                QCOMPARE(item.value(QStringLiteral("text")).toString(), QStringLiteral("[REDACTED]"));
                QCOMPARE(item.value(QStringLiteral("redacted")).toBool(), true);
                QCOMPARE(item.value(QStringLiteral("hasText")).toBool(), true);
            }
        }
        QVERIFY(sawUser);
        QVERIFY(sawPass);
        QVERIFY(sawEditEcho);
        QVERIFY(sawEmptyPass);
        QVERIFY(sawSensitiveHint);

        const auto clickProbe = sendHttpRequest(*port, "POST", "/ui/click", R"({"text":"TopSecretPass!99"})");
        QCOMPARE(clickProbe.status, 404);
        const auto clickHintProbe = sendHttpRequest(*port, "POST", "/ui/click", R"({"text":"HintSecret77"})");
        QCOMPARE(clickHintProbe.status, 404);

        const auto shotReply = sendHttpRequest(*port, "GET", "/ui/screenshot");
        QCOMPARE(shotReply.status, 200);
        QImage image;
        QVERIFY(image.loadFromData(shotReply.body, "PNG"));
        QVERIFY(!image.isNull());

        const qreal scaleX = static_cast<qreal>(image.width()) / static_cast<qreal>(window->width());
        const qreal scaleY = static_cast<qreal>(image.height()) / static_cast<qreal>(window->height());
        const QColor expectedMask(0x1e, 0x1f, 0x22);

        const auto checkMaskedRect = [&](int x, int y, int w, int h) {
            const int x0 = static_cast<int>(x * scaleX) + 1;
            const int y0 = static_cast<int>(y * scaleY) + 1;
            const int x1 = static_cast<int>((x + w) * scaleX) - 1;
            const int y1 = static_cast<int>((y + h) * scaleY) - 1;
            for (int py = y0; py < y1; ++py) {
                for (int px = x0; px < x1; ++px) {
                    QCOMPARE(image.pixelColor(px, py).rgb(), expectedMask.rgb());
                }
            }
        };

        checkMaskedRect(10, 50, 160, 36);
        checkMaskedRect(10, 100, 160, 36);
        checkMaskedRect(10, 190, 40, 30);
        checkMaskedRect(190, 10, 110, 30);
        checkMaskedRect(200, 100, 90, 45);

        const QColor bgOutside = image.pixelColor(static_cast<int>(250 * scaleX), static_cast<int>(60 * scaleY));
        QCOMPARE(bgOutside.rgb(), QColor(0xff, 0xff, 0xff).rgb());

        const QColor outsideClip = image.pixelColor(static_cast<int>(80 * scaleX), static_cast<int>(205 * scaleY));
        QCOMPARE(outsideClip.rgb(), QColor(0xff, 0xff, 0xff).rgb());
    }

    void cleanTeardownDuringPendingCaptureRefresh() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Application::Screen::Login);

        auto server = std::make_unique<TestControlServer>(&app, nullptr);
        int refreshStarted = 0;
        server->setCaptureRefreshRunnerForTest([&] { ++refreshStarted; });
        const auto port = server->start(0);
        QVERIFY(port.has_value());

        const QByteArray body = R"({"refresh":true,"source":"screen:0"})";
        const QByteArray req = "POST /action/start-stream HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " +
                               QByteArray::number(body.size()) + "\r\n\r\n" + body;

        QTcpSocket client1;
        client1.connectToHost(QHostAddress::LocalHost, *port);
        QVERIFY(client1.waitForConnected(2000));
        client1.write(req);
        client1.flush();
        QTRY_COMPARE(refreshStarted, 1);
        QCOMPARE(server->pendingAsyncCount(), 1);
        QCOMPARE(client1.bytesAvailable(), qint64{0});

        server->stop();
        QCOMPARE(server->pendingAsyncCount(), 0);
        QCoreApplication::processEvents();
        emit app.media()->captureTargets()->listed();
        QCoreApplication::processEvents();
        QVERIFY(!server->isListening());
        QVERIFY(!app.media()->sharing());
        QCOMPARE(client1.bytesAvailable(), qint64{0});

        const auto port2 = server->start(0);
        QVERIFY(port2.has_value());
        QTcpSocket client2;
        client2.connectToHost(QHostAddress::LocalHost, *port2);
        QVERIFY(client2.waitForConnected(2000));
        client2.write(req);
        client2.flush();
        QTRY_COMPARE(refreshStarted, 2);
        QCOMPARE(server->pendingAsyncCount(), 1);
        QCOMPARE(client2.bytesAvailable(), qint64{0});

        server.reset();
        QCoreApplication::processEvents();
        emit app.media()->captureTargets()->listed();
        QCoreApplication::processEvents();
        QVERIFY(!app.media()->sharing());
        QCOMPARE(client2.bytesAvailable(), qint64{0});

        app.shutdown();
    }

    void uiTreeClickTypeAndScreenshotWorkOnQuickWindow() {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            R"qml(
            import QtQuick
            Window {
                id: win
                width: 320
                height: 240
                visible: true
                color: "#222428"
                property int clicks: 0
                Rectangle {
                    objectName: "actionBtn"
                    x: 20
                    y: 20
                    width: 120
                    height: 40
                    color: "#5865f2"
                    property string text: "Click Me"
                    MouseArea {
                        anchors.fill: parent
                        onClicked: win.clicks += 1
                    }
                }
                TextInput {
                    objectName: "nameInput"
                    x: 20
                    y: 80
                    width: 200
                    height: 30
                    text: ""
                }
                Rectangle {
                    objectName: "hiddenItem"
                    visible: false
                    width: 50
                    height: 50
                }
            }
            )qml",
            QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QQuickWindow> window(qobject_cast<QQuickWindow*>(component.create()));
        QVERIFY(window != nullptr);
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));

        TestControlServer server(nullptr, window.get());
        const auto port = server.start(0);
        QVERIFY(port.has_value());

        const auto treeReply = sendHttpRequest(*port, "GET", "/ui/tree");
        QCOMPARE(treeReply.status, 200);
        const QJsonObject tree = treeReply.json();
        QCOMPARE(tree.value(QStringLiteral("ok")).toBool(), true);
        const QJsonArray items = tree.value(QStringLiteral("items")).toArray();

        bool sawButton = false;
        bool sawInput = false;
        bool sawHidden = false;
        for (const QJsonValue& value : items) {
            const QJsonObject item = value.toObject();
            const QString name = item.value(QStringLiteral("objectName")).toString();
            if (name == QLatin1StringView("actionBtn")) {
                sawButton = true;
                QCOMPARE(item.value(QStringLiteral("text")).toString(), QStringLiteral("Click Me"));
                QCOMPARE(item.value(QStringLiteral("w")).toDouble(), 120.0);
                QCOMPARE(item.value(QStringLiteral("h")).toDouble(), 40.0);
                QCOMPARE(item.value(QStringLiteral("visible")).toBool(), true);
                QCOMPARE(item.value(QStringLiteral("enabled")).toBool(), true);
            } else if (name == QLatin1StringView("nameInput")) {
                sawInput = true;
            } else if (name == QLatin1StringView("hiddenItem")) {
                sawHidden = true;
            }
        }
        QVERIFY(sawButton);
        QVERIFY(sawInput);
        QVERIFY(!sawHidden);

        const auto clickByName = sendHttpRequest(*port, "POST", "/ui/click", R"({"objectName":"actionBtn"})");
        QCOMPARE(clickByName.status, 200);
        QCOMPARE(clickByName.json().value(QStringLiteral("ok")).toBool(), true);
        QCOMPARE(window->property("clicks").toInt(), 1);

        const auto clickByText = sendHttpRequest(*port, "POST", "/ui/click", R"({"text":"Click Me"})");
        QCOMPARE(clickByText.status, 200);
        QCOMPARE(window->property("clicks").toInt(), 2);

        const auto clickMissing = sendHttpRequest(*port, "POST", "/ui/click", R"({"objectName":"doesNotExist"})");
        QCOMPARE(clickMissing.status, 404);

        const auto typeReply =
            sendHttpRequest(*port, "POST", "/ui/type", R"({"objectName":"nameInput","text":"hello-rpc"})");
        QCOMPARE(typeReply.status, 200);
        auto* input = window->findChild<QQuickItem*>(QStringLiteral("nameInput"));
        QVERIFY(input != nullptr);
        QCOMPARE(input->property("text").toString(), QStringLiteral("hello-rpc"));

        const auto shotReply = sendHttpRequest(*port, "GET", "/ui/screenshot");
        QCOMPARE(shotReply.status, 200);
        QCOMPARE(shotReply.headers.value(QByteArrayLiteral("content-type")), QByteArrayLiteral("image/png"));
        QVERIFY(shotReply.body.startsWith(QByteArrayLiteral("\x89PNG\r\n\x1a\n")));
        QImage image;
        QVERIFY(image.loadFromData(shotReply.body, "PNG"));
        QCOMPARE(image.size(), QSize(320, 240));
    }

    void stateStatsAndActionsIntegrateWithApplication() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Application::Screen::Login);

        TestControlServer server(&app, nullptr);
        const auto port = server.start(0);
        QVERIFY(port.has_value());

        const auto healthReply = sendHttpRequest(*port, "GET", "/health");
        QCOMPARE(healthReply.status, 200);
        QCOMPARE(healthReply.json().value(QStringLiteral("apiUrl")).toString(), api.http.baseUrl());

        const auto initialState = sendHttpRequest(*port, "GET", "/state");
        QCOMPARE(initialState.status, 200);
        const QJsonObject stateBefore = initialState.json();
        QCOMPARE(stateBefore.value(QStringLiteral("ok")).toBool(), true);
        QCOMPARE(stateBefore.value(QStringLiteral("authenticated")).toBool(), false);
        QCOMPARE(stateBefore.value(QStringLiteral("screen")).toString(), QStringLiteral("Login"));
        QCOMPARE(stateBefore.value(QStringLiteral("inVoice")).toBool(), false);
        QCOMPARE(stateBefore.value(QStringLiteral("callState")).toString(), QStringLiteral("Idle"));

        const auto loginReply =
            sendHttpRequest(*port, "POST", "/action/login", R"({"username":"alice","password":"secret"})");
        QCOMPARE(loginReply.status, 200);
        QCOMPARE(loginReply.json().value(QStringLiteral("ok")).toBool(), true);

        QTRY_COMPARE(app.screen(), Application::Screen::Main);
        QTRY_VERIFY(app.session() != nullptr && !app.session()->directory()->serverIds().empty());

        const auto selectReply = sendHttpRequest(*port, "POST", "/action/select-server", R"({"name":"tst"})");
        QCOMPARE(selectReply.status, 200);
        QCOMPARE(selectReply.json().value(QStringLiteral("serverId")).toInt(), 7);

        const auto loggedInState = sendHttpRequest(*port, "GET", "/state");
        QCOMPARE(loggedInState.status, 200);
        const QJsonObject stateAfter = loggedInState.json();
        QCOMPARE(stateAfter.value(QStringLiteral("authenticated")).toBool(), true);
        QCOMPARE(stateAfter.value(QStringLiteral("username")).toString(), QStringLiteral("alice"));
        QCOMPARE(stateAfter.value(QStringLiteral("serverId")).toInt(), 7);
        QCOMPARE(stateAfter.value(QStringLiteral("serverName")).toString(), QStringLiteral("tst"));
        QCOMPARE(stateAfter.value(QStringLiteral("streaming")).toBool(), false);
        QCOMPARE(stateAfter.value(QStringLiteral("cameraEnabled")).toBool(), false);

        const auto statsReply = sendHttpRequest(*port, "GET", "/stats/media");
        QCOMPARE(statsReply.status, 200);
        const QJsonObject stats = statsReply.json();
        QCOMPARE(stats.value(QStringLiteral("ok")).toBool(), true);
        QVERIFY(stats.value(QStringLiteral("rssBytes")).toVariant().toLongLong() > 0);
        QVERIFY(stats.value(QStringLiteral("rssMb")).toDouble() > 0.0);
        QVERIFY(stats.contains(QStringLiteral("fps")));
        QVERIFY(stats.contains(QStringLiteral("framesEncoded")));
        QVERIFY(stats.contains(QStringLiteral("framesSent")));
        QVERIFY(stats.contains(QStringLiteral("framesDropped")));
        QVERIFY(stats.contains(QStringLiteral("encodeMs")));
        QVERIFY(stats.contains(QStringLiteral("bitrateKbps")));
        QVERIFY(stats.contains(QStringLiteral("encoderImplementation")));
        QVERIFY(stats.contains(QStringLiteral("qualityLimitationReason")));
        QVERIFY(stats.value(QStringLiteral("remoteStreams")).isArray());

        server.stop();
        app.shutdown();
    }

    void newActionEndpointsIntegrateWithApplication() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Application::Screen::Login);

        TestControlServer server(&app, nullptr);
        const auto port = server.start(0);
        QVERIFY(port.has_value());

        // Pre-login preconditions
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/logout", "{}").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/edit-message", R"({"messageId":101,"text":"hi"})").status,
                 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/delete-message", R"({"messageId":101})").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/create-invite", "{}").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/join-invite", R"({"code":"aB3dE6gH"})").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/open-space", R"({"channel":"office"})").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"x":1,"y":2})").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/open-activity", "{}").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/play-soundboard", R"({"soundId":1})").status, 409);

        // Appearance endpoint works before and after login
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-appearance", "{}").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-appearance", R"({"theme":"INVALID THEME"})").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-appearance", R"({"uiScale":3.0})").status, 400);
        const auto appSetReply = sendHttpRequest(*port,
                                                 "POST",
                                                 "/action/set-appearance",
                                                 "{\"theme\":\"light\",\"accent\":\"#336699\",\"uiScale\":1.25,"
                                                 "\"reducedMotion\":true,\"compactLayout\":true,"
                                                 "\"chatTextScale\":1.1}");
        QCOMPARE(appSetReply.status, 200);
        const QJsonObject appSetJson = appSetReply.json();
        QCOMPARE(appSetJson.value(QStringLiteral("ok")).toBool(), true);
        QCOMPARE(appSetJson.value(QStringLiteral("palette")).toString(), QStringLiteral("light"));
        QCOMPARE(appSetJson.value(QStringLiteral("uiScale")).toDouble(), 1.25);
        QCOMPARE(appSetJson.value(QStringLiteral("reducedMotion")).toBool(), true);
        QCOMPARE(app.appearance()->palette(), QStringLiteral("light"));
        QCOMPARE(app.uiScale(), 1.25);

        // Voice settings endpoint works before and after login
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-voice", "{}").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-voice", R"({"noiseSuppression":"bogus"})").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-voice", R"({"voiceMode":"muted","mute":false})").status,
                 400);

        const auto muteReply = sendHttpRequest(
            *port,
            "POST",
            "/action/set-voice",
            R"({"mute":true,"noiseSuppression":"webrtc","echoCancellation":false,"autoGainControl":false,"masterVolume":0.75})");
        QCOMPARE(muteReply.status, 200);
        QCOMPARE(muteReply.json().value(QStringLiteral("voiceMode")).toString(), QStringLiteral("muted"));
        QCOMPARE(muteReply.json().value(QStringLiteral("muted")).toBool(), true);
        QCOMPARE(muteReply.json().value(QStringLiteral("deafened")).toBool(), false);
        QCOMPARE(muteReply.json().value(QStringLiteral("noiseSuppression")).toString(), QStringLiteral("webrtc"));
        QCOMPARE(muteReply.json().value(QStringLiteral("echoCancellation")).toBool(), false);
        QCOMPARE(muteReply.json().value(QStringLiteral("autoGainControl")).toBool(), false);

        const auto deafReply = sendHttpRequest(*port, "POST", "/action/set-voice", R"({"deafen":true})");
        QCOMPARE(deafReply.status, 200);
        QCOMPARE(deafReply.json().value(QStringLiteral("voiceMode")).toString(), QStringLiteral("deafened"));
        QCOMPARE(deafReply.json().value(QStringLiteral("deafened")).toBool(), true);

        // Undeafening restores prior muted preference
        const auto undeafReply = sendHttpRequest(*port, "POST", "/action/set-voice", R"({"deafen":false})");
        QCOMPARE(undeafReply.status, 200);
        QCOMPARE(undeafReply.json().value(QStringLiteral("voiceMode")).toString(), QStringLiteral("muted"));

        const auto activeReply = sendHttpRequest(*port,
                                                 "POST",
                                                 "/action/set-voice",
                                                 R"({"voiceMode":"active","pushToTalk":true,"pushToTalkHeld":true})");
        QCOMPARE(activeReply.status, 200);
        QCOMPARE(activeReply.json().value(QStringLiteral("voiceMode")).toString(), QStringLiteral("active"));

        // Login and select server
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/login", R"({"username":"alice","password":"secret"})").status,
                 200);
        QTRY_COMPARE(app.screen(), Application::Screen::Main);
        QTRY_VERIFY(app.session() != nullptr && !app.session()->directory()->serverIds().empty());
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/select-server", R"({"name":"tst"})").status, 200);
        app.session()->directory()->core().load_server(handlers::ServerId{7});
        QTRY_VERIFY(!app.session()->directory()->textChannels().isEmpty());

        // Messages: open channel, wait for history (27 messages), verify newest 20 in /state
        app.session()->messages()->openChannel(7, 12);
        QTRY_COMPARE(static_cast<int>(app.session()->messages()->core().messages().size()), 27);

        const auto stateWithMsg = sendHttpRequest(*port, "GET", "/state");
        QCOMPARE(stateWithMsg.status, 200);
        const QJsonArray recent = stateWithMsg.json().value(QStringLiteral("recentMessages")).toArray();
        QCOMPARE(recent.size(), 20);
        QCOMPARE(recent.first().toObject().value(QStringLiteral("id")).toInteger(), qint64{225});
        QCOMPARE(recent.last().toObject().value(QStringLiteral("id")).toInteger(), qint64{206});
        QCOMPARE(stateWithMsg.json().value(QStringLiteral("palette")).toString(), QStringLiteral("light"));
        QCOMPARE(stateWithMsg.json().value(QStringLiteral("voiceMode")).toString(), QStringLiteral("active"));

        // Regression: targeting a non-selected server must NOT mutate the currently open conversation
        QCOMPARE(
            sendHttpRequest(*port, "POST", "/action/send-message", R"({"serverId":8,"channelId":12,"text":"wrong"})")
                .status,
            409);
        QCOMPARE(sendHttpRequest(*port,
                                 "POST",
                                 "/action/edit-message",
                                 R"({"serverId":8,"channelId":12,"messageId":101,"text":"wrong"})")
                     .status,
                 409);
        QCOMPARE(
            sendHttpRequest(*port, "POST", "/action/delete-message", R"({"serverId":8,"channelId":12,"messageId":101})")
                .status,
            409);
        QVERIFY(!api.sawRequest("POST", "/servers/7/channels/12/messages"));
        QVERIFY(!api.sawRequest("PATCH", "/servers/7/channels/12/messages/101"));
        QVERIFY(!api.sawRequest("DELETE", "/servers/7/channels/12/messages/101"));

        // Send message surfaces backend delivery failures as 502 instead of false-passing
        api.failNextMessageSend = true;
        const auto failedSendReply =
            sendHttpRequest(*port, "POST", "/action/send-message", R"({"channel":"chat","text":"will-fail"})");
        QCOMPARE(failedSendReply.status, 502);
        QCOMPARE(failedSendReply.json().value(QStringLiteral("error")).toString(), QStringLiteral("send_failed"));

        // Send message succeeds, returns confirmed messageId, and appears as newest in /state
        const auto sendReply =
            sendHttpRequest(*port, "POST", "/action/send-message", R"({"channel":"chat","text":"sent-via-rpc"})");
        QCOMPARE(sendReply.status, 200);
        QCOMPARE(sendReply.json().value(QStringLiteral("messageId")).toInteger(), qint64{300});
        QCOMPARE(sendReply.json().value(QStringLiteral("delivered")).toBool(), true);
        QVERIFY(api.sawRequest("POST", "/servers/7/channels/12/messages"));
        QCOMPARE(app.session()->messages()->core().messages().front().id.value, std::int64_t{300});

        // Edit validation: invalid id, blank text, missing id, other author's message, unchanged text, over-length text
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/edit-message", R"({"messageId":0,"text":"x"})").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/edit-message", R"({"messageId":101,"text":"   "})").status,
                 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/edit-message", R"({"messageId":9999,"text":"x"})").status,
                 404);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/edit-message", R"({"messageId":100,"text":"hijack"})").status,
                 403);
        QCOMPARE(
            sendHttpRequest(*port, "POST", "/action/edit-message", R"({"messageId":101,"text":"initial msg"})").status,
            409);
        const QByteArray tooLongBody =
            QByteArrayLiteral(R"({"messageId":101,"text":")") + QByteArray(4005, 'a') + QByteArrayLiteral(R"("})");
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/edit-message", tooLongBody).status, 400);
        QVERIFY(!api.sawRequest("PATCH", "/servers/7/channels/12/messages/100"));
        QVERIFY(!api.sawRequest("PATCH", "/servers/7/channels/12/messages/101"));

        const auto editReply =
            sendHttpRequest(*port, "POST", "/action/edit-message", R"({"messageId":101,"text":"edited-via-rpc"})");
        QCOMPARE(editReply.status, 200);
        QCOMPARE(editReply.json().value(QStringLiteral("messageId")).toInteger(), qint64{101});
        QTRY_VERIFY(api.sawRequest("PATCH", "/servers/7/channels/12/messages/101"));

        // Regression: "id" alias for messageId must not collide with server selection
        const auto editByIdReply =
            sendHttpRequest(*port, "POST", "/action/edit-message", R"({"id":201,"text":"edited-by-id"})");
        QCOMPARE(editByIdReply.status, 200);
        QCOMPARE(editByIdReply.json().value(QStringLiteral("messageId")).toInteger(), qint64{201});
        QTRY_VERIFY(api.sawRequest("PATCH", "/servers/7/channels/12/messages/201"));

        QCOMPARE(sendHttpRequest(*port, "POST", "/action/delete-message", R"({"messageId":9999})").status, 404);
        const auto deleteReply = sendHttpRequest(*port, "POST", "/action/delete-message", R"({"messageId":101})");
        QCOMPARE(deleteReply.status, 200);
        QCOMPARE(deleteReply.json().value(QStringLiteral("messageId")).toInteger(), qint64{101});
        QTRY_VERIFY(api.sawRequest("DELETE", "/servers/7/channels/12/messages/101"));

        const auto deleteByIdReply = sendHttpRequest(*port, "POST", "/action/delete-message", R"({"id":201})");
        QCOMPARE(deleteByIdReply.status, 200);
        QCOMPARE(deleteByIdReply.json().value(QStringLiteral("messageId")).toInteger(), qint64{201});
        QTRY_VERIFY(api.sawRequest("DELETE", "/servers/7/channels/12/messages/201"));

        // Invites: create, busy rejection, reconciliation, configured create, and join
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/create-invite", R"({"lifetime":"999y"})").status, 400);
        const auto inviteReply = sendHttpRequest(*port, "POST", "/action/create-invite", "{}");
        QCOMPARE(inviteReply.status, 200);
        if (app.session()->directory()->inviteBusy())
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/create-invite", "{}").status, 409);
        QTRY_VERIFY(!app.session()->directory()->inviteBusy() && !app.session()->directory()->ownInviteLoading() &&
                    app.session()->directory()->createdInviteCode() == QStringLiteral("aB3dE6gH"));

        const auto configuredInvite =
            sendHttpRequest(*port, "POST", "/action/create-invite", R"({"lifetime":"1h","maxUses":5})");
        QCOMPARE(configuredInvite.status, 200);
        QTRY_VERIFY(!app.session()->directory()->inviteBusy() && !app.session()->directory()->ownInviteLoading() &&
                    app.session()->directory()->createdInviteCode() == QStringLiteral("cD4eF7gH"));
        QCOMPARE(api.countRequests("POST", "/servers/7/invites/configured"), 2);
        QCOMPARE(api.inviteCreateBodies.size(), std::size_t{2});
        QVERIFY(api.inviteCreateBodies[0] != api.inviteCreateBodies[1]);
        const QJsonObject firstInviteReq = QJsonDocument::fromJson(api.inviteCreateBodies[0]).object();
        QVERIFY(!firstInviteReq.contains(QStringLiteral("max_uses")) ||
                firstInviteReq.value(QStringLiteral("max_uses")).isNull());
        const QJsonObject secondInviteReq = QJsonDocument::fromJson(api.inviteCreateBodies[1]).object();
        QCOMPARE(secondInviteReq.value(QStringLiteral("max_uses")).toString(), QStringLiteral("5"));
        QCOMPARE(secondInviteReq.value(QStringLiteral("lifetime")).toString(), QStringLiteral("1h"));

        QCOMPARE(sendHttpRequest(*port, "POST", "/action/join-invite", "{}").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/join-invite", R"({"code":"!!!"})").status, 400);
        const auto joinInviteReply = sendHttpRequest(*port, "POST", "/action/join-invite", R"({"code":"aB3dE6gH"})");
        QCOMPARE(joinInviteReply.status, 200);
        QTRY_VERIFY(api.sawRequest("POST", "/invites/aB3dE6gH/accept") ||
                    api.sawRequest("POST", "/invites/aB3dE6gH/accept-context"));

        // Soundboard: outside a call, play/preview/refresh reject with 409 and never persist volume on error
        const double initialSbVolume = app.session()->soundboard()->volume();
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/play-soundboard", "{}").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/play-soundboard", R"({"volume":2.0})").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/play-soundboard", R"({"soundId":1,"volume":0.25})").status,
                 409);
        QCOMPARE(app.session()->soundboard()->volume(), initialSbVolume);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/play-soundboard", R"({"soundId":1,"preview":true})").status,
                 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/play-soundboard", R"({"refresh":true})").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/play-soundboard", R"({"stop":true,"volume":0.5})").status,
                 200);
        QCOMPARE(app.session()->soundboard()->volume(), 0.5);

        // Spaces: validate channelId membership, loading readiness, and loaded layout movement
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"x":1,"y":2})").status, 409);
        if (app.session()->directory()->spacesEnabled()) {
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/open-space", R"({"channel":"nonexistent"})").status, 404);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/open-space", R"({"channelId":999})").status, 404);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/open-space", R"({"channelId":12})").status, 404);
            const auto openSpaceReply = sendHttpRequest(*port, "POST", "/action/open-space", R"({"channel":"office"})");
            QCOMPARE(openSpaceReply.status, 200);
            QCOMPARE(openSpaceReply.json().value(QStringLiteral("channelId")).toInt(), 13);
            QCOMPARE(openSpaceReply.json().value(QStringLiteral("ready")).toBool(), false);
            QVERIFY(app.session()->spaceScene()->live());
            QTRY_VERIFY(api.sawRequest("GET", "/servers/7/channels/13/space/manifest"));
            QCoreApplication::processEvents();

            // While layout is not yet loaded, movement must reject with 409 space_not_ready
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"x":2,"y":3})").status, 409);

            // Layout alone without confirmed live presence is still not ready
            driscord::spaces::SceneDocument doc = driscord::spaces::Scene::demonstration().document();
            app.session()->spaceScene()->editor()->setLiveLayout(doc);
            QCOMPARE(sendHttpRequest(*port, "GET", "/state").json().value(QStringLiteral("spaceReady")).toBool(),
                     false);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"x":2,"y":3})").status, 409);

            // Confirm live self presence and clear loading status, then verify ready state + validated moves
            const QVariantList selfMembers = {QVariantMap{{QStringLiteral("userId"), 42},
                                                          {QStringLiteral("isYou"), true},
                                                          {QStringLiteral("cellX"), 1},
                                                          {QStringLiteral("cellY"), 1},
                                                          {QStringLiteral("floor"), 0}}};
            app.session()->spaceScene()->setLiveMembers(selfMembers, 0);
            app.session()->spaceScene()->editor()->setLiveStatus(QString{}, false);
            const auto readyState = sendHttpRequest(*port, "GET", "/state");
            QCOMPARE(readyState.json().value(QStringLiteral("spaceReady")).toBool(), true);

            QSignalSpy moveSpy(app.session()->spaceScene(), &SpacesScene::moveRequested);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", "{}").status, 400);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"roomId":999})").status, 404);
            const auto moveReply =
                sendHttpRequest(*port, "POST", "/action/space-move", R"({"x":2,"y":3,"floor":0,"voiceRoom":0})");
            QCOMPARE(moveReply.status, 200);
            QCOMPARE(moveSpy.count(), 1);
            QCOMPARE(moveSpy.first().at(0).toInt(), 2);
            QCOMPARE(moveSpy.first().at(1).toInt(), 3);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"returnToSpawn":true})").status, 200);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"stop":true})").status, 200);

            // Regression: presence failure / Phase::Failed must clear spaceReady and reject moves
            app.session()->spaceScene()->editor()->setLiveStatus(
                QStringLiteral("Space presence expired. Reopen this Space to enter again."),
                false);
            QCOMPARE(sendHttpRequest(*port, "GET", "/state").json().value(QStringLiteral("spaceReady")).toBool(),
                     false);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"x":2,"y":3})").status, 409);

            app.session()->spaceScene()->editor()->setLiveStatus(QString{}, false);
            app.session()->spaceScene()->setLiveMembers({}, 0);
            QCOMPARE(sendHttpRequest(*port, "GET", "/state").json().value(QStringLiteral("spaceReady")).toBool(),
                     false);
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/space-move", R"({"x":2,"y":3})").status, 409);
        } else {
            QCOMPARE(sendHttpRequest(*port, "POST", "/action/open-space", R"({"channel":"office"})").status, 503);
        }

        // Activities: unavailable when not in connected voice call, minimize always safe
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/open-activity", "{}").status, 409);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/open-activity", R"({"minimize":true})").status, 200);

        // Logout transitions back to Login screen
        const auto logoutReply = sendHttpRequest(*port, "POST", "/action/logout", "{}");
        QCOMPARE(logoutReply.status, 200);
        QTRY_COMPARE(app.screen(), Application::Screen::Login);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/logout", "{}").status, 409);

        server.stop();
        app.shutdown();
    }

    void uiStatsAndResetExposeResponsivenessTelemetry() {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(
            R"qml(
            import QtQuick
            Window {
                width: 240
                height: 160
                visible: true
                color: "#222428"
                Rectangle {
                    objectName: "probeRect"
                    width: 80
                    height: 40
                    color: "#5865f2"
                }
            }
            )qml",
            QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QQuickWindow> window(qobject_cast<QQuickWindow*>(component.create()));
        QVERIFY(window != nullptr);
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));

        TestControlServer server(nullptr, window.get());
        const auto port = server.start(0);
        QVERIFY(port.has_value());

        // Without a monitor attached, endpoints report 503 and enforce HTTP methods.
        QCOMPARE(sendHttpRequest(*port, "GET", "/stats/ui").status, 503);
        QCOMPARE(sendHttpRequest(*port, "POST", "/stats/ui", "{}").status, 405);
        QCOMPARE(sendHttpRequest(*port, "POST", "/stats/ui/reset", "{}").status, 503);
        QCOMPARE(sendHttpRequest(*port, "GET", "/stats/ui/reset").status, 405);

        UiResponsivenessMonitor monitor;
        monitor.setEnabled(true);
        monitor.setStallLogThresholdMs(0.01);
        server.setUiMonitor(&monitor);

        // Simulate an input event followed by a rendered frame so event and input-to-frame stats populate.
        QMouseEvent press(QEvent::MouseButtonPress,
                          QPointF(10.0, 10.0),
                          QPointF(10.0, 10.0),
                          QPointF(10.0, 10.0),
                          Qt::LeftButton,
                          Qt::LeftButton,
                          Qt::NoModifier);
        const auto token = monitor.beginEvent(window.get(), &press);
        const auto spinStart = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - spinStart < std::chrono::milliseconds(2)) {
        }
        monitor.endEvent(token);

        QSignalSpy swapSpy(window.get(), &QQuickWindow::frameSwapped);
        auto* probeRect = window->findChild<QQuickItem*>(QStringLiteral("probeRect"));
        QVERIFY(probeRect != nullptr);
        probeRect->setProperty("color", QColor(QStringLiteral("#23a559")));
        window->requestUpdate();
        window->update();
        QVERIFY(swapSpy.count() > 0 || swapSpy.wait(2000));

        const auto statsReply = sendHttpRequest(*port, "GET", "/stats/ui");
        QCOMPARE(statsReply.status, 200);
        const QJsonObject stats = statsReply.json();
        QCOMPARE(stats.value(QStringLiteral("ok")).toBool(), true);
        QCOMPARE(stats.value(QStringLiteral("enabled")).toBool(), true);
        const QJsonObject dispatch = stats.value(QStringLiteral("eventDispatch")).toObject();
        QCOMPARE(dispatch.value(QStringLiteral("count")).toInteger(), qint64{1});
        QVERIFY(dispatch.value(QStringLiteral("wallMs")).toObject().value(QStringLiteral("max")).toDouble() > 0.0);
        QVERIFY(stats.value(QStringLiteral("frameSwaps")).toInteger() >= 1);
        QVERIFY(stats.value(QStringLiteral("inputToFrameMs")).toObject().value(QStringLiteral("count")).toInteger() >=
                1);
        QVERIFY(!stats.value(QStringLiteral("recentStalls")).toArray().isEmpty());

        const auto resetReply = sendHttpRequest(*port, "POST", "/stats/ui/reset", "{}");
        QCOMPARE(resetReply.status, 200);
        QCOMPARE(resetReply.json().value(QStringLiteral("ok")).toBool(), true);

        const auto afterReset = sendHttpRequest(*port, "GET", "/stats/ui").json();
        QCOMPARE(
            afterReset.value(QStringLiteral("eventDispatch")).toObject().value(QStringLiteral("count")).toInteger(),
            qint64{0});
        QCOMPARE(afterReset.value(QStringLiteral("frameSwaps")).toInteger(), qint64{0});
        QVERIFY(afterReset.value(QStringLiteral("recentStalls")).toArray().isEmpty());

        monitor.unwatchWindows();
        server.stop();
    }

    void deviceIntrospectionCameraAndAudioTargetSelection() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Application::Screen::Login);

        TestControlServer server(&app, nullptr);
        const auto port = server.start(0);
        QVERIFY(port.has_value());

        // /state exposes device inventory and cached capture/audio targets without triggering a refresh.
        int refreshCalls = 0;
        server.setCaptureRefreshRunnerForTest([&] { ++refreshCalls; });
        const auto stBefore = sendHttpRequest(*port, "GET", "/state");
        QCOMPARE(stBefore.status, 200);
        const QJsonObject jBefore = stBefore.json();
        QVERIFY(jBefore.value(QStringLiteral("cameraDevices")).isArray());
        QVERIFY(jBefore.contains(QStringLiteral("selectedCamera")));
        QVERIFY(jBefore.contains(QStringLiteral("cameraEffect")));
        QVERIFY(jBefore.contains(QStringLiteral("cameraEffectLoading")));
        QVERIFY(jBefore.contains(QStringLiteral("cameraEffectError")));
        QVERIFY(jBefore.value(QStringLiteral("captureTargets")).isArray());
        QVERIFY(jBefore.value(QStringLiteral("audioTargets")).isArray());
        QVERIFY(jBefore.value(QStringLiteral("audioInputDevices")).isArray());
        QVERIFY(jBefore.value(QStringLiteral("audioOutputDevices")).isArray());
        QVERIFY(jBefore.contains(QStringLiteral("selectedAudioInput")));
        QVERIFY(jBefore.contains(QStringLiteral("selectedAudioOutput")));
        QCOMPARE(refreshCalls, 0);

        // /action/set-camera validates deviceId and effect strictly.
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-camera", "{}").status, 400);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-camera", R"({"deviceId":"nonexistent-cam-id"})").status,
                 404);
        QCOMPARE(sendHttpRequest(*port, "POST", "/action/set-camera", R"({"effect":"sparkle-bogus"})").status, 400);
        const auto blurReply = sendHttpRequest(*port, "POST", "/action/set-camera", R"({"effect":"blur"})");
        QCOMPARE(blurReply.status, 200);
        QCOMPARE(blurReply.json().value(QStringLiteral("effect")).toString(), QStringLiteral("blur"));
        const auto offReply = sendHttpRequest(*port, "POST", "/action/set-camera", R"({"effect":"none"})");
        QCOMPARE(offReply.status, 200);
        QCOMPARE(offReply.json().value(QStringLiteral("effect")).toString(), QStringLiteral("off"));

        // Populate synthetic desktop + audio targets directly (no portal) and verify /state + /action/start-stream audioTargetId.
        app.media()->captureTargets()->showVideo({
            driscord::media::DesktopCaptureTarget{
                .selection = {driscord::media::DesktopCaptureKind::Screen, 100},
                .title = "E2E-A",
            },
            driscord::media::DesktopCaptureTarget{
                .selection = {driscord::media::DesktopCaptureKind::Screen, 101},
                .title = "E2E-B",
            },
        });
        app.media()->audioTargets()->showAudio({
            AudioCaptureTarget{.scope = AudioCaptureScope::Everything, .id = "all-sys", .name = "System"},
            AudioCaptureTarget{.scope = AudioCaptureScope::Application, .id = "app-tone-a", .name = "ToneAppA"},
        });

        const auto stPopulated = sendHttpRequest(*port, "GET", "/state");
        QCOMPARE(stPopulated.status, 200);
        const QJsonArray capArr = stPopulated.json().value(QStringLiteral("captureTargets")).toArray();
        QCOMPARE(capArr.size(), 2);
        QCOMPARE(capArr.at(0).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("E2E-A"));
        QCOMPARE(capArr.at(1).toObject().value(QStringLiteral("kind")).toString(), QStringLiteral("screen"));
        const QJsonArray audArr = stPopulated.json().value(QStringLiteral("audioTargets")).toArray();
        QCOMPARE(audArr.size(), 4); // Source, Off, all-sys, app-tone-a
        QCOMPARE(audArr.at(3).toObject().value(QStringLiteral("id")).toString(), QStringLiteral("app-tone-a"));
        QCOMPARE(audArr.at(3).toObject().value(QStringLiteral("scope")).toString(), QStringLiteral("application"));

        // Empty audioTargetId is rejected with 400 (no silent legacy fallback).
        const auto emptyAudio =
            sendHttpRequest(*port,
                            "POST",
                            "/action/start-stream",
                            R"({"source":"screen:1","width":1280,"height":720,"fps":30,"audioTargetId":""})");
        QCOMPARE(emptyAudio.status, 400);
        QCOMPARE(emptyAudio.json().value(QStringLiteral("error")).toString(), QStringLiteral("invalid_audio_target"));

        // Unknown audioTargetId returns 404 (no silent fallback).
        const auto badAudio = sendHttpRequest(
            *port,
            "POST",
            "/action/start-stream",
            R"({"source":"screen:1","width":1280,"height":720,"fps":30,"audioTargetId":"does-not-exist"})");
        QCOMPARE(badAudio.status, 404);
        QCOMPARE(badAudio.json().value(QStringLiteral("error")).toString(), QStringLiteral("audio_target_not_found"));

        // audioTargetId="off" reports effective audio=false even when audio=true is sent.
        const auto offAudio = sendHttpRequest(
            *port,
            "POST",
            "/action/start-stream",
            R"({"source":"screen:0","width":1280,"height":720,"fps":30,"audio":true,"audioTargetId":"off"})");
        QCOMPARE(offAudio.status, 200);
        QCOMPARE(offAudio.json().value(QStringLiteral("audio")).toBool(), false);
        QCOMPARE(offAudio.json().value(QStringLiteral("audioRow")).toInt(), 1);

        // Real refresh sequence: onTargetsListed populates audioTargets BEFORE captureTargets::listed() fires.
        server.setCaptureRefreshRunnerForTest([&] {
            QTimer::singleShot(0, &app, [&] {
                app.media()->onTargetsListed(
                    {
                        driscord::media::DesktopCaptureTarget{
                            .selection = {driscord::media::DesktopCaptureKind::Screen, 200},
                            .title = "Refreshed-A",
                        },
                        driscord::media::DesktopCaptureTarget{
                            .selection = {driscord::media::DesktopCaptureKind::Screen, 201},
                            .title = "Refreshed-B",
                        },
                    },
                    {
                        AudioCaptureTarget{
                            .scope = AudioCaptureScope::Application,
                            .id = "refreshed-app-b",
                            .name = "ToneAppB",
                        },
                    });
            });
        });
        const auto refreshedAudio = sendHttpRequest(
            *port,
            "POST",
            "/action/start-stream",
            R"({"refresh":true,"source":"screen:1","width":1280,"height":720,"fps":30,"audioTargetId":"refreshed-app-b"})");
        QCOMPARE(refreshedAudio.status, 200);
        QCOMPARE(refreshedAudio.json().value(QStringLiteral("targetName")).toString(), QStringLiteral("Refreshed-B"));
        QCOMPARE(refreshedAudio.json().value(QStringLiteral("audio")).toBool(), true);
        QCOMPARE(refreshedAudio.json().value(QStringLiteral("audioTargetId")).toString(),
                 QStringLiteral("refreshed-app-b"));

        server.stop();
        app.shutdown();
    }
};

QTEST_MAIN(TestTestControl)
#include "test_test_control.moc"
