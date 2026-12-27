#include "api/spaces/render/picking.hpp"
#include "api/spaces/render/surfaces.hpp"
#include "api/spaces/render/walls.hpp"
#include "api/spaces/scene/movement.hpp"
#include <cmath>
#include <iostream>
#include <source_location>
#include <stdexcept>
using namespace driscord::spaces;
using namespace driscord::spaces::render;
namespace {
    void require(bool ok, const char* message, std::source_location at = std::source_location::current()) {
        if (!ok)
            throw std::runtime_error(std::string(message) + " line " + std::to_string(at.line()));
    }
    void geometryDepthKeepsOnePanelBetweenGroundAndWallsAcrossCameraTurns() {
        using Quad = std::array<Position, 4>;
        const DepthKey screen{0, DepthKind::Object, 17};
        const auto video = screenDepthKey(0, 17, 0);
        const DepthKey windowWall{0, DepthKind::Wall, 1};
        const DepthKey partition{0, DepthKind::Wall, 2};
        const DepthKey ground{0, DepthKind::Ground, 3};
        const Quad panel{{{80, 56, 16}, {208, 56, 16}, {208, 56, 88}, {80, 56, 88}}};
        const Quad rear{{{192, 48, 0}, {216, 48, 0}, {216, 48, 32}, {192, 48, 32}}};
        const Quad divider{{{144, 64, 0}, {144, 80, 0}, {144, 80, 32}, {144, 64, 32}}};
        const Quad terrain{{{176, 32, 0}, {192, 32, 0}, {192, 48, 0}, {176, 48, 0}}};
        const auto projected = [](Position p, Facing camera) {
            const auto point = project(p, camera);
            return ScreenPoint(point.x, point.y);
        };
        for (const auto camera : {Facing::NorthEast, Facing::SouthEast, Facing::SouthWest, Facing::NorthWest}) {
            for (const int priority : {-1, 0, 1}) {
                SpaceDepth depth;
                const auto add = [&](DepthKey key, const Quad& world, double layer, int bias = 0) {
                    std::array<DepthPoint, 4> quad;
                    for (std::size_t i = 0; i < world.size(); ++i)
                        quad[i] = {projected(world[i], camera), viewDepth(world[i], camera) + bias};
                    std::vector<DepthFace> faces;
                    appendDepthQuad(faces, quad);
                    double left = quad[0].pixel.x, right = left, top = quad[0].pixel.y, bottom = top;
                    for (const auto& [pixel, z] : quad) {
                        left = std::min(left, pixel.x);
                        right = std::max(right, pixel.x);
                        top = std::min(top, pixel.y);
                        bottom = std::max(bottom, pixel.y);
                    }
                    depth.add({key,
                               {left, top, right - left, bottom - top},
                               layer,
                               key.kind != DepthKind::Screen,
                               [faces = std::move(faces)](ScreenPoint point) { return faceDepth(faces, point); }});
                };
                add(screen, panel, 14, priority);
                add(video, panel, 14, priority);
                const bool wallNearer = camera == Facing::SouthEast || camera == Facing::SouthWest;
                add(windowWall, rear, wallNearer ? 13 : 17);
                add(partition, divider, 13);
                add(ground, terrain, 16);
                const auto windowOverlap = projected({206, 56, 18}, camera);
                const auto partitionOverlap = projected({132, 56, 18}, camera);
                const auto transparent = [&](DepthKey key, ScreenPoint point) {
                    const auto mask = depth.visibilityMask(key);
                    const auto bounds = depth.surface(key)->bounds;
                    const int x = std::lround((point.x - bounds.x) * kDepthSamplesPerPixel);
                    const int y = std::lround((point.y - bounds.y) * kDepthSamplesPerPixel);
                    return !mask.isNull() && x >= 0 && y >= 0 && x < mask.width && y < mask.height &&
                           !mask.pixels[y * mask.width + x];
                };
                require(depth.hit(0, windowOverlap) == (wallNearer ? windowWall : screen), __func__);
                require((depth.visible(video, windowOverlap)) == (!wallNearer), __func__);
                if (camera == Facing::NorthEast) {
                    require(depth.hit(0, partitionOverlap) == partition, __func__);
                    require(transparent(ground, windowOverlap), __func__);
                    require(transparent(screen, partitionOverlap), __func__);
                    require(transparent(video, partitionOverlap), __func__);
                }
                if (wallNearer) {
                    require(transparent(screen, windowOverlap), __func__);
                    require(transparent(video, windowOverlap), __func__);
                } else {
                    require(transparent(windowWall, windowOverlap), __func__);
                }
            }
        }
    }

