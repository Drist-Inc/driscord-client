#include "api/spaces/scene/wall_rooms.hpp"
#include "api/spaces/scene/coordinates.hpp"
#include "api/spaces/scene/wall_regions.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <tuple>

namespace driscord::spaces {
    namespace {
        constexpr int kMaximumGap = 4;
        using Vertex = std::pair<int, int>;
        using Edge = std::tuple<int, int, int>;
        using Neighbors = std::map<Vertex, std::vector<Vertex>>;

        Vertex end(const Wall& wall) { return {wall.cell.x + (wall.axis == 0), wall.cell.y + (wall.axis == 1)}; }
        Edge edge(Vertex from, Vertex to) {
            return {std::min(from.first, to.first), std::min(from.second, to.second), from.second == to.second ? 0 : 1};
        }
        struct Endpoint {
            Vertex vertex;
            Vertex direction;
        };
        struct Bridge {
            std::size_t first, second;
            int turns;
            std::vector<Vertex> vertices;
        };
        auto rank(const Bridge& bridge) { return std::pair{bridge.turns, bridge.vertices.size()}; }

        std::vector<Endpoint> loose_ends(const Neighbors& neighbors) {
            std::vector<Endpoint> endpoints;
            for (const auto& [vertex, adjacent] : neighbors)
                if (adjacent.size() == 1) {
                    endpoints.push_back(
                        {vertex, {vertex.first - adjacent[0].first, vertex.second - adjacent[0].second}});
                }
            return endpoints;
        }

        std::vector<Bridge> paired_bridges(const Neighbors& neighbors, std::span<const Endpoint> endpoints) {
            std::map<Vertex, std::size_t> indices;
            for (std::size_t i = 0; i < endpoints.size(); ++i) indices.emplace(endpoints[i].vertex, i);

            std::vector<Bridge> candidates;
            for (std::size_t first = 0; first < endpoints.size(); ++first) {
                const auto& a = endpoints[first];
                for (int dx = -kMaximumGap; dx <= kMaximumGap; ++dx)
                    for (int dy = -kMaximumGap; dy <= kMaximumGap; ++dy) {
                        const int distance = std::abs(dx) + std::abs(dy);
                        if (!distance || distance > kMaximumGap)
                            continue;
                        const auto found = indices.find({a.vertex.first + dx, a.vertex.second + dy});
                        if (found == indices.end() || found->second <= first)
                            continue;
                        const auto second = found->second;
                        const auto& b = endpoints[second];
                        Vertex corner = b.vertex;
                        int turns = 0;
                        if (a.direction.first == -b.direction.first && a.direction.second == -b.direction.second &&
                            dx * a.direction.second == dy * a.direction.first &&
                            dx * a.direction.first + dy * a.direction.second > 0) {
                            // Two loose ends continue along the same wall line.
                        } else if ((a.direction.first == 0) != (b.direction.first == 0)) {
                            corner = a.direction.first ? Vertex{b.vertex.first, a.vertex.second}
                                                       : Vertex{a.vertex.first, b.vertex.second};
                            const int first_length = (corner.first - a.vertex.first) * a.direction.first +
                                                     (corner.second - a.vertex.second) * a.direction.second;
                            const int second_length = (corner.first - b.vertex.first) * b.direction.first +
                                                      (corner.second - b.vertex.second) * b.direction.second;
                            if (first_length <= 0 || second_length <= 0)
                                continue;
                            turns = 1;
                        } else
                            continue;

                        Bridge candidate{first, second, turns, {a.vertex}};
                        for (const auto target : std::array{corner, b.vertex})
                            while (candidate.vertices.back() != target) {
                                const auto current = candidate.vertices.back();
                                candidate.vertices.emplace_back(current.first + (target.first > current.first) -
                                                                    (target.first < current.first),
                                                                current.second + (target.second > current.second) -
                                                                    (target.second < current.second));
                            }
                        bool clear = true;
                        for (std::size_t i = 1; i + 1 < candidate.vertices.size(); ++i)
                            if (neighbors.contains(candidate.vertices[i])) {
                                clear = false;
                                break;
                            }
                        if (clear)
                            candidates.push_back(std::move(candidate));
                    }
            }

            std::vector<std::optional<std::size_t>> best(endpoints.size());
            std::vector<bool> tied(endpoints.size());
            for (std::size_t i = 0; i < candidates.size(); ++i)
                for (const auto endpoint : {candidates[i].first, candidates[i].second}) {
                    if (!best[endpoint] || rank(candidates[i]) < rank(candidates[*best[endpoint]])) {
                        best[endpoint] = i;
                        tied[endpoint] = false;
                    } else if (rank(candidates[i]) == rank(candidates[*best[endpoint]]))
                        tied[endpoint] = true;
                }

            std::vector<Bridge> matched;
            for (std::size_t i = 0; i < candidates.size(); ++i) {
                const auto& value = candidates[i];
                if (best[value.first] == i && best[value.second] == i && !tied[value.first] && !tied[value.second])
                    matched.push_back(value);
            }

            std::map<Vertex, std::vector<std::size_t>> users;
            for (std::size_t i = 0; i < matched.size(); ++i)
                for (const auto vertex : matched[i].vertices) users[vertex].push_back(i);
            std::vector<bool> intersects(matched.size());
            for (const auto& [vertex, bridges] : users)
                if (bridges.size() > 1)
                    for (const auto i : bridges) intersects[i] = true;
            std::vector<Bridge> result;
            for (std::size_t i = 0; i < matched.size(); ++i)
                if (!intersects[i])
                    result.push_back(std::move(matched[i]));
            return result;
        }

