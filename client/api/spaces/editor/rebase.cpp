#include "api/spaces/editor/rebase.hpp"
#include "api/spaces/scene/catalog.hpp"
#include <algorithm>
#include <limits>
#include <map>
#include <type_traits>

namespace driscord::spaces {
    namespace {
        template<class T>
        bool merge_value(const T& base, const T& local, T& remote) {
            if (local == base || local == remote)
                return true;
            if (remote != base)
                return false;
            remote = local;
            return true;
        }

        // Floor indices change when either editor paints beyond the top or left edge.
        struct Grid {
            FloorBounds bounds;
            std::span<const Tile> tiles;
            Tile at(int x, int y) const {
                x -= bounds.origin.x;
                y -= bounds.origin.y;
                if (x < 0 || y < 0 || x >= bounds.width || y >= bounds.height)
                    return {.active = false};
                return tiles[static_cast<std::size_t>(y * bounds.width + x)];
            }
            bool operator==(const Grid& other) const {
                return bounds == other.bounds && std::ranges::equal(tiles, other.tiles);
            }
        };

        Grid grid(const SceneDocument& doc, int level) {
            const FloorBounds bounds{doc.origin, doc.width, doc.height};
            if (!level)
                return {bounds, doc.tiles};
            const auto floor = std::ranges::find(doc.floors, level, &FloorDocument::level);
            if (floor == doc.floors.end())
                return {};
            return {floor->bounds.value_or(bounds), floor->tiles};
        }

        bool merge_terrain(const SceneDocument& base, const SceneDocument& local, SceneDocument& result) {
            // Resolve legacy inherited bounds before changing floor zero.
            for (auto& floor : result.floors)
                if (!floor.bounds)
                    floor.bounds = FloorBounds{result.origin, result.width, result.height};
            for (int level = -kMaxFloor; level <= kMaxFloor; ++level) {
                const auto before = grid(base, level), ours = grid(local, level), theirs = grid(result, level);
                if (ours == before || ours == theirs)
                    continue;
                if (ours.tiles.empty()) {
                    if (theirs != before)
                        return false;
                    std::erase_if(result.floors, [level](const auto& floor) { return floor.level == level; });
                    continue;
                }
                auto bounds = ours.bounds;
                if (theirs != before) {
                    if (theirs.tiles.empty() || before.tiles.empty())
                        return false;
                    const auto& a = ours.bounds;
                    const auto& b = theirs.bounds;
                    auto area = FloorBounds::from_edges(std::min(a.origin.x, b.origin.x),
                                                        std::min(a.origin.y, b.origin.y),
                                                        std::max(a.origin.x + a.width, b.origin.x + b.width),
                                                        std::max(a.origin.y + a.height, b.origin.y + b.height));
                    if (!area)
                        return false;
                    bounds = *area;
                }
                std::vector<Tile> tiles;
                tiles.reserve(static_cast<std::size_t>(bounds.width * bounds.height));
                for (int y = bounds.origin.y; y < bounds.origin.y + bounds.height; ++y)
                    for (int x = bounds.origin.x; x < bounds.origin.x + bounds.width; ++x) {
                        auto tile = theirs.at(x, y);
                        if (!merge_value(before.at(x, y), ours.at(x, y), tile))
                            return false;
                        tiles.push_back(tile);
                    }
                if (!level) {
                    result.origin = bounds.origin;
                    result.width = bounds.width;
                    result.height = bounds.height;
                    result.tiles = std::move(tiles);
                } else {
                    auto found = std::ranges::find(result.floors, level, &FloorDocument::level);
                    FloorDocument floor{level, std::move(tiles), bounds};
                    if (found == result.floors.end())
                        result.floors.push_back(std::move(floor));
                    else
                        *found = std::move(floor);
                }
            }
            return true;
        }

        using IdMap = std::map<int, int>;
        void remap(int& id, const IdMap& ids) {
            if (const auto found = ids.find(id); found != ids.end())
                id = found->second;
        }

        template<class T>
        auto index(const std::vector<T>& values) {
            std::map<int, const T*> result;
            for (const auto& value : values) result.emplace(value.id, &value);
            return result;
        }

