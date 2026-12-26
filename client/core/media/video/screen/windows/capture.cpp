#include "media/video/screen/video_source.hpp"

#include "media/media_config.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/gpu/frame_geometry.hpp"
#include "media/video/gpu/windows/d3d11_device.hpp"
#include "media/video/gpu/windows/d3d11_frame_buffer.hpp"
#include "media/video/screen/dcapture_bridge.hpp"

#include <dcapture/dcapture.hpp>
#include <dcapture/platform/windows.hpp>

#include "rtc_base/time_utils.h"
#include "utils/log.hpp"
#include "utils/metrics.hpp"

#include <objbase.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace {
    bool screen_trace_enabled() {
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"DRISCORD_SCREEN_TRACE", value, static_cast<DWORD>(std::size(value))) == 1 &&
               value[0] == L'1';
    }

    bool dxgi_screen_trace_enabled() {
        wchar_t value[2]{};
        return screen_trace_enabled() &&
               GetEnvironmentVariableW(L"DRISCORD_SCREEN_TRACE_DXGI", value, static_cast<DWORD>(std::size(value))) ==
                   1 &&
               value[0] == L'1';
    }

    struct CaptureTrace {
        using Clock = utils::MetricsClock;

        explicit CaptureTrace(int fps)
            : max_fps(fps) {}

        ~CaptureTrace() { report(true); }

        const bool enabled = screen_trace_enabled();
        const int max_fps;
        Clock::time_point started = enabled ? Clock::now() : Clock::time_point{};
        std::optional<Clock::time_point> previous_tick;

        bool gpu = false;
        int preview_mode = 0;
        uint64_t ticks = 0;
        uint64_t frames = 0;
        uint64_t no_frame = 0;
        uint64_t failed = 0;
        uint64_t rejected = 0;

        uint64_t wgc_polls = 0;
        uint64_t wgc_frames = 0;
        uint64_t wgc_no_frame = 0;
        uint64_t wgc_failed = 0;

        utils::MillisecondSamples gap;
        utils::MillisecondSamples submit;

        void on_tick(bool textures, int mode) {
            if (!enabled)
                return;
            const auto now = Clock::now();
            if (previous_tick)
                gap.record(now - *previous_tick);

            previous_tick = now;
            ++ticks;
            gpu = textures;
            preview_mode = mode;
        }

        void report(bool force) {
            if (!enabled || (!ticks && !wgc_polls))
                return;
            const auto now = Clock::now();
            if (!force && now - started < driscord::media::kScreenTraceInterval)
                return;

            const double seconds = utils::seconds(now - started);
            if (ticks) {
                LOG_INFO() << std::format(
                    "Screen trace capture: seconds={:.2f} gpu={} max_fps={} preview_mode={} ticks={} "
                    "tick_gap_avg_ms={:.3f} tick_gap_max_ms={:.3f} frames={} no_frame={} failed={} "
                    "submit={} rejected={} submit_avg_ms={:.3f} submit_max_ms={:.3f}",
                    seconds,
                    gpu,
                    max_fps,
                    preview_mode,
                    ticks,
                    gap.average(),
                    gap.max,
                    frames,
                    no_frame,
                    failed,
                    submit.count,
                    rejected,
                    submit.average(),
                    submit.max);
            }
            if (wgc_polls) {
                const double fps = seconds > 0.0 ? static_cast<double>(wgc_frames) / seconds : 0.0;
                LOG_INFO() << std::format(
                    "Screen trace WGC: seconds={:.2f} polls={} frames={} fps={:.1f} no_frame={} failed={}",
                    seconds,
                    wgc_polls,
                    wgc_frames,
                    fps,
                    wgc_no_frame,
                    wgc_failed);
            }

            started = now;
            ticks = frames = no_frame = failed = rejected = 0;
            wgc_polls = wgc_frames = wgc_no_frame = wgc_failed = 0;
            gap = submit = {};
            previous_tick.reset();
        }
    };

    enum class WinCpuTier
    {
        Wgc,
        Dxgi,
        Gdi,
        Exhausted,
    };

    class CaptureThreadContext final {
    public:
        CaptureThreadContext()
            : initialized_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}

        ~CaptureThreadContext() {
            if (initialized_) {
                CoUninitialize();
            }
        }

        CaptureThreadContext(const CaptureThreadContext&) = delete;
        CaptureThreadContext& operator=(const CaptureThreadContext&) = delete;

    private:
        bool initialized_;
    };

    class Win32CaptureWaiter final {
    public:
        Win32CaptureWaiter() {
            timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            if (!timer_) {
                timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
            }
            wake_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        }

        ~Win32CaptureWaiter() {
            if (wake_event_) {
                CloseHandle(wake_event_);
            }
            if (timer_) {
                CloseHandle(timer_);
            }
        }

        Win32CaptureWaiter(const Win32CaptureWaiter&) = delete;
        Win32CaptureWaiter& operator=(const Win32CaptureWaiter&) = delete;

        [[nodiscard]] bool ready() const noexcept { return timer_ != nullptr && wake_event_ != nullptr; }

        void signal() noexcept {
            if (wake_event_) {
                SetEvent(wake_event_);
            }
        }

        void reset_signal() noexcept {
            if (wake_event_) {
                ResetEvent(wake_event_);
            }
        }

        bool wait_until(utils::MetricsClock::time_point deadline) noexcept {
            const auto remaining = deadline - utils::MetricsClock::now();
            if (remaining <= utils::MetricsClock::duration::zero()) {
                return true;
            }
            LARGE_INTEGER due{};
            const auto ticks =
                std::chrono::duration_cast<std::chrono::duration<LONGLONG, std::ratio<1, 10'000'000>>>(remaining)
                    .count();
            due.QuadPart = -std::max<LONGLONG>(ticks, 1);
            if (!SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
                return false;
            }
            const HANDLE handles[2] = {wake_event_, timer_};
            const DWORD result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            return result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0 + 1;
        }

    private:
        HANDLE timer_ = nullptr;
        HANDLE wake_event_ = nullptr;
    };

    using namespace driscord::media;
} // namespace

