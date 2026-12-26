#include "storage/ActivitySettingsStore.h"

#include "api/activities/protocol.hpp"
#include "config.hpp"

#include <QJsonDocument>
#include <QSettings>

namespace {
    QString settingsKey(const QString& appId) {
        return QStringLiteral("activities/apps/") + QString::fromLatin1(appId.toUtf8().toHex()) +
               QStringLiteral("/settings");
    }

    bool validSettings(const QByteArray& json) {
        return driscord::activities::bounded_object(std::string_view(json.constData(), json.size()),
                                                    driscord::activity_config::kCommandBytes);
    }
} // namespace

namespace activity_settings_store {

    QStringList favorites(const QString& account) {
        return QSettings().value(QStringLiteral("activities/favorites/") + account).toStringList();
    }

    void saveFavorites(const QString& account, const QStringList& appIds) {
        QSettings stored;
        const auto key = QStringLiteral("activities/favorites/") + account;
        if (appIds.isEmpty())
            stored.remove(key);
        else
            stored.setValue(key, appIds);
    }

    std::expected<QJsonObject, std::string> load(const QString& appId) {
        if (appId.isEmpty())
            return std::unexpected("invalid_settings");
        const QSettings stored;
        const auto json = stored.value(settingsKey(appId)).toByteArray();
        if (stored.status() != QSettings::NoError)
            return std::unexpected("settings_unavailable");
        if (!validSettings(json))
            return QJsonObject{};
        return QJsonDocument::fromJson(json).object();
    }

    std::expected<void, std::string> save(const QString& appId, const QJsonObject& settings) {
        const auto json = QJsonDocument(settings).toJson(QJsonDocument::Compact);
        if (appId.isEmpty() || !validSettings(json))
            return std::unexpected("invalid_settings");
        QSettings stored;
        stored.setValue(settingsKey(appId), json);
        if (stored.status() != QSettings::NoError)
            return std::unexpected("settings_unavailable");
        return {};
    }

} // namespace activity_settings_store
