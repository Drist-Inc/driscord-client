#include "api/spaces/scene/catalog.hpp"
#include "api/spaces/scene/changes.hpp"
#include "api/spaces/scene/scene.hpp"
#include <algorithm>
#include <set>
#include <tuple>
#include <utility>

namespace driscord::spaces {
    bool FloorBounds::valid() const {
        return width >= 1 && width <= kMaxExtent && height >= 1 && height <= kMaxExtent && origin.x >= -kMaxOrigin &&
               origin.x <= kMaxOrigin && origin.y >= -kMaxOrigin && origin.y <= kMaxOrigin && origin.floor == 0;
    }

    std::optional<FloorBounds> FloorBounds::from_edges(int left, int top, int right, int bottom) {
        const auto w = static_cast<std::int64_t>(right) - left;
        const auto h = static_cast<std::int64_t>(bottom) - top;
        if (!std::in_range<int>(w) || !std::in_range<int>(h))
            return std::nullopt;
        const FloorBounds bounds{{left, top}, static_cast<int>(w), static_cast<int>(h)};
        return bounds.valid() ? std::optional{bounds} : std::nullopt;
    }

    Cell Scene::origin(int floor) const {
        const auto f = std::ranges::find(floors_, floor, &FloorDocument::level);
        return f != floors_.end() && f->bounds ? f->bounds->origin : origin_;
    }
    int Scene::width(int floor) const {
        const auto f = std::ranges::find(floors_, floor, &FloorDocument::level);
        return f != floors_.end() && f->bounds ? f->bounds->width : width_;
    }
    int Scene::height(int floor) const {
        const auto f = std::ranges::find(floors_, floor, &FloorDocument::level);
        return f != floors_.end() && f->bounds ? f->bounds->height : height_;
    }
    bool Scene::contains(Cell cell) const {
        return has_floor(cell.floor) && cell.x >= origin(cell.floor).x && cell.y >= origin(cell.floor).y &&
               cell.x < origin(cell.floor).x + width(cell.floor) && cell.y < origin(cell.floor).y + height(cell.floor);
    }
    const Tile& Scene::tile(Cell cell) const {
        static const Tile outside{Terrain::Grass, false, 0};
        if (!contains(cell))
            return outside;
        const auto o = origin(cell.floor);
        return tiles(cell.floor)[static_cast<std::size_t>((cell.y - o.y) * width(cell.floor) + cell.x - o.x)];
    }
    Terrain Scene::terrain(Cell cell) const { return tile(cell).terrain; }

    namespace {
        bool known_style(const Scene& scene, std::string_view style) {
            const auto catalog = scene.catalog();
            if (catalog && !catalog->packs.empty() && !catalog->can_edit_styles())
                return false;
            return style.empty() || (catalog && std::ranges::find(catalog->styles, style) != catalog->styles.end());
        }
    } // namespace
    std::expected<void, Error> Scene::set_object_style(int id, std::string_view style) {
        auto it = std::ranges::find(objects_, id, &Object::id);
        if (it == objects_.end())
            return std::unexpected(Error::MissingObject);
        if (!known_style(*this, style))
            return std::unexpected(Error::InvalidDocument);
        it->style = style;
        return {};
    }
    std::expected<int, Error> Scene::paint_style(std::span<const Cell> cells, const StyleBrush& brush) {
        if (!known_style(*this, brush.style))
            return std::unexpected(Error::InvalidDocument);
        int changed = 0;
        const auto paint = [&](std::string& style) {
            if (style != brush.style) {
                style = brush.style;
                ++changed;
            }
        };
        if (brush.floor) {
            for (const auto cell : cells) {
                if (!active(cell))
                    continue;
                const auto o = origin(cell.floor);
                paint(tiles(cell.floor)[static_cast<std::size_t>((cell.y - o.y) * width(cell.floor) + cell.x - o.x)]
                          .style);
            }
        }
        const auto touches = [&](Cell cell) { return std::ranges::find(cells, cell) != cells.end(); };
        const auto hits_wall = [&](const Wall& w) {
            auto other = w.cell;
            if (w.axis == 0)
                --other.y;
            else
                --other.x;
            return touches(w.cell) || touches(other);
        };
        if (brush.walls)
            for (auto& w : walls_)
                if (hits_wall(w))
                    paint(w.style);
        if (brush.objects) {
            for (auto& item : objects_) {
                if (item.style == brush.style)
                    continue;
                const auto* attachment = std::get_if<Attachment>(&item.placement);
                const auto* root = attachment ? object(attachment->parent) : &item;
                if (!root)
                    continue;
                if (const auto* mount = std::get_if<WallMount>(&root->placement)) {
                    if (const auto* host = wall(mount->wall); host && hits_wall(*host))
                        paint(item.style);
                } else if (std::ranges::any_of(footprint(*root), touches))
                    paint(item.style);
            }
        }
        return changed;
    }

