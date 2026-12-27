#include "storage/EncryptedCache.h"

#include "storage/Aead.h"
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPointer>
#include <QSaveFile>
#include <QThread>
#include <QTimeZone>
#include <QUrl>
#include <algorithm>
#include <atomic>
#include <optional>
#include <utility>
#if defined(Q_OS_UNIX)
#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace {
    using namespace driscord::aead;
    constexpr char kHeader[] = {'D', 'R', 'I', 'C', 1};
    constexpr qsizetype kHeaderBytes = sizeof(kHeader);

    QByteArray identityBytes(const QString& name, EncryptedCache::Kind kind, const QString& identity) {
        QByteArray bytes;
        QDataStream stream(&bytes, QIODevice::WriteOnly);
        stream.setVersion(QDataStream::Qt_6_0);
        stream << QByteArray(kHeader, kHeaderBytes) << name << static_cast<quint8>(kind) << identity;
        return bytes;
    }

    QString digest(const QByteArray& bytes) {
        return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    }

    qsizetype blobLimit(EncryptedCache::Kind kind) {
        switch (kind) {
            case EncryptedCache::Kind::Metadata:
                return driscord::client_config::kMetadataSnapshotBytes;
            case EncryptedCache::Kind::Avatar:
                return driscord::message_config::kFileBytes;
        }
        return 0;
    }

    QString kindDirectory(EncryptedCache::Kind kind) {
        switch (kind) {
            case EncryptedCache::Kind::Metadata:
                return QStringLiteral("/metadata");
            case EncryptedCache::Kind::Avatar:
                return QStringLiteral("/avatars");
        }
        return {};
    }

    QString blobFilename(const QString& name, EncryptedCache::Kind kind, const QString& identity) {
        QString prefix;
        if (kind == EncryptedCache::Kind::Metadata) {
            if (identity == QStringLiteral("catalogue")) {
                prefix = QStringLiteral("catalogue-");
            } else if (identity.startsWith(QStringLiteral("server/"))) {
                prefix = QStringLiteral("server-");
            } else if (identity.startsWith(QStringLiteral("chat/"))) {
                prefix = QStringLiteral("chat-");
            } else {
                prefix = QStringLiteral("other-");
            }
        }
        return prefix + digest(identityBytes(name, kind, identity)) + QStringLiteral(".cache");
    }

    void touchModifiedTime(const QString& path) {
#if defined(Q_OS_UNIX)
        const auto encoded = QFile::encodeName(path);
        ::utimensat(AT_FDCWD, encoded.constData(), nullptr, 0);
#else
        QFile used(path);
        if (used.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
            used.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
#endif
    }

    struct DirTrack {
        bool dirReady = false;
        bool scanned = false;
        qint64 totalBytes = 0;
        int writesSinceScan = 0;
        QHash<QString, qint64> fileSizes;
    };

    void trim(const QString& directory,
              qint64 quota,
              EncryptedCache::Kind kind,
              const QString& catalogue,
              DirTrack* track = nullptr) {
        QFileInfoList files;
        constexpr auto serverLimit = static_cast<qsizetype>(driscord::client_config::kCachedServerDocuments);
        constexpr auto chatLimit = static_cast<qsizetype>(driscord::message_config::kCachedConversations);
        const auto maxFileSize = std::min<qint64>(quota, blobLimit(kind) + kHeaderBytes + kNonceBytes + kTagBytes);
        qint64 total = 0;
        qsizetype servers = 0;
        qsizetype chats = 0;
        bool oversized = false;
        if (track) {
            track->fileSizes.clear();
            track->totalBytes = 0;
        }
        for (const auto& entry : QDirListing(directory, QDirListing::IteratorFlag::FilesOnly)) {
            const auto name = entry.fileName();
            if (!name.endsWith(QStringLiteral(".cache"), Qt::CaseInsensitive))
                continue;
            const auto& file = files.emplaceBack(entry.fileInfo());
            const auto size = file.size();
            total += size;
            oversized |= size > maxFileSize;
            if (track)
                track->fileSizes.insert(name, size);
            if (kind == EncryptedCache::Kind::Metadata) {
                servers += name.startsWith(QStringLiteral("server-"));
                chats += name.startsWith(QStringLiteral("chat-"));
            }
        }
        if (!oversized && total <= quota && servers <= serverLimit && chats <= chatLimit) {
            if (track) {
                track->totalBytes = total;
                track->scanned = true;
                track->writesSinceScan = 0;
            }
            return;
        }

        // Preserve QDir::Time | QDir::Reversed, including the tie-break for equal timestamps.
        std::sort(files.begin(), files.end(), [](const QFileInfo& a, const QFileInfo& b) {
            const auto delta = a.lastModified(QTimeZone::UTC).msecsTo(b.lastModified(QTimeZone::UTC));
            return delta ? delta > 0 : a.fileName() > b.fileName();
        });
        // The filename carries only a nonsecret category. Identities remain
        // authenticated inside AAD, without a plaintext metadata index.
        for (const auto& file : files) {
            const bool server =
                kind == EncryptedCache::Kind::Metadata && file.fileName().startsWith(QStringLiteral("server-"));
            const bool chat =
                kind == EncryptedCache::Kind::Metadata && file.fileName().startsWith(QStringLiteral("chat-"));
            if (file.size() > maxFileSize || (server && servers > serverLimit) || (chat && chats > chatLimit)) {
                if (QFile::remove(file.absoluteFilePath())) {
                    total -= file.size();
                    servers -= server;
                    chats -= chat;
                    if (track)
                        track->fileSizes.remove(file.fileName());
                }
            }
        }
        for (const auto& file : files) {
            if (total <= quota)
                break;
            if (file.fileName() == catalogue || !QFileInfo::exists(file.absoluteFilePath()))
                continue;
            if (QFile::remove(file.absoluteFilePath())) {
                total -= file.size();
                if (track)
                    track->fileSizes.remove(file.fileName());
            }
        }
        if (track) {
            track->totalBytes = total;
            track->scanned = true;
            track->writesSinceScan = 0;
        }
    }

    template<class Callback, class Value>
    void deliver(const QPointer<QObject>& receiver, Callback callback, Value value) {
        if (receiver && callback)
            QMetaObject::invokeMethod(
                receiver,
                [receiver, callback = std::move(callback), value = std::move(value)]() mutable {
                    if (receiver)
                        callback(std::move(value));
                },
                Qt::QueuedConnection);
    }
} // namespace

