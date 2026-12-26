#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QUrl>
#include <expected>
#include <memory>
#include <mutex>

class ServerRoute final {
public:
    struct Endpoint {
        QHostAddress address;
        QString label;
        QString region;
        int regionIndex = 0;
    };

    explicit ServerRoute(QUrl logicalOrigin);

    bool available() const;
    QHostAddress address() const;
    Endpoint endpoint() const;
    void setAddress(const QHostAddress& address, QString label = {}, QString region = {}, int regionIndex = 0);
    QNetworkRequest request(QNetworkRequest logicalRequest) const;
    QNetworkRequest requestFor(QNetworkRequest logicalRequest, const QHostAddress& address) const;
    static std::expected<QNetworkProxy, QString> webSocketProxy(const QUrl& url);

private:
    const QUrl m_origin;
    const QByteArray m_authority;
    mutable std::mutex m_mutex;
    Endpoint m_endpoint;
};

class RouteNetworkAccessManager final : public QNetworkAccessManager {
public:
    explicit RouteNetworkAccessManager(std::shared_ptr<ServerRoute> route, QObject* parent = nullptr);

protected:
    QNetworkReply* createRequest(Operation operation, const QNetworkRequest& request, QIODevice* outgoingData) override;

private:
    const std::shared_ptr<ServerRoute> m_route;
};
