#include "api/spaces/scene/catalog.hpp"
#include "api/spaces/scene/scene.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <set>
#include <tuple>
#include <utility>

namespace driscord::spaces {
    namespace {
        Facing combined(Facing parent, Facing relative) {
            return static_cast<Facing>((static_cast<int>(parent) + static_cast<int>(relative)) % 4);
        }
    } // namespace

    Facing turned(Facing facing) { return combined(facing, Facing::SouthEast); }

    std::expected<void, Error> Scene::prepare_objects() {
        // Validate every raw root before occupancy checks inspect any other footprint.
        for (auto& object : objects_) {
            if (catalog_) {
                const auto* item = object.item_id.empty() ? nullptr : catalog_->item(object.item_id);
                if (!object.item_id.empty() && !item)
                    return std::unexpected(Error::InvalidDocument);
                if (!item) {
                    const auto found = catalog_->items.find(object.asset);
                    if (found != catalog_->items.end())
                        item = &found->second;
                }
                if (!item)
                    return std::unexpected(Error::InvalidDocument);
                object.asset = item->asset;
                object.item_id = item->id;
                if (item->monitor_width) {
                    object.monitor_width = item->monitor_width;
                    object.monitor_diagonal = item->monitor_diagonal;
                }
            }
            if (!has_asset(object.asset))
                return std::unexpected(Error::InvalidDocument);
            if (!catalog_ && object.asset == Asset::Monitor) {
                if (object.monitor_width != 2 && object.monitor_width != 4 && object.monitor_width != 6 &&
                    object.monitor_width != 8)
                    return std::unexpected(Error::InvalidDocument);
            } else if (!catalog_) {
                object.monitor_width = 2;
                object.monitor_diagonal = false;
            }
            if (object.draw_priority < -1 || object.draw_priority > 1)
                return std::unexpected(Error::InvalidDocument);
            if (object.mirrored && !asset_appearance(object.asset).mirrorable)
                return std::unexpected(Error::InvalidDocument);
            if (const auto* ground = std::get_if<GroundPlacement>(&object.placement)) {
                if (!contains(ground->cell) || ground->facing < Facing::NorthEast || ground->facing > Facing::NorthWest)
                    return std::unexpected(Error::InvalidDocument);
            } else if (const auto* attachment = std::get_if<Attachment>(&object.placement)) {
                auto facing = attachment->facing;
                if (facing < Facing::NorthEast || facing > Facing::NorthWest)
                    return std::unexpected(Error::InvalidDocument);
            }
        }
        return {};
    }

    std::expected<void, Error> Scene::validate_objects() {
        std::set<int> ids;
        for (const auto& object : objects_) {
            if (object.id <= 0 || object.id >= std::numeric_limits<int>::max() || !ids.insert(object.id).second ||
                !has_asset(object.asset))
                return std::unexpected(Error::InvalidDocument);
            next_id_ = std::max(next_id_, object.id + 1);
            Facing facing;
            if (const auto* ground = std::get_if<GroundPlacement>(&object.placement)) {
                facing = ground->facing;
                if (!contains(ground->cell) || facing < Facing::NorthEast || facing > Facing::NorthWest)
                    return std::unexpected(Error::InvalidDocument);
                if (catalog_ ? catalog_->items.at(object.asset).placement != "floor"
                             : object.asset == Asset::Computer || object.asset == Asset::Mug ||
                                   object.asset > Asset::Monitor)
                    return std::unexpected(Error::Incompatible);
                if (auto checked = validate(object); !checked)
                    return std::unexpected(checked.error());
            } else if (const auto* mount = std::get_if<WallMount>(&object.placement)) {
                (void) mount;
                facing = this->facing(object);
            } else {
                const auto& attachment = std::get<Attachment>(object.placement);
                facing = attachment.facing;
                const auto* parent = this->object(attachment.parent);
                if (!parent || std::holds_alternative<Attachment>(parent->placement))
                    return std::unexpected(Error::InvalidSlot);
                const auto slots = support_slots(parent->asset);
                if (attachment.slot < 0 || static_cast<std::size_t>(attachment.slot) >= slots.size())
                    return std::unexpected(Error::InvalidSlot);
                if (!slot_accepts(slots[static_cast<std::size_t>(attachment.slot)], object.asset))
                    return std::unexpected(Error::Incompatible);
                if (!catalog_ && object.asset == Asset::Monitor &&
                    (object.monitor_width != 2 || object.monitor_diagonal))
                    return std::unexpected(Error::InvalidDocument);
                for (const auto& other : objects_)
                    if (other.id != object.id)
                        if (const auto* a = std::get_if<Attachment>(&other.placement);
                            a && a->parent == attachment.parent && a->slot == attachment.slot)
                            return std::unexpected(Error::SlotOccupied);
            }
            if (facing < Facing::NorthEast || facing > Facing::NorthWest)
                return std::unexpected(Error::InvalidDocument);
        }
        return {};
    }

