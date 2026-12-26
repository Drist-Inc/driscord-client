#pragma once
#include "api/JsonDecoder.h"
#include "api/client.hpp"
#include "api/gen_support.hpp"
#include "api/retry.hpp"
#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>

class QNetworkReply;
class QNetworkRequest;
class ServerRoute;

template<class T>
using ApiResult = std::expected<T, driscord::api::Failure>;
template<class T>
using ApiDone = std::function<void(ApiResult<T>)>;

class ApiClient
    : public QObject
    , public driscord::api::Client {
    Q_OBJECT
public:
    using Reply = driscord::api::Reply;
    using Token = std::function<QString()>;
    using Refresher = std::function<void(std::function<void(bool refreshed)>)>;

    explicit ApiClient(QNetworkAccessManager* nam, QObject* parent = nullptr, std::shared_ptr<ServerRoute> route = {});

    void setBaseUrl(const QString& url);
    QString baseUrl() const;
    void setAuthorization(Token token, Refresher refresher);
    void invalidateAuthorization();
    void setLanguage(const QString& language);
    QString language() const;
    static QStringList preferredLanguages(const QString& language);
    static const char* platform();

    void send(const driscord::api::Request& request, Done done) override;
    void send(const driscord::api::Request& request, Done done, driscord::api::SendOptions options) override;
    QNetworkAccessManager* network() const;
    QNetworkAccessManager* bulkNetwork() const;
    std::shared_ptr<ServerRoute> route() const;
    void decode(Reply reply, Decode decode) override;

signals:
    void languageChanged();
    void clientUpdateRequired(const QString& minimumVersion);

private:
    using Send = std::function<QNetworkReply*(QNetworkRequest)>;

    struct Xfer;

    struct Target {
        QUrl url;
        driscord::api::Auth auth = driscord::api::Auth::Bearer;
        int timeoutMs = 0;
        std::optional<QString> token{};
        QString saveTo{};
        std::function<void(std::int64_t, std::int64_t)> progress{};
        bool uploads = false;
        std::shared_ptr<Xfer> xfer{};
        std::optional<driscord::api::ByteRange> range{};
        quint64 authorizationGeneration = 0;
        bool allowSessionRefresh = true;
    };

    Target apiTarget(const std::string& path, driscord::api::Auth auth) const;
    Send sender(const driscord::api::Request& request, const std::shared_ptr<Xfer>& xfer, bool bulk);
    QString bearer(const Target& target) const;
    void dispatch(Target target, Send send, Done done, driscord::api::Attempt attempt);
    void finish(QNetworkReply* reply, const Target& target, std::function<void(Reply)> done);

    QNetworkAccessManager* m_nam;
    QNetworkAccessManager* m_bulkNam;
    const std::shared_ptr<ServerRoute> m_route;
    QString m_baseUrl;
    QByteArray m_acceptLanguage;
    QString m_language;
    quint64 m_authorizationGeneration = 0;
    Token m_token;
    Refresher m_refresher;
    JsonDecoder m_decoder;
};
