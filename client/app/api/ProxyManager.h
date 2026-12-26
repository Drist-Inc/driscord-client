#pragma once
#include "../../core/media/call_proxy.hpp"

#include <QObject>
#include <memory>
#include <optional>

class ServerRoute;
class ProxyTunnel;

class ProxyManager final : public QObject {
    Q_OBJECT
    using Proxy = driscord::media::CallProxy;

public:
    ProxyManager(std::shared_ptr<ServerRoute> route, QObject* parent);
    ~ProxyManager() override;
    const std::shared_ptr<ProxyTunnel>& tunnel() const { return m_tunnel; }
    bool hasDrainingTunnel() const;
    bool matchesLink(const Proxy& proxy) const;
    bool apply(std::optional<Proxy> settings, std::shared_ptr<ProxyTunnel> tunnel = {});

signals:
    void applicationRouteChanged();
    void releasePreviews();
    void routeReady();

private:
    void restoreSystem();
    std::shared_ptr<ServerRoute> m_route;
    std::optional<Proxy> m_configured;
    std::shared_ptr<ProxyTunnel> m_tunnel;
    std::weak_ptr<ProxyTunnel> m_draining;
    bool m_overridden = false;
};
