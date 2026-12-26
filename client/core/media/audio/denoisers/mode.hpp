#pragma once

#include <optional>
#include <string_view>

namespace driscord::media {
    enum class NoiseSuppression
    {
        Off,
        WebRtc,
        Rnnoise
    };

    std::string_view noise_suppression_name(NoiseSuppression mode);
    std::optional<NoiseSuppression> parse_noise_suppression(std::string_view name);
} // namespace driscord::media
