#include "api/QtGatewaySocket.h"
#include "api/ServerRoute.h"
#include "api/client.hpp"
#include "utils/log.hpp"

#include <QDebug>
#ifdef Q_OS_WASM
#include <QWebSocketHandshakeOptions>
#else
#include <QNetworkRequest>
#include <QRegularExpression>
#endif
#include <QUrl>
#include <QWebSocket>

#include <optional>
#include <utility>

#ifndef Q_OS_WASM
namespace {
    std::optional<int> refusedStatus(const QString& error) {
        const QRegularExpression status(QStringLiteral("status code:\\s*(\\d{3})\\b"));
        const auto match = status.match(error);
        if (!match.hasMatch())
            return std::nullopt;
        return match.captured(1).toInt();
    }
} // namespace
#endif

QtGatewaySocket::QtGatewaySocket(QObject* parent,
                                 driscord::gateway::Keepalive::Timing keepalive,
                                 std::uint64_t messageBytes,
                                 std::shared_ptr<ServerRoute> route)
    : QObject(parent)
    , m_keepalive(keepalive)
    , m_messageBytes(messageBytes)
    , m_route(std::move(route))
    , m_decoder(*this) {
    m_connectTimer.setSingleShot(true);
    connect(&m_connectTimer, &QTimer::timeout, this, [this] {
        LOG_WARNING() << "Gateway socket connect timed out trace_id=" << m_traceId << " span_id=" << m_spanId;
        finish({.code = std::nullopt, .http_status = std::nullopt});
    });
    connect(&m_pingTimer, &QTimer::timeout, this, &QtGatewaySocket::ping);
}

QtGatewaySocket::~QtGatewaySocket() { close(); }

void QtGatewaySocket::open(const std::string& url, const std::string& bearer_token, Handlers handlers) {
    m_decoder.cancel();
    drop();
    m_handlers = std::move(handlers);
    m_connected = false;
    m_traceId.clear();
    m_spanId.clear();
    if (driscord::api::diagnostics_enabled()) {
        m_traceId = driscord::api::new_trace_id();
        m_spanId = driscord::api::new_span_id();
    }
    const QUrl endpoint(QString::fromStdString(url));
#ifndef Q_OS_WASM
    QNetworkRequest request(endpoint);
    if (m_route)
        request = m_route->request(std::move(request));
    request.setRawHeader("Authorization", QByteArray("Bearer ") + QByteArray::fromStdString(bearer_token));
    if (!m_traceId.empty()) {
        request.setRawHeader("X-YaTraceId", QByteArray::fromStdString(m_traceId));
        request.setRawHeader("X-YaSpanId", QByteArray::fromStdString(m_spanId));
    }
#endif
    LOG_INFO() << "Gateway socket opening trace_id=" << m_traceId << " span_id=" << m_spanId;
    auto* socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    if (m_messageBytes > 0) {
        socket->setMaxAllowedIncomingFrameSize(m_messageBytes);
        socket->setMaxAllowedIncomingMessageSize(m_messageBytes);
    }
    m_socket = socket;
    connect(socket, &QWebSocket::connected, this, &QtGatewaySocket::onConnected);
    connect(socket, &QWebSocket::disconnected, this, &QtGatewaySocket::onDisconnected);
    connect(socket, &QWebSocket::errorOccurred, this, &QtGatewaySocket::onError);
    connect(socket, &QWebSocket::textMessageReceived, this, [this](const QString& text) {
        if (!m_handlers.on_frame) {
            if (m_handlers.on_message)
                m_handlers.on_message(text.toStdString());
            return;
        }
        const auto onFrame = m_handlers.on_frame;
        const auto bytes = static_cast<std::size_t>(text.size()) * sizeof(QChar);
        if (!m_decoder.submit(bytes, [text, onFrame] {
                auto frame = driscord::api::parse<handlers::ServerFrame>(text.toStdString());
                return [onFrame, frame = std::move(frame)] {
                    if (frame)
                        onFrame(*frame);
                    else
                        LOG_WARNING() << "Gateway: unreadable frame: " << frame.error();
                };
            })) {
            LOG_WARNING() << "Gateway: decode queue is full";
            finish({.code = 1013, .http_status = std::nullopt});
        }
    });
    m_connectTimer.start(m_keepalive.timing().connect_timeout);
#ifdef Q_OS_WASM
    QWebSocketHandshakeOptions options;
    options.setSubprotocols(
        {QStringLiteral("driscord"), QStringLiteral("driscord.bearer.") + QString::fromStdString(bearer_token)});
    socket->open(endpoint, options);
#else
    connect(socket, &QWebSocket::pong, this, [this] { m_keepalive.pong(); });
    const auto proxy = ServerRoute::webSocketProxy(request.url());
    if (!proxy) {
        LOG_WARNING() << "Gateway socket could not connect trace_id=" << m_traceId << " span_id=" << m_spanId
                      << " error=" << proxy.error().toStdString();
        finish({});
        return;
    }
    socket->setProxy(*proxy);
    socket->open(request);
#endif
}

