#include "media/video/screen/video_source.hpp"
#include "media/media_config.hpp"
#include "media/video/codecs/hybrid_rtp.hpp"
#include "media/video/gpu/frame_geometry.hpp"
#include "media/video/screen/capture_preview.hpp"
#include "media/video/screen/dcapture_bridge.hpp"

#include "utils/log.hpp"

#include "api/video/i420_buffer.h"
#include "libyuv/convert_argb.h"
#if defined(__linux__) && !defined(__ANDROID__)
#include "media/video/gpu/linux/cuda_frames.hpp"
#include "media/video/gpu/linux/vaapi_frames.hpp"
#endif
#include "libyuv/convert_from_argb.h"
#include "libyuv/scale_argb.h"
#include "rtc_base/time_utils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <future>
#include <limits>
#include <stdexcept>
#include <utility>

namespace driscord::media::detail {
    using Clock = utils::MetricsClock;

    namespace {
        Clock::duration capture_interval(int fps) {
            return std::chrono::round<Clock::duration>(std::chrono::duration<double>(1.0 / fps));
        }

        uint64_t next_capture_id() {
            static std::atomic<uint64_t> id{0};
            return id.fetch_add(1, std::memory_order_relaxed) + 1;
        }
    } // namespace

    struct DesktopVideoSource::PreviewAccounting {
        std::mutex mutex;
        PreviewBufferMetrics metrics;
        uint64_t id = 0;
        std::string context;
        bool stopped = false;

        ~PreviewAccounting() {
            LOG_INFO() << "Screen preview buffers released capture_id=" << id << " " << context
                       << " live_buffers=" << metrics.live_buffers << " live_bytes=" << metrics.live_bytes
                       << " peak_buffers=" << metrics.peak_buffers << " peak_bytes=" << metrics.peak_bytes
                       << " allocations=" << metrics.allocations
                       << " temporary_allocations=" << metrics.temporary_allocations;
        }
    };

    DesktopVideoSource::DesktopVideoSource(ErrorCallback on_error,
                                           EndedCallback on_capture_ended,
                                           PausedCallback on_capture_paused,
                                           PreviewCallback on_preview,
                                           GpuDeviceProvider gpu_device,
                                           AdapterProvider render_adapter,
                                           int injected_max_fps)
        : VideoSource()
        , preview_accounting_(std::make_shared<PreviewAccounting>())
        , diagnostic_id_(next_capture_id())
        , on_error_(std::move(on_error))
        , on_capture_ended_(std::move(on_capture_ended))
        , on_capture_paused_(std::move(on_capture_paused))
        , gpu_device_(std::move(gpu_device))
        , render_adapter_(std::move(render_adapter))
        , on_preview_(std::move(on_preview))
        , max_fps_(injected_max_fps) {
        if (injected_max_fps <= 0 || injected_max_fps > kMaxScreenFps)
            throw std::invalid_argument("unsupported injected screen frame rate");
        preview_accounting_->id = diagnostic_id_;
    }

    DesktopVideoSource::~DesktopVideoSource() { stop_capture(); }

    bool DesktopVideoSource::is_screencast() const { return true; }

    std::optional<bool> DesktopVideoSource::needs_denoising() const { return false; }

    bool DesktopVideoSource::GetStats(Stats* stats) {
        std::scoped_lock lock(mutex_);
        if (!stats || frame_.input_size.first < 2 || frame_.input_size.second < 2)
            return false;
        stats->input_width = frame_.input_size.first;
        stats->input_height = frame_.input_size.second;
        return true;
    }

    void DesktopVideoSource::RequestRefreshFrame() {
        // Publish only from the capture thread, never from WebRTC's requesting thread.
        {
            std::scoped_lock lock(mutex_);
            ++refresh_requested_gen_;
            demand_gate_.request_refresh();
        }
        wake_capture();
    }

    bool DesktopVideoSource::should_wake_capture() const noexcept {
        if (wake_generation_.load(std::memory_order_acquire) != observed_wake_generation_)
            return true;
        const auto state = capture_state_.load();
        return state != CaptureState::Running && state != CaptureState::Paused;
    }

    void DesktopVideoSource::wake_capture() noexcept {
        {
            std::scoped_lock lock(wake_mutex_);
            wake_generation_.fetch_add(1, std::memory_order_acq_rel);
            if (wake_handler_)
                wake_handler_();
        }
        wake_cv_.notify_all();
    }

    void DesktopVideoSource::set_wake_handler(std::function<void()> handler) {
        std::scoped_lock lock(wake_mutex_);
        wake_handler_ = std::move(handler);
    }

    void DesktopVideoSource::set_cancel_handler(std::function<void()> handler) {
        std::scoped_lock lock(wake_mutex_);
        cancel_handler_ = std::move(handler);
    }

    void DesktopVideoSource::sync_demand_locked() {
        const bool any_publisher_active =
            publisher_dynacast_.empty() ||
            std::ranges::any_of(publisher_dynacast_, [](const auto& entry) { return entry.second; });
        demand_gate_.set_demand(::dcapture::DemandState{
            .encode = bootstrap_frame_pending_ || any_publisher_active,
            .local_preview = local_preview_.mode.load(std::memory_order_relaxed) != PreviewMode::Disabled,
            .remote_preview = remote_preview_.mode.load(std::memory_order_relaxed) != PreviewMode::Disabled,
        });
    }

    bool DesktopVideoSource::demand_active() const {
        std::scoped_lock lock(mutex_);
        return demand_gate_.should_process_frame();
    }

    bool DesktopVideoSource::refresh_pending() const {
        std::scoped_lock lock(mutex_);
        return refresh_requested_gen_ > refresh_satisfied_gen_;
    }

    void DesktopVideoSource::wait_until_cv(Clock::time_point deadline) {
        std::unique_lock lock(wake_mutex_);
        wake_cv_.wait_until(lock, deadline, [this] { return should_wake_capture(); });
    }

    void DesktopVideoSource::set_diagnostic_context(std::string context) {
        {
            std::scoped_lock lock(mutex_, preview_accounting_->mutex);
            if (diagnostic_context_ == context)
                return;
            diagnostic_context_ = context;
            preview_accounting_->context = context;
        }
        LOG_INFO() << "Screen capture event=context capture_id=" << diagnostic_id_
                   << " source_ptr=" << static_cast<const void*>(this) << " " << context;
    }

