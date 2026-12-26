#include "api/spaces/render/picking.hpp"
#include "api/spaces/scene/catalog.hpp"
#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceCanvas.h"
#include "spaces/SpaceEditSession.h"
#include "spaces/SpaceViewSupport.h"
#include "spaces/SpaceWallRenderer.h"
#include "spaces/SpacesScene.h"
#include <QBrush>
#include <QImage>
#include <QMetaEnum>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QSettings>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

using namespace driscord::spaces;
using namespace driscord::spaces::render;
namespace {
    constexpr int kWallRasterScale = 2;
    constexpr int kWallHitAlpha = 32, kWallImageCacheLimit = 512;
    constexpr int kWallEndShade = 125, kWallTopLight = 110;
    constexpr double kSolidWallOpacity = .5;
    const QColor kDefaultWallColor("#d7d3ca");
    QString utf8(const std::string& s) { return QString::fromStdString(s); }
    QImage texture(space_view::ArtworkCache& artwork, const std::string& source) { return artwork.image(utf8(source)); }
} // namespace
QVariantList SpaceEditSession::resourcePacks() const {
    QVariantList result;
    if (const auto catalog = scene().catalog())
        for (const auto& pack : catalog->packs)
            result.push_back(QVariantMap{
                {"id", utf8(pack.id)},
                {"name", pack.id == "preview-version" ? SpacesScene::tr("Preview version") : utf8(pack.name)},
                {"available", pack.available},
                {"validated", m_validatedPacks.contains(utf8(pack.id))}});
    return result;
}
QString SpaceEditSession::selectedPack() const { return m_selectedPack; }
void SpaceEditSession::selectResourcePack(const QString& pack) {
    if (!writable() || !m_live || m_fetchingResources || m_busy)
        return;
    const auto catalog = scene().catalog();
    if (!catalog ||
        !std::ranges::any_of(catalog->packs, [&](const CatalogPack& p) { return utf8(p.id) == pack && p.available; }))
        return;
    m_selectedPack = pack;
    if (!m_validatedPacks.contains(pack)) {
        m_requestedPack = pack;
        emit downloadPackRequested(pack);
    }
    emit resourcesChanged();
}

int SpaceWallRenderer::wallRenderRevision() const { return m_wallRenderRevision; }

QString SpaceEditSession::wallFinish() const { return m_wallFinish; }
void SpaceEditSession::setWallFinish(const QString& finish) {
    if (!writable())
        return;
    const auto choices = wallFinishes();
    if (!std::ranges::any_of(choices, [&](const QVariant& v) { return v.toMap().value("id").toString() == finish; }))
        return;
    m_wallFinish = finish;
    notifyStateChanged();
}
bool SpaceEditSession::paintBothWallSides() const { return m_paintBothWallSides; }
void SpaceEditSession::setPaintBothWallSides(bool both) {
    m_paintBothWallSides = both;
    notifyStateChanged();
}
QVariantList SpaceEditSession::wallFinishes() const {
    QVariantList result;
    if (const auto catalog = scene().catalog())
        for (const auto& [terrain, ground] : catalog->ground)
            if (ground.wall_finish && catalog->downloaded(terrain) &&
                (m_selectedPack.isEmpty() || utf8(ground.pack_id) == m_selectedPack))
                result.push_back(QVariantMap{
                    {"id", utf8(ground.id)},
                    {"name", utf8(ground.name)},
                    {"source", ground.patterns.empty() ? QString{} : utf8(ground.patterns.front().texture.source)}});
    return result;
}
void SpaceWallRenderer::ensureWallVisibility() const {
    if (m_cutaways.initialized() || !m_ready())
        return;
    const auto observers =
        m_wallMode == SpaceCanvas::WallMode::CutawayWalls ? m_avatars.wallObservers(scene()) : std::vector<Cell>{};
    m_cutaways.update(m_view(), static_cast<WallMode>(m_wallMode), observers);
}
bool SpaceWallRenderer::refreshWallVisibility() {
    if (m_wallMode != SpaceCanvas::WallMode::CutawayWalls || !m_ready() ||
        !m_cutaways.update(m_view(), WallMode::Cutaway, m_avatars.wallObservers(scene())))
        return false;
    ++m_wallRenderRevision;
    return true;
}
double SpaceWallRenderer::wallObjectOpacity(int id) const {
    const auto wall = attachedWall(scene(), id);
    if (!wall)
        return 1;
    ensureWallVisibility();
    return m_cutaways.shortened().contains(wall) ? kGhostedOpacity : 1;
}
void SpaceEditSession::setDoorOpen(int id, bool open) {
    if (writable())
        finish(scene().set_door_open(id, open), {});
}
void SpaceEditSession::setWallObjectHeight(int id, int height) {
    if (writable())
        finish(scene().set_wall_height(id, height), {});
}
namespace {
    struct WallMaterials {
        const CatalogSprite* face;
        const CatalogSprite* door;
    };