void QtGatewaySocket::send(const std::string& text) {
    if (m_socket && m_connected)
        m_socket->sendTextMessage(QString::fromStdString(text));
}

void QtGatewaySocket::close() {
    m_decoder.cancel();
    m_handlers = {};
    drop();
}

void QtGatewaySocket::drop() {
    m_connectTimer.stop();
    m_pingTimer.stop();
    m_connected = false;
    if (!m_socket)
        return;
    QWebSocket* socket = m_socket;
    m_socket = nullptr;
    socket->disconnect(this);
    if (socket->state() == QAbstractSocket::ConnectedState)
        socket->close();
    else
        socket->abort();
    socket->deleteLater();
}

void QtGatewaySocket::onConnected() {
    m_connectTimer.stop();
    m_connected = true;
    LOG_INFO() << "Gateway socket connected trace_id=" << m_traceId << " span_id=" << m_spanId;
#ifndef Q_OS_WASM
    m_keepalive.opened();
    m_pingTimer.start(m_keepalive.timing().ping_interval());
#endif
    if (m_handlers.on_open)
        m_handlers.on_open();
}

void QtGatewaySocket::onError() {
    if (!m_socket || m_connected)
        return;
#ifdef Q_OS_WASM
    LOG_WARNING() << "Gateway browser WebSocket could not connect trace_id=" << m_traceId << " span_id=" << m_spanId;
    finish({.code = std::nullopt, .http_status = std::nullopt});
#else
    const QString error = m_socket->errorString();
    const auto status = refusedStatus(error);
    LOG_WARNING() << "Gateway socket could not connect trace_id=" << m_traceId << " span_id=" << m_spanId
                  << " http_status=" << status.value_or(0) << " error=" << error.toStdString();
    finish({.code = std::nullopt, .http_status = status});
#endif
}

void QtGatewaySocket::onDisconnected() {
    if (!m_socket)
        return;
    const auto code = m_connected ? std::optional(static_cast<int>(m_socket->closeCode())) : std::nullopt;
    LOG_INFO() << "Gateway socket disconnected trace_id=" << m_traceId << " span_id=" << m_spanId
               << " code=" << code.value_or(0);
    finish({.code = code, .http_status = std::nullopt});
}

void QtGatewaySocket::ping() {
    const auto tick = m_keepalive.tick();
    switch (tick) {
        case driscord::gateway::Keepalive::Tick::Ping:
            if (m_socket)
                m_socket->ping();
            return;
        case driscord::gateway::Keepalive::Tick::Fail:
            qWarning() << "[gateway] ping timeout";
            finish({.code = static_cast<int>(QWebSocketProtocol::CloseCodeAbnormalDisconnection),
                    .http_status = std::nullopt});
            return;
    }
    LOG_ERROR() << "[gateway] unknown keepalive tick" << static_cast<int>(tick);
}

void QtGatewaySocket::finish(driscord::gateway::Closed closed) {
    auto handlers = std::exchange(m_handlers, {});
    drop();
    if (!handlers.on_closed)
        return;
    const auto notify = [onClosed = std::move(handlers.on_closed), closed] { onClosed(closed); };
    if (!m_decoder.submit(0, [notify] { return notify; })) {
        m_decoder.cancel();
        QTimer::singleShot(0, this, notify);
    }
}