        std::vector<Bridge> side_bridges(const Neighbors& neighbors, std::span<const Endpoint> endpoints) {
            std::vector<Bridge> candidates;
            for (std::size_t i = 0; i < endpoints.size(); ++i) {
                const auto& endpoint = endpoints[i];
                if (neighbors.at(endpoint.vertex).size() != 1)
                    continue;

                Bridge candidate{i, i, 0, {endpoint.vertex}};
                for (int distance = 1; distance <= kMaximumGap; ++distance) {
                    const Vertex target{endpoint.vertex.first + distance * endpoint.direction.first,
                                        endpoint.vertex.second + distance * endpoint.direction.second};
                    candidate.vertices.push_back(target);
                    const auto found = neighbors.find(target);
                    if (found == neighbors.end())
                        continue;

                    // Stop at the first wall. A loose end is not an unambiguous wall-side target.
                    if (found->second.size() >= 2 && std::ranges::any_of(found->second, [&](Vertex adjacent) {
                            return (adjacent.first - target.first) * endpoint.direction.first +
                                       (adjacent.second - target.second) * endpoint.direction.second ==
                                   0;
                        }))
                        candidates.push_back(std::move(candidate));
                    break;
                }
            }

            std::map<Vertex, std::vector<std::size_t>> users;
            for (std::size_t i = 0; i < candidates.size(); ++i)
                for (const auto vertex : candidates[i].vertices) users[vertex].push_back(i);
            std::vector<bool> intersects(candidates.size());
            for (const auto& [vertex, paths] : users) {
                if (paths.size() < 2)
                    continue;

                std::set<Vertex> approaches;
                bool junction = true;
                for (const auto i : paths) {
                    const auto& vertices = candidates[i].vertices;
                    if (vertex != vertices.back() || !approaches.insert(vertices[vertices.size() - 2]).second) {
                        junction = false;
                        break;
                    }
                }
                if (!junction)
                    for (const auto i : paths) intersects[i] = true;
            }

            std::vector<Bridge> result;
            for (std::size_t i = 0; i < candidates.size(); ++i)
                if (!intersects[i])
                    result.push_back(std::move(candidates[i]));
            return result;
        }

