#include "data/UserDirectory.h"
#include "api/ApiClient.h"
#include "data/UserModels.h"

UserDirectory::UserDirectory(ApiClient* api, const QString& apiBaseUrl, QObject* parent)
    : QObject(parent)
    , m_apiBaseUrl(apiBaseUrl)
    , m_cache(handlers::RestApi{*api}, [this](handlers::UserId id) {
        // Bulk presence updates can change several users before the first notification.
        m_recentUsers.clear();
        emit changed(id.value);
    }) {}

std::optional<QVariantMap> UserDirectory::user(handlers::UserId id) const {
    if (m_cache.ended())
        m_recentUsers.clear();
    if (const auto* record = m_recentUsers.object(id.value))
        return *record;
    const auto* user = m_cache.find(id);
    if (user == nullptr)
        return std::nullopt;
    auto record = shown(*user);
    if (!m_cache.ended())
        m_recentUsers.insert(id.value, new QVariantMap(record));
    return record;
}

const handlers::User& UserDirectory::current(const handlers::User& user) const {
    if (!user.id)
        return user;
    const auto* cached = m_cache.find(*user.id);
    return cached && cached->id == user.id ? *cached : user;
}

QVariantMap UserDirectory::shown(const handlers::User& user) const {
    const auto& latest = current(user);
    auto shown = user_models::userToVariant(latest, m_apiBaseUrl);
    QString status = QStringLiteral("unknown");
    if (latest.id) {
        switch (m_cache.status(*latest.id)) {
            case handlers::UserStatus::Online:
                status = QStringLiteral("online");
                break;
            case handlers::UserStatus::Invisible:
                status = QStringLiteral("invisible");
                break;
            case handlers::UserStatus::Dnd:
                status = QStringLiteral("dnd");
                break;
            case handlers::UserStatus::Offline:
                status = QStringLiteral("offline");
                break;
            case handlers::UserStatus::Unknown:
                break;
        }
    }
    shown.insert(QStringLiteral("status"), status);
    QVariantMap activity{
        {QStringLiteral("voiceChannelId"), 0},
        {QStringLiteral("streaming"), false},
        {QStringLiteral("watching"), false},
    };
    if (latest.id && (status == QStringLiteral("online") || status == QStringLiteral("dnd") ||
                      status == QStringLiteral("unknown"))) {
        const auto presence = m_cache.activity(*latest.id);
        activity.insert(QStringLiteral("voiceChannelId"),
                        presence.voice_channel ? static_cast<int>(presence.voice_channel->value) : 0);
        activity.insert(QStringLiteral("streaming"), presence.streaming);
        activity.insert(QStringLiteral("watching"), presence.watching);
    }
    shown.insert(QStringLiteral("activity"), activity);
    return shown;
}

QString UserDirectory::avatarUrl(const QString& avatar) const { return user_models::avatarUrl(m_apiBaseUrl, avatar); }

UserDirectory::Identity UserDirectory::identity(const handlers::User& user, const QString& fallback) {
    const auto& latest = current(user);
    if (latest.id && !latest.version)
        m_cache.want(*latest.id);
    const auto optionalText = [](const std::optional<driscord::api::Nullable<std::string>>& value) {
        return value && *value ? QString::fromStdString(**value) : QString{};
    };
    return {
        .label = user_models::label(QString::fromStdString(latest.display_name.as_optional().value_or(std::string())),
                                    QString::fromStdString(latest.username.value),
                                    fallback),
        .avatarUrl = user_models::avatarUrl(m_apiBaseUrl, latest),
        .displayNameStyle = optionalText(latest.display_name_style),
        .displayNameFont = optionalText(latest.display_name_font),
        .displayNameColor = optionalText(latest.display_name_color),
    };
}

driscord::directory::UserCache& UserDirectory::cache() {
    // A mutable borrow can end the session without a change notification.
    m_recentUsers.clear();
    return m_cache;
}
