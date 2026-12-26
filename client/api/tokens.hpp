#pragma once

#include "config.hpp"
#include <chrono>
#include <optional>
#include <string_view>

namespace driscord::api {

    using WallClock = std::chrono::system_clock;

    inline constexpr std::chrono::seconds kRenewAhead{client_config::kTokenRenewAhead};

    [[nodiscard]] std::optional<WallClock::time_point> token_expiry(std::string_view jwt);
    [[nodiscard]] bool
    needs_refresh(std::string_view jwt, WallClock::time_point now, std::chrono::seconds margin = kRenewAhead);

} // namespace driscord::api