    void DesktopVideoSource::set_diagnostic_dynacast(bool active, const void* owner) {
        std::string context;
        bool wake = false;
        bool log_change = false;
        bool effective_active = active;
        {
            std::scoped_lock lock(mutex_);
            const bool was_active = demand_gate_.should_process_frame();
            publisher_dynacast_[owner] = active;
            effective_active = std::ranges::any_of(publisher_dynacast_, [](const auto& entry) { return entry.second; });
            sync_demand_locked();
            wake = demand_gate_.should_process_frame() && !was_active;
            if (diagnostic_dynacast_ != effective_active) {
                diagnostic_dynacast_ = effective_active;
                context = diagnostic_context_;
                log_change = true;
            }
        }
        if (wake)
            wake_capture();
        if (log_change) {
            LOG_INFO() << "Screen capture dynacast capture_id=" << diagnostic_id_ << " " << context
                       << " active=" << effective_active;
        }
    }

    void DesktopVideoSource::clear_diagnostic_dynacast(const void* owner) {
        std::string context;
        bool wake = false;
        bool log_change = false;
        std::optional<bool> effective_active;
        {
            std::scoped_lock lock(mutex_);
            if (publisher_dynacast_.erase(owner) == 0)
                return;
            const bool was_active = demand_gate_.should_process_frame();
            if (!publisher_dynacast_.empty()) {
                effective_active =
                    std::ranges::any_of(publisher_dynacast_, [](const auto& entry) { return entry.second; });
            }
            sync_demand_locked();
            wake = demand_gate_.should_process_frame() && !was_active;
            if (diagnostic_dynacast_ != effective_active) {
                diagnostic_dynacast_ = effective_active;
                context = diagnostic_context_;
                log_change = true;
            }
        }
        if (wake)
            wake_capture();
        if (log_change) {
            LOG_INFO() << "Screen capture dynacast capture_id=" << diagnostic_id_ << " " << context
                       << " active=" << (effective_active ? (*effective_active ? "1" : "0") : "unavailable");
        }
    }

    void DesktopVideoSource::set_prefer_bgra(bool prefer, const void* owner) {
        std::scoped_lock lock(mutex_);
        publisher_prefer_bgra_[owner] = prefer;
        const bool any = std::ranges::any_of(publisher_prefer_bgra_, [](const auto& entry) { return entry.second; });
        prefer_bgra_.store(any, std::memory_order_release);
    }

    void DesktopVideoSource::clear_prefer_bgra(const void* owner) {
        std::scoped_lock lock(mutex_);
        if (publisher_prefer_bgra_.erase(owner) == 0)
            return;
        const bool any = std::ranges::any_of(publisher_prefer_bgra_, [](const auto& entry) { return entry.second; });
        prefer_bgra_.store(any, std::memory_order_release);
    }

    DesktopVideoSource::PreviewPixels DesktopVideoSource::acquire_bgra_pixels(size_t size) {
        std::scoped_lock lock(mutex_);
        for (auto& slot : bgra_pool_) {
            if (slot && slot.use_count() == 1 && slot->size() == size)
                return slot;
        }
        for (auto& slot : bgra_pool_) {
            if (!slot || slot.use_count() == 1) {
                slot = std::make_shared<std::vector<uint8_t>>(size);
                return slot;
            }
        }
        return std::make_shared<std::vector<uint8_t>>(size);
    }

    DesktopVideoSource::PreviewBufferMetrics DesktopVideoSource::preview_buffer_metrics() {
        std::scoped_lock lock(mutex_, preview_accounting_->mutex);
        auto result = preview_accounting_->metrics;
        for (const auto& slot : preview_pool_) result.occupied_slots += slot && slot.use_count() > 1;
        return result;
    }

    void DesktopVideoSource::record_capture_frame(FrameOrigin origin, int width, int height, bool gpu) {
        std::scoped_lock lock(mutex_);
        if (!diagnostics_.active) {
            std::scoped_lock accounting_lock(preview_accounting_->mutex);
            preview_accounting_->stopped = false;
        }
        diagnostics_.active = true;
        if (origin == FrameOrigin::Fresh) {
            ++diagnostics_.fresh;
            ++diagnostics_.total_fresh;
            diagnostics_.last_fresh = Clock::now();
        } else {
            ++diagnostics_.repeated;
            ++diagnostics_.total_repeated;
        }
        diagnostics_.source_size = {width, height};
        diagnostics_.gpu = gpu;
        if (!gpu)
            diagnostics_.gpu_pool_id = 0;
    }

    void DesktopVideoSource::record_capture_drop(CaptureDrop reason) {
        std::scoped_lock lock(mutex_);
        switch (reason) {
            case CaptureDrop::Adaptation:
                ++diagnostics_.adaptation_drops;
                ++diagnostics_.total_adaptation_drops;
                return;
            case CaptureDrop::NoBuffer:
                ++diagnostics_.no_buffer_drops;
                ++diagnostics_.total_no_buffer_drops;
                return;
            case CaptureDrop::Conversion:
                ++diagnostics_.conversion_drops;
                ++diagnostics_.total_conversion_drops;
                return;
        }
    }

