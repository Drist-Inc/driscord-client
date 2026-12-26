#pragma once
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QQuickImageProvider>
#include <QString>
#include <memory>

class ThumbnailStore final {
public:
    void store(const QString& key, QImage image);
    void clear();
    [[nodiscard]] QImage image(const QString& key) const;

private:
    mutable QMutex m_mutex;
    QHash<QString, QImage> m_images;
};

class ThumbnailProvider final : public QQuickImageProvider {
public:
    explicit ThumbnailProvider(std::shared_ptr<const ThumbnailStore> store);

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

private:
    const std::shared_ptr<const ThumbnailStore> m_store;
};