    void scanlineMasksMatchScalarDepthAtEverySample() {
        const DepthKey target{-1, DepthKind::Ground, 17}, blocker{-1, DepthKind::Wall, 23};
        const Bounds bounds{-34, -8, 71, 19};
        const DepthPoint a{{-33.75, -7.75}, -4}, b{{36.25, -7.75}, 4.75};
        const DepthPoint c{{36.25, 10.25}, 4.75}, d{{-33.75, 10.25}, -4};
        const std::array back{DepthFace(a, b, c), DepthFace(a, c, d), DepthFace(a, a, d)};
        const auto ground = [&](ScreenPoint p) { return faceDepth(back, p); };
        for (double offset : {-0.03125, 0., 0.03125}) {
            const DepthPoint tip{{-2.75, 10.25}, offset};
            const std::array front{DepthFace(tip, b, a)};
            const auto wall = [&](ScreenPoint p) { return p.x > 3 && p.x < 6 ? kEmptyDepth : faceDepth(front, p); };
            SpaceDepth depth;
            depth.add({target, bounds, 2, true, ground});
            depth.add({blocker, bounds, 1, true, wall});
            const auto mask = depth.visibilityMask(target);
            require(mask.width == 142 && mask.height == 38, __func__);
            for (int y = 0; y < mask.height; ++y)
                for (int x = 0; x < mask.width; ++x) {
                    const ScreenPoint p{bounds.x + (x + .5) / kDepthSamplesPerPixel,
                                        bounds.y + (y + .5) / kDepthSamplesPerPixel};
                    const double u = ground(p), v = wall(p);
                    // Walls win equal quantized depths against ground.
                    const bool hidden =
                        std::isfinite(u) && std::isfinite(v) && std::llround(v * 16) >= std::llround(u * 16);
                    require(mask.pixels[y * mask.width + x] == (hidden ? 0u : 0xffffffffu), __func__);
                }
        }
    }

    void tileGroupsWaitForTheirEntireRearBoundaryAndDrawWallsAtConnections() {
        const std::array<GridRect, 1> rectangles{{GridRect(1, 1, 5, 1)}};
        const TileGroupOrder order(GridRect(0, 0, 7, 4), rectangles);
        const int group = order.group({1, 1});
        for (int x = 1; x <= 5; ++x) {
            require((order.group({x, 1})) == (group), __func__);
            require(order.sequence({x, 0}) < order.sequence({1, 1}), __func__);
            require(order.sequence({5, 1}) < order.sequence({x, 2}), __func__);
            require(order.contentLayer({5, 1}, .5) > order.groundLayer({x, 1}), __func__);
            const auto rearWall = order.wallLayer({x, 1}, {x, 0});
            require(rearWall > order.contentLayer({x, 0}, .9), __func__);
            require(rearWall < order.groundLayer({1, 1}), __func__);
            const auto frontWall = order.wallLayer({x, 2}, {x, 1});
            require(frontWall > order.contentLayer({5, 1}, .9), __func__);
            require(frontWall < order.groundLayer({x, 2}), __func__);
        }
    }

    void overlappingRectanglesMergeUntilTheirBoundsAreDisjoint() {
        const std::array<GridRect, 3> rectangles{{GridRect(2, 3, 2, 1), GridRect(1, 1, 4, 1), GridRect(4, 1, 1, 4)}};
        const TileGroupOrder order(GridRect(0, 0, 7, 7), rectangles);
        const int group = order.group({1, 1});
        for (int y = 1; y <= 4; ++y)
            for (int x = 1; x <= 4; ++x) require((order.group({x, y})) == (group), __func__);
        require(order.sequence({4, 0}) < order.sequence({1, 1}), __func__);
        require(order.sequence({4, 4}) < order.sequence({1, 5}), __func__);
    }

    void tileGroupDepthFallbackIsLimitedToInternalConflicts() {
        const DepthKey wall{0, DepthKind::Wall, 1}, object{0, DepthKind::Object, 2};
        for (bool internal : {false, true}) {
            SpaceDepth depth([=](DepthKey a, DepthKey b) {
                return internal && ((a == wall && b == object) || (a == object && b == wall));
            });
            depth.add({wall, {0, 0, 4, 4}, 1, true, [](ScreenPoint) { return 3.; }});
            depth.add({object, {0, 0, 4, 4}, 2, true, [](ScreenPoint) { return 1.; }});
            require(depth.hit(0, {1, 1}) == (internal ? wall : object), __func__);
            require((depth.visibilityMask(object).isNull()) == (!internal), __func__);
            require(depth.visibilityMask(wall).isNull(), __func__);
        }
    }

