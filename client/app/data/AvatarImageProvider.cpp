#include "data/AvatarImageProvider.h"

#include "media/sandboxed_image_decoder.hpp"
#include "storage/EncryptedCache.h"
#include <QCoreApplication>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QQuickTextureFactory>
#include <QStringView>
#include <QThreadPool>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace {
    constexpr int kMemoryBytes = driscord::client_config::kAvatarMemoryBytes;
    constexpr int kDecodedMemoryBytes = 8 * 1024 * 1024;
    constexpr int kDecodedBackgroundBytes = 2 * 1024 * 1024;
    constexpr int kMaxCachedDecodedSide = 512;

    QString decodedCacheKey(const QString& rawUrl, const QSize& requested, const QString& shape) {
        return rawUrl + QLatin1Char('\n') + QString::number(requested.width()) + QLatin1Char('x') +
               QString::number(requested.height()) + QLatin1Char('\n') + shape;
    }

    enum class MaskKind
    {
        None,
        Circle,
        Rounded,
    };

    struct MaskSpec {
        MaskKind kind = MaskKind::None;
        double radiusRatio = 0.0;
    };

    std::optional<MaskSpec> parseMaskSpec(const QString& text) {
        if (text.isEmpty())
            return MaskSpec{
                .kind = MaskKind::None,
                .radiusRatio = 0.0,
            };
        if (text == QStringLiteral("circle"))
            return MaskSpec{
                .kind = MaskKind::Circle,
                .radiusRatio = 0.5,
            };
        constexpr QLatin1StringView kRoundedPrefix("rounded:");
        if (text.startsWith(kRoundedPrefix)) {
            bool ok = false;
            const double ratio = QStringView(text).sliced(kRoundedPrefix.size()).toDouble(&ok);
            if (ok && std::isfinite(ratio) && ratio > 0.0 && ratio <= 0.5)
                return MaskSpec{
                    .kind = MaskKind::Rounded,
                    .radiusRatio = ratio,
                };
        }
        return std::nullopt;
    }

    void applyShapeMask(QImage& image, MaskSpec mask) {
        const int w = image.width();
        const int h = image.height();
        if (w <= 0 || h <= 0)
            return;

        double radius = 0.0;
        switch (mask.kind) {
            case MaskKind::None:
                return;
            case MaskKind::Circle:
                radius = std::min(w, h) * 0.5;
                break;
            case MaskKind::Rounded:
                radius = std::min(w * mask.radiusRatio, std::min(w, h) * 0.5);
                break;
        }
        if (radius <= 0.0)
            return;

        const double halfW = w * 0.5;
        const double halfH = h * 0.5;
        const double innerW = halfW - radius;
        const double innerH = halfH - radius;

        for (int y = 0; y < h; ++y) {
            const double qy = std::abs((y + 0.5) - halfH) - innerH;
            if (qy <= 0.0)
                continue;
            auto* row = image.scanLine(y);
            for (int x = 0; x < w; ++x) {
                const double qx = std::abs((x + 0.5) - halfW) - innerW;
                if (qx <= 0.0)
                    continue;
                const double sd = std::hypot(qx, qy) - radius;
                if (sd <= -0.5)
                    continue;
                auto* px = row + static_cast<qsizetype>(x) * 4;
                if (sd >= 0.5) {
                    px[0] = 0;
                    px[1] = 0;
                    px[2] = 0;
                    px[3] = 0;
                } else {
                    const double cov = 0.5 - sd;
                    px[0] = static_cast<uchar>(std::lround(px[0] * cov));
                    px[1] = static_cast<uchar>(std::lround(px[1] * cov));
                    px[2] = static_cast<uchar>(std::lround(px[2] * cov));
                    px[3] = static_cast<uchar>(std::lround(px[3] * cov));
                }
            }
        }
    }

    QString encoded(const QString& text) {
        return QString::fromLatin1(
            text.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    }

    QString decoded(const QString& text) {
        return QString::fromUtf8(
            QByteArray::fromBase64(text.toLatin1(),
                                   QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors));
    }

    bool temporaryFailure(const QNetworkReply& reply) {
        const auto status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400)
            return status >= 500 && status < 600;

        const auto error = reply.error();
        return error == QNetworkReply::ConnectionRefusedError || error == QNetworkReply::RemoteHostClosedError ||
               error == QNetworkReply::HostNotFoundError || error == QNetworkReply::TimeoutError ||
               error == QNetworkReply::TemporaryNetworkFailureError ||
               error == QNetworkReply::NetworkSessionFailedError || error == QNetworkReply::UnknownNetworkError;
    }

    void answer(const QPointer<QObject>& receiver,
                AvatarImages::ByteCallback done,
                QByteArray bytes,
                std::shared_ptr<std::atomic<quint64>> epoch,
                quint64 serial) {
        if (receiver && done)
            QMetaObject::invokeMethod(
                receiver,
                [receiver, done = std::move(done), bytes = std::move(bytes), epoch, serial]() mutable {
                    if (receiver) {
                        if (epoch->load() != serial)
                            bytes.clear();
                        done(std::move(bytes));
                    }
                },
                Qt::QueuedConnection);
    }

    QImage decode(const QByteArray& bytes, const QSize& requested, MaskSpec mask) {
        if (bytes.isEmpty())
            return {};

        constexpr auto kMaxSide = static_cast<uint32_t>(driscord::gif_config::kLinkedMaxSide);
        const driscord::media::DecodeLimits limits{
            .max_input_bytes = static_cast<size_t>(kMemoryBytes),
            .max_width = kMaxSide,
            .max_height = kMaxSide,
            .max_pixels = kMaxSide * kMaxSide,
            .max_memory_bytes = 64u * 1024u * 1024u,
            .required_format = driscord::media::ImageFormat::Any,
            .apply_exif_orientation = true,
        };
        const auto decoded = driscord::media::decode_image_sandboxed(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.constData()),
                                     static_cast<size_t>(bytes.size())),
            limits);
        if (!decoded)
            return {};

        QImage image(decoded->rgba.data(),
                     decoded->width,
                     decoded->height,
                     decoded->width * 4,
                     QImage::Format_RGBA8888);
        if (mask.kind == MaskKind::None) {
            if (requested.isValid() && requested.width() > 0 && requested.height() > 0) {
                const QSize bounded(std::min(requested.width(), driscord::gif_config::kLinkedMaxSide),
                                    std::min(requested.height(), driscord::gif_config::kLinkedMaxSide));
                const QSize target = image.size().scaled(bounded, Qt::KeepAspectRatio);
                if (target.isValid() && target != image.size())
                    return image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            }
            return image.copy();
        }

        const int srcW = image.width();
        const int srcH = image.height();
        int targetW = srcW;
        int targetH = srcH;
        if (requested.isValid() && requested.width() > 0 && requested.height() > 0) {
            targetW = std::min(requested.width(), driscord::gif_config::kLinkedMaxSide);
            targetH = std::min(requested.height(), driscord::gif_config::kLinkedMaxSide);
        } else if (mask.kind == MaskKind::Circle) {
            const int side = std::min(srcW, srcH);
            targetW = side;
            targetH = side;
        }

        int cropW = srcW;
        int cropH = srcH;
        if (static_cast<int64_t>(srcW) * targetH > static_cast<int64_t>(srcH) * targetW) {
            cropW = std::clamp(static_cast<int>(std::llround(static_cast<double>(srcH) * targetW / targetH)), 1, srcW);
        } else if (static_cast<int64_t>(srcW) * targetH < static_cast<int64_t>(srcH) * targetW) {
            cropH = std::clamp(static_cast<int>(std::llround(static_cast<double>(srcW) * targetH / targetW)), 1, srcH);
        }
        const int cropX = (srcW - cropW) / 2;
        const int cropY = (srcH - cropH) / 2;
        const QImage cropped(image.constBits() + static_cast<qsizetype>(cropY) * image.bytesPerLine() +
                                 static_cast<qsizetype>(cropX) * 4,
                             cropW,
                             cropH,
                             image.bytesPerLine(),
                             image.format());

        QImage result = (cropW != targetW || cropH != targetH)
                            ? cropped.scaled(targetW, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                            : cropped.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        if (result.format() != QImage::Format_RGBA8888_Premultiplied)
            result = result.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        applyShapeMask(result, mask);
        return result;
    }

    class AvatarResponse final : public QQuickImageResponse {
    public:
        QQuickTextureFactory* textureFactory() const override {
            QMutexLocker lock(&m_mutex);
            return QQuickTextureFactory::textureFactoryForImage(m_image);
        }

        QString errorString() const override {
            QMutexLocker lock(&m_mutex);
            return m_image.isNull() ? QStringLiteral("Avatar unavailable") : QString();
        }

        void cancel() override { m_cancelled.store(true); }

        void complete(QImage image) {
            if (!m_cancelled.load()) {
                QMutexLocker lock(&m_mutex);
                m_image = std::move(image);
            }
            emit finished();
        }

    private:
        mutable QMutex m_mutex;
        QImage m_image;
        std::atomic<bool> m_cancelled{false};
    };
} // namespace

