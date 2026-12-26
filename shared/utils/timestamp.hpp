#pragma once

#include <chrono>
#include <optional>
#include <string_view>

namespace utils {

    [[nodiscard]] std::optional<std::chrono::system_clock::time_point> parse_rfc3339(std::string_view text);

} // namespace utils
