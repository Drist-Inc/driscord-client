#include "api/ServerRoute.h"

#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QTest>

#include <atomic>
#include <thread>

class TestServerRoute final : public QObject {
    Q_OBJECT

private slots:
    void callProxyIsAnIndependentSnapshotAndCanBeDisabled() {
        using driscord::media::CallProxy;
        ServerRoute route(QUrl(QStringLiteral("https://chat.example.org")));
        QVERIFY(!route.callProxy());
        route.setCallProxy(CallProxy{
            .type = CallProxy::Type::Http,
            .host = "proxy.example.org",
            .port = 8080,
            .username = "alice",
            .password = "example",
        });
        const auto snapshot = route.callProxy();
        QVERIFY(snapshot.has_value());
        route.setAddress(QHostAddress(QStringLiteral("192.0.2.1")));
        QCOMPARE(route.callProxy()->host, std::string("proxy.example.org"));
        route.setCallProxy(CallProxy{});
        QVERIFY(route.callProxy().has_value());
        QCOMPARE(route.callProxy()->port, 0);
        route.setCallProxy(std::nullopt);
        QVERIFY(!route.callProxy());
        QCOMPARE(snapshot->type, CallProxy::Type::Http);
        QCOMPARE(snapshot->port, 8080);
        QCOMPARE(route.address(), QHostAddress(QStringLiteral("192.0.2.1")));
    }

    void directoryLookupIsInvalidatedWhenTheApplicationRouteChanges() {
        using driscord::media::CallProxy;
        ServerRoute route(QUrl(QStringLiteral("https://chat.example.org")));
        const auto initial = route.directoryRoute();
        QVERIFY(initial.allowHostLookup);
        CallProxy settings;
        settings.host = "proxy.test";
        settings.port = 1080;
        route.setCallProxy(settings);
        QVERIFY(route.directoryRoute() == initial); // Calls-only keeps directory traffic unchanged.
        settings.all_traffic = true;
        route.setCallProxy(settings);
        const auto proxied = route.directoryRoute();
        QVERIFY(!proxied.allowHostLookup);
        QVERIFY(proxied != initial);
        CallProxy blocked;
        blocked.all_traffic = true;
        route.setCallProxy(blocked);
        QVERIFY(!route.directoryRoute().allowHostLookup);
        QVERIFY(route.directoryRoute() != proxied);
        route.setCallProxy(std::nullopt);
        QVERIFY(route.directoryRoute().allowHostLookup);
        QVERIFY(route.directoryRoute() != initial); // Ignore answers pending since before the switch.
    }

    void webSocketProxyUsesTheRoutedUrlAndKeepsSystemPolicy() {
        class Factory final : public QNetworkProxyFactory {
        public:
            QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& query) override {
                url = query.url();
                return proxies;
            }

            QUrl url;
            QList<QNetworkProxy> proxies;
        };
        auto* factory = new Factory;
        QNetworkProxyFactory::setApplicationProxyFactory(factory);
        const auto restore = qScopeGuard([] { QNetworkProxyFactory::setApplicationProxyFactory(nullptr); });

        ServerRoute route(QUrl(QStringLiteral("https://chat.example.org:8443")));
        route.setAddress(QHostAddress(QStringLiteral("192.0.2.1")));
        const auto request =
            route.request(QNetworkRequest(QUrl(QStringLiteral("wss://chat.example.org:8443/gateway"))));
        const QNetworkProxy cache(QNetworkProxy::HttpCachingProxy, QStringLiteral("cache.invalid"), 3128);
        const QNetworkProxy tunnel(QNetworkProxy::HttpProxy,
                                   QStringLiteral("proxy.invalid"),
                                   8080,
                                   QStringLiteral("user"),
                                   QStringLiteral("password"));
        const QNetworkProxy direct(QNetworkProxy::NoProxy);
        factory->proxies = {cache, tunnel, direct};
        const auto selected = ServerRoute::webSocketProxy(request.url());
        QVERIFY(selected.has_value());
        QCOMPARE(*selected, tunnel);
        QCOMPARE(factory->url, QUrl(QStringLiteral("wss://192.0.2.1:8443/gateway")));

        factory->proxies = {direct, tunnel};
        const auto excluded = ServerRoute::webSocketProxy(request.url());
        QVERIFY(excluded.has_value());
        QCOMPARE(excluded->type(), QNetworkProxy::NoProxy);