    void internalWallsSeparateAvatarsInsideADiagonalMonitorGroup() {
        const std::array<GridRect, 1> rectangles{{GridRect(1, 1, 8, 8)}};
        const TileGroupOrder order(GridRect(0, 0, 10, 10), rectangles);
        const Cell far(1, 4);
        for (const Cell near : {Cell(1, 5), Cell(2, 4)}) {
            const auto wall = order.wallLayer(near, far);
            require(wall > order.contentLayer(far, .9), __func__);
            require(wall < order.contentLayer(near, .9), __func__);
        }
    }

    void loweredFixturesAreSelectableWithoutHidingOtherItems() {
        for (const auto kind : {DepthKind::Wall, DepthKind::Object}) {
            SpaceDepth depth;
            const DepthKey ghost{0, kind, 2}, behind{0, DepthKind::Object, 1};
            depth.add({behind, {0, 0, 4, 4}, 1, true, [](ScreenPoint) { return 1.; }});
            depth.add({ghost, {0, 0, 4, 4}, 2, false, [](ScreenPoint) { return 2.; }});
            require(depth.hit(0, {1, 1}, SpaceDepth::HitMode::Selection) == ghost, __func__);
            require(depth.visible(behind, {1, 1}), __func__);
            require(depth.visibilityMask(behind).isNull(), __func__);
        }
    }

    void cutawayUpdatesOnlyOverlappingDepthMasks() {
        SpaceDepth depth;
        const DepthKey ground{0, DepthKind::Ground, 1};
        const DepthKey wall{0, DepthKind::Wall, 2};
        const DepthKey fixture{0, DepthKind::Object, 3};
        const Bounds bounds(-4, -4, 8, 8);
        const auto flat = [](ScreenPoint) { return 1.; };
        depth.add({ground, bounds, 3, true, flat});
        depth.add({{0, DepthKind::Ground, 4}, {12, 12, 8, 8}, 3, true, flat});
        depth.add({{1, DepthKind::Ground, 5}, bounds, 3, true, flat});
        depth.add({fixture, bounds, 2, true, [](ScreenPoint) { return 2.; }});
        DepthSurface panel{wall, bounds, 1, true, [](ScreenPoint) { return 3.; }, 2, "high"};
        depth.add(panel);
        require(depth.hit(0, {-2, -2}) == wall, __func__);
        const auto opaque = [](int) { return true; };
        const auto ghosted = [](int) { return false; };
        require(depth.updateCutaways(std::array{panel}, opaque).empty(), __func__);
        panel.bounds = {-4, 0, 8, 4};
        panel.wallProfile = "low";
        const std::set<DepthKey> expected{ground, wall, fixture};
        require(depth.updateCutaways(std::array{panel}, ghosted) == expected, __func__);
        require(depth.hit(0, {-2, -2}) == ground, __func__);
        require(depth.hit(0, {2, 2}) == wall, __func__);
        const auto mask = depth.visibilityMask(ground);
        require(!mask.isNull(), __func__);
        require((mask.pixels[mask.width + 1] >> 24) == (255), __func__);
        require((mask.pixels[(mask.height - 1) * mask.width + 1] >> 24) == (0), __func__);
        require(depth.updateCutaways(std::array{panel}, ghosted).empty(), __func__);
        require(depth.updateCutaways({}, opaque) == expected, __func__);
        require(depth.hit(0, {2, 2}) == fixture, __func__);
    }

    void depthPriorityAddsOneCameraDepthUnit() {
        constexpr std::uint32_t encodedZero = 0xff0000a0u;
        require((spritePixelDepth(encodedZero, 150, 0)) == (150), __func__);
        require((spritePixelDepth(0xff0010a0u, 150, 0)) == (151), __func__);
        const DepthKey wall{0, DepthKind::Wall, 1}, object{0, DepthKind::Object, 2};
        for (const int priority : {-1, 0, 1}) {
            SpaceDepth depth;
            depth.add({wall, {0, 0, 4, 4}, 1, true, [](ScreenPoint) { return 1.; }});
            depth.add({object, {0, 0, 4, 4}, 2, true, [=](ScreenPoint p) { return p.x + priority; }});
            require(depth.hit(0, {0.5, 0.5}) == (priority == 1 ? object : wall), __func__);
            require(depth.hit(0, {3.5, 0.5}) == object, __func__);
        }
    }

