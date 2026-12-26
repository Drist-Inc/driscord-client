#include "api/tokens.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json/read.hpp>

#include <cmath>
#include <cstdint>
#include <string>

namespace driscord::api {

    namespace {

        struct Claims {
            std::optional<rfl::Generic> exp;
        };

        std::optional<std::uint8_t> sextet(char c) noexcept {
            if (c >= 'A' && c <= 'Z') {
                return static_cast<std::uint8_t>(c - 'A');
            }
            if (c >= 'a' && c <= 'z') {
                return static_cast<std::uint8_t>(c - 'a' + 26);
            }
            if (c >= '0' && c <= '9') {
                return static_cast<std::uint8_t>(c - '0' + 52);
            }
            if (c == '-') {
                return 62;
            }
            if (c == '_') {
                return 63;
            }
            return std::nullopt;
        }

        std::optional<std::string> base64url_decoded(std::string_view text) {
            while (!text.empty() && text.back() == '=') {
                text.remove_suffix(1);
            }
            if (text.size() % 4 == 1) {
                return std::nullopt;
            }
            std::string out;
            out.reserve(text.size() * 3 / 4);
            std::uint32_t bits = 0;
            int count = 0;
            for (const char c : text) {
                const auto value = sextet(c);
                if (!value) {
                    return std::nullopt;
                }
                bits = (bits << 6) | *value;
                count += 6;
                if (count >= 8) {
                    count -= 8;
                    out.push_back(static_cast<char>((bits >> count) & 0xFF));
                }
            }
            return out;
        }

    } // namespace

    std::optional<WallClock::time_point> token_expiry(std::string_view jwt) {
        const std::size_t first = jwt.find('.');
        if (first == std::string_view::npos) {
            return std::nullopt;
        }
        const std::size_t second = jwt.find('.', first + 1);
        if (second == std::string_view::npos || jwt.find('.', second + 1) != std::string_view::npos) {
            return std::nullopt;
        }
        const auto payload = base64url_decoded(jwt.substr(first + 1, second - first - 1));
        if (!payload) {
            return std::nullopt;
        }
        const auto claims = rfl::json::read<Claims>(*payload);
        if (!claims || !claims->exp) {
            return std::nullopt;
        }
        const auto exp = claims->exp->to_double();
        if (!exp) {
            return std::nullopt;
        }
        const double seconds = std::floor(*exp);
        if (!std::isfinite(seconds) || std::abs(seconds) > 1e15) {
            return std::nullopt;
        }
        return WallClock::time_point(std::chrono::seconds(static_cast<std::int64_t>(seconds)));
    }

    bool needs_refresh(std::string_view jwt, WallClock::time_point now, std::chrono::seconds margin) {
        const auto expiry = token_expiry(jwt);
        return expiry && *expiry - now <= margin;
    }

} // namespace driscord::api
