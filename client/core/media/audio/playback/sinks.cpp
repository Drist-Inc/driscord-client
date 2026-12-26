#include "media/audio/playback/sinks.hpp"

#include "rtc_base/thread.h"

#include <cstdint>
#include <limits>
#include <span>

namespace driscord::media::detail {

    DecodedAudioSink::DecodedAudioSink(DecodedAudioCallback callback)
        : callback_(std::move(callback)) {}

    DecodedAudioSink::~DecodedAudioSink() {
        begin_close();
        wait_idle();
    }

    void DecodedAudioSink::begin_close() {
        std::scoped_lock lock(close_mutex_);
        state_.fetch_or(kClosedBit, std::memory_order_acq_rel);
    }

    void DecodedAudioSink::wait_idle() {
        std::unique_lock lock(close_mutex_);
        if (++waiters_ == 1) {
            state_.fetch_or(kWaitingBit, std::memory_order_acq_rel);
        }
        close_cv_.wait(lock, [this] { return (state_.load(std::memory_order_acquire) & kCountMask) == 0; });
        if (--waiters_ == 0) {
            state_.fetch_and(~kWaitingBit, std::memory_order_release);
        }
    }

    bool DecodedAudioSink::try_enter() noexcept {
        uint64_t current = state_.load(std::memory_order_relaxed);
        while ((current & kClosedBit) == 0) {
            if (state_.compare_exchange_weak(current,
                                             current + 1,
                                             std::memory_order_acquire,
                                             std::memory_order_relaxed)) {
                return true;
            }
        }
        return false;
    }

    void DecodedAudioSink::leave() noexcept {
        uint64_t current = state_.load(std::memory_order_relaxed);
        while ((current & kSlowPathMask) == 0) {
            if (state_.compare_exchange_weak(current,
                                             current - 1,
                                             std::memory_order_release,
                                             std::memory_order_relaxed)) {
                return;
            }
        }
        // Hold close_mutex_ before decrementing the last in-flight count so wait_idle()
        // cannot return and destroy this sink while notify_all() is still executing.
        std::scoped_lock lock(close_mutex_);
        const uint64_t prev = state_.fetch_sub(1, std::memory_order_acq_rel);
        if (((prev - 1) & kCountMask) == 0) {
            close_cv_.notify_all();
        }
    }

    void DecodedAudioSink::OnData(const void* audio_data,
                                  int bits_per_sample,
                                  int sample_rate,
                                  size_t channels,
                                  size_t frames) {
        if (!callback_ || !audio_data || bits_per_sample != 16 || sample_rate <= 0 || channels == 0 || frames == 0 ||
            frames > std::numeric_limits<size_t>::max() / channels || !try_enter()) {
            return;
        }
        struct InFlightGuard {
            DecodedAudioSink& sink;
            ~InFlightGuard() { sink.leave(); }
        } guard{*this};
        callback_(DecodedAudioFrameView{
            .samples = std::span<const int16_t>(static_cast<const int16_t*>(audio_data), frames * channels),
            .sample_rate_hz = sample_rate,
            .channels = channels,
            .frames = frames,
        });
    }

    RemoteAudioSink::RemoteAudioSink(webrtc::scoped_refptr<webrtc::AudioTrackInterface> track,
                                     DecodedAudioCallback callback,
                                     webrtc::Thread* signaling_thread)
        : track_(std::move(track))
        , signaling_thread_(signaling_thread)
        , sink_(callback ? std::make_unique<DecodedAudioSink>(std::move(callback)) : nullptr) {
        if (sink_) {
            track_->AddSink(sink_.get());
        }
    }

    RemoteAudioSink::~RemoteAudioSink() { close(); }

    void RemoteAudioSink::close() {
        if (closed_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        if (sink_) {
            sink_->begin_close();
            track_->RemoveSink(sink_.get());
            sink_->wait_idle();
        }
    }

    void RemoteAudioSink::set_playback(double volume, bool enabled) {
        if (closed_.load(std::memory_order_acquire)) {
            return;
        }
        const bool was_initialized = initialized_.exchange(true, std::memory_order_acq_rel);
        const double previous_volume = volume_.exchange(volume, std::memory_order_acq_rel);
        const bool previous_enabled = enabled_.exchange(enabled, std::memory_order_acq_rel);
        if (was_initialized && previous_volume == volume && previous_enabled == enabled) {
            return;
        }
        signaling_thread_->PostTask([weak = weak_from_this()] {
            if (auto self = weak.lock(); self && !self->closed_.load(std::memory_order_acquire)) {
                self->track_->set_enabled(self->enabled_.load(std::memory_order_acquire));
                if (auto source = self->track_->GetSource()) {
                    source->SetVolume(self->volume_.load(std::memory_order_acquire));
                }
            }
        });
    }

} // namespace driscord::media::detail
