#include "api/spaces/editor/editor.hpp"
#include "api/spaces/editor/layout.hpp"
#include "api/spaces/editor/objects.hpp"
#include "api/spaces/editor/rebase.hpp"
#include "api/spaces/editor/room_save.hpp"
#include "api/spaces/render/floor_layout.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
using namespace driscord::spaces;
namespace {
    void require(bool value, const char* message) {
        if (!value)
            throw std::runtime_error(message);
    }
    Scene plain() {
        auto doc = Scene::demonstration().document();
        doc.objects.clear();
        doc.rooms.clear();
        return Scene::from_document(doc).value();
    }
    void concurrent_edits_follow_world_coordinates_and_local_references() {
        auto draft = plain();
        auto remote = draft;
        const auto base = draft.document();
        Editor editor;
        editor.reset(draft);
        DraftSelection selected;
        const int parent = draft.place(Asset::Desk, {5, 3}).value();
        selected.object = parent;
        const int child = draft.attach(parent, 0, Asset::Computer).value();
        selected.wall = draft.add_wall({1, 1}, 0, "wall-plaster").value();
        require(remote.place(Asset::Planter, {8, 5}).value() == parent &&
                    remote.place(Asset::Chair, {5, 4}).value() == child &&
                    remote.add_wall({2, 1}, 0, "wall-plaster").value() == selected.wall,
                "Both editors use the same new IDs");
        require(draft.resize_floor_bounds(0, {{-1, 0}, base.width + 1, base.height}) &&
                    remote.resize_floor_bounds(0, {{0, -1}, base.width, base.height + 1}) &&
                    draft.paint({-1, 1}, Terrain::NeonCyan) && remote.paint({1, -1}, Terrain::NeonPink),
                "Extend different edges");
        editor.record(draft);
        require(rebase_draft(editor, draft, base, remote.document(), selected) == DraftState::Dirty,
                "Independent changes merge");
        require(draft.terrain({-1, 1}) == Terrain::NeonCyan && draft.terrain({1, -1}) == Terrain::NeonPink &&
                    !draft.active({-1, -1}),
                "Keep both additions without filling their missing corner");
        require(selected.object != parent && draft.object(selected.object)->asset == Asset::Desk &&
                    draft.object(parent)->asset == Asset::Planter && draft.wall(selected.wall)->cell == Cell{1, 1},
                "Selections follow the local object and wall");
        require(std::ranges::any_of(draft.objects(),
                                    [&](const auto& object) {
                                        const auto* mount = std::get_if<Attachment>(&object.placement);
                                        return mount && mount->parent == selected.object && object.id != child;
                                    }),
                "Remap the child and its parent together");
        require(editor.undo(draft) && draft.document() == remote.document(),
                "Undo leaves the remote expansion and all remote IDs");
    }

    void room_drafts_survive_scoped_saves() {
        auto scene = plain();
        auto base = scene.document();
        base.rooms.push_back({2, "Room", {{0, 0}, {2, 0}, {2, 2}, {0, 2}}});
        auto draft = base;
        draft.rooms[0].name = "Pending";
        draft.rooms[1].name = "Sent";
        auto saved = prepare_room_save(base, draft, 2).value();
        auto remote = saved;
        remote.rooms[1].voice_channel_id = 112;
        scene = Scene::from_document(draft).value();
        Editor editor;
        DraftSelection selection{.room = 2};
        require(rebase_draft(editor, scene, saved, remote, selection) == DraftState::Dirty &&
                    scene.room(2)->voice_channel_id == 112 && scene.default_room()->name == "Pending",
                "Keep the assigned voice channel and unrelated room changes");
        selection.room_form_changed = true;
        const auto before = scene.document();
        auto newer = remote;
        newer.rooms[1].color = 1;
        require(rebase_draft(editor, scene, remote, newer, selection) == DraftState::Conflict &&
                    scene.document() == before && editor.can_undo(),
                "A pending room form cannot overwrite another editor's color");
        selection.room_form_changed = false;
        draft = before;
        draft.rooms.pop_back();
        scene = Scene::from_document(draft).value();
        auto deleted = prepare_room_save(remote, draft, 0).value();
        require(rebase_draft(editor, scene, deleted, deleted, selection) == DraftState::Dirty && !scene.room(2) &&
                    scene.default_room()->name == "Pending",
                "Saving deletions preserves unrelated drafts");
    }