        template<class T>
        bool merge_entities(const std::vector<T>& base, std::vector<T>& local, std::vector<T>& remote, IdMap& ids) {
            auto original = index(base);
            auto ours = index(local);
            auto theirs = index(remote);
            int next = 0;
            for (const auto* entries : {&original, &ours, &theirs})
                if (!entries->empty())
                    next = std::max(next, entries->rbegin()->first);

            for (auto& item : local)
                if (!original.contains(item.id) && theirs.contains(item.id)) {
                    if (next >= std::numeric_limits<int>::max() - 1)
                        return false;
                    ids.emplace(item.id, ++next);
                }
            if constexpr (std::is_same_v<T, Object>)
                for (auto& object : local)
                    if (auto* attachment = std::get_if<Attachment>(&object.placement))
                        remap(attachment->parent, ids);
            for (const auto& [id, before] : original) {
                if (!theirs.contains(id) && ours.contains(id) && *ours.at(id) != *before)
                    return false;
                if (!ours.contains(id) && theirs.contains(id) && *theirs.at(id) != *before)
                    return false;
            }
            for (auto& value : remote) {
                const int id = value.id;
                if (original.contains(id) && ours.contains(id)) {
                    if constexpr (std::is_same_v<T, Room>) {
                        // The server assigns voice channels when it accepts a room.
                        auto before = *original.at(id), edited = *ours.at(id);
                        before.voice_channel_id = edited.voice_channel_id = value.voice_channel_id;
                        if (!merge_value(before, edited, value))
                            return false;
                    } else if (!merge_value(*original.at(id), *ours.at(id), value))
                        return false;
                }
            }
            std::erase_if(remote,
                          [&](const auto& item) { return original.contains(item.id) && !ours.contains(item.id); });
            for (auto& item : local) {
                if (original.contains(item.id))
                    continue;
                remap(item.id, ids);
                remote.push_back(std::move(item));
            }
            return true;
        }

        bool
        merge_layout(const SceneDocument& base, SceneDocument& local, SceneDocument& result, DraftSelection& selected) {
            if (base.id != result.id || local.id != base.id ||
                (local.catalog && result.catalog && local.catalog->version != result.catalog->version) ||
                !merge_value(base.style, local.style, result.style) ||
                !merge_value(base.spawn, local.spawn, result.spawn) || !merge_terrain(base, local, result))
                return false;
            IdMap walls, objects, rooms;
            if (!merge_entities(base.walls, local.walls, result.walls, walls))
                return false;
            for (auto& object : local.objects)
                if (auto* mount = std::get_if<WallMount>(&object.placement))
                    remap(mount->wall, walls);
            if (!merge_entities(base.objects, local.objects, result.objects, objects))
                return false;
            for (auto& room : local.rooms)
                for (auto& connection : room.connections)
                    for (auto& monitor : connection.monitors) remap(monitor, objects);
            if (!merge_entities(base.rooms, local.rooms, result.rooms, rooms))
                return false;
            remap(selected.wall, walls);
            remap(selected.object, objects);
            remap(selected.room, rooms);
            remap(selected.outline, rooms);
            remap(selected.saving_room, rooms);
            return true;
        }
    } // namespace

    DraftState rebase_draft(Editor& editor,
                            Scene& draft,
                            const SceneDocument& base,
                            const SceneDocument& remote,
                            DraftSelection& selection,
                            Scene* saved) {
        if (selection.room_form_changed && selection.room) {
            const auto before = std::ranges::find(base.rooms, selection.room, &Room::id);
            const auto after = std::ranges::find(remote.rooms, selection.room, &Room::id);
            if (before != base.rooms.end() &&
                (after == remote.rooms.end() || before->name != after->name || before->voice != after->voice ||
                 before->color != after->color || before->fill_opacity != after->fill_opacity ||
                 before->allow_subrooms != after->allow_subrooms || before->polygon != after->polygon))
                return DraftState::Conflict;
        }
        auto local = draft.document();
        local.avatar = base.avatar;
        auto authoritative = Scene::from_document(remote);
        if (!authoritative)
            return DraftState::Conflict;
        if (local == base) {
            if (saved)
                *saved = *authoritative;
            draft = std::move(*authoritative);
            editor.reset_history(draft);
            return editor.stroking() ? DraftState::Stroking : DraftState::Clean;
        }
        auto merged = remote;
        auto selected = selection;
        if (!merge_layout(base, local, merged, selected))
            return DraftState::Conflict;
        const auto count = merged.objects.size();
        auto scene = Scene::from_document(std::move(merged));
        if (!scene || scene->objects().size() != count)
            return DraftState::Conflict;
        selection = selected;
        editor.reset_history(*authoritative);
        if (saved)
            *saved = std::move(*authoritative);
        draft = std::move(*scene);
        if (editor.stroking())
            return DraftState::Stroking;
        editor.record(draft);
        return editor.can_undo() ? DraftState::Dirty : DraftState::Clean;
    }
} // namespace driscord::spaces
