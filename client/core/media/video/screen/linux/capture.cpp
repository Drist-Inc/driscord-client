#include "media/video/screen/video_source.hpp"

#include "media/video/screen/dcapture_bridge.hpp"
#include "utils/log.hpp"

#include <dcapture/dcapture.hpp>
#include <dcapture/platform/linux.hpp>

#include "common_video/framerate_controller.h"
#include "rtc_base/time_utils.h"

#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/gpu/linux/cuda_dmabuf_converter.hpp"
#include "media/video/gpu/linux/cuda_frames.hpp"
#include "media/video/gpu/linux/ffmpeg_frames.hpp"
#include "media/video/gpu/linux/vaapi_dmabuf_converter.hpp"
#include "media/video/gpu/linux/vaapi_frames.hpp"
#include "media/video/screen/linux/pipewire_gpu_capture.hpp"

#include <algorithm>
#include <chrono>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using Clock = utils::MetricsClock;

    // The control thread can cancel portal startup, but only the capture thread may stop polling.
    struct PortalStartupGate final {
        std::mutex mutex;
        bool starting = false;
        bool cancel_requested = false;
        std::weak_ptr<::dcapture::CaptureBackend> backend;

        void cancel_from_control_thread() {
            std::shared_ptr<::dcapture::CaptureBackend> active;
            {
                std::scoped_lock lock(mutex);
                cancel_requested = true;
                if (!starting)
                    return;
                active = backend.lock();
            }
            if (active)
                active->cancel_start();
        }

        [[nodiscard]] std::expected<void, std::string>
        start_portal(const std::shared_ptr<::dcapture::CaptureBackend>& b, const ::dcapture::CaptureConfig& config) {
            {
                std::scoped_lock lock(mutex);
                if (cancel_requested)
                    return std::unexpected(std::string("Portal capture cancelled"));
                starting = true;
                backend = b;
            }
            struct FinishGuard {
                PortalStartupGate& gate;
                ~FinishGuard() {
                    std::scoped_lock lock(gate.mutex);
                    gate.starting = false;
                    gate.backend.reset();
                }
            } guard{*this};
            return b->start(config);
        }
    };

    class LinuxGpuMetrics final {
    public:
        [[nodiscard]] uint64_t record_received(int width, int height, int64_t pts_ns, Clock::time_point now) {
            std::scoped_lock lock(mutex_);
            ++diagnostic_.received;
            diagnostic_.source_width = width;
            diagnostic_.source_height = height;
            if (!window_)
                return 0;
            if (last_pts_ns_ >= 0 && pts_ns > last_pts_ns_)
                window_->pts_intervals.add(std::chrono::nanoseconds(pts_ns - last_pts_ns_));
            last_pts_ns_ = pts_ns;
            if (window_->received++ > 0)
                window_->intervals.add(now - last_received_);
            last_received_ = now;
            return generation_;
        }

        void record_rate_limited(uint64_t generation) {
            std::scoped_lock lock(mutex_);
            ++diagnostic_.rate_limited;
            if (window_ && generation != 0 && generation == generation_)
                ++window_->rate_limited;
        }

        void record_converted(uint64_t generation, Clock::duration conversion_time, Clock::time_point received_at) {
            std::scoped_lock lock(mutex_);
            ++diagnostic_.converted;
            ++diagnostic_.consumed;
            if (window_ && generation != 0 && generation == generation_) {
                ++window_->converted;
                ++window_->consumed;
                window_->conversion.add(conversion_time);
                window_->age.add(Clock::now() - received_at);
            }
        }

        void record_no_slot(uint64_t generation, Clock::duration conversion_time) {
            std::scoped_lock lock(mutex_);
            ++diagnostic_.no_slot;
            if (window_ && generation != 0 && generation == generation_) {
                ++window_->no_slot;
                window_->conversion.add(conversion_time);
            }
        }

        void record_conversion_failed(uint64_t generation, Clock::duration conversion_time) {
            std::scoped_lock lock(mutex_);
            ++diagnostic_.conversion_failed;
            if (window_ && generation != 0 && generation == generation_) {
                ++window_->conversion_failed;
                window_->conversion.add(conversion_time);
            }
        }

        [[nodiscard]] CaptureMetrics diagnostic() const {
            std::scoped_lock lock(mutex_);
            return diagnostic_;
        }

        void begin() {
            std::scoped_lock lock(mutex_);
            window_ = std::make_unique<CaptureMetrics>();
            ++generation_;
            last_pts_ns_ = -1;
        }

        [[nodiscard]] std::optional<CaptureMetrics> finish() {
            std::scoped_lock lock(mutex_);
            if (!window_)
                return std::nullopt;
            CaptureMetrics result = std::move(*window_);
            window_.reset();
            return result;
        }

    private:
        mutable std::mutex mutex_;
        CaptureMetrics diagnostic_;
        std::unique_ptr<CaptureMetrics> window_;
        uint64_t generation_ = 0;
        Clock::time_point last_received_{};
        int64_t last_pts_ns_ = -1;
    };

    std::expected<std::unique_ptr<DmaBufConverter>, std::string>
    create_linux_cuda_converter(const std::shared_ptr<const CudaDriver>& driver, int ordinal) {
        if (!driver)
            return std::unexpected("the CUDA driver is unavailable");
        return create_cuda_dmabuf_converter(driver, ordinal);
    }

    std::optional<std::filesystem::path> vaapi_render_node_from_id(std::string_view id) {
        constexpr std::string_view kPrefix = "vaapi:";
        if (!id.starts_with(kPrefix) || id.size() <= kPrefix.size())
            return std::nullopt;
        return std::filesystem::path(id.substr(kPrefix.size()));
    }
} // namespace

