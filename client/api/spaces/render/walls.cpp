#include "api/spaces/render/walls.hpp"
#include "api/spaces/scene/catalog.hpp"
#include <algorithm>
#include <cmath>

namespace driscord::spaces::render {
    namespace {
        WallEnd joinWallEnd(const WallSpans& spans, const Wall& wall, const WallSpan& span, bool atEnd) {
            const int dx = wall.axis == kWallAlongX, dy = wall.axis == kWallAlongY;
            const int inward = atEnd ? -1 : 1;
            const int x = wall.cell.x + (atEnd ? dx : 0), y = wall.cell.y + (atEnd ? dy : 0);
            const int origin = atEnd ? kSubcells : 0;
            const int perpendicular = wall.axis == kWallAlongX ? kWallAlongY : kWallAlongX;
            const auto matches = [&](int x, int y, int axis) {
                const auto neighbor = spans.find({wall.cell.floor, x, y, axis});
                return neighbor != spans.end() && neighbor->second == span;
            };

            if (matches(wall.cell.x - inward * dx, wall.cell.y - inward * dy, wall.axis))
                return {origin, 0, false};

            const bool positive = matches(x, y, perpendicular);
            const bool negative = matches(x - dy, y - dx, perpendicular);
            if (positive != negative) {
                // Each leg owns half the corner square and meets the other on the diagonal.
                return {origin, inward * (positive ? 1 : -1), false};
            }
            if (positive)
                return {origin + inward * kWallHalfThickness, 0, false};
            return {origin, 0, true};
        }

        WallProfile wallProfile(const Wall& wall, const WallSpan& span, const WallSpans& spans, Facing camera) {
            const auto tangent = rotated(wallOffset(wall.axis, 1, 0, 0), camera);
            const auto normal = rotated(wallOffset(wall.axis, 0, 1, 0), camera);
            return {
                .start = joinWallEnd(spans, wall, span, false),
                .end = joinWallEnd(spans, wall, span, true),
                .axis = wall.axis,
                .height = span.height,
                .camera = camera,
                .nearEnd = tangent.x + tangent.y > 0,
                .positiveSide = normal.x + normal.y > 0,
            };
        }

        std::optional<Cell> cornerFootCell(const Scene& scene, const Wall& wall, int base, const WallProfile& profile) {
            const int bend = profile.foregroundEnd().slope * (profile.nearEnd ? -1 : 1);
            if (bend * profile.visibleFace() >= 0)
                return std::nullopt;

            // At an outward bend only the foot past the vertex draws over the diagonal tile.
            const auto end = wallOffset(wall.axis, profile.nearEnd ? 1 : 0, 0, 0);
            const auto viewX = rotated({1, 0, 0}, profile.camera);
            const auto viewY = rotated({0, 1, 0}, profile.camera);
            const Cell foreground{wall.cell.x + end.x - (viewX.x + viewX.y < 0),
                                  wall.cell.y + end.y - (viewY.x + viewY.y < 0),
                                  wall.cell.floor};
            if (scene.active(foreground) &&
                scene.elevation(foreground) * kHeightStep + foreground.floor * kFloorHeight == base)
                return foreground;
            return std::nullopt;
        }

        WallFixture wallFixture(const Scene& scene, const Catalog* catalog, int wallId) {
            WallFixture fixture;
            if (!catalog)
                return fixture;

            for (const auto& object : scene.objects()) {
                const auto* mount = std::get_if<WallMount>(&object.placement);
                if (!mount || mount->wall != wallId)
                    continue;

                const auto item = catalog->items.find(object.asset);
                if (item == catalog->items.end() || item->second.wall_kind == "decoration")
                    continue;

                fixture.kind = item->second.wall_kind;
                fixture.aperture = wallOpening(item->second.wall_aperture);
                fixture.open = object.door_open;
                if (item->second.wall_kind == "door")
                    fixture.doorId = object.id;
            }
            return fixture;
        }

