#include "spaces/SpaceCanvas.h"
#include "api/spaces/render/builtin.hpp"
#include "api/spaces/render/floor_layout.hpp"
#include "api/spaces/render/picking.hpp"
#include "api/spaces/scene/catalog.hpp"
#include "media/sandboxed_image_decoder.hpp"
#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceEditSession.h"
#include "spaces/SpaceViewSupport.h"
#include "spaces/SpaceWallRenderer.h"
#include <QCoreApplication>
#include <QFile>
#include <QMetaObject>
#include <QMutex>
#include <QPainter>
#include <QPointer>
#include <QPolygonF>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QScopedValueRollback>
#include <QThreadPool>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

using namespace driscord::spaces;
using namespace driscord::spaces::render;

namespace space_view {
    QString text(std::string_view value) {
        return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    }
    QColor color(std::uint32_t rgb) { return QColor::fromRgb((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255); }
    QVariantList polygon(int left, int top, int right, int bottom, int elevation, Facing camera) {
        QVariantList points;
        for (auto cell : {Cell{left, top}, Cell{right, top}, Cell{right, bottom}, Cell{left, bottom}}) {
            const auto point = project({cell.x * kSubcells, cell.y * kSubcells, elevation * kHeightStep}, camera);
            points.push_back(QPointF(point.x, point.y));
        }
        return points;
    }
    QString sprite(Asset asset, Facing facing) {
        if (asset == Asset::Monitor)
            return QStringLiteral(":/icons/monitor.svg");
        const auto frame = asset_appearance(asset).frames == 1 ? 0 : static_cast<int>(facing);
        return QStringLiteral(":/spaces/%1-%2.png").arg(text(asset_name(asset))).arg(frame);
    }
    namespace {
        constexpr auto imagePrefix = "image://spaces/";

        struct Images {
            QMutex mutex;
            quint64 next = 0;
            QHash<QString, QImage> pixels;
        };
        std::shared_ptr<Images> imagesStore() {
            static const auto store = std::make_shared<Images>();
            return store;
        }
        QImage lookup(const std::shared_ptr<Images>& store, const QString& id) {
            if (!store)
                return {};
            QMutexLocker lock(&store->mutex);
            return store->pixels.value(id);
        }
        QImage lookup(const QString& id) { return lookup(imagesStore(), id); }
        class Provider final : public QQuickImageProvider {
        public:
            Provider()
                : QQuickImageProvider(Image)
                , m_store(imagesStore()) {}
            QImage requestImage(const QString& id, QSize* size, const QSize&) override {
                const auto image = lookup(m_store, id);
                if (size)
                    *size = image.size();
                return image;
            }

        private:
            std::shared_ptr<Images> m_store;
        };
    } // namespace

    void installImageProvider(QQmlEngine& engine) { engine.addImageProvider(QStringLiteral("spaces"), new Provider); }

    struct Raster::Entry {
        std::shared_ptr<Images> store;
        QString id;
        QImage pixels;
        explicit Entry(const QImage& image)
            : store(imagesStore())
            , pixels(image) {
            if (!store)
                return;
            QMutexLocker lock(&store->mutex);
            id = QString::number(++store->next);
            store->pixels.insert(id, image);
        }
        ~Entry() {
            if (!store)
                return;
            QMutexLocker lock(&store->mutex);
            store->pixels.remove(id);
        }
    };
    Raster::Raster(const QImage& image) {
        if (!image.isNull())
            m_entry = std::make_shared<Entry>(image);
    }
    QString Raster::source() const { return m_entry ? QLatin1StringView(imagePrefix) + m_entry->id : QString{}; }
    QImage Raster::image() const { return m_entry ? m_entry->pixels : QImage{}; }

    bool erasePanelCoverage(QImage& image, QRectF bounds, double depth, std::span<const PanelCutout> cutouts) {
        if (image.isNull() || bounds.isEmpty())
            return false;
        QPainter painter;
        for (const auto& cutout : cutouts) {
            if (cutout.depth > depth || !bounds.intersects(cutout.bounds))
                continue;
            if (!painter.isActive()) {
                image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                painter.begin(&image);
                painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
                painter.scale(image.width() / bounds.width(), image.height() / bounds.height());
                painter.translate(-bounds.topLeft());
            }
            painter.drawImage(cutout.bounds, cutout.image);
        }
        return painter.isActive();
    }

    bool panelCovers(QPointF point, double depth, std::span<const PanelCutout> cutouts) {
        for (const auto& cutout : cutouts) {
            if (cutout.depth > depth || !cutout.bounds.contains(point))
                continue;
            const auto local = point - cutout.bounds.topLeft();
            const int x = static_cast<int>(local.x() * cutout.image.width() / cutout.bounds.width());
            const int y = static_cast<int>(local.y() * cutout.image.height() / cutout.bounds.height());
            if (cutout.image.valid(x, y) && qAlpha(cutout.image.pixel(x, y)) >= 128)
                return true;
        }
        return false;
    }
    QImage resourceImage(std::string_view source) {
        constexpr std::string_view provider = imagePrefix;
        if (source.starts_with(provider))
            return lookup(text(source.substr(provider.size())));
        constexpr std::string_view encodedPng = "data:image/png;base64,";
        QByteArray bytes;
        const driscord::media::DecodeLimits limits{
            .required_format = driscord::media::ImageFormat::Png,
        };
        if (source.starts_with(encodedPng)) {
            const auto data = source.substr(encodedPng.size());
            if (data.size() > 4 * ((limits.max_input_bytes + 2) / 3))
                return {};
            bytes = QByteArray::fromBase64(QByteArray::fromRawData(data.data(), data.size()));
        } else {
            const QUrl url(text(source));
            if (url.scheme() == QStringLiteral("qrc"))
                return QImage(QStringLiteral(":") + url.path());
            if (source.starts_with(":/"))
                return QImage(text(source));
            QFile file(url.isLocalFile() ? url.toLocalFile() : text(source));
            if (!file.open(QIODevice::ReadOnly))
                return {};
            bytes = file.read(limits.max_input_bytes + 1);
        }

        const auto decoded = driscord::media::decode_image_sandboxed(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.constData()),
                                     static_cast<size_t>(bytes.size())),
            limits);
        if (!decoded)
            return {};

        return QImage(decoded->rgba.data(), decoded->width, decoded->height, QImage::Format_RGBA8888).copy();
    }

    struct ArtworkCache::State {
        QMutex mutex;
        QCache<QString, QImage> images{32 * 1024 * 1024};
        quint64 generation = 0;

        void remember(const QString& source, const QImage& image, quint64 expectedGeneration) {
            const auto cost = image.sizeInBytes() + source.size() * qsizetype(sizeof(QChar));
            if (image.isNull())
                return;
            QMutexLocker lock(&mutex);
            if (generation == expectedGeneration && cost <= images.maxCost())
                images.insert(source, new QImage(image), cost);
        }
    };

    ArtworkCache::ArtworkCache()
        : m_state(std::make_shared<State>()) {}

    void ArtworkCache::clear() {
        QMutexLocker lock(&m_state->mutex);
        ++m_state->generation;
        m_state->images.clear();
    }

    bool ArtworkCache::containsInState(const std::shared_ptr<State>& state, const QString& source) {
        if (!state || source.isEmpty())
            return false;
        if (source.startsWith(QLatin1StringView(imagePrefix)))
            return true;
        QMutexLocker lock(&state->mutex);
        return state->images.contains(source);
    }

    QImage ArtworkCache::imageFromState(const std::shared_ptr<State>& state, const QString& source) {
        if (source.startsWith(QLatin1StringView(imagePrefix)))
            return lookup(source.mid(QLatin1StringView(imagePrefix).size()));
        quint64 generation = 0;
        if (state) {
            QMutexLocker lock(&state->mutex);
            generation = state->generation;
            if (const auto* cached = state->images.object(source))
                return *cached;
        }
        if (const auto predecoded = lookupDecodedResource(source); !predecoded.isNull()) {
            if (state)
                state->remember(source, predecoded, generation);
            return predecoded;
        }
        const auto result = resourceImage(source.toStdString());
        if (state)
            state->remember(source, result, generation);
        return result;
    }

    QImage ArtworkCache::image(const QString& source) { return imageFromState(m_state, source); }
} // namespace space_view

