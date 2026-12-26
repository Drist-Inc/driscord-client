#include "spaces/SpaceEditSession.h"
#include "api/spaces/editor/layout.hpp"
#include "api/spaces/editor/objects.hpp"
#include "api/spaces/scene/catalog.hpp"
#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceViewSupport.h"
#include "spaces/SpacesDocuments.h"
#include "spaces/SpacesScene.h"
#include <QBrush>
#include <QBuffer>
#include <QCoreApplication>
#include <QMetaEnum>
#include <QPainter>
#include <QPointer>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QThreadPool>
#include <algorithm>
#include <cmath>
#include <limits>

using namespace space_view;

namespace {
    using namespace driscord::spaces;
    using Tool = SpaceEditSession::Tool;
    constexpr std::array kGroundPaintTools{
        std::pair{Tool::PaintGrass, Terrain::Grass},
        std::pair{Tool::PaintStone, Terrain::Stone},
        std::pair{Tool::PaintWood, Terrain::Wood},
        std::pair{Tool::PaintNaturalStone, Terrain::NaturalStone},
        std::pair{Tool::PaintNeonCyan, Terrain::NeonCyan},
        std::pair{Tool::PaintNeonPink, Terrain::NeonPink},
    };
    constexpr std::array kPlacementTools{
        std::pair{Tool::PlaceDesk, Asset::Desk},
        std::pair{Tool::PlaceChair, Asset::Chair},
        std::pair{Tool::PlacePlanter, Asset::Planter},
        std::pair{Tool::PlaceMonitor, Asset::Monitor},
    };
    std::optional<Terrain> paintTerrain(Tool tool) {
        const auto match = std::ranges::find(kGroundPaintTools, tool, &std::pair<Tool, Terrain>::first);
        if (match != kGroundPaintTools.end())
            return match->second;
        return {};
    }
    Tool placementTool(Asset asset) {
        const auto match = std::ranges::find(kPlacementTools, asset, &std::pair<Tool, Asset>::second);
        return match == kPlacementTools.end() ? Tool::InvalidTool : match->first;
    }
    bool roomTool(Tool tool) { return tool == Tool::DrawRoom || tool == Tool::SelectRoom; }
    QString videoSource(VideoConnectionSource source) {
        switch (source) {
            case VideoConnectionSource::Any:
                return QStringLiteral("any");
            case VideoConnectionSource::Activity:
                return QStringLiteral("activity");
            case VideoConnectionSource::UserBroadcast:
                return QStringLiteral("user");
        }
        return {};
    }
    constexpr std::array<std::uint32_t, 8>
        room_colors{0x5865f2, 0x23a559, 0xfaa61a, 0xeb459e, 0x00a8fc, 0xed4245, 0x9b59b6, 0x2dd4bf};
    const std::array<space_view::Raster, 10>& objectPreviews() {
        static const auto previews = [] {
            std::array<space_view::Raster, 10> result;
            for (int i = 0; i < 10; ++i) {
                if (i == static_cast<int>(Asset::Monitor))
                    continue;
                const QImage image(QStringLiteral(":/spaces/%1-0.png").arg(text(asset_name(static_cast<Asset>(i)))));
                QRect bounds;
                for (int y = 0; y < image.height(); ++y)
                    for (int x = 0; x < image.width(); ++x)
                        if (qAlpha(image.pixel(x, y)))
                            bounds = bounds.united(QRect(x, y, 1, 1));
                result[i] = space_view::Raster(image.copy(bounds.adjusted(-1, -1, 1, 1).intersected(image.rect())));
            }
            QImage monitor(96, 64, QImage::Format_ARGB32_Premultiplied);
            monitor.fill(Qt::transparent);
            QPainter painter(&monitor);
            painter.fillRect(QRect(3, 3, 90, 54), QColor(20, 22, 28));
            painter.setPen(QColor(120, 130, 150));
            painter.drawRect(QRect(3, 3, 89, 53));
            painter.fillRect(QRect(42, 57, 12, 4), QColor(120, 130, 150));
            painter.end();
            result[5] = space_view::Raster(monitor);
            return result;
        }();
        return previews;
    }
    const std::array<space_view::Raster, 6>& materialPreviews() {
        static const auto previews = [] {
            std::array<space_view::Raster, 6> result;
            for (int i = 0; i < 6; ++i) {
                const auto terrain = static_cast<Terrain>(i);
                const auto appearance = terrain_appearance(terrain);
                QImage image(136, 112, QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                QPainter painter(&image);
                painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
                const int thickness = appearance.thickness * kTileHeight / kSubcells;
                for (const auto cell : std::array<Cell, 4>{{{0, 0}, {1, 0}, {0, 1}, {1, 1}}}) {
                    const auto variant = terrain_variant(terrain, cell, appearance.pattern);
                    const QImage texture(
                        QStringLiteral(":/spaces/ground-%1.png").arg(text(terrain_variants(terrain)[variant].texture)));
                    const int x = 68 + (cell.x - cell.y) * 32, y = 6 + (cell.x + cell.y) * 16;
                    const auto face = [&](bool east) {
                        painter.save();
                        painter.setTransform(
                            QTransform(1, east ? -.5 : .5, 0, 1, east ? x : x - 32, east ? y + 32 : y + 16));
                        painter.setClipRect(QRect(0, 0, 32, thickness));
                        painter.fillRect(QRect(0, 0, 32, thickness), QBrush(texture));
                        if (!appearance.emissive)
                            painter.fillRect(QRect(0, 0, 32, thickness), QColor(0, 0, 0, east ? 71 : 115));
                        painter.restore();
                    };
                    if (cell.y == 1)
                        face(false);
                    if (cell.x == 1)
                        face(true);
                    painter.save();
                    painter.setTransform(QTransform(1, .5, -1, .5, x, y));
                    painter.drawImage(QRect(0, 0, 32, 32), texture);
                    painter.restore();
                }
                painter.end();
                result[i] = space_view::Raster(image);
            }
            return result;
        }();
        return previews;
    }

} // namespace

SpaceEditSession::SpaceEditSession(SpaceCanvas& canvas, SpaceAvatars& avatars)
    : m_canvas(canvas)
    , m_avatars(avatars)
    , m_scenes{Scene::demonstration(false, "workshop"),
               Scene::demonstration(true, "garden"),
               Scene::demonstration(false, "quiet")} {
    m_editor.reset(scene());
    m_documentPath =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/spaces/neighborhood.json");
    resetRoomEditor();
}

Scene& SpaceEditSession::scene() { return m_liveScene ? *m_liveScene : m_scenes[static_cast<std::size_t>(m_active)]; }
const Scene& SpaceEditSession::scene() const {
    return m_liveScene ? *m_liveScene : m_scenes[static_cast<std::size_t>(m_active)];
}

SpaceCanvas::Options SpaceEditSession::canvasOptions() const {
    SpaceCanvas::Options options{
        .ready = !m_live || m_liveScene.has_value(),
        .editing = m_editing,
        .showInactive = brushTool() || m_tool == Tool::SetSpawn,
        .selectedObject = m_selected,
        .selectedRoom = m_selectedRoom,
    };
    if (m_roomAppearancePreview && m_roomAppearancePreview->tool == m_tool && m_tool != Tool::DrawRoom)
        options.roomTint = SpaceCanvas::RoomTint{m_roomAppearancePreview->room,
                                                 m_roomAppearancePreview->color,
                                                 m_roomAppearancePreview->opacity};
    if (proposedBounds())
        options.bounds = m_resize;
    return options;
}

void SpaceEditSession::notifyCameraChanged() {
    if (!m_roomDraft.empty() || boundsPending())
        emit changed();
}

void SpaceEditSession::notifyEditorState() {
    emit changed();
    emit editorChanged();
    emit statusChanged();
    emit textChanged();
}

void SpaceEditSession::notifyRoomFormState() {
    emit changed();
    emit editorChanged();
}

void SpaceEditSession::acceptAvatar(Cell cell) {
    if (m_liveScene && m_liveScene->avatar() != cell)
        (void) m_liveScene->accept_avatar(cell);
    if (m_authoritative && m_authoritative->avatar() != cell)
        (void) m_authoritative->accept_avatar(cell);
}

void SpaceEditSession::reportMovementError(Error error) {
    m_status = SpacesScene::translatedMessage(error_text(error));
    emit statusChanged();
}

bool SpaceEditSession::fetchingResources() const { return m_fetchingResources; }

bool SpaceEditSession::resourceFailed() const { return m_resourceFailed; }

QString SpaceEditSession::resourceStatus() const { return m_resourceStatus; }

void SpaceEditSession::setResourceState(bool fetching, QString status, bool failed) {
    if (m_fetchingResources == fetching && m_resourceStatus == status && m_resourceFailed == failed)
        return;
    m_fetchingResources = fetching;
    m_resourceStatus = std::move(status);
    m_resourceFailed = failed;
    emit resourcesChanged();
}

bool SpaceEditSession::fullPackDownloaded() const {
    const auto catalog = scene().catalog();
    if (!catalog)
        return false;
    return std::ranges::all_of(catalog->items, [&](const auto& entry) { return catalog->downloaded(entry.first); }) &&
           std::ranges::all_of(catalog->ground, [&](const auto& entry) { return catalog->downloaded(entry.first); });
}

QString SpaceEditSession::style() const { return QString::fromStdString(scene().style()); }

QStringList SpaceEditSession::styles() const {
    QStringList values;
    if (const auto catalog = scene().catalog())
        for (const auto& name : catalog->styles) values.push_back(QString::fromStdString(name));
    return values;
}

QStringList SpaceEditSession::styleNames() const {
    auto names = styles();
    for (auto& name : names) {
        if (name == QLatin1StringView("clay"))
            name = SpacesScene::translatedMessage("Clay");
        else if (name == QLatin1StringView("paper"))
            name = SpacesScene::translatedMessage("Paper");
        else if (name == QLatin1StringView("mosaic"))
            name = SpacesScene::translatedMessage("Mosaic");
        else if (name == QLatin1StringView("voxel"))
            name = SpacesScene::translatedMessage("Voxel");
        else if (name == QLatin1StringView("neon"))
            name = SpacesScene::translatedMessage("Neon");
    }
    return names;
}

void SpaceEditSession::setStyle(const QString& style) {
    if (!writable() || !styles().contains(style) || style == this->style())
        return;
    auto document = scene().document();
    document.style = style.toStdString();
    finish(scene().restore_document(std::move(document)), SpacesScene::tr("Style will change after saving."));
}

void SpaceEditSession::setResourceCatalog(std::shared_ptr<const Catalog> catalog) {
    if (!catalog || !m_liveScene)
        return;
    m_canvas.clearWallArtwork();
    const auto previousCatalog = scene().catalog();
    if (previousCatalog && (previousCatalog->version != catalog->version || previousCatalog->style != catalog->style))
        m_validatedPacks.clear();
    if (m_editing && !m_requestedPack.isEmpty() && catalog->selected_pack == m_requestedPack.toStdString()) {
        m_validatedPacks.insert(m_requestedPack);
        m_selectedPack = m_requestedPack;
        m_requestedPack.clear();
    }
    if (m_liveScene->catalog() == catalog && (!m_authoritative || m_authoritative->catalog() == catalog))
        return;
    std::string placementId;
    if (const auto previous = scene().catalog()) {
        const auto item = previous->items.find(static_cast<Asset>(m_placementAsset));
        if (item != previous->items.end())
            placementId = item->second.id;
    }
    auto draft = scene().document();
    const auto objectCount = draft.objects.size(), wallCount = draft.walls.size();
    draft.catalog = catalog;
    auto updated = Scene::from_document(std::move(draft));
    if (!updated)
        return;
    scene() = std::move(*updated);
    if (scene().objects().size() != objectCount || scene().walls().size() != wallCount)
        m_editor.reset(scene());
    if (const auto* item = catalog->item(placementId)) {
        m_placementAsset = static_cast<int>(item->asset);
        if (m_tool == Tool::PlaceCatalogItem && item->placement == "wall")
            m_tool = Tool::MountWallObject;
        else if (m_tool == Tool::MountWallObject && item->placement == "floor")
            m_tool = Tool::PlaceCatalogItem;
    } else if (m_tool == Tool::PlaceCatalogItem || m_tool == Tool::MountWallObject)
        m_tool = Tool::SelectObject;
    if (m_authoritative) {
        auto document = m_authoritative->document();
        document.catalog = catalog;
        auto authoritative = Scene::from_document(std::move(document));
        if (authoritative)
            m_authoritative = std::move(*authoritative);
    }
    refreshUnsavedChanges();
    emit resourcesChanged();
    notifyLayout(false, false);
}

int SpaceEditSession::placementAsset() const { return m_placementAsset; }

void SpaceEditSession::chooseAsset(int asset) {
    if (!writable() || !scene().has_asset(static_cast<Asset>(asset)))
        return;
    if (const auto catalog = scene().catalog()) {
        const auto item = catalog->items.find(static_cast<Asset>(asset));
        if (item == catalog->items.end() || !catalog->downloaded(static_cast<Asset>(asset)) ||
            (item->second.placement != "floor" && item->second.placement != "wall"))
            return;
        m_placementAsset = asset;
        setTool(item->second.placement == "wall" ? Tool::MountWallObject : Tool::PlaceCatalogItem);
        notifyStateChanged();
    } else {
        setTool(placementTool(static_cast<Asset>(asset)));
    }
}

void SpaceEditSession::downloadResourcePack() {
    if (const auto catalog = scene().catalog())
        selectResourcePack(text(catalog->editor_pack(m_selectedPack.toStdString())));
}

void SpaceEditSession::retryResources() {
    if (m_live && !m_fetchingResources) {
        if (m_editing && !m_requestedPack.isEmpty())
            emit downloadPackRequested(m_requestedPack);
        else
            emit retryResourcesRequested();
    }
}

QString SpaceEditSession::assetLabel(Asset asset) const {
    if (const auto catalog = scene().catalog()) {
        const auto found = catalog->items.find(asset);
        return found == catalog->items.end() ? SpacesScene::tr("Unknown item") : text(found->second.name);
    }
    return text(asset_name(asset));
}

QString SpaceEditSession::assetPreview(Asset asset, std::string_view style) const {
    if (const auto catalog = scene().catalog()) {
        const auto* view = catalog->view(asset, Facing::NorthEast, false, style);
        // A diagonal monitor can be edge-on in the first camera view. Pick
        // its clearest screen view for the palette without changing placement.
        double largest = 0;
        for (int facing = 0; facing < 4; ++facing) {
            const auto* candidate = catalog->view(asset, static_cast<Facing>(facing), false, style);
            if (!candidate)
                continue;
            for (const auto& screen : candidate->screens) {
                double area = 0;
                for (int i = 0; i < 4; ++i) {
                    const auto& a = screen.quad[i];
                    const auto& b = screen.quad[(i + 1) % 4];
                    area += a.x * b.y - a.y * b.x;
                }
                if (std::abs(area) > largest) {
                    largest = std::abs(area);
                    view = candidate;
                }
            }
        }
        return view ? QString::fromStdString(view->image.source) : QString{};
    }
    return objectPreviews()[static_cast<int>(asset)].source();
}

QVariantList SpaceEditSession::placements() const {
    return {QVariantMap{{QStringLiteral("label"), SpacesScene::tr("Workshop")},
                        {QStringLiteral("space"), QStringLiteral("workshop")},
                        {QStringLiteral("column"), 0},
                        {QStringLiteral("row"), 0}},
            QVariantMap{{QStringLiteral("label"), SpacesScene::tr("Garden")},
                        {QStringLiteral("space"), QStringLiteral("garden")},
                        {QStringLiteral("column"), 1},
                        {QStringLiteral("row"), 0}},
            QVariantMap{{QStringLiteral("label"), SpacesScene::tr("Workshop entrance")},
                        {QStringLiteral("space"), QStringLiteral("workshop")},
                        {QStringLiteral("column"), 0},
                        {QStringLiteral("row"), 1}}};
}

QVariantList SpaceEditSession::objectCatalog() const {
    if (const auto catalog = scene().catalog()) {
        QVariantList result;
        for (const auto& [asset, item] : catalog->items) {
            if (!catalog->downloaded(asset) || (!m_selectedPack.isEmpty() && text(item.pack_id) != m_selectedPack))
                continue;
            result.push_back(QVariantMap{{"asset", static_cast<int>(asset)},
                                         {"name", text(item.name)},
                                         {"group", text(item.palette_group())},
                                         {"category", QString::fromStdString(item.category)},
                                         {"categoryName", text(item.category_name)},
                                         {"placement", text(item.placement)},
                                         {"tool",
                                          static_cast<int>(item.placement == "floor"  ? Tool::PlaceCatalogItem
                                                           : item.placement == "wall" ? Tool::MountWallObject
                                                                                      : Tool::InvalidTool)},
                                         {"preview", assetPreview(asset)}});
        }
        return result;
    }
    const QStringList names{SpacesScene::tr("Desk"),
                            SpacesScene::tr("Chair"),
                            SpacesScene::tr("PC"),
                            SpacesScene::tr("Plant"),
                            SpacesScene::tr("Mug"),
                            SpacesScene::tr("Monitor"),
                            SpacesScene::tr("Mini PC"),
                            SpacesScene::tr("PC tower"),
                            SpacesScene::tr("Headphones"),
                            SpacesScene::tr("Succulent")};
    const QStringList categories{"furniture",
                                 "furniture",
                                 "electronics",
                                 "decorations",
                                 "decorations",
                                 "functional",
                                 "electronics",
                                 "electronics",
                                 "electronics",
                                 "decorations"};
    const QStringList categoryNames{SpacesScene::tr("Furniture"),
                                    SpacesScene::tr("Furniture"),
                                    SpacesScene::tr("Electronics"),
                                    SpacesScene::tr("Decorations"),
                                    SpacesScene::tr("Decorations"),
                                    SpacesScene::tr("Functional"),
                                    SpacesScene::tr("Electronics"),
                                    SpacesScene::tr("Electronics"),
                                    SpacesScene::tr("Electronics"),
                                    SpacesScene::tr("Decorations")};
    QVariantList result;
    for (int i = 0; i < names.size(); ++i)
        result.push_back(QVariantMap{{"asset", i},
                                     {"name", names[i]},
                                     {"category", categories[i]},
                                     {"categoryName", categoryNames[i]},
                                     {"tool", static_cast<int>(placementTool(static_cast<Asset>(i)))},
                                     {"preview", objectPreviews()[i].source()}});
    return result;
}

QVariantList SpaceEditSession::groundMaterials() const {
    if (const auto catalog = scene().catalog()) {
        QVariantList result;
        for (const auto& [terrain, ground] : catalog->ground) {
            if (!catalog->downloaded(terrain) || ground.wall_finish ||
                (!m_selectedPack.isEmpty() && text(ground.pack_id) != m_selectedPack))
                continue;
            result.push_back(QVariantMap{{"material", static_cast<int>(terrain)},
                                         {"name", text(ground.name)},
                                         {"category", QString::fromStdString(ground.category)},
                                         {"categoryName", text(ground.category_name)},
                                         {"tool", static_cast<int>(Tool::PaintCatalogMaterial)},
                                         {"preview", QString::fromStdString(ground.preview.source)},
                                         {"texture", QString::fromStdString(ground.patterns.front().texture.source)}});
        }
        return result;
    }
    const QStringList names{SpacesScene::tr("Grass"),
                            SpacesScene::tr("Stone"),
                            SpacesScene::tr("Wood"),
                            SpacesScene::tr("Rock"),
                            SpacesScene::tr("Cyan neon"),
                            SpacesScene::tr("Pink neon")};
    const QStringList categories{"nature", "surfaces", "surfaces", "nature", "neon", "neon"};
    const QStringList categoryNames{SpacesScene::tr("Nature"),
                                    SpacesScene::tr("Surfaces"),
                                    SpacesScene::tr("Surfaces"),
                                    SpacesScene::tr("Nature"),
                                    SpacesScene::tr("Neon"),
                                    SpacesScene::tr("Neon")};
    QVariantList result;
    for (std::size_t i = 0; i < kGroundPaintTools.size(); ++i) {
        const auto [tool, terrain] = kGroundPaintTools[i];
        result.append(QVariantMap{
            {"name", names[i]},
            {"category", categories[i]},
            {"categoryName", categoryNames[i]},
            {"preview", materialPreviews()[i].source()},
            {"material", static_cast<int>(terrain)},
            {"tool", static_cast<int>(tool)},
            {"texture",
             QStringLiteral("qrc:/spaces/ground-%1.png").arg(text(terrain_variants(terrain).front().texture))}});
    }
    return result;
}

QVariantList SpaceEditSession::monitors() const {
    if (m_live && !m_liveScene)
        return {};
    QVariantList result;
    for (const auto& object : scene().draw_objects())
        if (scene().has_screen(object.id)) {
            const auto* entry = scene().object(object.id);
            result.push_back(QVariantMap{{"id", object.id},
                                         {"name",
                                          entry && std::holds_alternative<Attachment>(entry->placement)
                                              ? SpacesScene::tr("Desktop monitor #%1").arg(object.id)
                                              : SpacesScene::tr("Monitor #%1").arg(object.id)},
                                         {"floor", object.floor}});
        }
    return result;
}

QVariantList SpaceEditSession::roomVideoConnections() const {
    if (m_live && !m_liveScene)
        return {};
    const auto* room = scene().room(m_selectedRoom);
    if (!room)
        return {};
    QVariantList result;
    for (const auto& connection : room->connections) {
        QVariantList monitors;
        for (const auto id : connection.monitors) monitors.push_back(id);
        result.push_back(QVariantMap{{"id", connection.id},
                                     {"source", videoSource(connection.source)},
                                     {"userId", QVariant::fromValue<qlonglong>(connection.user_id)},
                                     {"monitors", monitors}});
    }
    return result;
}

QVariantList SpaceEditSession::monitorConnections() const {
    if (m_live && !m_liveScene)
        return {};
    QVariantList result;
    for (const auto& room : scene().rooms())
        for (const auto& connection : room.connections)
            for (const auto object : connection.monitors)
                result.push_back(QVariantMap{{"objectId", object},
                                             {"roomId", room.id},
                                             {"floor", room.global ? scene().avatar().floor : room.floor},
                                             {"global", room.global},
                                             {"voiceChannelId", QVariant::fromValue<qlonglong>(room.voice_channel_id)},
                                             {"source", videoSource(connection.source)},
                                             {"userId", QVariant::fromValue<qlonglong>(connection.user_id)},
                                             {"connectionId", connection.id},
                                             {"roomName", text(room.name)}});
    return result;
}

void SpaceEditSession::setMonitorProperties(int width, bool diagonal, int objectId) {
    if (!writable())
        return;
    const int id = objectId > 0 ? objectId : m_selected;
    finish(edit_monitor(scene(), id, width, diagonal, m_canvas.camera()), SpacesScene::tr("Monitor updated."));
}

void SpaceEditSession::addVideoConnection(const QString& source, qint64 userId) {
    if (!roomsWritable())
        return;
    std::optional<VideoConnectionSource> kind;
    if (source == QStringLiteral("any"))
        kind = VideoConnectionSource::Any;
    else if (source == QStringLiteral("activity"))
        kind = VideoConnectionSource::Activity;
    else if (source == QStringLiteral("user"))
        kind = VideoConnectionSource::UserBroadcast;
    if (!kind)
        return;
    const auto added =
        scene().add_video_connection(m_selectedRoom, *kind, *kind == VideoConnectionSource::UserBroadcast ? userId : 0);
    if (!added) {
        finish(std::unexpected(added.error()), {});
        return;
    }
    if (editorWritable())
        m_editor.record(scene());
    refreshUnsavedChanges();
    m_status = SpacesScene::tr("Video connection added.");
    emit changed();
    emit editorChanged();
    emit statusChanged();
    emit monitorBindingsChanged(false);
}

void SpaceEditSession::removeVideoConnection(int connectionId) {
    if (!roomsWritable())
        return;
    const auto result = scene().remove_video_connection(m_selectedRoom, connectionId);
    if (!result) {
        finish(result, {});
        return;
    }
    if (editorWritable())
        m_editor.record(scene());
    refreshUnsavedChanges();
    m_status = SpacesScene::tr("Video connection removed.");
    emit changed();
    emit editorChanged();
    emit statusChanged();
    emit monitorBindingsChanged(false);
}

void SpaceEditSession::setVideoConnectionMonitor(int connectionId, int objectId, bool assigned) {
    if (!roomsWritable())
        return;
    const auto result = scene().set_video_connection_monitor(m_selectedRoom, connectionId, objectId, assigned);
    if (!result) {
        finish(result, {});
        return;
    }
    if (editorWritable())
        m_editor.record(scene());
    refreshUnsavedChanges();
    m_status = SpacesScene::tr("Monitor connection updated.");
    emit changed();
    emit editorChanged();
    emit statusChanged();
    emit monitorBindingsChanged(false);
}

QString SpaceEditSession::selection() const {
    const auto* selected = scene().object(m_selected);
    return selected ? SpacesScene::tr("Selected: %1 #%2").arg(assetLabel(selected->asset)).arg(selected->id)
                    : SpacesScene::tr("Select a desk to customize its contents.");
}

QVariantMap SpaceEditSession::selectedObject() const { return objectInfo(m_selected); }

QVariantMap SpaceEditSession::objectInfo(int id) const {
    if (m_live && !m_liveScene)
        return {};
    const auto* selected = scene().object(id);
    if (!selected)
        return {};
    const auto appearance = scene().asset_appearance(selected->asset);
    const auto* support = support_object(scene(), *selected);
    if (!support)
        return {};
    const auto available = scene().support_slots(support->asset);
    const auto decorations = decoration_slots(scene(), *support, m_selectedPack.toStdString());
    QVariantList slotValues;
    for (std::size_t i = 0; i < available.size(); ++i) {
        const auto* item = decorations[i].item;
        QVariantList choices;
        for (const auto asset : decorations[i].choices) {
            choices.push_back(QVariantMap{{"asset", static_cast<int>(asset)},
                                          {"name", assetLabel(asset)},
                                          {"preview", assetPreview(asset)},
                                          {"source", assetPreview(asset)}});
        }
        const auto name = scene().catalog() ? QString::fromStdString(available[i].name)
                          : i == 0          ? SpacesScene::tr("Computer")
                          : i == 1          ? SpacesScene::tr("Left decoration")
                                            : SpacesScene::tr("Right decoration");
        slotValues.push_back(
            QVariantMap{{"index", static_cast<int>(i)},
                        {"name", name},
                        {"objectId", item ? item->id : 0},
                        {"asset", item ? static_cast<int>(item->asset) : -1},
                        {"itemName", item ? assetLabel(item->asset) : SpacesScene::tr("Empty")},
                        {"preview", item ? assetPreview(item->asset, item->style) : QString{}},
                        {"source",
                         !item               ? QString{}
                         : scene().catalog() ? assetPreview(item->asset, item->style)
                                             : QStringLiteral("qrc") + sprite(item->asset, Facing::NorthEast)},
                        {"choices", choices}});
    }
    const auto* wallMount = std::get_if<WallMount>(&selected->placement);
    const auto catalog = scene().catalog();
    const CatalogItem* definition = nullptr;
    if (catalog) {
        if (const auto item = catalog->items.find(selected->asset); item != catalog->items.end())
            definition = &item->second;
    }
    return {{"id", selected->id},
            {"supportId", support->id},
            {"name", assetLabel(selected->asset)},
            {"preview", assetPreview(selected->asset, selected->style)},
            {"slots", slotValues},
            {"canDecorate", !scene().support_slots(selected->asset).empty()},
            {"ground", std::holds_alternative<GroundPlacement>(selected->placement)},
            {"blocksAvatars", selected->blocks_avatars},
            {"mirrored", selected->mirrored},
            {"mirrorable", appearance.mirrorable},
            {"frames", std::holds_alternative<WallMount>(selected->placement) ? 1 : appearance.frames},
            {"wallMounted", std::holds_alternative<WallMount>(selected->placement)},
            {"door", definition && definition->wall_kind == "door"},
            {"doorOpen", selected->door_open},
            {"wallHeight", wallMount ? wallMount->height : 0},
            {"wallMinHeight", definition ? definition->wall_min_height : 0},
            {"wallMaxHeight", definition ? definition->wall_max_height : 0},
            {"monitor", catalog ? (definition && definition->monitor_width > 0) : selected->asset == Asset::Monitor},
            {"style", QString::fromStdString(selected->style)},
            {"drawPriority", selected->draw_priority},
            {"monitorWidth", selected->monitor_width},
            {"monitorDiagonal", selected->monitor_diagonal}};
}

void SpaceEditSession::setObjectBlocking(bool blocks, int objectId) {
    if (!writable())
        return;
    finish(edit_blocking(scene(), objectId > 0 ? objectId : m_selected, blocks),
           SpacesScene::tr("Item properties updated."));
}

void SpaceEditSession::setObjectMirrored(bool mirrored, int objectId) {
    if (!writable())
        return;
    finish(edit_mirror(scene(), objectId > 0 ? objectId : m_selected, mirrored),
           SpacesScene::tr("Item appearance updated."));
}

void SpaceEditSession::setObjectStyle(int id, const QString& style) {
    if (!writable() || boundsPending())
        return;
    const auto* object = scene().object(id);
    if (object && object->style != style.toStdString())
        finish(scene().set_object_style(id, style.toStdString()), SpacesScene::tr("Item appearance updated."));
}

void SpaceEditSession::setObjectDrawPriority(int id, DrawOrder order) {
    if (!writable() || boundsPending())
        return;
    const auto priority = static_cast<int>(order);
    if (const auto* object = scene().object(id); object && object->draw_priority != priority)
        finish(scene().set_draw_priority(id, priority), SpacesScene::tr("Item appearance updated."));
}

void SpaceEditSession::rotateSelection(int objectId) {
    if (!writable())
        return;
    const int target = objectId > 0 ? objectId : m_selected;
    if (m_live && scene().catalog()) {
        endStroke();
        m_rotating = true;
        m_status = SpacesScene::tr("Rotating object…");
        emit statusChanged();
        emit rotationRequested(target, ++m_rotationRequest);
        return;
    }
    finish(scene().turn(target), SpacesScene::tr("Object rotated by one quarter turn."));
}

void SpaceEditSession::acceptRotation(quint64 request,
                                      const SceneDocument& expected,
                                      std::expected<SceneDocument, std::string> result) {
    if (!m_rotating || request != m_rotationRequest)
        return;
    m_rotating = false;
    emit statusChanged();
    if (!writable())
        return;
    auto current = scene().document();
    current.avatar = expected.avatar;
    const bool sameCatalog =
        current.catalog && expected.catalog && current.catalog->version == expected.catalog->version;
    current.catalog = expected.catalog;
    if (!sameCatalog || current != expected) {
        setLiveStatus(SpacesScene::tr("The draft changed. Try rotating again."), false);
        return;
    }
    if (!result) {
        setLiveStatus(text(result.error()), false);
        return;
    }
    result->avatar = scene().avatar();
    result->catalog = scene().catalog();
    const auto checked = Scene::from_document(*result);
    if (!checked ||
        std::ranges::any_of(m_avatars.occupiedCells(), [&](Cell cell) { return !checked->free_cell(cell); })) {
        setLiveStatus(SpacesScene::tr("The occupied cells changed. Try rotating again."), false);
        return;
    }
    finish(scene().restore_document(std::move(*result)), SpacesScene::tr("Object rotated."));
}

void SpaceEditSession::removeSelection(int objectId) {
    if (!writable())
        return;
    const int target = objectId > 0 ? objectId : m_selected;
    const bool hadScreen = scene().has_screen(target);
    const auto result = remove_object(scene(), target, m_selected);
    if (result)
        m_selected = *result;
    finish(result ? std::expected<void, Error>{} : std::unexpected(result.error()),
           SpacesScene::tr("Object and its attachments removed."));
    if (result && hadScreen)
        emit monitorBindingsChanged(false);
}

void SpaceEditSession::moveSelection() {
    if (!writable())
        return;
    setTool(Tool::MoveObject);
}

void SpaceEditSession::selectObject(int id) {
    if (!writable() || boundsPending() || !scene().object(id))
        return;
    m_selected = id;
    setTool(Tool::SelectObject);
    m_canvas.refreshObjectSelection();
    emit changed();
    emit textChanged();
}

void SpaceEditSession::setDecoration(int slot, int asset) {
    if (!writable() || boundsPending() || asset < -1)
        return;
    const auto result =
        edit_decoration(scene(), m_selected, slot, asset < 0 ? std::optional<Asset>{} : static_cast<Asset>(asset));
    if (result)
        m_selected = *result;
    finish(result ? std::expected<void, Error>{} : std::unexpected(result.error()), SpacesScene::tr("Slot updated."));
    if (result)
        emit monitorBindingsChanged(false);
}

void SpaceEditSession::addDecoration(int kind) {
    if (!writable())
        return;
    if (kind < 0 || kind > 2)
        return;
    const auto asset = std::array{Asset::Computer, Asset::Planter, Asset::Mug}[static_cast<std::size_t>(kind)];
    const auto* selected = scene().object(m_selected);
    if (!selected) {
        finish(std::unexpected(Error::MissingObject), {});
        return;
    }
    int parent = selected->id;
    if (const auto* attachment = std::get_if<Attachment>(&selected->placement))
        parent = attachment->parent;
    const auto* support = scene().object(parent);
    if (!support) {
        finish(std::unexpected(Error::MissingObject), {});
        return;
    }
    const auto available = scene().support_slots(support->asset);
    Error error = Error::InvalidSlot;
    for (std::size_t slot = 0; slot < available.size(); ++slot) {
        if (available[slot].computer != (asset == Asset::Computer))
            continue;
        const auto result = scene().attach(parent, static_cast<int>(slot), asset);
        if (result) {
            m_selected = parent;
            finish({}, SpacesScene::tr("Decoration attached. Moving or turning the desk moves its contents."));
            return;
        }
        error = result.error();
    }
    finish(std::unexpected(error), {});
}

QVariantMap SpaceEditSession::roomDraftGrid() const { return m_canvas.roomGrid(m_roomDraft); }

QVariantList SpaceEditSession::roomDraft() const {
    QVariantList result;
    for (auto cell : m_roomDraft) {
        const auto point = m_canvas.viewProject({cell.x * kSubcells, cell.y * kSubcells, 0});
        result.push_back(QPointF(point.x, point.y));
    }
    return result;
}

int SpaceEditSession::selectedRoom() const { return m_selectedRoom; }

bool SpaceEditSession::selectedRoomGlobal() const {
    const auto* room = scene().room(m_selectedRoom);
    return room && room->global;
}

QString SpaceEditSession::roomName() const { return m_roomName; }

void SpaceEditSession::setRoomName(const QString& name) {
    if (!roomsWritable())
        return;
    if (m_busy || m_roomName == name)
        return;
    m_roomName = name.left(128);
    notifyRoomFormState();
}

bool SpaceEditSession::roomVoice() const { return m_roomVoice; }

void SpaceEditSession::setRoomVoice(bool voice) {
    if (!roomsWritable())
        return;
    if (m_busy || m_roomVoice == voice)
        return;
    m_roomVoice = voice;
    notifyRoomFormState();
}

int SpaceEditSession::roomSubrooms() const { return m_roomSubrooms; }

void SpaceEditSession::setRoomSubrooms(int rule) {
    if (!roomsWritable())
        return;
    if (m_busy || rule < 0 || rule > 2 || m_roomSubrooms == rule)
        return;
    m_roomSubrooms = rule;
    notifyRoomFormState();
}

void SpaceEditSession::selectRoom(int id) {
    const bool hadPreview = m_roomAppearancePreview.has_value();
    const int previous = m_selectedRoom;
    m_roomAppearancePreview.reset();
    if (m_tool == Tool::DrawRoom) {
        m_roomDraft.clear();
        m_draftRoom = 0;
        m_tool = Tool::SelectRoom;
    }
    m_selectedRoom = scene().room(id) ? id : 0;
    resetRoomEditor();
    if (hadPreview || previous != m_selectedRoom)
        emit roomOverlaysChanged();
    emit changed();
    emit roomEditorChanged();
    emit editorChanged();
}

void SpaceEditSession::finishRoom(const QString& name) {
    if (!roomsWritable())
        return;
    if (m_busy)
        return;
    const auto finalName = name.trimmed().isEmpty() ? m_roomName.trimmed() : name.trimmed();
    const auto result =
        edit_room(scene(),
                  m_draftRoom,
                  {finalName.toStdString(), m_roomVoice, m_roomColor.rgb() & 0xffffff, m_roomFillOpacity},
                  RoomOutline{m_canvas.viewedFloor(), m_roomDraft},
                  m_authoritative ? m_authoritative->rooms() : std::span<const Room>{});
    if (!result) {
        finish(std::unexpected(result.error()), {});
        return;
    }
    m_selectedRoom = *result;
    m_roomDraft.clear();
    m_draftRoom = 0;
    m_tool = Tool::SelectRoom;
    resetRoomEditor();
    emit routeInvalidated();
    if (editorWritable())
        m_editor.record(scene());
    refreshUnsavedChanges();
    m_status = SpacesScene::tr("Room created. Set its rules in the Rooms panel.");
    if (m_resize)
        resizedScene();
    emit roomOverlaysChanged();
    emit changed();
    emit editorChanged();
    emit roomEditorChanged();
    emit statusChanged();
    emit textChanged();
    emit monitorBindingsChanged(true);
}

void SpaceEditSession::beginRoom() {
    const bool hadPreview = m_roomAppearancePreview.has_value();
    const bool hadSelection = m_selectedRoom != 0;
    m_roomAppearancePreview.reset();
    if (!roomsWritable())
        return;
    if (m_busy)
        return;
    m_draftRoom = 0;
    m_selectedRoom = 0;
    m_roomDraft.clear();
    m_tool = Tool::DrawRoom;
    resetRoomEditor();
    m_status = SpacesScene::tr("Click grid corners to draw a new room.");
    if (hadPreview || hadSelection)
        emit roomOverlaysChanged();
    emit changed();
    emit roomEditorChanged();
    emit editorChanged();
    emit statusChanged();
}

void SpaceEditSession::redrawRoom() {
    const bool hadPreview = m_roomAppearancePreview.has_value();
    m_roomAppearancePreview.reset();
    if (!roomsWritable())
        return;
    if (m_busy || !scene().room(m_selectedRoom) || selectedRoomGlobal())
        return;
    m_draftRoom = m_selectedRoom;
    m_roomDraft.clear();
    m_tool = Tool::DrawRoom;
    resetRoomEditor();
    m_status = SpacesScene::tr("Draw the replacement polygon. The existing room stays until you finish.");
    if (hadPreview)
        emit roomOverlaysChanged();
    emit changed();
    emit roomEditorChanged();
    emit editorChanged();
    emit statusChanged();
}

void SpaceEditSession::cancelRoom() {
    const bool hadPreview = m_roomAppearancePreview.has_value();
    m_roomAppearancePreview.reset();
    m_roomDraft.clear();
    m_draftRoom = 0;
    m_tool = Tool::SelectRoom;
    resetRoomEditor();
    if (hadPreview)
        emit roomOverlaysChanged();
    emit changed();
    emit roomEditorChanged();
    emit editorChanged();
}

bool SpaceEditSession::updateRoom(const QString& name, bool voice, int subrooms) {
    if (!roomsWritable())
        return false;
    if (m_busy || subrooms < 0 || subrooms > 2)
        return false;
    const auto result = edit_room(scene(),
                                  m_selectedRoom,
                                  {name.trimmed().toStdString(),
                                   voice,
                                   m_roomColor.rgb() & 0xffffff,
                                   m_roomFillOpacity,
                                   static_cast<RuleValue>(subrooms)});
    if (!result) {
        finish(std::unexpected(result.error()), {});
        return false;
    }
    resetRoomEditor();
    emit routeInvalidated();
    if (editorWritable())
        m_editor.record(scene());
    refreshUnsavedChanges();
    m_status = SpacesScene::tr("Room rules updated. Voice belongs only to this room.");
    if (m_resize)
        resizedScene();
    emit roomOverlaysChanged();
    emit changed();
    emit editorChanged();
    emit roomEditorChanged();
    emit statusChanged();
    emit textChanged();
    emit monitorBindingsChanged(true);
    return true;
}

void SpaceEditSession::removeRoom() {
    if (!roomsWritable())
        return;
    if (m_busy)
        return;
    const auto result = scene().remove_room(m_selectedRoom);
    if (!result) {
        finish(result, {});
        return;
    }
    m_selectedRoom = 0;
    resetRoomEditor();
    emit routeInvalidated();
    if (editorWritable())
        m_editor.record(scene());
    refreshUnsavedChanges();
    m_status = SpacesScene::tr("Room removed; nested rooms remain with their enclosing room.");
    if (m_resize)
        resizedScene();
    emit roomOverlaysChanged();
    emit changed();
    emit editorChanged();
    emit roomEditorChanged();
    emit statusChanged();
    emit textChanged();
    emit monitorBindingsChanged(true);
}

int SpaceEditSession::pendingRoomDeletions() const {
    if (!m_authoritative || !m_liveScene)
        return 0;
    return static_cast<int>(
        std::ranges::count_if(m_authoritative->rooms(), [this](const auto& room) { return !scene().room(room.id); }));
}

void SpaceEditSession::saveRoom() {
    if (!roomsWritable() || !scene().room(m_selectedRoom) || m_tool == Tool::DrawRoom)
        return;
    if (m_live)
        emit roomSaveRequested(m_selectedRoom);
    else
        saveDocument();
}

void SpaceEditSession::saveRoomDeletions() {
    if (roomsWritable() && pendingRoomDeletions() > 0)
        emit roomSaveRequested(0);
}

driscord::spaces::DraftState
SpaceEditSession::reconcile(const SceneDocument& base, const SceneDocument& remote, int& savingRoom) {
    if (!m_editing || !m_liveScene || !m_authoritative)
        return DraftState::Inactive;
    const bool preserveForm = roomFormChanged() || m_tool == Tool::DrawRoom || m_roomAppearancePreview;
    const int floor = m_canvas.viewedFloor();
    if (floor && (m_resize || !m_roomDraft.empty() || m_editor.stroking()) &&
        std::ranges::find(remote.floors, floor, &FloorDocument::level) == remote.floors.end())
        return DraftState::Conflict;
    m_rotating = false;
    ++m_rotationRequest;
    DraftSelection selected{m_selected, m_selectedRoom, m_selectedWall, m_draftRoom, savingRoom, preserveForm};
    auto state = rebase_draft(m_editor, scene(), base, remote, selected, &*m_authoritative);
    if (state == DraftState::Conflict)
        return state;
    if (base.catalog != remote.catalog && remote.catalog) {
        if (!base.catalog || base.catalog->version != remote.catalog->version ||
            base.catalog->style != remote.catalog->style || remote.catalog->selected_pack.empty())
            m_validatedPacks.clear();
        if (!remote.catalog->selected_pack.empty())
            m_validatedPacks.insert(text(remote.catalog->selected_pack));
        emit resourcesChanged();
    }
    savingRoom = selected.saving_room;
    m_selected = scene().object(selected.object) ? selected.object : 0;
    m_selectedRoom = scene().room(selected.room) ? selected.room : 0;
    m_selectedWall = scene().wall(selected.wall) ? selected.wall : 0;
    m_draftRoom = selected.outline;
    if (m_roomAppearancePreview)
        m_roomAppearancePreview->room = m_selectedRoom;
    if (!scene().has_floor(m_canvas.viewedFloor()))
        m_canvas.setViewFloor(scene().avatar().floor);
    if (!preserveForm)
        resetRoomEditor();
    refreshUnsavedChanges();
    notifyLayout(true, false);
    return state;
}

void SpaceEditSession::resetRoomEditor() {
    if (const auto* room = scene().room(m_selectedRoom)) {
        m_roomName = text(room->name);
        m_roomColor = color(room->color);
        m_roomFillOpacity = room->fill_opacity;
        m_roomVoice = room->voice;
        m_roomSubrooms = static_cast<int>(room->allow_subrooms);
    } else {
        m_roomVoice = false;
        m_roomFillOpacity = 20;
        m_roomSubrooms = 0;
        m_roomName = SpacesScene::tr("Room %1").arg(scene().rooms().size() + 1);
        m_roomColor = color(room_colors[QRandomGenerator::global()->bounded(static_cast<quint32>(room_colors.size()))]);
    }
}

QColor SpaceEditSession::roomColor() const {
    return m_roomAppearancePreview && m_roomAppearancePreview->room == m_selectedRoom &&
                   m_roomAppearancePreview->tool == m_tool
               ? m_roomAppearancePreview->color
               : m_roomColor;
}

int SpaceEditSession::roomFillOpacity() const {
    return m_roomAppearancePreview && m_roomAppearancePreview->room == m_selectedRoom &&
                   m_roomAppearancePreview->tool == m_tool
               ? m_roomAppearancePreview->opacity
               : m_roomFillOpacity;
}

void SpaceEditSession::previewRoomAppearance(const QColor& value, int opacity) {
    if (!roomsWritable() || !value.isValid() || opacity < 0 || opacity > 100)
        return;
    const auto rgb = QColor::fromRgb(value.rgb() & 0xffffff);
    if (m_roomAppearancePreview && m_roomAppearancePreview->room == m_selectedRoom &&
        m_roomAppearancePreview->tool == m_tool && m_roomAppearancePreview->color == rgb &&
        m_roomAppearancePreview->opacity == opacity)
        return;
    m_roomAppearancePreview = RoomAppearancePreview{m_selectedRoom, m_tool, rgb, opacity};
    emit roomEditorChanged();
    emit roomAppearanceChanged(m_selectedRoom);
}

void SpaceEditSession::clearRoomAppearancePreview() {
    if (!m_roomAppearancePreview)
        return;
    const int room = m_roomAppearancePreview->room;
    m_roomAppearancePreview.reset();
    emit roomEditorChanged();
    emit roomAppearanceChanged(room);
}

QVariantMap SpaceEditSession::roomAppearance(int roomId) const {
    const auto* room = scene().room(roomId);
    if (!room)
        return {{"color", QColor(Qt::transparent)}, {"opacity", 0}};
    const bool preview = m_roomAppearancePreview && m_roomAppearancePreview->room == roomId &&
                         m_roomAppearancePreview->tool == m_tool && m_tool != Tool::DrawRoom;
    return {{"color", preview ? m_roomAppearancePreview->color : color(room->color)},
            {"opacity", preview ? m_roomAppearancePreview->opacity : room->fill_opacity}};
}

void SpaceEditSession::setRoomFillOpacity(int opacity) { setRoomAppearance(m_roomColor, opacity); }

QVariantList SpaceEditSession::roomColors() const {
    QVariantList result;
    for (auto rgb : room_colors) result.push_back(color(rgb));
    return result;
}

void SpaceEditSession::setRoomColor(const QColor& value) { setRoomAppearance(value, m_roomFillOpacity); }

void SpaceEditSession::setRoomAppearance(const QColor& value, int opacity) {
    if (!roomsWritable() || m_busy || !value.isValid() || opacity < 0 || opacity > 100)
        return;
    const QColor opaque = QColor::fromRgb(value.rgb() & 0xffffff);
    m_roomAppearancePreview.reset();
    if (opaque == m_roomColor && opacity == m_roomFillOpacity)
        return;
    if (m_tool != Tool::DrawRoom)
        if (const auto* original = scene().room(m_selectedRoom)) {
            auto room = *original;
            room.color = opaque.rgb() & 0xffffff;
            room.fill_opacity = opacity;
            const auto result = scene().update_room(std::move(room));
            if (!result) {
                finish(result, {});
                return;
            }
        }
    m_roomColor = opaque;
    m_roomFillOpacity = opacity;
    m_editor.record(scene());
    refreshUnsavedChanges();
    emit roomEditorChanged();
    emit editorChanged();
    emit roomAppearanceChanged(m_selectedRoom);
}

void SpaceEditSession::undoRoomVertex() {
    if (!roomsWritable())
        return;
    if (m_busy || m_tool != Tool::DrawRoom || m_roomDraft.empty())
        return;
    m_roomDraft.pop_back();
    m_status = SpacesScene::tr("%1 corners - Save or Cancel in the room form.").arg(m_roomDraft.size());
    emit changed();
    emit editorChanged();
    emit statusChanged();
}

void SpaceEditSession::resizeGround(int width, int height) {
    if (!writable())
        return;
    if (m_busy)
        return;
    finish(scene().resize_floor_bounds(m_canvas.viewedFloor(),
                                       {scene().origin(m_canvas.viewedFloor()), width, height},
                                       m_fillNewGround),
           SpacesScene::tr("Ground dimensions updated."));
}

int SpaceEditSession::mapWidth() const { return scene().width(m_canvas.viewedFloor()); }

int SpaceEditSession::mapHeight() const { return scene().height(m_canvas.viewedFloor()); }

int SpaceEditSession::mapLeft() const { return m_resize ? (*m_resize)[0] : scene().origin(m_canvas.viewedFloor()).x; }

int SpaceEditSession::mapTop() const { return m_resize ? (*m_resize)[1] : scene().origin(m_canvas.viewedFloor()).y; }

int SpaceEditSession::mapRight() const {
    return m_resize ? (*m_resize)[2] : scene().origin(m_canvas.viewedFloor()).x + scene().width(m_canvas.viewedFloor());
}

int SpaceEditSession::mapBottom() const {
    return m_resize ? (*m_resize)[3]
                    : scene().origin(m_canvas.viewedFloor()).y + scene().height(m_canvas.viewedFloor());
}

bool SpaceEditSession::boundsPending() const { return m_resize.has_value(); }

bool SpaceEditSession::boundsValid() const { return m_resize && m_resizeError.isEmpty(); }

bool SpaceEditSession::fillNewGround() const { return m_fillNewGround; }

void SpaceEditSession::setFillNewGround(bool value) {
    if (m_fillNewGround == value)
        return;
    m_fillNewGround = value;
    if (m_resize)
        previewBounds(mapLeft(), mapTop(), mapRight(), mapBottom());
    else
        emit changed();
}

QString SpaceEditSession::boundsStatus() const {
    if (!m_resize)
        return SpacesScene::tr("%1 × %2 tiles - change any edge to preview.")
            .arg(scene().width(m_canvas.viewedFloor()))
            .arg(scene().height(m_canvas.viewedFloor()));
    const auto size = SpacesScene::tr("%1 × %2 tiles")
                          .arg(static_cast<qlonglong>(mapRight()) - mapLeft())
                          .arg(static_cast<qlonglong>(mapBottom()) - mapTop());
    return boundsValid() ? (m_fillNewGround
                                ? SpacesScene::tr("%1 - green adds ground, red removes it. Apply to confirm.")
                                : SpacesScene::tr("%1 - green adds empty area, red removes ground. Apply to confirm."))
                               .arg(size)
                         : size + QStringLiteral(" - ") + m_resizeError;
}

std::optional<FloorBounds> SpaceEditSession::proposedBounds() const {
    if (!m_resize)
        return std::nullopt;
    const auto [left, top, right, bottom] = *m_resize;
    return proposed_floor_bounds(scene(), m_canvas.viewedFloor(), left, top, right, bottom);
}

std::optional<Scene> SpaceEditSession::resizedScene() {
    const auto bounds = proposedBounds();
    if (!bounds) {
        m_resizeError = SpacesScene::tr("The floor edges must be in order and fit within the Space limits.");
        return std::nullopt;
    }
    auto candidate =
        resized_floor(scene(), m_canvas.viewedFloor(), *bounds, m_fillNewGround, m_avatars.occupiedCells());
    if (!candidate) {
        m_resizeError = candidate.error() == Error::Occupied
                            ? SpacesScene::tr("The resize would remove occupied ground.")
                            : SpacesScene::translatedMessage(error_text(candidate.error()));
        return std::nullopt;
    }
    m_resizeError.clear();
    return std::move(*candidate);
}

QVariantList SpaceEditSession::boundsPreview() const {
    return proposedBounds() ? polygon(mapLeft(), mapTop(), mapRight(), mapBottom(), 0, m_canvas.camera())
                            : QVariantList{};
}

QVariantList SpaceEditSession::boundsChanges() const {
    QVariantList result;
    const auto bounds = proposedBounds();
    if (!bounds)
        return result;
    for (const auto& [cell, elevation, added] : bounds_changes(scene(), m_canvas.viewedFloor(), *bounds)) {
        result.push_back(
            QVariantMap{{"added", added},
                        {"filled", !added || m_fillNewGround},
                        {"points", polygon(cell.x, cell.y, cell.x + 1, cell.y + 1, elevation, m_canvas.camera())}});
    }
    return result;
}

void SpaceEditSession::previewBounds(int left, int top, int right, int bottom) {
    if (!writable())
        return;
    if (m_busy)
        return;
    const auto floor = m_canvas.viewedFloor();
    const auto origin = scene().origin(floor);
    if (left == origin.x && top == origin.y && right == origin.x + scene().width(floor) &&
        bottom == origin.y + scene().height(floor)) {
        cancelBounds();
        return;
    }
    m_resize = std::array{left, top, right, bottom};
    resizedScene();
    m_status = SpacesScene::tr("Resize preview - Apply or Cancel before editing the map.");
    emit boundsPreviewChanged();
    notifyEditorState();
}

void SpaceEditSession::applyBounds() {
    if (!writable() || m_busy || !m_resize)
        return;
    auto candidate = resizedScene();
    if (!candidate) {
        emit boundsPreviewChanged();
        notifyEditorState();
        return;
    }
    scene() = std::move(*candidate);
    m_resize.reset();
    finish({}, SpacesScene::tr("Ground borders updated. Existing world positions are unchanged."));
}

void SpaceEditSession::cancelBounds() {
    m_resize.reset();
    m_resizeError.clear();
    emit boundsPreviewChanged();
    notifyEditorState();
}

void SpaceEditSession::setViewedFloor(int floor) {
    endStroke();
    if (m_busy || floor == m_canvas.viewedFloor() || !scene().has_floor(floor))
        return;
    m_canvas.setViewFloor(floor);
    m_selected = 0;
    m_selectedRoom = 0;
    m_roomDraft.clear();
    m_draftRoom = 0;
    m_resize.reset();
    if (m_tool == Tool::DrawRoom)
        m_tool = Tool::Teleport;
    emit floorViewChanged();
    emit changed();
    emit textChanged();
    emit editorChanged();
}

void SpaceEditSession::addFloor(int floor) {
    if (!writable() || boundsPending())
        return;
    auto result = scene().add_floor(floor);
    if (result)
        m_canvas.setViewFloor(floor);
    finish(result, SpacesScene::tr("Floor added. Click ground to teleport here."));
    if (result) {
        emit canvasFloorsChanged();
        emit monitorBindingsChanged(true);
    }
}

void SpaceEditSession::removeFloor() {
    if (!writable() || boundsPending())
        return;
    if (m_live && !m_canManageRooms && std::ranges::any_of(scene().rooms(), [this](const auto& room) {
            return !room.global && room.floor == m_canvas.viewedFloor();
        })) {
        m_status = SpacesScene::tr("Manage Space rooms is required to remove a floor containing rooms.");
        notifyStatusOnly();
        return;
    }
    auto result = scene().remove_floor(m_canvas.viewedFloor());
    if (result)
        m_canvas.setViewFloor(scene().avatar().floor);
    finish(result, SpacesScene::tr("Floor removed."));
    if (result) {
        emit canvasFloorsChanged();
        emit monitorBindingsChanged(true);
    }
}

QString SpaceEditSession::activeSpace() const { return text(scene().id()); }

QString SpaceEditSession::activeName() const {
    if (m_live)
        return m_liveName;
    return QStringList{SpacesScene::tr("Workshop"), SpacesScene::tr("Garden"), SpacesScene::tr("Quiet Space")}.at(
        m_active);
}

QString SpaceEditSession::status() const {
    return m_status.isNull() && !m_live
               ? SpacesScene::tr("Local editor - Save to keep changes. No shared presence or voice connection.")
               : m_status;
}

void SpaceEditSession::setLiveStatus(const QString& value, bool busy, bool saving) {
    if (m_status == value && m_busy == busy && m_saving == saving)
        return;
    m_status = value;
    m_busy = busy;
    m_saving = saving;
    emit statusChanged();
}

bool SpaceEditSession::saving() const { return m_saving; }
bool SpaceEditSession::busy() const { return m_busy || m_rotating; }
bool SpaceEditSession::rotating() const { return m_rotating; }

SpaceEditSession::Tool SpaceEditSession::tool() const { return m_tool; }

void SpaceEditSession::setTool(Tool tool) {
    endStroke();
    if (!(roomTool(tool) ? roomsWritable() : tool == Tool::Teleport ? editorWritable() : writable()))
        return;
    if (tool == Tool::InvalidTool || !QMetaEnum::fromType<Tool>().valueToKey(static_cast<int>(tool)) || m_tool == tool)
        return;
    const bool guides = brushTool() || m_tool == Tool::SetSpawn;
    if (const auto terrain = paintTerrain(tool)) {
        if (const auto catalog = scene().catalog(); catalog && !catalog->downloaded(*terrain)) {
            const auto found = std::ranges::find_if(catalog->ground, [&](const auto& entry) {
                return catalog->downloaded(entry.first);
            });
            if (found == catalog->ground.end())
                return;
            m_brushTerrain = static_cast<int>(found->first);
            tool = Tool::PaintCatalogMaterial;
        } else
            m_brushTerrain = static_cast<int>(*terrain);
    }
    if (tool != Tool::Teleport)
        emit stopMovementRequested();
    if (tool == Tool::DrawRoom) {
        beginRoom();
        return;
    }
    const bool leavingDrawRoom = m_tool == Tool::DrawRoom && tool != Tool::DrawRoom;
    if (leavingDrawRoom) {
        m_roomDraft.clear();
        m_draftRoom = 0;
        resetRoomEditor();
    }
    m_tool = tool;
    const bool guidesChanged = guides != (brushTool() || m_tool == Tool::SetSpawn);
    if (guidesChanged)
        notifyChanged();
    else if (m_roomAppearancePreview)
        emit roomOverlaysChanged();
    emit changed();
    if (leavingDrawRoom) {
        emit roomEditorChanged();
        emit editorChanged();
    }
}

void SpaceEditSession::finish(std::expected<void, Error> result, const QString& success) {
    if (!result) {
        m_status = SpacesScene::translatedMessage(error_text(result.error()));
        emit statusChanged();
        return;
    }
    if (m_editor.stroking() && wallStrokeTool())
        ++m_strokeChanges;
    emit routeInvalidated();
    if (editorWritable())
        m_editor.record(scene());
    if (m_editor.stroking())
        m_unsavedDocumentChanges = true;
    else
        refreshUnsavedChanges();
    m_status = success;
    if (m_resize)
        resizedScene();
    notifyChanged();
    notifyEditorState();
}

void SpaceEditSession::click(QPointF point) {
    if (m_live && !m_editing) {
        if (!m_liveScene || m_busy)
            return;
        const auto cell = m_canvas.tileAt(point);
        if (scene().active(cell))
            emit travelRequested(cell);
        return;
    }
    if (!(roomTool(m_tool) ? roomsWritable() : writable()))
        return;
    if (!std::isfinite(point.x()) || !std::isfinite(point.y())) {
        finish(std::unexpected(Error::Outside), {});
        return;
    }
    if (m_busy)
        return;
    if (boundsPending()) {
        m_status = SpacesScene::tr("Apply or cancel the resize preview before editing the map.");
        notifyStatusOnly();
        return;
    }
    if (wallTool()) {
        editWallAt(point);
        return;
    }
    if (m_tool == Tool::DrawRoom) {
        const auto vertexPoint = m_canvas.gridVertex(point);
        const double gx = vertexPoint.x(), gy = vertexPoint.y();
        if (!room_vertex_inside(scene(), m_canvas.viewedFloor(), {gx, gy})) {
            finish(std::unexpected(Error::Outside), {});
            return;
        }
        const Cell vertex{static_cast<int>(std::round(gx)), static_cast<int>(std::round(gy))};
        const auto corner = room_corner(m_roomDraft.size(),
                                        m_roomDraft.empty() ? Cell{} : m_roomDraft.front(),
                                        m_roomDraft.empty() ? Cell{} : m_roomDraft.back(),
                                        vertex);
        if (corner == CornerAction::Close) {
            m_status = SpacesScene::tr("Polygon outlined. Choose Save in the room form to finish.");
            notifyStatusOnly();
            return;
        }
        if (corner == CornerAction::Append)
            m_roomDraft.push_back(vertex);
        m_status = SpacesScene::tr("%1 corners - Save or Cancel in the room form.").arg(m_roomDraft.size());
        emit changed();
        emit editorChanged();
        emit statusChanged();
        return;
    }
    const auto cell = m_canvas.tileAt(point);
    if (m_tool == Tool::SetSpawn) {
        finish(edit_spawn(scene(), cell), SpacesScene::tr("Spawn updated. New visitors enter here."));
        return;
    }
    if (m_tool == Tool::SelectRoom) {
        selectRoom(scene().room_at(cell));
        return;
    }
    if (brushTool()) {
        beginStroke(point);
        endStroke();
        return;
    }
    if (m_tool == Tool::DeleteObject) {
        if (const int picked = m_canvas.objectAt(point); picked > 0)
            removeSelection(picked);
        return;
    }
    if (m_tool == Tool::Teleport || m_tool == Tool::SelectObject) {
        const int picked = m_canvas.objectAt(point);
        if (picked < 0) {
            m_status = SpacesScene::tr("You are here.");
            notifyStatusOnly();
            return;
        }
        if (picked != 0 || m_tool == Tool::SelectObject) {
            m_selected = picked;
            const bool statusUpdated = picked != 0;
            if (statusUpdated)
                m_status = selection();
            m_canvas.refreshObjectSelection();
            emit changed();
            emit textChanged();
            if (statusUpdated)
                emit statusChanged();
            return;
        }
        if (m_live) {
            if (scene().active(cell))
                emit travelRequested(cell);
            return;
        }
        emit travelRequested(cell);
        return;
    }
    const auto placement = std::ranges::find(kPlacementTools, m_tool, &std::pair<Tool, Asset>::first);
    if (m_tool == Tool::PlaceCatalogItem || placement != kPlacementTools.end()) {
        const auto asset = m_tool == Tool::PlaceCatalogItem ? static_cast<Asset>(m_placementAsset) : placement->second;
        const auto result = place_object(scene(), asset, cell, m_canvas.camera());
        if (result)
            m_selected = *result;
        finish(result ? std::expected<void, Error>{} : std::unexpected(result.error()),
               SpacesScene::tr("Object placed."));
        if (result && scene().has_screen(*result))
            emit monitorBindingsChanged(false);
        return;
    }
    if (m_tool == Tool::MoveObject)
        finish(scene().move(m_selected, cell), SpacesScene::tr("Object and its attachments moved."));
}

void SpaceEditSession::openSpace(const QString& id) {
    emit clearMovementRequested();
    if (m_live)
        return;
    const auto found = std::ranges::find_if(m_scenes, [&id](const Scene& scene) { return text(scene.id()) == id; });
    if (found == m_scenes.end())
        return;
    if (m_busy)
        return;
    m_resize.reset();
    m_active = static_cast<int>(found - m_scenes.begin());
    m_canvas.setViewFloor(scene().avatar().floor);
    m_selectedRoom = 0;
    m_draftRoom = 0;
    m_roomDraft.clear();
    m_selected = 0;
    m_tool = Tool::Teleport;
    resetRoomEditor();
    m_status = SpacesScene::tr("%1 - local scene. Use Save to keep your edits.").arg(activeName());
    m_editor.reset(scene());
    m_unsavedDocumentChanges = false;
    notifyLayout(true, true);
}

QString SpaceEditSession::documentPath() const { return m_documentPath; }

void SpaceEditSession::setDocumentPath(const QString& path) {
    if (m_busy || m_documentPath == path)
        return;
    m_documentPath = path;
    emit changed();
}

void SpaceEditSession::saveDocument() {
    endStroke();
    if (m_live) {
        if (editorWritable() && !m_saving && !boundsPending())
            emit saveRequested();
        return;
    }
    if (m_busy || m_documentPath.trimmed().isEmpty())
        return;
    if (boundsPending()) {
        m_status = SpacesScene::tr("Apply or cancel the resize preview before saving.");
        notifyStatusOnly();
        return;
    }
    m_busy = true;
    m_status = SpacesScene::tr("Saving…");
    notifyStatusOnly();
    const auto scenes = m_scenes;
    const auto path = m_documentPath;
    const QPointer<SpaceEditSession> guard(this);
    QThreadPool::globalInstance()->start([guard, scenes, path] {
        const auto result = spaces_documents::save(path, spaces_documents::encode(scenes));
        if (auto* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [guard, result] {
                    if (!guard)
                        return;
                    guard->m_busy = false;
                    guard->m_status = result ? SpacesScene::tr("Saved all Spaces.") : result.error();
                    guard->notifyStatusOnly();
                },
                Qt::QueuedConnection);
        }
    });
}

