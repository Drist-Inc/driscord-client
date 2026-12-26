#pragma once

#include "api/spaces/render/depth.hpp"
#include "api/spaces/render/pixels.hpp"
#include "api/spaces/render/projection.hpp"
#include "api/spaces/scene/wall_rooms.hpp"

namespace driscord::spaces::render {
    inline constexpr int kWallAlongX = 0, kWallAlongY = 1;
    inline constexpr int kAvatarWidth = 44, kAvatarHeight = 54;
    inline constexpr double kGroundClearanceDepth = .1, kGhostDoorDepthOffset = .05, kGhostedOpacity = .2;
    inline constexpr std::int64_t kCornerFootIdBase = std::numeric_limits<int>::max();
    struct WallOpening {
        int left, bottom, right, top;
    };
    constexpr WallOpening kDefaultDoorOpening{2, 0, 14, 28};
    constexpr WallOpening wallOpening(const std::array<int, 4>& bounds) {
        const auto [left, bottom, right, top] = bounds;
        return {left, bottom, right, top};
    }
    constexpr Position wallOffset(int axis, int along, int across, int height) {
        return axis == kWallAlongX ? Position{along, across, height} : Position{across, along, height};
    }
    constexpr Position wallPosition(const Wall& wall, int along, int across, int height) {
        auto point = wallOffset(wall.axis, along, across, height);
        point.x += wall.cell.x * kSubcells;
        point.y += wall.cell.y * kSubcells;
        return point;
    }

    // Pointer coordinates relative to the projected tile centre or wall base.
    Wall nearestEdge(Cell cell, Facing camera, ScreenPoint delta);
    int visibleWallSide(int axis, Facing camera);
    ScreenPoint faceCoordinates(int axis, Facing camera, int side, ScreenPoint delta);

    using WallEdge = std::tuple<int, int, int, int>;

    struct WallSpan {
        int base;
        int height;
        bool operator==(const WallSpan&) const = default;
    };
    using WallSpans = std::map<WallEdge, WallSpan>;

    struct WallEnd {
        int offset;
        int slope;
        bool exposed;

        constexpr int at(int across) const { return offset + slope * across; }
    };

    struct WallProfile {
        WallEnd start;
        WallEnd end;
        int axis;
        int height;
        Facing camera;
        bool nearEnd;
        bool positiveSide;

        constexpr const WallEnd& foregroundEnd() const { return nearEnd ? end : start; }
        constexpr int visibleFace() const { return positiveSide ? kWallHalfThickness : -kWallHalfThickness; }
        ScreenPoint point(int along, int across, int z) const;
    };

    struct WallFixture {
        std::string kind;
        WallOpening aperture = kDefaultDoorOpening;
        int doorId = 0;
        bool open = false;

        constexpr bool cutsOpening() const { return !kind.empty(); }
        constexpr bool closedDoor() const { return kind == "door" && !open; }
    };

    struct WallPlan {
        WallProfile profile;
        WallFixture fixture;
        int base;
        ScreenPoint origin;
        double layer;
        std::optional<Cell> corner;
        Bounds bounds;
        Bounds crop;
        Bounds ghost;
    };
    // All coordinates are local to the raster, except face, hole and leaf
    // rectangles which use the texture transform (subcells).
    struct WallPainting {
        using Quad = std::array<ScreenPoint, 4>;
        std::array<double, 6> transform;
        GridRect face, hole, leaf;
        std::vector<Quad> end, top, edges;
    };
    WallPainting wallPainting(const WallProfile&, const WallFixture&, Bounds bounds, bool ghost = false);
    enum class WallPart
    {
        Face,
        Tip,
        Leaf
    };
    struct WallPiece {
        DepthKey key;
        WallPart part;
        Bounds bounds;
        double layer;
    };
    std::vector<WallPiece> wallPieces(const SpaceProjection&, const Wall&, const WallPlan&);
    DepthSurface
    wallDepthSurface(const Wall&, const WallPlan&, const WallPiece&, Pixels raster = {}, std::string profile = {});
    WallSpans wallSpans(const Scene&, const std::set<int>&);
    WallPlan planWall(const SpaceProjection&, const Wall&, const WallSpans&);
    double wallLayer(const SpaceProjection&, const Wall&);
    int attachedWall(const Scene&, int object);
    class WallVisibility {
    public:
        explicit WallVisibility(const SpaceProjection&);
        std::set<int> shortened(const SpaceProjection&, std::span<const Cell> observers) const;

    private:
        struct Occluder {
            int wall;
            double depth;
            std::vector<std::array<ScreenPoint, 4>> faces;
        };
        WallRooms m_rooms;
        std::vector<Occluder> m_occluders;
        std::map<std::tuple<int, int, int>, std::vector<std::size_t>> m_bins;
    };

    enum class WallMode
    {
        Full,
        Cutaway,
        Low
    };
    Cell wallTarget(const Scene&, std::optional<Cell> navigationGoal, std::optional<Cell> step);

    // One instance per layout and camera. Only a change to the actual set
    // of shortened walls requires new wall surfaces and depth masks.
    class WallCutaways {
    public:
        bool update(const SpaceProjection&, WallMode, std::span<const Cell> observers);
        bool initialized() const { return m_mode.has_value(); }
        const std::set<int>& shortened() const { return m_shortened; }

    private:
        std::optional<WallMode> m_mode;
        std::optional<WallVisibility> m_visibility;
        std::vector<Cell> m_observers;
        std::set<int> m_shortened;
    };
} // namespace driscord::spaces::render
