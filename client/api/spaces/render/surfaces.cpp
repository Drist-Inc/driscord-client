#include "api/spaces/render/surfaces.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace driscord::spaces::render {
    namespace {
        DepthSurface terrainSurface(const SpaceProjection& view, Cell cell, std::int64_t id) {
            const auto& scene = view.layout();
            const auto viewed = viewed_cell(cell, view.camera());
            const int x = viewed.x * kSubcells, y = viewed.y * kSubcells;
            const int height = scene.elevation(cell) * kHeightStep;
            const auto terrain = scene.terrain_appearance(scene.terrain(cell));
            const auto sides = scene.ground_sides(cell, view.camera());
            const auto top = view.groundTop(cell);
            const double shift = view.floorOffset(view.viewedFloor()) - view.floorOffset(cell.floor);
            const auto point = [=](int dx, int dy, int below = 0) {
                const Position at{x + dx, y + dy, height - below};
                const auto screen = project(at);
                return DepthPoint{{screen.x, screen.y + shift},
                                  viewDepth(at, Facing::NorthEast) + 2 * cell.floor * kFloorHeight};
            };
            std::vector<DepthFace> faces;
            appendDepthQuad(faces,
                            {point(0, 0), point(kSubcells, 0), point(kSubcells, kSubcells), point(0, kSubcells)});
            int thickness = 0;
            for (const auto& face : sides.east) {
                const int bottom = face.offset + face.height;
                thickness = std::max(thickness, bottom);
                appendDepthQuad(faces,
                                {point(kSubcells, 0, face.offset),
                                 point(kSubcells, kSubcells, face.offset),
                                 point(kSubcells, kSubcells, bottom),
                                 point(kSubcells, 0, bottom)});
            }
            for (const auto& face : sides.south) {
                const int bottom = face.offset + face.height;
                thickness = std::max(thickness, bottom);
                appendDepthQuad(faces,
                                {point(0, kSubcells, face.offset),
                                 point(kSubcells, kSubcells, face.offset),
                                 point(kSubcells, kSubcells, bottom),
                                 point(0, kSubcells, bottom)});
            }
            return {
                {cell.floor, DepthKind::Ground, id},
                {top.x - kTileWidth / 2, top.y, kTileWidth, kTileHeight + thickness * double(kTileHeight) / kSubcells},
                view.cellDepth(cell),
                !terrain.translucent,
                [faces = std::move(faces)](ScreenPoint point) { return faceDepth(faces, point); }};
        }

        DepthSurface spriteSurface(const DrawObject& object,
                                   Pixels image,
                                   bool encoded,
                                   Bounds bounds,
                                   double layer,
                                   Facing camera,
                                   int priority,
                                   bool opaque,
                                   std::vector<DepthSurface> screens) {
            const auto anchor = viewDepth(object.position, camera) + priority;
            return {
                {object.floor, DepthKind::Object, object.id},
                bounds,
                layer,
                opaque,
                [bounds, image = std::move(image), anchor, encoded, screens = std::move(screens)](ScreenPoint point) {
                    const ScreenPoint uv{point.x - bounds.x, point.y - bounds.y};
                    const int x = static_cast<int>(std::floor(uv.x * image.width / bounds.w));
                    const int y = static_cast<int>(std::floor(uv.y * image.height / bounds.h));
                    const auto pixel = image.pixel(x, y);
                    if (!(pixel >> 24))
                        return kEmptyDepth;
                    double depth = encoded ? spritePixelDepth(pixel, anchor, anchor) : anchor;
                    for (const auto& screen : screens) depth = std::max(depth, screen.sample(point));
                    return depth;
                }};
        }

        DepthSurface screenSurface(const DrawObject& object,
                                   const CatalogScreen& screen,
                                   int index,
                                   double scale,
                                   Bounds bounds,
                                   double layer,
                                   Facing camera,
                                   int priority) {
            const auto anchor = viewDepth(object.position, camera) + priority;
            std::array<DepthPoint, 4> quad;
            for (std::size_t i = 0; i < quad.size(); ++i)
                quad[i] = {{bounds.x + screen.quad[i].x / scale, bounds.y + screen.quad[i].y / scale},
                           anchor + (screen.depth ? (*screen.depth)[i] : 0)};
            std::vector<DepthFace> faces;
            appendDepthQuad(faces, quad);
            return {screenDepthKey(object.floor, object.id, index),
                    bounds,
                    layer,
                    false,
                    [faces = std::move(faces)](ScreenPoint point) { return faceDepth(faces, point); }};
        }
    } // namespace

    int groundIndex(const Scene& scene, Cell cell) {
        const auto origin = scene.origin(cell.floor);
        return (cell.y - origin.y) * scene.width(cell.floor) + cell.x - origin.x;
    }
    Bounds
    objectBounds(const SpaceProjection& projection, const DrawObject& object, const CatalogView& view, int scale) {
        auto position = object.position;
        position.z -= object.floor * kFloorHeight;
        const auto at = projection.project(position);
        const double shift = projection.floorOffset(projection.viewedFloor()) - projection.floorOffset(object.floor);
        return {at.x - view.image.pivot_x / double(scale),
                at.y + shift - view.image.pivot_y / double(scale),
                view.image.width / double(scale),
                view.image.height / double(scale)};
    }
    void addSceneSurfaces(SpaceDepth& depth,
                          const SpaceProjection& projection,
                          const GroupLayout& groups,
                          const ImageSource& load,
                          const std::function<bool(int)>& opaque) {
        const auto& scene = projection.layout();
        const auto catalog = scene.catalog();
        if (!catalog)
            return;
        for (int floor : scene.floors()) {
            const auto origin = scene.origin(floor);
            const int width = scene.width(floor);
            for (int y = 0; y < scene.height(floor); ++y)
                for (int x = 0; x < width; ++x) {
                    Cell cell{origin.x + x, origin.y + y, floor};
                    if (scene.active(cell))
                        depth.add(terrainSurface(projection, cell, y * width + x));
                }
        }
        for (const auto& object : scene.draw_objects(projection.camera())) {
            const auto* view = catalog->view(object.asset, object.facing, object.mirrored, object.style);
            if (!view)
                continue;
            const auto bounds = objectBounds(projection, object, *view, catalog->scale);
            const auto layer = groupedObjectDepth(projection, groups, object);
            const int priority = scene.object(object.id)->draw_priority;
            std::vector<DepthSurface> screens;
            for (std::size_t i = 0; i < view->screens.size(); ++i) {
                screens.push_back(screenSurface(object,
                                                view->screens[i],
                                                int(i),
                                                catalog->scale,
                                                bounds,
                                                layer,
                                                projection.camera(),
                                                priority));
                depth.add(screens.back());
            }
            depth.add(spriteSurface(object,
                                    load(view->hit_image().source),
                                    view->coverage.has_value(),
                                    bounds,
                                    layer,
                                    projection.camera(),
                                    priority,
                                    opaque(object.id),
                                    std::move(screens)));
        }
    }
} // namespace driscord::spaces::render