    void wall_strokes_fill_gaps_and_undo_together() {
        SceneDocument doc{};
        doc.id = "1";
        doc.width = doc.height = 5;
        doc.tiles.resize(25, {Terrain::Grass, true, 0});
        doc.avatar = doc.spawn = {0, 0};
        doc.walls = {{1, {2, 2}, 0}};
        auto scene = Scene::from_document(doc).value();
        Editor editor;
        editor.reset(scene);
        editor.begin_stroke(scene, {});
        const auto draw = [&](Cell target, int axis = 0) {
            return editor.draw_wall(scene, target, axis, "wall-plaster");
        };
        require(draw({4, 2}).value() > 0, "Start a wall");
        require(!draw({2, 3}) && !draw({4, 2}, 1) && !draw({-1, 2}), "Keep strokes on their initial line");
        require(draw({0, 2}).value() > 0 && scene.walls().size() == 5, "Bridge sparse samples across existing walls");
        require(draw({4, 2}).value() == 0, "Retracing a stroke adds no duplicates");
        editor.end_stroke(scene);
        require(!editor.wall_stroke(), "Release the drawing axis");
        require(editor.undo(scene).has_value() && scene.walls().size() == 1, "Undo preserves the existing wall");
        require(editor.redo(scene).has_value() && scene.walls().size() == 5, "Redo the complete stroke");
    }
    void palette_paints_and_fills_holes_in_one_stroke() {
        auto scene = plain();
        require(scene.set_ground({0, 0}, false).has_value(), "Erase fixture");
        Editor editor;
        editor.reset(scene);
        editor.begin_stroke(scene, {.action = BrushAction::Paint, .terrain = Terrain::NeonCyan, .size = 2});
        require(editor.sample(scene, {0, 0}).has_value(), "Block brush fills a hole");
        editor.end_stroke(scene);
        require(scene.active({0, 0}) && scene.terrain({0, 0}) == Terrain::NeonCyan &&
                    scene.terrain({1, 0}) == Terrain::NeonCyan,
                "Same stroke fills and repaints");
        require(editor.undo(scene).has_value() && !scene.active({0, 0}) && scene.terrain({1, 0}) == Terrain::Grass,
                "One undo restores shape and material");
    }
    void room_drafts_on_independent_floors() {
        const Cell first{0, -1}, last{0, 1};
        require(room_corner(0, {}, {}, {}) == CornerAction::Append &&
                    room_corner(2, first, last, first) == CornerAction::Append &&
                    room_corner(3, first, last, last) == CornerAction::Ignore &&
                    room_corner(64, first, last, {4, 4}) == CornerAction::Ignore &&
                    room_corner(64, first, last, first) == CornerAction::Close,
                "Repeated corners and outline limit");
        auto scene = plain();
        require(scene.add_floor(-1) && scene.resize_floor_bounds(-1, {{-5, 3}, 4, 4}), "Lower floor");
        require(room_vertex_inside(scene, -1, {-1, 7}) && !room_vertex_inside(scene, -1, {0, 7}),
                "A room may touch the far border");
        const RoomFields fields{"Studio", true, 0xaabbcc, 35, RuleValue::Deny};
        const RoomOutline outline{-1, {{-5, 3}, {-2, 3}, {-2, 6}, {-5, 6}}};
        auto saved = scene;
        const auto reserved = edit_room(saved, 0, fields, outline).value();
        const auto id = edit_room(scene, 0, fields, outline, saved.rooms()).value();
        require(id > reserved && scene.room_at({-4, 4, -1}) == id, "Pending deletion keeps the saved id reserved");
        const auto room = *scene.room(id);
        require(room.voice && room.fill_opacity == 35 && room.color == fields.color &&
                    room.polygon == outline.vertices && room.floor == -1,
                "Local polygon coordinates and room settings");
        require(!edit_room(scene, id, {"Broken", false, 0, 10}, RoomOutline{-1, {{-5, 3}, {-4, 4}}}) &&
                    *scene.room(id) == room,
                "Invalid redraw keeps the full room intact");
        require(edit_room(scene, id, {"Updated", false, 0, 50}) && scene.room(id)->allow_subrooms == RuleValue::Deny &&
                    scene.room(id)->polygon == room.polygon,
                "Editing properties preserves omitted rules and outline");
    }

