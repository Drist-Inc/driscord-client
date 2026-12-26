#include "ui/AvatarTintProvider.h"
#include "api/directory/users.hpp"
#include "data/AvatarImageProvider.h"
#include "media/sandboxed_image_decoder.hpp"

#include <QCoreApplication>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QThreadPool>
#include <QUrl>
#include <span>

namespace {
    QColor averageTintFromImage(const QImage& image) {
        if (image.isNull())
            return {};
        const QImage one = image.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        return one.isNull() ? QColor() : QColor(one.pixel(0, 0));
    }

    QColor averageTintFromBytes(const QByteArray& bytes) {
        if (bytes.isEmpty())
            return {};
        constexpr auto kMaxSide = static_cast<uint32_t>(driscord::gif_config::kLinkedMaxSide);
        const driscord::media::DecodeLimits limits{
            .max_input_bytes = static_cast<size_t>(driscord::client_config::kAvatarMemoryBytes),
            .max_width = kMaxSide,
            .max_height = kMaxSide,
            .max_pixels = kMaxSide * kMaxSide,
            .max_memory_bytes = 64u * 1024u * 1024u,
            .required_format = driscord::media::ImageFormat::Any,
            .apply_exif_orientation = false,
        };
        const auto decoded = driscord::media::decode_image_sandboxed(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.constData()),
                                     static_cast<size_t>(bytes.size())),
            limits);
        if (!decoded)
            return {};
        const QImage image(decoded->rgba.data(),
                           decoded->width,
                           decoded->height,
                           decoded->width * 4,
                           QImage::Format_RGBA8888);
        return averageTintFromImage(image);
    }
} // namespace

AvatarTintProvider::AvatarTintProvider(QObject* parent,
                                       QNetworkAccessManager* network,
                                       int transferTimeoutMs,
                                       AvatarImages* images)
    : QObject(parent)
    , m_nam(network ? network : new QNetworkAccessManager(this))
    , m_images(images)
    , m_transferTimeoutMs(transferTimeoutMs) {
    if (m_images)
        connect(m_images, &AvatarImages::epochChanged, this, [this] {
            m_cache.clear();
            m_inflight.clear();
        });
}

AvatarImages* AvatarTintProvider::images() const { return m_images; }

QColor AvatarTintProvider::colorFor(const QString& url) const { return m_cache.value(url, QColor()); }

int AvatarTintProvider::colorIndex(const QString& name, int paletteSize) const {
    if (paletteSize <= 0)
        return -1;
    const auto index =
        driscord::directory::avatar_color_index(name.toStdString(), static_cast<std::size_t>(paletteSize));
    return index ? static_cast<int>(*index) : -1;
}

void AvatarTintProvider::prefetch(const QString& url) {
    if (url.isEmpty())
        return;
    if (m_cache.contains(url)) {
        emit colorReady(url, m_cache.value(url));
        return;
    }
    if (m_inflight.contains(url))
        return;
    m_inflight.insert(url);

    if (m_images) {
        if (const QImage cached = m_images->cachedDecodedImage(url); !cached.isNull()) {
            const QColor color = averageTintFromImage(cached);
            if (color.isValid()) {
                m_inflight.remove(url);
                m_cache.insert(url, color);
                emit colorReady(url, color);
                return;
            }
        }
        const auto epoch = m_images->epoch();
        m_images->requestBytes(url, this, [this, url, epoch](QByteArray bytes) {
            QThreadPool::globalInstance()->start([self = QPointer(this), bytes = std::move(bytes), url, epoch] {
                const auto color = averageTintFromBytes(bytes);
                if (auto* app = QCoreApplication::instance())
                    QMetaObject::invokeMethod(
                        app,
                        [self, url, epoch, color] {
                            if (!self || !self->m_images || self->m_images->epoch() != epoch)
                                return;
                            self->m_inflight.remove(url);
                            if (color.isValid()) {
                                self->m_cache.insert(url, color);
                                emit self->colorReady(url, color);
                            }
                        },
                        Qt::QueuedConnection);
            });
        });
        return;
    }

    QNetworkRequest req((QUrl(url)));
    req.setTransferTimeout(m_transferTimeoutMs);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferCache);
    QNetworkReply* reply = m_nam->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url]() {
        m_inflight.remove(url);
        if (reply->error() == QNetworkReply::NoError) {
            const QColor color = averageTintFromBytes(reply->readAll());
            if (color.isValid()) {
                m_cache.insert(url, color);
                emit colorReady(url, color);
            }
        }
        reply->deleteLater();
    });
}
