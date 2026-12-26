#pragma once

#include "api/gen/schemas.hpp"

#include <string>

namespace driscord::web {

    inline std::string avatar_url(const handlers::User& user) {
        std::string result = user.avatar_url.as_optional().value_or(std::string{});
        if (result.empty() || !user.avatar_animation)
            return result;

        const auto& reel = *user.avatar_animation;
        result += "#reel=" + std::to_string(reel.frames) + "," + std::to_string(reel.fps) + "," + reel.url;
        return result;
    }

} // namespace driscord::web
