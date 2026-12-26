#include "media/video/codecs/ffmpeg_api.hpp"
#include "media/video/codecs/platform_h264.hpp"

#include <gtest/gtest.h>

namespace {
    using namespace driscord::media::detail;

    struct Driver {
        AVCodec codec{};
        AVBufferRef device{};
        AVBufferRef pool{};
        AVHWFramesContext frames{};
        int devices = 0;
        int device_refs = 0;
        int pools = 0;
        int pool_refs = 0;
        int contexts = 0;
        bool fail_pool = false;
    };

    Driver* driver = nullptr;

    void unref(AVBufferRef** ref) {
        if (*ref == &driver->device)
            --driver->device_refs;
        else if (*ref == &driver->pool)
            --driver->pool_refs;
        *ref = nullptr;
    }

    std::shared_ptr<FfmpegApi> fake_api() {
        auto api = std::make_shared<FfmpegApi>();
        api->avcodec_find_encoder_by_name = [](const char*) -> const AVCodec* { return &driver->codec; };
        api->av_hwdevice_ctx_create = [](AVBufferRef** ref, AVHWDeviceType, const char*, AVDictionary*, int) {
            ++driver->devices;
            ++driver->device_refs;
            *ref = &driver->device;
            return 0;
        };
        api->av_hwframe_ctx_alloc = [](AVBufferRef* device) {
            EXPECT_EQ(device, &driver->device);
            EXPECT_EQ(driver->pool_refs, 0);
            ++driver->pools;
            ++driver->pool_refs;
            driver->frames = {};
            driver->pool.data = reinterpret_cast<uint8_t*>(&driver->frames);
            return &driver->pool;
        };
        api->av_hwframe_ctx_init = [](AVBufferRef*) { return driver->fail_pool ? AVERROR(EIO) : 0; };
        api->av_buffer_ref = [](const AVBufferRef* ref) {
            EXPECT_EQ(ref, &driver->pool);
            ++driver->pool_refs;
            return const_cast<AVBufferRef*>(ref);
        };
        api->av_buffer_unref = unref;
        api->avcodec_alloc_context3 = [](const AVCodec*) {
            ++driver->contexts;
            return new AVCodecContext{};
        };
        api->avcodec_free_context = [](AVCodecContext** context) {
            if (*context) {
                unref(&(*context)->hw_frames_ctx);
                --driver->contexts;
            }
            delete *context;
            *context = nullptr;
        };
        api->avcodec_open2 = [](AVCodecContext*, const AVCodec*, AVDictionary**) { return 0; };
        api->av_opt_set_int = [](void*, const char*, int64_t, int) { return 0; };
        api->av_frame_alloc = [] { return new AVFrame{}; };
        api->av_frame_free = [](AVFrame** frame) {
            delete *frame;
            *frame = nullptr;
        };
        api->av_packet_alloc = [] { return new AVPacket{}; };
        api->av_packet_free = [](AVPacket** packet) {
            delete *packet;
            *packet = nullptr;
        };
        return api;
    }

    class VaapiEncoderTest : public testing::Test {
    protected:
        void SetUp() override { driver = &state; }
        void TearDown() override {
            EXPECT_EQ(state.pool_refs, 0);
            EXPECT_EQ(state.device_refs, 0);
            EXPECT_EQ(state.contexts, 0);
            driver = nullptr;
        }
        Driver state;
        EncoderSettings settings{driscord::media::VideoCodec::H264, false, 1920, 1080, 2000000, 30, {}, false};
    };

    TEST_F(VaapiEncoderTest, RateChangesReuseTheDeviceAndPoolButResizeReplacesThePool) {
        auto backend = create_platform_h264_backend("vaapi:/dev/dri/renderD128", fake_api());
        for (int cycle = 0; cycle < 8; ++cycle) {
            settings.bitrate += 1000;
            settings.fps = cycle % 2 ? 25 : 30;
            ASSERT_TRUE(backend->open(settings));
            EXPECT_EQ(state.device_refs, 1);
            EXPECT_EQ(state.pool_refs, 2);
            EXPECT_EQ(state.contexts, 1);
            backend->close();
            EXPECT_EQ(state.pool_refs, 1);
            EXPECT_EQ(state.contexts, 0);
        }
        EXPECT_EQ(state.devices, 1);
        EXPECT_EQ(state.pools, 1);
        settings.width = 1280;
        settings.height = 720;
        ASSERT_TRUE(backend->open(settings));
        EXPECT_EQ(state.devices, 1);
        EXPECT_EQ(state.pools, 2);
        EXPECT_EQ(state.frames.width, 1280);
        EXPECT_EQ(state.frames.height, 720);
        backend->release_resources();
        EXPECT_EQ(state.pool_refs, 0);
        EXPECT_EQ(state.device_refs, 0);
        ASSERT_TRUE(backend->open(settings));
        EXPECT_EQ(state.devices, 2);
        EXPECT_EQ(state.pools, 3);
    }

    TEST_F(VaapiEncoderTest, FailedPoolInitializationIsReleasedAndRetried) {
        auto backend = create_platform_h264_backend("vaapi:/dev/dri/renderD128", fake_api());
        state.fail_pool = true;
        EXPECT_FALSE(backend->open(settings));
        EXPECT_EQ(state.pool_refs, 0);
        state.fail_pool = false;
        ASSERT_TRUE(backend->open(settings));
        EXPECT_EQ(state.devices, 1);
        EXPECT_EQ(state.pools, 2);
    }
} // namespace
