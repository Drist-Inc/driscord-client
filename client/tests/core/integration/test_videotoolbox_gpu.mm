#include "decode_test_frames.hpp"
#include "media/types.hpp"
#include "media/video/codecs/ffmpeg_decoder.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/codecs/platform_h264.hpp"
#include "media/video/gpu/macos/cv_pixel_frame.hpp"
#include "media/video/gpu/frame_reader.hpp"

#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>

#include "api/make_ref_counted.h"
#include "api/video/color_space.h"
#include "api/video/encoded_image.h"
#include "api/video/i420_buffer.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using namespace test_util;

    struct Download {
        std::vector<uint8_t> bytes;
        size_t stride = 0;
        size_t width = 0;
        size_t height = 0;
    };

    Download download(id<MTLCommandQueue> queue, uint64_t handle, size_t pixel) {
        @autoreleasepool {
            id<MTLTexture> texture = reinterpret_cast<id<MTLTexture>>(static_cast<uintptr_t>(handle));
            const size_t stride = (texture.width * pixel + 255) / 256 * 256;
            id<MTLBuffer> buffer = [[queue.device newBufferWithLength:stride * texture.height
                                                              options:MTLResourceStorageModeShared] autorelease];
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
            [blit copyFromTexture:texture
                             sourceSlice:0
                             sourceLevel:0
                            sourceOrigin:MTLOriginMake(0, 0, 0)
                              sourceSize:MTLSizeMake(texture.width, texture.height, 1)
                                toBuffer:buffer
                       destinationOffset:0
                  destinationBytesPerRow:stride
                destinationBytesPerImage:stride * texture.height];
            [blit endEncoding];
            [commands commit];
            [commands waitUntilCompleted];
            const auto* bytes = static_cast<const uint8_t*>(buffer.contents);
            return {{bytes, bytes + stride * texture.height}, stride, texture.width, texture.height};
        }
    }

    CVPixelBufferRef band_buffer(int width, int height, uint32_t rtp) {
        CFDictionaryRef surface = CFDictionaryCreate(kCFAllocatorDefault,
                                                     nullptr,
                                                     nullptr,
                                                     0,
                                                     &kCFTypeDictionaryKeyCallBacks,
                                                     &kCFTypeDictionaryValueCallBacks);
        const void* keys[] = {kCVPixelBufferIOSurfacePropertiesKey};
        const void* values[] = {surface};
        CFDictionaryRef attributes = CFDictionaryCreate(kCFAllocatorDefault,
                                                        keys,
                                                        values,
                                                        1,
                                                        &kCFTypeDictionaryKeyCallBacks,
                                                        &kCFTypeDictionaryValueCallBacks);
        CVPixelBufferRef buffer = nullptr;
        CVPixelBufferCreate(kCFAllocatorDefault,
                            width,
                            height,
                            kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
                            attributes,
                            &buffer);
        CFRelease(attributes);
        CFRelease(surface);
        if (!buffer || CVPixelBufferLockBaseAddress(buffer, 0) != kCVReturnSuccess)
            return buffer;
        auto* y = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(buffer, 0));
        const size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, 0);
        for (int row = 0; row < height; ++row)
            std::memset(y + row * y_stride, row < height / 2 ? top_of(rtp) : kBottom, static_cast<size_t>(width));
        auto* uv = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(buffer, 1));
        const size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, 1);
        for (int row = 0; row < height / 2; ++row) {
            for (int column = 0; column < width / 2; ++column) {
                uv[row * uv_stride + column * 2] = kU;
                uv[row * uv_stride + column * 2 + 1] = kV;
            }
        }
        CVPixelBufferUnlockBaseAddress(buffer, 0);
        return buffer;
    }

    class VideoToolboxGpu : public testing::Test {
    protected:
        void SetUp() override {
            api = load_ffmpeg_api();
            if (!api)
                GTEST_SKIP() << "VideoToolbox GPU unavailable: FFmpeg libraries are missing";
            support = hardware_decode_support(0);
            if (!support.h264)
                GTEST_SKIP() << "VideoToolbox GPU unavailable: no H.264 hardware decoder";
        }

        std::unique_ptr<webrtc::VideoDecoder> decoder() const {
            auto created = create_ffmpeg_decoder(api, VideoCodec::H264, create_decode_frames(api, 0));
            if (!created)
                return nullptr;
            webrtc::VideoDecoder::Settings settings;
            settings.set_codec_type(webrtc::kVideoCodecH264);
            return created->Configure(settings) ? std::move(created) : nullptr;
        }

        std::shared_ptr<const FfmpegApi> api;
        DecodeSupport support;
    };

    TEST_F(VideoToolboxGpu, ProbeReportsH264AndNoAv1WithFfmpeg71) {
        EXPECT_TRUE(support.h264);
        if ((api->avcodec_version() >> 16) == 61)
            EXPECT_FALSE(support.av1);
        EXPECT_EQ(hardware_decode_support(12345), support);
    }

    TEST_F(VideoToolboxGpu, DecodesPixelsTimestampsAndColourWithZeroCopyReadBack) {
        for (const auto& [width, height] : std::array<std::array<int, 2>, 2>{{{1920, 1080}, {1365, 767}}}) {
            SCOPED_TRACE(testing::Message() << width << "x" << height);
            const auto images = encode(VideoCodec::H264, width, height, 30);
            if (images.empty())
                GTEST_SKIP() << "VideoToolbox GPU unavailable: the SDK has no H264 encoder";
            auto decoding = decoder();
            ASSERT_TRUE(decoding);
            EXPECT_EQ(decoding->GetDecoderInfo().implementation_name, "VideoToolbox");
            DecodedSink sink;
            ASSERT_EQ(decoding->RegisterDecodeCompleteCallback(&sink), WEBRTC_VIDEO_CODEC_OK);
            for (const auto& image : images) {
                ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
                ASSERT_TRUE(sink.last);
                const auto& frame = *sink.last;
                EXPECT_EQ(frame.rtp_timestamp(), image.RtpTimestamp());
                EXPECT_EQ(frame.ntp_time_ms(), image.NtpTimeMs());
                EXPECT_EQ(frame.width(), width);
                EXPECT_EQ(frame.height(), height);
                EXPECT_TRUE(frame.color_space());
                const auto view = view_of(frame);
                ASSERT_TRUE(view.frame);
                EXPECT_EQ(view.frame->backend(), GpuFrameBackend::VideoToolbox);
                const auto first = read_back(view);
                const auto second = read_back(view);
                ASSERT_TRUE(first && second);
                EXPECT_EQ(first->width, view.texture_width());
                EXPECT_EQ(first->height, view.texture_height());
                EXPECT_EQ(first->format, DecodedVideoFormat::Nv12);
                if (width % 2 == 0 && height % 2 == 0)
                    EXPECT_EQ(first->y, second->y);
                expect_bands(frame);
                ASSERT_FALSE(HasFailure());
            }
            EXPECT_EQ(sink.count, static_cast<int>(images.size()));
        }
    }

    TEST_F(VideoToolboxGpu, HeldFramesKeepDecodingAndOutliveTheDecoder) {
        const auto images = encode(VideoCodec::H264, 1920, 1080, 30);
        if (images.empty())
            GTEST_SKIP() << "VideoToolbox GPU unavailable: the SDK has no H264 encoder";
        DecodedSink sink;
        sink.hold = true;
        {
            auto decoding = decoder();
            ASSERT_TRUE(decoding);
            decoding->RegisterDecodeCompleteCallback(&sink);
            for (const auto& image : images) ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
        }
        ASSERT_EQ(sink.held.size(), images.size());
        for (const auto& frame : sink.held) expect_bands(frame);
    }

    TEST_F(VideoToolboxGpu, MetalReaderSamplesBothPlanesAndReleasesAfterTheGpu) {
        @autoreleasepool {
            id<MTLDevice> device = [MTLCreateSystemDefaultDevice() autorelease];
            if (!device)
                GTEST_SKIP() << "VideoToolbox GPU unavailable: no Metal device";
            id<MTLCommandQueue> queue = [[device newCommandQueue] autorelease];
            ASSERT_TRUE(queue);
            auto reader = GpuFrameReader::create(device, queue);
            ASSERT_TRUE(reader);
            for (const auto& [width, height] : std::array<std::array<int, 2>, 2>{{{1920, 1080}, {1365, 767}}}) {
                SCOPED_TRACE(testing::Message() << width << "x" << height);
                const auto images = encode(VideoCodec::H264, width, height, 30);
                if (images.empty())
                    GTEST_SKIP() << "VideoToolbox GPU unavailable: the SDK has no H264 encoder";
                auto decoding = decoder();
                ASSERT_TRUE(decoding);
                DecodedSink sink;
                sink.hold = true;
                decoding->RegisterDecodeCompleteCallback(&sink);
                std::vector<std::unique_ptr<GpuFrameRead>> reads;
                for (const auto& image : images) {
                    ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
                    const auto view = view_of(*sink.last);
                    const auto cpu = read_back(view);
                    ASSERT_TRUE(cpu);
                    auto read = reader->read(view);
                    ASSERT_TRUE(read);
                    const auto luma = download(queue, read->textures()[0], 1);
                    const auto chroma = download(queue, read->textures()[1], 2);
                    EXPECT_GE(luma.width + 1, static_cast<size_t>(view.texture_width()));
                    EXPECT_GE(luma.height + 1, static_cast<size_t>(view.texture_height()));
                    EXPECT_EQ(chroma.width, static_cast<size_t>(view.texture_width() / 2));
                    EXPECT_EQ(chroma.height, static_cast<size_t>(view.texture_height() / 2));
                    for (const auto [x, y] : std::array<std::array<size_t, 2>, 3>{
                             {{luma.width / 2, luma.height / 8}, {luma.width / 2, luma.height * 7 / 8}, {17, 3}}})
                        EXPECT_EQ(luma.bytes[y * luma.stride + x], cpu->y[y * cpu->y_stride + x]);
                    const size_t cx = chroma.width / 2;
                    const size_t cy = chroma.height / 2;
                    EXPECT_EQ(chroma.bytes[cy * chroma.stride + cx * 2], cpu->u[cy * cpu->u_stride + cx * 2]);
                    EXPECT_EQ(chroma.bytes[cy * chroma.stride + cx * 2 + 1], cpu->u[cy * cpu->u_stride + cx * 2 + 1]);
                    EXPECT_NEAR(luma.bytes[luma.height / 8 * luma.stride + luma.width / 2],
                                top_of(sink.last->rtp_timestamp()),
                                8);
                    reads.push_back(std::move(read));
                    ASSERT_FALSE(HasFailure());
                }
                std::weak_ptr<const GpuFrame> released = view_of(sink.held.front()).frame;
                sink.held.clear();
                sink.last.reset();
                decoding.reset();
                EXPECT_FALSE(released.expired());
                reads.clear();
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                while (!released.expired() && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                EXPECT_TRUE(released.expired());
            }
        }
    }

    TEST_F(VideoToolboxGpu, EncodesScreenPixelBuffersWithoutCopies) {
        const auto encoders = platform_h264_encoders();
        if (encoders.empty())
            GTEST_SKIP() << "VideoToolbox GPU unavailable: no hardware H.264 encoder";
        constexpr int kWidth = 1280;
        constexpr int kHeight = 720;
        const auto frame_at = [](uint32_t rtp) -> webrtc::scoped_refptr<webrtc::VideoFrameBuffer> {
            CVPixelBufferRef pixels = band_buffer(kWidth, kHeight, rtp);
            if (!pixels)
                return nullptr;
            return webrtc::make_ref_counted<CvPixelFrameBuffer>(pixels,
                                                                TextureView{{0, 0, kWidth, kHeight}, kWidth, kHeight});
        };
        const auto backend = create_platform_h264_backend(encoders.front().id);
        const auto first = frame_at(kFirstRtp);
        ASSERT_TRUE(first);
        EXPECT_TRUE(backend->native_input(*first));
        EXPECT_FALSE(backend->native_input(*first->CropAndScale(0, 0, kWidth, kHeight, kWidth / 2, kHeight / 2)));
        EXPECT_FALSE(backend->native_input(*webrtc::I420Buffer::Create(kWidth, kHeight)));
        const auto opened = backend->open({VideoCodec::H264, false, kWidth, kHeight, 6'000'000, 30, {}, true});
        ASSERT_TRUE(opened) << opened.error().message;
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        ASSERT_EQ(decoding->RegisterDecodeCompleteCallback(&sink), WEBRTC_VIDEO_CODEC_OK);
        for (int index = 0; index < 30; ++index) {
            const uint32_t rtp = kFirstRtp + static_cast<uint32_t>(index) * kRtpStep;
            const auto input = index == 0 ? first : frame_at(rtp);
            ASSERT_TRUE(input);
            ASSERT_TRUE(backend->native_input(*input));
            auto encoded = backend->encode(*input, rtp, index == 0);
            ASSERT_TRUE(encoded) << encoded.error().message;
            if (index == 0)
                EXPECT_TRUE(encoded->key);
            webrtc::EncodedImage image;
            image.SetEncodedData(encoded->data);
            image._encodedWidth = kWidth;
            image._encodedHeight = kHeight;
            image.SetRtpTimestamp(rtp);
            image._frameType =
                encoded->key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
            ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_TRUE(sink.last);
            EXPECT_EQ(sink.last->rtp_timestamp(), rtp);
            EXPECT_EQ(sink.last->width(), kWidth);
            EXPECT_EQ(sink.last->height(), kHeight);
            expect_bands(*sink.last);
            ASSERT_FALSE(HasFailure());
        }
        const auto colour = sink.last->color_space();
        ASSERT_TRUE(colour);
        EXPECT_EQ(colour->primaries(), webrtc::ColorSpace::PrimaryID::kBT709);
        EXPECT_EQ(colour->transfer(), webrtc::ColorSpace::TransferID::kBT709);
        EXPECT_EQ(colour->matrix(), webrtc::ColorSpace::MatrixID::kBT709);
        EXPECT_EQ(colour->range(), webrtc::ColorSpace::RangeID::kLimited);
        backend->close();
    }
} // namespace
