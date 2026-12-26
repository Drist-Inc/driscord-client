#pragma once

#include "media/types.hpp"
#include "media/video/codecs/ffmpeg_api.hpp"

#include "api/video_codecs/video_decoder.h"

#include <hwvideo/decoder.hpp>

#include <cstdint>
#include <memory>

namespace driscord::media::detail {

    using ::hwvideo::DecodeSupport;
    using ::hwvideo::hardware_decode_support;

#if defined(HWVIDEO_HAVE_FFMPEG) && HWVIDEO_HAVE_FFMPEG
    using ::hwvideo::create_decode_frames;
    using ::hwvideo::FfmpegFrames;
    using ::hwvideo::find_hardware_decoder;

    [[nodiscard]] inline const AVCodec*
    find_hardware_decoder(const FfmpegApi& api, VideoCodec codec, AVPixelFormat format) {
        return ::hwvideo::find_hardware_decoder(api,
                                                codec == VideoCodec::Av1 ? ::hwvideo::VideoCodec::Av1
                                                                         : ::hwvideo::VideoCodec::H264,
                                                format);
    }

    [[nodiscard]] std::unique_ptr<webrtc::VideoDecoder>
    create_ffmpeg_decoder(std::shared_ptr<const FfmpegApi> api, VideoCodec codec, std::unique_ptr<FfmpegFrames> frames);
#endif

} // namespace driscord::media::detail
