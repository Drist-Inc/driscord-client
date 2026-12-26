#pragma once

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace driscord::soundboard {
    inline constexpr int kSampleRate = 48000;
    inline constexpr int kMinPopupDurationMs = 2200;
    inline constexpr std::size_t kMaxSamples = kSampleRate * 20;
    inline constexpr std::size_t kMaxSounds = 32;
    inline constexpr std::size_t kMaxFileBytes = 10 * 1024 * 1024;

    [[nodiscard]] constexpr int popup_duration_ms(std::string_view pcm) {
        // One millisecond of mono PCM16 is exactly 96 bytes, or 128 Base64 characters.
        // Padding stays within the last partial millisecond.
        static_assert(kSampleRate % 1000 == 0 && (kSampleRate / 1000 * 2) % 3 == 0);
        constexpr std::size_t charsPerMs = kSampleRate / 1000 * 2 / 3 * 4;
        const auto duration = (pcm.size() + charsPerMs - 1) / charsPerMs;
        return std::max(kMinPopupDurationMs, static_cast<int>(duration));
    }
} // namespace driscord::soundboard
