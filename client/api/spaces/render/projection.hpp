#pragma once

#include "api/spaces/render/geometry.hpp"
#include "api/spaces/scene/scene.hpp"
#include <map>
#include <span>

namespace driscord::spaces::render {
    class TileGroupOrder {
    public:
        TileGroupOrder(GridRect bounds, std::span<const GridRect> rectangles);
        int group(Cell cell) const;
        int sequence(Cell cell) const;
        double groundLayer(Cell cell) const;
        double contentLayer(Cell cell, double tie) const;
        double wallLayer(Cell near, Cell far) const;
        double tileStep(Cell cell) const;

    private:
        int index(Cell cell) const;
        GridRect m_bounds;
        std::vector<int> m_groups;
        std::vector<int> m_sequence;
        std::vector<int> m_groupFirst, m_groupSize, m_groupOrdinal;
        double m_scale = 1;
    };

    class SpaceProjection {
    public:
        SpaceProjection(const Scene& scene,
                        const std::map<int, double>& floorOffsets,
                        Facing camera,
                        int viewedFloor,
                        const std::map<int, TileGroupOrder>* groups = nullptr);
        constexpr Facing camera() const { return m_camera; }
        constexpr int viewedFloor() const { return m_viewedFloor; }
        constexpr const Scene& layout() const { return m_scene; }
        Cell origin() const;
        ScreenPoint project(Position position) const;
        ScreenPoint groundTop(Cell cell) const;
        double cellDepth(Cell cell) const;
        double contentDepth(Cell cell, double tie = .9) const;
        double tileStep(Cell cell) const;
        double wallDepth(const Wall& wall) const;
        double depthOrigin() const;
        double floorOffset(double floor) const;

    private:
        const Scene& m_scene;
        const std::map<int, double>& m_floorOffsets;
        Facing m_camera;
        int m_viewedFloor;
        const std::map<int, TileGroupOrder>* m_groups;
    };
} // namespace driscord::spaces::render