AvatarImages::AvatarImages(EncryptedCache* cache, QNetworkAccessManager* network, QObject* parent)
    : QObject(parent)
    , m_cache(cache)
    , m_network(network)
    , m_lifetimeEpoch(std::make_shared<std::atomic<quint64>>(0))
    , m_bytes(kMemoryBytes)
    , m_decoded(kDecodedMemoryBytes) {
    Q_ASSERT(m_network);
    Q_ASSERT(m_network->thread() == thread());
    if (m_cache)
        connect(m_cache, &EncryptedCache::stateChanged, this, &AvatarImages::reset);
}

AvatarImages::~AvatarImages() {
    ++*m_lifetimeEpoch;
    const auto replies = m_replies;
    m_replies.clear();
    for (const auto& reply : replies) {
        if (reply) {
            disconnect(reply, nullptr, this, nullptr);
            reply->abort();
            reply->deleteLater();
        }
    }
}

quint64 AvatarImages::epoch() const { return m_epoch; }

qsizetype AvatarImages::cachedBytes() const { return m_bytes.totalCost(); }

void AvatarImages::setBackground(bool background) {
    constexpr int backgroundBytes = 8 * 1024 * 1024;
    m_bytes.setMaxCost(background ? backgroundBytes : kMemoryBytes);
    m_decoded.setMaxCost(background ? kDecodedBackgroundBytes : kDecodedMemoryBytes);
    pruneDecodedKeys();
}

