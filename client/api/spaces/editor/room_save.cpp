#include "api/spaces/editor/room_save.hpp"

#include <algorithm>
#include <set>

namespace driscord::spaces {
    std::optional<SceneDocument> prepare_room_save(SceneDocument current, const SceneDocument& draft, int room_id) {
        if (room_id > 0) {
            const auto room = std::ranges::find(draft.rooms, room_id, &Room::id);
            if (room == draft.rooms.end())
                return std::nullopt;
            const auto previous = std::ranges::find(current.rooms, room_id, &Room::id);
            if (previous == current.rooms.end())
                current.rooms.push_back(*room);
            else
                *previous = *room;

            // A newly assigned monitor may previously have belonged to another room.
            std::set<int> assigned;
            for (const auto& connection : room->connections)
                assigned.insert(connection.monitors.begin(), connection.monitors.end());
            for (auto& saved : current.rooms)
                if (saved.id != room_id)
                    for (auto& connection : saved.connections)
                        std::erase_if(connection.monitors, [&](int monitor) { return assigned.contains(monitor); });
        } else {
            std::erase_if(current.rooms, [&draft](const auto& room) {
                return std::ranges::none_of(draft.rooms, [&room](const auto& value) { return value.id == room.id; });
            });
        }
        return current;
    }
} // namespace driscord::spaces
