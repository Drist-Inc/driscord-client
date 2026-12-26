#include "api/spaces/session/wire_changes.hpp"
#include "api/spaces/session/wire_document.hpp"
#include <algorithm>
#include <set>
#include <tuple>

namespace driscord::spaces {
    handlers::SpaceChanges encode_changes(const Changes& changes) {
        SceneDocument partial{};
        partial.objects = changes.objects;
        partial.rooms = changes.rooms;
        partial.walls = changes.walls;
        for (const auto& grid : changes.grids) partial.floors.push_back({grid.level, grid.tiles, grid.bounds});
        auto wire = encode_document(partial);
        handlers::SpaceChanges result{};
        result.objects = std::move(wire.objects);
        result.rooms = std::move(wire.rooms);
        result.walls = wire.walls.value_or(std::vector<handlers::SpaceWall>{});
        result.removed_walls.assign(changes.removed_walls.begin(), changes.removed_walls.end());
        result.grids = wire.floors.value_or(std::vector<handlers::SpaceFloor>{});
        for (const auto& tile : changes.tiles)
            result.tiles.push_back(
                {.cell = {tile.cell.x, tile.cell.y},
                 .floor = tile.cell.floor,
                 .tile = {.style = tile.tile.style.empty() ? std::nullopt : std::optional{tile.tile.style},
                          .terrain = static_cast<int>(tile.tile.terrain),
                          .active = tile.tile.active,
                          .elevation = tile.tile.elevation}});
        result.removed_floors.assign(changes.removed_floors.begin(), changes.removed_floors.end());
        result.removed_objects.assign(changes.removed_objects.begin(), changes.removed_objects.end());
        result.removed_rooms.assign(changes.removed_rooms.begin(), changes.removed_rooms.end());
        if (changes.settings)
            result.settings =
                handlers::SpaceSettingsChange{.style = changes.settings->style,
                                              .spawn = {changes.settings->spawn.x, changes.settings->spawn.y},
                                              .spawn_floor = changes.settings->spawn.floor};
        return result;
    }
    namespace {
        template<class T>
        bool merge(std::vector<T>& values, const std::vector<T>& changed, const std::vector<std::int64_t>& removed) {
            std::set<std::int64_t> seen;
            for (auto id : removed) {
                auto found = std::ranges::find(values, id, &T::id);
                if (id <= 0 || !seen.insert(id).second || found == values.end())
                    return false;
                values.erase(found);
            }
            for (const auto& item : changed) {
                if (item.id <= 0 || !seen.insert(item.id).second)
                    return false;
                auto found = std::ranges::find(values, item.id, &T::id);
                if (found == values.end())
                    values.push_back(item);
                else
                    *found = item;
            }
            return true;
        }
    } // namespace
    std::expected<SceneDocument, std::string> apply_wire_changes(const SceneDocument& base,
                                                                 const handlers::SpaceChanges& changes) {
        auto doc = encode_document(base);
        if (!doc.walls)
            doc.walls.emplace();
        const auto invalid = [] {
            return std::unexpected(std::string("The server returned an invalid Space layout."));
        };
        if (!merge(doc.objects, changes.objects, changes.removed_objects) ||
            !merge(doc.rooms, changes.rooms, changes.removed_rooms) ||
            !merge(*doc.walls, changes.walls, changes.removed_walls))
            return invalid();
        if (!doc.floors)
            doc.floors.emplace();
        std::set<std::int64_t> grids;
        for (auto level : changes.removed_floors) {
            auto found = std::ranges::find(*doc.floors, level, &handlers::SpaceFloor::level);
            if (level == 0 || !grids.insert(level).second || found == doc.floors->end())
                return invalid();
            doc.floors->erase(found);
        }
        for (const auto& grid : changes.grids) {
            if (!grids.insert(grid.level).second || !grid.origin || !grid.width || !grid.height)
                return invalid();
            if (grid.level == 0) {
                doc.origin = *grid.origin;
                doc.width = *grid.width;
                doc.height = *grid.height;
                doc.tiles = grid.tiles;
            } else {
                auto found = std::ranges::find(*doc.floors, grid.level, &handlers::SpaceFloor::level);
                if (found == doc.floors->end())
                    doc.floors->push_back(grid);
                else
                    *found = grid;
            }
        }
        std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> cells;
        for (const auto& change : changes.tiles) {
            if (change.cell.size() != 2 || grids.contains(change.floor) ||
                !cells.insert({change.floor, change.cell[0], change.cell[1]}).second)
                return invalid();
            auto origin = doc.origin;
            auto width = doc.width, height = doc.height;
            auto* tiles = &doc.tiles;
            if (change.floor) {
                auto found = std::ranges::find(*doc.floors, change.floor, &handlers::SpaceFloor::level);
                if (found == doc.floors->end())
                    return invalid();
                origin = found->origin.value_or(origin);
                width = found->width.value_or(width);
                height = found->height.value_or(height);
                tiles = &found->tiles;
            }
            if (origin.size() != 2 || width < 1 || height < 1 || width > kMaxExtent || height > kMaxExtent ||
                tiles->size() != static_cast<std::size_t>(width * height))
                return invalid();
            const auto x = change.cell[0] - origin[0], y = change.cell[1] - origin[1];
            if (x < 0 || y < 0 || x >= width || y >= height)
                return invalid();
            (*tiles)[static_cast<std::size_t>(y * width + x)] = change.tile;
        }
        if (changes.settings) {
            doc.style = changes.settings->style;
            doc.spawn = changes.settings->spawn;
            doc.spawn_floor = changes.settings->spawn_floor;
            doc.avatar = doc.spawn;
            doc.avatar_floor = doc.spawn_floor;
        }
        auto result = decode_document(doc, base.catalog);
        if (result)
            result->avatar = base.avatar;
        return result;
    }
} // namespace driscord::spaces
