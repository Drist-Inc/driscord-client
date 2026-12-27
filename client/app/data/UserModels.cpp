#include "data/UserModels.h"
#include "config.hpp"
#include "storage/DocumentFiles.h"
#include "utils/log.hpp"
#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QFile>
#include <QImageReader>
#include <QMetaObject>
#include <QMimeDatabase>
#include <QPainter>
#include <QThreadPool>
#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "api/directory/users.hpp"

namespace user_models {

    std::pair<QByteArray, QString> readAppearanceImage(const QString& path) {
        constexpr qint64 maxBytes = 5 * 1024 * 1024;
        const auto file = document_files::openRead(path);
        if (!file)
            return {};

        auto bytes = (*file)->read(maxBytes + 1);
        if (bytes.isEmpty() || bytes.size() > maxBytes)
            return {};

        auto mime = QMimeDatabase().mimeTypeForData(bytes).name();
        return {std::move(bytes), std::move(mime)};
    }

    QString label(const QString& displayName, const QString& username, const QString& fallback) {
        return QString::fromStdString(driscord::directory::display_label(displayName.toStdString(),
                                                                         username.toStdString(),
                                                                         fallback.toStdString()));
    }

    QString avatarUrl(const QString& apiBaseUrl, const QString& avatar) {
        return QString::fromStdString(driscord::directory::avatar_url(apiBaseUrl.toStdString(), avatar.toStdString()));
    }

    QString avatarUrl(const QString& apiBaseUrl, const handlers::User& user) {
        const QString picture =
            avatarUrl(apiBaseUrl, QString::fromStdString(user.avatar_url.as_optional().value_or(std::string())));
        if (picture.isEmpty() || !user.avatar_animation)
            return picture;
        const auto& reel = *user.avatar_animation;
        return QStringLiteral("%1#reel=%2,%3,%4")
            .arg(picture)
            .arg(reel.frames)
            .arg(reel.fps)
            .arg(avatarUrl(apiBaseUrl, QString::fromStdString(reel.url)));
    }

    QString maskedEmail(const QString& email) {
        return QString::fromStdString(driscord::directory::masked_email(email.toStdString()));
    }

    bool matches(const QString& query, const QString& username, const QString& displayName) {
        return driscord::directory::user_matches(query.toCaseFolded().toStdString(),
                                                 username.toCaseFolded().toStdString(),
                                                 displayName.toCaseFolded().toStdString());
    }

    QVariantMap userToVariant(const handlers::User& user, const QString& apiBaseUrl) {
        const QString username = QString::fromStdString(user.username.value);
        const QString displayName = QString::fromStdString(user.display_name.as_optional().value_or(std::string()));
        const auto tag = user.server_tag.value_or(driscord::api::Nullable<handlers::UserServerTag>{}).as_optional();
        const auto optionalText = [](const std::optional<driscord::api::Nullable<std::string>>& value) {
            return value && *value ? QString::fromStdString(**value) : QString{};
        };
        return {
            {"id", user.id ? static_cast<qint64>(user.id->value) : qint64{0}},
            {"username", username},
            {"displayName", label(displayName, username)},
            {"customDisplayName", displayName},
            {"avatarUrl", avatarUrl(apiBaseUrl, user)},
            {"profileBannerUrl", avatarUrl(apiBaseUrl, optionalText(user.profile_banner_url))},
            {"pronouns", optionalText(user.pronouns)},
            {"bio", optionalText(user.bio)},
            {"appearanceAccent", optionalText(user.profile_accent)},
            {"avatarFrame", optionalText(user.avatar_frame)},
            {"profileEffect", optionalText(user.profile_effect)},
            {"profileFrame", optionalText(user.profile_frame)},
            {"displayNameStyle", optionalText(user.display_name_style)},
            {"displayNameFont", optionalText(user.display_name_font)},
            {"displayNameColor", optionalText(user.display_name_color)},
            {"serverTagServerId", tag ? static_cast<int>(tag->server_id.value) : 0},
            {"serverTag", tag ? QString::fromStdString(tag->text) : QString{}},
            {"serverTagIcon", tag ? QString::fromStdString(tag->icon) : QString{}},
            {"serverTagColor", tag ? QString::fromStdString(tag->color) : QString{}},
            {"serverTagServerName", tag ? QString::fromStdString(tag->server_name) : QString{}},
        };
    }

    QImage renderAvatarCrop(const QImage& source, qreal scale, qreal offsetX, qreal offsetY) {
        constexpr int kSize = driscord::client_config::kAvatarSize;
        const QColor kBackground(0x1e, 0x1f, 0x22);

        const QSizeF scaled(source.width() * scale, source.height() * scale);
        const QRectF target(offsetX + (kSize - scaled.width()) / 2,
                            offsetY + (kSize - scaled.height()) / 2,
                            scaled.width(),
                            scaled.height());

        QImage result(kSize, kSize, QImage::Format_RGB32);
        result.fill(kBackground);
        QPainter painter(&result);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(target, source, QRectF(source.rect()));
        painter.end();
        return result;
    }

