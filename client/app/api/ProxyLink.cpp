#include "api/ProxyLink.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

#include <algorithm>

namespace proxy_link {
    namespace {
        using Parameters = QMap<QString, QString>;

        bool clean(const QString& text) {
            return text.isValidUtf16() && std::ranges::none_of(text, [](QChar c) {
                       return c.category() == QChar::Other_Control || c == QChar::ReplacementCharacter;
                   });
        }

        QString domain(const QString& name) {
            const auto ace = QUrl::toAce(name);
            if (ace.isEmpty() || ace.contains('_') || ace.startsWith('.') || ace.endsWith('.') ||
                !QHostAddress(name).isNull())
                return {};
            return QString::fromLatin1(ace);
        }

        bool reality(Parameters& params, const QString& auth, QJsonObject& out, QJsonObject& tls) {
            const auto uuid = QUuid::fromString(auth);
            if (uuid.isNull() || uuid.toString(QUuid::WithoutBraces) != auth.toLower() ||
                params.take("security") != "reality" || params.value("encryption", "none") != "none")
                return false;
            params.remove("encryption");

            const auto key = params.take("pbk").toLatin1();
            const auto bytes =
                QByteArray::fromBase64(key, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
            const auto sid = params.take("sid").toLatin1();
            if (bytes.size() != 32 ||
                bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != key ||
                sid.size() > 16 || QByteArray::fromHex(sid).toHex() != sid.toLower())
                return false;
            const auto spx = params.take("spx");
            if (!spx.isEmpty() && spx != "/")
                return false;

            static const QStringList fingerprints{"chrome",
                                                  "firefox",
                                                  "edge",
                                                  "safari",
                                                  "360",
                                                  "qq",
                                                  "ios",
                                                  "android",
                                                  "random",
                                                  "randomized"};
            const auto fingerprint = params.contains("fp") ? params.take("fp") : QStringLiteral("chrome");
            if (!fingerprints.contains(fingerprint))
                return false;
            tls["utls"] = QJsonObject{{"enabled", true}, {"fingerprint", fingerprint}};
            tls["reality"] = QJsonObject{{"enabled", true},
                                         {"public_key", QString::fromLatin1(key)},
                                         {"short_id", QString::fromLatin1(sid)}};
            out["uuid"] = auth;

            const auto type = params.take("type");
            const auto flow = params.take("flow");
            if (type == "grpc") {
                const auto service = params.take("serviceName");
                const auto mode = params.take("mode");
                if (!flow.isEmpty() || service.isEmpty() || (!mode.isEmpty() && mode != "gun"))
                    return false;
                out["transport"] = QJsonObject{{"type", "grpc"}, {"service_name", service}};
            } else {
                const auto header = params.take("headerType");
                if ((!type.isEmpty() && type != "tcp" && type != "raw") || (!header.isEmpty() && header != "none") ||
                    (!flow.isEmpty() && flow != "xtls-rprx-vision"))
                    return false;
                if (!flow.isEmpty())
                    out["flow"] = flow;
            }
            if (params.contains("alpn")) {
                const auto protocols = params.take("alpn").split(',');
                for (const auto& protocol : protocols)
                    if (protocol != "h2" && protocol != "http/1.1")
                        return false;
                if (type == "grpc" && !protocols.contains("h2"))
                    return false;
                tls["alpn"] = QJsonArray::fromStringList(protocols);
            }
            return true;
        }

        bool hysteria(Parameters& params, const QString& auth, QJsonObject& out, QJsonObject& tls) {
#if defined(DRISCORD_TEST_PROXY_CA)
            // Go on Windows ignores SSL_CERT_FILE. Trust the ephemeral CA only in the E2E binary.
            if (const auto cert = qEnvironmentVariable("SSL_CERT_FILE"); !cert.isEmpty())
                tls["certificate_path"] = cert;
#endif
            // pinSHA256 pins the certificate, not the public key. Reject unsupported pins and never disable verification.
            const auto insecure = params.take("insecure");
            if (!insecure.isEmpty() && insecure != "0" && insecure != "false")
                return false;
            const auto obfs = params.take("obfs");
            if (!obfs.isEmpty()) {
                const auto password = params.take("obfs-password");
                if ((obfs != "salamander" && obfs != "gecko") || password.isEmpty())
                    return false;
                out["obfs"] = QJsonObject{{"type", obfs}, {"password", password}};
            }
            if (params.contains("alpn")) {
                if (params.take("alpn") != "h3")
                    return false;
                tls["alpn"] = QJsonArray{"h3"};
            }
            out["password"] = auth;
            return true;
        }

        QJsonObject outbound(const QString& uri) {
            if (uri.size() > 8192 || !clean(uri))
                return {};
            // A display name is not part of the connection and can contain spaces or emoji.
            const QUrl url(uri.section('#', 0, 0), QUrl::StrictMode);
            const bool vless = url.scheme() == "vless";
            const int port = url.port(vless ? -1 : 443);
            if (!url.isValid() || (!vless && url.scheme() != "hy2" && url.scheme() != "hysteria2") || port <= 0 ||
                (!url.path().isEmpty() && url.path() != "/") || url.host().contains('%'))
                return {};
            const auto host = url.host();
            const auto server = QHostAddress(host).isNull() ? domain(host) : host;
            const auto auth = QUrl::fromPercentEncoding(url.userInfo(QUrl::FullyEncoded).toLatin1());
            if (server.isEmpty() || auth.isEmpty() || !clean(auth))
                return {};

            Parameters params;
            const auto items = QUrlQuery(url).queryItems(QUrl::FullyDecoded);
            for (const auto& [key, value] : items) {
                if (key.isEmpty() || params.contains(key) || !clean(value))
                    return {};
                params.insert(key, value);
            }
            QJsonObject tls{{"enabled", true}};
            if (vless || params.contains("sni")) {
                const auto sni = domain(params.contains("sni") ? params.take("sni") : host);
                if (sni.isEmpty())
                    return {};
                tls["server_name"] = sni;
            }
            QJsonObject out{{"type", vless ? "vless" : "hysteria2"},
                            {"tag", "proxy"},
                            {"server", server},
                            {"server_port", port}};
            const bool ok = vless ? reality(params, auth, out, tls) : hysteria(params, auth, out, tls);
            if (!ok || !params.isEmpty())
                return {};
            out["tls"] = tls;
            return out;
        }
    } // namespace

    bool valid(const QString& uri) { return !outbound(uri).isEmpty(); }

    QByteArray config(const QString& uri, quint16 port, const QString& username, const QString& password) {
        const auto credential = [](const QString& value) {
            return !value.isEmpty() && clean(value) && value.toUtf8().size() <= 255;
        };
        if (!port || !credential(username) || !credential(password))
            return {};
        const auto out = outbound(uri);
        if (out.isEmpty())
            return {};
        const QJsonObject user{{"username", username}, {"password", password}};
        const QJsonObject in{{"type", "socks"},
                             {"listen", "127.0.0.1"},
                             {"listen_port", port},
                             {"users", QJsonArray{user}}};
        QJsonObject root{{"log", QJsonObject{{"disabled", true}}},
                         {"inbounds", QJsonArray{in}},
                         {"outbounds", QJsonArray{out}},
                         {"route", QJsonObject{{"final", "proxy"}}}};
        if (QHostAddress(out["server"].toString()).isNull())
            root["dns"] = QJsonObject{{"servers", QJsonArray{QJsonObject{{"type", "local"}}}}};
        return QJsonDocument(root).toJson(QJsonDocument::Compact);
    }
} // namespace proxy_link
