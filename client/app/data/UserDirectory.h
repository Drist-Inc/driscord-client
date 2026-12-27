#pragma once
#include "api/directory/user_cache.hpp"
#include "api/gen/schemas.hpp"
#include <QCache>
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <optional>

class ApiClient;

class UserDirectory : public QObject {
    Q_OBJECT
public:
    struct Identity {
        QString label;
        QString avatarUrl;
        QString displayNameStyle;
        QString displayNameFont;
        QString displayNameColor;

        bool operator==(const Identity&) const = default;
    };

    UserDirectory(ApiClient* api, const QString& apiBaseUrl, QObject* parent = nullptr);

    driscord::directory::UserCache& cache();
    const driscord::directory::UserCache& cache() const { return m_cache; }

    std::optional<QVariantMap> user(handlers::UserId id) const;
    QVariantMap shown(const handlers::User& user) const;
    Identity identity(const handlers::User& user, const QString& fallback);
    QString avatarUrl(const QString& avatar) const;

signals:
    void changed(qint64 userId);

private:
    const handlers::User& current(const handlers::User& user) const;

    QString m_apiBaseUrl;
    driscord::directory::UserCache m_cache;
    mutable QCache<qint64, QVariantMap> m_recentUsers{64};
};
