#include "api/environment/environment_factory.h"
#include "api/video/i420_buffer.h"
#include "api/video_codecs/builtin_video_decoder_factory.h"
#include "api/video_codecs/builtin_video_encoder_factory.h"
#include "api/video_codecs/video_decoder.h"
#include "api/video_codecs/video_encoder.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <vector>

namespace {
    constexpr int kWidth = 1920;
    constexpr int kHeight = 1080;

    std::optional<webrtc::SdpVideoFormat> h264_format(const std::vector<webrtc::SdpVideoFormat>& formats) {
        const auto it = std::ranges::find_if(formats, [](const auto& format) { return format.name == "H264"; });
        if (it == formats.end()) {
            return std::nullopt;
        }
        return *it;
    }

    class Sink final
        : public webrtc::EncodedImageCallback
        , public webrtc::DecodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
            images.push_back(image);
            return Result(Result::OK);
        }
        void OnFrameDropped(uint32_t, int, bool) override {}
        int32_t Decoded(webrtc::VideoFrame& frame) override {
            width = frame.width();
            height = frame.height();
            return WEBRTC_VIDEO_CODEC_OK;
        }
        std::vector<webrtc::EncodedImage> images;
        int width{};
        int height{};
    };

    TEST(H264Codecs, BuiltinFactoriesEncodeAndDecode1080p) {
        auto encoders = webrtc::CreateBuiltinVideoEncoderFactory();
        auto decoders = webrtc::CreateBuiltinVideoDecoderFactory();
        const auto encoder_format = h264_format(encoders->GetSupportedFormats());
        const auto decoder_format = h264_format(decoders->GetSupportedFormats());
        if (!encoder_format || !decoder_format) {
            GTEST_SKIP() << "SDK built without H.264";
        }

        const auto env = webrtc::CreateEnvironment();
        auto encoder = encoders->Create(env, *encoder_format);
        auto decoder = decoders->Create(env, *decoder_format);
        ASSERT_NE(encoder, nullptr);
        ASSERT_NE(decoder, nullptr);

        webrtc::VideoCodec codec;
        codec.codecType = webrtc::kVideoCodecH264;
        codec.width = kWidth;
        codec.height = kHeight;
        codec.startBitrate = 4000;
        codec.maxBitrate = 8000;
        codec.maxFramerate = 30;
        codec.qpMax = 51;
        *codec.H264() = webrtc::VideoEncoder::GetDefaultH264Settings();
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 2, 1200};
        ASSERT_EQ(encoder->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);

        Sink sink;
        ASSERT_EQ(encoder->RegisterEncodeCompleteCallback(&sink), WEBRTC_VIDEO_CODEC_OK);
        webrtc::VideoBitrateAllocation allocation;
        allocation.SetBitrate(0, 0, 4'000'000);
        encoder->SetRates({allocation, 30.0});

        auto buffer = webrtc::I420Buffer::Create(kWidth, kHeight);
        std::memset(buffer->MutableDataY(), 90, buffer->StrideY() * kHeight);
        std::memset(buffer->MutableDataU(), 100, buffer->StrideU() * buffer->ChromaHeight());
        std::memset(buffer->MutableDataV(), 150, buffer->StrideV() * buffer->ChromaHeight());
        const auto frame = webrtc::VideoFrame::Builder().set_video_frame_buffer(buffer).set_rtp_timestamp(1).build();
        const std::vector<webrtc::VideoFrameType> key{webrtc::VideoFrameType::kVideoFrameKey};
        ASSERT_EQ(encoder->Encode(frame, &key), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_FALSE(sink.images.empty());
        EXPECT_GT(sink.images.front().size(), 0u);

        webrtc::VideoDecoder::Settings decoder_settings;
        decoder_settings.set_codec_type(webrtc::kVideoCodecH264);
        decoder_settings.set_max_render_resolution({kWidth, kHeight});
        ASSERT_TRUE(decoder->Configure(decoder_settings));
        ASSERT_EQ(decoder->RegisterDecodeCompleteCallback(&sink), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(decoder->Decode(sink.images.front(), 0), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(sink.width, kWidth);
        EXPECT_EQ(sink.height, kHeight);
        decoder->Release();
        encoder->Release();
    }
} // namespace
