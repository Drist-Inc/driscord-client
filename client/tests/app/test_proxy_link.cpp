#include "api/ProxyLink.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTest>

namespace {
    const QString kReality =
        QStringLiteral("vless://bf000d23-0752-40b4-affe-68f7707a9661@node.example.com:8443?security=reality"
                       "&encryption=none&pbk=jNXHt1yRo0vDuchQlIP6Z0ZvjT3KtzVI-T4E7RoLJS0&sni=front.example.com");
    const QString kVision =
        kReality + "&type=tcp&flow=xtls-rprx-vision&fp=firefox&sid=0123456789abcdef&spx=%2F&headerType=none#Test node";
    const QString kGrpc = kReality + "&type=grpc&serviceName=test%2Dservice&mode=gun&alpn=h2";
    const QString kHy2 =
        QStringLiteral("hysteria2://test:abc%40%3A%23+%2523@[2001:db8::1]:9443/?sni=host.example.org&insecure=0"
                       "&obfs=salamander&obfs-password=test%26%3D%2B%22#ignored");
    const QString kAlias = QStringLiteral("hy2://credential@example.com?obfs=gecko&obfs-password=test&alpn=h3");

    QByteArray config(const QString& uri) { return proxy_link::config(uri, 24123, "local-user", "local-pass"); }

    QJsonObject outbound(const QString& uri) {
        return QJsonDocument::fromJson(config(uri)).object().value("outbounds").toArray().at(0).toObject();
    }
} // namespace

class TestProxyLink final : public QObject {
    Q_OBJECT

private slots:
    void localSocksIsAuthenticatedAndHasOneRoute() {
        const auto bytes = config(kVision);
        QVERIFY(!bytes.contains("Test node"));
        QVERIFY(!bytes.contains("vless://"));
        const auto root = QJsonDocument::fromJson(bytes).object();
        QVERIFY(root.value("log").toObject().value("disabled").toBool());
        const auto inputs = root.value("inbounds").toArray();
        QCOMPARE(inputs.size(), 1);
        const auto in = inputs.at(0).toObject();
        QCOMPARE(in["type"].toString(), "socks");
        QCOMPARE(in["listen"].toString(), "127.0.0.1");
        QCOMPARE(in["listen_port"].toInt(), 24123);
        const auto users = in["users"].toArray();
        QCOMPARE(users.size(), 1);
        QCOMPARE(users.at(0).toObject()["username"].toString(), "local-user");
        QCOMPARE(users.at(0).toObject()["password"].toString(), "local-pass");
        QCOMPARE(root["outbounds"].toArray().size(), 1);
        QCOMPARE(root["route"].toObject()["final"].toString(), "proxy");
        QCOMPARE(outbound(kVision)["tag"].toString(), "proxy");
    }

    void realityVision() {
        QVERIFY(proxy_link::valid(kVision));
        const auto out = outbound(kVision);
        QCOMPARE(out["type"].toString(), "vless");
        QCOMPARE(out["server"].toString(), "node.example.com");
        QCOMPARE(out["server_port"].toInt(), 8443);
        QCOMPARE(out["uuid"].toString(), "bf000d23-0752-40b4-affe-68f7707a9661");
        QCOMPARE(out["flow"].toString(), "xtls-rprx-vision");
        QVERIFY(!out.contains("network"));
        const auto tls = out["tls"].toObject();
        QVERIFY(tls["enabled"].toBool());
        QCOMPARE(tls["server_name"].toString(), "front.example.com");
        QVERIFY(tls["utls"].toObject()["enabled"].toBool());
        QCOMPARE(tls["utls"].toObject()["fingerprint"].toString(), "firefox");
        const auto reality = tls["reality"].toObject();
        QVERIFY(reality["enabled"].toBool());
        QCOMPARE(reality["public_key"].toString(), "jNXHt1yRo0vDuchQlIP6Z0ZvjT3KtzVI-T4E7RoLJS0");
        QCOMPARE(reality["short_id"].toString(), "0123456789abcdef");
        QVERIFY(proxy_link::valid(kReality + "&type=raw&sid=&alpn=h2%2Chttp%2F1.1"));
    }

    void grpc() {
        const auto out = outbound(kGrpc);
        QCOMPARE(out["transport"].toObject()["type"].toString(), "grpc");
        QCOMPARE(out["transport"].toObject()["service_name"].toString(), "test-service");
        QCOMPARE(out["tls"].toObject()["utls"].toObject()["fingerprint"].toString(), "chrome");
    }