    std::span<const Object> Scene::objects() const { return objects_; }
    const Object* Scene::object(int id) const {
        const auto found = std::ranges::find(objects_, id, &Object::id);
        return found == objects_.end() ? nullptr : &*found;
    }

    std::optional<int> Scene::mirror_x_sum(const Object& object) const {
        if (!object.mirrored)
            return std::nullopt;
        if (!catalog_)
            return 0;
        const auto item = catalog_->items.find(object.asset);
        if (item == catalog_->items.end() || item->second.footprint.empty())
            return 0;
        // Twice the center keeps half-cell mirror axes exact.
        const auto [left, right] = std::ranges::minmax_element(item->second.footprint, {}, &Cell::x);
        return left->x + right->x;
    }

    std::vector<Cell> Scene::footprint(const Object& object) const {
        const auto* ground = std::get_if<GroundPlacement>(&object.placement);
        if (!ground)
            return {};
        if (catalog_) {
            const auto found = catalog_->items.find(object.asset);
            if (found == catalog_->items.end())
                return {};
            const GroundTransform transform{*ground, mirror_x_sum(object)};
            std::vector<Cell> cells;
            cells.reserve(found->second.footprint.size());
            for (const auto& p : found->second.footprint) cells.push_back(transform.cell(p));
            return cells;
        }
        std::vector<Cell> cells{ground->cell};
        if (object.asset == Asset::Desk) {
            const auto offset = rotated({1, 0, 0}, ground->facing);
            cells.push_back({ground->cell.x + offset.x, ground->cell.y + offset.y, ground->cell.floor});
        }
        if (object.asset == Asset::Monitor) {
            cells.clear();
            const int first = (object.monitor_width - 2) / 2;
            for (int i = first; i < first + 2; ++i) {
                const auto offset = rotated({i, object.monitor_diagonal ? i : 0, 0}, ground->facing);
                cells.push_back({ground->cell.x + offset.x, ground->cell.y + offset.y, ground->cell.floor});
            }
        }
        return cells;
    }

    std::expected<void, Error> Scene::validate(const Object& candidate) const {
        const auto cells = footprint(candidate);
        for (const auto cell : cells) {
            if (!active(cell))
                return std::unexpected(Error::Outside);
            if (elevation(cell) != elevation(cells.front()))
                return std::unexpected(Error::UnevenGround);
            if (candidate.blocks_avatars && (cell == avatar_ || cell == spawn_))
                return std::unexpected(Error::Occupied);
            for (const auto& other : objects_) {
                if (other.id == candidate.id)
                    continue;
                const auto occupied = footprint(other);
                if (std::ranges::find(occupied, cell) != occupied.end())
                    return std::unexpected(Error::Occupied);
            }
        }
        return {};
    }

