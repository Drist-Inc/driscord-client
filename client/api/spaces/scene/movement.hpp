#pragma once

#include "api/spaces/scene/scene.hpp"
#include <chrono>
#include <optional>

namespace driscord::spaces {
    using MovementClock = std::chrono::steady_clock;
    enum class MovementMode
    {
        Teleport,
        Jump,
        Pathfinding
    };
    enum class MoveKind
    {
        Teleport,
        Jump,
        Walk
    };
    struct MoveStep {
        Cell cell;
        MoveKind kind;
    };
    struct NavigationFloor {
        int level;
        FloorBounds bounds;
        std::vector<bool> free;
        std::vector<std::uint8_t> connections;
    };
    struct Motion {
        std::int64_t user_id;
        Cell from, to;
        MoveKind kind;
        std::int64_t layout_revision = 0;
    };
    struct AvatarFrame {
        ScreenPoint point;
        double depth;
        double floor;
    };
    struct MotionSample {
        double progress;
        double lift;
    };
    struct MotionPose {
        double x, y, floor, lift, progress;
        ScreenPoint point(Facing camera) const;
        double depth(double from, double to) const;
    };
    [[nodiscard]] MotionPose motion_pose(const Motion&, int from_elevation, int to_elevation, double t);
    [[nodiscard]] MotionSample sample_motion(const Motion&, int from_elevation, int to_elevation, double t);
    [[nodiscard]] std::chrono::milliseconds movement_duration(MoveKind kind);
    [[nodiscard]] std::expected<std::vector<MoveStep>, Error>
    movement_route(const Scene& scene,
                   Cell target,
                   std::span<const Cell> occupied = {},
                   std::span<const NavigationFloor> navigation = {});

    class Navigator {
    public:
        [[nodiscard]] MovementMode mode() const;
        void set_mode(MovementMode mode);
        void start(Cell target);
        void cancel();
        void invalidate_route();
        void arrived(MoveKind kind, MovementClock::time_point now = MovementClock::now());
        [[nodiscard]] bool moving() const;
        [[nodiscard]] std::optional<Cell> target() const { return target_; }
        [[nodiscard]] bool ready(MovementClock::time_point now = MovementClock::now()) const;
        [[nodiscard]] std::expected<std::optional<MoveStep>, Error>
        next(const Scene& scene,
             std::span<const Cell> occupied,
             MovementClock::time_point now = MovementClock::now(),
             std::span<const NavigationFloor> navigation = {});

    private:
        MovementMode mode_ = MovementMode::Jump;
        std::optional<Cell> target_;
        MovementClock::time_point ready_{};
        std::vector<MoveStep> route_;
        std::size_t next_ = 0;
        std::optional<Cell> route_from_;
    };

    class MotionAnimation {
    public:
        MotionAnimation(Motion motion, const Scene& scene, MovementClock::time_point now = MovementClock::now());
        [[nodiscard]] Cell source() const;
        [[nodiscard]] Cell destination() const;
        [[nodiscard]] bool finished(MovementClock::time_point now = MovementClock::now()) const;
        [[nodiscard]] MotionPose pose(MovementClock::time_point now = MovementClock::now()) const;
        [[nodiscard]] AvatarFrame
        frame(Facing camera, int viewed_floor, Cell origin, MovementClock::time_point now = MovementClock::now()) const;

    private:
        Motion motion_;
        int from_elevation_, to_elevation_;
        MovementClock::time_point started_;
    };
} // namespace driscord::spaces