    std::expected<void, Error> Scene::validate_terrain() const {
        if (floors_.size() > 8 || terrain_.size() > kMaxTiles)
            return std::unexpected(Error::InvalidDocument);
        std::set<int> levels{0};
        std::size_t total = terrain_.size();
        for (const auto& floor : floors_) {
            const auto o = origin(floor.level);
            const int w = width(floor.level), h = height(floor.level);
            total += floor.tiles.size();
            if (!FloorBounds{o, w, h}.valid() || total > kMaxTiles)
                return std::unexpected(Error::InvalidDocument);
            if (floor.level < -kMaxFloor || floor.level > kMaxFloor || !levels.insert(floor.level).second ||
                floor.tiles.size() != static_cast<std::size_t>(w * h))
                return std::unexpected(Error::InvalidDocument);
            for (const auto& tile : floor.tiles)
                if (!has_terrain(tile.terrain) || tile.elevation < -4 || tile.elevation > 4)
                    return std::unexpected(Error::InvalidDocument);
        }
        for (const auto& tile : terrain_)
            if (!has_terrain(tile.terrain) || tile.elevation < -4 || tile.elevation > 4)
                return std::unexpected(Error::InvalidDocument);
        if (!active(avatar_) || !active(spawn_))
            return std::unexpected(Error::ProtectedGround);
        return {};
    }

    std::span<const Tile> Scene::tiles(int floor) const {
        if (floor == 0)
            return terrain_;
        const auto found = std::ranges::find(floors_, floor, &FloorDocument::level);
        return found == floors_.end() ? std::span<const Tile>{} : std::span<const Tile>{found->tiles};
    }
    std::span<Tile> Scene::tiles(int floor) {
        if (floor == 0)
            return terrain_;
        const auto found = std::ranges::find(floors_, floor, &FloorDocument::level);
        return found == floors_.end() ? std::span<Tile>{} : std::span<Tile>{found->tiles};
    }
    bool Scene::has_floor(int floor) const {
        return floor == 0 || std::ranges::find(floors_, floor, &FloorDocument::level) != floors_.end();
    }
    std::vector<int> Scene::floors() const {
        std::vector<int> result{0};
        for (const auto& floor : floors_) result.push_back(floor.level);
        std::ranges::sort(result);
        return result;
    }
    std::expected<void, Error> Scene::add_floor(int floor) {
        if (floor < -kMaxFloor || floor > kMaxFloor || has_floor(floor) || [&] {
                std::size_t total = terrain_.size() * 2;
                for (const auto& f : floors_) total += f.tiles.size();
                return total > kMaxTiles;
            }())
            return std::unexpected(Error::InvalidDocument);
        floors_.push_back({floor, std::vector<Tile>(terrain_.size()), FloorBounds{origin_, width_, height_}});
        return {};
    }
    std::expected<void, Error> Scene::remove_floor(int floor) {
        if (!has_floor(floor) || floor == 0 || avatar_.floor == floor || spawn_.floor == floor)
            return std::unexpected(Error::ProtectedGround);
        auto candidate = document();
        std::erase_if(candidate.floors, [floor](const auto& value) { return value.level == floor; });
        std::erase_if(candidate.walls, [floor](const Wall& wall) { return wall.cell.floor == floor; });
        std::set<int> removed;
        for (const auto& object : objects_)
            if (object_floor(object) == floor)
                removed.insert(object.id);
        std::erase_if(candidate.objects, [&removed](const auto& object) {
            const auto* attachment = std::get_if<Attachment>(&object.placement);
            return removed.contains(object.id) || (attachment && removed.contains(attachment->parent));
        });
        std::erase_if(candidate.rooms, [floor](const auto& room) { return !room.global && room.floor == floor; });
        for (auto& room : candidate.rooms)
            for (auto& connection : room.connections)
                std::erase_if(connection.monitors, [&removed](int id) { return removed.contains(id); });
        auto checked = from_document(std::move(candidate));
        if (!checked)
            return std::unexpected(checked.error());
        checked->next_id_ = next_id_;
        checked->next_room_id_ = next_room_id_;
        *this = std::move(*checked);
        return {};
    }
    GroundSides Scene::ground_sides(Cell cell, Facing camera) const {
        if (!active(cell))
            return {};
        const int top = elevation(cell) * kHeightStep;
        const int thickness = terrain_appearance(terrain(cell)).thickness;
        const int bottom = top - thickness;
        const auto exposed = [this, top, bottom, thickness](Cell neighbor) -> std::vector<GroundFace> {
            if (!active(neighbor) || terrain_appearance(terrain(neighbor)).translucent)
                return {{0, thickness}};
            const int neighborTop = elevation(neighbor) * kHeightStep;
            const int neighborBottom = neighborTop - terrain_appearance(terrain(neighbor)).thickness;
            const int overlapBottom = std::max(bottom, neighborBottom);
            const int overlapTop = std::min(top, neighborTop);
            if (overlapBottom >= overlapTop)
                return {{0, thickness}};
            std::vector<GroundFace> faces;
            if (overlapTop < top)
                faces.push_back({0, top - overlapTop});
            if (overlapBottom > bottom)
                faces.push_back({top - overlapBottom, overlapBottom - bottom});
            return faces;
        };
        const auto inverse = static_cast<Facing>((4 - static_cast<int>(camera)) % 4);
        const auto east = rotated({1, 0, 0}, inverse), south = rotated({0, 1, 0}, inverse);
        return {exposed({cell.x + east.x, cell.y + east.y, cell.floor}),
                exposed({cell.x + south.x, cell.y + south.y, cell.floor})};
    }

