#pragma once

#include "api/spaces/render/depth.hpp"
#include "api/spaces/render/pixels.hpp"
#include "api/spaces/render/projection.hpp"
#include "api/spaces/scene/catalog.hpp"

namespace driscord::spaces::render {
    struct GroupLayout {
        std::map<int, TileGroupOrder> floors;
        std::map<int, GridRect> objects;
    };
    GroupLayout tileGroups(const Scene&, Facing);
    double groupedObjectDepth(const SpaceProjection&, const GroupLayout&, const DrawObject&);
    bool groupConflict(const Scene&, Facing, const GroupLayout&, const SpaceDepth&, DepthKey, DepthKey);
    void addSceneSurfaces(SpaceDepth&,
                          const SpaceProjection&,
                          const GroupLayout&,
                          const ImageSource&,
                          const std::function<bool(int)>& opaque);
    Bounds objectBounds(const SpaceProjection&, const DrawObject&, const CatalogView&, int scale);
    int groundIndex(const Scene&, Cell);
} // namespace driscord::spaces::render
