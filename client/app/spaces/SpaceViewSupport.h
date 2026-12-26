#pragma once

#include "api/spaces/render/geometry.hpp"
#include "api/spaces/render/pixels.hpp"
#include <QCache>
#include <QColor>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QRectF>
#include <QString>
#include <QVariantList>
#include <map>
#include <memory>
#include <span>
#include <vector>

class QQmlEngine;

namespace space_view {
    void installImageProvider(QQmlEngine& engine);

    // Keep generated pixels available to QML for the lifetime of their render records.
    class Raster {
    public:
        Raster() = default;
        explicit Raster(const QImage& image);
        QString source() const;
        QImage image() const;

    private:
        struct Entry;
        std::shared_ptr<Entry> m_entry;
    };

    inline driscord::spaces::render::Pixels pixels(QImage image) {
        if (image.isNull())
            return {};
        // Both the catalogue decoder and the wall painter use 32-bit images.
        // Keep the shared QImage alive and avoid format dispatch on every lookup.
        const int width = image.width(), height = image.height();
        const auto stride = image.bytesPerLine();
        const auto* data = image.constBits();
        if (image.format() == QImage::Format_RGBA8888)
            return {width, height, [data, stride, storage = std::move(image)](int x, int y) {
                        const auto* p = data + y * stride + x * 4;
                        return qRgba(p[0], p[1], p[2], p[3]);
                    }};
        if (image.format() == QImage::Format_ARGB32_Premultiplied || image.format() == QImage::Format_ARGB32)
            return {width, height, [data, stride, storage = std::move(image)](int x, int y) {
                        return reinterpret_cast<const QRgb*>(data + y * stride)[x];
                    }};
        return {width, height, [image = std::move(image)](int x, int y) { return image.pixel(x, y); }};
    }
    inline QPointF point(driscord::spaces::ScreenPoint p) { return {p.x, p.y}; }
    inline QRectF rect(driscord::spaces::render::Bounds b) { return {b.x, b.y, b.w, b.h}; }
    inline driscord::spaces::render::Bounds bounds(QRectF r) { return {r.x(), r.y(), r.width(), r.height()}; }
    class ArtworkCache {
    public:
        struct State;

        ArtworkCache();
        QImage image(const QString& source);
        void clear();
        std::shared_ptr<State> state() const { return m_state; }
        static QImage imageFromState(const std::shared_ptr<State>& state, const QString& source);
        static bool containsInState(const std::shared_ptr<State>& state, const QString& source);

    private:
        std::shared_ptr<State> m_state;
    };

    struct DecodedResources {
        QMutex mutex;
        QCache<QString, QImage> images{32 * 1024 * 1024};
    };

    inline DecodedResources& decodedResources() {
        static DecodedResources store;
        return store;
    }

    inline QImage lookupDecodedResource(const QString& source) {
        auto& store = decodedResources();
        QMutexLocker lock(&store.mutex);
        if (const auto* cached = store.images.object(source))
            return *cached;
        return {};
    }

    inline void rememberDecodedResource(const QString& source, const QImage& image) {
        if (source.isEmpty() || image.isNull())
            return;
        auto& store = decodedResources();
        const auto cost = image.sizeInBytes() + source.size() * qsizetype(sizeof(QChar));
        QMutexLocker lock(&store.mutex);
        if (cost <= store.images.maxCost())
            store.images.insert(source, new QImage(image), cost);
    }

    inline void forgetDecodedResource(const QString& source) {
        if (source.isEmpty())
            return;
        auto& store = decodedResources();
        QMutexLocker lock(&store.mutex);
        store.images.remove(source);
    }

    struct PanelCutout {
        QRectF bounds;
        QImage image;
        double depth;
    };
    using PanelWallCutouts = std::map<int, std::vector<PanelCutout>>;

    bool erasePanelCoverage(QImage& image, QRectF bounds, double depth, std::span<const PanelCutout> cutouts);
    bool panelCovers(QPointF point, double depth, std::span<const PanelCutout> cutouts);
    QString text(std::string_view value);
    QColor color(std::uint32_t rgb);
    QVariantList polygon(int left, int top, int right, int bottom, int elevation, driscord::spaces::Facing camera);
    QString sprite(driscord::spaces::Asset asset, driscord::spaces::Facing facing);
    QImage resourceImage(std::string_view source);
} // namespace space_view
