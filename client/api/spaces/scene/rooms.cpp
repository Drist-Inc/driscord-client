#include "api/spaces/scene/scene.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace driscord::spaces {
    namespace {
        long long cross(Cell a, Cell b, Cell c) {
            return static_cast<long long>(b.x - a.x) * (c.y - a.y) - static_cast<long long>(b.y - a.y) * (c.x - a.x);
        }
        bool on_segment(Cell a, Cell b, Cell p) {
            return cross(a, b, p) == 0 && p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
                   p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
        }
        bool intersects(Cell a, Cell b, Cell c, Cell d) {
            const auto x = cross(a, b, c), y = cross(a, b, d), z = cross(c, d, a), w = cross(c, d, b);
            return (x == 0 && on_segment(a, b, c)) || (y == 0 && on_segment(a, b, d)) ||
                   (z == 0 && on_segment(c, d, a)) || (w == 0 && on_segment(c, d, b)) ||
                   (x != 0 && y != 0 && z != 0 && w != 0 && (x < 0) != (y < 0) && (z < 0) != (w < 0));
        }
        int inside(const std::vector<Cell>& polygon, int px, int py) {
            bool result = false;
            for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
                const Cell a{polygon[j].x * 2, polygon[j].y * 2}, b{polygon[i].x * 2, polygon[i].y * 2};
                if (on_segment(a, b, {px, py}))
                    return 0;
                if ((a.y > py) != (b.y > py) && px < static_cast<double>(b.x - a.x) * (py - a.y) / (b.y - a.y) + a.x)
                    result = !result;
            }
            return result ? 1 : -1;
        }
        long long area(const std::vector<Cell>& polygon) {
            long long result = 0;
            for (std::size_t i = 0; i < polygon.size(); ++i) {
                const auto a = polygon[i], b = polygon[(i + 1) % polygon.size()];
                result += a.x * b.y - b.x * a.y;
            }
            return std::abs(result);
        }
        struct BoundaryRelation {
            bool contained = true;
            bool interior = false;
        };
        BoundaryRelation boundary_relation(const std::vector<Cell>& a, const std::vector<Cell>& b) {
            BoundaryRelation relation;
            for (std::size_t i = 0; i < a.size(); ++i) {
                const auto first = a[i], last = a[(i + 1) % a.size()];
                std::vector<Cell> cuts{first, last};
                for (const auto point : b)
                    if (on_segment(first, last, point))
                        cuts.push_back(point);
                const auto distance = [&](Cell point) {
                    return static_cast<long long>(point.x - first.x) * (last.x - first.x) +
                           static_cast<long long>(point.y - first.y) * (last.y - first.y);
                };
                std::ranges::sort(cuts, [&](Cell x, Cell y) { return distance(x) < distance(y); });
                cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
                for (std::size_t j = 1; j < cuts.size(); ++j) {
                    const auto state = inside(b, cuts[j - 1].x + cuts[j].x, cuts[j - 1].y + cuts[j].y);
                    relation.contained &= state >= 0;
                    relation.interior |= state > 0;
                }
            }
            return relation;
        }
        bool compatible_rooms(const std::vector<Cell>& a, const std::vector<Cell>& b) {
            for (std::size_t i = 0; i < a.size(); ++i)
                for (std::size_t j = 0; j < b.size(); ++j) {
                    const auto av = a[i], aw = a[(i + 1) % a.size()], bv = b[j], bw = b[(j + 1) % b.size()];
                    const auto x = cross(av, aw, bv), y = cross(av, aw, bw), z = cross(bv, bw, av),
                               w = cross(bv, bw, aw);
                    if (x != 0 && y != 0 && z != 0 && w != 0 && (x < 0) != (y < 0) && (z < 0) != (w < 0))
                        return false;
                }
            const auto ab = boundary_relation(a, b), ba = boundary_relation(b, a);
            if (ab.contained || ba.contained)
                return area(a) != area(b);
            return !ab.interior && !ba.interior;
        }
        bool covers(const std::vector<Cell>& polygon, Cell cell) {
            // Clip against the tile, then require positive area; sharing only a tile edge is harmless.
            std::vector<ScreenPoint> points;
            for (auto p : polygon) points.push_back({static_cast<double>(p.x), static_cast<double>(p.y)});
            for (int edge = 0; edge < 4; ++edge) {
                std::vector<ScreenPoint> out;
                const auto distance = [=](ScreenPoint p) {
                    switch (edge) {
                        case 0:
                            return p.x - cell.x;
                        case 1:
                            return cell.x + 1 - p.x;
                        case 2:
                            return p.y - cell.y;
                        case 3:
                            return cell.y + 1 - p.y;
                    }
                    return 0.0;
                };
                if (points.empty())
                    return false;
                auto previous = points.back();
                auto pd = distance(previous);
                for (auto current : points) {
                    auto cd = distance(current);
                    if ((cd >= 0) != (pd >= 0)) {
                        auto t = pd / (pd - cd);
                        out.push_back(
                            {previous.x + t * (current.x - previous.x), previous.y + t * (current.y - previous.y)});
                    }
                    if (cd >= 0)
                        out.push_back(current);
                    previous = current;
                    pd = cd;
                }
                points = std::move(out);
            }
            double result = 0;
            for (std::size_t i = 0; i < points.size(); ++i) {
                auto a = points[i], b = points[(i + 1) % points.size()];
                result += a.x * b.y - b.x * a.y;
            }
            return std::abs(result) > 1e-8;
        }
        bool valid_rule(RuleValue value) { return value >= RuleValue::Inherit && value <= RuleValue::Deny; }
    } // namespace

    RoomGrid room_grid(const std::vector<Cell>& polygon) {
        if (polygon.size() < 3 || polygon.size() > 64)
            return {};
        Cell minimum{kMaxEdge, kMaxEdge}, maximum{-1024, -1024};
        for (const auto cell : polygon) {
            if (cell.x < -1024 || cell.x > kMaxEdge || cell.y < -1024 || cell.y > kMaxEdge)
                return {};
            minimum.x = std::min(minimum.x, cell.x);
            minimum.y = std::min(minimum.y, cell.y);
            maximum.x = std::max(maximum.x, cell.x);
            maximum.y = std::max(maximum.y, cell.y);
        }
        const int width = maximum.x - minimum.x, height = maximum.y - minimum.y;
        if (width < 1 || height < 1 || width > kMaxExtent || height > kMaxExtent || area(polygon) == 0)
            return {};
        std::vector<bool> occupied(static_cast<std::size_t>(width * height));
        RoomGrid result;
        for (int y = minimum.y; y < maximum.y; ++y) {
            for (int x = minimum.x; x < maximum.x; ++x) {
                if (inside(polygon, x * 2 + 1, y * 2 + 1) >= 0) {
                    occupied[static_cast<std::size_t>((y - minimum.y) * width + x - minimum.x)] = true;
                    result.cells.push_back({x, y});
                }
            }
        }
        const auto contains = [&](int x, int y) {
            return x >= minimum.x && x < maximum.x && y >= minimum.y && y < maximum.y &&
                   occupied[static_cast<std::size_t>((y - minimum.y) * width + x - minimum.x)];
        };
        for (const auto cell : result.cells) {
            const int x = cell.x, y = cell.y;
            if (!contains(x, y - 1))
                result.border.push_back({{x, y}, {x + 1, y}});
            if (!contains(x + 1, y))
                result.border.push_back({{x + 1, y}, {x + 1, y + 1}});
            if (!contains(x, y + 1))
                result.border.push_back({{x + 1, y + 1}, {x, y + 1}});
            if (!contains(x - 1, y))
                result.border.push_back({{x, y + 1}, {x, y}});
        }
        return result;
    }

    std::expected<void, Error> Scene::validate_rooms() {
        std::set<int> ids;
        for (const auto& room : rooms_) {
            if (room.id <= 0 || room.id >= std::numeric_limits<int>::max() || !ids.insert(room.id).second ||
                room.name.empty() || room.name.size() > 128 || !valid_rule(room.allow_subrooms) ||
                !valid_rule(room.building) || room.color > 0xffffff || room.fill_opacity < 0 ||
                room.fill_opacity > 100 || !has_floor(room.floor))
                return std::unexpected(Error::InvalidDocument);
            next_room_id_ = std::max(next_room_id_, room.id + 1);
            if (room.global) {
                if (room.floor != 0 || !room.polygon.empty())
                    return std::unexpected(Error::InvalidDocument);
                continue;
            }
            const auto& polygon = room.polygon;
            if (polygon.size() < 3 || polygon.size() > 64)
                return std::unexpected(Error::InvalidPolygon);
            const auto origin = this->origin(room.floor);
            const int width = this->width(room.floor), height = this->height(room.floor);
            for (auto vertex : polygon)
                if (vertex.floor != 0 || vertex.x < origin.x || vertex.y < origin.y || vertex.x > origin.x + width ||
                    vertex.y > origin.y + height)
                    return std::unexpected(Error::InvalidPolygon);
            for (std::size_t i = 0; i < polygon.size(); ++i) {
                auto a = polygon[i], b = polygon[(i + 1) % polygon.size()];
                if (a == b)
                    return std::unexpected(Error::InvalidPolygon);
                auto c = polygon[(i + 2) % polygon.size()];
                if (cross(a, b, c) == 0 && (on_segment(a, b, c) || on_segment(b, c, a)))
                    return std::unexpected(Error::InvalidPolygon);
                for (std::size_t j = i + 1; j < polygon.size(); ++j) {
                    if (j == i + 1 || (i == 0 && j == polygon.size() - 1))
                        continue;
                    if (intersects(a, b, polygon[j], polygon[(j + 1) % polygon.size()]))
                        return std::unexpected(Error::InvalidPolygon);
                }
            }
            if (area(polygon) == 0)
                return std::unexpected(Error::InvalidPolygon);
            for (int y = origin.y; y < origin.y + height; ++y)
                for (int x = origin.x; x < origin.x + width; ++x)
                    if (!active({x, y, room.floor}) && covers(polygon, {x, y}))
                        return std::unexpected(Error::ProtectedGround);
        }
        for (std::size_t i = 0; i < rooms_.size(); ++i)
            for (std::size_t j = i + 1; j < rooms_.size(); ++j) {
                if (rooms_[i].global || rooms_[j].global || rooms_[i].floor != rooms_[j].floor)
                    continue;
                const auto& a = rooms_[i].polygon;
                const auto& b = rooms_[j].polygon;
                if (!compatible_rooms(a, b))
                    return std::unexpected(Error::RoomConflict);
            }
        std::set<int> bound_monitors;
        for (const auto& room : rooms_) {
            std::set<int> connections;
            if (room.connections.size() > 1024)
                return std::unexpected(Error::InvalidDocument);
            for (const auto& connection : room.connections) {
                if (connection.id <= 0 || !connections.insert(connection.id).second ||
                    connection.source < VideoConnectionSource::Any ||
                    connection.source > VideoConnectionSource::UserBroadcast ||
                    (connection.source == VideoConnectionSource::UserBroadcast
                         ? connection.user_id <= 0 || connection.user_id > std::numeric_limits<std::int32_t>::max()
                         : connection.user_id != 0) ||
                    connection.monitors.size() > 1024)
                    return std::unexpected(Error::InvalidDocument);
                for (const auto id : connection.monitors) {
                    const auto* monitor = object(id);
                    if (!monitor || !has_screen(id) || !bound_monitors.insert(id).second)
                        return std::unexpected(Error::InvalidDocument);
                }
            }
        }
        return {};
    }

    std::span<const Room> Scene::rooms() const { return rooms_; }
    const Room* Scene::room(int id) const {
        auto found = std::ranges::find(rooms_, id, &Room::id);
        return found == rooms_.end() ? nullptr : &*found;
    }
    const Room* Scene::default_room() const {
        const auto found = std::ranges::find(rooms_, true, &Room::global);
        return found == rooms_.end() ? nullptr : &*found;
    }
    int Scene::room_at(Cell cell) const {
        if (!active(cell))
            return 0;
        const Room* found = nullptr;
        for (const auto& room : rooms_)
            if (!room.global && room.floor == cell.floor && inside(room.polygon, cell.x * 2 + 1, cell.y * 2 + 1) >= 0 &&
                (!found || area(room.polygon) < area(found->polygon) ||
                 (area(room.polygon) == area(found->polygon) && room.id < found->id)))
                found = &room;
        return found ? found->id : default_room() ? default_room()->id : 0;
    }
    int Scene::parent_room(int id) const {
        const auto* child = room(id);
        if (!child || child->global)
            return 0;
        const Room* found = nullptr;
        for (const auto& candidate : rooms_)
            if (!candidate.global && candidate.id != id && candidate.floor == child->floor &&
                area(candidate.polygon) > area(child->polygon) &&
                boundary_relation(child->polygon, candidate.polygon).contained &&
                (!found || area(candidate.polygon) < area(found->polygon)))
                found = &candidate;
        return found ? found->id : default_room() ? default_room()->id : 0;
    }
    bool Scene::effective_rule(int id, Rule rule) const {
        while (const auto* current = room(id)) {
            const auto value = rule == Rule::AllowSubrooms ? current->allow_subrooms : current->building;
            if (value != RuleValue::Inherit)
                return value == RuleValue::Allow;
            id = parent_room(id);
        }
        return true;
    }
    int Scene::voice_room() const {
        const auto id = room_at(avatar_);
        const auto* current = room(id);
        return current && current->voice ? id : 0;
    }
    std::expected<Cell, Error> Scene::nearest_room_cell(int id, std::span<const Cell> occupied) const {
        const auto* target = room(id);
        if (!target)
            return std::unexpected(Error::MissingRoom);
        std::optional<Cell> best;
        int distance = std::numeric_limits<int>::max();
        std::vector<Cell> candidates;
        if (target->global) {
            for (const int floor : floors()) {
                const auto at = origin(floor);
                for (int y = at.y; y < at.y + height(floor); ++y)
                    for (int x = at.x; x < at.x + width(floor); ++x) candidates.push_back({x, y, floor});
            }
        } else {
            candidates = room_grid(target->polygon).cells;
            for (auto& cell : candidates) cell.floor = target->floor;
        }
        for (auto cell : candidates) {
            if (!free_cell(cell, occupied) || room_at(cell) != id)
                continue;
            const int dx = cell.x - avatar_.x, dy = cell.y - avatar_.y;
            const int next = dx * dx + dy * dy + (cell.floor == avatar_.floor ? 0 : 1'000'000);
            if (!best || next < distance ||
                (next == distance && (cell.y < best->y || (cell.y == best->y && cell.x < best->x)))) {
                best = cell;
                distance = next;
            }
        }
        return best ? std::expected<Cell, Error>{*best} : std::unexpected(Error::Full);
    }
    std::expected<int, Error>
    Scene::add_room(std::string name, std::vector<Cell> polygon, std::uint32_t color, int floor) {
        Room room{0, std::move(name), std::move(polygon)};
        room.color = color;
        room.floor = floor;
        return add_room(std::move(room), {});
    }

    std::expected<int, Error> Scene::add_room(Room room, std::span<const Room> saved) {
        // A deletion made only in the draft does not release the server's room id.
        int id = next_room_id_;
        if (std::ranges::find(saved, id, &Room::id) != saved.end()) {
            const int last = std::ranges::max_element(saved, {}, &Room::id)->id;
            if (last == std::numeric_limits<int>::max())
                return std::unexpected(Error::InvalidDocument);
            id = last + 1;
        }
        if (room.global || std::ranges::count(rooms_, false, &Room::global) >= 256 ||
            id == std::numeric_limits<int>::max())
            return std::unexpected(Error::InvalidDocument);
        auto candidate = document();
        room.id = id;
        candidate.rooms.push_back(std::move(room));
        auto checked = from_document(std::move(candidate));
        if (!checked)
            return std::unexpected(checked.error());
        if (!checked->effective_rule(checked->parent_room(id), Rule::AllowSubrooms))
            return std::unexpected(Error::RuleDenied);
        checked->next_id_ = std::max(checked->next_id_, next_id_);
        checked->next_room_id_ = std::max(checked->next_room_id_, next_room_id_);
        *this = std::move(*checked);
        return id;
    }
    std::expected<void, Error> Scene::update_room(Room value) {
        const auto* existing = room(value.id);
        if (!existing)
            return std::unexpected(Error::MissingRoom);
        if (existing->global != value.global ||
            (existing->global && (value.floor != existing->floor || value.polygon != existing->polygon)))
            return std::unexpected(Error::RuleDenied);
        auto candidate = document();
        *std::ranges::find(candidate.rooms, value.id, &Room::id) = value;
        auto checked = from_document(std::move(candidate));
        if (!checked)
            return std::unexpected(checked.error());
        if (parent_room(value.id) != checked->parent_room(value.id) &&
            !checked->effective_rule(checked->parent_room(value.id), Rule::AllowSubrooms))
            return std::unexpected(Error::RuleDenied);
        for (const auto& other : checked->rooms_)
            if (parent_room(other.id) != checked->parent_room(other.id) &&
                !checked->effective_rule(checked->parent_room(other.id), Rule::AllowSubrooms))
                return std::unexpected(Error::RuleDenied);
        checked->next_id_ = std::max(checked->next_id_, next_id_);
        checked->next_room_id_ = std::max(checked->next_room_id_, next_room_id_);
        *this = std::move(*checked);
        return {};
    }
    std::expected<void, Error> Scene::remove_room(int id) {
        const auto* target = room(id);
        if (!target)
            return std::unexpected(Error::MissingRoom);
        if (target->global)
            return std::unexpected(Error::RuleDenied);
        std::erase_if(rooms_, [id](const Room& room) { return room.id == id; });
        return {};
    }

    std::expected<int, Error>
    Scene::add_video_connection(int room_id, VideoConnectionSource source, std::int64_t user_id) {
        auto found = std::ranges::find(rooms_, room_id, &Room::id);
        if (found == rooms_.end())
            return std::unexpected(Error::MissingRoom);
        if (source < VideoConnectionSource::Any || source > VideoConnectionSource::UserBroadcast ||
            (source == VideoConnectionSource::UserBroadcast
                 ? user_id <= 0 || user_id > std::numeric_limits<std::int32_t>::max()
                 : user_id != 0) ||
            found->connections.size() >= 1024)
            return std::unexpected(Error::InvalidDocument);
        int id = 1;
        for (const auto& connection : found->connections) {
            if (connection.id == std::numeric_limits<int>::max())
                return std::unexpected(Error::InvalidDocument);
            id = std::max(id, connection.id + 1);
        }
        found->connections.push_back({id, source, user_id, {}});
        return id;
    }

    std::expected<void, Error> Scene::remove_video_connection(int room_id, int connection_id) {
        auto found = std::ranges::find(rooms_, room_id, &Room::id);
        if (found == rooms_.end())
            return std::unexpected(Error::MissingRoom);
        if (!std::erase_if(found->connections,
                           [connection_id](const auto& connection) { return connection.id == connection_id; }))
            return std::unexpected(Error::InvalidDocument);
        return {};
    }

    std::expected<void, Error>
    Scene::set_video_connection_monitor(int room_id, int connection_id, int monitor_id, bool assigned) {
        auto found = std::ranges::find(rooms_, room_id, &Room::id);
        if (found == rooms_.end())
            return std::unexpected(Error::MissingRoom);
        auto connection = std::ranges::find(found->connections, connection_id, &VideoConnection::id);
        const auto* monitor = object(monitor_id);
        if (connection == found->connections.end() || !monitor || !has_screen(monitor_id))
            return std::unexpected(Error::InvalidDocument);
        if (!assigned) {
            std::erase(connection->monitors, monitor_id);
            return {};
        }
        for (auto& room : rooms_)
            for (auto& previous : room.connections) std::erase(previous.monitors, monitor_id);
        connection->monitors.push_back(monitor_id);
        return {};
    }
} // namespace driscord::spaces