using namespace space_view;

namespace {
    QVariantList groundFaces(std::span<const GroundFace> faces) {
        QVariantList result;
        for (const auto& face : faces)
            result.push_back(QVariantMap{{"offset", face.offset * kTileHeight / kSubcells},
                                         {"height", face.height * kTileHeight / kSubcells}});
        return result;
    }
} // namespace

SpaceCanvas::UpdateScope::UpdateScope(SpaceCanvas& canvas)
    : m_canvas(canvas) {
    ++m_canvas.m_batchDepth;
}

SpaceCanvas::UpdateScope::~UpdateScope() {
    if (--m_canvas.m_batchDepth != 0)
        return;
    if (m_canvas.m_pendingGeometryRefresh) {
        m_canvas.m_pendingGeometryRefresh = false;
        m_canvas.m_pendingRoomOverlayRefresh = false;
        m_canvas.m_pendingWallVisibilityRefresh = false;
        m_canvas.refreshGeometry();
        return;
    }
    const bool overlays = std::exchange(m_canvas.m_pendingRoomOverlayRefresh, false);
    const bool walls = std::exchange(m_canvas.m_pendingWallVisibilityRefresh, false);
    if (overlays)
        m_canvas.refreshRoomOverlays();
    if (walls)
        m_canvas.refreshWallVisibility();
}

SpaceCanvas::SpaceCanvas(LayoutSource layout, OptionsSource options, const SpaceAvatars& avatars)
    : m_layout(std::move(layout))
    , m_options(std::move(options))
    , m_avatars(avatars)
    , m_walls(std::make_unique<SpaceWallRenderer>(
          m_layout,
          [this] { return projection(); },
          [this] { return this->options().ready; },
          [this]() -> const PanelWallCutouts& {
              (void) objects();
              return m_panelWallCutouts;
          },
          avatars,
          m_artwork)) {}

SpaceCanvas::~SpaceCanvas() {
    if (m_prefetchCancel)
        m_prefetchCancel->store(true, std::memory_order_relaxed);
}

void SpaceCanvas::prefetchCatalogArtwork() {
    if (m_prefetchCancel)
        m_prefetchCancel->store(true, std::memory_order_relaxed);
    const auto catalog = scene().catalog();
    if (!catalog)
        return;
    QStringList sources;
    std::set<QString> seen;
    const auto collect = [&](std::string_view raw) {
        if (raw.empty())
            return;
        const auto source = text(raw);
        if (source.startsWith(QStringLiteral("image://spaces/")) || !seen.insert(source).second)
            return;
        if (!ArtworkCache::containsInState(m_artwork.state(), source))
            sources.push_back(source);
    };
    for (const auto& [terrain, ground] : catalog->ground) {
        if (!catalog->downloaded(terrain))
            continue;
        for (const auto& pattern : ground.patterns) collect(pattern.texture.source);
    }
    for (const auto& object : scene().draw_objects(camera())) {
        const auto* view = catalog->view(object.asset, object.facing, object.mirrored, object.style);
        if (!view)
            continue;
        collect(view->image.source);
        if (view->coverage)
            collect(view->coverage->source);
        if (view->shadow)
            collect(view->shadow->source);
    }
    if (sources.isEmpty())
        return;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_prefetchCancel = cancel;
    const auto artworkState = m_artwork.state();
    QThreadPool::globalInstance()->start([cancel = std::move(cancel), artworkState, sources = std::move(sources)] {
        for (const auto& source : sources) {
            if (cancel->load(std::memory_order_relaxed))
                return;
            (void) ArtworkCache::imageFromState(artworkState, source);
        }
    });
}

void SpaceCanvas::refreshGeometry() {
    if (m_batchDepth > 0) {
        m_pendingGeometryRefresh = true;
        return;
    }
    const auto catalog = scene().catalog();
    const bool catalogChanged = catalog != m_artworkCatalog.lock();
    if (catalogChanged) {
        clearWallArtwork();
        m_artworkCatalog = catalog;
        prefetchCatalogArtwork();
    }
    m_floorOffsets.reset();
    m_floorBottomPadding.clear();
    m_objectRecords.reset();
    m_geometryDepth.reset();
    m_tileGroups.reset();
    m_walls->invalidateWalls();
    updateWallModels();
    updateTileModels();
    updateObjectModels();
    updateFloorModel();
    emit wallRenderChanged();
    emit objectsChanged();
    emit renderChanged();
    emit shadowLayersChanged();
}

void SpaceCanvas::refreshRoomOverlays() {
    if (m_batchDepth > 0) {
        m_pendingRoomOverlayRefresh = true;
        return;
    }
    updateTileModels();
    emit renderChanged();
}

void SpaceCanvas::notifyBoundsChanged() { emit renderChanged(); }

void SpaceCanvas::refreshObjectSelection() {
    if (m_objectRecords) {
        const int selected = options().selectedObject;
        bool changed = false;
        for (auto& value : *m_objectRecords) {
            auto record = value.toMap();
            const bool active = record.value("id").toInt() == selected;
            if (record.value("selected").toBool() == active)
                continue;
            record["selected"] = active;
            value = std::move(record);
            changed = true;
        }
        if (!changed)
            return;
    }
    updateObjectModels();
    emit objectsChanged();
}

SpaceProjection SpaceCanvas::projection() const {
    return {scene(), floorOffsets(), camera(), m_viewedFloor, scene().catalog() ? &tileGroups().floors : nullptr};
}
Facing SpaceCanvas::camera() const { return static_cast<Facing>(m_cameraOrientation); }
ScreenPoint SpaceCanvas::viewProject(Position position) const { return project(position, camera()); }
ScreenPoint SpaceCanvas::groundTop(Cell cell) const { return projection().groundTop(cell); }
double SpaceCanvas::cellDepth(Cell cell) const { return projection().cellDepth(cell); }
double SpaceCanvas::depthOrigin() const { return projection().depthOrigin(); }
double SpaceCanvas::floorOffset(double floor) const { return projection().floorOffset(floor); }

AvatarFrame SpaceCanvas::avatarFrame(Cell cell, std::int64_t user) const {
    return m_avatars.frame(cell, user, projection());
}
QPointF SpaceCanvas::avatarPosition() const {
    const auto frame = avatarFrame(scene().avatar(), 0);
    return {frame.point.x, frame.point.y};
}
double SpaceCanvas::avatarDepth() const { return avatarFrame(scene().avatar(), 0).depth; }
QVariantList SpaceCanvas::occupants() const { return m_avatars.occupants(projection()); }
QVariantMap SpaceCanvas::memberFrame(int id) const { return m_avatars.memberFrame(id, projection()); }