void SpaceEditSession::loadDocument() {
    if (m_live) {
        if (!m_busy && !m_saving)
            emit reloadRequested();
        return;
    }
    if (m_busy || m_documentPath.trimmed().isEmpty())
        return;
    emit clearMovementRequested();
    m_busy = true;
    m_status = SpacesScene::tr("Loading…");
    notifyStatusOnly();
    const auto path = m_documentPath;
    const QPointer<SpaceEditSession> guard(this);
    QThreadPool::globalInstance()->start([guard, path] {
        auto result = spaces_documents::load(path);
        if (auto* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [guard, result = std::move(result)]() mutable {
                    if (!guard)
                        return;
                    guard->m_busy = false;
                    if (result) {
                        guard->m_scenes = std::move(*result);
                        guard->m_editor.reset(guard->scene());
                        guard->m_unsavedDocumentChanges = false;
                        guard->m_canvas.setViewFloor(guard->scene().avatar().floor);
                        guard->m_resize.reset();
                        guard->m_selected = 0;
                        guard->m_selectedRoom = 0;
                        guard->m_draftRoom = 0;
                        guard->m_roomDraft.clear();
                        guard->m_tool = Tool::Teleport;
                        guard->resetRoomEditor();
                        guard->m_status = SpacesScene::tr("Loaded all Spaces.");
                        guard->notifyLayout(true, true);
                    } else {
                        guard->m_status = result.error();
                        guard->notifyStatusOnly();
                    }
                },
                Qt::QueuedConnection);
        }
    });
}

