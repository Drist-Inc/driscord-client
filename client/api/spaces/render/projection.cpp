#include "api/spaces/render/projection.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>

namespace driscord::spaces::render {
    TileGroupOrder::TileGroupOrder(GridRect bounds, std::span<const GridRect> rectangles)
        : m_bounds(bounds)
        , m_groups(bounds.width() * bounds.height(), -1)
        , m_sequence(m_groups.size(), -1) {
        std::vector<GridRect> groups;
        for (auto rectangle : rectangles) {
            if (rectangle.width() == 1 && rectangle.height() == 1)
                continue;
            for (auto it = groups.begin(); it != groups.end();) {
                if (!it->intersects(rectangle)) {
                    ++it;
                    continue;
                }
                rectangle = rectangle.united(*it);
                groups.erase(it);
                it = groups.begin();
            }
            groups.push_back(rectangle);
        }
        for (std::size_t id = 0; id < groups.size(); ++id) {
            const auto region = groups[id].intersected(bounds);
            for (int y = region.top(); y <= region.bottom(); ++y)
                for (int x = region.left(); x <= region.right(); ++x) m_groups[index({x, y})] = static_cast<int>(id);
        }
        for (int y = bounds.top(); y <= bounds.bottom(); ++y)
            for (int x = bounds.left(); x <= bounds.right(); ++x) {
                auto& group = m_groups[index({x, y})];
                if (group < 0) {
                    group = static_cast<int>(groups.size());
                    groups.emplace_back(x, y, 1, 1);
                }
            }

        std::vector<std::set<int>> dependents(groups.size());
        std::vector<int> pending(groups.size());
        m_groupFirst.resize(groups.size());
        m_groupSize.resize(groups.size());
        m_groupOrdinal.resize(groups.size());
        m_scale = std::min(1., (driscord::spaces::kFloorDepth / 2.) / groups.size());
        for (int y = bounds.top(); y <= bounds.bottom(); ++y)
            for (int x = bounds.left(); x <= bounds.right(); ++x) {
                const int from = group({x, y});
                for (const Cell next : {Cell(x + 1, y), Cell(x, y + 1)}) {
                    const int to = group(next);
                    if (to >= 0 && to != from && dependents[from].insert(to).second)
                        ++pending[to];
                }
            }

        std::set<std::pair<int, int>> ready;
        const auto enqueue = [&](int id) { ready.emplace(groups[id].left() + groups[id].top(), id); };
        for (std::size_t id = 0; id < groups.size(); ++id)
            if (!pending[id])
                enqueue(static_cast<int>(id));
        int sequence = 0;
        int ordinal = 0;
        while (!ready.empty()) {
            const int id = ready.begin()->second;
            ready.erase(ready.begin());
            const auto region = groups[id].intersected(bounds);
            m_groupFirst[id] = sequence;
            m_groupSize[id] = region.width() * region.height();
            m_groupOrdinal[id] = ordinal++;
            // Within a rectangle, each tile's north and west neighbors have already been drawn.
            for (int y = region.top(); y <= region.bottom(); ++y)
                for (int x = region.left(); x <= region.right(); ++x) m_sequence[index({x, y})] = sequence++;
            for (const int next : dependents[id])
                if (--pending[next] == 0)
                    enqueue(next);
        }
        // Keep malformed or cyclic input bounded and deterministic.
        for (std::size_t id = 0; id < groups.size(); ++id) {
            if (m_groupSize[id] != 0)
                continue;
            const auto region = groups[id].intersected(bounds);
            m_groupFirst[id] = sequence;
            m_groupSize[id] = region.width() * region.height();
            m_groupOrdinal[id] = ordinal++;
            for (int y = region.top(); y <= region.bottom(); ++y)
                for (int x = region.left(); x <= region.right(); ++x) m_sequence[index({x, y})] = sequence++;
        }
    }

    int TileGroupOrder::index(Cell cell) const {
        return (cell.y - m_bounds.top()) * m_bounds.width() + cell.x - m_bounds.left();
    }
    int TileGroupOrder::group(Cell cell) const { return m_bounds.contains(cell) ? m_groups[index(cell)] : -1; }
    int TileGroupOrder::sequence(Cell cell) const { return m_bounds.contains(cell) ? m_sequence[index(cell)] : -1; }
    double TileGroupOrder::groundLayer(Cell cell) const {
        const int id = group(cell);
        return (m_groupOrdinal[id] + .4 * (sequence(cell) - m_groupFirst[id] + 1) / (m_groupSize[id] + 1)) * m_scale;
    }
    double TileGroupOrder::contentLayer(Cell cell, double tie) const {
        const int id = group(cell);
        return (m_groupOrdinal[id] + .5 + .4 * (sequence(cell) - m_groupFirst[id] + tie) / (m_groupSize[id] + 1)) *
               m_scale;
    }
    double TileGroupOrder::wallLayer(Cell near, Cell far) const {
        const int id = group(near);
        return group(far) == id ? contentLayer(near, 0) : (m_groupOrdinal[id] - .05) * m_scale;
    }
    double TileGroupOrder::tileStep(Cell cell) const { return .4 * m_scale / (m_groupSize[group(cell)] + 1); }