    void floor_resize_preview_matches_apply() {
        auto scene = plain();
        require(scene.add_floor(1) && scene.resize_floor_bounds(1, {{-5, 3}, 3, 2}), "Independent floor");
        require(scene.set_ground({-5, 3, 1}, false).has_value(), "Inactive border");
        const FloorBounds moved{{800, 700}, 2, 2};
        const auto changes = bounds_changes(scene, 1, moved);
        require(changes.size() == 9 && std::ranges::count(changes, true, &BoundsChange::added) == 4,
                "Only active removals and new cells appear in the preview");
        const std::array occupied{Cell{-4, 4, 1}};
        const auto blocked = resized_floor(scene, 1, moved, true, occupied);
        require(!blocked && blocked.error() == Error::Occupied && scene.active(occupied.front()),
                "A preview cannot remove occupied ground or mutate the draft");
        const auto resized = resized_floor(scene, 1, moved, false, {});
        require(resized && !resized->active({800, 700, 1}) && resized->origin(1).x == 800 && scene.origin(1).x == -5,
                "Moving a floor with fill disabled leaves new cells empty");
    }

    void automatic_floor_bounds() {
        auto scene = plain();
        Editor editor;
        editor.reset(scene);
        const auto initial = scene.document();
        editor.begin_stroke(scene, {.terrain = Terrain::NeonPink});
        require(editor.sample(scene, {-3, 5}) == 1 && editor.sample(scene, {-3, 7}) == 2,
                "Paint outside and interpolate");
        editor.end_stroke(scene);
        require(scene.origin().x == -3 && scene.width() == 15 && scene.active({-3, 6}) && !scene.active({-2, 5}),
                "Only painted cells extend the floor");
        require(editor.undo(scene).has_value() && scene.document() == initial && editor.redo(scene).has_value(),
                "Grid and stroke share one history entry");
        editor.begin_stroke(scene, {.action = BrushAction::Remove});
        require(editor.sample(scene, {-3, 5}) == 1 && editor.sample(scene, {-3, 7}) == 2 && scene.width() == 15,
                "The floor stays stable while erasing");
        editor.end_stroke(scene);
        require(scene.document() == initial, "Trim empty borders on release");
        editor.begin_stroke(scene, {});
        require(editor.sample(scene, {255, 255}) == 1 && scene.width() == 256 && scene.height() == 256,
                "Maximum extent");
        require(show_ground_cell(scene, {255, 255}, false) && show_ground_cell(scene, {254, 254}, true) &&
                    !show_ground_cell(scene, {254, 254}, false) && !show_ground_cell(scene, {128, 128}, true),
                "Sparse floors keep editable edges without drawing the whole empty grid");
        require(!editor.sample(scene, {-1, 0}) && !editor.sample(scene, {256, 255}) &&
                    brush_cells(scene, {255, 255}, 2, true).empty(),
                "Preview and stroke reject oversized edits");
        editor.end_stroke(scene);
        require(editor.undo(scene).has_value() && scene.document() == initial, "Invalid strokes cannot alter the grid");
    }