QVariantList SpaceCanvas::shadowLayers() const {
    if ((!options().ready) || !scene().catalog()) {
        ++m_shadowGeneration;
        m_pendingShadowKey.clear();
        m_shadowKey.clear();
        m_shadowLayers.clear();
        m_shadowImages.clear();
        return {};
    }
    const auto catalog = scene().catalog();
    struct ShadowInput {
        int floor;
        QPoint at;
        QString source;
        int width;
        int height;
    };
    std::vector<ShadowInput> inputs;
    QString key = QString::fromStdString(catalog->version + catalog->style) + QString::number(m_cameraOrientation);
    for (const auto& object : scene().draw_objects(camera())) {
        if (std::abs(object.floor - m_viewedFloor) > 1)
            continue;
        const auto* source = scene().object(object.id);
        if (!source)
            continue;
        if (const auto* attached = std::get_if<Attachment>(&source->placement))
            source = scene().object(attached->parent);
        if (source && std::holds_alternative<WallMount>(source->placement))
            continue;
        const auto* view = catalog->view(object.asset, object.facing, object.mirrored, object.style);
        if (!view || !view->shadow || view->shadow->source.empty())
            continue;
        const auto anchor = objectPosition(object);
        const auto& shadow = *view->shadow;
        const QPoint at(static_cast<int>(std::floor(anchor.x - shadow.pivot_x / catalog->scale)),
                        static_cast<int>(std::floor(anchor.y - shadow.pivot_y / catalog->scale)));
        key += QStringLiteral("|%1:%2:%3:%4")
                   .arg(object.floor)
                   .arg(at.x())
                   .arg(at.y())
                   .arg(QString::fromStdString(shadow.hash));
        inputs.push_back({object.floor,
                          at,
                          text(shadow.source),
                          static_cast<int>(shadow.width / catalog->scale),
                          static_cast<int>(shadow.height / catalog->scale)});
    }
    if (key == m_shadowKey)
        return m_shadowLayers;
    if (inputs.empty()) {
        ++m_shadowGeneration;
        m_pendingShadowKey.clear();
        m_shadowKey = key;
        m_shadowLayers.clear();
        m_shadowImages.clear();
        return {};
    }
    if (key == m_pendingShadowKey)
        return {};

    m_shadowKey.clear();
    m_shadowLayers.clear();
    m_shadowImages.clear();
    m_pendingShadowKey = key;
    const quint64 generation = ++m_shadowGeneration;
    const auto artworkState = m_artwork.state();
    const QPointer<SpaceCanvas> owner(const_cast<SpaceCanvas*>(this));
    QThreadPool::globalInstance()->start([owner, generation, key, artworkState, inputs = std::move(inputs)]() mutable {
        struct Mask {
            int floor;
            QPoint at;
            QImage image;
        };
        std::vector<Mask> masks;
        masks.reserve(inputs.size());
        std::map<int, QRect> bounds;
        for (const auto& input : inputs) {
            auto image = ArtworkCache::imageFromState(artworkState, input.source);
            if (image.isNull() || input.width <= 0 || input.height <= 0)
                continue;
            image = image.scaled(input.width, input.height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_ARGB32);
            if (image.isNull())
                continue;
            bounds[input.floor] = bounds[input.floor].united(QRect(input.at, image.size()));
            masks.push_back({input.floor, input.at, std::move(image)});
        }
        struct ComputedLayer {
            int floor = 0;
            QRect rect;
            QImage image;
        };
        std::vector<ComputedLayer> computed;
        for (const auto& [floor, rect] : bounds) {
            if (rect.isEmpty() || static_cast<qint64>(rect.width()) * rect.height() > 32 * 1024 * 1024)
                continue;
            QImage layer(rect.size(), QImage::Format_ARGB32);
            layer.fill(Qt::transparent);
            for (const auto& mask : masks) {
                if (mask.floor != floor)
                    continue;
                const auto offset = mask.at - rect.topLeft();
                for (int y = 0; y < mask.image.height(); ++y) {
                    auto* target = reinterpret_cast<QRgb*>(layer.scanLine(y + offset.y())) + offset.x();
                    const auto* source = reinterpret_cast<const QRgb*>(mask.image.constScanLine(y));
                    for (int x = 0; x < mask.image.width(); ++x)
                        if (qAlpha(source[x]) > qAlpha(target[x]))
                            target[x] = qRgba(0, 0, 0, qAlpha(source[x]));
                }
            }
            computed.push_back({floor, rect, std::move(layer)});
        }
        if (auto* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [owner, generation, key, computed = std::move(computed)]() mutable {
                    if (!owner || owner->m_shadowGeneration != generation || owner->m_pendingShadowKey != key)
                        return;
                    QVariantList layers;
                    layers.reserve(static_cast<qsizetype>(computed.size()));
                    std::vector<Raster> images;
                    images.reserve(computed.size());
                    for (const auto& item : computed) {
                        layers.push_back(QVariantMap{{"floor", item.floor},
                                                     {"x", item.rect.x()},
                                                     {"y", item.rect.y()},
                                                     {"width", item.rect.width()},
                                                     {"height", item.rect.height()},
                                                     {"source", images.emplace_back(item.image).source()}});
                    }
                    owner->m_pendingShadowKey.clear();
                    owner->m_shadowKey = key;
                    owner->m_shadowLayers = std::move(layers);
                    owner->m_shadowImages = std::move(images);
                    emit owner->shadowLayersChanged();
                },
                Qt::QueuedConnection);
        }
    });
    return {};
}

namespace {
    long long roomPolygonArea(const std::vector<Cell>& polygon) {
        long long area = 0;
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            const auto a = polygon[i], b = polygon[(i + 1) % polygon.size()];
            area += static_cast<long long>(a.x) * b.y - static_cast<long long>(b.x) * a.y;
        }
        return std::abs(area);
    }

    Cell roomBorderOwner(const GridEdge& edge, int floor) {
        const auto [from, to] = edge;
        if (from.y == to.y)
            return to.x < from.x ? Cell{to.x, to.y - 1, floor} : Cell{from.x, from.y, floor};
        return to.y > from.y ? Cell{from.x - 1, from.y, floor} : Cell{to.x, to.y, floor};
    }

    struct RoomBorderPart {
        int room;
        QColor color;
        int width;
        Cell owner;
    };
    using RoomBorderKey = std::tuple<int, int, int, int, int, int>;
} // namespace

