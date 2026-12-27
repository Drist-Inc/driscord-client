#include "media/video/gpu/linux/vaapi_frames.hpp"

#include "api/make_ref_counted.h"
#include "libyuv/convert.h"
#include "utils/log.hpp"

#include <dlfcn.h>
#include <drm_fourcc.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <string_view>
#include <utility>

namespace driscord::media::detail {
    namespace {
        constexpr std::string_view kStorage = "Driscord VA-API NV12";

        uint64_t next_pool_revision() {
            static std::atomic<uint64_t> revision{0};
            return revision.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        PixelRect nv12_crop(const PixelRect& source, int width, int height) {
            const int x = std::clamp(source.x & ~1, 0, width - 2);
            const int y = std::clamp(source.y & ~1, 0, height - 2);
            return {x, y, std::clamp(source.width, 1, width - x), std::clamp(source.height, 1, height - y)};
        }

        std::string va_status_text(const VaapiApi& api, VAStatus status) {
            if (api.vaErrorStr) {
                if (const char* text = api.vaErrorStr(status))
                    return std::string(text) + " (" + std::to_string(status) + ")";
            }
            return std::to_string(status);
        }

        void close_prime_fds(VADRMPRIMESurfaceDescriptor& desc) noexcept {
            const uint32_t count = std::min<uint32_t>(desc.num_objects, 4u);
            for (uint32_t i = 0; i < count; ++i) {
                if (desc.objects[i].fd >= 0) {
                    ::close(desc.objects[i].fd);
                    desc.objects[i].fd = -1;
                }
            }
        }

        uint64_t query_dmabuf_size(int fd, uint32_t reported_size) noexcept {
            if (reported_size > 0)
                return reported_size;
            if (fd < 0)
                return 0;
            const off_t end = ::lseek(fd, 0, SEEK_END);
            if (end > 0)
                return static_cast<uint64_t>(end);
            struct stat st{};
            if (::fstat(fd, &st) == 0 && st.st_size > 0)
                return static_cast<uint64_t>(st.st_size);
            return 0;
        }

        bool build_nv12_desc_from_prime(const VADRMPRIMESurfaceDescriptor& prime,
                                        int width,
                                        int height,
                                        ::hwvideo::DmaBufFrameDesc& out) noexcept {
            if (prime.num_objects != 1)
                return false;
            ::hwvideo::DmaBufFrameDesc desc{};
            desc.drm_format = ::hwvideo::kDrmFormatNv12;
            desc.width = width;
            desc.height = height;
            desc.object_count = 1;
            desc.objects[0] = ::hwvideo::DmaBufObjectDesc{
                .fd = prime.objects[0].fd,
                .size = query_dmabuf_size(prime.objects[0].fd, prime.objects[0].size),
                .modifier = prime.objects[0].drm_format_modifier,
            };
            desc.acquire_sync_fd = -1;

            if (prime.num_layers == 1 && prime.layers[0].drm_format == DRM_FORMAT_NV12 &&
                prime.layers[0].num_planes == 2) {
                desc.plane_count = 2;
                for (uint32_t p = 0; p < 2; ++p) {
                    desc.planes[p] = ::hwvideo::DmaBufPlaneDesc{
                        .object_index = prime.layers[0].object_index[p],
                        .offset = prime.layers[0].offset[p],
                        .pitch = prime.layers[0].pitch[p],
                    };
                }
            } else if (prime.num_layers == 2 && prime.layers[0].drm_format == DRM_FORMAT_R8 &&
                       prime.layers[1].drm_format == DRM_FORMAT_GR88 && prime.layers[0].num_planes == 1 &&
                       prime.layers[1].num_planes == 1) {
                desc.plane_count = 2;
                desc.planes[0] = ::hwvideo::DmaBufPlaneDesc{
                    .object_index = prime.layers[0].object_index[0],
                    .offset = prime.layers[0].offset[0],
                    .pitch = prime.layers[0].pitch[0],
                };
                desc.planes[1] = ::hwvideo::DmaBufPlaneDesc{
                    .object_index = prime.layers[1].object_index[0],
                    .offset = prime.layers[1].offset[0],
                    .pitch = prime.layers[1].pitch[0],
                };
            } else {
                return false;
            }

            if (!::hwvideo::valid_dmabuf_nv12_desc(desc))
                return false;
            out = desc;
            return true;
        }

        std::expected<::hwvideo::DmaBufFrameDesc, std::string>
        export_nv12_surface(const VaapiApi& api, VADisplay display, VASurfaceID surface, int width, int height) {
            constexpr std::array<uint32_t, 2> kFlags{
                VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_COMPOSED_LAYERS,
                VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS,
            };
            VAStatus last_status = VA_STATUS_ERROR_OPERATION_FAILED;
            for (const uint32_t flags : kFlags) {
                VADRMPRIMESurfaceDescriptor prime{};
                for (auto& obj : prime.objects) obj.fd = -1;
                const VAStatus st =
                    api.vaExportSurfaceHandle(display, surface, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2, flags, &prime);
                if (st != VA_STATUS_SUCCESS) {
                    last_status = st;
                    close_prime_fds(prime);
                    continue;
                }
                ::hwvideo::DmaBufFrameDesc desc{};
                if (build_nv12_desc_from_prime(prime, width, height, desc))
                    return desc;
                close_prime_fds(prime);
            }
            return std::unexpected("VA-API NV12 DMA-BUF export failed: " + va_status_text(api, last_status));
        }

        std::shared_ptr<const VaapiApi> load_vaapi_api_impl() {
            void* va_lib = dlopen("libva.so.2", RTLD_NOW | RTLD_LOCAL);
            void* va_drm_lib = va_lib ? dlopen("libva-drm.so.2", RTLD_NOW | RTLD_LOCAL) : nullptr;
            if (!va_lib || !va_drm_lib) {
                if (va_drm_lib)
                    dlclose(va_drm_lib);
                if (va_lib)
                    dlclose(va_lib);
                return nullptr;
            }

            auto api = std::make_shared<VaapiApi>();
            const auto load = [](void* lib, auto& target, const char* name) {
                target = reinterpret_cast<std::remove_reference_t<decltype(target)>>(dlsym(lib, name));
                return target != nullptr;
            };

            const bool ok =
                load(va_drm_lib, api->vaGetDisplayDRM, "vaGetDisplayDRM") &&
                load(va_lib, api->vaInitialize, "vaInitialize") && load(va_lib, api->vaTerminate, "vaTerminate") &&
                load(va_lib, api->vaErrorStr, "vaErrorStr") && load(va_lib, api->vaCreateConfig, "vaCreateConfig") &&
                load(va_lib, api->vaDestroyConfig, "vaDestroyConfig") &&
                load(va_lib, api->vaCreateContext, "vaCreateContext") &&
                load(va_lib, api->vaDestroyContext, "vaDestroyContext") &&
                load(va_lib, api->vaCreateSurfaces, "vaCreateSurfaces") &&
                load(va_lib, api->vaDestroySurfaces, "vaDestroySurfaces") &&
                load(va_lib, api->vaExportSurfaceHandle, "vaExportSurfaceHandle") &&
                load(va_lib, api->vaCreateBuffer, "vaCreateBuffer") &&
                load(va_lib, api->vaDestroyBuffer, "vaDestroyBuffer") &&
                load(va_lib, api->vaBeginPicture, "vaBeginPicture") &&
                load(va_lib, api->vaRenderPicture, "vaRenderPicture") &&
                load(va_lib, api->vaEndPicture, "vaEndPicture") && load(va_lib, api->vaSyncSurface, "vaSyncSurface") &&
                load(va_lib, api->vaDeriveImage, "vaDeriveImage") &&
                load(va_lib, api->vaCreateImage, "vaCreateImage") && load(va_lib, api->vaGetImage, "vaGetImage") &&
                load(va_lib, api->vaDestroyImage, "vaDestroyImage") && load(va_lib, api->vaMapBuffer, "vaMapBuffer") &&
                load(va_lib, api->vaUnmapBuffer, "vaUnmapBuffer");
            if (!ok) {
                dlclose(va_drm_lib);
                dlclose(va_lib);
                return nullptr;
            }
            // Keep libva and libva-drm resident for the process lifetime while cached symbols exist.
            return api;
        }
    } // namespace

