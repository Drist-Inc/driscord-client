#include "api/spaces/scene/catalog.hpp"
#include "api/spaces/scene/scene.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>

namespace driscord::spaces {
    void drop_invalid_wall_objects(SceneDocument& document) {
        if (!document.catalog)
            return;
        std::set<int> removed;
        std::set<int> inserts;
        for (const auto& object : document.objects) {
            const auto* item = document.catalog->item(object.item_id);
            if (!item) {
                const auto found = document.catalog->items.find(object.asset);
                if (found != document.catalog->items.end())
                    item = &found->second;
            }
            if (item && item->placement == "wall" && !std::holds_alternative<WallMount>(object.placement))
                removed.insert(object.id);
            if (const auto* mount = std::get_if<WallMount>(&object.placement)) {
                if (!item || item->placement != "wall" || mount->side < 0 || mount->side > 1 || mount->offset < 0 ||
                    mount->offset > 16 || mount->height < 0 || mount->height > kWallHeight ||
                    std::ranges::find(document.walls, mount->wall, &Wall::id) == document.walls.end())
                    removed.insert(object.id);
                else if (item->span != 1 || mount->height < item->wall_min_height ||
                         mount->height > item->wall_max_height || (object.door_open && item->wall_kind != "door") ||
                         (item->wall_kind != "decoration" &&
                          (mount->offset != 8 || mount->height != 0 || !inserts.insert(mount->wall).second)))
                    removed.insert(object.id);
            }
        }
        for (bool changed = true; changed;) {
            changed = false;
            for (const auto& object : document.objects)
                if (const auto* a = std::get_if<Attachment>(&object.placement); a && removed.contains(a->parent))
                    changed = removed.insert(object.id).second || changed;
        }
        std::erase_if(document.objects, [&](const Object& object) { return removed.contains(object.id); });
        for (auto& room : document.rooms)
            for (auto& connection : room.connections)
                std::erase_if(connection.monitors, [&](int id) { return removed.contains(id); });
    }
    std::span<const Wall> Scene::walls() const { return walls_; }
    const Wall* Scene::wall(int id) const {
        const auto found = std::ranges::find(walls_, id, &Wall::id);
        return found == walls_.end() ? nullptr : &*found;
    }
    int Scene::wall_base(const Wall& value) const {
        auto support = value.cell;
        auto other = support;
        if (value.axis == 0)
            --other.y;
        else
            --other.x;
        return (active(support) ? elevation(support) : elevation(other)) * kHeightStep +
               value.cell.floor * kFloorHeight;
    }
    int Scene::object_floor(const Object& value) const {
        if (const auto* ground = std::get_if<GroundPlacement>(&value.placement))
            return ground->cell.floor;
        if (const auto* mount = std::get_if<WallMount>(&value.placement)) {
            const auto* host = wall(mount->wall);
            return host ? host->cell.floor : 0;
        }
        const auto* host = object(std::get<Attachment>(value.placement).parent);
        return host ? object_floor(*host) : 0;
    }
    std::expected<void, Error> Scene::validate_walls() const {
        if (walls_.size() > 4096)
            return std::unexpected(Error::InvalidDocument);
        std::set<int> ids;
        std::set<std::tuple<int, int, int, int>> edges;
        for (const auto& value : walls_) {
            const auto o = origin(value.cell.floor);
            if (value.id <= 0 || value.id >= std::numeric_limits<int>::max() || !ids.insert(value.id).second ||
                !has_floor(value.cell.floor) || value.axis < 0 || value.axis > 1 || value.cell.x < o.x ||
                value.cell.y < o.y || value.cell.x + (value.axis == 0) > o.x + width(value.cell.floor) ||
                value.cell.y + (value.axis == 1) > o.y + height(value.cell.floor) ||
                !edges.emplace(value.cell.floor, value.cell.x, value.cell.y, value.axis).second)
                return std::unexpected(Error::InvalidDocument);
            auto a = value.cell, b = a;
            if (value.axis == 0)
                --a.y;
            else
                --a.x;
            if ((!active(a) && !active(b)) || (active(a) && active(b) && elevation(a) != elevation(b)))
                return std::unexpected(Error::UnevenGround);
            if (catalog_)
                for (const auto& finish : {value.finish_a, value.finish_b}) {
                    if (!std::ranges::any_of(catalog_->ground, [&](const auto& entry) {
                            return entry.second.id == finish && entry.second.wall_finish;
                        }))
                        return std::unexpected(Error::Incompatible);
                }
        }
        std::set<int> inserts;
        for (const auto& value : objects_)
            if (const auto* mount = std::get_if<WallMount>(&value.placement)) {
                const auto* host = wall(mount->wall);
                if (!host || !catalog_ || mount->side < 0 || mount->side > 1 || mount->offset < 0 ||
                    mount->offset > kSubcells || mount->height < 0 || mount->height > kWallHeight)
                    return std::unexpected(Error::InvalidDocument);
                const auto item = catalog_->items.find(value.asset);
                if (item == catalog_->items.end() || item->second.placement != "wall" || item->second.span != 1)
                    return std::unexpected(Error::Incompatible);
                if (mount->height < item->second.wall_min_height || mount->height > item->second.wall_max_height)
                    return std::unexpected(Error::Outside);
                if (item->second.wall_kind != "decoration" &&
                    (!inserts.insert(host->id).second || mount->offset != 8 || mount->height != 0))
                    return std::unexpected(Error::Occupied);
                if (value.door_open && item->second.wall_kind != "door")
                    return std::unexpected(Error::Incompatible);
            }
        return {};
    }
    bool Scene::can_cross(Cell from, Cell to) const {
        if (from.floor != to.floor || std::abs(from.x - to.x) + std::abs(from.y - to.y) != 1)
            return false;
        const int axis = from.y == to.y ? 1 : 0;
        const Cell anchor{axis == 1 ? std::max(from.x, to.x) : from.x,
                          axis == 0 ? std::max(from.y, to.y) : from.y,
                          from.floor};
        const auto found =
            std::ranges::find_if(walls_, [&](const Wall& w) { return w.axis == axis && w.cell == anchor; });
        if (found == walls_.end())
            return true;
        return std::ranges::any_of(objects_, [&](const Object& o) {
            const auto* m = std::get_if<WallMount>(&o.placement);
            if (!m || m->wall != found->id || !o.door_open || !catalog_)
                return false;
            const auto item = catalog_->items.find(o.asset);
            return item != catalog_->items.end() && item->second.wall_kind == "door";
        });
    }
    bool Scene::wall_clear_line(Cell from, Cell to) const {
        if (from.floor != to.floor)
            return false;
        const int dx = to.x - from.x, dy = to.y - from.y;
        const int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
        const double infinity = std::numeric_limits<double>::infinity();
        double tx = dx ? .5 / std::abs(dx) : infinity, ty = dy ? .5 / std::abs(dy) : infinity;
        while (from != to) {
            if (std::abs(tx - ty) < 1e-9) {
                const Cell x{from.x + sx, from.y, from.floor}, y{from.x, from.y + sy, from.floor};
                const Cell next{from.x + sx, from.y + sy, from.floor};
                if (!can_cross(from, x) || !can_cross(from, y) || !can_cross(x, next) || !can_cross(y, next))
                    return false;
                from = next;
                tx += 1.0 / std::abs(dx);
                ty += 1.0 / std::abs(dy);
            } else if (tx < ty) {
                const Cell next{from.x + sx, from.y, from.floor};
                if (!can_cross(from, next))
                    return false;
                from = next;
                tx += 1.0 / std::abs(dx);
            } else {
                const Cell next{from.x, from.y + sy, from.floor};
                if (!can_cross(from, next))
                    return false;
                from = next;
                ty += 1.0 / std::abs(dy);
            }
        }
        return true;
    }
    std::vector<Cell> Scene::wall_clearance_cells(const Object& object) const {
        const auto* ground = std::get_if<GroundPlacement>(&object.placement);
        if (!ground)
            return footprint(object);

        using Point = std::pair<int, int>;
        std::set<Point> cells;
        for (const auto cell : footprint(object)) cells.emplace(cell.x, cell.y);
        const GroundTransform transform{*ground, mirror_x_sum(object)};
        const auto add = [&](int x, int y) {
            const auto cell = transform.cell({x, y});
            cells.emplace(cell.x, cell.y);
        };
        int width = 0;
        bool diagonal = false;
        if (catalog_) {
            const auto item = catalog_->items.find(object.asset);
            if (item != catalog_->items.end()) {
                for (const auto offset : item->second.wall_clearance) add(offset.x, offset.y);
                width = item->second.monitor_width;
                diagonal = item->second.monitor_diagonal;
            }
        } else if (object.asset == Asset::Monitor) {
            width = object.monitor_width;
            diagonal = object.monitor_diagonal;
        }
        for (int i = 0; i < std::min(width, 8); ++i) add(i, diagonal ? i : 0);
        std::vector<Cell> result;
        for (const auto [x, y] : cells) result.push_back({x, y, ground->cell.floor});
        return result;
    }

