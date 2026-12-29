#include "media/media_config.hpp"
#include "media/video/codecs/ffmpeg_decoder.hpp"
#include "media/video/gpu/readback_buffers.hpp"
#include "media/video/sinks.hpp"

#include "api/video/encoded_image.h"
#include "api/video/nv12_buffer.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <gtest/gtest.h>

#include <array>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;

    constexpr uint8_t kLuma = 81;
    constexpr uint8_t kU = 90;
    constexpr uint8_t kV = 240;

    TEST(ReadbackBuffersTest, ReusesReleasedPixelsWithoutOverwritingRetainedFrames) {
        ReadbackBuffers pool;
        auto first = pool.acquire(64);
        auto second = pool.acquire(64);
        first[0] = 17;
        second[0] = 33;
        ASSERT_NE(first.get(), second.get());

        const auto* first_address = first.get();
        first.reset();
        auto reused = pool.acquire(64);
        EXPECT_EQ(reused.get(), first_address);
        reused[0] = 49;
        EXPECT_EQ(second[0], 33);

        auto smaller = pool.acquire(32);
        ASSERT_NE(smaller.get(), reused.get());
        ASSERT_NE(smaller.get(), second.get());
        EXPECT_EQ(reused[0], 49);
        EXPECT_EQ(second[0], 33);
        const auto* smaller_address = smaller.get();
        smaller.reset();
        reused.reset();
        second.reset();
        EXPECT_EQ(pool.acquire(32).get(), smaller_address);
    }

    struct HardwareFormat {
        AVPixelFormat format;
        const char* name;
    };

    struct FakeCodec {
        AVPixelFormat format = AV_PIX_FMT_NONE;
        const char* name = "";
        AVCodec codec{};
        AVCodecHWConfig config{};
        AVHWFramesContext output_pool{};
        AVBufferRef output_pool_reference{};
        AVHWFramesContext negotiated_pool{};
        AVBufferRef negotiated_pool_reference{};
        AVBufferRef device{};
        std::vector<AVPixelFormat> offered;
        std::optional<AVPixelFormat> negotiated;
        AVCodecContext* context = nullptr;
        int refs = 3;
        int send_result = 0;
        int receive_result = 0;
        bool fail_after_output = false;
        std::deque<int64_t> queued_pts;
        size_t delay_frames = 0;
        bool pop_back = false;
        int64_t output_pts_offset = 0;
        int packet_size = 0;
        int packet_flags = 0;
        int width = 1365;
        int height = 767;
        int frame_flags = 0;
        int decode_errors = 0;
        bool drop = false;
        int takes = 0;
        int pool_requests = 0;
        int read_backs = 0;
        int opens = 0;
        int devices = 0;
    };

    FakeCodec* fake = nullptr;

    class FakeFrame final : public GpuFrame {
    public:
        FakeFrame()
            : GpuFrame(GpuFrameBackend::ReadBackOnly) {}

        std::optional<DecodedVideoFrameView> read_back(const GpuVideoFrameView& view) const override {
            ++fake->read_backs;
            const int width = view.texture_width();
            const int height = view.texture_height();
            const size_t luma = static_cast<size_t>(width) * height;
            auto pixels = std::make_shared<std::vector<uint8_t>>(luma + luma / 2, kLuma);
            for (size_t index = luma; index < pixels->size(); index += 2) {
                (*pixels)[index] = kU;
                (*pixels)[index + 1] = kV;
            }
            return DecodedVideoFrameView{.y = pixels->data(),
                                         .u = pixels->data() + luma,
                                         .y_stride = width,
                                         .u_stride = width,
                                         .width = width,
                                         .height = height,
                                         .format = DecodedVideoFormat::Nv12,
                                         .keep_alive = pixels};
        }
    };

    std::shared_ptr<const FfmpegApi> fake_api() {
        auto api = std::make_shared<FfmpegApi>();
        api->avcodec_find_decoder_by_name = [](const char*) -> const AVCodec* { return &fake->codec; };
        api->avcodec_get_hw_config = [](const AVCodec*, int index) -> const AVCodecHWConfig* {
            return index == 0 ? &fake->config : nullptr;
        };
        api->avcodec_alloc_context3 = [](const AVCodec*) -> AVCodecContext* { return new AVCodecContext{}; };
        api->avcodec_free_context = [](AVCodecContext** context) {
            fake->queued_pts.clear();
            delete *context;
            *context = nullptr;
        };
        api->avcodec_open2 = [](AVCodecContext* context, const AVCodec*, AVDictionary**) {
            ++fake->opens;
            fake->negotiated.reset();
            fake->context = context;
            return 0;
        };
        api->avcodec_send_packet = [](AVCodecContext* context, const AVPacket* packet) {
            if (context->width && (context->width != fake->width || context->height != fake->height))
                return AVERROR(EINVAL);
            context->width = fake->width;
            context->height = fake->height;
            if (!fake->negotiated) {
                context->refs = fake->refs;
                fake->negotiated = context->get_format(context, fake->offered.data());
            }
            if (*fake->negotiated != fake->format)
                return AVERROR(EINVAL);
            if (fake->send_result < 0)
                return fake->send_result;
            fake->queued_pts.push_back(packet->pts);
            fake->packet_size = packet->size;
            fake->packet_flags = packet->flags;
            return 0;
        };
        api->avcodec_receive_frame = [](AVCodecContext*, AVFrame* frame) {
            if (fake->receive_result < 0)
                return fake->receive_result;
            if (fake->fail_after_output && fake->queued_pts.empty())
                return AVERROR(EINVAL);
            if (fake->queued_pts.size() <= fake->delay_frames)
                return AVERROR(EAGAIN);
            int64_t pts = 0;
            if (fake->pop_back) {
                pts = fake->queued_pts.back();
                fake->queued_pts.pop_back();
            } else {
                pts = fake->queued_pts.front();
                fake->queued_pts.pop_front();
            }
            frame->format = fake->format;
            frame->width = fake->width;
            frame->height = fake->height;
            frame->pts = pts + fake->output_pts_offset;
            frame->flags = fake->frame_flags;
            frame->decode_error_flags = fake->decode_errors;
            frame->hw_frames_ctx = &fake->output_pool_reference;
            frame->color_primaries = AVCOL_PRI_SMPTE170M;
            frame->color_trc = AVCOL_TRC_SMPTE170M;
            frame->colorspace = AVCOL_SPC_SMPTE170M;
            frame->color_range = AVCOL_RANGE_JPEG;
            return 0;
        };
        api->avcodec_get_hw_frames_parameters =
            [](AVCodecContext*, AVBufferRef*, AVPixelFormat format, AVBufferRef** frames) {
                ++fake->pool_requests;
                fake->negotiated_pool.format = format;
                fake->negotiated_pool.initial_pool_size = 20;
                *frames = &fake->negotiated_pool_reference;
                return 0;
            };
        api->av_hwframe_ctx_init = [](AVBufferRef*) { return 0; };
        api->av_packet_alloc = []() -> AVPacket* { return new AVPacket{}; };
        api->av_packet_free = [](AVPacket** packet) {
            delete *packet;
            *packet = nullptr;
        };
        api->av_frame_alloc = []() -> AVFrame* { return new AVFrame{}; };
        api->av_frame_free = [](AVFrame** frame) {
            delete *frame;
            *frame = nullptr;
        };
        api->av_frame_unref = [](AVFrame* frame) { *frame = AVFrame{}; };
        api->av_buffer_ref = [](const AVBufferRef* buffer) { return const_cast<AVBufferRef*>(buffer); };
        api->av_buffer_unref = [](AVBufferRef** buffer) { *buffer = nullptr; };
        return api;
    }

    class FakeFrames final : public FfmpegFrames {
    public:
        const char* name() const override { return fake->name; }
        AVBufferRef* device(const FfmpegApi&) override {
            ++fake->devices;
            return &fake->device;
        }
        AVPixelFormat format() const override { return fake->format; }
        std::shared_ptr<const GpuFrame> take(const AVFrame&) override {
            ++fake->takes;
            return fake->drop ? nullptr : std::make_shared<FakeFrame>();
        }
    };

    class Frames final : public webrtc::DecodedImageCallback {
    public:
        int32_t Decoded(webrtc::VideoFrame& frame) override {
            frames.push_back(frame);
            return WEBRTC_VIDEO_CODEC_OK;
        }
        std::vector<webrtc::VideoFrame> frames;
    };

    class FfmpegDecoderTest : public testing::TestWithParam<HardwareFormat> {
    protected:
        void SetUp() override {
            fake = &state;
            state.format = GetParam().format;
            state.name = GetParam().name;
            state.offered = {GetParam().format, AV_PIX_FMT_NV12, AV_PIX_FMT_NONE};
            state.config.pix_fmt = GetParam().format;
            state.config.methods = AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX;
            state.output_pool.sw_format = AV_PIX_FMT_NV12;
            state.output_pool_reference.data = reinterpret_cast<uint8_t*>(&state.output_pool);
            state.negotiated_pool_reference.data = reinterpret_cast<uint8_t*>(&state.negotiated_pool);
        }
        void TearDown() override {
            decoder.reset();
            fake = nullptr;
        }
        void start(VideoCodec codec = VideoCodec::Av1) {
            decoder = create_ffmpeg_decoder(fake_api(), codec, std::make_unique<FakeFrames>());
            ASSERT_TRUE(decoder);
            webrtc::VideoDecoder::Settings settings;
            settings.set_codec_type(codec == VideoCodec::Av1 ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecH264);
            ASSERT_TRUE(decoder->Configure(settings));
            ASSERT_EQ(decoder->RegisterDecodeCompleteCallback(&frames), WEBRTC_VIDEO_CODEC_OK);
        }
        int decode(bool key, std::optional<webrtc::ColorSpace> colour = std::nullopt, bool signal_size = true) {
            const std::array<uint8_t, 5> bytes{0, 0, 0, 1, 0x65};
            webrtc::EncodedImage image;
            image.SetEncodedData(webrtc::EncodedImageBuffer::Create(bytes.data(), bytes.size()));
            image._encodedWidth = signal_size ? state.width : 0;
            image._encodedHeight = signal_size ? state.height : 0;
            image._frameType = key ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
            image.SetRtpTimestamp(++rtp_timestamp);
            image.ntp_time_ms_ = 1000 + rtp_timestamp;
            image.SetColorSpace(colour);
            return decoder->Decode(image, 0);
        }

        FakeCodec state;
        std::unique_ptr<webrtc::VideoDecoder> decoder;
        Frames frames;
        uint32_t rtp_timestamp = 0;
    };

    TEST_P(FfmpegDecoderTest, DeltaBeforeKeyframeAsksForAKeyframeWithoutDecoding) {
        start();
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_TRUE(frames.frames.empty());
        EXPECT_FALSE(state.negotiated);
    }

    TEST_P(FfmpegDecoderTest, KeyframeCarriesTimestampsAndColourIntoAGpuFrame) {
        start();
        const webrtc::ColorSpace bt709(webrtc::ColorSpace::PrimaryID::kBT709,
                                       webrtc::ColorSpace::TransferID::kBT709,
                                       webrtc::ColorSpace::MatrixID::kBT709,
                                       webrtc::ColorSpace::RangeID::kLimited);
        ASSERT_EQ(decode(true, bt709), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 1u);
        EXPECT_EQ(state.packet_size, 5);
        EXPECT_EQ(state.packet_flags, AV_PKT_FLAG_KEY);
        const auto& first = frames.frames.front();
        EXPECT_EQ(first.rtp_timestamp(), rtp_timestamp);
        EXPECT_EQ(first.ntp_time_ms(), 1000 + rtp_timestamp);
        EXPECT_EQ(first.width(), 1365);
        EXPECT_EQ(first.height(), 767);
        ASSERT_TRUE(first.color_space());
        EXPECT_EQ(first.color_space()->matrix(), webrtc::ColorSpace::MatrixID::kBT709);
        ASSERT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 2u);
        const auto& second = frames.frames.back();
        EXPECT_EQ(second.rtp_timestamp(), rtp_timestamp);
        ASSERT_TRUE(second.color_space());
        EXPECT_EQ(second.color_space()->matrix(), webrtc::ColorSpace::MatrixID::kSMPTE170M);
        EXPECT_EQ(second.color_space()->range(), webrtc::ColorSpace::RangeID::kFull);
        EXPECT_EQ(decoder->GetDecoderInfo().implementation_name, std::string(GetParam().name));
        EXPECT_STREQ(decoder->ImplementationName(), GetParam().name);
        EXPECT_TRUE(decoder->GetDecoderInfo().is_hardware_accelerated);
        EXPECT_EQ(state.context->thread_count, 1);
        EXPECT_TRUE(state.context->flags & AV_CODEC_FLAG_LOW_DELAY);
        EXPECT_TRUE(state.context->hwaccel_flags & AV_HWACCEL_FLAG_IGNORE_LEVEL);
        EXPECT_FALSE(state.context->hwaccel_flags & AV_HWACCEL_FLAG_ALLOW_PROFILE_MISMATCH);
        EXPECT_EQ(state.context->hw_device_ctx, &state.device);
    }

    TEST_P(FfmpegDecoderTest, GpuFrameBufferReachesTheSinkAsAGpuViewAndReadsBackThroughItsFrame) {
        start();
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 1u);
        auto frame = frames.frames.front();
        const auto buffer = frame.video_frame_buffer();
        EXPECT_EQ(buffer->type(), webrtc::VideoFrameBuffer::Type::kNative);
        const auto* gpu = GpuFrameBuffer::from(*buffer);
        ASSERT_NE(gpu, nullptr);
        ASSERT_TRUE(gpu->frame());
        EXPECT_EQ(state.read_backs, 0);
        const auto i420 = buffer->ToI420();
        ASSERT_TRUE(i420);
        EXPECT_EQ(state.read_backs, 1);
        EXPECT_EQ(i420->width(), 1365);
        EXPECT_EQ(i420->height(), 767);
        EXPECT_EQ(i420->DataY()[766 * i420->StrideY() + 1364], kLuma);
        EXPECT_EQ(i420->DataU()[383 * i420->StrideU() + 682], kU);
        EXPECT_EQ(i420->DataV()[383 * i420->StrideV() + 682], kV);
        EXPECT_EQ(GpuFrameBuffer::from(*webrtc::NV12Buffer::Create(16, 16)), nullptr);
        frame.set_timestamp_us(4321);
        std::optional<VideoFrameView> received;
        DecodedVideoSink sink([&](VideoFrameView view) { received = std::move(view); });
        sink.OnFrame(frame);
        ASSERT_TRUE(received);
        const auto* view = std::get_if<GpuVideoFrameView>(&*received);
        ASSERT_NE(view, nullptr);
        EXPECT_EQ(view->frame, gpu->frame());
        EXPECT_EQ(view->width, 1365);
        EXPECT_EQ(view->height, 767);
        EXPECT_EQ(view->encoded_width, 1365);
        EXPECT_EQ(view->encoded_height, 767);
        EXPECT_EQ(view->texture_width(), 1366);
        EXPECT_EQ(view->texture_height(), 768);
        EXPECT_EQ(view->timestamp_us, 4321);
        EXPECT_EQ(view->color, VideoColor::Bt601Full);
    }

    TEST_P(FfmpegDecoderTest, Av1ResolutionChangesReopenHardwareWithoutLosingTheCallbackOrTimestamps) {
        start();
        for (const auto size : {std::array{640, 480}, std::array{1920, 1080}, std::array{640, 480}}) {
            state.width = size[0];
            state.height = size[1];
            ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
            const auto& frame = frames.frames.back();
            EXPECT_EQ(frame.width(), state.width);
            EXPECT_EQ(frame.height(), state.height);
            EXPECT_EQ(frame.rtp_timestamp(), rtp_timestamp);
            EXPECT_EQ(frame.ntp_time_ms(), 1000 + rtp_timestamp);
        }
        EXPECT_EQ(state.opens, 3);
        EXPECT_EQ(state.devices, 1);
        EXPECT_EQ(frames.frames.size(), 9u);
        EXPECT_TRUE(decoder->GetDecoderInfo().is_hardware_accelerated);
    }

    TEST_P(FfmpegDecoderTest, UnsignaledResizeRetriesTheKeyframeOnceOnHardware) {
        for (const auto codec : {VideoCodec::Av1, VideoCodec::H264}) {
            frames.frames.clear();
            const auto opens = state.opens;
            start(codec);
            for (const auto size : {std::array{2560, 1440}, std::array{3840, 2160}, std::array{2560, 1440}}) {
                state.width = size[0];
                state.height = size[1];
                ASSERT_EQ(decode(true, std::nullopt, false), WEBRTC_VIDEO_CODEC_OK);
                ASSERT_FALSE(frames.frames.empty());
                const auto& frame = frames.frames.back();
                EXPECT_EQ(frame.width(), size[0]);
                EXPECT_EQ(frame.height(), size[1]);
                EXPECT_EQ(frame.rtp_timestamp(), rtp_timestamp);
                EXPECT_EQ(frame.ntp_time_ms(), 1000 + rtp_timestamp);
                ASSERT_EQ(decode(false, std::nullopt, false), WEBRTC_VIDEO_CODEC_OK);
            }
            EXPECT_EQ(state.opens - opens, 3);
            EXPECT_EQ(frames.frames.size(), 6u);
            EXPECT_TRUE(decoder->GetDecoderInfo().is_hardware_accelerated);
        }
    }

    TEST_P(FfmpegDecoderTest, DeltaFailureRequestsAKeyframeAndDoesNotReplayTheDelta) {
        start(VideoCodec::H264);
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        state.send_result = AVERROR(EINVAL);
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_ERROR);
        state.send_result = 0;
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(frames.frames.size(), 1u);
        EXPECT_EQ(state.opens, 2);
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 2u);
        EXPECT_EQ(frames.frames.back().rtp_timestamp(), rtp_timestamp);
    }

    TEST_P(FfmpegDecoderTest, PersistentFailureFallsBackAfterOneReopen) {
        start();
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        state.send_result = AVERROR(EINVAL);
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(state.opens, 2);
        EXPECT_EQ(frames.frames.size(), 1u);
    }

    TEST_P(FfmpegDecoderTest, SuccessfulKeyframeDoesNotMaskRepeatedDeltaFailures) {
        start(VideoCodec::H264);
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        state.send_result = AVERROR(EINVAL);
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_ERROR);
        state.send_result = 0;
        state.delay_frames = 1;
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK); // Delivers the previous keyframe.
        state.send_result = AVERROR(EINVAL);
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(state.opens, 2);
        EXPECT_EQ(frames.frames.size(), 2u);
    }

    TEST_P(FfmpegDecoderTest, FailureWhileDrainingTheRetryDoesNotReplayAnAlreadyDeliveredFrame) {
        start();
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        state.width = 1920;
        state.height = 1080;
        state.fail_after_output = true;
        EXPECT_EQ(decode(true, std::nullopt, false), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 2u);
        EXPECT_EQ(frames.frames.back().rtp_timestamp(), rtp_timestamp);
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(frames.frames.size(), 2u);
        EXPECT_EQ(state.opens, 2);
    }

    TEST_P(FfmpegDecoderTest, DeviceLossFallsBackToSoftwareWithoutReopening) {
        start();
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        state.send_result = AVERROR(EIO);
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        state.send_result = 0;
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(state.opens, 1);
        start();
        state.receive_result = AVERROR(EIO);
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(state.opens, 2);
        EXPECT_EQ(frames.frames.size(), 1u);
    }

    TEST_P(FfmpegDecoderTest, MissingHardwareFormatFallsBackToSoftware) {
        state.offered = {AV_PIX_FMT_NV12, AV_PIX_FMT_NONE};
        start();
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(state.negotiated, AV_PIX_FMT_NONE);
        EXPECT_EQ(state.takes, 0);
    }

    TEST_P(FfmpegDecoderTest, TenBitOutputFallsBackToSoftware) {
        state.output_pool.sw_format = AV_PIX_FMT_P010;
        start();
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(state.takes, 0);
        EXPECT_TRUE(frames.frames.empty());
    }

    TEST_P(FfmpegDecoderTest, CorruptFrameIsDroppedUntilTheNextKeyframe) {
        start();
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        state.frame_flags = AV_FRAME_FLAG_CORRUPT;
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_ERROR);
        state.frame_flags = 0;
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_ERROR);
        state.decode_errors = FF_DECODE_ERROR_INVALID_BITSTREAM;
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_ERROR);
        state.decode_errors = 0;
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(frames.frames.size(), 3u);
        EXPECT_EQ(state.takes, 3);
    }

    TEST_P(FfmpegDecoderTest, FullTextureRingDropsTheFrameAndKeepsDecoding) {
        start();
        state.drop = true;
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_NO_OUTPUT);
        state.drop = false;
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 1u);
        EXPECT_EQ(frames.frames.front().rtp_timestamp(), rtp_timestamp);
    }

    TEST_P(FfmpegDecoderTest, StaleTimestampRequestsAKeyframeThenFallsBackIfItPersists) {
        start();
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        state.output_pts_offset = -1;
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_ERROR);
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(state.opens, 2);
        EXPECT_EQ(frames.frames.size(), 1u);
        EXPECT_EQ(state.takes, 1);
    }

    TEST_P(FfmpegDecoderTest, DelayedOutputRetainsMetadataWithoutSoftwareFallback) {
        start();
        state.delay_frames = 1;
        const webrtc::ColorSpace bt709(webrtc::ColorSpace::PrimaryID::kBT709,
                                       webrtc::ColorSpace::TransferID::kBT709,
                                       webrtc::ColorSpace::MatrixID::kBT709,
                                       webrtc::ColorSpace::RangeID::kLimited);
        // First packet is buffered inside FFmpeg (EAGAIN) and must not return NO_OUTPUT or lose metadata.
        EXPECT_EQ(decode(true, bt709), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(frames.frames.empty());
        const uint32_t first_rtp = rtp_timestamp;

        // Second packet pushes the first frame out while buffering the second.
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 1u);
        EXPECT_EQ(frames.frames[0].rtp_timestamp(), first_rtp);
        EXPECT_EQ(frames.frames[0].ntp_time_ms(), 1000 + first_rtp);
        ASSERT_TRUE(frames.frames[0].color_space());
        EXPECT_EQ(frames.frames[0].color_space()->matrix(), webrtc::ColorSpace::MatrixID::kBT709);
        const uint32_t second_rtp = rtp_timestamp;

        // Draining the second packet delivers the second frame with its own metadata.
        state.delay_frames = 0;
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 3u);
        EXPECT_EQ(frames.frames[1].rtp_timestamp(), second_rtp);
        EXPECT_EQ(frames.frames[1].ntp_time_ms(), 1000 + second_rtp);
        EXPECT_EQ(frames.frames[2].rtp_timestamp(), rtp_timestamp);
    }

    TEST_P(FfmpegDecoderTest, OutOfOrderOutputRemovesMatchedMetadataIndividually) {
        start();
        state.delay_frames = 1;
        state.pop_back = true;
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        const uint32_t first_rtp = rtp_timestamp;
        EXPECT_TRUE(frames.frames.empty());

        // Second packet outputs immediately (pop_back), leaving first_rtp still pending.
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
        const uint32_t second_rtp = rtp_timestamp;
        ASSERT_EQ(frames.frames.size(), 1u);
        EXPECT_EQ(frames.frames[0].rtp_timestamp(), second_rtp);

        // Now flush the earlier pending frame: its metadata must still be present.
        state.delay_frames = 0;
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
        const uint32_t third_rtp = rtp_timestamp;
        ASSERT_EQ(frames.frames.size(), 3u);
        EXPECT_EQ(frames.frames[1].rtp_timestamp(), third_rtp);
        EXPECT_EQ(frames.frames[2].rtp_timestamp(), first_rtp);
    }

    TEST_P(FfmpegDecoderTest, PendingMetadataIsBoundedWhenDecoderBuffersWithoutOutput) {
        start();
        state.delay_frames = 1000;
        for (int i = 0; i < 80; ++i) {
            EXPECT_EQ(decode(i == 0), WEBRTC_VIDEO_CODEC_OK);
        }
        EXPECT_TRUE(frames.frames.empty());
        // Keep only the newest queued frame and verify it still resolves cleanly.
        const int64_t newest_pts = state.queued_pts.back();
        state.queued_pts.clear();
        state.queued_pts.push_back(newest_pts);
        state.delay_frames = 0;
        EXPECT_EQ(decode(false), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.frames.size(), 2u);
        EXPECT_EQ(frames.frames[0].rtp_timestamp(), rtp_timestamp - 1);
        EXPECT_EQ(frames.frames[1].rtp_timestamp(), rtp_timestamp);
    }

    TEST_P(FfmpegDecoderTest, H264PoolIsFixedToReferencesPlusTheMarginOnlyForD3d11) {
        start(VideoCodec::H264);
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(state.negotiated, GetParam().format);
        EXPECT_TRUE(state.context->hwaccel_flags & AV_HWACCEL_FLAG_ALLOW_PROFILE_MISMATCH);
        if (GetParam().format != AV_PIX_FMT_D3D11) {
            EXPECT_EQ(state.pool_requests, 0);
            EXPECT_EQ(state.context->hw_frames_ctx, nullptr);
            return;
        }
        EXPECT_EQ(state.pool_requests, 1);
        EXPECT_EQ(state.negotiated_pool.initial_pool_size, state.refs + kH264DecodeSurfaceMargin);
        EXPECT_EQ(state.context->hw_frames_ctx, &state.negotiated_pool_reference);
    }

    TEST_P(FfmpegDecoderTest, Av1KeepsTheDefaultPool) {
        start(VideoCodec::Av1);
        ASSERT_EQ(decode(true), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(state.context->hw_frames_ctx, nullptr);
        EXPECT_EQ(state.pool_requests, 0);
    }

    TEST_P(FfmpegDecoderTest, ReleasedDecoderIsUninitialized) {
        start();
        ASSERT_EQ(decoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(decode(true), WEBRTC_VIDEO_CODEC_UNINITIALIZED);
    }

    TEST_P(FfmpegDecoderTest, WrongCodecOrMissingHardwareConfigIsRejected) {
        auto av1 = create_ffmpeg_decoder(fake_api(), VideoCodec::Av1, std::make_unique<FakeFrames>());
        webrtc::VideoDecoder::Settings settings;
        settings.set_codec_type(webrtc::kVideoCodecH264);
        EXPECT_FALSE(av1->Configure(settings));
        state.config.pix_fmt = AV_PIX_FMT_VULKAN;
        settings.set_codec_type(webrtc::kVideoCodecAV1);
        EXPECT_FALSE(av1->Configure(settings));
        EXPECT_EQ(create_ffmpeg_decoder(nullptr, VideoCodec::Av1, std::make_unique<FakeFrames>()), nullptr);
    }

    INSTANTIATE_TEST_SUITE_P(Formats,
                             FfmpegDecoderTest,
                             testing::Values(HardwareFormat{AV_PIX_FMT_D3D11, "D3D11VA"},
                                             HardwareFormat{AV_PIX_FMT_VAAPI, "VAAPI"},
                                             HardwareFormat{AV_PIX_FMT_CUDA, "NVDEC"},
                                             HardwareFormat{AV_PIX_FMT_VIDEOTOOLBOX, "VideoToolbox"}),
                             [](const testing::TestParamInfo<HardwareFormat>& info) {
                                 return std::string(info.param.name);
                             });
} // namespace
