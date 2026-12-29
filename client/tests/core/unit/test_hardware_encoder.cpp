#include "media/media_config.hpp"
#include "media/video/codecs/hardware_encoder.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/codecs/hwvideo_bridge.hpp"
#include "media/video/codecs/nvenc_api.hpp"
#include "wait_helpers.hpp"

#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "api/video/render_resolution.h"
#include "api/video_codecs/h264_profile_level_id.h"
#include "modules/video_coding/codecs/h264/include/h264.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <future>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace {
    using namespace driscord::media::detail;
    using driscord::media::VideoCodec;

    struct Driver {
        std::vector<EncoderSettings> opened;
        std::vector<bool> keys;
        std::vector<bool> i420_inputs;
        struct ObservedI420 {
            const uint8_t* y_ptr = nullptr;
            uint8_t y = 0;
            uint8_t u = 0;
            uint8_t v = 0;
        };
        std::vector<ObservedI420> observed_i420;
        std::vector<std::pair<uint32_t, double>> rates;
        bool fail_open = false;
        bool fail_encode = false;
        bool device_lost = true;
        bool native = false;
        bool accepts_nv12 = false;
        const webrtc::NV12BufferInterface* last_nv12 = nullptr;
        RateChange rate_change = RateChange::Applied;
        std::chrono::milliseconds encode_delay{0};
        std::mutex mutex;
        std::condition_variable changed;
        bool hang = false;
        bool unblock = false;
        int created = 0;
        std::atomic<int> destroyed{0};
        int closed = 0;
        int resources_released = 0;
        std::thread::id encoded_on;
        std::thread::id closed_on;
        std::shared_future<void> close_gate;
        std::promise<void> closing;
        std::shared_future<void> destroy_gate;
        std::promise<void> destroying;
        bool asynchronous = false;
        EncodedOutput output;
        std::vector<std::pair<uint32_t, EncodedFrame>> submitted;
    };

    class Backend final : public EncoderBackend {
    public:
        explicit Backend(std::shared_ptr<Driver> driver)
            : driver_(std::move(driver)) {
            ++driver_->created;
        }
        ~Backend() override {
            close();
            if (driver_->destroy_gate.valid()) {
                driver_->destroying.set_value();
                driver_->destroy_gate.wait();
            }
            ++driver_->destroyed;
        }
        bool native_input(const webrtc::VideoFrameBuffer&) const override { return driver_->native; }
        bool accepts_nv12_input() const override { return driver_->accepts_nv12; }
        bool deliver_later(EncodedOutput output) override {
            if (!driver_->asynchronous)
                return false;
            driver_->output = std::move(output);
            return true;
        }
        std::expected<void, EncoderFault> open(const EncoderSettings& settings) override {
            driver_->opened.push_back(settings);
            // A failed open still leaves something for close() to release.
            open_ = true;
            if (driver_->fail_open)
                return std::unexpected(EncoderFault{"driver initialization failed", driver_->device_lost});
            return {};
        }
        std::expected<EncodedFrame, EncoderFault>
        encode(const webrtc::VideoFrameBuffer& buffer, uint32_t rtp_timestamp, bool key) override {
            EXPECT_EQ(buffer.width(), driver_->opened.back().width);
            EXPECT_EQ(buffer.height(), driver_->opened.back().height);
            std::this_thread::sleep_for(driver_->encode_delay);
            {
                std::unique_lock lock(driver_->mutex);
                driver_->encoded_on = std::this_thread::get_id();
                if (driver_->hang)
                    driver_->changed.wait(lock, [&] { return driver_->unblock; });
            }
            if (driver_->fail_encode)
                return std::unexpected(EncoderFault{"device removed", driver_->device_lost});
            driver_->keys.push_back(key);
            driver_->last_nv12 = buffer.type() == webrtc::VideoFrameBuffer::Type::kNV12 ? buffer.GetNV12() : nullptr;
            const auto* i420 = buffer.GetI420();
            driver_->i420_inputs.push_back(i420 != nullptr);
            if (i420 && i420->DataY() && i420->DataU() && i420->DataV()) {
                driver_->observed_i420.push_back({i420->DataY(), i420->DataY()[0], i420->DataU()[0], i420->DataV()[0]});
            }
            const uint8_t bytes[]{0, 0, 0, 1, static_cast<uint8_t>(key ? 0x65 : 0x41), 0x88, 0x84};
            EncodedFrame encoded{webrtc::EncodedImageBuffer::Create(bytes, sizeof(bytes)), key};
            if (driver_->asynchronous) {
                driver_->submitted.emplace_back(rtp_timestamp, std::move(encoded));
                return EncodedFrame{nullptr, false};
            }
            return encoded;
        }
        std::expected<RateChange, EncoderFault> set_rates(uint32_t bitrate, double fps) override {
            driver_->rates.emplace_back(bitrate, fps);
            return driver_->rate_change;
        }
        void close() override {
            std::unique_lock lock(driver_->mutex);
            if (open_) {
                if (driver_->close_gate.valid()) {
                    driver_->closing.set_value();
                    auto gate = driver_->close_gate;
                    lock.unlock();
                    gate.wait();
                    lock.lock();
                }
                ++driver_->closed;
                driver_->closed_on = std::this_thread::get_id();
                open_ = false;
                driver_->changed.notify_all();
            }
        }
        void release_resources() override {
            ++driver_->resources_released;
            close();
        }
        std::string name() const override { return "Test GPU / H.264"; }
        bool trusted_rate_control() const override { return true; }

    private:
        std::shared_ptr<Driver> driver_;
        bool open_ = false;
    };

    class Frames final : public webrtc::EncodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo* info) override {
            images.push_back(image);
            EXPECT_EQ(info->codecType, webrtc::kVideoCodecH264);
            EXPECT_EQ(info->codecSpecific.H264.idr_frame, image._frameType == webrtc::VideoFrameType::kVideoFrameKey);
            return Result(Result::OK);
        }
        void OnFrameDropped(uint32_t rtp_timestamp, int, bool) override {
            if (!drops_expected)
                ADD_FAILURE() << "Unexpected dropped frame";
            dropped.push_back(rtp_timestamp);
        }
        std::vector<webrtc::EncodedImage> images;
        std::vector<uint32_t> dropped;
        bool drops_expected = false;
    };

    class Callback final : public webrtc::EncodedImageCallback {
    public:
        Result OnEncodedImage(const webrtc::EncodedImage&, const webrtc::CodecSpecificInfo*) override {
            if (encoded)
                encoded();
            return Result(Result::OK);
        }
        void OnFrameDropped(uint32_t, int, bool) override {
            if (dropped)
                dropped();
        }
        std::function<void()> encoded;
        std::function<void()> dropped;
    };

    class HardwareEncoderTest : public testing::Test {
    protected:
        const webrtc::VideoEncoder::Settings encoder_settings{webrtc::VideoEncoder::Capabilities(false), 2, 1200};
        std::shared_ptr<Driver> driver = std::make_shared<Driver>();
        std::shared_ptr<HardwareEncoding> hardware = std::make_shared<HardwareEncoding>(
            []() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return std::unexpected("no GPU needed"); },
            true);
        Frames frames;
        std::function<void()> cleanup_sample;
        std::unique_ptr<webrtc::VideoEncoder> encoder;
        webrtc::VideoCodec codec{};
        void SetUp() override { setup_encoder(RateControlFps::Observed); }
        void setup_encoder(RateControlFps rate_fps) {
            const auto format = webrtc::CreateH264Format(webrtc::H264Profile::kProfileConstrainedBaseline,
                                                         webrtc::H264Level::kLevel3_1,
                                                         "1");
            encoder = create_hardware_encoder(
                format,
                hardware,
                [state = driver] { return std::make_shared<Backend>(state); },
                rate_fps,
                [this](std::chrono::seconds delay, std::function<void()> sample) {
                    EXPECT_EQ(delay, std::chrono::seconds(10));
                    cleanup_sample = std::move(sample);
                });
            encoder->RegisterEncodeCompleteCallback(&frames);
            codec.codecType = webrtc::kVideoCodecH264;
            codec.width = 640;
            codec.height = 360;
            codec.maxFramerate = 30;
            codec.startBitrate = 4000;
            codec.maxBitrate = 6000;
            codec.mode = webrtc::VideoCodecMode::kScreensharing;
        }
        void TearDown() override {
            {
                std::scoped_lock lock(driver->mutex);
                driver->unblock = true;
            }
            driver->changed.notify_all();
            encoder.reset();
        }
        webrtc::VideoFrame frame(int width = 640, int height = 360, uint32_t timestamp = 1234) {
            return webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(webrtc::I420Buffer::Create(width, height))
                .set_rtp_timestamp(timestamp)
                .set_timestamp_us(5000)
                .set_rotation(webrtc::kVideoRotation_90)
                .build();
        }
        void rates(uint32_t bitrate, double fps = 30) {
            webrtc::VideoBitrateAllocation allocation;
            allocation.SetBitrate(0, 0, bitrate);
            encoder->SetRates({allocation, fps});
        }
        void start() {
            ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
            ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        }
    };

    TEST_F(HardwareEncoderTest, DriverDestructionTimesOutWithoutReleasingItsOperationGuard) {
        start();
        std::promise<void> release;
        driver->destroy_gate = release.get_future().share();
        auto destroying = driver->destroying.get_future();
        auto teardown = std::async(std::launch::async, [&] { encoder.reset(); });
        EXPECT_EQ(destroying.wait_for(std::chrono::seconds(2)), std::future_status::ready);
        EXPECT_EQ(teardown.wait_for(driscord::media::kHardwareInitDeadline + std::chrono::seconds(1)),
                  std::future_status::ready);
        EXPECT_EQ(driver->destroyed, 0);
        EXPECT_EQ(hardware->resources().outstanding_operations, 1u);
        EXPECT_EQ(hardware->resources().pending_cleanup, 1u);
        release.set_value();
        teardown.get();
        EXPECT_TRUE(test_util::wait_until([&] {
            const auto resources = hardware->resources();
            return driver->destroyed == 1 && resources.active_backends == 0 && resources.outstanding_operations == 0 &&
                   resources.pending_cleanup == 0;
        }));
    }

    TEST_F(HardwareEncoderTest, OpensOnTheFirstFrameAndPreservesItsMetadata) {
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(driver->opened.empty());
        const auto info = encoder->GetEncoderInfo();
        EXPECT_TRUE(info.is_hardware_accelerated);
        EXPECT_TRUE(info.has_trusted_rate_controller);
        EXPECT_EQ(info.implementation_name, "Test GPU / H.264");
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 1u);
        EXPECT_EQ(driver->opened[0].codec, VideoCodec::H264);
        EXPECT_FALSE(driver->opened[0].h264_main);
        EXPECT_EQ(driver->opened[0].bitrate, 4000000u);
        EXPECT_EQ(driver->opened[0].fps, 30);
        EXPECT_FALSE(driver->opened[0].native);
        ASSERT_EQ(frames.images.size(), 1u);
        EXPECT_EQ(frames.images[0].RtpTimestamp(), 1234u);
        EXPECT_EQ(frames.images[0].rotation_, webrtc::kVideoRotation_90);
        EXPECT_EQ(frames.images[0]._encodedWidth, 640u);
        EXPECT_EQ(frames.images[0].content_type_, webrtc::VideoContentType::SCREENSHARE);
        EXPECT_EQ(frames.images[0]._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameDelta);
        EXPECT_EQ(driver->opened.size(), 1u);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(driver->closed, 1);
        EXPECT_FALSE(hardware->broken());
    }

    TEST_F(HardwareEncoderTest, PauseClosesTheSessionAndResumeOrResizeReopensWithAKeyFrame) {
        start();
        rates(0);
        EXPECT_EQ(driver->closed, 1);
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_NO_OUTPUT);
        rates(2000000);
        EXPECT_EQ(driver->opened.size(), 1u);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 2u);
        EXPECT_EQ(driver->opened.back().bitrate, 2000000u);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        ASSERT_EQ(encoder->Encode(frame(1280, 720, 5678), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 3u);
        EXPECT_EQ(driver->opened.back().width, 1280);
        EXPECT_EQ(driver->closed, 2);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_TRUE(driver->rates.empty());
    }

    TEST_F(HardwareEncoderTest, Av1KeyframesAdvertiseTheCurrentEncodedSizeAfterResize) {
        struct Av1Frames final : webrtc::EncodedImageCallback {
            Result OnEncodedImage(const webrtc::EncodedImage& image, const webrtc::CodecSpecificInfo* info) override {
                EXPECT_EQ(info->codecType, webrtc::kVideoCodecAV1);
                EXPECT_EQ(info->template_structure.has_value(),
                          image._frameType == webrtc::VideoFrameType::kVideoFrameKey);
                infos.push_back(*info);
                return Result(Result::OK);
            }
            void OnFrameDropped(uint32_t, int, bool) override { ADD_FAILURE() << "Unexpected dropped frame"; }
            std::vector<webrtc::CodecSpecificInfo> infos;
        } received;
        auto av1 = create_hardware_encoder(webrtc::SdpVideoFormat("AV1"), hardware, [state = driver] {
            return std::make_shared<Backend>(state);
        });
        av1->RegisterEncodeCompleteCallback(&received);
        codec.codecType = webrtc::kVideoCodecAV1;
        codec.width = 2560;
        codec.height = 1440;
        codec.maxFramerate = 60;
        ASSERT_EQ(av1->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);

        constexpr int too_large = std::numeric_limits<uint16_t>::max() + 1;
        EXPECT_EQ(av1->Encode(frame(too_large, 2), nullptr), WEBRTC_VIDEO_CODEC_ERR_PARAMETER);
        EXPECT_EQ(av1->Encode(frame(2, too_large), nullptr), WEBRTC_VIDEO_CODEC_ERR_PARAMETER);
        EXPECT_TRUE(driver->opened.empty());

        const std::vector<webrtc::VideoFrameType> key{webrtc::VideoFrameType::kVideoFrameKey};
        ASSERT_EQ(av1->Encode(frame(2560, 1440, 1000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(av1->Encode(frame(2560, 1440, 2500), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(av1->Encode(frame(3840, 2160, 4000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(av1->Encode(frame(3840, 2160, 5500), &key), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(av1->Encode(frame(2561, 1441, 7000), nullptr), WEBRTC_VIDEO_CODEC_OK);

        ASSERT_EQ(received.infos.size(), 5u);
        const auto expect_key = [&](size_t index, int width, int height) {
            const auto& structure = received.infos[index].template_structure;
            ASSERT_TRUE(structure);
            ASSERT_EQ(structure->resolutions.size(), 1u);
            EXPECT_EQ(structure->resolutions.front(), webrtc::RenderResolution(width, height));
        };
        expect_key(0, 2560, 1440);
        EXPECT_FALSE(received.infos[1].template_structure);
        expect_key(2, 3840, 2160);
        expect_key(3, 3840, 2160);
        expect_key(4, 2560, 1440);
    }

    TEST_F(HardwareEncoderTest, InvalidDimensionsNeverOpenTheDriver) {
        codec.width = 641;
        EXPECT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_ERR_PARAMETER);
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_UNINITIALIZED);
        EXPECT_TRUE(driver->opened.empty());
    }

    TEST_F(HardwareEncoderTest, AnAppliedRateChangeKeepsTheSessionAndEqualOrClampedRatesSkipTheBackend) {
        start();
        rates(4000000);
        EXPECT_TRUE(driver->rates.empty());
        rates(3000000, 29.97);
        ASSERT_EQ(driver->rates.size(), 1u);
        EXPECT_EQ(driver->rates[0].first, 3000000u);
        EXPECT_EQ(driver->rates[0].second, 29.97);
        rates(9000000, 29.97);
        ASSERT_EQ(driver->rates.size(), 2u);
        EXPECT_EQ(driver->rates[1].first, 6000000u);
        rates(8000000, 29.97);
        EXPECT_EQ(driver->rates.size(), 2u);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameDelta);
        EXPECT_EQ(driver->opened.size(), 1u);
        EXPECT_EQ(driver->closed, 0);
    }

    class ConfiguredFrameRateTest : public HardwareEncoderTest {
        void SetUp() override { setup_encoder(RateControlFps::Configured); }
    };

    TEST_F(ConfiguredFrameRateTest, FrameBudgetSurvivesIdleBitrateChangeAndResume) {
        codec.mode = webrtc::VideoCodecMode::kRealtimeVideo;
        codec.maxFramerate = 60;
        start();
        rates(4000000, 4);
        EXPECT_TRUE(driver->rates.empty());
        rates(3000000, 4);
        rates(3000000, 60);
        ASSERT_EQ(driver->rates.size(), 1u);
        EXPECT_EQ(driver->rates.front().first, 3000000u);
        EXPECT_EQ(driver->rates.front().second, 60);
        rates(0, 4);
        rates(2500000, 4);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 2u);
        EXPECT_EQ(driver->opened.back().fps, 60);
        EXPECT_EQ(driver->opened.back().bitrate, 2500000u);
        ASSERT_EQ(frames.images.size(), 2u);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
    }

    TEST_F(HardwareEncoderTest, RateHysteresisSkipsSmallBitrateAndFpsJitter) {
        codec.maxFramerate = 60;
        start();
        ASSERT_TRUE(driver->rates.empty());

        // Jitter within +/-2 fps and <5% bitrate must not reconfigure the backend.
        rates(4000000, 59.0);
        rates(4000000, 61.0);
        rates(4000000, 58.0);
        rates(4000000, 62.0);
        rates(4199999, 60.0);
        rates(3800001, 59.0);
        EXPECT_TRUE(driver->rates.empty());

        // A >=5% bitrate change applies immediately.
        rates(4200000, 60.0);
        ASSERT_EQ(driver->rates.size(), 1u);
        EXPECT_EQ(driver->rates.back().first, 4200000u);
        EXPECT_EQ(driver->rates.back().second, 60.0);

        // A >2 fps change applies even with the same bitrate.
        rates(4200000, 63.0);
        ASSERT_EQ(driver->rates.size(), 2u);
        EXPECT_EQ(driver->rates.back().first, 4200000u);
        EXPECT_EQ(driver->rates.back().second, 63.0);

        // Subsequent small jitter around the new operating point is again skipped.
        rates(4200000, 61.5);
        rates(4300000, 64.5);
        EXPECT_EQ(driver->rates.size(), 2u);
    }

    TEST_F(HardwareEncoderTest, OddFrameDimensionsCropToEvenWithoutSoftwareFallback) {
        class NativeCroppableBuffer : public webrtc::VideoFrameBuffer {
        public:
            NativeCroppableBuffer(int width, int height)
                : width_(width)
                , height_(height) {}
            Type type() const override { return Type::kNative; }
            int width() const override { return width_; }
            int height() const override { return height_; }
            webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override {
                return webrtc::I420Buffer::Create(width_, height_);
            }
            webrtc::scoped_refptr<webrtc::VideoFrameBuffer>
            CropAndScale(int, int, int crop_width, int crop_height, int scaled_width, int scaled_height) override {
                if (crop_width != scaled_width || crop_height != scaled_height || crop_width <= 0 || crop_height <= 0 ||
                    crop_width > width_ || crop_height > height_)
                    return nullptr;
                return webrtc::make_ref_counted<NativeCroppableBuffer>(scaled_width, scaled_height);
            }

        private:
            int width_;
            int height_;
        };

        start();
        ASSERT_EQ(encoder->Encode(frame(641, 361, 2000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 1u);
        EXPECT_EQ(frames.images.back()._encodedWidth, 640u);
        EXPECT_EQ(frames.images.back()._encodedHeight, 360u);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameDelta);

        driver->native = true;
        const auto odd_native = webrtc::VideoFrame::Builder()
                                    .set_video_frame_buffer(webrtc::make_ref_counted<NativeCroppableBuffer>(1281, 721))
                                    .set_rtp_timestamp(3000)
                                    .build();
        ASSERT_EQ(encoder->Encode(odd_native, nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 2u);
        EXPECT_TRUE(driver->opened.back().native);
        EXPECT_EQ(driver->opened.back().width, 1280);
        EXPECT_EQ(driver->opened.back().height, 720);
        EXPECT_EQ(frames.images.back()._encodedWidth, 1280u);
        EXPECT_EQ(frames.images.back()._encodedHeight, 720u);
        EXPECT_FALSE(driver->i420_inputs.back());

        EXPECT_EQ(encoder->Encode(frame(1, 360, 4000), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
    }

    TEST_F(HardwareEncoderTest, ARateChangeTheBackendCannotApplyReopensWithAKeyFrame) {
        driver->rate_change = RateChange::NeedsReopen;
        start();
        rates(3000000, 25);
        EXPECT_EQ(driver->closed, 1);
        EXPECT_EQ(driver->opened.size(), 1u);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 2u);
        EXPECT_EQ(driver->opened.back().bitrate, 3000000u);
        EXPECT_EQ(driver->opened.back().fps, 25);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_FALSE(hardware->broken());
    }

    TEST_F(HardwareEncoderTest, TerminalReleaseFreesResourcesAfterRateReopenAndPause) {
        driver->rate_change = RateChange::NeedsReopen;
        start();

        rates(3000000, 25);
        EXPECT_EQ(driver->closed, 1);
        EXPECT_EQ(driver->resources_released, 0);

        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(driver->closed, 1);
        EXPECT_EQ(driver->resources_released, 1);

        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        rates(2500000, 24);
        EXPECT_EQ(driver->closed, 2);
        EXPECT_EQ(driver->resources_released, 1);

        rates(0);
        EXPECT_EQ(driver->closed, 2);
        EXPECT_EQ(driver->resources_released, 2);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(driver->closed, 2);
        EXPECT_EQ(driver->resources_released, 2);
    }

    TEST_F(HardwareEncoderTest, SwitchingBetweenCpuAndNativeFramesReopensTheSession) {
        start();
        EXPECT_TRUE(driver->i420_inputs.back());
        driver->native = true;
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 2u);
        EXPECT_TRUE(driver->opened.back().native);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        driver->native = false;
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(driver->opened.size(), 3u);
        EXPECT_FALSE(driver->opened.back().native);
    }

    TEST_F(HardwareEncoderTest, ADeviceFaultBreaksTheHardwareUntilTheNextCallAndReleasesAFailedOpen) {
        driver->fail_open = true;
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_TRUE(hardware->broken());
        EXPECT_EQ(driver->closed, 1);
        driver->fail_open = false;
        EXPECT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        hardware->new_call();
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        driver->fail_encode = true;
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_TRUE(hardware->broken());
        EXPECT_EQ(driver->closed, 2);
        EXPECT_TRUE(frames.images.empty());
    }

    TEST_F(HardwareEncoderTest, ASessionFaultSendsOnlyThisEncoderToSoftware) {
        driver->device_lost = false;
        driver->fail_open = true;
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(driver->opened.size(), 1u);
        EXPECT_FALSE(hardware->broken());
        driver->fail_open = false;
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST_F(HardwareEncoderTest, OnlyTheFirstFrameOfASessionMayTakeLongerThanTheFrameDeadline) {
        driver->encode_delay = std::chrono::milliseconds(1500);
        start();
        EXPECT_FALSE(hardware->broken());
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_TRUE(hardware->broken());
        EXPECT_EQ(frames.images.size(), 1u);
        ASSERT_TRUE(test_util::wait_until([&] { return driver->destroyed.load() == 1; }));
    }

    TEST_F(HardwareEncoderTest, AHungEncodeClosesOnItsWorkerAfterTheDriverReturns) {
        start();
        {
            std::scoped_lock lock(driver->mutex);
            driver->hang = true;
        }
        const auto started = std::chrono::steady_clock::now();
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(2));
        EXPECT_TRUE(hardware->broken());
        EXPECT_EQ(hardware->resources().active_backends, 2u);
        EXPECT_EQ(hardware->resources().outstanding_operations, 1u);
        EXPECT_EQ(hardware->resources().pending_cleanup, 1u);
        EXPECT_EQ(driver->destroyed.load(), 0);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        hardware->new_call();
        EXPECT_TRUE(hardware->broken());
        {
            std::scoped_lock lock(driver->mutex);
            driver->hang = false;
            EXPECT_EQ(driver->closed, 0);
        }
        {
            std::scoped_lock lock(driver->mutex);
            driver->unblock = true;
        }
        driver->changed.notify_all();
        ASSERT_TRUE(test_util::wait_until([&] {
            hardware->new_call();
            return !hardware->broken();
        }));
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(driver->created, 2);
        EXPECT_EQ(hardware->resources().active_backends, 1u);
        EXPECT_EQ(hardware->resources().outstanding_operations, 0u);
        EXPECT_EQ(hardware->resources().pending_cleanup, 0u);
        std::scoped_lock lock(driver->mutex);
        EXPECT_EQ(driver->closed, 1);
        EXPECT_EQ(driver->destroyed.load(), 1);
        EXPECT_EQ(driver->closed_on, driver->encoded_on);
        EXPECT_NE(driver->closed_on, std::this_thread::get_id());
        EXPECT_EQ(frames.images.size(), 1u);
    }

    TEST_F(HardwareEncoderTest, RepeatedTimeoutsReleaseEveryOldBackend) {
        for (int attempt = 0; attempt < 3; ++attempt) {
            start();
            {
                std::scoped_lock lock(driver->mutex);
                driver->hang = true;
                driver->unblock = false;
            }
            EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
            {
                std::scoped_lock lock(driver->mutex);
                EXPECT_EQ(driver->closed, attempt);
                driver->unblock = true;
            }
            driver->changed.notify_all();
            ASSERT_TRUE(test_util::wait_until([&] {
                hardware->new_call();
                return !hardware->broken();
            }));
            std::scoped_lock lock(driver->mutex);
            EXPECT_EQ(driver->closed, attempt + 1);
            EXPECT_EQ(driver->destroyed.load(), attempt + 1);
            driver->hang = false;
        }
        encoder.reset();
        EXPECT_EQ(hardware->resources().active_backends, 0u);
        EXPECT_EQ(hardware->resources().outstanding_operations, 0u);
        EXPECT_EQ(hardware->resources().pending_cleanup, 0u);
        EXPECT_EQ(driver->destroyed.load(), driver->created);
    }

    TEST_F(HardwareEncoderTest, LateCleanupKeepsRetryBlockedWithoutBlockingFacadeDestruction) {
        hardware->set_encoder("nvenc");
        start();
        auto release_close = std::make_shared<std::promise<void>>();
        auto closing = driver->closing.get_future();
        {
            std::scoped_lock lock(driver->mutex);
            driver->hang = true;
            driver->close_gate = release_close->get_future().share();
        }
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        encoder.reset();
        {
            std::scoped_lock lock(driver->mutex);
            driver->unblock = true;
        }
        driver->changed.notify_all();
        const auto closing_status = closing.wait_for(std::chrono::seconds(2));
        const auto later = std::chrono::steady_clock::now() + driscord::media::kHardwareRetryInterval;
        const bool retried_while_closing = hardware->retry(later);
        const auto during_cleanup = hardware->resources();
        release_close->set_value();
        EXPECT_EQ(during_cleanup.active_backends, 1u);
        EXPECT_EQ(during_cleanup.outstanding_operations, 1u);
        EXPECT_EQ(during_cleanup.pending_cleanup, 1u);
        EXPECT_EQ(closing_status, std::future_status::ready);
        EXPECT_FALSE(retried_while_closing);
        ASSERT_TRUE(test_util::wait_until([&] { return hardware->retry(later); }));
        EXPECT_EQ(hardware->resources().active_backends, 0u);
        EXPECT_EQ(hardware->resources().outstanding_operations, 0u);
        EXPECT_EQ(hardware->resources().pending_cleanup, 0u);
        EXPECT_EQ(driver->destroyed.load(), driver->created);
    }
    TEST_F(HardwareEncoderTest, PendingCleanupReportsAgeAfterFacadeDestructionAndStopsAfterRelease) {
        if (std::getenv("DRISCORD_LOG_LEVEL"))
            GTEST_SKIP() << "This diagnostic log check needs the default log level";
        start();
        {
            std::scoped_lock lock(driver->mutex);
            driver->hang = true;
        }
        testing::internal::CaptureStdout();
        const int result = encoder->Encode(frame(), nullptr);
        encoder.reset();
        if (auto sample = std::exchange(cleanup_sample, {}))
            sample();
        EXPECT_TRUE(cleanup_sample);
        {
            std::scoped_lock lock(driver->mutex);
            driver->unblock = true;
        }
        driver->changed.notify_all();
        const bool released = test_util::wait_until([&] { return hardware->resources().outstanding_operations == 0; });
        if (auto sample = std::exchange(cleanup_sample, {}))
            sample();
        const auto log = testing::internal::GetCapturedStdout();
        EXPECT_FALSE(cleanup_sample);
        EXPECT_EQ(result, WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_TRUE(released);
        const auto pending = log.find("Hardware encoder cleanup pending id=");
        ASSERT_NE(pending, std::string::npos);
        EXPECT_EQ(log.find("Hardware encoder cleanup pending id=", pending + 1), std::string::npos);
        EXPECT_NE(log.find("operation=encode phase=driver_operation", pending), std::string::npos);
        EXPECT_NE(log.find("wait_after_timeout_ms=", pending), std::string::npos);
        EXPECT_EQ(hardware->resources().pending_cleanup, 0u);
        EXPECT_EQ(hardware->resources().active_backends, 0u);
    }

    class AsyncHardwareEncoderTest : public HardwareEncoderTest {
    protected:
        void SetUp() override {
            driver->asynchronous = true;
            HardwareEncoderTest::SetUp();
            ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        }
        void encode_three() {
            for (const uint32_t timestamp : {1000u, 2000u, 3000u})
                ASSERT_EQ(encoder->Encode(frame(640, 360, timestamp), nullptr), WEBRTC_VIDEO_CODEC_OK);
        }
        void deliver(size_t index) {
            auto [timestamp, encoded] = driver->submitted.at(index);
            std::thread([this, timestamp, encoded = std::move(encoded)]() mutable {
                driver->output(timestamp, std::move(encoded));
            }).join();
        }
    };

    TEST_F(AsyncHardwareEncoderTest, FramesArriveLaterWithTheirOwnMetadata) {
        encode_three();
        EXPECT_TRUE(frames.images.empty());
        ASSERT_EQ(driver->submitted.size(), 3u);
        EXPECT_EQ(driver->keys, (std::vector<bool>{true, false, false}));
        for (size_t index = 0; index < 3; ++index) deliver(index);
        ASSERT_EQ(frames.images.size(), 3u);
        EXPECT_EQ(frames.images[0].RtpTimestamp(), 1000u);
        EXPECT_EQ(frames.images[2].RtpTimestamp(), 3000u);
        EXPECT_EQ(frames.images[0]._frameType, webrtc::VideoFrameType::kVideoFrameKey);
        EXPECT_EQ(frames.images[1]._frameType, webrtc::VideoFrameType::kVideoFrameDelta);
        EXPECT_EQ(frames.images[1].rotation_, webrtc::kVideoRotation_90);
        EXPECT_EQ(frames.images[1]._encodedWidth, 640u);
        EXPECT_EQ(frames.images[1].content_type_, webrtc::VideoContentType::SCREENSHARE);
    }

    TEST_F(AsyncHardwareEncoderTest, AnOutputThatNeverCameIsReportedAsDropped) {
        frames.drops_expected = true;
        encode_three();
        deliver(1);
        EXPECT_EQ(frames.dropped, (std::vector<uint32_t>{1000}));
        ASSERT_EQ(frames.images.size(), 1u);
        EXPECT_EQ(frames.images[0].RtpTimestamp(), 2000u);
        driver->output(3000, EncodedFrame{nullptr, false});
        EXPECT_EQ(frames.dropped, (std::vector<uint32_t>{1000, 3000}));
    }

    TEST_F(AsyncHardwareEncoderTest, OutputsAfterReleaseAreIgnored) {
        encode_three();
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(driver->closed, 1);
        for (size_t index = 0; index < 3; ++index) deliver(index);
        EXPECT_TRUE(frames.images.empty());
    }

    TEST_F(AsyncHardwareEncoderTest, ReentrantReplacementDoesNotCallTheRemovedCallbackAgain) {
        Callback replacement;
        Callback original;
        original.dropped = [&] { encoder->RegisterEncodeCompleteCallback(&replacement); };
        int original_encoded = 0;
        original.encoded = [&] { ++original_encoded; };
        encoder->RegisterEncodeCompleteCallback(&original);
        ASSERT_EQ(encoder->Encode(frame(640, 360, 1000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(640, 360, 2000), nullptr), WEBRTC_VIDEO_CODEC_OK);

        driver->output(2000, driver->submitted.back().second);

        EXPECT_EQ(original_encoded, 0);
    }

    TEST_F(AsyncHardwareEncoderTest, ReplacingCallbackWaitsForConcurrentDeliveryBeforeReturning) {
        Callback original;
        std::promise<void> entered;
        std::promise<void> registration_started;
        std::promise<void> unblock;
        auto gate = unblock.get_future().share();
        std::atomic<bool> gate_ready{false};
        std::atomic<bool> delivery_finished{false};
        bool released = false;
        const auto release = [&] {
            if (!std::exchange(released, true))
                unblock.set_value();
        };
        struct ReleaseGuard {
            std::function<void()> fn;
            ~ReleaseGuard() { fn(); }
        };
        original.encoded = [&] {
            entered.set_value();
            gate_ready.store(gate.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
            delivery_finished.store(true);
        };
        encoder->RegisterEncodeCompleteCallback(&original);
        ASSERT_EQ(encoder->Encode(frame(640, 360, 1000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        auto delivery = std::async(std::launch::async, [&] { driver->output(1000, driver->submitted.back().second); });
        ReleaseGuard guard{release};
        ASSERT_EQ(entered.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
        Callback replacement;
        auto registration = std::async(std::launch::async, [&] {
            registration_started.set_value();
            encoder->RegisterEncodeCompleteCallback(&replacement);
        });
        ASSERT_EQ(registration_started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
        EXPECT_EQ(registration.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout);
        EXPECT_FALSE(delivery_finished.load());
        release();
        delivery.get();
        EXPECT_TRUE(gate_ready.load());
        ASSERT_EQ(registration.wait_for(std::chrono::seconds(2)), std::future_status::ready);
        registration.get();
    }

    TEST_F(AsyncHardwareEncoderTest, TimedOutBackendCannotDeliverIntoItsReplacement) {
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        const auto old_output = driver->output;
        {
            std::scoped_lock lock(driver->mutex);
            driver->hang = true;
        }
        EXPECT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        {
            std::scoped_lock lock(driver->mutex);
            driver->unblock = true;
        }
        driver->changed.notify_all();
        ASSERT_TRUE(test_util::wait_until([&] {
            hardware->new_call();
            return !hardware->broken();
        }));
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        const auto encoded = driver->submitted.back().second;
        old_output(1234, encoded);
        EXPECT_TRUE(frames.images.empty());
        driver->output(1234, encoded);
        EXPECT_EQ(frames.images.size(), 1u);
    }

    TEST_F(AsyncHardwareEncoderTest, AFailedOutputFallsBackOnTheNextFrame) {
        ASSERT_EQ(encoder->Encode(frame(640, 360, 1000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        driver->output(1000, std::unexpected(EncoderFault{"GPU hang", true}));
        EXPECT_EQ(encoder->Encode(frame(640, 360, 2000), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_TRUE(hardware->broken());
        EXPECT_TRUE(frames.images.empty());
    }

    TEST_F(AsyncHardwareEncoderTest, AMissingRequestedKeyframeFallsBack) {
        ASSERT_EQ(encoder->Encode(frame(640, 360, 1000), nullptr), WEBRTC_VIDEO_CODEC_OK);
        driver->submitted.at(0).second.key = false;
        deliver(0);
        EXPECT_TRUE(frames.images.empty());
        EXPECT_EQ(encoder->Encode(frame(640, 360, 2000), nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_FALSE(hardware->broken());
    }

    TEST_F(HardwareEncoderTest, RetriesAfterCooldownWithoutStartingAnotherCall) {
        hardware->set_encoder("nvenc");
        hardware->mark_broken("temporary device failure");
        EXPECT_FALSE(hardware->retry(std::chrono::steady_clock::now()));
        EXPECT_TRUE(hardware->broken());
        EXPECT_TRUE(hardware->retry(std::chrono::steady_clock::now() + driscord::media::kHardwareRetryInterval));
        EXPECT_FALSE(hardware->broken());
        EXPECT_FALSE(hardware->retry(std::chrono::steady_clock::now() + driscord::media::kHardwareRetryInterval * 2));
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(frame(), nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(frames.images.back()._frameType, webrtc::VideoFrameType::kVideoFrameKey);
    }

    TEST_F(HardwareEncoderTest, RetryWaitsForEveryOutstandingDriverOperationAndRespectsSoftwareChoice) {
        hardware->set_encoder("nvenc");
        auto first = hardware->operation();
        auto second = hardware->operation();
        EXPECT_EQ(hardware->resources().outstanding_operations, 2u);
        hardware->mark_broken("driver timeout");
        const auto later = std::chrono::steady_clock::now() + driscord::media::kHardwareRetryInterval;
        EXPECT_FALSE(hardware->retry(later));
        first.reset();
        EXPECT_EQ(hardware->resources().outstanding_operations, 1u);
        EXPECT_FALSE(hardware->retry(later));
        second.reset();
        EXPECT_EQ(hardware->resources().outstanding_operations, 0u);
        EXPECT_TRUE(hardware->retry(later));
        hardware->mark_broken("another timeout");
        EXPECT_FALSE(hardware->retry(std::chrono::steady_clock::now()));
        hardware->set_encoder("software");
        EXPECT_FALSE(hardware->retry(later + driscord::media::kHardwareRetryInterval));
    }

    TEST_F(HardwareEncoderTest, NativeFallbackPrefersValidMappedNv12OnlyWhenSupported) {
        struct NativeBuffer : webrtc::VideoFrameBuffer {
            Type type() const override { return Type::kNative; }
            int width() const override { return 640; }
            int height() const override { return 360; }
            webrtc::scoped_refptr<VideoFrameBuffer> GetMappedFrameBuffer(std::span<Type> types) override {
                ++maps;
                EXPECT_TRUE(types.size() == 1 && types.front() == Type::kNV12);
                return mapped;
            }
            webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override {
                ++conversions;
                return webrtc::I420Buffer::Create(width(), height());
            }
            webrtc::scoped_refptr<webrtc::NV12Buffer> mapped = webrtc::NV12Buffer::Create(640, 360);
            int maps = 0;
            int conversions = 0;
        };
        auto input = webrtc::make_ref_counted<NativeBuffer>();
        const auto vf = webrtc::VideoFrame::Builder().set_video_frame_buffer(input).build();
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(encoder->Encode(vf, nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(input->maps, 0);
        EXPECT_EQ(input->conversions, 1);

        driver->accepts_nv12 = true;
        ASSERT_EQ(encoder->Encode(vf, nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(driver->last_nv12, input->mapped.get());
        EXPECT_EQ(input->maps, 1);
        EXPECT_EQ(input->conversions, 1);

        input->mapped = webrtc::NV12Buffer::Create(320, 180);
        ASSERT_EQ(encoder->Encode(vf, nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(driver->i420_inputs.back());
        input->mapped = nullptr;
        ASSERT_EQ(encoder->Encode(vf, nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_TRUE(driver->i420_inputs.back());
        EXPECT_EQ(input->conversions, 3);

        driver->native = true;
        ASSERT_EQ(encoder->Encode(vf, nullptr), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(input->maps, 3);
        EXPECT_EQ(input->conversions, 3);
    }

    TEST_F(HardwareEncoderTest, PooledNv12InputConvertsAccuratelyAcrossReuseResizeAndRelease) {
        ASSERT_EQ(encoder->InitEncode(&codec, encoder_settings), WEBRTC_VIDEO_CODEC_OK);

        auto make_nv12 = [](int w, int h, uint8_t yv, uint8_t uv, uint8_t vv) {
            auto buf = webrtc::NV12Buffer::Create(w, h);
            std::memset(buf->MutableDataY(), yv, static_cast<size_t>(buf->StrideY()) * h);
            for (int r = 0; r < h / 2; ++r) {
                uint8_t* row = buf->MutableDataUV() + static_cast<size_t>(r) * buf->StrideUV();
                for (int c = 0; c < w; c += 2) {
                    row[c] = uv;
                    row[c + 1] = vv;
                }
            }
            return buf;
        };

        for (int i = 0; i < 12; ++i) {
            const int w = i < 8 ? 640 : 320;
            const int h = i < 8 ? 360 : 180;
            const uint8_t y_val = static_cast<uint8_t>(100 + i);
            const uint8_t u_val = static_cast<uint8_t>(80 + i);
            const uint8_t v_val = static_cast<uint8_t>(190 - i);
            const auto vf = webrtc::VideoFrame::Builder()
                                .set_video_frame_buffer(make_nv12(w, h, y_val, u_val, v_val))
                                .set_rtp_timestamp(static_cast<uint32_t>((i + 1) * 3000))
                                .build();
            ASSERT_EQ(encoder->Encode(vf, nullptr), WEBRTC_VIDEO_CODEC_OK);
            EXPECT_TRUE(driver->i420_inputs.back());
            ASSERT_FALSE(driver->observed_i420.empty());
            EXPECT_EQ(driver->observed_i420.back().y, y_val);
            EXPECT_EQ(driver->observed_i420.back().u, u_val);
            EXPECT_EQ(driver->observed_i420.back().v, v_val);
        }
        // Synchronous encodes reuse the pooled I420 buffer at the same resolution.
        ASSERT_EQ(driver->observed_i420.size(), 12u);
        bool reused = false;
        for (size_t i = 1; i < 8; ++i) {
            if (driver->observed_i420[i].y_ptr == driver->observed_i420[0].y_ptr)
                reused = true;
        }
        EXPECT_TRUE(reused);
        EXPECT_EQ(frames.images.size(), 12u);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
    }

    TEST(HwVideoBridgeTest, DeferredAsyncCallbackDeliversMovedEncodedPacket) {
        class DeferredAsyncHwBackend final : public ::hwvideo::EncoderBackend {
        public:
            ~DeferredAsyncHwBackend() override {
                release();
                if (worker_.joinable())
                    worker_.join();
            }

            void release() {
                std::scoped_lock lock(gate_mutex_);
                released_ = true;
                gate_cv_.notify_all();
            }

            bool native_input(const ::hwvideo::FrameInput&) const override { return false; }
            bool deliver_later(::hwvideo::EncodedOutput cb) override {
                cb_ = std::move(cb);
                return true;
            }
            std::expected<void, ::hwvideo::EncoderFault> open(const ::hwvideo::EncoderSettings&) override { return {}; }
            std::expected<::hwvideo::EncodedPacket, ::hwvideo::EncoderFault>
            encode(const ::hwvideo::FrameInput&, uint32_t ts, bool force_key) override {
                std::vector<uint8_t> bytes{0, 0, 0, 1, 0x65, 0xAA, 0xBB, 0xCC, static_cast<uint8_t>(ts & 0xFF)};
                const uint8_t* original_ptr = bytes.data();
                worker_ = std::thread([cb = cb_, ts, force_key, b = std::move(bytes), original_ptr, this]() mutable {
                    {
                        std::unique_lock lock(gate_mutex_);
                        gate_cv_.wait(lock, [&] { return released_; });
                    }
                    expected_ptr.store(original_ptr, std::memory_order_release);
                    cb(ts, ::hwvideo::EncodedPacket{.data = std::move(b), .key = force_key});
                });
                return ::hwvideo::EncodedPacket{};
            }
            std::expected<::hwvideo::RateChange, ::hwvideo::EncoderFault> set_rates(uint32_t, double) override {
                return ::hwvideo::RateChange::Applied;
            }
            void close() override {
                release();
                if (worker_.joinable())
                    worker_.join();
            }
            std::string name() const override { return "DeferredAsyncHw / H.264"; }
            bool trusted_rate_control() const override { return true; }

            std::atomic<const uint8_t*> expected_ptr{nullptr};

        private:
            ::hwvideo::EncodedOutput cb_;
            std::mutex gate_mutex_;
            std::condition_variable gate_cv_;
            bool released_ = false;
            std::thread worker_;
        };

        std::mutex m;
        std::condition_variable cv;
        webrtc::scoped_refptr<webrtc::EncodedImageBufferInterface> delivered_buf;
        uint32_t delivered_ts = 0;
        bool delivered_key = false;
        auto backend = std::make_shared<DeferredAsyncHwBackend>();
        auto wrapped = wrap_hwvideo_encoder(backend);
        ASSERT_TRUE(wrapped->deliver_later([&](uint32_t ts, std::expected<EncodedFrame, EncoderFault> frame) {
            std::scoped_lock lock(m);
            delivered_ts = ts;
            if (frame) {
                delivered_key = frame->key;
                delivered_buf = std::move(frame->data);
            }
            cv.notify_all();
        }));
        ASSERT_TRUE(wrapped
                        ->open(EncoderSettings{.codec = VideoCodec::H264,
                                               .h264_main = false,
                                               .width = 64,
                                               .height = 48,
                                               .bitrate = 2'000'000,
                                               .fps = 30.0,
                                               .colour = {},
                                               .native = false})
                        .has_value());

        auto i420 = webrtc::I420Buffer::Create(64, 48);
        auto res = wrapped->encode(*i420, 42, true);
        ASSERT_TRUE(res.has_value());
        EXPECT_EQ(res->data, nullptr);

        // Release worker only after encode() has returned to ensure genuinely deferred async delivery.
        backend->release();
        {
            std::unique_lock lock(m);
            ASSERT_TRUE(cv.wait_for(lock, std::chrono::seconds(2), [&] { return delivered_buf != nullptr; }));
        }
        wrapped->close();
        EXPECT_EQ(delivered_ts, 42u);
        EXPECT_TRUE(delivered_key);
        ASSERT_EQ(delivered_buf->size(), 9u);
        EXPECT_EQ(delivered_buf->data(), backend->expected_ptr.load(std::memory_order_acquire));
        EXPECT_EQ(delivered_buf->data()[5], 0xAA);
        EXPECT_EQ(delivered_buf->data()[8], 42);
    }

    TEST(HwVideoBridgeTest, VectorEncodedPacketPreservesBytesAndSurvivesEncoderTimeoutAndDestruction) {
        struct DelayedState {
            std::mutex mutex;
            std::condition_variable cv;
            bool entered = false;
            bool release_read = false;
            bool pixels_valid = false;
            bool return_empty = false;
            std::vector<uint8_t> expected_payload{0, 0, 0, 1, 0x65, 0x88, 0x84, 0x11, 0x22, 0x33};
        };

        class DelayedHwBackend final : public ::hwvideo::EncoderBackend {
        public:
            explicit DelayedHwBackend(std::shared_ptr<DelayedState> state)
                : state_(std::move(state)) {}

            bool native_input(const ::hwvideo::FrameInput&) const override { return false; }
            bool deliver_later(::hwvideo::EncodedOutput) override { return false; }
            std::expected<void, ::hwvideo::EncoderFault> open(const ::hwvideo::EncoderSettings&) override { return {}; }
            std::expected<::hwvideo::EncodedPacket, ::hwvideo::EncoderFault>
            encode(const ::hwvideo::FrameInput& input, uint32_t, bool force_key) override {
                {
                    std::unique_lock lock(state_->mutex);
                    if (state_->return_empty)
                        return ::hwvideo::EncodedPacket{};
                    if (state_->release_read == false && !state_->entered) {
                        state_->entered = true;
                        state_->cv.notify_all();
                        state_->cv.wait(lock, [&] { return state_->release_read; });
                    }
                }
                if (input.nv12 && input.nv12->y && input.nv12->uv) {
                    const bool ok = input.nv12->y[0] == 137 && input.nv12->uv[0] == 73 && input.nv12->uv[1] == 201;
                    std::scoped_lock lock(state_->mutex);
                    state_->pixels_valid = ok;
                    state_->cv.notify_all();
                } else if (input.i420 && input.i420->y && input.i420->u && input.i420->v) {
                    const bool ok = input.i420->y[0] == 137 && input.i420->u[0] == 73 && input.i420->v[0] == 201;
                    std::scoped_lock lock(state_->mutex);
                    state_->pixels_valid = ok;
                    state_->cv.notify_all();
                }
                return ::hwvideo::EncodedPacket{.data = state_->expected_payload, .key = force_key};
            }
            std::expected<::hwvideo::RateChange, ::hwvideo::EncoderFault> set_rates(uint32_t, double) override {
                return ::hwvideo::RateChange::Applied;
            }
            void close() override {}
            std::string name() const override { return "DelayedHw / H.264"; }
            bool trusted_rate_control() const override { return true; }

        private:
            std::shared_ptr<DelayedState> state_;
        };

        const auto format = webrtc::CreateH264Format(webrtc::H264Profile::kProfileConstrainedBaseline,
                                                     webrtc::H264Level::kLevel3_1,
                                                     "1");
        auto state = std::make_shared<DelayedState>();
        state->release_read = true;
        auto hardware = std::make_shared<HardwareEncoding>(
            []() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return std::unexpected("no GPU"); },
            true);
        auto encoder = create_hardware_encoder(format, hardware, [state] {
            return wrap_hwvideo_encoder(std::make_shared<DelayedHwBackend>(state));
        });
        Frames frames;
        encoder->RegisterEncodeCompleteCallback(&frames);
        webrtc::VideoCodec codec{};
        codec.codecType = webrtc::kVideoCodecH264;
        codec.width = 64;
        codec.height = 48;
        codec.maxFramerate = 30;
        codec.startBitrate = 2000;
        codec.maxBitrate = 4000;
        const webrtc::VideoEncoder::Settings settings{webrtc::VideoEncoder::Capabilities(false), 2, 1200};
        ASSERT_EQ(encoder->InitEncode(&codec, settings), WEBRTC_VIDEO_CODEC_OK);

        auto nv12 = webrtc::NV12Buffer::Create(64, 48);
        std::memset(nv12->MutableDataY(), 137, static_cast<size_t>(nv12->StrideY()) * 48);
        for (int r = 0; r < 24; ++r) {
            uint8_t* row = nv12->MutableDataUV() + static_cast<size_t>(r) * nv12->StrideUV();
            for (int c = 0; c < 64; c += 2) {
                row[c] = 73;
                row[c + 1] = 201;
            }
        }
        const auto vf = webrtc::VideoFrame::Builder().set_video_frame_buffer(nv12).set_rtp_timestamp(1000).build();
        ASSERT_EQ(encoder->Encode(vf, nullptr), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(frames.images.size(), 1u);
        ASSERT_EQ(frames.images[0].size(), state->expected_payload.size());
        EXPECT_EQ(std::memcmp(frames.images[0].data(), state->expected_payload.data(), state->expected_payload.size()),
                  0);
        EXPECT_TRUE(state->pixels_valid);

        // Now force a timeout while the backend is blocked before reading I420 planes, destroy the
        // encoder (and release its I420 pool), then unblock the backend and verify input planes survived.
        {
            std::scoped_lock lock(state->mutex);
            state->entered = false;
            state->release_read = false;
            state->pixels_valid = false;
        }
        const auto vf2 = webrtc::VideoFrame::Builder().set_video_frame_buffer(nv12).set_rtp_timestamp(2000).build();
        EXPECT_EQ(encoder->Encode(vf2, nullptr), WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE);
        EXPECT_EQ(encoder->Release(), WEBRTC_VIDEO_CODEC_OK);
        encoder.reset();

        {
            std::unique_lock lock(state->mutex);
            EXPECT_TRUE(state->cv.wait_for(lock, std::chrono::seconds(2), [&] { return state->entered; }));
            state->release_read = true;
            state->cv.notify_all();
            EXPECT_TRUE(state->cv.wait_for(lock, std::chrono::seconds(2), [&] { return state->pixels_valid; }));
        }

        // Retained encoded image must remain valid and intact after encoder & backend destruction.
        ASSERT_EQ(frames.images[0].size(), state->expected_payload.size());
        EXPECT_EQ(std::memcmp(frames.images[0].data(), state->expected_payload.data(), state->expected_payload.size()),
                  0);
    }

    TEST_F(HardwareEncoderTest, SessionFailureCanRetryWithoutDisablingOtherHardwareEncoders) {
        hardware->set_encoder("nvenc");
        hardware->mark_broken("temporary session failure", false);
        EXPECT_FALSE(hardware->broken());
        EXPECT_FALSE(hardware->retry(std::chrono::steady_clock::now()));
        EXPECT_TRUE(hardware->retry(std::chrono::steady_clock::now() + driscord::media::kHardwareRetryInterval));
    }

    TEST(HardwareEncodingTest, SnapshotDoesNotStartPendingDiscovery) {
        int loads = 0;
        HardwareEncoding hardware(
            [&]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                ++loads;
                return std::unexpected("no GPU needed");
            },
            false);
        hardware.set_encoder("nvenc");
        EXPECT_FALSE(hardware.device_snapshot());
        EXPECT_EQ(loads, 0);
    }

#if !defined(__ANDROID__)
    TEST(HardwareEncodingTest, SnapshotDoesNotWaitForAnInFlightDiscovery) {
        std::promise<void> entered;
        auto entering = entered.get_future();
        std::promise<void> release;
        auto released = release.get_future().share();
        HardwareEncoding hardware(
            [&entered, released]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                entered.set_value();
                released.wait();
                return std::unexpected("no GPU needed");
            },
            false);
        hardware.set_encoder("nvenc");
        auto probe = std::async(std::launch::async, [&] { return hardware.device(); });
        const auto probe_status = entering.wait_for(std::chrono::seconds(2));
        auto snapshot = std::async(std::launch::async, [&] { return hardware.device_snapshot(); });
        const auto snapshot_status = snapshot.wait_for(std::chrono::milliseconds(100));
        // Release discovery before assertions/future destruction even if the snapshot blocked.
        release.set_value();
        EXPECT_EQ(probe_status, std::future_status::ready);
        EXPECT_EQ(snapshot_status, std::future_status::ready);
        EXPECT_FALSE(snapshot.get());
        EXPECT_FALSE(probe.get());
    }
#endif

} // namespace