    bool Scene::active(Cell cell) const { return tile(cell).active; }
    int Scene::elevation(Cell cell) const { return tile(cell).elevation; }
    std::expected<void, Error> Scene::set_ground(Cell cell, bool value) {
        if (!contains(cell))
            return std::unexpected(Error::Outside);
        auto candidate = document();
        (cell.floor == 0 ? candidate.tiles
                         : std::ranges::find(candidate.floors, cell.floor, &FloorDocument::level)
                               ->tiles)[static_cast<std::size_t>((cell.y - origin(cell.floor).y) * width(cell.floor) +
                                                                 cell.x - origin(cell.floor).x)]
            .active = value;
        auto checked = from_document(std::move(candidate));
        if (!checked)
            return std::unexpected(checked.error());
        checked->next_id_ = std::max(checked->next_id_, next_id_);
        checked->next_room_id_ = std::max(checked->next_room_id_, next_room_id_);
        *this = std::move(*checked);
        return {};
    }
    std::expected<void, Error> Scene::set_elevation(Cell cell, int value) {
        if (!active(cell))
            return std::unexpected(Error::Outside);
        if (value < -4 || value > 4)
            return std::unexpected(Error::InvalidDocument);
        auto candidate = document();
        (cell.floor == 0 ? candidate.tiles
                         : std::ranges::find(candidate.floors, cell.floor, &FloorDocument::level)
                               ->tiles)[static_cast<std::size_t>((cell.y - origin(cell.floor).y) * width(cell.floor) +
                                                                 cell.x - origin(cell.floor).x)]
            .elevation = value;
        auto checked = from_document(std::move(candidate));
        if (!checked)
            return std::unexpected(checked.error());
        checked->next_id_ = std::max(checked->next_id_, next_id_);
        checked->next_room_id_ = std::max(checked->next_room_id_, next_room_id_);
        *this = std::move(*checked);
        return {};
    }
    std::expected<void, Error> Scene::resize(int width, int height) { return resize_bounds(origin_, width, height); }
    std::expected<void, Error> Scene::resize_bounds(Cell origin, int width, int height) {
        auto candidate = *this;
        for (int level : floors()) {
            auto resized = candidate.resize_floor_bounds(level, {origin, width, height});
            if (!resized)
                return resized;
        }
        *this = std::move(candidate);
        return {};
    }
    std::expected<void, Error> Scene::resize_floor_bounds(int floor, FloorBounds bounds, bool fill_new_ground) {
        const auto [at, w, h] = bounds;
        if (!has_floor(floor) || !bounds.valid())
            return std::unexpected(Error::Outside);
        auto candidate = document();
        // Freeze legacy inherited bounds before changing floor zero.
        for (auto& f : candidate.floors)
            if (!f.bounds)
                f.bounds = FloorBounds{origin_, width_, height_};
        auto* target = &candidate.tiles;
        if (floor == 0) {
            candidate.origin = at;
            candidate.width = w;
            candidate.height = h;
        } else {
            auto f = std::ranges::find(candidate.floors, floor, &FloorDocument::level);
            f->bounds = FloorBounds{at, w, h};
            target = &f->tiles;
        }
        // A custom pack does not have to provide grass, even for inactive padding.
        const auto material = has_terrain(Terrain::Grass) ? Terrain::Grass : tiles(floor).front().terrain;
        target->assign(static_cast<std::size_t>(w * h), Tile{material, fill_new_ground});
        const auto old = origin(floor);
        for (int y = std::max(at.y, old.y); y < std::min(at.y + h, old.y + height(floor)); ++y)
            for (int x = std::max(at.x, old.x); x < std::min(at.x + w, old.x + width(floor)); ++x)
                (*target)[(y - at.y) * w + x - at.x] = tiles(floor)[(y - old.y) * width(floor) + x - old.x];
        auto checked = from_document(std::move(candidate));
        if (!checked)
            return std::unexpected(checked.error());
        checked->next_id_ = next_id_;
        checked->next_room_id_ = next_room_id_;
        *this = std::move(*checked);
        return {};
    }

