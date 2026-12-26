#pragma once

#include "media/types.hpp"

#include "api/video/encoded_image.h"
#include "api/video/video_frame.h"
#include "api/video_codecs/video_decoder.h"
#include "modules/video_coding/include/video_codec_interface.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace test_util {

    inline constexpr int kBottom = 180;
    inline constexpr int kU = 96;
    inline constexpr int kV = 160;
    inline constexpr uint32_t kFirstRtp = 90000;
    inline constexpr uint32_t kRtpStep = 3000;

    class EncodedSink final : public webrtc::EncodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo* info) override;
        void OnFrameDropped(uint32_t rtp_timestamp, int spatial_id, bool is_end_of_temporal_unit) override;

        std::vector<webrtc::EncodedImage> images;
    };

    class DecodedSink final : public webrtc::DecodedImageCallback {
    public:
        int32_t Decoded(webrtc::VideoFrame& frame) override;

        int count = 0;
        bool hold = false;
        std::optional<webrtc::VideoFrame> last;
        std::vector<webrtc::VideoFrame> held;
    };

    [[nodiscard]] int top_of(uint32_t rtp);
    [[nodiscard]] driscord::media::GpuVideoFrameView view_of(const webrtc::VideoFrame& frame);
    void expect_bands(const webrtc::VideoFrame& frame);
    [[nodiscard]] std::vector<webrtc::EncodedImage>
    encode(driscord::media::VideoCodec codec, int width, int height, int count);

} // namespace test_util
