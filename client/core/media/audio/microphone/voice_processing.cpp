#include "media/audio/microphone/voice_processing.hpp"

namespace driscord::media {
    bool InputGate::process(float level_dbfs, std::optional<float> threshold_dbfs, bool voice) {
        const bool speech = threshold_dbfs ? level_dbfs > *threshold_dbfs : voice;
        if (speech) {
            hold_ = kHoldFrames;
        } else if (hold_ > 0) {
            --hold_;
        }
        return speech || hold_ > 0;
    }

    void InputGate::reset() noexcept { hold_ = 0; }

    void MicrophoneMonitor::set_threshold(std::optional<float> threshold_dbfs) noexcept {
        threshold_dbfs_.store(threshold_dbfs.value_or(kSilenceDbfs), std::memory_order_relaxed);
        automatic_.store(!threshold_dbfs, std::memory_order_release);
    }

    std::optional<float> MicrophoneMonitor::threshold() const noexcept {
        if (automatic_.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        return threshold_dbfs_.load(std::memory_order_relaxed);
    }

    void MicrophoneMonitor::set_noise_suppression(NoiseSuppression mode) noexcept {
        noise_suppression_.store(mode, std::memory_order_relaxed);
    }
    NoiseSuppression MicrophoneMonitor::noise_suppression() const noexcept {
        return noise_suppression_.load(std::memory_order_relaxed);
    }

    void MicrophoneMonitor::set_rnnoise_threshold(float percent) noexcept {
        rnnoise_threshold_.store(percent, std::memory_order_relaxed);
    }

    float MicrophoneMonitor::rnnoise_threshold() const noexcept {
        return rnnoise_threshold_.load(std::memory_order_relaxed);
    }

    void MicrophoneMonitor::set_input_gain(float gain) noexcept {
        input_gain_.store(clamp_gain(gain), std::memory_order_relaxed);
    }

    float MicrophoneMonitor::input_gain() const noexcept { return input_gain_.load(std::memory_order_relaxed); }

    void MicrophoneMonitor::copy_settings_from(const MicrophoneMonitor& other) {
        set_threshold(other.threshold());
        set_noise_suppression(other.noise_suppression());
        set_rnnoise_threshold(other.rnnoise_threshold());
        set_input_gain(other.input_gain());
    }

    void MicrophoneMonitor::publish(float level_dbfs, bool open, Clock::time_point now) noexcept {
        level_dbfs_.store(level_dbfs, std::memory_order_relaxed);
        open_.store(open, std::memory_order_relaxed);
        last_frame_.store(now.time_since_epoch().count(), std::memory_order_release);
    }

    float MicrophoneMonitor::level_dbfs(Clock::time_point now) const noexcept {
        return fresh(now) ? level_dbfs_.load(std::memory_order_relaxed) : kSilenceDbfs;
    }

    bool MicrophoneMonitor::open(Clock::time_point now) const noexcept {
        return fresh(now) && open_.load(std::memory_order_relaxed);
    }

    bool MicrophoneMonitor::fresh(Clock::time_point now) const noexcept {
        const auto last = last_frame_.load(std::memory_order_acquire);
        return last != 0 && now - Clock::time_point(Clock::duration(last)) <= kStale;
    }

    MonitorDelayLine::MonitorDelayLine(size_t delay_frames, size_t slack_frames)
        : frames_(delay_frames + slack_frames, delay_frames, delay_frames + 1) {}

    bool MonitorDelayLine::push(std::span<const int16_t> samples) noexcept {
        if (samples.size() > kMaxFrameSamples) {
            return false;
        }
        frames_.emplace([samples](Frame& frame) {
            std::ranges::copy(samples, frame.samples.begin());
            frame.size = samples.size();
        });
        return true;
    }

    size_t MonitorDelayLine::queued() const noexcept { return frames_.size(); }

} // namespace driscord::media
