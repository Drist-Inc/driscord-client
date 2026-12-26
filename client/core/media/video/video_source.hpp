#pragma once

#include "api/video/adapted_video_track_source.h"
#include "api/video/color_space.h"
#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "common_video/include/video_frame_buffer_pool.h"
#include "media/video/camera/frame.hpp"

#include <optional>

namespace driscord::media::detail {

    class VideoSource : public webrtc::AdaptedVideoTrackSource {
    public:
        VideoSource();
        webrtc::MediaSourceInterface::SourceState state() const override;
        bool remote() const override;

    protected:
        struct Adaptation {
            int width = 0;
            int height = 0;
            int crop_width = 0;
            int crop_height = 0;
            int crop_x = 0;
            int crop_y = 0;
        };

        enum class FrameFailure
        {
            NoBuffer,
            Conversion
        };

        std::optional<Adaptation> adapt_frame(int width, int height, int64_t timestamp_us);
        webrtc::scoped_refptr<webrtc::I420Buffer> convert_frame(const CameraFrameView& frame,
                                                                FrameFailure* failure = nullptr);
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> convert_camera_frame(const CameraFrameView& frame,
                                                                             const Adaptation& adaptation);
        static std::optional<webrtc::ColorSpace> output_color_space(CameraPixelFormat format);
        bool publish_frame(const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& input,
                           const Adaptation& adaptation,
                           int64_t timestamp_us,
                           int rotation,
                           const std::optional<webrtc::ColorSpace>& color_space,
                           FrameFailure* failure = nullptr);

    private:
        webrtc::VideoFrameBufferPool convert_pool_;
        webrtc::VideoFrameBufferPool adapt_pool_;
        webrtc::VideoFrameBufferPool nv12_convert_pool_;
        webrtc::VideoFrameBufferPool nv12_adapt_pool_;
    };

} // namespace driscord::media::detail