    void DesktopVideoSource::log_capture_summary(bool final) {
        const auto now = Clock::now();
        CaptureDiagnostics snapshot;
        std::string context;
        std::optional<bool> dynacast;
        bool held_frame = false;
        std::function<std::optional<CaptureMetrics>()> gpu_metrics;
        {
            std::scoped_lock lock(mutex_);
            if (!diagnostics_.active || (!final && now - diagnostics_.reported < std::chrono::seconds(10)))
                return;
            snapshot = diagnostics_;
            context = diagnostic_context_;
            dynacast = diagnostic_dynacast_;
            held_frame = static_cast<bool>(frame_.held_frame);
            gpu_metrics = capture_diagnostics_;
            diagnostics_.reported = now;
            diagnostics_.fresh = 0;
            diagnostics_.repeated = 0;
            diagnostics_.forwarded = 0;
            diagnostics_.adaptation_drops = 0;
            diagnostics_.conversion_drops = 0;
            diagnostics_.no_buffer_drops = 0;
            if (final)
                diagnostics_.active = false;
        }
        const auto buffers = preview_buffer_metrics();
        const auto current_gpu = gpu_metrics ? gpu_metrics() : std::nullopt;
        if (snapshot.gpu && current_gpu && current_gpu->source_width > 0 && current_gpu->source_height > 0)
            snapshot.source_size = {current_gpu->source_width, current_gpu->source_height};
        LOG_INFO()
            << "Screen capture summary capture_id=" << diagnostic_id_ << " " << context << " final=" << final
            << " sample_interval_ms="
            << std::chrono::duration_cast<std::chrono::milliseconds>(now - snapshot.reported).count()
            << " uptime_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(now - snapshot.started).count()
            << " path=" << (snapshot.last_fresh ? (snapshot.gpu ? "GPU" : "CPU") : "unavailable")
            << " gpu_pool_id=" << snapshot.gpu_pool_id << " source_width=" << snapshot.source_size.first
            << " source_height=" << snapshot.source_size.second << " output_width=" << snapshot.output_size.first
            << " output_height=" << snapshot.output_size.second << " held_frame=" << held_frame
            << " target_fps=" << max_fps_.load() << " adaptation_max_fps=" << video_adapter()->GetMaxFramerate()
            << " paused=" << capture_paused()
            << " dynacast=" << (dynacast ? (*dynacast ? "active" : "inactive") : "unavailable")
            << " fresh_frames=" << snapshot.fresh << " repeated_frames=" << snapshot.repeated
            << " forwarded_frames=" << snapshot.forwarded
            << " dropped_fps_limit=unavailable dropped_adaptation=" << snapshot.adaptation_drops
            << " dropped_no_buffer=" << snapshot.no_buffer_drops << " dropped_conversion=" << snapshot.conversion_drops
            << " total_fresh_frames=" << snapshot.total_fresh << " total_repeated_frames=" << snapshot.total_repeated
            << " total_forwarded_frames=" << snapshot.total_forwarded
            << " total_dropped_adaptation=" << snapshot.total_adaptation_drops
            << " total_dropped_no_buffer=" << snapshot.total_no_buffer_drops
            << " total_dropped_conversion=" << snapshot.total_conversion_drops << " last_fresh_age_ms="
            << (snapshot.last_fresh
                    ? std::to_string(
                          std::chrono::duration_cast<std::chrono::milliseconds>(now - *snapshot.last_fresh).count())
                    : "unavailable")
            << " preview_allocations=" << buffers.allocations
            << " preview_temporary_allocations=" << buffers.temporary_allocations
            << " preview_live_buffers=" << buffers.live_buffers
            << " preview_live_temporary_buffers=" << buffers.live_temporary_buffers
            << " preview_live_bytes=" << buffers.live_bytes << " preview_peak_buffers=" << buffers.peak_buffers
            << " preview_peak_bytes=" << buffers.peak_bytes << " preview_occupied_slots=" << buffers.occupied_slots
            << " preview_no_free_slot=" << buffers.no_free_slot;
        if (const auto& current = current_gpu; current && current->received > 0) {
            const auto previous = previous_capture_diagnostics_.value_or(CaptureMetrics{});
            LOG_INFO() << "PipeWire GPU capture summary capture_id=" << diagnostic_id_ << " " << context
                       << " final=" << final << " received_frames=" << current->received - previous.received
                       << " upstream_skipped=" << current->upstream_skipped - previous.upstream_skipped
                       << " dropped_fps_limit=" << current->rate_limited - previous.rate_limited
                       << " converted_frames=" << current->converted - previous.converted
                       << " replaced_frames=" << current->replaced - previous.replaced
                       << " consumed_frames=" << current->consumed - previous.consumed
                       << " dropped_no_buffer=" << current->no_slot - previous.no_slot
                       << " dropped_conversion=" << current->conversion_failed - previous.conversion_failed
                       << " source_width=" << current->source_width << " source_height=" << current->source_height;
            previous_capture_diagnostics_ = current;
        }
    }

    void DesktopVideoSource::report_error(std::string message) const {
        if (on_error_) {
            on_error_(std::move(message));
        }
    }

