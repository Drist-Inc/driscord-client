#pragma once

#include "api/account/session.hpp"
#include "api/activities/service.hpp"
#include "api/gateway/socket.hpp"
#include "api/spaces/session/service.hpp"

#include <cstdint>
#include <emscripten/val.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace driscord::web {
    class Rooms {
    public:
        struct SpaceMemberPresence {
            handlers::ChannelId channel;
            bool camera = false;
            bool screen = false;
        };

        struct Monitor {
            handlers::ChannelId channel;
            int room;
            int floor;
            handlers::UserId user;
            std::string activity{};
            std::string app{};
            std::vector<handlers::UserId> producers{};
        };

        struct Listener {
            std::function<void()> changed{};
            std::function<void()> activity_changed{};
            std::function<void()> space_changed{};
            std::function<std::vector<std::int64_t>(handlers::ChannelId)> screens{};
            std::function<bool(handlers::ChannelId, handlers::UserId)> present{};
            std::function<std::optional<SpaceMemberPresence>(handlers::ServerId,
                                                             handlers::UserId,
                                                             const std::vector<handlers::ChannelId>&)>
                space_member{};
        };

        Rooms(handlers::RestApi& api, account::TokenSession& session, std::string api_origin, Listener listener);
        ~Rooms();
        Rooms(const Rooms&) = delete;
        Rooms& operator=(const Rooms&) = delete;

        void action(std::string name, std::string id, std::string text);
        emscripten::val pick_space(emscripten::val request) const;
        void set_call(std::uint64_t call, handlers::ServerId server, handlers::ChannelId channel);
        void clear_call();
        [[nodiscard]] std::optional<std::string> call_path(const std::optional<handlers::SpaceRoomToken>& room) const;
        void set_voice_ready(bool ready);
        void set_permissions(bool edit_spaces, bool manage_space_rooms);
        void replace_activities(const std::vector<handlers::ActivityUpdateFrame>& entries);
        void update_activity(const handlers::ActivityUpdateFrame& entry);
        void space_occupancy(const handlers::SpaceOccupancyFrame& frame);
        void space_updated(const handlers::SpaceUpdatedFrame& frame);
        void space_catalog_updated();
        void refresh_monitors();
        [[nodiscard]] std::optional<Monitor> monitor(int id) const;
        void end();

    private:
        class Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace driscord::web