SpaceCanvas::TileRoomOverlays SpaceCanvas::roomTileOverlays() const {
    const auto view = options();
    TileRoomOverlays overlays;
    std::map<RoomBorderKey, std::vector<RoomBorderPart>> shared;
    for (const auto& room : scene().rooms()) {
        if (room.global)
            continue;
        const auto grid = room_grid(room.polygon);
        const bool preview = view.roomTint && view.roomTint->room == room.id;
        const auto rgb = preview ? view.roomTint->color : color(room.color);
        auto tint = rgb;
        tint.setAlphaF((preview ? view.roomTint->opacity : room.fill_opacity) / 100.0);
        const auto rank = std::pair{roomPolygonArea(room.polygon), room.id};
        for (const auto cell : grid.cells) {
            auto& overlay = overlays[{room.floor, cell.x, cell.y}];
            if (!overlay.tintOwner || rank < *overlay.tintOwner) {
                overlay.tintOwner = rank;
                overlay.tint = tint;
            }
        }
        for (const auto& edge : grid.border) {
            const auto owner = roomBorderOwner(edge, room.floor);
            auto first = edge.from, last = edge.to;
            if (std::tie(first.x, first.y) > std::tie(last.x, last.y))
                std::swap(first, last);
            shared[{room.floor, scene().elevation(owner), first.x, first.y, last.x, last.y}].push_back(
                {room.id, rgb, room.id == view.selectedRoom ? 3 : 2, owner});
        }
    }

    for (auto& [key, parts] : shared) {
        const auto [floor, elevation, ax, ay, bx, by] = key;
        std::ranges::sort(parts, {}, &RoomBorderPart::room);
        parts.erase(
            std::unique(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.room == b.room; }),
            parts.end());

        // Draw once on the frontmost contributor's tile so opposite owners cannot overpaint.
        Cell owner = parts.front().owner;
        for (const auto& part : parts)
            if (cellDepth(part.owner) > cellDepth(owner))
                owner = part.owner;
        const auto center = viewProject({owner.x * kSubcells + kSubcells / 2, owner.y * kSubcells + kSubcells / 2, 0});
        const auto first = viewProject({ax * kSubcells, ay * kSubcells, 0});
        const auto last = viewProject({bx * kSubcells, by * kSubcells, 0});
        const auto point = [&](double t) {
            return QPointF(first.x + (last.x - first.x) * t - center.x + kTileWidth / 2,
                           first.y + (last.y - first.y) * t - (center.y - kTileHeight / 2.0));
        };
        auto& borders = overlays[{floor, owner.x, owner.y}].borders;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const auto& part = parts[i];
            borders.push_back(QVariantMap{{"from", point(static_cast<double>(i) / parts.size())},
                                          {"to", point(static_cast<double>(i + 1) / parts.size())},
                                          {"color", part.color},
                                          {"width", part.width},
                                          {"roomId", part.room},
                                          {"sharedCount", static_cast<int>(parts.size())}});
        }
    }
    return overlays;
}

QVariantMap SpaceCanvas::terrainTileRecord(Cell cell, bool active, const TileRoomOverlay& overlay) const {
    const auto& layout = scene();
    const auto position = groundTop(cell);
    const auto sides = layout.ground_sides(cell, camera());
    const auto terrain = layout.terrain(cell);
    const auto appearance = layout.terrain_appearance(terrain);
    const auto catalog = layout.catalog();
    const auto* pattern = catalog ? catalog->pattern(terrain, cell, layout.tile(cell).style) : nullptr;
    const auto variant = catalog ? 0 : terrain_variant(terrain, cell, appearance.pattern);
    const auto builtins = terrain_variants(terrain);
    return {
        {QStringLiteral("depth"), cellDepth(cell)},
        {QStringLiteral("floor"), cell.floor},
        {QStringLiteral("roomTintId"), overlay.tintOwner ? overlay.tintOwner->second : 0},
        {QStringLiteral("roomTint"), overlay.tint},
        {QStringLiteral("roomEdges"), overlay.borders},
        {QStringLiteral("eastFaces"), groundFaces(sides.east)},
        {QStringLiteral("southFaces"), groundFaces(sides.south)},
        {QStringLiteral("thickness"), appearance.thickness * kTileHeight / kSubcells},
        {QStringLiteral("emissive"), appearance.emissive},
        {QStringLiteral("variant"), variant},
        {QStringLiteral("cellX"), cell.x},
        {QStringLiteral("cellY"), cell.y},
        {QStringLiteral("active"), active},
        {QStringLiteral("elevation"), layout.elevation(cell)},
        {QStringLiteral("x"), position.x - kTileWidth / 2},
        {QStringLiteral("y"), position.y},
        {QStringLiteral("source"),
         pattern            ? QString::fromStdString(pattern->texture.source)
         : builtins.empty() ? QString{}
                            : QStringLiteral("qrc:/spaces/ground-%1.png").arg(text(builtins[variant].texture))},
    };
}

QVariantList SpaceCanvas::tiles() const {
    if (!options().ready)
        return {};

    struct TileEntry {
        Cell cell;
        int depth = 0;
        bool active = false;
        const TileRoomOverlay* overlay = nullptr;
    };

    const auto overlays = roomTileOverlays();
    const TileRoomOverlay empty;
    const bool showInactive = options().showInactive;
    std::vector<TileEntry> entries;
    for (const int floor : scene().floors()) {
        const auto origin = scene().origin(floor);
        const int right = origin.x + scene().width(floor), bottom = origin.y + scene().height(floor);
        for (int y = origin.y; y < bottom; ++y) {
            for (int x = origin.x; x < right; ++x) {
                const Cell cell{x, y, floor};
                if (!show_ground_cell(scene(), cell, showInactive))
                    continue;
                const auto overlay = overlays.find({floor, x, y});
                entries.push_back({cell,
                                   qRound(cellDepth(cell)),
                                   scene().active(cell),
                                   overlay == overlays.end() ? &empty : &overlay->second});
            }
        }
    }
    std::ranges::stable_sort(entries, {}, &TileEntry::depth);

    QVariantList result;
    result.reserve(static_cast<qsizetype>(entries.size()));
    for (const auto& entry : entries) result.push_back(terrainTileRecord(entry.cell, entry.active, *entry.overlay));
    return result;
}