    void hysteriaCredentialsAreDecodedExactlyOnce() {
        const auto out = outbound(kHy2);
        QCOMPARE(out["type"].toString(), "hysteria2");
        QCOMPARE(out["server"].toString(), "2001:db8::1");
        QCOMPARE(out["server_port"].toInt(), 9443);
        QCOMPARE(out["password"].toString(), "test:abc@:#+%23");
        QCOMPARE(out["obfs"].toObject()["type"].toString(), "salamander");
        QCOMPARE(out["obfs"].toObject()["password"].toString(), "test&=+\"");
        QCOMPARE(out["tls"].toObject()["server_name"].toString(), "host.example.org");
        QVERIFY(out["tls"].toObject()["enabled"].toBool());
        QVERIFY(!out["tls"].toObject().contains("insecure"));
        QCOMPARE(outbound(kAlias)["server_port"].toInt(), 443);
        QCOMPARE(outbound(kAlias)["obfs"].toObject()["type"].toString(), "gecko");
    }

    void invalidLinksFailClosed() {
        const QStringList invalid{"",
                                  "https://test@host",
                                  "hy2://host",
                                  "hy2://test@:443",
                                  "hy2://test@host:0",
                                  "hy2://test@host:65536",
                                  "hy2://test@host/path",
                                  "hy2://te%0Ast@host",
                                  "hy2://te%00st@host",
                                  "hy2://te%zzst@host",
                                  "hy2://test@host?insecure=1",
                                  "hy2://test@host?pinSHA256=abcd",
                                  "hy2://test@host?sni=a&sni=b",
                                  "hy2://test@host?sni=invalid%2Fdomain",
                                  "hy2://test@host?obfs=salamander",
                                  "hy2://test@host?obfs-password=x",
                                  "hy2://test@host?obfs=unknown&obfs-password=x",
                                  "hy2://test@host?unknown=1",
                                  QString(kReality).replace("security=reality", "security=tls"),
                                  QString(kReality).replace("pbk=", "pbk=bad"),
                                  QString(kReality).replace("bf000d23", "bad"),
                                  QString(kReality).replace("encryption=none", "encryption=x"),
                                  kReality + "&type=xhttp",
                                  kReality + "&flow=unknown",
                                  kReality + "&sid=xyz",
                                  kReality + "&sid=123",
                                  kReality + "&sid=0123456789abcdef00",
                                  kReality + "&fp=bad",
                                  kReality + "&sni=duplicate",
                                  kReality + "&spx=%2Fcustom",
                                  kGrpc + "&flow=xtls-rprx-vision",
                                  kReality + "&type=grpc&mode=multi"};
        for (const auto& uri : invalid) {
            QVERIFY(!proxy_link::valid(uri));
            QVERIFY(config(uri).isEmpty());
        }
    }

    void refusesMissingOrInvalidLocalCredentials() {
        QVERIFY(proxy_link::config(kAlias, 0, "test", "test").isEmpty());
        QVERIFY(proxy_link::config(kAlias, 1, {}, "test").isEmpty());
        QVERIFY(proxy_link::config(kAlias, 1, "test", {}).isEmpty());
        QVERIFY(proxy_link::config(kAlias, 1, "test", QString(256, 'x')).isEmpty());
        QVERIFY(proxy_link::config(kAlias, 1, "test", "pw\n").isEmpty());
    }

    void singBoxAcceptsGeneratedConfigurations() {
        const auto binary = qEnvironmentVariable("DRISCORD_SING_BOX");
        if (binary.isEmpty())
            QSKIP("Set DRISCORD_SING_BOX to check generated configurations with sing-box");
        for (const auto& link : {kVision, kReality, kGrpc, kHy2, kAlias}) {
            QProcess process;
            process.start(binary, {"check", "-c", "stdin"});
            QVERIFY(process.waitForStarted(5000));
            const auto bytes = config(link);
            QVERIFY(!bytes.isEmpty());
            QCOMPARE(process.write(bytes), bytes.size());
            process.closeWriteChannel();
            QVERIFY(process.waitForFinished(5000));
            QCOMPARE(process.exitStatus(), QProcess::NormalExit);
            QCOMPARE(process.exitCode(), 0);
        }
    }
};

QTEST_GUILESS_MAIN(TestProxyLink)
#include "test_proxy_link.moc"
