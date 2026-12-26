#include "api/spaces/editor/editor.hpp"
#include "api/spaces/render/picking.hpp"
#include "api/spaces/render/surfaces.hpp"
#include "api/spaces/render/walls.hpp"
#include "api/spaces/scene/catalog.hpp"
#include "api/spaces/scene/changes.hpp"
#include "api/spaces/scene/movement.hpp"
#include "api/spaces/scene/scene.hpp"
#include "api/spaces/scene/wall_rooms.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <set>
#include <stdexcept>

using namespace driscord::spaces;

namespace {
    void require(bool condition, const char* message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    std::shared_ptr<Catalog> wall_catalog() {
        auto catalog = std::make_shared<Catalog>();
        catalog->version = "fixture";
        catalog->style = "clay";
        catalog->styles = {"clay"};

        catalog->ground.emplace(Terrain::Grass,
                                CatalogGround{"grass",
                                              "Grass",
                                              "ground",
                                              "Ground",
                                              Terrain::Grass,
                                              {1, PatternMode::Fixed},
                                              {},
                                              {},
                                              "fixture",
                                              false});
        catalog->ground.emplace(Terrain::NaturalStone,
                                CatalogGround{"wall-plaster",
                                              "Plaster",
                                              "wall-finish",
                                              "Wall finish",
                                              Terrain::NaturalStone,
                                              {1, PatternMode::Fixed},
                                              {},
                                              {},
                                              "fixture",
                                              true});

        const std::array assets{Asset::Desk,
                                Asset::Chair,
                                Asset::Computer,
                                Asset::Planter,
                                Asset::Mug,
                                Asset::Monitor,
                                Asset::MiniPc,
                                Asset::PcTower,
                                Asset::Headphones,
                                Asset::Succulent};
        for (const auto asset : assets) {
            const auto name = std::string(asset_name(asset));
            catalog->items.emplace(asset,
                                   CatalogItem{"fixture-" + name,
                                               name,
                                               "fixture",
                                               "Fixture",
                                               "floor",
                                               asset,
                                               {{0, 0}},
                                               {},
                                               {},
                                               true,
                                               false,
                                               0,
                                               false,
                                               {},
                                               "fixture",
                                               "decoration",
                                               1});
        }

        auto& shelf = catalog->items.at(Asset::Desk);
        shelf.id = "wall-shelf";
        shelf.placement = "wall";
        shelf.wall_kind = "decoration";
        shelf.supports = {{"shelf", {0, 0, 8}, false, "decoration"}};

        auto& mug = catalog->items.at(Asset::Mug);
        mug.fits = {"decoration"};

        auto& door = catalog->items.at(Asset::Chair);
        door.id = "wall-door";
        door.placement = "wall";
        door.wall_kind = "door";

        auto& window = catalog->items.at(Asset::Monitor);
        window.id = "wall-window";
        window.placement = "wall";
        window.wall_kind = "window";

        auto& floor_chair = catalog->items.at(Asset::Planter);
        floor_chair.id = "floor-chair";
        floor_chair.placement = "floor";
        return catalog;
    }

    Scene empty_scene(int width = 5, int height = 5) {
        auto document = Scene::demonstration().document();
        document.width = width;
        document.height = height;
        document.origin = {0, 0};
        document.avatar = document.spawn = {0, 0};
        document.tiles.assign(static_cast<std::size_t>(width * height), Tile{});
        document.objects.clear();
        document.walls.clear();
        document.rooms.clear();
        document.catalog = wall_catalog();
        return Scene::from_document(std::move(document)).value();
    }

    void wall_clearance_uses_links_without_occupying_overhangs() {
        auto document = empty_scene(12, 12).document();
        auto catalog = wall_catalog();
        auto& monitor = catalog->items.at(Asset::Monitor);
        monitor.id = "floor-monitor";
        monitor.placement = "floor";
        monitor.footprint = {{3, 0}, {4, 0}};
        monitor.monitor_width = 8;
        auto& prop = catalog->items.at(Asset::Planter);
        prop.footprint = {{0, 0}};
        prop.wall_clearance = {{1, 0}};
        document.catalog = catalog;
        auto scene = Scene::from_document(document).value();

        const auto screen = scene.place(Asset::Monitor, {1, 4}, Facing::NorthEast);
        require(screen.has_value(), "Wide monitor fits");
        require(scene.free_cell({2, 4}), "The monitor overhang stays walkable");
        require(scene.add_wall({2, 4}, 1, "wall-plaster").error() == Error::WallIntersection,
                "A new wall may not cut the unoccupied end of a monitor");
        require(scene.add_wall({2, 4}, 0, "wall-plaster").has_value(), "A parallel wall is allowed");
        require(scene.add_wall({2, 6}, 1, "wall-plaster").has_value(), "Wall outside monitor span is allowed");
        require(scene.move(*screen, {1, 6}).error() == Error::WallIntersection,
                "Moving a monitor may not cut across an existing wall");

        require(scene.add_wall({2, 8}, 0, "wall-plaster").has_value(), "Wall can be placed first");
        require(scene.place(Asset::Planter, {2, 7}, Facing::SouthEast).error() == Error::WallIntersection,
                "The same rule checks a rotated non-monitor overhang");
        require(scene.place(Asset::Planter, {2, 7}, Facing::NorthEast).has_value(),
                "The non-monitor overhang may run alongside the wall");

        auto stored = scene.document();
        stored.walls.push_back({100, {2, 4}, 1});
        const auto loaded = Scene::from_document(std::move(stored));
        require(loaded && loaded->object(*screen), "Existing crossings remain readable");
    }

    const DrawObject& find_draw(const std::vector<DrawObject>& draw, int id) {
        const auto found = std::ranges::find(draw, id, &DrawObject::id);
        if (found == draw.end())
            throw std::runtime_error("Missing wall-mounted draw object");
        return *found;
    }

    std::array<std::vector<int>, 4> rectangle_walls(Scene& scene, Cell origin, int width, int height) {
        std::array<std::vector<int>, 4> sides;
        const auto add = [&](int side, Cell cell, int axis) {
            const auto wall = scene.add_wall(cell, axis, "wall-plaster");
            require(wall.has_value(), "Rectangle fixture wall is supported");
            sides[static_cast<std::size_t>(side)].push_back(*wall);
        };
        for (int x = origin.x; x < origin.x + width; ++x) add(0, {x, origin.y, origin.floor}, 0);
        for (int y = origin.y; y < origin.y + height; ++y) add(1, {origin.x + width, y, origin.floor}, 1);
        for (int x = origin.x; x < origin.x + width; ++x) add(2, {x, origin.y + height, origin.floor}, 0);
        for (int y = origin.y; y < origin.y + height; ++y) add(3, {origin.x, y, origin.floor}, 1);
        return sides;
    }

    std::vector<int> rectangle_shortened(const std::array<std::vector<int>, 4>& sides, int facing) {
        // Side order is north, east, south, west; these are the two front sides.
        constexpr std::array masks{6, 3, 9, 12};
        std::vector<int> result;
        for (std::size_t side = 0; side < sides.size(); ++side)
            if ((masks[static_cast<std::size_t>(facing)] & (1 << side)) != 0)
                result.insert(result.end(), sides[side].begin(), sides[side].end());
        return result;
    }

    std::vector<std::array<int, 4>> virtual_edges(const WallRooms& rooms) {
        std::vector<std::array<int, 4>> result;
        for (const auto& gap : rooms.gaps())
            for (const auto& edge : gap.edges)
                result.push_back({std::min(edge.from.x, edge.to.x),
                                  std::min(edge.from.y, edge.to.y),
                                  edge.from.floor,
                                  edge.from.y == edge.to.y ? 0 : 1});
        std::ranges::sort(result);
        return result;
    }

    void require_wall_order_independent(std::vector<Wall> walls) {
        const WallRooms original(walls);
        const auto edges = virtual_edges(original);
        for (int order = 0; order < 3; ++order) {
            if (order == 0)
                std::ranges::reverse(walls);
            else
                std::rotate(walls.begin(), walls.begin() + walls.size() / 3, walls.end());
            const WallRooms reordered(walls);
            require(virtual_edges(reordered) == edges && reordered.rooms().size() == original.rooms().size(),
                    "Wall permutations preserve inferred edges and physical room counts");
            for (std::size_t i = 0; i < original.rooms().size(); ++i)
                require(reordered.rooms()[i].floor == original.rooms()[i].floor &&
                            reordered.rooms()[i].cells == original.rooms()[i].cells,
                        "Wall permutations preserve deterministic room IDs and cells");
        }
    }

    std::vector<Wall> outline_cells(const std::set<std::pair<int, int>>& cells) {
        std::vector<Wall> walls;
        const auto add = [&](int x, int y, int axis) {
            walls.push_back({static_cast<int>(walls.size()) + 1, {x, y}, axis});
        };
        for (const auto [x, y] : cells) {
            if (!cells.contains({x, y - 1}))
                add(x, y, 0);
            if (!cells.contains({x, y + 1}))
                add(x, y + 1, 0);
            if (!cells.contains({x - 1, y}))
                add(x, y, 1);
            if (!cells.contains({x + 1, y}))
                add(x + 1, y, 1);
        }
        return walls;
    }

    std::vector<Wall> outline_rows(const std::vector<std::pair<int, int>>& rows) {
        std::set<std::pair<int, int>> cells;
        for (int y = 0; y < static_cast<int>(rows.size()); ++y)
            for (int x = rows[y].first; x < rows[y].first + rows[y].second; ++x) cells.emplace(x, y);
        return outline_cells(cells);
    }

    void wide_stepped_necks_and_uniform_corridors_stay_one_room() {
        const auto broad = outline_rows({{0, 6}, {1, 4}, {1, 4}, {1, 4}, {0, 6}, {0, 6}});
        const WallRooms rooms(broad);
        require(rooms.rooms().size() == 1 && rooms.rooms()[0].cells.size() == 30 && rooms.portals().empty(),
                "The six/four/six stepped layout stays one 30-tile room");
        auto reversed = broad;
        std::ranges::reverse(reversed);
        require(WallRooms(reversed).rooms().size() == 1, "Segmentation does not depend on wall order");
        for (const bool bend : {false, true}) {
            std::vector<std::pair<int, int>> rows(10, {9, 1});
            if (bend)
                rows[0] = {0, 10};
            const WallRooms corridor(outline_rows(rows));
            require(corridor.rooms().size() == 1 && corridor.portals().empty(),
                    "A uniform one-tile hallway stays connected, including around a bend");
        }
    }

    void narrow_tunnels_form_two_chambers_and_one_corridor() {
        std::vector<std::pair<int, int>> rows(6, {0, 6});
        rows.insert(rows.end(), 3, {2, 1});
        rows.insert(rows.end(), 6, {0, 6});
        auto walls = outline_rows(rows);
        const WallRooms rooms(walls);
        const auto upper = rooms.room_at({2, 2}), lower = rooms.room_at({2, 12}), neck = rooms.room_at({2, 7});
        require(rooms.rooms().size() == 3 && upper && lower && neck && upper != lower && upper != neck && lower != neck,
                "A one-tile tunnel separates the two broad chambers and remains one corridor");
        int corridors = 0;
        std::size_t area = 0;
        for (const auto& room : rooms.rooms()) {
            area += room.cells.size();
            if (room.kind == PhysicalRoomKind::Corridor) {
                ++corridors;
                require(room.id == neck && room.cells.size() == 3, "Only the tunnel cells become a corridor");
            }
        }
        require(corridors == 1 && area == 75 && rooms.portals().size() == 2 && rooms.gaps().empty(),
                "Segmentation preserves every cell and exposes two detection-only portals");
        for (const auto& portal : rooms.portals())
            require(portal.edges.size() == 1 && (portal.rooms[0] == neck || portal.rooms[1] == neck),
                    "Both corridor mouths reference the corridor and their neighboring chamber");
        const auto upper_front = rooms.front_walls(Facing::NorthEast, std::array<Cell, 1>{{{2, 2}}});
        require(!upper_front.empty(), "An occupied segmented chamber still has camera-facing walls");
        for (const auto& wall : walls)
            if (wall.cell.y >= 9)
                require(std::ranges::find(upper_front, wall.id) == upper_front.end(),
                        "Occupying the upper chamber does not lower the lower chamber's walls");
        std::vector<Wall> floors;
        for (int floor : {-1, 2})
            for (auto wall : walls) {
                wall.id = static_cast<int>(floors.size()) + 1;
                wall.cell = {wall.cell.x - 10, wall.cell.y - 20, floor};
                floors.push_back(wall);
            }
        const WallRooms separate_floors(floors);
        require(separate_floors.rooms().size() == 6 && separate_floors.portals().size() == 4 &&
                    separate_floors.room_at({-8, -13, -1}) != separate_floors.room_at({-8, -13, 2}),
                "Segmented room and portal identities are independent across negative coordinates and floors");
        for (const auto& portal : separate_floors.portals()) {
            const auto first = std::ranges::find(separate_floors.rooms(), portal.rooms[0], &PhysicalRoom::id);
            const auto second = std::ranges::find(separate_floors.rooms(), portal.rooms[1], &PhysicalRoom::id);
            require(first != separate_floors.rooms().end() && second != separate_floors.rooms().end() &&
                        first->floor == second->floor && first->floor == portal.edges.front().from.floor,
                    "A portal connects only regions on its own floor");
        }
        std::ranges::reverse(walls);
        const WallRooms reversed(walls);
        require(reversed.room_at({2, 2}) == upper && reversed.room_at({2, 12}) == lower &&
                    reversed.room_at({2, 7}) == neck,
                "Room labels are deterministic under wall reordering");
        for (auto& wall : walls) {
            const auto from = wall.cell;
            if (wall.axis == 0)
                wall.cell = {-from.y, from.x};
            else
                wall.cell = {-from.y - 1, from.x};
            wall.axis = 1 - wall.axis;
        }
        const WallRooms rotated_rooms(walls);
        require(rotated_rooms.rooms().size() == 3 && rotated_rooms.portals().size() == 2 &&
                    rotated_rooms.room_at({-8, 2}) != rotated_rooms.room_at({-3, 2}),
                "Horizontal and vertical tunnels have the same segmentation");
    }

    void bent_connectors_remain_one_corridor_between_chambers() {
        std::vector<std::pair<int, int>> rows(6, {0, 6});
        rows.push_back({2, 1});
        rows.push_back({2, 6});
        rows.insert(rows.end(), 2, {7, 1});
        rows.insert(rows.end(), 6, {7, 6});
        auto walls = outline_rows(rows);
        const WallRooms rooms(walls);
        const int upper = rooms.room_at({2, 2}), lower = rooms.room_at({9, 12}), horizontal = rooms.room_at({4, 7}),
                  vertical = rooms.room_at({7, 9});
        require(rooms.rooms().size() == 3 && upper != lower && horizontal == vertical && horizontal != upper &&
                    horizontal != lower && rooms.portals().size() == 2,
                "A bent narrow connector remains one corridor between two chambers");
        const auto found = std::ranges::find(rooms.rooms(), horizontal, &PhysicalRoom::id);
        require(found != rooms.rooms().end() && found->kind == PhysicalRoomKind::Corridor && found->cells.size() == 9,
                "Corridor turns and straight sections belong to the same connected neck zone");
    }

    void hourglass_bottlenecks_split_without_fragmenting_the_taper() {
        const std::vector<int> widths{12, 12, 10, 8, 6, 4, 2, 1, 2, 4, 6, 8, 10, 12, 12};
        std::vector<std::pair<int, int>> rows;
        for (int width : widths) rows.emplace_back((12 - width) / 2, width);
        auto walls = outline_rows(rows);
        const WallRooms rooms(walls);
        const auto chambers = std::ranges::count_if(rooms.rooms(), [](const auto& room) {
            return room.kind == PhysicalRoomKind::Chamber;
        });
        const auto corridors = std::ranges::count_if(rooms.rooms(), [](const auto& room) {
            return room.kind == PhysicalRoomKind::Corridor;
        });
        require(chambers == 2 && corridors <= 1 && rooms.room_at({5, 2}) != rooms.room_at({5, 12}),
                "A gradual hourglass has two chambers and at most one connected neck zone");
        require(!rooms.portals().empty(), "Hourglass chambers expose their connecting portal geometry");
        for (auto& wall : walls) {
            const auto from = wall.cell;
            wall.cell = wall.axis == 0 ? Cell{-from.y, from.x} : Cell{-from.y - 1, from.x};
            wall.axis = 1 - wall.axis;
        }
        const WallRooms sideways(walls);
        require(std::ranges::count_if(sideways.rooms(),
                                      [](const auto& room) { return room.kind == PhysicalRoomKind::Chamber; }) == 2 &&
                    sideways.rooms().size() <= 3,
                "A gradual bottleneck is detected in either world axis");
        rows.resize(8);
        const WallRooms dead_end(outline_rows(rows));
        require(dead_end.rooms().size() == 1 && dead_end.portals().empty(),
                "A taper ending in a dead end is not another chamber");
    }

    void opening_proportion_handles_large_gaps_in_internal_partitions() {
        for (int opening : {5, 6}) {
            auto scene = empty_scene(20, 12);
            rectangle_walls(scene, {0, 0}, 20, 12);
            for (int x = 0; x < 20; ++x)
                if (x < 8 || x >= 8 + opening)
                    require(scene.add_wall({x, 6}, 0, "wall-plaster").has_value(), "Add wide wall with an opening");
            const auto before = scene.document();
            const WallRooms rooms(scene.walls());
            require(rooms.rooms().size() == (opening == 5 ? 2 : 1),
                    "A quarter-width opening splits a large wall while a wider opening remains continuous");
            require(scene.document() == before && scene.can_cross({9, 5}, {9, 6}),
                    "Proportional room separators never create physical collision");
            if (opening == 5)
                require(rooms.portals().size() == 1 && rooms.portals()[0].edges.size() == 5,
                        "The open five-tile doorway is represented by its exact portal edges");
        }
        auto bypass = empty_scene(20, 12);
        rectangle_walls(bypass, {0, 0}, 20, 12);
        for (int x = 0; x < 20; ++x)
            if (x < 2 || (x >= 7 && x < 11) || x >= 17)
                require(bypass.add_wall({x, 6}, 0, "wall-plaster").has_value(), "Add two alternative openings");
        require(WallRooms(bypass.walls()).rooms().size() == 1,
                "A broad alternative opening prevents a narrower doorway from inventing separate chambers");
        auto asymmetric = empty_scene(20, 10);
        rectangle_walls(asymmetric, {0, 0}, 20, 10);
        for (int x = 0; x < 20; ++x)
            if (x < 8 || x >= 13)
                require(asymmetric.add_wall({x, 4}, 0, "wall-plaster").has_value(), "Add asymmetric chamber doorway");
        const WallRooms shallow(asymmetric.walls());
        require(shallow.rooms().size() == 2 &&
                    std::ranges::all_of(shallow.rooms(),
                                        [](const auto& room) { return room.kind == PhysicalRoomKind::Chamber; }),
                "A shallow wide chamber does not turn into a corridor through the perpendicular width limit");
    }

    void a_small_corridor_pocket_does_not_merge_the_two_chambers() {
        std::vector<std::pair<int, int>> rows(6, {0, 6});
        rows.insert(rows.end(), 3, {2, 1});
        rows.insert(rows.end(), 3, {1, 3});
        rows.insert(rows.end(), 3, {2, 1});
        rows.insert(rows.end(), 6, {0, 6});
        auto walls = outline_rows(rows);
        for (int rotation = 0; rotation < 2; ++rotation) {
            const WallRooms rooms(walls);
            require(rooms.rooms().size() == 3 && rooms.portals().size() == 2,
                    "A tiny intermediate maximum cannot merge the broad chambers or create an extra room");
            require(std::ranges::count_if(rooms.rooms(),
                                          [](const auto& room) { return room.kind == PhysicalRoomKind::Chamber; }) == 2,
                    "Only the broad endpoints are substantial chambers");
            const Cell pocket = rotation == 0 ? Cell{2, 10} : Cell{-3, -11};
            const auto found = std::ranges::find(rooms.rooms(), rooms.room_at(pocket), &PhysicalRoom::id);
            require(found != rooms.rooms().end() && found->kind == PhysicalRoomKind::Corridor &&
                        found->cells.size() == 15,
                    "The weak pocket and both narrow sections remain one corridor in either orientation");
            for (auto& wall : walls) {
                wall.cell.x = -wall.cell.x - (wall.axis == 0);
                wall.cell.y = -wall.cell.y - (wall.axis == 1);
            }
        }
    }

    void basin_merges_use_local_proportions_without_order_dependence() {
        std::set<std::pair<int, int>> cells;
        for (int y = 0; y < 20; ++y)
            for (int x = 0; x < 52; ++x)
                if (x < 20 || x >= 32 || (x >= 23 && x < 29 && y >= 7 && y < 13) || (y >= 9 && y < 11))
                    cells.emplace(x, y);
        auto walls = outline_cells(cells);
        require(WallRooms(walls).rooms().size() == 1,
                "Two equally broad connections to a smaller middle chamber merge together");
        for (auto& wall : walls) {
            wall.cell.x = -wall.cell.x - (wall.axis == 0);
            wall.cell.y = -wall.cell.y - (wall.axis == 1);
        }
        require(WallRooms(walls).rooms().size() == 1,
                "Rotating a symmetric chamber chain cannot change which neighboring chamber gets merged");
    }

    void a_branching_pocket_keeps_its_broad_arms_in_the_same_chamber() {
        std::set<std::pair<int, int>> cells;
        const auto box = [&](int x, int y, int width, int height) {
            for (int row = y; row < y + height; ++row)
                for (int column = x; column < x + width; ++column) cells.emplace(column, row);
        };
        box(-9, -2, 6, 6);
        box(-3, 1, 3, 1);
        box(0, 0, 2, 2);
        box(2, 0, 3, 2);
        box(5, -2, 6, 6);
        box(0, 2, 2, 3);
        box(-2, 5, 6, 6);
        auto walls = outline_cells(cells);
        for (bool flipped : {false, true}) {
            const WallRooms rooms(walls);
            const auto id = [&](Cell cell) { return rooms.room_at(flipped ? Cell{-cell.x - 1, -cell.y - 1} : cell); };
            const int left = id({-6, 1}), right = id({7, 1}), bottom = id({1, 7}), center = id({0, 1}),
                      narrow = id({-2, 1});
            require(rooms.rooms().size() == 3 && left != right && right == bottom && center == right &&
                        narrow != left && narrow != right && rooms.portals().size() == 2,
                    "A weak junction preserves the broad route between its two wider arms in either orientation");
            const auto corridor = std::ranges::find(rooms.rooms(), narrow, &PhysicalRoom::id);
            require(corridor != rooms.rooms().end() && corridor->kind == PhysicalRoomKind::Corridor &&
                        corridor->cells.size() == 3,
                    "Only the narrow arm becomes a corridor; the broad-connected junction stays in its chamber");
            for (auto& wall : walls) {
                wall.cell.x = -wall.cell.x - (wall.axis == 0);
                wall.cell.y = -wall.cell.y - (wall.axis == 1);
            }
        }
    }

    void separate_openings_expose_separate_connected_portals() {
        auto scene = empty_scene(40, 12);
        rectangle_walls(scene, {0, 0}, 40, 12);
        for (int x = 0; x < 40; ++x)
            if (x < 5 || (x >= 10 && x < 25) || x >= 30)
                require(scene.add_wall({x, 6}, 0, "wall-plaster").has_value(), "Add two narrow doorway openings");
        const WallRooms rooms(scene.walls());
        require(rooms.rooms().size() == 2 && rooms.portals().size() == 2,
                "Two disjoint doorways between the same chambers remain two reusable portals");
        for (const auto& portal : rooms.portals())
            require(portal.edges.size() == 5, "Each doorway exposes only its own five connected edges");
    }

    void occupied_physical_rooms_follow_camera_and_document_order() {
        auto scene = empty_scene(7, 6);
        const auto sides = rectangle_walls(scene, {1, 1}, 4, 3);
        auto reversed_document = scene.document();
        std::ranges::reverse(reversed_document.walls);
        const auto reversed = Scene::from_document(std::move(reversed_document)).value();
        const WallRooms rooms(scene.walls()), reversed_rooms(reversed.walls());
        const std::array<Cell, 1> occupants{{{2, 2}}};
        require(rooms.rooms().size() == 1 && rooms.rooms()[0].cells.size() == 12,
                "A closed rectangle exposes its physical interior independently of semantic rooms");
        require(rooms.room_at({2, 2}) != 0 && rooms.room_at({0, 0}) == 0 && rooms.room_at({20, 20}) == 0,
                "Only bounded interior cells belong to a physical room");
        require(rooms.gaps().empty(), "A closed rectangle needs no inferred borders");

        for (int facing = 0; facing < 4; ++facing) {
            auto expected = rectangle_shortened(sides, facing);
            require(rooms.front_walls(static_cast<Facing>(facing), occupants) == expected,
                    "An occupied room lowers its two camera-facing boundaries under every rotation");
            std::ranges::reverse(expected);
            require(reversed_rooms.front_walls(static_cast<Facing>(facing), occupants) == expected,
                    "Lowered wall IDs retain document order rather than component or projection order");
        }
        require(rooms.front_walls(Facing::NorthEast, {}).empty(), "Unoccupied rooms retain all walls");
        require(rooms.front_walls(Facing::NorthEast, std::array<Cell, 1>{{{0, 0}}}).empty(),
                "Exterior occupants do not lower a whole building");
    }

    void enclosing_room_cutaway_preserves_inner_room_walls() {
        auto scene = empty_scene(12, 12);
        const auto outer = rectangle_walls(scene, {1, 1}, 10, 10);
        const auto inner = rectangle_walls(scene, {5, 5}, 2, 2);
        const WallRooms rooms(scene.walls());
        require(rooms.rooms().size() == 2, "An inner enclosure has a separate interior");

        for (int facing = 0; facing < 4; ++facing) {
            const auto camera = static_cast<Facing>(facing);
            const auto outer_front = rectangle_shortened(outer, facing);
            const auto inner_front = rectangle_shortened(inner, facing);
            require(rooms.front_walls(camera, std::array<Cell, 1>{{{2, 2}}}) == outer_front,
                    "The surrounding occupant leaves the entire inner enclosure standing");
            require(rooms.front_walls(camera, std::array<Cell, 1>{{{5, 5}}}) == inner_front,
                    "An occupant inside the inner enclosure lowers its own front walls");
            auto both_fronts = outer_front;
            both_fronts.insert(both_fronts.end(), inner_front.begin(), inner_front.end());
            require(rooms.front_walls(camera, std::array<Cell, 2>{{{2, 2}, {5, 5}}}) == both_fronts,
                    "Occupants on both sides still get their own cutaways");
        }

        for (int y : {5, 6})
            require(scene.add_wall({6, y}, 1, "wall-plaster").has_value(), "Divide the inner enclosure");
        const WallRooms divided(scene.walls());
        require(divided.rooms().size() == 3, "An inner partition forms two rooms within the same surrounding room");
        for (int facing = 0; facing < 4; ++facing)
            require(divided.front_walls(static_cast<Facing>(facing), std::array<Cell, 1>{{{2, 2}}}) ==
                        rectangle_shortened(outer, facing),
                    "Dividing the inner enclosure still protects its perimeter from the surrounding cutaway");
    }

    void open_spurs_and_touching_corners_do_not_merge_rooms() {
        auto scene = empty_scene(7, 6);
        const auto sides = rectangle_walls(scene, {2, 2}, 2, 2);
        const auto spur = scene.add_wall({4, 2}, 0, "wall-plaster");
        require(spur.has_value(), "Open spur connects to the rectangle at one endpoint");
        const WallRooms rooms(scene.walls());
        const auto shortened = rooms.front_walls(Facing::NorthEast, std::array<Cell, 1>{{{2, 2}}});
        require(shortened == rectangle_shortened(sides, 0), "An open spur has exterior on both sides and stays full");
        require(std::ranges::find(shortened, *spur) == shortened.end(),
                "Connected wall components do not replace physical room boundaries");

        auto single = empty_scene();
        require(single.add_wall({2, 2}, 0, "wall-plaster").has_value(), "Isolated wall is supported");
        require(WallRooms(single.walls()).rooms().empty(), "An isolated wall does not enclose a room");

        auto touching = empty_scene(7, 7);
        const auto first = rectangle_walls(touching, {1, 1}, 2, 2);
        rectangle_walls(touching, {3, 3}, 2, 2);
        const WallRooms separate(touching.walls());
        require(separate.rooms().size() == 2 && separate.room_at({1, 1}) != separate.room_at({3, 3}),
                "Buildings touching only at a corner retain separate physical interiors");
        require(separate.front_walls(Facing::NorthEast, std::array<Cell, 1>{{{1, 1}}}) == rectangle_shortened(first, 0),
                "An occupant does not cut away another room connected at a corner");
    }

    void multiple_occupants_cut_only_their_own_buildings() {
        auto scene = empty_scene(10, 10);
        const auto back = rectangle_walls(scene, {1, 1}, 2, 2);
        const auto front = rectangle_walls(scene, {6, 6}, 2, 2);
        const WallRooms rooms(scene.walls());
        for (int facing = 0; facing < 4; ++facing) {
            auto expected = rectangle_shortened(back, facing);
            require(rooms.front_walls(static_cast<Facing>(facing), std::array<Cell, 1>{{{1, 1}}}) == expected,
                    "Projected overlap does not shorten an unoccupied building");
            const auto second = rectangle_shortened(front, facing);
            expected.insert(expected.end(), second.begin(), second.end());
            require(rooms.front_walls(static_cast<Facing>(facing), std::array<Cell, 2>{{{1, 1}, {6, 6}}}) == expected,
                    "All occupants contribute their physical room cutaways");
        }
    }

    void physical_rooms_support_negative_coordinates_and_floors() {
        auto document = empty_scene(6, 6).document();
        document.origin = {-5, -5};
        document.avatar = document.spawn = {-5, -5};
        document.floors.push_back({-1, document.tiles, FloorBounds{document.origin, document.width, document.height}});
        auto scene = Scene::from_document(std::move(document)).value();
        const auto ground = rectangle_walls(scene, {-4, -4}, 2, 2);
        const auto basement = rectangle_walls(scene, {-4, -4, -1}, 2, 2);
        const WallRooms rooms(scene.walls());
        require(rooms.room_at({-4, -4}) != rooms.room_at({-4, -4, -1}),
                "Coincident room cells on different floors have independent IDs");
        for (int facing = 0; facing < 4; ++facing) {
            auto expected = rectangle_shortened(ground, facing);
            const auto second = rectangle_shortened(basement, facing);
            expected.insert(expected.end(), second.begin(), second.end());
            require(rooms.front_walls(static_cast<Facing>(facing), std::array<Cell, 2>{{{-4, -4}, {-4, -4, -1}}}) ==
                        expected,
                    "Negative coordinates and independently occupied floors keep the correct facing walls");
        }
    }

    void short_straight_and_corner_gaps_define_virtual_borders_only() {
        for (const bool corner : {false, true}) {
            auto scene = empty_scene(10, 8);
            const auto sides = rectangle_walls(scene, {1, 1}, 7, 5);
            if (corner) {
                for (const auto index : {5, 6})
                    require(scene.remove_wall(sides[0][index]).has_value(), "Remove corner top");
                for (const auto index : {0, 1})
                    require(scene.remove_wall(sides[1][index]).has_value(), "Remove corner side");
            } else
                for (const auto index : {1, 2, 3, 4})
                    require(scene.remove_wall(sides[0][index]).has_value(), "Remove straight gap");
            const WallRooms rooms(scene.walls());
            require(rooms.rooms().size() == 1 && rooms.rooms()[0].cells.size() == 35,
                    "A four-tile continuation or missing corner still encloses the original room");
            require(rooms.gaps().size() == 1 && rooms.gaps()[0].edges.size() == 4,
                    "Inferred enclosure exposes its exact virtual border for reuse");
            require(scene.can_cross(corner ? Cell{7, 0} : Cell{3, 0}, corner ? Cell{7, 1} : Cell{3, 1}),
                    "Virtual borders do not alter collision or movement");
            require(scene.remove_wall(sides[0][corner ? 4 : 5]).has_value(), "Extend gap beyond tolerance");
            const WallRooms open(scene.walls());
            require(open.rooms().empty() && open.gaps().empty(), "A gap longer than four tiles stays open");
        }
    }

    void partitions_join_virtual_wall_sides_without_changing_navigation() {
        auto scene = empty_scene(15, 11);
        rectangle_walls(scene, {1, 1}, 12, 8);
        for (const int y : {1, 2, 6, 7, 8})
            require(scene.add_wall({6, y}, 1, "wall-plaster").has_value(), "Add broken vertical partition");
        for (int x = 9; x < 13; ++x)
            require(scene.add_wall({x, 4}, 0, "wall-plaster").has_value(), "Add horizontal partition spur");

        auto document = scene.document();
        document.avatar = document.spawn = {5, 4};
        scene = Scene::from_document(std::move(document)).value();
        const auto before = scene.document();
        const auto route_before = movement_route(scene, {7, 4});
        const WallRooms rooms(scene.walls());
        const int left = rooms.room_at({2, 2}), upper_right = rooms.room_at({7, 2}),
                  lower_right = rooms.room_at({7, 6});
        require(rooms.rooms().size() == 3 && left && upper_right && lower_right && left != upper_right &&
                    left != lower_right && upper_right != lower_right,
                "A horizontal partition joins the side of an inferred vertical gap to form three rooms");
        require(rooms.gaps().size() == 2 && rooms.gaps()[0].edges.size() == 3 && rooms.gaps()[1].edges.size() == 3,
                "The inferred T-junction contains only the two short missing wall runs");
        require(scene.document() == before && scene.can_cross({5, 4}, {6, 4}) && scene.can_cross({7, 3}, {7, 4}),
                "Virtual T-junctions preserve real walls and keep both gaps walkable");
        const auto route_after = movement_route(scene, {7, 4});
        require(route_before && route_after && route_before->size() == 2 && route_after->size() == 2 &&
                    std::ranges::equal(
                        *route_before,
                        *route_after,
                        [](const MoveStep& a, const MoveStep& b) { return a.cell == b.cell && a.kind == b.kind; }) &&
                    std::ranges::all_of(*route_after, [](const MoveStep& step) { return step.kind == MoveKind::Walk; }),
                "Navigation continues to walk directly across inferred room borders");
        require_wall_order_independent(before.walls);

        std::vector<Wall> floors;
        for (const int level : {-1, 2})
            for (auto wall : before.walls) {
                wall.id = static_cast<int>(floors.size()) + 1;
                wall.cell.x -= 20;
                wall.cell.y -= 20;
                wall.cell.floor = level;
                floors.push_back(std::move(wall));
            }
        const WallRooms underground(floors);
        require(underground.rooms().size() == 6 && underground.gaps().size() == 4 &&
                    underground.room_at({-18, -18, -1}) && underground.room_at({-18, -18, 2}) &&
                    underground.room_at({-18, -18, -1}) != underground.room_at({-18, -18, 2}),
                "Virtual wall-side joins support negative coordinates and remain independent on each floor");
        require_wall_order_independent(floors);
    }

    void real_wall_side_joins_have_a_four_tile_limit() {
        for (const int distance : {4, 5}) {
            auto scene = empty_scene(13, 8);
            rectangle_walls(scene, {1, 1}, 10, 5);
            for (int x = 1; x < 11 - distance; ++x)
                require(scene.add_wall({x, 3}, 0, "wall-plaster").has_value(), "Add incomplete real-wall partition");
            const WallRooms rooms(scene.walls());
            require(rooms.rooms().size() == (distance == 4 ? 2 : 1) && rooms.gaps().size() == (distance == 4 ? 1 : 0),
                    "A partition may join a real wall side across four tiles, but never five");
            if (distance == 4)
                require(rooms.gaps()[0].edges.size() == 4, "Real-side inference stops exactly at its target wall");
            require_wall_order_independent(scene.document().walls);
        }
    }

    void later_rounds_join_previously_accepted_side_bridges() {
        auto scene = empty_scene(17, 13);
        rectangle_walls(scene, {1, 1}, 14, 10);
        for (int y = 1; y < 11; ++y)
            require(scene.add_wall({6, y}, 1, "wall-plaster").has_value(), "Add complete vertical partition");
        for (int x = 10; x < 15; ++x)
            require(scene.add_wall({x, 5}, 0, "wall-plaster").has_value(), "Add first-round horizontal partition");
        for (int y = 9; y < 11; ++y)
            require(scene.add_wall({8, y}, 1, "wall-plaster").has_value(), "Add second-round vertical partition");
        const WallRooms rooms(scene.walls());
        require(rooms.rooms().size() == 4 && rooms.gaps().size() == 2 && rooms.gaps()[0].edges.size() == 4 &&
                    rooms.gaps()[1].edges.size() == 4,
                "An original loose end can join a side bridge accepted in the previous inference round");
        require(rooms.room_at({7, 7}) != rooms.room_at({9, 7}) && rooms.room_at({9, 3}) != rooms.room_at({9, 7}),
                "Successive virtual T-junctions preserve each partition's physical room");
        require_wall_order_independent(scene.document().walls);
    }

    void side_joins_allow_shared_targets_and_corner_bodies() {
        std::vector<Wall> walls;
        for (int y = -5; y < 5; ++y) walls.push_back({static_cast<int>(walls.size()) + 1, {0, y}, 1});
        walls.push_back({11, {-3, 0}, 0});
        walls.push_back({12, {2, 0}, 0});
        const WallRooms joined(walls);
        require(joined.gaps().size() == 2 && joined.gaps()[0].edges.size() == 2 && joined.gaps()[1].edges.size() == 2,
                "Compatible branches may join opposite sides of the same existing wall vertex together");
        require_wall_order_independent(walls);

        walls.clear();
        for (int offset = 0; offset < 6; ++offset) {
            walls.push_back({static_cast<int>(walls.size()) + 1, {offset, 0}, 0});
            walls.push_back({static_cast<int>(walls.size()) + 1, {0, offset}, 1});
        }
        walls.push_back({13, {-4, 0}, 0});
        const WallRooms corner(walls);
        require(corner.gaps().size() == 1 && corner.gaps()[0].edges.size() == 3,
                "An existing corner with a perpendicular wall is a valid wall-body target");
        require_wall_order_independent(walls);
    }

    void side_joins_stop_at_first_hits_and_reject_crossing_proposals() {
        std::vector<Wall> blocked;
        for (int y = -5; y < 5; ++y) blocked.push_back({static_cast<int>(blocked.size()) + 1, {0, y}, 1});
        blocked.push_back({11, {-4, 0}, 0});
        blocked.push_back({12, {-1, -1}, 1});
        require(WallRooms(blocked).gaps().empty(),
                "A loose first-hit vertex blocks a ray from reaching a wall body behind it");
        require_wall_order_independent(blocked);

        std::vector<Wall> crossing;
        for (int offset = 0; offset < 8; ++offset) {
            crossing.push_back({static_cast<int>(crossing.size()) + 1, {6, offset}, 1});
            crossing.push_back({static_cast<int>(crossing.size()) + 1, {offset, 6}, 0});
        }
        crossing.push_back({17, {1, 5}, 0});
        crossing.push_back({18, {5, 1}, 1});
        require(WallRooms(crossing).gaps().empty(),
                "Crossing proposals cannot invent a same-round junction before either path is accepted");
        require_wall_order_independent(crossing);

        const std::array<Wall, 2> unanchored{{{1, {0, 0}, 0}, {2, {3, 1}, 0}}};
        require(WallRooms(unanchored).gaps().empty(),
                "Unanchored loose ends never grow artificial intermediate endpoints or wall bodies");
    }

    void ambiguous_crossing_and_diagonal_gaps_remain_open() {
        const std::array<Wall, 3> ambiguous{{{1, {-1, 0}, 0}, {2, {2, 1}, 1}, {3, {1, 2}, 1}}};
        require(WallRooms(ambiguous).gaps().empty(), "Equal-confidence missing corners are not resolved by wall order");
        auto reversed = ambiguous;
        std::ranges::reverse(reversed);
        require(WallRooms(reversed).gaps().empty(), "Ambiguous inference is deterministic under reversed wall order");
        const std::array<Wall, 4> crossing{{{1, {-3, 0}, 0}, {2, {2, 0}, 0}, {3, {0, -3}, 1}, {4, {0, 2}, 1}}};
        require(WallRooms(crossing).gaps().empty(), "Intersecting virtual bridges are both rejected");
        const std::array<Wall, 3> obstructed{{{1, {-3, 0}, 0}, {2, {2, 0}, 0}, {3, {0, -1}, 1}}};
        require(WallRooms(obstructed).gaps().empty(), "A virtual bridge cannot pass through an existing wall vertex");
        const std::array<Wall, 2> diagonal{{{1, {0, 0}, 0}, {2, {2, 2}, 0}}};
        require(WallRooms(diagonal).gaps().empty(),
                "Parallel loose ends on different wall lines do not gain diagonal borders");
    }

    void room_detection_ignores_ground_and_semantic_room_borders() {
        auto scene = empty_scene(5, 5);
        const auto sides = rectangle_walls(scene, {0, 0}, 5, 5);
        require(scene.set_ground({2, 2}, false).has_value(), "Create an interior terrain hole");
        const WallRooms closed(scene.walls());
        require(closed.rooms().size() == 1 && closed.room_at({2, 2}) != 0,
                "Missing terrain does not replace physical enclosure geometry");
        for (const auto id : sides[0]) require(scene.remove_wall(id).has_value(), "Open the map-edge wall");
        require(WallRooms(scene.walls()).rooms().empty(), "The map edge and ground boundary cannot close a room");
        require(scene.set_ground({2, 2}, true).has_value(), "Restore ground required by semantic rooms");
        require(scene.add_room("Voice only", {{0, 0}, {5, 0}, {5, 5}, {0, 5}}).has_value(), "Add semantic room");
        require(WallRooms(scene.walls()).rooms().empty(), "Semantic voice room polygons never become physical borders");
    }

    void shared_walls_cut_for_the_occupied_room_behind_them() {
        auto scene = empty_scene(7, 5);
        rectangle_walls(scene, {1, 1}, 4, 2);
        std::vector<int> divider;
        for (const int y : {1, 2}) divider.push_back(scene.add_wall({3, y}, 1, "wall-plaster").value());
        const WallRooms rooms(scene.walls());
        require(rooms.rooms().size() == 2, "A complete partition creates two physical interiors");
        const auto left = rooms.front_walls(Facing::NorthEast, std::array<Cell, 1>{{{1, 1}}});
        const auto right = rooms.front_walls(Facing::NorthEast, std::array<Cell, 1>{{{3, 1}}});
        const auto both = rooms.front_walls(Facing::NorthEast, std::array<Cell, 2>{{{1, 1}, {3, 1}}});
        for (const int id : divider) {
            require(std::ranges::find(left, id) != left.end(), "Partition lowers for an occupant behind it");
            require(std::ranges::find(right, id) == right.end(), "Partition remains full behind an occupant");
            require(std::ranges::find(both, id) != both.end(),
                    "A second occupied room does not restore an occluding partition");
        }
    }

    void wall_edges_do_not_consume_ground_and_doors_open_them() {
        auto scene = empty_scene();
        const int active_tiles = std::ranges::count_if(scene.document().tiles, &Tile::active);
        const auto wall = scene.add_wall({2, 2}, 1, "wall-plaster");
        require(wall.has_value(), "Wall fits on active, level ground");
        require(scene.active({1, 2}) && scene.active({2, 2}) && scene.free_cell({1, 2}) && scene.free_cell({2, 2}),
                "Wall occupies an edge without consuming either ground cell");
        require(std::ranges::count_if(scene.document().tiles, &Tile::active) == active_tiles,
                "Adding a wall preserves the ground grid");
        require(!scene.can_cross({1, 2}, {2, 2}), "Closed wall blocks its edge");
        const auto door = scene.mount(Asset::Chair, *wall, 1);
        require(door.has_value(), "Door mounts on wall face");
        const auto pickDoor = [&] {
            const std::map<int, double> offsets;
            const auto& host = *scene.wall(*wall);
            for (int angle = 0; angle < 4; ++angle) {
                render::SpaceProjection view(scene, offsets, Facing(angle), 0);
                const auto plan = render::planWall(view, host, render::wallSpans(scene, {}));
                render::SpaceDepth depth;
                for (const auto& piece : render::wallPieces(view, host, plan))
                    depth.add(render::wallDepthSurface(host, plan, piece));
                const auto center = view.project(render::wallPosition(host, 8, 0, scene.wall_base(host) + 12));
                const int picked = render::catalogObjectAt(view, depth, 0, center);
                require(picked == (scene.object(*door)->door_open ? 0 : *door),
                        "Only a closed door can be picked in its aperture");
            }
        };
        pickDoor();
        require(scene.set_door_open(*door, true).has_value(), "Door can be opened");
        pickDoor();
        require(scene.can_cross({1, 2}, {2, 2}), "Open door permits crossing");
        require(std::ranges::count_if(scene.document().tiles, &Tile::active) == active_tiles,
                "Door state does not alter ground cells");
    }

    void mirrored_footprints_rotate_with_their_clearance() {
        auto document = empty_scene(9, 9).document();
        auto catalog = wall_catalog();
        auto& corner = catalog->items.at(Asset::Planter);
        corner.footprint = {{0, 0}, {1, 0}, {0, 1}};
        corner.wall_clearance = {{-1, 0}};
        corner.render_coverage = {{0, 2}};
        corner.mirrorable = true;
        document.catalog = catalog;
        auto scene = Scene::from_document(document).value();
        const auto id = scene.place(Asset::Planter, {4, 4}).value();
        require(scene.set_properties(id, true, true).has_value(), "Mirror corner");
        for (int i = 0; i < 4; ++i) {
            const auto& object = *scene.object(id);
            const auto at = [i](int x, int y) {
                const auto p = rotated({x, y, 0}, Facing(i));
                return Cell{4 + p.x, 4 + p.y};
            };
            const auto cells = scene.footprint(object);
            require(std::ranges::is_permutation(cells, std::array{at(0, 0), at(1, 0), at(1, 1)}),
                    "Only the reflected L-shape occupies ground after a turn");
            const auto clearance = scene.wall_clearance_cells(object);
            require(clearance.size() == 4 && std::ranges::find(clearance, at(2, 0)) != clearance.end(),
                    "Clearance follows the mirrored edge");
            const auto groups = render::tileGroups(scene, Facing::NorthEast);
            const auto rect = groups.objects.at(id);
            require(rect.w == 3 && rect.h == 3 && rect.contains(at(1, 2)), "Visual coverage follows the corner");
            require(scene.turn(id).has_value(), "Turn mirrored corner");
        }
    }

    void occupied_slots_extend_the_parent_draw_group() {
        auto document = empty_scene().document();
        auto catalog = wall_catalog();
        auto& table = catalog->items.at(Asset::Planter);
        table.footprint = {{0, 0}, {1, 0}};
        table.supports = {{"left", {-4, 0, 8}, false, "decoration", {{-1, 0}}},
                          {"right", {20, 0, 8}, false, "decoration", {{2, 0}}}};
        table.mirrorable = true;
        auto& mug = catalog->items.at(Asset::Mug);
        mug.render_coverage = {{0, 1}};
        mug.mirrorable = true;
        document.catalog = catalog;
        auto scene = Scene::from_document(document).value();
        const auto parent = scene.place(Asset::Planter, {2, 2}, Facing::SouthEast).value();
        const auto child = scene.attach(parent, 1, Asset::Mug).value();
        require(scene.set_properties(child, false, true).has_value(), "Mirror decoration");
        require(scene.turn(child).has_value(), "Turn decoration");
        for (const bool mirrored : {false, true}) {
            require(scene.set_properties(parent, false, mirrored).has_value(), "Mirror table");
            const auto draw = scene.draw_objects(Facing::NorthEast);
            require(find_draw(draw, child).position.y - find_draw(draw, parent).position.y == (mirrored ? -4 : 20),
                    "The attached item follows the same side as its slot coverage");
            for (int i = 0; i < 4; ++i) {
                const auto camera = Facing(i);
                const auto groups = render::tileGroups(scene, camera);
                const auto rect = groups.objects.at(parent);
                require(rect.w * rect.h == 3 && rect.contains(viewed_cell({2, mirrored ? 1 : 4}, camera)),
                        "Only the occupied slot counts, transformed by the parent");
                require(groups.objects.at(child).topLeft() == rect.topLeft() &&
                            groups.objects.at(child).bottomRight() == rect.bottomRight(),
                        "Decoration and support stay together");
            }
        }
        const auto other = scene.attach(parent, 0, Asset::Mug).value();
        const auto both = render::tileGroups(scene, Facing::NorthEast);
        require(both.objects.at(child).h == 4 && both.objects.at(other).h == 4, "Combine occupied slots");
        require(scene.remove(child) && scene.remove(other), "Clear both slots");
        const auto empty = render::tileGroups(scene, Facing::NorthEast).objects.at(parent);
        require(empty.w == 1 && empty.h == 2, "Empty slots do not expand the draw group");
    }

    void visual_overhangs_share_depth_with_walls_and_windows() {
        using namespace render;
        const std::map<int, double> offsets;
        for (const int axis : {0, 1}) {
            auto document = empty_scene().document();
            auto catalog = wall_catalog();
            auto& prop = catalog->items.at(Asset::Planter);
            prop.render_coverage = {{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}};
            catalog->items.at(Asset::Monitor).wall_aperture = {2, 8, 14, 24};
            document.catalog = catalog;
            auto scene = Scene::from_document(document).value();
            const auto id = scene.place(Asset::Planter, {2, 2}).value();
            const int wallId = scene.add_wall({2, 2}, axis, "wall-plaster").value();
            require(scene.wall_clearance_cells(*scene.object(id)).size() == 1, "Render coverage does not block walls");
            for (const bool window : {false, true}) {
                const int fixture = window ? scene.mount(Asset::Monitor, wallId, 0).value() : 0;
                for (int i = 0; i < 4; ++i) {
                    const auto camera = Facing(i);
                    const auto groups = tileGroups(scene, camera);
                    const auto rect = groups.objects.at(id);
                    require(rect.w == 3 && rect.h == 3 && !groups.objects.contains(fixture),
                            "Only the floor object expands the group");
                    SpaceProjection view(scene, offsets, camera, 0, &groups.floors);
                    const auto& wall = *scene.wall(wallId);
                    const auto plan = planWall(view, wall, wallSpans(scene, {}));
                    const auto piece = wallPieces(view, wall, plan).front();
                    const auto point = [&](int z) {
                        const auto p = plan.profile.point(8, plan.profile.visibleFace(), z);
                        return ScreenPoint{plan.origin.x + p.x, plan.origin.y + p.y};
                    };
                    const auto center = point(16), sill = point(4), frame = point(22);
                    const DepthKey object{0, DepthKind::Object, id};
                    SpaceDepth depth(
                        [&](DepthKey a, DepthKey b) { return groupConflict(scene, camera, groups, depth, a, b); });
                    depth.add(wallDepthSurface(wall, plan, piece));
                    depth.add({object, piece.bounds, piece.layer + 1, true, [](ScreenPoint) { return -1000.; }});
                    if (window)
                        depth.add({{0, DepthKind::Object, fixture},
                                   {frame.x - 2, frame.y - 2, 4, 4},
                                   piece.layer,
                                   true,
                                   [](ScreenPoint) { return 1000.; }});
                    const auto mask = depth.visibilityMask(object);
                    require(!mask.isNull(), "A wall within the group clips the artwork");
                    const auto visible = [&](ScreenPoint p) {
                        const int x = int((p.x - piece.bounds.x) * kDepthSamplesPerPixel);
                        const int y = int((p.y - piece.bounds.y) * kDepthSamplesPerPixel);
                        return mask.pixels.at(y * mask.width + x) != 0;
                    };
                    require(visible(center) == window && !visible(sill) && !visible(frame),
                            "Only the clear part of the window reveals the object");
                    require((depth.hit(0, center) == object) == window, "Picking agrees with the opening");
                }
            }
        }
    }

    void windows_remain_blocking() {
        auto scene = empty_scene();
        const auto wall = scene.add_wall({2, 2}, 1, "wall-plaster");
        require(wall.has_value(), "Window fixture wall is valid");
        const auto window = scene.mount(Asset::Monitor, *wall, 0);
        require(window && !scene.can_cross({1, 2}, {2, 2}), "Window does not open a wall edge");
    }

    void wall_changes_round_trip_through_undo_and_redo() {
        auto scene = empty_scene();
        const auto before = scene.document();
        const auto wall = scene.add_wall({2, 2}, 1, "wall-plaster");
        require(wall.has_value(), "Undo fixture wall is valid");
        const auto door = scene.mount(Asset::Chair, *wall, 1);
        require(door && scene.set_door_open(*door, true), "Undo fixture has an open door");
        const auto after = scene.document();

        const auto forward = difference(before, after);
        require(forward.walls.size() == 1 && forward.objects.size() == 1,
                "Wall and wall-mounted door are included in the forward difference");
        const auto redone = apply_changes(before, forward);
        require(redone && *redone == after, "Redo restores wall geometry and door state");

        const auto backward = difference(after, before);
        const auto undone = apply_changes(after, backward);
        require(undone && *undone == before, "Undo removes wall geometry and its door");
    }

    void old_floor_wall_objects_are_dropped_during_load() {
        auto document = empty_scene().document();
        document.objects.push_back({77, Asset::Chair, GroundPlacement{{1, 0}, Facing::NorthEast}});
        document.objects.back().item_id = "wall-door";
        const auto loaded = Scene::from_document(std::move(document));
        require(loaded.has_value(), "Legacy floor placement of a wall-only item is sanitized on load");
        require(loaded->object(77) == nullptr, "Sanitization drops the invalid wall-only floor object");
    }

    void unequal_ground_levels_reject_a_wall() {
        auto scene = empty_scene();
        require(scene.set_elevation({2, 1}, 4).has_value(), "Set one adjacent ground elevation");
        const auto wall = scene.add_wall({2, 2}, 0, "wall-plaster");
        require(!wall && wall.error() == Error::UnevenGround, "Wall cannot bridge unequal adjacent elevations");
    }

    void style_strokes_filter_layers_and_restore_inheritance() {
        auto doc = empty_scene().document();
        auto catalog = wall_catalog();
        catalog->styles.push_back("paper");
        doc.catalog = catalog;
        auto scene = Scene::from_document(std::move(doc)).value();
        const int wall = scene.add_wall({2, 2}, 1, "wall-plaster").value();
        const int shelf = scene.mount(Asset::Desk, wall, 1).value();
        const int child = scene.attach(shelf, 0, Asset::Mug).value();
        const int planter = scene.place(Asset::Planter, {3, 2}).value();
        Editor editor;
        editor.reset(scene);
        editor.begin_stroke(scene,
                            {.action = BrushAction::Style, .look = {.style = "paper", .floor = false, .walls = false}});
        require(editor.sample(scene, {1, 2}) == 2 && editor.sample(scene, {3, 2}) == 1,
                "Touch the mount from the opposite side and drag over a floor object");
        editor.end_stroke(scene);
        require(scene.object(child)->style == "paper" && scene.object(shelf)->style == "paper" &&
                    scene.object(planter)->style == "paper" && scene.wall(wall)->style.empty() &&
                    scene.tile({2, 2}).style.empty(),
                "Only objects and attachments changed");
        require(editor.undo(scene) && scene.object(child)->style.empty() && scene.object(planter)->style.empty() &&
                    editor.redo(scene),
                "One history entry for the whole style stroke");
        const std::array cells{Cell{2, 2}};
        require(scene.paint_style(cells, {.style = "clay", .objects = false}) == 2 &&
                    scene.wall(wall)->style == "clay" && scene.tile({2, 2}).style == "clay" &&
                    scene.object(child)->style == "paper",
                "Explicit current style remains pinned");
        require(scene.set_object_style(child, "").has_value() && scene.object(child)->style.empty() &&
                    !scene.set_object_style(child, "unknown"),
                "Inspector resets just one item and rejects unknown styles");
        require(scene.paint_style(cells, {}) == 3 && scene.wall(wall)->style.empty() &&
                    scene.tile({2, 2}).style.empty() && scene.object(shelf)->style.empty(),
                "Reset touched layers to inheritance");
        editor.begin_stroke(
            scene,
            {.action = BrushAction::Style, .look = {.style = "paper", .walls = false, .objects = false}});
        require(editor.sample(scene, {1, 3}) == 1 && editor.sample(scene, {3, 3}) == 2, "Interpolate floor styles");
        editor.end_stroke(scene);
        editor.begin_stroke(scene, {.action = BrushAction::Raise});
        require(editor.sample(scene, {2, 3}) == 1 && scene.tile({2, 3}).style == "paper",
                "Height changes keep the explicit style");
        editor.end_stroke(scene);
    }

    void wall_shelf_attachments_draw_at_every_facing() {
        auto scene = empty_scene();
        const auto wall = scene.add_wall({2, 2}, 1, "wall-plaster");
        require(wall.has_value(), "Shelf fixture wall is valid");
        const auto shelf = scene.mount(Asset::Desk, *wall, 1);
        require(shelf.has_value(), "Shelf mounts on wall");
        const auto child = scene.attach(*shelf, 0, Asset::Mug);
        require(child.has_value(), "A wall shelf supports an attached decoration");
        for (int facing = 0; facing < 4; ++facing) {
            const auto draw = scene.draw_objects(static_cast<Facing>(facing));
            const auto groups = render::tileGroups(scene, static_cast<Facing>(facing));
            require(!groups.objects.contains(*shelf) && !groups.objects.contains(*child),
                    "Wall shelf and decoration use the wall layer");
            require(find_draw(draw, *shelf).id == *shelf && find_draw(draw, *child).id == *child,
                    "Wall shelf and child draw under all camera facings");
        }
    }

    void pathfinding_does_not_jump_through_closed_walls() {
        auto scene = empty_scene(3, 1);
        auto document = scene.document();
        document.tiles[1].active = false;
        document.tiles[2].active = true;
        scene = Scene::from_document(std::move(document)).value();
        const auto wall = scene.add_wall({1, 0}, 1, "wall-plaster");
        require(wall.has_value(), "Path fixture wall has active support");
        require(!movement_route(scene, {2, 0}), "Jump fallback cannot cross a closed wall line");
    }

    void fallback_search_checks_non_nearest_source_endpoints() {
        auto scene = empty_scene(5, 2);
        auto document = scene.document();
        for (auto& tile : document.tiles) tile.active = false;
        for (const int x : {0, 1, 2}) document.tiles[static_cast<std::size_t>(x)].active = true;
        document.tiles[static_cast<std::size_t>(5 + 4)].active = true;
        scene = Scene::from_document(std::move(document)).value();
        const auto wall = scene.add_wall({3, 0}, 1, "wall-plaster");
        require(wall.has_value(), "Fallback fixture wall is supported by the source island");
        const auto route = movement_route(scene, {4, 1});
        require(route && route->back().cell == Cell{4, 1}, "Fallback search finds a route to the target island");
        Cell previous = scene.avatar();
        bool found_non_nearest_jump = false;
        for (const auto& step : *route) {
            if (step.kind == MoveKind::Jump) {
                found_non_nearest_jump = previous != Cell{2, 0};
                break;
            }
            previous = step.cell;
        }
        require(found_non_nearest_jump, "Fallback search considers a farther source endpoint around the wall");
    }
} // namespace

int main() {
    style_strokes_filter_layers_and_restore_inheritance();
    wall_clearance_uses_links_without_occupying_overhangs();
    wide_stepped_necks_and_uniform_corridors_stay_one_room();
    narrow_tunnels_form_two_chambers_and_one_corridor();
    bent_connectors_remain_one_corridor_between_chambers();
    hourglass_bottlenecks_split_without_fragmenting_the_taper();
    opening_proportion_handles_large_gaps_in_internal_partitions();
    basin_merges_use_local_proportions_without_order_dependence();
    a_small_corridor_pocket_does_not_merge_the_two_chambers();
    separate_openings_expose_separate_connected_portals();
    a_branching_pocket_keeps_its_broad_arms_in_the_same_chamber();
    occupied_physical_rooms_follow_camera_and_document_order();
    enclosing_room_cutaway_preserves_inner_room_walls();
    open_spurs_and_touching_corners_do_not_merge_rooms();
    multiple_occupants_cut_only_their_own_buildings();
    physical_rooms_support_negative_coordinates_and_floors();
    short_straight_and_corner_gaps_define_virtual_borders_only();
    partitions_join_virtual_wall_sides_without_changing_navigation();
    real_wall_side_joins_have_a_four_tile_limit();
    later_rounds_join_previously_accepted_side_bridges();
    side_joins_allow_shared_targets_and_corner_bodies();
    side_joins_stop_at_first_hits_and_reject_crossing_proposals();
    ambiguous_crossing_and_diagonal_gaps_remain_open();
    room_detection_ignores_ground_and_semantic_room_borders();
    shared_walls_cut_for_the_occupied_room_behind_them();
    wall_edges_do_not_consume_ground_and_doors_open_them();
    mirrored_footprints_rotate_with_their_clearance();
    occupied_slots_extend_the_parent_draw_group();
    visual_overhangs_share_depth_with_walls_and_windows();
    windows_remain_blocking();
    wall_changes_round_trip_through_undo_and_redo();
    old_floor_wall_objects_are_dropped_during_load();
    unequal_ground_levels_reject_a_wall();
    wall_shelf_attachments_draw_at_every_facing();
    pathfinding_does_not_jump_through_closed_walls();
    fallback_search_checks_non_nearest_source_endpoints();
}