    bool DesktopVideoSource::submit_bgra(std::span<const uint8_t> bgra,
                                         int width,
                                         int height,
                                         int stride,
                                         int64_t timestamp_us,
                                         Preview preview) {
        if (width <= 0 || height <= 0 || width > std::numeric_limits<int>::max() / 4 || stride < width * 4 ||
            timestamp_us < 0 ||
            static_cast<size_t>(stride) > std::numeric_limits<size_t>::max() / static_cast<size_t>(height) ||
            bgra.size() < static_cast<size_t>(stride) * static_cast<size_t>(height)) {
            return false;
        }

        log_capture_summary();
        record_capture_frame(FrameOrigin::Fresh, width, height, false);

        if (preview == Preview::Include)
            publish_preview(BgraVideoFrameView{bgra.data(), stride, width, height, timestamp_us, {}});

        std::pair<int, int> limits;
        {
            std::scoped_lock lock(mutex_);
            limits = frame_.max_resolution;
        }
        const auto [max_width, max_height] = limits;
        const auto fitted = max_width > 0 && max_height > 0 ? fit_within(width, height, max_width, max_height)
                                                            : FrameSize{width, height};
        const auto adaptation = adapt_frame(fitted.width, fitted.height, timestamp_us);
        {
            std::scoped_lock lock(mutex_);
            frame_.input_size = {fitted.width, fitted.height};
        }
        if (!adaptation) {
            {
                std::scoped_lock lock(mutex_);
                frame_.held_frame_stale = true;
            }
            record_capture_drop(CaptureDrop::Adaptation);
            return false;
        }
        const bool scaled = fitted.width != width || fitted.height != height;
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> input;
        if (prefer_bgra_.load(std::memory_order_acquire)) {
            const size_t tight_stride = static_cast<size_t>(fitted.width) * 4;
            auto pixels = acquire_bgra_pixels(tight_stride * static_cast<size_t>(fitted.height));
            if (scaled) {
                if (libyuv::ARGBScale(bgra.data(),
                                      stride,
                                      width,
                                      height,
                                      pixels->data(),
                                      static_cast<int>(tight_stride),
                                      fitted.width,
                                      fitted.height,
                                      libyuv::kFilterBox) != 0) {
                    {
                        std::scoped_lock lock(mutex_);
                        frame_.held_frame_stale = true;
                    }
                    record_capture_drop(CaptureDrop::Conversion);
                    return false;
                }
            } else if (static_cast<size_t>(stride) == tight_stride) {
                std::memcpy(pixels->data(), bgra.data(), pixels->size());
            } else {
                for (int y = 0; y < fitted.height; ++y) {
                    std::memcpy(pixels->data() + static_cast<size_t>(y) * tight_stride,
                                bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(stride),
                                tight_stride);
                }
            }
            input = rdp::makeBgraFrameBuffer(std::move(pixels),
                                             static_cast<uint32_t>(fitted.width),
                                             static_cast<uint32_t>(fitted.height),
                                             static_cast<uint32_t>(tight_stride));
            if (!input) {
                {
                    std::scoped_lock lock(mutex_);
                    frame_.held_frame_stale = true;
                }
                record_capture_drop(CaptureDrop::Conversion);
                return false;
            }
        } else {
            const uint8_t* source = bgra.data();
            int source_stride = stride;
            if (scaled) {
                const size_t scaled_stride = static_cast<size_t>(fitted.width) * 4;
                scaled_bgra_.resize(scaled_stride * static_cast<size_t>(fitted.height));
                if (libyuv::ARGBScale(bgra.data(),
                                      stride,
                                      width,
                                      height,
                                      scaled_bgra_.data(),
                                      static_cast<int>(scaled_stride),
                                      fitted.width,
                                      fitted.height,
                                      libyuv::kFilterBox) != 0) {
                    {
                        std::scoped_lock lock(mutex_);
                        frame_.held_frame_stale = true;
                    }
                    record_capture_drop(CaptureDrop::Conversion);
                    return false;
                }
                source = scaled_bgra_.data();
                source_stride = static_cast<int>(scaled_stride);
            }
            FrameFailure failure = FrameFailure::Conversion;
            input = convert_frame(
                CameraFrameView{
                    .format = CameraPixelFormat::Bgra,
                    .width = fitted.width,
                    .height = fitted.height,
                    .planes = {source},
                    .strides = {source_stride},
                    .plane_sizes = {static_cast<size_t>(source_stride) * static_cast<size_t>(fitted.height)},
                },
                &failure);
            if (!input) {
                {
                    std::scoped_lock lock(mutex_);
                    frame_.held_frame_stale = true;
                }
                record_capture_drop(failure == FrameFailure::NoBuffer ? CaptureDrop::NoBuffer
                                                                      : CaptureDrop::Conversion);
                return false;
            }
        }
        set_held_frame(input, {width, height});
        const bool published = publish_screen_frame(input, *adaptation, timestamp_us);
        {
            std::scoped_lock lock(mutex_);
            frame_.held_frame_stale = !published;
        }
        return published;
    }

    bool DesktopVideoSource::submit_native(const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& frame,
                                           int64_t timestamp_us) {
        return submit_native_frame(frame, timestamp_us, FrameOrigin::Fresh);
    }

    bool DesktopVideoSource::submit_native_frame(const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& frame,
                                                 int64_t timestamp_us,
                                                 FrameOrigin origin) {
        if (!frame || frame->width() <= 0 || frame->height() <= 0 || timestamp_us < 0) {
            return false;
        }
        log_capture_summary();
        record_capture_frame(origin,
                             frame->width(),
                             frame->height(),
                             frame->type() == webrtc::VideoFrameBuffer::Type::kNative);
#if defined(__linux__) && !defined(__ANDROID__)
        if (const auto* cuda = CudaFrameBuffer::from(*frame)) {
            std::scoped_lock lock(mutex_);
            diagnostics_.gpu_pool_id = cuda->pool()->revision();
        } else if (const auto* vaapi = VaapiFrameBuffer::from(*frame)) {
            std::scoped_lock lock(mutex_);
            diagnostics_.gpu_pool_id = vaapi->pool()->revision();
        }
#endif
        std::pair<int, int> limits;
        {
            std::scoped_lock lock(mutex_);
            limits = frame_.max_resolution;
        }
        const auto [max_width, max_height] = limits;
        const auto fitted = max_width > 0 && max_height > 0
                                ? fit_within(frame->width(), frame->height(), max_width, max_height)
                                : FrameSize{frame->width(), frame->height()};
        const auto adaptation = adapt_frame(fitted.width, fitted.height, timestamp_us);
        {
            std::scoped_lock lock(mutex_);
            frame_.input_size = {fitted.width, fitted.height};
        }
        if (!adaptation) {
            if (origin == FrameOrigin::Fresh)
                invalidate_held_frame();
            record_capture_drop(CaptureDrop::Adaptation);
            return false;
        }
        auto input = frame;
        if (fitted.width != frame->width() || fitted.height != frame->height()) {
            input = frame->Scale(fitted.width, fitted.height);
            if (!input) {
                invalidate_held_frame();
                record_capture_drop(CaptureDrop::Conversion);
                return false;
            }
        }
        set_held_frame(input, {frame->width(), frame->height()});
        const bool published = publish_screen_frame(input, *adaptation, timestamp_us);
        if (published) {
            std::scoped_lock lock(mutex_);
            frame_.held_frame_stale = false;
        }
        return published;
    }

    void DesktopVideoSource::set_preview_enabled(bool enabled, bool full_resolution) {
        local_preview_.mode =
            enabled ? (full_resolution ? PreviewMode::FullResolution : PreviewMode::Bounded) : PreviewMode::Disabled;
        ++local_preview_.generation;
        bool wake = false;
        {
            std::scoped_lock lock(mutex_);
            const bool was_active = demand_gate_.should_process_frame();
            sync_demand_locked();
            wake = enabled && demand_gate_.should_process_frame() && !was_active;
        }
        if (wake)
            wake_capture();
    }

    void DesktopVideoSource::set_local_preview_fps(int fps) {
        if (!is_supported_local_preview_fps(fps)) {
            LOG_WARNING() << "Screen preview: ignoring unsupported FPS " << fps;
            return;
        }
        local_preview_fps_.store(fps, std::memory_order_relaxed);
    }

