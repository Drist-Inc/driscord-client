#include "api/spaces/scene/coordinates.hpp"
#include <cmath>
#include <iostream>

namespace driscord::spaces {
    Position rotated(Position position, Facing facing) {
        switch (facing) {
            case Facing::NorthEast:
                return position;
            case Facing::SouthEast:
                return {-position.y, position.x, position.z};
            case Facing::SouthWest:
                return {-position.x, -position.y, position.z};
            case Facing::NorthWest:
                return {position.y, -position.x, position.z};
        }
        std::cerr << "Invalid Space facing: " << static_cast<int>(facing) << '\n';
        return position;
    }

    Cell GroundTransform::cell(Cell offset) const {
        if (mirror_x_sum)
            offset.x = *mirror_x_sum - offset.x;
        const auto delta = rotated({offset.x, offset.y, 0}, placement.facing);
        return {placement.cell.x + delta.x, placement.cell.y + delta.y, placement.cell.floor};
    }

    ScreenPoint project(Position position, Facing camera) {
        position = rotated(position, camera);
        return {static_cast<double>(position.x - position.y) * kTileWidth / (2 * kSubcells),
                static_cast<double>(position.x + position.y - 2 * position.z) * kTileHeight / (2 * kSubcells)};
    }

    Cell ground_cell(ScreenPoint point, Facing camera) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || std::abs(point.x) > 1000000 ||
            std::abs(point.y) > 1000000)
            return {-1, -1};
        const double x = point.x / kTileWidth + point.y / kTileHeight;
        const double y = point.y / kTileHeight - point.x / kTileWidth;
        const auto ex = rotated({1, 0, 0}, camera), ey = rotated({0, 1, 0}, camera);
        return {static_cast<int>(std::floor(x * ex.x + y * ex.y)), static_cast<int>(std::floor(x * ey.x + y * ey.y))};
    }

    Cell viewed_cell(Cell cell, Facing camera) {
        const auto center = rotated({cell.x * 2 + 1, cell.y * 2 + 1, 0}, camera);
        return {(center.x - 1) / 2, (center.y - 1) / 2, cell.floor};
    }
} // namespace driscord::spaces
