#include "api/ServerRoute.h"

#include <QNetworkProxyFactory>

#include <utility>

namespace {
    constexpr int kHttpsPort = 443;

    bool hasUserInfo(const QUrl& url) { return url.authority(QUrl::FullyEncoded).contains(u'@'); }

    QByteArray routingAuthority(QUrl origin) {
#ifdef Q_OS_WASM
        Q_UNUSED(origin);
        return {};
#else
        const auto host = origin.host(QUrl::EncodeUnicode);
        const auto path = origin.path(QUrl::FullyEncoded);
        // A scoped IPv6 literal identifies an interface, which is outside TLS peer identity.
        if (!origin.isValid() || origin.scheme() != QLatin1StringView("https") || host.isEmpty() ||
            host.contains(u'%') || origin.port(kHttpsPort) == 0 || hasUserInfo(origin) || origin.hasQuery() ||
            origin.hasFragment() || (!path.isEmpty() && path != QLatin1StringView("/")))
            return {};

        if (origin.port() == kHttpsPort)
            origin.setPort(-1);
        return origin.authority(QUrl::FullyEncoded).toLatin1();
#endif
    }

} // namespace

ServerRoute::ServerRoute(QUrl logicalOrigin)
    : m_origin(std::move(logicalOrigin))
    , m_authority(routingAuthority(m_origin)) {}

const QUrl& ServerRoute::origin() const { return m_origin; }

bool ServerRoute::available() const { return !m_authority.isEmpty(); }
QHostAddress ServerRoute::address() const {
    std::scoped_lock lock(m_mutex);
    return m_endpoint.address;
}
ServerRoute::DirectoryRoute ServerRoute::directoryRoute() const {
    std::scoped_lock lock(m_mutex);
    return m_directoryRoute;
}
ServerRoute::Endpoint ServerRoute::endpoint() const {
    std::scoped_lock lock(m_mutex);
    return m_endpoint;
}
std::optional<driscord::media::CallProxy> ServerRoute::callProxy(std::shared_ptr<ProxyTunnel>* tunnel) const {
    std::scoped_lock lock(m_mutex);
    if (tunnel)
        *tunnel = m_tunnel;
    return m_callProxy;
}

void ServerRoute::setCallProxy(std::optional<driscord::media::CallProxy> proxy, std::shared_ptr<ProxyTunnel> tunnel) {
    std::scoped_lock lock(m_mutex);
    const bool allTraffic = proxy && proxy->all_traffic;
    // Invalidate outstanding directory probes even if the proxy changes back
    // before their callbacks run. Calls-only profiles never route the directory.
    if (allTraffic || !m_directoryRoute.allowHostLookup)
        ++m_directoryRoute.revision;
    m_directoryRoute.allowHostLookup = !allTraffic;
    m_callProxy = std::move(proxy);
    m_tunnel = std::move(tunnel);
}

void ServerRoute::setAddress(const QHostAddress& address, QString label, QString region, int regionIndex) {
    std::scoped_lock lock(m_mutex);
    m_endpoint = {address, std::move(label), std::move(region), regionIndex};
}

QNetworkRequest ServerRoute::request(QNetworkRequest logicalRequest) const {
    return requestFor(std::move(logicalRequest), address());
}

QNetworkRequest ServerRoute::requestFor(QNetworkRequest logicalRequest, const QHostAddress& address) const {
    if (!available() || address.isNull())
        return logicalRequest;
    const auto& logicalUrl = logicalRequest.url();
    const auto peerName = m_origin.host(QUrl::EncodeUnicode);
    const bool secure =
        logicalUrl.scheme() == QLatin1StringView("https") || logicalUrl.scheme() == QLatin1StringView("wss");
    if (!logicalUrl.isValid() || !secure || logicalUrl.host(QUrl::EncodeUnicode) != peerName ||
        logicalUrl.port(kHttpsPort) != m_origin.port(kHttpsPort) || hasUserInfo(logicalUrl))
        return logicalRequest;

    auto wireUrl = logicalUrl;
    wireUrl.setHost(address.toString());
    logicalRequest.setUrl(wireUrl);
    logicalRequest.setPeerVerifyName(peerName);
    logicalRequest.setRawHeader("Host", m_authority);
    // Qt 6.11.3 derives HTTP/2 :authority from the wire URL rather than Host.
    logicalRequest.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    // Automatic redirects bypass this origin-to-address mapping. A redirect
    // requires its caller to validate the logical destination before resending.
    logicalRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    return logicalRequest;
}

std::expected<QNetworkProxy, QString> ServerRoute::webSocketProxy(const QUrl& url, bool system) {
    // Keep ws/wss: Qt's Linux resolver uses all_proxy for these schemes.
    const QNetworkProxyQuery query(url);
    const auto proxies =
        system ? QNetworkProxyFactory::systemProxyForQuery(query) : QNetworkProxyFactory::proxyForQuery(query);
    if (!proxies.isEmpty() && proxies.front().type() == QNetworkProxy::NoProxy)
        return proxies.front();

    for (const auto& proxy : proxies) {
        // Qt 6.11 reports only hostname lookup for socks5h, so QTcpSocket rejects it before connecting.
        if (proxy.type() == QNetworkProxy::Socks5Proxy &&
            proxy.capabilities() == QNetworkProxy::HostNameLookupCapability) {
            auto tunnel = proxy;
            tunnel.setCapabilities(proxy.capabilities() | QNetworkProxy::TunnelingCapability);
            return tunnel;
        }
        if ((proxy.type() == QNetworkProxy::HttpProxy || proxy.type() == QNetworkProxy::Socks5Proxy) &&
            proxy.capabilities().testFlag(QNetworkProxy::TunnelingCapability))
            return proxy;
    }

    // Qt may append NoProxy to the system result. Never bypass a configured proxy on failure.
    return std::unexpected(QStringLiteral("No configured proxy supports WebSocket tunneling"));
}

RouteNetworkAccessManager::RouteNetworkAccessManager(std::shared_ptr<ServerRoute> route, QObject* parent)
    : QNetworkAccessManager(parent)
    , m_route(std::move(route)) {}

QNetworkReply*
RouteNetworkAccessManager::createRequest(Operation operation, const QNetworkRequest& request, QIODevice* outgoingData) {
    return QNetworkAccessManager::createRequest(operation, m_route ? m_route->request(request) : request, outgoingData);
}