    std::shared_ptr<const VaapiApi> load_vaapi_api() {
        static const std::shared_ptr<const VaapiApi> loaded = load_vaapi_api_impl();
        return loaded;
    }

    VaapiDevice::VaapiDevice(std::shared_ptr<const VaapiApi> api, VADisplay display, int drm_fd) noexcept
        : api_(std::move(api))
        , display_(display)
        , drm_fd_(drm_fd) {}

    VaapiDevice::~VaapiDevice() {
        std::scoped_lock lock(mutex_);
        if (display_ && api_ && api_->vaTerminate)
            api_->vaTerminate(display_);
        display_ = nullptr;
        if (drm_fd_ >= 0) {
            ::close(drm_fd_);
            drm_fd_ = -1;
        }
    }

    std::expected<std::shared_ptr<VaapiDevice>, std::string>
    VaapiDevice::open(std::shared_ptr<const VaapiApi> api, const std::filesystem::path& render_node) {
        if (!api || !api->vaGetDisplayDRM || !api->vaInitialize || !api->vaTerminate)
            return std::unexpected("libva/libva-drm runtime is unavailable");
        if (render_node.empty())
            return std::unexpected("VA-API render node path is empty");
        const int fd = ::open(render_node.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0)
            return std::unexpected("cannot open VA-API render node " + render_node.string());
        VADisplay display = api->vaGetDisplayDRM(fd);
        if (!display) {
            ::close(fd);
            return std::unexpected("vaGetDisplayDRM failed for " + render_node.string());
        }
        int major = 0;
        int minor = 0;
        const VAStatus st = api->vaInitialize(display, &major, &minor);
        if (st != VA_STATUS_SUCCESS) {
            api->vaTerminate(display);
            ::close(fd);
            return std::unexpected("vaInitialize failed on " + render_node.string() + ": " + va_status_text(*api, st));
        }
        return std::shared_ptr<VaapiDevice>(new VaapiDevice(std::move(api), display, fd));
    }

