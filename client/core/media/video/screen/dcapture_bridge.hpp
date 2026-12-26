#pragma once

#include "media/video/gpu/frame_geometry.hpp"
#include "media/video/screen/capture.hpp"

#include <dcapture/dcapture.hpp>

#include "api/scoped_refptr.h"
#include "api/video/video_frame_buffer.h"

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
namespace hwvideo {
    struct D3dDevice;
}
#endif

namespace driscord::media::detail {

#if defined(__linux__) && !defined(__ANDROID__)
    class DmaBufConverter;
#elif defined(_WIN32)
    using ::hwvideo::D3dDevice;
    class D3d11FrameBuffer;
    class D3d11TexturePool;
#elif defined(__APPLE__)
    class CvPixelFrameBuffer;
#endif

    void ensure_dcapture_logging();

    [[nodiscard]] ::dcapture::SourceKind to_dcapture_kind(DesktopCaptureKind kind) noexcept;
    [[nodiscard]] ::dcapture::WindowsMethod to_dcapture_windows_method(WindowCaptureMethod method) noexcept;

    [[nodiscard]] ::dcapture::CaptureConfig make_dcapture_config(DesktopCaptureKind kind,
                                                                 int64_t source_id,
                                                                 int max_fps,
                                                                 FrameSize max_size,
                                                                 bool allow_gpu_output);

    [[nodiscard]] bool dcapture_portal_available() noexcept;
    [[nodiscard]] std::vector<DesktopCaptureSource> dcapture_sources(DesktopCaptureKind kind);
    [[nodiscard]] std::optional<uint32_t> dcapture_window_process(int64_t window_id);
    [[nodiscard]] DesktopCaptureThumbnail
    dcapture_thumbnail(DesktopCaptureKind kind, int64_t source_id, int max_width, int max_height);

    [[nodiscard]] std::optional<BgraVideoFrameView> to_bgra_preview_view(const ::dcapture::CpuBgraSurface& surface,
                                                                         const ::dcapture::CapturedFrame& frame,
                                                                         int64_t timestamp_us) noexcept;

    [[nodiscard]] std::optional<::dcapture::CapturedFrame>
    clone_dcapture_cpu_frame(const ::dcapture::CpuBgraSurface& surface, const ::dcapture::CapturedFrame& frame);

#if defined(__linux__) && !defined(__ANDROID__)
    struct DmaBufConvertOutcome {
        enum class Status
        {
            Converted,
            NoSlot,
            Failed,
        };

        Status status = Status::Failed;
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame;
        std::string error;
    };

    [[nodiscard]] DmaBufConvertOutcome convert_dcapture_dmabuf(DmaBufConverter& converter,
                                                               const ::dcapture::DmaBufSurface& surface,
                                                               const ::dcapture::CapturedFrame& frame,
                                                               FrameSize max_size,
                                                               BgraVideoFrameView* thumbnail = nullptr);
#elif defined(_WIN32)
    struct D3d11WrapState {
        std::shared_ptr<D3d11TexturePool> pool;
        bool use_copy = false;
        bool probed_nv12 = false;
    };

    [[nodiscard]] std::expected<webrtc::scoped_refptr<D3d11FrameBuffer>, std::string>
    wrap_dcapture_d3d11_surface(const ::dcapture::D3d11Surface& surface,
                                const ::dcapture::CapturedFrame& frame,
                                const std::shared_ptr<D3dDevice>& expected_device,
                                D3d11WrapState& state);
#elif defined(__APPLE__)
    [[nodiscard]] webrtc::scoped_refptr<CvPixelFrameBuffer>
    wrap_dcapture_cv_pixel_surface(const ::dcapture::CvPixelSurface& surface, const ::dcapture::CapturedFrame& frame);
#endif

} // namespace driscord::media::detail
