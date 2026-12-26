#pragma once

#include "../../core/media/call_proxy.hpp"
#include <QObject>
#include <memory>

class ProxyTunnel final : public QObject {
    Q_OBJECT
public:
    static std::shared_ptr<ProxyTunnel> start(const driscord::media::CallProxy& link);
    const driscord::media::CallProxy& endpoint() const { return m_endpoint; }

signals:
    void ready();
    void failed();

private:
    driscord::media::CallProxy m_endpoint;
};
