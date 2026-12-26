#pragma once

#include "api/gen/call_state.hpp"
#include "api/gen/schemas.hpp"
#include "api/retry.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace driscord::call {

    struct CallDelays {
        std::vector<std::chrono::milliseconds> normal{api::kBackoff.begin(), api::kBackoff.end()};
        std::vector<std::chrono::milliseconds> fast{client_config::kResumeBackoff.begin(),
                                                    client_config::kResumeBackoff.end()};
        std::chrono::milliseconds jitter{client_config::kReconnectJitter};
        std::chrono::milliseconds network_settle{client_config::kNetworkSettle};
        std::chrono::milliseconds resume_timeout{client_config::kResumeTimeout};
        std::chrono::milliseconds resume_notice{client_config::kResumeNotice};
        std::chrono::milliseconds token_timeout{client_config::kTokenTimeout};
    };

    using CallJitter = std::function<std::chrono::milliseconds(std::chrono::milliseconds)>;

} // namespace driscord::call