void AvatarImages::pruneDecodedKeys() {
    for (auto it = m_latestDecodedKey.begin(); it != m_latestDecodedKey.end();) {
        if (!m_decoded.contains(it.value()))
            it = m_latestDecodedKey.erase(it);
        else
            ++it;
    }
}

QString AvatarImages::source(const QString& rawUrl, const QString& logicalVersion, const QString& shape) const {
    if (rawUrl.isEmpty())
        return {};
    const auto token = m_cache && m_cache->enabled() ? m_cache->namespaceToken() : QStringLiteral("memory");
    auto result = QStringLiteral("image://avatars/") + token + QLatin1Char('/') + QString::number(m_epoch) +
                  QLatin1Char('/') + encoded(rawUrl) + QLatin1Char('/') + encoded(logicalVersion);
    if (!shape.isEmpty()) {
        if (const auto parsed = parseMaskSpec(shape); parsed && parsed->kind != MaskKind::None)
            result += QLatin1Char('/') + shape;
    }
    return result;
}

void AvatarImages::reset() {
    ++m_epoch;
    m_lifetimeEpoch->store(m_epoch);
    const auto replies = m_replies;
    m_replies.clear();
    auto waiting = std::move(m_waiting);
    m_waiting.clear();
    m_bytes.clear();
    m_decoded.clear();
    m_latestDecodedKey.clear();
    for (const auto& reply : replies) {
        if (reply)
            reply->abort();
    }
    for (auto it = waiting.begin(); it != waiting.end(); ++it)
        for (auto& wait : it.value()) answer(wait.receiver, std::move(wait.done), {}, m_lifetimeEpoch, m_epoch);
    emit epochChanged();
}

QImage AvatarImages::cachedDecodedImage(const QString& rawUrl) const {
    if (const auto it = m_latestDecodedKey.constFind(rawUrl); it != m_latestDecodedKey.cend()) {
        if (const auto* cached = m_decoded.object(*it))
            return *cached;
    }
    return {};
}

