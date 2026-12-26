#include "api/ProxyManager.h"

#include "api/CallProxyRoute.h"
#include "api/ProxyTunnel.h"
#include "api/ServerRoute.h"

#include <QNetworkProxyFactory>

ProxyManager::ProxyManager(std::shared_ptr<ServerRoute> route, QObject* parent)
    : QObject(parent)
    , m_route(std::move(route)) {}

ProxyManager::~ProxyManager() {
    if (m_tunnel)
        m_tunnel->stop();
    restoreSystem();
}

bool ProxyManager::hasDrainingTunnel() const {
    auto previous = m_draining.lock();
    return previous && previous->state() == ProxyTunnel::State::Ready;
}

bool ProxyManager::matchesLink(const Proxy& proxy) const {
    return m_tunnel && m_configured && m_configured->type == Proxy::Type::Link && proxy.type == Proxy::Type::Link &&
           m_configured->link == proxy.link;
}

void ProxyManager::restoreSystem() {
    if (m_overridden) {
        // main.cpp enables the system factory at desktop startup.
        QNetworkProxyFactory::setUseSystemConfiguration(true);
        m_overridden = false;
    }
}

bool ProxyManager::apply(std::optional<Proxy> settings, std::shared_ptr<ProxyTunnel> tunnel) {
    auto effective = settings;
    if (settings && settings->type == Proxy::Type::Link) {
        if (!tunnel)
            tunnel = ProxyTunnel::prepare(*settings);
        if (!tunnel)
            return false;
        effective = tunnel->endpoint();
    }
    const bool applicationRoute = m_overridden || (effective && effective->all_traffic);
    if (applicationRoute) {
        if (auto previous = m_draining.lock())
            previous->stop();
        m_draining.reset();
    }
    if (m_tunnel) {
        m_tunnel->disconnect(this);
        // Calls-only edits leave the current socket in charge of the old tunnel's lifetime.
        // Its replacement will wait for that process to exit before launching.
        if (!applicationRoute && m_tunnel->state() == ProxyTunnel::State::Ready)
            m_draining = m_tunnel;
        else
            m_tunnel->stop();
    }
    m_configured = std::move(settings);
    m_tunnel = std::move(tunnel);
    if (m_tunnel) {
        connect(m_tunnel.get(), &ProxyTunnel::ready, this, &ProxyManager::routeReady);
        connect(m_tunnel.get(), &ProxyTunnel::failed, this, [this] {
            Proxy blocked;
            blocked.all_traffic = m_configured->all_traffic;
            m_route->setCallProxy(blocked);
            if (blocked.all_traffic)
                QNetworkProxy::setApplicationProxy(
                    QNetworkProxy(QNetworkProxy::Socks5Proxy, QStringLiteral("127.0.0.1"), 1));
            emit routeReady();
        });
    }
    if (effective && effective->all_traffic) {
        *effective = call_proxy::resolve(m_route->origin(), std::move(*effective));
        effective->all_traffic = true;
        QNetworkProxy::setApplicationProxy(
            call_proxy::valid(*effective) ? call_proxy::tunnel(*effective)
                                          : QNetworkProxy(QNetworkProxy::Socks5Proxy, QStringLiteral("127.0.0.1"), 1));
        m_overridden = true;
    } else {
        restoreSystem();
    }
    const bool replaceTransports = applicationRoute && m_route->callProxy() != effective;
    m_route->setCallProxy(std::move(effective), m_tunnel);
    if (replaceTransports)
        emit applicationRouteChanged();
    else if (m_tunnel && hasDrainingTunnel())
        emit releasePreviews();
    if (m_tunnel)
        m_tunnel->start();
    return true;
}
