#include "api/CallProxyCheck.h"

#include "api/CallProxyRoute.h"

#include "api/ProxyTunnel.h"
#include <QHostAddress>
#include <QSettings>
#include <QSslSocket>
#include <algorithm>

namespace {
    constexpr auto kTimeoutKey = "network/proxyCheckTimeoutSeconds";
}

CallProxyCheck::CallProxyCheck(QUrl origin, QObject* parent)
    : QObject(parent)
    , m_origin(std::move(origin)) {
    m_timeoutSeconds = std::clamp(QSettings().value(kTimeoutKey, 8).toInt(), 1, 60);
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] { finish(QStringLiteral("timeout")); });
}

QString CallProxyCheck::status() const { return m_status; }
int CallProxyCheck::elapsedMs() const { return m_elapsedMs; }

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
    m_elapsedMs = -1;
    m_status = QStringLiteral("idle");
    emit changed();
}

void CallProxyCheck::finish(QString status) {
    m_elapsedMs = status == QStringLiteral("ok") ? int(m_timer.elapsed()) : -1;
    cancel();
    m_status = std::move(status);
    emit changed();
}

void CallProxyCheck::check(const driscord::media::CallProxy& proxy) {
    cancel();
    m_status = QStringLiteral("checking");
    m_elapsedMs = -1;
    m_timer.start();
    m_timeout.start(m_timeoutSeconds * 1000);
    if (proxy.type == driscord::media::CallProxy::Type::Link) {
        m_tunnel = ProxyTunnel::start(proxy);
        if (!m_tunnel) {
            finish(QStringLiteral("engine"));
            return;
        }
        connect(m_tunnel.get(), &ProxyTunnel::ready, this, [this] { probe(m_tunnel->endpoint()); });
        connect(m_tunnel.get(), &ProxyTunnel::failed, this, [this] { finish(QStringLiteral("engine")); });
    } else {
        probe(call_proxy::resolve(m_origin, proxy));
    }
    emit changed();
}

void CallProxyCheck::probe(const driscord::media::CallProxy& resolved) {
    const auto host = m_origin.host();
    const bool plain = m_origin.scheme() == QStringLiteral("http");
    const auto port = m_origin.port(plain ? 80 : 443);
    if (!call_proxy::valid(resolved) || host.isEmpty() || port <= 0 || QHostAddress(host).isLoopback() ||
        host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0) {
        finish(QStringLiteral("unavailable"));
        return;
    }
    auto* socket = new QSslSocket(this);
    m_socket = socket;
    socket->setProxy(call_proxy::tunnel(resolved));
    connect(socket, &QTcpSocket::errorOccurred, this, [this] { finish(QStringLiteral("failed")); });
    // The local SOCKS listener can acknowledge before its outbound tunnel is ready.
    // Wait for a response from the origin, without sending cookies or any account data.
    if (!m_tunnel) {
        connect(socket, &QTcpSocket::connected, this, [this] { finish(QStringLiteral("ok")); });
        socket->connectToHost(host, quint16(port));
    } else if (plain) {
        connect(socket, &QTcpSocket::connected, this, [this, socket] {
            socket->write(
                "HEAD / HTTP/1.1\r\nHost: " + m_origin.authority(QUrl::RemoveUserInfo | QUrl::FullyEncoded).toLatin1() +
                "\r\nConnection: close\r\n\r\n");
        });
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            if (socket->bytesAvailable() >= 5)
                finish(socket->peek(5) == "HTTP/" ? QStringLiteral("ok") : QStringLiteral("failed"));
        });
        socket->connectToHost(host, quint16(port));
    } else {
        connect(socket, &QSslSocket::encrypted, this, [this] { finish(QStringLiteral("ok")); });
        socket->connectToHostEncrypted(host, quint16(port));
    }
}
