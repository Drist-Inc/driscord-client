#include "media/video/screen/dcapture_bridge.hpp"

#include "media/media_config.hpp"
#include "utils/log.hpp"

#include "libyuv/convert_argb.h"
#include "libyuv/convert_from_argb.h"
#include "libyuv/scale_argb.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include "media/video/screen/linux/pipewire_gpu_capture.hpp"
#include <cerrno>
#include <poll.h>
#elif defined(_WIN32)
#include "api/make_ref_counted.h"
#include "media/video/gpu/windows/d3d11_device.hpp"
#include "media/video/gpu/windows/d3d11_frame_buffer.hpp"
#include <d3d11.h>
#include <dxgi.h>
#include <format>
#include <wrl/client.h>
#elif defined(__APPLE__)
#include "api/make_ref_counted.h"
#include "media/video/gpu/macos/cv_pixel_frame.hpp"
#include <CoreVideo/CoreVideo.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <string_view>
#include <utility>

namespace driscord::media::detail {
    namespace {
        std::once_flag g_dcapture_log_once;

        void log_from_dcapture(::dcapture::LogLevel level, std::string_view message) {
            switch (level) {
                case ::dcapture::LogLevel::Debug:
                    return;
                case ::dcapture::LogLevel::Info:
                    LOG_INFO() << message;
                    return;
                case ::dcapture::LogLevel::Warning:
                    LOG_WARNING() << message;
                    return;
                case ::dcapture::LogLevel::Error:
                    LOG_ERROR() << message;
                    return;
            }
            LOG_ERROR() << "dcapture: unknown log level " << static_cast<int>(level) << ": " << message;
        }

#if defined(__linux__) && !defined(__ANDROID__)
        bool is_wayland_session() noexcept {
            if (const char* wayland = std::getenv("WAYLAND_DISPLAY"); wayland && wayland[0] != '\0')
                return true;
            if (const char* session = std::getenv("XDG_SESSION_TYPE");
                session && std::string_view(session) == "wayland")
                return true;
            return false;
        }
#endif

#if defined(__linux__) && !defined(__ANDROID__)
        constexpr auto kAcquireSyncTimeout = std::chrono::milliseconds(250);

