#include "api/CallProxyCheck.h"
#include "api/ProxyManager.h"
#include "api/ProxyTunnel.h"
#include "api/ServerRoute.h"
#include "calls/QtSignalingSocket.h"

#include "signaling/signal_client.hpp"

#include <QByteArray>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QWebSocket>
#include <QWebSocketServer>
#include <cstdlib>

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <variant>

using namespace std::chrono_literals;

namespace {

    constexpr int kWaitMs = 5000;

    QList<QProcess*> runningEngines() {
        QList<QProcess*> result;
        for (auto* process : QCoreApplication::instance()->findChildren<QProcess*>())
            if (process->state() != QProcess::NotRunning && process->program().contains("sing-box"))
                result.append(process);
        return result;
    }

    class Recorder {
    public:
        SignalingSocket::Handlers handlers() {
            SignalingSocket::Handlers handlers;
            handlers.on_open = [this] {
                QMutexLocker lock(&m_mutex);
                m_threads.insert(QThread::currentThread());
                ++m_opened;
            };
            handlers.on_binary = [this](std::string text) {
                QMutexLocker lock(&m_mutex);
                m_threads.insert(QThread::currentThread());
                m_messages << QString::fromStdString(text);
            };
            handlers.on_error = [this](std::string error) {
                QMutexLocker lock(&m_mutex);
                m_threads.insert(QThread::currentThread());
                m_errors << QString::fromStdString(error);
            };
            handlers.on_closed = [this] {
                QMutexLocker lock(&m_mutex);
                m_threads.insert(QThread::currentThread());
                ++m_closed;
            };
            handlers.on_rejected = [this](int status) {
                QMutexLocker lock(&m_mutex);
                m_rejected << status;
            };
            return handlers;
        }

        int opened() const {
            QMutexLocker lock(&m_mutex);
            return m_opened;
        }
        int closed() const {
            QMutexLocker lock(&m_mutex);
            return m_closed;
        }
        QStringList messages() const {
            QMutexLocker lock(&m_mutex);
            return m_messages;
        }
        QStringList errors() const {
            QMutexLocker lock(&m_mutex);
            return m_errors;
        }
        QList<int> rejected() const {
            QMutexLocker lock(&m_mutex);
            return m_rejected;
        }
        QSet<QThread*> threads() const {
            QMutexLocker lock(&m_mutex);
            return m_threads;
        }

    private:
        mutable QMutex m_mutex;
        int m_opened = 0;
        int m_closed = 0;
        QStringList m_messages;
        QStringList m_errors;
        QList<int> m_rejected;
        QSet<QThread*> m_threads;
    };

    class EchoServer {
    public:
        EchoServer()
            : m_server(QStringLiteral("test"), QWebSocketServer::NonSecureMode) {
            QVERIFY(m_server.listen(QHostAddress::LocalHost));
            QObject::connect(&m_server, &QWebSocketServer::newConnection, &m_server, [this] {
                m_client = m_server.nextPendingConnection();
                QObject::connect(m_client,
                                 &QWebSocket::binaryMessageReceived,
                                 &m_server,
                                 [this](const QByteArray& text) { m_received << QString::fromUtf8(text); });
                QObject::connect(m_client, &QWebSocket::disconnected, &m_server, [this] { m_clientGone = true; });
            });
        }

        QString url() const { return QStringLiteral("ws://127.0.0.1:%1/channels/1").arg(m_server.serverPort()); }
        quint16 port() const { return m_server.serverPort(); }

        QPointer<QWebSocket> client() const { return m_client; }
        QStringList received() const { return m_received; }
        bool clientGone() const { return m_clientGone; }

    private:
        QWebSocketServer m_server;
        QPointer<QWebSocket> m_client;
        QStringList m_received;
        bool m_clientGone = false;
    };