QVariantList SpaceCanvas::objects() const {
    const auto viewOptions = options();
    if (!viewOptions.ready)
        return {};
    if (m_objectRecords)
        return *m_objectRecords;
    QVariantList result;
    const auto draw = scene().draw_objects(camera());
    const auto builtins = scene().catalog() ? std::vector<BuiltinSprite>{} : builtinSprites(projection(), draw);
    for (const auto& object : draw) {
        if (const auto catalog = scene().catalog()) {
            const auto* view = catalog->view(object.asset, object.facing, object.mirrored, object.style);
            if (!view)
                continue;
            const double scale = catalog->scale;
            const auto bounds = render::objectBounds(projection(), object, *view, catalog->scale);
            QVariantList surfaces;
            for (const auto& surface : view->screens) {
                QVariantList quad;
                for (const auto& p : surface.quad) quad.push_back(QPointF(p.x / scale, p.y / scale));
                surfaces.push_back(QVariantMap{{"id", QString::fromStdString(surface.id)}, {"quad", quad}});
            }
            result.push_back(QVariantMap{
                {"floor", object.floor},
                {"id", object.id},
                {"x", bounds.x},
                {"y", bounds.y},
                {"drawX", bounds.x},
                {"drawY", bounds.y},
                {"width", bounds.w},
                {"height", bounds.h},
                {"pivotX", view->image.pivot_x / scale},
                {"pivotY", view->image.pivot_y / scale},
                {"depth", object.floor * kFloorDepth + object.depth - depthOrigin() + 1},
                {"selected", object.id == viewOptions.selectedObject},
                {"mirrored", false},
                {"source", QString::fromStdString(view->image.source)},
                {"catalog", true},
                {"monitor", scene().has_screen(object.id)},
                {"front", !surfaces.empty()},
                {"surfaces", surfaces},
                {"quad", surfaces.empty() ? QVariantList{} : surfaces.front().toMap().value("quad").toList()}});
            continue;
        }
        const auto& spriteView = builtins[result.size()];
        const auto& panel = spriteView.panel;
        const auto& bounds = spriteView.bounds;
        QVariantList quad;
        if (panel)
            for (auto p : panel->quad) quad.push_back(space_view::point(p));
        QVariantMap item{{"floor", object.floor},
                         {"id", object.id},
                         {"x", bounds.x},
                         {"y", bounds.y},
                         {"drawX", bounds.x},
                         {"drawY", bounds.y},
                         {"width", panel ? QVariant(bounds.w) : QVariant(kSpriteWidth)},
                         {"height", panel ? QVariant(bounds.h) : QVariant(kSpriteHeight)},
                         {"depth", spriteView.layer},
                         {"selected", object.id == viewOptions.selectedObject},
                         {"mirrored", !panel && object.mirrored},
                         {"source", panel ? QString{} : QStringLiteral("qrc") + sprite(object.asset, object.facing)},
                         {"monitor", bool(panel)},
                         {"front", !panel || panel->front},
                         {"quad", quad}};
        if (panel)
            item["standBase"] = space_view::point(panel->standBase);
        result.push_back(item);
    }
    m_panelWallCutouts.clear();
    m_cutoutImages.clear();
    if (scene().catalog()) {
        QHash<int, double> depths;
        for (const auto& object : draw) depths.insert(object.id, groupedObjectDepth(object));
        for (auto& value : result) {
            auto record = value.toMap();
            record["depth"] = depths.value(record.value("id").toInt());
            value = std::move(record);
        }
    } else {
        orderObjects(result, builtins);
    }
    m_objectDepths.clear();
    for (const auto& value : result) {
        const auto object = value.toMap();
        const int id = object.value("id").toInt();
        m_objectDepths.insert(id, object.value("depth").toDouble());
    }
    m_objectRecords = result;
    return result;
}

QSizeF SpaceCanvas::extent() const {
    int left = scene().origin(m_viewedFloor).x, top = scene().origin(m_viewedFloor).y,
        right = left + scene().width(m_viewedFloor), bottom = top + scene().height(m_viewedFloor);
    for (const int floor : scene().floors()) {
        const auto at = scene().origin(floor);
        left = std::min(left, at.x);
        top = std::min(top, at.y);
        right = std::max(right, at.x + scene().width(floor));
        bottom = std::max(bottom, at.y + scene().height(floor));
    }
    if (const auto bounds = options().bounds) {
        left = std::min(left, (*bounds)[0]);
        top = std::min(top, (*bounds)[1]);
        right = std::max(right, (*bounds)[2]);
        bottom = std::max(bottom, (*bounds)[3]);
    }
    return {(right - left + bottom - top) * kTileWidth / 2.0 + 128,
            (right - left + bottom - top) * kTileHeight / 2.0 + 224 + floorPadding() * 2 + monitorTopPadding()};
}

QPointF SpaceCanvas::origin() const {
    int left = scene().origin(m_viewedFloor).x, top = scene().origin(m_viewedFloor).y,
        right = left + scene().width(m_viewedFloor), bottom = top + scene().height(m_viewedFloor);
    for (const int floor : scene().floors()) {
        const auto at = scene().origin(floor);
        left = std::min(left, at.x);
        top = std::min(top, at.y);
        right = std::max(right, at.x + scene().width(floor));
        bottom = std::max(bottom, at.y + scene().height(floor));
    }
    if (const auto bounds = options().bounds) {
        left = std::min(left, (*bounds)[0]);
        top = std::min(top, (*bounds)[1]);
        right = std::max(right, (*bounds)[2]);
        bottom = std::max(bottom, (*bounds)[3]);
    }
    double minX = std::numeric_limits<double>::infinity(), minY = minX;
    for (const auto& point : polygon(left, top, right, bottom, 0, camera())) {
        minX = std::min(minX, point.toPointF().x());
        minY = std::min(minY, point.toPointF().y());
    }
    return {64 - minX, 112 - minY + floorPadding() + monitorTopPadding()};
}

int SpaceCanvas::monitorAt(QPointF point) const {
    if ((!options().ready) || options().editing || !std::isfinite(point.x()) || !std::isfinite(point.y()))
        return 0;
    double avatarHitDepth = -std::numeric_limits<double>::infinity();
    const auto radius = SpaceAvatars::avatarSize().width() / 2.0;
    const auto observeAvatar = [&](QPointF anchor, double depth, double floor) {
        if (std::abs(floor - m_viewedFloor) >= 2)
            return;
        const auto delta = point - (anchor - QPointF(0, SpaceAvatars::avatarSize().height() - radius));
        if (delta.x() * delta.x() + delta.y() * delta.y() <= radius * radius &&
            !groundOccludes(point, depth, static_cast<int>(floor)))
            avatarHitDepth = std::max(avatarHitDepth, depth);
    };
    const auto self = avatarFrame(scene().avatar(), 0);
    observeAvatar(QPointF(self.point.x, self.point.y), self.depth, self.floor);
    for (const auto& value : occupants()) {
        const auto item = memberFrame(value.toMap().value("userId").toInt());
        observeAvatar(QPointF(item.value("x").toDouble(), item.value("y").toDouble()),
                      item.value("depth").toDouble(),
                      item.value("floor").toDouble());
    }
    if (scene().catalog()) {
        const auto& depth = geometryDepth();
        int monitor = 0;
        double nearest = kEmptyDepth;
        for (const auto& object : scene().draw_objects(camera())) {
            if (object.floor != m_viewedFloor || renderedObjectDepth(object) <= avatarHitDepth)
                continue;
            const auto* view = scene().catalog()->view(object.asset, object.facing, object.mirrored, object.style);
            if (!view)
                continue;
            for (std::size_t i = 0; i < view->screens.size(); ++i) {
                const auto key = screenDepthKey(object.floor, object.id, static_cast<int>(i));
                if (!depth.visible(key, {point.x(), point.y()}))
                    continue;
                const double surface = depth.surface(key)->sample({point.x(), point.y()});
                if (surface > nearest) {
                    nearest = surface;
                    monitor = object.id;
                }
            }
        }
        return monitor;
    }
    const auto objects = objectsInDrawOrder();
    for (auto it = objects.rbegin(); it != objects.rend(); ++it) {
        if (it->floor != m_viewedFloor)
            continue;
        if (wallObjectOpacity(it->id) < .5)
            continue;
        const double depth = renderedObjectDepth(*it);
        if (panelHidesWallObject(*it, point, depth))
            continue;
        const auto anchor = objectPosition(*it);
        if (const auto geometry = scene().monitor_geometry(it->id, camera())) {
            const auto projected = viewProject(it->position);
            QPolygonF polygon;
            for (const auto corner : geometry->corners)
                polygon.push_back(QPointF(corner.x + anchor.x - projected.x, corner.y + anchor.y - projected.y));
            if (polygon.containsPoint(point, Qt::OddEvenFill) && !groundOccludes(point, depth, it->floor))
                return geometry->front && avatarHitDepth < depth ? it->id : 0;
            continue;
        }
        const int x = static_cast<int>(std::floor(point.x() - anchor.x + kSpritePivotX));
        const int y = static_cast<int>(std::floor(point.y() - anchor.y + kSpritePivotY));
        if (x >= 0 && y >= 0 && x < kSpriteWidth && y < kSpriteHeight) {
            const auto& image = cachedSprite(sprite(it->asset, it->facing));
            if (!image.isNull() && qAlpha(image.pixel(it->mirrored ? kSpriteWidth - 1 - x : x, y)))
                return 0;
        }
    }
    return 0;
}

