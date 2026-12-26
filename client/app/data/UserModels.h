#pragma once
#include "api/gen/schemas.hpp"
#include <QByteArray>
#include <QImage>
#include <QString>
#include <QUrl>
#include <QVariantMap>
#include <expected>
#include <functional>
#include <optional>
#include <utility>

namespace user_models {

    QString label(const QString& displayName, const QString& username, const QString& fallback = {});

    QString avatarUrl(const QString& apiBaseUrl, const QString& avatar);

    QString avatarUrl(const QString& apiBaseUrl, const handlers::User& user);

    QString maskedEmail(const QString& email);

    bool matches(const QString& query, const QString& username, const QString& displayName);

    QVariantMap userToVariant(const handlers::User& user, const QString& apiBaseUrl);

    std::pair<QByteArray, QString> readAppearanceImage(const QString& path);

    QImage renderAvatarCrop(const QImage& source, qreal scale, qreal offsetX, qreal offsetY);

    enum class AvatarImageError
    {
        Unreadable,
        Unencodable,
    };
    using AvatarPng = std::expected<QByteArray, AvatarImageError>;
    using AvatarBytes = std::function<void(const QByteArray&)>;

    void cropAvatar(const QUrl& image,
                    qreal scale,
                    qreal offsetX,
                    qreal offsetY,
                    const std::function<void(AvatarBytes)>& current,
                    std::function<void(const AvatarPng&)> rendered);

    QString avatarImageErrorText(AvatarImageError error, const QString& name);

    struct AvatarReel {
        QByteArray jpeg;
        int frames = 0;
        int fps = 0;
    };

    std::optional<AvatarReel> avatarReel(const QString& path, qreal scale, qreal offsetX, qreal offsetY);

    void renderAvatarReel(const QString& path,
                          qreal scale,
                          qreal offsetX,
                          qreal offsetY,
                          std::function<void(const std::optional<AvatarReel>&)> rendered);

} // namespace user_models