namespace driscord::media::detail {
    using Clock = utils::MetricsClock;

    void DesktopVideoSource::wait_until(Clock::time_point deadline) {
        auto* waiter = static_cast<Win32CaptureWaiter*>(platform_waiter_);
        if (!waiter || !waiter->ready()) {
            wait_until_cv(deadline);
            return;
        }
        {
            std::scoped_lock lock(wake_mutex_);
            if (should_wake_capture()) {
                return;
            }
            waiter->reset_signal();
        }
        if (!waiter->wait_until(deadline)) {
            wait_until_cv(deadline);
        }
    }

    void DesktopVideoSource::run_capture(DesktopCaptureKind kind,
                                         int64_t source_id,
                                         int max_fps,
                                         WindowCaptureMethod window_method,
                                         const std::function<void(bool)>& ready) {
        ensure_dcapture_logging();
        CaptureThreadContext context;
        Win32CaptureWaiter waiter;
        std::shared_ptr<::dcapture::CaptureBackend> backend;
        struct WaiterGuard {
            DesktopVideoSource& source;
            std::shared_ptr<::dcapture::CaptureBackend>& backend;
            ~WaiterGuard() {
                source.set_cancel_handler({});
                source.set_wake_handler({});
                source.platform_waiter_ = nullptr;
                if (backend)
                    backend->stop();
            }
        } waiter_guard{*this, backend};

        if (waiter.ready())
            platform_waiter_ = &waiter;

        const auto bind_wake = [&] {
            const std::weak_ptr<::dcapture::CaptureBackend> weak_backend = backend;
            set_wake_handler([&waiter, weak_backend] {
                waiter.signal();
                if (auto active = weak_backend.lock())
                    active->wake();
            });
        };
        bind_wake();

        FrameSize max_size;
        {
            std::scoped_lock lock(mutex_);
            max_size = {frame_.max_resolution.first, frame_.max_resolution.second};
        }

        CaptureTrace trace(max_fps);
        const bool dxgi_trace = kind == DesktopCaptureKind::Screen && dxgi_screen_trace_enabled();
        if (dxgi_trace)
            LOG_INFO() << "Screen trace: DXGI Desktop Duplication CPU diagnostic requested";

        const auto start_method =
            [&](::dcapture::WindowsMethod method, bool gpu_output, const std::shared_ptr<D3dDevice>& d3d)
            -> std::expected<std::shared_ptr<::dcapture::CaptureBackend>, std::string> {
            auto config = make_dcapture_config(kind, source_id, max_fps, max_size, gpu_output);
            config.windows.method = method;
            config.windows.capture_cursor = true;
            config.windows.hide_border = true;
            config.windows.enable_hybrid_gpu = true;
            config.windows.enable_subwindow_compose = true;
            if (gpu_output && d3d && d3d->device) {
                config.windows.d3d11_device = d3d->device.Get();
                config.windows.preferred_adapter_luid = static_cast<uint64_t>(luid_value(d3d->luid));
            }
            auto created = ::dcapture::create_platform_backend(config);
            if (!created)
                return std::unexpected(created.error());
            auto candidate = std::shared_ptr<::dcapture::CaptureBackend>(std::move(*created));
            if (auto started = candidate->start(config); !started)
                return std::unexpected(started.error());
            return candidate;
        };

        const auto next_cpu_tier = [&](WinCpuTier current) noexcept -> WinCpuTier {
            switch (current) {
                case WinCpuTier::Wgc:
                    return kind == DesktopCaptureKind::Screen ? WinCpuTier::Dxgi : WinCpuTier::Gdi;
                case WinCpuTier::Dxgi:
                    return WinCpuTier::Gdi;
                case WinCpuTier::Gdi:
                case WinCpuTier::Exhausted:
                    return WinCpuTier::Exhausted;
            }
            LOG_ERROR() << "Windows capture: unknown CPU tier " << static_cast<int>(current);
            return WinCpuTier::Exhausted;
        };

        const auto initial_cpu_tier = [&]() noexcept -> WinCpuTier {
            if (dxgi_trace)
                return WinCpuTier::Dxgi;
            if (kind == DesktopCaptureKind::Screen || window_method == WindowCaptureMethod::Wgc)
                return WinCpuTier::Wgc;
            return WinCpuTier::Gdi;
        };

        const auto start_cpu_from =
            [&](WinCpuTier start_tier,
                WinCpuTier& active_tier) -> std::expected<std::shared_ptr<::dcapture::CaptureBackend>, std::string> {
            std::string last_error = "Windows CPU capture exhausted";
            for (auto tier = start_tier; tier != WinCpuTier::Exhausted; tier = next_cpu_tier(tier)) {
                ::dcapture::WindowsMethod method = ::dcapture::WindowsMethod::Gdi;
                switch (tier) {
                    case WinCpuTier::Wgc:
                        method = ::dcapture::WindowsMethod::Wgc;
                        break;
                    case WinCpuTier::Dxgi:
                        method = ::dcapture::WindowsMethod::Dxgi;
                        break;
                    case WinCpuTier::Gdi:
                        method = ::dcapture::WindowsMethod::Gdi;
                        break;
                    case WinCpuTier::Exhausted:
                        continue;
                }
                auto started = start_method(method, false, nullptr);
                if (started) {
                    active_tier = tier;
                    return started;
                }
                last_error = started.error();
                LOG_WARNING() << "Screen capture: Windows CPU backend (" << ::dcapture::windows_method_name(method)
                              << ") failed: " << last_error;
            }
            active_tier = WinCpuTier::Exhausted;
            return std::unexpected(std::move(last_error));
        };

        const auto hardware = gpu_device_ ? gpu_device_(GpuDeviceRequest::Probe) : std::nullopt;
        auto device = hardware ? hardware->d3d : nullptr;
        const bool wgc_ok = ::dcapture::windows::wgc_supported();
        bool gpu_mode = false;
        WinCpuTier cpu_tier = WinCpuTier::Exhausted;
        std::optional<Clock::time_point> gpu_first_frame_deadline;
        if (!dxgi_trace &&
            choose_capture_route(device != nullptr, wgc_ok, kind, window_method) == CaptureRoute::Textures) {
            auto started = start_method(::dcapture::WindowsMethod::Wgc, true, device);
            if (started) {
                backend = std::move(*started);
                gpu_mode = true;
                gpu_first_frame_deadline = Clock::now() + kWgcGpuFirstFrameTimeout;
                LOG_INFO() << "Screen capture: dcapture Windows Graphics Capture into Direct3D 11 textures on "
                           << device->name;
            } else {
                LOG_INFO() << "Screen capture: CPU path, " << started.error();
            }
        }
        if (!backend) {
            auto started = start_cpu_from(initial_cpu_tier(), cpu_tier);
            if (!started) {
                ready(false);
                report_error(started.error());
                return;
            }
            backend = std::move(*started);
            gpu_mode = false;
        }
        bind_wake();
        ready(true);

        D3d11WrapState d3d_wrap;
        webrtc::scoped_refptr<D3d11FrameBuffer> latest_native_frame;
        std::optional<::dcapture::CapturedFrame> latest_cpu_frame;
        bool last_demand = demand_active();
        backend->set_active_demand(last_demand);

        struct PreviewReader {
            std::unique_ptr<D3d11PreviewReader> reader;
            uint64_t generation = 0;
            PreviewMode mode = PreviewMode::Disabled;
            bool failed = false;
        };
        PreviewReader local, remote;
        bool gpu_preview_failed = false;
        std::optional<Clock::time_point> gpu_retry_at;
        bool awaiting_texture = false;
        int gpu_retry_attempts = 0;

        const auto schedule_gpu_retry = [&](const char* reason) {
            ++gpu_retry_attempts;
            if (gpu_retry_attempts <= kWgcGpuRetryMaxAttempts) {
                const int shift = std::min(gpu_retry_attempts - 1, 3);
                const auto delay = std::min(kWgcGpuRetryInterval * (1 << shift), kWgcGpuRetryMaxInterval);
                gpu_retry_at = Clock::now() + delay;
            } else {
                gpu_retry_at.reset();
                LOG_WARNING() << "Screen capture: WGC GPU capture recovery exhausted after " << kWgcGpuRetryMaxAttempts
                              << " attempts, staying on CPU (" << reason << ")";
            }
        };
        if (!gpu_mode && !dxgi_trace && device &&
            choose_capture_route(true, wgc_ok, kind, window_method) == CaptureRoute::Textures) {
            schedule_gpu_retry("initial start failed");
        }

        const auto switch_to_cpu = [&](const char* reason, bool allow_retry) -> bool {
            LOG_WARNING() << "Screen capture: Direct3D 11 textures failed (" << reason << "); capturing on the CPU";
            if (backend)
                backend->stop();
            backend.reset();
            gpu_mode = false;
            latest_native_frame = nullptr;
            d3d_wrap = {};
            local = {};
            remote = {};
            gpu_first_frame_deadline.reset();
            if (allow_retry)
                schedule_gpu_retry(reason);
            else {
                gpu_retry_at.reset();
                gpu_retry_attempts = 0;
            }
            auto started = start_cpu_from(initial_cpu_tier(), cpu_tier);
            if (!started)
                return false;
            backend = std::move(*started);
            bind_wake();
            backend->set_active_demand(last_demand);
            return true;
        };

        const auto advance_cpu_fallback = [&](std::string_view reason) -> bool {
            const auto next = next_cpu_tier(cpu_tier);
            if (next == WinCpuTier::Exhausted)
                return false;
            LOG_WARNING() << "Screen capture: Windows CPU capture failed (" << reason << "); trying next fallback tier";
            if (backend)
                backend->stop();
            backend.reset();
            latest_cpu_frame.reset();
            auto started = start_cpu_from(next, cpu_tier);
            if (!started)
                return false;
            backend = std::move(*started);
            bind_wake();
            backend->set_active_demand(last_demand);
            return true;
        };

        const auto complete_preview = [&](PreviewReader& output,
                                          std::expected<std::optional<BgraVideoFrameView>, HRESULT> preview) {
            if (!preview) {
                LOG_WARNING() << "Screen capture: Direct3D 11 RGB preview failed; disabling the preview";
                output.reader.reset();
                output.failed = true;
            } else if (*preview) {
                publish_preview(output.mode, std::move(**preview));
            }
        };

        const auto queue_preview = [&](const D3d11FrameBuffer& frame, int64_t timestamp_us, bool fresh) {
            for (auto* output : {&local, &remote}) {
                const auto mode = output->mode;
                const auto& demand = output == &local ? local_preview_ : remote_preview_;
                if (output->failed || output->generation != demand.generation ||
                    !preview_due(mode, timestamp_us, fresh))
                    continue;

                using Mode = D3d11PreviewReader::Mode;
                const auto size = mode == PreviewMode::Remote    ? Mode::Remote
                                  : mode == PreviewMode::Bounded ? Mode::Bounded
                                                                 : Mode::FullResolution;
                if (!output->reader)
                    output->reader = std::make_unique<D3d11PreviewReader>(device);
                if (mode != PreviewMode::Remote && !gpu_preview_failed &&
                    choose_preview_route(mode, luid_value(device->luid), render_adapter_ ? render_adapter_() : 0) ==
                        PreviewRoute::Gpu) {
                    auto drawn = output->reader->draw(frame, timestamp_us, size);
                    if (drawn) {
                        if (*drawn)
                            publish_preview(mode, std::move(**drawn));
                        continue;
                    }
                    LOG_WARNING() << "Screen capture: Direct3D 11 GPU preview failed ("
                                  << std::format("0x{:08X}", static_cast<unsigned long>(drawn.error()))
                                  << "); reading the preview back to the CPU";
                    gpu_preview_failed = true;
                }
                complete_preview(*output, output->reader->poll(frame, timestamp_us, size));
            }
        };

        bool terminal = false;
        bool idle_frame_pending = false;
        const auto poll_backend = [&](bool publish_now) {
            if (!backend) {
                if (publish_now)
                    hold_.on_unavailable(CaptureHold::Clock::now());
                return;
            }
            const auto now = CaptureHold::Clock::now();
            if (publish_now && trace.enabled && gpu_mode)
                ++trace.wgc_polls;
            auto polled = backend->poll();
            switch (polled.status) {
                case ::dcapture::PollStatus::Frame: {
                    if (!polled.frame) {
                        if (publish_now)
                            hold_.on_unavailable(now);
                        return;
                    }
                    if (publish_now && trace.enabled)
                        ++trace.frames;

                    if (auto* d3d_surf = std::get_if<::dcapture::D3d11Surface>(&polled.frame->surface)) {
                        const int content_w = d3d_surf->content.empty() ? d3d_surf->width : d3d_surf->content.width;
                        const int content_h = d3d_surf->content.empty() ? d3d_surf->height : d3d_surf->content.height;
                        if (content_w <= 1 && content_h <= 1) {
                            if (publish_now)
                                hold_.on_hidden();
                            return;
                        }
                        if (!publish_now)
                            latest_native_frame = nullptr;
                        auto wrapped = wrap_dcapture_d3d11_surface(*d3d_surf, *polled.frame, device, d3d_wrap);
                        if (!wrapped) {
                            if (trace.enabled) {
                                ++trace.failed;
                                ++trace.wgc_failed;
                            }
                            idle_frame_pending = false;
                            if (!switch_to_cpu(wrapped.error().c_str(), true)) {
                                mark_capture_ended(wrapped.error());
                                terminal = true;
                            }
                            return;
                        }
                        if (!*wrapped) {
                            // External slot pool busy: drop cleanly without tearing down GPU capture.
                            return;
                        }
                        // Reset recovery counters only after wrapping succeeds.
                        gpu_first_frame_deadline.reset();
                        gpu_retry_attempts = 0;
                        latest_cpu_frame.reset();
                        latest_native_frame = std::move(*wrapped);
                        if (!publish_now) {
                            idle_frame_pending = true;
                            invalidate_held_frame();
                            return;
                        }
                        idle_frame_pending = false;
                        if (trace.enabled)
                            ++trace.wgc_frames;
                        hold_.on_live(now);
                        const auto timestamp_us = webrtc::TimeMicros();
                        {
                            utils::ScopedDuration duration(trace.enabled ? &trace.submit : nullptr);
                            if (!submit_native(latest_native_frame, timestamp_us) && trace.enabled)
                                ++trace.rejected;
                        }
                        queue_preview(*latest_native_frame, timestamp_us, true);
                        return;
                    }

                    if (const auto* cpu_surf = std::get_if<::dcapture::CpuBgraSurface>(&polled.frame->surface)) {
                        latest_native_frame = nullptr;
                        if (!publish_now) {
                            if (auto owned = clone_dcapture_cpu_frame(*cpu_surf, *polled.frame)) {
                                latest_cpu_frame = std::move(*owned);
                                idle_frame_pending = true;
                                invalidate_held_frame();
                            }
                            return;
                        }
                        idle_frame_pending = false;
                        latest_cpu_frame = std::move(*polled.frame);
                        const auto* owned_cpu = std::get_if<::dcapture::CpuBgraSurface>(&latest_cpu_frame->surface);
                        if (owned_cpu) {
                            utils::ScopedDuration duration(trace.enabled ? &trace.submit : nullptr);
                            if (!deliver_dcapture_cpu_frame(*owned_cpu, *latest_cpu_frame, webrtc::TimeMicros()) &&
                                trace.enabled)
                                ++trace.rejected;
                        }
                        return;
                    }

                    LOG_ERROR() << "Screen capture: unexpected dcapture surface variant on Windows";
                    if (publish_now)
                        hold_.on_unavailable(now);
                    return;
                }

                case ::dcapture::PollStatus::NoFrame: {
                    if (!publish_now)
                        return;
                    if (idle_frame_pending) {
                        idle_frame_pending = false;
                        if (gpu_mode && latest_native_frame) {
                            hold_.on_live(now);
                            const auto timestamp_us = webrtc::TimeMicros();
                            {
                                utils::ScopedDuration duration(trace.enabled ? &trace.submit : nullptr);
                                if (!submit_native(latest_native_frame, timestamp_us) && trace.enabled)
                                    ++trace.rejected;
                            }
                            queue_preview(*latest_native_frame, timestamp_us, true);
                            return;
                        }
                        if (latest_cpu_frame) {
                            const auto* owned_cpu = std::get_if<::dcapture::CpuBgraSurface>(&latest_cpu_frame->surface);
                            if (owned_cpu) {
                                utils::ScopedDuration duration(trace.enabled ? &trace.submit : nullptr);
                                if (!deliver_dcapture_cpu_frame(*owned_cpu, *latest_cpu_frame, webrtc::TimeMicros()) &&
                                    trace.enabled)
                                    ++trace.rejected;
                                return;
                            }
                        }
                    }
                    if (gpu_mode)
                        awaiting_texture = true;
                    if (trace.enabled) {
                        ++trace.no_frame;
                        if (gpu_mode)
                            ++trace.wgc_no_frame;
                    }

                    if (gpu_mode) {
                        if (!latest_native_frame) {
                            if (gpu_first_frame_deadline && now >= *gpu_first_frame_deadline) {
                                if (!switch_to_cpu("no first frame within timeout", true)) {
                                    mark_capture_ended("Windows GPU capture produced no frame");
                                    terminal = true;
                                }
                                return;
                            }
                            hold_.on_unavailable(now);
                            return;
                        }
                        hold_.on_live(now);
                        const auto timestamp_us = webrtc::TimeMicros();
                        queue_preview(*latest_native_frame, timestamp_us, false);
                        repeat_idle_frame(timestamp_us, latest_native_frame);
                        return;
                    }

                    if (latest_cpu_frame) {
                        repeat_dcapture_cpu_frame(*latest_cpu_frame, webrtc::TimeMicros());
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
                    if (trace.enabled) {
                        ++trace.failed;
                        if (gpu_mode)
                            ++trace.wgc_failed;
                    }
                    if (gpu_mode) {
                        if (!switch_to_cpu("Direct3D 11 device lost", true)) {
                            mark_capture_ended("Direct3D 11 device lost");
                            terminal = true;
                        }
                    } else {
                        latest_cpu_frame.reset();
                        if (publish_now)
                            hold_.on_hidden();
                        if (!advance_cpu_fallback("device lost")) {
                            auto restarted = start_cpu_from(cpu_tier, cpu_tier);
                            if (!restarted) {
                                mark_capture_ended(restarted.error());
                                terminal = true;
                            } else {
                                if (backend)
                                    backend->stop();
                                backend = std::move(*restarted);
                                bind_wake();
                                backend->set_active_demand(last_demand);
                            }
                        }
                    }
                    return;
                }

                case ::dcapture::PollStatus::Ended:
                    mark_capture_ended();
                    terminal = true;
                    return;

                case ::dcapture::PollStatus::Failed: {
                    idle_frame_pending = false;
                    if (trace.enabled) {
                        ++trace.failed;
                        if (gpu_mode)
                            ++trace.wgc_failed;
                    }
                    const std::string reason = polled.message.empty() ? "poll failed" : polled.message;
                    if (gpu_mode) {
                        if (!switch_to_cpu(reason.c_str(), true)) {
                            mark_capture_ended(reason);
                            terminal = true;
                        }
                        return;
                    }
                    if (advance_cpu_fallback(reason))
                        return;
                    mark_capture_ended(reason);
                    terminal = true;
                    return;
                }
            }

            LOG_ERROR() << "Windows capture probe: unknown dcapture poll status " << static_cast<int>(polled.status);
        };
        const std::function<void()> probe = [&] { poll_backend(true); };

        const auto window = reinterpret_cast<HWND>(static_cast<intptr_t>(source_id));
        const std::function<bool(Clock::time_point)> wait_for_frame = [&](Clock::time_point wait_deadline) {
            if (should_wake_capture())
                return false;
            // A fresh frame consumes this tick. Only an empty poll may wake before the next deadline.
            if (awaiting_texture && gpu_mode && backend) {
                if (backend->wait_for_frame(wait_deadline))
                    return !should_wake_capture();
                return false;
            }
            wait_until(wait_deadline);
            return false;
        };

        auto deadline = Clock::now();
        Clock::time_point last_idle_probe{};
        do {
            // Closing to the tray can leave the window handle alive.
            if (kind == DesktopCaptureKind::Window && (!IsWindow(window) || !IsWindowVisible(window))) {
                mark_capture_ended();
                break;
            }

            observed_wake_generation_ = wake_generation_.load(std::memory_order_acquire);
            const bool active_demand = demand_active();
            if (active_demand != last_demand) {
                last_demand = active_demand;
                if (backend)
                    backend->set_active_demand(active_demand);
                if (active_demand) {
                    deadline = Clock::now();
                    if (idle_frame_pending && hold_.paused())
                        hold_.on_live(CaptureHold::Clock::now());
                }
            }

            awaiting_texture = false;
            trace.on_tick(gpu_mode, static_cast<int>(local_preview_.mode.load()));
            const bool hidden =
                kind == DesktopCaptureKind::Window && ::dcapture::windows::is_window_hidden_or_cloaked(source_id);

            const auto current_hardware = gpu_device_ ? gpu_device_(GpuDeviceRequest::Snapshot) : std::nullopt;
            const auto current_device = current_hardware ? current_hardware->d3d : nullptr;
            if (gpu_mode && !current_device) {
                LOG_INFO() << "Screen capture: hardware video encoding is off or lost; capturing on the CPU";
                if (!switch_to_cpu("hardware encoding off", false)) {
                    mark_capture_ended("Windows CPU capture fallback failed");
                    break;
                }
            }
            if (!gpu_mode && current_device) {
                const bool fresh_device = current_device != device;
                const bool retry_due = !fresh_device && !hidden && gpu_retry_at && Clock::now() >= *gpu_retry_at &&
                                       gpu_retry_attempts <= kWgcGpuRetryMaxAttempts;
                if (fresh_device || retry_due) {
                    if (fresh_device) {
                        device = current_device;
                        gpu_retry_at.reset();
                        gpu_retry_attempts = 0;
                    }
                    if (!dxgi_trace &&
                        choose_capture_route(true, wgc_ok, kind, window_method) == CaptureRoute::Textures) {
                        auto started = start_method(::dcapture::WindowsMethod::Wgc, true, device);
                        if (started) {
                            if (backend)
                                backend->stop();
                            backend = std::move(*started);
                            bind_wake();
                            backend->set_active_demand(last_demand);
                            gpu_mode = true;
                            latest_native_frame = nullptr;
                            latest_cpu_frame.reset();
                            d3d_wrap = {};
                            local = {};
                            remote = {};
                            gpu_preview_failed = false;
                            gpu_retry_at.reset();
                            gpu_first_frame_deadline = Clock::now() + kWgcGpuFirstFrameTimeout;
                            LOG_INFO() << "Screen capture: "
                                       << (fresh_device ? "hardware device recovered; " : "WGC GPU capture recovered; ")
                                       << "dcapture WGC into Direct3D 11 textures on " << device->name;
                        } else if (fresh_device) {
                            LOG_WARNING()
                                << "Screen capture: recovered GPU capture is unavailable, " << started.error();
                        } else {
                            schedule_gpu_retry(started.error().c_str());
                        }
                    } else {
                        gpu_retry_at.reset();
                    }
                }
            }

            // NV12 drawing and asynchronous BGRA readback have separate staging state.
            const auto collect = [&](PreviewReader& output, const PreviewOutput& demand) {
                const auto generation = demand.generation.load();
                const auto mode = demand.mode.load();
                if (!gpu_mode || mode == PreviewMode::Disabled || hidden) {
                    output = {};
                } else if (output.generation != generation || output.mode != mode) {
                    output = {nullptr, generation, mode};
                } else if (output.reader) {
                    complete_preview(output, output.reader->collect());
                }
            };
            collect(local, local_preview_);
            collect(remote, remote_preview_);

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

            const bool running = capture_tick(probe, hidden, max_fps, deadline, wait_for_frame);
            trace.report(false);
            if (!running || terminal) {
                break;
            }
        } while (true);
    }

} // namespace driscord::media::detail