int SpaceCanvas::objectAt(QPointF point) {
    const auto avatarCenter =
        avatarPosition() - QPointF(0, SpaceAvatars::avatarSize().height() - SpaceAvatars::avatarSize().width() / 2);
    const auto delta = point - avatarCenter;
    const double radius = SpaceAvatars::avatarSize().width() / 2;
    const bool avatarHit = scene().avatar().floor == m_viewedFloor &&
                           delta.x() * delta.x() + delta.y() * delta.y() <= radius * radius &&
                           !groundOccludes(point, avatarDepth(), scene().avatar().floor);
    if (scene().catalog())
        return catalogObjectAt(projection(),
                               geometryDepth(),
                               m_viewedFloor,
                               {point.x(), point.y()},
                               avatarHit ? avatarDepth() : kEmptyDepth);
    const auto objects = objectsInDrawOrder();
    for (auto it = objects.rbegin(); it != objects.rend(); ++it) {
        const double depth = renderedObjectDepth(*it);
        if (avatarHit && depth < avatarDepth())
            return -1;
        if (it->floor != m_viewedFloor)
            continue;
        if (panelHidesWallObject(*it, point, depth))
            continue;
        const auto anchor = objectPosition(*it);
        if (const auto geometry = scene().monitor_geometry(it->id, camera())) {
            const auto projected = viewProject(it->position);
            QPolygonF polygon;
            for (const auto corner : geometry->corners)
                polygon.push_back(QPointF(corner.x + anchor.x - projected.x, corner.y + anchor.y - projected.y));
            if (polygon.containsPoint(point, Qt::OddEvenFill) && !groundOccludes(point, depth, it->floor))
                return it->id;
            continue;
        }
        const int x = static_cast<int>(std::floor(point.x() - anchor.x + kSpritePivotX));
        const int y = static_cast<int>(std::floor(point.y() - anchor.y + kSpritePivotY));
        if (x < 0 || y < 0 || x >= kSpriteWidth || y >= kSpriteHeight)
            continue;
        const auto& image = cachedSprite(sprite(it->asset, it->facing));
        if (!image.isNull() && qAlpha(image.pixel(it->mirrored ? kSpriteWidth - 1 - x : x, y)) != 0 &&
            !groundOccludes(point, depth, it->floor))
            return it->id;
    }
    return avatarHit ? -1 : 0;
}

RecordModel* SpaceCanvas::tileModel(int floor) {
    auto [entry, inserted] = m_tileModels.try_emplace(floor, nullptr);
    if (inserted) {
        entry->second = new RecordModel({"tile"}, this);
        updateTileModel(floor);
    }
    return entry->second;
}

RecordModel* SpaceCanvas::objectModel(int floor) {
    auto [entry, inserted] = m_objectModels.try_emplace(floor, nullptr);
    if (inserted) {
        entry->second = new RecordModel({"object"}, this);
        updateObjectModel(floor);
    }
    return entry->second;
}

RecordModel* SpaceCanvas::floorModel() {
    if (!m_floorModel) {
        m_floorModel = new RecordModel({"floorRecord"}, this);
        updateFloorModel();
    }
    return m_floorModel;
}

void SpaceCanvas::updateFloorModel() {
    if (!m_floorModel)
        return;
    QVariantList floors;
    for (const auto& value : floorPositions()) {
        const auto floor = value.toMap();
        floors.push_back(QVariantMap{{"id", floor.value("floor")}, {"floorRecord", floor}});
    }
    m_floorModel->setRecords(floors);
}

void SpaceCanvas::updateTileModel(int floor) {
    const auto found = m_tileModels.find(floor);
    if (found == m_tileModels.end())
        return;
    QVariantList records;
    if (options().ready && scene().has_floor(floor)) {
        struct TileEntry {
            Cell cell;
            int depth = 0;
            bool active = false;
            const TileRoomOverlay* overlay = nullptr;
        };

        const auto overlays = roomTileOverlays();
        const TileRoomOverlay empty;
        const bool showInactive = options().showInactive;
        const auto origin = scene().origin(floor);
        const int right = origin.x + scene().width(floor), bottom = origin.y + scene().height(floor);
        std::vector<TileEntry> entries;
        for (int y = origin.y; y < bottom; ++y) {
            for (int x = origin.x; x < right; ++x) {
                const Cell cell{x, y, floor};
                if (!show_ground_cell(scene(), cell, showInactive))
                    continue;
                const auto overlay = overlays.find({floor, x, y});
                entries.push_back({cell,
                                   qRound(cellDepth(cell)),
                                   scene().active(cell),
                                   overlay == overlays.end() ? &empty : &overlay->second});
            }
        }
        std::ranges::stable_sort(entries, {}, &TileEntry::depth);

        records.reserve(static_cast<qsizetype>(entries.size()));
        for (const auto& entry : entries) {
            auto tile = terrainTileRecord(entry.cell, entry.active, *entry.overlay);
            if (entry.active)
                tile = withDepthMask(std::move(tile), {floor, DepthKind::Ground, groundIndex(scene(), entry.cell)});
            const auto id = QString::number(entry.cell.x) + QLatin1Char(':') + QString::number(entry.cell.y);
            records.push_back(QVariantMap{{"id", id}, {"tile", std::move(tile)}});
        }
    }
    found->second->setRecords(records);
}

void SpaceCanvas::updateTileModels() {
    if (m_updatingRenderModels || m_tileModels.empty())
        return;
    const QScopedValueRollback guard(m_updatingRenderModels, true);
    std::map<int, QVariantList> records;
    // Persistent cell keys preserve delegates through painting, erasing and
    // resizing. Only changed rows notify their bindings, including neighbours'
    // exposed faces and room tints computed by tiles().
    for (const auto& value : tiles()) {
        auto tile = value.toMap();
        const int floor = tile.value("floor").toInt();
        if (!m_tileModels.contains(floor))
            continue;
        const Cell cell{tile.value("cellX").toInt(), tile.value("cellY").toInt(), floor};
        if (tile.value("active").toBool())
            tile = withDepthMask(std::move(tile), {floor, DepthKind::Ground, groundIndex(scene(), cell)});
        const auto id =
            QString::number(tile.value("cellX").toInt()) + ":" + QString::number(tile.value("cellY").toInt());
        records[floor].push_back(QVariantMap{{"id", id}, {"tile", tile}});
    }
    for (const auto& [floor, model] : m_tileModels) model->setRecords(records[floor]);
}

void SpaceCanvas::updateObjectModel(int floor) {
    const auto found = m_objectModels.find(floor);
    if (found == m_objectModels.end())
        return;
    QVariantList records;
    for (const auto& value : objects()) {
        auto object = value.toMap();
        if (object.value("floor").toInt() != floor)
            continue;
        const int id = object.value("id").toInt();
        object = withDepthMask(std::move(object), {floor, DepthKind::Object, id});
        auto screens = object.value("surfaces").toList();
        for (qsizetype i = 0; i < screens.size(); ++i) {
            auto screen = screens[i].toMap();
            screen["depthMask"] = depthMask(screenDepthKey(floor, id, static_cast<int>(i)));
            screens[i] = std::move(screen);
        }
        if (!screens.empty())
            object["surfaces"] = std::move(screens);
        records.push_back(QVariantMap{{"id", object.value("id")}, {"object", object}});
    }
    found->second->setRecords(records);
}