struct EncryptedCache::State {
    QString root;
    qint64 metadataQuota;
    qint64 avatarQuota;
    std::atomic<quint64> generation{0};
    // Accessed exclusively on m_worker's thread.
    QHash<QString, DirTrack> dirTracks;
};

EncryptedCache::EncryptedCache(QString root, QObject* parent, qint64 metadataQuota, qint64 avatarQuota)
    : QObject(parent)
    , m_state(std::make_shared<State>())
    , m_thread(new QThread)
    , m_worker(new QObject) {
    m_state->root = std::move(root);
    m_state->metadataQuota = std::max<qint64>(0, metadataQuota);
    m_state->avatarQuota = std::max<qint64>(0, avatarQuota);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
    m_thread->setObjectName(QStringLiteral("EncryptedCache"));
    m_thread->start();
}

EncryptedCache::~EncryptedCache() {
    ++m_state->generation;
    // Jobs retain only immutable inputs and State. Destruction revokes them
    // without making the UI wait for an outstanding filesystem operation.
    QMetaObject::invokeMethod(m_worker, [thread = m_thread] { thread->quit(); }, Qt::QueuedConnection);
    m_key.fill('\0');
}

QString EncryptedCache::accountNamespace(const QString& origin, const QString& profile, const QString& accountId) {
    const QUrl supplied(origin, QUrl::StrictMode);
    const auto scheme = supplied.scheme().toLower();
    if (!supplied.isValid() || supplied.host().isEmpty() || accountId.isEmpty() ||
        (scheme != QStringLiteral("https") && scheme != QStringLiteral("http")))
        return {};
    QUrl canonical;
    canonical.setScheme(scheme);
    canonical.setHost(supplied.host().toLower());
    const auto port = supplied.port();
    if (port != (scheme == QStringLiteral("https") ? 443 : 80))
        canonical.setPort(port);
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream << canonical.toString(QUrl::FullyEncoded) << profile << accountId;
    return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

bool EncryptedCache::activate(QString accountNamespace, QByteArray key) {
    if (enabled() && accountNamespace == m_namespace && key == m_key)
        return true;
    deactivate();
    if (accountNamespace.isEmpty() || key.size() != 32)
        return false;
    m_namespace = std::move(accountNamespace);
    m_key = std::move(key);
    emit stateChanged();
    return true;
}

void EncryptedCache::deactivate() {
    ++m_state->generation;
    m_namespace.clear();
    m_key.fill('\0');
    m_key.clear();
    const auto state = m_state;
    QMetaObject::invokeMethod(m_worker, [state] { state->dirTracks.clear(); }, Qt::QueuedConnection);
    emit stateChanged();
}

bool EncryptedCache::enabled() const { return m_key.size() == 32 && !m_namespace.isEmpty(); }
QString EncryptedCache::namespaceToken() const { return enabled() ? digest(m_namespace.toUtf8()) : QString(); }
quint64 EncryptedCache::generation() const { return m_state->generation.load(); }

void EncryptedCache::read(Kind kind, QString identity, QObject* receiver, ReadCallback done) {
    const auto state = m_state;
    const auto serial = generation();
    const auto name = m_namespace;
    const auto key = m_key;
    const auto target = QPointer(receiver);
    QMetaObject::invokeMethod(
        m_worker,
        [state, serial, name, key, kind, identity = std::move(identity), target, done = std::move(done)]() mutable {
            ReadResult result;
            if (serial != state->generation.load()) {
                result.status = Status::Stale;
            } else if (key.size() != 32 || name.isEmpty()) {
                result.status = Status::Disabled;
            } else {
                const auto aad = identityBytes(name, kind, identity);
                const auto directory = state->root + QLatin1Char('/') + digest(name.toUtf8()) + kindDirectory(kind);
                const auto quota = kind == Kind::Metadata ? state->metadataQuota : state->avatarQuota;
                const auto fileName = blobFilename(name, kind, identity);
                const auto path = directory + QLatin1Char('/') + fileName;
                QFile file(path);
                if (QFileInfo(path).isSymLink()) {
                    result.status = Status::Rejected;
                } else if (file.open(QIODevice::ReadOnly)) {
                    const auto limit = blobLimit(kind) + kHeaderBytes + kNonceBytes + kTagBytes;
                    const auto fileSize = file.size();
                    if (fileSize > limit || fileSize > quota || fileSize < kHeaderBytes + kNonceBytes + kTagBytes) {
                        result.status = Status::Rejected;
                    } else {
                        const auto envelope = file.read(fileSize + 1);
                        const auto plain =
                            envelope.size() <= limit
                                ? driscord::aead::open(key, aad, envelope, QByteArrayView(kHeader, kHeaderBytes))
                                : std::nullopt;
                        if (plain) {
                            result.status = Status::Hit;
                            result.bytes = *plain;
                        } else {
                            result.status = Status::Rejected;
                        }
                    }
                    file.close();
                    if (result.status == Status::Hit && serial == state->generation.load())
                        touchModifiedTime(path);
                    if (result.status == Status::Rejected && serial == state->generation.load()) {
                        if (QFile::remove(path)) {
                            if (auto it = state->dirTracks.find(directory); it != state->dirTracks.end()) {
                                if (const auto prev = it->fileSizes.take(fileName))
                                    it->totalBytes = std::max<qint64>(0, it->totalBytes - prev);
                            }
                        }
                    }
                }
            }
            if (serial != state->generation.load())
                result = {Status::Stale, {}};
            ReadCallback guarded = [state, serial, done = std::move(done)](ReadResult result) mutable {
                if (serial != state->generation.load())
                    result = {Status::Stale, {}};
                if (done)
                    done(std::move(result));
            };
            deliver(target, std::move(guarded), std::move(result));
        },
        Qt::QueuedConnection);
}

void EncryptedCache::write(Kind kind, QString identity, QByteArray bytes, QObject* receiver, Completion done) {
    const auto state = m_state;
    const auto serial = generation();
    const auto name = m_namespace;
    const auto key = m_key;
    const auto target = QPointer(receiver);
    QMetaObject::invokeMethod(
        m_worker,
        [state,
         serial,
         name,
         key,
         kind,
         identity = std::move(identity),
         bytes = std::move(bytes),
         target,
         done = std::move(done)]() mutable {
            const auto store = [&]() -> Status {
                if (serial != state->generation.load())
                    return Status::Stale;
                if (key.size() != 32 || name.isEmpty())
                    return Status::Disabled;
                const auto quota = kind == Kind::Metadata ? state->metadataQuota : state->avatarQuota;
                if (bytes.size() > blobLimit(kind) || bytes.size() + kHeaderBytes + kNonceBytes + kTagBytes > quota)
                    return Status::Rejected;
                const auto aad = identityBytes(name, kind, identity);
                const auto envelope = seal(key, aad, bytes, QByteArrayView(kHeader, kHeaderBytes));
                if (envelope.isEmpty())
                    return Status::IoError;
                if (serial != state->generation.load())
                    return Status::Stale;
                const auto directory = state->root + QLatin1Char('/') + digest(name.toUtf8()) + kindDirectory(kind);
                auto& track = state->dirTracks[directory];
                const auto ensureDirectory = [&]() -> bool {
                    if (!QDir().mkpath(directory))
                        return false;
                    QFile::setPermissions(QFileInfo(directory).absolutePath(),
                                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
                    QFile::setPermissions(directory,
                                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
                    track.dirReady = true;
                    return true;
                };
                if (!track.dirReady && !ensureDirectory())
                    return Status::IoError;
                const auto fileName = blobFilename(name, kind, identity);
                const auto fullPath = directory + QLatin1Char('/') + fileName;
                QSaveFile file(fullPath);
                file.setDirectWriteFallback(false);
                if (!file.open(QIODevice::WriteOnly)) {
                    // External cleanup may have deleted the directory after dirReady became true:
                    // reset cached directory tracking, recreate the directory once, and retry.
                    track = DirTrack{};
                    if (!ensureDirectory() || !file.open(QIODevice::WriteOnly))
                        return Status::IoError;
                }
                file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
                if (file.write(envelope) != envelope.size())
                    return Status::IoError;
                if (serial != state->generation.load()) {
                    file.cancelWriting();
                    return Status::Stale;
                }
                if (!file.commit())
                    return Status::IoError;
                const qint64 writtenSize = envelope.size();
                constexpr int kReconcileInterval = 64;
                if (kind == Kind::Avatar && track.scanned && track.writesSinceScan < kReconcileInterval) {
                    const qint64 prevSize = track.fileSizes.value(fileName, 0);
                    track.fileSizes.insert(fileName, writtenSize);
                    track.totalBytes = std::max<qint64>(0, track.totalBytes - prevSize) + writtenSize;
                    ++track.writesSinceScan;
                    if (track.totalBytes > quota)
                        trim(directory,
                             quota,
                             kind,
                             blobFilename(name, Kind::Metadata, QStringLiteral("catalogue")),
                             &track);
                } else {
                    trim(directory,
                         quota,
                         kind,
                         blobFilename(name, Kind::Metadata, QStringLiteral("catalogue")),
                         &track);
                }
                return Status::Stored;
            };
            const auto result = store();
            Completion guarded = [state, serial, done = std::move(done)](Status result) mutable {
                if (done)
                    done(serial == state->generation.load() ? result : Status::Stale);
            };
            deliver(target, std::move(guarded), result);
        },
        Qt::QueuedConnection);
}

void EncryptedCache::remove(Kind kind, QString identity, QObject* receiver, Completion done) {
    const auto state = m_state;
    const auto serial = generation();
    const auto name = m_namespace;
    const bool available = enabled();
    const auto target = QPointer(receiver);
    QMetaObject::invokeMethod(
        m_worker,
        [state,
         serial,
         name,
         available,
         kind,
         identity = std::move(identity),
         target,
         done = std::move(done)]() mutable {
            Status result;
            if (serial != state->generation.load()) {
                result = Status::Stale;
            } else if (!available) {
                result = Status::Disabled;
            } else {
                const auto directory = state->root + QLatin1Char('/') + digest(name.toUtf8()) + kindDirectory(kind);
                const auto fileName = blobFilename(name, kind, identity);
                const auto path = directory + QLatin1Char('/') + fileName;
                const auto info = QFileInfo(path);
                result =
                    (!info.exists() && !info.isSymLink()) || QFile::remove(path) ? Status::Removed : Status::IoError;
                if (result == Status::Removed) {
                    if (auto it = state->dirTracks.find(directory); it != state->dirTracks.end()) {
                        if (const auto prev = it->fileSizes.take(fileName))
                            it->totalBytes = std::max<qint64>(0, it->totalBytes - prev);
                    }
                }
            }
            Completion guarded = [state, serial, done = std::move(done)](Status result) mutable {
                if (done)
                    done(serial == state->generation.load() ? result : Status::Stale);
            };
            deliver(target, std::move(guarded), result);
        },
        Qt::QueuedConnection);
}

void EncryptedCache::erase(QString accountNamespace, QObject* receiver, Completion done) {
    if (accountNamespace == m_namespace)
        deactivate();
    const auto state = m_state;
    const auto target = QPointer(receiver);
    QMetaObject::invokeMethod(
        m_worker,
        [state, name = std::move(accountNamespace), target, done = std::move(done)]() mutable {
            const auto directory = state->root + QLatin1Char('/') + digest(name.toUtf8());
            for (auto it = state->dirTracks.begin(); it != state->dirTracks.end();) {
                if (it.key().startsWith(directory))
                    it = state->dirTracks.erase(it);
                else
                    ++it;
            }
            const auto removed =
                !name.isEmpty() && (!QFileInfo::exists(directory) || QDir(directory).removeRecursively());
            deliver(target, std::move(done), removed ? Status::Removed : Status::IoError);
        },
        Qt::QueuedConnection);
}
