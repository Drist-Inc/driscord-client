#include "api/spaces/editor/room_save.hpp"
#include "api/spaces/scene/catalog.hpp"
#include "api/spaces/scene/scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace driscord::spaces;

namespace {
    void require(bool condition, const char* message) {
        if (!condition)
            throw std::runtime_error(message);
    }

    DrawObject drawing(const Scene& scene, int id) {
        for (const auto& object : scene.draw_objects()) {
            if (object.id == id)
                return object;
        }
        throw std::runtime_error("Missing draw object");
    }

    void editor_pack_selection() {
        Catalog catalog;
        require(catalog.editor_pack().empty(), "Empty catalog has no default pack");
        catalog.packs = {{"locked", "Locked", false}, {"extra", "Extra"}, {"preview-version", "Preview"}};
        require(catalog.editor_pack() == "preview-version", "Prefer the built-in pack regardless of list order");
        require(catalog.editor_pack("extra") == "extra", "Keep a manual selection");
        require(catalog.editor_pack("locked") == "preview-version", "Ignore a disabled selection");
        catalog.selected_pack = "extra";
        require(catalog.editor_pack() == "extra", "Keep the server-confirmed selection");
        require(catalog.editor_pack("preview-version") == "preview-version", "Prefer a newer local choice");
        catalog.selected_pack.clear();
        catalog.packs.back().available = false;
        require(catalog.editor_pack() == "extra", "Fall back to the first available pack");
        catalog.packs[1].available = false;
        require(catalog.editor_pack("missing").empty(), "Do not request unavailable packs");
    }

    void object_catalog_groups() {
        CatalogItem item{};
        item.placement = "wall";
        item.category = "lighting";
        require(item.palette_group() == "wall-decor", "Mounted lights belong to wall decor");
        for (const auto kind : {"door", "window"}) {
            item.wall_kind = kind;
            require(item.palette_group() == "openings", "Doors and windows belong together");
        }
        item.placement = "floor";
        require(item.palette_group() == "decoration", "Standing lights belong to floor decor");
        item.category = "custom";
        require(item.palette_group() == "custom", "Keep pack-specific categories");
    }

    void accepted_presence_preserves_geometry() {
        auto scene = Scene::demonstration();
        auto original = scene.document();
        require(!scene.free_cell({5, 4}), "Fixture chair blocks local movement");
        require(scene.accept_avatar({5, 4}).has_value(), "Accepted presence is independent of draft collision");
        original.avatar = {5, 4};
        require(scene.document() == original, "Accepted position preserves all geometry");
        require(!scene.accept_avatar({-1, -1}), "Accepted position still requires active ground");
        require(scene.avatar() == Cell{5, 4}, "Invalid position leaves presence unchanged");
        require(scene.add_floor(-1).has_value(), "Presence fixture has a basement");
        require(scene.accept_avatar({0, 0, -1}).has_value() && scene.avatar() == Cell{0, 0, -1},
                "Accepted presence can change floors without changing the layout");
    }
    void projection() {
        for (int y = -3; y < 12; ++y) {
            for (int x = -3; x < 14; ++x)
                require(ground_cell(project({x * 16 + 8, y * 16 + 8, 0})) == Cell{x, y},
                        "Projection must round-trip tile centers including negative coordinates");
        }
        require(ground_cell({-0.01, 0}) == Cell{-1, 0}, "Picking must floor negative edges");
        require(ground_cell({std::numeric_limits<double>::infinity(), 0}) == Cell{-1, -1},
                "Non-finite input must be rejected");
        const auto point = project({16, 0, 0});
        require(point.x == 32 && point.y == 16, "World +x must point southeast");
    }

    void camera_rotation() {
        auto scene = Scene::demonstration();
        const auto original = scene.document();
        const auto baseDraw = scene.draw_objects();
        for (int turn = 0; turn < 4; ++turn) {
            const auto camera = static_cast<Facing>(turn);
            for (int y = -3; y < 5; ++y)
                for (int x = -4; x < 6; ++x) {
                    const auto projected = project({x * kSubcells + 3, y * kSubcells + 11, 0}, camera);
                    require(ground_cell(projected, camera) == Cell{x, y},
                            "Camera picking must invert before flooring world coordinates");
                    const auto cell = viewed_cell({x, y, -1}, camera);
                    const auto center = rotated({x * 2 + 1, y * 2 + 1, 0}, camera);
                    require(cell == Cell{(center.x - 1) / 2, (center.y - 1) / 2, -1},
                            "View cell retains floor and rotated minimum corner");
                }
            const auto draw = scene.draw_objects(camera);
            require(draw.size() == baseDraw.size(), "Rotation preserves all furniture and attachments");
            for (const auto& before : baseDraw) {
                const auto it = std::ranges::find(draw, before.id, &DrawObject::id);
                require(it != draw.end(), "Camera retains object identity");
                require(it->position.x == before.position.x && it->position.y == before.position.y &&
                            it->position.z == before.position.z,
                        "Camera never alters world attachment anchors");
                require(static_cast<int>(it->facing) == (static_cast<int>(before.facing) + turn) % 4,
                        "Sprite facing follows camera");
            }
            const Cell cell{0, 0};
            const auto inverse = static_cast<Facing>((4 - turn) % 4);
            const auto east = rotated({1, 0, 0}, inverse), south = rotated({0, 1, 0}, inverse);
            const auto sides = scene.ground_sides(cell, camera);
            const auto expectedEast = scene.active({east.x, east.y}) ? 0u : 1u;
            const auto expectedSouth = scene.active({south.x, south.y}) ? 0u : 1u;
            require(sides.east.size() == expectedEast && sides.south.size() == expectedSouth,
                    "Exposed faces follow view neighbors, including outer borders");
        }
        require(viewed_cell({2, 3}, Facing::SouthEast) == Cell{-4, 2}, "Rotated cell origin includes its full square");
        require(scene.document().avatar == original.avatar &&
                    scene.document().objects.size() == original.objects.size(),
                "Camera cannot mutate layout or presence");
    }

    void destinations() {
        auto scene = Scene::demonstration();
        const auto before = scene.avatar();
        require(!scene.teleport({5, 3}), "Desk blocks teleport");
        require(scene.avatar() == before, "Rejected teleport is atomic");
        require(!scene.teleport({-1, 4}), "Outside map is invalid");
        require(scene.teleport({11, 9}).has_value(), "Teleport does not require a walkable path");
        require(!scene.place(Asset::Chair, {11, 9}), "Furniture cannot cover the avatar");
        require(!scene.place(Asset::Chair, {2, 7}), "Spawn remains protected after the avatar leaves");
        require(!scene.place(Asset::Computer, {0, 0}), "Computer requires a support");
    }

    void shared_occupancy() {
        auto scene = Scene::demonstration();
        const Cell spawn{2, 7};
        require(scene.nearest_free_cell(spawn) == spawn, "Empty spawn is used directly");
        std::vector<Cell> occupied{spawn};
        require(scene.nearest_free_cell(spawn, occupied) == Cell{2, 6},
                "Occupied spawn uses closest free cell, ties ordered by y then x");
        occupied.push_back({2, 6});
        require(scene.nearest_free_cell(spawn, occupied) == Cell{1, 7}, "Next join gets a distinct closest cell");
        const auto before = scene.avatar();
        require(!scene.teleport({1, 7}, std::array<Cell, 1>{{{1, 7}}}) && scene.avatar() == before,
                "Teleport cannot overlap another avatar and rejection preserves position");
        require(scene.teleport({1, 7}, occupied).has_value(), "Free teleport remains available");
        require(!scene.free_cell({5, 3}) && !scene.free_cell({6, 3}), "Both desk footprint cells block avatars");
        require(scene.set_ground({2, 6}, false).has_value(), "Inactive cell can be created beside spawn");
        require(scene.nearest_free_cell(spawn, std::array<Cell, 1>{{spawn}}) == Cell{1, 7},
                "Spawn allocation excludes inactive terrain");
        auto custom = scene.document();
        custom.spawn = {0, 0};
        auto restored = Scene::from_document(custom);
        require(restored && restored->spawn() == Cell{0, 0} && restored->document().spawn == Cell{0, 0},
                "Server layouts preserve their explicit spawn cell");
        require(!restored->place(Asset::Chair, {0, 0}), "Custom spawn stays free of furniture");
        custom.spawn = {5, 3};
        require(!Scene::from_document(custom), "Spawn cannot be inside furniture");
        occupied.clear();
        for (int y = scene.origin().y; y < scene.origin().y + scene.height(); ++y) {
            for (int x = scene.origin().x; x < scene.origin().x + scene.width(); ++x) occupied.push_back({x, y});
        }
        const auto full = scene.nearest_free_cell(spawn, occupied);
        require(!full && full.error() == Error::Full, "A full Space rejects joining without overlap");
        require(scene.nearest_free_cell({std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}).has_value(),
                "Distant spawn search does not overflow");
        require(scene.resize_bounds({-4, -4}, 16, 14).has_value(), "Signed origin can expand for placement");
        require(scene.nearest_free_cell({-2, -2}) == Cell{-2, -2}, "Negative world cells are valid spawn candidates");
    }

