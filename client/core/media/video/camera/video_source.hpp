#pragma once

#include "config.hpp"
#include "media/video/camera/frame.hpp"

#include "api/media_stream_interface.h"
#include "media/video/video_source.hpp"

#include <optional>

namespace driscord::media::detail {

    class CameraVideoSource : public VideoSource {
    public:
        explicit CameraVideoSource(int max_pixels = stream_defaults::kCameraMaxWidth *
                                                    stream_defaults::kCameraMaxHeight,
                                   int max_fps = stream_defaults::kCameraMaxFps);

        bool submit(const CameraFrameView& frame);

        bool is_screencast() const override;
        std::optional<bool> needs_denoising() const override;
    };

} // namespace driscord::media::detail