    class SilentServer {
    public:
        explicit SilentServer(bool answer, QByteArray greeting = {}) {
            QVERIFY(m_server.listen(QHostAddress::LocalHost));
            QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this, answer, greeting] {
                QTcpSocket* socket = m_server.nextPendingConnection();
                QObject::connect(socket, &QTcpSocket::disconnected, &m_server, [this] { m_clientGone = true; });
                if (!answer)
                    return;
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, greeting] {
                    if (socket->property("upgraded").toBool()) {
                        socket->readAll();
                        return;
                    }
                    const QByteArray request = socket->peek(64 * 1024);
                    if (!request.contains("\r\n\r\n"))
                        return;
                    socket->readAll();
                    QByteArray key;
                    for (const QByteArray& line : request.split('\n')) {
                        if (line.toLower().startsWith("sec-websocket-key:"))
                            key = line.mid(line.indexOf(':') + 1).trimmed();
                    }
                    const QByteArray accept =
                        QCryptographicHash::hash(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1)
                            .toBase64();
                    socket->write("HTTP/1.1 101 Switching Protocols\r\n"
                                  "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                                  "Sec-WebSocket-Accept: " +
                                  accept + "\r\n\r\n");
                    socket->setProperty("upgraded", true);
                    if (!greeting.isEmpty() && greeting.size() < 126) {
                        QByteArray frame;
                        frame.append(char(0x81));
                        frame.append(char(greeting.size()));
                        socket->write(frame + greeting);
                    }
                });
            });
        }

        QString url() const { return QStringLiteral("ws://127.0.0.1:%1/").arg(m_server.serverPort()); }
        bool clientGone() const { return m_clientGone; }

    private:
        QTcpServer m_server;
        bool m_clientGone = false;
    };

    class RefusingServer {
    public:
        explicit RefusingServer(const QByteArray& statusLine, const QByteArray& headers = {}) {
            QVERIFY(m_server.listen(QHostAddress::LocalHost));
            QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this, statusLine, headers] {
                QTcpSocket* socket = m_server.nextPendingConnection();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, statusLine, headers] {
                    if (!socket->peek(64 * 1024).contains("\r\n\r\n"))
                        return;
                    socket->readAll();
                    socket->write("HTTP/1.1 " + statusLine + "\r\n" + headers + "Content-Length: 0\r\n\r\n");
                    socket->disconnectFromHost();
                });
            });
        }

        QString url() const { return QStringLiteral("ws://127.0.0.1:%1/").arg(m_server.serverPort()); }

    private:
        QTcpServer m_server;
    };

    class ConnectProxy {
    public:
        ConnectProxy() {
            QVERIFY(m_server.listen(QHostAddress::LocalHost));
            QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this] {
                QTcpSocket* client = m_server.nextPendingConnection();
                QObject::connect(client, &QTcpSocket::readyRead, client, [this, client] {
                    if (client->property("tunnel").toBool())
                        return;
                    const QByteArray head = client->peek(64 * 1024);
                    const auto end = head.indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    client->read(end + 4);
                    const QList<QByteArray> words = head.left(head.indexOf("\r\n")).split(' ');
                    if (words.size() < 2 || words[0] != "CONNECT") {
                        client->abort();
                        return;
                    }
                    m_targets << QString::fromLatin1(words[1]);
                    const auto colon = words[1].lastIndexOf(':');
                    auto* upstream = new QTcpSocket(client);
                    client->setProperty("tunnel", true);
                    QObject::connect(upstream, &QTcpSocket::connected, client, [client] {
                        client->write("HTTP/1.1 200 Connection established\r\n\r\n");
                    });
                    QObject::connect(upstream, &QTcpSocket::readyRead, client, [client, upstream] {
                        client->write(upstream->readAll());
                    });
                    QObject::connect(client, &QTcpSocket::readyRead, upstream, [client, upstream] {
                        upstream->write(client->readAll());
                    });
                    QObject::connect(upstream, &QTcpSocket::disconnected, client, &QTcpSocket::disconnectFromHost);
                    upstream->connectToHost(QHostAddress(QHostAddress::LocalHost), words[1].mid(colon + 1).toUShort());
                });
            });
        }

        quint16 port() const { return m_server.serverPort(); }
        QStringList targets() const { return m_targets; }

    private:
        QTcpServer m_server;
        QStringList m_targets;
    };

} // namespace

class TestQtSignalingSocket : public QObject {
    Q_OBJECT