    std::shared_ptr<VaapiDevice>
    VaapiDevice::adopt(std::shared_ptr<const VaapiApi> api, VADisplay display, int drm_fd) {
        if (!api || !display)
            return nullptr;
        return std::shared_ptr<VaapiDevice>(new VaapiDevice(std::move(api), display, drm_fd));
    }

    VaapiNv12Pool::VaapiNv12Pool(std::shared_ptr<VaapiDevice> device, int width, int height) noexcept
        : device_(std::move(device))
        , width_(width)
        , height_(height)
        , revision_(next_pool_revision()) {}

    std::expected<std::shared_ptr<VaapiNv12Pool>, std::string>
    VaapiNv12Pool::create(std::shared_ptr<VaapiDevice> device, int width, int height, size_t slots) {
        if (!device || !device->display() || width < 2 || height < 2 || width % 2 || height % 2 || slots == 0)
            return std::unexpected("invalid VA-API NV12 pool");

        std::shared_ptr<VaapiNv12Pool> pool(new VaapiNv12Pool(std::move(device), width, height));
        const auto& api = pool->device_->api();
        std::vector<VASurfaceID> surfaces(slots, VA_INVALID_SURFACE);

        VASurfaceAttrib attrib{};
        attrib.type = VASurfaceAttribPixelFormat;
        attrib.flags = VA_SURFACE_ATTRIB_SETTABLE;
        attrib.value.type = VAGenericValueTypeInteger;
        attrib.value.value.i = VA_FOURCC_NV12;

        {
            std::scoped_lock va_lock(pool->device_->mutex());
            const VAStatus created = api.vaCreateSurfaces(pool->device_->display(),
                                                          VA_RT_FORMAT_YUV420,
                                                          static_cast<unsigned int>(width),
                                                          static_cast<unsigned int>(height),
                                                          surfaces.data(),
                                                          static_cast<unsigned int>(surfaces.size()),
                                                          &attrib,
                                                          1);
            if (created != VA_STATUS_SUCCESS) {
                return std::unexpected("VA-API NV12 surface allocation failed: " + va_status_text(api, created));
            }

            pool->slots_.reserve(slots);
            for (size_t index = 0; index < slots; ++index) {
                auto exported = export_nv12_surface(api, pool->device_->display(), surfaces[index], width, height);
                if (!exported) {
                    // Destroy remaining surfaces that have not yet been moved into pool->slots_.
                    const size_t remaining = slots - index;
                    api.vaDestroySurfaces(pool->device_->display(),
                                          surfaces.data() + index,
                                          static_cast<int>(remaining));
                    return std::unexpected(std::move(exported.error()));
                }
                VaapiNv12Slot slot{
                    .surface = surfaces[index],
                    .dmabuf = *exported,
                    .index = index,
                };
                const size_t est_bytes = static_cast<size_t>(slot.dmabuf.objects[0].size);
                pool->slots_.push_back(slot);
                ++pool->metrics_.allocations;
                ++pool->metrics_.live_buffers;
                pool->metrics_.live_bytes_estimate += est_bytes;
                pool->metrics_.peak_buffers = pool->metrics_.live_buffers;
                pool->metrics_.peak_bytes_estimate = pool->metrics_.live_bytes_estimate;
            }
        }

        pool->busy_ = std::make_unique<bool[]>(slots);
        LOG_INFO() << "VA-API frame pool opened pool_id=" << pool->revision_ << " width=" << width
                   << " height=" << height << " live_buffers=" << pool->metrics_.live_buffers
                   << " live_bytes_estimate=" << pool->metrics_.live_bytes_estimate;
        return pool;
    }

