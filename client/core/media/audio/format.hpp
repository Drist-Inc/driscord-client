#pragma once

#include "media/media_config.hpp"
#include <algorithm>
#include <chrono>
#include <cstddef>

namespace driscord::media {

    constexpr std::size_t frames_per_10ms(int rate_hz) { return static_cast<std::size_t>(rate_hz / 100); }

    constexpr float clamp_gain(float gain) {
        if (gain != gain) {
            return 1.0f;
        }
        return std::clamp(gain, 0.0f, kMaxGain);
    }

} // namespace driscord::media
