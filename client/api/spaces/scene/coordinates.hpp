#pragma once

#include "api/spaces/scene/document.hpp"

namespace driscord::spaces {
    struct GroundTransform {
        GroundPlacement placement;
        std::optional<int> mirror_x_sum;

        [[nodiscard]] Cell cell(Cell offset) const;
    };

    [[nodiscard]] Position rotated(Position position, Facing facing);
    [[nodiscard]] ScreenPoint project(Position position, Facing camera = Facing::NorthEast);
    [[nodiscard]] Cell ground_cell(ScreenPoint point, Facing camera = Facing::NorthEast);
    [[nodiscard]] Cell viewed_cell(Cell cell, Facing camera);
} // namespace driscord::spaces
