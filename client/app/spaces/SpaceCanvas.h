#pragma once

#include "api/spaces/render/builtin.hpp"
#include "api/spaces/render/surfaces.hpp"
#include "api/spaces/scene/movement.hpp"
#include "data/RecordModel.h"
#include "spaces/SpaceViewSupport.h"
#include <QColor>
#include <QHash>
#include <QImage>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <tuple>

class SpaceAvatars;
class SpaceWallRenderer;

class SpaceCanvas : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SpaceCanvas)
    QML_UNCREATABLE("Owned by SpaceScene")
    Q_PROPERTY(WallMode wallMode READ wallMode WRITE setWallMode NOTIFY renderChanged)
    Q_PROPERTY(QVariantList wallSurfaces READ wallSurfaces NOTIFY wallRenderChanged)
    Q_PROPERTY(int wallRenderRevision READ wallRenderRevision NOTIFY wallRenderChanged)
    Q_PROPERTY(QVariantList shadowLayers READ shadowLayers NOTIFY shadowLayersChanged)
    Q_PROPERTY(int cameraOrientation READ cameraOrientation WRITE setCameraOrientation NOTIFY changed)
    Q_PROPERTY(QVariantList floorPositions READ floorPositions NOTIFY renderChanged)
    Q_PROPERTY(RecordModel* floorModel READ floorModel CONSTANT)
    Q_PROPERTY(int viewedFloor READ viewedFloor WRITE setViewedFloor NOTIFY changed)
    Q_PROPERTY(QVariantList floors READ floors NOTIFY changed)
    Q_PROPERTY(QVariantList tiles READ tiles NOTIFY renderChanged)
    Q_PROPERTY(QVariantList objects READ objects NOTIFY objectsChanged)
    Q_PROPERTY(QSizeF extent READ extent NOTIFY renderChanged)
    Q_PROPERTY(QPointF origin READ origin NOTIFY renderChanged)
    Q_PROPERTY(QSizeF tileSize READ tileSize CONSTANT)
    Q_PROPERTY(QSizeF spriteSize READ spriteSize CONSTANT)
    Q_PROPERTY(QPointF spritePivot READ spritePivot CONSTANT)
    Q_PROPERTY(QVariantList roomOutlines READ roomOutlines NOTIFY renderChanged)
public:
    QPointF spritePivot() const;
    QSizeF spriteSize() const;
    QSizeF tileSize() const;
    QVariantList floors() const;
    enum class WallMode
    {
        ShowAllWalls = 0,
        CutawayWalls = 1,
        ShowLowWalls = 2
    };
    Q_ENUM(WallMode)
    struct RoomTint {
        int room;
        QColor color;
        int opacity;
    };
    struct Options {
        bool ready;
        bool editing;
        bool showInactive;
        int selectedObject;
        int selectedRoom;
        std::optional<RoomTint> roomTint{};
        std::optional<std::array<int, 4>> bounds{};
    };

    using LayoutSource = std::function<const driscord::spaces::Scene&()>;
    using OptionsSource = std::function<Options()>;
    SpaceCanvas(LayoutSource layout, OptionsSource options, const SpaceAvatars& avatars);
    ~SpaceCanvas() override;

    class UpdateScope {
    public:
        explicit UpdateScope(SpaceCanvas& canvas);
        ~UpdateScope();
        UpdateScope(const UpdateScope&) = delete;
        UpdateScope& operator=(const UpdateScope&) = delete;

    private:
        SpaceCanvas& m_canvas;
    };

    driscord::spaces::render::SpaceProjection projection() const;
    void refreshGeometry();
    void refreshRoomOverlays();
    void notifyBoundsChanged();
    void refreshObjectSelection();
    void restoreWallPreference();
    void clearWallArtwork();
    void refreshWallVisibility();
    WallMode wallMode() const;
    void setWallMode(WallMode mode);
    int cameraOrientation() const { return m_cameraOrientation; }
    void setCameraOrientation(int orientation);
    int viewedFloor() const { return m_viewedFloor; }
    void setViewedFloor(int floor) { emit floorRequested(floor); }
    void setViewFloor(int floor) { m_viewedFloor = floor; }
    std::pair<int, int> wallAt(QPointF point) const;
    QVariantList shadowLayers() const;
    QVariantList tiles() const;
    QVariantList objects() const;
    QSizeF extent() const;
    QPointF origin() const;
    Q_INVOKABLE int monitorAt(QPointF point) const;
    int objectAt(QPointF point);
    Q_INVOKABLE RecordModel* tileModel(int floor);
    Q_INVOKABLE RecordModel* objectModel(int floor);
    RecordModel* floorModel();
    driscord::spaces::Cell tileAt(QPointF point) const;
    QVariantMap roomGrid(const std::vector<driscord::spaces::Cell>& vertices) const;
    QVariantList roomOutlines() const;
    QVariantList floorPositions() const;
    bool groundOccludes(QPointF point, double depth, int floor) const;
    Q_INVOKABLE int memberAt(QPointF point) const;
    Q_INVOKABLE QPointF gridVertex(QPointF point) const;
    Q_INVOKABLE QVariantList gridSegment(QPointF first, QPointF last) const;
    Q_INVOKABLE QPointF projectVertex(QPointF vertex) const;
    std::optional<driscord::spaces::Wall> nearestWallEdge(QPointF point) const;
    void updateTileModels();
    void updateWallModels();
    Q_INVOKABLE RecordModel* wallModel(int floor);
    Q_INVOKABLE double wallObjectOpacity(int id) const;
    Q_INVOKABLE bool wallOccludes(QPointF point, double depth, int floor) const;
    int wallRenderRevision() const;
    QVariantList wallSurfaces() const;
    double floorOffset(double floor) const;
    driscord::spaces::ScreenPoint groundTop(driscord::spaces::Cell cell) const;
    double cellDepth(driscord::spaces::Cell cell) const;
    double depthOrigin() const;
    driscord::spaces::ScreenPoint viewProject(driscord::spaces::Position position) const;
    driscord::spaces::Facing camera() const;

