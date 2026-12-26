#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace driscord::media {

    enum class CameraPixelFormat
    {
        I420,
        Yv12,
        Nv12,
        Nv21,
        Yuy2,
        Uyvy,
        Bgra,
        Rgba,
        Argb,
        Abgr,
        Mjpeg,
    };

    struct CameraFrameView {
        CameraPixelFormat format = CameraPixelFormat::I420;
        int width = 0;
        int height = 0;
        std::array<const uint8_t*, 3> planes{};
        std::array<int, 3> strides{};
        std::array<size_t, 3> plane_sizes{};
        int rotation = 0;
    };

} // namespace driscord::media