    VaapiNv12Pool::~VaapiNv12Pool() {
        if (!device_ || !device_->display() || slots_.empty())
            return;
        const auto& api = device_->api();
        std::vector<VASurfaceID> surfaces;
        surfaces.reserve(slots_.size());
        for (auto& slot : slots_) {
            for (uint8_t i = 0; i < slot.dmabuf.object_count; ++i) {
                if (slot.dmabuf.objects[i].fd >= 0) {
                    ::close(slot.dmabuf.objects[i].fd);
                    slot.dmabuf.objects[i].fd = -1;
                }
            }
            if (slot.surface != VA_INVALID_SURFACE) {
                surfaces.push_back(slot.surface);
                slot.surface = VA_INVALID_SURFACE;
            }
        }
        if (!surfaces.empty()) {
            std::scoped_lock va_lock(device_->mutex());
            api.vaDestroySurfaces(device_->display(), surfaces.data(), static_cast<int>(surfaces.size()));
        }
        metrics_.live_buffers = 0;
        metrics_.live_bytes_estimate = 0;
        log_metrics(true);
    }

    VaapiNv12Pool::Metrics VaapiNv12Pool::metrics() {
        std::scoped_lock lock(mutex_);
        return metrics_;
    }

    void VaapiNv12Pool::log_metrics(bool final) {
        const auto now = utils::MetricsClock::now();
        Metrics snapshot;
        utils::MetricsClock::time_point reported;
        {
            std::scoped_lock lock(mutex_);
            if (!final && now - metrics_reported_ < std::chrono::seconds(10))
                return;
            snapshot = metrics_;
            reported = metrics_reported_;
            metrics_reported_ = now;
        }
        LOG_INFO() << "VA-API frame pool summary pool_id=" << revision_ << " final=" << final << " sample_interval_ms="
                   << std::chrono::duration_cast<std::chrono::milliseconds>(now - reported).count()
                   << " allocations=" << snapshot.allocations << " live_buffers=" << snapshot.live_buffers
                   << " live_bytes_estimate=" << snapshot.live_bytes_estimate
                   << " peak_buffers=" << snapshot.peak_buffers
                   << " peak_bytes_estimate=" << snapshot.peak_bytes_estimate
                   << " occupied_slots=" << snapshot.occupied_slots
                   << " peak_occupied_slots=" << snapshot.peak_occupied_slots
                   << " no_free_slot=" << snapshot.no_free_slot;
    }

