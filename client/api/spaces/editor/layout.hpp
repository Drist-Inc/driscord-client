#pragma once

#include "api/spaces/scene/scene.hpp"

namespace driscord::spaces {
    enum class CornerAction
    {
        Append,
        Close,
        Ignore
    };
    [[nodiscard]] CornerAction room_corner(std::size_t count, Cell first, Cell last, Cell vertex);
    [[nodiscard]] bool room_vertex_inside(const Scene&, int floor, ScreenPoint vertex);

    struct RoomFields {
        std::string name;
        bool voice;
        std::uint32_t color;
        int opacity;
        std::optional<RuleValue> subrooms = {};
    };
    struct RoomOutline {
        int floor;
        std::vector<Cell> vertices;
    };
    // A missing outline updates properties only. A zero id creates a new room.
    [[nodiscard]] std::expected<int, Error>
    edit_room(Scene&, int id, RoomFields, std::optional<RoomOutline> outline = {}, std::span<const Room> saved = {});

    struct BoundsChange {
        Cell cell;
        int elevation;
        bool added;
    };
    [[nodiscard]] std::optional<FloorBounds>
    proposed_floor_bounds(const Scene&, int floor, int left, int top, int right, int bottom);
    [[nodiscard]] std::vector<BoundsChange> bounds_changes(const Scene&, int floor, FloorBounds);
    [[nodiscard]] std::expected<Scene, Error>
    resized_floor(const Scene&, int floor, FloorBounds, bool fill, std::span<const Cell> occupied);
} // namespace driscord::spaces
