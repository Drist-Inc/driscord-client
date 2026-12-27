#pragma once

#include "media/types.hpp"
#include <optional>
#include <string>
#include <string_view>

namespace preview_images {
    std::string encode(const driscord::media::BgraVideoFrameView& frame);
    std::string encodeSnapshot(const driscord::media::BgraVideoFrameView& frame);
    std::optional<driscord::media::BgraVideoFrameView> decode(std::string_view jpeg);
} // namespace preview_images