        std::vector<Bridge> bridges(Neighbors neighbors) {
            // Only real loose ends may grow. Accepted paths provide bodies for subsequent T-junctions.
            const auto endpoints = loose_ends(neighbors);
            auto result = paired_bridges(neighbors, endpoints);
            const auto add = [&](const Bridge& bridge) {
                for (std::size_t i = 1; i < bridge.vertices.size(); ++i) {
                    const auto from = bridge.vertices[i - 1], to = bridge.vertices[i];
                    neighbors[from].push_back(to);
                    neighbors[to].push_back(from);
                }
            };
            for (const auto& bridge : result) add(bridge);

            // Proposals in one round see the same graph, so wall order cannot choose a crossing.
            // Every accepted path consumes an original endpoint, bounding the number of rounds.
            for (std::size_t round = 0; round < endpoints.size(); ++round) {
                auto additions = side_bridges(neighbors, endpoints);
                if (additions.empty())
                    break;
                for (auto& bridge : additions) {
                    add(bridge);
                    result.push_back(std::move(bridge));
                }
            }
            return result;
        }
        std::vector<std::set<int>> nested_enclosures(const std::vector<std::set<int>>& adjacent) {
            std::vector<std::set<int>> nested(adjacent.size());
            std::vector<int> reached(adjacent.size());
            std::vector<int> pending;

            // A surrounding enclosure separates its inner neighbors from the exterior.
            for (int outer = 1; outer < static_cast<int>(adjacent.size()); ++outer) {
                if (adjacent[outer].size() < 2 || std::ranges::all_of(adjacent[outer], [&](int neighbor) {
                        return neighbor == 0 || adjacent[neighbor].contains(0);
                    }))
                    continue;

                reached[outer] = outer;
                reached[0] = outer;
                pending.clear();
                pending.push_back(0);
                for (std::size_t i = 0; i < pending.size(); ++i)
                    for (int neighbor : adjacent[pending[i]])
                        if (reached[neighbor] != outer) {
                            reached[neighbor] = outer;
                            pending.push_back(neighbor);
                        }

                for (int neighbor : adjacent[outer])
                    if (reached[neighbor] != outer)
                        nested[outer].insert(neighbor);
            }
            return nested;
        }

        constexpr std::size_t kMaximumRoomDetectionWalls = 4096;
        constexpr int kExteriorPadding = 1;
        using Barriers = std::set<Edge>;

        struct WallGraph {
            Cell origin;
            int width, height;
            Barriers barriers;
            Neighbors neighbors;
        };

        std::optional<WallGraph> build_wall_graph(int floor, std::span<const Wall* const> walls) {
            int left = std::numeric_limits<int>::max(), top = left;
            int right = std::numeric_limits<int>::min(), bottom = right;
            Barriers barriers;
            Neighbors neighbors;
            for (const auto* wall : walls) {
                const Vertex from{wall->cell.x, wall->cell.y}, to = end(*wall);
                left = std::min(left, from.first);
                top = std::min(top, from.second);
                right = std::max(right, to.first);
                bottom = std::max(bottom, to.second);
                barriers.insert(edge(from, to));
                neighbors[from].push_back(to);
                neighbors[to].push_back(from);
            }
            if (static_cast<std::int64_t>(right) - left > kMaxExtent ||
                static_cast<std::int64_t>(bottom) - top > kMaxExtent)
                return std::nullopt;

            return WallGraph{
                .origin = {left - kExteriorPadding, top - kExteriorPadding, floor},
                .width = right - left + 2 * kExteriorPadding,
                .height = bottom - top + 2 * kExteriorPadding,
                .barriers = std::move(barriers),
                .neighbors = std::move(neighbors),
            };
        }