    void attachments_and_rotation() {
        auto scene = Scene::demonstration();
        const auto desk = scene.place(Asset::Desk, {9, 8});
        require(desk.has_value(), "Place desk on clear ground");
        const auto computer = scene.attach(*desk, 0, Asset::Computer);
        require(computer.has_value(), "Attach computer to computer slot");
        const auto left = scene.attach(*desk, 1, Asset::Mug);
        const auto right = scene.attach(*desk, 2, Asset::Planter);
        require(left && right, "Attach independent decorations");
        require(!scene.attach(*desk, 0, Asset::Computer), "Occupied slot rejects a second object");
        require(!scene.attach(*desk, 1, Asset::Computer), "Decoration slot rejects computer");
        require(!scene.attach(*computer, 0, Asset::Mug), "Nested attachment rejected");
        const auto first = drawing(scene, *computer);
        require(first.position.x == 9 * 16 + 8 + 7 && first.position.z == 12,
                "Attachment uses authored local offset and elevation");
        const std::array<Cell, 4> offsets{{{1, 0}, {0, 1}, {-1, 0}, {0, -1}}};
        const std::array<Position, 4> anchors{{{7, -2, 12}, {2, 7, 12}, {-7, 2, 12}, {-2, -7, 12}}};
        for (int turn = 0; turn < 4; ++turn) {
            const auto expected = offsets[static_cast<std::size_t>(turn)];
            const auto cells = scene.footprint(*scene.object(*desk));
            require(cells.size() == 2 && cells[1] == Cell{9 + expected.x, 8 + expected.y},
                    "Asymmetric footprint rotates in all four directions");
            const auto pose = drawing(scene, *computer);
            const auto offset = anchors[static_cast<std::size_t>(turn)];
            require(pose.position.x == 9 * 16 + 8 + offset.x && pose.position.y == 8 * 16 + 8 + offset.y &&
                        pose.facing == static_cast<Facing>(turn),
                    "Parent rotation updates child transform and orientation");
            require(pose.depth > drawing(scene, *desk).depth, "Support draws before its child");
            const auto leftPose = drawing(scene, *left);
            const auto rightPose = drawing(scene, *right);
            require((leftPose.depth < rightPose.depth) ==
                        (leftPose.position.x + leftPose.position.y < rightPose.position.x + rightPose.position.y),
                    "Sibling order follows rotated ground anchors");
            require(pose.depth < std::floor(pose.depth) + 0.9,
                    "Furniture depth must leave the free front row visible to avatars");
            require(scene.turn(*desk).has_value(), "Rotate clear desk");
        }
        require(!scene.move(*desk, {11, 9}), "Out-of-bounds footprint is rejected");
        require(drawing(scene, *computer).position.x == first.position.x, "Failed move leaves child unchanged");
        require(scene.move(*desk, {8, 8}).has_value(), "Move parent");
        require(drawing(scene, *computer).position.x == first.position.x - 16, "Moving parent moves child");
        require(!scene.move(*computer, {0, 0}), "Attached object has no independent ground position");
        require(scene.remove(*desk).has_value() && !scene.object(*computer), "Parent deletion removes children");
    }

