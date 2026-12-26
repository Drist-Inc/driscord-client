#pragma once

#include "api/spaces/render/walls.hpp"
#include "api/spaces/scene/wall_rooms.hpp"
#include "spaces/SpaceCanvas.h"
#include <QPainterPath>
#include <functional>
#include <set>
#include <tuple>

class SpaceAvatars;

class SpaceWallRenderer : public QObject {
public:
    using LayoutSource = std::function<const driscord::spaces::Scene&()>;
    using ProjectionSource = std::function<driscord::spaces::render::SpaceProjection()>;
    using ReadinessSource = std::function<bool()>;
    using PanelCutoutSource = std::function<const space_view::PanelWallCutouts&()>;
    SpaceWallRenderer(LayoutSource layout,
                      ProjectionSource view,
                      ReadinessSource ready,
                      PanelCutoutSource panelCutouts,
                      const SpaceAvatars& avatars,
                      space_view::ArtworkCache& artwork);

    SpaceCanvas::WallMode wallMode() const { return m_wallMode; }
    void setWallMode(SpaceCanvas::WallMode mode) { m_wallMode = mode; }
    std::pair<int, int> hitWall(QPointF point) const;
    double wallObjectOpacity(int id) const;
    QVariantList wallSurfaces() const;
    std::span<const driscord::spaces::render::DepthSurface> depthSurfaces() const;
    RecordModel* wallModel(int floor, bool* inserted = nullptr);
    void updateWallModel(int floor, const std::function<QVariantMap(QVariantMap)>& decorate);
    void updateWallModels(const std::function<QVariantMap(QVariantMap)>& decorate);
    bool wallOccludes(QPointF point, double depth, int floor) const;
    int wallRenderRevision() const;
    bool refreshWallVisibility();
    void invalidateWalls();
    void clearWallArtwork();

private:
    const driscord::spaces::Scene& scene() const { return m_layout(); }
    void ensureWallVisibility() const;

    LayoutSource m_layout;
    ProjectionSource m_view;
    ReadinessSource m_ready;
    PanelCutoutSource m_panelCutouts;
    const SpaceAvatars& m_avatars;
    space_view::ArtworkCache& m_artwork;
    SpaceCanvas::WallMode m_wallMode = SpaceCanvas::WallMode::CutawayWalls;
    std::map<int, RecordModel*> m_wallModels;
    mutable std::map<QString, space_view::Raster> m_wallImageCache;
    mutable std::vector<space_view::Raster> m_visibleImages;
    mutable QVariantList m_wallRecords;
    mutable std::vector<driscord::spaces::render::DepthSurface> m_wallDepthSurfaces;
    mutable int m_wallRecordsRevision = -1;
    mutable driscord::spaces::render::WallCutaways m_cutaways;
    int m_wallRenderRevision = 0;
};
