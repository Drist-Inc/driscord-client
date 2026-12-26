#pragma once

#include "media/media_config.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace activity_video {
    inline constexpr std::uint32_t kMagic = 0x44525646;
    inline constexpr std::uint32_t kVersion = 2;
    inline constexpr int kMaxSide = driscord::media::kActivityVideoMaxSide;
    inline constexpr int kMaxPixels = driscord::media::kActivityVideoMaxPixels;
    inline constexpr int kMaxFps = driscord::media::kActivityVideoMaxFps;
    inline constexpr int kDefaultWidth = driscord::media::kActivityVideoDefaultWidth;
    inline constexpr int kDefaultHeight = driscord::media::kActivityVideoDefaultHeight;
    inline constexpr int kDefaultFps = driscord::media::kActivityVideoDefaultFps;

    struct FrameHeader {
        std::uint32_t magic = kMagic;
        std::uint32_t version = kVersion;
        std::uint64_t context = 0;
        std::uint64_t stream = 0;
        std::uint64_t sequence = 0;
        std::int64_t revision = 0;
        std::uint64_t source = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t bytes = 0;
        std::uint32_t paused = 0;
        std::uint32_t raw_track = 0;
        std::uint32_t has_source = 0;
        double rect[4]{};
        double viewport[2]{};
    };

    [[nodiscard]] constexpr bool valid_size(int width, int height) {
        return width > 0 && height > 0 && width <= kMaxSide && height <= kMaxSide &&
               std::int64_t(width) * height <= kMaxPixels;
    }

    [[nodiscard]] std::string_view capture_script();
} // namespace activity_video
