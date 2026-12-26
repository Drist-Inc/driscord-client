#pragma once

#include "../../core/media/call_proxy.hpp"
#include <QObject>
#include <QPointer>
#include <functional>
#include <memory>

class QProcess;

class ProxyTunnel final : public QObject {
    Q_OBJECT
public:
    enum class State
    {
        Starting,
        Ready,
        Stopped
    };
    static std::shared_ptr<ProxyTunnel> prepare(const driscord::media::CallProxy& link);
    void start();
    void stop();
    State state() const { return m_state; }
    const driscord::media::CallProxy& endpoint() const { return m_endpoint; }

signals:
    void ready();
    void failed();

private:
    void launchWhenIdle();
    QString m_version;
    State m_state = State::Starting;
    QPointer<QProcess> m_process;
    std::function<void()> m_launch;
    driscord::media::CallProxy m_endpoint;
};
