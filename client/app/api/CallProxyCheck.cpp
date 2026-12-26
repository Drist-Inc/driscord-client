#include "api/CallProxyCheck.h"

#include "api/CallProxyRoute.h"
#include "api/ServerRoute.h"

#include "api/ProxyManager.h"
#include "api/ProxyTunnel.h"
#include <QHostAddress>
#include <QRegularExpression>
#include <QSettings>
#include <QSslSocket>
#include <algorithm>

namespace {
    constexpr auto kTimeoutKey = "network/proxyCheckTimeoutSeconds";
}

CallProxyCheck::CallProxyCheck(std::shared_ptr<const ServerRoute> route, QObject* parent)
    : QObject(parent)
    , m_route(std::move(route)) {
    m_timeoutSeconds = std::clamp(QSettings().value(kTimeoutKey, 8).toInt(), 1, 60);
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] { finish(QStringLiteral("timeout")); });
}

QString CallProxyCheck::status() const { return m_status; }
int CallProxyCheck::elapsedMs() const { return m_totalMs < 0 ? -1 : m_totalMs - m_probeStartMs; }
int CallProxyCheck::totalMs() const { return m_totalMs; }

int CallProxyCheck::timeoutSeconds() const { return m_timeoutSeconds; }

void CallProxyCheck::setTimeoutSeconds(int seconds) {
    seconds = std::clamp(seconds, 1, 60);
    if (m_timeoutSeconds == seconds)
        return;
    m_timeoutSeconds = seconds;
    QSettings().setValue(kTimeoutKey, seconds);
    emit timeoutSecondsChanged();
}

void CallProxyCheck::cancel() {
    m_timeout.stop();
    if (m_tunnel) {
        m_tunnel->disconnect(this);
        if (m_temporary)
            m_tunnel->stop();
        m_tunnel.reset();
    }
    if (auto* socket = std::exchange(m_socket, nullptr)) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}

void CallProxyCheck::reset() {
    cancel();
    m_totalMs = -1;
    m_status = QStringLiteral("idle");
    emit changed();
}

void CallProxyCheck::finish(QString status) {
    m_totalMs = status == QStringLiteral("ok") ? int(m_timer.elapsed()) : -1;
    cancel();
    m_status = std::move(status);
    emit changed();
}

void CallProxyCheck::check(const driscord::media::CallProxy& proxy, const ProxyManager* manager) {
    cancel();
    m_status = QStringLiteral("checking");
    m_totalMs = -1;
    m_timer.start();
    m_timeout.start(m_timeoutSeconds * 1000);
    if (proxy.type == driscord::media::CallProxy::Type::Link) {
        if (manager && manager->hasDrainingTunnel()) {
            finish(QStringLiteral("previousInUse"));
            return;
        }
        m_temporary = !manager || !manager->tunnel() || manager->tunnel()->state() == ProxyTunnel::State::Stopped;
        if (!m_temporary && !manager->matchesLink(proxy)) {
            finish(QStringLiteral("switchRequired"));
            return;
        }
        m_tunnel = m_temporary ? ProxyTunnel::prepare(proxy) : manager->tunnel();
        if (!m_tunnel || m_tunnel->state() == ProxyTunnel::State::Stopped) {
            finish(QStringLiteral("engine"));
            return;
        }
        connect(m_tunnel.get(), &ProxyTunnel::failed, this, [this] { finish(QStringLiteral("engine")); });
        if (m_tunnel->state() == ProxyTunnel::State::Ready) {
            probe(m_tunnel->endpoint());
        } else {
            connect(m_tunnel.get(), &ProxyTunnel::ready, this, [this] { probe(m_tunnel->endpoint()); });
            if (m_temporary)
                m_tunnel->start();
        }
    } else {
        probe(call_proxy::resolve(m_route->origin(), proxy));
    }
    emit changed();
}

void CallProxyCheck::probe(const driscord::media::CallProxy& resolved) {
    // Exclude proxy engine startup and system proxy discovery from the network measurement.
    m_probeStartMs = int(m_timer.elapsed());
    const auto& origin = m_route->origin();
    const auto address = m_route->address();
    const auto host = address.isNull() ? origin.host() : address.toString();
    const bool plain = origin.scheme() == QStringLiteral("http");
    const auto port = origin.port(plain ? 80 : 443);
    if (!call_proxy::valid(resolved) || host.isEmpty() || port <= 0 || QHostAddress(host).isLoopback() ||
        host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0) {
        finish(QStringLiteral("unavailable"));
        return;
    }
    auto* socket = new QSslSocket(this);
    m_socket = socket;
    socket->setProxy(call_proxy::tunnel(resolved));
    connect(socket, &QTcpSocket::errorOccurred, this, [this] { finish(QStringLiteral("failed")); });
    // CONNECT and SOCKS acknowledgements alone do not prove the origin is reachable.
    if (plain) {
        socket->setReadBufferSize(4096);
        connect(socket, &QTcpSocket::connected, this, [this, socket] {
            socket->write("HEAD / HTTP/1.1\r\nHost: " +
                          m_route->origin().authority(QUrl::RemoveUserInfo | QUrl::FullyEncoded).toLatin1() +
                          "\r\nConnection: close\r\n\r\n");
        });
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            if (!socket->canReadLine() && socket->bytesAvailable() < socket->readBufferSize())
                return;
            static const QRegularExpression statusLine(
                QStringLiteral(R"(^HTTP/1\.[01] [1-5][0-9]{2}(?: [^\r\n]*)?\r\n$)"));
            const bool valid = statusLine.match(QString::fromLatin1(socket->readLine())).hasMatch();
            finish(valid ? QStringLiteral("ok") : QStringLiteral("failed"));
        });
        socket->connectToHost(host, quint16(port));
    } else {
        connect(socket, &QSslSocket::encrypted, this, [this] { finish(QStringLiteral("ok")); });
        socket->connectToHostEncrypted(host, quint16(port), origin.host());
    }
}
