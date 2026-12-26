#include "media/video/codecs/platform_h264.hpp"
#include "media/video/codecs/h264_bitstream.hpp"
#include "media/video/codecs/hardware_encoder.hpp"
#include "media/video/codecs/hwvideo_bridge.hpp"

#include "api/video_codecs/h264_profile_level_id.h"

#include <hwvideo/backends.hpp>

#include <utility>

namespace driscord::media::detail {

    std::vector<VideoEncoderInfo> platform_h264_encoders() {
        std::vector<VideoEncoderInfo> result;
        for (const auto& info : ::hwvideo::platform_h264_encoders()) {
            result.push_back(VideoEncoderInfo{info.id, info.name, info.available, info.reason});
        }
        return result;
    }

    std::shared_ptr<EncoderBackend> create_platform_h264_backend(const std::string& id) {
        return wrap_hwvideo_encoder(::hwvideo::create_platform_h264_backend(id));
    }

#if defined(__linux__) && !defined(__ANDROID__)
    std::shared_ptr<EncoderBackend> create_platform_h264_backend(const std::string& id,
                                                                 std::shared_ptr<const FfmpegApi> api) {
        return wrap_hwvideo_encoder(::hwvideo::create_vaapi_backend(id, std::move(api)));
    }
#endif

    std::unique_ptr<webrtc::VideoEncoder> create_platform_h264_encoder(const std::string& id,
                                                                       const webrtc::SdpVideoFormat& format,
                                                                       std::shared_ptr<HardwareEncoding> hardware) {
        if (!webrtc::ParseSdpForH264ProfileLevelId(format.parameters) ||
            h264_packetization_mode(format) != webrtc::H264PacketizationMode::NonInterleaved)
            return nullptr;
        return create_hardware_encoder(format, std::move(hardware), [id] { return create_platform_h264_backend(id); });
    }

} // namespace driscord::media::detail