bool SpaceEditSession::editing() const { return m_editing; }

bool SpaceEditSession::canEdit() const { return m_canEdit; }

bool SpaceEditSession::roomFormChanged() const {
    const auto* room = scene().room(m_selectedRoom);
    return room && (m_roomName != text(room->name) || m_roomVoice != room->voice ||
                    m_roomSubrooms != static_cast<int>(room->allow_subrooms) ||
                    (m_roomColor.rgb() & 0xffffff) != room->color || m_roomFillOpacity != room->fill_opacity);
}

void SpaceEditSession::refreshUnsavedChanges() {
    if (!m_editing || !m_authoritative || !m_liveScene) {
        m_unsavedDocumentChanges = false;
        return;
    }
    auto draft = m_liveScene->document();
    const auto saved = m_authoritative->document();
    draft.avatar = saved.avatar;
    m_unsavedDocumentChanges = draft != saved;
}

bool SpaceEditSession::unsavedChanges() const {
    if (!m_editing || !m_authoritative || !m_liveScene)
        return false;
    if (m_resize || !m_roomDraft.empty() || roomFormChanged())
        return true;
    return m_unsavedDocumentChanges;
}

bool SpaceEditSession::writable() const {
    return !m_busy && !m_rotating && (!m_live || (m_editing && !m_roomEditing && m_canEdit));
}

