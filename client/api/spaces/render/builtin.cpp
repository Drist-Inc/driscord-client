#include "api/spaces/render/builtin.hpp"
#include "api/spaces/render/walls.hpp"
#include <algorithm>
#include <cmath>

namespace driscord::spaces::render {
    namespace {
        constexpr double kDepthSeparation = .004;
        constexpr double kWallBarrierPadding = 4;
        constexpr double kWallBarrierHeight = 2 * kWallHeight;

        struct ObjectLayer {
            std::size_t record;
            int id, floor, priority;
            Bounds bounds;
            double level, depth, minimum, maximum;
            std::vector<int> rearWalls;
        };

        struct WallLayer {
            Bounds bounds;
            double depth;
            int id;
        };

        Bounds wallOrderBounds(const Wall& wall, const SpaceProjection& view) {
            const int x = wall.cell.x * kSubcells, y = wall.cell.y * kSubcells;
            const int z = view.layout().wall_base(wall) - wall.cell.floor * kFloorHeight;
            const auto a = view.project({x, y, z});
            const auto b = view.project({x + (wall.axis == 0) * kSubcells, y + (wall.axis == 1) * kSubcells, z});
            const double offset = view.floorOffset(view.viewedFloor()) - view.floorOffset(wall.cell.floor);
            // Full walls keep ordering stable while avatar cutaways change the visible height.
            return {std::min(a.x, b.x) - kWallBarrierPadding,
                    std::min(a.y, b.y) + offset - kWallBarrierHeight - kWallBarrierPadding,
                    std::abs(a.x - b.x) + 2 * kWallBarrierPadding,
                    std::abs(a.y - b.y) + kWallBarrierHeight + 2 * kWallBarrierPadding};
        }
        bool overlap(const ObjectLayer& a, const ObjectLayer& b) {
            return a.floor == b.floor && a.level == b.level && a.bounds.intersects(b.bounds);
        }

        void orderOverlappingObjects(std::vector<ObjectLayer>& objects) {
            std::ranges::sort(objects, std::less<>{}, [](const ObjectLayer& object) {
                return std::tuple{object.floor, object.level, object.priority, object.depth, object.id};
            });
            // Keep support and wall constraints while applying each priority to the whole sprite.
            for (std::size_t i = objects.size(); i-- > 0;) {
                auto& back = objects[i];
                for (std::size_t j = i + 1; j < objects.size(); ++j) {
                    const auto& front = objects[j];
                    if (back.depth >= front.depth && overlap(back, front))
                        back.depth = std::max(back.minimum, front.depth - kDepthSeparation);
                }
            }
            for (std::size_t i = 0; i < objects.size(); ++i) {
                auto& front = objects[i];
                for (std::size_t j = 0; j < i; ++j) {
                    const auto& back = objects[j];
                    if (front.depth <= back.depth && overlap(front, back))
                        front.depth = std::min(front.maximum, back.depth + kDepthSeparation);
                }
            }
        }
        double panelDepthSlope(const DrawObject& object, Facing camera) {
            const auto axis = rotated(object.depth_axis, camera);
            const auto projected = project(object.depth_axis, camera);
            return projected.x == 0 ? 0 : (axis.x + axis.y) / (projected.x * kSubcells);
        }

        BuiltinSprite builtinSprite(const SpaceProjection& view, const DrawObject& object) {
            BuiltinSprite sprite{};
            sprite.layer = object.floor * kFloorDepth + object.depth - view.depthOrigin() + 1;
            auto world = object.position;
            world.z -= object.floor * kFloorHeight;
            auto at = view.project(world);
            at.y += view.floorOffset(view.viewedFloor()) - view.floorOffset(object.floor);
            sprite.bounds = {at.x - kSpritePivotX, at.y - kSpritePivotY, kSpriteWidth, kSpriteHeight};
            auto monitor = view.layout().monitor_geometry(object.id, view.camera());
            if (!monitor)
                return sprite;

            auto& corners = monitor->corners;
            if (corners[1].x < corners[0].x) {
                std::swap(corners[0], corners[1]);
                std::swap(corners[2], corners[3]);
            }
            const auto anchor = view.project(object.position);
            for (auto& p : corners) {
                p.x += at.x - anchor.x;
                p.y += at.y - anchor.y;
            }
            ScreenPoint base{(corners[2].x + corners[3].x) / 2,
                             (corners[2].y + corners[3].y) / 2 - view.project({0, 0, monitor->stand_height}).y};
            double left = base.x - 13, right = base.x + 13, top = corners[0].y, bottom = base.y + 3;
            for (auto point : corners) {
                left = std::min(left, point.x);
                right = std::max(right, point.x);
                top = std::min(top, point.y);
                bottom = std::max(bottom, point.y);
            }
            sprite.bounds = {left, top, std::max(1., right - left), std::max(1., bottom - top)};
            for (auto& p : corners) {
                p.x -= left;
                p.y -= top;
            }
            sprite.panel = BuiltinPanel{corners, {base.x - left, base.y - top}, monitor->front};
            return sprite;
        }
    } // namespace