signals:
    void renderChanged();
    void shadowLayersChanged();
    void objectsChanged();
    void wallRenderChanged();
    void changed();
    void viewChanged();
    void cameraChanging();
    void floorRequested(int floor);

private:
    void updateFloorModel();
    void updateTileModel(int floor);
    void updateObjectModel(int floor);
    void updateWallModel(int floor);
    void updateObjectModels();
    void updateCutawayModels();
    void prefetchCatalogArtwork();
    const driscord::spaces::Scene& scene() const { return m_layout(); }
    Options options() const { return m_options(); }
    QPointF avatarPosition() const;
    double avatarDepth() const;
    driscord::spaces::AvatarFrame avatarFrame(driscord::spaces::Cell cell, std::int64_t user) const;
    QVariantList occupants() const;
    QVariantMap memberFrame(int id) const;
    struct TileRoomOverlay {
        std::optional<std::pair<long long, int>> tintOwner;
        QColor tint{Qt::transparent};
        QVariantList borders;
    };
    using TileRoomOverlays = std::map<std::tuple<int, int, int>, TileRoomOverlay>;
    TileRoomOverlays roomTileOverlays() const;
    QVariantMap terrainTileRecord(driscord::spaces::Cell cell, bool active, const TileRoomOverlay& overlay) const;
    const std::map<int, double>& floorOffsets() const;
    double floorPadding() const;
    double monitorTopPadding() const;
    driscord::spaces::ScreenPoint objectPosition(const driscord::spaces::DrawObject& object) const;
    void orderObjects(QVariantList& records, std::span<const driscord::spaces::render::BuiltinSprite> sprites) const;
    double renderedObjectDepth(const driscord::spaces::DrawObject& object) const;
    const driscord::spaces::render::SpaceDepth& geometryDepth() const;
    using GroupLayout = driscord::spaces::render::GroupLayout;
    const GroupLayout& tileGroups() const;
    double groupedObjectDepth(const driscord::spaces::DrawObject& object) const;
    QVariantMap withDepthMask(QVariantMap record, driscord::spaces::render::DepthKey key) const;
    QString depthMask(driscord::spaces::render::DepthKey key) const;
    bool panelHidesWallObject(const driscord::spaces::DrawObject& object, QPointF point, double depth) const;
    std::vector<driscord::spaces::DrawObject> objectsInDrawOrder() const;
    const QImage& cachedSprite(const QString& path) const;

    LayoutSource m_layout;
    OptionsSource m_options;
    const SpaceAvatars& m_avatars;
    bool m_persistWallMode = false;
    int m_cameraOrientation = 0;
    int m_viewedFloor = 0;
    mutable space_view::ArtworkCache m_artwork;
    std::weak_ptr<const driscord::spaces::Catalog> m_artworkCatalog;
    std::unique_ptr<SpaceWallRenderer> m_walls;
    mutable QString m_shadowKey;
    mutable QString m_pendingShadowKey;
    mutable quint64 m_shadowGeneration = 0;
    mutable QVariantList m_shadowLayers;
    mutable std::vector<space_view::Raster> m_shadowImages, m_cutoutImages;
    std::shared_ptr<std::atomic<bool>> m_prefetchCancel;
    int m_batchDepth = 0;
    bool m_pendingGeometryRefresh = false;
    bool m_pendingRoomOverlayRefresh = false;
    bool m_pendingWallVisibilityRefresh = false;
    std::map<int, RecordModel*> m_tileModels, m_objectModels;
    RecordModel* m_floorModel = nullptr;
    bool m_updatingRenderModels = false;
    mutable std::optional<QVariantList> m_objectRecords;
    mutable std::optional<driscord::spaces::render::SpaceDepth> m_geometryDepth;
    mutable std::optional<GroupLayout> m_tileGroups;
    mutable int m_depthWallRevision = -1;
    mutable std::map<driscord::spaces::render::DepthKey, space_view::Raster> m_depthMasks;
    mutable std::map<driscord::spaces::render::DepthKey, space_view::Raster> m_groundTopMasks;
    struct GroundMaskSources {
        space_view::Raster projected, top;
    };
    mutable QCache<std::pair<int, QByteArray>, GroundMaskSources> m_groundMaskSources{4 * 1024 * 1024};
    mutable std::map<driscord::spaces::render::DepthKey, space_view::Raster> m_maskedArtwork;
    mutable QHash<int, double> m_objectDepths;
    mutable space_view::PanelWallCutouts m_panelWallCutouts;
    mutable std::optional<std::map<int, double>> m_floorOffsets;
    mutable std::map<int, double> m_floorBottomPadding;
    mutable QHash<QString, QImage> m_sprites;
};