bool SpaceEditSession::roomsWritable() const {
    return !m_busy && !m_rotating && (!m_live || (m_editing && m_canManageRooms));
}

bool SpaceEditSession::editorWritable() const { return writable() || roomsWritable(); }

bool SpaceEditSession::roomEditing() const { return m_roomEditing; }

bool SpaceEditSession::canManageRooms() const { return m_canManageRooms; }

void SpaceEditSession::startRoomEditing() {
    if (m_editing || (m_live && (!m_canManageRooms || m_busy || !m_liveScene)))
        return;
    SpaceCanvas::UpdateScope batch(m_canvas);
    m_roomEditing = true;
    if (m_live)
        setEditing(true);
    if (!m_live || m_editing) {
        setTool(Tool::SelectRoom);
        if (!scene().rooms().empty())
            selectRoom(scene().rooms().front().id);
    } else
        m_roomEditing = false;
}

void SpaceEditSession::configureLive(const QString& name, bool allowed, bool roomsAllowed) {
    m_saving = false;
    m_validatedPacks.clear();
    m_selectedPack.clear();
    m_requestedPack.clear();
    m_rotating = false;
    ++m_rotationRequest;
    m_roomAppearancePreview.reset();
    m_canvas.setViewFloor(0);
    m_live = true;
    m_liveName = name;
    m_canEdit = allowed;
    m_canManageRooms = roomsAllowed;
    m_roomEditing = false;
    m_editing = false;
    m_liveScene.reset();
    m_authoritative.reset();
    m_roomDraft.clear();
    m_draftRoom = 0;
    m_resize.reset();
    m_selectedRoom = 0;
    m_selected = 0;
    m_tool = Tool::Teleport;
    m_busy = true;
    m_unsavedDocumentChanges = false;
    m_status = SpacesScene::tr("Loading Space…");
    notifyLayout(true, true);
}

