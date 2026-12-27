#pragma once

#include "api/client.hpp"
#include "api/gen/operations.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace driscord::directory {

    class UserCache {
    public:
        struct Activity {
            std::optional<handlers::ChannelId> voice_channel;
            bool streaming = false;
            bool watching = false;

            bool operator==(const Activity&) const = default;
        };
        using Changed = std::function<void(handlers::UserId user_id)>;

        static constexpr std::size_t kBatch = handlers::limits::kUserFilterIds.max_items;

        UserCache(handlers::RestApi api, Changed changed);
        UserCache(const UserCache&) = delete;
        UserCache& operator=(const UserCache&) = delete;

        bool offer(const handlers::User& user);
        void offer(const std::vector<handlers::User>& users);
        bool restore(const handlers::User& user);
        void pause();
        void resume();
        void want(handlers::UserId user_id);
        [[nodiscard]] const handlers::User* find(handlers::UserId user_id) const;
        [[nodiscard]] handlers::User newest(const handlers::User& user) const;

        [[nodiscard]] handlers::UserStatus status(handlers::UserId user_id) const;
        void presence(const handlers::UserPresence& presence);
        void replace_presence(const std::vector<handlers::UserPresence>& presence, bool available = true);
        void clear_presence();
        [[nodiscard]] Activity activity(handlers::UserId user_id) const;
        void update_room_activity(const handlers::PresenceRoom& room);
        void replace_activity(const std::map<handlers::ChannelId, handlers::PresenceRoom>& rooms);

        void end();
        [[nodiscard]] bool ended() const noexcept;

    private:
        enum class State
        {
            Live,
            Paused,
            Ended,
        };
        void ask();
        using Activities = std::map<handlers::UserId, Activity>;
        void add_room(handlers::ChannelId channel, const handlers::PresenceRoom& room, Activities& before);
        void notify_activity(Activities& before);

        handlers::RestApi api_;
        const Changed changed_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        State state_ = State::Live;
        bool presence_available_ = false;
        std::map<handlers::UserId, handlers::User> users_;
        std::set<handlers::UserId> restored_;
        std::map<handlers::UserId, handlers::UserStatus> statuses_;
        std::map<handlers::UserId, std::vector<Activity>> activities_;
        std::map<handlers::ChannelId, std::vector<handlers::UserId>> room_users_;
        std::set<handlers::UserId> wanted_;
        std::set<handlers::UserId> asking_;
    };

} // namespace driscord::directory