        Bounds padded(std::span<const ScreenPoint> corners) {
            const auto [left, right] = std::ranges::minmax(corners, {}, &ScreenPoint::x);
            const auto [top, bottom] = std::ranges::minmax(corners, {}, &ScreenPoint::y);
            const double x = std::floor(left.x) - 1, y = std::floor(top.y) - 1;
            return {x, y, std::ceil(right.x) + 1 - x, std::ceil(bottom.y) + 1 - y};
        }
        bool intersectsDisk(const std::array<ScreenPoint, 4>& face, ScreenPoint p, double radius) {
            bool positive = false, negative = false;
            for (std::size_t i = 0; i < face.size(); ++i) {
                const auto a = face[i], b = face[(i + 1) % face.size()];
                const double x = b.x - a.x, y = b.y - a.y, px = p.x - a.x, py = p.y - a.y;
                const auto length = x * x + y * y;
                if (length == 0)
                    continue;
                const double t = std::clamp((px * x + py * y) / length, 0., 1.);
                const double dx = px - x * t, dy = py - y * t;
                if (dx * dx + dy * dy < radius * radius)
                    return true;
                const auto cross = x * py - y * px;
                positive |= cross > 0;
                negative |= cross < 0;
            }
            return !(positive && negative);
        }
        int bin(double value) { return int(std::floor(value / kTileWidth)); }
    } // namespace

    ScreenPoint WallProfile::point(int along, int across, int z) const {
        return project(wallOffset(axis, along, across, z), camera);
    }

    int visibleWallSide(int axis, Facing camera) {
        const auto normal = rotated(wallOffset(axis, 0, 1, 0), camera);
        return normal.x + normal.y > 0 ? 1 : 0;
    }

    Wall nearestEdge(Cell cell, Facing camera, ScreenPoint delta) {
        const auto center =
            project({cell.x * kSubcells + kSubcells / 2, cell.y * kSubcells + kSubcells / 2, 0}, camera);
        const std::array<Wall, 4> candidates{{{0, cell, kWallAlongX},
                                              {0, cell, kWallAlongY},
                                              {0, {cell.x, cell.y + 1, cell.floor}, kWallAlongX},
                                              {0, {cell.x + 1, cell.y, cell.floor}, kWallAlongY}}};
        auto edge = candidates.front();
        double best = std::numeric_limits<double>::infinity();
        for (const auto& candidate : candidates) {
            const auto a = project(wallPosition(candidate, 0, 0, 0), camera);
            const auto b = project(wallPosition(candidate, kSubcells, 0, 0), camera);
            const double x = b.x - a.x, y = b.y - a.y, px = delta.x + center.x - a.x, py = delta.y + center.y - a.y;
            const auto t = std::clamp((px * x + py * y) / (x * x + y * y), 0., 1.);
            const double dx = px - x * t, dy = py - y * t;
            const auto distance = dx * dx + dy * dy;
            if (distance < best) {
                best = distance;
                edge = candidate;
            }
        }
        return edge;
    }

    ScreenPoint faceCoordinates(int axis, Facing camera, int side, ScreenPoint delta) {
        const auto origin = project(wallOffset(axis, 0, side ? kWallHalfThickness : -kWallHalfThickness, 0), camera);
        const auto tangent = project(wallOffset(axis, 1, 0, 0), camera);
        const double along = (delta.x - origin.x) / tangent.x;
        return {along, (origin.y + tangent.y * along - delta.y) * kSubcells / kTileHeight};
    }