    std::expected<int, Error> Scene::place(Asset asset, Cell cell, Facing facing) {
        if (!contains(cell))
            return std::unexpected(Error::Outside);
        if (!has_asset(asset) || facing < Facing::NorthEast || facing > Facing::NorthWest || objects_.size() >= 1024 ||
            next_id_ == std::numeric_limits<int>::max())
            return std::unexpected(Error::InvalidDocument);
        if (catalog_ ? catalog_->items.at(asset).placement != "floor"
                     : asset == Asset::Computer || asset == Asset::Mug || asset > Asset::Monitor)
            return std::unexpected(Error::Incompatible);
        Object candidate{next_id_, asset, GroundPlacement{cell, facing}};
        if (catalog_) {
            const auto& item = catalog_->items.at(asset);
            candidate.item_id = item.id;
            candidate.blocks_avatars = item.blocks_avatars;
            candidate.monitor_width = item.monitor_width ? item.monitor_width : 2;
            candidate.monitor_diagonal = item.monitor_diagonal;
        }
        if (const auto checked = validate_placement(candidate); !checked)
            return std::unexpected(checked.error());
        objects_.push_back(candidate);
        return next_id_++;
    }

    std::expected<int, Error> Scene::attach(int parent, int slot, Asset asset) {
        if (objects_.size() >= 1024 || next_id_ == std::numeric_limits<int>::max())
            return std::unexpected(Error::InvalidDocument);
        const auto* support = object(parent);
        if (!support)
            return std::unexpected(Error::MissingObject);
        if (std::holds_alternative<Attachment>(support->placement))
            return std::unexpected(Error::InvalidSlot);
        const auto available = support_slots(support->asset);
        if (slot < 0 || static_cast<std::size_t>(slot) >= available.size())
            return std::unexpected(Error::InvalidSlot);
        if (!slot_accepts(available[static_cast<std::size_t>(slot)], asset))
            return std::unexpected(Error::Incompatible);
        for (const auto& other : objects_) {
            const auto* attachment = std::get_if<Attachment>(&other.placement);
            if (attachment && attachment->parent == parent && attachment->slot == slot)
                return std::unexpected(Error::SlotOccupied);
        }
        objects_.push_back({next_id_, asset, Attachment{parent, slot, Facing::NorthEast}});
        if (catalog_) {
            objects_.back().item_id = catalog_->items.at(asset).id;
            objects_.back().blocks_avatars = catalog_->items.at(asset).blocks_avatars;
        }
        return next_id_++;
    }

    std::expected<int, Error> Scene::set_attachment(int parent, int slot, std::optional<Asset> asset) {
        const auto* support = object(parent);
        if (!support)
            return std::unexpected(Error::MissingObject);
        if (!std::holds_alternative<GroundPlacement>(support->placement) || slot < 0 ||
            static_cast<std::size_t>(slot) >= support_slots(support->asset).size())
            return std::unexpected(Error::InvalidSlot);
        if (asset)
            for (const auto& value : objects_)
                if (const auto* a = std::get_if<Attachment>(&value.placement);
                    a && a->parent == parent && a->slot == slot && value.asset == *asset)
                    return value.id;
        auto candidate = *this;
        for (const auto& value : objects_)
            if (const auto* attachment = std::get_if<Attachment>(&value.placement);
                attachment && attachment->parent == parent && attachment->slot == slot) {
                if (const auto removed = candidate.remove(value.id); !removed)
                    return std::unexpected(removed.error());
                break;
            }
        int id = 0;
        if (asset) {
            const auto added = candidate.attach(parent, slot, *asset);
            if (!added)
                return std::unexpected(added.error());
            id = *added;
        }
        *this = std::move(candidate);
        return id;
    }

    std::expected<void, Error> Scene::move(int id, Cell cell) {
        if (!contains(cell))
            return std::unexpected(Error::Outside);
        auto found = std::ranges::find(objects_, id, &Object::id);
        if (found == objects_.end())
            return std::unexpected(Error::MissingObject);
        auto candidate = *found;
        auto* ground = std::get_if<GroundPlacement>(&candidate.placement);
        if (!ground)
            return std::unexpected(Error::AttachedObject);
        ground->cell = cell;
        if (const auto checked = validate_placement(candidate); !checked)
            return checked;
        *found = candidate;
        return {};
    }

