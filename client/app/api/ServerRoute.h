#pragma once

#include "../../core/media/call_proxy.hpp"

#include <QByteArray>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QUrl>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>

class ProxyTunnel;

class ServerRoute final {
public:
    struct Endpoint {
        QHostAddress address;
        QString label;
        QString region;
        int regionIndex = 0;
    };

    struct DirectoryRoute {
        bool allowHostLookup = true;
        quint64 revision = 0;
        bool operator==(const DirectoryRoute&) const = default;
    };

    explicit ServerRoute(QUrl logicalOrigin);

    const QUrl& origin() const;
    bool available() const;
    QHostAddress address() const;
    Endpoint endpoint() const;
    DirectoryRoute directoryRoute() const;
    std::optional<driscord::media::CallProxy> callProxy(std::shared_ptr<ProxyTunnel>* tunnel = nullptr) const;
    void setCallProxy(std::optional<driscord::media::CallProxy> proxy, std::shared_ptr<ProxyTunnel> tunnel = {});
    void setAddress(const QHostAddress& address, QString label = {}, QString region = {}, int regionIndex = 0);
    QNetworkRequest request(QNetworkRequest logicalRequest) const;
    QNetworkRequest requestFor(QNetworkRequest logicalRequest, const QHostAddress& address) const;
    static std::expected<QNetworkProxy, QString> webSocketProxy(const QUrl& url, bool system = false);

private:
    const QUrl m_origin;
    const QByteArray m_authority;
    mutable std::mutex m_mutex;
    Endpoint m_endpoint;
    DirectoryRoute m_directoryRoute;
    std::optional<driscord::media::CallProxy> m_callProxy;
    std::shared_ptr<ProxyTunnel> m_tunnel;
};

class RouteNetworkAccessManager final : public QNetworkAccessManager {
public:
    explicit RouteNetworkAccessManager(std::shared_ptr<ServerRoute> route, QObject* parent = nullptr);

protected:
    QNetworkReply* createRequest(Operation operation, const QNetworkRequest& request, QIODevice* outgoingData) override;

private:
    const std::shared_ptr<ServerRoute> m_route;
};