        bool wait_acquire_sync_fd(int fd) noexcept {
            if (fd < 0)
                return true;
            const auto deadline = std::chrono::steady_clock::now() + kAcquireSyncTimeout;
            for (;;) {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline)
                    return false;
                const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count();
                const int timeout_ms =
                    static_cast<int>(std::clamp<int64_t>(remaining, 1, std::numeric_limits<int>::max()));
                struct pollfd pfd{
                    .fd = fd,
                    .events = POLLIN,
                    .revents = 0,
                };
                const int rc = ::poll(&pfd, 1, timeout_ms);
                if (rc < 0) {
                    if (errno == EINTR)
                        continue;
                    return false;
                }
                if (rc == 0)
                    return false;
                if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
                    return false;
                return (pfd.revents & POLLIN) != 0;
            }
        }
#endif
    } // namespace

    void ensure_dcapture_logging() {
        std::call_once(g_dcapture_log_once, [] { ::dcapture::set_log_callback(&log_from_dcapture); });
    }

    ::dcapture::SourceKind to_dcapture_kind(DesktopCaptureKind kind) noexcept {
        switch (kind) {
            case DesktopCaptureKind::Screen:
                return ::dcapture::SourceKind::Screen;
            case DesktopCaptureKind::Window:
                return ::dcapture::SourceKind::Window;
            case DesktopCaptureKind::Portal:
                return ::dcapture::SourceKind::Portal;
        }
        LOG_ERROR() << "to_dcapture_kind: invalid DesktopCaptureKind " << static_cast<int>(kind);
        return ::dcapture::SourceKind::Screen;
    }

    ::dcapture::WindowsMethod to_dcapture_windows_method(WindowCaptureMethod method) noexcept {
        switch (method) {
            case WindowCaptureMethod::Wgc:
                return ::dcapture::WindowsMethod::Wgc;
            case WindowCaptureMethod::Gdi:
                return ::dcapture::WindowsMethod::Gdi;
        }
        LOG_ERROR() << "to_dcapture_windows_method: invalid WindowCaptureMethod " << static_cast<int>(method);
        return ::dcapture::WindowsMethod::Wgc;
    }

    ::dcapture::CaptureConfig make_dcapture_config(DesktopCaptureKind kind,
                                                   int64_t source_id,
                                                   int max_fps,
                                                   FrameSize max_size,
                                                   bool allow_gpu_output) {
        ensure_dcapture_logging();
        ::dcapture::CaptureConfig config{
            .kind = to_dcapture_kind(kind),
            .source_id = source_id,
            .max_fps = ::dcapture::clamp_fps(max_fps),
            .max_size = ::dcapture::FrameSize{max_size.width, max_size.height},
            .allow_gpu_output = allow_gpu_output,
            .initial_demand = ::dcapture::DemandState{},
            .stall_after = kCaptureStallAfter,
            .retry_every = kCaptureRetryEvery,
            .idle_repeat_every = kCaptureIdleRepeatEvery,
            .windows = ::dcapture::WindowsOptions{},
            .linux_opts = ::dcapture::LinuxOptions{},
            .macos = ::dcapture::MacosOptions{},
        };
        return config;
    }

    bool dcapture_portal_available() noexcept {
        ensure_dcapture_logging();
#if defined(__linux__) && !defined(__ANDROID__)
        if (!is_wayland_session())
            return false;
#endif
        return ::dcapture::portal_available();
    }

    std::vector<DesktopCaptureSource> dcapture_sources(DesktopCaptureKind kind) {
        ensure_dcapture_logging();
        if (kind == DesktopCaptureKind::Portal) {
            if (!dcapture_portal_available())
                return {};
            static std::atomic<int64_t> next_portal_id{1};
            const auto native = ::dcapture::enumerate_sources(::dcapture::SourceKind::Portal);
            std::vector<DesktopCaptureSource> result;
            result.reserve(native.size());
            for (const auto& source : native) {
                result.push_back(DesktopCaptureSource{
                    .id = next_portal_id.fetch_add(1, std::memory_order_relaxed),
                    .title = source.title,
                });
            }
            return result;
        }
        const auto native = ::dcapture::enumerate_sources(to_dcapture_kind(kind));
        std::vector<DesktopCaptureSource> result;
        result.reserve(native.size());
        for (const auto& source : native) {
            result.push_back(DesktopCaptureSource{
                .id = source.id,
                .title = source.title,
            });
        }
        return result;
    }

    std::optional<uint32_t> dcapture_window_process(int64_t window_id) {
        ensure_dcapture_logging();
        return ::dcapture::window_process(window_id);
    }

    DesktopCaptureThumbnail
    dcapture_thumbnail(DesktopCaptureKind kind, int64_t source_id, int max_width, int max_height) {
        ensure_dcapture_logging();
        if (max_width <= 0 || max_height <= 0 || kind == DesktopCaptureKind::Portal)
            return {};

        auto captured = ::dcapture::capture_thumbnail(to_dcapture_kind(kind),
                                                      source_id,
                                                      ::dcapture::FrameSize{max_width, max_height});
        if (!captured)
            return {};

        const auto& src = *captured;
        const auto required_src = ::dcapture::checked_bgra_bytes(src.width, src.height, src.stride);
        if (!required_src || src.bgra.size() < *required_src)
            return {};

        const auto fitted = fit_within(src.width, src.height, max_width, max_height);
        if (fitted.width <= 0 || fitted.height <= 0 || fitted.width > std::numeric_limits<int>::max() / 4)
            return {};

        const int dst_stride = fitted.width * 4;
        const auto required_dst = ::dcapture::checked_bgra_bytes(fitted.width, fitted.height, dst_stride);
        if (!required_dst)
            return {};

        const uint8_t* bgra_ptr = src.bgra.data();
        int bgra_stride = src.stride;
        std::vector<uint8_t> scaled;
        if (fitted.width != src.width || fitted.height != src.height) {
            scaled.resize(*required_dst);
            if (libyuv::ARGBScale(src.bgra.data(),
                                  src.stride,
                                  src.width,
                                  src.height,
                                  scaled.data(),
                                  dst_stride,
                                  fitted.width,
                                  fitted.height,
                                  libyuv::kFilterBilinear) != 0)
                return {};
            bgra_ptr = scaled.data();
            bgra_stride = dst_stride;
        }

        DesktopCaptureThumbnail thumbnail;
        thumbnail.width = fitted.width;
        thumbnail.height = fitted.height;
        thumbnail.rgba.resize(*required_dst);
        if (libyuv::ARGBToABGR(bgra_ptr,
                               bgra_stride,
                               thumbnail.rgba.data(),
                               dst_stride,
                               thumbnail.width,
                               thumbnail.height) != 0)
            return {};
        return thumbnail;
    }

    std::optional<BgraVideoFrameView> to_bgra_preview_view(const ::dcapture::CpuBgraSurface& surface,
                                                           const ::dcapture::CapturedFrame& frame,
                                                           int64_t timestamp_us) noexcept {
        if (!surface.data || timestamp_us < 0)
            return std::nullopt;
        if (!::dcapture::checked_bgra_bytes(surface.width, surface.height, surface.stride))
            return std::nullopt;
        return BgraVideoFrameView{
            .data = surface.data,
            .stride = surface.stride,
            .width = surface.width,
            .height = surface.height,
            .timestamp_us = timestamp_us,
            .keep_alive = frame.keep_alive,
        };
    }

    std::optional<::dcapture::CapturedFrame> clone_dcapture_cpu_frame(const ::dcapture::CpuBgraSurface& surface,
                                                                      const ::dcapture::CapturedFrame& frame) {
        if (!surface.data)
            return std::nullopt;
        if (!::dcapture::checked_bgra_bytes(surface.width, surface.height, surface.stride))
            return std::nullopt;
        if (surface.width > std::numeric_limits<int>::max() / 4)
            return std::nullopt;
        const int dst_stride = surface.width * 4;
        const auto dst_bytes = ::dcapture::checked_bgra_bytes(surface.width, surface.height, dst_stride);
        if (!dst_bytes)
            return std::nullopt;

        auto owned = std::make_shared_for_overwrite<uint8_t[]>(*dst_bytes);
        const size_t row_bytes = static_cast<size_t>(dst_stride);
        if (surface.stride == dst_stride) {
            std::memcpy(owned.get(), surface.data, *dst_bytes);
        } else {
            for (int y = 0; y < surface.height; ++y) {
                std::memcpy(owned.get() + static_cast<size_t>(y) * row_bytes,
                            surface.data + static_cast<size_t>(y) * static_cast<size_t>(surface.stride),
                            row_bytes);
            }
        }

        ::dcapture::CapturedFrame copy{};
        copy.surface = ::dcapture::CpuBgraSurface{
            .data = owned.get(),
            .stride = dst_stride,
            .width = surface.width,
            .height = surface.height,
        };
        copy.keep_alive = std::move(owned);
        copy.timing = frame.timing;
        return copy;
    }