void AvatarImages::requestBytes(QString rawUrl, QObject* receiver, ByteCallback done) {
    const auto target = QPointer(receiver);
    const QUrl url(rawUrl);
    if (rawUrl.isEmpty() || !url.isValid() ||
        (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("http"))) {
        answer(target, std::move(done), {}, m_lifetimeEpoch, m_epoch);
        return;
    }
    if (const auto* bytes = m_bytes.object(rawUrl)) {
        answer(target, std::move(done), *bytes, m_lifetimeEpoch, m_epoch);
        return;
    }
    const bool pending = m_waiting.contains(rawUrl);
    m_waiting[rawUrl].append({target, std::move(done)});
    if (pending)
        return;
    const auto serial = m_epoch;
    if (m_cache && m_cache->enabled()) {
        m_cache->read(EncryptedCache::Kind::Avatar,
                      rawUrl,
                      this,
                      [this, rawUrl, serial](EncryptedCache::ReadResult result) mutable {
                          if (serial != m_epoch)
                              return;
                          if (result.status == EncryptedCache::Status::Hit) {
                              finish(rawUrl, serial, std::move(result.bytes));
                          } else {
                              download(rawUrl, serial);
                          }
                      });
    } else {
        download(rawUrl, serial);
    }
}

void AvatarImages::download(const QString& rawUrl, quint64 serial, std::size_t attempt) {
    if (serial != m_epoch)
        return;
    QNetworkRequest request{QUrl(rawUrl)};
    request.setTransferTimeout(driscord::client_config::kAvatarTimeoutMs);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    auto* reply = m_network->get(request);
    m_replies.insert(rawUrl, reply);
    auto bytes = std::make_shared<QByteArray>();
    auto exceeded = std::make_shared<bool>(false);
    const auto read = [reply, bytes, exceeded] {
        const auto remaining = driscord::message_config::kFileBytes - bytes->size();
        bytes->append(reply->read(remaining + 1));
        if (bytes->size() > driscord::message_config::kFileBytes) {
            *exceeded = true;
            bytes->clear();
            reply->abort();
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, read);
    connect(reply, &QNetworkReply::metaDataChanged, this, [reply, exceeded] {
        if (reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > driscord::message_config::kFileBytes) {
            *exceeded = true;
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, rawUrl, serial, attempt, bytes, exceeded, read] {
        const bool current = serial == m_epoch;
        if (current && m_replies.value(rawUrl) == reply)
            m_replies.remove(rawUrl);
        if (current) {
            if (!*exceeded)
                read();
            if (reply->error() == QNetworkReply::NoError && !*exceeded && !bytes->isEmpty()) {
                if (m_cache && m_cache->enabled())
                    m_cache->write(EncryptedCache::Kind::Avatar, rawUrl, *bytes);
                finish(rawUrl, serial, std::move(*bytes));
            } else if (!*exceeded && temporaryFailure(*reply) &&
                       attempt < driscord::client_config::kAvatarRetryBackoff.size()) {
                QTimer::singleShot(driscord::client_config::kAvatarRetryBackoff[attempt],
                                   this,
                                   [this, rawUrl, serial, attempt] { download(rawUrl, serial, attempt + 1); });
            } else {
                finish(rawUrl, serial, {});
            }
        }
        reply->deleteLater();
    });
}

void AvatarImages::finish(const QString& rawUrl, quint64 serial, QByteArray bytes) {
    if (serial != m_epoch)
        return;
    if (!bytes.isEmpty())
        m_bytes.insert(rawUrl, new QByteArray(bytes), static_cast<int>(bytes.size()));
    const auto waiting = m_waiting.take(rawUrl);
    for (const auto& wait : waiting) answer(wait.receiver, wait.done, bytes, m_lifetimeEpoch, serial);
}

AvatarImageProvider::AvatarImageProvider(AvatarImages* images)
    : m_images(images) {}

QQuickImageResponse* AvatarImageProvider::requestImageResponse(const QString& id, const QSize& requestedSize) {
    auto* response = new AvatarResponse;
    const auto owner = m_images;
    const auto target = QPointer(response);
    // Provider requests may arrive on Qt Quick's loader thread. All access to
    // mutable AvatarImages state and the shared network manager is queued.
    if (owner) {
        QMetaObject::invokeMethod(
            owner,
            [owner, target, id, requestedSize] {
                if (!owner || !target)
                    return;
                const auto parts = id.split(QLatin1Char('/'));
                const auto token = owner->source(QStringLiteral("placeholder")).section(QLatin1Char('/'), 3, 3);
                MaskSpec mask{};
                bool valid = (parts.size() == 4 || parts.size() == 5) && parts[0] == token &&
                             parts[1] == QString::number(owner->epoch());
                if (valid && parts.size() == 5) {
                    if (const auto parsed = parseMaskSpec(parts[4]); parsed && parsed->kind != MaskKind::None)
                        mask = *parsed;
                    else
                        valid = false;
                }
                if (!valid) {
                    QMetaObject::invokeMethod(
                        target,
                        [target] {
                            if (target)
                                target->complete({});
                        },
                        Qt::QueuedConnection);
                    return;
                }
                const auto serial = owner->epoch();
                const auto gate = owner->m_lifetimeEpoch;
                const auto rawUrl = decoded(parts[2]);
                const auto shapeKey = parts.size() == 5 ? parts[4] : QString{};
                const auto cacheKey = decodedCacheKey(rawUrl, requestedSize, shapeKey);
                if (const auto* cached = owner->m_decoded.object(cacheKey)) {
                    QImage hit = *cached;
                    QMetaObject::invokeMethod(
                        target,
                        [target, gate, serial, hit = std::move(hit)]() mutable {
                            if (!target)
                                return;
                            if (serial != gate->load())
                                hit = {};
                            target->complete(std::move(hit));
                        },
                        Qt::QueuedConnection);
                    return;
                }
                owner->requestBytes(
                    rawUrl,
                    owner,
                    [owner, target, gate, serial, rawUrl, requestedSize, mask, cacheKey](QByteArray bytes) {
                        if (!target)
                            return;
                        if (serial != gate->load())
                            bytes.clear();
                        QThreadPool::globalInstance()->start([owner,
                                                              target,
                                                              gate,
                                                              serial,
                                                              rawUrl,
                                                              requestedSize,
                                                              mask,
                                                              cacheKey,
                                                              bytes = std::move(bytes)] {
                            auto image = decode(bytes, requestedSize, mask);
                            if (serial == gate->load() && !image.isNull() && image.width() <= kMaxCachedDecodedSide &&
                                image.height() <= kMaxCachedDecodedSide) {
                                if (auto* app = QCoreApplication::instance()) {
                                    QImage forCache = image;
                                    QMetaObject::invokeMethod(
                                        app,
                                        [owner,
                                         gate,
                                         serial,
                                         rawUrl,
                                         cacheKey,
                                         forCache = std::move(forCache)]() mutable {
                                            if (!owner || serial != gate->load() || owner->epoch() != serial)
                                                return;
                                            const auto cost =
                                                static_cast<int>(std::max<qsizetype>(1, forCache.sizeInBytes()));
                                            if (cost <= owner->m_decoded.maxCost()) {
                                                owner->m_decoded.insert(cacheKey,
                                                                        new QImage(std::move(forCache)),
                                                                        cost);
                                                owner->m_latestDecodedKey.insert(rawUrl, cacheKey);
                                                if (owner->m_latestDecodedKey.size() >
                                                    owner->m_decoded.count() * 2 + 16)
                                                    owner->pruneDecodedKeys();
                                            }
                                        },
                                        Qt::QueuedConnection);
                                }
                            }
                            if (target)
                                QMetaObject::invokeMethod(
                                    target,
                                    [target, gate, serial, image = std::move(image)]() mutable {
                                        if (!target)
                                            return;
                                        if (serial != gate->load())
                                            image = {};
                                        target->complete(std::move(image));
                                    },
                                    Qt::QueuedConnection);
                        });
                    });
            },
            Qt::QueuedConnection);
    } else {
        QMetaObject::invokeMethod(
            response,
            [target] {
                if (target)
                    target->complete({});
            },
            Qt::QueuedConnection);
    }
    return response;
}
