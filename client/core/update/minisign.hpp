#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace driscord::update::minisign {

    inline constexpr std::size_t kKeyIdBytes = 8;
    inline constexpr std::size_t kPublicKeyBytes = 32;

    struct PublicKey {
        std::array<std::uint8_t, kKeyIdBytes> key_id{};
        std::array<std::uint8_t, kPublicKeyBytes> key{};

        bool operator==(const PublicKey&) const = default;
    };

    [[nodiscard]] std::optional<PublicKey> parse_public_key(std::string_view text);

    [[nodiscard]] std::expected<void, std::string> verify_detached(std::span<const std::uint8_t> content,
                                                                   std::string_view signature_text,
                                                                   std::span<const PublicKey> trusted_keys);

    [[nodiscard]] std::expected<void, std::string>
    verify_detached(std::string_view content, std::string_view signature_text, std::span<const PublicKey> trusted_keys);

} // namespace driscord::update::minisign