namespace driscord::media::detail {

    void DesktopVideoSource::wait_until(Clock::time_point deadline) { wait_until_cv(deadline); }

    void DesktopVideoSource::run_capture(DesktopCaptureKind kind,
                                         int64_t source_id,
                                         int max_fps,
                                         [[maybe_unused]] WindowCaptureMethod window_method,
                                         const std::function<void(bool)>& ready) {
        ensure_dcapture_logging();

        FrameSize max_size;
        {
            std::scoped_lock lock(mutex_);
            max_size = {frame_.max_resolution.first, frame_.max_resolution.second};
        }

        const auto linux_gpu_device = [this](GpuDeviceRequest request) -> std::optional<HardwareDevice> {
            auto device = gpu_device_ ? gpu_device_(request) : std::nullopt;
            if (device && device->backend != HardwareBackend::Nvenc && device->backend != HardwareBackend::Vaapi)
                return std::nullopt;
            return device;
        };

        std::unique_ptr<DmaBufConverter> converter;
        std::shared_ptr<LinuxGpuMetrics> gpu_metrics;
        int64_t gpu_adapter = 0;
        std::optional<HardwareBackend> active_gpu_backend;
        std::string active_gpu_id;
        if (const auto device =
                kind == DesktopCaptureKind::Portal ? linux_gpu_device(GpuDeviceRequest::Probe) : std::nullopt) {
            if (device->backend == HardwareBackend::Nvenc) {
                const auto driver = load_cuda_driver();
                auto created = create_linux_cuda_converter(driver, device->device.ordinal);
                if (created) {
                    converter = std::move(*created);
                    gpu_metrics = std::make_shared<LinuxGpuMetrics>();
                    const auto node = cuda_render_node(*driver, device->device.ordinal);
                    gpu_adapter = node ? device_number(*node) : 0;
                    active_gpu_backend = HardwareBackend::Nvenc;
                    active_gpu_id = device->id;
                    LOG_INFO() << "Screen capture: dcapture PipeWire DMA-BUF into CUDA NV12 on " << device->name;
                } else {
                    LOG_INFO() << "Screen capture: CPU path, " << created.error();
                }
            } else if (device->backend == HardwareBackend::Vaapi) {
                const auto node = vaapi_render_node_from_id(device->id);
                if (node) {
                    auto created = create_vaapi_dmabuf_converter(*node);
                    if (created) {
                        converter = std::move(*created);
                        gpu_metrics = std::make_shared<LinuxGpuMetrics>();
                        gpu_adapter = device_number(*node);
                        active_gpu_backend = HardwareBackend::Vaapi;
                        active_gpu_id = device->id;
                        LOG_INFO() << "Screen capture: dcapture PipeWire DMA-BUF into VA-API NV12 on " << device->name;
                    } else {
                        LOG_INFO() << "Screen capture: CPU path, " << created.error();
                    }
                } else {
                    LOG_INFO() << "Screen capture: CPU path, invalid VA-API device id " << device->id;
                }
            }
        }

        auto make_config = [&](bool gpu_enabled, std::string restore_token) {
            auto config = make_dcapture_config(kind, source_id, max_fps, max_size, gpu_enabled);
            config.linux_opts.target_drm_device_id = gpu_enabled ? static_cast<uint64_t>(gpu_adapter) : 0;
            config.linux_opts.prefer_dmabuf = gpu_enabled;
            config.linux_opts.enable_explicit_sync = true;
            config.linux_opts.enable_early_release = true;
            config.linux_opts.restore_token = std::move(restore_token);
            config.linux_opts.allow_x11_fallback = kind != DesktopCaptureKind::Portal;
            config.linux_opts.embed_cursor = true;
            return config;
        };

        const bool initial_gpu = converter != nullptr;
        auto config = make_config(initial_gpu, {});
        auto created_backend = ::dcapture::create_platform_backend(config);
        if (!created_backend) {
            ready(false);
            report_error(created_backend.error());
            return;
        }
        auto backend = std::shared_ptr<::dcapture::CaptureBackend>(std::move(*created_backend));
        auto portal_gate = std::make_shared<PortalStartupGate>();

        struct BackendGuard {
            DesktopVideoSource& source;
            std::shared_ptr<::dcapture::CaptureBackend>& backend;
            ~BackendGuard() {
                source.set_cancel_handler({});
                source.set_wake_handler({});
                if (backend)
                    backend->stop();
            }
        } backend_guard{*this, backend};

        const auto bind_wake_handler = [&] {
            const std::weak_ptr<::dcapture::CaptureBackend> weak_backend = backend;
            set_wake_handler([weak_backend] {
                if (auto active = weak_backend.lock())
                    active->wake();
            });
        };
        bind_wake_handler();

        if (kind == DesktopCaptureKind::Portal) {
            set_cancel_handler([portal_gate] { portal_gate->cancel_from_control_thread(); });
        }

        if (gpu_metrics) {
            std::scoped_lock lock(mutex_);
            const std::weak_ptr<LinuxGpuMetrics> weak_metrics = gpu_metrics;
            capture_diagnostics_ = [weak_metrics]() -> std::optional<CaptureMetrics> {
                if (auto active = weak_metrics.lock())
                    return active->diagnostic();
                return std::nullopt;
            };
            capture_metrics_ = [weak_metrics](bool begin) -> std::optional<CaptureMetrics> {
                if (auto active = weak_metrics.lock()) {
                    if (begin) {
                        active->begin();
                        return std::nullopt;
                    }
                    return active->finish();
                }
                return std::nullopt;
            };
        }

        // Portal picker can wait for user confirmation; signal ready first so stop_capture()
        // can cancel immediately via PortalStartupGate without racing runtime poll().
        if (kind == DesktopCaptureKind::Portal) {
            ready(true);
            auto started = portal_gate->start_portal(backend, config);
            if (!started) {
                const auto state = capture_state_.load();
                if (state != CaptureState::Stopped && state != CaptureState::StoppedFailed)
                    mark_capture_ended(started.error());
                return;
            }
        } else {
            auto started = backend->start(config);
            if (!started) {
                ready(false);
                report_error(started.error());
                return;
            }
            ready(true);
        }

        std::string saved_restore_token = backend->restore_token();
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> latest_native_frame;
        std::optional<::dcapture::CapturedFrame> latest_cpu_frame;
        bool last_demand = demand_active();
        backend->set_active_demand(last_demand);

        webrtc::FramerateController dmabuf_rate(max_fps);
        bool warned_no_slot = false;
        bool readback_to_cpu = false;
        std::optional<int64_t> idle_since_us;

        const auto cpu_preview =
            [&](PreviewMode mode, const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& frame, int64_t timestamp_us) {
                const auto size = preview_size(mode, frame->width(), frame->height());
                if (size.width <= 1 || size.height <= 1)
                    return;
                const int row_bytes = size.width * 4;
                auto pixels = acquire_preview_pixels(static_cast<size_t>(row_bytes) * static_cast<size_t>(size.height));
                if (!convert_nv12_to_bgra(*frame, size, *pixels, row_bytes))
                    return;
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

        const auto preview_native =
            [&](const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& frame, int64_t timestamp_us, bool fresh) {
                const auto local = local_preview_.mode.load();
                if (preview_due(local, timestamp_us, fresh)) {
                    const auto* cuda = CudaFrameBuffer::from(*frame);
                    if (cuda && choose_preview_route(local, gpu_adapter, render_adapter_ ? render_adapter_() : 0) ==
                                    PreviewRoute::Gpu)
                        publish_preview(local, cuda->gpu_view(timestamp_us));
                    else
                        cpu_preview(local, frame, timestamp_us);
                }
            };

        // Prefer in-session PipeWire SHM renegotiation (never re-opens the portal picker).
        // Fall back to restarting with a saved restore_token only if in-session fallback is unsupported.
        const auto switch_to_shm_cpu = [&](std::string_view reason) -> bool {
            if (backend && backend->request_cpu_fallback()) {
                LOG_WARNING() << "Screen capture: " << reason << "; requested in-session PipeWire SHM fallback";
                converter.reset();
                latest_native_frame = nullptr;
                readback_to_cpu = false;
                return true;
            }
            if (saved_restore_token.empty())
                saved_restore_token = backend->restore_token();
            if (saved_restore_token.empty()) {
                LOG_WARNING() << "Screen capture: " << reason
                              << "; cannot switch PipeWire to SHM without a restore token";
                return false;
            }
            LOG_WARNING() << "Screen capture: " << reason << "; switching PipeWire capture to SHM CPU";
            converter.reset();
            latest_native_frame = nullptr;
            readback_to_cpu = false;
            auto cpu_config = make_config(false, saved_restore_token);
            backend->stop();
            auto next = ::dcapture::create_platform_backend(cpu_config);
            if (!next)
                return false;
            backend = std::shared_ptr<::dcapture::CaptureBackend>(std::move(*next));
            bind_wake_handler();
            auto started = portal_gate->start_portal(backend, cpu_config);
            if (!started) {
                LOG_WARNING() << "Screen capture: PipeWire CPU restart failed: " << started.error();
                return false;
            }
            if (auto token = backend->restore_token(); !token.empty())
                saved_restore_token = std::move(token);
            backend->set_active_demand(last_demand);
            return true;
        };

        bool terminal = false;
        bool idle_frame_pending = false;
        const auto poll_backend = [&](bool publish_now) {
            auto polled = backend->poll();
            const auto now = CaptureHold::Clock::now();

            switch (polled.status) {
                case ::dcapture::PollStatus::Frame: {
                    if (!polled.frame) {
                        if (publish_now)
                            hold_.on_unavailable(now);
                        return;
                    }
                    if (const auto* cpu_surf = std::get_if<::dcapture::CpuBgraSurface>(&polled.frame->surface)) {
                        latest_native_frame = nullptr;
                        if (!publish_now) {
                            // Clone into owned storage so idle never pins a backend/PipeWire buffer.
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
                        if (owned_cpu)
                            (void) deliver_dcapture_cpu_frame(*owned_cpu, *latest_cpu_frame, webrtc::TimeMicros());
                        return;
                    }
                    if (auto* dmabuf = std::get_if<::dcapture::DmaBufSurface>(&polled.frame->surface)) {
                        if (!converter) {
                            if (polled.frame->on_gpu_consumed)
                                polled.frame->on_gpu_consumed(-1);
                            idle_frame_pending = false;
                            if (!switch_to_shm_cpu("GPU DMA-BUF converter unavailable")) {
                                mark_capture_ended("PipeWire CPU fallback failed");
                                terminal = true;
                            }
                            return;
                        }

                        const int content_w = dmabuf->content.empty() ? dmabuf->width : dmabuf->content.width;
                        const int content_h = dmabuf->content.empty() ? dmabuf->height : dmabuf->content.height;
                        const int64_t pts_ns =
                            (polled.frame->timing.capture_ts_us > 0 &&
                             polled.frame->timing.capture_ts_us <= std::numeric_limits<int64_t>::max() / 1000)
                                ? polled.frame->timing.capture_ts_us * 1000
                                : -1;
                        const uint64_t metrics_gen =
                            gpu_metrics ? gpu_metrics->record_received(content_w, content_h, pts_ns, now) : 0;

                        if (publish_now && dmabuf_rate.ShouldDropFrame(webrtc::TimeNanos())) {
                            if (polled.frame->on_gpu_consumed)
                                polled.frame->on_gpu_consumed(-1);
                            if (gpu_metrics)
                                gpu_metrics->record_rate_limited(metrics_gen);
                            return;
                        }

                        const auto timestamp_us = webrtc::TimeMicros();
                        const bool want_remote =
                            publish_now && !readback_to_cpu && preview_due(PreviewMode::Remote, timestamp_us, true);
                        BgraVideoFrameView thumbnail{};
                        const auto conv_started = Clock::now();
                        auto outcome = convert_dcapture_dmabuf(*converter,
                                                               *dmabuf,
                                                               *polled.frame,
                                                               max_size,
                                                               want_remote ? &thumbnail : nullptr);
                        const auto conv_elapsed = Clock::now() - conv_started;

                        switch (outcome.status) {
                            case DmaBufConvertOutcome::Status::Converted: {
                                if (gpu_metrics)
                                    gpu_metrics->record_converted(metrics_gen, conv_elapsed, now);
                                if (readback_to_cpu) {
                                    const FrameSize sz{outcome.frame->width(), outcome.frame->height()};
                                    const int stride = sz.width * 4;
                                    if (const auto bytes =
                                            ::dcapture::checked_bgra_bytes(sz.width, sz.height, stride)) {
                                        auto pixels = std::make_shared<std::vector<uint8_t>>(*bytes);
                                        if (convert_nv12_to_bgra(*outcome.frame, sz, *pixels, stride)) {
                                            ::dcapture::CapturedFrame owned{};
                                            owned.surface = ::dcapture::CpuBgraSurface{
                                                .data = pixels->data(),
                                                .stride = stride,
                                                .width = sz.width,
                                                .height = sz.height,
                                            };
                                            owned.keep_alive = std::move(pixels);
                                            owned.timing = polled.frame->timing;
                                            latest_native_frame = nullptr;
                                            latest_cpu_frame = std::move(owned);
                                            if (!publish_now) {
                                                idle_frame_pending = true;
                                                invalidate_held_frame();
                                                return;
                                            }
                                            idle_frame_pending = false;
                                            const auto* owned_cpu =
                                                std::get_if<::dcapture::CpuBgraSurface>(&latest_cpu_frame->surface);
                                            if (owned_cpu) {
                                                (void) deliver_dcapture_cpu_frame(*owned_cpu,
                                                                                  *latest_cpu_frame,
                                                                                  timestamp_us);
                                            }
                                            return;
                                        }
                                    }
                                    if (publish_now)
                                        hold_.on_unavailable(now);
                                    return;
                                }
                                latest_cpu_frame.reset();
                                latest_native_frame = std::move(outcome.frame);
                                if (!publish_now) {
                                    idle_frame_pending = true;
                                    invalidate_held_frame();
                                    return;
                                }
                                idle_frame_pending = false;
                                hold_.on_live(now);
                                (void) submit_native(latest_native_frame, timestamp_us);
                                preview_native(latest_native_frame, timestamp_us, true);
                                idle_since_us.reset();
                                if (want_remote) {
                                    if (thumbnail.data) {
                                        thumbnail.timestamp_us = timestamp_us;
                                        publish_preview(PreviewMode::Remote, std::move(thumbnail));
                                    } else {
                                        cpu_preview(PreviewMode::Remote, latest_native_frame, timestamp_us);
                                    }
                                }
                                return;
                            }
                            case DmaBufConvertOutcome::Status::NoSlot: {
                                if (gpu_metrics)
                                    gpu_metrics->record_no_slot(metrics_gen, conv_elapsed);
                                if (!warned_no_slot) {
                                    warned_no_slot = true;
                                    LOG_WARNING() << "Screen capture: no free GPU frame slot; dropping PipeWire frames";
                                }
                                return;
                            }
                            case DmaBufConvertOutcome::Status::Failed: {
                                if (gpu_metrics)
                                    gpu_metrics->record_conversion_failed(metrics_gen, conv_elapsed);
                                idle_frame_pending = false;
                                if (!switch_to_shm_cpu(outcome.error)) {
                                    mark_capture_ended("PipeWire DMA-BUF capture failed: " + outcome.error);
                                    terminal = true;
                                }
                                return;
                            }
                        }
                        LOG_ERROR() << "Screen capture: unknown DMA-BUF outcome " << static_cast<int>(outcome.status);
                        return;
                    }
                    if (polled.frame->on_gpu_consumed)
                        polled.frame->on_gpu_consumed(-1);
                    LOG_ERROR() << "Screen capture: unexpected dcapture surface variant on Linux";
                    if (publish_now)
                        hold_.on_unavailable(now);
                    return;
                }

                case ::dcapture::PollStatus::NoFrame: {
                    if (!publish_now)
                        return;
                    if (idle_frame_pending) {
                        idle_frame_pending = false;
                        if (latest_native_frame) {
                            const auto timestamp_us = webrtc::TimeMicros();
                            hold_.on_live(now);
                            (void) submit_native(latest_native_frame, timestamp_us);
                            preview_native(latest_native_frame, timestamp_us, true);
                            idle_since_us.reset();
                            if (preview_due(PreviewMode::Remote, timestamp_us, true))
                                cpu_preview(PreviewMode::Remote, latest_native_frame, timestamp_us);
                            return;
                        }
                        if (latest_cpu_frame) {
                            const auto* owned_cpu = std::get_if<::dcapture::CpuBgraSurface>(&latest_cpu_frame->surface);
                            if (owned_cpu) {
                                (void) deliver_dcapture_cpu_frame(*owned_cpu, *latest_cpu_frame, webrtc::TimeMicros());
                                return;
                            }
                        }
                    }
                    if (latest_native_frame) {
                        const auto timestamp_us = webrtc::TimeMicros();
                        hold_.on_live(now);
                        preview_native(latest_native_frame, timestamp_us, false);
                        if (!idle_since_us)
                            idle_since_us = timestamp_us;
                        if (timestamp_us - *idle_since_us >= 1'000'000 / max_fps &&
                            preview_due(PreviewMode::Remote, timestamp_us, false))
                            cpu_preview(PreviewMode::Remote, latest_native_frame, timestamp_us);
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
                    latest_native_frame = nullptr;
                    latest_cpu_frame.reset();
                    idle_frame_pending = false;
                    if (publish_now)
                        hold_.on_hidden();
                    if (kind == DesktopCaptureKind::Portal && converter) {
                        if (!switch_to_shm_cpu("GPU device lost")) {
                            mark_capture_ended("Capture device lost");
                            terminal = true;
                        }
                        return;
                    }
                    backend->stop();
                    auto restarted = (kind == DesktopCaptureKind::Portal) ? portal_gate->start_portal(backend, config)
                                                                          : backend->start(config);
                    if (!restarted) {
                        mark_capture_ended(restarted.error());
                        terminal = true;
                    } else {
                        backend->set_active_demand(last_demand);
                    }
                    return;
                }

                case ::dcapture::PollStatus::Ended:
                    mark_capture_ended();
                    terminal = true;
                    return;

                case ::dcapture::PollStatus::Failed:
                    mark_capture_ended(polled.message.empty() ? "Desktop capture failed" : std::move(polled.message));
                    terminal = true;
                    return;
            }

            LOG_ERROR() << "Screen capture: unknown dcapture poll status " << static_cast<int>(polled.status);
        };
        const std::function<void()> probe = [&] { poll_backend(true); };

        const std::function<bool(Clock::time_point)> wait_for_frame = [&](Clock::time_point wait_deadline) {
            if (should_wake_capture())
                return false;
            if (backend->wait_for_frame(wait_deadline))
                return !should_wake_capture();
            wait_until(wait_deadline);
            return false;
        };

        auto deadline = Clock::now();
        Clock::time_point last_idle_probe{};
        do {
            // Snapshot wake_generation_ BEFORE checking demand so concurrent demand/refresh
            // updates cannot be lost before wait_until().
            observed_wake_generation_ = wake_generation_.load(std::memory_order_acquire);
            const bool active_demand = demand_active();
            if (active_demand != last_demand) {
                last_demand = active_demand;
                backend->set_active_demand(active_demand);
                if (active_demand) {
                    deadline = Clock::now();
                    if (idle_frame_pending && hold_.paused())
                        hold_.on_live(CaptureHold::Clock::now());
                }
            }

            const auto active_gpu_available = [&] {
                const auto snapshot = linux_gpu_device(GpuDeviceRequest::Snapshot);
                if (!snapshot || !active_gpu_backend || snapshot->backend != *active_gpu_backend)
                    return false;
                if (*active_gpu_backend == HardwareBackend::Vaapi && snapshot->id != active_gpu_id)
                    return false;
                return true;
            };
            if (converter && !readback_to_cpu && !active_gpu_available()) {
                if (!saved_restore_token.empty()) {
                    if (!switch_to_shm_cpu("hardware video encoding is off or lost")) {
                        mark_capture_ended("PipeWire CPU fallback failed");
                        break;
                    }
                } else {
                    LOG_INFO() << "Screen capture: hardware encoding is off or lost without restore token; reading "
                                  "back to CPU";
                    readback_to_cpu = true;
                    if (latest_native_frame) {
                        const FrameSize sz{latest_native_frame->width(), latest_native_frame->height()};
                        const int stride = sz.width * 4;
                        if (const auto bytes = ::dcapture::checked_bgra_bytes(sz.width, sz.height, stride)) {
                            auto pixels = std::make_shared<std::vector<uint8_t>>(*bytes);
                            if (convert_nv12_to_bgra(*latest_native_frame, sz, *pixels, stride)) {
                                ::dcapture::CapturedFrame owned{};
                                owned.surface = ::dcapture::CpuBgraSurface{
                                    .data = pixels->data(),
                                    .stride = stride,
                                    .width = sz.width,
                                    .height = sz.height,
                                };
                                owned.keep_alive = std::move(pixels);
                                owned.timing.capture_ts_us = webrtc::TimeMicros();
                                latest_cpu_frame = std::move(owned);
                            }
                        }
                        latest_native_frame = nullptr;
                    }
                }
            }

            if (!active_demand) {
                if (capture_state_ != CaptureState::Running && capture_state_ != CaptureState::Paused)
                    break;
                const auto idle_now = Clock::now();
                if (last_idle_probe == Clock::time_point{} || idle_now - last_idle_probe >= kCaptureRetryEvery) {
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

            // Pass hidden=false so paused X11 windows still probe every kCaptureRetryEvery
            // and clear target_hidden_ inside dcapture's X11Backend::poll_window().
            if (!capture_tick(probe, false, max_fps, deadline, wait_for_frame) || terminal)
                break;
        } while (true);

        const auto final_gpu_metrics = gpu_metrics ? std::optional(gpu_metrics->diagnostic()) : std::nullopt;
        {
            std::scoped_lock lock(mutex_);
            capture_metrics_ = {};
            capture_diagnostics_ = [final_gpu_metrics] { return final_gpu_metrics; };
        }
    }

} // namespace driscord::media::detail