        factory->proxies = {cache, direct};
        QVERIFY(!ServerRoute::webSocketProxy(request.url()));
    }

    void canonicalDnsByDefault() {
        ServerRoute route(QUrl(QStringLiteral("https://api.driscord.org")));
        QVERIFY(route.available());
        QVERIFY(route.address().isNull());
        QNetworkRequest request(QUrl(QStringLiteral("https://api.driscord.org/api/me")));
        request.setRawHeader("Authorization", "Bearer example");
        QCOMPARE(route.request(request), request);
    }

    void secureRequestsRetainLogicalIdentity_data() {
        QTest::addColumn<QString>("origin");
        QTest::addColumn<QString>("url");
        QTest::addColumn<QString>("address");
        QTest::addColumn<QString>("wire");
        QTest::addColumn<QString>("peerName");
        QTest::addColumn<QString>("authority");
        QTest::newRow("https") << "https://api.driscord.org" << "https://api.driscord.org/api/me?cursor=123"
                               << "192.0.2.11" << "https://192.0.2.11/api/me?cursor=123"
                               << "api.driscord.org" << "api.driscord.org";
        QTest::newRow("wss") << "https://api.driscord.org:443" << "wss://api.driscord.org/gateway?protocol=1"
                             << "192.0.2.12" << "wss://192.0.2.12/gateway?protocol=1"
                             << "api.driscord.org" << "api.driscord.org";
        QTest::newRow("explicit-default-request-port")
            << "https://api.driscord.org" << "https://api.driscord.org:443/healthz"
            << "192.0.2.13" << "https://192.0.2.13:443/healthz"
            << "api.driscord.org" << "api.driscord.org";
        QTest::newRow("ipv6-target") << "https://api.driscord.org" << "https://api.driscord.org/api/me"
                                     << "2001:db8::10" << "https://[2001:db8::10]/api/me"
                                     << "api.driscord.org" << "api.driscord.org";
        QTest::newRow("self-host-https") << "https://chat.example.org" << "https://chat.example.org/api/me"
                                         << "192.0.2.14" << "https://192.0.2.14/api/me"
                                         << "chat.example.org" << "chat.example.org";
        QTest::newRow("self-host-wss-port") << "https://CHAT.example.org:8443/" << "wss://chat.example.org:8443/gateway"
                                            << "2001:db8::11" << "wss://[2001:db8::11]:8443/gateway"
                                            << "chat.example.org" << "chat.example.org:8443";
        QTest::newRow("ipv6-origin-port") << "https://[2001:db8::20]:8443" << "https://[2001:db8::20]:8443/api/me"
                                          << "192.0.2.15" << "https://192.0.2.15:8443/api/me"
                                          << "2001:db8::20" << "[2001:db8::20]:8443";
        QTest::newRow("idn") << QStringLiteral("https://b\u00fccher.de") << "https://xn--bcher-kva.de/api/me"
                             << "192.0.2.16" << "https://192.0.2.16/api/me"
                             << "xn--bcher-kva.de" << "xn--bcher-kva.de";
    }

    void secureRequestsRetainLogicalIdentity() {
        QFETCH(QString, origin);
        QFETCH(QString, url);
        QFETCH(QString, address);
        QFETCH(QString, wire);
        QFETCH(QString, peerName);
        QFETCH(QString, authority);
        ServerRoute route{QUrl(origin)};
        QVERIFY(route.available());
        route.setAddress(QHostAddress(address));
        QNetworkRequest original{QUrl(url)};
        original.setRawHeader("Authorization", "Bearer example");
        original.setRawHeader("Range", "bytes=5-9");
        original.setTransferTimeout(5000);
        const auto mapped = route.request(original);
        QCOMPARE(mapped.url(), QUrl(wire));
        QCOMPARE(mapped.peerVerifyName(), peerName);
        QCOMPARE(mapped.rawHeader("Host"), authority.toLatin1());
        QCOMPARE(mapped.rawHeader("Authorization"), original.rawHeader("Authorization"));
        QCOMPARE(mapped.rawHeader("Range"), original.rawHeader("Range"));
        QCOMPARE(mapped.transferTimeout(), original.transferTimeout());
        QCOMPARE(mapped.attribute(QNetworkRequest::Http2AllowedAttribute).toBool(), false);
        QCOMPARE(mapped.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
                 int(QNetworkRequest::ManualRedirectPolicy));
        QCOMPARE(original.url(), QUrl(url));
        QCOMPARE(route.request(mapped), mapped);
    }

    void originBoundary_data() {
        QTest::addColumn<QString>("origin");
        QTest::addColumn<QString>("url");
        QTest::addColumn<bool>("available");
        QTest::newRow("foreign") << "https://api.driscord.org" << "https://example.org/api/me" << true;
        QTest::newRow("subdomain") << "https://api.driscord.org" << "https://cdn.api.driscord.org/file" << true;
        QTest::newRow("http") << "https://api.driscord.org" << "http://api.driscord.org/api/me" << true;
        QTest::newRow("ws") << "https://api.driscord.org" << "ws://api.driscord.org/gateway" << true;
        QTest::newRow("other-port") << "https://api.driscord.org" << "https://api.driscord.org:8443/api/me" << true;
        QTest::newRow("userinfo") << "https://api.driscord.org" << "https://alice@api.driscord.org/api/me" << true;
        QTest::newRow("empty-userinfo") << "https://api.driscord.org" << "https://@api.driscord.org/api/me" << true;
        QTest::newRow("self-host-foreign") << "https://chat.example.org" << "https://api.driscord.org/api/me" << true;
        QTest::newRow("local") << "http://127.0.0.1:9003" << "http://127.0.0.1:9003/api/me" << false;
        QTest::newRow("configured-port") << "https://chat.example.org:8443" << "wss://chat.example.org/gateway" << true;
        QTest::newRow("configured-zero-port")
            << "https://chat.example.org:0" << "https://chat.example.org:0/api/me" << false;
        QTest::newRow("configured-path") << "https://api.driscord.org/custom"
                                         << "https://api.driscord.org/custom/api/me" << false;
        QTest::newRow("configured-query") << "https://chat.example.org/?" << "https://chat.example.org/api/me" << false;
        QTest::newRow("configured-fragment")
            << "https://chat.example.org/#" << "https://chat.example.org/api/me" << false;
        QTest::newRow("configured-userinfo")
            << "https://alice:secret@chat.example.org" << "https://chat.example.org/api/me" << false;
        QTest::newRow("configured-empty-userinfo")
            << "https://@chat.example.org" << "https://chat.example.org/api/me" << false;
        QTest::newRow("configured-no-host") << "https:///" << "https:///api/me" << false;
        QTest::newRow("configured-ipv6-zone")
            << "https://[fe80::1%25eth0]" << "https://[fe80::1%25eth0]/api/me" << false;
    }

    void originBoundary() {
        QFETCH(QString, origin);
        QFETCH(QString, url);
        QFETCH(bool, available);
        ServerRoute route{QUrl(origin)};
        route.setAddress(QHostAddress(QStringLiteral("192.0.2.20")));
        QCOMPARE(route.available(), available);
        const QNetworkRequest request{QUrl(url)};
        QCOMPARE(route.request(request), request);
    }

    void explicitProbeDoesNotChangeCurrentAddress() {
        ServerRoute route(QUrl(QStringLiteral("https://api.driscord.org/")));
        const QHostAddress first(QStringLiteral("192.0.2.1"));
        const QHostAddress second(QStringLiteral("192.0.2.2"));
        route.setAddress(first);
        const QNetworkRequest request(QUrl(QStringLiteral("https://api.driscord.org/healthz")));
        QCOMPARE(route.requestFor(request, second).url().host(), second.toString());
        QCOMPARE(route.address(), first);
        QCOMPARE(route.request(request).url().host(), first.toString());
        QCOMPARE(route.requestFor(request, QHostAddress()), request);
        route.setAddress(QHostAddress());
        QCOMPARE(route.request(request), request);
    }

    void separateInstancesAndConcurrentSnapshots() {
        ServerRoute route(QUrl(QStringLiteral("https://api.driscord.org")));
        ServerRoute other(QUrl(QStringLiteral("https://api.driscord.org")));
        const QHostAddress first(QStringLiteral("192.0.2.1"));
        const QHostAddress second(QStringLiteral("2001:db8::2"));
        route.setAddress(first);
        const QNetworkRequest request(QUrl(QStringLiteral("https://api.driscord.org/healthz")));
        std::atomic<bool> invalid = false;
        std::jthread reader([&] {
            for (int i = 0; i < 10'000; ++i) {
                const auto snapshot = route.request(request);
                const auto host = snapshot.url().host();
                if ((host != first.toString() && host != second.toString()) ||
                    snapshot.peerVerifyName() != QStringLiteral("api.driscord.org"))
                    invalid = true;
            }
        });
        for (int i = 0; i < 10'000; ++i) route.setAddress(i % 2 ? first : second);
        reader.join();
        QVERIFY(!invalid.load());
        QVERIFY(other.address().isNull());
        QCOMPARE(other.request(request), request);
    }

    void networkManagerUsesCurrentRoute() {
        auto route = std::make_shared<ServerRoute>(QUrl(QStringLiteral("https://chat.example.org:8443")));
        RouteNetworkAccessManager network(route);
        network.setProxy(QNetworkProxy::NoProxy);
        route->setAddress(QHostAddress::LocalHost);
        const QNetworkRequest request(QUrl(QStringLiteral("https://chat.example.org:8443/healthz")));
        auto* reply = network.get(request);
        QCOMPARE(reply->request().url().host(), QStringLiteral("127.0.0.1"));
        QCOMPARE(reply->request().url().port(), 8443);
        QCOMPARE(reply->request().peerVerifyName(), QStringLiteral("chat.example.org"));
        QCOMPARE(reply->request().rawHeader("Host"), QByteArray("chat.example.org:8443"));
        reply->abort();
        reply->deleteLater();
    }
};

QTEST_GUILESS_MAIN(TestServerRoute)
#include "test_server_route.moc"
