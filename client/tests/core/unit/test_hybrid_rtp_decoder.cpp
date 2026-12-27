#include "media/video/codecs/hybrid_rtp.hpp"
#include "media/video/sinks.hpp"

#include "api/make_ref_counted.h"
#include "api/video/nv12_buffer.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <optional>
#include <utility>
#include <vector>

namespace {
    // Observe the actual free in this test binary. A fresh allocation can reuse the same address.
    thread_local const void* watched_pixels = nullptr;
    thread_local std::size_t scratch_size = 0;
    thread_local const void* watched_scratch = nullptr;
} // namespace

void* operator new(std::size_t size) {
    if (void* ptr = std::malloc(size ? size : 1)) {
        if (scratch_size && size >= scratch_size && size <= scratch_size + 256) {
            watched_scratch = ptr;
            scratch_size = 0;
        }
        return ptr;
    }
    throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept {
    if (ptr == watched_pixels)
        watched_pixels = nullptr;
    if (ptr == watched_scratch)
        watched_scratch = nullptr;
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept { ::operator delete(ptr); }

namespace {
    using namespace driscord::media;

    // Little-endian HTC2 RESET with one mock H.264 keyframe byte and no tiles.
    constexpr std::array<uint8_t, 37> kReset{
        'H',  'T', 'C', '2', 1, 7, 1, 6, 16, 0, 16, 0, // width, height
        1,    0,   0,   0,                             // epoch
        1,    0,   0,   0,                             // frame ID
        0,    0,   0,   0,                             // reference ID
        1,    0,   0,   0,                             // base bytes
        0,    0,   0,   0,                             // tile bytes
        0,    0,   0,   0,                             // record count
        0x65,
    };

    class TestNv12 : public webrtc::NV12Buffer {
    public:
        bool invalid_plane = false;

        explicit TestNv12(int width = 16)
            : NV12Buffer(width, 16, width + 8, width + 16) {
            InitializeData();
            for (int row = 0; row < height(); ++row) std::fill_n(MutableDataY() + row * StrideY(), width, 81);
            for (int row = 0; row < height() / 2; ++row) {
                auto* uv = MutableDataUV() + row * StrideUV();
                for (int col = 0; col < width; col += 2) {
                    uv[col] = 90;
                    uv[col + 1] = 240;
                }
            }
            MutableDataY()[0] = 16;
            MutableDataUV()[0] = MutableDataUV()[1] = 128;
        }

        const uint8_t* DataY() const override { return invalid_plane ? nullptr : NV12Buffer::DataY(); }

        webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override {
            ADD_FAILURE() << "Expected direct NV12 conversion";
            return nullptr;
        }
    };

    struct TestGpuFrame final : GpuFrame {
        webrtc::scoped_refptr<TestNv12> pixels = webrtc::make_ref_counted<TestNv12>();

        std::optional<DecodedVideoFrameView> read_back(const GpuVideoFrameView& view) const override {
            if (!pixels)
                return std::nullopt;
            return DecodedVideoFrameView::from_nv12(view,
                                                    pixels->DataY(),
                                                    pixels->DataUV(),
                                                    pixels->StrideY(),
                                                    pixels->StrideUV(),
                                                    pixels->width(),
                                                    pixels->height(),
                                                    view.frame);
        }
    };

    struct TestGpuBuffer : detail::GpuFrameBuffer {
        using GpuFrameBuffer::GpuFrameBuffer;

        webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override {
            ADD_FAILURE() << "Expected direct GPU readback";
            return nullptr;
        }
    };

    struct FakeH264 final : webrtc::VideoDecoder {
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer = webrtc::make_ref_counted<TestNv12>();
        webrtc::DecodedImageCallback* callback = nullptr;
        int calls = 0;
        bool watch_scratch = false;

        bool Configure(const Settings& settings) override { return settings.codec_type() == webrtc::kVideoCodecH264; }
        int32_t RegisterDecodeCompleteCallback(webrtc::DecodedImageCallback* sink) override {
            callback = sink;
            return WEBRTC_VIDEO_CODEC_OK;
        }
        int32_t Decode(const webrtc::EncodedImage& image, int64_t) override {
            ++calls;
            auto frame = webrtc::VideoFrame::Builder()
                             .set_video_frame_buffer(buffer)
                             .set_rtp_timestamp(image.RtpTimestamp())
                             .build();
            // Only observe the conversion, since tile references and output pixels can have the same size.
            if (watch_scratch)
                scratch_size = static_cast<size_t>(frame.width()) * frame.height() * 4;
            const auto result = callback->Decoded(frame);
            scratch_size = 0;
            return result;
        }
        int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
    };

    class HybridRtpDecoderTest
        : public testing::Test
        , public webrtc::DecodedImageCallback {
    protected:
        std::vector<webrtc::VideoFrame> frames;
        FakeH264* base = nullptr;
        std::unique_ptr<webrtc::VideoDecoder> decoder;

        void SetUp() override {
            auto inner = std::make_unique<FakeH264>();
            base = inner.get();
            decoder = rdp::createHybridRtpDecoder(std::move(inner));
            ASSERT_TRUE(decoder->Configure({}));
            ASSERT_EQ(decoder->RegisterDecodeCompleteCallback(this), WEBRTC_VIDEO_CODEC_OK);
        }

        int32_t Decoded(webrtc::VideoFrame& frame) override {
            frames.push_back(frame);
            return WEBRTC_VIDEO_CODEC_OK;
        }

        int32_t decode(const std::array<uint8_t, 37>& bytes = kReset) {
            webrtc::EncodedImage image;
            image.SetEncodedData(webrtc::EncodedImageBuffer::Create(bytes.data(), bytes.size()));
            image.SetRtpTimestamp(1234);
            return decoder->Decode(image, 0);
        }

        rdp::BgraFrameView view() const {
            rdp::BgraFrameView result;
            EXPECT_FALSE(frames.empty());
            if (!frames.empty())
                EXPECT_TRUE(rdp::getBgraFrameView(*frames.back().video_frame_buffer(), result));
            return result;
        }

        void check_pixels(uint32_t width = 16) const {
            const auto pixels = view();
            ASSERT_NE(pixels.data, nullptr);
            ASSERT_EQ(pixels.width, width);
            ASSERT_EQ(pixels.height, 16u);
            ASSERT_EQ(pixels.stride, width * 4);
            EXPECT_EQ(frames.back().rtp_timestamp(), 1234u);
            EXPECT_EQ(pixels.data[0], 0);
            EXPECT_EQ(pixels.data[1], 0);
            EXPECT_EQ(pixels.data[2], 0);
            EXPECT_EQ(pixels.data[3], 255);
            const auto* last = pixels.data + pixels.height * pixels.stride - 4;
            EXPECT_EQ(last[0], 0);
            EXPECT_NEAR(last[1], 24, 2);
            EXPECT_EQ(last[2], 255);
            EXPECT_EQ(last[3], 255);
        }
    };

    TEST_F(HybridRtpDecoderTest, DirectNv12FrameOutlivesReleaseAndDecoder) {
        ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.size(), 1u);
        ASSERT_EQ(decoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        check_pixels();
        decoder.reset();
        check_pixels();
        frames.clear();
    }

    TEST(HybridRtpEncoderTest, ScratchStaysWithinPacketLimitAcrossResizeAndIsFreedOnRelease) {
        struct Base final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame& frame, const std::vector<webrtc::VideoFrameType>*) override {
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(kReset.data() + 36, 1));
                image.SetRtpTimestamp(frame.rtp_timestamp());
                image._frameType = webrtc::VideoFrameType::kVideoFrameKey;
                callback->OnEncodedImage(image, nullptr);
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void SetRates(const RateControlParameters&) override {}
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };
        struct Sink final : webrtc::EncodedImageCallback {
            Result OnEncodedImage(const webrtc::EncodedImage&, const webrtc::CodecSpecificInfo*) override {
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override { ADD_FAILURE(); }
        } sink;
        auto encoder = rdp::createHybridRtpEncoder(std::make_unique<Base>());
        webrtc::VideoCodec codec{};
        codec.width = 384;
        codec.height = 320;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&sink);
        for (const uint32_t width : {384u, 640u}) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(width * 320 * 4);
            auto buffer = rdp::makeBgraFrameBuffer(pixels, width, 320, width * 4);
            auto frame = webrtc::VideoFrame::Builder().set_video_frame_buffer(buffer).set_rtp_timestamp(width).build();
            if (width == 640)
                scratch_size = 900 * 1024;
            const int result = encoder->Encode(frame, nullptr);
            scratch_size = 0;
            ASSERT_EQ(result, WEBRTC_VIDEO_CODEC_OK);
        }
        ASSERT_NE(watched_scratch, nullptr);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(std::exchange(watched_scratch, nullptr), nullptr);
    }

    TEST_F(HybridRtpDecoderTest, ReleaseFreesPooledPixelsBeforeReconfiguration) {
        base->watch_scratch = true;
        ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
        base->watch_scratch = false;
        ASSERT_NE(watched_scratch, nullptr);
        EXPECT_NE(watched_scratch, view().data);
        watched_pixels = view().data;
        ASSERT_NE(watched_pixels, nullptr);
        frames.clear();
        EXPECT_NE(watched_pixels, nullptr);
        EXPECT_EQ(decoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(std::exchange(watched_pixels, nullptr), nullptr);
        EXPECT_EQ(std::exchange(watched_scratch, nullptr), nullptr);

        ASSERT_TRUE(decoder->Configure({}));
        ASSERT_EQ(decoder->RegisterDecodeCompleteCallback(this), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
        check_pixels();
    }

    TEST_F(HybridRtpDecoderTest, InvalidNv12PlaneCannotRepublishThePreviousBase) {
        auto pixels = webrtc::make_ref_counted<TestNv12>();
        base->buffer = pixels;
        ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
        pixels->invalid_plane = true;
        EXPECT_EQ(decode(), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(frames.size(), 1u);
    }

    TEST_F(HybridRtpDecoderTest, GpuReadbackAndConversionFailuresNeverPublishStalePixels) {
        const auto gpu = std::make_shared<TestGpuFrame>();
        base->buffer = webrtc::make_ref_counted<TestGpuBuffer>(gpu, 16, 16);
        ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
        check_pixels();
        gpu->pixels->invalid_plane = true;
        EXPECT_EQ(decode(), WEBRTC_VIDEO_CODEC_ERROR);
        gpu->pixels = nullptr;
        EXPECT_EQ(decode(), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(frames.size(), 1u);
        EXPECT_EQ(base->calls, 3);
    }

    TEST_F(HybridRtpDecoderTest, PoolReusesOnlyTheFirstFourReturnedBuffers) {
        std::array<const uint8_t*, 5> addresses{};
        for (auto& address : addresses) {
            ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
            address = view().data;
            ASSERT_NE(address, nullptr);
            ASSERT_EQ(std::count(addresses.begin(), addresses.end(), address), 1);
        }
        ASSERT_EQ(frames.size(), addresses.size());
        while (!frames.empty()) frames.pop_back();

        // The fifth return is discarded. Check LIFO reuse before the allocator can recycle its address.
        for (size_t i = 1; i < addresses.size(); ++i) {
            ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_EQ(view().data, addresses[i]);
        }
    }

    TEST_F(HybridRtpDecoderTest, LateReturnAfterResizeCannotReplaceANewSizeBuffer) {
        ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.size(), 2u);
        frames.pop_back(); // Resize with one pooled buffer and one still in use.
        auto wider = kReset;
        wider[8] = 32;
        base->buffer = webrtc::make_ref_counted<TestNv12>(32);
        ASSERT_EQ(decode(wider), WEBRTC_VIDEO_CODEC_OK);
        check_pixels(32);
        const auto* resized = view().data;
        ASSERT_EQ(frames.size(), 2u);
        frames.pop_back();
        check_pixels();
        frames.clear();
        ASSERT_EQ(decode(wider), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(view().data, resized);
        check_pixels(32);
    }

    TEST_F(HybridRtpDecoderTest, RejectsInvalidHeadersBeforeDecodingTheBase) {
        const auto reject = [&](size_t offset, uint8_t value) {
            auto bytes = kReset;
            bytes[offset] = value;
            EXPECT_EQ(decode(bytes), WEBRTC_VIDEO_CODEC_ERR_PARAMETER) << "offset " << offset;
        };
        reject(0, 'X');
        reject(4, 2);
        reject(5, 0x87);
        reject(5, 3); // RESET with H.264 but no BASE_KEY
        reject(6, 0);
        reject(7, 5);
        reject(8, 0);
        reject(10, 0);
        reject(9, 0x20); // 8208 pixels
        reject(11, 0x20);
        reject(16, 0);
        reject(16, 2);
        reject(20, 1);
        reject(24, 2);
        reject(28, 1);
        reject(32, 1);
        EXPECT_EQ(base->calls, 0);
        EXPECT_TRUE(frames.empty());
        EXPECT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST_F(HybridRtpDecoderTest, RejectsRepeatedAndSkippedIdsWithoutAdvancingTheChain) {
        ASSERT_EQ(decode(), WEBRTC_VIDEO_CODEC_OK);
        auto delta = kReset;
        delta[5] = 2;
        delta[20] = 1;
        EXPECT_EQ(decode(delta), WEBRTC_VIDEO_CODEC_ERROR);
        delta[16] = 3;
        EXPECT_EQ(decode(delta), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(base->calls, 1);
        ASSERT_EQ(frames.size(), 1u);
        delta[16] = 2;
        EXPECT_EQ(decode(delta), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(frames.size(), 2u);
    }
} // namespace
