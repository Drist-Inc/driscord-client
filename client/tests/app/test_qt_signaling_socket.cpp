#include "calls/QtSignalingSocket.h"

#include "signaling/signal_client.hpp"

#include <QByteArray>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkProxy>
#include <QPointer>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QThread>
#include <QWebSocket>
#include <QWebSocketServer>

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

private slots:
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
            if (value.isNull())
                qunsetenv(key);
            else
                qputenv(key, value);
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
