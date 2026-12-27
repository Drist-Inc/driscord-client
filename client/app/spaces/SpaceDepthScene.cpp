#include "api/spaces/scene/catalog.hpp"
#include "spaces/SpaceCanvas.h"
#include "spaces/SpaceWallRenderer.h"
#include <QPainter>
#include <algorithm>
#include <cmath>

using namespace driscord::spaces;
using namespace driscord::spaces::render;
using namespace space_view;

namespace {
    QImage maskImage(const DepthMask& mask) {
        if (mask.isNull())
            return {};
        return QImage(reinterpret_cast<const uchar*>(mask.pixels.data()),
                      mask.width,
                      mask.height,
                      QImage::Format_ARGB32_Premultiplied);
    }
} // namespace
const SpaceCanvas::GroupLayout& SpaceCanvas::tileGroups() const {
    if (!m_tileGroups)
        m_tileGroups = render::tileGroups(scene(), camera());
    return *m_tileGroups;
}
double SpaceCanvas::groupedObjectDepth(const DrawObject& object) const {
    return render::groupedObjectDepth(projection(), tileGroups(), object);
}
const SpaceDepth& SpaceCanvas::geometryDepth() const {
    const auto revision = wallRenderRevision();
    if (m_geometryDepth) {
        if (revision != m_depthWallRevision) {
            const auto dirty = m_geometryDepth->updateCutaways(m_walls->depthSurfaces(),
                                                               [this](int id) { return wallObjectOpacity(id) >= .5; });
            // Wall model decoration can reach this revision before updateCutawayModels().
            // Invalidate every mask before notifying delegates or resolving a screen's host.
            std::set<DepthKey> objects;
            for (const auto key : dirty) {
                m_depthMasks.erase(key);
                m_groundTopMasks.erase(key);
                m_maskedArtwork.erase(key);
                if (key.kind == DepthKind::Object)
                    objects.insert(key);
                else if (key.kind == DepthKind::Screen)
                    objects.insert({key.floor, DepthKind::Object, key.id / kDepthScreensPerObject});
            }
            m_depthWallRevision = revision;
            for (const auto key : dirty) {
                if (key.kind != DepthKind::Ground)
                    continue;
                const auto found = m_tileModels.find(key.floor);
                if (found == m_tileModels.end())
                    continue;
                const auto origin = scene().origin(key.floor);
                const int width = scene().width(key.floor);
                const auto id = QString::number(origin.x + key.id % width) + QLatin1Char(':') +
                                QString::number(origin.y + key.id / width);
                auto* model = found->second;
                const auto row = model->indexOfId(id);
                if (row < 0)
                    continue;
                auto tile = model->get(row).value("tile").toMap();
                if (tile.value("depthMask").toString() == depthMask(key))
                    continue;
                model->updateField(id, "tile", withDepthMask(std::move(tile), key));
            }
            for (const auto key : objects) {
                const auto found = m_objectModels.find(key.floor);
                if (found == m_objectModels.end())
                    continue;
                auto* model = found->second;
                const int id = static_cast<int>(key.id);
                const auto row = model->indexOfId(id);
                if (row < 0)
                    continue;
                const auto record = model->get(row);
                auto object = record.value("object").toMap();
                if (object.value("source") != record.value("unmaskedSource"))
                    object["source"] = record.value("unmaskedSource");
                model->updateField(id, "object", withDepthMask(std::move(object), key));
            }
        }
        return *m_geometryDepth;
    }

    m_geometryDepth.emplace([this](DepthKey a, DepthKey b) {
        return groupConflict(scene(), camera(), tileGroups(), *m_geometryDepth, a, b);
    });
    m_depthWallRevision = revision;
    m_depthMasks.clear();
    m_groundTopMasks.clear();
    m_maskedArtwork.clear();
    const auto catalog = scene().catalog();
    if (!catalog || !options().ready)
        return *m_geometryDepth;

    addSceneSurfaces(
        *m_geometryDepth,
        projection(),
        tileGroups(),
        [this](std::string_view source) { return pixels(m_artwork.image(text(source))); },
        [this](int id) { return wallObjectOpacity(id) >= .5; });
    for (const auto& wall : m_walls->depthSurfaces()) m_geometryDepth->add(wall);
    return *m_geometryDepth;
}

