#include "media/video/codecs/factory.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/codecs/nvenc_api.hpp"
#include "media/video/codecs/nvenc_encoder.hpp"

#if defined(_WIN32)
#include "media/media_config.hpp"
#include "media/video/gpu/windows/d3d11_device.hpp"
#include "media/video/gpu/windows/d3d11_frame_buffer.hpp"
#elif defined(__linux__)
#include "media/media_config.hpp"
#include "media/video/codecs/platform_h264.hpp"
#include "media/video/gpu/linux/cuda_frames.hpp"
#include "media/video/gpu/linux/ffmpeg_frames.hpp"

#include "api/make_ref_counted.h"
#endif

#include "api/environment/environment_factory.h"
#include "api/video/i420_buffer.h"
#include "api/video_codecs/video_encoder_factory.h"
#include "modules/rtp_rtcp/source/rtp_packet_to_send.h"
#include "modules/rtp_rtcp/source/rtp_packetizer_av1.h"
#include "modules/rtp_rtcp/source/video_rtp_depacketizer_av1.h"
#include "modules/video_coding/codecs/av1/dav1d_decoder.h"
#include "modules/video_coding/codecs/h264/include/h264.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <barrier>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

namespace {
    int setting(const char* name, int fallback) {
        const char* value = std::getenv(name);
        if (!value)
            return fallback;
        int result{};
        const auto end = value + std::strlen(value);
        const auto parsed = std::from_chars(value, end, result);
        return parsed.ec == std::errc{} && parsed.ptr == end ? result : -1;
    }

    class DecodedFrames final : public webrtc::DecodedImageCallback {
    public:
        int32_t Decoded(webrtc::VideoFrame& frame) override;
        int count{};
        int width{};
        int height{};
        int luma{};
        int u{};
        int v{};
    };

    int32_t DecodedFrames::Decoded(webrtc::VideoFrame& frame) {
        EXPECT_EQ(frame.width(), width);
        EXPECT_EQ(frame.height(), height);
        const auto pixels = frame.video_frame_buffer()->ToI420();
        EXPECT_TRUE(pixels);
        if (pixels) {
            luma = pixels->DataY()[pixels->StrideY() * (frame.height() / 2) + frame.width() / 2];
            u = pixels->DataU()[pixels->StrideU() * (frame.height() / 4) + frame.width() / 4];
            v = pixels->DataV()[pixels->StrideV() * (frame.height() / 4) + frame.width() / 4];
        }
        ++count;
        return WEBRTC_VIDEO_CODEC_OK;
    }