    double wallLayer(const SpaceProjection& view, const Wall& wall) {
        if (view.layout().catalog())
            return view.wallDepth(wall);
        const auto midpoint = rotated(wallPosition(wall, kSubcells / 2, 0, 0), view.camera());
        return wall.cell.floor * kFloorDepth + double(midpoint.x + midpoint.y) / kSubcells - view.depthOrigin() + 1.5 +
               kGroundClearanceDepth;
    }
    int attachedWall(const Scene& scene, int id) {
        const auto* object = scene.object(id);
        if (!object)
            return 0;
        if (const auto* attachment = std::get_if<Attachment>(&object->placement))
            object = scene.object(attachment->parent);
        const auto* mount = object ? std::get_if<WallMount>(&object->placement) : nullptr;
        return mount ? mount->wall : 0;
    }
    WallSpans wallSpans(const Scene& scene, const std::set<int>& shortened) {
        WallSpans result;
        for (const auto& wall : scene.walls())
            result.emplace(
                WallEdge{wall.cell.floor, wall.cell.x, wall.cell.y, wall.axis},
                WallSpan{scene.wall_base(wall), shortened.contains(wall.id) ? kWallStubHeight : kWallHeight});
        return result;
    }
    WallPlan planWall(const SpaceProjection& view, const Wall& wall, const WallSpans& spans) {
        const auto& scene = view.layout();
        const auto floor = wall.cell.floor;
        const auto span = spans.at({floor, wall.cell.x, wall.cell.y, wall.axis});
        const auto profile = wallProfile(wall, span, spans, view.camera());
        const auto fixture = wallFixture(scene, scene.catalog().get(), wall.id);
        auto origin = view.project(wallPosition(wall, 0, 0, span.base - floor * kFloorHeight));
        origin.y += view.floorOffset(view.viewedFloor()) - view.floorOffset(floor);
        const auto corner = cornerFootCell(scene, wall, span.base, profile);
        std::array<ScreenPoint, 8> corners;
        auto next = corners.begin();
        for (int n : {-kWallHalfThickness, kWallHalfThickness})
            for (int u : {profile.start.at(n), profile.end.at(n)})
                for (int z : {0, profile.height}) *next++ = profile.point(u, n, z);
        const auto bounds = padded(corners);
        Bounds crop, ghost;
        if (corner) {
            const auto p = profile.point(profile.nearEnd ? kSubcells : 0, 0, 0);
            constexpr double half = kTileWidth * kWallHalfThickness / kSubcells;
            crop = Bounds{p.x - half, p.y, 2 * half, kTileHeight * kWallHalfThickness / kSubcells}.intersected(bounds);
        }
        const auto& a = fixture.aperture;
        if (fixture.doorId && !fixture.open && profile.height == kWallStubHeight && a.top > kWallStubHeight) {
            const int face = profile.visibleFace();
            ghost = padded(std::array{profile.point(a.left, face, kWallStubHeight),
                                      profile.point(a.right, face, kWallStubHeight),
                                      profile.point(a.right, face, a.top),
                                      profile.point(a.left, face, a.top)});
        }
        return {profile, fixture, span.base, origin, wallLayer(view, wall), corner, bounds, crop, ghost};
    }
    std::vector<WallPiece> wallPieces(const SpaceProjection& view, const Wall& wall, const WallPlan& plan) {
        std::vector<WallPiece> result;
        auto append = [&](WallPart part, std::int64_t id, Bounds bounds, double layer) {
            bounds.x += plan.origin.x;
            bounds.y += plan.origin.y;
            result.push_back({{wall.cell.floor, DepthKind::Wall, id}, part, bounds, layer});
        };
        append(WallPart::Face, wall.id, plan.bounds, plan.layer);
        if (plan.corner)
            append(WallPart::Tip,
                   kCornerFootIdBase + wall.id,
                   plan.crop,
                   view.cellDepth(*plan.corner) + kGroundClearanceDepth * view.tileStep(*plan.corner));
        if (!plan.ghost.isEmpty())
            append(WallPart::Leaf, -plan.fixture.doorId, plan.ghost, plan.layer + kGhostDoorDepthOffset);
        return result;
    }

    Cell wallTarget(const Scene& scene, std::optional<Cell> navigationGoal, std::optional<Cell> step) {
        const auto target = navigationGoal.value_or(step.value_or(scene.avatar()));
        return scene.active(target) ? target : scene.avatar();
    }

    bool WallCutaways::update(const SpaceProjection& view, WallMode mode, std::span<const Cell> observers) {
        if (m_mode == mode && (mode != WallMode::Cutaway || std::ranges::equal(observers, m_observers)))
            return false;
        std::set<int> next;
        switch (mode) {
            case WallMode::Full:
                break;
            case WallMode::Cutaway:
                if (!m_visibility)
                    m_visibility.emplace(view);
                m_observers.assign(observers.begin(), observers.end());
                next = m_visibility->shortened(view, observers);
                break;
            case WallMode::Low:
                for (const auto& wall : view.layout().walls()) next.insert(wall.id);
                break;
        }
        const bool changed = !m_mode || next != m_shortened;
        m_mode = mode;
        if (changed)
            m_shortened = std::move(next);
        return changed;
    }

