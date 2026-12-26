#include "media/video/camera/video_source.hpp"
#include "media/media_config.hpp"

#include "config.hpp"
#include "utils/log.hpp"

#include "rtc_base/time_utils.h"

#include <array>
#include <cstddef>
#include <optional>

namespace {
    constexpr int kLargestSide = driscord::media::kLargestCameraSide;
    using namespace driscord;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    struct Plane {
        int min_stride = 0;
        int rows = 0;
    };

    std::array<std::optional<Plane>, 3> required_planes(CameraPixelFormat format, int width, int height) {
        const int chroma_width = (width + 1) / 2;
        const int chroma_height = (height + 1) / 2;
        switch (format) {
            case CameraPixelFormat::I420:
            case CameraPixelFormat::Yv12:
                return {Plane{width, height}, Plane{chroma_width, chroma_height}, Plane{chroma_width, chroma_height}};
            case CameraPixelFormat::Nv12:
            case CameraPixelFormat::Nv21:
                return {Plane{width, height}, Plane{chroma_width * 2, chroma_height}, std::nullopt};
            case CameraPixelFormat::Yuy2:
            case CameraPixelFormat::Uyvy:
                return {Plane{chroma_width * 4, height}, std::nullopt, std::nullopt};
            case CameraPixelFormat::Bgra:
            case CameraPixelFormat::Rgba:
            case CameraPixelFormat::Argb:
            case CameraPixelFormat::Abgr:
                return {Plane{width * 4, height}, std::nullopt, std::nullopt};
            case CameraPixelFormat::Mjpeg:
                return {};
        }
        LOG_ERROR() << "Camera: unknown pixel format " << static_cast<int>(format);
        return {};
    }

    bool well_formed(const CameraFrameView& frame) {
        if (frame.width <= 0 || frame.height <= 0 || frame.width > kLargestSide || frame.height > kLargestSide ||
            frame.rotation % 90 != 0) {
            return false;
        }
        if (frame.format == CameraPixelFormat::Mjpeg) {
            return frame.planes[0] != nullptr && frame.plane_sizes[0] > 0;
        }
        const auto planes = required_planes(frame.format, frame.width, frame.height);
        for (size_t index = 0; index < planes.size(); ++index) {
            if (!planes[index]) {
                continue;
            }
            const auto& plane = *planes[index];
            const int stride = frame.strides[index];
            if (frame.planes[index] == nullptr || stride < plane.min_stride) {
                return false;
            }
            const auto spans = static_cast<size_t>(stride) * static_cast<size_t>(plane.rows - 1) +
                               static_cast<size_t>(plane.min_stride);
            if (frame.plane_sizes[index] < spans) {
                return false;
            }
        }
        return true;
    }
} // namespace

namespace driscord::media::detail {

    CameraVideoSource::CameraVideoSource(int max_pixels, int max_fps)
        : VideoSource() {
        video_adapter()->OnOutputFormatRequest(std::nullopt, max_pixels, max_fps);
    }

    bool CameraVideoSource::is_screencast() const { return false; }

    std::optional<bool> CameraVideoSource::needs_denoising() const { return std::nullopt; }

    bool CameraVideoSource::submit(const CameraFrameView& frame) {
        if (!well_formed(frame)) {
            return false;
        }
        const int64_t timestamp_us = webrtc::TimeMicros();
        const auto adaptation = adapt_frame(frame.width, frame.height, timestamp_us);
        if (!adaptation) {
            return false;
        }
        auto input = convert_camera_frame(frame, *adaptation);
        if (!input) {
            return false;
        }
        const bool already_adapted = frame.format == CameraPixelFormat::Nv12 ||
                                     frame.format == CameraPixelFormat::I420 || frame.format == CameraPixelFormat::Yv12;
        const Adaptation target =
            already_adapted
                ? Adaptation{adaptation->width, adaptation->height, adaptation->width, adaptation->height, 0, 0}
                : *adaptation;
        return publish_frame(input, target, timestamp_us, frame.rotation, output_color_space(frame.format));
    }

} // namespace driscord::media::detail
