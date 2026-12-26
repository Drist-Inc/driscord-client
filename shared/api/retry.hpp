#pragma once

#include "config.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace driscord::api {

    enum class Freshness
    {
        Fresh,
        Renewed,
    };

    inline constexpr auto kBackoff = client_config::kBackoff;

    [[nodiscard]] constexpr std::chrono::milliseconds backoff_delay(std::size_t attempt) noexcept {
        return kBackoff[std::min(attempt, kBackoff.size() - 1)];
    }

    enum class Fault
    {
        Offline,
        Unauthorized,
        Forbidden,
        NotFound,
        Conflict,
        Refused,
        ServerFailed,
        NotJson,
        Malformed,
    };

    struct Failure {
        Fault fault = Fault::Offline;
        std::optional<int> status{};
        std::string detail{};
        std::string code{};
        std::string message{};
        std::optional<int> retry_after{};

        bool operator==(const Failure&) const = default;
    };

    struct Reply {
        std::optional<int> status{};
        std::string body{};
        std::optional<int> retry_after{};
        std::optional<Failure> failure{};
    };

    [[nodiscard]] std::string_view to_string(Fault fault);
    [[nodiscard]] std::optional<Fault> status_fault(int status) noexcept;
    [[nodiscard]] std::optional<Failure> failure_of(const Reply& reply);
    [[nodiscard]] bool refused_credentials(Fault fault);
    [[nodiscard]] bool unreadable(Fault fault);

    enum class Sent
    {
        Anonymous,
        Token,
    };

    enum class Attempt
    {
        First,
        Again,
    };

    enum class TokenNow
    {
        None,
        Same,
        Replaced,
    };

    enum class Next
    {
        Deliver,
        SendAgain,
        RefreshThenSendAgain,
    };

    [[nodiscard]] Next after_reply(std::optional<int> status, Sent sent, Attempt attempt, TokenNow token);

} // namespace driscord::api