    class RoundTrip final : public webrtc::EncodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo* info) override;
        void OnFrameDropped(uint32_t timestamp, int spatial_id, bool end) override;
        std::array<DecodedFrames, 3> decoded;
        std::array<int, 3> keys{};
        std::array<std::unique_ptr<webrtc::VideoDecoder>, 3> decoders;
        const webrtc::Environment env{webrtc::CreateEnvironment()};
    };

    void RoundTrip::OnFrameDropped(uint32_t, int, bool) { ADD_FAILURE() << "Unexpected dropped frame"; }

    webrtc::EncodedImageCallback::Result RoundTrip::OnEncodedImage(const webrtc::EncodedImage& image,
                                                                   const webrtc::CodecSpecificInfo* info) {
        const int layer = image.SimulcastIndex().value_or(0);
        EXPECT_GE(layer, 0);
        EXPECT_LT(layer, decoded.size());
        if (layer < 0 || static_cast<size_t>(layer) >= decoded.size())
            return Result(Result::ERROR_SEND_FAILED);
        EXPECT_EQ(info->codecType, webrtc::kVideoCodecAV1);
        EXPECT_EQ(info->scalability_mode, webrtc::ScalabilityMode::kL1T1);
        EXPECT_TRUE(info->generic_frame_info);
        if (!info->generic_frame_info)
            return Result(Result::ERROR_SEND_FAILED);
        EXPECT_EQ(info->generic_frame_info->temporal_id, 0);
        EXPECT_EQ(info->generic_frame_info->encoder_buffers.size(), 1U);
        const bool key = image._frameType == webrtc::VideoFrameType::kVideoFrameKey;
        if (key) {
            ++keys[layer];
            EXPECT_TRUE(info->template_structure);
            decoders[layer] = webrtc::CreateDav1dDecoder(env);
            webrtc::VideoDecoder::Settings settings;
            settings.set_codec_type(webrtc::kVideoCodecAV1);
            settings.set_number_of_cores(4);
            EXPECT_TRUE(decoders[layer]->Configure(settings));
            decoders[layer]->RegisterDecodeCompleteCallback(&decoded[layer]);
        }
        if (!decoders[layer]) {
            ADD_FAILURE() << "First NVENC frame was not a keyframe";
            return Result(Result::ERROR_SEND_FAILED);
        }
        webrtc::RtpPacketizer::PayloadSizeLimits limits;
        limits.max_payload_len = 1100;
        webrtc::RtpPacketizerAv1 packetizer({image.data(), image.size()}, limits, image._frameType, true);
        std::vector<std::vector<uint8_t>> packets;
        EXPECT_GT(packetizer.NumPackets(), 0U);
        while (packetizer.NumPackets()) {
            webrtc::RtpPacketToSend packet(nullptr);
            if (!packetizer.NextPacket(&packet)) {
                ADD_FAILURE() << "AV1 RTP packetization failed";
                return Result(Result::ERROR_SEND_FAILED);
            }
            packets.emplace_back(packet.payload().begin(), packet.payload().end());
        }
        std::vector<std::span<const uint8_t>> payloads;
        for (const auto& packet : packets) payloads.emplace_back(packet);
        webrtc::VideoRtpDepacketizerAv1 depacketizer;
        auto assembled = depacketizer.AssembleFrame(payloads);
        EXPECT_NE(assembled, nullptr);
        if (!assembled)
            return Result(Result::ERROR_SEND_FAILED);
        webrtc::EncodedImage received = image;
        received.SetEncodedData(assembled);
        decoded[layer].width = image._encodedWidth;
        decoded[layer].height = image._encodedHeight;
        EXPECT_EQ(decoders[layer]->Decode(received, false, 0), WEBRTC_VIDEO_CODEC_OK);
        return Result(Result::OK);
    }

    TEST(NvencGpu, TwoAv1SimulcastLayersRoundTripThroughRtpAndDav1d) {
        using namespace driscord::media::detail;
        const int count = setting("DRISCORD_NVENC_TEST_FRAMES", 120);
        const int width = setting("DRISCORD_NVENC_TEST_WIDTH", 2560);
        const int height = setting("DRISCORD_NVENC_TEST_HEIGHT", 1440);
        const int fps = setting("DRISCORD_NVENC_TEST_FPS", 60);
        ASSERT_GE(count, 4);
        ASSERT_LE(count, 10000);
        ASSERT_GE(width, 256);
        ASSERT_LE(width, 8192);
        ASSERT_GE(height, 256);
        ASSERT_LE(height, 8192);
        ASSERT_EQ(width % 4, 0);
        ASSERT_EQ(height % 4, 0);
        ASSERT_GE(fps, 1);
        ASSERT_LE(fps, 240);
        auto api = load_nvenc_api();
        if (!api)
            GTEST_SKIP() << "NVENC GPU unavailable: " << api.error();
        auto hardware = std::make_shared<HardwareEncoding>(
            [api = *api]() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return api; },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto device = hardware->device();
        if (!device || device->backend != HardwareBackend::Nvenc)
            GTEST_SKIP() << "NVENC GPU unavailable: no NVENC adapter";
        if (!device->device.av1.supported)
            GTEST_SKIP() << "NVENC GPU unavailable: no AV1 encoder";
        auto factory = create_video_encoder_factory(hardware);
        RoundTrip round_trip;
        auto encoder = factory->Create(round_trip.env, webrtc::SdpVideoFormat("AV1"));
        ASSERT_NE(encoder, nullptr);
        encoder->RegisterEncodeCompleteCallback(&round_trip);
        webrtc::VideoCodec codec;
        codec.codecType = webrtc::kVideoCodecAV1;
        codec.width = width;
        codec.height = height;
        codec.maxFramerate = fps;
        codec.startBitrate = 16000;
        codec.maxBitrate = 50000;
        codec.active = true;
        codec.qpMax = 63;
        codec.mode = webrtc::VideoCodecMode::kScreensharing;
        codec.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
        codec.numberOfSimulcastStreams = 2;
        for (int i = 0; i < 2; ++i) {
            auto& stream = codec.simulcastStream[i];
            stream.width = width / (2 - i);
            stream.height = height / (2 - i);
            stream.maxFramerate = fps;
            stream.numberOfTemporalLayers = 1;
            stream.minBitrate = 30;
            stream.targetBitrate = i ? 16000 : 3000;
            stream.maxBitrate = i ? 50000 : 8000;
            stream.qpMax = 63;
            stream.active = true;
        }
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        ASSERT_EQ(encoder->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        webrtc::VideoBitrateAllocation allocation;
        allocation.SetBitrate(0, 0, 3000000);
        allocation.SetBitrate(1, 0, 50000000);
        encoder->SetRates({allocation, static_cast<double>(fps)});
        const auto implementation = encoder->GetEncoderInfo().implementation_name;
        ASSERT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated);
        ASSERT_NE(implementation.find("NVENC"), std::string::npos) << implementation;
        ASSERT_NE(implementation.find("NVENC", implementation.find("NVENC") + 5), std::string::npos) << implementation;
        auto buffer = webrtc::I420Buffer::Create(width, height);
        std::memset(buffer->MutableDataU(), 96, buffer->StrideU() * buffer->ChromaHeight());
        std::memset(buffer->MutableDataV(), 160, buffer->StrideV() * buffer->ChromaHeight());
        const std::vector<webrtc::VideoFrameType> key(2, webrtc::VideoFrameType::kVideoFrameKey);
        for (int i = 0; i < count; ++i) {
            for (int y = 0; y < height; ++y)
                std::memset(buffer->MutableDataY() + y * buffer->StrideY(), 16 + (y + i * 7) % 220, width);
            if (i == count / 3) {
                allocation.SetBitrate(1, 0, 12000000);
                encoder->SetRates({allocation, static_cast<double>(fps)});
            }
            const auto frame = webrtc::VideoFrame::Builder()
                                   .set_video_frame_buffer(buffer)
                                   .set_timestamp_us(static_cast<int64_t>(i) * 1000000 / fps)
                                   .set_rtp_timestamp(i * 90000 / fps)
                                   .build();
            ASSERT_EQ(encoder->Encode(frame, i == count / 2 ? &key : nullptr), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_FALSE(testing::Test::HasFailure());
        }
        EXPECT_EQ(round_trip.decoded[0].count, count);
        EXPECT_EQ(round_trip.decoded[1].count, count);
        EXPECT_EQ(round_trip.decoded[0].width, width / 2);
        EXPECT_EQ(round_trip.decoded[0].height, height / 2);
        EXPECT_EQ(round_trip.decoded[1].width, width);
        EXPECT_EQ(round_trip.decoded[1].height, height);
        EXPECT_GE(round_trip.keys[0], 2);
        EXPECT_GE(round_trip.keys[1], 2);
        EXPECT_EQ(encoder->GetEncoderInfo().implementation_name, implementation);
        EXPECT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(NvencGpu, ThreeNativeAspectAv1LayersDeliver4k2kAndFullHdAndPauseUnusedEncoders) {
        using namespace driscord::media::detail;
        auto api = load_nvenc_api();
        if (!api)
            GTEST_SKIP() << "NVENC GPU unavailable: " << api.error();
        auto hardware = std::make_shared<HardwareEncoding>(
            [api = *api]() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return api; },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto device = hardware->device();
        if (!device || device->backend != HardwareBackend::Nvenc || !device->device.av1.supported)
            GTEST_SKIP() << "NVENC GPU unavailable: no AV1 encoder";
        auto factory = create_video_encoder_factory(hardware);
        RoundTrip round_trip;
        auto encoder = factory->Create(round_trip.env, webrtc::SdpVideoFormat("AV1"));
        ASSERT_TRUE(encoder);
        ASSERT_EQ(encoder->RegisterEncodeCompleteCallback(&round_trip), WEBRTC_VIDEO_CODEC_OK);
        const std::array widths{1920, 2560, 3840};
        const std::array heights{1044, 1392, 2088};
        webrtc::VideoCodec codec;
        codec.codecType = webrtc::kVideoCodecAV1;
        codec.width = widths.back();
        codec.height = heights.back();
        codec.maxFramerate = 60;
        codec.startBitrate = 24000;
        codec.maxBitrate = 50000;
        codec.active = true;
        codec.qpMax = 63;
        codec.mode = webrtc::VideoCodecMode::kScreensharing;
        codec.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
        codec.numberOfSimulcastStreams = 3;
        for (int i = 0; i < 3; ++i) {
            auto& stream = codec.simulcastStream[i];
            stream.width = widths[i];
            stream.height = heights[i];
            stream.maxFramerate = 60;
            stream.numberOfTemporalLayers = 1;
            stream.minBitrate = 30;
            stream.targetBitrate = 4000 * (i + 1);
            stream.maxBitrate = 10000 * (i + 1);
            stream.qpMax = 63;
            stream.active = true;
        }
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        ASSERT_EQ(encoder->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated);
        const auto implementation = encoder->GetEncoderInfo().implementation_name;
        size_t position = 0;
        for (int layer = 0; layer < 3; ++layer) {
            position = implementation.find("NVENC", position);
            ASSERT_NE(position, std::string::npos) << implementation;
            position += 5;
        }
        auto pixels = webrtc::I420Buffer::Create(widths.back(), heights.back());
        std::memset(pixels->MutableDataU(), 96, pixels->StrideU() * pixels->ChromaHeight());
        std::memset(pixels->MutableDataV(), 160, pixels->StrideV() * pixels->ChromaHeight());
        int sent = 0;
        for (int phase = 0; phase < 3; ++phase) {
            webrtc::VideoBitrateAllocation allocation;
            for (int layer = 0; layer < 3; ++layer)
                allocation.SetBitrate(layer, 0, phase == 1 && layer != 1 ? 0 : 8000000 * (layer + 1));
            encoder->SetRates({allocation, 60});
            for (int i = 0; i < 8; ++i, ++sent) {
                for (int y = 0; y < heights.back(); ++y)
                    std::memset(pixels->MutableDataY() + y * pixels->StrideY(),
                                16 + (y + sent * 7) % 220,
                                widths.back());
                const auto frame = webrtc::VideoFrame::Builder()
                                       .set_video_frame_buffer(pixels)
                                       .set_timestamp_us(static_cast<int64_t>(sent) * 1000000 / 60)
                                       .set_rtp_timestamp(sent * 1500)
                                       .build();
                ASSERT_EQ(encoder->Encode(frame, nullptr), WEBRTC_VIDEO_CODEC_OK);
                ASSERT_FALSE(HasFailure());
            }
            for (int layer = 0; layer < 3; ++layer) {
                EXPECT_EQ(round_trip.decoded[layer].count,
                          phase == 0   ? 8
                          : phase == 1 ? (layer == 1 ? 16 : 8)
                                       : (layer == 1 ? 24 : 16));
                EXPECT_EQ(round_trip.decoded[layer].width, widths[layer]);
                EXPECT_EQ(round_trip.decoded[layer].height, heights[layer]);
            }
            if (phase == 1) {
                encoder->SetRates({webrtc::VideoBitrateAllocation{}, 60});
                const auto paused = webrtc::VideoFrame::Builder()
                                        .set_video_frame_buffer(pixels)
                                        .set_timestamp_us(static_cast<int64_t>(sent) * 1000000 / 60)
                                        .set_rtp_timestamp(sent++ * 1500)
                                        .build();
                ASSERT_EQ(encoder->Encode(paused, nullptr), WEBRTC_VIDEO_CODEC_OK);
                for (int layer = 0; layer < 3; ++layer) EXPECT_EQ(round_trip.decoded[layer].count, layer == 1 ? 16 : 8);
            }
        }
        for (const int keys : round_trip.keys) EXPECT_GE(keys, 2);
        EXPECT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    class H264RoundTrip final
        : public webrtc::EncodedImageCallback
        , public webrtc::DecodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo* info) override;
        void OnFrameDropped(uint32_t timestamp, int spatial_id, bool end) override;
        int32_t Decoded(webrtc::VideoFrame& frame) override;
        std::unique_ptr<webrtc::VideoDecoder> decoder;
        int decoded{};
        int keys{};
        int width{};
        int height{};
        int luma{};
        int u{};
        int v{};
    };

    void H264RoundTrip::OnFrameDropped(uint32_t, int, bool) { ADD_FAILURE() << "Unexpected dropped frame"; }

    int32_t H264RoundTrip::Decoded(webrtc::VideoFrame& frame) {
        EXPECT_EQ(frame.width(), width);
        EXPECT_EQ(frame.height(), height);
        const auto pixels = frame.video_frame_buffer()->ToI420();
        EXPECT_TRUE(pixels);
        if (pixels) {
            luma = pixels->DataY()[pixels->StrideY() * (frame.height() / 2) + frame.width() / 2];
            u = pixels->DataU()[pixels->StrideU() * (frame.height() / 4) + frame.width() / 4];
            v = pixels->DataV()[pixels->StrideV() * (frame.height() / 4) + frame.width() / 4];
        }
        ++decoded;
        return WEBRTC_VIDEO_CODEC_OK;
    }

    webrtc::EncodedImageCallback::Result H264RoundTrip::OnEncodedImage(const webrtc::EncodedImage& image,
                                                                       const webrtc::CodecSpecificInfo* info) {
        EXPECT_EQ(info->codecType, webrtc::kVideoCodecH264);
        EXPECT_EQ(info->codecSpecific.H264.packetization_mode, webrtc::H264PacketizationMode::NonInterleaved);
        const bool key = image._frameType == webrtc::VideoFrameType::kVideoFrameKey;
        EXPECT_EQ(key, info->codecSpecific.H264.idr_frame);
        keys += key;
        if (decoded == 0 && !key) {
            ADD_FAILURE() << "First NVENC frame was not a keyframe";
            return Result(Result::ERROR_SEND_FAILED);
        }
        EXPECT_EQ(decoder->Decode(image, false, 0), WEBRTC_VIDEO_CODEC_OK);
        return Result(Result::OK);
    }

    void round_trip_h264(std::unique_ptr<webrtc::VideoEncoder> encoder) {
        using namespace driscord::media::detail;
        if (!webrtc::H264Decoder::IsSupported())
            GTEST_SKIP() << "NVENC GPU unavailable: the SDK has no H.264 decoder";
        const int count = setting("DRISCORD_NVENC_TEST_FRAMES", 120);
        const int width = setting("DRISCORD_NVENC_TEST_WIDTH", 1920);
        const int height = setting("DRISCORD_NVENC_TEST_HEIGHT", 1080);
        ASSERT_GE(count, 4);
        ASSERT_LE(count, 10000);
        ASSERT_GE(width, 256);
        ASSERT_LE(width, 4096);
        ASSERT_GE(height, 256);
        ASSERT_LE(height, 4096);
        ASSERT_EQ(width % 4, 0);
        ASSERT_EQ(height % 4, 0);
        H264RoundTrip round_trip;
        round_trip.width = width;
        round_trip.height = height;
        round_trip.decoder = webrtc::H264Decoder::Create();
        webrtc::VideoDecoder::Settings decoder_settings;
        decoder_settings.set_codec_type(webrtc::kVideoCodecH264);
        decoder_settings.set_number_of_cores(4);
        ASSERT_TRUE(round_trip.decoder->Configure(decoder_settings));
        round_trip.decoder->RegisterDecodeCompleteCallback(&round_trip);
        ASSERT_NE(encoder, nullptr);
        encoder->RegisterEncodeCompleteCallback(&round_trip);
        webrtc::VideoCodec codec;
        codec.codecType = webrtc::kVideoCodecH264;
        codec.width = width;
        codec.height = height;
        codec.maxFramerate = 60;
        codec.startBitrate = 8000;
        codec.maxBitrate = 20000;
        codec.active = true;
        codec.qpMax = 51;
        codec.mode = webrtc::VideoCodecMode::kScreensharing;
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        ASSERT_EQ(encoder->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated) << encoder->GetEncoderInfo().implementation_name;
        webrtc::VideoBitrateAllocation allocation;
        allocation.SetBitrate(0, 0, 8000000);
        encoder->SetRates({allocation, 60});
        auto buffer = webrtc::I420Buffer::Create(width, height);
        std::memset(buffer->MutableDataU(), 96, buffer->StrideU() * buffer->ChromaHeight());
        std::memset(buffer->MutableDataV(), 160, buffer->StrideV() * buffer->ChromaHeight());
        const std::vector<webrtc::VideoFrameType> key(1, webrtc::VideoFrameType::kVideoFrameKey);
        for (int i = 0; i < count; ++i) {
            for (int y = 0; y < height; ++y)
                std::memset(buffer->MutableDataY() + y * buffer->StrideY(), 16 + (y + i * 7) % 220, width);
            const auto frame = webrtc::VideoFrame::Builder()
                                   .set_video_frame_buffer(buffer)
                                   .set_timestamp_us(static_cast<int64_t>(i) * 1000000 / 60)
                                   .set_rtp_timestamp(i * 1500)
                                   .build();
            ASSERT_EQ(encoder->Encode(frame, i == count / 2 ? &key : nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_FALSE(testing::Test::HasFailure());
        }
        EXPECT_EQ(round_trip.decoded, count);
        EXPECT_GE(round_trip.keys, 2);
        EXPECT_TRUE(encoder->GetEncoderInfo().is_hardware_accelerated) << encoder->GetEncoderInfo().implementation_name;
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

#if defined(_WIN32)
    using driscord::media::detail::D3d11FrameBuffer;
    using driscord::media::detail::D3d11TexturePool;
    using driscord::media::detail::D3dDevice;
    using driscord::media::detail::TextureView;

    void upload_native_pixels(D3dDevice& device, ID3D11Texture2D& texture, int width, int height, bool red_left) {
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const bool red = (x < width / 2) == red_left;
                const size_t offset = (static_cast<size_t>(y) * width + x) * 4;
                pixels[offset] = red ? 0 : 255;
                pixels[offset + 2] = red ? 255 : 0;
                pixels[offset + 3] = 255;
            }
        }
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device.device->GetImmediateContext(&context);
        context->UpdateSubresource(&texture, 0, nullptr, pixels.data(), width * 4, 0);
    }

    std::optional<int> native_luma(D3dDevice& device, ID3D11Texture2D& texture) {
        D3D11_TEXTURE2D_DESC desc{};
        texture.GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
        if (FAILED(device.device->CreateTexture2D(&desc, nullptr, &staging)))
            return std::nullopt;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device.device->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), &texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
            return std::nullopt;
        const int luma =
            static_cast<const uint8_t*>(mapped.pData)[mapped.RowPitch * (desc.Height / 2) + desc.Width / 2];
        context->Unmap(staging.Get(), 0);
        return luma;
    }

    TEST(NvencGpu, NativeCacheKeepsCropColorsAndReusesAnUnpinnedCaptureSlot) {
        using namespace driscord::media::detail;
        auto api = load_nvenc_api();
        if (!api)
            GTEST_SKIP() << "NVENC GPU unavailable: " << api.error();
        auto hardware = std::make_shared<HardwareEncoding>(
            [api = *api]() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return api; },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto device = hardware->device();
        if (!device || !device->d3d || !D3d11Converter::supported(*device->d3d))
            GTEST_SKIP() << "Native Direct3D 11 video conversion unavailable";
        auto pool = std::make_shared<D3d11TexturePool>(device->d3d, 320, 180);
        ASSERT_TRUE(pool->create_slots(1));
        std::shared_ptr<ID3D11Texture2D> retained_texture;
        uint64_t allocation_revision = 0;
        {
            auto slot = pool->acquire();
            ASSERT_TRUE(slot);
            upload_native_pixels(*device->d3d, *slot->texture.Get(), 320, 180, true);
            auto source = webrtc::make_ref_counted<D3d11FrameBuffer>(pool,
                                                                     std::move(slot),
                                                                     TextureView{{0, 0, 320, 180}, 320, 180});
            auto left = source->CropAndScale(0, 0, 160, 180, 160, 90);
            auto right = source->CropAndScale(160, 0, 160, 180, 160, 90);
            ASSERT_TRUE(left);
            ASSERT_TRUE(right);
            auto first = D3d11FrameBuffer::from(*left)->shared_nv12();
            auto repeat = D3d11FrameBuffer::from(*left)->shared_nv12();
            auto cropped = D3d11FrameBuffer::from(*right)->shared_nv12();
            ASSERT_TRUE(first && *first);
            ASSERT_TRUE(repeat && *repeat);
            ASSERT_TRUE(cropped && *cropped);
            EXPECT_EQ((**first).texture, (**repeat).texture);
            EXPECT_EQ((**first).allocation_revision, (**repeat).allocation_revision);
            EXPECT_NE((**first).texture, (**cropped).texture);
            const auto red = native_luma(*device->d3d, *(**first).texture);
            const auto blue = native_luma(*device->d3d, *(**cropped).texture);
            ASSERT_TRUE(red && blue);
            EXPECT_NEAR(*red, 63, 5);
            EXPECT_NEAR(*blue, 32, 5);
            retained_texture = (**first).texture;
            allocation_revision = (**first).allocation_revision;
            auto third = source->Scale(80, 90);
            ASSERT_TRUE(third);
            auto third_cached = D3d11FrameBuffer::from(*third)->shared_nv12();
            ASSERT_TRUE(third_cached && *third_cached);
            auto fourth = source->Scale(100, 90);
            ASSERT_TRUE(fourth);
            auto overflow = D3d11FrameBuffer::from(*fourth)->shared_nv12();
            ASSERT_TRUE(overflow);
            EXPECT_FALSE(*overflow);
            source = nullptr;
            left = nullptr;
            right = nullptr;
            third = nullptr;
            fourth = nullptr;
            EXPECT_FALSE(pool->acquire()) << "The conversion leases still protect the captured frame";
        }
        auto slot = pool->acquire();
        ASSERT_TRUE(slot) << "A registered texture keeper must not pin the source capture slot";
        upload_native_pixels(*device->d3d, *slot->texture.Get(), 320, 180, false);
        auto source =
            webrtc::make_ref_counted<D3d11FrameBuffer>(pool, std::move(slot), TextureView{{0, 0, 320, 180}, 320, 180});
        auto left = source->CropAndScale(0, 0, 160, 180, 160, 90);
        ASSERT_TRUE(left);
        auto reused = D3d11FrameBuffer::from(*left)->shared_nv12();
        ASSERT_TRUE(reused && *reused);
        EXPECT_EQ((**reused).texture, retained_texture);
        EXPECT_EQ((**reused).allocation_revision, allocation_revision);
        const auto blue = native_luma(*device->d3d, *(**reused).texture);
        ASSERT_TRUE(blue);
        EXPECT_NEAR(*blue, 32, 5) << "The new capture epoch must refresh the cached pixels";
    }

    TEST(NvencGpu, ConcurrentNativeAv1AndH264ReuseCapturedFramesAndSurvivePoolChanges) {
        using namespace driscord::media::detail;
        auto api = load_nvenc_api();
        if (!api)
            GTEST_SKIP() << "NVENC GPU unavailable: " << api.error();
        auto hardware = std::make_shared<HardwareEncoding>(
            [api = *api]() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return api; },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto device = hardware->device();
        if (!device || !device->d3d || !device->device.av1.supported || !device->device.h264.supported ||
            !D3d11Converter::supported(*device->d3d) || !webrtc::H264Decoder::IsSupported())
            GTEST_SKIP() << "Native AV1/H.264 GPU round trip unavailable";
        RoundTrip av1_frames;
        H264RoundTrip h264_frames;
        h264_frames.width = 320;
        h264_frames.height = 180;
        h264_frames.decoder = webrtc::H264Decoder::Create();
        webrtc::VideoDecoder::Settings decoder_settings;
        decoder_settings.set_codec_type(webrtc::kVideoCodecH264);
        decoder_settings.set_number_of_cores(2);
        ASSERT_TRUE(h264_frames.decoder->Configure(decoder_settings));
        h264_frames.decoder->RegisterDecodeCompleteCallback(&h264_frames);
        auto av1 =
            create_nvenc_encoder(*api, device->device.ordinal, webrtc::SdpVideoFormat("AV1"), hardware, device->d3d);
        auto h264 = create_nvenc_encoder(
            *api,
            device->device.ordinal,
            webrtc::CreateH264Format(webrtc::H264Profile::kProfileMain, webrtc::H264Level::kLevel3_1, "1"),
            hardware,
            device->d3d);
        webrtc::VideoCodec codec;
        codec.codecType = webrtc::kVideoCodecAV1;
        codec.width = 320;
        codec.height = 180;
        codec.maxFramerate = 120;
        codec.startBitrate = 4000;
        codec.maxBitrate = 10000;
        codec.active = true;
        codec.mode = webrtc::VideoCodecMode::kScreensharing;
        codec.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        av1->RegisterEncodeCompleteCallback(&av1_frames);
        h264->RegisterEncodeCompleteCallback(&h264_frames);
        ASSERT_EQ(av1->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        codec.codecType = webrtc::kVideoCodecH264;
        ASSERT_EQ(h264->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        std::shared_ptr<D3d11TexturePool> pool;
        for (int i = 0; i < 8; ++i) {
            const int width = i < 4 ? 640 : 1280;
            const int height = i < 4 ? 360 : 720;
            if (i == 0 || i == 4) {
                pool = std::make_shared<D3d11TexturePool>(device->d3d, width, height);
                ASSERT_TRUE(pool->create_slots(1));
            }
            auto slot = pool->acquire();
            ASSERT_TRUE(slot) << "Encoder registrations must release capture-slot ownership between frames";
            upload_native_pixels(*device->d3d, *slot->texture.Get(), width, height, i % 2 == 0);
            auto source = webrtc::make_ref_counted<D3d11FrameBuffer>(pool,
                                                                     std::move(slot),
                                                                     TextureView{{0, 0, width, height}, width, height});
            auto cropped = source->CropAndScale(0, 0, width / 2, height, 320, 180);
            ASSERT_TRUE(cropped);
            const auto frame = webrtc::VideoFrame::Builder()
                                   .set_video_frame_buffer(cropped)
                                   .set_timestamp_us(static_cast<int64_t>(i) * 1000000 / 120)
                                   .set_rtp_timestamp(i * 750)
                                   .build();
            int av1_result = WEBRTC_VIDEO_CODEC_ERROR;
            int h264_result = WEBRTC_VIDEO_CODEC_ERROR;
            std::thread av1_thread([&] { av1_result = av1->Encode(frame, nullptr); });
            std::thread h264_thread([&] { h264_result = h264->Encode(frame, nullptr); });
            av1_thread.join();
            h264_thread.join();
            ASSERT_EQ(av1_result, WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(h264_result, WEBRTC_VIDEO_CODEC_OK);
            ASSERT_FALSE(HasFailure());
            EXPECT_EQ(av1_frames.decoded[0].count, i + 1);
            EXPECT_EQ(h264_frames.decoded, i + 1);
            EXPECT_NEAR(av1_frames.decoded[0].luma, i % 2 == 0 ? 63 : 32, 8);
            EXPECT_NEAR(h264_frames.luma, i % 2 == 0 ? 63 : 32, 8);
            EXPECT_TRUE(av1->GetEncoderInfo().is_hardware_accelerated);
            EXPECT_TRUE(h264->GetEncoderInfo().is_hardware_accelerated);
        }
        EXPECT_FALSE(hardware->broken());
        ASSERT_EQ(av1->Release(), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(h264->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    class BenchmarkFrames final : public webrtc::EncodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
            ++count;
            bytes += image.size();
            return Result(Result::OK);
        }
        void OnFrameDropped(uint32_t, int, bool) override { ADD_FAILURE() << "Unexpected benchmark frame drop"; }
        uint64_t count = 0;
        uint64_t bytes = 0;
    };

    double process_cpu_seconds() {
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
            return 0;
        const auto ticks = [](const FILETIME& value) {
            return (static_cast<uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
        };
        return static_cast<double>(ticks(kernel) + ticks(user)) / 10000000;
    }

    void benchmark_native_pair(int output_width, int output_height) {
        using namespace driscord::media::detail;
        using Clock = std::chrono::steady_clock;
        auto api = load_nvenc_api();
        if (!api)
            GTEST_SKIP() << "NVENC GPU unavailable: " << api.error();
        auto hardware = std::make_shared<HardwareEncoding>(
            [api = *api]() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return api; },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto device = hardware->device();
        if (!device || !device->d3d || !device->device.av1.supported || !device->device.h264.supported ||
            !D3d11Converter::supported(*device->d3d))
            GTEST_SKIP() << "Native AV1/H.264 benchmark unavailable";
        std::array<BenchmarkFrames, 2> received;
        std::array<std::unique_ptr<webrtc::VideoEncoder>, 2> encoders;
        encoders[0] =
            create_nvenc_encoder(*api, device->device.ordinal, webrtc::SdpVideoFormat("AV1"), hardware, device->d3d);
        encoders[1] = create_nvenc_encoder(
            *api,
            device->device.ordinal,
            webrtc::CreateH264Format(webrtc::H264Profile::kProfileMain, webrtc::H264Level::kLevel5_2, "1"),
            hardware,
            device->d3d);
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        webrtc::VideoCodec codec;
        codec.width = output_width;
        codec.height = output_height;
        codec.maxFramerate = 120;
        codec.startBitrate = 24000;
        codec.maxBitrate = 50000;
        codec.active = true;
        codec.mode = webrtc::VideoCodecMode::kScreensharing;
        codec.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
        for (size_t i = 0; i < encoders.size(); ++i) {
            codec.codecType = i ? webrtc::kVideoCodecH264 : webrtc::kVideoCodecAV1;
            encoders[i]->RegisterEncodeCompleteCallback(&received[i]);
            ASSERT_EQ(encoders[i]->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        }
        constexpr int source_width = 3840;
        constexpr int source_height = 2160;
        auto pool = std::make_shared<D3d11TexturePool>(device->d3d, source_width, source_height);
        ASSERT_TRUE(pool->create_slots(driscord::media::kCaptureTextureSlots));
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = source_width;
        desc.Height = source_height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> rendered;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
        ASSERT_TRUE(SUCCEEDED(device->d3d->device->CreateTexture2D(&desc, nullptr, &rendered)));
        ASSERT_TRUE(SUCCEEDED(device->d3d->device->CreateRenderTargetView(rendered.Get(), nullptr, &target)));
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->d3d->device->GetImmediateContext(&context);
        uint32_t sequence = 0;
        const auto encode_frame = [&](std::array<double, 2>& elapsed_ms) {
            auto slot = pool->acquire();
            EXPECT_TRUE(slot);
            if (!slot)
                return false;
            const float colors[]{static_cast<float>(sequence % 127) / 127, 0.25F, 0.5F, 1.F};
            context->ClearRenderTargetView(target.Get(), colors);
            context->CopyResource(slot->texture.Get(), rendered.Get());
            auto source = webrtc::make_ref_counted<D3d11FrameBuffer>(
                pool,
                std::move(slot),
                TextureView{{0, 0, source_width, source_height}, source_width, source_height});
            auto scaled = source->Scale(output_width, output_height);
            EXPECT_TRUE(scaled);
            if (!scaled)
                return false;
            const auto frame = webrtc::VideoFrame::Builder()
                                   .set_video_frame_buffer(scaled)
                                   .set_timestamp_us(static_cast<int64_t>(sequence) * 1000000 / 120)
                                   .set_rtp_timestamp(sequence++ * 750)
                                   .build();
            std::array<int, 2> results{};
            const auto encode = [&](size_t index) {
                const auto started = Clock::now();
                results[index] = encoders[index]->Encode(frame, nullptr);
                elapsed_ms[index] += std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            };
            std::thread first([&] { encode(0); });
            std::thread second([&] { encode(1); });
            first.join();
            second.join();
            EXPECT_EQ(results[0], WEBRTC_VIDEO_CODEC_OK);
            EXPECT_EQ(results[1], WEBRTC_VIDEO_CODEC_OK);
            return results[0] == WEBRTC_VIDEO_CODEC_OK && results[1] == WEBRTC_VIDEO_CODEC_OK;
        };
        std::array<double, 2> warmup_ms{};
        const auto warmup_started = Clock::now();
        int warmup_frames = 0;
        while (Clock::now() - warmup_started < std::chrono::seconds(2)) {
            ASSERT_TRUE(encode_frame(warmup_ms));
            ++warmup_frames;
            std::this_thread::sleep_until(
                warmup_started + std::chrono::microseconds(static_cast<int64_t>(warmup_frames) * 1000000 / 120));
        }
        const auto initial_count = std::array{received[0].count, received[1].count};
        const auto initial_bytes = std::array{received[0].bytes, received[1].bytes};
        const auto started = Clock::now();
        const double initial_cpu = process_cpu_seconds();
        std::array<double, 2> elapsed_ms{};
        int frames = 0;
        while (Clock::now() - started < std::chrono::seconds(12)) {
            ASSERT_TRUE(encode_frame(elapsed_ms));
            ++frames;
            std::this_thread::sleep_until(started +
                                          std::chrono::microseconds(static_cast<int64_t>(frames) * 1000000 / 120));
        }
        const double seconds = std::chrono::duration<double>(Clock::now() - started).count();
        std::cout << "PERF NVENC_PAIR_BENCH pid=" << GetCurrentProcessId()
                  << " warmup_s=2 source=3840x2160 target=" << output_width << 'x' << output_height
                  << " requested_fps=120 wall_s=" << seconds
                  << " process_cpu_s=" << process_cpu_seconds() - initial_cpu;
        for (size_t i = 0; i < encoders.size(); ++i) {
            const auto count = received[i].count - initial_count[i];
            std::cout << (i ? " h264_frames=" : " av1_frames=") << count << (i ? " h264_fps=" : " av1_fps=")
                      << count / seconds << (i ? " h264_encode_ms=" : " av1_encode_ms=")
                      << elapsed_ms[i] / std::max<uint64_t>(1, count) << (i ? " h264_bytes=" : " av1_bytes=")
                      << received[i].bytes - initial_bytes[i];
            EXPECT_EQ(count, frames);
            EXPECT_TRUE(encoders[i]->GetEncoderInfo().is_hardware_accelerated);
        }
        std::cout << std::endl;
        EXPECT_FALSE(hardware->broken());
        for (auto& encoder : encoders) EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(NvencGpuBenchmark, Pair4kCaptureFullHdView) { benchmark_native_pair(1920, 1080); }

    TEST(NvencGpuBenchmark, DISABLED_Pair4kCapture4kView) { benchmark_native_pair(3840, 2160); }

    class LayerBenchmarkFrames final : public webrtc::EncodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo* info) override {
            valid = valid && image._encodedWidth == width && image._encodedHeight == height &&
                    image.RtpTimestamp() == expected_timestamp && info && info->codecType == webrtc::kVideoCodecH264;
            ++count;
            bytes += image.size();
            return Result(Result::OK);
        }
        void OnFrameDropped(uint32_t, int, bool) override { valid = false; }
        int width = 0;
        int height = 0;
        uint32_t expected_timestamp = 0;
        uint64_t count = 0;
        uint64_t bytes = 0;
        bool valid = true;
    };

    class ParallelLayerBenchmark final {
    public:
        ParallelLayerBenchmark(std::array<std::unique_ptr<webrtc::VideoEncoder>, 3>& encoders, size_t layers)
            : encoders_(encoders)
            , layers_(layers)
            , start_(static_cast<std::ptrdiff_t>(layers + 1))
            , finish_(static_cast<std::ptrdiff_t>(layers + 1)) {
            for (size_t i = 0; i < layers_; ++i) {
                workers_.emplace_back([this, i] {
                    for (;;) {
                        start_.arrive_and_wait();
                        if (stopping_)
                            return;
                        const auto started = std::chrono::steady_clock::now();
                        results_[i] = encoders_[i]->Encode(*frames_[i], nullptr);
                        encode_ms[i] +=
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                                .count();
                        ++calls[i];
                        finish_.arrive_and_wait();
                    }
                });
            }
        }
        ~ParallelLayerBenchmark() {
            stopping_ = true;
            start_.arrive_and_wait();
            for (auto& worker : workers_) worker.join();
        }
        bool encode(std::array<std::optional<webrtc::VideoFrame>, 3> frames) {
            frames_ = std::move(frames);
            start_.arrive_and_wait();
            finish_.arrive_and_wait();
            // All encodes have completed before any captured-slot lease is released.
            frames_.fill(std::nullopt);
            for (size_t i = 0; i < layers_; ++i) {
                EXPECT_EQ(results_[i], WEBRTC_VIDEO_CODEC_OK) << "layer " << i;
                if (results_[i] != WEBRTC_VIDEO_CODEC_OK)
                    return false;
            }
            return true;
        }
        std::array<uint64_t, 3> calls{};
        std::array<double, 3> encode_ms{};

    private:
        std::array<std::unique_ptr<webrtc::VideoEncoder>, 3>& encoders_;
        const size_t layers_;
        std::barrier<> start_;
        std::barrier<> finish_;
        std::vector<std::thread> workers_;
        std::array<std::optional<webrtc::VideoFrame>, 3> frames_;
        std::array<int, 3> results_{};
        bool stopping_ = false;
    };

    void benchmark_native_layers(size_t layers) {
        using namespace driscord::media::detail;
        using Clock = std::chrono::steady_clock;
        ASSERT_TRUE(layers == 1 || layers == 3);
        auto api = load_nvenc_api();
        if (!api)
            GTEST_SKIP() << "NVENC GPU unavailable: " << api.error();
        auto hardware = std::make_shared<HardwareEncoding>(
            [api = *api]() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return api; },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto device = hardware->device();
        if (!device || !device->d3d || !device->device.h264.supported || !D3d11Converter::supported(*device->d3d))
            GTEST_SKIP() << "Native H.264 GPU benchmark unavailable";
        constexpr int source_width = 3840;
        constexpr int source_height = 2160;
        constexpr int requested_fps = 120;
        constexpr std::array<std::array<int, 2>, 3> old_sizes{{{1920, 1080}, {2560, 1440}, {3840, 2160}}};
        std::array<LayerBenchmarkFrames, 3> received;
        std::array<std::unique_ptr<webrtc::VideoEncoder>, 3> encoders;
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        for (size_t i = 0; i < layers; ++i) {
            const auto size = old_sizes[layers == 1 ? 2 : i];
            received[i].width = size[0];
            received[i].height = size[1];
            encoders[i] = create_nvenc_encoder(
                *api,
                device->device.ordinal,
                webrtc::CreateH264Format(webrtc::H264Profile::kProfileMain, webrtc::H264Level::kLevel5_2, "1"),
                hardware,
                device->d3d);
            webrtc::VideoCodec codec;
            codec.codecType = webrtc::kVideoCodecH264;
            codec.width = size[0];
            codec.height = size[1];
            codec.maxFramerate = requested_fps;
            // Keep the full-resolution encoder identical in both cases.
            codec.startBitrate = 24000;
            codec.maxBitrate = 50000;
            codec.active = true;
            codec.mode = webrtc::VideoCodecMode::kScreensharing;
            codec.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
            encoders[i]->RegisterEncodeCompleteCallback(&received[i]);
            ASSERT_EQ(encoders[i]->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        }
        auto pool = std::make_shared<D3d11TexturePool>(device->d3d, source_width, source_height);
        ASSERT_TRUE(pool->create_slots(driscord::media::kCaptureTextureSlots));
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = source_width;
        desc.Height = source_height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> rendered;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
        ASSERT_TRUE(SUCCEEDED(device->d3d->device->CreateTexture2D(&desc, nullptr, &rendered)));
        ASSERT_TRUE(SUCCEEDED(device->d3d->device->CreateRenderTargetView(rendered.Get(), nullptr, &target)));
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->d3d->device->GetImmediateContext(&context);
        {
            ParallelLayerBenchmark parallel(encoders, layers);
            const auto source_started = Clock::now();
            const auto encode_frame = [&] {
                const auto now = Clock::now();
                const int64_t timestamp_us =
                    std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
                const auto elapsed_ms =
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - source_started).count();
                auto slot = pool->acquire();
                EXPECT_TRUE(slot);
                if (!slot)
                    return false;
                // A deterministic changing GPU render target, without a CPU pixel upload.
                const float colors[]{static_cast<float>(elapsed_ms % 2000) / 2000, 0.25F, 0.5F, 1.F};
                context->ClearRenderTargetView(target.Get(), colors);
                context->CopyResource(slot->texture.Get(), rendered.Get());
                auto source = webrtc::make_ref_counted<D3d11FrameBuffer>(
                    pool,
                    std::move(slot),
                    TextureView{{0, 0, source_width, source_height}, source_width, source_height});
                const auto rtp_timestamp = static_cast<uint32_t>(timestamp_us * 90 / 1000);
                const auto ntp_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::system_clock::now().time_since_epoch())
                                        .count();
                std::array<std::optional<webrtc::VideoFrame>, 3> frames;
                for (size_t i = 0; i < layers; ++i) {
                    auto scaled = source->Scale(received[i].width, received[i].height);
                    EXPECT_TRUE(scaled);
                    if (!scaled)
                        return false;
                    received[i].expected_timestamp = rtp_timestamp;
                    frames[i] = webrtc::VideoFrame::Builder()
                                    .set_video_frame_buffer(scaled)
                                    .set_timestamp_us(timestamp_us)
                                    .set_rtp_timestamp(rtp_timestamp)
                                    .set_ntp_time_ms(ntp_ms)
                                    .build();
                }
                return parallel.encode(std::move(frames));
            };
            const auto run_for = [&](std::chrono::seconds duration) {
                const auto started = Clock::now();
                uint64_t frames = 0;
                while (Clock::now() - started < duration) {
                    if (!encode_frame())
                        return uint64_t{0};
                    ++frames;
                    std::this_thread::sleep_until(
                        started + std::chrono::microseconds(static_cast<int64_t>(frames) * 1000000 / requested_fps));
                }
                return frames;
            };
            ASSERT_GT(run_for(std::chrono::seconds(2)), 0);
            std::array<uint64_t, 3> initial_count{}, initial_bytes{};
            for (size_t i = 0; i < layers; ++i) {
                initial_count[i] = received[i].count;
                initial_bytes[i] = received[i].bytes;
            }
            const auto initial_calls = parallel.calls;
            const auto initial_encode_ms = parallel.encode_ms;
            const auto measure_start_epoch_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                                    std::chrono::system_clock::now().time_since_epoch())
                                                    .count();
            const double initial_cpu = process_cpu_seconds();
            const auto started = Clock::now();
            const auto frames = run_for(std::chrono::seconds(8));
            const double seconds = std::chrono::duration<double>(Clock::now() - started).count();
            const double cpu_seconds = process_cpu_seconds() - initial_cpu;
            const auto measure_end_epoch_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                                  std::chrono::system_clock::now().time_since_epoch())
                                                  .count();
            ASSERT_GT(frames, 0);
            std::cout << "PERF NVENC_LAYERS_BENCH pid=" << GetCurrentProcessId() << " codec=H264 layers=" << layers
                      << " warmup_s=2 measure_s=8 source=3840x2160"
                      << " content=gpu_changing_flat_color requested_fps=120 wall_s=" << seconds
                      << " process_cpu_s=" << cpu_seconds << " capture_frames=" << frames
                      << " capture_fps=" << frames / seconds << " measure_start_epoch_ms=" << measure_start_epoch_ms
                      << " measure_end_epoch_ms=" << measure_end_epoch_ms;
            for (size_t i = 0; i < layers; ++i) {
                const auto count = received[i].count - initial_count[i];
                const auto calls = parallel.calls[i] - initial_calls[i];
                std::cout << " layer" << i << "_size=" << received[i].width << 'x' << received[i].height << " layer"
                          << i << "_encode_calls=" << calls << " layer" << i << "_frames=" << count << " layer" << i
                          << "_fps=" << count / seconds << " layer" << i << "_encode_ms="
                          << (parallel.encode_ms[i] - initial_encode_ms[i]) / std::max<uint64_t>(1, calls) << " layer"
                          << i << "_bytes=" << received[i].bytes - initial_bytes[i];
                EXPECT_EQ(calls, frames);
                EXPECT_EQ(count, frames);
                EXPECT_TRUE(received[i].valid);
                EXPECT_TRUE(encoders[i]->GetEncoderInfo().is_hardware_accelerated);
            }
            std::cout << std::endl;
        }
        EXPECT_FALSE(hardware->broken());
        for (size_t i = 0; i < layers; ++i) EXPECT_EQ(encoders[i]->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(NvencGpuBenchmark, DISABLED_ThreeLayers4kCapture120) { benchmark_native_layers(3); }

    TEST(NvencGpuBenchmark, DISABLED_SingleLayer4kCapture120) { benchmark_native_layers(1); }
#endif

#if defined(__linux__)
    TEST(HardwareH264Gpu, VaapiRateChangesDoNotAccumulateFileDescriptors) {
        using namespace driscord::media::detail;
        const auto options = platform_h264_encoders();
        if (options.empty())
            GTEST_SKIP() << "Platform H.264 encoder unavailable: no VA-API encoder";

        const auto descriptors = [] {
            return std::distance(std::filesystem::directory_iterator("/proc/self/fd"),
                                 std::filesystem::directory_iterator{});
        };
        auto pixels = webrtc::I420Buffer::Create(128, 128);
        pixels->InitializeData();
        for (const auto& option : options) {
            SCOPED_TRACE(option.name);
            auto backend = create_platform_h264_backend(option.id);
            EncoderSettings settings{driscord::media::VideoCodec::H264, false, 128, 128, 1000000, 30, {}, false};
            ASSERT_TRUE(backend->open(settings));
            ASSERT_TRUE(backend->encode(*pixels, 0, true));
            backend->close();
            const auto baseline = descriptors();
            for (int cycle = 1; cycle <= 64; ++cycle) {
                settings.bitrate += 1000;
                settings.fps = cycle % 2 ? 25 : 30;
                ASSERT_EQ(backend->set_rates(settings.bitrate, settings.fps), RateChange::NeedsReopen);
                ASSERT_TRUE(backend->open(settings));
                EXPECT_EQ(backend->set_rates(settings.bitrate, settings.fps), RateChange::Applied);
                const auto encoded = backend->encode(*pixels, cycle * 3600, true);
                ASSERT_TRUE(encoded) << encoded.error().message;
                EXPECT_TRUE(encoded->key);
                backend->close();
                EXPECT_LE(descriptors(), baseline) << "VA-API reopen cycle " << cycle;
            }
        }
    }

    bool upload_nv12(const driscord::media::detail::CudaDriver& driver,
                     const driscord::media::detail::CudaNv12Pool& pool,
                     const driscord::media::detail::CudaNv12Slot& slot,
                     uint8_t luma,
                     uint8_t u,
                     uint8_t v) {
        const auto width = static_cast<size_t>(pool.width());
        const auto height = static_cast<size_t>(pool.height());
        std::vector<uint8_t> pixels(width * height * 3 / 2, luma);
        for (size_t i = width * height; i < pixels.size(); i += 2) {
            pixels[i] = u;
            pixels[i + 1] = v;
        }
        CUDA_MEMCPY2D copy{};
        copy.srcMemoryType = CU_MEMORYTYPE_HOST;
        copy.srcHost = pixels.data();
        copy.srcPitch = width;
        copy.dstMemoryType = CU_MEMORYTYPE_DEVICE;
        copy.dstDevice = slot.nv12;
        copy.dstPitch = slot.pitch;
        copy.WidthInBytes = width;
        copy.Height = height * 3 / 2;
        const auto& cu = *driver.cu;
        if (cu.cuCtxPushCurrent(pool.context()) != CUDA_SUCCESS)
            return false;
        const bool copied = cu.cuMemcpy2D(&copy) == CUDA_SUCCESS;
        CUcontext popped{};
        cu.cuCtxPopCurrent(&popped);
        return copied;
    }

    TEST(NvencGpuBenchmark, DISABLED_CudaNv12Readback) {
        using namespace driscord::media::detail;
        const auto driver = load_cuda_driver();
        if (!driver)
            GTEST_SKIP() << "NVENC GPU unavailable: no CUDA driver";
        for (const int width : {1280, 1920, 3840}) {
            const int height = width * 9 / 16;
            auto pool = CudaNv12Pool::create(driver, 0, width, height, 1);
            ASSERT_TRUE(pool) << pool.error();
            auto slot = (*pool)->acquire();
            ASSERT_TRUE(slot);
            ASSERT_TRUE(upload_nv12(*driver, **pool, *slot, 63, 96, 160));
            std::array types{webrtc::VideoFrameBuffer::Type::kNV12};
            std::vector<double> samples;
            for (int i = -30; i < 300; ++i) {
                auto source =
                    webrtc::make_ref_counted<CudaFrameBuffer>(*pool,
                                                              slot,
                                                              TextureView{{0, 0, width, height}, width, height});
                const auto started = std::chrono::steady_clock::now();
                const auto frame = source->GetMappedFrameBuffer(types);
                const auto elapsed = std::chrono::steady_clock::now() - started;
                ASSERT_TRUE(frame);
                const auto* nv12 = frame->GetNV12();
                ASSERT_NE(nv12, nullptr);
                ASSERT_EQ(nv12->DataY()[nv12->StrideY() * (height - 1) + width - 1], 63);
                ASSERT_EQ(nv12->DataUV()[0], 96);
                ASSERT_EQ(nv12->DataUV()[nv12->StrideUV() * (height / 2 - 1) + width - 1], 160);
                if (i >= 0)
                    samples.push_back(std::chrono::duration<double, std::micro>(elapsed).count());
            }
            std::ranges::sort(samples);
            std::cout << "readback " << width << " p50_us=" << samples[150] << " p95_us=" << samples[285] << '\n';
        }
    }

    TEST(NvencGpu, ConcurrentAv1AndH264EncodeCudaNv12SlotsAcrossPoolRevisions) {
        using namespace driscord::media::detail;
        auto api = load_nvenc_api();
        if (!api)
            GTEST_SKIP() << "NVENC GPU unavailable: " << api.error();
        auto hardware = std::make_shared<HardwareEncoding>(
            [api = *api]() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return api; },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto device = hardware->device();
        if (!device || device->backend != HardwareBackend::Nvenc)
            GTEST_SKIP() << "NVENC GPU unavailable: no NVENC adapter";
        const auto driver = load_cuda_driver();
        if (!driver)
            GTEST_SKIP() << "NVENC GPU unavailable: no CUDA driver";
        const bool av1_on = device->device.av1.supported;
        const bool h264_on = device->device.h264.supported && webrtc::H264Decoder::IsSupported();
        if (!av1_on && !h264_on)
            GTEST_SKIP() << "NVENC GPU unavailable: no AV1 or H.264 round trip";
        constexpr int width = 640;
        constexpr int height = 360;
        webrtc::VideoCodec codec;
        codec.width = width;
        codec.height = height;
        codec.maxFramerate = 60;
        codec.startBitrate = 4000;
        codec.maxBitrate = 10000;
        codec.active = true;
        codec.mode = webrtc::VideoCodecMode::kScreensharing;
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 4, 1200};
        RoundTrip av1_frames;
        H264RoundTrip h264_frames;
        std::unique_ptr<webrtc::VideoEncoder> av1;
        std::unique_ptr<webrtc::VideoEncoder> h264;
        if (av1_on) {
            av1 = create_nvenc_encoder(*api, device->device.ordinal, webrtc::SdpVideoFormat("AV1"), hardware);
            ASSERT_NE(av1, nullptr);
            av1->RegisterEncodeCompleteCallback(&av1_frames);
            codec.codecType = webrtc::kVideoCodecAV1;
            codec.SetScalabilityMode(webrtc::ScalabilityMode::kL1T1);
            ASSERT_EQ(av1->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        }
        if (h264_on) {
            h264_frames.width = width;
            h264_frames.height = height;
            h264_frames.decoder = webrtc::H264Decoder::Create();
            webrtc::VideoDecoder::Settings decoder_settings;
            decoder_settings.set_codec_type(webrtc::kVideoCodecH264);
            decoder_settings.set_number_of_cores(2);
            ASSERT_TRUE(h264_frames.decoder->Configure(decoder_settings));
            h264_frames.decoder->RegisterDecodeCompleteCallback(&h264_frames);
            h264 = create_nvenc_encoder(
                *api,
                device->device.ordinal,
                webrtc::CreateH264Format(webrtc::H264Profile::kProfileMain, webrtc::H264Level::kLevel3_1, "1"),
                hardware);
            ASSERT_NE(h264, nullptr);
            h264->RegisterEncodeCompleteCallback(&h264_frames);
            codec.codecType = webrtc::kVideoCodecH264;
            ASSERT_EQ(h264->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);
        }
        std::shared_ptr<CudaNv12Pool> pool;
        for (int i = 0; i < 8; ++i) {
            if (i == 0 || i == 4) {
                auto created = CudaNv12Pool::create(driver,
                                                    device->device.ordinal,
                                                    width,
                                                    height,
                                                    driscord::media::kCaptureTextureSlots);
                ASSERT_TRUE(created) << created.error();
                pool = *created;
            }
            auto slot = pool->acquire();
            ASSERT_TRUE(slot) << "Encoder registrations must not pin capture slots";
            const uint8_t luma = i % 2 == 0 ? 63 : 32;
            ASSERT_TRUE(upload_nv12(*driver, *pool, *slot, luma, 96, 160));
            const auto frame = webrtc::VideoFrame::Builder()
                                   .set_video_frame_buffer(webrtc::make_ref_counted<CudaFrameBuffer>(
                                       pool,
                                       std::move(slot),
                                       TextureView{{0, 0, width, height}, width, height}))
                                   .set_timestamp_us(static_cast<int64_t>(i) * 1000000 / 60)
                                   .set_rtp_timestamp(i * 1500)
                                   .build();
            int av1_result = WEBRTC_VIDEO_CODEC_OK;
            int h264_result = WEBRTC_VIDEO_CODEC_OK;
            std::thread av1_thread([&] {
                if (av1)
                    av1_result = av1->Encode(frame, nullptr);
            });
            std::thread h264_thread([&] {
                if (h264)
                    h264_result = h264->Encode(frame, nullptr);
            });
            av1_thread.join();
            h264_thread.join();
            ASSERT_EQ(av1_result, WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(h264_result, WEBRTC_VIDEO_CODEC_OK);
            ASSERT_FALSE(HasFailure());
            if (av1) {
                EXPECT_EQ(av1_frames.decoded[0].count, i + 1);
                EXPECT_NEAR(av1_frames.decoded[0].luma, luma, 8);
                EXPECT_NEAR(av1_frames.decoded[0].u, 96, 8);
                EXPECT_NEAR(av1_frames.decoded[0].v, 160, 8);
                EXPECT_TRUE(av1->GetEncoderInfo().is_hardware_accelerated);
            }
            if (h264) {
                EXPECT_EQ(h264_frames.decoded, i + 1);
                EXPECT_NEAR(h264_frames.luma, luma, 8);
                EXPECT_NEAR(h264_frames.u, 96, 8);
                EXPECT_NEAR(h264_frames.v, 160, 8);
                EXPECT_TRUE(h264->GetEncoderInfo().is_hardware_accelerated);
            }
        }
        EXPECT_FALSE(hardware->broken());
        if (av1)
            ASSERT_EQ(av1->Release(), WEBRTC_VIDEO_CODEC_OK);
        if (h264)
            ASSERT_EQ(h264->Release(), WEBRTC_VIDEO_CODEC_OK);
    }
#endif

    TEST(NvencGpu, H264RoundTripsThroughTheSdkDecoder) {
        using namespace driscord::media::detail;
        auto api = load_nvenc_api();
        if (!api)
            GTEST_SKIP() << "NVENC GPU unavailable: " << api.error();
        auto hardware = std::make_shared<HardwareEncoding>(
            [api = *api]() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return api; },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        const auto device = hardware->device();
        if (!device || device->backend != HardwareBackend::Nvenc || !device->device.h264.supported)
            GTEST_SKIP() << "NVENC GPU unavailable: no H.264 encoder";
        round_trip_h264(create_nvenc_encoder(*api,
                                             device->device.ordinal,
                                             webrtc::CreateH264Format(webrtc::H264Profile::kProfileConstrainedBaseline,
                                                                      webrtc::H264Level::kLevel3_1,
                                                                      "1"),
                                             hardware,
                                             device->d3d));
    }

    TEST(HardwareH264Gpu, EveryAvailablePlatformEncoderRoundTripsThroughTheSdkDecoder) {
        struct LoggingGuard final {
            webrtc::LoggingConfig previous;
            ~LoggingGuard() { webrtc::ResetLoggingForTesting(std::move(previous)); }
        };
        LoggingGuard logging_guard{webrtc::ResetLoggingForTesting()};
        webrtc::LoggingConfig log_config;
        log_config.set_min_severity(webrtc::LS_INFO);
        log_config.set_debug_severity(webrtc::LS_INFO);
        log_config.set_log_to_stderr(true);
        webrtc::InitializeLogging(std::move(log_config));
        using namespace driscord::media::detail;
        auto hardware = std::make_shared<HardwareEncoding>([] { return load_nvenc_api(); }, builtin_offers_h264());
        int exercised = 0;
        for (const auto& option : hardware->available_encoders()) {
            if (!option.available || option.id == "auto" || option.id == "software" || option.id.starts_with("nvenc:"))
                continue;
            SCOPED_TRACE(option.name);
            ++exercised;
            hardware->set_encoder(option.id);
            ASSERT_TRUE(hardware->device());
            auto factory = create_video_encoder_factory(hardware);
            round_trip_h264(factory->Create(webrtc::CreateEnvironment(),
                                            webrtc::CreateH264Format(webrtc::H264Profile::kProfileConstrainedBaseline,
                                                                     webrtc::H264Level::kLevel3_1,
                                                                     "1")));
            EXPECT_FALSE(testing::Test::HasFailure());
        }
        if (!exercised)
            GTEST_SKIP() << "Platform H.264 encoder unavailable: none listed";
    }
} // namespace