#if defined(__linux__) && !defined(__ANDROID__)
    DmaBufConvertOutcome convert_dcapture_dmabuf(DmaBufConverter& converter,
                                                 const ::dcapture::DmaBufSurface& surface,
                                                 const ::dcapture::CapturedFrame& frame,
                                                 FrameSize max_size,
                                                 BgraVideoFrameView* thumbnail) {
        struct EarlyReleaseGuard {
            const ::dcapture::CapturedFrame& frame;
            ~EarlyReleaseGuard() {
                if (frame.on_gpu_consumed)
                    frame.on_gpu_consumed(-1);
            }
        } release_guard{frame};

        if (surface.drm_format == 0 || surface.width <= 0 || surface.height <= 0 || surface.plane_count == 0 ||
            surface.plane_count > surface.planes.size()) {
            return DmaBufConvertOutcome{
                .status = DmaBufConvertOutcome::Status::Failed,
                .frame = nullptr,
                .error = "invalid DMA-BUF surface",
            };
        }

        PixelRect content{0, 0, surface.width, surface.height};
        if (!surface.content.empty()) {
            if (surface.content.x < 0 || surface.content.y < 0 || surface.content.x >= surface.width ||
                surface.content.y >= surface.height) {
                return DmaBufConvertOutcome{
                    .status = DmaBufConvertOutcome::Status::Failed,
                    .frame = nullptr,
                    .error = "DMA-BUF content rectangle out of bounds",
                };
            }
            const int clamped_w = std::min(surface.content.width, surface.width - surface.content.x);
            const int clamped_h = std::min(surface.content.height, surface.height - surface.content.y);
            content = PixelRect{surface.content.x, surface.content.y, clamped_w, clamped_h};
        }
        if (content.width <= 0 || content.height <= 0) {
            return DmaBufConvertOutcome{
                .status = DmaBufConvertOutcome::Status::Failed,
                .frame = nullptr,
                .error = "empty DMA-BUF content rectangle",
            };
        }

        if (!wait_acquire_sync_fd(surface.acquire_sync_fd)) {
            return DmaBufConvertOutcome{
                .status = DmaBufConvertOutcome::Status::Failed,
                .frame = nullptr,
                .error = "DMA-BUF acquire sync wait timed out",
            };
        }

        DmaBufFrame dmabuf;
        dmabuf.drm_format = surface.drm_format;
        dmabuf.modifier = surface.modifier;
        dmabuf.buffer_size = FrameSize{surface.width, surface.height};
        dmabuf.content = content;
        dmabuf.pts_ns =
            (frame.timing.capture_ts_us > 0 && frame.timing.capture_ts_us <= std::numeric_limits<int64_t>::max() / 1000)
                ? frame.timing.capture_ts_us * 1000
                : -1;
        dmabuf.planes.reserve(surface.plane_count);
        for (size_t i = 0; i < surface.plane_count; ++i) {
            const auto& plane = surface.planes[i];
            if (plane.fd < 0 || plane.stride == 0) {
                return DmaBufConvertOutcome{
                    .status = DmaBufConvertOutcome::Status::Failed,
                    .frame = nullptr,
                    .error = "invalid DMA-BUF plane descriptor",
                };
            }
            dmabuf.planes.push_back(DmaBufPlane{
                .fd = plane.fd,
                .offset = plane.offset,
                .stride = plane.stride,
            });
        }

        const auto target = fit_nv12_within(content.width, content.height, max_size.width, max_size.height);
        auto converted = converter.convert(dmabuf, target, thumbnail);
        if (!converted) {
            return DmaBufConvertOutcome{
                .status = DmaBufConvertOutcome::Status::Failed,
                .frame = nullptr,
                .error = std::move(converted.error()),
            };
        }
        if (!*converted) {
            return DmaBufConvertOutcome{
                .status = DmaBufConvertOutcome::Status::NoSlot,
                .frame = nullptr,
                .error = {},
            };
        }
        return DmaBufConvertOutcome{
            .status = DmaBufConvertOutcome::Status::Converted,
            .frame = std::move(*converted),
            .error = {},
        };
    }