    void wallPlansMatchAtEveryAngle() {
        SceneDocument doc{};
        doc.id = "1";
        doc.width = doc.height = 4;
        doc.tiles.resize(16, {Terrain::Grass, true, 1});
        doc.avatar = doc.spawn = {0, 0};
        doc.walls = {{1, {1, 1}, 0}, {2, {2, 1}, 0}};
        const auto scene = Scene::from_document(doc);
        require(scene.has_value(), __func__);
        const std::map<int, double> offsets;
        for (int i = 0; i < 4; ++i) {
            SpaceProjection view(*scene, offsets, Facing(i), 0);
            const auto camera = Facing(i);
            const auto edge = [&](double x, double y, int dx, int dy, int axis) {
                const auto a = project({kSubcells, 0, 0}, camera), b = project({0, kSubcells, 0}, camera);
                const auto got = nearestEdge({-4, 6, 2}, camera, {x * a.x + y * b.x, x * a.y + y * b.y});
                require(got.cell == Cell{-4 + dx, 6 + dy, 2} && got.axis == axis, "nearest edge");
            };
            const auto start = view.project({kSubcells, kSubcells, 0}).x;
            for (int axis : {0, 1}) {
                const double step = view.project(wallOffset(axis, kSubcells, 0, 0)).x;
                require(wallStrokeTarget(view, {1, 1}, axis, start + step * 8) == (axis ? Cell{1, 3} : Cell{3, 1}),
                        __func__);
                require(wallStrokeTarget(view, {1, 1}, axis, start - step * 8) == (axis ? Cell{1, 0} : Cell{0, 1}),
                        __func__);
            }
            edge(0, 0, 0, i % 2 ? 0 : 1, 0);
            edge(-.25, .25, 0, 0, 1);
            edge(.25, -.25, 0, 0, 0);
            edge(.5, .5, 0, 1, 0);
            edge(-.45, 0, 0, 0, 1);
            edge(.45, 0, 1, 0, 1);
            edge(0, -.45, 0, 0, 0);
            edge(0, .45, 0, 1, 0);
            const auto side = visibleWallSide(0, camera);
            const auto position = project(wallOffset(0, 8, side ? 1 : -1, 12), camera);
            const auto face = faceCoordinates(0, camera, side, position);
            require(face.x == 8 && face.y == 12, __func__);
            const auto full = wallSpans(*scene, {});
            const auto low = wallSpans(*scene, {2});
            const auto a = planWall(view, doc.walls[0], full), b = planWall(view, doc.walls[1], full);
            const auto c = planWall(view, doc.walls[0], low), d = planWall(view, doc.walls[1], low);
            require(a.profile.positiveSide == (i == 0 || i == 3), __func__);
            require(a.bounds.w == 38 && a.bounds.h == 84 && d.bounds.h == 24, __func__);
            auto paint = [](const WallPlan& p) { return wallPainting(p.profile, p.fixture, p.bounds); };
            require(paint(a).end.size() + paint(b).end.size() == 1, __func__);
            require(paint(c).end.size() + paint(d).end.size() == 2, __func__);
            const WallFixture door{"door", kDefaultDoorOpening, 8, false};
            const auto solid = wallPainting(a.profile, door, a.bounds);
            require(solid.hole.x == 2 && solid.hole.w == 12 && solid.leaf.h == 28 && solid.edges.size() == 2, __func__);
            const auto cut = wallPainting(d.profile, door, d.bounds);
            const auto ghost = wallPainting(d.profile, door, d.bounds, true);
            require(cut.leaf.h == 2 && cut.top.size() == 1 && ghost.leaf.y == 2 && ghost.leaf.h == 26, __func__);
            auto open = door;
            open.open = true;
            const auto opened = wallPainting(d.profile, open, d.bounds);
            require(opened.top.size() == 2 && !opened.leaf.w, __func__);
        }
    }
    void screenOutlineSurvivesCutaways() {
        const auto key = screenDepthKey(0, 7, 0);
        const DepthKey panel{0, DepthKind::Object, 7};
        int samples = 0;
        SpaceDepth depth;
        depth.add({panel, {0, 0, 4, 4}, 3, true, [&](ScreenPoint p) {
                       ++samples;
                       return p.x < 1 ? kEmptyDepth : 2.;
                   }});
        depth.add({key, {0, 0, 4, 4}, 3, false, [](ScreenPoint) { return 2.; }});
        const auto original = depth.visibilityMask(key);
        require(!original.isNull() && original.pixels.front() == 0 && original.pixels.back() != 0, __func__);
        const int initial = samples;
        const DepthSurface wall{{0, DepthKind::Wall, 1}, {2, 0, 2, 4}, 1, true, [](ScreenPoint) { return 4.; }};
        const auto opaque = [](int) { return true; };
        depth.updateCutaways(std::array{wall}, opaque);
        const auto covered = depth.visibilityMask(key);
        require(covered.pixels.front() == 0 && covered.pixels.back() == 0, __func__);
        depth.updateCutaways({}, opaque);
        require(depth.visibilityMask(key).pixels == original.pixels && samples == initial, __func__);
    }
    void groundPickingAcrossViews() {
        const auto segment = gridSegment({16, 8}, {16, 40});
        require(segment.size() == 3 && segment[1].x == 48 && segment[1].y == 24 && segment.back().x == 16 &&
                    segment.back().y == 40,
                "Room edges keep a centered half-cell origin");
        SceneDocument doc{};
        doc.id = "1";
        doc.width = doc.height = 4;
        doc.origin = {-2, 1};
        doc.avatar = doc.spawn = {-2, 1};
        doc.tiles.resize(16, {Terrain::Grass, false, 0});
        doc.tiles.front() = {Terrain::Grass, true, 3};
        const auto scene = Scene::from_document(doc);
        require(scene.has_value(), __func__);
        const std::map<int, double> offsets;
        const std::array<std::pair<int, int>, 4> pixels{{{24, 4}, {8, 4}, {8, 12}, {24, 12}}};
        for (int i = 0; i < 4; ++i) {
            SpaceProjection view(*scene, offsets, Facing(i), 0);
            const auto top = view.groundTop(doc.avatar);
            const auto layer = view.cellDepth(doc.avatar);
            const ScreenPoint point{top.x + 16, top.y + 16};
            const auto any = [](const GroundHit&) { return true; };
            require(tileAt(view, point, false) == doc.avatar, __func__);
            require(brushAt(view, point) == doc.avatar, __func__);
            const Cell outside{-9, -5};
            const auto corner = view.groundTop(outside);
            const ScreenPoint center{corner.x, corner.y + kTileHeight / 2};
            require(!tileAt(view, center, true) && brushAt(view, center) == outside, __func__);
            require(!groundOccludes(view, point, 0, layer, any), __func__);
            require(!groundOccludes(view, point, 1, layer - 1, any), __func__);
            require(groundOccludes(view,
                                   point,
                                   0,
                                   layer - 1,
                                   [&](const GroundHit& hit) {
                                       return hit.top && hit.cell == doc.avatar && hit.pixel(32, 16) == pixels[i];
                                   }),
                    __func__);
            require(!groundOccludes(view, point, 0, layer - 1, [](const GroundHit&) { return false; }), __func__);
            for (int dx : {-16, 16}) {
                const ScreenPoint side{top.x + dx, top.y + 28};
                require(!tileAt(view, side, false), __func__);
                require(groundOccludes(
                            view,
                            side,
                            0,
                            layer - 1,
                            [](const GroundHit& hit) { return !hit.top && hit.pixel(12, 3) == std::pair{4, 1}; }),
                        __func__);
                require(!groundOccludes(view, {side.x, top.y + 40}, 0, layer - 1, any), __func__);
            }
            const Cell hole{1, 4};
            auto empty = view.groundTop(hole);
            empty.y += kTileHeight / 2;
            require(!tileAt(view, empty, false) && tileAt(view, empty, true) == hole, __func__);
            const auto vertex = gridVertex(view.project({-24, 24, 0}), Facing(i));
            require(vertex.x == -2 && vertex.y == 2, __func__);
        }
    }