void SpaceEditSession::setLivePermissions(bool allowed, bool roomsAllowed) {
    if (m_canEdit == allowed && m_canManageRooms == roomsAllowed)
        return;
    SpaceCanvas::UpdateScope batch(m_canvas);
    m_canEdit = allowed;
    m_canManageRooms = roomsAllowed;
    if (m_editing && !(m_roomEditing ? roomsAllowed : allowed))
        setEditing(false);
    else
        emit changed();
}

void SpaceEditSession::setEditing(bool value) {
    endStroke();
    value = value && m_live && (m_roomEditing ? m_canManageRooms : m_canEdit) && m_liveScene.has_value() && !m_busy;
    if (value == m_editing && !(m_roomEditing && !value))
        return;
    m_rotating = false;
    ++m_rotationRequest;
    m_roomAppearancePreview.reset();
    m_editing = value;
    m_validatedPacks.clear();
    m_requestedPack.clear();
    if (!value)
        m_roomEditing = false;
    if (value)
        emit stopMovementRequested();
    m_tool = Tool::Teleport;
    m_roomDraft.clear();
    m_draftRoom = 0;
    m_resize.reset();
    m_selected = 0;
    m_selectedRoom = 0;
    if (!value && m_authoritative)
        m_liveScene = m_authoritative;
    if (!scene().has_floor(m_canvas.viewedFloor()))
        m_canvas.setViewFloor(scene().avatar().floor);
    resetRoomEditor();
    m_editor.reset(scene());
    refreshUnsavedChanges();
    notifyLayout(false, false);
    if (value && !m_roomEditing)
        downloadResourcePack();
}

