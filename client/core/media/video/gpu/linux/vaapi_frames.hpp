#pragma once

#include "media/types.hpp"
#include "media/video/gpu/frame_geometry.hpp"
#include "utils/metrics.hpp"

#include "api/scoped_refptr.h"
#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "api/video/video_frame_buffer.h"
#include "common_video/include/video_frame_buffer_pool.h"

#include <hwvideo/encoder.hpp>

#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>
#include <va/va_vpp.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace driscord::media::detail {

    struct VaapiApi {
        decltype(&::vaGetDisplayDRM) vaGetDisplayDRM = nullptr;
        decltype(&::vaInitialize) vaInitialize = nullptr;
        decltype(&::vaTerminate) vaTerminate = nullptr;
        decltype(&::vaErrorStr) vaErrorStr = nullptr;
        decltype(&::vaCreateConfig) vaCreateConfig = nullptr;
        decltype(&::vaDestroyConfig) vaDestroyConfig = nullptr;
        decltype(&::vaCreateContext) vaCreateContext = nullptr;
        decltype(&::vaDestroyContext) vaDestroyContext = nullptr;
        decltype(&::vaCreateSurfaces) vaCreateSurfaces = nullptr;
        decltype(&::vaDestroySurfaces) vaDestroySurfaces = nullptr;
        decltype(&::vaExportSurfaceHandle) vaExportSurfaceHandle = nullptr;
        decltype(&::vaCreateBuffer) vaCreateBuffer = nullptr;
        decltype(&::vaDestroyBuffer) vaDestroyBuffer = nullptr;
        decltype(&::vaBeginPicture) vaBeginPicture = nullptr;
        decltype(&::vaRenderPicture) vaRenderPicture = nullptr;
        decltype(&::vaEndPicture) vaEndPicture = nullptr;
        decltype(&::vaSyncSurface) vaSyncSurface = nullptr;
        decltype(&::vaDeriveImage) vaDeriveImage = nullptr;
        decltype(&::vaCreateImage) vaCreateImage = nullptr;
        decltype(&::vaGetImage) vaGetImage = nullptr;
        decltype(&::vaDestroyImage) vaDestroyImage = nullptr;
        decltype(&::vaMapBuffer) vaMapBuffer = nullptr;
        decltype(&::vaUnmapBuffer) vaUnmapBuffer = nullptr;
    };

    [[nodiscard]] std::shared_ptr<const VaapiApi> load_vaapi_api();

    class VaapiDevice final {
    public:
        [[nodiscard]] static std::expected<std::shared_ptr<VaapiDevice>, std::string>
        open(std::shared_ptr<const VaapiApi> api, const std::filesystem::path& render_node);

        // Creates a device wrapper around an already initialized display (for tests or injected displays).
        // Takes ownership of `display` (terminates on destruction) and `drm_fd` (closes if >= 0).
        [[nodiscard]] static std::shared_ptr<VaapiDevice>
        adopt(std::shared_ptr<const VaapiApi> api, VADisplay display, int drm_fd = -1);

        ~VaapiDevice();
        VaapiDevice(const VaapiDevice&) = delete;
        VaapiDevice& operator=(const VaapiDevice&) = delete;

        [[nodiscard]] const VaapiApi& api() const noexcept { return *api_; }
        [[nodiscard]] const std::shared_ptr<const VaapiApi>& api_ptr() const noexcept { return api_; }
        [[nodiscard]] VADisplay display() const noexcept { return display_; }
        [[nodiscard]] std::mutex& mutex() noexcept { return mutex_; }

    private:
        VaapiDevice(std::shared_ptr<const VaapiApi> api, VADisplay display, int drm_fd) noexcept;

        const std::shared_ptr<const VaapiApi> api_;
        VADisplay display_ = nullptr;
        int drm_fd_ = -1;
        std::mutex mutex_;
    };

    struct VaapiNv12Slot {
        VASurfaceID surface = VA_INVALID_SURFACE;
        ::hwvideo::DmaBufFrameDesc dmabuf{};
        size_t index = 0;
    };

    class VaapiNv12Pool final : public std::enable_shared_from_this<VaapiNv12Pool> {
    public:
        [[nodiscard]] static std::expected<std::shared_ptr<VaapiNv12Pool>, std::string>
        create(std::shared_ptr<VaapiDevice> device, int width, int height, size_t slots);

        ~VaapiNv12Pool();
        VaapiNv12Pool(const VaapiNv12Pool&) = delete;
        VaapiNv12Pool& operator=(const VaapiNv12Pool&) = delete;

        [[nodiscard]] std::shared_ptr<const VaapiNv12Slot> acquire();

        struct Metrics {
            uint64_t allocations = 0;
            uint64_t no_free_slot = 0;
            size_t live_buffers = 0;
            size_t live_bytes_estimate = 0;
            size_t peak_buffers = 0;
            size_t peak_bytes_estimate = 0;
            size_t occupied_slots = 0;
            size_t peak_occupied_slots = 0;
        };
        [[nodiscard]] Metrics metrics();

        [[nodiscard]] const std::shared_ptr<VaapiDevice>& device() const noexcept { return device_; }
        [[nodiscard]] int width() const noexcept { return width_; }
        [[nodiscard]] int height() const noexcept { return height_; }
        [[nodiscard]] uint64_t revision() const noexcept { return revision_; }

    private:
        friend class VaapiFrameBuffer;

        VaapiNv12Pool(std::shared_ptr<VaapiDevice> device, int width, int height) noexcept;

        void log_metrics(bool final = false);
        webrtc::scoped_refptr<webrtc::NV12BufferInterface> read_nv12(const VaapiNv12Slot& slot,
                                                                     const TextureView& view);
        webrtc::scoped_refptr<webrtc::I420BufferInterface> to_i420(const webrtc::NV12BufferInterface& nv12);

        const std::shared_ptr<VaapiDevice> device_;
        const int width_;
        const int height_;
        const uint64_t revision_;
        std::mutex mutex_;
        Metrics metrics_;
        utils::MetricsClock::time_point metrics_reported_ = utils::MetricsClock::now();
        std::vector<VaapiNv12Slot> slots_;
        std::unique_ptr<bool[]> busy_;
        size_t cursor_ = 0;
        std::mutex readback_mutex_;
        webrtc::VideoFrameBufferPool downloads_;
        webrtc::VideoFrameBufferPool scaled_;
        webrtc::VideoFrameBufferPool i420_;
    };

    class VaapiFrameBuffer : public webrtc::VideoFrameBuffer {
    public:
        VaapiFrameBuffer(std::shared_ptr<VaapiNv12Pool> pool,
                         std::shared_ptr<const VaapiNv12Slot> slot,
                         TextureView view);

        [[nodiscard]] static const VaapiFrameBuffer* from(const webrtc::VideoFrameBuffer& buffer);

        Type type() const override;
        int width() const override;
        int height() const override;
        webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override;
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> GetMappedFrameBuffer(std::span<Type> types) override;
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> CropAndScale(int offset_x,
                                                                     int offset_y,
                                                                     int crop_width,
                                                                     int crop_height,
                                                                     int scaled_width,
                                                                     int scaled_height) override;
        std::string storage_representation() const override;

        [[nodiscard]] const std::shared_ptr<VaapiNv12Pool>& pool() const noexcept { return pool_; }
        [[nodiscard]] const VaapiNv12Slot& slot() const noexcept { return *slot_; }
        [[nodiscard]] const std::shared_ptr<const VaapiNv12Slot>& slot_owner() const noexcept { return slot_; }
        [[nodiscard]] const ::hwvideo::DmaBufFrameDesc& dmabuf_desc() const noexcept { return slot_->dmabuf; }
        [[nodiscard]] const TextureView& view() const noexcept { return view_; }
        [[nodiscard]] bool whole() const noexcept;

    private:
        webrtc::scoped_refptr<webrtc::NV12BufferInterface> mapped_nv12();

        const std::shared_ptr<VaapiNv12Pool> pool_;
        const std::shared_ptr<const VaapiNv12Slot> slot_;
        const TextureView view_;
        std::once_flag nv12_once_;
        webrtc::scoped_refptr<webrtc::NV12BufferInterface> nv12_;
        std::once_flag i420_once_;
        webrtc::scoped_refptr<webrtc::I420BufferInterface> i420_;
    };

} // namespace driscord::media::detail
