#include "decode_test_frames.hpp"

#include "media/video/sinks.hpp"

#include "api/environment/environment_factory.h"
#include "api/video/i420_buffer.h"
#include "api/video_codecs/builtin_video_encoder_factory.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>

namespace test_util {
    using driscord::media::VideoCodec;

    namespace {
        const char* codec_name(VideoCodec codec) { return codec == VideoCodec::Av1 ? "AV1" : "H264"; }
    } // namespace

    webrtc::EncodedImageCallback::Result EncodedSink::OnEncodedImage(const webrtc::EncodedImage& image,
                                                                     const webrtc::CodecSpecificInfo*) {
        images.push_back(image);
        return Result(Result::OK);
    }

    void EncodedSink::OnFrameDropped(uint32_t, int, bool) {}

    int32_t DecodedSink::Decoded(webrtc::VideoFrame& frame) {
        ++count;
        last = frame;
        if (hold)
            held.push_back(frame);
        return WEBRTC_VIDEO_CODEC_OK;
    }

    int top_of(uint32_t rtp) { return 40 + static_cast<int>((rtp - kFirstRtp) / kRtpStep) % 20 * 4; }

    driscord::media::GpuVideoFrameView view_of(const webrtc::VideoFrame& frame) {
        const auto* gpu = driscord::media::detail::GpuFrameBuffer::from(*frame.video_frame_buffer());
        return {.frame = gpu ? gpu->frame() : nullptr,
                .width = frame.width(),
                .height = frame.height(),
                .encoded_width = frame.width(),
                .encoded_height = frame.height(),
                .timestamp_us = frame.timestamp_us()};
    }

    void expect_bands(const webrtc::VideoFrame& frame) {
        auto pixels = frame.video_frame_buffer()->ToI420();
        ASSERT_TRUE(pixels);
        const int width = frame.width();
        const int height = frame.height();
        EXPECT_NEAR(pixels->DataY()[(height / 8) * pixels->StrideY() + width / 2], top_of(frame.rtp_timestamp()), 8);
        EXPECT_NEAR(pixels->DataY()[(height * 7 / 8) * pixels->StrideY() + width / 2], kBottom, 8);
        EXPECT_NEAR(pixels->DataU()[(height / 4) * pixels->StrideU() + width / 4], kU, 8);
        EXPECT_NEAR(pixels->DataV()[(height / 4) * pixels->StrideV() + width / 4], kV, 8);
    }

    std::vector<webrtc::EncodedImage> encode(VideoCodec codec, int width, int height, int count) {
        const webrtc::Environment env = webrtc::CreateEnvironment();
        auto factory = webrtc::CreateBuiltinVideoEncoderFactory();
        const auto formats = factory->GetSupportedFormats();
        const auto format =
            std::ranges::find_if(formats, [&](const auto& candidate) { return candidate.name == codec_name(codec); });
        if (format == formats.end())
            return {};
        auto encoder = factory->Create(env, *format);
        if (!encoder)
            return {};
        EncodedSink sink;
        encoder->RegisterEncodeCompleteCallback(&sink);
        webrtc::VideoCodec settings;
        settings.codecType = codec == VideoCodec::Av1 ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecH264;
        settings.width = static_cast<uint16_t>(width);
        settings.height = static_cast<uint16_t>(height);
        settings.startBitrate = 6000;
        settings.maxBitrate = 12000;
        settings.maxFramerate = 30;
        settings.active = true;
        settings.qpMax = codec == VideoCodec::Av1 ? 63 : 51;
        if (codec == VideoCodec::Av1)
            settings.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
        else
            *settings.H264() = webrtc::VideoEncoder::GetDefaultH264Settings();
        const webrtc::VideoEncoder::Settings encoder_settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        if (encoder->InitEncode(&settings, encoder_settings) != WEBRTC_VIDEO_CODEC_OK)
            return {};
        webrtc::VideoBitrateAllocation allocation;
        allocation.SetBitrate(0, 0, 6'000'000);
        encoder->SetRates({allocation, 30.0});
        const webrtc::ColorSpace colour(webrtc::ColorSpace::PrimaryID::kBT709,
                                        webrtc::ColorSpace::TransferID::kBT709,
                                        webrtc::ColorSpace::MatrixID::kBT709,
                                        webrtc::ColorSpace::RangeID::kLimited);
        for (int index = 0; index < count; ++index) {
            const uint32_t rtp = kFirstRtp + static_cast<uint32_t>(index) * kRtpStep;
            auto pixels = webrtc::I420Buffer::Create(width, height);
            for (int y = 0; y < height; ++y)
                std::memset(pixels->MutableDataY() + y * pixels->StrideY(),
                            y < height / 2 ? top_of(rtp) : kBottom,
                            width);
            std::memset(pixels->MutableDataU(), kU, pixels->StrideU() * pixels->ChromaHeight());
            std::memset(pixels->MutableDataV(), kV, pixels->StrideV() * pixels->ChromaHeight());
            const auto frame = webrtc::VideoFrame::Builder()
                                   .set_video_frame_buffer(pixels)
                                   .set_rtp_timestamp(rtp)
                                   .set_timestamp_us(static_cast<int64_t>(index) * 33'333)
                                   .set_color_space(colour)
                                   .build();
            const std::vector<webrtc::VideoFrameType> key{webrtc::VideoFrameType::kVideoFrameKey};
            if (encoder->Encode(frame, index == 0 ? &key : nullptr) != WEBRTC_VIDEO_CODEC_OK)
                return {};
        }
        encoder->Release();
        for (auto& image : sink.images) image.ntp_time_ms_ = 5000 + image.RtpTimestamp();
        return std::move(sink.images);
    }

} // namespace test_util