    WallVisibility::WallVisibility(const SpaceProjection& view)
        : m_rooms(view.layout().walls()) {
        const auto& scene = view.layout();
        for (const auto& wall : scene.walls()) {
            const auto normal = rotated(wallOffset(wall.axis, 0, 1, 0), view.camera());
            const int side = normal.x + normal.y > 0 ? kWallHalfThickness : -kWallHalfThickness;
            const auto tangent = rotated(wallOffset(wall.axis, 1, 0, 0), view.camera());
            const int end = tangent.x + tangent.y > 0 ? kSubcells : 0;
            const auto point = [&](int u, int n, int z) {
                auto p =
                    view.project(wallPosition(wall, u, n, scene.wall_base(wall) - wall.cell.floor * kFloorHeight + z));
                p.y += view.floorOffset(view.viewedFloor()) - view.floorOffset(wall.cell.floor);
                return p;
            };
            Occluder entry{wall.id, wallLayer(view, wall), {}};
            const auto face = [&](int left, int right, int low, int high) {
                if (left < right && low < high)
                    entry.faces.push_back({point(left, side, low),
                                           point(right, side, low),
                                           point(right, side, high),
                                           point(left, side, high)});
            };
            const auto fixture = wallFixture(scene, scene.catalog().get(), wall.id);
            if (fixture.cutsOpening() && !fixture.closedDoor()) {
                const auto& a = fixture.aperture;
                face(0, a.left, 0, kWallHeight);
                face(a.right, kSubcells, 0, kWallHeight);
                face(a.left, a.right, 0, a.bottom);
                face(a.left, a.right, a.top, kWallHeight);
            } else
                face(0, kSubcells, 0, kWallHeight);
            const int r = kWallHalfThickness;
            entry.faces.push_back({point(0, -r, kWallHeight),
                                   point(kSubcells, -r, kWallHeight),
                                   point(kSubcells, r, kWallHeight),
                                   point(0, r, kWallHeight)});
            entry.faces.push_back(
                {point(end, -r, 0), point(end, r, 0), point(end, r, kWallHeight), point(end, -r, kWallHeight)});
            const auto bounds = padded(std::array{point(0, -r, 0),
                                                  point(0, r, 0),
                                                  point(kSubcells, -r, 0),
                                                  point(kSubcells, r, 0),
                                                  point(0, -r, kWallHeight),
                                                  point(0, r, kWallHeight),
                                                  point(kSubcells, -r, kWallHeight),
                                                  point(kSubcells, r, kWallHeight)});
            for (int y = bin(bounds.top()); y <= bin(bounds.bottom()); ++y)
                for (int x = bin(bounds.left()); x <= bin(bounds.right()); ++x)
                    m_bins[{wall.cell.floor, x, y}].push_back(m_occluders.size());
            m_occluders.push_back(std::move(entry));
        }
    }
    std::set<int> WallVisibility::shortened(const SpaceProjection& view, std::span<const Cell> observers) const {
        const auto front = m_rooms.front_walls(view.camera(), observers);
        std::set<int> result(front.begin(), front.end());
        constexpr double radius = kAvatarWidth / 2. + 2;
        for (auto cell : observers) {
            const auto top = view.groundTop(cell);
            const auto depth = view.contentDepth(cell);
            const ScreenPoint center{top.x, top.y + kTileHeight / 2. - kAvatarHeight + kAvatarWidth / 2.};
            std::set<std::size_t> candidates;
            for (int y = bin(center.y - radius); y <= bin(center.y + radius); ++y)
                for (int x = bin(center.x - radius); x <= bin(center.x + radius); ++x)
                    if (auto it = m_bins.find({cell.floor, x, y}); it != m_bins.end())
                        candidates.insert(it->second.begin(), it->second.end());
            for (auto index : candidates) {
                const auto& wall = m_occluders[index];
                if (wall.depth > depth && std::ranges::any_of(wall.faces, [&](const auto& face) {
                        return intersectsDisk(face, center, radius);
                    }))
                    result.insert(wall.wall);
            }
        }
        return result;
    }
} // namespace driscord::spaces::render