    void independent_floor_brush() {
        auto scene = plain();
        require(scene.add_floor(-1).has_value(), "Add floor");
        require(scene.resize_floor_bounds(-1, {{-5, 3}, 3, 2}).has_value(), "Resize floor");
        require(brush_cells(scene, {-3, 4, -1}, 3).size() == 4 && brush_cells(scene, {-3, 4, -1}, 2).size() == 1 &&
                    brush_cells(scene, {-100, 4, -1}, 8).empty(),
                "Brush preview clips to the active floor");
        Editor editor;
        editor.reset(scene);
        editor.begin_stroke(scene, {.action = BrushAction::Paint, .terrain = Terrain::NeonPink, .size = 3});
        require(editor.sample(scene, {-3, 4, -1}).has_value(), "Brush at independent edge");
        editor.end_stroke(scene);
        require(scene.terrain({-3, 4, -1}) == Terrain::NeonPink && scene.terrain({0, 0}) == Terrain::Grass,
                "Brush indexes selected floor only");
        require(editor.undo(scene).has_value() && scene.terrain({-3, 4, -1}) == Terrain::Grass,
                "Undo keeps independent grid");
    }
    void strokes_and_history() {
        auto scene = plain();
        Editor editor;
        editor.reset(scene);
        editor.begin_stroke(scene, {.action = BrushAction::Raise, .size = 3});
        require(editor.sample(scene, {4, 3}).has_value(), "First stamp succeeds");
        require(editor.sample(scene, {7, 3}).has_value(), "Sparse samples interpolate");
        require(editor.sample(scene, {4, 3}).has_value(), "Returning over stroke succeeds");
        require(scene.elevation({4, 3}) == 1 && scene.elevation({6, 3}) == 1, "Overlapping cells level once");
        require(!editor.can_undo(), "In-progress stroke is grouped");
        editor.end_stroke(scene);
        require(editor.can_undo(), "Completed stroke is undoable");
        require(editor.undo(scene).has_value() && scene.elevation({6, 3}) == 0, "Whole stroke undoes");
        require(!editor.can_undo() && editor.can_redo(), "Exactly one history entry");
        require(editor.redo(scene).has_value() && scene.elevation({6, 3}) == 1, "Whole stroke redoes");
        require(scene.teleport({0, 0}).has_value(), "Avatar moves independently");
        editor.record(scene);
        require(editor.undo(scene).has_value(), "Movement is excluded from history");
        require(scene.avatar() == Cell{0, 0}, "Undo preserves current avatar");
        require(scene.paint({0, 1}, Terrain::NeonPink).has_value(), "New edit");
        editor.record(scene);
        require(!editor.can_redo(), "Branch clears redo");
        editor.reset(scene);
        require(!editor.can_undo(), "Document reset clears history");
    }
    void monitor_orientation_and_decoration_selection() {
        for (int angle = 0; angle < 4; ++angle) {
            auto scene = plain();
            const auto camera = static_cast<Facing>(angle);
            const int id = place_object(scene, Asset::Monitor, {5, 4}, camera).value();
            require(scene.monitor_geometry(id, camera)->front, "New monitor faces the current camera");
            require(edit_monitor(scene, id, 4, true, camera) && scene.monitor_geometry(id, camera)->front,
                    "Changing the diagonal keeps a visible monitor front");
            require(edit_monitor(scene, id, 2, false, camera) && scene.monitor_geometry(id, camera)->front,
                    "Restoring the flat screen keeps it visible");
        }
        auto scene = plain();
        const auto desk = place_object(scene, Asset::Desk, {5, 3}, Facing::NorthEast).value();
        require(edit_decoration(scene, desk, 0, Asset::Computer).value() == desk, "Select the support after attaching");
        const auto entries = decoration_slots(scene, *scene.object(desk), {});
        require(entries[0].item && std::ranges::find(entries[0].choices, Asset::Mug) == entries[0].choices.end(),
                "The computer slot lists only compatible decorations");
        const int computer = entries[0].item->id;
        require(edit_decoration(scene, computer, 1, Asset::Mug).value() == desk,
                "Edit a sibling through an attachment");
        require(remove_object(scene, computer, computer).value() == desk, "Removing a child returns to its support");
        require(remove_object(scene, desk, desk).value() == 0, "Removing the support clears the selection");
    }

