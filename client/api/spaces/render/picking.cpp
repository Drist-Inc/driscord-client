#include "api/spaces/render/picking.hpp"
#include "api/spaces/render/walls.hpp"
#include "api/spaces/scene/catalog.hpp"
#include "api/spaces/scene/coordinates.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace driscord::spaces::render {
    namespace {
        constexpr double halfWidth = kTileWidth / 2.;
        constexpr double halfHeight = kTileHeight / 2.;

        bool sideHit(double x, double y, std::span<const GroundFace> faces) {
            const double edge = kTileHeight - x / 2;
            return std::ranges::any_of(faces, [&](const GroundFace& face) {
                return y > edge + face.offset * kTileHeight / kSubcells + .000001 &&
                       y < edge + (face.offset + face.height) * kTileHeight / kSubcells;
            });
        }

        std::optional<GroundHit> groundHit(const SpaceProjection& view, Cell cell, ScreenPoint point) {
            const auto top = view.groundTop(cell);
            const double x = point.x - top.x, y = point.y - top.y;
            if (std::abs(x) > halfWidth || y < 0)
                return {};
            if (std::abs(x) / halfWidth + std::abs(y - halfHeight) / halfHeight <= 1.000001) {
                ScreenPoint uv{x / kTileWidth + y / kTileHeight, y / kTileHeight - x / kTileWidth};
                for (int i = 0; i < static_cast<int>(view.camera()); ++i) uv = {uv.y, 1 - uv.x};
                return GroundHit{cell, true, uv};
            }
            if (y < kTileHeight - std::abs(x) / 2)
                return {};
            const auto sides = view.layout().ground_sides(cell, view.camera());
            if (x >= 0 && sideHit(x, y, sides.east))
                return GroundHit{cell, false, {x, y - kTileHeight + x / 2}};
            if (x <= 0 && sideHit(-x, y, sides.south))
                return GroundHit{cell, false, {x + halfWidth, y - kTileHeight - x / 2}};
            return {};
        }

        template<class Visit>
        bool visitGround(const SpaceProjection& view, ScreenPoint point, int floor, bool showInactive, Visit visit) {
            const auto& scene = view.layout();
            if (!scene.has_floor(floor) || !std::isfinite(point.x) || !std::isfinite(point.y))
                return false;
            const auto origin = scene.origin(floor);
            const int right = origin.x + scene.width(floor), bottom = origin.y + scene.height(floor);
            // Elevation only changes screen Y. In each row at most three
            // diamonds can touch the pointer's X, including shared vertices.
            const auto first = view.groundTop({origin.x, origin.y, floor});
            const double stepX = view.project({kSubcells, 0, 0}).x;
            const double stepY = view.project({0, kSubcells, 0}).x;
            for (int y = origin.y; y < bottom; ++y) {
                const double center = origin.x + (point.x - first.x - (y - origin.y) * stepY) / stepX;
                if (center < origin.x - 1 || center > right)
                    continue;
                const int mid = static_cast<int>(std::round(center));
                for (int x = std::max(origin.x, mid - 1); x < std::min(right, mid + 2); ++x) {
                    const Cell cell{x, y, floor};
                    if (!showInactive && !scene.active(cell))
                        continue;
                    if (const auto hit = groundHit(view, cell, point); hit && visit(*hit, view.cellDepth(cell)))
                        return true;
                }
            }
            return false;
        }
    } // namespace

    std::pair<int, int> GroundHit::pixel(int width, int height) const {
        const auto coordinate = [&](double value, int extent) {
            if (extent <= 0)
                return 0;
            if (top)
                return std::clamp(static_cast<int>(std::floor(value * extent)), 0, extent - 1);
            const int index = static_cast<int>(std::floor(value));
            return (index % extent + extent) % extent;
        };
        return {coordinate(texture.x, width), coordinate(texture.y, height)};
    }

    ScreenPoint gridVertex(ScreenPoint point, Facing camera) {
        const auto ex = rotated({1, 0, 0}, camera), ey = rotated({0, 1, 0}, camera);
        const double x = point.x / kTileWidth + point.y / kTileHeight;
        const double y = point.y / kTileHeight - point.x / kTileWidth;
        return {std::round(x * ex.x + y * ex.y), std::round(x * ey.x + y * ey.y)};
    }

    std::vector<ScreenPoint> gridSegment(ScreenPoint first, ScreenPoint last) {
        // Work in relative screen coordinates. A centered odd-sized floor has a half-cell origin.
        const auto delta = gridVertex({last.x - first.x, last.y - first.y}, Facing::NorthEast);
        const double dx = std::abs(delta.x), dy = std::abs(delta.y);
        if (!(dx <= kMaxExtent && dy <= kMaxExtent))
            return {};
        std::vector<ScreenPoint> points{first};
        points.reserve(1 + static_cast<std::size_t>(dx + dy));
        int nx = 0, ny = 0;
        while (nx < dx || ny < dy) {
            if (nx < dx && (ny == dy || (nx + .5) * dy <= (ny + .5) * dx))
                ++nx;
            else
                ++ny;
            const int x = delta.x > 0 ? nx : -nx, y = delta.y > 0 ? ny : -ny;
            points.push_back({first.x + (x - y) * halfWidth, first.y + (x + y) * halfHeight});
        }
        return points;
    }

    Cell wallStrokeTarget(const SpaceProjection& view, Cell start, int axis, double screenX) {
        const auto& scene = view.layout();
        if (!scene.has_floor(start.floor) || !std::isfinite(screenX))
            return start;
        const auto origin = scene.origin(start.floor);
        const bool alongX = axis == kWallAlongX;
        const int lower = alongX ? origin.x : origin.y;
        const int length = alongX ? scene.width(start.floor) : scene.height(start.floor);
        // Height changes screen Y only. Lock the stroke to the first edge's axis.
        const double x = view.project({start.x * kSubcells, start.y * kSubcells, 0}).x;
        const double step = view.project(wallOffset(axis, kSubcells, 0, 0)).x;
        auto& along = alongX ? start.x : start.y;
        along = int(std::floor(std::clamp(along + (screenX - x) / step, double(lower), double(lower + length - 1))));
        return start;
    }

    static ScreenPoint wallFacePoint(const SpaceProjection& view, const Wall& wall, int side, ScreenPoint point) {
        const int base = view.layout().wall_base(wall) - wall.cell.floor * kFloorHeight;
        auto origin = view.project(wallPosition(wall, 0, 0, base));
        origin.y += view.floorOffset(view.viewedFloor()) - view.floorOffset(wall.cell.floor);
        return faceCoordinates(wall.axis, view.camera(), side, {point.x - origin.x, point.y - origin.y});
    }

    int wallMountHeight(const SpaceProjection& view, int wallId, int side, Asset asset, ScreenPoint point) {
        const auto catalog = view.layout().catalog();
        const auto* wall = view.layout().wall(wallId);
        if (!catalog || !wall)
            return 0;
        const auto item = catalog->items.find(asset);
        if (item == catalog->items.end() || item->second.wall_kind != "decoration")
            return 0;
        const auto& decoration = item->second;
        const double y = wallFacePoint(view, *wall, side, point).y;
        return std::clamp(int(std::round(y - (kWallHeight - decoration.wall_max_height) / 2.)),
                          decoration.wall_min_height,
                          decoration.wall_max_height);
    }

    int catalogObjectAt(const SpaceProjection& view,
                        const SpaceDepth& depth,
                        int floor,
                        ScreenPoint point,
                        double avatarLayer) {
        const int background = avatarLayer == kEmptyDepth ? 0 : -1;
        const auto hit = depth.hit(floor, point, SpaceDepth::HitMode::Selection);
        if (!hit)
            return background;
        const auto* surface = depth.surface(*hit);
        if (hit->kind == DepthKind::Object)
            return avatarLayer > surface->layer ? -1 : static_cast<int>(hit->id);
        if (hit->kind != DepthKind::Wall)
            return background;
        // A closed door leaf is part of the wall raster, but belongs to its fixture.
        const auto& scene = view.layout();
        const auto* wall = scene.wall(surface->wall);
        const auto catalog = scene.catalog();
        if (!wall || !catalog)
            return background;
        const auto face = wallFacePoint(view, *wall, visibleWallSide(wall->axis, view.camera()), point);
        for (const auto& object : scene.objects()) {
            const auto* mount = std::get_if<WallMount>(&object.placement);
            if (!mount || mount->wall != wall->id || object.door_open)
                continue;
            const auto& item = catalog->items.at(object.asset);
            if (item.wall_kind != "door")
                continue;
            const auto aperture = wallOpening(item.wall_aperture);
            if (face.x >= aperture.left && face.x <= aperture.right && face.y >= aperture.bottom &&
                face.y <= aperture.top)
                return object.id;
        }
        return background;
    }

    std::optional<Cell> tileAt(const SpaceProjection& view, ScreenPoint point, bool showInactive) {
        std::optional<Cell> result;
        double depth = -std::numeric_limits<double>::infinity();
        visitGround(view, point, view.viewedFloor(), showInactive, [&](const GroundHit& hit, double layer) {
            if (layer >= depth) {
                depth = layer;
                result = hit.top ? std::optional{hit.cell} : std::nullopt;
            }
            return false;
        });
        return result;
    }

    std::optional<Cell> brushAt(const SpaceProjection& view, ScreenPoint point) {
        if (!(std::abs(point.x) <= kTileWidth * kMaxEdge && std::abs(point.y) <= kTileHeight * kMaxEdge))
            return {};
        if (auto hit = tileAt(view, point, true))
            return hit;
        // Outside the existing ground, intersect the selected floor's zero-height plane.
        auto cell = ground_cell(point, view.camera());
        if (cell.x < -kMaxOrigin || cell.y < -kMaxOrigin || cell.x >= kMaxEdge || cell.y >= kMaxEdge)
            return {};
        cell.floor = view.viewedFloor();
        return cell;
    }

    bool groundOccludes(const SpaceProjection& view,
                        ScreenPoint point,
                        int floor,
                        double layer,
                        const std::function<bool(const GroundHit&)>& opaque) {
        return visitGround(view, point, floor, false, [&](const GroundHit& hit, double depth) {
            return depth > layer && opaque(hit);
        });
    }
} // namespace driscord::spaces::render
