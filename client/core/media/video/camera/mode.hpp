#pragma once

#include "config.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>

namespace driscord::media {

    enum class CameraModeFormat
    {
        Raw,
        Jpeg,
        Other,
    };

    struct CameraMode {
        CameraModeFormat format = CameraModeFormat::Other;
        int width = 0;
        int height = 0;
        double max_fps = 0;
    };

    [[nodiscard]] std::optional<std::size_t> pick_camera_mode(std::span<const CameraMode> modes);

} // namespace driscord::media
