#pragma once

#include "api/JsonDecoder.h"
#include "api/gateway/keepalive.hpp"
#include "api/gateway/socket.hpp"

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <cstdint>
#include <memory>

class QWebSocket;
class ServerRoute;

class QtGatewaySocket final
    : public QObject
    , public driscord::gateway::Socket {
    Q_OBJECT
public:
    explicit QtGatewaySocket(QObject* parent = nullptr,
                             driscord::gateway::Keepalive::Timing keepalive = {},
                             std::uint64_t messageBytes = 0,
                             std::shared_ptr<ServerRoute> route = {});
    ~QtGatewaySocket() override;

    void open(const std::string& url, const std::string& bearer_token, Handlers handlers) override;
    void send(const std::string& text) override;
    void close() override;

private:
    void onConnected();
    void onError();
    void onDisconnected();
    void ping();
    void finish(driscord::gateway::Closed closed);
    void drop();

    driscord::gateway::Keepalive m_keepalive;
    const std::uint64_t m_messageBytes;
    const std::shared_ptr<ServerRoute> m_route;
    QPointer<QWebSocket> m_socket;
    Handlers m_handlers;
    QTimer m_connectTimer;
    QTimer m_pingTimer;
    bool m_connected = false;
    std::string m_traceId;
    std::string m_spanId;
    JsonDecoder m_decoder;
};
