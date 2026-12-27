#include "media/media_config.hpp"
#include "media/types.hpp"
#include "media/video/codecs/platform_h264.hpp"
#include "media/video/gpu/linux/cuda_dmabuf_converter.hpp"
#include "media/video/gpu/linux/cuda_frames.hpp"
#include "media/video/gpu/linux/ffmpeg_frames.hpp"
#include "media/video/gpu/linux/vaapi_dmabuf_converter.hpp"
#include "media/video/gpu/linux/vaapi_frames.hpp"

#include "api/make_ref_counted.h"

#include <chrono>
#include <iostream>

#define EGL_NO_X11
#define MESA_EGL_NO_X11_HEADERS
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <drm_fourcc.h>
#include <fcntl.h>
#include <gbm.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using Type = webrtc::VideoFrameBuffer::Type;

    struct Ycc {
        double y = 0;
        double cb = 0;
        double cr = 0;
    };

    Ycc bt709_limited(uint32_t pixel) {
        const double r = (pixel >> 16) & 0xff;
        const double g = (pixel >> 8) & 0xff;
        const double b = pixel & 0xff;
        return {16 + 0.1826 * r + 0.6142 * g + 0.0620 * b,
                128 - 0.1006 * r - 0.3386 * g + 0.4392 * b,
                128 + 0.4392 * r - 0.3989 * g - 0.0403 * b};
    }

    constexpr std::array<uint32_t, 8>
        kBars{0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0x000000};

    class Bo {
    public:
        Bo(gbm_device* device, int width, int height, uint32_t flags)
            : bo_(gbm_bo_create(device,
                                static_cast<uint32_t>(width),
                                static_cast<uint32_t>(height),
                                GBM_FORMAT_XRGB8888,
                                flags))
            , width_(width)
            , height_(height) {}
        ~Bo() {
            for (const int fd : fds_) close(fd);
            if (bo_)
                gbm_bo_destroy(bo_);
        }
        Bo(const Bo&) = delete;
        Bo& operator=(const Bo&) = delete;

        [[nodiscard]] bool created() const { return bo_ != nullptr; }

        [[nodiscard]] bool fill(const std::function<uint32_t(int, int)>& pixel) {
            uint32_t stride = 0;
            void* mapping = nullptr;
            auto* data = static_cast<uint8_t*>(gbm_bo_map(bo_,
                                                          0,
                                                          0,
                                                          static_cast<uint32_t>(width_),
                                                          static_cast<uint32_t>(height_),
                                                          GBM_BO_TRANSFER_WRITE,
                                                          &stride,
                                                          &mapping));
            if (!data)
                return modifier() != DRM_FORMAT_MOD_LINEAR && upload(pixel);
            for (int y = 0; y < height_; ++y) {
                auto* row = reinterpret_cast<uint32_t*>(data + static_cast<size_t>(y) * stride);
                for (int x = 0; x < width_; ++x) row[x] = pixel(x, y);
            }
            gbm_bo_unmap(bo_, mapping);
            return true;
        }

        [[nodiscard]] DmaBufFrame frame(const PixelRect& content) {
            DmaBufFrame frame;
            frame.drm_format = DRM_FORMAT_XRGB8888;
            frame.modifier = gbm_bo_get_modifier(bo_);
            frame.buffer_size = FrameSize{width_, height_};
            frame.content = content;
            for (int plane = 0; plane < gbm_bo_get_plane_count(bo_); ++plane) {
                if (fds_.size() <= static_cast<size_t>(plane))
                    fds_.push_back(gbm_bo_get_fd_for_plane(bo_, plane));
                frame.planes.push_back(DmaBufPlane{
                    .fd = fds_[static_cast<size_t>(plane)],
                    .offset = gbm_bo_get_offset(bo_, plane),
                    .stride = gbm_bo_get_stride_for_plane(bo_, plane),
                });
            }
            return frame;
        }

        [[nodiscard]] uint64_t modifier() const { return gbm_bo_get_modifier(bo_); }

    private:
        bool upload(const std::function<uint32_t(int, int)>& pixel) {
            const auto buffer = frame(PixelRect{0, 0, width_, height_});
            std::vector<int32_t> attributes{EGL_WIDTH,
                                            width_,
                                            EGL_HEIGHT,
                                            height_,
                                            EGL_LINUX_DRM_FOURCC_EXT,
                                            DRM_FORMAT_XRGB8888};
            for (size_t i = 0; i < buffer.planes.size(); ++i) {
                const auto& plane = buffer.planes[i];
                append_dma_buf_plane(attributes, i, plane.fd, plane.offset, plane.stride, buffer.modifier);
            }
            attributes.push_back(EGL_NONE);
            std::vector<uint32_t> data(static_cast<size_t>(width_) * height_);
            for (int y = 0; y < height_; ++y)
                for (int x = 0; x < width_; ++x) data[static_cast<size_t>(y) * width_ + x] = pixel(x, y);

            const auto create = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
            const auto destroy = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
            const auto bind =
                reinterpret_cast<void (*)(GLenum, void*)>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
            if (!create || !destroy || !bind || !eglBindAPI(EGL_OPENGL_API))
                return false;
            const auto display = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm_bo_get_device(bo_), nullptr);
            if (!eglInitialize(display, nullptr, nullptr))
                return false;
            const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, nullptr);
            bool filled = false;
            if (context && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
                if (auto image = create(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attributes.data())) {
                    GLuint texture = 0;
                    glGenTextures(1, &texture);
                    glBindTexture(GL_TEXTURE_2D, texture);
                    bind(GL_TEXTURE_2D, image);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width_, height_, GL_BGRA, GL_UNSIGNED_BYTE, data.data());
                    glFinish();
                    filled = glGetError() == GL_NO_ERROR;
                    glDeleteTextures(1, &texture);
                    destroy(display, image);
                }
                eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            }
            if (context)
                eglDestroyContext(display, context);
            eglTerminate(display);
            return filled;
        }

        gbm_bo* const bo_;
        const int width_;
        const int height_;
        std::vector<int> fds_;
    };

    struct Nv12 {
        const webrtc::NV12BufferInterface* planes = nullptr;
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> mapped;

        [[nodiscard]] Ycc at(int x, int y) const {
            const auto* uv = planes->DataUV() + (y / 2) * planes->StrideUV() + (x / 2) * 2;
            return {static_cast<double>(planes->DataY()[y * planes->StrideY() + x]),
                    static_cast<double>(uv[0]),
                    static_cast<double>(uv[1])};
        }
    };

    std::optional<Nv12> map_nv12(const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& buffer) {
        auto types = std::array{Type::kNV12};
        auto mapped = buffer->GetMappedFrameBuffer(types);
        if (!mapped || mapped->type() != Type::kNV12)
            return std::nullopt;
        return Nv12{mapped->GetNV12(), mapped};
    }

    void expect_near(const Ycc& actual, const Ycc& expected) {
        EXPECT_NEAR(actual.y, expected.y, 2.0);
        EXPECT_NEAR(actual.cb, expected.cb, 2.0);
        EXPECT_NEAR(actual.cr, expected.cr, 2.0);
    }

    class ScreenGpuLinux : public testing::Test {
    protected:
        void SetUp() override {
            driver = load_cuda_driver();
            int count = 0;
            if (!driver || driver->cu->cuDeviceGetCount(&count) != CUDA_SUCCESS || count == 0)
                GTEST_SKIP() << "Linux GPU capture unavailable: no CUDA device";
            auto created = create_cuda_dmabuf_converter(driver, 0);
            if (!created)
                GTEST_SKIP() << "Linux GPU capture unavailable: " << created.error();
            converter = std::move(*created);
            const auto node = cuda_render_node(*driver, 0);
            ASSERT_TRUE(node);
            fd = open(node->c_str(), O_RDWR | O_CLOEXEC);
            ASSERT_GE(fd, 0);
            device = gbm_create_device(fd);
            ASSERT_TRUE(device);
            for (const auto flags : {GBM_BO_USE_LINEAR, GBM_BO_USE_RENDERING}) {
                Bo probe(device, 64, 64, flags);
                if (!probe.created() || !probe.fill([](int, int) { return 0U; }))
                    continue;
                const auto converted = converter->convert(probe.frame(PixelRect{0, 0, 64, 64}), {64, 64});
                if (!converted && converted.error() == "external-only DMA-BUF modifiers are unsupported")
                    continue;
                ASSERT_TRUE(converted) << converted.error();
                ASSERT_TRUE(*converted);
                buffer_flags = flags;
                return;
            }
            GTEST_SKIP() << "Linux GPU capture unavailable: no writable DMA-BUF supported by the GL sampler";
        }

        void TearDown() override {
            converter.reset();
            if (device)
                gbm_device_destroy(device);
            if (fd >= 0)
                close(fd);
        }

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> convert(Bo& bo, const PixelRect& content, FrameSize target) {
            auto converted = converter->convert(bo.frame(content), target);
            EXPECT_TRUE(converted) << (converted ? "" : converted.error());
            if (!converted)
                return nullptr;
            EXPECT_TRUE(*converted);
            return *converted;
        }

        std::shared_ptr<const CudaDriver> driver;
        std::unique_ptr<DmaBufConverter> converter;
        int fd = -1;
        gbm_device* device = nullptr;
        uint32_t buffer_flags = GBM_BO_USE_LINEAR;
    };

    uint32_t bar(int x, int width) { return kBars[static_cast<size_t>(x * 8 / width)]; }

    void expect_bars(const Nv12& nv12, int first_bar, int bars, int width, int height) {
        const int bar_width = width / bars;
        for (int index = 0; index < bars; ++index) {
            SCOPED_TRACE(testing::Message() << "bar " << first_bar + index);
            expect_near(nv12.at(index * bar_width + bar_width / 2, height / 2),
                        bt709_limited(kBars[static_cast<size_t>(first_bar + index)]));
        }
    }

    TEST_F(ScreenGpuLinux, ReadsBoundedBgraFromTheSameImportAndKeepsTheEncoderSize) {
        Bo bo(device, 1920, 1080, buffer_flags);
        ASSERT_TRUE(bo.created());
        ASSERT_TRUE(bo.fill([](int, int y) { return y < 540 ? 0xFF112233U : 0xFF445566U; }));
        BgraVideoFrameView thumbnail{};
        auto converted = converter->convert(bo.frame(PixelRect{0, 0, 1920, 1080}), {1920, 1080}, &thumbnail);
        ASSERT_TRUE(converted && *converted);
        EXPECT_EQ((*converted)->width(), 1920);
        EXPECT_EQ((*converted)->height(), 1080);
        ASSERT_TRUE(thumbnail.keep_alive);
        ASSERT_NE(thumbnail.data, nullptr);
        ASSERT_EQ(thumbnail.width, kRemotePreviewMaxWidth);
        ASSERT_EQ(thumbnail.height, kRemotePreviewMaxHeight);
        EXPECT_EQ(thumbnail.stride, thumbnail.width * 4);
        EXPECT_EQ(thumbnail.data[0], 0x33);
        EXPECT_EQ(thumbnail.data[1], 0x22);
        EXPECT_EQ(thumbnail.data[2], 0x11);
        EXPECT_EQ(thumbnail.data[3], 0xFF);
        EXPECT_EQ(thumbnail.data[(thumbnail.height - 1) * thumbnail.stride], 0x66);

        BgraVideoFrameView crop{};
        converted = converter->convert(bo.frame(PixelRect{64, 640, 320, 240}), {320, 240}, &crop);
        ASSERT_TRUE(converted && *converted);
        ASSERT_TRUE(crop.keep_alive);
        EXPECT_EQ(crop.width, 320);
        EXPECT_EQ(crop.height, 240);
        EXPECT_EQ(crop.data[0], 0x66);
        EXPECT_EQ(thumbnail.data[0], 0x33);
    }

    TEST_F(ScreenGpuLinux, ConvertsColourBarsFromLinearAndDriverModifierBuffers) {
        constexpr int kWidth = 1920;
        constexpr int kHeight = 1080;
        for (const uint32_t flags : std::array<uint32_t, 2>{GBM_BO_USE_LINEAR, GBM_BO_USE_RENDERING}) {
            if (flags == GBM_BO_USE_LINEAR && buffer_flags != GBM_BO_USE_LINEAR)
                continue;
            Bo bo(device, kWidth, kHeight, flags);
            ASSERT_TRUE(bo.created());
            SCOPED_TRACE(testing::Message() << "modifier 0x" << std::hex << bo.modifier());
            if (!bo.fill([](int x, int) { return bar(x, kWidth); })) {
                ASSERT_NE(flags, buffer_flags) << "the probed buffer must be writable";
                continue;
            }
            const auto buffer = convert(bo, PixelRect{0, 0, kWidth, kHeight}, {kWidth, kHeight});
            ASSERT_TRUE(buffer);
            EXPECT_TRUE(CudaFrameBuffer::from(*buffer)->whole());
            const auto nv12 = map_nv12(buffer);
            ASSERT_TRUE(nv12);
            expect_bars(*nv12, 0, 8, kWidth, kHeight);
        }
    }

    TEST_F(ScreenGpuLinux, ConvertsTheContentRectOnly) {
        constexpr int kWidth = 1920;
        constexpr int kHeight = 1080;
        Bo bo(device, kWidth, kHeight, buffer_flags);
        ASSERT_TRUE(bo.created());
        ASSERT_TRUE(bo.fill([](int x, int) { return bar(x, kWidth); }));
        const auto buffer = convert(bo, PixelRect{480, 270, 960, 540}, {960, 540});
        ASSERT_TRUE(buffer);
        EXPECT_EQ(buffer->width(), 960);
        const auto nv12 = map_nv12(buffer);
        ASSERT_TRUE(nv12);
        expect_bars(*nv12, 2, 4, 960, 540);
    }

    TEST_F(ScreenGpuLinux, BoxAveragesACheckerboardDownTo1080p) {
        constexpr int kWidth = 3840;
        constexpr int kHeight = 2160;
        Bo bo(device, kWidth, kHeight, buffer_flags);
        ASSERT_TRUE(bo.created());
        ASSERT_TRUE(bo.fill([](int x, int y) { return (x + y) % 2 ? 0xffffffU : 0U; }));
        const auto buffer = convert(bo, PixelRect{0, 0, kWidth, kHeight}, {1920, 1080});
        ASSERT_TRUE(buffer);
        const auto nv12 = map_nv12(buffer);
        ASSERT_TRUE(nv12);
        const Ycc grey{16 + 219.0 / 2, 128, 128};
        for (const auto& [x, y] : std::array<std::array<int, 2>, 4>{{{0, 0}, {960, 540}, {1919, 1079}, {333, 777}}}) {
            SCOPED_TRACE(testing::Message() << x << "," << y);
            expect_near(nv12->at(x, y), grey);
        }
    }

    TEST_F(ScreenGpuLinux, GpuViewReadsBackTheSamePicture) {
        constexpr int kWidth = 1280;
        constexpr int kHeight = 720;
        Bo bo(device, kWidth, kHeight, buffer_flags);
        ASSERT_TRUE(bo.created());
        ASSERT_TRUE(bo.fill([](int x, int y) { return bar(x, kWidth) ^ static_cast<uint32_t>((y & 0x3f) << 2); }));
        const auto buffer = convert(bo, PixelRect{0, 0, kWidth, kHeight}, {kWidth, kHeight});
        ASSERT_TRUE(buffer);
        const auto nv12 = map_nv12(buffer);
        ASSERT_TRUE(nv12);
        const auto view = CudaFrameBuffer::from(*buffer)->gpu_view(42);
        EXPECT_EQ(view.width, kWidth);
        EXPECT_EQ(view.height, kHeight);
        const auto pixels = read_back(view);
        ASSERT_TRUE(pixels);
        for (int y = 0; y < kHeight; ++y) {
            ASSERT_EQ(std::memcmp(pixels->y + static_cast<size_t>(y) * pixels->y_stride,
                                  nv12->planes->DataY() + static_cast<size_t>(y) * nv12->planes->StrideY(),
                                  kWidth),
                      0)
                << "luma row " << y;
        }
        for (int y = 0; y < kHeight / 2; ++y) {
            ASSERT_EQ(std::memcmp(pixels->u + static_cast<size_t>(y) * pixels->u_stride,
                                  nv12->planes->DataUV() + static_cast<size_t>(y) * nv12->planes->StrideUV(),
                                  kWidth),
                      0)
                << "chroma row " << y;
        }
    }

    class VaapiScreenGpuLinux : public testing::Test {
    protected:
        void SetUp() override {
            const auto encoders = platform_h264_encoders();
            for (const auto& info : encoders) {
                if (info.id.starts_with("vaapi:/dev/dri/renderD")) {
                    encoder_id = info.id;
                    render_node = info.id.substr(6);
                    break;
                }
            }
            if (render_node.empty()) {
                std::error_code ec;
                for (const auto& entry : std::filesystem::directory_iterator("/dev/dri", ec)) {
                    if (entry.path().filename().string().starts_with("renderD")) {
                        render_node = entry.path().string();
                        break;
                    }
                }
            }
            if (render_node.empty())
                GTEST_SKIP() << "Linux GPU capture unavailable: no VA-API render node";
            auto created = create_vaapi_dmabuf_converter(render_node);
            if (!created)
                GTEST_SKIP() << "Linux GPU capture unavailable: " << created.error();
            converter = std::move(*created);
            fd = open(render_node.c_str(), O_RDWR | O_CLOEXEC);
            ASSERT_GE(fd, 0);
            device = gbm_create_device(fd);
            ASSERT_TRUE(device);
            for (const auto flags : {GBM_BO_USE_LINEAR, GBM_BO_USE_RENDERING}) {
                Bo probe(device, 64, 64, flags);
                if (!probe.created() || !probe.fill([](int, int) { return 0U; }))
                    continue;
                const auto converted = converter->convert(probe.frame(PixelRect{0, 0, 64, 64}), {64, 64});
                if (!converted)
                    continue;
                ASSERT_TRUE(*converted);
                buffer_flags = flags;
                return;
            }
            GTEST_SKIP() << "Linux GPU capture unavailable: no writable DMA-BUF supported by VA-API VPP";
        }

        void TearDown() override {
            converter.reset();
            if (device)
                gbm_device_destroy(device);
            if (fd >= 0)
                close(fd);
        }

        std::string encoder_id;
        std::string render_node;
        std::unique_ptr<DmaBufConverter> converter;
        int fd = -1;
        gbm_device* device = nullptr;
        uint32_t buffer_flags = GBM_BO_USE_LINEAR;
    };

    TEST_F(VaapiScreenGpuLinux, ConvertsColourBarsContentRectAndThumbnail) {
        constexpr int kWidth = 1920;
        constexpr int kHeight = 1080;
        Bo bo(device, kWidth, kHeight, buffer_flags);
        ASSERT_TRUE(bo.created());
        ASSERT_TRUE(bo.fill([](int x, int) { return bar(x, kWidth); }));

        BgraVideoFrameView thumbnail{};
        auto converted = converter->convert(bo.frame(PixelRect{0, 0, kWidth, kHeight}), {kWidth, kHeight}, &thumbnail);
        ASSERT_TRUE(converted) << converted.error();
        ASSERT_TRUE(*converted);
        const auto* vaapi = VaapiFrameBuffer::from(**converted);
        ASSERT_NE(vaapi, nullptr);
        EXPECT_TRUE(vaapi->whole());
        EXPECT_TRUE(::hwvideo::valid_dmabuf_nv12_desc(vaapi->dmabuf_desc()));

        const auto nv12 = map_nv12(*converted);
        ASSERT_TRUE(nv12);
        expect_bars(*nv12, 0, 8, kWidth, kHeight);

        ASSERT_NE(thumbnail.data, nullptr);
        ASSERT_TRUE(thumbnail.keep_alive);
        EXPECT_EQ(thumbnail.width, kRemotePreviewMaxWidth);
        EXPECT_EQ(thumbnail.height, kRemotePreviewMaxHeight);
        EXPECT_EQ(thumbnail.stride, thumbnail.width * 4);

        auto cropped = converter->convert(bo.frame(PixelRect{480, 270, 960, 540}), {960, 540}, nullptr);
        ASSERT_TRUE(cropped) << cropped.error();
        ASSERT_TRUE(*cropped);
        const auto crop_nv12 = map_nv12(*cropped);
        ASSERT_TRUE(crop_nv12);
        expect_bars(*crop_nv12, 2, 4, 960, 540);
    }

    TEST_F(VaapiScreenGpuLinux, EncodesZeroCopyDmaBufWithVaapiH264) {
        if (encoder_id.empty())
            GTEST_SKIP() << "Linux GPU capture unavailable: no VA-API H.264 encoder (FFmpeg 7)";
        constexpr int kWidth = 1920;
        constexpr int kHeight = 1080;
        constexpr int kFrames = 30;
        Bo bo(device, kWidth, kHeight, buffer_flags);
        ASSERT_TRUE(bo.created());
        ASSERT_TRUE(bo.fill([](int x, int) { return bar(x, kWidth); }));

        auto backend = create_platform_h264_backend(encoder_id);
        ASSERT_TRUE(backend);

        const EncoderSettings settings{
            .codec = VideoCodec::H264,
            .h264_main = true,
            .width = kWidth,
            .height = kHeight,
            .bitrate = 4'000'000,
            .fps = 60.0,
            .colour = {},
            .native = true,
        };
        auto opened = backend->open(settings);
        ASSERT_TRUE(opened) << opened.error().message;

        std::vector<double> vpp_ms;
        std::vector<double> enc_ms;
        vpp_ms.reserve(kFrames);
        enc_ms.reserve(kFrames);
        size_t total_bytes = 0;

        for (int i = 0; i < kFrames; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            auto converted = converter->convert(bo.frame(PixelRect{0, 0, kWidth, kHeight}), {kWidth, kHeight}, nullptr);
            const auto t1 = std::chrono::steady_clock::now();
            ASSERT_TRUE(converted) << converted.error();
            ASSERT_TRUE(*converted);
            ASSERT_TRUE(backend->native_input(**converted));

            auto encoded = backend->encode(**converted, static_cast<uint32_t>(i * 1500), i == 0);
            const auto t2 = std::chrono::steady_clock::now();
            ASSERT_TRUE(encoded) << encoded.error().message;
            ASSERT_TRUE(encoded->data);
            EXPECT_GT(encoded->data->size(), 0U);
            if (i == 0)
                EXPECT_TRUE(encoded->key);
            total_bytes += encoded->data->size();
            vpp_ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
            enc_ms.push_back(std::chrono::duration<double, std::milli>(t2 - t1).count());
        }

        const auto avg = [](const std::vector<double>& v) {
            double s = 0;
            for (double x : v) s += x;
            return s / static_cast<double>(v.size());
        };
        std::sort(vpp_ms.begin(), vpp_ms.end());
        std::sort(enc_ms.begin(), enc_ms.end());
        std::cout << "[VAAPI_DMABUF_BENCH] node=" << render_node << " frames=" << kFrames << " size=" << kWidth << "x"
                  << kHeight << " total_bytes=" << total_bytes << " vpp_avg_ms=" << avg(vpp_ms)
                  << " vpp_p50_ms=" << vpp_ms[kFrames / 2] << " vpp_p95_ms=" << vpp_ms[(kFrames * 95) / 100]
                  << " enc_avg_ms=" << avg(enc_ms) << " enc_p50_ms=" << enc_ms[kFrames / 2]
                  << " enc_p95_ms=" << enc_ms[(kFrames * 95) / 100] << "\n";
    }

} // namespace