    std::expected<void, Error> Scene::turn(int id) {
        auto found = std::ranges::find(objects_, id, &Object::id);
        if (found == objects_.end())
            return std::unexpected(Error::MissingObject);
        auto candidate = *found;
        if (auto* ground = std::get_if<GroundPlacement>(&candidate.placement)) {
            auto error = Error::Occupied;
            const auto original = *ground;
            auto pivots = footprint(*found);
            if (found->mirrored) {
                const auto anchor = std::ranges::find(pivots, original.cell);
                if (anchor != pivots.end())
                    std::iter_swap(pivots.begin(), anchor);
            }
            for (int turn = 1; turn <= 3; ++turn) {
                ground->facing = turned(ground->facing);
                for (const auto pivot : pivots) {
                    const auto offset =
                        rotated({original.cell.x - pivot.x, original.cell.y - pivot.y, 0}, static_cast<Facing>(turn));
                    ground->cell = {pivot.x + offset.x, pivot.y + offset.y, original.cell.floor};
                    if (const auto checked = validate_placement(candidate); checked) {
                        *found = candidate;
                        return {};
                    } else
                        error = checked.error();
                }
            }
            return std::unexpected(error);
        } else if (auto* attachment = std::get_if<Attachment>(&candidate.placement)) {
            attachment->facing = turned(attachment->facing);
        } else {
            return std::unexpected(Error::AttachedObject);
        }
        *found = candidate;
        return {};
    }
    std::expected<void, Error> Scene::set_properties(int id, bool blocks_avatars, bool mirrored) {
        auto found = std::ranges::find(objects_, id, &Object::id);
        if (found == objects_.end())
            return std::unexpected(Error::MissingObject);
        if (mirrored && !asset_appearance(found->asset).mirrorable)
            return std::unexpected(Error::Incompatible);
        auto candidate = *found;
        candidate.blocks_avatars = blocks_avatars;
        candidate.mirrored = mirrored;
        if (std::holds_alternative<GroundPlacement>(candidate.placement))
            if (const auto checked = validate_placement(candidate); !checked)
                return checked;
        *found = candidate;
        return {};
    }

    std::expected<void, Error> Scene::remove(int id) {
        if (!object(id))
            return std::unexpected(Error::MissingObject);
        std::erase_if(objects_, [id](const Object& object) {
            const auto* attachment = std::get_if<Attachment>(&object.placement);
            return object.id == id || (attachment && attachment->parent == id);
        });
        for (auto& room : rooms_)
            for (auto& connection : room.connections)
                std::erase_if(connection.monitors, [this](int monitor) { return !object(monitor); });
        return {};
    }

    std::expected<void, Error>
    Scene::set_monitor_properties(int id, int width, bool diagonal, std::optional<Facing> facing) {
        auto found = std::ranges::find(objects_, id, &Object::id);
        if (found == objects_.end())
            return std::unexpected(Error::MissingObject);
        if ((!catalog_ && found->asset != Asset::Monitor) ||
            (catalog_ && !catalog_->items.at(found->asset).monitor_width) ||
            (width != 2 && width != 4 && width != 6 && width != 8) ||
            (facing && (*facing < Facing::NorthEast || *facing > Facing::NorthWest)))
            return std::unexpected(Error::InvalidDocument);
        if (std::holds_alternative<Attachment>(found->placement))
            return std::unexpected(Error::AttachedObject);
        auto candidate = *found;
        candidate.monitor_width = width;
        candidate.monitor_diagonal = diagonal;
        if (catalog_) {
            const auto item = std::ranges::find_if(catalog_->items, [&](const auto& entry) {
                return entry.second.monitor_width == width && entry.second.monitor_diagonal == diagonal;
            });
            if (item == catalog_->items.end() || !catalog_->downloaded(item->first))
                return std::unexpected(Error::Incompatible);
            candidate.asset = item->first;
            candidate.item_id = item->second.id;
        }
        if (facing)
            std::get<GroundPlacement>(candidate.placement).facing = *facing;
        if (const auto checked = validate_placement(candidate); !checked)
            return checked;
        *found = candidate;
        return {};
    }

