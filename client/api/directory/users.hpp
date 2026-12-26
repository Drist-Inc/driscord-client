#pragma once

#include "api/gen/schemas.hpp"
#include "api/text.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace driscord::directory {

    [[nodiscard]] const handlers::User& newest_profile(const handlers::User& user, const handlers::User* cached);

    [[nodiscard]] std::string
    display_label(std::string_view display_name, std::string_view username, std::string_view fallback = {});

    [[nodiscard]] constexpr std::optional<std::size_t> avatar_color_index(std::string_view name,
                                                                          std::size_t palette_size) noexcept {
        if (name.empty() || palette_size == 0) {
            return std::nullopt;
        }
        std::uint32_t hash = 0;
        const auto add = [&hash](std::uint32_t unit) { hash = (hash * 31 + unit) & 0xFFFF; };
        for (std::size_t at = 0; at < name.size();) {
            const auto point = api::detail::decode(name, at);
            at += point.bytes;
            if (point.value > 0xFFFF) {
                const std::uint32_t offset = point.value - 0x10000;
                add(0xD800 + (offset >> 10));
                add(0xDC00 + (offset & 0x3FF));
            } else {
                add(point.value);
            }
        }
        return hash % palette_size;
    }

    [[nodiscard]] std::string avatar_url(std::string_view api_base, std::string_view avatar);

    [[nodiscard]] std::string masked_email(std::string_view email);

    [[nodiscard]] constexpr bool
    user_matches(std::string_view query, std::string_view username, std::string_view display_name) noexcept {
        const std::string_view wanted = api::trimmed(query);
        return wanted.empty() || username.find(wanted) != std::string_view::npos ||
               display_name.find(wanted) != std::string_view::npos;
    }

} // namespace driscord::directory