    void DesktopVideoSource::set_remote_preview_enabled(bool enabled) {
        const auto mode = enabled ? PreviewMode::Remote : PreviewMode::Disabled;
        if (remote_preview_.mode.exchange(mode) != mode)
            ++remote_preview_.generation;
        bool wake = false;
        {
            std::scoped_lock lock(mutex_);
            const bool was_active = demand_gate_.should_process_frame();
            sync_demand_locked();
            wake = enabled && demand_gate_.should_process_frame() && !was_active;
        }
        if (wake)
            wake_capture();
    }

    void DesktopVideoSource::PreviewOutput::reset() {
        last_timestamp_us.reset();
        deadline_us.reset();
        deadline_fps = 0;
        scheduled = delivered = 0;
        pending_us.reset();
    }

    FrameSize DesktopVideoSource::preview_size(PreviewMode mode, int width, int height) {
        switch (mode) {
            case PreviewMode::Remote:
                return fit_within(width, height, kRemotePreviewMaxWidth, kRemotePreviewMaxHeight);
            case PreviewMode::Bounded:
                return fit_within(width, height, kLocalPreviewMaxWidth, kLocalPreviewMaxHeight);
            case PreviewMode::FullResolution:
                return {width, height};
            case PreviewMode::Disabled:
                return {};
        }
        LOG_ERROR() << "preview_size: invalid preview mode " << static_cast<int>(mode);
        return {};
    }

    bool DesktopVideoSource::preview_due(PreviewMode mode, int64_t timestamp_us, bool fresh) {
        if (mode == PreviewMode::Disabled || !on_preview_ || timestamp_us < 0)
            return false;
        auto& output = mode == PreviewMode::Remote ? remote_preview_ : local_preview_;
        const auto generation = output.generation.load();
        // Keep the final change if the desktop goes idle between two preview ticks.
        if (output.mode != mode)
            return false;
        if (fresh)
            output.pending_us = timestamp_us;
        if (!output.pending_us && output.delivered == generation && (mode != PreviewMode::Remote || latest_thumbnail_))
            return false;

        const int capture_fps = max_fps_.load(std::memory_order_relaxed);
        const int local_fps = local_preview_fps_.load(std::memory_order_relaxed);
        const int fps = mode == PreviewMode::Remote               ? kRemotePreviewMaxFps
                        : local_fps == kLocalPreviewFollowsStream ? capture_fps
                                                                  : std::min(local_fps, capture_fps);
        if (fps <= 0)
            return false;
        const auto interval_us = 1'000'000 / fps;
        if (!output.deadline_us || output.deadline_fps != fps || output.scheduled != generation)
            output.deadline_us = output.last_timestamp_us ? *output.last_timestamp_us + interval_us : timestamp_us;
        if (output.scheduled != generation && timestamp_us > *output.deadline_us)
            output.deadline_us = timestamp_us;
        output.deadline_fps = fps;
        constexpr auto tolerance_us =
            std::chrono::duration_cast<std::chrono::microseconds>(kRemotePreviewJitterTolerance).count();
        if (timestamp_us < *output.deadline_us - tolerance_us)
            return false;
        const auto missed = std::max<int64_t>(0, (timestamp_us - *output.deadline_us) / interval_us);
        *output.deadline_us += (missed + 1) * interval_us;
        output.last_timestamp_us = timestamp_us;
        output.scheduled = generation;
        return true;
    }

    void DesktopVideoSource::publish_preview(const BgraVideoFrameView& frame, bool fresh) {
        if (!frame.data || frame.width <= 1 || frame.height <= 1 || frame.width > std::numeric_limits<int>::max() / 4 ||
            frame.stride < frame.width * 4)
            return;
        const auto local_mode = local_preview_.mode.load();
        const bool local = preview_due(local_mode, frame.timestamp_us, fresh);
        const bool remote = preview_due(PreviewMode::Remote, frame.timestamp_us, fresh);
        if (!local && !remote)
            return;

        // If both are due, the thumbnail worker can scale the same owned pixels.
        const auto deliver = [&](const BgraVideoFrameView& owned) {
            if (local)
                publish_preview(local_mode, owned);
            if (remote)
                publish_preview(PreviewMode::Remote, owned);
        };
        const auto& [bgra, stride, width, height, timestamp_us, owner] = frame;
        const auto size = preview_size(local ? local_mode : PreviewMode::Remote, width, height);
        if (owner && size.width == width && size.height == height) {
            deliver(frame);
            return;
        }
        if (size.width <= 0 || size.height <= 0)
            return;
        const int row_bytes = size.width * 4;
        auto pixels = acquire_preview_pixels(static_cast<size_t>(row_bytes) * size.height);
        if (!copy_or_scale_bgra(frame, pixels->data(), row_bytes, size.width, size.height))
            return;
        deliver(BgraVideoFrameView{
            .data = pixels->data(),
            .stride = row_bytes,
            .width = size.width,
            .height = size.height,
            .timestamp_us = timestamp_us,
            .keep_alive = pixels,
        });
    }

    bool DesktopVideoSource::convert_nv12_to_bgra(webrtc::VideoFrameBuffer& frame,
                                                  FrameSize size,
                                                  std::span<uint8_t> dst,
                                                  int dst_stride) {
        if (size.width <= 0 || size.height <= 0 || size.width > std::numeric_limits<int>::max() / 4 ||
            dst_stride < size.width * 4 || dst.size() < static_cast<size_t>(dst_stride) * size.height)
            return false;
        const auto view = size.width == frame.width() && size.height == frame.height()
                              ? webrtc::scoped_refptr<webrtc::VideoFrameBuffer>(&frame)
                              : frame.Scale(size.width, size.height);
        if (!view)
            return false;
        std::array types{webrtc::VideoFrameBuffer::Type::kNV12};
        const auto mapped =
            view->type() == webrtc::VideoFrameBuffer::Type::kNative ? view->GetMappedFrameBuffer(types) : view;
        if (!mapped || mapped->type() != webrtc::VideoFrameBuffer::Type::kNV12)
            return false;
        const auto* nv12 = mapped->GetNV12();
        if (!nv12 || nv12->width() != size.width || nv12->height() != size.height)
            return false;
        return libyuv::NV12ToARGBMatrix(nv12->DataY(),
                                        nv12->StrideY(),
                                        nv12->DataUV(),
                                        nv12->StrideUV(),
                                        dst.data(),
                                        dst_stride,
                                        &libyuv::kYuvH709Constants,
                                        size.width,
                                        size.height) == 0;
    }

