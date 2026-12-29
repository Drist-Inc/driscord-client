#include "media/video/codecs/hybrid_rtp.hpp"
#include "media/video/sinks.hpp"

#include "api/make_ref_counted.h"
#include "api/video/color_space.h"
#include "api/video/nv12_buffer.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <thread>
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

    void append_u16(std::vector<uint8_t>& out, uint16_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    }

    void append_u32(std::vector<uint8_t>& out, uint32_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    }

    uint32_t read_u32(const uint8_t* p) {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }

    // Build an HTC2 AU containing an optional 1-byte mock H.264 base and an optional TC44 payload.
    std::vector<uint8_t> make_htc2_au(uint16_t width,
                                      uint16_t height,
                                      uint8_t flags,
                                      uint32_t epoch,
                                      uint32_t fid,
                                      uint32_t ref_id,
                                      bool has_base,
                                      std::span<const uint8_t> tc_payload,
                                      uint32_t record_count) {
        std::vector<uint8_t> au;
        au.reserve(36u + (has_base ? 1u : 0u) + tc_payload.size());
        au.insert(au.end(), {'H', 'T', 'C', '2', 1u, flags, static_cast<uint8_t>(has_base ? 1u : 0u), 6u});
        append_u16(au, width);
        append_u16(au, height);
        append_u32(au, epoch);
        append_u32(au, fid);
        append_u32(au, ref_id);
        append_u32(au, has_base ? 1u : 0u);
        append_u32(au, static_cast<uint32_t>(tc_payload.size()));
        append_u32(au, record_count);
        if (has_base)
            au.push_back((flags & 4u) ? 0x65u : 0x41u);
        au.insert(au.end(), tc_payload.begin(), tc_payload.end());
        return au;
    }

    // Single-tile (width <= 64, height <= 64) TC44 keyframe with 1 TC_TILE_VIDEO_RECT record.
    std::vector<uint8_t> make_single_video_tile_tc44(uint16_t width,
                                                     uint16_t height,
                                                     uint32_t frame_seq = 1,
                                                     bool keyframe = true,
                                                     uint32_t base_seq = 0) {
        std::vector<uint8_t> tc;
        tc.reserve(28);
        tc.insert(tc.end(), {'T', 'C', '4', '4', 2u, static_cast<uint8_t>(keyframe ? 1u : 0u), 0u, 0u});
        append_u16(tc, width);
        append_u16(tc, height);
        append_u32(tc, 1u);
        append_u32(tc, frame_seq);
        append_u32(tc, base_seq);
        append_u16(tc, 0u); // tid = 0
        tc.push_back(3u);   // TC_TILE_VIDEO_RECT
        tc.push_back(0u);
        return tc;
    }

    // Single-tile TC44 keyframe with 1 solid BGRA TC_TILE_UI_444 record.
    std::vector<uint8_t>
    make_single_solid_ui_tc44(uint16_t width, uint16_t height, std::array<uint8_t, 4> bgra, uint32_t frame_seq = 1) {
        std::vector<uint8_t> tc;
        tc.reserve(36);
        tc.insert(tc.end(), {'T', 'C', '4', '4', 2u, 1u, 0u, 0u}); // kFlagKeyframe
        append_u16(tc, width);
        append_u16(tc, height);
        append_u32(tc, 1u);
        append_u32(tc, frame_seq);
        append_u32(tc, 0u);
        append_u16(tc, 0u); // tid = 0
        tc.push_back(2u);   // TC_TILE_UI_444
        tc.push_back(0u);   // kSubSolid
        append_u16(tc, 4u); // raw_len
        append_u16(tc, 4u); // comp_len
        tc.insert(tc.end(), bgra.begin(), bgra.end());
        return tc;
    }

    // 128x64 (2x1 tiles) TC44 keyframe: tile 0 = VIDEO_RECT (from base), tile 1 = solid BGRA UI_444.
    std::vector<uint8_t> make_mixed_two_tile_tc44(std::array<uint8_t, 4> ui_bgra, uint32_t frame_seq = 1) {
        std::vector<uint8_t> tc;
        tc.reserve(40);
        tc.insert(tc.end(), {'T', 'C', '4', '4', 2u, 1u, 0u, 0u}); // kFlagKeyframe
        append_u16(tc, 128u);
        append_u16(tc, 64u);
        append_u32(tc, 2u);
        append_u32(tc, frame_seq);
        append_u32(tc, 0u);
        // Tile 0: VIDEO_RECT
        append_u16(tc, 0u);
        tc.push_back(3u);
        tc.push_back(0u);
        // Tile 1: UI_444 solid
        append_u16(tc, 1u);
        tc.push_back(2u);
        tc.push_back(0u);
        append_u16(tc, 4u);
        append_u16(tc, 4u);
        tc.insert(tc.end(), ui_bgra.begin(), ui_bgra.end());
        return tc;
    }

    std::vector<uint8_t> make_video_tile_reset(uint16_t width = 16, uint16_t height = 16) {
        const auto tc = make_single_video_tile_tc44(width, height, 1u, true, 0u);
        return make_htc2_au(width, height, 7u, 1u, 1u, 0u, true, tc, 1u);
    }

    class TestNv12 : public webrtc::NV12Buffer {
    public:
        bool invalid_plane = false;
        bool invalid_uv = false;
        int override_stride_y = 0;
        int override_stride_uv = 0;

        explicit TestNv12(int width = 16, int height = 16)
            : NV12Buffer(width, height, width + 8, width + 16) {
            InitializeData();
            for (int row = 0; row < this->height(); ++row) std::fill_n(MutableDataY() + row * StrideY(), width, 81);
            for (int row = 0; row < this->height() / 2; ++row) {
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
        const uint8_t* DataUV() const override { return invalid_uv ? nullptr : NV12Buffer::DataUV(); }
        int StrideY() const override { return override_stride_y > 0 ? override_stride_y : NV12Buffer::StrideY(); }
        int StrideUV() const override { return override_stride_uv > 0 ? override_stride_uv : NV12Buffer::StrideUV(); }

        webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override {
            ADD_FAILURE() << "Expected direct NV12 conversion";
            return nullptr;
        }
    };

    struct TestGpuFrame final : GpuFrame {
        webrtc::scoped_refptr<TestNv12> pixels = webrtc::make_ref_counted<TestNv12>();
        mutable std::atomic<int> read_back_calls{0};
        bool forbid_read_back = false;

        explicit TestGpuFrame(int width = 16, int height = 16)
            : pixels(webrtc::make_ref_counted<TestNv12>(width, height)) {}

        std::optional<DecodedVideoFrameView> read_back(const GpuVideoFrameView& view) const override {
            read_back_calls.fetch_add(1, std::memory_order_relaxed);
            if (forbid_read_back) {
                ADD_FAILURE() << "Unexpected GPU read_back() on zero-copy path";
                return std::nullopt;
            }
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
        struct QueuedOutput {
            uint32_t rtp_timestamp = 0;
            webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer;
        };

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer = webrtc::make_ref_counted<TestNv12>();
        std::vector<QueuedOutput> queued_outputs;
        webrtc::DecodedImageCallback* callback = nullptr;
        int calls = 0;
        bool watch_scratch = false;
        bool hardware_accelerated = false;
        int32_t decode_return = WEBRTC_VIDEO_CODEC_OK;
        std::optional<int32_t> reported_decode_ms;
        std::optional<uint8_t> reported_qp;
        std::optional<webrtc::ColorSpace> reported_color_space;
        bool check_input_padding = false;
        bool input_padding_zeroed = false;

        bool Configure(const Settings& settings) override { return settings.codec_type() == webrtc::kVideoCodecH264; }
        int32_t RegisterDecodeCompleteCallback(webrtc::DecodedImageCallback* sink) override {
            callback = sink;
            return WEBRTC_VIDEO_CODEC_OK;
        }
        int32_t Decode(const webrtc::EncodedImage& image, int64_t) override {
            ++calls;
            if (check_input_padding && image.data()) {
                input_padding_zeroed = true;
                for (size_t i = 0; i < 64u; ++i) {
                    if (image.data()[image.size() + i] != 0u) {
                        input_padding_zeroed = false;
                        break;
                    }
                }
            }
            auto emit_one = [&](uint32_t ts, const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& buf) {
                auto builder = webrtc::VideoFrame::Builder().set_video_frame_buffer(buf).set_rtp_timestamp(ts);
                if (reported_color_space)
                    builder.set_color_space(*reported_color_space);
                auto frame = builder.build();
                // Only observe the conversion, since tile references and output pixels can have the same size.
                if (watch_scratch)
                    scratch_size = static_cast<size_t>(frame.width()) * frame.height() * 4;
                callback->Decoded(frame, reported_decode_ms, reported_qp);
                scratch_size = 0;
            };
            if (!queued_outputs.empty()) {
                auto outputs = std::move(queued_outputs);
                queued_outputs.clear();
                for (const auto& item : outputs) emit_one(item.rtp_timestamp, item.buffer);
                return decode_return;
            }
            emit_one(image.RtpTimestamp(), buffer);
            return decode_return;
        }
        DecoderInfo GetDecoderInfo() const override { return {"FakeH264", hardware_accelerated}; }
        int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
    };

    class HybridRtpDecoderTest
        : public testing::Test
        , public webrtc::DecodedImageCallback {
    protected:
        std::vector<webrtc::VideoFrame> frames;
        std::optional<int32_t> last_decode_ms;
        std::optional<uint8_t> last_qp;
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
            Decoded(frame, std::nullopt, std::nullopt);
            return WEBRTC_VIDEO_CODEC_OK;
        }

        void
        Decoded(webrtc::VideoFrame& frame, std::optional<int32_t> decode_time_ms, std::optional<uint8_t> qp) override {
            frames.push_back(frame);
            last_decode_ms = decode_time_ms;
            last_qp = qp;
        }

        int32_t decode(std::span<const uint8_t> bytes = kReset, uint32_t rtp_ts = 1234) {
            webrtc::EncodedImage image;
            image.SetEncodedData(webrtc::EncodedImageBuffer::Create(bytes.data(), bytes.size()));
            image.SetRtpTimestamp(rtp_ts);
            return decoder->Decode(image, 0);
        }

        rdp::BgraFrameView view() const {
            rdp::BgraFrameView result;
            EXPECT_FALSE(frames.empty());
            if (!frames.empty())
                EXPECT_TRUE(rdp::getBgraFrameView(*frames.back().video_frame_buffer(), result));
            return result;
        }

        void check_pixels(uint32_t width = 16, uint32_t height = 16) const {
            const auto pixels = view();
            ASSERT_NE(pixels.data, nullptr);
            ASSERT_EQ(pixels.width, width);
            ASSERT_EQ(pixels.height, height);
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
        ASSERT_EQ(decode(make_video_tile_reset()), WEBRTC_VIDEO_CODEC_OK);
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
        const auto reset_with_tile = make_video_tile_reset();
        base->watch_scratch = true;
        ASSERT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_OK);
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
        ASSERT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_OK);
        check_pixels();
    }

    TEST_F(HybridRtpDecoderTest, InvalidNv12PlaneCannotRepublishThePreviousBase) {
        const auto reset_with_tile = make_video_tile_reset();
        auto pixels = webrtc::make_ref_counted<TestNv12>();
        base->buffer = pixels;
        ASSERT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_OK);
        pixels->invalid_plane = true;
        EXPECT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(frames.size(), 1u);
    }

    TEST_F(HybridRtpDecoderTest, GpuReadbackAndConversionFailuresNeverPublishStalePixels) {
        const auto reset_with_tile = make_video_tile_reset();
        const auto gpu = std::make_shared<TestGpuFrame>();
        base->buffer = webrtc::make_ref_counted<TestGpuBuffer>(gpu, 16, 16);
        gpu->pixels = webrtc::make_ref_counted<TestNv12>(32, 16); // Padded texture, 16 visible pixels.
        ASSERT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_OK);
        check_pixels();
        gpu->pixels->invalid_plane = true;
        EXPECT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_ERROR);
        gpu->pixels = webrtc::make_ref_counted<TestNv12>(8, 16);
        EXPECT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_ERROR);
        gpu->pixels = nullptr;
        EXPECT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(gpu->read_back_calls.load(), 4);
        EXPECT_EQ(frames.size(), 1u);
        EXPECT_EQ(base->calls, 4);
    }

    TEST_F(HybridRtpDecoderTest, PoolReusesOnlyTheFirstFourReturnedBuffers) {
        const auto reset_with_tile = make_video_tile_reset();
        std::array<const uint8_t*, 5> addresses{};
        for (auto& address : addresses) {
            ASSERT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_OK);
            address = view().data;
            ASSERT_NE(address, nullptr);
            ASSERT_EQ(std::count(addresses.begin(), addresses.end(), address), 1);
        }
        ASSERT_EQ(frames.size(), addresses.size());
        while (!frames.empty()) frames.pop_back();

        // The fifth return is discarded. Check LIFO reuse before the allocator can recycle its address.
        for (size_t i = 1; i < addresses.size(); ++i) {
            ASSERT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_EQ(view().data, addresses[i]);
        }
    }

    TEST_F(HybridRtpDecoderTest, LateReturnAfterResizeCannotReplaceANewSizeBuffer) {
        const auto reset_with_tile = make_video_tile_reset();
        const auto wider = make_video_tile_reset(32, 16);
        ASSERT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(decode(reset_with_tile), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.size(), 2u);
        frames.pop_back(); // Resize with one pooled buffer and one still in use.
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

    TEST_F(HybridRtpDecoderTest, ZeroCopyForwardsGpuFrameWithoutReadbackWhenTileBytesIsZero) {
        const auto gpu = std::make_shared<TestGpuFrame>();
        gpu->forbid_read_back = true;
        auto gpu_buffer = webrtc::make_ref_counted<TestGpuBuffer>(gpu, 16, 16);
        base->buffer = gpu_buffer;
        base->hardware_accelerated = true;
        base->reported_decode_ms = 2;
        base->reported_qp = 24;
        base->reported_color_space = webrtc::ColorSpace(webrtc::ColorSpace::PrimaryID::kBT709,
                                                        webrtc::ColorSpace::TransferID::kBT709,
                                                        webrtc::ColorSpace::MatrixID::kBT709,
                                                        webrtc::ColorSpace::RangeID::kFull);
        base->watch_scratch = true;

        EXPECT_TRUE(decoder->GetDecoderInfo().is_hardware_accelerated);
        EXPECT_EQ(decoder->GetDecoderInfo().implementation_name, "HybridTile444");

        ASSERT_EQ(decode(kReset, 5555), WEBRTC_VIDEO_CODEC_OK);
        base->watch_scratch = false;

        EXPECT_EQ(gpu->read_back_calls.load(), 0);
        EXPECT_EQ(watched_scratch, nullptr);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(frames.back().video_frame_buffer().get(), gpu_buffer.get());
        EXPECT_EQ(frames.back().rtp_timestamp(), 5555u);
        EXPECT_EQ(last_decode_ms, std::optional<int32_t>(2));
        EXPECT_EQ(last_qp, std::optional<uint8_t>(24));
        ASSERT_TRUE(frames.back().color_space().has_value());
        EXPECT_EQ(*frames.back().color_space(), *base->reported_color_space);
        const auto* out_gpu = detail::GpuFrameBuffer::from(*frames.back().video_frame_buffer());
        ASSERT_NE(out_gpu, nullptr);
        EXPECT_EQ(out_gpu->frame(), gpu);
    }

    TEST_F(HybridRtpDecoderTest, CompositeReadsBackBaseAndCompositesTilesWhenTileBytesIsNonZero) {
        const auto gpu = std::make_shared<TestGpuFrame>(128, 64);
        base->buffer = webrtc::make_ref_counted<TestGpuBuffer>(gpu, 128, 64);
        const std::array<uint8_t, 4> ui_bgra{0x11u, 0x22u, 0x33u, 0xFFu};
        const auto tc = make_mixed_two_tile_tc44(ui_bgra, 1u);
        const auto au = make_htc2_au(128, 64, 7u, 1u, 1u, 0u, true, tc, 2u);

        ASSERT_EQ(decode(au, 7777), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 1);
        ASSERT_EQ(frames.size(), 1u);

        const auto pixels = view();
        ASSERT_NE(pixels.data, nullptr);
        ASSERT_EQ(pixels.width, 128u);
        ASSERT_EQ(pixels.height, 64u);
        // Tile 0 (x in [0, 64)): VIDEO_RECT copied from read-back NV12 base.
        EXPECT_EQ(pixels.data[0], 0);
        EXPECT_EQ(pixels.data[1], 0);
        EXPECT_EQ(pixels.data[2], 0);
        EXPECT_EQ(pixels.data[3], 255);
        // Pixel (2, 0) is outside the neutral (0..1, 0..1) chroma block and carries Y=81, U=90, V=240.
        const auto* tile0_inner = pixels.data + 2u * 4u;
        EXPECT_EQ(tile0_inner[0], 0);
        EXPECT_NEAR(tile0_inner[1], 24, 2);
        EXPECT_EQ(tile0_inner[2], 255);
        EXPECT_EQ(tile0_inner[3], 255);
        // Tile 1 (x in [64, 128)): crisp solid UI_444.
        const auto* tile1_px = pixels.data + 64u * 4u;
        EXPECT_EQ(tile1_px[0], ui_bgra[0]);
        EXPECT_EQ(tile1_px[1], ui_bgra[1]);
        EXPECT_EQ(tile1_px[2], ui_bgra[2]);
        EXPECT_EQ(tile1_px[3], ui_bgra[3]);
    }

    TEST_F(HybridRtpDecoderTest, TransitionsCleanlyBetweenZeroCopyVideoAndTiledCompositeFrames) {
        const auto gpu = std::make_shared<TestGpuFrame>(16, 16);
        auto gpu_buffer = webrtc::make_ref_counted<TestGpuBuffer>(gpu, 16, 16);
        base->buffer = gpu_buffer;

        // Frame 1: RESET video-only (tile_bytes == 0) -> zero-copy.
        gpu->forbid_read_back = true;
        ASSERT_EQ(decode(kReset, 100), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 0);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(frames.back().video_frame_buffer().get(), gpu_buffer.get());

        // Frame 2: Delta mixed/UI with TC44 keyframe (tile_bytes > 0) -> readback + composite.
        gpu->forbid_read_back = false;
        const auto tc_video_kf = make_single_video_tile_tc44(16, 16, 1u, true, 0u);
        const auto mixed_f2 = make_htc2_au(16, 16, 2u, 1u, 2u, 1u, true, tc_video_kf, 1u);
        ASSERT_EQ(decode(mixed_f2, 200), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 1);
        ASSERT_EQ(frames.size(), 2u);
        rdp::BgraFrameView bgra{};
        ASSERT_TRUE(rdp::getBgraFrameView(*frames.back().video_frame_buffer(), bgra));
        EXPECT_EQ(bgra.width, 16u);

        // Frame 3: Delta video bypass (tile_bytes == 0) -> zero-copy again, 0 readbacks.
        gpu->forbid_read_back = true;
        const auto bypass_f3 = make_htc2_au(16, 16, 2u, 1u, 3u, 2u, true, {}, 0u);
        ASSERT_EQ(decode(bypass_f3, 300), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 1);
        ASSERT_EQ(frames.size(), 3u);
        EXPECT_EQ(frames.back().video_frame_buffer().get(), gpu_buffer.get());

        // A non-keyframe TC44 delta immediately after video bypass must fail (PLI) rather than ghost stale UI.
        gpu->forbid_read_back = false;
        const auto bad_delta_tc = make_single_video_tile_tc44(16, 16, 2u, false, 1u);
        const auto bad_f4 = make_htc2_au(16, 16, 2u, 1u, 4u, 3u, true, bad_delta_tc, 1u);
        EXPECT_EQ(decode(bad_f4, 350), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(frames.size(), 3u);

        // Frame 4: Valid TC44 keyframe exiting bypass (UI_ONLY, no base) -> crisp BGRA, 0 readbacks.
        gpu->forbid_read_back = true;
        const std::array<uint8_t, 4> ui_color{0x44u, 0x55u, 0x66u, 0xFFu};
        const auto ui_kf = make_single_solid_ui_tc44(16, 16, ui_color, 2u);
        const auto ui_f4 = make_htc2_au(16, 16, 0u, 1u, 4u, 3u, false, ui_kf, 1u);
        ASSERT_EQ(decode(ui_f4, 400), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 2); // Only frame 2 and rejected bad_f4 read back.
        ASSERT_EQ(frames.size(), 4u);
        ASSERT_TRUE(rdp::getBgraFrameView(*frames.back().video_frame_buffer(), bgra));
        EXPECT_EQ(bgra.data[0], ui_color[0]);
        EXPECT_EQ(bgra.data[1], ui_color[1]);
        EXPECT_EQ(bgra.data[2], ui_color[2]);
        EXPECT_EQ(bgra.data[3], ui_color[3]);

        // Frame 5: Back to video bypass (tile_bytes == 0) -> zero-copy.
        const auto bypass_f5 = make_htc2_au(16, 16, 2u, 1u, 5u, 4u, true, {}, 0u);
        ASSERT_EQ(decode(bypass_f5, 500), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 2);
        ASSERT_EQ(frames.size(), 5u);
        EXPECT_EQ(frames.back().video_frame_buffer().get(), gpu_buffer.get());
    }

    TEST_F(HybridRtpDecoderTest, ReleaseAndFailedDecodeDropRetainedVideoFrameBufferReferences) {
        // 1) Normal zero-copy decode must not retain the GPU frame after the sink drops it.
        std::weak_ptr<const GpuFrame> weak_gpu;
        {
            auto gpu = std::make_shared<TestGpuFrame>();
            gpu->forbid_read_back = true;
            weak_gpu = gpu;
            base->buffer = webrtc::make_ref_counted<TestGpuBuffer>(std::move(gpu), 16, 16);
            ASSERT_EQ(decode(kReset, 100), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(frames.size(), 1u);
            base->buffer = nullptr;
            EXPECT_FALSE(weak_gpu.expired());
            frames.clear();
        }
        EXPECT_TRUE(weak_gpu.expired());

        // 2) Failed base decode after callback->Decoded() must drop the captured buffer immediately.
        {
            auto gpu = std::make_shared<TestGpuFrame>();
            gpu->forbid_read_back = true;
            weak_gpu = gpu;
            base->buffer = webrtc::make_ref_counted<TestGpuBuffer>(std::move(gpu), 16, 16);
            base->decode_return = WEBRTC_VIDEO_CODEC_ERROR;
            EXPECT_EQ(decode(kReset, 200), WEBRTC_VIDEO_CODEC_ERROR);
            EXPECT_TRUE(frames.empty());
            base->buffer = nullptr;
            base->decode_return = WEBRTC_VIDEO_CODEC_OK;
        }
        EXPECT_TRUE(weak_gpu.expired());

        // 3) Dimension mismatch on zero-copy base frame must drop the captured buffer and Release() stays clean.
        {
            auto gpu = std::make_shared<TestGpuFrame>(32, 16);
            gpu->forbid_read_back = true;
            weak_gpu = gpu;
            base->buffer = webrtc::make_ref_counted<TestGpuBuffer>(std::move(gpu), 32, 16);
            EXPECT_EQ(decode(kReset, 300), WEBRTC_VIDEO_CODEC_ERROR);
            EXPECT_TRUE(frames.empty());
            base->buffer = nullptr;
            EXPECT_EQ(decoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        }
        EXPECT_TRUE(weak_gpu.expired());
    }

    TEST(HybridRtpEncoderTest, BypassVideoEmitsZeroTileBytesAndRoundTripsZeroCopyThroughDecoder) {
        struct SyncBaseEncoder final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame& frame, const std::vector<webrtc::VideoFrameType>* types) override {
                const bool key =
                    types && std::ranges::find(*types, webrtc::VideoFrameType::kVideoFrameKey) != types->end();
                const uint8_t payload = key ? 0x65u : 0x41u;
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                image.SetRtpTimestamp(frame.rtp_timestamp());
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void SetRates(const RateControlParameters&) override {}
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct CaptureSink final : webrtc::EncodedImageCallback {
            std::vector<std::vector<uint8_t>> aus;
            std::vector<uint32_t> timestamps;
            Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
                aus.emplace_back(image.data(), image.data() + image.size());
                timestamps.push_back(image.RtpTimestamp());
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override { ADD_FAILURE(); }
        } enc_sink;

        constexpr uint32_t kW = 384;
        constexpr uint32_t kH = 256; // 6x4 = 24 tiles (triggers Stage 0 early-probe bypass)

        auto encoder = rdp::createHybridRtpEncoder(std::make_unique<SyncBaseEncoder>());
        webrtc::VideoCodec codec{};
        codec.width = kW;
        codec.height = kH;
        codec.maxFramerate = 60;
        codec.startBitrate = 20000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&enc_sink);

        auto make_solid_frame = [&](uint8_t b, uint8_t g, uint8_t r, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(kW) * kH * 4u);
            for (size_t i = 0; i < pixels->size(); i += 4) {
                (*pixels)[i + 0] = b;
                (*pixels)[i + 1] = g;
                (*pixels)[i + 2] = r;
                (*pixels)[i + 3] = 255;
            }
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), kW, kH, kW * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        auto make_video_gradient_frame = [&](uint32_t phase, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(kW) * kH * 4u);
            for (uint32_t y = 0; y < kH; ++y) {
                for (uint32_t x = 0; x < kW; ++x) {
                    const size_t idx = (static_cast<size_t>(y) * kW + x) * 4u;
                    (*pixels)[idx + 0] = static_cast<uint8_t>((x * 3u + y + phase * 11u) & 0xFFu);
                    (*pixels)[idx + 1] = static_cast<uint8_t>((x * 5u + y * 2u + phase * 17u) & 0xFFu);
                    (*pixels)[idx + 2] = static_cast<uint8_t>((x * 7u + y * 3u + phase * 23u) & 0xFFu);
                    (*pixels)[idx + 3] = 255u;
                }
            }
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), kW, kH, kW * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        // Frame 1 (RESET): solid UI.
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x20, 0x30, 0x40, 1000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        // Frame 2 & 3: fullscreen moving video gradient -> triggers bypass_video.
        ASSERT_EQ(encoder->Encode(make_video_gradient_frame(1, 2000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(make_video_gradient_frame(2, 3000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        // Frame 4: back to crisp solid UI -> exits bypass with a fresh TC44 keyframe.
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x10, 0x20, 0x30, 4000), nullptr), WEBRTC_VIDEO_CODEC_OK);

        ASSERT_EQ(enc_sink.aus.size(), 4u);

        // Verify AU 0 (RESET): base + 24 tile records.
        ASSERT_GE(enc_sink.aus[0].size(), 36u);
        EXPECT_GT(read_u32(enc_sink.aus[0].data() + 24), 0u);
        EXPECT_GT(read_u32(enc_sink.aus[0].data() + 28), 0u);
        EXPECT_EQ(read_u32(enc_sink.aus[0].data() + 32), 24u);

        // Verify AU 1 and AU 2 (bypass_video): H.264 base only, tile_bytes == 0, record_count == 0.
        for (const size_t idx : {1u, 2u}) {
            ASSERT_GE(enc_sink.aus[idx].size(), 36u);
            EXPECT_NE(enc_sink.aus[idx][5] & 2u, 0u) << "AU " << idx << " must carry BASE flag";
            EXPECT_GT(read_u32(enc_sink.aus[idx].data() + 24), 0u) << "AU " << idx << " must carry base bytes";
            EXPECT_EQ(read_u32(enc_sink.aus[idx].data() + 28), 0u) << "AU " << idx << " must omit tile_bytes on bypass";
            EXPECT_EQ(read_u32(enc_sink.aus[idx].data() + 32), 0u) << "AU " << idx << " must have 0 records on bypass";
        }

        // Verify AU 3 (exiting bypass to solid UI): UI_ONLY TC44 keyframe with 24 records.
        ASSERT_GE(enc_sink.aus[3].size(), 36u);
        EXPECT_EQ(read_u32(enc_sink.aus[3].data() + 24), 0u);
        EXPECT_GT(read_u32(enc_sink.aus[3].data() + 28), 0u);
        EXPECT_EQ(read_u32(enc_sink.aus[3].data() + 32), 24u);

        // Round-trip all 4 AUs through HybridRtpDecoder backed by a GpuFrameBuffer.
        auto inner_dec = std::make_unique<FakeH264>();
        const auto gpu = std::make_shared<TestGpuFrame>(static_cast<int>(kW), static_cast<int>(kH));
        auto gpu_buffer = webrtc::make_ref_counted<TestGpuBuffer>(gpu, static_cast<int>(kW), static_cast<int>(kH));
        inner_dec->buffer = gpu_buffer;

        struct DecSink final : webrtc::DecodedImageCallback {
            std::vector<webrtc::VideoFrame> frames;
            int32_t Decoded(webrtc::VideoFrame& frame) override {
                frames.push_back(frame);
                return WEBRTC_VIDEO_CODEC_OK;
            }
        } dec_sink;

        auto decoder = rdp::createHybridRtpDecoder(std::move(inner_dec));
        ASSERT_TRUE(decoder->Configure({}));
        ASSERT_EQ(decoder->RegisterDecodeCompleteCallback(&dec_sink), WEBRTC_VIDEO_CODEC_OK);

        auto decode_au = [&](size_t idx) {
            webrtc::EncodedImage img;
            img.SetEncodedData(webrtc::EncodedImageBuffer::Create(enc_sink.aus[idx].data(), enc_sink.aus[idx].size()));
            img.SetRtpTimestamp(enc_sink.timestamps[idx]);
            return decoder->Decode(img, 0);
        };

        ASSERT_EQ(decode_au(0), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 1);

        gpu->forbid_read_back = true;
        ASSERT_EQ(decode_au(1), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(decode_au(2), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 1);
        ASSERT_EQ(dec_sink.frames.size(), 3u);
        EXPECT_EQ(dec_sink.frames[1].video_frame_buffer().get(), gpu_buffer.get());
        EXPECT_EQ(dec_sink.frames[2].video_frame_buffer().get(), gpu_buffer.get());

        ASSERT_EQ(decode_au(3), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(gpu->read_back_calls.load(), 1);
        ASSERT_EQ(dec_sink.frames.size(), 4u);
        rdp::BgraFrameView ui_view{};
        ASSERT_TRUE(rdp::getBgraFrameView(*dec_sink.frames[3].video_frame_buffer(), ui_view));
        EXPECT_EQ(ui_view.data[0], 0x10u);
        EXPECT_EQ(ui_view.data[1], 0x20u);
        EXPECT_EQ(ui_view.data[2], 0x30u);
        EXPECT_EQ(ui_view.data[3], 0xFFu);

        EXPECT_EQ(decoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST_F(HybridRtpDecoderTest, RejectsStaleAndAmbiguousBaseDecoderOutputs) {
        const auto stale_gpu = std::make_shared<TestGpuFrame>();
        stale_gpu->forbid_read_back = true;
        auto stale_buf = webrtc::make_ref_counted<TestGpuBuffer>(stale_gpu, 16, 16);

        const auto match_gpu = std::make_shared<TestGpuFrame>();
        match_gpu->forbid_read_back = true;
        auto match_buf = webrtc::make_ref_counted<TestGpuBuffer>(match_gpu, 16, 16);

        // (a) Delayed output with stale RTP timestamp is rejected on zero-copy path.
        base->queued_outputs = {{999u, stale_buf}};
        EXPECT_EQ(decode(kReset, 1234u), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_TRUE(frames.empty());
        EXPECT_EQ(stale_gpu->read_back_calls.load(), 0);

        // (b) Delayed stale output followed by matching output in the same Decode() succeeds with the match.
        base->queued_outputs = {{999u, stale_buf}, {1234u, match_buf}};
        ASSERT_EQ(decode(kReset, 1234u), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(frames.back().video_frame_buffer().get(), match_buf.get());
        EXPECT_EQ(frames.back().rtp_timestamp(), 1234u);
        EXPECT_EQ(stale_gpu->read_back_calls.load(), 0);
        EXPECT_EQ(match_gpu->read_back_calls.load(), 0);

        // (c) Duplicate callbacks matching the same RTP timestamp are rejected as ambiguous and leak nothing.
        std::weak_ptr<const GpuFrame> weak_dup;
        {
            auto dup_gpu = std::make_shared<TestGpuFrame>();
            dup_gpu->forbid_read_back = true;
            weak_dup = dup_gpu;
            auto dup_buf = webrtc::make_ref_counted<TestGpuBuffer>(std::move(dup_gpu), 16, 16);
            base->queued_outputs = {{2000u, dup_buf}, {2000u, dup_buf}};
            const auto delta = make_htc2_au(16, 16, 2u, 1u, 2u, 1u, true, {}, 0u);
            EXPECT_EQ(decode(delta, 2000u), WEBRTC_VIDEO_CODEC_ERROR);
            EXPECT_EQ(frames.size(), 1u);
        }
        EXPECT_TRUE(weak_dup.expired());

        // (d) Stale output on tiled composite path is ignored without performing GPU read_back().
        const auto tiled_reset = make_video_tile_reset();
        base->queued_outputs = {{888u, stale_buf}};
        EXPECT_EQ(decode(tiled_reset, 3000u), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(stale_gpu->read_back_calls.load(), 0);
        EXPECT_EQ(frames.size(), 1u);
    }

    TEST_F(HybridRtpDecoderTest, ZeroCopyRejectsInvalidPlanePointersAndStrides) {
        auto nv12 = webrtc::make_ref_counted<TestNv12>();
        base->buffer = nv12;
        ASSERT_EQ(decode(kReset, 100u), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(frames.back().video_frame_buffer().get(), nv12.get());

        nv12->invalid_plane = true;
        EXPECT_EQ(decode(kReset, 101u), WEBRTC_VIDEO_CODEC_ERROR);
        nv12->invalid_plane = false;

        nv12->invalid_uv = true;
        EXPECT_EQ(decode(kReset, 102u), WEBRTC_VIDEO_CODEC_ERROR);
        nv12->invalid_uv = false;

        nv12->override_stride_y = 8;
        EXPECT_EQ(decode(kReset, 103u), WEBRTC_VIDEO_CODEC_ERROR);
        nv12->override_stride_y = 0;

        nv12->override_stride_uv = 8;
        EXPECT_EQ(decode(kReset, 104u), WEBRTC_VIDEO_CODEC_ERROR);
        nv12->override_stride_uv = 0;

        base->buffer = webrtc::make_ref_counted<TestGpuBuffer>(nullptr, 16, 16);
        EXPECT_EQ(decode(kReset, 105u), WEBRTC_VIDEO_CODEC_ERROR);

        EXPECT_EQ(frames.size(), 1u);
    }

    TEST_F(HybridRtpDecoderTest, ZeroCopyResizeReleasesObsoleteScratchAndPoolBuffers) {
        const auto reset_with_tile = make_video_tile_reset(16, 16);
        base->watch_scratch = true;
        ASSERT_EQ(decode(reset_with_tile, 100u), WEBRTC_VIDEO_CODEC_OK);
        base->watch_scratch = false;
        ASSERT_NE(watched_scratch, nullptr);
        watched_pixels = view().data;
        ASSERT_NE(watched_pixels, nullptr);
        frames.clear();
        // Both scratch and pooled 16x16 BGRA buffer are currently retained by the decoder.
        EXPECT_NE(watched_scratch, nullptr);
        EXPECT_NE(watched_pixels, nullptr);

        // Resize to 32x16 zero-copy video RESET: obsolete 16x16 scratch and pool buffers must be freed immediately.
        const auto gpu32 = std::make_shared<TestGpuFrame>(32, 16);
        gpu32->forbid_read_back = true;
        auto gpu32_buf = webrtc::make_ref_counted<TestGpuBuffer>(gpu32, 32, 16);
        base->buffer = gpu32_buf;
        auto wider_zero_copy = kReset;
        wider_zero_copy[8] = 32;
        ASSERT_EQ(decode(wider_zero_copy, 200u), WEBRTC_VIDEO_CODEC_OK);

        EXPECT_EQ(gpu32->read_back_calls.load(), 0);
        ASSERT_EQ(frames.size(), 1u);
        EXPECT_EQ(frames.back().video_frame_buffer().get(), gpu32_buf.get());
        EXPECT_EQ(std::exchange(watched_scratch, nullptr), nullptr);
        EXPECT_EQ(std::exchange(watched_pixels, nullptr), nullptr);
    }

    TEST(HybridRtpEncoderTest, DroppedMixedFrameFlushesDependentQueuedFramesAndForcesReset) {
        struct ManualBaseEncoder final : webrtc::VideoEncoder {
            struct Submitted {
                uint32_t rtp_timestamp = 0;
                bool key = false;
            };
            webrtc::EncodedImageCallback* callback = nullptr;
            std::vector<Submitted> submitted;

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame& frame, const std::vector<webrtc::VideoFrameType>* types) override {
                const bool key =
                    types && std::ranges::find(*types, webrtc::VideoFrameType::kVideoFrameKey) != types->end();
                submitted.push_back({frame.rtp_timestamp(), key});
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void complete(uint32_t rtp_ts, bool key) {
                const uint8_t payload = key ? 0x65u : 0x41u;
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                image.SetRtpTimestamp(rtp_ts);
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
            }
            void drop(uint32_t rtp_ts) { callback->OnFrameDropped(rtp_ts, 0, true); }
            void SetRates(const RateControlParameters&) override {}
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct CaptureSink final : webrtc::EncodedImageCallback {
            std::vector<std::vector<uint8_t>> aus;
            std::vector<uint32_t> timestamps;
            std::vector<uint32_t> dropped;
            Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
                aus.emplace_back(image.data(), image.data() + image.size());
                timestamps.push_back(image.RtpTimestamp());
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t rtp_timestamp, int, bool) override { dropped.push_back(rtp_timestamp); }
        } enc_sink;

        constexpr uint32_t kW = 384;
        constexpr uint32_t kH = 256;

        auto inner = std::make_unique<ManualBaseEncoder>();
        auto* base_enc = inner.get();
        auto encoder = rdp::createHybridRtpEncoder(std::move(inner));
        webrtc::VideoCodec codec{};
        codec.width = kW;
        codec.height = kH;
        codec.maxFramerate = 60;
        codec.startBitrate = 20000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&enc_sink);

        auto make_solid_frame = [&](uint8_t b, uint8_t g, uint8_t r, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(kW) * kH * 4u);
            for (size_t i = 0; i < pixels->size(); i += 4) {
                (*pixels)[i + 0] = b;
                (*pixels)[i + 1] = g;
                (*pixels)[i + 2] = r;
                (*pixels)[i + 3] = 255u;
            }
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), kW, kH, kW * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        // Half video gradient (triggers MIXED with VIDEO_RECT + UI_444) so tc_enc advances state before base completes.
        auto make_mixed_frame = [&](uint32_t phase, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(kW) * kH * 4u);
            for (uint32_t y = 0; y < kH; ++y) {
                for (uint32_t x = 0; x < kW; ++x) {
                    const size_t idx = (static_cast<size_t>(y) * kW + x) * 4u;
                    if (x < kW / 2u) {
                        (*pixels)[idx + 0] = static_cast<uint8_t>((x * 3u + y + phase * 11u) & 0xFFu);
                        (*pixels)[idx + 1] = static_cast<uint8_t>((x * 5u + y * 2u + phase * 17u) & 0xFFu);
                        (*pixels)[idx + 2] = static_cast<uint8_t>((x * 7u + y * 3u + phase * 23u) & 0xFFu);
                        (*pixels)[idx + 3] = 255u;
                    } else {
                        (*pixels)[idx + 0] = 0x50u;
                        (*pixels)[idx + 1] = 0x60u;
                        (*pixels)[idx + 2] = 0x70u;
                        (*pixels)[idx + 3] = 255u;
                    }
                }
            }
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), kW, kH, kW * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        // Frame 1 (RESET): submit and complete cleanly.
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x10, 0x20, 0x30, 1000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(base_enc->submitted.size(), 1u);
        base_enc->complete(1000u, true);
        ASSERT_EQ(enc_sink.aus.size(), 1u);
        EXPECT_NE(enc_sink.aus[0][5] & 1u, 0u); // kHtcFlagReset

        // Frame 2 (MIXED): stays in-flight inside base_enc.
        ASSERT_EQ(encoder->Encode(make_mixed_frame(1u, 2000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(base_enc->submitted.size(), 2u);
        EXPECT_EQ(base_enc->submitted.back().rtp_timestamp, 2000u);

        // Frame 3 (BGRA UI delta): queued in pending_frames behind in-flight Frame 2.
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x11, 0x22, 0x33, 3000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(enc_sink.aus.size(), 1u);

        // Base encoder drops Frame 2: dependent Frame 3 must also be flushed, never emitted as a broken delta.
        base_enc->drop(2000u);
        EXPECT_EQ(enc_sink.aus.size(), 1u);
        ASSERT_EQ(enc_sink.dropped.size(), 2u);
        EXPECT_EQ(enc_sink.dropped[0], 2000u);
        EXPECT_EQ(enc_sink.dropped[1], 3000u);

        // Frame 4: must emit a clean RESET keyframe (new epoch, fid=1, ref=0, BASE_KEY) after the drop.
        ASSERT_EQ(encoder->Encode(make_solid_frame(0xAA, 0xBB, 0xCC, 4000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(base_enc->submitted.size(), 3u);
        EXPECT_EQ(base_enc->submitted.back().rtp_timestamp, 4000u);
        EXPECT_TRUE(base_enc->submitted.back().key);
        base_enc->complete(4000u, true);

        ASSERT_EQ(enc_sink.aus.size(), 2u);
        const auto& reset_au = enc_sink.aus[1];
        ASSERT_GE(reset_au.size(), 36u);
        EXPECT_EQ(reset_au[5], 7u); // RESET | BASE | BASE_KEY
        EXPECT_EQ(read_u32(reset_au.data() + 16), 1u);
        EXPECT_EQ(read_u32(reset_au.data() + 20), 0u);
        EXPECT_GT(read_u32(reset_au.data() + 24), 0u);
        EXPECT_GT(read_u32(reset_au.data() + 28), 0u);
        EXPECT_EQ(read_u32(reset_au.data() + 32), 24u);

        // Verify the recovery RESET decodes cleanly in HybridRtpDecoder.
        auto inner_dec = std::make_unique<FakeH264>();
        inner_dec->buffer = webrtc::make_ref_counted<TestNv12>(static_cast<int>(kW), static_cast<int>(kH));
        struct DecSink final : webrtc::DecodedImageCallback {
            std::vector<webrtc::VideoFrame> frames;
            int32_t Decoded(webrtc::VideoFrame& frame) override {
                frames.push_back(frame);
                return WEBRTC_VIDEO_CODEC_OK;
            }
        } dec_sink;
        auto decoder = rdp::createHybridRtpDecoder(std::move(inner_dec));
        ASSERT_TRUE(decoder->Configure({}));
        ASSERT_EQ(decoder->RegisterDecodeCompleteCallback(&dec_sink), WEBRTC_VIDEO_CODEC_OK);

        for (const size_t idx : {0u, 1u}) {
            webrtc::EncodedImage img;
            img.SetEncodedData(webrtc::EncodedImageBuffer::Create(enc_sink.aus[idx].data(), enc_sink.aus[idx].size()));
            img.SetRtpTimestamp(enc_sink.timestamps[idx]);
            ASSERT_EQ(decoder->Decode(img, 0), WEBRTC_VIDEO_CODEC_OK);
        }
        ASSERT_EQ(dec_sink.frames.size(), 2u);
        rdp::BgraFrameView recovered{};
        ASSERT_TRUE(rdp::getBgraFrameView(*dec_sink.frames.back().video_frame_buffer(), recovered));
        EXPECT_EQ(recovered.data[0], 0xAAu);
        EXPECT_EQ(recovered.data[1], 0xBBu);
        EXPECT_EQ(recovered.data[2], 0xCCu);
        EXPECT_EQ(recovered.data[3], 0xFFu);

        EXPECT_EQ(decoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST_F(HybridRtpDecoderTest, CompositeSelectsYuvMatrixFromFrameColorSpace) {
        const auto reset_with_tile = make_video_tile_reset();

        // Limited BT.709: Y=16, UV=128 -> RGB(0, 0, 0); Y=81, U=90, V=240 -> G ~ 24.
        base->reported_color_space = webrtc::ColorSpace(webrtc::ColorSpace::PrimaryID::kBT709,
                                                        webrtc::ColorSpace::TransferID::kBT709,
                                                        webrtc::ColorSpace::MatrixID::kBT709,
                                                        webrtc::ColorSpace::RangeID::kLimited);
        ASSERT_EQ(decode(reset_with_tile, 100u), WEBRTC_VIDEO_CODEC_OK);
        {
            const auto pixels = view();
            EXPECT_EQ(pixels.data[0], 0);
            EXPECT_EQ(pixels.data[1], 0);
            EXPECT_EQ(pixels.data[2], 0);
            EXPECT_NEAR(pixels.data[2u * 4u + 1u], 24, 2);
        }

        // Full-range BT.709: Y=16, UV=128 -> RGB(16, 16, 16) instead of crushed black.
        base->reported_color_space = webrtc::ColorSpace(webrtc::ColorSpace::PrimaryID::kBT709,
                                                        webrtc::ColorSpace::TransferID::kBT709,
                                                        webrtc::ColorSpace::MatrixID::kBT709,
                                                        webrtc::ColorSpace::RangeID::kFull);
        ASSERT_EQ(decode(reset_with_tile, 200u), WEBRTC_VIDEO_CODEC_OK);
        {
            const auto pixels = view();
            EXPECT_NEAR(pixels.data[0], 16, 1);
            EXPECT_NEAR(pixels.data[1], 16, 1);
            EXPECT_NEAR(pixels.data[2], 16, 1);
        }

        // Limited BT.601 (SMPTE170M): Y=81, U=90, V=240 -> G ~ 0 (distinct from BT.709 G ~ 24).
        base->reported_color_space = webrtc::ColorSpace(webrtc::ColorSpace::PrimaryID::kSMPTE170M,
                                                        webrtc::ColorSpace::TransferID::kSMPTE170M,
                                                        webrtc::ColorSpace::MatrixID::kSMPTE170M,
                                                        webrtc::ColorSpace::RangeID::kLimited);
        ASSERT_EQ(decode(reset_with_tile, 300u), WEBRTC_VIDEO_CODEC_OK);
        {
            const auto pixels = view();
            EXPECT_EQ(pixels.data[0], 0);
            EXPECT_NEAR(pixels.data[2u * 4u + 1u], 0, 2);
            EXPECT_NEAR(pixels.data[2u * 4u + 2u], 254, 2);
        }
    }

    TEST(HybridRtpEncoderTest, RejectedOutputAndEmptyBaseFlushDependentQueuedFrames) {
        struct ManualBaseEncoder final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            int encodes = 0;
            bool last_key = false;

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame&, const std::vector<webrtc::VideoFrameType>* types) override {
                ++encodes;
                last_key = types && std::ranges::find(*types, webrtc::VideoFrameType::kVideoFrameKey) != types->end();
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void complete(uint32_t rtp_ts, bool key, size_t payload_bytes = 1) {
                std::vector<uint8_t> payload(payload_bytes, key ? 0x65u : 0x41u);
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(payload.data(), payload.size()));
                image.SetRtpTimestamp(rtp_ts);
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
            }
            void SetRates(const RateControlParameters&) override {}
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct ControllableSink final : webrtc::EncodedImageCallback {
            std::vector<std::vector<uint8_t>> aus;
            std::vector<uint32_t> dropped;
            bool reject_next = false;

            Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
                if (reject_next) {
                    reject_next = false;
                    return Result(Result::ERROR_SEND_FAILED);
                }
                aus.emplace_back(image.data(), image.data() + image.size());
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t rtp_timestamp, int, bool) override { dropped.push_back(rtp_timestamp); }
        } enc_sink;

        constexpr uint32_t kW = 384;
        constexpr uint32_t kH = 256;

        auto inner = std::make_unique<ManualBaseEncoder>();
        auto* base_enc = inner.get();
        auto encoder = rdp::createHybridRtpEncoder(std::move(inner));
        webrtc::VideoCodec codec{};
        codec.width = kW;
        codec.height = kH;
        codec.maxFramerate = 60;
        codec.startBitrate = 20000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&enc_sink);

        auto make_solid_frame = [&](uint8_t b, uint8_t g, uint8_t r, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(kW) * kH * 4u);
            for (size_t i = 0; i < pixels->size(); i += 4) {
                (*pixels)[i + 0] = b;
                (*pixels)[i + 1] = g;
                (*pixels)[i + 2] = r;
                (*pixels)[i + 3] = 255u;
            }
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), kW, kH, kW * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        auto make_mixed_frame = [&](uint32_t phase, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(kW) * kH * 4u);
            for (uint32_t y = 0; y < kH; ++y) {
                for (uint32_t x = 0; x < kW; ++x) {
                    const size_t idx = (static_cast<size_t>(y) * kW + x) * 4u;
                    if (x < kW / 2u) {
                        (*pixels)[idx + 0] = static_cast<uint8_t>((x * 3u + y + phase * 11u) & 0xFFu);
                        (*pixels)[idx + 1] = static_cast<uint8_t>((x * 5u + y * 2u + phase * 17u) & 0xFFu);
                        (*pixels)[idx + 2] = static_cast<uint8_t>((x * 7u + y * 3u + phase * 23u) & 0xFFu);
                        (*pixels)[idx + 3] = 255u;
                    } else {
                        (*pixels)[idx + 0] = 0x50u;
                        (*pixels)[idx + 1] = 0x60u;
                        (*pixels)[idx + 2] = 0x70u;
                        (*pixels)[idx + 3] = 255u;
                    }
                }
            }
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), kW, kH, kW * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        // Initial RESET completes cleanly.
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x10, 0x20, 0x30, 1000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        base_enc->complete(1000u, true);
        ASSERT_EQ(enc_sink.aus.size(), 1u);

        // (a) Empty base output (0 bytes) with a dependent queued delta frame: must drop both and force RESET.
        ASSERT_EQ(encoder->Encode(make_mixed_frame(1u, 2000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x11, 0x22, 0x33, 3000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        base_enc->complete(2000u, false, 0u);
        EXPECT_EQ(enc_sink.aus.size(), 1u);
        ASSERT_EQ(enc_sink.dropped.size(), 2u);
        EXPECT_EQ(enc_sink.dropped[0], 2000u);
        EXPECT_EQ(enc_sink.dropped[1], 3000u);

        // Recovery RESET completes cleanly.
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x40, 0x50, 0x60, 4000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(base_enc->last_key);
        base_enc->complete(4000u, true);
        ASSERT_EQ(enc_sink.aus.size(), 2u);
        EXPECT_EQ(enc_sink.aus[1][5], 7u);

        // (b) Rejected sink->OnEncodedImage() with a dependent queued delta frame: must flush dependent and force RESET.
        ASSERT_EQ(encoder->Encode(make_mixed_frame(2u, 5000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x70, 0x80, 0x90, 6000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        enc_sink.reject_next = true;
        base_enc->complete(5000u, false);
        EXPECT_EQ(enc_sink.aus.size(), 2u);
        ASSERT_EQ(enc_sink.dropped.size(), 3u);
        EXPECT_EQ(enc_sink.dropped[2], 6000u);

        // Next frame must recover with a RESET keyframe.
        ASSERT_EQ(encoder->Encode(make_solid_frame(0xAA, 0xBB, 0xCC, 7000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(base_enc->last_key);
        base_enc->complete(7000u, true);
        ASSERT_EQ(enc_sink.aus.size(), 3u);
        EXPECT_EQ(enc_sink.aus[2][5], 7u);

        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST_F(HybridRtpDecoderTest, BaseDecoderReceivesSixtyFourByteZeroPadding) {
        base->check_input_padding = true;
        ASSERT_EQ(decode(kReset, 100u), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(base->input_padding_zeroed);
    }

    TEST_F(HybridRtpDecoderTest, FailedBaseDecodeWithUiTilesReturnsErrorWithoutAdvancingChain) {
        ASSERT_EQ(decode(kReset, 100u), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.size(), 1u);

        // Delta AU carrying both BASE flag and a pure UI_444 TC44 tile payload: base failure must fail Decode()
        // and must NOT fall through to tc_decode_frame() or advance last_fid.
        const auto ui_tc = make_single_solid_ui_tc44(16, 16, {0x10u, 0x20u, 0x30u, 0xFFu}, 1u);
        const auto mixed_delta = make_htc2_au(16, 16, 2u, 1u, 2u, 1u, true, ui_tc, 1u);
        base->decode_return = WEBRTC_VIDEO_CODEC_ERROR;
        EXPECT_EQ(decode(mixed_delta, 200u), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(frames.size(), 1u);

        // Because the failed AU did not advance last_fid, a valid fid=2/ref=1 delta still decodes cleanly.
        base->decode_return = WEBRTC_VIDEO_CODEC_OK;
        const auto valid_delta = make_htc2_au(16, 16, 2u, 1u, 2u, 1u, true, {}, 0u);
        ASSERT_EQ(decode(valid_delta, 300u), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(frames.size(), 2u);
    }

    TEST(HybridRtpEncoderTest, ReentrantSetRatesInsideOnEncodedImageDoesNotDeadlock) {
        struct SyncBaseEncoder final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            int set_rates_calls = 0;

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame& frame, const std::vector<webrtc::VideoFrameType>* types) override {
                const bool key =
                    types && std::ranges::find(*types, webrtc::VideoFrameType::kVideoFrameKey) != types->end();
                const uint8_t payload = key ? 0x65u : 0x41u;
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                image.SetRtpTimestamp(frame.rtp_timestamp());
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void SetRates(const RateControlParameters&) override { ++set_rates_calls; }
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct ReentrantSink final : webrtc::EncodedImageCallback {
            webrtc::VideoEncoder* encoder = nullptr;
            int emitted = 0;

            Result OnEncodedImage(const webrtc::EncodedImage&, const webrtc::CodecSpecificInfo*) override {
                ++emitted;
                webrtc::VideoEncoder::RateControlParameters params;
                params.bitrate.SetBitrate(0, 0, 8'000'000);
                params.framerate_fps = 60.0;
                encoder->SetRates(params);
                encoder->RegisterEncodeCompleteCallback(this);
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override { ADD_FAILURE(); }
        } enc_sink;

        auto inner = std::make_unique<SyncBaseEncoder>();
        auto* base_enc = inner.get();
        auto encoder = rdp::createHybridRtpEncoder(std::move(inner));
        enc_sink.encoder = encoder.get();
        webrtc::VideoCodec codec{};
        codec.width = 128;
        codec.height = 128;
        codec.maxFramerate = 60;
        codec.startBitrate = 8000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&enc_sink);

        auto make_solid_frame = [](uint8_t v, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(128u * 128u * 4u, v);
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), 128u, 128u, 128u * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        // Frame 1 (RESET via SyncBaseEncoder -> OnEncodedImage -> reentrant SetRates).
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x10u, 1000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        // Frame 2 (UI_ONLY immediate emit inside Encode -> reentrant SetRates).
        ASSERT_EQ(encoder->Encode(make_solid_frame(0x20u, 2000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(enc_sink.emitted, 2);
        EXPECT_EQ(base_enc->set_rates_calls, 2);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(HybridRtpEncoderTest, RegisterCallbackNullWaitsForInFlightAsyncDeliveryAndReleaseWithSetRatesDoesNotDeadlock) {
        struct AsyncBaseEncoder final : webrtc::VideoEncoder {
            std::mutex mtx;
            webrtc::EncodedImageCallback* callback = nullptr;
            std::thread worker;
            bool in_flight = false;

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                std::thread to_join;
                {
                    std::lock_guard lock(mtx);
                    callback = cb;
                    if (!cb && worker.joinable())
                        to_join = std::move(worker);
                }
                if (to_join.joinable())
                    to_join.join();
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame& frame, const std::vector<webrtc::VideoFrameType>* types) override {
                const bool key =
                    types && std::ranges::find(*types, webrtc::VideoFrameType::kVideoFrameKey) != types->end();
                const uint32_t ts = frame.rtp_timestamp();
                std::lock_guard lock(mtx);
                if (worker.joinable())
                    worker.join();
                in_flight = true;
                worker = std::thread([this, ts, key] {
                    webrtc::EncodedImageCallback* cb = nullptr;
                    {
                        std::lock_guard l(mtx);
                        cb = callback;
                    }
                    if (cb) {
                        const uint8_t payload = key ? 0x65u : 0x41u;
                        webrtc::EncodedImage image;
                        image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                        image.SetRtpTimestamp(ts);
                        image._frameType =
                            key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                        cb->OnEncodedImage(image, nullptr);
                    }
                });
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void SetRates(const RateControlParameters&) override {}
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override {
                std::thread to_join;
                {
                    std::lock_guard lock(mtx);
                    if (worker.joinable())
                        to_join = std::move(worker);
                }
                if (to_join.joinable())
                    to_join.join();
                return WEBRTC_VIDEO_CODEC_OK;
            }
        };

        struct GatedSink final : webrtc::EncodedImageCallback {
            webrtc::VideoEncoder* encoder = nullptr;
            std::promise<void> entered;
            std::promise<void> proceed;
            std::shared_future<void> gate{proceed.get_future()};
            std::atomic<bool> call_set_rates{false};
            std::atomic<bool> finished{false};

            Result OnEncodedImage(const webrtc::EncodedImage&, const webrtc::CodecSpecificInfo*) override {
                entered.set_value();
                gate.wait();
                if (call_set_rates.load()) {
                    webrtc::VideoEncoder::RateControlParameters params;
                    params.bitrate.SetBitrate(0, 0, 5'000'000);
                    params.framerate_fps = 60.0;
                    encoder->SetRates(params);
                }
                finished.store(true);
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override {}
        };

        // 1) RegisterEncodeCompleteCallback(nullptr) must wait until an in-flight async delivery finishes.
        {
            auto encoder = rdp::createHybridRtpEncoder(std::make_unique<AsyncBaseEncoder>());
            GatedSink sink;
            sink.encoder = encoder.get();
            webrtc::VideoCodec codec{};
            codec.width = 128;
            codec.height = 128;
            codec.maxFramerate = 60;
            codec.startBitrate = 8000;
            ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                      WEBRTC_VIDEO_CODEC_OK);
            encoder->RegisterEncodeCompleteCallback(&sink);

            auto pixels = std::make_shared<std::vector<uint8_t>>(128u * 128u * 4u, 0x10u);
            auto frame = webrtc::VideoFrame::Builder()
                             .set_video_frame_buffer(rdp::makeBgraFrameBuffer(pixels, 128u, 128u, 128u * 4u))
                             .set_rtp_timestamp(1000u)
                             .build();
            ASSERT_EQ(encoder->Encode(frame, nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(sink.entered.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);

            std::atomic<bool> unregister_done{false};
            std::thread unreg([&] {
                encoder->RegisterEncodeCompleteCallback(nullptr);
                unregister_done.store(true);
            });
            // Unregister cannot complete before the in-flight delivery exits.
            std::this_thread::yield();
            EXPECT_FALSE(sink.finished.load());
            sink.proceed.set_value();
            unreg.join();
            EXPECT_TRUE(sink.finished.load());
            EXPECT_TRUE(unregister_done.load());
            EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        }

        // 2) Concurrent Release() while async callback invokes SetRates() must complete without deadlock.
        {
            auto encoder = rdp::createHybridRtpEncoder(std::make_unique<AsyncBaseEncoder>());
            GatedSink sink;
            sink.encoder = encoder.get();
            sink.call_set_rates.store(true);
            webrtc::VideoCodec codec{};
            codec.width = 128;
            codec.height = 128;
            codec.maxFramerate = 60;
            codec.startBitrate = 8000;
            ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                      WEBRTC_VIDEO_CODEC_OK);
            encoder->RegisterEncodeCompleteCallback(&sink);

            auto pixels = std::make_shared<std::vector<uint8_t>>(128u * 128u * 4u, 0x20u);
            auto frame = webrtc::VideoFrame::Builder()
                             .set_video_frame_buffer(rdp::makeBgraFrameBuffer(pixels, 128u, 128u, 128u * 4u))
                             .set_rtp_timestamp(2000u)
                             .build();
            ASSERT_EQ(encoder->Encode(frame, nullptr), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(sink.entered.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);

            std::thread releaser([&] { EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK); });
            sink.proceed.set_value();
            releaser.join();
            EXPECT_TRUE(sink.finished.load());
        }
    }

    TEST(HybridRtpEncoderTest, AsyncBaseCallbackRejectionSerializesBeforeNextUiFrameAndForcesReset) {
        struct ManualAsyncBase final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            std::atomic<int> encodes{0};
            std::atomic<bool> last_key{false};

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame&, const std::vector<webrtc::VideoFrameType>* types) override {
                encodes.fetch_add(1);
                last_key.store(types &&
                               std::ranges::find(*types, webrtc::VideoFrameType::kVideoFrameKey) != types->end());
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void complete(uint32_t ts, bool key) {
                const uint8_t payload = key ? 0x65u : 0x41u;
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                image.SetRtpTimestamp(ts);
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
            }
            void SetRates(const RateControlParameters&) override {}
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct OrderedSink final : webrtc::EncodedImageCallback {
            std::mutex mtx;
            std::vector<uint32_t> order;
            std::promise<void> first_entered;
            std::promise<void> first_proceed;
            std::shared_future<void> first_gate{first_proceed.get_future()};
            bool reject_first = true;

            Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
                {
                    std::lock_guard lock(mtx);
                    order.push_back(image.RtpTimestamp());
                }
                if (reject_first) {
                    reject_first = false;
                    first_entered.set_value();
                    first_gate.wait();
                    return Result(Result::ERROR_SEND_FAILED);
                }
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override {}
        } sink;

        auto inner = std::make_unique<ManualAsyncBase>();
        auto* base_enc = inner.get();
        auto encoder = rdp::createHybridRtpEncoder(std::move(inner));
        webrtc::VideoCodec codec{};
        codec.width = 128;
        codec.height = 128;
        codec.maxFramerate = 60;
        codec.startBitrate = 8000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&sink);

        auto make_solid = [](uint8_t v, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(128u * 128u * 4u, v);
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), 128u, 128u, 128u * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        // Frame 1 (RESET) submitted; async thread delivers it and blocks inside sink->OnEncodedImage.
        ASSERT_EQ(encoder->Encode(make_solid(0x10u, 1000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        std::thread async_deliver([&] { base_enc->complete(1000u, true); });
        ASSERT_EQ(sink.first_entered.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);

        // Concurrent UI frame 2 must wait for frame 1's rejection instead of overtaking as a broken delta.
        std::thread encode_second(
            [&] { EXPECT_EQ(encoder->Encode(make_solid(0x20u, 2000u), nullptr), WEBRTC_VIDEO_CODEC_OK); });
        sink.first_proceed.set_value();
        async_deliver.join();
        encode_second.join();

        // Because frame 1 was rejected, frame 2 must have been submitted to base_enc as a fresh RESET keyframe.
        EXPECT_EQ(base_enc->encodes.load(), 2);
        EXPECT_TRUE(base_enc->last_key.load());
        base_enc->complete(2000u, true);
        {
            std::lock_guard lock(sink.mtx);
            ASSERT_EQ(sink.order.size(), 2u);
            EXPECT_EQ(sink.order[0], 1000u);
            EXPECT_EQ(sink.order[1], 2000u);
        }
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(HybridRtpEncoderTest, CallbackReplacementDuringMultiFrameBatchForcesResetOnNextFrame) {
        struct ManualBase final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            int encodes = 0;
            bool last_key = false;

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame&, const std::vector<webrtc::VideoFrameType>* types) override {
                ++encodes;
                last_key = types && std::ranges::find(*types, webrtc::VideoFrameType::kVideoFrameKey) != types->end();
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void complete(uint32_t ts, bool key) {
                const uint8_t payload = key ? 0x65u : 0x41u;
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                image.SetRtpTimestamp(ts);
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
            }
            void SetRates(const RateControlParameters&) override {}
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct CaptureSink final : webrtc::EncodedImageCallback {
            std::vector<std::vector<uint8_t>> aus;
            Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
                aus.emplace_back(image.data(), image.data() + image.size());
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override {}
        } sink2;

        struct SwappingSink final : webrtc::EncodedImageCallback {
            webrtc::VideoEncoder* encoder = nullptr;
            webrtc::EncodedImageCallback* next_sink = nullptr;
            int received = 0;
            Result OnEncodedImage(const webrtc::EncodedImage&, const webrtc::CodecSpecificInfo*) override {
                ++received;
                // Re-registering sink mid-batch discards frame 2 from this batch and must invalidate references.
                encoder->RegisterEncodeCompleteCallback(next_sink);
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override {}
        } sink1;

        auto inner = std::make_unique<ManualBase>();
        auto* base_enc = inner.get();
        auto encoder = rdp::createHybridRtpEncoder(std::move(inner));
        sink1.encoder = encoder.get();
        sink1.next_sink = &sink2;
        webrtc::VideoCodec codec{};
        codec.width = 128;
        codec.height = 128;
        codec.maxFramerate = 60;
        codec.startBitrate = 8000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&sink1);

        auto make_solid = [](uint8_t v, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(128u * 128u * 4u, v);
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), 128u, 128u, 128u * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        // Frame 1 (RESET in-flight) + Frame 2 (UI delta queued behind Frame 1 -> single 2-AU drain batch).
        ASSERT_EQ(encoder->Encode(make_solid(0x10u, 1000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(make_solid(0x20u, 2000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        base_enc->complete(1000u, true);
        EXPECT_EQ(sink1.received, 1);
        EXPECT_TRUE(sink2.aus.empty());

        // Frame 3 must NOT emit a delta referencing discarded Frame 2; it must force a fresh RESET/IDR.
        ASSERT_EQ(encoder->Encode(make_solid(0x30u, 3000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(base_enc->encodes, 2);
        EXPECT_TRUE(base_enc->last_key);
        base_enc->complete(3000u, true);
        ASSERT_EQ(sink2.aus.size(), 1u);
        ASSERT_GE(sink2.aus[0].size(), 36u);
        EXPECT_NE(sink2.aus[0][5] & 1u, 0u); // kHtcFlagReset
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(HybridRtpEncoderTest, CrossThreadSetRatesNeedsReopenWithReentrantCallbackDoesNotDeadlock) {
        struct ReopeningBase final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            std::mutex mtx;
            std::vector<uint32_t> applied_bps;
            std::promise<void> reopen_entered;
            std::promise<void> delivery_done;
            std::shared_future<void> delivery_done_fut{delivery_done.get_future()};
            bool block_first_set_rates = true;

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame&, const std::vector<webrtc::VideoFrameType>*) override {
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void complete(uint32_t ts, bool key) {
                const uint8_t payload = key ? 0x65u : 0x41u;
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                image.SetRtpTimestamp(ts);
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
                delivery_done.set_value();
            }
            void SetRates(const RateControlParameters& params) override {
                {
                    std::lock_guard lock(mtx);
                    applied_bps.push_back(params.bitrate.get_sum_bps());
                }
                if (block_first_set_rates) {
                    block_first_set_rates = false;
                    // Simulates HardwareEncoder::close() waiting for async delivery thread to finish.
                    reopen_entered.set_value();
                    delivery_done_fut.wait();
                }
            }
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct ReentrantRatesSink final : webrtc::EncodedImageCallback {
            webrtc::VideoEncoder* encoder = nullptr;
            std::promise<void> callback_entered;
            std::shared_future<void> reopen_entered;

            Result OnEncodedImage(const webrtc::EncodedImage&, const webrtc::CodecSpecificInfo*) override {
                callback_entered.set_value();
                // Wait until Thread A is inside base_enc->SetRates() holding base_enc_mtx, then reenter SetRates().
                reopen_entered.wait();
                webrtc::VideoEncoder::RateControlParameters deferred;
                deferred.bitrate.SetBitrate(0, 0, 10'000'000);
                deferred.framerate_fps = 60.0;
                encoder->SetRates(deferred);
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override {}
        } sink;

        auto inner = std::make_unique<ReopeningBase>();
        auto* base_enc = inner.get();
        auto encoder = rdp::createHybridRtpEncoder(std::move(inner));
        sink.encoder = encoder.get();
        sink.reopen_entered = base_enc->reopen_entered.get_future().share();
        webrtc::VideoCodec codec{};
        codec.width = 128;
        codec.height = 128;
        codec.maxFramerate = 60;
        codec.startBitrate = 8000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&sink);

        auto pixels = std::make_shared<std::vector<uint8_t>>(128u * 128u * 4u, 0x10u);
        auto frame = webrtc::VideoFrame::Builder()
                         .set_video_frame_buffer(rdp::makeBgraFrameBuffer(pixels, 128u, 128u, 128u * 4u))
                         .set_rtp_timestamp(1000u)
                         .build();
        ASSERT_EQ(encoder->Encode(frame, nullptr), WEBRTC_VIDEO_CODEC_OK);

        // Thread B delivers Frame 1 asynchronously.
        std::thread async_cb([&] { base_enc->complete(1000u, true); });
        ASSERT_EQ(sink.callback_entered.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);

        // Thread A calls SetRates(4 Mbps) -> enters NeedsReopen waiting for Thread B -> Thread B reenters
        // SetRates(10 Mbps) -> defers without blocking on base_enc_mtx -> Thread A drains deferred 10 Mbps!
        webrtc::VideoEncoder::RateControlParameters initial;
        initial.bitrate.SetBitrate(0, 0, 4'000'000);
        initial.framerate_fps = 60.0;
        encoder->SetRates(initial);
        async_cb.join();

        {
            std::lock_guard lock(base_enc->mtx);
            ASSERT_EQ(base_enc->applied_bps.size(), 2u);
            // BGRA headroom reserves 60% for H.264 base: 4 Mbps -> 2.4 Mbps, 10 Mbps -> 6.0 Mbps.
            EXPECT_EQ(base_enc->applied_bps[0], 2'400'000u);
            EXPECT_EQ(base_enc->applied_bps[1], 6'000'000u);
        }
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(HybridRtpEncoderTest, NullSinkDuringAsyncBaseCompletionInvalidatesReferenceChain) {
        struct ManualBase final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            int encodes = 0;
            bool last_key = false;

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame&, const std::vector<webrtc::VideoFrameType>* types) override {
                ++encodes;
                last_key = types && std::ranges::find(*types, webrtc::VideoFrameType::kVideoFrameKey) != types->end();
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void complete(uint32_t ts, bool key) {
                const uint8_t payload = key ? 0x65u : 0x41u;
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                image.SetRtpTimestamp(ts);
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
            }
            void SetRates(const RateControlParameters&) override {}
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct CaptureSink final : webrtc::EncodedImageCallback {
            std::vector<std::vector<uint8_t>> aus;
            Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo*) override {
                aus.emplace_back(image.data(), image.data() + image.size());
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override {}
        } sink;

        auto inner = std::make_unique<ManualBase>();
        auto* base_enc = inner.get();
        auto encoder = rdp::createHybridRtpEncoder(std::move(inner));
        webrtc::VideoCodec codec{};
        codec.width = 128;
        codec.height = 128;
        codec.maxFramerate = 60;
        codec.startBitrate = 8000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&sink);

        auto make_solid = [](uint8_t v, uint32_t ts) {
            auto pixels = std::make_shared<std::vector<uint8_t>>(128u * 128u * 4u, v);
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(rdp::makeBgraFrameBuffer(std::move(pixels), 128u, 128u, 128u * 4u))
                .set_rtp_timestamp(ts)
                .build();
        };

        // Submit async RESET frame 1, unregister sink, then complete base encode while sink is null.
        ASSERT_EQ(encoder->Encode(make_solid(0x10u, 1000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(nullptr);
        base_enc->complete(1000u, true);
        EXPECT_TRUE(sink.aus.empty());

        // Re-register sink and encode frame 2: must force a fresh RESET/IDR rather than a delta.
        encoder->RegisterEncodeCompleteCallback(&sink);
        ASSERT_EQ(encoder->Encode(make_solid(0x20u, 2000u), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(base_enc->encodes, 2);
        EXPECT_TRUE(base_enc->last_key);
        base_enc->complete(2000u, true);
        ASSERT_EQ(sink.aus.size(), 1u);
        ASSERT_GE(sink.aus[0].size(), 36u);
        EXPECT_NE(sink.aus[0][5] & 1u, 0u); // kHtcFlagReset
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(HybridRtpEncoderTest, StaleSetRatesCannotOverwriteNewerCallbackRate) {
        struct GatedBase final : webrtc::VideoEncoder {
            webrtc::EncodedImageCallback* callback = nullptr;
            std::mutex mtx;
            std::vector<uint32_t> applied_bps;
            std::promise<void> first_set_rates_entered;
            std::promise<void> release_first_set_rates;
            std::shared_future<void> release_first_fut{release_first_set_rates.get_future()};
            bool block_first = true;

            int InitEncode(const webrtc::VideoCodec*, const Settings&) override { return WEBRTC_VIDEO_CODEC_OK; }
            int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* cb) override {
                callback = cb;
                return WEBRTC_VIDEO_CODEC_OK;
            }
            int32_t Encode(const webrtc::VideoFrame&, const std::vector<webrtc::VideoFrameType>*) override {
                return WEBRTC_VIDEO_CODEC_OK;
            }
            void complete(uint32_t ts, bool key) {
                const uint8_t payload = key ? 0x65u : 0x41u;
                webrtc::EncodedImage image;
                image.SetEncodedData(webrtc::EncodedImageBuffer::Create(&payload, 1));
                image.SetRtpTimestamp(ts);
                image._frameType =
                    key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
                callback->OnEncodedImage(image, nullptr);
            }
            void SetRates(const RateControlParameters& params) override {
                {
                    std::lock_guard lock(mtx);
                    applied_bps.push_back(params.bitrate.get_sum_bps());
                }
                if (block_first) {
                    block_first = false;
                    first_set_rates_entered.set_value();
                    release_first_fut.wait();
                }
            }
            EncoderInfo GetEncoderInfo() const override { return {}; }
            int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
        };

        struct CallbackRatesSink final : webrtc::EncodedImageCallback {
            webrtc::VideoEncoder* encoder = nullptr;
            std::promise<void> newer_rate_queued;

            Result OnEncodedImage(const webrtc::EncodedImage&, const webrtc::CodecSpecificInfo*) override {
                webrtc::VideoEncoder::RateControlParameters newer;
                newer.bitrate.SetBitrate(0, 0, 10'000'000);
                newer.framerate_fps = 60.0;
                encoder->SetRates(newer);
                newer_rate_queued.set_value();
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override {}
        } sink;

        auto inner = std::make_unique<GatedBase>();
        auto* base_enc = inner.get();
        std::promise<void> stale_queued;
        std::promise<void> allow_stale_to_acquire_base;
        auto allow_stale_fut = allow_stale_to_acquire_base.get_future().share();
        std::atomic<bool> release_first_sent{false};
        std::atomic<bool> allow_stale_sent{false};
        std::thread holder;
        std::thread stale_thread;
        std::thread callback_thread;
        auto encoder = rdp::detail::createHybridRtpEncoderForTest(std::move(inner), [&](uint32_t bps) {
            if (bps == 4'000'000u) {
                // Deterministic pause right after stale_thread writes 4 Mbps to pending_rates and unlocks state_mtx.
                stale_queued.set_value();
                allow_stale_fut.wait();
            }
        });
        struct ThreadCleanup {
            std::promise<void>& release_first;
            std::atomic<bool>& release_first_sent;
            std::promise<void>& allow_stale;
            std::atomic<bool>& allow_stale_sent;
            std::thread& holder;
            std::thread& stale;
            std::thread& callback;
            ~ThreadCleanup() {
                if (!release_first_sent.exchange(true))
                    release_first.set_value();
                if (!allow_stale_sent.exchange(true))
                    allow_stale.set_value();
                if (holder.joinable())
                    holder.join();
                if (stale.joinable())
                    stale.join();
                if (callback.joinable())
                    callback.join();
            }
        } cleanup{base_enc->release_first_set_rates,
                  release_first_sent,
                  allow_stale_to_acquire_base,
                  allow_stale_sent,
                  holder,
                  stale_thread,
                  callback_thread};
        sink.encoder = encoder.get();
        webrtc::VideoCodec codec{};
        codec.width = 128;
        codec.height = 128;
        codec.maxFramerate = 60;
        codec.startBitrate = 8000;
        ASSERT_EQ(encoder->InitEncode(&codec, {webrtc::VideoEncoder::Capabilities(false), 1, 1200}),
                  WEBRTC_VIDEO_CODEC_OK);
        encoder->RegisterEncodeCompleteCallback(&sink);

        auto pixels = std::make_shared<std::vector<uint8_t>>(128u * 128u * 4u, 0x10u);
        auto frame = webrtc::VideoFrame::Builder()
                         .set_video_frame_buffer(rdp::makeBgraFrameBuffer(pixels, 128u, 128u, 128u * 4u))
                         .set_rtp_timestamp(1000u)
                         .build();
        ASSERT_EQ(encoder->Encode(frame, nullptr), WEBRTC_VIDEO_CODEC_OK);

        // Hold base_enc_mtx in Thread 1 with an initial 2 Mbps update.
        holder = std::thread([&] {
            webrtc::VideoEncoder::RateControlParameters first;
            first.bitrate.SetBitrate(0, 0, 2'000'000);
            first.framerate_fps = 60.0;
            encoder->SetRates(first);
        });
        ASSERT_EQ(base_enc->first_set_rates_entered.get_future().wait_for(std::chrono::seconds(3)),
                  std::future_status::ready);

        // Stale Thread A writes 4 Mbps to pending_rates, unlocks state_mtx, and pauses before acquiring base_enc_mtx.
        stale_thread = std::thread([&] {
            webrtc::VideoEncoder::RateControlParameters stale;
            stale.bitrate.SetBitrate(0, 0, 4'000'000);
            stale.framerate_fps = 60.0;
            encoder->SetRates(stale);
        });
        ASSERT_EQ(stale_queued.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);

        // Async delivery callback Thread B then overwrites pending_rates with a newer 10 Mbps update.
        callback_thread = std::thread([&] { base_enc->complete(1000u, true); });
        ASSERT_EQ(sink.newer_rate_queued.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);

        // Unblock Thread 1 so it flushes the newer 10 Mbps (6 Mbps base), then let stale Thread A acquire base_enc_mtx.
        if (!release_first_sent.exchange(true))
            base_enc->release_first_set_rates.set_value();
        holder.join();
        callback_thread.join();
        if (!allow_stale_sent.exchange(true))
            allow_stale_to_acquire_base.set_value();
        stale_thread.join();

        {
            std::lock_guard lock(base_enc->mtx);
            ASSERT_EQ(base_enc->applied_bps.size(), 2u);
            EXPECT_EQ(base_enc->applied_bps[0], 1'200'000u); // 2 Mbps * 0.6
            EXPECT_EQ(base_enc->applied_bps[1], 6'000'000u); // 10 Mbps * 0.6
        }
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }
} // namespace