void SpaceEditSession::discardEdits() {
    if ((!m_editing && !m_roomEditing) || m_busy || m_saving)
        return;
    setEditing(false);
    if (m_live)
        emit reloadRequested();
}

void SpaceEditSession::setLiveLayout(const driscord::spaces::SceneDocument& document) {
    m_rotating = false;
    ++m_rotationRequest;
    m_roomAppearancePreview.reset();
    m_avatars.clearMotion();
    auto restored = driscord::spaces::Scene::from_document(document);
    if (!restored) {
        setLiveStatus(SpacesScene::tr("Invalid Space layout."), false);
        return;
    }
    const bool initial = !m_liveScene;
    m_busy = false;
    m_authoritative = *restored;
    m_liveScene = std::move(*restored);
    if (initial || !scene().has_floor(m_canvas.viewedFloor()))
        m_canvas.setViewFloor(scene().avatar().floor);
    m_editing = false;
    m_roomEditing = false;
    m_tool = Tool::Teleport;
    m_roomDraft.clear();
    m_draftRoom = 0;
    m_resize.reset();
    m_selected = 0;
    m_selectedRoom = 0;
    resetRoomEditor();
    m_editor.reset(scene());
    m_unsavedDocumentChanges = false;
    notifyLayout(true, true);
}