    DesktopVideoSource::PreviewPixels DesktopVideoSource::acquire_preview_pixels(size_t size) {
        std::scoped_lock lock(mutex_);
        const auto allocate = [this, size](bool temporary) {
            auto accounting = preview_accounting_;
            auto pixels = std::make_unique<std::vector<uint8_t>>(size);
            {
                std::scoped_lock lock(accounting->mutex);
                auto& metrics = accounting->metrics;
                ++metrics.allocations;
                metrics.temporary_allocations += temporary;
                metrics.no_free_slot += temporary;
                ++metrics.live_buffers;
                metrics.live_temporary_buffers += temporary;
                metrics.live_bytes += pixels->capacity();
                metrics.peak_buffers = std::max(metrics.peak_buffers, metrics.live_buffers);
                metrics.peak_bytes = std::max(metrics.peak_bytes, metrics.live_bytes);
            }
            return PreviewPixels(pixels.release(), [accounting, temporary](std::vector<uint8_t>* pixels) {
                const auto bytes = pixels->capacity();
                delete pixels;
                std::string context;
                PreviewBufferMetrics remaining;
                bool drained = false;
                {
                    std::scoped_lock lock(accounting->mutex);
                    auto& metrics = accounting->metrics;
                    --metrics.live_buffers;
                    metrics.live_bytes -= bytes;
                    metrics.live_temporary_buffers -= temporary;
                    drained = temporary && metrics.live_temporary_buffers == 0 && accounting->stopped;
                    if (drained) {
                        context = accounting->context;
                        remaining = metrics;
                    }
                }
                if (drained)
                    LOG_INFO() << "Screen preview temporary buffers drained capture_id=" << accounting->id << " "
                               << context << " live_buffers=" << remaining.live_buffers
                               << " live_bytes=" << remaining.live_bytes;
            });
        };
        for (auto& slot : preview_pool_) {
            if (slot && slot.use_count() == 1 && slot->size() == size)
                return slot;
        }
        for (auto& slot : preview_pool_) {
            if (!slot || slot.use_count() == 1) {
                slot = allocate(false);
                return slot;
            }
        }
        return allocate(true);
    }

    void DesktopVideoSource::publish_preview(PreviewMode mode, VideoFrameView frame) {
        auto& output = mode == PreviewMode::Remote ? remote_preview_ : local_preview_;
        if (mode == PreviewMode::Disabled || output.mode != mode || output.scheduled != output.generation ||
            !on_preview_)
            return;
        output.delivered = output.scheduled;
        const auto timestamp_us = std::visit([](const auto& pixels) { return pixels.timestamp_us; }, frame);
        if (output.pending_us && *output.pending_us <= timestamp_us)
            output.pending_us.reset();
        if (mode == PreviewMode::Remote) {
            // A full-size CPU frame shared with local preview is scaled on the codec worker.
            // On the first idle tick request a small frame instead of pinning that full frame.
            const auto* bgra = std::get_if<BgraVideoFrameView>(&frame);
            if (bgra && bgra->width <= kRemotePreviewMaxWidth && bgra->height <= kRemotePreviewMaxHeight)
                latest_thumbnail_ = *bgra;
            else
                latest_thumbnail_.reset();
        }
        on_preview_(mode, std::move(frame));
    }

    bool DesktopVideoSource::publish_screen_frame(const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& frame,
                                                  const Adaptation& adaptation,
                                                  int64_t timestamp_us) {
        uint64_t observed_refresh_gen = 0;
        {
            std::scoped_lock lock(mutex_);
            observed_refresh_gen = refresh_requested_gen_;
        }
        FrameFailure failure = FrameFailure::Conversion;
        if (!publish_frame(frame, adaptation, timestamp_us, 0, output_color_space(CameraPixelFormat::Bgra), &failure)) {
            record_capture_drop(failure == FrameFailure::NoBuffer ? CaptureDrop::NoBuffer : CaptureDrop::Conversion);
            return false;
        }
        std::scoped_lock lock(mutex_);
        frame_.heartbeat.on_frame(CaptureHeartbeat::Clock::now());
        bootstrap_frame_pending_ = false;
        refresh_satisfied_gen_ = std::max(refresh_satisfied_gen_, observed_refresh_gen);
        if (refresh_satisfied_gen_ >= refresh_requested_gen_)
            (void) demand_gate_.consume_refresh();
        sync_demand_locked();
        ++diagnostics_.forwarded;
        ++diagnostics_.total_forwarded;
        diagnostics_.output_size = {adaptation.width, adaptation.height};
        return true;
    }

    bool DesktopVideoSource::repeat_held_frame(int64_t timestamp_us, bool allow_stale) {
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> held;
        {
            std::scoped_lock lock(mutex_);
            if (!allow_stale && frame_.held_frame_stale)
                return false;
            held = frame_.held_frame;
        }
        if (!held) {
            return false;
        }
        {
            std::scoped_lock lock(mutex_);
            ++diagnostics_.repeated;
            ++diagnostics_.total_repeated;
        }
        if (const auto adaptation = adapt_frame(held->width(), held->height(), timestamp_us)) {
            return publish_screen_frame(held, *adaptation, timestamp_us);
        }
        record_capture_drop(CaptureDrop::Adaptation);
        return false;
    }

    void DesktopVideoSource::repeat_thumbnail(int64_t timestamp_us) {
        // A publisher can attach after the desktop has stopped changing.
        auto& output = remote_preview_;
        if (!latest_thumbnail_ || output.pending_us || output.mode != PreviewMode::Remote ||
            output.delivered != output.generation || !output.last_timestamp_us ||
            std::chrono::microseconds(timestamp_us - *output.last_timestamp_us) < kCaptureIdleRepeatEvery)
            return;
        output.last_timestamp_us = timestamp_us;
        output.deadline_us = timestamp_us + 1'000'000 / kRemotePreviewMaxFps;
        latest_thumbnail_->timestamp_us = timestamp_us;
        publish_preview(PreviewMode::Remote, *latest_thumbnail_);
    }

