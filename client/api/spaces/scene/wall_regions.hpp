#pragma once

#include "api/spaces/scene/document.hpp"

namespace driscord::spaces {
    enum class WallRegionKind
    {
        Chamber,
        Corridor
    };
    struct WallRegion {
        int id;
        WallRegionKind kind;
        std::vector<Cell> cells;
    };
    struct WallRegionPortal {
        std::array<int, 2> regions;
        std::vector<GridEdge> edges;
    };
    struct WallRegionGrid {
        Cell origin;
        int width, height;
        std::span<const int> enclosures;
        std::span<const GridEdge> barriers;
    };
    struct WallRegionResult {
        std::vector<int> labels;
        std::vector<WallRegion> regions;
        std::vector<WallRegionPortal> portals;
    };

    [[nodiscard]] WallRegionResult segment_wall_regions(const WallRegionGrid& grid);
} // namespace driscord::spaces
