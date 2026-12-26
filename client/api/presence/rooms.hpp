#pragma once

#include "api/gen/schemas.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace driscord::presence {

    struct MemberPresence {
        handlers::ChannelId channel_id;
        handlers::Peer peer;
        bool local = false;
    };

    [[nodiscard]] int64_t
    smooth_room_start(std::optional<int64_t> previous_start_ms, int64_t now_ms, int64_t elapsed_ms);
    [[nodiscard]] std::string format_elapsed(std::chrono::milliseconds elapsed);

    class Rooms {
    public:
        enum class Activity
        {
            Voice,
            Stream,
        };

        using Changed = std::function<void()>;
        using Clock = std::function<int64_t()>;

        explicit Rooms(Changed changed, Clock now = {});

        void replace(const std::vector<handlers::PresenceRoom>& rooms);
        void update(const handlers::PresenceRoom& room);
        void set_local_room(handlers::UserId self, std::optional<handlers::PresenceRoom> room);
        void member_replaced(handlers::UserId user, handlers::ChannelId channel);
        [[nodiscard]] std::optional<MemberPresence> member(handlers::UserId user,
                                                           std::span<const handlers::ChannelId> channels) const;
        [[nodiscard]] std::optional<MemberPresence>
        member_in_server(handlers::UserId user,
                         handlers::ServerId server,
                         std::span<const handlers::ChannelId> known_channels = {}) const;
        [[nodiscard]] const std::map<handlers::ChannelId, handlers::PresenceRoom>& rooms() const noexcept;
        [[nodiscard]] const handlers::PresenceRoom* room(handlers::ChannelId channel_id) const;
        [[nodiscard]] bool shows_listed_member(const handlers::PresenceRoom& room, handlers::UserId user) const;
        [[nodiscard]] std::optional<int64_t> started_at_ms(handlers::ChannelId channel_id) const;
        [[nodiscard]] std::map<handlers::ServerId, Activity> server_activity() const;
        [[nodiscard]] std::map<handlers::ServerId, Activity>
        server_activity(std::span<const handlers::ChannelId> channels) const;

        void end();
        [[nodiscard]] bool ended() const noexcept;

    private:
        [[nodiscard]] std::map<handlers::ServerId, Activity>
        server_activity(std::optional<std::span<const handlers::ChannelId>> channels) const;
        [[nodiscard]] int64_t room_start(const handlers::PresenceRoom& room, int64_t now_ms) const;
        void changed();
        void prefer_arriving_members(const handlers::PresenceRoom& room);
        void keep_listed_members();
        [[nodiscard]] bool listed_in_channel(const handlers::PresenceRoom& room, handlers::UserId user) const;
        void reconcile_suppressed(const handlers::PresenceRoom& room);
        [[nodiscard]] const std::set<handlers::PeerId>* suppressed_peers(handlers::ChannelId channel,
                                                                         handlers::UserId user) const;
        void suppress_elsewhere(const handlers::PresenceRoom& room);
        void suppress(handlers::ChannelId channel, handlers::UserId user);
        const Changed changed_;
        const Clock now_;
        bool ended_ = false;
        std::map<handlers::ChannelId, handlers::PresenceRoom> rooms_;
        std::map<handlers::ChannelId, int64_t> started_;
        std::map<std::pair<handlers::ServerId, handlers::UserId>, handlers::ChannelId> listed_channels_;
        std::optional<handlers::UserId> local_self_;
        std::optional<handlers::PresenceRoom> local_room_;
        std::map<handlers::ChannelId, std::map<handlers::UserId, std::set<handlers::PeerId>>> suppressed_;
    };

} // namespace driscord::presence