    std::vector<BuiltinSprite> builtinSprites(const SpaceProjection& projection, std::span<const DrawObject> draw) {
        const auto& scene = projection.layout();
        std::vector<BuiltinSprite> result;
        std::set<int> priorityFloors, affectedFloors;
        for (const auto& object : draw) {
            result.push_back(builtinSprite(projection, object));
            if (scene.object(object.id)->draw_priority)
                priorityFloors.insert(object.floor);
            if (panelDepthSlope(object, projection.camera()) != 0)
                affectedFloors.insert(object.floor);
        }
        affectedFloors.insert(priorityFloors.begin(), priorityFloors.end());
        if (affectedFloors.empty())
            return result;
        std::map<int, std::vector<WallLayer>> walls;
        for (const auto& wall : scene.walls())
            if (affectedFloors.contains(wall.cell.floor))
                walls[wall.cell.floor].push_back(
                    {wallOrderBounds(wall, projection), wallLayer(projection, wall), wall.id});

        std::vector<ObjectLayer> layers;
        for (std::size_t row = 0; row < draw.size(); ++row) {
            const auto& object = draw[row];
            const auto* source = scene.object(object.id);
            const auto order = source->draw_priority;
            const double slope = panelDepthSlope(object, projection.camera());
            const bool prioritized = priorityFloors.contains(object.floor);
            if (!prioritized && slope == 0)
                continue;
            const auto bounds = result[row].bounds;
            const auto natural = result[row].layer;
            double minimum = -std::numeric_limits<double>::infinity(), maximum = -minimum;
            const auto* attachment = std::get_if<Attachment>(&source->placement);
            for (const auto cell : scene.footprint(attachment ? *scene.object(attachment->parent) : *source))
                minimum = std::max(minimum, projection.cellDepth(cell));
            const double supportDepth = minimum;
            std::vector<int> rearWalls;
            const auto anchor = projection.project(object.position);
            const auto view = rotated(object.position, projection.camera());
            const double panelDepth = object.floor * kFloorDepth + static_cast<double>(view.x + view.y) / kSubcells -
                                      projection.depthOrigin() + 1.5;
            for (const auto& wall : walls[object.floor]) {
                const auto overlap = bounds.intersected(wall.bounds);
                if (overlap.isEmpty())
                    continue;
                const double sampled =
                    slope == 0 ? natural : panelDepth + ((overlap.x + overlap.w / 2) - anchor.x) * slope;
                const bool sameLevel = std::floor(sampled) == std::floor(wall.depth);
                const bool inFront = sameLevel && order != 0 ? order == 1 : sampled >= wall.depth;
                if (inFront) {
                    minimum = std::max(minimum, wall.depth + kDepthSeparation);
                    if (slope != 0)
                        rearWalls.push_back(wall.id);
                } else {
                    maximum = std::min(maximum, wall.depth - kDepthSeparation);
                }
            }
            if (minimum > maximum) {
                // Preserve foreground occlusion and mask the rear wall tiles that cannot sort behind the whole sprite.
                if (!rearWalls.empty() && supportDepth <= maximum)
                    minimum = supportDepth;
                else
                    minimum = maximum = natural;
            } else {
                rearWalls.clear();
            }
            const auto depth = std::clamp(natural, minimum, maximum);
            // A wall may shift the resolved depth. Object priority may only reorder within that resolved level.
            const auto resolvedLevel = std::floor(depth);
            layers.push_back({row,
                              object.id,
                              object.floor,
                              source->draw_priority,
                              bounds,
                              std::floor(natural),
                              depth,
                              std::max(minimum, resolvedLevel),
                              std::min(maximum, std::nextafter(resolvedLevel + 1, resolvedLevel)),
                              std::move(rearWalls)});
        }
        orderOverlappingObjects(layers);

        for (auto& layer : layers) {
            result[layer.record].layer = layer.depth;
            result[layer.record].rearWalls = std::move(layer.rearWalls);
        }
        return result;
    }
    DepthMask panelMask(const std::map<int, BuiltinSprite>& sprites, int wall, Bounds bounds, double layer) {
        DepthMask mask;
        for (const auto& [id, sprite] : sprites) {
            if (!sprite.panel || sprite.layer > layer || !bounds.intersects(sprite.bounds) ||
                std::ranges::find(sprite.rearWalls, wall) == sprite.rearWalls.end())
                continue;

            std::array<DepthPoint, 4> points;
            for (std::size_t i = 0; i < 4; ++i) {
                const auto p = sprite.panel->quad[i];
                points[i] = {{p.x + sprite.bounds.x, p.y + sprite.bounds.y}, 0};
            }
            std::vector<DepthFace> faces;
            appendDepthQuad(faces, points);
            const int width = int(std::round(bounds.w * kDepthSamplesPerPixel));
            const int height = int(std::round(bounds.h * kDepthSamplesPerPixel));
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x) {
                    ScreenPoint sample{bounds.x + (x + .5) / kDepthSamplesPerPixel,
                                       bounds.y + (y + .5) / kDepthSamplesPerPixel};
                    if (!std::isfinite(faceDepth(faces, sample)))
                        continue;
                    if (mask.isNull())
                        mask = {width, height, std::vector<std::uint32_t>(width * height, 0xffffffffu)};
                    mask.pixels[y * width + x] = 0;
                }
        }
        return mask;
    }
} // namespace driscord::spaces::render
