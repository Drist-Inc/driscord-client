#include "api/CallProxyRoute.h"

#include "api/ServerRoute.h"

#include <QHostAddress>

namespace call_proxy {
    using driscord::media::CallProxy;

    CallProxy resolve(const QUrl& origin, CallProxy proxy) {
        if (proxy.type != CallProxy::Type::System)
            return proxy;

        auto url = origin;
        url.setScheme(origin.scheme() == QStringLiteral("http") ? QStringLiteral("ws") : QStringLiteral("wss"));
        url.setPath(QStringLiteral("/gateway/livekit/rtc"));
        const auto selected = ServerRoute::webSocketProxy(url, true);
        if (!selected ||
            (selected->type() != QNetworkProxy::Socks5Proxy && selected->type() != QNetworkProxy::HttpProxy))
            return {};

        const auto host = selected->hostName();
        QHostAddress ip;
        return {
            .type = selected->type() == QNetworkProxy::Socks5Proxy ? CallProxy::Type::Socks5 : CallProxy::Type::Http,
            .host = ip.setAddress(host) ? ip.toString().toStdString() : QUrl::toAce(host).toStdString(),
            .port = selected->port(),
            .username = selected->user().toStdString(),
            .password = selected->password().toStdString(),
        };
    }

    bool valid(const CallProxy& proxy) {
        return !proxy.host.empty() && proxy.port != 0 &&
               (proxy.type == CallProxy::Type::Socks5 || proxy.type == CallProxy::Type::Http);
    }

    QNetworkProxy tunnel(const CallProxy& proxy) {
        return QNetworkProxy(proxy.type == CallProxy::Type::Socks5 ? QNetworkProxy::Socks5Proxy
                                                                   : QNetworkProxy::HttpProxy,
                             QString::fromStdString(proxy.host),
                             proxy.port,
                             QString::fromStdString(proxy.username),
                             QString::fromStdString(proxy.password));
    }
} // namespace call_proxy
