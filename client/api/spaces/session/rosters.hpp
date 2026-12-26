#pragma once

#include "api/gen/schemas.hpp"
#include <map>
#include <utility>
#include <vector>

namespace driscord::spaces {
    class Rosters {
    public:
        bool apply(const handlers::SpaceRosterFrame& frame);
        void clear();
        void prune(handlers::ServerId server, const std::vector<handlers::ChannelId>& visible);
        [[nodiscard]] const std::map<std::pair<handlers::ServerId, handlers::ChannelId>, handlers::SpaceRoster>&
        entries() const;

    private:
        std::map<std::pair<handlers::ServerId, handlers::ChannelId>, handlers::SpaceRoster> entries_;
    };
} // namespace driscord::spaces
