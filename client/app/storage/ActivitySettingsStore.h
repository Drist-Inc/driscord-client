#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <expected>
#include <string>

namespace activity_settings_store {

    [[nodiscard]] QStringList favorites(const QString& account);
    void saveFavorites(const QString& account, const QStringList& appIds);

    [[nodiscard]] std::expected<QJsonObject, std::string> load(const QString& appId);
    [[nodiscard]] std::expected<void, std::string> save(const QString& appId, const QJsonObject& settings);

} // namespace activity_settings_store