    void catalogPickingUsesVisiblePixels() {
        SceneDocument doc{};
        doc.id = "1";
        doc.width = doc.height = 4;
        doc.avatar = doc.spawn = {0, 0};
        doc.tiles.resize(16);
        const auto scene = Scene::from_document(doc);
        require(scene.has_value(), __func__);
        const std::map<int, double> offsets;
        SpaceProjection view(*scene, offsets, Facing::NorthEast, 0);
        SpaceDepth depth;
        depth.add({{0, DepthKind::Object, 1}, {0, 0, 4, 4}, 1, true, [](ScreenPoint) { return 1.; }});
        depth.add({{0, DepthKind::Object, 2}, {0, 0, 4, 4}, 3, true, [](ScreenPoint p) {
                       return p.x < 2 ? kEmptyDepth : 3.;
                   }});
        require(catalogObjectAt(view, depth, 0, {1, 1}) == 1, __func__);
        require(catalogObjectAt(view, depth, 0, {1, 1}, 2) == -1, __func__);
        require(catalogObjectAt(view, depth, 0, {3, 1}, 2) == 2, __func__);
        require(!depth.objectOccludes(0, {1, 1}, 2) && depth.objectOccludes(0, {3, 1}, 2), __func__);
        require(!depth.objectOccludes(1, {3, 1}, 2) && !depth.objectOccludes(0, {3, 1}, 3), __func__);
        depth.add({{0, DepthKind::Wall, 1}, {0, 0, 4, 4}, 4, true, [](ScreenPoint) { return 4.; }});
        require(!depth.objectOccludes(0, {3, 1}, 2) && !catalogObjectAt(view, depth, 0, {3, 1}), __func__);
    }

