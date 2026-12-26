#include "api/spaces/scene/scene.hpp"
#include <algorithm>
#include <iostream>
#include <iterator>
#include <limits>
#include <set>
#include <utility>

namespace driscord::spaces {
    namespace {
        std::expected<void, Error> normalize_rooms(std::vector<Room>& rooms) {
            const auto globals = std::ranges::count(rooms, true, &Room::global);
            if (globals > 1 || rooms.size() - static_cast<std::size_t>(globals) > 256)
                return std::unexpected(Error::InvalidDocument);
            if (globals == 0) {
                int id = 1;
                while (std::ranges::find(rooms, id, &Room::id) != rooms.end()) ++id;
                Room room{id, "Default room", {}};
                room.voice = true;
                room.color = 0;
                room.fill_opacity = 0;
                room.global = true;
                rooms.push_back(std::move(room));
            }
            const auto global = std::ranges::find(rooms, true, &Room::global);
            std::rotate(rooms.begin(), global, std::next(global));
            return {};
        }
    } // namespace

    std::string_view error_text(Error error) {
        switch (error) {
            case Error::Outside:
                return "Choose a tile inside this Space.";
            case Error::Occupied:
                return "That tile is occupied. Choose clear ground.";
            case Error::MissingObject:
                return "Select an object first.";
            case Error::InvalidSlot:
                return "That object has no compatible attachment slot.";
            case Error::SlotOccupied:
                return "That attachment slot is already occupied.";
            case Error::Incompatible:
                return "Place this object on a compatible support.";
            case Error::AttachedObject:
                return "Move the parent to move its decorations.";
            case Error::InvalidDocument:
                return "Invalid Space document or value.";
            case Error::InvalidPolygon:
                return "Use a simple polygon with at least three vertices.";
            case Error::RoomConflict:
                return "Rooms may touch or nest, but cannot cross or be identical.";
            case Error::MissingRoom:
                return "Select a room first.";
            case Error::RuleDenied:
                return "An enclosing room does not allow this change.";
            case Error::ProtectedGround:
                return "Keep ground beneath rooms, furniture, the avatar and spawn.";
            case Error::UnevenGround:
                return "Furniture needs level ground across its footprint.";
            case Error::WallIntersection:
                return "An object crosses a wall.";
            case Error::Unreachable:
                return "No route is available through the current walls and doors.";
            case Error::Full:
                return "This Space has no free cell. Try again when someone leaves.";
        }
        std::cerr << "Invalid Space error: " << static_cast<int>(error) << '\n';
        return "Unknown Space error.";
    }

    Scene::Scene(std::string id)
        : id_(std::move(id))
        , terrain_(static_cast<std::size_t>(width_ * height_), Tile{}) {}

    std::expected<void, Error> Scene::restore_document(SceneDocument document) {
        if (const auto* previous = default_room()) {
            const auto found = std::ranges::find(document.rooms, true, &Room::global);
            if (found == document.rooms.end()) {
                if (std::ranges::find(document.rooms, previous->id, &Room::id) != document.rooms.end())
                    return std::unexpected(Error::RuleDenied);
                document.rooms.push_back(*previous);
            } else if (found->id != previous->id)
                return std::unexpected(Error::RuleDenied);
        }
        auto checked = from_document(std::move(document));
        if (!checked)
            return std::unexpected(checked.error());
        checked->next_id_ = std::max(checked->next_id_, next_id_);
        checked->next_room_id_ = std::max(checked->next_room_id_, next_room_id_);
        *this = std::move(*checked);
        return {};
    }
    Scene Scene::demonstration(bool garden, std::string id) {
        Scene result(std::move(id));
        for (int y = 0; y < result.height_; ++y) {
            for (int x = 0; x < result.width_; ++x) {
                if (x >= 3 && x <= 9 && y >= 2 && y <= 6)
                    result.terrain_[static_cast<std::size_t>(y * result.width_ + x)].terrain =
                        garden ? Terrain::Stone : Terrain::Wood;
                if (x == 2 || y == 7)
                    result.terrain_[static_cast<std::size_t>(y * result.width_ + x)].terrain = Terrain::Stone;
            }
        }
        const auto desk = result.place(Asset::Desk, {5, 3});
        if (desk) {
            (void) result.attach(*desk, 0, Asset::Computer);
            (void) result.attach(*desk, 1, Asset::Mug);
            (void) result.attach(*desk, 2, Asset::Planter);
        }
        (void) result.place(Asset::Chair, {5, 4});
        (void) result.place(Asset::Planter, {8, 5});
        (void) result.place(Asset::Planter, {3, 2});
        return *from_document(result.document());
    }

