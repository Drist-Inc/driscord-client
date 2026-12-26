#pragma once

#include <cstddef>
#include <string_view>

namespace driscord::api {

    namespace detail {

        struct CodePoint {
            char32_t value = 0;
            std::size_t bytes = 0;
        };

        [[nodiscard]] constexpr std::size_t utf8_sequence_size(unsigned char lead) noexcept {
            if (lead < 0xC0 || lead >= 0xF8) {
                return 1;
            }
            if (lead < 0xE0) {
                return 2;
            }
            return lead < 0xF0 ? 3 : 4;
        }

        [[nodiscard]] constexpr bool continuation(unsigned char byte) noexcept { return (byte & 0xC0) == 0x80; }

        [[nodiscard]] constexpr CodePoint decode(std::string_view text, std::size_t at) noexcept {
            const auto lead = static_cast<unsigned char>(text[at]);
            const std::size_t size = utf8_sequence_size(lead);
            if (size == 1 || at + size > text.size()) {
                return {.value = lead, .bytes = 1};
            }
            char32_t value = lead & (0x7F >> size);
            for (std::size_t i = 1; i < size; ++i) {
                const auto byte = static_cast<unsigned char>(text[at + i]);
                if (!continuation(byte)) {
                    return {.value = lead, .bytes = 1};
                }
                value = (value << 6) | (byte & 0x3F);
            }
            return {.value = value, .bytes = size};
        }

        [[nodiscard]] constexpr std::size_t last_start(std::string_view text) noexcept {
            std::size_t at = text.size() - 1;
            for (std::size_t back = 0; back < 3 && at > 0 && continuation(static_cast<unsigned char>(text[at]));
                 ++back) {
                --at;
            }
            return decode(text, at).bytes == text.size() - at ? at : text.size() - 1;
        }

        [[nodiscard]] constexpr bool white_space(char32_t c) noexcept {
            return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
                   (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F ||
                   c == 0x3000;
        }

    } // namespace detail

    [[nodiscard]] constexpr std::string_view trimmed(std::string_view text) noexcept {
        while (!text.empty()) {
            const auto front = detail::decode(text, 0);
            if (!detail::white_space(front.value)) {
                break;
            }
            text.remove_prefix(front.bytes);
        }
        while (!text.empty()) {
            const std::size_t at = detail::last_start(text);
            if (!detail::white_space(detail::decode(text, at).value)) {
                break;
            }
            text.remove_suffix(text.size() - at);
        }
        return text;
    }

    [[nodiscard]] constexpr std::size_t length(std::string_view text) noexcept {
        std::size_t count = 0;
        for (std::size_t at = 0; at < text.size(); at += detail::decode(text, at).bytes) {
            ++count;
        }
        return count;
    }

} // namespace driscord::api
