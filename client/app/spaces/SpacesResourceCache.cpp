#include "spaces/SpacesResourceCache.h"
#include "media/sandboxed_image_decoder.hpp"
#include "spaces/SpaceViewSupport.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrl>
#include <algorithm>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>

using namespace driscord::spaces;
struct SpacesResourceCache::State {
    QString root;
    std::mutex mutex;
    std::set<std::string> pinned;
    struct Fingerprint {
        qint64 size = 0;
        QDateTime modified;
        QDateTime metadataChanged;
        bool operator==(const Fingerprint&) const = default;
    };
    struct Verified {
        Fingerprint fingerprint;
        std::uint64_t used = 0;
    };
    std::map<std::string, Verified> verified;
    std::uint64_t useCounter = 0;

    static std::optional<Fingerprint> fileFingerprint(const QString& name) {
        QFileInfo info(name);
        info.refresh();
        if (!info.isFile())
            return {};
        return Fingerprint{info.size(), info.lastModified(), info.metadataChangeTime()};
    }
    void forget(const std::string& hash) {
        {
            std::lock_guard lock(mutex);
            verified.erase(hash);
        }
        const auto name = root + QLatin1Char('/') + QString::fromStdString(hash) + QStringLiteral(".png");
        space_view::forgetDecodedResource(QUrl::fromLocalFile(name).toString(QUrl::FullyEncoded));
    }
    void remember(const std::string& hash, Fingerprint fingerprint, const QDateTime& verificationStarted) {
        std::lock_guard lock(mutex);
        // Qt exposes millisecond timestamps. A write in either still-open
        // timestamp bucket could otherwise leave the fingerprint unchanged.
        if (!fingerprint.modified.isValid() || !fingerprint.metadataChanged.isValid() ||
            fingerprint.modified >= verificationStarted || fingerprint.metadataChanged >= verificationStarted) {
            verified.erase(hash);
            return;
        }
        verified[hash] = {std::move(fingerprint), ++useCounter};
        while (verified.size() > 4096) {
            const auto oldest =
                std::min_element(verified.begin(), verified.end(), [](const auto& lhs, const auto& rhs) {
                    return lhs.second.used < rhs.second.used;
                });
            verified.erase(oldest);
        }
    }
    bool verifiedHit(const std::string& hash, const Fingerprint& fingerprint) {
        std::lock_guard lock(mutex);
        const auto it = verified.find(hash);
        if (it == verified.end() || it->second.fingerprint != fingerprint) {
            if (it != verified.end())
                verified.erase(it);
            return false;
        }
        const auto now = QDateTime::currentDateTimeUtc();
        if (fingerprint.modified.msecsTo(now) >= 5 * 60 * 1000) {
            verified.erase(it);
            return false;
        }
        it->second.used = ++useCounter;
        return true;
    }
};
namespace {
    bool valid(const ResourceImage& image, const QByteArray& bytes, QImage* decodedOut = nullptr) {
        if (image.hash.size() != 64 || image.bytes < 1 || image.bytes > 1048576 ||
            bytes.size() != static_cast<qsizetype>(image.bytes) || bytes.size() < 24 ||
            !bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a")))
            return false;
        const auto number = [&](int at) {
            std::uint32_t n = 0;
            for (int i = 0; i < 4; ++i) n = (n << 8) | static_cast<unsigned char>(bytes[at + i]);
            return n;
        };
        const auto width = number(16), height = number(20);
        if (width < 1 || height < 1 || width > 2048 || height > 2048 ||
            QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString() != image.hash)
            return false;
        const driscord::media::DecodeLimits limits{
            .max_input_bytes = 1048576u,
            .max_width = 2048u,
            .max_height = 2048u,
            .max_pixels = 2048u * 2048u,
            .max_memory_bytes = 32u * 1024u * 1024u,
            .required_format = driscord::media::ImageFormat::Png,
            .apply_exif_orientation = false,
        };
        const auto decoded = driscord::media::decode_image_sandboxed(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.constData()),
                                     static_cast<size_t>(bytes.size())),
            limits);
        if (!decoded.has_value() || decoded->width != static_cast<int>(width) ||
            decoded->height != static_cast<int>(height))
            return false;
        if (decodedOut)
            *decodedOut = QImage(decoded->rgba.data(), decoded->width, decoded->height, QImage::Format_RGBA8888).copy();
        return true;
    }
    QString path(const QString& root, const std::string& hash) {
        return root + QLatin1Char('/') + QString::fromStdString(hash) + QStringLiteral(".png");
    }
    std::string source(const QString& file) {
        return QUrl::fromLocalFile(file).toString(QUrl::FullyEncoded).toStdString();
    }
} // namespace
SpacesResourceCache::SpacesResourceCache(QObject* parent)
    : QObject(parent)
    , m_state(std::make_shared<State>()) {
    m_state->root =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/spaces/catalog/images");
}
void SpacesResourceCache::pin(std::vector<std::string> hashes) {
    std::lock_guard lock(m_state->mutex);
    m_state->pinned = {hashes.begin(), hashes.end()};
}
void SpacesResourceCache::inspect(std::vector<ResourceImage> images,
                                  std::function<void(std::expected<ResourceFiles, std::string>)> done) {
    const auto owner = QPointer(this);
    const auto state = m_state;
    QThreadPool::globalInstance()->start([owner, state, images = std::move(images), done = std::move(done)]() mutable {
        ResourceFiles result;
        for (const auto& image : images) {
            const auto name = path(state->root, image.hash);
            const auto verificationStarted = QDateTime::currentDateTimeUtc();
            const auto before = state->fileFingerprint(name);
            if (!before || image.bytes > 1048576 || before->size != static_cast<qint64>(image.bytes)) {
                state->forget(image.hash);
                if (before)
                    QFile::remove(name);
                continue;
            }
            if (state->verifiedHit(image.hash, *before)) {
                result[image.hash] = source(name);
                continue;
            }
            QFile file(name);
            if (!file.open(QIODevice::ReadOnly)) {
                state->forget(image.hash);
                continue;
            }
            if (file.size() != static_cast<qint64>(image.bytes) || image.bytes > 1048576) {
                file.close();
                state->forget(image.hash);
                QFile::remove(name);
                continue;
            }
            const auto data = file.readAll();
            QImage decodedImage;
            if (!valid(image, data, &decodedImage)) {
                file.close();
                state->forget(image.hash);
                QFile::remove(name);
                continue;
            }
            file.close();
            const auto afterRead = state->fileFingerprint(name);
            if (!afterRead || *afterRead != *before) {
                state->forget(image.hash);
                continue;
            }
            const auto now = QDateTime::currentDateTimeUtc();
            if (afterRead->modified.msecsTo(now) >= 5 * 60 * 1000) {
                state->forget(image.hash);
                QFile touch(name);
                if (touch.open(QIODevice::ReadWrite)) {
                    touch.setFileTime(now, QFileDevice::FileModificationTime);
                    touch.close();
                }
            } else
                state->remember(image.hash, *afterRead, verificationStarted);
            const auto url = source(name);
            space_view::rememberDecodedResource(QString::fromStdString(url), decodedImage);
            result[image.hash] = url;
        }
        if (owner)
            QMetaObject::invokeMethod(
                owner,
                [owner, done = std::move(done), result = std::move(result)]() mutable {
                    if (owner)
                        done(std::move(result));
                },
                Qt::QueuedConnection);
    });
}
void SpacesResourceCache::store(std::vector<ResourceBytes> images,
                                std::function<void(std::expected<ResourceFiles, std::string>)> done) {
    const auto owner = QPointer(this);
    const auto state = m_state;
    QThreadPool::globalInstance()->start([owner, state, images = std::move(images), done = std::move(done)]() mutable {
        std::expected<ResourceFiles, std::string> result = ResourceFiles{};
        if (!QDir().mkpath(state->root))
            result = std::unexpected("Could not create the Space resource cache.");
        if (result)
            for (const auto& image : images) {
                const auto data = QByteArray::fromStdString(image.bytes);
                QImage decodedImage;
                if (!valid(image.image, data, &decodedImage)) {
                    result = std::unexpected("A downloaded Space image failed verification.");
                    break;
                }
                const auto name = path(state->root, image.image.hash);
                QSaveFile file(name);
                if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                    result = std::unexpected("Could not save a Space resource. Check available disk space and retry.");
                    break;
                }
                state->forget(image.image.hash);
                const auto url = source(name);
                space_view::rememberDecodedResource(QString::fromStdString(url), decodedImage);
                (*result)[image.image.hash] = url;
            }
        std::set<std::string> pinned;
        {
            std::lock_guard lock(state->mutex);
            pinned = state->pinned;
        }
        const auto files =
            QDir(state->root).entryInfoList({QStringLiteral("*.png")}, QDir::Files, QDir::Time | QDir::Reversed);
        qint64 total = 0;
        for (const auto& file : files) total += file.size();
        for (const auto& file : files) {
            if (total <= 256 * 1024 * 1024)
                break;
            if (pinned.contains(file.completeBaseName().toStdString()))
                continue;
            if (QFile::remove(file.absoluteFilePath())) {
                total -= file.size();
                state->forget(file.completeBaseName().toStdString());
            }
        }
        if (owner)
            QMetaObject::invokeMethod(
                owner,
                [owner, done = std::move(done), result = std::move(result)]() mutable {
                    if (owner)
                        done(std::move(result));
                },
                Qt::QueuedConnection);
    });
}