void SpaceCanvas::updateObjectModels() {
    if (m_objectModels.empty())
        return;
    std::map<int, QVariantList> records;
    for (const auto& value : objects()) {
        auto object = value.toMap();
        const int floor = object.value("floor").toInt();
        if (m_objectModels.contains(floor)) {
            const int id = object.value("id").toInt();
            object = withDepthMask(std::move(object), {floor, DepthKind::Object, id});
            auto screens = object.value("surfaces").toList();
            for (qsizetype i = 0; i < screens.size(); ++i) {
                auto screen = screens[i].toMap();
                screen["depthMask"] = depthMask(screenDepthKey(floor, id, static_cast<int>(i)));
                screens[i] = std::move(screen);
            }
            if (!screens.empty())
                object["surfaces"] = std::move(screens);
            records[floor].push_back(QVariantMap{{"id", object.value("id")}, {"object", object}});
        }
    }
    for (const auto& [floor, model] : m_objectModels) model->setRecords(records[floor]);
}

Cell SpaceCanvas::tileAt(QPointF point) const {
    constexpr int outside = std::numeric_limits<int>::min();
    const auto hit = options().showInactive ? render::brushAt(projection(), {point.x(), point.y()})
                                            : render::tileAt(projection(), {point.x(), point.y()}, false);
    return hit.value_or(Cell{outside, outside});
}

QVariantMap SpaceCanvas::roomGrid(const std::vector<Cell>& vertices) const {
    const auto grid = room_grid(vertices);
    QVariantList tiles, edges;
    for (auto cell : grid.cells)
        tiles.push_back(polygon(cell.x,
                                cell.y,
                                cell.x + 1,
                                cell.y + 1,
                                scene().elevation({cell.x, cell.y, m_viewedFloor}),
                                camera()));
    for (const auto& edge : grid.border) {
        Cell owner = edge.from;
        if (edge.from.y == edge.to.y) {
            if (edge.to.x < edge.from.x)
                owner = {edge.to.x, edge.to.y - 1};
        } else {
            if (edge.to.y > edge.from.y)
                owner = {edge.from.x - 1, edge.from.y};
            else
                owner = edge.to;
        }
        const int z = scene().elevation({owner.x, owner.y, m_viewedFloor}) * kHeightStep;
        const auto first = viewProject({edge.from.x * kSubcells, edge.from.y * kSubcells, z});
        const auto last = viewProject({edge.to.x * kSubcells, edge.to.y * kSubcells, z});
        edges.push_back(QVariantList{QPointF(first.x, first.y), QPointF(last.x, last.y)});
    }
    return {{"tiles", tiles}, {"edges", edges}};
}

QVariantList SpaceCanvas::roomOutlines() const {
    const auto viewOptions = options();
    if (!viewOptions.ready)
        return {};
    QVariantList result;
    for (const auto& room : scene().rooms()) {
        if (room.global || room.floor != m_viewedFloor)
            continue;
        auto map = roomGrid(room.polygon);
        map.insert("id", room.id);
        map.insert("name", text(room.name));
        map.insert("color", color(room.color));
        map.insert("fillOpacity", room.fill_opacity);
        map.insert("selected", room.id == viewOptions.selectedRoom);
        result.push_back(map);
    }
    return result;
}

const std::map<int, double>& SpaceCanvas::floorOffsets() const {
    if (!m_floorOffsets)
        m_floorOffsets = floor_offsets(scene(), camera(), options().showInactive);
    return *m_floorOffsets;
}

QVariantList SpaceCanvas::floorPositions() const {
    const bool showInactive = options().showInactive;
    QVariantList result;
    for (const auto& [floor, offset] : floorOffsets()) {
        if (!m_floorBottomPadding.contains(floor)) {
            double padding = 0;
            for (int y = scene().origin(floor).y; y < scene().origin(floor).y + scene().height(floor); ++y)
                for (int x = scene().origin(floor).x; x < scene().origin(floor).x + scene().width(floor); ++x)
                    if (show_ground_cell(scene(), {x, y, floor}, showInactive))
                        padding = std::max(padding,
                                           scene().terrain_appearance(scene().terrain({x, y, floor})).thickness *
                                               double(kTileHeight) / kSubcells);
            m_floorBottomPadding[floor] = padding;
        }
        result.push_back(QVariantMap{{"floor", floor},
                                     {"offset", offset},
                                     {"depth", floor * kFloorDepth},
                                     {"bottomPadding", m_floorBottomPadding.at(floor)}});
    }
    return result;
}

double SpaceCanvas::floorPadding() const {
    double padding = 0;
    for (const auto& [floor, offset] : floorOffsets())
        padding = std::max(padding, std::abs(offset - floorOffset(m_viewedFloor)));
    return padding;
}

double SpaceCanvas::monitorTopPadding() const {
    double padding = 0;
    if (const auto catalog = scene().catalog()) {
        for (const auto& object : scene().draw_objects(camera())) {
            const auto* view = catalog->view(object.asset, object.facing, object.mirrored, object.style);
            if (view)
                padding = std::max(padding, view->image.pivot_y / catalog->scale - kSpritePivotY + 8.0);
        }
        return padding;
    }
    for (const auto& object : scene().draw_objects(camera()))
        if (const auto geometry = scene().monitor_geometry(object.id, camera())) {
            const auto anchor = viewProject(object.position);
            for (const auto point : geometry->corners)
                padding = std::max(padding, anchor.y - point.y - kSpritePivotY + 8.0);
        }
    return padding;
}

ScreenPoint SpaceCanvas::objectPosition(const DrawObject& object) const {
    auto world = object.position;
    world.z -= object.floor * kFloorHeight;
    auto position = viewProject(world);
    position.y += floorOffset(m_viewedFloor) - floorOffset(object.floor);
    return position;
}

namespace {
    QRectF spriteBounds(const QVariantMap& record) {
        return {record.value("x").toDouble(),
                record.value("y").toDouble(),
                record.value("width").toDouble(),
                record.value("height").toDouble()};
    }