void SpaceEditSession::clearLive() {
    m_saving = false;
    m_validatedPacks.clear();
    m_selectedPack.clear();
    m_requestedPack.clear();
    m_rotating = false;
    ++m_rotationRequest;
    m_roomAppearancePreview.reset();
    m_live = false;
    m_canEdit = false;
    m_canManageRooms = false;
    m_roomEditing = false;
    m_editing = false;
    m_liveScene.reset();
    m_authoritative.reset();
    m_roomDraft.clear();
    m_resize.reset();
    m_busy = false;
    m_canvas.setViewFloor(scene().avatar().floor);
    m_selected = m_selectedRoom = m_draftRoom = 0;
    m_editor.reset(scene());
    m_unsavedDocumentChanges = false;
    notifyLayout(true, true);
}

driscord::spaces::SceneDocument SpaceEditSession::document() const { return scene().document(); }

bool SpaceEditSession::live() const { return m_live; }

int SpaceEditSession::groundMaterial() const { return m_brushTerrain; }

void SpaceEditSession::setGroundMaterial(int material) {
    endStroke();
    if (!scene().has_terrain(static_cast<Terrain>(material)))
        return;
    if (const auto catalog = scene().catalog(); catalog && !catalog->downloaded(static_cast<Terrain>(material)))
        return;
    m_brushTerrain = material;
    notifyStateChanged();
}