    void DesktopVideoSource::repeat_idle_frame(int64_t timestamp_us,
                                               const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& latest_native) {
        repeat_thumbnail(timestamp_us);
        {
            std::scoped_lock lock(mutex_);
            if ((!latest_native && !frame_.held_frame) ||
                !frame_.heartbeat.should_repeat(CaptureHeartbeat::Clock::now(),
                                                capture_interval(max_fps_.load()),
                                                refresh_requested_gen_ > refresh_satisfied_gen_))
                return;
        }
        // Adaptation can reject the newest WGC frame while every sender layer is off.
        // Retry that capture when it becomes due, even if no frame was accepted before.
        if (latest_native)
            (void) submit_native_frame(latest_native, timestamp_us, FrameOrigin::Repeated);
        else
            (void) repeat_held_frame(timestamp_us);
    }

    void DesktopVideoSource::set_held_frame(webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame,
                                            std::pair<int, int> source_size) {
        // The displaced surface can run a backend release callback on its last reference.
        std::scoped_lock lock(mutex_);
        frame_.held_frame.swap(frame);
        frame_.held_source_size = source_size;
    }

    void DesktopVideoSource::invalidate_held_frame() { set_held_frame(nullptr, {}); }

    void DesktopVideoSource::mark_capture_ended(std::string error_message) {
        auto previous = capture_state_.load();
        while (!capture_state_.compare_exchange_weak(
            previous,
            previous == CaptureState::Stopped || previous == CaptureState::StoppedFailed ? CaptureState::StoppedFailed
            : previous == CaptureState::Paused || previous == CaptureState::FailedPaused ? CaptureState::FailedPaused
                                                                                         : CaptureState::Failed)) {
        }
        if (!error_message.empty())
            report_error(std::move(error_message));
        if (on_capture_ended_)
            on_capture_ended_();
    }

    bool DesktopVideoSource::deliver_dcapture_cpu_frame(const ::dcapture::CpuBgraSurface& surface,
                                                        const ::dcapture::CapturedFrame& frame,
                                                        int64_t timestamp_us) {
        if (surface.width <= 1 && surface.height <= 1) {
            hold_.on_hidden();
            return false;
        }
        const auto view = to_bgra_preview_view(surface, frame, timestamp_us);
        if (!view) {
            hold_.on_unavailable(CaptureHold::Clock::now());
            return false;
        }
        hold_.on_live(CaptureHold::Clock::now());
        publish_preview(*view, true);
        return submit_bgra({view->data, static_cast<size_t>(view->stride) * static_cast<size_t>(view->height)},
                           view->width,
                           view->height,
                           view->stride,
                           timestamp_us,
                           Preview::Skip);
    }

    void DesktopVideoSource::repeat_dcapture_cpu_frame(const ::dcapture::CapturedFrame& latest_cpu,
                                                       int64_t timestamp_us) {
        const auto* surface = std::get_if<::dcapture::CpuBgraSurface>(&latest_cpu.surface);
        if (!surface)
            return;
        const auto view = to_bgra_preview_view(*surface, latest_cpu, timestamp_us);
        if (!view)
            return;
        hold_.on_live(CaptureHold::Clock::now());
        publish_preview(*view, false);
        bool resubmit_needed = false;
        bool due = false;
        {
            std::scoped_lock lock(mutex_);
            const auto size = std::pair{view->width, view->height};
            resubmit_needed = frame_.held_frame_stale || !frame_.held_frame || frame_.held_source_size != size;
            if (resubmit_needed) {
                due = frame_.heartbeat.should_repeat(CaptureHeartbeat::Clock::now(),
                                                     capture_interval(max_fps_.load()),
                                                     refresh_requested_gen_ > refresh_satisfied_gen_);
            }
        }
        if (resubmit_needed) {
            repeat_thumbnail(timestamp_us);
            if (due) {
                (void) submit_bgra({view->data, static_cast<size_t>(view->stride) * static_cast<size_t>(view->height)},
                                   view->width,
                                   view->height,
                                   view->stride,
                                   timestamp_us,
                                   Preview::Skip);
            }
            return;
        }
        repeat_idle_frame(timestamp_us);
    }

#if !defined(__ANDROID__)
    bool DesktopVideoSource::portal_available() { return dcapture_portal_available(); }

    std::vector<DesktopCaptureSource> DesktopVideoSource::sources(DesktopCaptureKind kind) {
        return dcapture_sources(kind);
    }

    std::optional<uint32_t> DesktopVideoSource::window_process(int64_t window_id) {
        return dcapture_window_process(window_id);
    }

    DesktopCaptureThumbnail
    DesktopVideoSource::grab_thumbnail(DesktopCaptureKind kind, int64_t source_id, int max_width, int max_height) {
        return dcapture_thumbnail(kind, source_id, max_width, max_height);
    }

    bool DesktopVideoSource::start_capture(DesktopCaptureKind kind,
                                           int64_t source_id,
                                           int max_fps,
                                           int max_width,
                                           int max_height,
                                           WindowCaptureMethod window_method) {
        if (max_fps <= 0 || max_fps > kMaxScreenFps || max_width < 0 || max_height < 0 ||
            ((max_width == 0) != (max_height == 0))) {
            return false;
        }

        stop_capture();
        max_fps_ = max_fps;
        capture_state_ = CaptureState::Running;
        hold_ = CaptureHold(CaptureHold::Clock::now());
        {
            std::scoped_lock lock(preview_accounting_->mutex);
            preview_accounting_->stopped = false;
        }
        auto ready = std::make_shared<std::promise<bool>>();
        auto ready_result = ready->get_future();
        {
            std::scoped_lock lock(mutex_);
            frame_.max_resolution = {max_width, max_height};
            frame_.heartbeat = CaptureHeartbeat{};
            bootstrap_frame_pending_ = true;
            refresh_requested_gen_ = 0;
            refresh_satisfied_gen_ = 0;
            (void) demand_gate_.consume_refresh();
            sync_demand_locked();
            diagnostics_ = {};
            diagnostics_.active = true;
            previous_capture_diagnostics_.reset();
            capture_thread_ = std::thread([this, kind, source_id, max_fps, window_method, ready]() {
                bool ready_signaled = false;
                auto signal_ready = [&ready, &ready_signaled](bool value) {
                    if (!ready_signaled) {
                        ready->set_value(value);
                        ready_signaled = true;
                    }
                };
                try {
                    run_capture(kind, source_id, max_fps, window_method, signal_ready);
                } catch (const std::exception& exception) {
                    const bool was_ready = ready_signaled;
                    signal_ready(false);
                    if (was_ready)
                        mark_capture_ended(std::string("Desktop capture failed: ") + exception.what());
                    else
                        report_error(std::string("Desktop capture failed: ") + exception.what());
                } catch (...) {
                    const bool was_ready = ready_signaled;
                    signal_ready(false);
                    if (was_ready)
                        mark_capture_ended("Desktop capture failed");
                    else
                        report_error("Desktop capture failed");
                }
            });
        }
        if (!ready_result.get()) {
            stop_capture();
            return false;
        }
        return true;
    }
#endif