    Scene empty_scene() {
        auto doc = Scene::demonstration().document();
        doc.objects.clear();
        return *Scene::from_document(std::move(doc));
    }
    void item_properties() {
        auto scene = empty_scene();
        const auto plant = scene.place(Asset::Planter, {0, 0});
        require(plant.has_value(), "Place property fixture");
        require(!scene.free_cell({0, 0}), "Existing objects block avatars by default");
        require(scene.set_properties(*plant, false, true).has_value(), "Make planter passable and mirrored");
        require(scene.free_cell({0, 0}) && scene.nearest_free_cell({0, 0}) == Cell{0, 0},
                "Passable item allows destinations");
        require(!scene.free_cell({0, 0}, std::array<Cell, 1>{{{0, 0}}}), "An occupant still reserves passable ground");
        require(!scene.place(Asset::Chair, {0, 0}), "Passability does not allow overlapping furniture");
        require(scene.teleport({0, 0}).has_value(), "Avatar can occupy passable furniture");
        require(!scene.set_properties(*plant, true, true) && !scene.object(*plant)->blocks_avatars,
                "Cannot make item solid under avatar");
        const auto restored = Scene::from_document(scene.document());
        require(restored && !restored->object(*plant)->blocks_avatars && restored->object(*plant)->mirrored,
                "Properties survive scene snapshots");
        const auto desk = scene.place(Asset::Desk, {5, 4});
        require(desk && !scene.set_properties(*desk, true, true), "Four-view desk rejects unsupported mirroring");
        require(asset_appearance(Asset::Planter).frames == 1 && asset_appearance(Asset::Planter).mirrorable,
                "Planter shares one frame");
        require(asset_appearance(Asset::Desk).frames == 4, "Desk retains authored views");
    }
    void rotation_tries_other_orientations() {
        auto scene = empty_scene();
        const auto desk = scene.place(Asset::Desk, {5, 4});
        require(desk && scene.place(Asset::Chair, {5, 5}), "Block clockwise anchor destination");
        require(scene.turn(*desk).has_value(), "Rotate around other desk cell");
        const auto placement = std::get<GroundPlacement>(scene.object(*desk)->placement);
        require(placement.facing == Facing::SouthEast && placement.cell == Cell{6, 3},
                "Keep quarter turn by switching pivot before skipping orientation");
        auto fallback = empty_scene();
        const auto other = fallback.place(Asset::Desk, {5, 4});
        require(other && fallback.place(Asset::Chair, {5, 5}) && fallback.place(Asset::Chair, {6, 3}),
                "Block both clockwise pivots");
        require(fallback.turn(*other).has_value() &&
                    std::get<GroundPlacement>(fallback.object(*other)->placement).facing == Facing::SouthWest,
                "Try next orientation only after exhausting pivots");
        auto blocked = empty_scene();
        const auto fixed = blocked.place(Asset::Desk, {5, 4});
        require(fixed.has_value(), "Place fully surrounded desk");
        for (const auto cell : std::vector<Cell>{{5, 5}, {6, 3}, {4, 4}, {7, 4}, {5, 3}, {6, 5}})
            require(blocked.place(Asset::Chair, cell).has_value(), "Block rotation destination");
        const auto before = blocked.document();
        require(!blocked.turn(*fixed) && blocked.document() == before, "Failed rotation preserves the entire scene");
    }
    void room_grid_geometry() {
        const auto rectangle = room_grid({{0, 0}, {3, 0}, {3, 2}, {0, 2}});
        require(rectangle.cells == std::vector<Cell>{{0, 0}, {1, 0}, {2, 0}, {0, 1}, {1, 1}, {2, 1}} &&
                    rectangle.border.size() == 10,
                "Rectangle raster has exact tile coverage and only perimeter edges");
        const auto triangle = room_grid({{0, 0}, {4, 0}, {0, 4}});
        require(triangle.cells.size() == 10 && triangle.border.size() == 16 &&
                    std::ranges::find(triangle.cells, Cell{3, 0}) != triangle.cells.end() &&
                    std::ranges::find(triangle.cells, Cell{3, 1}) == triangle.cells.end(),
                "Diagonal boundary includes center-on-edge cells and becomes a tile staircase");
        const auto concave = room_grid({{0, 0}, {5, 0}, {5, 2}, {2, 2}, {2, 5}, {0, 5}});
        require(concave.cells.size() == 16 && concave.border.size() == 20 &&
                    std::ranges::find(concave.cells, Cell{3, 3}) == concave.cells.end(),
                "Concave notch is preserved without internal tile edges");
        const auto negative = room_grid({{-3, -2}, {0, -2}, {0, 0}, {-3, 0}});
        require(negative.cells.size() == 6 && negative.cells.front() == Cell{-3, -2} &&
                    negative.cells.back() == Cell{-1, -1} && negative.border.size() == 10,
                "Negative coordinates rasterize on the same grid");
        for (const auto* grid : {&rectangle, &triangle, &concave, &negative}) {
            for (const auto edge : grid->border) {
                require(std::abs(edge.from.x - edge.to.x) + std::abs(edge.from.y - edge.to.y) == 1,
                        "Every border segment is a single axis-aligned grid edge");
                int adjoining = 0;
                for (const auto cell : grid->cells) {
                    const bool horizontal = edge.from.y == edge.to.y;
                    if (horizontal && cell.x == std::min(edge.from.x, edge.to.x) &&
                        (cell.y == edge.from.y || cell.y + 1 == edge.from.y))
                        ++adjoining;
                    if (!horizontal && cell.y == std::min(edge.from.y, edge.to.y) &&
                        (cell.x == edge.from.x || cell.x + 1 == edge.from.x))
                        ++adjoining;
                }
                require(adjoining == 1, "Only exposed edges appear in the border");
            }
        }
        const auto repeated = room_grid({{0, 0}, {4, 0}, {0, 4}});
        require(triangle.cells == repeated.cells && triangle.border.size() == repeated.border.size(),
                "Raster cell and edge order is deterministic");
        for (std::size_t i = 0; i < triangle.border.size(); ++i)
            require(triangle.border[i].from == repeated.border[i].from &&
                        triangle.border[i].to == repeated.border[i].to,
                    "Repeated raster has identical ordered edges");
        auto scene = empty_scene();
        const auto outer = scene.add_room("Hall", {{0, 0}, {10, 0}, {10, 9}, {0, 9}});
        const auto inner = scene.add_room("Triangle", {{2, 2}, {6, 2}, {2, 6}});
        require(outer && inner, "Nested raster membership fixture accepted");
        const auto outer_grid = room_grid(scene.room(*outer)->polygon);
        const auto inner_grid = room_grid(scene.room(*inner)->polygon);
        for (int y = 0; y < scene.height(); ++y) {
            for (int x = 0; x < scene.width(); ++x) {
                const Cell cell{x, y};
                const bool in_outer = std::ranges::find(outer_grid.cells, cell) != outer_grid.cells.end();
                const bool in_inner = std::ranges::find(inner_grid.cells, cell) != inner_grid.cells.end();
                require(scene.room_at(cell) == (in_inner   ? *inner
                                                : in_outer ? *outer
                                                           : scene.default_room()->id),
                        "Grid coverage agrees with innermost room membership");
                require(!in_inner || in_outer, "Parent coverage retains child envelope rather than cutting a hole");
            }
        }
        require(room_grid({}).cells.empty() && room_grid({{0, 0}, {1, 1}}).border.empty(),
                "Incomplete drafts have no room grid");
        require(room_grid({{0, 0}, {1, 1}, {2, 2}}).cells.empty(), "Zero-area draft has no room grid");
        require(room_grid({{std::numeric_limits<int>::min(), 0}, {1, 0}, {1, 1}}).cells.empty() &&
                    room_grid({{0, 0}, {std::numeric_limits<int>::max(), 0}, {0, 1}}).border.empty(),
                "Extreme draft input is rejected before coordinate arithmetic");
        require(room_grid({{0, 0}, {kMaxExtent + 1, 0}, {0, 1}}).cells.empty() &&
                    room_grid({{-1025, 0}, {-1024, 0}, {-1024, 1}}).cells.empty() &&
                    room_grid({{kMaxEdge, 0}, {kMaxEdge + 1, 0}, {kMaxEdge, 1}}).cells.empty(),
                "Oversized bounds and out-of-range coordinates produce no grid");
        const auto maximum = room_grid({{1024, 1024}, {kMaxEdge, 1024}, {kMaxEdge, kMaxEdge}, {1024, kMaxEdge}});
        require(maximum.cells.size() == kMaxFloorTiles && maximum.border.size() == 4 * kMaxExtent,
                "Largest supported raster remains bounded and includes maximum coordinates");
    }
    void ground_and_height() {
        auto scene = empty_scene();
        require(scene.set_ground({0, 0}, false).has_value(), "Remove unoccupied ground");
        require(!scene.teleport({0, 0}) && !scene.place(Asset::Chair, {0, 0}), "Hole blocks avatar and objects");
        require(!scene.set_ground({2, 7}, false), "Spawn cannot become a hole");
        require(scene.set_ground({0, 0}, true).has_value(), "Restore ground");
        require(scene.set_elevation({0, 0}, 2).has_value(), "Raise tile");
        require(!scene.place(Asset::Desk, {0, 0}), "Uneven desk footprint rejected");
        require(scene.set_elevation({1, 0}, 2).has_value(), "Match neighboring tile elevation");
        auto desk = scene.place(Asset::Desk, {0, 0});
        require(desk.has_value(), "Level elevated desk accepted");
        auto computer = scene.attach(*desk, 0, Asset::Computer);
        require(computer.has_value(), "Elevated attachment accepted");
        require(drawing(scene, *desk).position.z == 8 && drawing(scene, *computer).position.z == 20,
                "Terrain height propagates into furniture and attachments");
        require(!scene.set_elevation({0, 0}, 3), "Height change cannot break existing footprint");
        require(scene.elevation({0, 0}) == 2, "Failed elevation edit atomic");
        require(!scene.set_elevation({3, 3}, 5), "Height range bounded");
        require(scene.resize(16, 14).has_value() && scene.active({15, 13}), "Expansion adds ground");
        require(scene.teleport({15, 13}).has_value() && !scene.resize(12, 10), "Shrink protects avatar");
        require(scene.width() == 16, "Rejected shrink atomic");
    }
    void polygon_rooms() {
        auto scene = empty_scene();
        auto outer = scene.add_room("Hall", {{0, 0}, {10, 0}, {10, 9}, {0, 9}});
        auto inner = scene.add_room("Office", {{3, 2}, {7, 2}, {7, 6}, {3, 6}});
        auto leaf = scene.add_room("Booth", {{4, 3}, {6, 3}, {6, 5}, {4, 5}});
        require(outer && inner && leaf, "Nested polygon rooms accepted");
        require(scene.parent_room(*leaf) == *inner && scene.parent_room(*inner) == *outer,
                "Canonical immediate parents");
        auto hall = *scene.room(*outer);
        hall.voice = true;
        hall.building = RuleValue::Deny;
        require(scene.update_room(hall).has_value(), "Rules can be changed without removing existing children");
        require(!scene.effective_rule(*leaf, Rule::Building), "Rules inherit across multiple ancestors");
        require(scene.teleport({4, 3}).has_value() && scene.room_at(scene.avatar()) == *leaf && scene.voice_room() == 0,
                "Only innermost room active and parent voice never inherited");
        auto booth = *scene.room(*leaf);
        booth.voice = true;
        booth.building = RuleValue::Allow;
        require(scene.update_room(booth).has_value() && scene.voice_room() == *leaf,
                "Innermost room has independent voice and explicit rules");
        require(scene.paint({1, 1}, Terrain::Wood).has_value(), "Legacy building denial does not gate editing");
        require(scene.place(Asset::Chair, {1, 1}).has_value(), "Legacy building denial does not gate furniture");
        require(scene.paint({4, 3}, Terrain::Wood).has_value(), "Descendant ground remains editable");
        hall.allow_subrooms = RuleValue::Deny;
        require(scene.update_room(hall).has_value(), "Deny new descendants preserves existing descendants");
        require(!scene.add_room("No new room", {{1, 1}, {2, 1}, {2, 2}, {1, 2}}),
                "Ancestor prevents constructing new subrooms");
        auto office = *scene.room(*inner);
        office.polygon = {{3, 1}, {8, 1}, {8, 7}, {3, 7}};
        require(scene.update_room(office).has_value(), "Existing subroom may reshape within the same denying parent");
        auto rejected = office;
        rejected.polygon = {{0, 1}, {11, 1}, {11, 7}, {0, 7}};
        require(!scene.update_room(rejected) && scene.room(*inner)->polygon == office.polygon,
                "Rejected reshape leaves the existing room polygon unchanged");
        require(!scene.set_ground({4, 3}, false), "Room interior retains ground");
        require(!scene.resize(8, 10), "Shrink protects room polygon");
        require(scene.remove_room(*inner).has_value() && scene.parent_room(*leaf) == *outer,
                "Removing middle room reparents descendants geometrically");
        require(!scene.add_room("Crossing", {{8, 1}, {11, 1}, {11, 3}, {8, 3}}), "Crossing room boundaries rejected");
        auto boundary = empty_scene();
        require(boundary.add_room("Parent", {{0, 0}, {6, 0}, {6, 6}, {0, 6}}).has_value(), "Parent for touching child");
        require(boundary.add_room("Touching", {{0, 1}, {2, 1}, {2, 3}, {0, 3}}).has_value(),
                "Touching nested boundary accepted");
        require(!scene.add_room("Bowtie", {{1, 1}, {3, 3}, {1, 3}, {3, 1}}), "Self intersecting polygon rejected");
        require(!scene.add_room("Line", {{1, 1}, {2, 2}, {3, 3}}), "Degenerate polygon rejected");
        auto concave = empty_scene();
        require(concave.add_room("L", {{0, 0}, {5, 0}, {5, 2}, {2, 2}, {2, 5}, {0, 5}}).has_value(),
                "Concave simple polygons supported");
        require(concave.room_at({1, 3}) != concave.default_room()->id &&
                    concave.room_at({3, 3}) == concave.default_room()->id,
                "Concave notch falls back to the default room");
        auto diagonal = empty_scene();
        require(diagonal.add_room("Triangle", {{0, 0}, {4, 0}, {0, 4}}).has_value(), "Diagonal polygons supported");
        require(!diagonal.set_ground({3, 0}, false), "Polygon sliver overlap retains ground");
        require(diagonal.set_ground({4, 0}, false).has_value(), "Edge-only adjacent ground can be removed");
    }
    void touching_room_relations() {
        struct Case {
            std::vector<Cell> a, b;
            bool valid;
            int parent;
        };
        const std::vector<Case> cases{
            {{{0, 0}, {4, 0}, {4, 4}, {0, 4}}, {{4, 0}, {8, 0}, {8, 4}, {4, 4}}, true, 0},
            {{{0, 0}, {3, 0}, {3, 3}, {0, 3}}, {{3, 3}, {6, 3}, {6, 6}, {3, 6}}, true, 0},
            {{{0, 0}, {8, 0}, {8, 8}, {0, 8}}, {{0, 0}, {3, 0}, {3, 3}, {0, 3}}, true, 1},
            {{{0, 0}, {4, 0}, {4, 4}, {0, 4}}, {{0, 0}, {4, 0}, {0, 4}}, true, 1},
            {{{0, 0}, {4, 0}, {4, 4}, {0, 4}}, {{4, 4}, {4, 0}, {0, 0}, {0, 4}}, false, 0},
            {{{0, 0}, {4, 0}, {4, 4}, {0, 4}}, {{0, 0}, {2, 0}, {4, 0}, {4, 4}, {0, 4}}, false, 0},
            {{{0, 0}, {4, 0}, {4, 4}, {0, 4}}, {{2, 0}, {6, 0}, {6, 4}, {2, 4}}, false, 0},
            {{{0, 2}, {4, 2}, {4, 6}, {0, 6}}, {{2, 2}, {4, 4}, {6, 2}, {4, 0}}, false, 0},
            {{{0, 0}, {4, 0}, {4, 1}, {1, 1}, {1, 4}, {0, 4}}, {{1, 1}, {3, 1}, {1, 3}}, true, 0}};
        for (const auto& c : cases) {
            auto scene = empty_scene();
            const auto a = scene.add_room("A", c.a);
            require(a.has_value(), "First room valid");
            const auto b = scene.add_room("B", c.b);
            require(b.has_value() == c.valid, "Touching room relation agrees with server fixtures");
            if (b)
                require(scene.parent_room(*b) == (c.parent ? *a : scene.default_room()->id),
                        "Touching parent uses full containment before the global fallback");
        }
    }
    void legacy_building_rules() {
        auto scene = empty_scene();
        auto id = scene.add_room("Editable", {{0, 0}, {10, 0}, {10, 9}, {0, 9}});
        require(id.has_value(), "Create editable room");
        auto room = *scene.room(*id);
        room.building = RuleValue::Deny;
        require(scene.update_room(room).has_value(), "Load legacy building setting");
        require(scene.set_ground({1, 1}, true).has_value(), "Legacy building setting does not gate ground editing");
        require(scene.set_elevation({1, 1}, 1).has_value() && scene.set_elevation({1, 1}, 0).has_value(),
                "Legacy building setting does not gate height editing");
        auto desk = scene.place(Asset::Desk, {4, 3});
        require(desk.has_value(), "Legacy building setting does not gate placement");
        auto child = scene.attach(*desk, 0, Asset::Computer);
        require(child.has_value(), "Legacy building setting does not gate decoration");
        require(scene.turn(*desk).has_value() && scene.turn(*child).has_value(),
                "Legacy building setting does not gate rotation");
        require(scene.move(*desk, {6, 3}).has_value(), "Legacy building setting does not gate moves");
        require(scene.remove(*desk).has_value() && !scene.object(*child),
                "Legacy building setting does not gate removal");
    }
    void four_edge_bounds() {
        auto scene = empty_scene();
        require(scene.paint({0, 0}, Terrain::Wood).has_value(), "Mark original corner");
        require(scene.set_elevation({0, 0}, 2).has_value(), "Mark original height");
        require(scene.set_ground({11, 9}, false).has_value(), "Mark original hole");
        const auto desk = scene.place(Asset::Desk, {5, 3});
        require(desk.has_value(), "Place world anchored furniture");
        const auto room = scene.add_room("Original room", {{3, 2}, {8, 2}, {8, 6}, {3, 6}});
        require(room.has_value(), "Place world anchored room");
        const auto before = drawing(scene, *desk);
        require(scene.resize_bounds({-3, -2}, 15, 12).has_value(), "Expand minimum x and y edges");
        require(scene.origin() == Cell{-3, -2} && scene.width() == 15 && scene.height() == 12,
                "Signed origin describes expanded bounds");
        require(scene.active({-3, -2}) && scene.terrain({-3, -2}) == Terrain::Grass && scene.elevation({-3, -2}) == 0,
                "New negative tiles have default ground");
        require(scene.terrain({0, 0}) == Terrain::Wood && scene.elevation({0, 0}) == 2 && !scene.active({11, 9}),
                "Expansion preserves terrain by world coordinate");
        require(scene.avatar() == Cell{2, 7} && scene.room_at({4, 3}) == *room &&
                    drawing(scene, *desk).position.x == before.position.x,
                "Expansion preserves world entities");
        require(scene.resize(17, 14).has_value() && scene.origin() == Cell{-3, -2} && scene.active({13, 11}),
                "Extent resize expands maximum edges without moving minimum edges");
        require(scene.resize_bounds({-2, -1}, 15, 12).has_value(), "Shrink all four clear edges");
        require(scene.origin() == Cell{-2, -1} && scene.width() == 15 && scene.height() == 12,
                "Four-edge shrink updates bounds");
        require(scene.teleport({-2, -1}).has_value(), "Negative tile accepts avatar");
        require(!scene.resize_bounds({-1, -1}, 14, 12) && scene.origin() == Cell{-2, -1},
                "Minimum-edge shrink protects avatar atomically");
        require(scene.teleport({2, 7}).has_value(), "Return to spawn");
        require(!scene.resize_bounds({4, -1}, 9, 12), "Minimum-edge shrink protects original spawn");
        require(!scene.resize_bounds({-2, 3}, 15, 8), "Minimum-edge shrink protects room vertices");
        require(scene.resize_bounds({-5, -5}, 18, 16).has_value(), "Expand for negative objects and rooms");
        const auto negative = scene.place(Asset::Chair, {-4, -4});
        require(negative.has_value() && drawing(scene, *negative).depth < 0,
                "Negative objects retain signed depth bands");
        const auto negative_room = scene.add_room("Negative room", {{-5, -5}, {-2, -5}, {-2, -2}, {-5, -2}});
        require(negative_room.has_value() && scene.room_at({-4, -4}) == *negative_room,
                "Negative polygon room is valid");
        auto restored = Scene::from_document(scene.document());
        require(restored && restored->origin() == scene.origin() && restored->room_at({-4, -4}) == *negative_room &&
                    restored->terrain({0, 0}) == Terrain::Wood && !restored->active({11, 9}),
                "Signed bounds snapshot round trip");
        require(!scene.resize_bounds({std::numeric_limits<int>::max(), 0}, 10, 10),
                "Extreme origin rejected before arithmetic");
        require(!scene.resize_bounds({0, std::numeric_limits<int>::min()}, 10, 10),
                "Negative extreme origin rejected before arithmetic");
        auto invalid = scene.document();
        invalid.origin = {1025, 0};
        require(!Scene::from_document(invalid), "Imported origin bounded");
    }
    void documents() {
        auto scene = Scene::demonstration();
        require(scene.set_elevation({0, 0}, -2).has_value(), "Negative elevations supported");
        require(scene.set_ground({11, 9}, false).has_value(), "Snapshot includes mask");
        auto room = scene.add_room("Saved", {{0, 0}, {3, 0}, {3, 3}, {0, 3}}, 0x445566);
        require(room && scene.room(*room)->color == 0x445566, "Room creation accepts selected color");
        require(!scene.add_room("Invalid color", {{9, 7}, {11, 7}, {11, 9}, {9, 9}}, 0x1000000),
                "Room creation rejects invalid color atomically");
        require(room.has_value(), "Snapshot includes room");
        auto colored = *scene.room(*room);
        colored.color = 0x12abef;
        require(scene.update_room(colored).has_value(), "Room color can be changed");
        auto invalidColor = colored;
        invalidColor.color = 0x1000000;
        require(!scene.update_room(invalidColor) && scene.room(*room)->color == 0x12abef,
                "Invalid room color rejected atomically");
        auto saved = scene.document();
        auto restored = Scene::from_document(saved);
        require(restored && restored->id() == scene.id() && restored->objects().size() == scene.objects().size() &&
                    restored->elevation({0, 0}) == -2 && !restored->active({11, 9}) &&
                    restored->room_at({1, 1}) == *room && restored->room(*room)->color == 0x12abef,
                "Full snapshot round trip");
        auto added = restored->place(Asset::Chair, {0, 5});
        require(added && *added > saved.objects.back().id, "Object allocator resumes after loaded IDs");
        auto invalid = saved;
        invalid.objects.push_back(invalid.objects.front());
        require(!Scene::from_document(invalid), "Duplicate IDs rejected");
        invalid = saved;
        invalid.objects[1].placement = Attachment{invalid.objects[1].id, 0, Facing::NorthEast};
        require(!Scene::from_document(invalid), "Attachment cycles rejected");
        invalid = saved;
        invalid.tiles.pop_back();
        require(!Scene::from_document(invalid), "Wrong tile count rejected");
        invalid = saved;
        invalid.tiles[0].terrain = static_cast<Terrain>(99);
        require(!Scene::from_document(invalid), "Invalid enums rejected");
        invalid = saved;
        std::get<GroundPlacement>(invalid.objects[0].placement).cell.x = std::numeric_limits<int>::max();
        require(!Scene::from_document(invalid), "Oversized cell coordinates rejected before footprint math");
        invalid = saved;
        std::get<GroundPlacement>(invalid.objects.back().placement).cell.x = std::numeric_limits<int>::max();
        require(!Scene::from_document(invalid), "All raw roots validated before pairwise footprints");
        invalid = saved;
        std::ranges::find(invalid.rooms, *room, &Room::id)->polygon[0].x = std::numeric_limits<int>::max();
        require(!Scene::from_document(invalid), "Oversized polygon rejected before geometry math");

        const auto before = restored->document();
        const auto rejected = restored->restore_document(invalid);
        require(!rejected && rejected.error() == Error::InvalidPolygon && restored->document() == before,
                "A late room validation failure preserves all live edits");
        invalid.tiles[0].terrain = static_cast<Terrain>(99);
        const auto terrain = restored->restore_document(invalid);
        require(!terrain && terrain.error() == Error::InvalidDocument && restored->document() == before,
                "Invalid terrain is reported before invalid room geometry");
    }

