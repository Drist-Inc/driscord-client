#include "api/spaces/session/rosters.hpp"
#include <algorithm>
#include <utility>

namespace driscord::spaces {
    bool Rosters::apply(const handlers::SpaceRosterFrame& frame) {
        if (frame.server_id.value <= 0 || frame.spaces.size() > 200)
            return false;
        bool changed = false;
        for (const auto& roster : frame.spaces) {
            if (roster.channel_id.value <= 0 || roster.layout_revision < 0 || roster.occupancy_revision < 0 ||
                roster.rooms.size() > 3 || roster.other_count < 0 || roster.other_count > 128)
                continue;
            int count = static_cast<int>(roster.other_count);
            bool valid = true;
            std::vector<std::pair<std::int64_t, std::int64_t>> rooms;
            std::vector<handlers::UserId> users;
            for (const auto& room : roster.rooms) {
                const auto key = std::pair{room.floor, room.room_id};
                valid = valid && room.room_id >= 0 && room.floor >= -4 && room.floor <= 4 && room.count > 0 &&
                        room.count <= 128 && room.preview_user_ids.size() <= 3 &&
                        room.preview_user_ids.size() <= static_cast<std::size_t>(room.count) &&
                        std::ranges::find(rooms, key) == rooms.end();
                rooms.push_back(key);
                for (const auto id : room.preview_user_ids) {
                    valid = valid && id.value > 0 && std::ranges::find(users, id) == users.end();
                    users.push_back(id);
                }
                count += static_cast<int>(room.count);
            }
            if (!valid || count > 128)
                continue;
            const auto key = std::pair{frame.server_id, roster.channel_id};
            const auto previous = entries_.find(key);
            if (previous != entries_.end()) {
                const auto& old = previous->second;
                if (roster.layout_revision < old.layout_revision ||
                    roster.occupancy_revision < old.occupancy_revision ||
                    (roster.layout_revision == old.layout_revision &&
                     roster.occupancy_revision == old.occupancy_revision))
                    continue;
            }
            entries_.insert_or_assign(key, roster);
            changed = true;
        }
        return changed;
    }
    void Rosters::clear() { entries_.clear(); }
    void Rosters::prune(handlers::ServerId server, const std::vector<handlers::ChannelId>& visible) {
        std::erase_if(entries_, [&](const auto& entry) {
            return entry.first.first == server && std::ranges::find(visible, entry.first.second) == visible.end();
        });
    }
    const std::map<std::pair<handlers::ServerId, handlers::ChannelId>, handlers::SpaceRoster>&
    Rosters::entries() const {
        return entries_;
    }
} // namespace driscord::spaces
