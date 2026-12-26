#include "api/QtGatewaySocket.h"

#include <QHostAddress>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QPointer>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QWebSocket>
#include <QWebSocketServer>

#include <utility>

namespace {
    constexpr int kWaitMs = 5000;

    bool validHex(const QByteArray& value, qsizetype size) {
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
    }

    class GatewayServer {
    public:
        GatewayServer()
            : m_server(QStringLiteral("gateway-test"), QWebSocketServer::NonSecureMode) {
            QVERIFY(m_server.listen(QHostAddress::LocalHost));
            QObject::connect(&m_server, &QWebSocketServer::newConnection, &m_server, [this] {
                m_client = m_server.nextPendingConnection();
                m_requests.append(m_client->request());
            });
        }

        std::string url() const {
            return QStringLiteral("ws://127.0.0.1:%1/gateway").arg(m_server.serverPort()).toStdString();
        }

        const QList<QNetworkRequest>& requests() const { return m_requests; }

    private:
        QWebSocketServer m_server;
        QPointer<QWebSocket> m_client;
        QList<QNetworkRequest> m_requests;
    };
} // namespace

class TestQtGatewaySocket : public QObject {
    Q_OBJECT

private slots:
    void socks5hResolvesTheGatewayAtTheProxy() {
        QTcpServer proxy;
        QVERIFY(proxy.listen(QHostAddress::LocalHost));
        QWebSocketServer gateway(QStringLiteral("gateway"), QWebSocketServer::NonSecureMode);
        QNetworkProxy socks(QNetworkProxy::Socks5Proxy, QStringLiteral("127.0.0.1"), proxy.serverPort());
        // Qt 6.11's Linux system proxy factory reports exactly this capability for socks5h.
        socks.setCapabilities(QNetworkProxy::HostNameLookupCapability);
        const auto previous = QNetworkProxy::applicationProxy();
        const auto restore = qScopeGuard([&] { QNetworkProxy::setApplicationProxy(previous); });
        QNetworkProxy::setApplicationProxy(socks);

        int opened = 0;
        QtGatewaySocket socket;
        driscord::gateway::Socket::Handlers handlers;
        handlers.on_open = [&] { ++opened; };
        socket.open("ws://gateway.invalid:8080/gateway", "gw-token", std::move(handlers));
        QTRY_VERIFY_WITH_TIMEOUT(proxy.hasPendingConnections(), kWaitMs);
        auto* peer = proxy.nextPendingConnection();
        QTRY_VERIFY_WITH_TIMEOUT(peer->bytesAvailable() >= 3, kWaitMs);
        QCOMPARE(peer->read(3), QByteArray::fromHex("050100"));
        peer->write(QByteArray::fromHex("0500"));

        // SOCKS5 CONNECT with a domain name and port 8080, before the HTTP upgrade.
        const auto request = QByteArray::fromHex("050100030f") + "gateway.invalid" + QByteArray::fromHex("1f90");
        QTRY_VERIFY_WITH_TIMEOUT(peer->bytesAvailable() >= request.size(), kWaitMs);
        QCOMPARE(peer->read(request.size()), request);
        peer->write(QByteArray::fromHex("050000017f0000011f90"));
        gateway.handleConnection(peer);
        QTRY_COMPARE_WITH_TIMEOUT(opened, 1, kWaitMs);
        QVERIFY(gateway.hasPendingConnections());
        const auto connection = gateway.nextPendingConnection();
        QCOMPARE(connection->request().rawHeader("Authorization"), QByteArray("Bearer gw-token"));
        QCOMPARE(connection->requestUrl().path(), QStringLiteral("/gateway"));
        socket.close();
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

        GatewayServer server;
        QtGatewaySocket socket;
        int opened = 0;
        const auto handlers = [&] {
            driscord::gateway::Socket::Handlers h;
            h.on_open = [&] { ++opened; };
            return h;
        };

        set({});
        socket.open(server.url(), "gw-token-1", handlers());
        QTRY_COMPARE_WITH_TIMEOUT(opened, 1, kWaitMs);
        QCOMPARE(server.requests().size(), 1);
        const auto& first = server.requests().at(0);
        const QByteArray firstTrace = first.rawHeader("X-YaTraceId");
        const QByteArray firstSpan = first.rawHeader("X-YaSpanId");
        QCOMPARE(first.rawHeader("Authorization"), QByteArray("Bearer gw-token-1"));
        QVERIFY(validHex(firstTrace, 32));
        QVERIFY(validHex(firstSpan, 16));

        socket.open(server.url(), "gw-token-2", handlers());
        QTRY_COMPARE_WITH_TIMEOUT(opened, 2, kWaitMs);
        QCOMPARE(server.requests().size(), 2);
        const auto& second = server.requests().at(1);
        const QByteArray secondTrace = second.rawHeader("X-YaTraceId");
        const QByteArray secondSpan = second.rawHeader("X-YaSpanId");
        QCOMPARE(second.rawHeader("Authorization"), QByteArray("Bearer gw-token-2"));
        QVERIFY(validHex(secondTrace, 32));
        QVERIFY(validHex(secondSpan, 16));
        QVERIFY(secondTrace != firstTrace);
        QVERIFY(secondSpan != firstSpan);

        set("0");
        socket.open(server.url(), "gw-token-3", handlers());
        QTRY_COMPARE_WITH_TIMEOUT(opened, 3, kWaitMs);
        QCOMPARE(server.requests().size(), 3);
        const auto& disabled = server.requests().at(2);
        QVERIFY(!disabled.hasRawHeader("X-YaTraceId"));
        QVERIFY(!disabled.hasRawHeader("X-YaSpanId"));
        socket.close();
    }
};

QTEST_GUILESS_MAIN(TestQtGatewaySocket)
#include "test_qt_gateway_socket.moc"