    void objects_and_occupants() {
        auto scene = Scene::demonstration();
        Editor editor;
        editor.reset(scene);
        const auto before = scene.document();
        editor.begin_stroke(scene, {.action = BrushAction::Raise, .size = 1});
        require(editor.sample(scene, {5, 3}).has_value(), "Skipping furniture is successful no-op");
        editor.end_stroke(scene);
        require(scene.document() == before && !editor.can_undo(), "Skipped edit creates no entry");
        editor.begin_stroke(scene, {.action = BrushAction::Raise, .size = 3, .touch_objects = true});
        require(editor.sample(scene, {5, 3}).has_value(), "Complete support footprint validates atomically");
        editor.end_stroke(scene);
        require(scene.elevation({5, 3}) == 1 && scene.elevation({6, 3}) == 1, "Desk support raised together");
        require(editor.undo(scene).has_value(), "Object support undo");
        editor.begin_stroke(scene, {.action = BrushAction::Raise, .touch_objects = true});
        require(editor.sample(scene, {5, 3}).has_value(), "One touched support cell expands to the whole footprint");
        require(editor.sample(scene, {6, 3}).value() == 0, "Support is changed only once per stroke");
        editor.end_stroke(scene);
        require(scene.elevation({5, 3}) == 1 && scene.elevation({6, 3}) == 1, "Single-cell brush lifts the desk");
        require(editor.undo(scene).has_value() && scene.document() == before, "Expanded support is one undo");
        auto clear = plain();
        editor.reset(clear);
        const std::array occupied{Cell{1, 1}};
        editor.begin_stroke(clear, {.action = BrushAction::Remove, .size = 3, .touch_objects = true});
        require(editor.sample(clear, {1, 1}, occupied).has_value(), "Erase skips occupant");
        editor.end_stroke(clear);
        require(clear.active({1, 1}) && !clear.active({0, 0}), "Other cells removed while occupied cell protected");
    }
    void support_effects_and_empty_expansion() {
        for (auto action : {BrushAction::Raise, BrushAction::Lower, BrushAction::Level}) {
            auto scene = plain();
            require(scene.add_floor(-1).has_value(), "Basement support fixture");
            const auto monitor = scene.place(Asset::Monitor, {1, 1, -1}, Facing::NorthEast);
            require(monitor && scene.set_monitor_properties(*monitor, 8, true), "Wide monitor fixture");
            require(scene.set_ground({1, 1, -1}, false).has_value(), "Screen overhang can remain above empty ground");
            require(Scene::from_document(scene.document()).has_value(), "Empty overhang anchor round trips");
            auto support = scene.footprint(*scene.object(*monitor));
            const auto before = scene.document();
            Editor editor;
            editor.reset(scene);
            editor.begin_stroke(scene, {.action = action, .elevation = 3, .touch_objects = true});
            require(editor.sample(scene, support.front()).value() == 2, "Touching one stand tile changes both");
            require(editor.sample(scene, support.back()).value() == 0, "Same object is not affected twice");
            editor.end_stroke(scene);
            const int expected = action == BrushAction::Raise ? 1 : action == BrushAction::Lower ? -1 : 3;
            require(scene.elevation(support.front()) == expected && scene.elevation(support.back()) == expected,
                    "All support stays level");
            require(scene.elevation({1, 1, -1}) == 0, "Visual overhang is not physical support");
            const auto objects = scene.draw_objects();
            const auto drawing = std::ranges::find(objects, *monitor, &DrawObject::id);
            require(drawing != objects.end() && drawing->position.z == expected * kHeightStep - kFloorHeight,
                    "Monitor artwork follows its stand elevation, not the unchanged overhang anchor");
            require(editor.undo(scene).has_value() && scene.document() == before, "Support effect undoes atomically");
            require(editor.redo(scene).has_value() && scene.elevation(support.back()) == expected,
                    "Support effect redoes");
        }
        auto scene = plain();
        require(scene.set_ground({1, 1}, false).has_value(), "Existing hole");
        const auto before = scene.document();
        Editor editor;
        editor.reset(scene);
        require(scene.resize_floor_bounds(0, {{-2, -2}, 16, 14}, false).has_value(),
                "Expand every edge without ground");
        editor.record(scene);
        require(!scene.active({-2, -2}) && !scene.active({13, 11}) && !scene.active({1, 1}) && scene.active({2, 2}),
                "New area stays empty and old tiles remain unchanged");
        require(editor.undo(scene).has_value() && scene.document() == before, "Resize undo restores exact grid");
        require(editor.redo(scene).has_value() && !scene.active({-2, -2}), "Resize redo preserves empty expansion");
        require(scene.resize_floor_bounds(0, {{-3, -3}, 18, 16}).has_value(), "Default expansion creates ground");
        require(scene.active({-3, -3}) && !scene.active({-2, -2}), "Filling affects only newly added territory");
    }
    void add_spawn_and_remote_restore() {
        auto scene = plain();
        Editor editor;
        editor.reset(scene);
        const auto before = scene.document();
        editor.begin_stroke(scene, {.action = BrushAction::Add, .terrain = Terrain::NeonPink});
        require(editor.sample(scene, {0, 0}).value() == 0, "Add does not repaint existing ground");
        editor.end_stroke(scene);
        require(scene.document() == before, "Existing material preserved");
        auto doc = scene.document();
        doc.spawn = {0, 0};
        require(scene.restore_document(doc).has_value(), "Spawn edit");
        editor.record(scene);
        require(editor.undo(scene).has_value() && scene.spawn() == before.spawn, "Spawn is undoable");
        require(scene.set_ground({0, 0}, false).has_value(), "Prepare missing cell");
        editor.reset(scene);
        require(scene.set_ground({0, 0}, true).has_value(), "Restore ground");
        editor.record(scene);
        const std::array occupied{Cell{0, 0}};
        require(!editor.undo(scene, occupied) && editor.can_undo(), "Remote occupant blocks destructive undo");
        require(editor.undo(scene).has_value(), "Failed undo retained for retry");
    }
    void floor_level_limit_and_restore_guard() {
        auto scene = plain();
        Editor editor;
        editor.reset(scene);
        require(scene.add_floor(-1).has_value(), "Negative floor supported");
        editor.record(scene);
        editor.begin_stroke(scene, {.action = BrushAction::Level, .elevation = -3});
        require(editor.sample(scene, {1, 1, -1}).has_value(), "Level on negative floor");
        editor.end_stroke(scene);
        require(scene.elevation({1, 1, -1}) == -3 && scene.elevation({1, 1}) == 0, "Floors independent");
        require(editor.undo(scene).has_value(), "Level undo");
        require(scene.teleport({1, 1, -1}).has_value(), "Avatar enters floor");
        require(!editor.undo(scene) && editor.can_undo(), "Undo cannot delete avatar floor; history retained");
        require(scene.teleport({2, 7}).has_value(), "Avatar leaves floor");
        require(editor.undo(scene).has_value() && !scene.has_floor(-1), "Undo retry succeeds when valid");
        editor.reset(scene);
        for (int i = 0; i < 70; ++i) {
            require(scene.paint({0, 0}, i % 2 ? Terrain::NeonCyan : Terrain::NeonPink).has_value(), "Paint");
            editor.record(scene);
        }
        int count = 0;
        while (editor.can_undo()) {
            require(editor.undo(scene).has_value(), "Bounded undo");
            ++count;
        }
        require(count == 64, "History is bounded to 64 entries");
    }
} // namespace
int main() {
    try {
        concurrent_edits_follow_world_coordinates_and_local_references();
        room_drafts_survive_scoped_saves();
        add_spawn_and_remote_restore();
        strokes_and_history();
        wall_strokes_fill_gaps_and_undo_together();
        automatic_floor_bounds();
        independent_floor_brush();
        room_drafts_on_independent_floors();
        floor_resize_preview_matches_apply();
        palette_paints_and_fills_holes_in_one_stroke();
        objects_and_occupants();
        monitor_orientation_and_decoration_selection();
        support_effects_and_empty_expansion();
        floor_level_limit_and_restore_guard();
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    std::cout << "Space editor tests passed\n";
}