    QImage panelSilhouette(const QVariantMap& record, QSizeF size, space_view::ArtworkCache& artwork) {
        const auto source = record.value("source").toString();
        if (!source.isEmpty())
            return artwork.image(source);

        const auto points = record.value("quad").toList();
        if (points.size() != 4)
            return {};
        QPolygonF quad;
        for (const auto& point : points) quad.push_back(point.toPointF());
        QImage image(size.toSize(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawPolygon(quad);
        return image;
    }

} // namespace

void SpaceCanvas::orderObjects(QVariantList& records, std::span<const BuiltinSprite> sprites) const {
    for (qsizetype i = 0; i < records.size(); ++i) {
        const auto& layer = sprites[i];
        if (layer.rearWalls.empty())
            continue;
        const auto bounds = space_view::rect(layer.bounds);
        const auto image = panelSilhouette(records[i].toMap(), bounds.size(), m_artwork);
        if (!image.isNull())
            for (const int wall : layer.rearWalls) m_panelWallCutouts[wall].push_back({bounds, image, layer.layer});
    }
    if (m_panelWallCutouts.empty())
        return;
    for (auto& value : records) {
        auto record = value.toMap();
        const auto* object = scene().object(record.value("id").toInt());
        const auto* mount = object ? std::get_if<WallMount>(&object->placement) : nullptr;
        if (!mount)
            continue;
        const auto cutouts = m_panelWallCutouts.find(mount->wall);
        if (cutouts == m_panelWallCutouts.end())
            continue;
        auto image = m_artwork.image(record.value("source").toString());
        if (erasePanelCoverage(image, spriteBounds(record), record.value("depth").toDouble(), cutouts->second)) {
            record["source"] = m_cutoutImages.emplace_back(image).source();
            value = std::move(record);
        }
    }
}

bool SpaceCanvas::panelHidesWallObject(const DrawObject& object, QPointF point, double depth) const {
    if (m_panelWallCutouts.empty())
        return false;
    const auto* source = scene().object(object.id);
    const auto* mount = source ? std::get_if<WallMount>(&source->placement) : nullptr;
    if (!mount)
        return false;
    const auto cutouts = m_panelWallCutouts.find(mount->wall);
    return cutouts != m_panelWallCutouts.end() && panelCovers(point, depth, cutouts->second);
}

const QImage& SpaceCanvas::cachedSprite(const QString& path) const {
    auto it = m_sprites.find(path);
    if (it == m_sprites.end())
        it = m_sprites.insert(path, QImage(path));
    return *it;
}

double SpaceCanvas::renderedObjectDepth(const DrawObject& object) const {
    return m_objectDepths.value(object.id, object.floor * kFloorDepth + object.depth - depthOrigin() + 1);
}

std::vector<DrawObject> SpaceCanvas::objectsInDrawOrder() const {
    (void) objects();
    auto objects = scene().draw_objects(camera());
    std::ranges::stable_sort(objects, std::less<>{}, [this](const DrawObject& object) {
        return renderedObjectDepth(object);
    });
    return objects;
}

bool SpaceCanvas::groundOccludes(QPointF point, double depth, int floor) const {
    if (wallOccludes(point, depth, floor))
        return true;
    return render::groundOccludes(projection(), {point.x(), point.y()}, floor, depth, [&](const GroundHit& hit) {
        const auto terrain = scene().terrain(hit.cell);
        const auto appearance = scene().terrain_appearance(terrain);
        if (!appearance.translucent)
            return true;
        QImage image;
        if (const auto catalog = scene().catalog()) {
            if (const auto* pattern = catalog->pattern(terrain, hit.cell, scene().tile(hit.cell).style))
                image = m_artwork.image(text(pattern->texture.source));
        } else {
            const auto variants = terrain_variants(terrain);
            const auto index = terrain_variant(terrain, hit.cell, appearance.pattern);
            if (index >= 0 && static_cast<std::size_t>(index) < variants.size())
                image = cachedSprite(QStringLiteral(":/spaces/ground-%1.png").arg(text(variants[index].texture)));
        }
        if (image.isNull())
            return true;
        const auto [x, y] = hit.pixel(image.width(), image.height());
        return image.pixelColor(x, y).alpha() == 255;
    });
}

int SpaceCanvas::memberAt(QPointF point) const {
    int picked = 0, pickedFloor = 0;
    double depth = -std::numeric_limits<double>::infinity();
    const auto radius = SpaceAvatars::avatarSize().width() / 2;
    for (const auto& value : occupants()) {
        const auto raw = value.toMap();
        const auto item = memberFrame(raw.value("userId").toInt());
        if (std::abs(item.value("floor").toDouble() - m_viewedFloor) >= 2)
            continue;
        const auto center = QPointF(item.value("x").toDouble(),
                                    item.value("y").toDouble() - SpaceAvatars::avatarSize().height() + radius);
        const auto delta = point - center;
        if (delta.x() * delta.x() + delta.y() * delta.y() <= radius * radius &&
            item.value("depth").toDouble() >= depth) {
            picked = item.value("userId").toInt();
            pickedFloor = item.value("floor").toInt();
            depth = item.value("depth").toDouble();
        }
    }
    if (!picked)
        return 0;
    const auto selfDelta = point - (avatarPosition() - QPointF(0, SpaceAvatars::avatarSize().height() - radius));
    if (scene().avatar().floor == pickedFloor && avatarDepth() >= depth &&
        selfDelta.x() * selfDelta.x() + selfDelta.y() * selfDelta.y() <= radius * radius)
        return 0;
    if (groundOccludes(point, depth, pickedFloor))
        return 0;
    if (scene().catalog())
        return geometryDepth().objectOccludes(pickedFloor, {point.x(), point.y()}, depth) ? 0 : picked;
    (void) objects();
    for (const auto& object : scene().draw_objects(camera())) {
        if (object.floor != pickedFloor)
            continue;
        if (wallObjectOpacity(object.id) < .5)
            continue;
        if (renderedObjectDepth(object) <= depth)
            continue;
        const auto at = objectPosition(object);
        if (const auto geometry = scene().monitor_geometry(object.id, camera())) {
            const auto projected = viewProject(object.position);
            QPolygonF polygon;
            for (const auto corner : geometry->corners)
                polygon.push_back(QPointF(corner.x + at.x - projected.x, corner.y + at.y - projected.y));
            if (polygon.containsPoint(point, Qt::OddEvenFill))
                return 0;
            continue;
        }
        const int x = static_cast<int>(std::floor(point.x() - at.x + kSpritePivotX));
        const int y = static_cast<int>(std::floor(point.y() - at.y + kSpritePivotY));
        if (x < 0 || y < 0 || x >= kSpriteWidth || y >= kSpriteHeight)
            continue;
        const auto& image = cachedSprite(sprite(object.asset, object.facing));
        if (!image.isNull() && qAlpha(image.pixel(object.mirrored ? kSpriteWidth - 1 - x : x, y)))
            return 0;
    }
    return picked;
}

QPointF SpaceCanvas::gridVertex(QPointF point) const {
    const auto vertex = render::gridVertex({point.x(), point.y()}, camera());
    return {vertex.x, vertex.y};
}

QVariantList SpaceCanvas::gridSegment(QPointF first, QPointF last) const {
    QVariantList points;
    for (auto point : render::gridSegment({first.x(), first.y()}, {last.x(), last.y()}))
        points.push_back(QPointF(point.x, point.y));
    return points;
}

QPointF SpaceCanvas::projectVertex(QPointF vertex) const {
    const auto point =
        viewProject({static_cast<int>(vertex.x()) * kSubcells, static_cast<int>(vertex.y()) * kSubcells, 0});
    return {point.x, point.y};
}

QVariantList SpaceCanvas::floors() const {
    QVariantList result;
    for (const int floor : scene().floors()) result.push_back(floor);
    return result;
}

QSizeF SpaceCanvas::tileSize() const { return {kTileWidth, kTileHeight}; }

QSizeF SpaceCanvas::spriteSize() const { return {kSpriteWidth, kSpriteHeight}; }

QPointF SpaceCanvas::spritePivot() const { return {kSpritePivotX, kSpritePivotY}; }

void SpaceCanvas::setCameraOrientation(int orientation) {
    if (orientation < 0 || orientation > 3 || orientation == m_cameraOrientation)
        return;
    emit cameraChanging();
    m_cameraOrientation = orientation;
    emit viewChanged();
}
