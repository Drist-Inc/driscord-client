#pragma once

#include "config.hpp"
#include <QByteArray>
#include <QCache>
#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QQuickAsyncImageProvider>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <functional>
#include <memory>

class EncryptedCache;
class QNetworkAccessManager;
class QNetworkReply;

// One byte source for avatar images, animated sources and tint calculation.
// Network access stays on its owner's thread; disk and decoding use workers.
class AvatarImages final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(AvatarImages)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(quint64 epoch READ epoch NOTIFY epochChanged)
public:
    using ByteCallback = std::function<void(QByteArray)>;

    AvatarImages(EncryptedCache* cache, QNetworkAccessManager* network, QObject* parent = nullptr);
    ~AvatarImages() override;

    quint64 epoch() const;
    qsizetype cachedBytes() const;
    void setBackground(bool background);
    Q_INVOKABLE QString source(const QString& rawUrl,
                               const QString& logicalVersion = {},
                               const QString& shape = {}) const;
    void requestBytes(QString rawUrl, QObject* receiver, ByteCallback done);
    QImage cachedDecodedImage(const QString& rawUrl) const;

signals:
    void epochChanged();

private:
    friend class AvatarImageProvider;
    class Response;
    struct Waiting {
        QPointer<QObject> receiver;
        ByteCallback done;
    };
    void reset();
    void pruneDecodedKeys();
    void clearPendingDecodes();
    void finishDecode(const QString& rawUrl, const QString& cacheKey, const QImage& image);
    void deliver(const QPointer<Response>& target, QImage image);
    void download(const QString& rawUrl, quint64 epoch, std::size_t attempt = 0);
    void finish(const QString& rawUrl, quint64 epoch, QByteArray bytes);

    EncryptedCache* m_cache;
    QNetworkAccessManager* m_network;
    quint64 m_epoch = 0;
    std::shared_ptr<std::atomic<quint64>> m_lifetimeEpoch;
    QCache<QString, QByteArray> m_bytes;
    QCache<QString, QImage> m_decoded;
    QHash<QString, QString> m_latestDecodedKey;
    QHash<QString, QList<QPointer<Response>>> m_pendingDecodes;
    QHash<QString, QList<Waiting>> m_waiting;
    QHash<QString, QPointer<QNetworkReply>> m_replies;
};

// Ownership transfers to QQmlEngine through addImageProvider("avatars", ...).
class AvatarImageProvider final : public QQuickAsyncImageProvider {
public:
    explicit AvatarImageProvider(AvatarImages* images);
    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;

private:
    QPointer<AvatarImages> m_images;
};