        void bridge_wall_gaps(WallGraph& graph, std::vector<WallGap>& gaps) {
            const int floor = graph.origin.floor;
            for (const auto& bridge : bridges(graph.neighbors)) {
                WallGap gap;
                for (std::size_t i = 1; i < bridge.vertices.size(); ++i) {
                    const auto from = bridge.vertices[i - 1], to = bridge.vertices[i];
                    graph.barriers.insert(edge(from, to));
                    gap.edges.push_back({{from.first, from.second, floor}, {to.first, to.second, floor}});
                }
                gaps.push_back(std::move(gap));
            }
        }

        struct EnclosureGrid {
            Cell origin;
            int width, height;
            std::vector<int> labels;
            int count = 1;

            bool contains(Vertex cell) const {
                return cell.first >= origin.x && cell.first < origin.x + width && cell.second >= origin.y &&
                       cell.second < origin.y + height;
            }
            int index(Vertex cell) const { return (cell.second - origin.y) * width + (cell.first - origin.x); }
            Vertex cell_at(int index) const { return {origin.x + index % width, origin.y + index / width}; }
            std::array<int, 2> sides(const Edge& border) const {
                const auto [x, y, axis] = border;
                return {labels[index({x - (axis == 1), y - (axis == 0)})], labels[index({x, y})]};
            }
        };

        void flood_enclosure(EnclosureGrid& grid, const Barriers& barriers, int start, int label) {
            constexpr std::array<Vertex, 4> directions{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};
            std::queue<int> queue;
            grid.labels[start] = label;
            queue.push(start);
            while (!queue.empty()) {
                const auto cell = grid.cell_at(queue.front());
                queue.pop();
                for (const auto direction : directions) {
                    const Vertex next{cell.first + direction.first, cell.second + direction.second};
                    if (!grid.contains(next))
                        continue;
                    const int target = grid.index(next);
                    const Edge border = direction.first ? Edge{std::max(cell.first, next.first), cell.second, 1}
                                                        : Edge{cell.first, std::max(cell.second, next.second), 0};
                    if (grid.labels[target] >= 0 || barriers.contains(border))
                        continue;

                    grid.labels[target] = label;
                    queue.push(target);
                }
            }
        }

        EnclosureGrid label_enclosures(const WallGraph& graph) {
            EnclosureGrid grid{graph.origin,
                               graph.width,
                               graph.height,
                               std::vector<int>(static_cast<std::size_t>(graph.width * graph.height), -1)};
            // Padding is real exterior air, including inactive terrain and missing ground.
            flood_enclosure(grid, graph.barriers, 0, 0);
            for (int i = 0; i < static_cast<int>(grid.labels.size()); ++i)
                if (grid.labels[i] < 0)
                    flood_enclosure(grid, graph.barriers, i, grid.count++);
            return grid;
        }

        struct EnclosureBoundaries {
            std::vector<GridEdge> edges;
            std::vector<std::set<int>> nested;
        };

        EnclosureBoundaries enclosure_boundaries(const EnclosureGrid& grid, const Barriers& barriers) {
            std::vector<std::set<int>> adjacent(grid.count);
            std::vector<GridEdge> edges;
            edges.reserve(barriers.size());
            const int floor = grid.origin.floor;
            for (const auto& [x, y, axis] : barriers) {
                const auto [negative, positive] = grid.sides({x, y, axis});
                if (negative != positive) {
                    adjacent[negative].insert(positive);
                    adjacent[positive].insert(negative);
                }
                edges.push_back({{x, y, floor}, {x + (axis == 0), y + (axis == 1), floor}});
            }
            return {std::move(edges), nested_enclosures(adjacent)};
        }

        int surrounding_wall_side(const Wall& wall, const EnclosureGrid& grid, const EnclosureBoundaries& boundaries) {
            const auto [negative, positive] = grid.sides({wall.cell.x, wall.cell.y, wall.axis});
            if (boundaries.nested[negative].contains(positive))
                return 0;
            if (boundaries.nested[positive].contains(negative))
                return 1;
            return -1;
        }
    } // namespace