void SpaceCanvas::updateCutawayModels() {
    if (!scene().catalog() || (m_tileModels.empty() && m_objectModels.empty()))
        return;
    if (m_geometryDepth) {
        (void) geometryDepth();
        return;
    }
    if (!m_tileModels.empty())
        updateTileModels();
    if (!m_objectModels.empty())
        updateObjectModels();
}

QString SpaceCanvas::depthMask(DepthKey key) const {
    if (!scene().catalog())
        return {};
    const auto& depth = geometryDepth();
    if (const auto cached = m_depthMasks.find(key); cached != m_depthMasks.end())
        return cached->second.source();
    const auto raster = depth.visibilityMask(key);
    const auto mask = maskImage(raster);
    if (!mask.isNull() && key.kind == DepthKind::Ground) {
        // Adjacent tiles often share the same cutout. Visibility masks are
        // packed ARGB32, so width and pixel bytes fully identify both images.
        const auto size = mask.sizeInBytes();
        const auto* pixels = reinterpret_cast<const char*>(mask.constBits());
        const auto lookup = std::pair{mask.width(), QByteArray::fromRawData(pixels, size)};
        GroundMaskSources sources;
        if (const auto* cached = m_groundMaskSources.object(lookup))
            sources = *cached;
        else {
            const auto top = raster.groundTop();
            const auto topImage = maskImage(top);
            sources = {Raster(mask.copy()), Raster(topImage.copy())};
            const auto cost = 2 * size + topImage.sizeInBytes();
            if (cost <= m_groundMaskSources.maxCost())
                m_groundMaskSources.insert({mask.width(), QByteArray(pixels, size)},
                                           new GroundMaskSources(sources),
                                           cost);
        }
        m_groundTopMasks.emplace(key, sources.top);
        return m_depthMasks.emplace(key, sources.projected).first->second.source();
    }
    return m_depthMasks.emplace(key, mask.copy()).first->second.source();
}

QVariantMap SpaceCanvas::withDepthMask(QVariantMap record, DepthKey key) const {
    if (!scene().catalog())
        return record;
    if (key.kind == DepthKind::Ground) {
        const auto mask = depthMask(key);
        if (!mask.isEmpty()) {
            record["depthMask"] = mask;
            record["topDepthMask"] = m_groundTopMasks.at(key).source();
            record["depthMaskHeight"] = geometryDepth().surface(key)->bounds.h;
        } else if (record.contains("depthMask")) {
            record.remove("depthMask");
            record.remove("topDepthMask");
            record.remove("depthMaskHeight");
        }
        return record;
    }

    if (key.kind == DepthKind::Object) {
        auto screens = record.value("surfaces").toList();
        for (qsizetype i = 0; i < screens.size(); ++i) {
            auto screen = screens.at(i).toMap();
            screen["depthMask"] = depthMask(screenDepthKey(key.floor, static_cast<int>(key.id), static_cast<int>(i)));
            screens[i] = std::move(screen);
        }
        if (!screens.empty())
            record["surfaces"] = std::move(screens);
    }

    // Only ground and screen masks go to QML. Composite artwork directly
    // with the raster mask and cache the final URL, including unmasked hits.
    const auto& depth = geometryDepth();
    if (const auto cached = m_maskedArtwork.find(key); cached != m_maskedArtwork.end()) {
        if (const auto url = cached->second.source(); !url.isEmpty())
            record["source"] = url;
        return record;
    }
    const auto raster = depth.visibilityMask(key);
    const auto mask = maskImage(raster);
    if (mask.isNull()) {
        m_maskedArtwork.try_emplace(key);
        return record;
    }
    auto image =
        m_artwork.image(record.value("source").toString()).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return record;
    QPainter painter(&image);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    painter.drawImage(image.rect(), mask);
    painter.end();
    record["source"] = m_maskedArtwork.emplace(key, image).first->second.source();
    return record;
}
