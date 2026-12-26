#include "media/ThumbnailProvider.h"
#include <QMutexLocker>
#include <utility>

void ThumbnailStore::store(const QString& key, QImage image) {
    QMutexLocker lock(&m_mutex);
    m_images.insert(key, std::move(image));
}

void ThumbnailStore::clear() {
    QMutexLocker lock(&m_mutex);
    m_images.clear();
}

QImage ThumbnailStore::image(const QString& key) const {
    QMutexLocker lock(&m_mutex);
    return m_images.value(key);
}

ThumbnailProvider::ThumbnailProvider(std::shared_ptr<const ThumbnailStore> store)
    : QQuickImageProvider(QQuickImageProvider::Image)
    , m_store(std::move(store)) {}

QImage ThumbnailProvider::requestImage(const QString& id, QSize* size, const QSize&) {
    auto image = m_store->image(id);
    if (size)
        *size = image.size();
    return image;
}
