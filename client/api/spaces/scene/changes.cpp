#include "api/spaces/scene/changes.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace driscord::spaces {
    namespace {
        std::vector<GridChange> grids(const SceneDocument& document) {
            std::vector<GridChange> result{{0, {document.origin, document.width, document.height}, document.tiles}};
            for (const auto& floor : document.floors) {
                auto bounds = floor.bounds.value_or(FloorBounds{document.origin, document.width, document.height});
                result.push_back({floor.level, bounds, floor.tiles, !floor.bounds});
            }
            return result;
        }
        template<class T>
        void diff_ids(const std::vector<T>& before,
                      const std::vector<T>& after,
                      std::vector<T>& changed,
                      std::vector<int>& removed) {
            std::map<int, const T*> previous;
            for (const auto& value : before) previous.emplace(value.id, &value);
            for (const auto& value : after) {
                const auto found = previous.find(value.id);
                if (found == previous.end() || *found->second != value)
                    changed.push_back(value);
                previous.erase(value.id);
            }
            for (const auto& value : before)
                if (previous.contains(value.id))
                    removed.push_back(value.id);
        }
        template<class T, class Key>
        void insertions(const std::vector<T>& before,
                        const std::vector<T>& after,
                        Key key,
                        std::vector<std::pair<int, std::size_t>>& positions) {
            std::set<int> existing;
            for (const auto& value : before) existing.insert(key(value));
            for (std::size_t i = 0; i < after.size(); ++i)
                if (!existing.contains(key(after[i])))
                    positions.emplace_back(key(after[i]), i);
        }
        template<class T, class Key>
        bool
        restore_insertions(std::vector<T>& values, const std::vector<std::pair<int, std::size_t>>& positions, Key key) {
            for (const auto& [id, index] : positions) {
                auto found = std::ranges::find_if(values, [&](const auto& value) { return key(value) == id; });
                if (found == values.end() || index >= values.size())
                    return false;
                auto value = std::move(*found);
                values.erase(found);
                values.insert(values.begin() + static_cast<std::ptrdiff_t>(index), std::move(value));
            }
            return true;
        }
        template<class T>
        bool apply_ids(std::vector<T>& values, const std::vector<T>& changed, const std::vector<int>& removed) {
            std::set<int> seen;
            for (int id : removed) {
                const auto found = std::ranges::find(values, id, &T::id);
                if (id <= 0 || !seen.insert(id).second || found == values.end())
                    return false;
                values.erase(found);
            }
            for (const auto& value : changed) {
                if (value.id <= 0 || !seen.insert(value.id).second)
                    return false;
                auto found = std::ranges::find(values, value.id, &T::id);
                if (found == values.end())
                    values.push_back(value);
                else
                    *found = value;
            }
            return true;
        }
    } // namespace
    bool Changes::empty() const {
        return tiles.empty() && grids.empty() && removed_floors.empty() && objects.empty() && removed_objects.empty() &&
               rooms.empty() && removed_rooms.empty() && walls.empty() && removed_walls.empty() && !settings;
    }
    Changes difference(const SceneDocument& before, const SceneDocument& after) {
        Changes result;
        auto previous = grids(before);
        for (const auto& grid : grids(after)) {
            const auto found = std::ranges::find(previous, grid.level, &GridChange::level);
            if (found == previous.end() || found->bounds != grid.bounds || found->tiles.size() != grid.tiles.size())
                result.grids.push_back(grid);
            else
                for (std::size_t i = 0; i < grid.tiles.size(); ++i)
                    if (found->tiles[i] != grid.tiles[i]) {
                        result.tiles.push_back({{grid.bounds.origin.x + static_cast<int>(i) % grid.bounds.width,
                                                 grid.bounds.origin.y + static_cast<int>(i) / grid.bounds.width,
                                                 grid.level},
                                                grid.tiles[i]});
                    }
            if (found != previous.end())
                previous.erase(found);
        }
        for (const auto& grid : previous) result.removed_floors.push_back(grid.level);
        diff_ids(before.objects, after.objects, result.objects, result.removed_objects);
        diff_ids(before.rooms, after.rooms, result.rooms, result.removed_rooms);
        diff_ids(before.walls, after.walls, result.walls, result.removed_walls);
        insertions(before.walls, after.walls, [](const Wall& w) { return w.id; }, result.wall_insertions);
        insertions(before.objects, after.objects, [](const Object& o) { return o.id; }, result.object_insertions);
        insertions(before.rooms, after.rooms, [](const Room& r) { return r.id; }, result.room_insertions);
        insertions(
            before.floors,
            after.floors,
            [](const FloorDocument& f) { return f.level; },
            result.floor_insertions);
        if (before.style != after.style || before.spawn != after.spawn)
            result.settings = SettingsChange{after.style, after.spawn};
        return result;
    }
    std::expected<SceneDocument, Error> apply_changes(SceneDocument document, const Changes& changes) {
        if (!apply_ids(document.objects, changes.objects, changes.removed_objects) ||
            !apply_ids(document.rooms, changes.rooms, changes.removed_rooms) ||
            !apply_ids(document.walls, changes.walls, changes.removed_walls))
            return std::unexpected(Error::InvalidDocument);
        std::set<int> seen;
        for (int level : changes.removed_floors) {
            auto found = std::ranges::find(document.floors, level, &FloorDocument::level);
            if (level == 0 || !seen.insert(level).second || found == document.floors.end())
                return std::unexpected(Error::InvalidDocument);
            document.floors.erase(found);
        }
        for (const auto& grid : changes.grids) {
            if (!seen.insert(grid.level).second || grid.bounds.width < 1 || grid.bounds.height < 1 ||
                grid.bounds.width > kMaxExtent || grid.bounds.height > kMaxExtent ||
                grid.tiles.size() != static_cast<std::size_t>(grid.bounds.width * grid.bounds.height) ||
                grid.bounds.origin.floor != 0)
                return std::unexpected(Error::InvalidDocument);
            if (grid.level == 0) {
                document.origin = grid.bounds.origin;
                document.width = grid.bounds.width;
                document.height = grid.bounds.height;
                document.tiles = grid.tiles;
            } else {
                auto found = std::ranges::find(document.floors, grid.level, &FloorDocument::level);
                FloorDocument floor{grid.level,
                                    grid.tiles,
                                    grid.inherited_bounds ? std::nullopt : std::optional{grid.bounds}};
                if (found == document.floors.end())
                    document.floors.push_back(std::move(floor));
                else
                    *found = std::move(floor);
            }
        }
        std::set<std::tuple<int, int, int>> cells;
        for (const auto& change : changes.tiles) {
            auto bounds = FloorBounds{document.origin, document.width, document.height};
            auto* tiles = &document.tiles;
            const auto cell = change.cell;
            if (seen.contains(cell.floor) || !cells.insert({cell.floor, cell.x, cell.y}).second)
                return std::unexpected(Error::InvalidDocument);
            if (cell.floor != 0) {
                auto found = std::ranges::find(document.floors, cell.floor, &FloorDocument::level);
                if (found == document.floors.end())
                    return std::unexpected(Error::InvalidDocument);
                bounds = found->bounds.value_or(bounds);
                tiles = &found->tiles;
            }
            const int x = cell.x - bounds.origin.x, y = cell.y - bounds.origin.y;
            if (x < 0 || y < 0 || x >= bounds.width || y >= bounds.height ||
                tiles->size() != static_cast<std::size_t>(bounds.width * bounds.height))
                return std::unexpected(Error::InvalidDocument);
            (*tiles)[static_cast<std::size_t>(y * bounds.width + x)] = change.tile;
        }
        if (!restore_insertions(document.walls, changes.wall_insertions, [](const Wall& w) { return w.id; }) ||
            !restore_insertions(document.objects, changes.object_insertions, [](const Object& o) { return o.id; }) ||
            !restore_insertions(document.rooms, changes.room_insertions, [](const Room& r) { return r.id; }) ||
            !restore_insertions(document.floors, changes.floor_insertions, [](const FloorDocument& f) {
                return f.level;
            }))
            return std::unexpected(Error::InvalidDocument);
        if (changes.settings) {
            document.style = changes.settings->style;
            document.spawn = changes.settings->spawn;
        }
        return document;
    }
} // namespace driscord::spaces