    QString wallRasterKey(const WallProfile& wall, const WallFixture& fixture, WallMaterials materials, bool split) {
        const auto& opening = fixture.aperture;
        return QStringLiteral("%1:%2:%3:%4:%5:%6:%7:%8")
                   .arg(materials.face ? utf8(materials.face->hash) : QStringLiteral("plain"))
                   .arg(wall.axis)
                   .arg(static_cast<int>(wall.camera))
                   .arg(wall.height)
                   .arg(utf8(fixture.kind))
                   .arg(fixture.open)
                   .arg(wall.positiveSide)
                   .arg(materials.door ? utf8(materials.door->hash) : QString{}) +
               QStringLiteral(":%1,%2,%3,%4:%5,%6,%7,%8,%9")
                   .arg(opening.left)
                   .arg(opening.bottom)
                   .arg(opening.right)
                   .arg(opening.top)
                   .arg(wall.start.at(-kWallHalfThickness))
                   .arg(wall.start.at(kWallHalfThickness))
                   .arg(wall.end.at(-kWallHalfThickness))
                   .arg(wall.end.at(kWallHalfThickness))
                   .arg(wall.foregroundEnd().exposed) +
               (split ? QStringLiteral(":split") : QString{});
    }

    struct WallRaster {
        const WallProfile& profile;
        QRectF bounds;

        QSize imageSize() const { return (bounds.size() * kWallRasterScale).toSize(); }
    };
    QRect textureRect(GridRect r) { return {r.x, r.y, r.w, r.h}; }
    QTransform transform(const WallPainting& shape) {
        const auto [a, b, c, d, x, y] = shape.transform;
        return {a, b, c, d, x, y};
    }

    void paintTiledWallTexture(QPainter& painter,
                               const QRect& area,
                               const QImage& image,
                               QColor fallback,
                               QPoint phase = {}) {
        if (image.isNull())
            painter.fillRect(area, fallback);
        else {
            const auto tile = image.scaled(kSubcells, kSubcells, Qt::IgnoreAspectRatio, Qt::FastTransformation);
            painter.setBrushOrigin(area.topLeft() - phase);
            painter.fillRect(area, QBrush(tile));
        }
    }

    QColor paintWallFace(QPainter& painter,
                         const WallPainting& shape,
                         const CatalogSprite* source,
                         space_view::ArtworkCache& artwork) {
        const auto faceBounds = textureRect(shape.face);
        const int first = faceBounds.left();
        QPainterPath face;
        face.addRect(faceBounds);
        if (shape.hole.w) {
            QPainterPath hole;
            hole.addRect(textureRect(shape.hole));
            face = face.subtracted(hole);
        }

        const auto image = source ? texture(artwork, source->source) : QImage{};
        painter.save();
        painter.setTransform(transform(shape), true);
        painter.setClipPath(face);
        paintTiledWallTexture(painter, faceBounds, image, kDefaultWallColor, QPoint(first, 0));
        painter.restore();
        return image.isNull() ? kDefaultWallColor : image.pixelColor(image.width() / 2, image.height() / 2);
    }

    void paintDoorLeaf(QPainter& painter,
                       const WallPainting& shape,
                       const CatalogSprite* source,
                       space_view::ArtworkCache& artwork) {
        const auto area = textureRect(shape.leaf);
        const auto image = source ? texture(artwork, source->source) : QImage{};
        painter.save();
        painter.setTransform(transform(shape), true);
        if (!image.isNull())
            painter.setClipRect(area);
        paintTiledWallTexture(painter, area, image, QColor("#92704d"));
        painter.restore();
    }

