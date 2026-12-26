#include "data/AttachmentCache.h"
#include "config.hpp"
#include "media/sandboxed_image_decoder.hpp"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QSaveFile>
#include <QSize>
#include <QThreadPool>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <span>
#include <utility>

namespace {
    namespace message_config = driscord::message_config;

    constexpr QLatin1StringView kPreviewSuffix(".preview");
    constexpr QLatin1StringView kGifPrefix("gif-");
    constexpr QLatin1StringView kVideoPosterPrefix("video-poster-");
    constexpr qsizetype kVideoPosterMaxBytes = 512 * 1024;
    constexpr QSize kVideoPosterMaxSize(400, 225);

    bool validVideoPoster(const QByteArray& jpeg) {
        if (jpeg.isEmpty() || jpeg.size() > kVideoPosterMaxBytes)
            return false;
        const driscord::media::DecodeLimits limits{
            .max_input_bytes = static_cast<size_t>(kVideoPosterMaxBytes),
            .max_width = static_cast<uint32_t>(kVideoPosterMaxSize.width()),
            .max_height = static_cast<uint32_t>(kVideoPosterMaxSize.height()),
            .max_pixels = static_cast<uint32_t>(kVideoPosterMaxSize.width() * kVideoPosterMaxSize.height()),
            .max_memory_bytes = 4u * 1024u * 1024u,
            .required_format = driscord::media::ImageFormat::Jpeg,
            .apply_exif_orientation = false,
        };
        return driscord::media::decode_image_sandboxed(
                   std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(jpeg.constData()),
                                            static_cast<size_t>(jpeg.size())),
                   limits)
            .has_value();
    }

    void touch(const QString& path) {
        QFile file(path);
        if (file.open(QIODevice::Append))
            file.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
    }

    QStringList evict(const QString& dir, qint64 limit, const QSet<QString>& keep) {
        auto files = QDir(dir).entryInfoList(QDir::Files, QDir::Unsorted);
        qint64 total = 0;
        for (const auto& file : std::as_const(files)) total += file.size();
        QStringList removed;
        if (total <= limit)
            return removed;
        std::sort(files.begin(), files.end(), [](const QFileInfo& a, const QFileInfo& b) {
            return a.lastModified(QTimeZone::UTC) < b.lastModified(QTimeZone::UTC);
        });
        const qint64 target = limit / 10 * 9;
        const auto fresh = QDateTime::currentDateTime().addMSecs(-message_config::kTransferIdleTimeoutMs);
        for (const auto& file : files) {
            if (total <= target || file.lastModified() > fresh)
                break;
            const QString path = file.absoluteFilePath();
            if (keep.contains(path))
                continue;
            if (QFile::remove(path))
                removed.append(path);
            else if (QFileInfo::exists(path))
                continue;
            total -= file.size();
        }
        return removed;
    }
} // namespace

AttachmentCache::AttachmentCache(QString dir, qint64 limit, Refetch refetch, RefetchGif refetchGif, QObject* parent)
    : QObject(parent)
    , m_dir(std::move(dir))
    , m_limit(limit)
    , m_refetch(std::move(refetch))
    , m_refetchGif(std::move(refetchGif))
    , m_trim(new QTimer(this)) {
    m_trim->setSingleShot(true);
    m_trim->setInterval(0);
    connect(m_trim, &QTimer::timeout, this, &AttachmentCache::trim);
}

QString AttachmentCache::attachmentPath(handlers::AttachmentId attachment, bool preview) const {
    return m_dir + QLatin1Char('/') + QString::number(attachment.value) +
           (preview ? QString(kPreviewSuffix) : QString());
}

QString AttachmentCache::gifPath(handlers::GifId gif, bool preview) const {
    return m_dir + QLatin1Char('/') + QString(kGifPrefix) + QString::number(gif.value) +
           (preview ? QString(kPreviewSuffix) : QString());
}

QString AttachmentCache::videoPosterPath(handlers::AttachmentId attachment) const {
    return m_dir + QLatin1Char('/') + QString(kVideoPosterPrefix) + QString::number(attachment.value) +
           QStringLiteral(".jpg");
}