    bool DesktopVideoSource::capture_tick(const std::function<void()>& probe,
                                          bool hidden,
                                          int max_fps,
                                          Clock::time_point& deadline,
                                          const std::function<bool(Clock::time_point)>& wait_for_frame) {
        if (capture_state_ != CaptureState::Running && capture_state_ != CaptureState::Paused) {
            return false;
        }
        observed_wake_generation_ = wake_generation_.load(std::memory_order_acquire);
        const auto now = CaptureHold::Clock::now();
        if (remote_preview_.mode == PreviewMode::Disabled)
            latest_thumbnail_.reset();
        if (hidden) {
            hold_.on_hidden();
        } else if (hold_.should_probe(now)) {
            probe();
            if (capture_state_ != CaptureState::Running && capture_state_ != CaptureState::Paused)
                return false;
        }
        const bool refreshed = refresh_pending() && repeat_held_frame(webrtc::TimeMicros(), false);
        if (hold_.should_repeat(now) && !refreshed) {
            (void) repeat_held_frame(webrtc::TimeMicros(), false);
        }
        log_capture_summary();
        const bool paused = hold_.paused();
        auto previous = paused ? CaptureState::Running : CaptureState::Paused;
        if (capture_state_.compare_exchange_strong(previous, paused ? CaptureState::Paused : CaptureState::Running)) {
            std::string context;
            {
                std::scoped_lock lock(mutex_);
                context = diagnostic_context_;
            }
            LOG_INFO() << "Screen capture pause capture_id=" << diagnostic_id_ << " " << context
                       << " paused=" << paused;
            if (on_capture_paused_)
                on_capture_paused_(paused);
        }
        const auto wake_now = Clock::now();
        if (paused) {
            const auto retry_deadline = hold_.next_deadline(wake_now, !hidden);
            wait_until(retry_deadline.value_or(wake_now + kCaptureRetryEvery));
            deadline = Clock::now();
        } else {
            deadline = std::max(deadline + capture_interval(max_fps), wake_now);
            if (wait_for_frame) {
                // Follow frame arrival; idle/paused capture keeps its periodic probes.
                if (wait_for_frame(deadline))
                    deadline = Clock::now();
            } else {
                wait_until(deadline);
            }
        }
        return capture_state_ == CaptureState::Running || capture_state_ == CaptureState::Paused;
    }

    void DesktopVideoSource::stop_capture() noexcept {
        std::thread old;
        {
            std::scoped_lock lock(mutex_);
            const auto previous = capture_state_.exchange(CaptureState::Stopped);
            if (previous == CaptureState::Failed || previous == CaptureState::FailedPaused ||
                previous == CaptureState::StoppedFailed) {
                capture_state_ = CaptureState::StoppedFailed;
            }
            old = std::move(capture_thread_);
        }
        wake_capture();
        std::function<void()> cancel;
        {
            std::scoped_lock lock(wake_mutex_);
            cancel = cancel_handler_;
        }
        if (cancel)
            cancel();
        if (old.joinable()) {
            old.join();
        }
        std::vector<uint8_t>().swap(scaled_bgra_);
        latest_thumbnail_.reset();
        decltype(preview_pool_) previews;
        decltype(bgra_pool_) bgra;
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> released;
        {
            std::scoped_lock lock(mutex_);
            capture_metrics_ = {};
            previews.swap(preview_pool_);
            bgra.swap(bgra_pool_);
            released = std::move(frame_.held_frame);
            frame_ = {};
            bootstrap_frame_pending_ = true;
            refresh_requested_gen_ = 0;
            refresh_satisfied_gen_ = 0;
            (void) demand_gate_.consume_refresh();
            sync_demand_locked();
            local_preview_.reset();
            remote_preview_.reset();
        }
        {
            std::scoped_lock lock(preview_accounting_->mutex);
            preview_accounting_->stopped = true;
        }
        released = nullptr;
        previews = {};
        bgra = {};
        log_capture_summary(true);
        {
            std::scoped_lock lock(mutex_);
            capture_diagnostics_ = {};
        }
    }

    void DesktopVideoSource::begin_capture_metrics() {
        std::function<std::optional<CaptureMetrics>(bool)> metrics;
        {
            std::scoped_lock lock(mutex_);
            metrics = capture_metrics_;
        }

        if (metrics)
            (void) metrics(true);
    }

    std::optional<CaptureMetrics> DesktopVideoSource::finish_capture_metrics() {
        std::function<std::optional<CaptureMetrics>(bool)> metrics;
        {
            std::scoped_lock lock(mutex_);
            metrics = capture_metrics_;
        }

        return metrics ? metrics(false) : std::nullopt;
    }

    int DesktopVideoSource::max_fps() const noexcept { return max_fps_.load(); }

    bool DesktopVideoSource::capture_failed() const noexcept {
        const auto current = capture_state_.load();
        return current == CaptureState::Failed || current == CaptureState::FailedPaused ||
               current == CaptureState::StoppedFailed;
    }

    bool DesktopVideoSource::capture_paused() const noexcept {
        const auto current = capture_state_.load();
        return current == CaptureState::Paused || current == CaptureState::FailedPaused;
    }

} // namespace driscord::media::detail