    SceneDocument Scene::document() const {
        return {id_,
                width_,
                height_,
                avatar_,
                terrain_,
                objects_,
                rooms_,
                origin_,
                spawn_,
                floors_,
                style_,
                catalog_,
                walls_};
    }
    std::expected<void, Error> Scene::accept_avatar(Cell cell) {
        if (!active(cell))
            return std::unexpected(Error::ProtectedGround);
        avatar_ = cell;
        return {};
    }
    bool SceneDocument::operator==(const SceneDocument& other) const {
        return id == other.id && width == other.width && height == other.height && avatar == other.avatar &&
               tiles == other.tiles && objects == other.objects && rooms == other.rooms && origin == other.origin &&
               spawn == other.spawn && floors == other.floors && style == other.style && walls == other.walls;
    }
    const std::string& Scene::style() const { return style_; }
    std::shared_ptr<const Catalog> Scene::catalog() const { return catalog_; }

    std::expected<Scene, Error> Scene::from_document(SceneDocument document) {
        drop_invalid_wall_objects(document);
        if (document.id.empty() || document.id.size() > 128 ||
            !FloorBounds{document.origin, document.width, document.height}.valid() ||
            document.tiles.size() != static_cast<std::size_t>(document.width * document.height) ||
            document.objects.size() > 1024 || document.rooms.size() > 257)
            return std::unexpected(Error::InvalidDocument);
        if (auto rooms = normalize_rooms(document.rooms); !rooms)
            return std::unexpected(rooms.error());

        Scene result(std::move(document.id));
        result.catalog_ = std::move(document.catalog);
        result.style_ = std::move(document.style);
        if (result.style_.empty())
            result.style_ = "clay";
        result.origin_ = document.origin;
        result.width_ = document.width;
        result.height_ = document.height;
        result.avatar_ = document.avatar;
        result.spawn_ = document.spawn;
        result.floors_ = std::move(document.floors);
        result.terrain_ = std::move(document.tiles);
        result.objects_ = std::move(document.objects);
        result.walls_ = std::move(document.walls);
        result.rooms_ = std::move(document.rooms);

        if (const auto checked = result.validate_terrain(); !checked)
            return std::unexpected(checked.error());
        if (const auto checked = result.prepare_objects(); !checked)
            return std::unexpected(checked.error());
        if (const auto checked = result.validate_objects(); !checked)
            return std::unexpected(checked.error());
        if (const auto checked = result.validate_walls(); !checked)
            return std::unexpected(checked.error());
        if (const auto checked = result.validate_rooms(); !checked)
            return std::unexpected(checked.error());
        return result;
    }

    const std::string& Scene::id() const { return id_; }
    Cell Scene::avatar() const { return avatar_; }
    Cell Scene::spawn() const { return spawn_; }
    bool Scene::free_cell(Cell cell, std::span<const Cell> occupied) const {
        if (!active(cell) || std::ranges::find(occupied, cell) != occupied.end())
            return false;
        for (const auto& object : objects_) {
            if (!object.blocks_avatars)
                continue;
            const auto cells = footprint(object);
            if (std::ranges::find(cells, cell) != cells.end())
                return false;
        }
        return true;
    }

    std::expected<Cell, Error> Scene::nearest_free_cell(Cell preferred, std::span<const Cell> occupied) const {
        std::set<std::pair<int, int>> blocked;
        for (const auto cell : occupied)
            if (cell.floor == preferred.floor)
                blocked.emplace(cell.x, cell.y);
        for (const auto& object : objects_) {
            if (!object.blocks_avatars)
                continue;
            for (const auto cell : footprint(object))
                if (cell.floor == preferred.floor)
                    blocked.emplace(cell.x, cell.y);
        }
        std::expected<Cell, Error> result = std::unexpected(Error::Full);
        auto best = std::numeric_limits<std::uint64_t>::max();
        for (int y = origin(preferred.floor).y; y < origin(preferred.floor).y + height(preferred.floor); ++y) {
            for (int x = origin(preferred.floor).x; x < origin(preferred.floor).x + width(preferred.floor); ++x) {
                if (!active({x, y, preferred.floor}) || blocked.contains({x, y}))
                    continue;
                const auto dx = static_cast<std::int64_t>(x) - preferred.x;
                const auto dy = static_cast<std::int64_t>(y) - preferred.y;
                const auto distance = static_cast<std::uint64_t>(dx * dx) + static_cast<std::uint64_t>(dy * dy);
                if (distance < best) {
                    best = distance;
                    result = Cell{x, y, preferred.floor};
                }
            }
        }
        return result;
    }

    std::expected<void, Error> Scene::teleport(Cell cell, std::span<const Cell> occupied) {
        if (!active(cell))
            return std::unexpected(Error::Outside);
        if (!free_cell(cell, occupied))
            return std::unexpected(Error::Occupied);
        avatar_ = cell;
        return {};
    }
} // namespace driscord::spaces