    void wallChangesFollowTheRouteGoal() {
        SceneDocument doc{};
        doc.id = "1";
        doc.width = doc.height = 5;
        doc.tiles.resize(25);
        doc.avatar = doc.spawn = {0, 0};
        doc.walls = {{1, {2, 2}, 0}};
        const auto scene = Scene::from_document(doc);
        require(scene.has_value(), __func__);
        const std::map<int, double> offsets;
        SpaceProjection view(*scene, offsets, Facing::NorthEast, 0);
        WallCutaways walls;
        const Cell goal{4, 4}, step{2, 1};
        require(wallTarget(*scene, goal, step) == goal, __func__);
        require(wallTarget(*scene, {}, step) == step, __func__);
        require(wallTarget(*scene, Cell{-1, 0}, step) == doc.avatar, __func__);
        require(walls.update(view, WallMode::Cutaway, std::array{goal}), __func__);
        require(!walls.update(view, WallMode::Cutaway, std::array{wallTarget(*scene, goal, step)}), __func__);
        require(!walls.update(view, WallMode::Cutaway, std::array{Cell{4, 3}}), __func__);
        require(walls.update(view, WallMode::Low, {}) && walls.shortened().contains(1), __func__);
        require(!walls.update(view, WallMode::Low, std::array{step}), __func__);
        require(walls.update(view, WallMode::Full, {}) && walls.shortened().empty(), __func__);
        require(!walls.update(view, WallMode::Cutaway, std::array{goal}), __func__);
    }

    void sharedMovementCurve() {
        Motion motion{0, {2, 3, 1}, {4, 4, 2}, MoveKind::Jump};
        require(sample_motion(motion, 1, 1, -1).progress == 0, __func__);
        require(sample_motion(motion, 1, 1, .25).progress == .15625, __func__);
        require(std::abs(sample_motion(motion, 1, 1, .5).lift - 32 * std::sqrt(3.)) < 1e-10, __func__);
        require(sample_motion(motion, 1, 1, 2).progress == 1, __func__);
        motion.kind = MoveKind::Walk;
        require(sample_motion(motion, 1, 2, .25).progress == .25 && sample_motion(motion, 1, 2, .25).lift == 0,
                __func__);
    }
} // namespace
int main() {
    try {
        wallPlansMatchAtEveryAngle();
        groundPickingAcrossViews();
        catalogPickingUsesVisiblePixels();
        wallChangesFollowTheRouteGoal();
        sharedMovementCurve();
        screenOutlineSurvivesCutaways();
        geometryDepthKeepsOnePanelBetweenGroundAndWallsAcrossCameraTurns();
        scanlineMasksMatchScalarDepthAtEverySample();
        tileGroupsWaitForTheirEntireRearBoundaryAndDrawWallsAtConnections();
        overlappingRectanglesMergeUntilTheirBoundsAreDisjoint();
        tileGroupDepthFallbackIsLimitedToInternalConflicts();
        internalWallsSeparateAvatarsInsideADiagonalMonitorGroup();
        loweredFixturesAreSelectableWithoutHidingOtherItems();
        cutawayUpdatesOnlyOverlappingDepthMasks();
        depthPriorityAddsOneCameraDepthUnit();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