QString AttachmentCache::videoPoster(handlers::AttachmentId attachment) {
    if (attachment.value <= 0)
        return {};
    const QString path = videoPosterPath(attachment);
    if (!QFileInfo::exists(path)) {
        m_verifiedPosters.remove(path);
        return {};
    }
    if (m_verifiedPosters.contains(path))
        return handOut(path.toStdString());
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray jpeg = file.read(kVideoPosterMaxBytes + 1);
    if (!validVideoPoster(jpeg)) {
        file.close();
        QFile::remove(path);
        return {};
    }
    m_verifiedPosters.insert(path);
    return handOut(path.toStdString());
}

bool AttachmentCache::storeVideoPoster(handlers::AttachmentId attachment, const QByteArray& jpeg) {
    if (attachment.value <= 0 || !validVideoPoster(jpeg) || !QDir().mkpath(m_dir))
        return false;
    const QString path = videoPosterPath(attachment);
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(jpeg) != jpeg.size() || !file.commit())
        return false;
    m_verifiedPosters.insert(path);
    trimSoon();
    return true;
}

void AttachmentCache::storeVideoPosterAsync(handlers::AttachmentId attachment, QByteArray jpeg) {
    if (attachment.value <= 0 || jpeg.isEmpty() || jpeg.size() > kVideoPosterMaxBytes)
        return;
    const QString dir = m_dir;
    const QString path = videoPosterPath(attachment);
    QThreadPool::globalInstance()->start([self = QPointer<AttachmentCache>(this), dir, path, jpeg = std::move(jpeg)] {
        if (!validVideoPoster(jpeg) || !QDir().mkpath(dir))
            return;
        QSaveFile file(path);
        file.setDirectWriteFallback(false);
        if (!file.open(QIODevice::WriteOnly) || file.write(jpeg) != jpeg.size() || !file.commit())
            return;
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                app,
                [self, path] {
                    if (!self)
                        return;
                    self->m_verifiedPosters.insert(path);
                    self->trimSoon();
                },
                Qt::QueuedConnection);
    });
}

void AttachmentCache::markVideoPosterStored(handlers::AttachmentId attachment) {
    if (attachment.value <= 0)
        return;
    const QString path = videoPosterPath(attachment);
    m_verifiedPosters.insert(path);
    (void) handOut(path.toStdString());
    trimSoon();
}

QString AttachmentCache::handOut(const std::string& held) {
    if (held.empty())
        return {};
    const QString path = QString::fromStdString(held);
    if (!m_handed.contains(path)) {
        m_handed.insert(path);
        QThreadPool::globalInstance()->start([path] { touch(path); });
    }
    return QUrl::fromLocalFile(path).toString();
}

void AttachmentCache::forgetShown() { m_handed.clear(); }

void AttachmentCache::trimSoon() { m_trim->start(); }

void AttachmentCache::trim() {
    m_trim->stop();
    if (m_trimming) {
        m_trimPending = true;
        return;
    }
    m_trimming = true;
    QThreadPool::globalInstance()->start(
        [self = QPointer<AttachmentCache>(this), dir = m_dir, limit = m_limit, keep = m_handed] {
            const QStringList removed = evict(dir, limit, keep);
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(
                    app,
                    [self, removed] {
                        if (!self)
                            return;
                        self->evicted(removed);
                        if (!self)
                            return;
                        self->m_trimming = false;
                        if (std::exchange(self->m_trimPending, false))
                            self->trimSoon();
                    },
                    Qt::QueuedConnection);
        });
}

void AttachmentCache::stop() {
    m_trim->stop();
    m_trimPending = false;
    m_handed.clear();
    m_verifiedPosters.clear();
}

void AttachmentCache::evicted(const QStringList& paths) {
    for (const auto& path : paths) {
        m_verifiedPosters.remove(path);
        if (!m_handed.remove(path))
            continue;
        QString name = QFileInfo(path).fileName();
        if (name.startsWith(kVideoPosterPrefix))
            continue;
        const bool preview = name.endsWith(kPreviewSuffix);
        if (preview)
            name.chop(kPreviewSuffix.size());
        if (name.startsWith(kGifPrefix)) {
            m_refetchGif(handlers::GifId{name.mid(kGifPrefix.size()).toLongLong()}, preview);
            continue;
        }
        m_refetch(handlers::AttachmentId{name.toLongLong()}, preview);
    }
}