    std::shared_ptr<const VaapiNv12Slot> VaapiNv12Pool::acquire() {
        std::unique_lock lock(mutex_);
        const auto index = next_free_slot(std::span<const bool>(busy_.get(), slots_.size()), cursor_);
        if (!index) {
            ++metrics_.no_free_slot;
            lock.unlock();
            log_metrics();
            return nullptr;
        }
        busy_[*index] = true;
        ++metrics_.occupied_slots;
        metrics_.peak_occupied_slots = std::max(metrics_.peak_occupied_slots, metrics_.occupied_slots);
        cursor_ = (*index + 1) % slots_.size();
        lock.unlock();
        log_metrics();
        return {&slots_[*index], [pool = shared_from_this(), index = *index](const VaapiNv12Slot*) {
                    {
                        std::scoped_lock lock(pool->mutex_);
                        pool->busy_[index] = false;
                        --pool->metrics_.occupied_slots;
                    }
                    pool->log_metrics();
                }};
    }

    webrtc::scoped_refptr<webrtc::NV12BufferInterface> VaapiNv12Pool::read_nv12(const VaapiNv12Slot& slot,
                                                                                const TextureView& view) {
        const auto [x, y, width, height] = nv12_crop(view.source, width_, height_);
        if (view.width <= 0 || view.height <= 0)
            return nullptr;

        std::scoped_lock lock(readback_mutex_);
        auto downloaded = downloads_.CreateNV12Buffer(width, height);
        if (!downloaded)
            return nullptr;

        const auto& api = device_->api();
        {
            std::scoped_lock va_lock(device_->mutex());
            if (api.vaSyncSurface(device_->display(), slot.surface) != VA_STATUS_SUCCESS) {
                LOG_WARNING() << "VA-API readback: vaSyncSurface failed";
                return nullptr;
            }

            VAImage image{};
            image.image_id = VA_INVALID_ID;
            image.buf = VA_INVALID_ID;
            bool has_image = false;

            if (api.vaDeriveImage(device_->display(), slot.surface, &image) == VA_STATUS_SUCCESS) {
                if (image.format.fourcc == VA_FOURCC_NV12 && image.num_planes >= 2) {
                    has_image = true;
                } else {
                    api.vaDestroyImage(device_->display(), image.image_id);
                    image = {};
                    image.image_id = VA_INVALID_ID;
                    image.buf = VA_INVALID_ID;
                }
            }

            if (!has_image) {
                VAImageFormat fmt{};
                fmt.fourcc = VA_FOURCC_NV12;
                fmt.byte_order = VA_LSB_FIRST;
                fmt.bits_per_pixel = 12;
                if (api.vaCreateImage(device_->display(), &fmt, width_, height_, &image) != VA_STATUS_SUCCESS) {
                    LOG_WARNING() << "VA-API readback: vaCreateImage(NV12) failed";
                    return nullptr;
                }
                if (api.vaGetImage(device_->display(),
                                   slot.surface,
                                   0,
                                   0,
                                   static_cast<unsigned int>(width_),
                                   static_cast<unsigned int>(height_),
                                   image.image_id) != VA_STATUS_SUCCESS) {
                    api.vaDestroyImage(device_->display(), image.image_id);
                    LOG_WARNING() << "VA-API readback: vaGetImage failed";
                    return nullptr;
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
            } image_guard{api, device_->display(), image.image_id};

            void* mapped = nullptr;
            if (api.vaMapBuffer(device_->display(), image.buf, &mapped) != VA_STATUS_SUCCESS || !mapped) {
                LOG_WARNING() << "VA-API readback: vaMapBuffer failed";
                return nullptr;
            }
            struct MapGuard {
                const VaapiApi& api;
                VADisplay display;
                VABufferID buf;
                ~MapGuard() { api.vaUnmapBuffer(display, buf); }
            } map_guard{api, device_->display(), image.buf};

            const auto* base = static_cast<const uint8_t*>(mapped);
            const uint8_t* src_y = base + image.offsets[0] + static_cast<size_t>(y) * image.pitches[0] + x;
            const uint8_t* src_uv = base + image.offsets[1] + static_cast<size_t>(y / 2) * image.pitches[1] + x;
            const size_t y_row_bytes = static_cast<size_t>(width);
            const size_t uv_row_bytes = static_cast<size_t>((width + 1) / 2) * 2;
            const int uv_rows = (height + 1) / 2;

            for (int row = 0; row < height; ++row) {
                std::memcpy(downloaded->MutableDataY() + static_cast<size_t>(row) * downloaded->StrideY(),
                            src_y + static_cast<size_t>(row) * image.pitches[0],
                            y_row_bytes);
            }
            for (int row = 0; row < uv_rows; ++row) {
                std::memcpy(downloaded->MutableDataUV() + static_cast<size_t>(row) * downloaded->StrideUV(),
                            src_uv + static_cast<size_t>(row) * image.pitches[1],
                            uv_row_bytes);
            }
        }

        if (view.width == width && view.height == height)
            return downloaded;
        auto scaled = scaled_.CreateNV12Buffer(view.width, view.height);
        if (!scaled)
            return nullptr;
        scaled->CropAndScaleFrom(*downloaded, 0, 0, width, height);
        return scaled;
    }

    webrtc::scoped_refptr<webrtc::I420BufferInterface> VaapiNv12Pool::to_i420(const webrtc::NV12BufferInterface& nv12) {
        std::scoped_lock lock(readback_mutex_);
        auto i420 = i420_.CreateI420Buffer(nv12.width(), nv12.height());
        if (!i420 || libyuv::NV12ToI420(nv12.DataY(),
                                        nv12.StrideY(),
                                        nv12.DataUV(),
                                        nv12.StrideUV(),
                                        i420->MutableDataY(),
                                        i420->StrideY(),
                                        i420->MutableDataU(),
                                        i420->StrideU(),
                                        i420->MutableDataV(),
                                        i420->StrideV(),
                                        nv12.width(),
                                        nv12.height()) != 0)
            return nullptr;
        return i420;
    }

    VaapiFrameBuffer::VaapiFrameBuffer(std::shared_ptr<VaapiNv12Pool> pool,
                                       std::shared_ptr<const VaapiNv12Slot> slot,
                                       TextureView view)
        : pool_(std::move(pool))
        , slot_(std::move(slot))
        , view_(view) {}

    const VaapiFrameBuffer* VaapiFrameBuffer::from(const webrtc::VideoFrameBuffer& buffer) {
        return buffer.type() == Type::kNative && buffer.storage_representation() == kStorage
                   ? static_cast<const VaapiFrameBuffer*>(&buffer)
                   : nullptr;
    }

    webrtc::VideoFrameBuffer::Type VaapiFrameBuffer::type() const { return Type::kNative; }

    int VaapiFrameBuffer::width() const { return view_.width; }

    int VaapiFrameBuffer::height() const { return view_.height; }

    std::string VaapiFrameBuffer::storage_representation() const { return std::string(kStorage); }

    bool VaapiFrameBuffer::whole() const noexcept {
        return view_ == TextureView{{0, 0, pool_->width(), pool_->height()}, pool_->width(), pool_->height()};
    }

    webrtc::scoped_refptr<webrtc::NV12BufferInterface> VaapiFrameBuffer::mapped_nv12() {
        std::call_once(nv12_once_, [this] { nv12_ = pool_->read_nv12(*slot_, view_); });
        return nv12_;
    }

    webrtc::scoped_refptr<webrtc::I420BufferInterface> VaapiFrameBuffer::ToI420() {
        std::call_once(i420_once_, [this] {
            if (auto nv12 = mapped_nv12())
                i420_ = pool_->to_i420(*nv12);
        });
        return i420_;
    }

    webrtc::scoped_refptr<webrtc::VideoFrameBuffer> VaapiFrameBuffer::GetMappedFrameBuffer(std::span<Type> types) {
        const auto accepts = [types](Type type) { return std::ranges::find(types, type) != types.end(); };
        if (accepts(Type::kNV12)) {
            if (auto nv12 = mapped_nv12())
                return nv12;
        }
        if (accepts(Type::kI420))
            return ToI420();
        return nullptr;
    }

    webrtc::scoped_refptr<webrtc::VideoFrameBuffer> VaapiFrameBuffer::CropAndScale(int offset_x,
                                                                                   int offset_y,
                                                                                   int crop_width,
                                                                                   int crop_height,
                                                                                   int scaled_width,
                                                                                   int scaled_height) {
        const auto next =
            crop_and_scale(view_, {offset_x, offset_y, crop_width, crop_height}, scaled_width, scaled_height);
        if (!next)
            return nullptr;
        return webrtc::make_ref_counted<VaapiFrameBuffer>(pool_, slot_, *next);
    }

} // namespace driscord::media::detail