    std::expected<void, Error> Scene::apply_tiles(std::span<const TileChange> changes, std::span<const Cell> occupied) {
        std::set<std::tuple<int, int, int>> touched;
        std::vector<TileChange> before;
        before.reserve(changes.size());
        for (const auto& change : changes) {
            const auto cell = change.cell;
            if (!contains(cell))
                return std::unexpected(Error::Outside);
            if (!touched.insert({cell.floor, cell.x, cell.y}).second || !has_terrain(change.tile.terrain) ||
                change.tile.elevation < -4 || change.tile.elevation > 4)
                return std::unexpected(Error::InvalidDocument);
            if (!change.tile.active &&
                (cell == avatar_ || cell == spawn_ || std::ranges::find(occupied, cell) != occupied.end()))
                return std::unexpected(Error::ProtectedGround);
            before.push_back({cell, tile(cell)});
        }
        const auto assign = [&](const TileChange& change) {
            const auto cell = change.cell;
            const auto o = origin(cell.floor);
            tiles(cell.floor)[static_cast<std::size_t>((cell.y - o.y) * width(cell.floor) + cell.x - o.x)] =
                change.tile;
        };
        for (const auto& change : changes) assign(change);
        // Object geometry and room polygons did not change. Only support cells
        // intersecting this stamp can invalidate an existing object.
        for (const auto& object : objects_) {
            const auto cells = footprint(object);
            if (!std::ranges::any_of(cells, [&](Cell c) { return touched.contains({c.floor, c.x, c.y}); }))
                continue;
            std::optional<Error> error;
            for (const auto cell : cells) {
                if (!active(cell)) {
                    error = Error::Outside;
                    break;
                }
                if (elevation(cell) != elevation(cells.front())) {
                    error = Error::UnevenGround;
                    break;
                }
            }
            if (error) {
                for (const auto& old : before) assign(old);
                return std::unexpected(*error);
            }
        }
        if (const auto checked = validate_walls(); !checked) {
            for (const auto& old : before) assign(old);
            return checked;
        }
        return {};
    }

    std::expected<void, Error> Scene::paint(Cell cell, Terrain terrain) {
        if (!active(cell))
            return std::unexpected(Error::Outside);
        if (!has_terrain(terrain))
            return std::unexpected(Error::InvalidDocument);
        tiles(cell.floor)[static_cast<std::size_t>((cell.y - origin(cell.floor).y) * width(cell.floor) + cell.x -
                                                   origin(cell.floor).x)]
            .terrain = terrain;
        return {};
    }
} // namespace driscord::spaces
