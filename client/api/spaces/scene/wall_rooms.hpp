#pragma once

#include "api/spaces/scene/document.hpp"

namespace driscord::spaces {
    enum class PhysicalRoomKind
    {
        Chamber,
        Corridor
    };
    struct PhysicalRoom {
        int id;
        int floor;
        std::vector<Cell> cells;
        PhysicalRoomKind kind = PhysicalRoomKind::Chamber;
    };
    struct WallRoomSides {
        int wall;
        int axis;
        std::array<int, 2> rooms;
        int surrounding_side = -1;
    };
    struct WallGap {
        std::vector<GridEdge> edges;
    };
    struct PhysicalPortal {
        std::array<int, 2> rooms;
        std::vector<GridEdge> edges;
    };

    class WallRooms {
    public:
        explicit WallRooms(std::span<const Wall> walls);
        [[nodiscard]] std::span<const PhysicalRoom> rooms() const;
        [[nodiscard]] std::span<const WallRoomSides> sides() const;
        [[nodiscard]] std::span<const WallGap> gaps() const;
        [[nodiscard]] std::span<const PhysicalPortal> portals() const;
        [[nodiscard]] int room_at(Cell cell) const;
        [[nodiscard]] std::vector<int> front_walls(Facing camera, std::span<const Cell> occupants) const;

    private:
        struct Floor {
            Cell origin;
            int width, height;
            std::vector<int> labels;
        };
        std::vector<Floor> floors_;
        std::vector<PhysicalRoom> rooms_;
        std::vector<WallRoomSides> sides_;
        std::vector<WallGap> gaps_;
        std::vector<PhysicalPortal> portals_;
    };
} // namespace driscord::spaces
