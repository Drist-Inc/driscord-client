#pragma once

#include "api/spaces/render/depth.hpp"
#include "api/spaces/render/projection.hpp"
#include <functional>

namespace driscord::spaces::render {
    struct GroundHit {
        Cell cell;
        bool top;
        // Top coordinates are normalized, exposed sides repeat in texture pixels.
        ScreenPoint texture;
        std::pair<int, int> pixel(int width, int height) const;
    };

    ScreenPoint gridVertex(ScreenPoint point, Facing camera);
    std::vector<ScreenPoint> gridSegment(ScreenPoint first, ScreenPoint last);
    Cell wallStrokeTarget(const SpaceProjection&, Cell start, int axis, double screenX);
    int wallMountHeight(const SpaceProjection&, int wallId, int side, Asset, ScreenPoint);
    int catalogObjectAt(const SpaceProjection&,
                        const SpaceDepth&,
                        int floor,
                        ScreenPoint,
                        double avatarLayer = kEmptyDepth);
    std::optional<Cell> brushAt(const SpaceProjection&, ScreenPoint);
    std::optional<Cell> tileAt(const SpaceProjection&, ScreenPoint, bool showInactive);
    bool groundOccludes(const SpaceProjection&,
                        ScreenPoint,
                        int floor,
                        double layer,
                        const std::function<bool(const GroundHit&)>& opaque);
} // namespace driscord::spaces::render