#elif defined(_WIN32)
    std::expected<webrtc::scoped_refptr<D3d11FrameBuffer>, std::string>
    wrap_dcapture_d3d11_surface(const ::dcapture::D3d11Surface& surface,
                                const ::dcapture::CapturedFrame& frame,
                                const std::shared_ptr<D3dDevice>& expected_device,
                                D3d11WrapState& state) {
        if (!expected_device || !expected_device->device)
            return std::unexpected("Direct3D 11 encoder device is unavailable");
        if (!surface.texture || !surface.device)
            return std::unexpected("Direct3D 11 capture surface is null");
        if (surface.device != expected_device->device.Get())
            return std::unexpected("Direct3D 11 capture surface belongs to a different GPU device");
        if (surface.is_nv12 ||
            (surface.dxgi_format != 0 && surface.dxgi_format != static_cast<uint32_t>(DXGI_FORMAT_B8G8R8A8_UNORM)))
            return std::unexpected("Direct3D 11 capture surface format is unsupported");
        if (surface.width <= 0 || surface.height <= 0)
            return std::unexpected("Direct3D 11 capture surface has empty dimensions");

        const int content_x = surface.content.empty() ? 0 : std::clamp(surface.content.x, 0, surface.width - 1);
        const int content_y = surface.content.empty() ? 0 : std::clamp(surface.content.y, 0, surface.height - 1);
        const int content_w =
            surface.content.empty() ? surface.width : std::clamp(surface.content.width, 0, surface.width - content_x);
        const int content_h = surface.content.empty()
                                  ? surface.height
                                  : std::clamp(surface.content.height, 0, surface.height - content_y);
        if (content_w <= 0 || content_h <= 0)
            return std::unexpected("Direct3D 11 capture surface content rect is empty");

        auto* source_texture = static_cast<ID3D11Texture2D*>(surface.texture);
        const auto copy_into_pool = [&]() -> std::expected<webrtc::scoped_refptr<D3d11FrameBuffer>, std::string> {
            if (!state.pool || state.pool->d3d() != expected_device || state.pool->width() != content_w ||
                state.pool->height() != content_h) {
                auto next_pool = std::make_shared<D3d11TexturePool>(expected_device, content_w, content_h);
                if (auto created = next_pool->create_slots(kCaptureTextureSlots); !created) {
                    return std::unexpected(std::format("Direct3D 11 copy slot pool failed (0x{:08X})",
                                                       static_cast<uint32_t>(created.error())));
                }
                state.pool = std::move(next_pool);
            }
            auto slot = state.pool->acquire();
            if (!slot)
                return webrtc::scoped_refptr<D3d11FrameBuffer>{};
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
            expected_device->device->GetImmediateContext(&ctx);
            if (!ctx)
                return std::unexpected("Direct3D 11 immediate context unavailable");
            const D3D11_BOX box{
                static_cast<UINT>(content_x),
                static_cast<UINT>(content_y),
                0,
                static_cast<UINT>(content_x + content_w),
                static_cast<UINT>(content_y + content_h),
                1,
            };
            ctx->CopySubresourceRegion(slot->texture.Get(), 0, 0, 0, 0, source_texture, 0, &box);
            return webrtc::make_ref_counted<D3d11FrameBuffer>(
                state.pool,
                std::move(slot),
                TextureView{{0, 0, content_w, content_h}, content_w, content_h});
        };

        if (state.use_copy)
            return copy_into_pool();

        bool fresh_pool = false;
        if (!state.pool || state.pool->d3d() != expected_device || state.pool->width() != surface.width ||
            state.pool->height() != surface.height) {
            auto next_pool = std::make_shared<D3d11TexturePool>(expected_device, surface.width, surface.height);
            if (auto created = next_pool->create_external_slots(kCaptureTextureSlots); !created) {
                LOG_WARNING() << "Screen capture: Direct3D 11 external slot pool failed ("
                              << std::format("0x{:08X}", static_cast<uint32_t>(created.error()))
                              << "); copying capture frames";
                state.use_copy = true;
                state.pool.reset();
                return copy_into_pool();
            }
            state.pool = std::move(next_pool);
            state.probed_nv12 = false;
            fresh_pool = true;
        }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture(source_texture);
        auto slot = state.pool->acquire(std::move(texture), frame.keep_alive);
        if (!slot)
            return webrtc::scoped_refptr<D3d11FrameBuffer>{};

        auto wrapped = webrtc::make_ref_counted<D3d11FrameBuffer>(
            state.pool,
            std::move(slot),
            TextureView{{content_x, content_y, content_w, content_h}, content_w, content_h});
        if (fresh_pool || !state.probed_nv12) {
            if (auto probed = wrapped->shared_nv12(); !probed) {
                LOG_WARNING() << "Screen capture: WGC surface rejected by video processor ("
                              << std::format("0x{:08X}", static_cast<uint32_t>(probed.error()))
                              << "); switching to copy pool";
                state.use_copy = true;
                state.pool.reset();
                return copy_into_pool();
            }
            state.probed_nv12 = true;
        }
        return wrapped;
    }