    SpaceProjection::SpaceProjection(const Scene& scene,
                                     const std::map<int, double>& floorOffsets,
                                     Facing camera,
                                     int viewedFloor,
                                     const std::map<int, TileGroupOrder>* groups)
        : m_scene(scene)
        , m_floorOffsets(floorOffsets)
        , m_camera(camera)
        , m_viewedFloor(viewedFloor)
        , m_groups(groups) {}

    Cell SpaceProjection::origin() const { return m_scene.origin(); }
    ScreenPoint SpaceProjection::project(Position position) const {
        return driscord::spaces::project(position, m_camera);
    }

    ScreenPoint SpaceProjection::groundTop(Cell cell) const {
        auto point = project({cell.x * kSubcells + kSubcells / 2,
                              cell.y * kSubcells + kSubcells / 2,
                              m_scene.elevation(cell) * kHeightStep});
        point.y += floorOffset(m_viewedFloor) - floorOffset(cell.floor) - kTileHeight / 2.0;
        return point;
    }

    double SpaceProjection::depthOrigin() const {
        const auto view = viewed_cell(origin(), m_camera);
        return view.x + view.y;
    }

    double SpaceProjection::cellDepth(Cell cell) const {
        const auto view = viewed_cell(cell, m_camera);
        if (m_groups) {
            const auto floor = m_groups->find(cell.floor);
            if (floor != m_groups->end())
                if (const int sequence = floor->second.sequence({view.x, view.y}); sequence >= 0)
                    return cell.floor * kFloorDepth + floor->second.groundLayer({view.x, view.y}) + 2;
        }
        return cell.floor * kFloorDepth + view.x + view.y - depthOrigin() + 2;
    }

    double SpaceProjection::contentDepth(Cell cell, double tie) const {
        const auto view = viewed_cell(cell, m_camera);
        if (m_groups) {
            const auto floor = m_groups->find(cell.floor);
            if (floor != m_groups->end() && floor->second.group({view.x, view.y}) >= 0)
                return cell.floor * kFloorDepth + floor->second.contentLayer({view.x, view.y}, tie) + 2;
        }
        return cellDepth(cell) + tie;
    }

    double SpaceProjection::tileStep(Cell cell) const {
        const auto view = viewed_cell(cell, m_camera);
        if (m_groups) {
            const auto floor = m_groups->find(cell.floor);
            if (floor != m_groups->end() && floor->second.group({view.x, view.y}) >= 0)
                return floor->second.tileStep({view.x, view.y});
        }
        return 1;
    }

    double SpaceProjection::wallDepth(const Wall& wall) const {
        Cell a = wall.cell, b = a;
        if (wall.axis == 0)
            --a.y;
        else
            --a.x;
        const auto va = viewed_cell(a, m_camera), vb = viewed_cell(b, m_camera);
        const auto near = va.x + va.y > vb.x + vb.y ? a : b;
        const auto far = near == a ? b : a;
        if (m_groups) {
            const auto floor = m_groups->find(wall.cell.floor);
            const auto vn = viewed_cell(near, m_camera), vf = viewed_cell(far, m_camera);
            if (floor != m_groups->end() && floor->second.group({vn.x, vn.y}) >= 0)
                return wall.cell.floor * kFloorDepth + floor->second.wallLayer({vn.x, vn.y}, {vf.x, vf.y}) + 2;
        }
        return cellDepth(near) - .25;
    }

    double SpaceProjection::floorOffset(double floor) const {
        if (m_floorOffsets.empty())
            return 0;
        const auto upper = m_floorOffsets.lower_bound(static_cast<int>(std::ceil(floor)));
        if (upper == m_floorOffsets.begin())
            return upper->second;
        if (upper == m_floorOffsets.end())
            return m_floorOffsets.rbegin()->second;
        const auto lower = std::prev(upper);
        return lower->second + (upper->second - lower->second) * (floor - lower->first) / (upper->first - lower->first);
    }
} // namespace driscord::spaces::render
