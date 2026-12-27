#include "media/media_config.hpp"
#include "media/types.hpp"
#include "media/video/codecs/hwvideo_bridge.hpp"
#include "media/video/gpu/linux/vaapi_dmabuf_converter.hpp"
#include "media/video/gpu/linux/vaapi_frames.hpp"
#include "media/video/screen/dcapture_bridge.hpp"

#include "api/make_ref_counted.h"

#include <drm_fourcc.h>
#include <gtest/gtest.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using Type = webrtc::VideoFrameBuffer::Type;

    int make_temp_fd(size_t bytes = 4096) {
        int fds[2]{-1, -1};
        if (::pipe(fds) != 0)
            return -1;
        ::close(fds[1]);
        (void) bytes;
        return fds[0];
    }

    struct FakeSurface {
        unsigned int width = 0;
        unsigned int height = 0;
        unsigned int rt_format = 0;
        bool imported = false;
        std::vector<uint8_t> nv12;
        std::vector<uint8_t> bgra;
    };

    struct FakeVaapi {
        VADisplay display = reinterpret_cast<VADisplay>(0x5641);
        VASurfaceID next_surface = 100;
        VABufferID next_buffer = 500;
        VAImageID next_image = 900;
        std::map<VASurfaceID, FakeSurface> surfaces;
        std::map<VAImageID, std::pair<VASurfaceID, VABufferID>> images;
        std::map<VABufferID, std::vector<uint8_t>> buffers;
        int configs_created = 0;
        int configs_destroyed = 0;
        int contexts_created = 0;
        int contexts_destroyed = 0;
        int terminated = 0;
        int exports = 0;
        int vpp_renders = 0;
        int syncs = 0;
        int derive_calls = 0;
        int get_image_calls = 0;
        int thumbnail_surfaces_created = 0;
        bool export_separate_only = false;
        bool fail_export = false;
        bool fail_import = false;
        bool fail_vpp_render = false;
        bool fail_derive_image = false;
        bool fail_thumbnail_surface = false;
        VAProcPipelineParameterBuffer last_vpp_params{};
        VARectangle last_src_rect{};
        VARectangle last_dst_rect{};
        VADRMPRIMESurfaceDescriptor last_import_desc{};
    };

    FakeVaapi* g_va = nullptr;

    uint8_t luma_at(int x, int y) { return static_cast<uint8_t>((x + 3 * y) & 0xff); }
    uint8_t cb_at(int x, int y) { return static_cast<uint8_t>(40 + x + y); }
    uint8_t cr_at(int x, int y) { return static_cast<uint8_t>(200 - x - y); }

    void paint_nv12(FakeSurface& s) {
        const size_t w = s.width;
        const size_t h = s.height;
        s.nv12.assign(w * h * 3 / 2, 0);
        for (size_t y = 0; y < h; ++y) {
            for (size_t x = 0; x < w; ++x) s.nv12[y * w + x] = luma_at(static_cast<int>(x), static_cast<int>(y));
        }
        uint8_t* uv = s.nv12.data() + w * h;
        for (size_t y = 0; y < h / 2; ++y) {
            for (size_t x = 0; x < w / 2; ++x) {
                uv[y * w + 2 * x] = cb_at(static_cast<int>(x), static_cast<int>(y));
                uv[y * w + 2 * x + 1] = cr_at(static_cast<int>(x), static_cast<int>(y));
            }
        }
    }

    std::shared_ptr<const VaapiApi> fake_vaapi_api() {
        auto api = std::make_shared<VaapiApi>();
        api->vaGetDisplayDRM = [](int) -> VADisplay { return g_va->display; };
        api->vaInitialize = [](VADisplay, int* major, int* minor) -> VAStatus {
            *major = 1;
            *minor = 20;
            return VA_STATUS_SUCCESS;
        };
        api->vaTerminate = [](VADisplay) -> VAStatus {
            ++g_va->terminated;
            return VA_STATUS_SUCCESS;
        };
        api->vaErrorStr = [](VAStatus) -> const char* { return "fake_va_error"; };
        api->vaCreateConfig = [](VADisplay, VAProfile, VAEntrypoint, VAConfigAttrib*, int, VAConfigID* id) -> VAStatus {
            ++g_va->configs_created;
            *id = 1;
            return VA_STATUS_SUCCESS;
        };
        api->vaDestroyConfig = [](VADisplay, VAConfigID) -> VAStatus {
            ++g_va->configs_destroyed;
            return VA_STATUS_SUCCESS;
        };
        api->vaCreateContext =
            [](VADisplay, VAConfigID, int, int, int, VASurfaceID*, int, VAContextID* id) -> VAStatus {
            ++g_va->contexts_created;
            *id = 2;
            return VA_STATUS_SUCCESS;
        };
        api->vaDestroyContext = [](VADisplay, VAContextID) -> VAStatus {
            ++g_va->contexts_destroyed;
            return VA_STATUS_SUCCESS;
        };
        api->vaCreateSurfaces = [](VADisplay,
                                   unsigned int format,
                                   unsigned int width,
                                   unsigned int height,
                                   VASurfaceID* surfaces,
                                   unsigned int num_surfaces,
                                   VASurfaceAttrib* attrib_list,
                                   unsigned int num_attribs) -> VAStatus {
            bool is_import = false;
            for (unsigned int i = 0; i < num_attribs; ++i) {
                if (attrib_list[i].type == VASurfaceAttribExternalBufferDescriptor && attrib_list[i].value.value.p) {
                    is_import = true;
                    g_va->last_import_desc =
                        *static_cast<const VADRMPRIMESurfaceDescriptor*>(attrib_list[i].value.value.p);
                }
            }
            if (is_import && g_va->fail_import)
                return VA_STATUS_ERROR_UNSUPPORTED_MEMORY_TYPE;
            if (!is_import && format == VA_RT_FORMAT_RGB32) {
                if (g_va->fail_thumbnail_surface)
                    return VA_STATUS_ERROR_OPERATION_FAILED;
                ++g_va->thumbnail_surfaces_created;
            }
            for (unsigned int i = 0; i < num_surfaces; ++i) {
                const VASurfaceID id = g_va->next_surface++;
                FakeSurface surf{
                    .width = width,
                    .height = height,
                    .rt_format = format,
                    .imported = is_import,
                    .nv12 = {},
                    .bgra = {},
                };
                if (!is_import && format == VA_RT_FORMAT_YUV420)
                    paint_nv12(surf);
                else if (!is_import && format == VA_RT_FORMAT_RGB32)
                    surf.bgra.assign(static_cast<size_t>(width) * height * 4, 0x77);
                g_va->surfaces.emplace(id, std::move(surf));
                surfaces[i] = id;
            }
            return VA_STATUS_SUCCESS;
        };
        api->vaDestroySurfaces = [](VADisplay, VASurfaceID* surfaces, int num_surfaces) -> VAStatus {
            for (int i = 0; i < num_surfaces; ++i) g_va->surfaces.erase(surfaces[i]);
            return VA_STATUS_SUCCESS;
        };
        api->vaExportSurfaceHandle =
            [](VADisplay, VASurfaceID surface, uint32_t mem_type, uint32_t flags, void* descriptor) -> VAStatus {
            ++g_va->exports;
            if (g_va->fail_export || mem_type != VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2)
                return VA_STATUS_ERROR_OPERATION_FAILED;
            const auto it = g_va->surfaces.find(surface);
            if (it == g_va->surfaces.end())
                return VA_STATUS_ERROR_INVALID_SURFACE;
            if (g_va->export_separate_only && (flags & VA_EXPORT_SURFACE_COMPOSED_LAYERS) != 0)
                return VA_STATUS_ERROR_OPERATION_FAILED;

            auto* desc = static_cast<VADRMPRIMESurfaceDescriptor*>(descriptor);
            *desc = {};
            const uint32_t w = it->second.width;
            const uint32_t h = it->second.height;
            desc->fourcc = VA_FOURCC_NV12;
            desc->width = w;
            desc->height = h;
            desc->num_objects = 1;
            desc->objects[0].fd = make_temp_fd();
            desc->objects[0].size = w * h * 3 / 2;
            desc->objects[0].drm_format_modifier = DRM_FORMAT_MOD_LINEAR;

            if ((flags & VA_EXPORT_SURFACE_SEPARATE_LAYERS) != 0) {
                desc->num_layers = 2;
                desc->layers[0].drm_format = DRM_FORMAT_R8;
                desc->layers[0].num_planes = 1;
                desc->layers[0].object_index[0] = 0;
                desc->layers[0].offset[0] = 0;
                desc->layers[0].pitch[0] = w;
                desc->layers[1].drm_format = DRM_FORMAT_GR88;
                desc->layers[1].num_planes = 1;
                desc->layers[1].object_index[0] = 0;
                desc->layers[1].offset[0] = w * h;
                desc->layers[1].pitch[0] = w;
            } else {
                desc->num_layers = 1;
                desc->layers[0].drm_format = DRM_FORMAT_NV12;
                desc->layers[0].num_planes = 2;
                desc->layers[0].object_index[0] = 0;
                desc->layers[0].offset[0] = 0;
                desc->layers[0].pitch[0] = w;
                desc->layers[0].object_index[1] = 0;
                desc->layers[0].offset[1] = w * h;
                desc->layers[0].pitch[1] = w;
            }
            return VA_STATUS_SUCCESS;
        };
        api->vaCreateBuffer = [](VADisplay,
                                 VAContextID,
                                 VABufferType type,
                                 unsigned int size,
                                 unsigned int,
                                 void* data,
                                 VABufferID* buf_id) -> VAStatus {
            const VABufferID id = g_va->next_buffer++;
            if (type == VAProcPipelineParameterBufferType && data && size >= sizeof(VAProcPipelineParameterBuffer)) {
                const auto* params = static_cast<const VAProcPipelineParameterBuffer*>(data);
                g_va->last_vpp_params = *params;
                if (params->surface_region)
                    g_va->last_src_rect = *params->surface_region;
                if (params->output_region)
                    g_va->last_dst_rect = *params->output_region;
            }
            g_va->buffers.emplace(id, std::vector<uint8_t>{});
            *buf_id = id;
            return VA_STATUS_SUCCESS;
        };
        api->vaDestroyBuffer = [](VADisplay, VABufferID buf_id) -> VAStatus {
            g_va->buffers.erase(buf_id);
            return VA_STATUS_SUCCESS;
        };
        api->vaBeginPicture = [](VADisplay, VAContextID, VASurfaceID) -> VAStatus { return VA_STATUS_SUCCESS; };
        api->vaRenderPicture = [](VADisplay, VAContextID, VABufferID*, int) -> VAStatus {
            ++g_va->vpp_renders;
            return g_va->fail_vpp_render ? VA_STATUS_ERROR_OPERATION_FAILED : VA_STATUS_SUCCESS;
        };
        api->vaEndPicture = [](VADisplay, VAContextID) -> VAStatus { return VA_STATUS_SUCCESS; };
        api->vaSyncSurface = [](VADisplay, VASurfaceID) -> VAStatus {
            ++g_va->syncs;
            return VA_STATUS_SUCCESS;
        };
        api->vaDeriveImage = [](VADisplay, VASurfaceID surface, VAImage* image) -> VAStatus {
            ++g_va->derive_calls;
            if (g_va->fail_derive_image)
                return VA_STATUS_ERROR_OPERATION_FAILED;
            const auto it = g_va->surfaces.find(surface);
            if (it == g_va->surfaces.end())
                return VA_STATUS_ERROR_INVALID_SURFACE;
            const auto& surf = it->second;
            *image = {};
            image->image_id = g_va->next_image++;
            image->buf = g_va->next_buffer++;
            image->width = static_cast<unsigned short>(surf.width);
            image->height = static_cast<unsigned short>(surf.height);
            if (surf.rt_format == VA_RT_FORMAT_YUV420) {
                image->format.fourcc = VA_FOURCC_NV12;
                image->num_planes = 2;
                image->pitches[0] = surf.width;
                image->pitches[1] = surf.width;
                image->offsets[0] = 0;
                image->offsets[1] = surf.width * surf.height;
                g_va->buffers[image->buf] = surf.nv12;
            } else {
                image->format.fourcc = VA_FOURCC_BGRX;
                image->num_planes = 1;
                image->pitches[0] = surf.width * 4;
                image->offsets[0] = 0;
                g_va->buffers[image->buf] = surf.bgra;
            }
            g_va->images[image->image_id] = {surface, image->buf};
            return VA_STATUS_SUCCESS;
        };
        api->vaCreateImage = [](VADisplay, VAImageFormat* fmt, int width, int height, VAImage* image) -> VAStatus {
            *image = {};
            image->image_id = g_va->next_image++;
            image->buf = g_va->next_buffer++;
            image->format = *fmt;
            image->width = static_cast<unsigned short>(width);
            image->height = static_cast<unsigned short>(height);
            if (fmt->fourcc == VA_FOURCC_NV12) {
                image->num_planes = 2;
                image->pitches[0] = static_cast<unsigned int>(width);
                image->pitches[1] = static_cast<unsigned int>(width);
                image->offsets[0] = 0;
                image->offsets[1] = static_cast<unsigned int>(width * height);
                g_va->buffers[image->buf].assign(static_cast<size_t>(width) * height * 3 / 2, 0);
            } else {
                image->num_planes = 1;
                image->pitches[0] = static_cast<unsigned int>(width * 4);
                image->offsets[0] = 0;
                g_va->buffers[image->buf].assign(static_cast<size_t>(width) * height * 4, 0);
            }
            g_va->images[image->image_id] = {VA_INVALID_SURFACE, image->buf};
            return VA_STATUS_SUCCESS;
        };
        api->vaGetImage =
            [](VADisplay, VASurfaceID surface, int, int, unsigned int, unsigned int, VAImageID image_id) -> VAStatus {
            ++g_va->get_image_calls;
            const auto sit = g_va->surfaces.find(surface);
            const auto iit = g_va->images.find(image_id);
            if (sit == g_va->surfaces.end() || iit == g_va->images.end())
                return VA_STATUS_ERROR_INVALID_SURFACE;
            g_va->buffers[iit->second.second] =
                sit->second.rt_format == VA_RT_FORMAT_YUV420 ? sit->second.nv12 : sit->second.bgra;
            return VA_STATUS_SUCCESS;
        };
        api->vaDestroyImage = [](VADisplay, VAImageID image_id) -> VAStatus {
            if (const auto it = g_va->images.find(image_id); it != g_va->images.end()) {
                g_va->buffers.erase(it->second.second);
                g_va->images.erase(it);
            }
            return VA_STATUS_SUCCESS;
        };
        api->vaMapBuffer = [](VADisplay, VABufferID buf_id, void** pbuf) -> VAStatus {
            const auto it = g_va->buffers.find(buf_id);
            if (it == g_va->buffers.end())
                return VA_STATUS_ERROR_INVALID_BUFFER;
            *pbuf = it->second.data();
            return VA_STATUS_SUCCESS;
        };
        api->vaUnmapBuffer = [](VADisplay, VABufferID) -> VAStatus { return VA_STATUS_SUCCESS; };
        return api;
    }

    class FakeHwVideoEncoder final : public ::hwvideo::EncoderBackend {
    public:
        bool native_input(const ::hwvideo::FrameInput& frame) const override {
            return frame.native.valid() && frame.native.kind == ::hwvideo::NativeFrameKind::DmaBuf &&
                   frame.native.dmabuf && ::hwvideo::valid_dmabuf_nv12_desc(*frame.native.dmabuf) &&
                   frame.native.dmabuf->width == frame.width && frame.native.dmabuf->height == frame.height;
        }
        bool deliver_later(::hwvideo::EncodedOutput) override { return false; }
        std::expected<void, ::hwvideo::EncoderFault> open(const ::hwvideo::EncoderSettings&) override { return {}; }
        std::expected<::hwvideo::EncodedPacket, ::hwvideo::EncoderFault>
        encode(const ::hwvideo::FrameInput& frame, uint32_t, bool key) override {
            last_input = frame;
            return ::hwvideo::EncodedPacket{{0x00, 0x00, 0x00, 0x01, 0x65}, key};
        }
        std::expected<::hwvideo::RateChange, ::hwvideo::EncoderFault> set_rates(uint32_t, double) override {
            return ::hwvideo::RateChange::Applied;
        }
        void close() override {}
        std::string name() const override { return "Fake VA-API"; }
        bool trusted_rate_control() const override { return true; }

        ::hwvideo::FrameInput last_input{};
    };

    class VaapiFramesFake : public testing::Test {
    protected:
        void SetUp() override { g_va = &state; }
        void TearDown() override { g_va = nullptr; }

        std::shared_ptr<VaapiDevice> make_device() { return VaapiDevice::adopt(fake_vaapi_api(), state.display, -1); }

        FakeVaapi state;
    };

    TEST_F(VaapiFramesFake, PoolHandsOutEachSlotOnceAndCleansUpOnLastRelease) {
        {
            auto device = make_device();
            auto created = VaapiNv12Pool::create(device, 64, 32, kCaptureTextureSlots);
            ASSERT_TRUE(created) << created.error();
            const auto pool = *created;

            std::vector<std::shared_ptr<const VaapiNv12Slot>> slots;
            for (size_t i = 0; i < kCaptureTextureSlots; ++i) {
                slots.push_back(pool->acquire());
                ASSERT_TRUE(slots.back());
                EXPECT_EQ(slots.back()->index, i);
                EXPECT_TRUE(::hwvideo::valid_dmabuf_nv12_desc(slots.back()->dmabuf));
                EXPECT_EQ(slots.back()->dmabuf.width, 64);
                EXPECT_EQ(slots.back()->dmabuf.height, 32);
            }
            EXPECT_FALSE(pool->acquire());

            const auto full = pool->metrics();
            EXPECT_EQ(full.allocations, kCaptureTextureSlots);
            EXPECT_EQ(full.live_buffers, kCaptureTextureSlots);
            EXPECT_EQ(full.occupied_slots, kCaptureTextureSlots);
            EXPECT_EQ(full.peak_occupied_slots, kCaptureTextureSlots);
            EXPECT_EQ(full.no_free_slot, 1U);

            auto shared = slots[2];
            slots[2].reset();
            EXPECT_EQ(pool->metrics().occupied_slots, kCaptureTextureSlots);
            shared.reset();
            EXPECT_EQ(pool->metrics().occupied_slots, kCaptureTextureSlots - 1);

            const auto reused = pool->acquire();
            ASSERT_TRUE(reused);
            EXPECT_EQ(reused->index, 2U);

            slots.clear();
            EXPECT_EQ(pool->metrics().occupied_slots, 1U);
            EXPECT_EQ(state.surfaces.size(), kCaptureTextureSlots);
        }
        EXPECT_TRUE(state.surfaces.empty());
        EXPECT_EQ(state.terminated, 1);

        EXPECT_FALSE(VaapiNv12Pool::create(make_device(), 63, 32, 2));
        EXPECT_FALSE(VaapiNv12Pool::create(make_device(), 64, 32, 0));
    }

    TEST_F(VaapiFramesFake, PoolFallsBackToSeparateLayersAndRejectsExportFailure) {
        state.export_separate_only = true;
        {
            auto created = VaapiNv12Pool::create(make_device(), 64, 32, 2);
            ASSERT_TRUE(created) << created.error();
            auto slot = (*created)->acquire();
            ASSERT_TRUE(slot);
            EXPECT_TRUE(::hwvideo::valid_dmabuf_nv12_desc(slot->dmabuf));
            EXPECT_EQ(slot->dmabuf.plane_count, 2);
            EXPECT_EQ(slot->dmabuf.planes[1].offset, 64U * 32U);
        }
        EXPECT_TRUE(state.surfaces.empty());

        state.fail_export = true;
        EXPECT_FALSE(VaapiNv12Pool::create(make_device(), 64, 32, 2));
        EXPECT_TRUE(state.surfaces.empty());
    }

    TEST_F(VaapiFramesFake, ReadBackSupportsDeriveAndGetImageFallbackAndCrop) {
        constexpr int kWidth = 64;
        constexpr int kHeight = 32;
        const auto pool = *VaapiNv12Pool::create(make_device(), kWidth, kHeight, 2);
        auto slot = pool->acquire();
        auto buffer = webrtc::make_ref_counted<VaapiFrameBuffer>(pool,
                                                                 slot,
                                                                 TextureView{{0, 0, kWidth, kHeight}, kWidth, kHeight});

        ASSERT_TRUE(VaapiFrameBuffer::from(*buffer));
        EXPECT_TRUE(buffer->whole());
        EXPECT_EQ(buffer->type(), Type::kNative);

        auto types = std::array{Type::kNV12};
        const auto mapped = buffer->GetMappedFrameBuffer(types);
        ASSERT_TRUE(mapped);
        ASSERT_EQ(mapped->type(), Type::kNV12);
        const auto* nv12 = mapped->GetNV12();
        EXPECT_EQ(nv12->width(), kWidth);
        EXPECT_EQ(nv12->DataY()[5 * nv12->StrideY() + 7], luma_at(7, 5));
        EXPECT_EQ(nv12->DataUV()[3 * nv12->StrideUV() + 2 * 9], cb_at(9, 3));
        EXPECT_EQ(nv12->DataUV()[3 * nv12->StrideUV() + 2 * 9 + 1], cr_at(9, 3));
        EXPECT_EQ(state.derive_calls, 1);
        EXPECT_EQ(state.get_image_calls, 0);

        const auto i420 = buffer->ToI420();
        ASSERT_TRUE(i420);
        EXPECT_EQ(i420->DataY()[31 * i420->StrideY() + 63], luma_at(63, 31));
        EXPECT_EQ(i420->DataU()[15 * i420->StrideU() + 31], cb_at(31, 15));
        EXPECT_EQ(i420->DataV()[15 * i420->StrideV() + 31], cr_at(31, 15));

        state.fail_derive_image = true;
        const auto cropped = buffer->CropAndScale(8, 4, 32, 16, 32, 16);
        ASSERT_TRUE(cropped);
        EXPECT_FALSE(VaapiFrameBuffer::from(*cropped)->whole());
        const auto crop = cropped->GetMappedFrameBuffer(types);
        ASSERT_TRUE(crop);
        EXPECT_EQ(state.get_image_calls, 1);
        const auto* crop_nv12 = crop->GetNV12();
        EXPECT_EQ(crop_nv12->width(), 32);
        EXPECT_EQ(crop_nv12->height(), 16);
        EXPECT_EQ(crop_nv12->DataY()[0], luma_at(8, 4));
        EXPECT_EQ(crop_nv12->DataY()[15 * crop_nv12->StrideY() + 31], luma_at(39, 19));
        EXPECT_EQ(crop_nv12->DataUV()[0], cb_at(4, 2));
        EXPECT_EQ(crop_nv12->DataUV()[1], cr_at(4, 2));
    }

    TEST_F(VaapiFramesFake, ConverterValidatesInputsConvertsAndHandlesFallbacks) {
        auto created = create_vaapi_dmabuf_converter(make_device());
        ASSERT_TRUE(created) << created.error();
        auto& converter = **created;

        const int input_fd = make_temp_fd();
        ASSERT_GE(input_fd, 0);
        struct FdGuard {
            int fd;
            ~FdGuard() { ::close(fd); }
        } fd_guard{input_fd};

        DmaBufFrame frame{
            .drm_format = DRM_FORMAT_XRGB8888,
            .modifier = DRM_FORMAT_MOD_LINEAR,
            .buffer_size = {128, 64},
            .content = {16, 8, 96, 48},
            .planes = {{input_fd, 0, 128 * 4}},
        };

        // Geometry / descriptor validation failures.
        EXPECT_FALSE(converter.convert(frame, {63, 32}, nullptr));
        EXPECT_FALSE(converter.convert(frame, {0, 32}, nullptr));
        DmaBufFrame bad_fmt = frame;
        bad_fmt.drm_format = DRM_FORMAT_RGB565;
        EXPECT_FALSE(converter.convert(bad_fmt, {64, 32}, nullptr));
        DmaBufFrame empty_content = frame;
        empty_content.content = {200, 200, 16, 16};
        EXPECT_FALSE(converter.convert(empty_content, {64, 32}, nullptr));

        // Normal conversion without thumbnail.
        auto converted = converter.convert(frame, {64, 32}, nullptr);
        ASSERT_TRUE(converted) << converted.error();
        ASSERT_TRUE(*converted);
        const auto* vaapi_fb = VaapiFrameBuffer::from(**converted);
        ASSERT_NE(vaapi_fb, nullptr);
        EXPECT_TRUE(vaapi_fb->whole());
        EXPECT_EQ(vaapi_fb->width(), 64);
        EXPECT_EQ(vaapi_fb->height(), 32);
        EXPECT_EQ(state.thumbnail_surfaces_created, 0);
        EXPECT_EQ(state.last_import_desc.fourcc, VA_FOURCC_BGRX);
        EXPECT_EQ(state.last_src_rect.x, 16);
        EXPECT_EQ(state.last_src_rect.y, 8);
        EXPECT_EQ(state.last_src_rect.width, 96);
        EXPECT_EQ(state.last_src_rect.height, 48);
        EXPECT_EQ(state.last_dst_rect.width, 64);
        EXPECT_EQ(state.last_dst_rect.height, 32);
        EXPECT_EQ(state.last_vpp_params.output_color_standard, VAProcColorStandardBT709);
        EXPECT_EQ(state.last_vpp_params.output_color_properties.color_range, VA_SOURCE_RANGE_REDUCED);

        // Pool exhaustion returns empty refptr (NoSlot).
        std::vector<webrtc::scoped_refptr<webrtc::VideoFrameBuffer>> held;
        held.push_back(*converted);
        for (size_t i = 1; i < kCaptureTextureSlots; ++i) {
            auto next = converter.convert(frame, {64, 32}, nullptr);
            ASSERT_TRUE(next) << next.error();
            ASSERT_TRUE(*next);
            held.push_back(*next);
        }
        auto exhausted = converter.convert(frame, {64, 32}, nullptr);
        ASSERT_TRUE(exhausted);
        EXPECT_FALSE(*exhausted);
        held.clear();

        // Optional thumbnail readback only when thumbnail != nullptr.
        BgraVideoFrameView thumb{};
        auto with_thumb = converter.convert(frame, {64, 32}, &thumb);
        ASSERT_TRUE(with_thumb) << with_thumb.error();
        ASSERT_TRUE(*with_thumb);
        EXPECT_EQ(state.thumbnail_surfaces_created, 1);
        ASSERT_NE(thumb.data, nullptr);
        EXPECT_GT(thumb.width, 0);
        EXPECT_GT(thumb.height, 0);
        EXPECT_EQ(thumb.stride, thumb.width * 4);
        EXPECT_TRUE(thumb.keep_alive);

        // Thumbnail failure must not fail the main NV12 conversion.
        state.fail_thumbnail_surface = true;
        BgraVideoFrameView skipped_thumb{};
        auto resize_frame = frame;
        resize_frame.content = {0, 0, 128, 64};
        auto with_failed_thumb = converter.convert(resize_frame, {128, 64}, &skipped_thumb);
        ASSERT_TRUE(with_failed_thumb) << with_failed_thumb.error();
        ASSERT_TRUE(*with_failed_thumb);
        EXPECT_EQ(skipped_thumb.data, nullptr);
        state.fail_thumbnail_surface = false;

        // Import failure (e.g. unsupported modifier) and VPP failure return errors for SHM fallback.
        state.fail_import = true;
        EXPECT_FALSE(converter.convert(frame, {128, 64}, nullptr));
        state.fail_import = false;

        state.fail_vpp_render = true;
        EXPECT_FALSE(converter.convert(frame, {128, 64}, nullptr));
        state.fail_vpp_render = false;
    }

    TEST_F(VaapiFramesFake, HwVideoBridgeFeedsVaapiFrameBufferZeroCopyDmaBuf) {
        const auto pool = *VaapiNv12Pool::create(make_device(), 64, 32, 1);
        auto slot = pool->acquire();
        auto buffer =
            webrtc::make_ref_counted<VaapiFrameBuffer>(pool, std::move(slot), TextureView{{0, 0, 64, 32}, 64, 32});

        auto fake_backend = std::make_shared<FakeHwVideoEncoder>();
        auto bridge = wrap_hwvideo_encoder(fake_backend);
        ASSERT_TRUE(bridge);
        EXPECT_TRUE(bridge->native_input(*buffer));

        auto cropped = buffer->CropAndScale(0, 0, 32, 16, 32, 16);
        ASSERT_TRUE(cropped);
        EXPECT_FALSE(bridge->native_input(*cropped));

        EncoderSettings settings{VideoCodec::H264, false, 64, 32, 1000000, 30.0, {}, true};
        ASSERT_TRUE(bridge->open(settings));

        auto encoded = bridge->encode(*buffer, 90000, true);
        ASSERT_TRUE(encoded) << encoded.error().message;
        EXPECT_TRUE(encoded->key);
        EXPECT_EQ(fake_backend->last_input.native.kind, ::hwvideo::NativeFrameKind::DmaBuf);
        ASSERT_TRUE(fake_backend->last_input.native.dmabuf.has_value());
        EXPECT_TRUE(::hwvideo::valid_dmabuf_nv12_desc(*fake_backend->last_input.native.dmabuf));
        ASSERT_TRUE(fake_backend->last_input.native.owner);

        // Slot stays busy while encoder retains owner, even after VaapiFrameBuffer is dropped.
        buffer = nullptr;
        cropped = nullptr;
        EXPECT_FALSE(pool->acquire());

        fake_backend->last_input = {};
        EXPECT_TRUE(pool->acquire());
    }

} // namespace