    QTemporaryDir m_settings;

private slots:
    void initTestCase() {
        QVERIFY(m_settings.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("DriscordTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
    }

    void cleanup() { QNetworkProxy::setApplicationProxy(QNetworkProxy()); }

    void opensReceivesAndSendsOffTheCallersThread() {
        EchoServer server;
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);

        QVERIFY(socket->open(server.url().toStdString(), "a.token", recorder.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);
        QVERIFY(server.client());
        QCOMPARE(server.client()->request().rawHeader("Authorization"), QByteArray("Bearer a.token"));
        QVERIFY(!server.client()->requestUrl().toString().contains(QStringLiteral("token")));

        server.client()->sendBinaryMessage(QByteArray("welcome"));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.messages(), QStringList{QStringLiteral("welcome")}, kWaitMs);

        QVERIFY(socket->send("hello"));
        QTRY_COMPARE_WITH_TIMEOUT(server.received(), QStringList{QStringLiteral("hello")}, kWaitMs);

        const QSet<QThread*> threads = recorder.threads();
        QCOMPARE(threads.size(), 1);
        QVERIFY(!threads.contains(QThread::currentThread()));
        QVERIFY(recorder.errors().isEmpty());
    }

    void livekitUsesBearerAndBinaryFramesInBothDirections() {
        EchoServer server;
        SignalingThread thread;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        std::atomic<int> joined{0};
        std::atomic<int> closed{0};
        signaling::SignalClient client(
            socket,
            {.on_response =
                 [&](std::uint64_t, livekit::SignalResponse response) {
                     if (response.has_join() && response.join().sif_trailer() == std::string("\0\xff\0", 3))
                         ++joined;
                 },
             .on_closed = [&](std::uint64_t, signaling::SignalClient::Closed) { ++closed; }});
        client.join(server.url().toStdString(), "livekit.jwt", 0);
        QTRY_VERIFY_WITH_TIMEOUT(server.client(), kWaitMs);
        QCOMPARE(server.client()->request().rawHeader("Authorization"), QByteArray("Bearer livekit.jwt"));
        QVERIFY(!server.client()->requestUrl().toString().contains(QStringLiteral("jwt")));
        QVERIFY(server.client()->requestUrl().query().contains(QStringLiteral("auto_subscribe=0")));
        QSignalSpy received(server.client().data(), &QWebSocket::binaryMessageReceived);
        livekit::SignalResponse response;
        response.mutable_join()->set_sif_trailer(std::string("\0\xff\0", 3));
        server.client()->sendBinaryMessage(QByteArray::fromStdString(response.SerializeAsString()));
        QTRY_COMPARE_WITH_TIMEOUT(joined.load(), 1, kWaitMs);
        livekit::SignalRequest request;
        request.mutable_offer()->set_sdp("v=0\r\n");
        client.send(request);
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, kWaitMs);
        livekit::SignalRequest decoded;
        QVERIFY(decoded.ParseFromString(received.at(0).at(0).toByteArray().toStdString()));
        QCOMPARE(decoded.offer().sdp(), std::string("v=0\r\n"));
        client.disconnect();
        QTRY_COMPARE_WITH_TIMEOUT(closed.load(), 1, kWaitMs);
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), 2, kWaitMs);
        QVERIFY(decoded.ParseFromString(received.at(1).at(0).toByteArray().toStdString()));
        QVERIFY(decoded.has_leave());
    }

    void reopeningOwnsANewChannelAndRetiresThePreviousWorker() {
        EchoServer first;
        EchoServer second;
        SignalingThread thread;
        Recorder previous;
        Recorder current;
        QtSignalingSocket socket(thread);
        QVERIFY(socket.open(first.url().toStdString(), {}, previous.handlers()));
        QTRY_COMPARE_WITH_TIMEOUT(previous.opened(), 1, kWaitMs);
        QVERIFY(socket.open(second.url().toStdString(), {}, current.handlers()));
        QTRY_COMPARE_WITH_TIMEOUT(current.opened(), 1, kWaitMs);
        QVERIFY(socket.send("reopened"));
        QTRY_COMPARE_WITH_TIMEOUT(second.received(), QStringList{QStringLiteral("reopened")}, kWaitMs);
        QCOMPARE(previous.closed(), 0);
        QVERIFY(previous.errors().isEmpty());
        socket.close();
        QTRY_COMPARE_WITH_TIMEOUT(current.closed(), 1, kWaitMs);
    }

    void keepsTheOrderOfSendsFromAnotherThread() {
        EchoServer server;
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), {}, recorder.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);

        QStringList expected;
        for (int i = 0; i < 100; ++i) expected << QString::number(i);
        std::thread sender([&socket] {
            for (int i = 0; i < 100; ++i) socket->send(std::to_string(i));
        });
        sender.join();
        QTRY_COMPARE_WITH_TIMEOUT(server.received(), expected, kWaitMs);
    }

    void refusesToSendBeforeItIsOpen() {
        SilentServer server(false);
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), {}, recorder.handlers()).has_value());
        QVERIFY(!socket->send("early"));
    }

    void reportsAServerCloseOnceAndWithoutAnError() {
        EchoServer server;
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), {}, recorder.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);

        server.client()->close();
        QTRY_COMPARE_WITH_TIMEOUT(recorder.closed(), 1, kWaitMs);
        QTest::qWait(100);
        QCOMPARE(recorder.closed(), 1);
        QVERIFY(recorder.errors().isEmpty());
        QVERIFY(!socket->send("late"));
    }

    void reportsTheStatusOfARefusedUpgrade() {
        RefusingServer server("503 Service Unavailable");
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), {}, recorder.handlers()).has_value());

        QTRY_COMPARE_WITH_TIMEOUT(recorder.closed(), 1, kWaitMs);
        QCOMPARE(recorder.rejected(), QList<int>{503});
        QCOMPARE(recorder.errors().size(), 1);
        QCOMPARE(recorder.opened(), 0);
    }

    void preservesUnauthorizedUpgradeStatusForFreshRejoin_data() {
        QTest::addColumn<QByteArray>("headers");
        QTest::newRow("no-challenge") << QByteArray{};
        QTest::newRow("unsupported-challenge") << QByteArray("WWW-Authenticate: Bearer\r\n");
        QTest::newRow("supported-challenge") << QByteArray("WWW-Authenticate: Basic realm=\"livekit\"\r\n");
    }

    void preservesUnauthorizedUpgradeStatusForFreshRejoin() {
        QFETCH(QByteArray, headers);
        RefusingServer server("401 Unauthorized", headers);
        SignalingThread thread;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        std::atomic<int> closed{0};
        std::atomic<int> status{0};
        signaling::SignalClient client(socket,
                                       {.on_response = [](std::uint64_t, livekit::SignalResponse) {},
                                        .on_closed =
                                            [&](std::uint64_t, signaling::SignalClient::Closed result) {
                                                status = result.http_status.value_or(0);
                                                ++closed;
                                            },
                                        .on_token_refreshed = {}});
        client.join(server.url().toStdString(), "livekit.jwt", 0);

        QTRY_COMPARE_WITH_TIMEOUT(closed.load(), 1, kWaitMs);
        QCOMPARE(status.load(), 401);
    }

    void closingIsPoliteAndReported() {
        EchoServer server;
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), {}, recorder.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);
        QSignalSpy serverClosed(server.client().data(), &QWebSocket::disconnected);

        socket->close();
        QTRY_COMPARE_WITH_TIMEOUT(recorder.closed(), 1, kWaitMs);
        QTRY_COMPARE_WITH_TIMEOUT(serverClosed.count(), 1, kWaitMs);
        QCOMPARE(server.client()->closeCode(), QWebSocketProtocol::CloseCodeNormal);
        QVERIFY(recorder.errors().isEmpty());
    }

    void droppingTheSocketClosesTheConnection() {
        EchoServer server;
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), {}, recorder.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);

        socket.reset();
        server.client()->sendBinaryMessage(QByteArray("unheard"));
        QTRY_VERIFY_WITH_TIMEOUT(server.clientGone(), kWaitMs);
        QTest::qWait(100);
        QCOMPARE(recorder.closed(), 0);
        QVERIFY(recorder.messages().isEmpty());
    }

    void stoppingTheThreadAbortsItsSockets() {
        EchoServer server;
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), {}, recorder.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);

        thread.stop();
        QCOMPARE(recorder.closed(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(server.clientGone(), kWaitMs);
        QVERIFY(!socket->send("late"));

        auto late = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(!late->open(server.url().toStdString(), {}, SignalingSocket::Handlers{}).has_value());
    }

    void stoppingRightAfterRetireStillSilencesTheSocket() {
        EchoServer server;
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), {}, recorder.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);

        socket.reset();
        thread.stop();
        QCOMPARE(recorder.closed(), 0);
    }

    void callProxyUsesTheSelectedTunnelForTheWholeConnection() {
        using driscord::media::CallProxy;
        EchoServer server;
        ConnectProxy proxy;
        auto route = std::make_shared<ServerRoute>(QUrl(QStringLiteral("https://signaling.invalid")));
        route->setCallProxy(CallProxy{.type = CallProxy::Type::Http,
                                      .host = "127.0.0.1",
                                      .port = proxy.port(),
                                      .username = {},
                                      .password = {}});
        SignalingThread thread(route);
        Recorder recorder;
        QtSignalingSocket socket(thread);
        route->setCallProxy(std::nullopt);
        const auto target = QStringLiteral("signaling.invalid:%1").arg(server.port());
        QVERIFY(socket.open("ws://" + target.toStdString() + "/", {}, recorder.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);
        QCOMPARE(proxy.targets(), QStringList{target});
        QVERIFY(socket.callProxy());
        QCOMPARE(socket.callProxy()->port, proxy.port());
        QVERIFY(!QtSignalingSocket(thread).callProxy());
    }

    void proxyCheckMeasuresTunnelAndCancelsStaleResults() {
        using driscord::media::CallProxy;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        ConnectProxy proxy;
        const auto target = QStringLiteral("signaling.invalid:%1").arg(server.serverPort());
        auto route = std::make_shared<ServerRoute>(QUrl(QStringLiteral("http://") + target));
        CallProxyCheck check(route);
        route->setAddress(QHostAddress(QStringLiteral("192.0.2.9")));
        const CallProxy setting{.type = CallProxy::Type::Http,
                                .host = "127.0.0.1",
                                .port = proxy.port(),
                                .username = {},
                                .password = {}};
        check.check(setting);
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), kWaitMs);
        auto* origin = server.nextPendingConnection();
        QTRY_VERIFY_WITH_TIMEOUT(origin->peek(4096).contains("\r\n\r\n"), kWaitMs);
        QCOMPARE(origin->readAll(), "HEAD / HTTP/1.1\r\nHost: " + target.toLatin1() + "\r\nConnection: close\r\n\r\n");
        QCOMPARE(check.status(), QStringLiteral("checking"));
        QCOMPARE(check.totalMs(), -1);
        origin->write("HTTP/1.1 204 No Content\r\nContent-Length: 0\r\n\r\n");
        QTRY_COMPARE_WITH_TIMEOUT(check.status(), QStringLiteral("ok"), kWaitMs);
        QCOMPARE(proxy.targets(), QStringList{QStringLiteral("192.0.2.9:%1").arg(server.serverPort())});
        QVERIFY(check.elapsedMs() >= 0);
        QVERIFY(check.totalMs() >= check.elapsedMs());
        check.check(setting);
        check.reset();
        QCoreApplication::processEvents();
        QCOMPARE(check.status(), QStringLiteral("idle"));
        QCOMPARE(check.elapsedMs(), -1);
        QCOMPARE(check.totalMs(), -1);
        check.check({});
        QCOMPARE(check.status(), QStringLiteral("unavailable"));
        QCOMPARE(check.elapsedMs(), -1);
        QCOMPARE(check.totalMs(), -1);
    }

    void proxyCheckRejectsConnectWithoutTlsHandshake() {
        QTcpServer proxy;
        QVERIFY(proxy.listen(QHostAddress::LocalHost));
        auto route = std::make_shared<ServerRoute>(QUrl(QStringLiteral("https://signaling.invalid")));
        CallProxyCheck check(route);
        route->setAddress(QHostAddress(QStringLiteral("192.0.2.7")));
        check.check({.type = driscord::media::CallProxy::Type::Http,
                     .host = "127.0.0.1",
                     .port = proxy.serverPort(),
                     .username = {},
                     .password = {}});
        QTRY_VERIFY_WITH_TIMEOUT(proxy.hasPendingConnections(), kWaitMs);
        auto* client = proxy.nextPendingConnection();
        QTRY_VERIFY_WITH_TIMEOUT(client->peek(4096).contains("\r\n\r\n"), kWaitMs);
        QVERIFY(client->readAll().startsWith("CONNECT 192.0.2.7:443 "));
        client->write("HTTP/1.1 200 Connection established\r\n\r\n");
        // SNI in the TLS ClientHello must still use the logical service name.
        QTRY_VERIFY_WITH_TIMEOUT(client->peek(16384).contains("signaling.invalid"), kWaitMs);
        QCOMPARE(check.status(), QStringLiteral("checking"));
        client->abort();
        QTRY_COMPARE_WITH_TIMEOUT(check.status(), QStringLiteral("failed"), kWaitMs);
        QCOMPARE(check.elapsedMs(), -1);
        QCOMPARE(check.totalMs(), -1);
    }

    void proxyTimeoutIsPersistedAndStopsAnUnresponsiveTunnel() {
        QSettings settings;
        constexpr auto key = "network/proxyCheckTimeoutSeconds";
        const auto old = settings.value(key);
        const auto reset = qScopeGuard([&] {
            if (old.isValid())
                settings.setValue(key, old);
            else
                settings.remove(key);
        });
        const QUrl origin(QStringLiteral("https://signaling.invalid"));
        CallProxyCheck check(std::make_shared<ServerRoute>(origin));
        check.setTimeoutSeconds(70);
        QCOMPARE(check.timeoutSeconds(), 60);
        check.setTimeoutSeconds(0);
        QCOMPARE(CallProxyCheck(std::make_shared<ServerRoute>(origin)).timeoutSeconds(), 1);
        QTcpServer silent;
        silent.setProxy(QNetworkProxy::NoProxy);
        QVERIFY(silent.listen(QHostAddress::LocalHost));
        check.check({.type = driscord::media::CallProxy::Type::Http,
                     .host = "127.0.0.1",
                     .port = silent.serverPort(),
                     .username = {},
                     .password = {}});
        QTRY_COMPARE_WITH_TIMEOUT(check.status(), QStringLiteral("timeout"), 3000);
        QVERIFY(silent.hasPendingConnections());
        QCOMPARE(check.elapsedMs(), -1);
        QCOMPARE(check.totalMs(), -1);
    }

    void proxyScopeSeparatesCallsAndApplication() {
        using driscord::media::CallProxy;
        auto route = std::make_shared<ServerRoute>(QUrl(QStringLiteral("https://signaling.invalid")));
        ProxyManager manager(route, nullptr);
        QSignalSpy changed(&manager, &ProxyManager::applicationRouteChanged);
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        CallProxy setting{.type = CallProxy::Type::Http,
                          .host = "127.0.0.1",
                          .port = 12345,
                          .username = {},
                          .password = {}};
        QVERIFY(manager.apply(setting));
        QCOMPARE(QNetworkProxy::applicationProxy().type(), QNetworkProxy::NoProxy);
        QCOMPARE(route->callProxy()->port, setting.port);
        QCOMPARE(changed.count(), 0);
        setting.all_traffic = true;
        QVERIFY(manager.apply(setting));
        QCOMPARE(changed.count(), 1);
        QVERIFY(manager.apply(setting));
        QCOMPARE(changed.count(), 1);
        ++setting.port;
        QVERIFY(manager.apply(setting));
        QCOMPARE(changed.count(), 2);
        QCOMPARE(QNetworkProxy::applicationProxy().port(), setting.port);
        QVERIFY(manager.apply(std::nullopt));
        QCOMPARE(changed.count(), 3);
        QVERIFY(!route->callProxy());
        QVERIFY(QNetworkProxyFactory::usesSystemConfiguration());
    }

    void proxyLinkReachesOrigin() {
        if (!qEnvironmentVariableIsSet("DRISCORD_TEST_ORIGIN"))
            QSKIP("Needs a local proxy and a controlled HTTP origin");
        using driscord::media::CallProxy;
        CallProxyCheck check(std::make_shared<ServerRoute>(QUrl(qEnvironmentVariable("DRISCORD_TEST_ORIGIN"))));
        CallProxy proxy;
        proxy.type = CallProxy::Type::Link;
        proxy.link = qgetenv("DRISCORD_TEST_LINK").toStdString();
        check.check(proxy);
        QTRY_VERIFY_WITH_TIMEOUT(check.status() != QStringLiteral("checking"), 10000);
        QCOMPARE(check.status(), QStringLiteral("ok"));
        QVERIFY(check.elapsedMs() >= 0);
        QVERIFY(check.totalMs() > check.elapsedMs());
        QTRY_VERIFY(runningEngines().isEmpty());
        qInfo() << "Tunnel check (ms)" << check.elapsedMs() << "including startup (ms)" << check.totalMs();
    }

    void proxyLinkRoutesApplication() {
        if (!qEnvironmentVariableIsSet("DRISCORD_TEST_ORIGIN"))
            QSKIP("Needs a local proxy and a controlled HTTP origin");
        using driscord::media::CallProxy;
        const QUrl origin(qEnvironmentVariable("DRISCORD_TEST_ORIGIN"));
        auto route = std::make_shared<ServerRoute>(origin);
        ProxyManager manager(route, nullptr);
        CallProxy proxy;
        proxy.type = CallProxy::Type::Link;
        proxy.all_traffic = true;
        proxy.link = qgetenv("DRISCORD_TEST_LINK").toStdString();
        QSignalSpy ready(&manager, &ProxyManager::routeReady);
        QVERIFY(manager.apply(proxy));
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 6000);
        QVERIFY(route->callProxy()->port != 0);
        QCOMPARE(route->callProxy()->port, QNetworkProxy::applicationProxy().port());
        QCOMPARE(runningEngines().size(), 1);
        const auto pid = runningEngines().first()->processId();
        CallProxyCheck check(route);
        auto other = proxy;
        other.link = "hy2://other@other.invalid:443";
        check.check(other, &manager);
        QCOMPARE(check.status(), QStringLiteral("switchRequired"));
        QCOMPARE(check.elapsedMs(), -1);
        QCOMPARE(check.totalMs(), -1);
        check.check(proxy, &manager);
        QTRY_VERIFY_WITH_TIMEOUT(check.status() != QStringLiteral("checking"), 8000);
        QCOMPARE(check.status(), QStringLiteral("ok"));
        QCOMPARE(runningEngines().size(), 1);
        QCOMPARE(runningEngines().first()->processId(), pid);

        RouteNetworkAccessManager network(route);
        auto* reply = network.head(QNetworkRequest(origin));
        QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 8000);
        QCOMPARE(reply->error(), QNetworkReply::NoError);
        QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 204);
        // Old signaling sockets may still own the previous tunnel during a change.
        std::shared_ptr<ProxyTunnel> old;
        route->callProxy(&old);
        QVERIFY(manager.apply(proxy));
        QVERIFY(runningEngines().size() <= 1);
        QVERIFY(manager.apply(proxy));
        QVERIFY(runningEngines().size() <= 1);
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 6000);
        QCOMPARE(runningEngines().size(), 1);
        QVERIFY(runningEngines().first()->processId() != pid);
        // A dead engine no longer owns the single-process slot. A standby check
        // may start its own process but must leave the application's route blocked.
        runningEngines().first()->kill();
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 3, 6000);
        QVERIFY(route->callProxy().has_value());
        QCOMPARE(route->callProxy()->port, 0);
        auto standby = proxy;
        standby.link += "#standby";
        check.check(standby, &manager);
        QTRY_VERIFY_WITH_TIMEOUT(check.status() != QStringLiteral("checking"), 8000);
        QCOMPARE(check.status(), QStringLiteral("ok"));
        QTRY_VERIFY(runningEngines().isEmpty());
        QVERIFY(route->callProxy().has_value());
        QCOMPARE(route->callProxy()->port, 0);
        QCOMPARE(QNetworkProxy::applicationProxy().port(), 1);
        QVERIFY(manager.apply(std::nullopt));
        QTRY_VERIFY(runningEngines().isEmpty());

        // Calls-only edits affect the next connection, even when both links require sing-box.
        proxy.all_traffic = false;
        QVERIFY(manager.apply(proxy));
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 4, 6000);
        SignalingThread thread(route);
        QtSignalingSocket::CallRoute call;
        auto active = std::make_unique<QtSignalingSocket>(thread, &call);
        QSignalSpy releasePreviews(&manager, &ProxyManager::releasePreviews);
        std::weak_ptr<ProxyTunnel> previous = manager.tunnel();
        const auto activePid = runningEngines().first()->processId();
        standby.all_traffic = false;
        QVERIFY(manager.apply(standby));
        QCOMPARE(releasePreviews.count(), 1);
        QVERIFY(!previous.expired());
        QCOMPARE(previous.lock()->state(), ProxyTunnel::State::Ready);
        QCOMPARE(active->callProxy()->port, previous.lock()->endpoint().port);
        QCOMPARE(runningEngines().size(), 1);
        QCOMPARE(runningEngines().first()->processId(), activePid);
        check.check(standby, &manager);
        QCOMPARE(check.status(), QStringLiteral("previousInUse"));
        // LiveKit dials a standby while the primary is still carrying media.
        auto migration = std::make_unique<QtSignalingSocket>(thread, &call);
        QCOMPARE(migration->callProxy()->port, active->callProxy()->port);
        active.reset();
        QVERIFY(!previous.expired());
        migration.reset();
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 5, 6000);
        QCOMPARE(runningEngines().size(), 1);
        QVERIFY(runningEngines().first()->processId() != activePid);

        active = std::make_unique<QtSignalingSocket>(thread, &call);
        QCOMPARE(active->callProxy()->port, manager.tunnel()->endpoint().port);
        previous = manager.tunnel();
        QVERIFY(manager.apply(std::nullopt));
        QVERIFY(!previous.expired());
        QCOMPARE(previous.lock()->state(), ProxyTunnel::State::Ready);
        active.reset();
        QTRY_VERIFY(runningEngines().isEmpty());
    }

    void tunnelsThroughTheApplicationProxy() {
        EchoServer server;
        ConnectProxy proxy;
        QNetworkProxy::setApplicationProxy(
            QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), proxy.port()));
        SignalingThread thread;
        Recorder recorder;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        const QString target = QStringLiteral("signaling.invalid:%1").arg(server.port());
        QVERIFY(socket->open("ws://" + target.toStdString() + "/", {}, recorder.handlers()).has_value());

        QTRY_COMPARE_WITH_TIMEOUT(recorder.opened(), 1, kWaitMs);
        QCOMPARE(proxy.targets(), QStringList{target});
    }

    void upgradeRequestPropagatesTraceHeadersAndRespectsKillSwitch() {
        constexpr auto key = "DRISCORD_API_DIAGNOSTICS";
        const auto previous = qgetenv(key);
        const auto set = [&](const QByteArray& value) {
#ifdef Q_OS_WIN
            // diagnostics_enabled reads the executable's CRT, which can differ from Qt's.
            QCOMPARE(_putenv_s(key, value.constData()), 0);
#else
            if (value.isNull())
                qunsetenv(key);
            else
                qputenv(key, value);
#endif
        };
        const auto restore = qScopeGuard([&] { set(previous); });
        const auto validHex = [](const QByteArray& value, qsizetype size) {
            if (value.size() != size)
                return false;
            bool nonZero = false;
            for (const char ch : value) {
                const bool digit = ch >= '0' && ch <= '9';
                const bool lower = ch >= 'a' && ch <= 'f';
                if (!digit && !lower)
                    return false;
                if (ch != '0')
                    nonZero = true;
            }
            return nonZero;
        };

        set({});
        EchoServer server;
        SignalingThread thread;
        Recorder first;
        auto socket = std::make_shared<QtSignalingSocket>(thread);
        QVERIFY(socket->open(server.url().toStdString(), "rtc-token", first.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(first.opened(), 1, kWaitMs);
        QVERIFY(server.client());
        const auto firstReq = server.client()->request();
        const QByteArray firstTrace = firstReq.rawHeader("X-YaTraceId");
        const QByteArray firstSpan = firstReq.rawHeader("X-YaSpanId");
        QCOMPARE(firstReq.rawHeader("Authorization"), QByteArray("Bearer rtc-token"));
        QVERIFY(validHex(firstTrace, 32));
        QVERIFY(validHex(firstSpan, 16));

        Recorder second;
        QVERIFY(socket->open(server.url().toStdString(), "rtc-token-2", second.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(second.opened(), 1, kWaitMs);
        const auto secondReq = server.client()->request();
        const QByteArray secondTrace = secondReq.rawHeader("X-YaTraceId");
        const QByteArray secondSpan = secondReq.rawHeader("X-YaSpanId");
        QVERIFY(validHex(secondTrace, 32));
        QVERIFY(validHex(secondSpan, 16));
        QVERIFY(secondTrace != firstTrace);
        QVERIFY(secondSpan != firstSpan);

        set("0");
        Recorder disabled;
        QVERIFY(socket->open(server.url().toStdString(), "rtc-token-3", disabled.handlers()).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(disabled.opened(), 1, kWaitMs);
        const auto disabledReq = server.client()->request();
        QVERIFY(!disabledReq.hasRawHeader("X-YaTraceId"));
        QVERIFY(!disabledReq.hasRawHeader("X-YaSpanId"));
    }
};

QTEST_GUILESS_MAIN(TestQtSignalingSocket)
#include "test_qt_signaling_socket.moc"