    QImage renderWall(const WallRaster& raster,
                      const WallFixture& fixture,
                      WallMaterials materials,
                      space_view::ArtworkCache& artwork) {
        QImage image(raster.imageSize(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.scale(kWallRasterScale, kWallRasterScale);
        painter.setPen(Qt::NoPen);

        const auto shape = wallPainting(raster.profile, fixture, space_view::bounds(raster.bounds));
        const auto baseColor = paintWallFace(painter, shape, materials.face, artwork);
        const auto endColor = baseColor.darker(kWallEndShade);
        const auto draw = [&](const auto& polygons, QColor color) {
            painter.setBrush(color);
            for (const auto& quad : polygons) {
                QPolygonF polygon;
                for (auto p : quad) polygon.append(space_view::point(p));
                painter.drawPolygon(polygon);
            }
        };
        draw(shape.end, endColor);
        draw(shape.top, baseColor.lighter(kWallTopLight));
        draw(shape.edges, endColor);
        if (shape.leaf.w)
            paintDoorLeaf(painter, shape, materials.door, artwork);
        painter.end();
        return image;
    }

    using WallImageCache = std::map<QString, space_view::Raster>;

    void cacheWallImage(WallImageCache& cache,
                        const QString& key,
                        const WallRaster& raster,
                        const WallFixture& fixture,
                        WallMaterials materials,
                        const std::optional<QRect>& foot,
                        space_view::ArtworkCache& artwork) {
        if (cache.contains(key))
            return;

        auto image = renderWall(raster, fixture, materials, artwork);
        if (cache.size() > kWallImageCacheLimit)
            cache.clear();
        if (foot) {
            cache.emplace(key + QStringLiteral(":tip"), image.copy(*foot));
            QPainter erase(&image);
            erase.setCompositionMode(QPainter::CompositionMode_Clear);
            erase.fillRect(*foot, Qt::transparent);
        }
        cache.emplace(key, image);
    }

    const space_view::Raster& ghostDoorImage(WallImageCache& cache,
                                             const QString& key,
                                             const WallRaster& raster,
                                             const WallFixture& fixture,
                                             const CatalogSprite* source,
                                             space_view::ArtworkCache& artwork) {
        if (const auto cached = cache.find(key); cached != cache.end())
            return cached->second;

        QImage image(raster.imageSize(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.scale(kWallRasterScale, kWallRasterScale);
        paintDoorLeaf(painter,
                      wallPainting(raster.profile, fixture, space_view::bounds(raster.bounds), true),
                      source,
                      artwork);
        painter.end();
        return cache.emplace(key, image).first->second;
    }

    QVariantMap wallSurfaceRecord(const Wall& wall,
                                  bool positiveSide,
                                  const QRectF& bounds,
                                  double depth,
                                  const QString& source,
                                  const QVariant& id) {
        return {{"id", id},
                {"wallId", wall.id},
                {"floor", wall.cell.floor},
                {"side", static_cast<int>(positiveSide)},
                {"x", bounds.x()},
                {"y", bounds.y()},
                {"width", bounds.width()},
                {"height", bounds.height()},
                {"depth", depth},
                {"source", source}};
    }

    QRectF wallSurfaceBounds(const QVariantMap& surface) {
        return {surface.value("x").toDouble(),
                surface.value("y").toDouble(),
                surface.value("width").toDouble(),
                surface.value("height").toDouble()};
    }

} // namespace

QVariantList SpaceWallRenderer::wallSurfaces() const {
    if (!m_ready())
        return {};
    if (m_wallRecordsRevision == m_wallRenderRevision)
        return m_wallRecords;

    const auto view = m_view();
    const auto& layout = scene();
    const auto catalog = layout.catalog();
    ensureWallVisibility();
    const auto spans = wallSpans(layout, m_cutaways.shortened());

    QVariantList result;
    m_wallDepthSurfaces.clear();
    m_visibleImages.clear();
    for (const auto& wall : layout.walls()) {
        const auto plan = planWall(view, wall, spans);
        const auto& profile = plan.profile;
        const auto& corner = plan.corner;
        const auto& fixture = plan.fixture;
        const auto* door = fixture.doorId ? layout.object(fixture.doorId) : nullptr;
        const WallMaterials materials{
            catalog ? catalog->wall_texture(profile.positiveSide ? wall.finish_b : wall.finish_a, wall.style) : nullptr,
            catalog && door ? catalog->wall_texture("wall-planks", door->style) : nullptr};
        const WallRaster raster{profile, space_view::rect(plan.bounds)};
        const auto key = wallRasterKey(profile, fixture, materials, corner.has_value());
        const auto foot = corner ? std::optional{QRect(int((plan.crop.x - plan.bounds.x) * kWallRasterScale),
                                                       int((plan.crop.y - plan.bounds.y) * kWallRasterScale),
                                                       int(plan.crop.w * kWallRasterScale),
                                                       int(plan.crop.h * kWallRasterScale))}
                                 : std::nullopt;
        cacheWallImage(m_wallImageCache, key, raster, fixture, materials, foot, m_artwork);

        for (const auto& piece : wallPieces(view, wall, plan)) {
            const bool ghost = piece.part == WallPart::Leaf;
            const auto& image =
                ghost ? ghostDoorImage(m_wallImageCache,
                                       key + QStringLiteral(":leaf"),
                                       WallRaster{profile, space_view::rect(plan.ghost)},
                                       fixture,
                                       materials.door,
                                       m_artwork)
                      : m_wallImageCache.at(piece.part == WallPart::Tip ? key + QStringLiteral(":tip") : key);
            const auto source = m_visibleImages.emplace_back(image).source();
            auto record = wallSurfaceRecord(wall,
                                            profile.positiveSide,
                                            space_view::rect(piece.bounds),
                                            piece.layer,
                                            source,
                                            piece.part == WallPart::Tip ? QVariant(qint64(piece.key.id))
                                                                        : QVariant(int(piece.key.id)));
            if (ghost)
                record.insert("opacity", kGhostedOpacity);
            else
                record.insert("short", profile.height == kWallStubHeight);
            if (catalog)
                m_wallDepthSurfaces.push_back(
                    wallDepthSurface(wall, plan, piece, space_view::pixels(image.image()), key.toStdString()));
            result.push_back(std::move(record));
        }
    }

    const auto& panelCutouts = m_panelCutouts();
    if (!panelCutouts.empty())
        for (auto& value : result) {
            auto surface = value.toMap();
            const auto cutouts = panelCutouts.find(surface.value("wallId").toInt());
            if (cutouts == panelCutouts.end())
                continue;
            auto image = m_artwork.image(surface.value("source").toString());
            if (space_view::erasePanelCoverage(image,
                                               wallSurfaceBounds(surface),
                                               surface.value("depth").toDouble(),
                                               cutouts->second)) {
                surface["source"] = m_visibleImages.emplace_back(image).source();
                value = std::move(surface);
            }
        }

    m_wallRecords = result;
    m_wallRecordsRevision = m_wallRenderRevision;
    return result;
}

std::span<const render::DepthSurface> SpaceWallRenderer::depthSurfaces() const {
    (void) wallSurfaces();
    return m_wallDepthSurfaces;
}

RecordModel* SpaceWallRenderer::wallModel(int floor, bool* inserted) {
    auto [entry, created] = m_wallModels.try_emplace(floor, nullptr);
    if (created)
        entry->second = new RecordModel({"wallRecord"}, this);
    if (inserted)
        *inserted = created;
    return entry->second;
}
void SpaceWallRenderer::updateWallModel(int floor, const std::function<QVariantMap(QVariantMap)>& decorate) {
    const auto found = m_wallModels.find(floor);
    if (found == m_wallModels.end())
        return;
    QVariantList records;
    for (const auto& value : wallSurfaces()) {
        const auto surface = value.toMap();
        if (surface.value("floor").toInt() != floor)
            continue;
        const auto wall = decorate(surface);
        records.push_back(QVariantMap{{"id", wall.value("id")}, {"wallRecord", wall}});
    }
    found->second->setRecords(records);
}
void SpaceWallRenderer::updateWallModels(const std::function<QVariantMap(QVariantMap)>& decorate) {
    if (m_wallModels.empty())
        return;
    std::map<int, QVariantList> records;
    for (const auto& value : wallSurfaces()) {
        const auto wall = decorate(value.toMap());
        records[wall.value("floor").toInt()].push_back(QVariantMap{{"id", wall.value("id")}, {"wallRecord", wall}});
    }
    for (const auto& [floor, model] : m_wallModels) model->setRecords(records[floor]);
}
namespace {
    bool wallPixelContains(const QVariantMap& surface, QPointF point, space_view::ArtworkCache& artwork) {
        const auto bounds = wallSurfaceBounds(surface);
        if (!bounds.contains(point))
            return false;

        const auto image = artwork.image(surface.value("source").toString());
        const auto pixel = ((point - bounds.topLeft()) * kWallRasterScale).toPoint();
        return image.valid(pixel) && qAlpha(image.pixel(pixel)) > kWallHitAlpha;
    }

    struct WallHit {
        int id;
        int side;
    };

    WallHit
    frontmostWallHit(const QVariantList& surfaces, QPointF point, int floor, space_view::ArtworkCache& artwork) {
        WallHit hit{0, 1};
        double depth = -std::numeric_limits<double>::infinity();
        for (const auto& record : surfaces) {
            const auto surface = record.toMap();
            const double candidate = surface.value("depth").toDouble();
            if (surface.value("floor").toInt() != floor || candidate <= depth ||
                !wallPixelContains(surface, point, artwork))
                continue;

            hit = {surface.value("wallId").toInt(), surface.value("side").toInt()};
            depth = candidate;
        }
        return hit;
    }

} // namespace

bool SpaceWallRenderer::wallOccludes(QPointF point, double depth, int floor) const {
    for (const auto& record : wallSurfaces()) {
        const auto surface = record.toMap();
        if (surface.value("floor").toInt() == floor && surface.value("depth").toDouble() > depth &&
            surface.value("opacity", 1).toDouble() >= kSolidWallOpacity && wallPixelContains(surface, point, m_artwork))
            return true;
    }
    return false;
}

std::optional<Wall> SpaceCanvas::nearestWallEdge(QPointF point) const {
    const auto cell = tileAt(point);
    if (cell.x == std::numeric_limits<int>::min())
        return std::nullopt;

    const auto top = groundTop(cell);
    return nearestEdge(cell, camera(), {point.x() - top.x, point.y() - top.y - kTileHeight / 2});
}

void SpaceEditSession::drawWallAt(QPointF point) {
    Cell target{};
    int axis = 0;
    if (const auto stroke = m_editor.wall_stroke()) {
        if (stroke->last.floor != m_canvas.viewedFloor())
            return;
        axis = stroke->axis;
        target = wallStrokeTarget(m_canvas.projection(), stroke->last, axis, point.x());
    } else {
        const auto edge = m_canvas.nearestWallEdge(point);
        if (!edge)
            return;
        target = edge->cell;
        axis = edge->axis;
    }
    const auto added = m_editor.draw_wall(scene(), target, axis, m_wallFinish.toStdString());
    if (!added)
        finish(std::unexpected(added.error()), {});
    else if (*added) {
        m_selectedWall = *added;
        finish({}, {});
    }
}

void SpaceEditSession::mountWallObjectAt(int id, int side, QPointF point) {
    const auto asset = static_cast<Asset>(m_placementAsset);
    const int height = wallMountHeight(m_canvas.projection(), id, side, asset, {point.x(), point.y()});
    const auto added = scene().mount(asset, id, side, height);
    if (added)
        m_selected = *added;
    finish(added ? std::expected<void, Error>{} : std::unexpected(added.error()), {});
}

void SpaceEditSession::editWallAt(QPointF point) {
    if (!writable())
        return;
    if (m_tool == Tool::DrawWalls) {
        drawWallAt(point);
        return;
    }

    const auto [id, side] = m_canvas.wallAt(point);
    if (!id) {
        finish(std::unexpected(Error::MissingObject), {});
        return;
    }

    switch (m_tool) {
        case Tool::EraseWalls:
            finish(scene().remove_wall(id), {});
            break;
        case Tool::PaintWalls:
            finish(scene().paint_wall(id, side, m_wallFinish.toStdString(), m_paintBothWallSides), {});
            break;
        case Tool::MountWallObject:
            mountWallObjectAt(id, side, point);
            break;
        default:
            break;
    }
}
std::pair<int, int> SpaceCanvas::wallAt(QPointF point) const {
    if (scene().catalog()) {
        const auto hit = geometryDepth().hit(m_viewedFloor, {point.x(), point.y()});
        if (hit && hit->kind == render::DepthKind::Wall)
            for (const auto& value : wallSurfaces()) {
                const auto surface = value.toMap();
                if (surface.value("floor").toInt() == m_viewedFloor && surface.value("id").toLongLong() == hit->id)
                    return {surface.value("wallId").toInt(), surface.value("side").toInt()};
            }
    } else {
        const auto [id, side] = m_walls->hitWall(point);
        if (id)
            return {id, side};
    }

    if (const auto edge = nearestWallEdge(point)) {
        const auto walls = scene().walls();
        const auto found = std::ranges::find_if(walls, [&](const Wall& wall) {
            return wall.cell == edge->cell && wall.axis == edge->axis;
        });
        if (found != walls.end())
            return {found->id, visibleWallSide(found->axis, camera())};
    }
    return {0, 1};
}

SpaceWallRenderer::SpaceWallRenderer(LayoutSource layout,
                                     ProjectionSource view,
                                     ReadinessSource ready,
                                     PanelCutoutSource panelCutouts,
                                     const SpaceAvatars& avatars,
                                     space_view::ArtworkCache& artwork)
    : m_layout(std::move(layout))
    , m_view(std::move(view))
    , m_ready(std::move(ready))
    , m_panelCutouts(std::move(panelCutouts))
    , m_avatars(avatars)
    , m_artwork(artwork) {}

void SpaceWallRenderer::invalidateWalls() {
    m_cutaways = {};
    ++m_wallRenderRevision;
}
void SpaceWallRenderer::clearWallArtwork() { m_wallImageCache.clear(); }

std::pair<int, int> SpaceWallRenderer::hitWall(QPointF point) const {
    const auto hit = frontmostWallHit(wallSurfaces(), point, m_view().viewedFloor(), m_artwork);
    return {hit.id, hit.side};
}

SpaceCanvas::WallMode SpaceCanvas::wallMode() const { return m_walls->wallMode(); }
void SpaceCanvas::setWallMode(WallMode mode) {
    if (!QMetaEnum::fromType<WallMode>().valueToKey(static_cast<int>(mode)) || mode == wallMode())
        return;
    m_walls->setWallMode(mode);
    if (m_persistWallMode)
        QSettings().setValue("spaces/wallMode", static_cast<int>(mode));
    m_walls->invalidateWalls();
    updateWallModels();
    updateCutawayModels();
    emit wallRenderChanged();
    emit renderChanged();
}

void SpaceCanvas::restoreWallPreference() {
    setWallMode(
        static_cast<WallMode>(QSettings().value("spaces/wallMode", static_cast<int>(WallMode::CutawayWalls)).toInt()));
    m_persistWallMode = true;
}
void SpaceCanvas::clearWallArtwork() {
    if (m_prefetchCancel)
        m_prefetchCancel->store(true, std::memory_order_relaxed);
    m_artwork.clear();
    m_walls->clearWallArtwork();
}
void SpaceCanvas::refreshWallVisibility() {
    if (m_batchDepth > 0) {
        m_pendingWallVisibilityRefresh = true;
        return;
    }
    if (!m_walls->refreshWallVisibility())
        return;
    updateWallModels();
    updateCutawayModels();
    emit wallRenderChanged();
}
int SpaceCanvas::wallRenderRevision() const { return m_walls->wallRenderRevision(); }
double SpaceCanvas::wallObjectOpacity(int id) const { return m_walls->wallObjectOpacity(id); }
QVariantList SpaceCanvas::wallSurfaces() const { return m_walls->wallSurfaces(); }
bool SpaceCanvas::wallOccludes(QPointF point, double depth, int floor) const {
    return m_walls->wallOccludes(point, depth, floor);
}
RecordModel* SpaceCanvas::wallModel(int floor) {
    bool inserted = false;
    auto* model = m_walls->wallModel(floor, &inserted);
    if (inserted)
        updateWallModel(floor);
    return model;
}
void SpaceCanvas::updateWallModel(int floor) {
    m_walls->updateWallModel(floor, [this](QVariantMap record) {
        const render::DepthKey key{record.value("floor").toInt(),
                                   render::DepthKind::Wall,
                                   record.value("id").toLongLong()};
        return withDepthMask(std::move(record), key);
    });
}
void SpaceCanvas::updateWallModels() {
    m_walls->updateWallModels([this](QVariantMap record) {
        const render::DepthKey key{record.value("floor").toInt(),
                                   render::DepthKind::Wall,
                                   record.value("id").toLongLong()};
        return withDepthMask(std::move(record), key);
    });
}
