#include "api/spaces/scene/movement.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <queue>
#include <tuple>

namespace driscord::spaces {
    std::chrono::milliseconds movement_duration(MoveKind kind) {
        switch (kind) {
            case MoveKind::Teleport:
                return std::chrono::milliseconds(0);
            case MoveKind::Jump:
                return std::chrono::milliseconds(360);
            case MoveKind::Walk:
                return std::chrono::milliseconds(200);
        }
        std::cerr << "Invalid Space movement kind: " << static_cast<int>(kind) << '\n';
        return std::chrono::milliseconds(0);
    }

    std::expected<std::vector<MoveStep>, Error> movement_route(const Scene& scene,
                                                               Cell target,
                                                               std::span<const Cell> occupied,
                                                               std::span<const NavigationFloor> navigation) {
        const auto from = scene.avatar();
        if (!scene.free_cell(target, occupied))
            return std::unexpected(Error::Occupied);
        if (from == target)
            return std::vector<MoveStep>{};
        if (from.floor != target.floor)
            return std::vector<MoveStep>{{target, MoveKind::Jump}};
        const auto origin = scene.origin(from.floor);
        const int width = scene.width(from.floor), height = scene.height(from.floor), size = width * height;
        const auto index = [&](Cell cell) { return (cell.y - origin.y) * width + cell.x - origin.x; };
        const auto cell = [&](int i) { return Cell{origin.x + i % width, origin.y + i / width, from.floor}; };
        std::vector<bool> free(size);
        const auto mask = std::ranges::find(navigation, from.floor, &NavigationFloor::level);
        const bool masked = mask != navigation.end() && mask->bounds == FloorBounds{origin, width, height} &&
                            mask->free.size() == static_cast<std::size_t>(size);
        if (masked)
            free = mask->free;
        else
            for (int i = 0; i < size; ++i) free[i] = scene.active(cell(i));
        const auto block = [&](Cell at) {
            if (at.floor == from.floor && at.x >= origin.x && at.x < origin.x + width && at.y >= origin.y &&
                at.y < origin.y + height)
                free[index(at)] = false;
        };
        for (const auto at : occupied) block(at);
        if (!masked)
            for (const auto& object : scene.objects())
                if (object.blocks_avatars)
                    for (const auto at : scene.footprint(object)) block(at);
        if (!scene.active(from))
            return std::unexpected(Error::Outside);
        const int start = index(from), goal = index(target);
        free[start] = true;
        const auto connected = [&](int at, int direction, Cell next) {
            if (!scene.can_cross(cell(at), next))
                return false;
            return !masked || mask->connections.empty() ||
                   (mask->connections.size() == static_cast<std::size_t>(size) &&
                    (mask->connections[at] & (1 << direction)) != 0);
        };
        const auto bfs = [&](int root, std::vector<int>& parent, std::vector<int>& distance) {
            std::queue<int> queue;
            queue.push(root);
            parent[root] = root;
            distance[root] = 0;
            while (!queue.empty()) {
                const int at = queue.front();
                queue.pop();
                const auto p = cell(at);
                const std::array<Cell, 4> offsets{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};
                for (int direction = 0; direction < 4; ++direction) {
                    const auto offset = offsets[direction];
                    const Cell next{p.x + offset.x, p.y + offset.y, p.floor};
                    if (next.x < origin.x || next.x >= origin.x + width || next.y < origin.y ||
                        next.y >= origin.y + height)
                        continue;
                    const int i = index(next);
                    if (!free[i] || parent[i] >= 0 || !connected(at, direction, next))
                        continue;
                    parent[i] = at;
                    distance[i] = distance[at] + 1;
                    queue.push(i);
                }
            }
        };
        std::vector<int> parent(size, -1), distance(size, -1);
        bfs(start, parent, distance);
        const auto to_start = [&](int end) {
            std::vector<MoveStep> steps;
            for (int at = end; at != start; at = parent[at]) steps.push_back({cell(at), MoveKind::Walk});
            std::ranges::reverse(steps);
            return steps;
        };
        if (parent[goal] >= 0)
            return to_start(goal);
        std::vector<int> other(size, -1), other_distance(size, -1);
        bfs(goal, other, other_distance);
        int exit = start, entry = goal;
        auto best = std::tuple{std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), size, size};
        // For a fixed source row and target cell, vertical distance and the
        // target walk distance are constant. Only the nearest source X can win;
        // equal horizontal distances retain the original walk/index tie order.
        std::vector<int> nearest(size, -1);
        const auto horizontal_score = [&](int a, int x) {
            const int dx = a % width - x;
            return std::tuple{dx * dx, distance[a], a};
        };
        for (int row = 0; row < height; ++row) {
            int previous = -1;
            for (int x = 0; x < width; ++x) {
                const int at = row * width + x;
                if (parent[at] >= 0)
                    previous = at;
                nearest[at] = previous;
            }
            previous = -1;
            for (int x = width - 1; x >= 0; --x) {
                const int at = row * width + x;
                if (parent[at] >= 0)
                    previous = at;
                if (previous >= 0 &&
                    (nearest[at] < 0 || horizontal_score(previous, x) < horizontal_score(nearest[at], x)))
                    nearest[at] = previous;
            }
        }
        for (int b = 0; b < size; ++b)
            if (other[b] >= 0)
                for (int row = 0; row < height; ++row) {
                    const int a = nearest[row * width + b % width];
                    if (a < 0)
                        continue;
                    const auto consider = [&](int candidate) {
                        const int dx = candidate % width - b % width, dy = row - b / width;
                        const auto score =
                            std::tuple{dx * dx + dy * dy, distance[candidate] + other_distance[b], candidate, b};
                        if (score < best && scene.wall_clear_line(cell(candidate), cell(b))) {
                            best = score;
                            exit = candidate;
                            entry = b;
                        }
                    };
                    if (scene.wall_clear_line(cell(a), cell(b)))
                        consider(a);
                    else
                        for (int x = 0; x < width; ++x) {
                            const int candidate = row * width + x;
                            if (parent[candidate] >= 0)
                                consider(candidate);
                        }
                }
        if (std::get<0>(best) == std::numeric_limits<int>::max())
            return std::unexpected(Error::Unreachable);
        auto result = to_start(exit);
        result.push_back({cell(entry), MoveKind::Jump});
        for (int at = entry; at != goal;) {
            at = other[at];
            result.push_back({cell(at), MoveKind::Walk});
        }
        return result;
    }
    MovementMode Navigator::mode() const { return mode_; }
    void Navigator::set_mode(MovementMode mode) {
        if (mode_ != mode) {
            mode_ = mode;
            cancel();
        }
    }
    void Navigator::start(Cell target) {
        target_ = target;
        invalidate_route();
    }
    void Navigator::cancel() {
        target_.reset();
        invalidate_route();
    }
    void Navigator::invalidate_route() {
        route_.clear();
        next_ = 0;
        route_from_.reset();
    }
    void Navigator::arrived(MoveKind kind, MovementClock::time_point now) { ready_ = now + movement_duration(kind); }
    bool Navigator::moving() const { return target_.has_value(); }
    bool Navigator::ready(MovementClock::time_point now) const { return target_ && now >= ready_; }
    std::expected<std::optional<MoveStep>, Error> Navigator::next(const Scene& scene,
                                                                  std::span<const Cell> occupied,
                                                                  MovementClock::time_point now,
                                                                  std::span<const NavigationFloor> navigation) {
        if (!ready(now))
            return std::optional<MoveStep>{};
        if (*target_ == scene.avatar()) {
            cancel();
            return std::optional<MoveStep>{};
        }
        if (!scene.free_cell(*target_, occupied)) {
            cancel();
            return std::unexpected(Error::Occupied);
        }
        switch (mode_) {
            case MovementMode::Teleport:
                return std::optional<MoveStep>{{*target_, MoveKind::Teleport}};
            case MovementMode::Jump:
                return std::optional<MoveStep>{{*target_, MoveKind::Jump}};
            case MovementMode::Pathfinding: {
                if (route_from_ && scene.avatar() != *route_from_) {
                    if (next_ < route_.size() && scene.avatar() == route_[next_].cell)
                        ++next_;
                    else
                        invalidate_route();
                }
                route_from_ = scene.avatar();
                if (next_ >= route_.size() || !scene.free_cell(route_[next_].cell, occupied)) {
                    auto route = movement_route(scene, *target_, occupied, navigation);
                    if (!route) {
                        cancel();
                        return std::unexpected(route.error());
                    }
                    route_ = std::move(*route);
                    next_ = 0;
                }
                return next_ == route_.size() ? std::optional<MoveStep>{} : std::optional<MoveStep>{route_[next_]};
            }
        }
        std::cerr << "Invalid Space movement mode: " << static_cast<int>(mode_) << '\n';
        cancel();
        return std::unexpected(Error::InvalidDocument);
    }
    MotionSample sample_motion(const Motion& motion, int from_elevation, int to_elevation, double t) {
        t = std::clamp(t, 0., 1.);
        if (motion.kind != MoveKind::Jump)
            return {t, 0};
        const double vertical =
            ((motion.to.floor - motion.from.floor) * kFloorHeight + (to_elevation - from_elevation) * kHeightStep) /
            double(kTileHeight);
        const double distance =
            std::hypot(double(motion.to.x - motion.from.x), double(motion.to.y - motion.from.y), vertical);
        const double jump_height = kTileHeight * std::sqrt(std::max(1.0, distance));
        return {t * t * (3 - 2 * t), 4 * t * (1 - t) * jump_height};
    }

    MotionAnimation::MotionAnimation(Motion motion, const Scene& scene, MovementClock::time_point now)
        : motion_(motion)
        , from_elevation_(scene.elevation(motion.from))
        , to_elevation_(scene.elevation(motion.to))
        , started_(now) {}
    Cell MotionAnimation::source() const { return motion_.from; }
    Cell MotionAnimation::destination() const { return motion_.to; }
    bool MotionAnimation::finished(MovementClock::time_point now) const {
        return now - started_ >= movement_duration(motion_.kind);
    }
    MotionPose motion_pose(const Motion& motion, int from_elevation, int to_elevation, double t) {
        const auto [progress, arc] = sample_motion(motion, from_elevation, to_elevation, t);
        const auto blend = [progress](double a, double b) { return std::lerp(a, b, progress); };
        return {blend(motion.from.x, motion.to.x),
                blend(motion.from.y, motion.to.y),
                blend(motion.from.floor, motion.to.floor),
                blend(from_elevation, to_elevation) * kHeightStep * kTileHeight / kSubcells + arc,
                progress};
    }

    ScreenPoint MotionPose::point(Facing camera) const {
        const auto a = project({kSubcells, 0, 0}, camera), b = project({0, kSubcells, 0}, camera);
        return {(x + .5) * a.x + (y + .5) * b.x, (x + .5) * a.y + (y + .5) * b.y - lift};
    }

    double MotionPose::depth(double from, double to) const { return std::lerp(from, to, progress); }

    MotionPose MotionAnimation::pose(MovementClock::time_point now) const {
        const auto duration = movement_duration(motion_.kind).count();
        const double elapsed = std::chrono::duration<double, std::milli>(now - started_).count();
        return motion_pose(motion_, from_elevation_, to_elevation_, duration ? elapsed / duration : 1);
    }

    AvatarFrame
    MotionAnimation::frame(Facing camera, int viewed_floor, Cell origin, MovementClock::time_point now) const {
        const auto sample = pose(now);
        auto point = sample.point(camera);
        point.y += (viewed_floor - sample.floor) * kFloorHeight * kTileHeight / kSubcells;
        const auto depth = [&](Cell c) {
            const auto v = viewed_cell(c, camera), o = viewed_cell(origin, camera);
            return c.floor * kFloorDepth + v.x + v.y - o.x - o.y + 2.9;
        };
        return {point, sample.depth(depth(source()), depth(destination())), sample.floor};
    }
} // namespace driscord::spaces
