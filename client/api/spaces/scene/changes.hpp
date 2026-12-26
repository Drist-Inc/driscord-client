#pragma once
#include "api/spaces/scene/document.hpp"
#include <cstddef>
#include <utility>

namespace driscord::spaces {
    struct TileChange {
        Cell cell;
        Tile tile;
    };
    struct GridChange {
        int level;
        FloorBounds bounds;
        std::vector<Tile> tiles;
        bool inherited_bounds = false;
    };
    struct SettingsChange {
        std::string style;
        Cell spawn;
    };
    struct Changes {
        std::vector<TileChange> tiles;
        std::vector<GridChange> grids;
        std::vector<int> removed_floors;
        std::vector<Object> objects;
        std::vector<int> removed_objects;
        std::vector<Room> rooms;
        std::vector<int> removed_rooms;
        std::optional<SettingsChange> settings;
        std::vector<std::pair<int, std::size_t>> object_insertions, room_insertions, floor_insertions;
        std::vector<Wall> walls;
        std::vector<int> removed_walls;
        std::vector<std::pair<int, std::size_t>> wall_insertions;
        [[nodiscard]] bool empty() const;
    };
    [[nodiscard]] Changes difference(const SceneDocument& before, const SceneDocument& after);
    [[nodiscard]] std::expected<SceneDocument, Error> apply_changes(SceneDocument document, const Changes& changes);
} // namespace driscord::spaces