    WallRooms::WallRooms(std::span<const Wall> walls) {
        if (walls.size() > kMaximumRoomDetectionWalls)
            return;

        std::map<int, std::vector<const Wall*>> by_floor;
        for (const auto& wall : walls) {
            if (wall.axis < 0 || wall.axis > 1 || wall.cell.x < std::numeric_limits<int>::min() + kMaximumGap ||
                wall.cell.y < std::numeric_limits<int>::min() + kMaximumGap ||
                wall.cell.x > std::numeric_limits<int>::max() - kMaximumGap - 1 ||
                wall.cell.y > std::numeric_limits<int>::max() - kMaximumGap - 1)
                return;
            by_floor[wall.cell.floor].push_back(&wall);
        }

        std::vector<int> surrounding_sides(walls.size(), -1);
        for (const auto& [level, floor_walls] : by_floor) {
            auto graph = build_wall_graph(level, floor_walls);
            if (!graph)
                continue;

            bridge_wall_gaps(*graph, gaps_);
            const auto grid = label_enclosures(*graph);
            const auto boundaries = enclosure_boundaries(grid, graph->barriers);
            // Identify nested sides before splitting enclosures into chambers and corridors.
            for (const auto* wall : floor_walls)
                surrounding_sides[wall - walls.data()] = surrounding_wall_side(*wall, grid, boundaries);

            auto regions = segment_wall_regions({grid.origin, grid.width, grid.height, grid.labels, boundaries.edges});
            const int offset = static_cast<int>(rooms_.size());
            for (auto& label : regions.labels)
                if (label > 0)
                    label += offset;
            for (auto& region : regions.regions) {
                const auto kind =
                    region.kind == WallRegionKind::Corridor ? PhysicalRoomKind::Corridor : PhysicalRoomKind::Chamber;
                rooms_.push_back({offset + region.id, level, std::move(region.cells), kind});
            }
            for (auto& portal : regions.portals)
                portals_.push_back({{offset + portal.regions[0], offset + portal.regions[1]}, std::move(portal.edges)});
            floors_.push_back({grid.origin, grid.width, grid.height, std::move(regions.labels)});
        }

        for (std::size_t i = 0; i < walls.size(); ++i) {
            const auto& wall = walls[i];
            auto negative = wall.cell;
            if (wall.axis == 0)
                --negative.y;
            else
                --negative.x;
            sides_.push_back({wall.id, wall.axis, {room_at(negative), room_at(wall.cell)}, surrounding_sides[i]});
        }
    }
    std::span<const PhysicalRoom> WallRooms::rooms() const { return rooms_; }
    std::span<const WallRoomSides> WallRooms::sides() const { return sides_; }
    std::span<const WallGap> WallRooms::gaps() const { return gaps_; }
    std::span<const PhysicalPortal> WallRooms::portals() const { return portals_; }
    int WallRooms::room_at(Cell cell) const {
        const auto found =
            std::ranges::find(floors_, cell.floor, [](const Floor& floor) { return floor.origin.floor; });
        if (found == floors_.end() || cell.x < found->origin.x || cell.x >= found->origin.x + found->width ||
            cell.y < found->origin.y || cell.y >= found->origin.y + found->height)
            return 0;
        return found->labels[(cell.y - found->origin.y) * found->width + (cell.x - found->origin.x)];
    }
    std::vector<int> WallRooms::front_walls(Facing camera, std::span<const Cell> occupants) const {
        std::set<int> occupied;
        for (const auto cell : occupants)
            if (const int room = room_at(cell))
                occupied.insert(room);

        std::vector<int> result;
        for (const auto& side : sides_) {
            const auto normal = rotated(side.axis == 0 ? Position{0, 1, 0} : Position{1, 0, 0}, camera);
            const int back = normal.x + normal.y > 0 ? 0 : 1;
            if (back != side.surrounding_side && side.rooms[0] != side.rooms[1] && occupied.contains(side.rooms[back]))
                result.push_back(side.wall);
        }
        return result;
    }
} // namespace driscord::spaces
