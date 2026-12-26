#include "media/media_config.hpp"
#include "media/types.hpp"
#include "media/video/codecs/ffmpeg_api.hpp"
#include "media/video/codecs/ffmpeg_decoder.hpp"
#include "media/video/gpu/frame_reader.hpp"
#include "media/video/gpu/linux/ffmpeg_frames.hpp"
#include "media/video/gpu/readback_buffers.hpp"

extern "C" {
#include <libavutil/hwcontext_cuda.h>
}

#define EGL_NO_X11
#define MESA_EGL_NO_X11_HEADERS
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>

#include <gtest/gtest.h>

#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;

    constexpr uint32_t kR8 = 0x20203852;
    constexpr uint32_t kGr88 = 0x38385247;
    constexpr uint64_t kInvalidModifier = 0x00ffffffffffffffULL;
    constexpr uint64_t kGen12Ccs = (1ULL << 56) | 6;

    AVDRMFrameDescriptor nv12_descriptor(int fd, uint64_t modifier, int planes) {
        AVDRMFrameDescriptor frame{};
        frame.nb_objects = 1;
        frame.objects[0] = {fd, 16 << 20, modifier};
        frame.nb_layers = 2;
        frame.layers[0].format = kR8;
        frame.layers[1].format = kGr88;
        for (int layer = 0; layer < 2; ++layer) {
            frame.layers[layer].nb_planes = planes;
            for (int plane = 0; plane < planes; ++plane)
                frame.layers[layer].planes[plane] = {0, layer * (8 << 20) + plane * (4 << 20), 2048 + plane * 128};
        }
        return frame;
    }

    std::map<int32_t, int32_t> attributes_of(const std::vector<int32_t>& list) {
        std::map<int32_t, int32_t> attributes;
        EXPECT_FALSE(list.empty());
        EXPECT_EQ(list.size() % 2, 1U);
        EXPECT_EQ(list.back(), EGL_NONE);
        for (size_t index = 0; index + 1 < list.size(); index += 2)
            EXPECT_TRUE(attributes.emplace(list[index], list[index + 1]).second) << list[index];
        return attributes;
    }

    TEST(DmaBufAttributes, LinearLayersImportOnePlaneEachWithTheModifier) {
        const auto frame = nv12_descriptor(7, 0, 1);
        auto luma = attributes_of(dma_buf_image_attributes(frame, 0, 1920, 1080));
        EXPECT_EQ(luma[EGL_LINUX_DRM_FOURCC_EXT], static_cast<int32_t>(kR8));
        EXPECT_EQ(luma[EGL_WIDTH], 1920);
        EXPECT_EQ(luma[EGL_HEIGHT], 1080);
        EXPECT_EQ(luma[EGL_DMA_BUF_PLANE0_FD_EXT], 7);
        EXPECT_EQ(luma[EGL_DMA_BUF_PLANE0_OFFSET_EXT], 0);
        EXPECT_EQ(luma[EGL_DMA_BUF_PLANE0_PITCH_EXT], 2048);
        EXPECT_EQ(luma[EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT], 0);
        EXPECT_EQ(luma[EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT], 0);
        EXPECT_FALSE(luma.contains(EGL_DMA_BUF_PLANE1_FD_EXT));
        auto chroma = attributes_of(dma_buf_image_attributes(frame, 1, 1920, 1080));
        EXPECT_EQ(chroma[EGL_LINUX_DRM_FOURCC_EXT], static_cast<int32_t>(kGr88));
        EXPECT_EQ(chroma[EGL_WIDTH], 960);
        EXPECT_EQ(chroma[EGL_HEIGHT], 540);
        EXPECT_EQ(chroma[EGL_DMA_BUF_PLANE0_OFFSET_EXT], 8 << 20);
    }

    TEST(DmaBufAttributes, CompressedLayersCarryTheModifierOnEveryPlane) {
        const auto frame = nv12_descriptor(9, kGen12Ccs, 2);
        for (int layer = 0; layer < 2; ++layer) {
            auto attributes = attributes_of(dma_buf_image_attributes(frame, layer, 3840, 2160));
            EXPECT_EQ(attributes[EGL_DMA_BUF_PLANE0_FD_EXT], 9);
            EXPECT_EQ(attributes[EGL_DMA_BUF_PLANE1_FD_EXT], 9);
            EXPECT_EQ(attributes[EGL_DMA_BUF_PLANE1_OFFSET_EXT], layer * (8 << 20) + (4 << 20));
            EXPECT_EQ(attributes[EGL_DMA_BUF_PLANE1_PITCH_EXT], 2176);
            for (const auto [low, high] :
                 {std::pair{EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT},
                  std::pair{EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT}}) {
                EXPECT_EQ(attributes[low], 6);
                EXPECT_EQ(attributes[high], 1 << 24);
            }
        }
    }

    TEST(DmaBufAttributes, InvalidModifierIsLeftOut) {
        const auto attributes =
            attributes_of(dma_buf_image_attributes(nv12_descriptor(3, kInvalidModifier, 1), 0, 64, 64));
        EXPECT_FALSE(attributes.contains(EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT));
        EXPECT_FALSE(attributes.contains(EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT));
    }

    TEST(DmaBufAttributes, OddSizesRoundUpToTheTexture) {
        const auto frame = nv12_descriptor(3, 0, 1);
        auto luma = attributes_of(dma_buf_image_attributes(frame, 0, 1365, 767));
        auto chroma = attributes_of(dma_buf_image_attributes(frame, 1, 1365, 767));
        EXPECT_EQ(luma[EGL_WIDTH], 1366);
        EXPECT_EQ(luma[EGL_HEIGHT], 768);
        EXPECT_EQ(chroma[EGL_WIDTH], 683);
        EXPECT_EQ(chroma[EGL_HEIGHT], 384);
    }

    TEST(DmaBufAttributes, RejectsLayoutsItCannotSample) {
        auto three = nv12_descriptor(3, 0, 1);
        three.nb_layers = 3;
        EXPECT_TRUE(dma_buf_image_attributes(three, 0, 64, 64).empty());
        auto composed = nv12_descriptor(3, 0, 1);
        composed.nb_layers = 1;
        EXPECT_TRUE(dma_buf_image_attributes(composed, 0, 64, 64).empty());
        auto p010 = nv12_descriptor(3, 0, 1);
        p010.layers[0].format = 0x20363152;
        EXPECT_TRUE(dma_buf_image_attributes(p010, 0, 64, 64).empty());
        auto swapped = nv12_descriptor(3, 0, 1);
        std::swap(swapped.layers[0], swapped.layers[1]);
        EXPECT_TRUE(dma_buf_image_attributes(swapped, 0, 64, 64).empty());
        auto stray = nv12_descriptor(3, 0, 1);
        stray.layers[1].planes[0].object_index = 1;
        EXPECT_TRUE(dma_buf_image_attributes(stray, 1, 64, 64).empty());
        auto empty = nv12_descriptor(3, 0, 1);
        empty.layers[0].nb_planes = 0;
        EXPECT_TRUE(dma_buf_image_attributes(empty, 0, 64, 64).empty());
        EXPECT_TRUE(dma_buf_image_attributes(nv12_descriptor(3, 0, 1), 2, 64, 64).empty());
    }

    class FakeSysfs : public testing::Test {
    protected:
        void SetUp() override {
            root = std::filesystem::temp_directory_path() /
                   ("driscord-sysfs-" + std::to_string(getpid()) + "-" +
                    testing::UnitTest::GetInstance()->current_test_info()->name());
            std::filesystem::remove_all(root);
        }
        void TearDown() override { std::filesystem::remove_all(root); }

        void write(const std::filesystem::path& file, const std::string& text) const {
            std::filesystem::create_directories((root / file).parent_path());
            std::ofstream(root / file) << text;
        }

        std::filesystem::path pci_device(unsigned minor_number, const std::string& address, unsigned vendor) const {
            const auto device = root / "sys/devices/pci0000:00/0000:00:01.0" / address;
            std::filesystem::create_directories(device / "drm" / ("renderD" + std::to_string(minor_number)));
            std::ofstream(device / "vendor") << "0x" << std::hex << vendor << "\n";
            const auto link = root / "sys/dev/char" / ("226:" + std::to_string(minor_number));
            std::filesystem::create_directories(link);
            std::filesystem::create_directory_symlink(device, link / "device");
            std::filesystem::create_directories(root / "sys/bus/pci/devices");
            std::filesystem::create_directory_symlink(device, root / "sys/bus/pci/devices" / address);
            return device;
        }

        std::filesystem::path root;
    };

    TEST_F(FakeSysfs, RenderNodeVendorChoosesTheBackend) {
        pci_device(128, "0000:01:00.0", 0x10de);
        pci_device(129, "0000:00:02.0", 0x8086);
        pci_device(130, "0000:03:00.0", 0x1002);
        EXPECT_EQ(decode_backend(static_cast<int64_t>(makedev(226, 128)), root), LinuxDecodeBackend::Cuda);
        EXPECT_EQ(decode_backend(static_cast<int64_t>(makedev(226, 129)), root), LinuxDecodeBackend::Vaapi);
        EXPECT_EQ(decode_backend(static_cast<int64_t>(makedev(226, 130)), root), LinuxDecodeBackend::Vaapi);
        EXPECT_EQ(decode_backend(static_cast<int64_t>(makedev(226, 131)), root), LinuxDecodeBackend::None);
        EXPECT_EQ(decode_backend(0, root), LinuxDecodeBackend::None);
    }

    TEST_F(FakeSysfs, VaapiRetriesWithIntelMediaDriverOnXeOnly) {
        const auto path = root / "sys/class/drm/renderD128/device";
        std::filesystem::create_directories(path);
        std::filesystem::create_symlink("/sys/bus/pci/drivers/xe", path / "driver");

        static AVBufferRef device{};
        FfmpegApi api;
        api.av_hwdevice_ctx_create =
            [](AVBufferRef** result, AVHWDeviceType type, const char*, AVDictionary* options, int) {
                EXPECT_EQ(type, AV_HWDEVICE_TYPE_VAAPI);
                if (!options)
                    return -1;
                *result = &device;
                return 0;
            };
        api.av_dict_set = [](AVDictionary** options, const char* key, const char* value, int) {
            EXPECT_STREQ(key, "driver");
            EXPECT_STREQ(value, "iHD");
            *options = reinterpret_cast<AVDictionary*>(&device);
            return 0;
        };
        api.av_dict_free = [](AVDictionary** options) { *options = nullptr; };

        const auto* configured = std::getenv("LIBVA_DRIVER_NAME");
        const auto original = configured ? std::optional(std::string(configured)) : std::nullopt;
        EXPECT_EQ(unsetenv("LIBVA_DRIVER_NAME"), 0);
        EXPECT_EQ(create_vaapi_device(api, "/dev/dri/renderD128", root), &device);
        EXPECT_EQ(create_vaapi_device(api, "/dev/dri/renderD129", root), nullptr);

        EXPECT_EQ(setenv("LIBVA_DRIVER_NAME", "custom", 1), 0);
        EXPECT_EQ(create_vaapi_device(api, "/dev/dri/renderD128", root), nullptr);
        if (original)
            EXPECT_EQ(setenv("LIBVA_DRIVER_NAME", original->c_str(), 1), 0);
        else
            EXPECT_EQ(unsetenv("LIBVA_DRIVER_NAME"), 0);
    }

    TEST_F(FakeSysfs, FindsRenderNodesByDevicePciAddressAndIds) {
        pci_device(128, "0000:0a:00.0", 0x10de);
        const auto node = static_cast<int64_t>(makedev(226, 128));
        EXPECT_EQ(pci_address(node, root), "0000:0a:00.0");
        EXPECT_EQ(render_node_of_device(node, root), std::filesystem::path("/dev/dri/renderD128"));
        EXPECT_EQ(render_node_of_pci("0000:0A:00.0", root), std::filesystem::path("/dev/dri/renderD128"));
        EXPECT_EQ(render_node_of_pci("00000000:0a:00.0", root), std::filesystem::path("/dev/dri/renderD128"));
        EXPECT_FALSE(render_node_of_pci("0000:0b:00.0", root));
        EXPECT_FALSE(render_node_of_pci("renderD128", root));
        write("sys/class/drm/renderD129/device/vendor", "0x8086\n");
        write("sys/class/drm/renderD129/device/device", "0x9a49\n");
        write("sys/class/drm/card1/device/vendor", "0x8086\n");
        write("sys/class/drm/card1/device/device", "0x9a49\n");
        EXPECT_EQ(render_node_of_ids(0x8086, 0x9a49, root), std::filesystem::path("/dev/dri/renderD129"));
        EXPECT_FALSE(render_node_of_ids(0x8086, 0x9a40, root));
        EXPECT_EQ(normalized_pci_address("0000:01:00.0 "), "");
        EXPECT_EQ(normalized_pci_address("0001:65:00.1"), "0001:65:00.1");
    }

    struct FakeFfmpeg {
        int map_result = 0;
        int maps = 0;
        int map_flags = 0;
        bool clone_fails = false;
        int transfer_result = 0;
        const AVFrame* transferred = nullptr;
        int transfer_width = 0;
        int transfer_height = 0;
        AVDRMFrameDescriptor descriptor{};
        std::vector<int> freed;
    };

    FakeFfmpeg* ffmpeg = nullptr;

    std::shared_ptr<const FfmpegApi> fake_api() {
        auto api = std::make_shared<FfmpegApi>();
        api->av_frame_alloc = []() -> AVFrame* { return new AVFrame{}; };
        api->av_frame_free = [](AVFrame** frame) {
            if (!*frame)
                return;
            ffmpeg->freed.push_back((*frame)->format);
            if ((*frame)->format == AV_PIX_FMT_DRM_PRIME)
                delete reinterpret_cast<AVDRMFrameDescriptor*>((*frame)->data[0]);
            if ((*frame)->format == AV_PIX_FMT_NV12)
                delete[] (*frame)->data[0];
            delete *frame;
            *frame = nullptr;
        };
        api->av_frame_clone = [](const AVFrame* frame) -> AVFrame* {
            return ffmpeg->clone_fails ? nullptr : new AVFrame(*frame);
        };
        api->av_hwframe_map = [](AVFrame* destination, const AVFrame* source, int flags) {
            ++ffmpeg->maps;
            ffmpeg->map_flags = flags;
            if (ffmpeg->map_result < 0)
                return ffmpeg->map_result;
            destination->data[0] = reinterpret_cast<uint8_t*>(new AVDRMFrameDescriptor(ffmpeg->descriptor));
            destination->width = source->width;
            destination->height = source->height;
            return 0;
        };
        api->av_frame_get_buffer = [](AVFrame* frame, int) {
            const int stride = frame->width + 64;
            frame->data[0] = new uint8_t[static_cast<size_t>(stride) * frame->height * 3 / 2];
            frame->data[1] = frame->data[0] + static_cast<size_t>(stride) * frame->height;
            frame->linesize[0] = stride;
            frame->linesize[1] = stride;
            return 0;
        };
        api->av_hwframe_transfer_data = [](AVFrame* destination, const AVFrame* source, int) {
            ffmpeg->transferred = source;
            ffmpeg->transfer_width = destination->width;
            ffmpeg->transfer_height = destination->height;
            std::memset(destination->data[0], 77, static_cast<size_t>(destination->linesize[0]) * destination->height);
            return ffmpeg->transfer_result;
        };
        return api;
    }

    class Surface {
    public:
        Surface()
            : fd_(memfd_create("surface", 0)) {}
        ~Surface() { close(fd_); }
        Surface(const Surface&) = delete;
        Surface& operator=(const Surface&) = delete;

        [[nodiscard]] int fd() const { return fd_; }
        [[nodiscard]] uint64_t inode() const {
            struct stat status{};
            fstat(fd_, &status);
            return status.st_ino;
        }

    private:
        const int fd_;
    };

    class VaapiFramesTest : public testing::Test {
    protected:
        void SetUp() override { ffmpeg = &state; }
        void TearDown() override { ffmpeg = nullptr; }

        std::shared_ptr<const GpuFrame> take(const Surface& surface) {
            state.descriptor = nv12_descriptor(surface.fd(), 0, 1);
            AVFrame decoded{};
            decoded.format = AV_PIX_FMT_VAAPI;
            decoded.width = 1365;
            decoded.height = 767;
            return frames->take(decoded);
        }

        static GpuVideoFrameView view(std::shared_ptr<const GpuFrame> frame) {
            return {
                .frame = std::move(frame),
                .width = 1365,
                .height = 767,
                .encoded_width = 1365,
                .encoded_height = 767,
            };
        }

        FakeFfmpeg state;
        std::shared_ptr<const FfmpegApi> api = fake_api();
        std::unique_ptr<FfmpegFrames> frames = create_vaapi_frames(api, "/dev/dri/renderD128");
    };

    TEST_F(VaapiFramesTest, ExportsTheSurfaceAndRetainsItsFrames) {
        EXPECT_STREQ(frames->name(), "VAAPI");
        EXPECT_EQ(frames->format(), AV_PIX_FMT_VAAPI);
        const Surface surface;
        auto frame = take(surface);
        ASSERT_TRUE(frame);
        EXPECT_EQ(frame->backend(), GpuFrameBackend::Vaapi);
        EXPECT_EQ(state.map_flags, AV_HWFRAME_MAP_READ);
        const auto& vaapi = static_cast<const VaapiFrame&>(*frame);
        ASSERT_TRUE(vaapi.descriptor());
        EXPECT_EQ(vaapi.descriptor()->objects[0].fd, surface.fd());
        EXPECT_EQ(vaapi.identity()[0], surface.inode());
        frame.reset();
        EXPECT_EQ(state.freed, (std::vector<int>{AV_PIX_FMT_DRM_PRIME, AV_PIX_FMT_VAAPI}));
    }

    TEST_F(VaapiFramesTest, FailedExportStillDeliversAReadBackFrame) {
        state.map_result = AVERROR(EIO);
        const Surface surface;
        auto first = take(surface);
        ASSERT_TRUE(first);
        EXPECT_FALSE(static_cast<const VaapiFrame&>(*first).descriptor());
        EXPECT_EQ(state.freed, std::vector<int>{AV_PIX_FMT_DRM_PRIME});
        state.map_result = 0;
        auto second = take(surface);
        ASSERT_TRUE(second);
        EXPECT_TRUE(static_cast<const VaapiFrame&>(*second).descriptor());
        EXPECT_EQ(state.maps, 2);
        const auto pixels = read_back(view(second));
        ASSERT_TRUE(pixels);
        EXPECT_EQ(pixels->y[0], 77);
    }

    TEST_F(VaapiFramesTest, CloneFailureDropsTheFrame) {
        state.clone_fails = true;
        const Surface surface;
        EXPECT_FALSE(take(surface));
        EXPECT_EQ(state.freed, std::vector<int>{AV_PIX_FMT_DRM_PRIME});
    }

    TEST_F(VaapiFramesTest, ReadBackTransfersTheEvenTextureSizeAsNv12) {
        const Surface surface;
        const auto frame = take(surface);
        auto pixels = read_back(view(frame));
        ASSERT_TRUE(pixels);
        EXPECT_EQ(state.transfer_width, 1366);
        EXPECT_EQ(state.transfer_height, 768);
        EXPECT_EQ(pixels->format, DecodedVideoFormat::Nv12);
        EXPECT_EQ(pixels->width, 1366);
        EXPECT_EQ(pixels->height, 768);
        EXPECT_EQ(pixels->encoded_width, 1365);
        EXPECT_EQ(pixels->y_stride, 1366 + 64);
        EXPECT_EQ(pixels->u, pixels->y + static_cast<size_t>(1366 + 64) * 768);
        EXPECT_EQ(pixels->y[1365], 77);
        state.freed.clear();
        pixels.reset();
        EXPECT_EQ(state.freed, std::vector<int>{AV_PIX_FMT_NV12});
        state.transfer_result = AVERROR(EIO);
        EXPECT_FALSE(read_back(view(frame)));
    }

    struct FakeCuda {
        std::vector<CUcontext> pushed;
        int pops = 0;
        std::vector<CUDA_MEMCPY2D> copies;
    };

    FakeCuda* cuda_state = nullptr;

    std::shared_ptr<const CudaDriver> fake_cuda() {
        auto driver = std::make_shared<CudaDriver>();
        driver->cu = static_cast<CudaFunctions*>(std::calloc(1, sizeof(CudaFunctions)));
        driver->cu->cuCtxPushCurrent = [](CUcontext context) {
            cuda_state->pushed.push_back(context);
            return CUDA_SUCCESS;
        };
        driver->cu->cuCtxPopCurrent = [](CUcontext*) {
            ++cuda_state->pops;
            return CUDA_SUCCESS;
        };
        driver->cu->cuMemcpy2D = [](const CUDA_MEMCPY2D* copy) {
            cuda_state->copies.push_back(*copy);
            for (size_t row = 0; row < copy->Height; ++row)
                std::memcpy(static_cast<uint8_t*>(copy->dstHost) + row * copy->dstPitch,
                            reinterpret_cast<const uint8_t*>(copy->srcDevice) + row * copy->srcPitch,
                            copy->WidthInBytes);
            return CUDA_SUCCESS;
        };
        return driver;
    }

    TEST(CudaFrameTest, ReadBackCopiesBothPlanesAtTheTextureSize) {
        FakeFfmpeg ffmpeg_state;
        ffmpeg = &ffmpeg_state;
        FakeCuda fake;
        cuda_state = &fake;
        constexpr int kPitch = 1536;
        std::vector<uint8_t> luma(static_cast<size_t>(kPitch) * 768);
        std::vector<uint8_t> chroma(static_cast<size_t>(kPitch) * 384);
        for (size_t row = 0; row < 768; ++row)
            std::memset(luma.data() + row * kPitch, static_cast<int>(row % 200), kPitch);
        std::memset(chroma.data(), 128, chroma.size());
        AVCUDADeviceContext device_context{};
        device_context.cuda_ctx = reinterpret_cast<CUcontext>(0x1234);
        AVHWDeviceContext device{};
        device.hwctx = &device_context;
        AVHWFramesContext pool{};
        pool.device_ctx = &device;
        AVBufferRef pool_reference{};
        pool_reference.data = reinterpret_cast<uint8_t*>(&pool);
        auto* source = new AVFrame{};
        source->format = AV_PIX_FMT_CUDA;
        source->hw_frames_ctx = &pool_reference;
        source->data[0] = luma.data();
        source->data[1] = chroma.data();
        source->linesize[0] = kPitch;
        source->linesize[1] = kPitch;
        {
            const auto frame = nvdec_frame(fake_api(), fake_cuda(), source, ReadbackBuffers{});
            EXPECT_EQ(frame->backend(), GpuFrameBackend::Cuda);
            EXPECT_EQ(frame->context(), reinterpret_cast<CUcontext>(0x1234));
            const auto pixels =
                read_back({.frame = frame, .width = 1365, .height = 767, .encoded_width = 1365, .encoded_height = 767});
            ASSERT_TRUE(pixels);
            EXPECT_EQ(fake.pushed, std::vector<CUcontext>{reinterpret_cast<CUcontext>(0x1234)});
            EXPECT_EQ(fake.pops, 1);
            ASSERT_EQ(fake.copies.size(), 2U);
            EXPECT_EQ(fake.copies[0].Height, 768U);
            EXPECT_EQ(fake.copies[1].Height, 384U);
            EXPECT_EQ(fake.copies[1].WidthInBytes, 1366U);
            EXPECT_EQ(pixels->y_stride, 1366);
            EXPECT_EQ(pixels->y[767 * 1366], 767 % 200);
            EXPECT_EQ(pixels->u[383 * 1366 + 1365], 128);
        }
        EXPECT_EQ(ffmpeg_state.freed, std::vector<int>{AV_PIX_FMT_CUDA});
        cuda_state = nullptr;
        ffmpeg = nullptr;
    }

    struct FakeGl {
        GLuint next_texture = 1;
        size_t generated = 0;
        size_t deleted = 0;
        uintptr_t fences = 0;
        int deleted_fences = 0;
        GLenum wait = GL_ALREADY_SIGNALED;
        int images = 0;
        int destroyed_images = 0;
        EGLint image_error = EGL_SUCCESS;
        std::vector<GLuint> targeted;
        GLuint bound = 0;
        const char* version = "4.6 (Compatibility Profile) Mesa 25.0.0";
        const char* extensions = "GL_ARB_sync GL_OES_EGL_image";
        int renderer_queries = 0;
    };

    FakeGl* gl = nullptr;

    void (*fake_gl_proc(const char* name))() {
        static const std::map<std::string_view, void*> functions{
            {"glGenTextures", reinterpret_cast<void*>(+[](GLsizei count, GLuint* textures) {
                 for (GLsizei index = 0; index < count; ++index) textures[index] = gl->next_texture++;
                 gl->generated += static_cast<size_t>(count);
             })},
            {"glDeleteTextures", reinterpret_cast<void*>(+[](GLsizei count, const GLuint* textures) {
                 for (GLsizei index = 0; index < count; ++index) gl->deleted += textures[index] ? 1 : 0;
             })},
            {"glBindTexture", reinterpret_cast<void*>(+[](GLenum, GLuint texture) { gl->bound = texture; })},
            {"glTexParameteri", reinterpret_cast<void*>(+[](GLenum, GLenum, GLint) {})},
            {"glTexImage2D",
             reinterpret_cast<void*>(
                 +[](GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*) {})},
            {"glFenceSync",
             reinterpret_cast<void*>(+[](GLenum, GLbitfield) { return reinterpret_cast<GLsync>(++gl->fences); })},
            {"glClientWaitSync", reinterpret_cast<void*>(+[](GLsync, GLbitfield, GLuint64) { return gl->wait; })},
            {"glDeleteSync", reinterpret_cast<void*>(+[](GLsync) { ++gl->deleted_fences; })},
            {"glFlush", reinterpret_cast<void*>(+[] {})},
            {"glFinish", reinterpret_cast<void*>(+[] {})},
            {"glGetError", reinterpret_cast<void*>(+[]() -> GLenum { return GL_NO_ERROR; })},
            {"glGetString", reinterpret_cast<void*>(+[](GLenum name) {
                 if (name == GL_VENDOR)
                     return reinterpret_cast<const GLubyte*>("Mesa");
                 return reinterpret_cast<const GLubyte*>(name == GL_VERSION ? gl->version : gl->extensions);
             })},
            {"glXQueryCurrentRendererIntegerMESA", reinterpret_cast<void*>(+[](int, unsigned* value) -> int {
                 ++gl->renderer_queries;
                 *value = 0xffff;
                 return 1;
             })},
            {"eglQueryString", reinterpret_cast<void*>(+[](EGLDisplay, EGLint) {
                 return "EGL_KHR_image_base EGL_EXT_image_dma_buf_import EGL_EXT_image_dma_buf_import_modifiers";
             })},
            {"eglGetError", reinterpret_cast<void*>(+[]() -> EGLint { return gl->image_error; })},
            {"eglCreateImageKHR",
             reinterpret_cast<void*>(+[](EGLDisplay, EGLContext, EGLenum target, EGLClientBuffer, const EGLint*) {
                 EXPECT_EQ(target, static_cast<EGLenum>(EGL_LINUX_DMA_BUF_EXT));
                 if (gl->image_error != EGL_SUCCESS)
                     return EGL_NO_IMAGE_KHR;
                 return reinterpret_cast<EGLImageKHR>(static_cast<uintptr_t>(++gl->images));
             })},
            {"eglDestroyImageKHR", reinterpret_cast<void*>(+[](EGLDisplay, EGLImageKHR) -> EGLBoolean {
                 ++gl->destroyed_images;
                 return EGL_TRUE;
             })},
            {"glEGLImageTargetTexture2DOES",
             reinterpret_cast<void*>(+[](GLenum, void*) { gl->targeted.push_back(gl->bound); })},
        };
        const auto found = functions.find(name);
        return found == functions.end() ? nullptr : reinterpret_cast<void (*)()>(found->second);
    }

    class ReadBackOnlyFrame final : public GpuFrame {
    public:
        ReadBackOnlyFrame()
            : GpuFrame(GpuFrameBackend::ReadBackOnly) {}
        std::optional<DecodedVideoFrameView> read_back(const GpuVideoFrameView&) const override { return std::nullopt; }
    };

    class GlReaderTest : public VaapiFramesTest {
    protected:
        void SetUp() override {
            VaapiFramesTest::SetUp();
            gl = &fake;
        }
        void TearDown() override {
            gl = nullptr;
            VaapiFramesTest::TearDown();
        }

        std::unique_ptr<GpuFrameReader> reader(void* display = reinterpret_cast<void*>(0x1)) const {
            return GpuFrameReader::create(display, fake_gl_proc);
        }

        FakeGl fake;
    };

    TEST_F(GlReaderTest, NeedsSyncObjects) {
        EXPECT_FALSE(GpuFrameReader::create(reinterpret_cast<void*>(0x1), nullptr));
        fake.version = "2.1 Mesa 25.0.0";
        fake.extensions = "GL_OES_EGL_image";
        EXPECT_FALSE(reader());
        fake.extensions = "GL_OES_EGL_image GL_ARB_sync";
        EXPECT_TRUE(reader());
        fake.version = "OpenGL ES 3.2 Mesa 25.0.0";
        fake.extensions = "GL_OES_EGL_image";
        EXPECT_TRUE(reader());
    }

    TEST_F(GlReaderTest, EglWithoutDeviceQueryStillProbesTheCurrentRenderer) {
        EXPECT_EQ(gl_render_adapter(reinterpret_cast<void*>(0x1), fake_gl_proc), 0);
        EXPECT_EQ(fake.renderer_queries, 2);
        EXPECT_EQ(gl_render_adapter(nullptr, nullptr), 0);
    }

    TEST_F(GlReaderTest, ImportsBothLayersOnceAndReusesTheSurfaceTextures) {
        auto gpu = reader();
        ASSERT_TRUE(gpu);
        const Surface surface;
        auto first = take(surface);
        auto read = gpu->read(view(first));
        ASSERT_TRUE(read);
        const auto textures = read->textures();
        EXPECT_NE(textures[0], textures[1]);
        EXPECT_EQ(fake.targeted,
                  (std::vector<GLuint>{static_cast<GLuint>(textures[0]), static_cast<GLuint>(textures[1])}));
        EXPECT_EQ(fake.images, 2);
        EXPECT_EQ(fake.destroyed_images, 2);
        read.reset();
        EXPECT_EQ(fake.fences, 1U);
        const std::weak_ptr<const GpuFrame> lease = first;
        first.reset();
        EXPECT_FALSE(lease.expired());
        const auto second = take(surface);
        const auto again = gpu->read(view(second));
        ASSERT_TRUE(again);
        EXPECT_TRUE(lease.expired());
        EXPECT_EQ(fake.deleted_fences, 1);
        EXPECT_EQ(fake.images, 2);
        EXPECT_EQ(again->textures().luma, textures.luma);
        EXPECT_EQ(again->textures().chroma, textures.chroma);
    }

    TEST_F(GlReaderTest, HoldsTheFrameUntilItsFenceSignals) {
        auto gpu = reader();
        const Surface first_surface;
        const Surface second_surface;
        auto first = take(first_surface);
        const std::weak_ptr<const GpuFrame> lease = first;
        gpu->read(view(std::exchange(first, nullptr))).reset();
        fake.wait = GL_TIMEOUT_EXPIRED;
        auto second = gpu->read(view(take(second_surface)));
        ASSERT_TRUE(second);
        EXPECT_FALSE(lease.expired());
        fake.wait = GL_CONDITION_SATISFIED;
        second.reset();
        const auto third = gpu->read(view(take(first_surface)));
        ASSERT_TRUE(third);
        EXPECT_TRUE(lease.expired());
        EXPECT_EQ(fake.images, 4);
    }

    TEST_F(GlReaderTest, TwoReadsOfOneFrameShareTheTexturesAndOneFence) {
        auto gpu = reader();
        const Surface surface;
        const auto frame = take(surface);
        auto first = gpu->read(view(frame));
        auto second = gpu->read(view(frame));
        ASSERT_TRUE(first);
        ASSERT_TRUE(second);
        EXPECT_EQ(first->textures().luma, second->textures().luma);
        EXPECT_EQ(first->textures().chroma, second->textures().chroma);
        EXPECT_EQ(fake.images, 2);
        first.reset();
        EXPECT_EQ(fake.fences, 0U);
        second.reset();
        EXPECT_EQ(fake.fences, 1U);
    }

    TEST_F(GlReaderTest, RunsOutOfPairsThenRecovers) {
        auto gpu = reader();
        std::vector<std::unique_ptr<Surface>> surfaces;
        std::vector<std::unique_ptr<GpuFrameRead>> reads;
        for (size_t index = 0; index < kGpuReadTextures; ++index) {
            surfaces.push_back(std::make_unique<Surface>());
            reads.push_back(gpu->read(view(take(*surfaces.back()))));
            ASSERT_TRUE(reads.back());
        }
        const Surface extra;
        EXPECT_FALSE(gpu->read(view(take(extra))));
        reads.front().reset();
        const auto recovered = gpu->read(view(take(extra)));
        ASSERT_TRUE(recovered);
        reads.clear();
        gpu.reset();
        EXPECT_GT(fake.deleted, 0U);
    }

    TEST_F(GlReaderTest, DeletesEveryTextureWithTheReader) {
        auto gpu = reader();
        const Surface surface;
        auto read = gpu->read(view(take(surface)));
        ASSERT_TRUE(read);
        gpu.reset();
        EXPECT_EQ(fake.deleted, 0U);
        read.reset();
        EXPECT_EQ(fake.deleted, fake.generated);
    }

    TEST_F(GlReaderTest, BadMatchDisablesImport) {
        auto gpu = reader();
        const Surface first;
        const Surface second;
        fake.image_error = EGL_BAD_MATCH;
        EXPECT_FALSE(gpu->read(view(take(first))));
        fake.image_error = EGL_SUCCESS;
        EXPECT_FALSE(gpu->read(view(take(second))));
        EXPECT_EQ(fake.images, 0);
    }

    TEST_F(GlReaderTest, LeavesUnimportableFramesToReadBack) {
        const Surface surface;
        EXPECT_FALSE(reader(nullptr)->read(view(take(surface))));
        auto gpu = reader();
        EXPECT_FALSE(gpu->read(view(std::make_shared<ReadBackOnlyFrame>())));
        state.map_result = AVERROR(ENOSYS);
        EXPECT_FALSE(gpu->read(view(take(surface))));
        EXPECT_EQ(fake.images, 0);
    }

} // namespace