    void ground_side_faces() {
        auto document = Scene::demonstration().document();
        document.width = document.height = 2;
        document.origin = {-3, -4};
        document.avatar = document.spawn = document.origin;
        document.tiles.assign(4, Tile{});
        document.objects.clear();
        document.rooms.clear();
        auto restored = Scene::from_document(document);
        require(restored.has_value(), "Signed ground fixture valid");
        auto& scene = *restored;
        require(scene.ground_sides({-3, -4}).east.empty() && scene.ground_sides({-3, -4}).south.empty(),
                "Equal overlapping slabs have no internal faces");
        require(scene.ground_sides({-2, -3}).east == std::vector<GroundFace>{{0, 8}},
                "Zero-elevation map border exposes full material thickness");
        require(scene.set_elevation({-3, -4}, 2).has_value(), "Raise tile");
        require(scene.set_elevation({-2, -4}, 1).has_value(), "Raise east neighbor");
        require(scene.set_elevation({-3, -3}, -1).has_value(), "Lower south neighbor");
        auto sides = scene.ground_sides({-3, -4});
        require(sides.east == std::vector<GroundFace>{{0, 4}} && sides.south == std::vector<GroundFace>{{0, 8}},
                "Exposed bands stop at material bottom rather than extending to lower terrain");
        require(scene.set_elevation({-2, -4}, 2).has_value(), "Equal adjacent top");
        require(scene.ground_sides({-3, -4}).east.empty(), "Shared equal-height faces hidden");
        require(scene.set_ground({-2, -4}, false).has_value(), "Hole beside raised tile");
        require(scene.ground_sides({-3, -4}).east == std::vector<GroundFace>{{0, 8}},
                "Hole exposes entire finite slab");
        require(scene.ground_sides({-2, -4}).east.empty(), "Inactive tiles never emit sides");
        require(scene.set_elevation({-3, -4}, 4).has_value() && scene.set_elevation({-3, -3}, -4).has_value(),
                "Maximum elevation separation");
        require(scene.ground_sides({-3, -4}).south == std::vector<GroundFace>{{0, 8}},
                "Large gaps never stretch a slab");
        require(scene.ground_sides({-4, -4}).east.empty(), "Outside tiles have no faces");
        require(scene.set_ground({-2, -4}, true).has_value(), "Restore neighbor");
        require(scene.paint({-3, -4}, Terrain::Stone).has_value(), "Thick stone");
        require(scene.paint({-2, -4}, Terrain::Wood).has_value(), "Thin neighbor");
        require(scene.set_elevation({-3, -4}, 0).has_value() && scene.set_elevation({-2, -4}, -1).has_value(),
                "Thin neighbor lies inside stone interval");
        require(scene.ground_sides({-3, -4}).east == std::vector<GroundFace>{{0, 4}, {12, 4}},
                "Interior overlap creates two exposed bands");
        require(scene.set_elevation({-2, -4}, 0).has_value(), "Equal top with unequal thickness");
        require(scene.ground_sides({-3, -4}).east == std::vector<GroundFace>{{8, 8}},
                "Stone remains visible beneath a flush wood pane");
        require(scene.set_elevation({-2, -3}, -4).has_value(), "Negative map border");
        require(scene.ground_sides({-2, -3}).south == std::vector<GroundFace>{{0, 8}},
                "Negative-elevation borders have the same finite thickness");
        require(terrain_appearance(Terrain::Wood).thickness == 8 && terrain_appearance(Terrain::Stone).thickness == 16,
                "Current materials are at least half a block thick");
    }
    void floors() {
        auto scene = Scene::demonstration();
        require(scene.add_floor(1).has_value() && scene.add_floor(-1).has_value(), "Add floors");
        require(!scene.add_floor(1) && !scene.add_floor(5), "Duplicate and out-of-range floors rejected");
        require(scene.free_cell({2, 7, 1}, std::array{Cell{2, 7, 0}}), "Same XY on other floor is free");
        require(scene.nearest_free_cell({2, 7, 1}, std::array{Cell{2, 7, 0}}) == Cell{2, 7, 1},
                "Nearest free retains floor");
        require(scene.place(Asset::Desk, {5, 3, 1}).has_value(), "Furniture stacked across floors");
        require(!scene.free_cell({6, 3, 1}) && scene.free_cell({6, 3, -1}), "Desk footprint stays on its floor");
        const auto lower = scene.add_room("Lower", {{0, 0}, {3, 0}, {3, 3}, {0, 3}}, 0x5865f2, 0);
        const auto upper = scene.add_room("Upper", {{0, 0}, {3, 0}, {3, 3}, {0, 3}}, 0x5865f2, 1);
        require(lower && upper && scene.room_at({1, 1, 1}) == *upper &&
                    scene.parent_room(*upper) == scene.default_room()->id,
                "Stacked rooms are independent");
        require(scene.paint({0, 0, 1}, Terrain::NeonCyan).has_value(), "Paint upper floor");
        require(scene.resize_bounds({-1, -1}, 13, 11).has_value() && scene.terrain({0, 0, 1}) == Terrain::NeonCyan,
                "Resize preserves all floors");
        const auto restored = Scene::from_document(scene.document());
        require(restored && restored->has_floor(1) && restored->terrain({0, 0, 1}) == Terrain::NeonCyan,
                "All floors survive document restore");
        require(scene.teleport({0, 0, 1}).has_value() && !scene.remove_floor(1), "Cannot remove occupied floor");
        require(scene.teleport({0, 0, 0}).has_value() && scene.remove_floor(1).has_value(),
                "Empty floor and contents can be removed");
        require(!scene.has_floor(1) && !scene.room(*upper), "Floor removal removes its rooms");
    }
    void attachment_slots_replace_atomically() {
        auto scene = Scene::demonstration();
        const auto before = scene.document();
        require(!scene.set_attachment(1, 1, Asset::Computer) && scene.document() == before,
                "Incompatible replacement preserves occupied slot");
        const auto changed = scene.set_attachment(1, 1, Asset::Planter);
        require(changed && scene.object(*changed)->asset == Asset::Planter, "Replace explicit slot");
        require(scene.objects().size() == before.objects.size(), "Replacement keeps object count");
        require(scene.set_properties(*changed, true, true).has_value(), "Customize slot item");
        const auto customized = scene.document();
        require(scene.set_attachment(1, 1, Asset::Planter) == *changed && scene.document() == customized,
                "Choosing current asset preserves properties and identity");
        require(scene.set_attachment(1, 1, std::nullopt) == 0, "Clear explicit slot");
        require(!scene.set_attachment(1, 99, Asset::Mug), "Missing slot rejected");
        require(!scene.set_attachment(2, 0, Asset::Mug), "Attachments cannot own slots");
        require(Scene::from_document(scene.document()).has_value(), "Slot edits preserve document invariants");
    }
    void independent_floor_bounds() {
        require(FloorBounds::from_edges(-1024, -1024, -1023, -1023) == FloorBounds{{-1024, -1024}, 1, 1},
                "Minimum signed origin and a single tile");
        require(FloorBounds::from_edges(1024, 1024, kMaxEdge, kMaxEdge) ==
                    FloorBounds{{1024, 1024}, kMaxExtent, kMaxExtent},
                "Maximum origin and dimensions");
        require(!FloorBounds::from_edges(-1025, 0, -1024, 1) && !FloorBounds::from_edges(0, 0, kMaxExtent + 1, 1) &&
                    !FloorBounds::from_edges(0, 0, 1, 0) &&
                    !FloorBounds::from_edges(std::numeric_limits<int>::max(), 0, std::numeric_limits<int>::min(), 1),
                "Reject invalid origins, dimensions and overflowing edge differences");
        auto scene = Scene::demonstration();
        require(scene.add_floor(-1).has_value(), "Add basement");
        require(scene.resize_floor_bounds(-1, {{-5, 3}, 3, 2}).has_value(), "Independent signed bounds");
        require(scene.width() == 12 && scene.height() == 10 && scene.width(-1) == 3 && scene.height(-1) == 2,
                "Floor resize leaves other dimensions unchanged");
        require(scene.active({-5, 3, -1}) && !scene.active({0, 3, -1}), "Floor-specific containment");
        require(scene.paint({-3, 4, -1}, Terrain::NeonPink).has_value() &&
                    scene.set_elevation({-3, 4, -1}, 2).has_value(),
                "Asymmetric grid indexing");
        require(scene.nearest_free_cell({100, 100, -1}) == Cell{-3, 4, -1}, "Nearest-free searches independent bounds");
        require(scene.add_room("Basement", {{-5, 3}, {-2, 3}, {-2, 5}, {-5, 5}}, 0x5865f2, -1).has_value(),
                "Room outside floor zero");
        const auto basement = scene.document().floors;
        require(scene.resize_floor_bounds(0, {{0, 0}, 10, 9}).has_value() && scene.document().floors == basement,
                "Floor zero resize preserves basement");
        require(!scene.resize_floor_bounds(-1, {{-5, 3}, 2, 2}), "Shrink cannot clip room");
        const auto restored = Scene::from_document(scene.document());
        require(restored && restored->elevation({-3, 4, -1}) == 2 &&
                    restored->terrain({-3, 4, -1}) == Terrain::NeonPink,
                "Independent bounds roundtrip");
        auto legacy = Scene::demonstration().document();
        legacy.floors.push_back({1, legacy.tiles});
        auto old = Scene::from_document(legacy);
        require(old && old->resize_floor_bounds(0, {{0, 0}, 10, 9}).has_value() && old->width(1) == 12 &&
                    old->height(1) == 10,
                "Root resizing freezes legacy inherited bounds");
    }
    void new_materials() {
        auto scene = Scene::demonstration();
        for (const auto terrain : {Terrain::NaturalStone, Terrain::NeonCyan, Terrain::NeonPink}) {
            require(scene.paint({0, 0}, terrain).has_value(), "New material can be painted");
            auto loaded = Scene::from_document(scene.document());
            require(loaded && loaded->terrain({0, 0}) == terrain, "New material round trips");
            require(terrain_variants(terrain).size() == 1, "New material has one shared texture");
            require(terrain_appearance(terrain).thickness > 0, "Material has finite thickness");
        }
        require(terrain_appearance(Terrain::NaturalStone).thickness == 32, "Natural stone is two blocks thick");
        require(terrain_appearance(Terrain::NeonCyan).thickness == 1, "Neon is ultrathin");
        require(scene.paint({0, 0}, Terrain::NaturalStone).has_value(), "Stone painted");
        require(scene.paint({1, 0}, Terrain::NeonPink).has_value(), "Neon neighbor painted");
        require(scene.ground_sides({0, 0}).east == std::vector<GroundFace>{{0, 32}},
                "Translucent neighbor does not erase visible stone behind it");
        require(!scene.paint({0, 0}, static_cast<Terrain>(6)), "Unknown material remains invalid");
    }
    void terrain_patterns() {
        const auto variants = terrain_variants(Terrain::Grass);
        require(variants.size() == 4, "Grass has four distinct texture variants");
        std::array<int, 4> counts{};
        for (int y = -32; y < 32; ++y)
            for (int x = -32; x < 32; ++x) {
                const auto variant = terrain_variant(Terrain::Grass, {x, y}, PatternMode::Random);
                require(variant >= 0 && variant < 4, "Variant index remains inside catalog");
                require(variant == terrain_variant(Terrain::Grass, {x, y}, PatternMode::Random),
                        "Weighted selection is stable per world coordinate");
                ++counts[variant];
                require(terrain_variant(Terrain::Stone, {x, y}, PatternMode::Fixed) == 0,
                        "Stone keeps one aligned connecting texture");
            }
        require(counts[0] > 2000 && counts[1] > 300 && counts[2] > 100 && counts[3] > 10 && counts[3] < 200 &&
                    counts[3] < counts[2],
                "Weighted distribution keeps flowered grass rare");
        for (int x = 0; x < 4; ++x)
            require(terrain_variant(Terrain::Grass, {x, 0}, PatternMode::Cycle) == x,
                    "Cycle visits actual texture variants in order");
        require(terrain_variant(Terrain::Grass, {-1, 0}, PatternMode::Cycle) == 3,
                "Cycle normalizes negative coordinates");
        require(terrain_variant(Terrain::Grass, {1, -1}, PatternMode::Cycle) ==
                    terrain_variant(Terrain::Grass, {5, 3}, PatternMode::Cycle),
                "Cycle repeats every four cells");
    }
    void independent_scenes() {
        auto first = Scene::demonstration();
        auto second = Scene::demonstration(true);
        require(first.paint({0, 0}, Terrain::Wood).has_value(), "Paint succeeds");
        require(second.terrain({0, 0}) == Terrain::Grass, "Independent Spaces do not share map state");
    }
    void monitors_and_video_connections() {
        auto document = Scene::demonstration().document();
        auto normalized = document;
        for (auto& object : normalized.objects) {
            object.monitor_width = object.id % 2 ? 0 : 3;
            object.monitor_diagonal = true;
        }
        const auto canonical = Scene::from_document(normalized);
        require(canonical && canonical->document() == document,
                "Non-monitor configuration is canonicalized to the default model values");
        document.objects.clear();
        auto loaded = Scene::from_document(document);
        require(loaded.has_value(), "Empty scene is valid");
        auto scene = std::move(*loaded);
        const auto id = scene.place(Asset::Monitor, {1, 1});
        require(id.has_value(), "Monitor can be placed directly on ground");
        require(!scene.set_monitor_properties(*id, 3, false), "Monitor width is one of two, four, six or eight cells");
        for (int width : {2, 4, 6, 8}) {
            for (bool diagonal : {false, true}) {
                require(scene.set_monitor_properties(*id, width, diagonal).has_value(),
                        "Monitor configuration is valid");
                const auto cells = scene.footprint(*scene.object(*id));
                require(cells.size() == 2, "Screen overhang occupies only its two stand tiles");
                const int first = (width - 2) / 2;
                for (int i = 0; i < 2; ++i)
                    require(cells[i] == Cell{1 + first + i, diagonal ? 1 + first + i : 1},
                            "Monitor chain follows its configured diagonal");
                const auto before = scene.document();
                const auto front = scene.monitor_geometry(*id, diagonal ? Facing::NorthWest : Facing::NorthEast);
                const auto back = scene.monitor_geometry(*id, diagonal ? Facing::SouthEast : Facing::SouthWest);
                require(front && back && front->front != back->front, "Physical monitor front follows only the camera");
                require(front->corners[0].y < front->corners[3].y, "Monitor has a vertical face");
                if (diagonal) {
                    const double projectedWidth = std::abs(front->corners[1].x - front->corners[0].x);
                    const double projectedHeight = front->corners[3].y - front->corners[0].y;
                    require(std::abs(projectedWidth / projectedHeight - 16.0 / 9.0) < 0.0001,
                            "Front diagonal monitor preserves the video aspect ratio in dimetric projection");
                }
                require(scene.document() == before, "Projecting a monitor never changes its physical layout");
                require(Scene::from_document(before).has_value(), "Monitor configuration round trips");
                for (int turn = 0; turn < 4; ++turn) {
                    auto rotatedDocument = before;
                    auto& ground = std::get<GroundPlacement>(rotatedDocument.objects.back().placement);
                    ground.cell = std::array<Cell, 4>{{{1, 1}, {9, 1}, {9, 8}, {1, 9}}}[turn];
                    ground.facing = static_cast<Facing>(turn);
                    const auto rotatedScene = Scene::from_document(rotatedDocument);
                    require(rotatedScene.has_value(), "Each physical monitor facing can be restored");
                    const auto footprint = rotatedScene->footprint(*rotatedScene->object(*id));
                    for (int i = 0; i < 2; ++i) {
                        const auto offset = rotated({first + i, diagonal ? first + i : 0, 0}, ground.facing);
                        require(footprint[i] == Cell{ground.cell.x + offset.x, ground.cell.y + offset.y},
                                "Facing rotates every monitor footprint cell");
                    }
                    for (int view = 0; view < 4; ++view) {
                        const auto camera = static_cast<Facing>(view);
                        const auto geometry = rotatedScene->monitor_geometry(*id, camera);
                        ScreenPoint center{};
                        for (const auto cell : footprint) {
                            const auto point =
                                project({cell.x * kSubcells + kSubcells / 2, cell.y * kSubcells + kSubcells / 2, 0},
                                        camera);
                            center.x += point.x / footprint.size();
                            center.y += point.y / footprint.size();
                        }
                        const auto left = geometry->corners[3], right = geometry->corners[2];
                        require(std::abs((left.x + right.x) / 2.0 - center.x) < 0.0001 &&
                                    std::abs((left.y + right.y) / 2.0 + 32.0 - center.y) < 0.0001,
                                "Monitor stand is centered over its footprint in every physical and camera facing");
                    }
                }
            }
        }
        auto invalid = scene.document();
        invalid.objects.back().monitor_width = 3;
        require(!Scene::from_document(invalid), "Invalid serialized monitor width is rejected");
        require(scene.remove(*id).has_value(), "Monitor can be removed");
        require(scene.add_floor(1).has_value(), "Upper floor exists");
        const auto upperMonitor = scene.place(Asset::Monitor, {1, 1, 1});
        const auto first = scene.add_room("Lower", {{0, 0}, {4, 0}, {4, 4}, {0, 4}});
        const auto second = scene.add_room("Upper", {{0, 0}, {4, 0}, {4, 4}, {0, 4}}, 0x5865f2, 1);
        require(upperMonitor && first && second, "Rooms and target monitor can span floors");
        const auto a = scene.add_video_connection(*first, VideoConnectionSource::Any, 0);
        const auto b = scene.add_video_connection(*second, VideoConnectionSource::UserBroadcast, 42);
        require(a && b, "Any and exact-user video connections can be created");
        require(!scene.add_video_connection(*first, VideoConnectionSource::UserBroadcast, 0),
                "User connection requires an account");
        require(!scene.add_video_connection(*first,
                                            VideoConnectionSource::UserBroadcast,
                                            static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) + 1),
                "User connection rejects account identifiers outside the database range");
        invalid = scene.document();
        invalid.rooms.back().connections.front().user_id =
            static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) + 1;
        require(!Scene::from_document(invalid), "Serialized user connections enforce the database identifier range");
        require(scene.set_video_connection_monitor(*first, *a, *upperMonitor, true).has_value(),
                "Monitor can display another floor's room");
        require(scene.set_video_connection_monitor(*second, *b, *upperMonitor, true).has_value(),
                "Monitor can be reassigned");
        require(scene.room(*first)->connections.front().monitors.empty(),
                "Reassignment removes the previous binding and keeps its connection");
        require(scene.set_video_connection_monitor(*first, *a, *upperMonitor, false).has_value() &&
                    scene.room(*second)->connections.front().monitors.size() == 1,
                "Unchecking an unrelated connection preserves the actual binding");
        invalid = scene.document();
        std::ranges::find(invalid.rooms, *first, &Room::id)->connections.front().monitors.push_back(*upperMonitor);
        require(!Scene::from_document(invalid), "A monitor cannot be assigned twice across rooms");
        require(scene.set_video_connection_monitor(*first, *a, *upperMonitor, true).has_value(),
                "Binding returns to the lower room");
        require(scene.remove_floor(1).has_value(), "Removing a monitor floor prunes cross-floor bindings");
        require(scene.room(*first)->connections.size() == 1 && scene.room(*first)->connections.front().monitors.empty(),
                "Derived deletion cleanup retains an empty configured connection");
    }

    void desktop_monitors_and_accessories() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto scene = *Scene::from_document(document);
        require(scene.add_floor(1).has_value(), "Desk can stand on another floor");
        require(scene.set_elevation({5, 4, 1}, 2).has_value() && scene.set_elevation({6, 4, 1}, 2).has_value(),
                "Desk ground can be raised");
        const int desk = *scene.place(Asset::Desk, {5, 4, 1});
        const int monitor = *scene.set_attachment(desk, 0, Asset::Monitor);
        const int room = scene.default_room()->id;
        const int connection = *scene.add_video_connection(room, VideoConnectionSource::Activity, 0);
        require(scene.set_video_connection_monitor(room, connection, monitor, true).has_value(),
                "Room routes video to a desk monitor across floors");
        require(scene.footprint(*scene.object(monitor)).empty(), "Desktop screen adds no ground footprint");
        require(!scene.set_monitor_properties(monitor, 4, true), "Desk screen has fixed fitted dimensions");
        for (int turn = 0; turn < 4; ++turn) {
            auto copy = scene.document();
            auto& placed = std::get<GroundPlacement>(copy.objects.front().placement);
            placed.facing = static_cast<Facing>(turn);
            for (auto& tile : copy.floors.front().tiles) tile.elevation = 2;
            auto rotatedScene = Scene::from_document(copy);
            require(rotatedScene.has_value(), "Rotated desk and connected monitor round trip");
            const auto anchor = rotated({7, -2, 12}, placed.facing);
            const Position base{5 * kSubcells + 8 + anchor.x,
                                4 * kSubcells + 8 + anchor.y,
                                kFloorHeight + 2 * kHeightStep + anchor.z};
            for (int view = 0; view < 4; ++view) {
                const auto camera = static_cast<Facing>(view);
                const auto geometry = rotatedScene->monitor_geometry(monitor, camera);
                const auto projected = project(base, camera);
                require(geometry && geometry->stand_height == kSubcells / 4, "Desktop stand is short");
                const auto left = geometry->corners[3], right = geometry->corners[2];
                require(std::abs((left.x + right.x) / 2 - projected.x) < 0.0001 &&
                            std::abs((left.y + right.y) / 2 + 8 - projected.y) < 0.0001,
                        "Monitor is centered on its desk slot at every view and desk facing");
                require(std::abs(std::abs(right.x - left.x) / (left.y - geometry->corners[0].y) - 16.0 / 9.0) < 0.0001,
                        "Fitted screen keeps exact 16:9 dimensions");
            }
        }
        for (auto asset : {Asset::MiniPc, Asset::PcTower, Asset::Headphones, Asset::Succulent}) {
            require(scene.set_attachment(desk, 1, asset).has_value(), "PC accessories fit a side slot");
            require(scene.set_attachment(desk, 2, asset).has_value(), "Accessories fit either side");
            const auto before = scene.document();
            require(!scene.set_attachment(desk, 0, asset) && scene.document() == before,
                    "Invalid replacement preserves monitor and connection atomically");
            require(!scene.place(asset, {0, 0}), "Small desk accessories cannot be placed on ground");
            require(Scene::from_document(before).has_value(), "New accessories persist and restore");
        }
        auto invalid = scene.document();
        std::ranges::find(invalid.objects, monitor, &Object::id)->monitor_width = 4;
        require(!Scene::from_document(invalid), "Serialized desk screen cannot acquire a ground-monitor width");
        require(scene.set_attachment(desk, 0, Asset::Computer).has_value(), "Decorative PC can replace monitor");
        require(scene.room(room)->connections.front().monitors.empty(), "Replacement prunes the old video target");
        const int replacement = *scene.set_attachment(desk, 0, Asset::Monitor);
        require(scene.set_video_connection_monitor(room, connection, replacement, true).has_value(),
                "Replacement monitor can be connected normally");
        require(scene.remove(desk).has_value() && !scene.object(replacement) &&
                    scene.room(room)->connections.front().monitors.empty(),
                "Deleting desk also prunes child video targets");
        require(Scene::from_document(scene.document()).has_value(), "Cleanup leaves a valid document");
    }

    void room_destinations() {
        auto scene = Scene::demonstration();
        const auto parent = scene.add_room("Hall", {{0, 0}, {4, 0}, {4, 5}, {0, 5}});
        const auto child = scene.add_room("Child", {{1, 1}, {3, 1}, {3, 3}, {1, 3}});
        require(parent && child, "Nested destination rooms valid");
        const auto destination = scene.nearest_room_cell(*parent);
        require(destination && scene.room_at(*destination) == *parent, "Target resolves to exact parent room");
        std::vector<Cell> occupied;
        for (const auto cell : room_grid(scene.room(*parent)->polygon).cells)
            if (scene.room_at(cell) == *parent)
                occupied.push_back(cell);
        const auto full = scene.nearest_room_cell(*parent, occupied);
        require(!full && full.error() == Error::Full, "A full parent never falls back into its child");
        const auto inside = scene.nearest_room_cell(*child);
        require(inside && scene.room_at(*inside) == *child, "Child can be targeted independently");
        require(!scene.nearest_room_cell(999), "Unknown room rejected");
        require(scene.avatar() == Cell{2, 7}, "Finding a destination does not move optimistically");
    }
    void global_default_room() {
        auto legacy = Scene::demonstration().document();
        legacy.rooms = {{1, "Legacy", {{0, 0}, {2, 0}, {2, 2}, {0, 2}}}};
        auto loaded = Scene::from_document(legacy);
        require(loaded && loaded->default_room() && loaded->default_room()->id == 2,
                "Legacy normalization chooses the first free positive identity without renumbering rooms");
        auto scene = *loaded;
        const int id = scene.default_room()->id;
        require(scene.default_room()->color == 0 && scene.default_room()->fill_opacity == 0,
                "The default room has no default territorial appearance");
        require(scene.rooms().front().global && scene.default_room()->voice &&
                    scene.default_room()->name == "Default room",
                "Default is a normal voiced room in canonical order");
        require(scene.room_at({0, 0}) == 1 && scene.room_at({6, 7}) == id && scene.parent_room(1) == id,
                "Ordinary room wins and inherits from the global room");
        require(scene.teleport({0, 0}).has_value() && scene.voice_room() == 0,
                "A quiet ordinary room never inherits the default's voice");
        require(scene.add_floor(1).has_value() && scene.resize_floor_bounds(1, {{-5, 3}, 3, 2}).has_value(),
                "Independent floor can have bounds disjoint from floor zero");
        require(scene.room_at({-4, 3, 1}) == id && scene.room_at({0, 0, 1}) == 0 && scene.room_at({0, 0, 4}) == 0,
                "Global covers real active floor cells only");
        require(scene.set_ground({-4, 3, 1}, false).has_value() && scene.room_at({-4, 3, 1}) == 0,
                "Implicit coverage follows ground holes without locking canvas editing");
        require(scene.teleport({-5, 3, 1}).has_value() && scene.voice_room() == id,
                "The same positive voice identity works on another floor");
        require(scene.nearest_room_cell(id)->floor == 1, "Joining global prefers the actual occupied floor");
        std::vector<Cell> occupied;
        for (int y = 3; y < 5; ++y)
            for (int x = -5; x < -2; ++x) occupied.push_back({x, y, 1});
        const auto fallback = scene.nearest_room_cell(id, occupied);
        require(fallback && fallback->floor == 0,
                "A full occupied floor falls back to another floor without changing the global identity");
        auto settings = *scene.default_room();
        settings.name = "Common room";
        settings.voice = false;
        settings.color = 0x123456;
        settings.building = RuleValue::Deny;
        require(scene.update_room(settings).has_value() && !scene.effective_rule(1, Rule::Building),
                "Ordinary global settings remain editable and inherited");
        auto wrong = settings;
        wrong.global = false;
        wrong.polygon = {{0, 0}, {4, 0}, {4, 4}, {0, 4}};
        require(!scene.update_room(wrong) && !scene.remove_room(id), "Global scope and existence are immutable");
        auto omitted = scene.document();
        std::erase_if(omitted.rooms, [](const auto& room) { return room.global; });
        require(scene.restore_document(omitted).has_value() && *scene.default_room() == settings,
                "A legacy writer omitting global preserves its authoritative identity and settings");
        auto invalid = scene.document();
        invalid.rooms.push_back(*scene.default_room());
        require(!Scene::from_document(invalid), "Duplicate global rooms are invalid");
        invalid = scene.document();
        invalid.rooms.front().floor = 1;
        require(!Scene::from_document(invalid), "Global does not acquire a floor-specific scope");
        require(scene.teleport({2, 7}).has_value() && scene.remove_floor(1).has_value() &&
                    scene.default_room()->id == id,
                "Removing a floor preserves the global room and its settings");
        auto maximum = Scene::demonstration().document();
        maximum.width = maximum.height = 64;
        maximum.tiles.assign(4096, Tile{});
        maximum.objects.clear();
        maximum.rooms.clear();
        for (int i = 0; i < 256; ++i) {
            const int x = i % 16, y = i / 16;
            maximum.rooms.push_back({i + 1, "Legacy room", {{x, y}, {x + 1, y}, {x + 1, y + 1}, {x, y + 1}}});
        }
        const auto full = Scene::from_document(maximum);
        require(full && full->rooms().size() == 257 && full->default_room()->id == 257,
                "All256 legacy rooms survive addition of the default room");
    }
    void room_saves_keep_other_drafts() {
        auto previous = Scene::demonstration().document();
        Room first{.id = 1, .name = "First"};
        first.connections = {{.id = 1, .monitors = {7}}};
        Room second{.id = 2, .name = "Second"};
        previous.rooms = {first, second};

        auto draft = previous;
        draft.rooms[0].name = "Pending edit";
        draft.rooms[0].connections[0].monitors.clear();
        draft.rooms[1].connections = {{.id = 2, .monitors = {7}}};
        require(!prepare_room_save(previous, draft, 3), "A missing selected room cannot be saved");
        const auto saved = prepare_room_save(previous, draft, 2);
        require(saved && saved->rooms[0].name == "First" && saved->rooms[0].connections[0].monitors.empty() &&
                    saved->rooms[1].connections[0].monitors == std::vector<int>{7},
                "Saving a room transfers its monitor without saving another room's pending edit");

        draft = previous;
        draft.rooms.erase(draft.rooms.begin());
        draft.rooms[0].name = "Pending edit";
        const auto deleted = prepare_room_save(previous, draft, 0);
        require(deleted && deleted->rooms.size() == 1 && deleted->rooms[0].name == "Second",
                "Saving deletions leaves other room edits pending");
    }
} // namespace

int main() {
    try {
        projection();
        editor_pack_selection();
        object_catalog_groups();
        accepted_presence_preserves_geometry();
        camera_rotation();
        destinations();
        shared_occupancy();
        room_destinations();
        global_default_room();
        monitors_and_video_connections();
        desktop_monitors_and_accessories();
        attachments_and_rotation();
        item_properties();
        rotation_tries_other_orientations();
        independent_scenes();
        ground_and_height();
        ground_side_faces();
        terrain_patterns();
        new_materials();
        floors();
        independent_floor_bounds();
        attachment_slots_replace_atomically();
        polygon_rooms();
        touching_room_relations();
        room_grid_geometry();
        documents();
        four_edge_bounds();
        legacy_building_rules();
        room_saves_keep_other_drafts();
        std::cout << "Spaces scene: projection, teleport, occupancy, attachments and independence passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