    bool Scene::object_crosses_walls(const Object& object, std::span<const Wall> walls) const {
        const auto* ground = std::get_if<GroundPlacement>(&object.placement);
        if (!ground || walls.empty())
            return false;
        std::set<std::tuple<int, int, int>> edges;
        for (const auto& wall : walls)
            if (wall.cell.floor == ground->cell.floor)
                edges.emplace(wall.cell.x, wall.cell.y, wall.axis);
        if (edges.empty())
            return false;
        using Point = std::pair<int, int>;
        std::set<Point> cells;
        for (const auto cell : wall_clearance_cells(object)) cells.emplace(cell.x, cell.y);

        const auto blocked = [&](Point a, Point b) {
            return edges.contains(
                {std::max(a.first, b.first), std::max(a.second, b.second), a.second == b.second ? 1 : 0});
        };
        for (const auto& a : cells) {
            const auto [x, y] = a;
            const Point right{x + 1, y}, down{x, y + 1};
            if ((cells.contains(right) && blocked(a, right)) || (cells.contains(down) && blocked(a, down)))
                return true;
            // If neither side cell is covered, the diagonal link goes through the corner itself.
            for (int dy : {-1, 1}) {
                const Point side{x, y + dy}, b{x + 1, y + dy};
                if (cells.contains(b) && !cells.contains(right) && !cells.contains(side) &&
                    (blocked(a, right) || blocked(a, side) || blocked(right, b) || blocked(side, b)))
                    return true;
            }
        }
        return false;
    }

