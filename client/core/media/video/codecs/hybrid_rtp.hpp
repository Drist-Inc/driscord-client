#pragma once

#include <api/video/video_frame_buffer.h>
#include <api/video_codecs/sdp_video_format.h>
#include <api/video_codecs/video_decoder.h>
#include <api/video_codecs/video_encoder.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace rdp {

    inline constexpr const char* kHybridTileCodecName = "HYBRIDTILE1";

    struct BgraFrameView {
        const uint8_t* data = nullptr;
        uint32_t stride = 0;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    /*
 * Native WebRTC VideoFrameBuffer carrying exact BGRA8 pixels without premature 4:2:0 conversion.
 * ToI420() lazily converts BGRA -> I420 only when a standard H.264/AV1/VP8 codec is negotiated.
 */
    webrtc::scoped_refptr<webrtc::VideoFrameBuffer>
    makeBgraFrameBuffer(std::shared_ptr<const std::vector<uint8_t>> pixels,
                        uint32_t width,
                        uint32_t height,
                        uint32_t stride);

    bool getBgraFrameView(const webrtc::VideoFrameBuffer& buffer, BgraFrameView& out);

    /*
 * Unified RTP VideoEncoder for HYBRIDTILE1/90000 (kVideoCodecGeneric, L1T1).
 * Emits a single HTC2 access unit per frame combining an optional H.264 base AU
 * (for RESET / MIXED / VIDEO_ONLY / GPU-only capture) and a budget-capped TC44 4:4:4 tile section.
 */
    std::unique_ptr<webrtc::VideoEncoder> createHybridRtpEncoder(std::unique_ptr<webrtc::VideoEncoder> baseH264Encoder);

    /*
 * Unified RTP VideoDecoder for HYBRIDTILE1/90000 (kVideoCodecGeneric).
 * Decodes HTC2 access units, runs inner H.264 decoder when BASE_PRESENT,
 * forwards native base VideoFrameBuffers zero-copy when tile_bytes == 0,
 * and atomically composites TC44 4:4:4 tiles into BGRA8 VideoFrameBuffers when tile_bytes > 0.
 */
    std::unique_ptr<webrtc::VideoDecoder> createHybridRtpDecoder(std::unique_ptr<webrtc::VideoDecoder> baseH264Decoder);

    namespace detail {
        std::unique_ptr<webrtc::VideoEncoder>
        createHybridRtpEncoderForTest(std::unique_ptr<webrtc::VideoEncoder> baseH264Encoder,
                                      std::function<void(uint32_t)> on_rates_queued);
    } // namespace detail

} // namespace rdp