    std::optional<MonitorGeometry> Scene::monitor_geometry(int id, Facing camera) const {
        if (catalog_) {
            const auto* monitor = object(id);
            if (!monitor || !has_screen(id))
                return {};
            const auto* view =
                catalog_->view(monitor->asset, combined(facing(*monitor), camera), monitor->mirrored, monitor->style);
            if (!view || view->screens.empty())
                return MonitorGeometry{{}, false, 0};
            const auto anchor = project(position(*monitor), camera);
            std::array<ScreenPoint, 4> corners;
            for (int i = 0; i < 4; ++i)
                corners[i] = {anchor.x + (view->screens.front().quad[i].x - view->image.pivot_x) / catalog_->scale,
                              anchor.y + (view->screens.front().quad[i].y - view->image.pivot_y) / catalog_->scale};
            return MonitorGeometry{corners, true, 0};
        }
        const auto* monitor = object(id);
        if (!monitor || monitor->asset != Asset::Monitor)
            return {};
        const auto base = position(*monitor);
        const auto orientation = facing(*monitor);
        const bool desktop = std::holds_alternative<Attachment>(monitor->placement);
        const int width = desktop ? kSubcells * 3 / 2 : monitor->monitor_width * kSubcells;
        const int stand = desktop ? kSubcells / 4 : kMonitorStandHeight;
        const auto start =
            rotated({desktop ? -width / 2 : -kSubcells / 2, monitor->monitor_diagonal ? -kSubcells / 2 : 0, 0},
                    orientation);
        const auto span = rotated({width, monitor->monitor_diagonal ? width : 0, 0}, orientation);
        const double height = width * (monitor->monitor_diagonal ? 2.0 : 1.0) * 9.0 / 16.0 * kTileHeight / kSubcells;
        const Position left{base.x + start.x, base.y + start.y, base.z + stand};
        const Position right{left.x + span.x, left.y + span.y, left.z};
        const auto normal = rotated(rotated({monitor->monitor_diagonal ? -1 : 0, 1, 0}, orientation), camera);
        const auto bottomLeft = project(left, camera), bottomRight = project(right, camera);
        return MonitorGeometry{{ScreenPoint{bottomLeft.x, bottomLeft.y - height},
                                ScreenPoint{bottomRight.x, bottomRight.y - height},
                                bottomRight,
                                bottomLeft},
                               normal.x + normal.y > 0,
                               stand};
    }

    Facing Scene::facing(const Object& object) const {
        if (const auto* ground = std::get_if<GroundPlacement>(&object.placement))
            return ground->facing;
        if (const auto* mount = std::get_if<WallMount>(&object.placement)) {
            const auto* host = wall(mount->wall);
            if (!host)
                return Facing::NorthEast;
            return host->axis == 0 ? (mount->side == 1 ? Facing::NorthEast : Facing::SouthWest)
                                   : (mount->side == 1 ? Facing::NorthWest : Facing::SouthEast);
        }
        const auto& attachment = std::get<Attachment>(object.placement);
        return combined(facing(*this->object(attachment.parent)), attachment.facing);
    }

    Position Scene::position(const Object& object) const {
        if (const auto* ground = std::get_if<GroundPlacement>(&object.placement)) {
            const auto support = footprint(object);
            return {ground->cell.x * kSubcells + kSubcells / 2,
                    ground->cell.y * kSubcells + kSubcells / 2,
                    elevation(support.empty() ? ground->cell : support.front()) * kHeightStep +
                        ground->cell.floor * kFloorHeight};
        }
        if (const auto* mount = std::get_if<WallMount>(&object.placement)) {
            const auto* host = wall(mount->wall);
            if (!host)
                return {};
            const auto& definition = catalog_->items.at(object.asset);
            const int normal = definition.wall_kind != "decoration" ? 0
                               : mount->side == 0                   ? -kWallHalfThickness
                                                                    : kWallHalfThickness;
            return {host->cell.x * kSubcells + (host->axis == 0 ? mount->offset : normal),
                    host->cell.y * kSubcells + (host->axis == 1 ? mount->offset : normal),
                    wall_base(*host) + mount->height};
        }
        const auto& attachment = std::get<Attachment>(object.placement);
        const auto& parent = *this->object(attachment.parent);
        const auto origin = position(parent);
        auto anchor = support_slots(parent.asset)[static_cast<std::size_t>(attachment.slot)].anchor;
        if (const auto sum = mirror_x_sum(parent))
            anchor.x = *sum * kSubcells - anchor.x;
        const auto offset = rotated(anchor, facing(parent));
        return {origin.x + offset.x, origin.y + offset.y, origin.z + offset.z};
    }

