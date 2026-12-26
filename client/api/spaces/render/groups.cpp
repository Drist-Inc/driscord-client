#include "api/spaces/render/surfaces.hpp"
#include "api/spaces/render/walls.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace driscord::spaces::render {
    namespace {
        GridRect viewedRect(std::span<const Cell> cells, Facing camera) {
            GridRect result;
            for (const auto cell : cells) {
                const auto point = viewed_cell(cell, camera);
                result = result.united(GridRect(point.x, point.y, 1, 1));
            }
            return result;
        }

        int objectId(DepthKey key) {
            return key.kind == DepthKind::Screen ? static_cast<int>(key.id / kDepthScreensPerObject)
                                                 : static_cast<int>(key.id);
        }
    } // namespace

    GroupLayout tileGroups(const Scene& scene, Facing camera) {
        GroupLayout result;
        std::map<int, GridRect> bounds;
        for (const int floor : scene.floors()) {
            const auto origin = scene.origin(floor);
            const int right = origin.x + scene.width(floor) - 1, bottom = origin.y + scene.height(floor) - 1;
            const std::array<Cell, 4> corners{{origin, {right, origin.y}, {right, bottom}, {origin.x, bottom}}};
            auto r = viewedRect(corners, camera);
            bounds[floor] = {r.x - 1, r.y - 1, r.w + 2, r.h + 2};
        }
        const auto catalog = scene.catalog();
        const auto addCoverage = [&](const Object& parent, std::span<const Cell> cells) {
            if (cells.empty())
                return;
            const GroundTransform transform{std::get<GroundPlacement>(parent.placement), scene.mirror_x_sum(parent)};
            auto& rectangle = result.objects[parent.id];
            for (const auto cell : cells) {
                const auto point = viewed_cell(transform.cell(cell), camera);
                rectangle = rectangle.united({point.x, point.y, 1, 1});
            }
        };
        for (const auto& object : scene.objects()) {
            if (const auto* attachment = std::get_if<Attachment>(&object.placement)) {
                const auto& parent = *scene.object(attachment->parent);
                if (std::holds_alternative<GroundPlacement>(parent.placement)) {
                    const auto& slot = scene.support_slots(parent.asset)[attachment->slot];
                    addCoverage(parent, slot.render_coverage);
                }
            } else if (std::holds_alternative<GroundPlacement>(object.placement)) {
                auto& rectangle = result.objects[object.id];
                rectangle = rectangle.united(viewedRect(scene.wall_clearance_cells(object), camera));
                if (catalog)
                    addCoverage(object, catalog->items.at(object.asset).render_coverage);
            }
        }

        std::map<int, std::vector<GridRect>> rectangles;
        for (const auto& object : scene.objects()) {
            if (const auto* attachment = std::get_if<Attachment>(&object.placement)) {
                if (const auto parent = result.objects.find(attachment->parent); parent != result.objects.end())
                    result.objects[object.id] = parent->second;
            } else if (const auto* ground = std::get_if<GroundPlacement>(&object.placement)) {
                const auto rectangle = result.objects.at(object.id);
                const int floor = ground->cell.floor;
                bounds[floor] = bounds[floor].united(rectangle);
                rectangles[floor].push_back(rectangle);
            }
        }
        for (const auto& [floor, rectangle] : bounds)
            result.floors.emplace(floor, TileGroupOrder{rectangle, rectangles[floor]});
        return result;
    }

    double groupedObjectDepth(const SpaceProjection& view, const GroupLayout& order, const DrawObject& draw) {
        const auto& scene = view.layout();
        const auto camera = view.camera();
        const auto& source = *scene.object(draw.id);
        const auto* attachment = std::get_if<Attachment>(&source.placement);
        const auto& root = attachment ? *scene.object(attachment->parent) : source;
        if (const auto* mount = std::get_if<WallMount>(&root.placement)) {
            const auto* wall = scene.wall(mount->wall);
            const auto normal = rotated(wall->axis == 0 ? Position{0, 1, 0} : Position{1, 0, 0}, camera);
            const int front = normal.x + normal.y > 0 ? 1 : 0;
            const auto& item = scene.catalog()->items.at(root.asset);
            const int side = item.wall_kind == "decoration" && mount->side != front ? -1 : 1;
            return view.wallDepth(*wall) +
                   side * (.02 + .05 * (draw.depth - std::floor(draw.depth))) * view.tileStep(wall->cell);
        }

        const auto rectangle = order.objects.find(draw.id);
        const auto floor = order.floors.find(draw.floor);
        if (rectangle == order.objects.end() || floor == order.floors.end())
            return draw.floor * kFloorDepth + draw.depth - view.depthOrigin() + 1;
        const int priority = source.draw_priority;
        const double tie = .2 + .18 * (priority + 1) + .2 * (draw.depth - std::floor(draw.depth));
        return draw.floor * kFloorDepth + floor->second.contentLayer(rectangle->second.bottomRight(), tie) + 2;
    }

    bool groupConflict(const Scene& scene,
                       Facing camera,
                       const GroupLayout& groups,
                       const SpaceDepth& depth,
                       DepthKey a,
                       DepthKey b) {
        if (a.floor != b.floor)
            return false;
        if ((a.kind == DepthKind::Wall && b.kind == DepthKind::Ground) ||
            (a.kind == DepthKind::Ground && b.kind == DepthKind::Wall))
            return true;
        const auto objectKind = [](DepthKind kind) { return kind == DepthKind::Object || kind == DepthKind::Screen; };
        if (!objectKind(a.kind) && !objectKind(b.kind))
            return false;

        const auto findObject = [&](DepthKey key) {
            return objectKind(key.kind) ? groups.objects.find(objectId(key)) : groups.objects.end();
        };
        auto ai = findObject(a);
        if (ai == groups.objects.end()) {
            std::swap(a, b);
            ai = findObject(a);
        }
        const auto floor = groups.floors.find(a.floor);
        if (ai == groups.objects.end() || floor == groups.floors.end())
            return false;
        const auto& order = floor->second;
        const int group = order.group(ai->second.topLeft());
        const auto bi = findObject(b);
        if (bi != groups.objects.end()) {
            if (objectId(a) == objectId(b))
                return false;
            return order.group(bi->second.topLeft()) == group;
        }
        const Wall* wall = nullptr;
        if (b.kind == DepthKind::Wall) {
            if (const auto* surface = depth.surface(b))
                wall = scene.wall(surface->wall);
        } else if (objectKind(b.kind)) {
            if (const int id = attachedWall(scene, objectId(b)))
                wall = scene.wall(id);
        }
        if (wall) {
            auto adjacent = wall->cell;
            if (wall->axis == 0)
                --adjacent.y;
            else
                --adjacent.x;
            const auto first = viewed_cell(wall->cell, camera), second = viewed_cell(adjacent, camera);
            return order.group({first.x, first.y}) == group && order.group({second.x, second.y}) == group;
        }
        if (b.kind == DepthKind::Ground) {
            const int width = scene.width(b.floor);
            const auto origin = scene.origin(b.floor);
            const Cell cell{origin.x + static_cast<int>(b.id % width),
                            origin.y + static_cast<int>(b.id / width),
                            b.floor};
            const auto view = viewed_cell(cell, camera);
            const auto* source = scene.object(objectId(a));
            if (const auto* attachment = std::get_if<Attachment>(&source->placement))
                source = scene.object(attachment->parent);
            const auto support = scene.footprint(*source);
            return order.group({view.x, view.y}) == group && !support.empty() &&
                   scene.elevation(cell) > scene.elevation(support.front());
        }
        return false;
    }
} // namespace driscord::spaces::render
