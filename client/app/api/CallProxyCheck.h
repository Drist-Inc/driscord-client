#pragma once

#include "../../core/media/call_proxy.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include <memory>

class QTcpSocket;
class ProxyTunnel;
class ProxyManager;
class ServerRoute;

class CallProxyCheck final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(CallProxyCheck)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(QString status READ status NOTIFY changed FINAL)
    Q_PROPERTY(int timeoutSeconds READ timeoutSeconds WRITE setTimeoutSeconds NOTIFY timeoutSecondsChanged FINAL)
    Q_PROPERTY(int elapsedMs READ elapsedMs NOTIFY changed FINAL)
    Q_PROPERTY(int totalMs READ totalMs NOTIFY changed FINAL)

public:
    explicit CallProxyCheck(std::shared_ptr<const ServerRoute> route, QObject* parent = nullptr);

    QString status() const;
    int elapsedMs() const;
    int totalMs() const;
    int timeoutSeconds() const;
    void setTimeoutSeconds(int seconds);
    void check(const driscord::media::CallProxy& proxy, const ProxyManager* manager = nullptr);
    Q_INVOKABLE void reset();

signals:
    void changed();
    void timeoutSecondsChanged();

private:
    void finish(QString status);
    void cancel();
    void probe(const driscord::media::CallProxy& resolved);
    std::shared_ptr<ProxyTunnel> m_tunnel;
    bool m_temporary = false;

    const std::shared_ptr<const ServerRoute> m_route;
    QTcpSocket* m_socket = nullptr;
    QTimer m_timeout;
    QElapsedTimer m_timer;
    QString m_status = QStringLiteral("idle");
    int m_timeoutSeconds = 8;
    int m_probeStartMs = 0;
    int m_totalMs = -1;
};