    std::expected<void, Error> Scene::set_draw_priority(int id, int priority) {
        const auto found = std::ranges::find(objects_, id, &Object::id);
        if (found == objects_.end())
            return std::unexpected(Error::MissingObject);
        if (priority < -1 || priority > 1)
            return std::unexpected(Error::InvalidDocument);
        found->draw_priority = priority;
        return {};
    }

    std::vector<DrawObject> Scene::draw_objects(Facing camera) const {
        std::vector<DrawObject> result;
        for (const auto& object : objects_) {
            const auto* attachment = std::get_if<Attachment>(&object.placement);
            const auto& root = attachment ? *this->object(attachment->parent) : object;
            double depth = std::numeric_limits<int>::min();
            const auto support = footprint(root);
            for (const auto cell : support) {
                const auto view = viewed_cell(cell, camera);
                depth = std::max(depth, static_cast<double>(view.x + view.y + 1));
            }
            if (std::holds_alternative<WallMount>(root.placement)) {
                const auto view = rotated(position(root), camera);
                depth = static_cast<double>(view.x + view.y) / kSubcells;
                const auto* mount = std::get_if<WallMount>(&root.placement);
                const auto* host = wall(mount->wall);
                const auto normal = rotated(host->axis == 0 ? Position{0, 1, 0} : Position{1, 0, 0}, camera);
                const int front = normal.x + normal.y > 0 ? 1 : 0;
                const auto& item = catalog_->items.at(root.asset);
                depth += item.wall_kind != "decoration" || mount->side == front ? .75 : -.75;
            }
            Position depth_axis{};
            if (std::holds_alternative<GroundPlacement>(object.placement)) {
                const auto item =
                    catalog_ ? catalog_->items.find(object.asset) : decltype(catalog_->items)::const_iterator{};
                const auto* definition = catalog_ && item != catalog_->items.end() ? &item->second : nullptr;
                const int width = definition ? definition->monitor_width : object.monitor_width;
                if ((definition || object.asset == Asset::Monitor) && width >= 4) {
                    const bool diagonal = definition ? definition->monitor_diagonal : object.monitor_diagonal;
                    depth_axis = rotated({1, diagonal ? 1 : 0, 0}, facing(object));
                }
            }
            result.push_back({object.id,
                              object.asset,
                              position(object),
                              combined(facing(object), camera),
                              static_cast<double>(depth),
                              object.mirrored,
                              object_floor(root),
                              depth_axis,
                              object.style});
        }
        const auto key = [this, camera](const DrawObject& draw) {
            const auto& source = *object(draw.id);
            const auto* attachment = std::get_if<Attachment>(&source.placement);
            const auto view = rotated(draw.position, camera);
            return std::tuple{draw.floor,
                              draw.depth,
                              attachment ? attachment->parent : source.id,
                              attachment ? 1 : 0,
                              view.x + view.y,
                              draw.id};
        };
        std::ranges::sort(result,
                          [&key](const DrawObject& left, const DrawObject& right) { return key(left) < key(right); });
        // Reserve the front of each ground-depth band for an avatar on that free row.
        // IDs determine only a stable tie-break, never an unbounded z offset.
        for (std::size_t begin = 0; begin < result.size();) {
            std::size_t end = begin + 1;
            const double depth = result[begin].depth;
            while (end < result.size() && result[end].floor == result[begin].floor && result[end].depth == depth) ++end;
            for (std::size_t index = begin; index < end; ++index)
                result[index].depth +=
                    0.8 * static_cast<double>(index - begin + 1) / static_cast<double>(end - begin + 1);
            begin = end;
        }
        return result;
    }
} // namespace driscord::spaces