#elif defined(__APPLE__)
    webrtc::scoped_refptr<CvPixelFrameBuffer> wrap_dcapture_cv_pixel_surface(const ::dcapture::CvPixelSurface& surface,
                                                                             const ::dcapture::CapturedFrame& frame) {
        if (!surface.pixel_buffer || surface.width <= 0 || surface.height <= 0)
            return nullptr;
        auto* raw = static_cast<CVPixelBufferRef>(surface.pixel_buffer);
        const int content_x = surface.content.empty() ? 0 : std::clamp(surface.content.x, 0, surface.width - 1);
        const int content_y = surface.content.empty() ? 0 : std::clamp(surface.content.y, 0, surface.height - 1);
        const int content_w =
            surface.content.empty() ? surface.width : std::clamp(surface.content.width, 0, surface.width - content_x);
        const int content_h = surface.content.empty()
                                  ? surface.height
                                  : std::clamp(surface.content.height, 0, surface.height - content_y);
        if (content_w <= 0 || content_h <= 0)
            return nullptr;
        CVPixelBufferRef retained = CVPixelBufferRetain(raw);
        if (!retained)
            return nullptr;
        return webrtc::make_ref_counted<CvPixelFrameBuffer>(
            retained,
            TextureView{{content_x, content_y, content_w, content_h}, content_w, content_h},
            frame.keep_alive);
    }
#endif

} // namespace driscord::media::detail
