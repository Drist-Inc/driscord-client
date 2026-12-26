#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace driscord::media::detail {

    struct AudioEndpointFormat {
        std::uint16_t tag;
        std::uint16_t channels;
        std::uint32_t sample_rate;
        std::uint32_t bytes_per_second;
        std::uint16_t block_align;
        std::uint16_t bits_per_sample;
        std::optional<std::uint16_t> valid_bits;
        std::optional<std::uint32_t> channel_mask;
        std::optional<std::array<std::byte, 16>> subtype;
    };

    [[nodiscard]] std::optional<AudioEndpointFormat> parse_audio_endpoint_format(std::span<const std::byte> bytes);
    [[nodiscard]] std::string describe_audio_endpoint_format(const AudioEndpointFormat& format);

    // Reads endpoint metadata only. In particular, never activates IAudioClient.
    // Repeated identical snapshots are suppressed; stream lifecycle is logged separately.
    void log_audio_endpoints(bool recording, std::string_view selected, std::string_view context);

} // namespace driscord::media::detail