int SpaceEditSession::brushSize() const { return m_brushSize; }

void SpaceEditSession::setBrushSize(int size) {
    endStroke();
    m_brushSize = std::clamp(size, 1, 8);
    notifyStateChanged();
}

int SpaceEditSession::groundLevel() const { return m_groundLevel; }

void SpaceEditSession::setGroundLevel(int level) {
    endStroke();
    m_groundLevel = std::clamp(level, -4, 4);
    notifyStateChanged();
}

bool SpaceEditSession::brushTouchesObjects() const { return m_brushTouchesObjects; }

void SpaceEditSession::setBrushTouchesObjects(bool touch) {
    endStroke();
    m_brushTouchesObjects = touch;
    notifyStateChanged();
}

bool SpaceEditSession::canEditStyles() const {
    const auto catalog = scene().catalog();
    return catalog && catalog->can_edit_styles();
}
QString SpaceEditSession::brushStyle() const { return QString::fromStdString(m_styleBrush.style); }
void SpaceEditSession::setBrushStyle(const QString& style) {
    if (!style.isEmpty() && !styles().contains(style))
        return;
    endStroke();
    m_styleBrush.style = style.toStdString();
    notifyStateChanged();
}
bool SpaceEditSession::styleFloor() const { return m_styleBrush.floor; }
void SpaceEditSession::setStyleFloor(bool value) {
    endStroke();
    m_styleBrush.floor = value;
    notifyStateChanged();
}
bool SpaceEditSession::styleWalls() const { return m_styleBrush.walls; }
void SpaceEditSession::setStyleWalls(bool value) {
    endStroke();
    m_styleBrush.walls = value;
    notifyStateChanged();
}
bool SpaceEditSession::styleObjects() const { return m_styleBrush.objects; }
void SpaceEditSession::setStyleObjects(bool value) {
    endStroke();
    m_styleBrush.objects = value;
    notifyStateChanged();
}
bool SpaceEditSession::brushTool() const {
    switch (m_tool) {
        case Tool::AddGround:
        case Tool::EraseGround:
        case Tool::RaiseGround:
        case Tool::LowerGround:
        case Tool::PaintStyle:
        case Tool::LevelGround:
        case Tool::PaintCatalogMaterial:
            return true;
        default:
            return paintTerrain(m_tool).has_value();
    }
}

bool SpaceEditSession::wallStrokeTool() const {
    return m_tool == Tool::DrawWalls || m_tool == Tool::EraseWalls || m_tool == Tool::PaintWalls;
}

bool SpaceEditSession::wallTool() const { return wallStrokeTool() || m_tool == Tool::MountWallObject; }

bool SpaceEditSession::strokeTool() const { return brushTool() || wallStrokeTool(); }

Brush SpaceEditSession::brush() const {
    Brush result{.terrain = paintTerrain(m_tool).value_or(static_cast<Terrain>(m_brushTerrain)),
                 .size = m_brushSize,
                 .elevation = m_groundLevel,
                 .touch_objects = m_brushTouchesObjects};
    switch (m_tool) {
        case Tool::AddGround:
            result.action = BrushAction::Add;
            break;
        case Tool::EraseGround:
            result.action = BrushAction::Remove;
            break;
        case Tool::RaiseGround:
            result.action = BrushAction::Raise;
            break;
        case Tool::LowerGround:
            result.action = BrushAction::Lower;
            break;
        case Tool::PaintStyle:
            result.action = BrushAction::Style;
            result.look = m_styleBrush;
            break;
        case Tool::LevelGround:
            result.action = BrushAction::Level;
            break;
        default:
            break;
    }
    return result;
}

bool SpaceEditSession::canUndo() const { return editorWritable() && !boundsPending() && m_editor.can_undo(); }

bool SpaceEditSession::canRedo() const { return editorWritable() && !boundsPending() && m_editor.can_redo(); }

void SpaceEditSession::restoredEdit() {
    m_selected = 0;
    if (!scene().room(m_selectedRoom))
        m_selectedRoom = 0;
    m_draftRoom = 0;
    m_roomDraft.clear();
    m_resize.reset();
    if (m_tool == Tool::DrawRoom)
        m_tool = Tool::SelectRoom;
    if (!scene().has_floor(m_canvas.viewedFloor()))
        m_canvas.setViewFloor(scene().avatar().floor);
    resetRoomEditor();
    refreshUnsavedChanges();
    notifyLayout(true, false);
}

void SpaceEditSession::undoEdit() {
    endStroke();
    if (!canUndo())
        return;
    const auto result = m_editor.undo(scene(), m_avatars.occupiedCells());
    if (result) {
        m_status = SpacesScene::tr("Edit undone.");
        restoredEdit();
    } else
        finish(result, {});
}

void SpaceEditSession::redoEdit() {
    endStroke();
    if (!canRedo())
        return;
    const auto result = m_editor.redo(scene(), m_avatars.occupiedCells());
    if (result) {
        m_status = SpacesScene::tr("Edit redone.");
        restoredEdit();
    } else
        finish(result, {});
}

void SpaceEditSession::beginStroke(QPointF point) {
    if (!writable() || boundsPending() || !strokeTool())
        return;
    m_strokeChanges = 0;
    m_editor.begin_stroke(scene(), brush());
    continueStroke(point);
}

void SpaceEditSession::continueStroke(QPointF point) {
    if (!writable() || !m_editor.stroking() || !std::isfinite(point.x()) || !std::isfinite(point.y()))
        return;
    if (wallStrokeTool()) {
        editWallAt(point);
        return;
    }
    const auto floor = m_canvas.viewedFloor();
    const auto originBefore = scene().origin(floor);
    const auto widthBefore = scene().width(floor), heightBefore = scene().height(floor);
    const auto result = m_editor.sample(scene(), m_canvas.tileAt(point), m_avatars.occupiedCells());
    if (!result) {
        m_status = SpacesScene::translatedMessage(error_text(result.error()));
        notifyStatusOnly();
        return;
    }
    m_strokeChanges += *result;
    m_status = SpacesScene::tr("Painting - release to finish one undoable stroke.");
    if (*result > 0) {
        m_unsavedDocumentChanges = true;
        notifyChanged();
        if (scene().origin(floor) != originBefore || scene().width(floor) != widthBefore ||
            scene().height(floor) != heightBefore) {
            emit changed();
            emit textChanged();
        }
        emit editorChanged();
    }
    emit statusChanged();
}

void SpaceEditSession::endStroke() {
    if (!m_editor.stroking())
        return;
    const auto floor = m_canvas.viewedFloor();
    const auto origin = scene().origin(floor);
    const auto width = scene().width(floor), height = scene().height(floor);
    m_editor.end_stroke(scene());
    refreshUnsavedChanges();
    emit strokeFinished();
    if (m_strokeChanges > 0)
        m_status = SpacesScene::tr("Stroke finished - Undo to revert.");
    if (scene().origin(floor) != origin || scene().width(floor) != width || scene().height(floor) != height) {
        notifyChanged();
        notifyEditorState();
    } else {
        emit editorChanged();
        emit statusChanged();
    }
}

QVariantList SpaceEditSession::floorExtension() const {
    QVariantList result;
    if (!brushTool() || !writable())
        return result;
    const auto action = brush().action;
    if (action != BrushAction::Paint && action != BrushAction::Add)
        return result;
    for (const auto cell : floor_extension_cells(scene(), m_canvas.viewedFloor()))
        result.append(QVariant::fromValue(polygon(cell.x, cell.y, cell.x + 1, cell.y + 1, 0, m_canvas.camera())));
    return result;
}

QVariantList SpaceEditSession::brushPreview(QPointF point) const {
    QVariantList result;
    if (!brushTool() || !writable() || boundsPending())
        return result;
    const auto action = brush().action;
    const bool extend = action == BrushAction::Paint || action == BrushAction::Add;
    for (const auto cell : brush_cells(scene(), m_canvas.tileAt(point), m_brushSize, extend)) {
        result.append(QVariant::fromValue(
            polygon(cell.x, cell.y, cell.x + 1, cell.y + 1, scene().elevation(cell), m_canvas.camera())));
    }
    return result;
}

QVariantList SpaceEditSession::rooms() const {
    QVariantList result;
    for (const auto& room : scene().rooms())
        if (room.global || room.floor == m_canvas.viewedFloor())
            result.push_back(QVariantMap{{"id", room.id},
                                         {"name", text(room.name)},
                                         {"global", room.global},
                                         {"parent", scene().parent_room(room.id)},
                                         {"voice", room.voice},
                                         {"color", color(room.color)}});
    return result;
}
