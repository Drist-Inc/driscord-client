#include "decode_test_frames.hpp"
#include "media/media_config.hpp"
#include "media/types.hpp"
#include "media/video/codecs/ffmpeg_decoder.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/gpu/frame_reader.hpp"
#include "media/video/gpu/linux/ffmpeg_frames.hpp"

#include "modules/video_coding/include/video_error_codes.h"

#define EGL_NO_X11
#define MESA_EGL_NO_X11_HEADERS
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>

#include <dlfcn.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using namespace test_util;

    struct Case {
        LinuxDecodeBackend backend;
        VideoCodec codec;
    };

    const char* backend_name(LinuxDecodeBackend backend) {
        return backend == LinuxDecodeBackend::Cuda ? "CUDA" : "VA-API";
    }

    std::vector<int64_t> render_nodes() {
        std::vector<std::filesystem::path> paths;
        std::error_code error;
        for (auto entry = std::filesystem::directory_iterator("/dev/dri", error);
             !error && entry != std::filesystem::directory_iterator();
             entry.increment(error)) {
            if (entry->path().filename().string().starts_with("renderD"))
                paths.push_back(entry->path());
        }
        std::ranges::sort(paths);
        std::vector<int64_t> nodes;
        for (const auto& path : paths) {
            if (const auto node = device_number(path))
                nodes.push_back(node);
        }
        return nodes;
    }

    bool decodes(const DecodeSupport& support, VideoCodec codec) {
        return codec == VideoCodec::Av1 ? support.av1 : support.h264;
    }

    bool any_hardware_decoder() {
        static const bool found = std::ranges::any_of(render_nodes(), [](int64_t node) {
            const auto support = hardware_decode_support(node);
            return support.av1 || support.h264;
        });
        return found;
    }

    void* egl_library() {
        static void* library = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
        return library;
    }

    void (*gl_proc(const char* name))() {
        static const auto get = reinterpret_cast<decltype(&::eglGetProcAddress)>(
            egl_library() ? dlsym(egl_library(), "eglGetProcAddress") : nullptr);
        void* found = get ? reinterpret_cast<void*>(get(name)) : nullptr;
        return reinterpret_cast<void (*)()>(found || !egl_library() ? found : dlsym(egl_library(), name));
    }

    template<class T>
    T function(const char* name) {
        return reinterpret_cast<T>(gl_proc(name));
    }

    EGLDisplay device_display(int64_t node) {
        const auto query_devices = function<PFNEGLQUERYDEVICESEXTPROC>("eglQueryDevicesEXT");
        const auto query_device = function<PFNEGLQUERYDEVICESTRINGEXTPROC>("eglQueryDeviceStringEXT");
        const auto platform_display = function<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT");
        const auto initialize = function<decltype(&::eglInitialize)>("eglInitialize");
        std::array<EGLDeviceEXT, 16> devices{};
        EGLint count = 0;
        if (!query_devices || !query_device || !platform_display || !initialize ||
            !query_devices(static_cast<EGLint>(devices.size()), devices.data(), &count))
            return EGL_NO_DISPLAY;
        for (EGLint index = 0; index < count; ++index) {
            const char* render = query_device(devices[static_cast<size_t>(index)], EGL_DRM_RENDER_NODE_FILE_EXT);
            const char* card = query_device(devices[static_cast<size_t>(index)], EGL_DRM_DEVICE_FILE_EXT);
            const auto from_card = card ? render_node_of_device(device_number(card)) : std::nullopt;
            if ((render ? device_number(render) : from_card ? device_number(*from_card) : 0) != node)
                continue;
            EGLDisplay display =
                platform_display(EGL_PLATFORM_DEVICE_EXT, devices[static_cast<size_t>(index)], nullptr);
            EGLint major = 0;
            EGLint minor = 0;
            if (display != EGL_NO_DISPLAY && initialize(display, &major, &minor))
                return display;
        }
        return EGL_NO_DISPLAY;
    }

    class Context {
    public:
        explicit Context(EGLDisplay display)
            : display_(display) {
            const auto bind = function<decltype(&::eglBindAPI)>("eglBindAPI");
            const auto create = function<decltype(&::eglCreateContext)>("eglCreateContext");
            const auto make_current = function<decltype(&::eglMakeCurrent)>("eglMakeCurrent");
            if (!bind || !create || !make_current || !bind(EGL_OPENGL_API))
                return;
            context_ = create(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, nullptr);
            if (context_ != EGL_NO_CONTEXT && !make_current(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context_))
                destroy();
        }
        ~Context() { destroy(); }
        Context(const Context&) = delete;
        Context& operator=(const Context&) = delete;

        [[nodiscard]] bool current() const { return context_ != EGL_NO_CONTEXT; }

    private:
        void destroy() {
            if (context_ == EGL_NO_CONTEXT)
                return;
            function<decltype(&::eglMakeCurrent)>(
                "eglMakeCurrent")(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            function<decltype(&::eglDestroyContext)>("eglDestroyContext")(display_, context_);
            context_ = EGL_NO_CONTEXT;
        }

        EGLDisplay display_;
        EGLContext context_ = EGL_NO_CONTEXT;
    };

    struct Sample {
        int y = 0;
        int u = 0;
        int v = 0;
    };

    struct Planes {
        int width = 0;
        std::vector<uint8_t> luma;
        std::vector<uint8_t> chroma;

        [[nodiscard]] Sample at(int x, int y) const {
            const auto* uv = chroma.data() + static_cast<size_t>(y / 2) * width + static_cast<size_t>(x / 2) * 2;
            return {luma[static_cast<size_t>(y) * width + x], uv[0], uv[1]};
        }
    };

    std::optional<Planes> download(const GpuFrameRead& read, const GpuVideoFrameView& view) {
        const auto bind = function<decltype(&::glBindTexture)>("glBindTexture");
        const auto image = function<decltype(&::glGetTexImage)>("glGetTexImage");
        const auto store = function<decltype(&::glPixelStorei)>("glPixelStorei");
        const auto error = function<decltype(&::glGetError)>("glGetError");
        if (!bind || !image || !store || !error)
            return std::nullopt;
        const auto size = static_cast<size_t>(view.texture_width()) * static_cast<size_t>(view.texture_height());
        Planes planes{view.texture_width(), std::vector<uint8_t>(size), std::vector<uint8_t>(size / 2)};
        const auto textures = read.textures();
        store(GL_PACK_ALIGNMENT, 1);
        bind(GL_TEXTURE_2D, static_cast<GLuint>(textures[0]));
        image(GL_TEXTURE_2D, 0, GL_RED, GL_UNSIGNED_BYTE, planes.luma.data());
        bind(GL_TEXTURE_2D, static_cast<GLuint>(textures[1]));
        image(GL_TEXTURE_2D, 0, GL_RG, GL_UNSIGNED_BYTE, planes.chroma.data());
        bind(GL_TEXTURE_2D, 0);
        if (error() != GL_NO_ERROR)
            return std::nullopt;
        return planes;
    }

    Sample cpu_sample(const DecodedVideoFrameView& frame, int x, int y) {
        const auto* chroma = frame.u + static_cast<size_t>(y / 2) * frame.u_stride + static_cast<size_t>(x / 2) * 2;
        return {frame.y[static_cast<size_t>(y) * frame.y_stride + x], chroma[0], chroma[1]};
    }

    class FfmpegGpuLinux : public testing::TestWithParam<Case> {
    protected:
        void SetUp() override {
            api = load_ffmpeg_api();
            if (!api)
                GTEST_SKIP() << "Linux GPU decode unavailable: FFmpeg libraries are missing";
            if (!any_hardware_decoder())
                GTEST_SKIP() << "Linux GPU decode unavailable: no render node decodes AV1 or H.264";
            const auto nodes = render_nodes();
            const auto found = std::ranges::find_if(nodes, [&](int64_t candidate) {
                return decode_backend(candidate) == GetParam().backend;
            });
            if (found == nodes.end())
                GTEST_SKIP() << "no " << backend_name(GetParam().backend) << " render node";
            node = *found;
            support = hardware_decode_support(node);
            if (!decodes(support, GetParam().codec))
                GTEST_SKIP() << backend_name(GetParam().backend) << " cannot decode " << codec_name();
        }

        [[nodiscard]] const char* codec_name() const { return GetParam().codec == VideoCodec::Av1 ? "AV1" : "H264"; }
        [[nodiscard]] const char* decoder_name() const {
            return GetParam().backend == LinuxDecodeBackend::Cuda ? "NVDEC" : "VAAPI";
        }

        std::vector<webrtc::EncodedImage> encode(int width, int height, int count) const {
            return test_util::encode(GetParam().codec, width, height, count);
        }

        std::unique_ptr<webrtc::VideoDecoder> decoder() {
            auto created = create_ffmpeg_decoder(api, GetParam().codec, create_decode_frames(api, node));
            if (!created)
                return nullptr;
            webrtc::VideoDecoder::Settings settings;
            settings.set_codec_type(GetParam().codec == VideoCodec::Av1 ? webrtc::kVideoCodecAV1
                                                                        : webrtc::kVideoCodecH264);
            return created->Configure(settings) ? std::move(created) : nullptr;
        }

        std::shared_ptr<const FfmpegApi> api;
        int64_t node = 0;
        DecodeSupport support;
    };

    TEST_P(FfmpegGpuLinux, ProbeReportsTheRenderNodeDecoder) {
        EXPECT_TRUE(support.h264);
        auto hardware =
            std::make_shared<HardwareEncoding>([] { return load_nvenc_api(); },
                                               true,
                                               [](int64_t adapter) { return hardware_decode_support(adapter); });
        hardware->set_encoder("auto");
        hardware->set_render_adapter(node);
        EXPECT_EQ(hardware->decode_support(), support);
    }

    TEST_P(FfmpegGpuLinux, DecodesPixelsTimestampsAndColour) {
        std::vector<std::array<int, 2>> sizes{{640, 480}, {1920, 1080}, {640, 480}};
        if (GetParam().codec == VideoCodec::Av1)
            sizes.push_back({1365, 767});
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        EXPECT_EQ(decoding->GetDecoderInfo().implementation_name, decoder_name());
        DecodedSink sink;
        ASSERT_EQ(decoding->RegisterDecodeCompleteCallback(&sink), WEBRTC_VIDEO_CODEC_OK);
        int decoded = 0;
        for (const auto& [width, height] : sizes) {
            SCOPED_TRACE(testing::Message() << width << "x" << height);
            const auto images = encode(width, height, 30);
            if (images.empty())
                GTEST_SKIP() << "the SDK has no " << codec_name() << " encoder";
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
                EXPECT_EQ(view.frame->backend(),
                          GetParam().backend == LinuxDecodeBackend::Cuda ? GpuFrameBackend::Cuda
                                                                         : GpuFrameBackend::Vaapi);
                expect_bands(frame);
                ASSERT_FALSE(HasFailure());
            }
            decoded += static_cast<int>(images.size());
            EXPECT_EQ(sink.count, decoded);
        }
    }

    TEST_P(FfmpegGpuLinux, HeldFramesDoNotStarveTheDecoder) {
        const auto images = encode(1920, 1080, 40);
        if (images.empty())
            GTEST_SKIP() << "the SDK has no " << codec_name() << " encoder";
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        sink.hold = true;
        decoding->RegisterDecodeCompleteCallback(&sink);
        for (const auto& image : images) ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
        ASSERT_EQ(sink.held.size(), images.size());
        expect_bands(sink.held.front());
        expect_bands(sink.held.back());
    }

    TEST_P(FfmpegGpuLinux, FramesOutliveTheDecoder) {
        const auto images = encode(1920, 1080, 3);
        if (images.empty())
            GTEST_SKIP() << "the SDK has no " << codec_name() << " encoder";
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

    TEST_P(FfmpegGpuLinux, GlReaderSamplesWhatReadBackReturns) {
        const auto images = encode(1920, 1080, 40);
        if (images.empty())
            GTEST_SKIP() << "the SDK has no " << codec_name() << " encoder";
        const EGLDisplay display = device_display(node);
        if (display == EGL_NO_DISPLAY)
            GTEST_SKIP() << "no EGL device display for the render node";
        const Context context(display);
        ASSERT_TRUE(context.current());
        EXPECT_EQ(gl_render_adapter(display, gl_proc), node);
        auto reader = GpuFrameReader::create(display, gl_proc);
        ASSERT_TRUE(reader);
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        decoding->RegisterDecodeCompleteCallback(&sink);
        const auto finish = function<decltype(&::glFinish)>("glFinish");
        std::set<std::array<uint64_t, 2>> pairs;
        for (const auto& image : images) {
            ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
            const auto view = view_of(*sink.last);
            const auto cpu = read_back(view);
            ASSERT_TRUE(cpu);
            auto read = reader->read(view);
            ASSERT_TRUE(read);
            const auto textures = read->textures();
            pairs.insert({textures.luma, textures.chroma});
            const auto planes = download(*read, view);
            ASSERT_TRUE(planes);
            for (const auto [x, y] : std::array<std::array<int, 2>, 3>{{{960, 135}, {960, 945}, {17, 3}}}) {
                const auto sampled = planes->at(x, y);
                const auto expected = cpu_sample(*cpu, x, y);
                EXPECT_EQ(sampled.y, expected.y);
                EXPECT_EQ(sampled.u, expected.u);
                EXPECT_EQ(sampled.v, expected.v);
            }
            read.reset();
            finish();
        }
        EXPECT_LE(pairs.size(), kGpuReadTextures);
        reader.reset();
    }

    TEST_P(FfmpegGpuLinux, TwoContextsOnTwoThreadsReadTheSameFrames) {
        const auto images = encode(1920, 1080, 12);
        if (images.empty())
            GTEST_SKIP() << "the SDK has no " << codec_name() << " encoder";
        const EGLDisplay display = device_display(node);
        if (display == EGL_NO_DISPLAY)
            GTEST_SKIP() << "no EGL device display for the render node";
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        sink.hold = true;
        decoding->RegisterDecodeCompleteCallback(&sink);
        for (const auto& image : images) ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
        const auto read = [&](int& matched) {
            const Context context(display);
            if (!context.current())
                return;
            auto reader = GpuFrameReader::create(display, gl_proc);
            for (size_t pass = 0; reader && pass < 2; ++pass) {
                for (const auto& frame : sink.held) {
                    const auto view = view_of(frame);
                    auto reading = reader->read(view);
                    const auto planes = reading ? download(*reading, view) : std::nullopt;
                    if (planes && std::abs(planes->at(960, 135).y - top_of(frame.rtp_timestamp())) <= 8)
                        ++matched;
                }
            }
            reader.reset();
        };
        int first = 0;
        int second = 0;
        std::thread one(read, std::ref(first));
        std::thread two(read, std::ref(second));
        one.join();
        two.join();
        EXPECT_EQ(first, static_cast<int>(2 * sink.held.size()));
        EXPECT_EQ(second, static_cast<int>(2 * sink.held.size()));
    }

    INSTANTIATE_TEST_SUITE_P(Backends,
                             FfmpegGpuLinux,
                             testing::Values(Case{LinuxDecodeBackend::Vaapi, VideoCodec::Av1},
                                             Case{LinuxDecodeBackend::Vaapi, VideoCodec::H264},
                                             Case{LinuxDecodeBackend::Cuda, VideoCodec::Av1},
                                             Case{LinuxDecodeBackend::Cuda, VideoCodec::H264}),
                             [](const testing::TestParamInfo<Case>& info) {
                                 return std::string(info.param.backend == LinuxDecodeBackend::Cuda ? "Cuda" : "Vaapi") +
                                        (info.param.codec == VideoCodec::Av1 ? "Av1" : "H264");
                             });
} // namespace
