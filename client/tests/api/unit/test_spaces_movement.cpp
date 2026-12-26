#include "api/spaces/scene/movement.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <queue>
#include <stdexcept>
#include <string>
#include <tuple>
using namespace driscord::spaces;
namespace {
    void require(bool value, const char* message) {
        if (!value)
            throw std::runtime_error(message);
    }
    Scene make_scene() {
        auto doc = Scene::demonstration().document();
        doc.width = 7;
        doc.height = 5;
        doc.origin = {-2, -1};
        doc.avatar = doc.spawn = {-2, -1};
        doc.objects.clear();
        doc.rooms.clear();
        doc.tiles.assign(35, Tile{});
        return Scene::from_document(doc).value();
    }
    std::vector<MoveStep> brute_force_route(const Scene& scene, Cell target, std::span<const Cell> occupied) {
        const auto from = scene.avatar(), origin = scene.origin(from.floor);
        const int width = scene.width(from.floor), height = scene.height(from.floor), size = width * height;
        const auto cell = [&](int index) {
            return Cell{origin.x + index % width, origin.y + index / width, from.floor};
        };
        const auto index = [&](Cell at) { return (at.y - origin.y) * width + at.x - origin.x; };
        const int start = index(from), goal = index(target);
        const auto bfs = [&](int root, std::vector<int>& parents, std::vector<int>& distances) {
            std::queue<int> pending;
            pending.push(root);
            parents[root] = root;
            distances[root] = 0;
            while (!pending.empty()) {
                const int at = pending.front();
                pending.pop();
                const auto position = cell(at);
                for (const auto offset : std::array<Cell, 4>{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}}) {
                    const Cell next{position.x + offset.x, position.y + offset.y, from.floor};
                    if (next.x < origin.x || next.x >= origin.x + width || next.y < origin.y ||
                        next.y >= origin.y + height)
                        continue;
                    const int nextIndex = index(next);
                    if (parents[nextIndex] >= 0 || (nextIndex != start && !scene.free_cell(next, occupied)))
                        continue;
                    parents[nextIndex] = at;
                    distances[nextIndex] = distances[at] + 1;
                    pending.push(nextIndex);
                }
            }
        };
        std::vector<int> parents(size, -1), distances(size, -1);
        bfs(start, parents, distances);
        const auto walking = [&](int exit) {
            std::vector<MoveStep> result;
            for (int at = exit; at != start; at = parents[at]) result.push_back({cell(at), MoveKind::Walk});
            std::ranges::reverse(result);
            return result;
        };
        if (parents[goal] >= 0)
            return walking(goal);
        std::vector<int> other(size, -1), otherDistances(size, -1);
        bfs(goal, other, otherDistances);
        int exit = start, entry = goal;
        auto best = std::tuple{std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), size, size};
        for (int a = 0; a < size; ++a)
            if (parents[a] >= 0)
                for (int b = 0; b < size; ++b)
                    if (other[b] >= 0) {
                        const auto x = cell(a), y = cell(b);
                        const int dx = x.x - y.x, dy = x.y - y.y;
                        const auto score = std::tuple{dx * dx + dy * dy, distances[a] + otherDistances[b], a, b};
                        if (score < best) {
                            best = score;
                            exit = a;
                            entry = b;
                        }
                    }
        auto result = walking(exit);
        result.push_back({cell(entry), MoveKind::Jump});
        for (int at = entry; at != goal;) {
            at = other[at];
            result.push_back({cell(at), MoveKind::Walk});
        }
        return result;
    }
    void
    compare_with_brute_force(const Scene& scene, Cell target, std::span<const Cell> occupied, std::uint32_t fixture) {
        const auto expected = brute_force_route(scene, target, occupied);
        const auto compare = [&](const auto& route) {
            if (!route || route->size() != expected.size())
                throw std::runtime_error("Route size differs from brute-force fixture " + std::to_string(fixture));
            for (std::size_t i = 0; i < expected.size(); ++i)
                if ((*route)[i].cell != expected[i].cell || (*route)[i].kind != expected[i].kind)
                    throw std::runtime_error("Route step differs from brute-force fixture " + std::to_string(fixture));
        };
        compare(movement_route(scene, target, occupied));
        const auto origin = scene.origin(target.floor);
        const int width = scene.width(target.floor), height = scene.height(target.floor);
        NavigationFloor mask{target.floor, {origin, width, height}, std::vector<bool>(width * height)};
        for (int i = 0; i < width * height; ++i)
            mask.free[i] = scene.free_cell({origin.x + i % width, origin.y + i / width, target.floor});
        compare(movement_route(scene, target, occupied, std::span{&mask, 1}));
    }
    void disconnected_routes_match_brute_force() {
        auto doc = make_scene().document();
        doc.width = 4;
        doc.height = 3;
        doc.tiles.assign(12, Tile{});
        const Cell target{doc.origin.x + 3, doc.origin.y + 2};
        for (std::uint32_t pattern = 0; pattern < 1024; ++pattern) {
            for (int i = 1; i < 11; ++i) doc.tiles[i].active = (pattern & (1u << (i - 1))) != 0;
            compare_with_brute_force(Scene::from_document(doc).value(), target, {}, pattern);
        }
        std::uint32_t random = 0x73504143;
        const auto next = [&] {
            random = random * 1664525u + 1013904223u;
            return random;
        };
        for (std::uint32_t fixture = 0; fixture < 256; ++fixture) {
            doc.width = 3 + fixture % 5;
            doc.height = 3 + fixture / 5 % 4;
            doc.origin = {-8, 5};
            const int size = doc.width * doc.height;
            const int start = next() % size;
            const int goal = (start + 1 + next() % (size - 1)) % size;
            doc.avatar = doc.spawn = {doc.origin.x + start % doc.width, doc.origin.y + start / doc.width};
            doc.tiles.assign(size, Tile{});
            std::vector<Cell> occupied;
            for (int i = 0; i < size; ++i) {
                doc.tiles[i].active = i == start || i == goal || next() % 4 != 0;
                if (i != start && i != goal && next() % 5 == 0)
                    occupied.push_back({doc.origin.x + i % doc.width, doc.origin.y + i / doc.width});
            }
            const Cell destination{doc.origin.x + goal % doc.width, doc.origin.y + goal / doc.width};
            compare_with_brute_force(Scene::from_document(doc).value(), destination, occupied, fixture + 1024);
        }
    }
    void bridge_score_ties_are_deterministic() {
        auto doc = make_scene().document();
        doc.width = 5;
        doc.height = 4;
        doc.origin = {0, -2};
        doc.tiles.assign(20, Tile{});
        for (auto& tile : doc.tiles) tile.active = false;
        for (const int i : {2, 11, 13, 16, 17, 18}) doc.tiles[i].active = true;
        const auto bridge = [](const Scene& scene, Cell target) {
            const auto route = movement_route(scene, target);
            require(route.has_value(), "Tie fixture has a route");
            Cell previous = scene.avatar();
            for (const auto& step : *route) {
                if (step.kind == MoveKind::Jump)
                    return std::pair{previous, step.cell};
                previous = step.cell;
            }
            throw std::runtime_error("Tie fixture needs a jump");
        };
        doc.avatar = doc.spawn = {3, 1};
        auto scene = Scene::from_document(doc).value();
        compare_with_brute_force(scene, {2, -2}, {}, 2000);
        require(bridge(scene, {2, -2}).first == Cell{3, 0}, "Equal-distance sources prefer shorter approach walks");
        doc.avatar = doc.spawn = {2, 1};
        scene = Scene::from_document(doc).value();
        compare_with_brute_force(scene, {2, -2}, {}, 2001);
        require(bridge(scene, {2, -2}).first == Cell{1, 0}, "Equal source distances and walks prefer lower A index");
        doc.height = 5;
        doc.origin = {0, 0};
        doc.avatar = doc.spawn = {2, 2};
        doc.tiles.assign(25, Tile{});
        for (const int i : {7, 11, 13, 17}) doc.tiles[i].active = false;
        scene = Scene::from_document(doc).value();
        compare_with_brute_force(scene, {2, 0}, {}, 2002);
        require(bridge(scene, {2, 0}).second == Cell{1, 1}, "Equal bridge and walk distances prefer lower B index");
    }
    void independent_floor_routes() {
        auto scene = make_scene();
        require(scene.add_floor(-1).has_value() && scene.resize_floor_bounds(-1, {{-8, 3}, 3, 2}).has_value(),
                "Independent route fixture");
        require(scene.teleport({-8, 3, -1}).has_value(), "Enter basement");
        const auto path = movement_route(scene, {-6, 4, -1});
        require(path && path->size() == 3 && path->back().cell == Cell{-6, 4, -1},
                "Shortest path uses basement dimensions");
    }
    void paths_and_bridges() {
        auto scene = make_scene();
        auto route = movement_route(scene, {4, 3});
        require(route && route->size() == 10, "Open grid has shortest four-neighbor route");
        for (const auto& step : *route) require(step.kind == MoveKind::Walk, "Open grid walks without jumping");
        auto doc = scene.document();
        for (int y = 0; y < 5; ++y) doc.tiles[y * 7 + 3].active = false;
        scene = Scene::from_document(doc).value();
        route = movement_route(scene, {4, 3});
        require(route.has_value(), "Disconnected components can be bridged");
        Cell previous = scene.avatar();
        int jumps = 0;
        for (const auto& step : *route) {
            require(scene.free_cell(step.cell), "Every landing is on free active terrain");
            const int distance = std::abs(previous.x - step.cell.x) + std::abs(previous.y - step.cell.y);
            if (step.kind == MoveKind::Jump) {
                ++jumps;
                require(distance == 2, "Bridge uses nearest free endpoints");
            } else
                require(distance == 1, "Walking cannot cross a gap or skip a cell");
            previous = step.cell;
        }
        require(jumps == 1 && previous == Cell{4, 3}, "Bridge route finishes at requested cell");
        const std::array<Cell, 1> occupied{{{4, 3}}};
        require(!movement_route(scene, {4, 3}, occupied), "An occupied destination never becomes a jump landing");
        doc = make_scene().document();
        for (std::size_t i = 0; i < doc.tiles.size(); ++i) doc.tiles[i].elevation = i % 2 ? 4 : -4;
        scene = Scene::from_document(doc).value();
        route = movement_route(scene, {4, 3});
        require(route && route->size() == 10, "Terrain relief never blocks walking");
        doc.floors.push_back({-1, doc.tiles});
        scene = Scene::from_document(doc).value();
        route = movement_route(scene, {-2, -1, -1});
        require(route && route->size() == 1 && route->front().kind == MoveKind::Jump,
                "Distinct logical floors require a jump even at identical XY");
    }
    void navigation_clock_and_replanning() {
        auto scene = make_scene();
        Navigator navigator;
        require(navigator.mode() == MovementMode::Jump, "Jump is the default");
        navigator.start({4, 3});
        auto initial = navigator.next(scene, {});
        require(initial && *initial && (**initial).kind == MoveKind::Jump, "Default movement requests a jump");
        navigator.set_mode(MovementMode::Teleport);
        navigator.start({4, 3});
        initial = navigator.next(scene, {});
        require(initial && *initial && (**initial).kind == MoveKind::Teleport, "Instant teleport remains selectable");
        navigator.set_mode(MovementMode::Pathfinding);
        navigator.start({4, 3});
        const MovementClock::time_point now{};
        auto step = navigator.next(scene, {}, now);
        require(step && *step && (**step).kind == MoveKind::Walk, "Navigator produces one next step");
        require(scene.teleport((**step).cell).has_value(), "Server confirmation can commit one step");
        navigator.arrived(MoveKind::Walk, now);
        navigator.start({4, -1});
        require(!*navigator.next(scene, {}, now + std::chrono::milliseconds(199)),
                "Slow response cannot collapse accepted-step deadline");
        step = navigator.next(scene, {}, now + std::chrono::milliseconds(200));
        require(step && *step, "Deadline permits replanning a replacement goal");
        navigator.cancel();
        require(!navigator.moving(), "Cancel drops only goal");
        navigator.arrived(MoveKind::Walk, now);
        navigator.start({4, 3});
        auto doc = scene.document();
        for (int y = 0; y < 5; ++y) doc.tiles[y * 7 + 3].active = false;
        scene = Scene::from_document(doc).value();
        for (int i = 0; i < 20 && navigator.moving(); ++i) {
            step = navigator.next(scene, {}, now + std::chrono::seconds(i + 1));
            require(step.has_value(), "Rebuilt geometry stays plannable");
            if (*step) {
                require(scene.teleport((**step).cell).has_value(), "Replanned cell stays free");
                navigator.arrived((**step).kind, now + std::chrono::seconds(i + 1));
            }
        }
        require(scene.avatar() == Cell{4, 3} && !navigator.moving(), "Replanned route terminates");
    }
    void cached_routes_follow_accepted_steps_and_replan_when_blocked() {
        auto scene = make_scene();
        Navigator navigator;
        navigator.set_mode(MovementMode::Pathfinding);
        navigator.start({4, -1});
        const MovementClock::time_point now{};
        const std::array<Cell, 1> occupied{{{0, -1}}};
        auto first = navigator.next(scene, occupied, now);
        require(first && *first && (**first).cell == Cell{-1, -1}, "First step approaches the obstacle");
        auto again = navigator.next(scene, {}, now);
        require(again && *again && (**again).cell == (**first).cell, "Unaccepted step is not consumed");
        require(scene.teleport((**first).cell).has_value(), "Server accepts the first step");
        navigator.arrived(MoveKind::Walk, now);
        auto next = navigator.next(scene, {}, now + std::chrono::milliseconds(200));
        require(next && *next && (**next).cell == Cell{-1, 0},
                "An unrelated occupancy change does not recompute a cached route");
        navigator.invalidate_route();
        next = navigator.next(scene, {}, now + std::chrono::milliseconds(200));
        require(next && *next && (**next).cell == Cell{0, -1}, "Geometry invalidation replans from accepted position");
        const std::array<Cell, 1> blockingNext{{{0, -1}}};
        next = navigator.next(scene, blockingNext, now + std::chrono::milliseconds(200));
        require(next && *next && (**next).cell == Cell{-1, 0}, "A newly blocked next step replans");
        require(scene.teleport({3, 3}).has_value(), "Unexpected accepted location is possible");
        next = navigator.next(scene, {}, now + std::chrono::milliseconds(200));
        require(next && *next && std::abs((**next).cell.x - 3) + std::abs((**next).cell.y - 3) == 1,
                "Unexpected position invalidates the old route");
        navigator.start({2, 3});
        next = navigator.next(scene, {}, now + std::chrono::milliseconds(200));
        require(next && *next && (**next).cell == Cell{2, 3}, "A replacement destination drops the old route");
    }
    void animation_and_camera() {
        auto scene = make_scene();
        const MovementClock::time_point now{};
        const Motion motion{7, {-2, -1}, {2, 1}, MoveKind::Jump};
        MotionAnimation jump(motion, scene, now);
        const auto diagonal = motion_pose({7, {0, 0, 0}, {1, 1, 1}, MoveKind::Jump}, 0, 2, .25);
        require(diagonal.progress == .15625 && diagonal.floor == .15625 && diagonal.depth(20, 84) == 30 &&
                    diagonal.point(Facing::NorthEast).x == 0,
                "A jump with constant screen X uses route progress for floor and depth");
        double arc_height = 0;
        for (int turn = 0; turn < 4; ++turn) {
            const auto camera = static_cast<Facing>(turn);
            const auto first = jump.frame(camera, 0, scene.origin(), now);
            const auto last = jump.frame(camera, 0, scene.origin(), now + std::chrono::milliseconds(360));
            const auto middle = jump.frame(camera, 0, scene.origin(), now + std::chrono::milliseconds(180));
            require(std::abs(middle.point.x - (first.point.x + last.point.x) / 2) < .001,
                    "Jump interpolates world position in every camera");
            const double height = (first.point.y + last.point.y) / 2 - middle.point.y;
            require(height > kTileHeight, "A longer jump rises higher than a one-cell hop");
            if (turn == 0)
                arc_height = height;
            require(std::abs(height - arc_height) < .001, "Camera rotation does not change jump height");
            require(std::abs(middle.depth - (first.depth + last.depth) / 2) < .001,
                    "Depth follows ground interpolation, not jump lift");
        }
        require(!jump.finished(now + std::chrono::milliseconds(359)) &&
                    jump.finished(now + std::chrono::milliseconds(360)),
                "Animation ends at bounded duration");
        require(scene.avatar() == motion.from, "Visual motion does not change authoritative location");
    }
    void distance_scales_jump_height() {
        const auto scene = make_scene();
        const MovementClock::time_point now{};
        const auto height = [&](Cell from, Cell to) {
            const MotionAnimation jump({7, from, to, MoveKind::Jump}, scene, now);
            const auto a = jump.frame(Facing::NorthEast, 0, scene.origin(), now);
            const auto b = jump.frame(Facing::NorthEast, 0, scene.origin(), now + std::chrono::milliseconds(360));
            const auto middle = jump.frame(Facing::NorthEast, 0, scene.origin(), now + std::chrono::milliseconds(180));
            return (a.point.y + b.point.y) / 2 - middle.point.y;
        };
        const double short_hop = height({-2, -1}, {-1, -1});
        const double medium_hop = height({-2, -1}, {0, -1});
        const double long_hop = height({-2, -1}, {4, -1});
        require(std::abs(short_hop - kTileHeight) < .001, "One-cell hop keeps its compact arc");
        require(short_hop < medium_hop && medium_hop < long_hop, "Longer travel has a higher arc");
        require(std::abs(long_hop - height({4, -1}, {-2, -1})) < .001, "Jump height is independent of direction");
    }
} // namespace
int main() {
    try {
        paths_and_bridges();
        independent_floor_routes();
        navigation_clock_and_replanning();
        cached_routes_follow_accepted_steps_and_replan_when_blocked();
        disconnected_routes_match_brute_force();
        bridge_score_ties_are_deterministic();
        animation_and_camera();
        distance_scales_jump_height();
        std::cout << "Space movement: routes, bridges, replanning, pacing and animation passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
