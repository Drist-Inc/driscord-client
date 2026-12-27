#include "media/video/gpu/linux/vaapi_dmabuf_converter.hpp"

#include "media/media_config.hpp"

#include "api/make_ref_counted.h"

#include <drm_fourcc.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace driscord::media::detail {
    namespace {
        struct VaInputFormat {
            unsigned int rt_format = 0;
            uint32_t va_fourcc = 0;
            bool is_nv12 = false;
        };

        std::optional<VaInputFormat> map_input_drm_format(uint32_t drm_format) noexcept {
            switch (drm_format) {
                case DRM_FORMAT_XRGB8888:
                    return VaInputFormat{VA_RT_FORMAT_RGB32, VA_FOURCC_BGRX, false};
                case DRM_FORMAT_ARGB8888:
                    return VaInputFormat{VA_RT_FORMAT_RGB32, VA_FOURCC_BGRA, false};
                case DRM_FORMAT_XBGR8888:
                    return VaInputFormat{VA_RT_FORMAT_RGB32, VA_FOURCC_RGBX, false};
                case DRM_FORMAT_ABGR8888:
                    return VaInputFormat{VA_RT_FORMAT_RGB32, VA_FOURCC_RGBA, false};
                case DRM_FORMAT_NV12:
                    return VaInputFormat{VA_RT_FORMAT_YUV420, VA_FOURCC_NV12, true};
                default:
                    return std::nullopt;
            }
        }

        std::string va_status_text(const VaapiApi& api, VAStatus status) {
            if (api.vaErrorStr) {
                if (const char* text = api.vaErrorStr(status))
                    return std::string(text) + " (" + std::to_string(status) + ")";
            }
            return std::to_string(status);
        }

        [[nodiscard]] PixelRect intersect_with_bounds(const PixelRect& rect, FrameSize bounds) noexcept {
            if (rect.width <= 0 || rect.height <= 0 || bounds.width <= 0 || bounds.height <= 0)
                return {};
            const int64_t left = std::max<int64_t>(rect.x, 0);
            const int64_t top = std::max<int64_t>(rect.y, 0);
            const int64_t right = std::min<int64_t>(static_cast<int64_t>(rect.x) + rect.width, bounds.width);
            const int64_t bottom = std::min<int64_t>(static_cast<int64_t>(rect.y) + rect.height, bounds.height);
            if (left >= right || top >= bottom)
                return {};
            return PixelRect{
                .x = static_cast<int>(left),
                .y = static_cast<int>(top),
                .width = static_cast<int>(right - left),
                .height = static_cast<int>(bottom - top),
            };
        }

        uint32_t query_plane_object_size(int fd, uint32_t offset, uint32_t stride, int height, bool chroma_plane) {
            if (fd >= 0) {
                const off_t end = ::lseek(fd, 0, SEEK_END);
                if (end > 0 && static_cast<uint64_t>(end) <= std::numeric_limits<uint32_t>::max())
                    return static_cast<uint32_t>(end);
                struct stat st{};
                if (::fstat(fd, &st) == 0 && st.st_size > 0 &&
                    static_cast<uint64_t>(st.st_size) <= std::numeric_limits<uint32_t>::max())
                    return static_cast<uint32_t>(st.st_size);
            }
            const uint64_t rows = static_cast<uint64_t>(chroma_plane ? (height + 1) / 2 : height);
            const uint64_t estimated = static_cast<uint64_t>(offset) + static_cast<uint64_t>(stride) * rows;
            return static_cast<uint32_t>(std::min<uint64_t>(estimated, std::numeric_limits<uint32_t>::max()));
        }

        bool build_import_descriptor(const DmaBufFrame& frame,
                                     const VaInputFormat& fmt,
                                     VADRMPRIMESurfaceDescriptor& desc) noexcept {
            if (frame.planes.empty() || frame.planes.size() > 4 || frame.buffer_size.width <= 0 ||
                frame.buffer_size.height <= 0)
                return false;

            desc = {};
            desc.fourcc = fmt.va_fourcc;
            desc.width = static_cast<uint32_t>(frame.buffer_size.width);
            desc.height = static_cast<uint32_t>(frame.buffer_size.height);
            desc.num_layers = 1;
            desc.layers[0].drm_format = frame.drm_format;
            desc.layers[0].num_planes = static_cast<uint32_t>(frame.planes.size());

            std::array<ino_t, 4> object_inodes{};
            for (size_t p = 0; p < frame.planes.size(); ++p) {
                const auto& plane = frame.planes[p];
                if (plane.fd < 0 || plane.stride == 0)
                    return false;

                ino_t inode = 0;
                struct stat st{};
                if (::fstat(plane.fd, &st) == 0)
                    inode = st.st_ino;

                uint32_t obj_idx = desc.num_objects;
                for (uint32_t i = 0; i < desc.num_objects; ++i) {
                    if (desc.objects[i].fd == plane.fd || (inode != 0 && object_inodes[i] == inode)) {
                        obj_idx = i;
                        break;
                    }
                }
                const bool chroma_plane = fmt.is_nv12 && p == 1;
                const uint32_t plane_size = query_plane_object_size(plane.fd,
                                                                    plane.offset,
                                                                    plane.stride,
                                                                    frame.buffer_size.height,
                                                                    chroma_plane);
                if (obj_idx == desc.num_objects) {
                    if (desc.num_objects >= 4)
                        return false;
                    desc.objects[obj_idx].fd = plane.fd;
                    desc.objects[obj_idx].size = plane_size;
                    desc.objects[obj_idx].drm_format_modifier = frame.modifier;
                    object_inodes[obj_idx] = inode;
                    ++desc.num_objects;
                } else {
                    desc.objects[obj_idx].size = std::max(desc.objects[obj_idx].size, plane_size);
                }

                desc.layers[0].object_index[p] = obj_idx;
                desc.layers[0].offset[p] = plane.offset;
                desc.layers[0].pitch[p] = plane.stride;
            }
            return desc.num_objects > 0;
        }

        class VaapiDmaBufConverter final : public DmaBufConverter {
        public:
            explicit VaapiDmaBufConverter(std::shared_ptr<VaapiDevice> device);
            ~VaapiDmaBufConverter() override;
            VaapiDmaBufConverter(const VaapiDmaBufConverter&) = delete;
            VaapiDmaBufConverter& operator=(const VaapiDmaBufConverter&) = delete;

            [[nodiscard]] std::expected<void, std::string> initialize();
            [[nodiscard]] std::expected<webrtc::scoped_refptr<webrtc::VideoFrameBuffer>, std::string>
            convert(const DmaBufFrame& frame, FrameSize target, BgraVideoFrameView* thumbnail) override;

        private:
            [[nodiscard]] std::expected<void, std::string> run_vpp_locked(VASurfaceID src_surface,
                                                                          const PixelRect& content,
                                                                          bool src_is_nv12,
                                                                          VASurfaceID dst_surface,
                                                                          FrameSize dst_size,
                                                                          bool dst_is_nv12);
            void render_thumbnail_locked(VASurfaceID src_surface,
                                         const PixelRect& content,
                                         bool src_is_nv12,
                                         BgraVideoFrameView& thumbnail);
            void release_thumbnail_locked();

            const std::shared_ptr<VaapiDevice> device_;
            VAConfigID vpp_config_ = VA_INVALID_ID;
            VAContextID vpp_context_ = VA_INVALID_ID;
            std::shared_ptr<VaapiNv12Pool> pool_;
            VASurfaceID thumbnail_surface_ = VA_INVALID_SURFACE;
            FrameSize thumbnail_size_{};
            std::array<std::shared_ptr<uint8_t[]>, 2> thumbnail_pixels_;
            std::array<size_t, 2> thumbnail_capacities_{};
            size_t thumbnail_cursor_ = 0;
        };

        VaapiDmaBufConverter::VaapiDmaBufConverter(std::shared_ptr<VaapiDevice> device)
            : device_(std::move(device)) {}

        VaapiDmaBufConverter::~VaapiDmaBufConverter() {
            if (device_ && device_->display()) {
                const auto& api = device_->api();
                std::scoped_lock va_lock(device_->mutex());
                release_thumbnail_locked();
                if (vpp_context_ != VA_INVALID_ID) {
                    api.vaDestroyContext(device_->display(), vpp_context_);
                    vpp_context_ = VA_INVALID_ID;
                }
                if (vpp_config_ != VA_INVALID_ID) {
                    api.vaDestroyConfig(device_->display(), vpp_config_);
                    vpp_config_ = VA_INVALID_ID;
                }
            }
            pool_.reset();
        }

        std::expected<void, std::string> VaapiDmaBufConverter::initialize() {
            if (!device_ || !device_->display())
                return std::unexpected("VA-API device is unavailable");
            const auto& api = device_->api();
            std::scoped_lock va_lock(device_->mutex());
            VAStatus st =
                api.vaCreateConfig(device_->display(), VAProfileNone, VAEntrypointVideoProc, nullptr, 0, &vpp_config_);
            if (st != VA_STATUS_SUCCESS) {
                vpp_config_ = VA_INVALID_ID;
                return std::unexpected("VA-API VPP config creation failed: " + va_status_text(api, st));
            }
            st = api.vaCreateContext(device_->display(), vpp_config_, 0, 0, 0, nullptr, 0, &vpp_context_);
            if (st != VA_STATUS_SUCCESS) {
                vpp_context_ = VA_INVALID_ID;
                api.vaDestroyConfig(device_->display(), vpp_config_);
                vpp_config_ = VA_INVALID_ID;
                return std::unexpected("VA-API VPP context creation failed: " + va_status_text(api, st));
            }
            return {};
        }

        std::expected<void, std::string> VaapiDmaBufConverter::run_vpp_locked(VASurfaceID src_surface,
                                                                              const PixelRect& content,
                                                                              bool src_is_nv12,
                                                                              VASurfaceID dst_surface,
                                                                              FrameSize dst_size,
                                                                              bool dst_is_nv12) {
            if (content.x < 0 || content.y < 0 || content.x > std::numeric_limits<int16_t>::max() ||
                content.y > std::numeric_limits<int16_t>::max() ||
                content.width > std::numeric_limits<uint16_t>::max() ||
                content.height > std::numeric_limits<uint16_t>::max() ||
                dst_size.width > std::numeric_limits<uint16_t>::max() ||
                dst_size.height > std::numeric_limits<uint16_t>::max()) {
                return std::unexpected("VA-API VPP region exceeds 16-bit bounds");
            }

            const auto& api = device_->api();
            VADisplay display = device_->display();

            const VARectangle src_rect{
                .x = static_cast<int16_t>(content.x),
                .y = static_cast<int16_t>(content.y),
                .width = static_cast<uint16_t>(content.width),
                .height = static_cast<uint16_t>(content.height),
            };
            const VARectangle dst_rect{
                .x = 0,
                .y = 0,
                .width = static_cast<uint16_t>(dst_size.width),
                .height = static_cast<uint16_t>(dst_size.height),
            };

            VAProcPipelineParameterBuffer params{};
            params.surface = src_surface;
            params.surface_region = &src_rect;
            params.output_region = &dst_rect;
            params.surface_color_standard = src_is_nv12 ? VAProcColorStandardBT709 : VAProcColorStandardSRGB;
            params.input_color_properties.color_range = src_is_nv12 ? VA_SOURCE_RANGE_REDUCED : VA_SOURCE_RANGE_FULL;
            params.output_color_standard = dst_is_nv12 ? VAProcColorStandardBT709 : VAProcColorStandardSRGB;
            params.output_color_properties.color_range = dst_is_nv12 ? VA_SOURCE_RANGE_REDUCED : VA_SOURCE_RANGE_FULL;
            params.output_background_color = 0xff000000u;
            params.filter_flags = VA_FILTER_SCALING_DEFAULT;

            VABufferID param_buf = VA_INVALID_ID;
            VAStatus st = api.vaCreateBuffer(display,
                                             vpp_context_,
                                             VAProcPipelineParameterBufferType,
                                             static_cast<unsigned int>(sizeof(params)),
                                             1,
                                             &params,
                                             &param_buf);
            if (st != VA_STATUS_SUCCESS)
                return std::unexpected("VA-API VPP parameter buffer failed: " + va_status_text(api, st));

            struct BufferGuard {
                const VaapiApi& api;
                VADisplay display;
                VABufferID id;
                ~BufferGuard() {
                    if (id != VA_INVALID_ID)
                        api.vaDestroyBuffer(display, id);
                }
            } param_guard{api, display, param_buf};

            st = api.vaBeginPicture(display, vpp_context_, dst_surface);
            if (st != VA_STATUS_SUCCESS)
                return std::unexpected("VA-API VPP vaBeginPicture failed: " + va_status_text(api, st));

            st = api.vaRenderPicture(display, vpp_context_, &param_buf, 1);
            const VAStatus end_st = api.vaEndPicture(display, vpp_context_);
            if (st != VA_STATUS_SUCCESS)
                return std::unexpected("VA-API VPP vaRenderPicture failed: " + va_status_text(api, st));
            if (end_st != VA_STATUS_SUCCESS)
                return std::unexpected("VA-API VPP vaEndPicture failed: " + va_status_text(api, end_st));

            st = api.vaSyncSurface(display, dst_surface);
            if (st != VA_STATUS_SUCCESS)
                return std::unexpected("VA-API VPP vaSyncSurface failed: " + va_status_text(api, st));
            return {};
        }

        void VaapiDmaBufConverter::release_thumbnail_locked() {
            if (thumbnail_surface_ != VA_INVALID_SURFACE && device_ && device_->display()) {
                device_->api().vaDestroySurfaces(device_->display(), &thumbnail_surface_, 1);
                thumbnail_surface_ = VA_INVALID_SURFACE;
            }
            thumbnail_size_ = {};
        }

        void VaapiDmaBufConverter::render_thumbnail_locked(VASurfaceID src_surface,
                                                           const PixelRect& content,
                                                           bool src_is_nv12,
                                                           BgraVideoFrameView& thumbnail) {
            const FrameSize thumb_size =
                fit_within(content.width, content.height, kRemotePreviewMaxWidth, kRemotePreviewMaxHeight);
            if (thumb_size.width <= 1 || thumb_size.height <= 1)
                return;

            const auto& api = device_->api();
            VADisplay display = device_->display();
            if (thumbnail_surface_ == VA_INVALID_SURFACE || thumbnail_size_.width != thumb_size.width ||
                thumbnail_size_.height != thumb_size.height) {
                release_thumbnail_locked();
                VASurfaceAttrib attrib{};
                attrib.type = VASurfaceAttribPixelFormat;
                attrib.flags = VA_SURFACE_ATTRIB_SETTABLE;
                attrib.value.type = VAGenericValueTypeInteger;
                attrib.value.value.i = VA_FOURCC_BGRX;
                if (api.vaCreateSurfaces(display,
                                         VA_RT_FORMAT_RGB32,
                                         static_cast<unsigned int>(thumb_size.width),
                                         static_cast<unsigned int>(thumb_size.height),
                                         &thumbnail_surface_,
                                         1,
                                         &attrib,
                                         1) != VA_STATUS_SUCCESS) {
                    thumbnail_surface_ = VA_INVALID_SURFACE;
                    return;
                }
                thumbnail_size_ = thumb_size;
            }

            if (!run_vpp_locked(src_surface, content, src_is_nv12, thumbnail_surface_, thumb_size, false))
                return;

            VAImage image{};
            image.image_id = VA_INVALID_ID;
            image.buf = VA_INVALID_ID;
            bool has_image = false;
            if (api.vaDeriveImage(display, thumbnail_surface_, &image) == VA_STATUS_SUCCESS) {
                if (image.format.fourcc == VA_FOURCC_BGRX || image.format.fourcc == VA_FOURCC_BGRA) {
                    has_image = true;
                } else {
                    api.vaDestroyImage(display, image.image_id);
                    image = {};
                    image.image_id = VA_INVALID_ID;
                    image.buf = VA_INVALID_ID;
                }
            }
            if (!has_image) {
                VAImageFormat fmt{};
                fmt.fourcc = VA_FOURCC_BGRX;
                fmt.byte_order = VA_LSB_FIRST;
                fmt.bits_per_pixel = 32;
                if (api.vaCreateImage(display, &fmt, thumb_size.width, thumb_size.height, &image) != VA_STATUS_SUCCESS)
                    return;
                if (api.vaGetImage(display,
                                   thumbnail_surface_,
                                   0,
                                   0,
                                   static_cast<unsigned int>(thumb_size.width),
                                   static_cast<unsigned int>(thumb_size.height),
                                   image.image_id) != VA_STATUS_SUCCESS) {
                    api.vaDestroyImage(display, image.image_id);
                    return;
                }
            }

            struct ImageGuard {
                const VaapiApi& api;
                VADisplay display;
                VAImageID id;
                ~ImageGuard() {
                    if (id != VA_INVALID_ID)
                        api.vaDestroyImage(display, id);
                }
            } image_guard{api, display, image.image_id};

            void* mapped = nullptr;
            if (api.vaMapBuffer(display, image.buf, &mapped) != VA_STATUS_SUCCESS || !mapped)
                return;
            struct MapGuard {
                const VaapiApi& api;
                VADisplay display;
                VABufferID buf;
                ~MapGuard() { api.vaUnmapBuffer(display, buf); }
            } map_guard{api, display, image.buf};

            const int dst_stride = thumb_size.width * 4;
            const size_t total_bytes = static_cast<size_t>(dst_stride) * static_cast<size_t>(thumb_size.height);
            const size_t slot_idx = thumbnail_cursor_;
            thumbnail_cursor_ = (thumbnail_cursor_ + 1) % thumbnail_pixels_.size();
            auto& storage = thumbnail_pixels_[slot_idx];
            auto& capacity = thumbnail_capacities_[slot_idx];
            if (!storage || storage.use_count() > 1 || capacity < total_bytes) {
                storage = std::make_shared<uint8_t[]>(total_bytes);
                capacity = total_bytes;
            }

            const auto* src = static_cast<const uint8_t*>(mapped) + image.offsets[0];
            for (int row = 0; row < thumb_size.height; ++row) {
                std::memcpy(storage.get() + static_cast<size_t>(row) * static_cast<size_t>(dst_stride),
                            src + static_cast<size_t>(row) * image.pitches[0],
                            static_cast<size_t>(dst_stride));
            }
            thumbnail = BgraVideoFrameView{
                .data = storage.get(),
                .stride = dst_stride,
                .width = thumb_size.width,
                .height = thumb_size.height,
                .timestamp_us = 0,
                .keep_alive = storage,
            };
        }

        std::expected<webrtc::scoped_refptr<webrtc::VideoFrameBuffer>, std::string>
        VaapiDmaBufConverter::convert(const DmaBufFrame& frame, FrameSize target, BgraVideoFrameView* thumbnail) {
            const PixelRect content = intersect_with_bounds(frame.content, frame.buffer_size);
            if (content.width <= 0 || content.height <= 0 || frame.planes.empty() || frame.planes.size() > 4 ||
                target.width < 2 || target.height < 2 || target.width % 2 || target.height % 2)
                return std::unexpected("invalid DMA-BUF frame");

            const auto fmt = map_input_drm_format(frame.drm_format);
            if (!fmt)
                return std::unexpected("unsupported DMA-BUF DRM format for VA-API VPP");

            if (!pool_ || pool_->width() != target.width || pool_->height() != target.height) {
                pool_.reset();
                auto pool = VaapiNv12Pool::create(device_, target.width, target.height, kCaptureTextureSlots);
                if (!pool)
                    return std::unexpected(std::move(pool.error()));
                pool_ = std::move(*pool);
            }

            auto slot = pool_->acquire();
            if (!slot)
                return webrtc::scoped_refptr<webrtc::VideoFrameBuffer>();

            VADRMPRIMESurfaceDescriptor prime_desc{};
            if (!build_import_descriptor(frame, *fmt, prime_desc))
                return std::unexpected("invalid DMA-BUF plane descriptor for VA-API import");

            std::array<VASurfaceAttrib, 2> attribs{};
            attribs[0].type = VASurfaceAttribMemoryType;
            attribs[0].flags = VA_SURFACE_ATTRIB_SETTABLE;
            attribs[0].value.type = VAGenericValueTypeInteger;
            attribs[0].value.value.i = VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2;
            attribs[1].type = VASurfaceAttribExternalBufferDescriptor;
            attribs[1].flags = VA_SURFACE_ATTRIB_SETTABLE;
            attribs[1].value.type = VAGenericValueTypePointer;
            attribs[1].value.value.p = &prime_desc;

            {
                const auto& api = device_->api();
                std::scoped_lock va_lock(device_->mutex());

                VASurfaceID src_surface = VA_INVALID_SURFACE;
                const VAStatus imported = api.vaCreateSurfaces(device_->display(),
                                                               fmt->rt_format,
                                                               static_cast<unsigned int>(frame.buffer_size.width),
                                                               static_cast<unsigned int>(frame.buffer_size.height),
                                                               &src_surface,
                                                               1,
                                                               attribs.data(),
                                                               static_cast<unsigned int>(attribs.size()));
                if (imported != VA_STATUS_SUCCESS || src_surface == VA_INVALID_SURFACE) {
                    return std::unexpected("VA-API DMA-BUF surface import failed: " + va_status_text(api, imported));
                }

                struct SurfaceGuard {
                    const VaapiApi& api;
                    VADisplay display;
                    VASurfaceID id;
                    ~SurfaceGuard() {
                        if (id != VA_INVALID_SURFACE)
                            api.vaDestroySurfaces(display, &id, 1);
                    }
                } src_guard{api, device_->display(), src_surface};

                auto vpp = run_vpp_locked(src_surface, content, fmt->is_nv12, slot->surface, target, true);
                if (!vpp)
                    return std::unexpected(std::move(vpp.error()));

                if (thumbnail)
                    render_thumbnail_locked(src_surface, content, fmt->is_nv12, *thumbnail);
            }

            return webrtc::make_ref_counted<VaapiFrameBuffer>(
                pool_,
                std::move(slot),
                TextureView{{0, 0, target.width, target.height}, target.width, target.height});
        }
    } // namespace

    std::expected<std::unique_ptr<DmaBufConverter>, std::string>
    create_vaapi_dmabuf_converter(std::shared_ptr<VaapiDevice> device) {
        if (!device || !device->display())
            return std::unexpected("VA-API device is unavailable");
        auto converter = std::make_unique<VaapiDmaBufConverter>(std::move(device));
        if (auto initialized = converter->initialize(); !initialized)
            return std::unexpected(std::move(initialized.error()));
        return converter;
    }

    std::expected<std::unique_ptr<DmaBufConverter>, std::string>
    create_vaapi_dmabuf_converter(const std::filesystem::path& render_node) {
        auto api = load_vaapi_api();
        if (!api)
            return std::unexpected("libva/libva-drm runtime is unavailable");
        auto device = VaapiDevice::open(std::move(api), render_node);
        if (!device)
            return std::unexpected(std::move(device.error()));
        return create_vaapi_dmabuf_converter(std::move(*device));
    }

} // namespace driscord::media::detail
