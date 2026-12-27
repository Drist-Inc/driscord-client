#include "media/video/screen/video_source.hpp"

#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/gpu/frame_geometry.hpp"
#include "media/video/gpu/macos/cv_pixel_frame.hpp"
#include "media/video/screen/dcapture_bridge.hpp"

#include <dcapture/dcapture.hpp>
#include <dcapture/platform/macos.hpp>

#include "rtc_base/time_utils.h"
#include "utils/log.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>

#include <chrono>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace driscord::media::detail {
    using Clock = utils::MetricsClock;

    namespace {
        void request_screen_capture_access() {
            static const bool allowed = [] {
                const bool granted =
                    ::dcapture::macos::preflight_screen_recording_permission() || CGRequestScreenCaptureAccess();
                if (!granted)
                    LOG_WARNING() << "Desktop capture: macOS has not allowed screen recording for Driscord";
                return granted;
            }();
            (void) allowed;
        }
    } // namespace

    void DesktopVideoSource::wait_until(Clock::time_point deadline) {
        for (auto now = Clock::now(); now < deadline && !should_wake_capture(); now = Clock::now()) {
            const auto remaining = std::chrono::duration<double>(deadline - now).count();
            if (CFRunLoopRunInMode(kCFRunLoopDefaultMode, remaining, false) == kCFRunLoopRunFinished) {
                wait_until_cv(deadline);
                return;
            }
        }
    }

    void DesktopVideoSource::run_capture(DesktopCaptureKind kind,
                                         int64_t source_id,
                                         int max_fps,
                                         [[maybe_unused]] WindowCaptureMethod window_method,
                                         const std::function<void(bool)>& ready) {
        ensure_dcapture_logging();
        request_screen_capture_access();

        CFRunLoopRef run_loop = CFRunLoopGetCurrent();
        if (run_loop)
            CFRetain(run_loop);

        std::shared_ptr<::dcapture::CaptureBackend> backend;
        struct WakeGuard {
            DesktopVideoSource& source;
            CFRunLoopRef loop;
            std::shared_ptr<::dcapture::CaptureBackend>& backend;
            ~WakeGuard() {
                source.set_cancel_handler({});
                source.set_wake_handler({});
                if (backend)
                    backend->stop();
                if (loop)
                    CFRelease(loop);
            }
        } wake_guard{*this, run_loop, backend};

        const auto bind_wake = [&] {
            const std::weak_ptr<::dcapture::CaptureBackend> weak_backend = backend;
            set_wake_handler([run_loop, weak_backend] {
                if (auto active = weak_backend.lock())
                    active->wake();
                if (run_loop)
                    CFRunLoopStop(run_loop);
            });
        };
        bind_wake();

        const auto [max_width, max_height] = [this] {
            std::scoped_lock lock(mutex_);
            return frame_.max_resolution;
        }();
        const FrameSize max_size{max_width, max_height};

        const auto video_toolbox = [this](GpuDeviceRequest request) {
            const auto device = gpu_device_ ? gpu_device_(request) : std::nullopt;
            return device && device->backend == HardwareBackend::VideoToolbox;
        };

        const auto start_dcapture =
            [&](bool gpu_output) -> std::expected<std::shared_ptr<::dcapture::CaptureBackend>, std::string> {
            auto config = make_dcapture_config(kind, source_id, max_fps, max_size, gpu_output);
            config.macos.capture_cursor = true;
            config.macos.prefer_nv12_420v = gpu_output;
            config.macos.use_system_picker = (kind == DesktopCaptureKind::Portal);
            auto created = ::dcapture::create_platform_backend(config);
            if (!created)
                return std::unexpected(created.error());
            auto candidate = std::shared_ptr<::dcapture::CaptureBackend>(std::move(*created));
            if (auto started = candidate->start(config); !started)
                return std::unexpected(started.error());
            return candidate;
        };

        if (!::dcapture::macos::screencapturekit_supported()) {
            ready(false);
            report_error("macOS screen capture requires ScreenCaptureKit (macOS 12.3 or later)");
            return;
        }

        bool gpu_mode = false;
        const bool want_gpu = video_toolbox(GpuDeviceRequest::Probe);
        auto started = start_dcapture(want_gpu);
        if (started) {
            backend = std::move(*started);
            gpu_mode = want_gpu;
            LOG_INFO() << "Screen capture: dcapture ScreenCaptureKit (" << (gpu_mode ? "420v GPU" : "BGRA CPU") << ")";
        } else if (want_gpu) {
            LOG_INFO() << "Screen capture: dcapture GPU failed (" << started.error() << "), trying SCK CPU";
            auto cpu_started = start_dcapture(false);
            if (cpu_started) {
                backend = std::move(*cpu_started);
                gpu_mode = false;
            } else {
                ready(false);
                report_error(cpu_started.error());
                return;
            }
        } else {
            ready(false);
            report_error(started.error());
            return;
        }
        bind_wake();
        ready(true);

        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> latest_native;
        std::optional<::dcapture::CapturedFrame> latest_cpu;
        bool last_demand = demand_active();
        backend->set_active_demand(last_demand);

        bool readback_failed = false;
        CvPreviewTransfer transfer;
        const auto read_preview = [&](PreviewMode mode, webrtc::VideoFrameBuffer& frame, int64_t timestamp_us) {
            const auto size = preview_size(mode, frame.width(), frame.height());
            if (size.width <= 1 || size.height <= 1)
                return;
            const int row_bytes = size.width * 4;
            auto pixels = acquire_preview_pixels(static_cast<size_t>(row_bytes) * static_cast<size_t>(size.height));
            const auto* native = CvPixelFrameBuffer::from(frame);
            if (!native || !transfer.read(*native, size, *pixels)) {
                if (!convert_nv12_to_bgra(frame, size, *pixels, row_bytes)) {
                    if (!std::exchange(readback_failed, true))
                        LOG_WARNING() << "Screen capture: cannot read the ScreenCaptureKit frame for the preview";
                    return;
                }
            }
            publish_preview(mode,
                            BgraVideoFrameView{
                                .data = pixels->data(),
                                .stride = row_bytes,
                                .width = size.width,
                                .height = size.height,
                                .timestamp_us = timestamp_us,
                                .keep_alive = pixels,
                            });
        };

        const auto preview_native = [&](webrtc::VideoFrameBuffer& frame, int64_t timestamp_us, bool fresh) {
            const auto local = local_preview_.mode.load();
            if (preview_due(local, timestamp_us, fresh)) {
                if (const auto* pixels = CvPixelFrameBuffer::from(frame); pixels && pixels->whole())
                    publish_preview(local, pixels->gpu_view(timestamp_us));
                else
                    read_preview(local, frame, timestamp_us);
            }
            if (preview_due(PreviewMode::Remote, timestamp_us, fresh))
                read_preview(PreviewMode::Remote, frame, timestamp_us);
        };

        const auto switch_to_sck_cpu = [&](std::string_view reason) -> bool {
            LOG_WARNING() << "Screen capture: " << reason << "; switching ScreenCaptureKit to CPU";
            invalidate_held_frame();
            latest_native = nullptr;
            latest_cpu.reset();
            latest_thumbnail_.reset();
            if (backend)
                backend->stop();
            backend.reset();
            gpu_mode = false;
            if (auto started = start_dcapture(false)) {
                backend = std::move(*started);
                bind_wake();
                backend->set_active_demand(last_demand);
                return true;
            }
            bind_wake();
            return false;
        };

        bool terminal = false;
        bool idle_frame_pending = false;
        const auto poll_backend = [&](bool publish_now) {
            const auto now = CaptureHold::Clock::now();
            auto polled = backend->poll();
            switch (polled.status) {
                case ::dcapture::PollStatus::Frame: {
                    if (!polled.frame) {
                        if (publish_now)
                            hold_.on_unavailable(now);
                        return;
                    }
                    if (auto* cv = std::get_if<::dcapture::CvPixelSurface>(&polled.frame->surface)) {
                        if (!publish_now)
                            latest_native = nullptr;
                        auto wrapped = wrap_dcapture_cv_pixel_surface(*cv, *polled.frame);
                        if (!wrapped) {
                            if (publish_now)
                                hold_.on_unavailable(now);
                            return;
                        }
                        latest_cpu.reset();
                        latest_native = std::move(wrapped);
                        if (!publish_now) {
                            idle_frame_pending = true;
                            invalidate_held_frame();
                            return;
                        }
                        idle_frame_pending = false;
                        hold_.on_live(now);
                        const auto timestamp_us = webrtc::TimeMicros();
                        (void) submit_native(latest_native, timestamp_us);
                        preview_native(*latest_native, timestamp_us, true);
                        return;
                    }
                    if (const auto* cpu_surf = std::get_if<::dcapture::CpuBgraSurface>(&polled.frame->surface)) {
                        latest_native = nullptr;
                        if (!publish_now) {
                            if (auto owned = clone_dcapture_cpu_frame(*cpu_surf, *polled.frame)) {
                                latest_cpu = std::move(*owned);
                                idle_frame_pending = true;
                                invalidate_held_frame();
                            }
                            return;
                        }
                        idle_frame_pending = false;
                        latest_cpu = std::move(*polled.frame);
                        const auto* owned_cpu = std::get_if<::dcapture::CpuBgraSurface>(&latest_cpu->surface);
                        if (owned_cpu)
                            (void) deliver_dcapture_cpu_frame(*owned_cpu, *latest_cpu, webrtc::TimeMicros());
                        return;
                    }
                    LOG_ERROR() << "Screen capture: unexpected dcapture surface variant on macOS";
                    if (publish_now)
                        hold_.on_unavailable(now);
                    return;
                }

                case ::dcapture::PollStatus::NoFrame: {
                    if (!publish_now)
                        return;
                    if (idle_frame_pending) {
                        idle_frame_pending = false;
                        if (latest_native) {
                            hold_.on_live(now);
                            const auto timestamp_us = webrtc::TimeMicros();
                            (void) submit_native(latest_native, timestamp_us);
                            preview_native(*latest_native, timestamp_us, true);
                            return;
                        }
                        if (latest_cpu) {
                            const auto* owned_cpu = std::get_if<::dcapture::CpuBgraSurface>(&latest_cpu->surface);
                            if (owned_cpu) {
                                (void) deliver_dcapture_cpu_frame(*owned_cpu, *latest_cpu, webrtc::TimeMicros());
                                return;
                            }
                        }
                    }
                    if (latest_native) {
                        hold_.on_live(now);
                        const auto timestamp_us = webrtc::TimeMicros();
                        preview_native(*latest_native, timestamp_us, false);
                        repeat_idle_frame(timestamp_us, latest_native);
                        return;
                    }
                    if (latest_cpu) {
                        repeat_dcapture_cpu_frame(*latest_cpu, webrtc::TimeMicros());
                        return;
                    }
                    hold_.on_unavailable(now);
                    return;
                }

                case ::dcapture::PollStatus::Paused:
                    if (publish_now)
                        hold_.on_hidden();
                    return;

                case ::dcapture::PollStatus::SecureDesktop:
                    if (publish_now)
                        hold_.on_secure_desktop();
                    return;

                case ::dcapture::PollStatus::DeviceLost: {
                    idle_frame_pending = false;
                    if (!switch_to_sck_cpu("ScreenCaptureKit device lost")) {
                        mark_capture_ended("macOS screen capture failed after device loss");
                        terminal = true;
                    }
                    return;
                }

                case ::dcapture::PollStatus::Ended:
                    mark_capture_ended();
                    terminal = true;
                    return;

                case ::dcapture::PollStatus::Failed: {
                    idle_frame_pending = false;
                    if (gpu_mode) {
                        if (!switch_to_sck_cpu(polled.message.empty() ? "ScreenCaptureKit failed" : polled.message)) {
                            mark_capture_ended(polled.message.empty() ? "ScreenCaptureKit failed"
                                                                      : std::move(polled.message));
                            terminal = true;
                        }
                        return;
                    }
                    mark_capture_ended(polled.message.empty() ? "Desktop capture failed" : std::move(polled.message));
                    terminal = true;
                    return;
                }
            }
            LOG_ERROR() << "Screen capture: unknown dcapture poll status " << static_cast<int>(polled.status);
        };
        const std::function<void()> probe = [&] { poll_backend(true); };

        const std::function<bool(Clock::time_point)> wait_for_frame = [&](Clock::time_point wait_deadline) {
            if (should_wake_capture())
                return false;
            if (backend && backend->wait_for_frame(wait_deadline))
                return !should_wake_capture();
            return false;
        };

        auto deadline = Clock::now();
        Clock::time_point last_idle_probe{};
        do {
            observed_wake_generation_ = wake_generation_.load(std::memory_order_acquire);
            const bool active_demand = demand_active();
            if (backend && active_demand != last_demand) {
                last_demand = active_demand;
                backend->set_active_demand(active_demand);
                if (active_demand) {
                    deadline = Clock::now();
                    if (idle_frame_pending && hold_.paused())
                        hold_.on_live(CaptureHold::Clock::now());
                }
            }

            if (gpu_mode && !video_toolbox(GpuDeviceRequest::Snapshot)) {
                if (!switch_to_sck_cpu("VideoToolbox encoding is off or lost")) {
                    mark_capture_ended("macOS CPU capture fallback failed");
                    break;
                }
            }

            if (!active_demand) {
                if (capture_state_ != CaptureState::Running && capture_state_ != CaptureState::Paused)
                    break;
                const auto idle_now = Clock::now();
                if (backend &&
                    (last_idle_probe == Clock::time_point{} || idle_now - last_idle_probe >= kCaptureRetryEvery)) {
                    last_idle_probe = idle_now;
                    poll_backend(false);
                    if (terminal)
                        break;
                }
                if (!should_wake_capture())
                    wait_until(Clock::now() + kCaptureRetryEvery);
                deadline = Clock::now();
                continue;
            }

            if (!capture_tick(probe, false, max_fps, deadline, wait_for_frame) || terminal)
                break;
        } while (true);
    }

} // namespace driscord::media::detail
