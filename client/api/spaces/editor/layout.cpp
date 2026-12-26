#include "api/spaces/editor/layout.hpp"
#include <algorithm>

namespace driscord::spaces {
    CornerAction room_corner(std::size_t count, Cell first, Cell last, Cell vertex) {
        if (count >= 3 && first == vertex)
            return CornerAction::Close;
        if (count >= 64 || (count && last == vertex))
            return CornerAction::Ignore;
        return CornerAction::Append;
    }

    bool room_vertex_inside(const Scene& scene, int floor, ScreenPoint vertex) {
        if (!scene.has_floor(floor))
            return false;
        const auto origin = scene.origin(floor);
        return vertex.x >= origin.x && vertex.y >= origin.y && vertex.x <= origin.x + scene.width(floor) &&
               vertex.y <= origin.y + scene.height(floor);
    }

    std::expected<int, Error> edit_room(Scene& scene,
                                        int id,
                                        RoomFields fields,
                                        std::optional<RoomOutline> outline,
                                        std::span<const Room> saved) {
        const auto* original = id ? scene.room(id) : nullptr;
        if (!original && (id || !outline))
            return std::unexpected(Error::MissingRoom);
        Room room = original ? *original : Room{};
        room.name = std::move(fields.name);
        room.voice = fields.voice;
        room.color = fields.color;
        room.fill_opacity = fields.opacity;
        if (fields.subrooms)
            room.allow_subrooms = *fields.subrooms;
        if (outline) {
            if (room.global)
                return std::unexpected(Error::RuleDenied);
            room.floor = outline->floor;
            room.polygon = std::move(outline->vertices);
        }
        if (!id)
            return scene.add_room(std::move(room), saved);
        const auto updated = scene.update_room(std::move(room));
        if (!updated)
            return std::unexpected(updated.error());
        return id;
    }

    std::optional<FloorBounds>
    proposed_floor_bounds(const Scene& scene, int floor, int left, int top, int right, int bottom) {
        if (!scene.has_floor(floor))
            return std::nullopt;
        const auto bounds = FloorBounds::from_edges(left, top, right, bottom);
        if (!bounds)
            return std::nullopt;
        // The preview draws the union of both rectangles, including any gap between them.
        const auto origin = scene.origin(floor);
        const auto union_width = static_cast<std::int64_t>(std::max(right, origin.x + scene.width(floor))) -
                                 static_cast<std::int64_t>(std::min(left, origin.x));
        const auto union_height = static_cast<std::int64_t>(std::max(bottom, origin.y + scene.height(floor))) -
                                  static_cast<std::int64_t>(std::min(top, origin.y));
        if (union_width > 2 * kMaxExtent || union_height > 2 * kMaxExtent)
            return std::nullopt;
        return bounds;
    }

    std::vector<BoundsChange> bounds_changes(const Scene& scene, int floor, FloorBounds bounds) {
        std::vector<BoundsChange> changes;
        if (!scene.has_floor(floor) || !bounds.valid())
            return changes;
        const FloorBounds old{scene.origin(floor), scene.width(floor), scene.height(floor)};
        // Visit only the two rectangles, even if a floor moves far from its previous origin.
        const auto difference = [&](FloorBounds area, FloorBounds exclude, bool added) {
            const auto [start, width, height] = area;
            const auto [other, w, h] = exclude;
            for (int y = start.y; y < start.y + height; ++y) {
                for (int x = start.x; x < start.x + width; ++x) {
                    if (x >= other.x && x < other.x + w && y >= other.y && y < other.y + h)
                        continue;
                    const Cell cell{x, y, floor};
                    if (added || scene.active(cell))
                        changes.push_back({cell, added ? 0 : scene.elevation(cell), added});
                }
            }
        };
        difference(bounds, old, true);
        difference(old, bounds, false);
        return changes;
    }

    std::expected<Scene, Error>
    resized_floor(const Scene& scene, int floor, FloorBounds bounds, bool fill, std::span<const Cell> occupied) {
        auto candidate = scene;
        if (const auto result = candidate.resize_floor_bounds(floor, bounds, fill); !result)
            return std::unexpected(result.error());
        if (std::ranges::any_of(occupied, [&](Cell cell) { return !candidate.free_cell(cell); }))
            return std::unexpected(Error::Occupied);
        return candidate;
    }
} // namespace driscord::spaces