    std::expected<void, Error> Scene::validate_placement(const Object& candidate) const {
        if (auto checked = validate(candidate); !checked)
            return checked;
        const auto* previous = object(candidate.id);
        if (previous && previous->asset == candidate.asset && previous->placement == candidate.placement &&
            previous->monitor_width == candidate.monitor_width &&
            previous->monitor_diagonal == candidate.monitor_diagonal && previous->mirrored == candidate.mirrored)
            return {};
        if (object_crosses_walls(candidate, walls_))
            return std::unexpected(Error::WallIntersection);
        return {};
    }

    std::expected<int, Error> Scene::add_wall(Cell cell, int axis, std::string finish) {
        auto candidate = *this;
        int id = 1;
        for (const auto& w : walls_) id = std::max(id, w.id + 1);
        candidate.walls_.push_back({id, cell, axis, finish, finish});
        if (auto checked = candidate.validate_walls(); !checked)
            return std::unexpected(checked.error());
        const std::span<const Wall> added{&candidate.walls_.back(), 1};
        if (std::ranges::any_of(objects_, [&](const Object& object) { return object_crosses_walls(object, added); }))
            return std::unexpected(Error::WallIntersection);
        *this = std::move(candidate);
        return id;
    }
    std::expected<void, Error> Scene::remove_wall(int id) {
        if (!wall(id))
            return std::unexpected(Error::MissingObject);
        std::vector<int> mounts;
        for (const auto& o : objects_)
            if (const auto* m = std::get_if<WallMount>(&o.placement); m && m->wall == id)
                mounts.push_back(o.id);
        for (int object : mounts) (void) remove(object);
        std::erase_if(walls_, [id](const Wall& w) { return w.id == id; });
        return {};
    }
    std::expected<void, Error> Scene::paint_wall(int id, int side, std::string finish, bool both) {
        auto candidate = *this;
        auto found = std::ranges::find(candidate.walls_, id, &Wall::id);
        if (found == candidate.walls_.end() || side < 0 || side > 1)
            return std::unexpected(Error::MissingObject);
        if (both || side == 0)
            found->finish_a = finish;
        if (both || side == 1)
            found->finish_b = std::move(finish);
        if (auto checked = candidate.validate_walls(); !checked)
            return checked;
        *this = std::move(candidate);
        return {};
    }
    std::expected<int, Error> Scene::mount(Asset asset, int id, int side, int height) {
        if (!catalog_ || objects_.size() >= 1024 || next_id_ >= std::numeric_limits<int>::max())
            return std::unexpected(Error::InvalidDocument);
        auto candidate = *this;
        const int object_id = candidate.next_id_++;
        Object o{object_id, asset, WallMount{id, side, 8, height}};
        const auto item = catalog_->items.find(asset);
        if (item == catalog_->items.end())
            return std::unexpected(Error::Incompatible);
        o.item_id = item->second.id;
        o.blocks_avatars = false;
        candidate.objects_.push_back(std::move(o));
        if (auto checked = candidate.validate_walls(); !checked)
            return std::unexpected(checked.error());
        *this = std::move(candidate);
        return object_id;
    }
    std::expected<void, Error> Scene::set_door_open(int id, bool open) {
        auto candidate = *this;
        auto found = std::ranges::find(candidate.objects_, id, &Object::id);
        if (found == candidate.objects_.end())
            return std::unexpected(Error::MissingObject);
        if (!std::holds_alternative<WallMount>(found->placement) || !catalog_ ||
            catalog_->items.at(found->asset).wall_kind != "door")
            return std::unexpected(Error::Incompatible);
        found->door_open = open;
        if (auto checked = candidate.validate_walls(); !checked)
            return checked;
        *this = std::move(candidate);
        return {};
    }
    std::expected<void, Error> Scene::set_wall_height(int id, int height) {
        auto candidate = *this;
        auto found = std::ranges::find(candidate.objects_, id, &Object::id);
        if (found == candidate.objects_.end())
            return std::unexpected(Error::MissingObject);
        auto* mount = std::get_if<WallMount>(&found->placement);
        if (!mount)
            return std::unexpected(Error::Incompatible);
        mount->height = height;
        if (auto checked = candidate.validate_walls(); !checked)
            return checked;
        *this = std::move(candidate);
        return {};
    }
} // namespace driscord::spaces
