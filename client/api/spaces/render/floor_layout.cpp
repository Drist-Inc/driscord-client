#include "api/spaces/render/floor_layout.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace driscord::spaces {
    bool show_ground_cell(const Scene& scene, Cell cell, bool show_inactive) {
        if (scene.active(cell))
            return true;
        if (!show_inactive)
            return false;
        constexpr int full_grid_budget = 4096;
        if (scene.width(cell.floor) * scene.height(cell.floor) <= full_grid_budget)
            return true;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (scene.active({cell.x + dx, cell.y + dy, cell.floor}))
                    return true;
        return false;
    }

    std::map<int, double> floor_offsets(const Scene& scene, Facing camera, bool show_inactive) {
        const auto view_project = [camera](Position p) { return project(p, camera); };
        std::map<int, std::pair<double, double>> spans;
        for (int floor : scene.floors()) {
            double low = std::numeric_limits<double>::infinity(), high = -low;
            const auto origin = scene.origin(floor);
            for (int y = origin.y; y < origin.y + scene.height(floor); ++y)
                for (int x = origin.x; x < origin.x + scene.width(floor); ++x) {
                    const Cell cell{x, y, floor};
                    if (!show_ground_cell(scene, cell, show_inactive))
                        continue;
                    const auto center = view_project({x * kSubcells + kSubcells / 2,
                                                      y * kSubcells + kSubcells / 2,
                                                      scene.elevation(cell) * kHeightStep});
                    low = std::min(low, center.y - kTileHeight / 2.0 - 96);
                    high =
                        std::max(high,
                                 center.y + kTileHeight / 2.0 +
                                     scene.terrain_appearance(scene.terrain(cell)).thickness * kTileHeight / kSubcells);
                }
            for (const auto& object : scene.objects()) {
                const auto* ground = std::get_if<GroundPlacement>(&object.placement);
                if (!ground || ground->cell.floor != floor)
                    continue;
                if (const auto geometry = scene.monitor_geometry(object.id, camera))
                    for (const auto point : geometry->corners) {
                        const double y = point.y + floor * kFloorHeight * kTileHeight / kSubcells;
                        low = std::min(low, y - 8);
                        high = std::max(high, y + 8);
                    }
            }
            if (!std::isfinite(low)) {
                const auto center = view_project({(origin.x * 2 + scene.width(floor)) * kSubcells / 2,
                                                  (origin.y * 2 + scene.height(floor)) * kSubcells / 2,
                                                  0});
                low = center.y - 96;
                high = center.y + kTileHeight / 2.0;
            }
            spans.emplace(floor, std::pair{low, high});
        }
        std::map<int, double> offsets;
        double offset = 0;
        for (auto it = spans.begin(); it != spans.end(); ++it) {
            if (it != spans.begin()) {
                const auto lower = std::prev(it);
                offset += std::max<double>((it->first - lower->first) * kFloorHeight * kTileHeight / kSubcells,
                                           it->second.second - lower->second.first + 32);
            }
            offsets.emplace(it->first, offset);
        }
        const auto base = offsets.at(0);
        for (auto& [floor, value] : offsets) value -= base;
        return offsets;
    }
} // namespace driscord::spaces