    namespace {
        void renderAvatarPng(std::function<QImage()> load,
                             qreal scale,
                             qreal offsetX,
                             qreal offsetY,
                             std::function<void(const AvatarPng&)> rendered) {
            QThreadPool::globalInstance()->start(
                [load = std::move(load), rendered = std::move(rendered), scale, offsetX, offsetY] {
                    AvatarPng png = std::unexpected(AvatarImageError::Unreadable);
                    if (const QImage source = load(); !source.isNull()) {
                        QByteArray bytes;
                        QBuffer buffer(&bytes);
                        if (buffer.open(QIODevice::WriteOnly) &&
                            renderAvatarCrop(source, scale, offsetX, offsetY).save(&buffer, "PNG"))
                            png = std::move(bytes);
                        else
                            png = std::unexpected(AvatarImageError::Unencodable);
                    }
                    auto* app = QCoreApplication::instance();
                    if (!app)
                        return;
                    QMetaObject::invokeMethod(
                        app,
                        [rendered, png = std::move(png)] { rendered(png); },
                        Qt::QueuedConnection);
                });
        }
    } // namespace

    void cropAvatar(const QUrl& image,
                    qreal scale,
                    qreal offsetX,
                    qreal offsetY,
                    const std::function<void(AvatarBytes)>& current,
                    std::function<void(const AvatarPng&)> rendered) {
        if (const auto path = document_files::path(image)) {
            renderAvatarPng(
                [path = *path] {
                    const auto file = document_files::openRead(path);
                    if (!file)
                        return QImage{};
                    QImageReader reader(file->get());
                    reader.setAutoTransform(true);
                    return reader.read();
                },
                scale,
                offsetX,
                offsetY,
                std::move(rendered));
            return;
        }
        current([rendered = std::move(rendered), scale, offsetX, offsetY](const QByteArray& bytes) {
            renderAvatarPng(
                [bytes] {
                    QBuffer buffer;
                    buffer.setData(bytes);
                    buffer.open(QIODevice::ReadOnly);
                    QImageReader reader(&buffer);
                    reader.setAutoTransform(true);
                    return reader.read();
                },
                scale,
                offsetX,
                offsetY,
                rendered);
        });
    }

    std::optional<AvatarReel> avatarReel(const QString& path, qreal scale, qreal offsetX, qreal offsetY) {
        // The shape of a reel is the API's: AvatarAnimation in docs/definitions/common.yaml.
        constexpr int kCell = 192;
        constexpr int kColumns = 8;
        constexpr int kMaxFrames = 64;
        constexpr int kMaxFps = 16;
        constexpr int kMaxMs = 4000;
        constexpr std::size_t kMaxSourceFrames = 256;

        const auto file = document_files::openRead(path);
        if (!file)
            return std::nullopt;
        QImageReader reader(file->get());
        reader.setAutoTransform(true);
        if (!reader.supportsAnimation())
            return std::nullopt;
        struct Frame {
            QImage image;
            int until = 0; // shown until this many milliseconds into the animation
        };
        std::vector<Frame> source;
        int length = 0;
        while (length < kMaxMs && source.size() < kMaxSourceFrames) {
            const QImage image = reader.read();
            if (image.isNull())
                break;
            // A frame without a delay is timed the way browsers time it.
            const int delay = reader.nextImageDelay();
            length += delay > 10 ? delay : 100;
            source.push_back({renderAvatarCrop(image, scale, offsetX, offsetY)
                                  .scaled(kCell, kCell, Qt::IgnoreAspectRatio, Qt::SmoothTransformation),
                              length});
        }
        if (source.size() < 2)
            return std::nullopt;
        length = std::min(length, kMaxMs);
        const int fps = std::clamp(qRound(static_cast<double>(source.size()) * 1000.0 / length), 1, kMaxFps);
        const int frames = std::clamp(qRound(length * fps / 1000.0), 2, kMaxFrames);

        QImage reel(std::min(frames, kColumns) * kCell,
                    (frames + kColumns - 1) / kColumns * kCell,
                    QImage::Format_RGB32);
        reel.fill(Qt::black);
        QPainter painter(&reel);
        std::size_t shown = 0;
        for (int frame = 0; frame < frames; ++frame) {
            const int at = frame * 1000 / fps;
            while (shown + 1 < source.size() && source[shown].until <= at) ++shown;
            painter.drawImage(frame % kColumns * kCell, frame / kColumns * kCell, source[shown].image);
        }
        painter.end();
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        if (!buffer.open(QIODevice::WriteOnly) || !reel.save(&buffer, "JPG", 85))
            return std::nullopt;
        return AvatarReel{.jpeg = std::move(jpeg), .frames = frames, .fps = fps};
    }

    void renderAvatarReel(const QString& path,
                          qreal scale,
                          qreal offsetX,
                          qreal offsetY,
                          std::function<void(const std::optional<AvatarReel>&)> rendered) {
        QThreadPool::globalInstance()->start([path, scale, offsetX, offsetY, rendered = std::move(rendered)] {
            auto reel = avatarReel(path, scale, offsetX, offsetY);
            auto* app = QCoreApplication::instance();
            if (!app)
                return;
            QMetaObject::invokeMethod(
                app,
                [rendered, reel = std::move(reel)] { rendered(reel); },
                Qt::QueuedConnection);
        });
    }

    QString avatarImageErrorText(AvatarImageError error, const QString& name) {
        switch (error) {
            case AvatarImageError::Unreadable:
                return QCoreApplication::translate("Profile", "Could not read the image %1").arg(name);
            case AvatarImageError::Unencodable:
                return QCoreApplication::translate("Profile", "Could not prepare the avatar image");
        }
        LOG_ERROR() << "[avatar] unknown avatar image error" << static_cast<int>(error);
        return {};
    }

} // namespace user_models
