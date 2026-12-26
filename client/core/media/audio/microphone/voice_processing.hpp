#pragma once

#include "media/audio/denoisers/mode.hpp"
#include "media/audio/format.hpp"
#include "media/media_config.hpp"
#include "utils/log.hpp"
#include "utils/metrics.hpp"
#include <sysaudio/primed_ring.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace driscord::media {

    struct AudioProcessingSettings {
        bool echo_cancellation = true;
        NoiseSuppression noise_suppression = NoiseSuppression::WebRtc;
        bool auto_gain_control = true;

        bool operator==(const AudioProcessingSettings&) const = default;
    };

    class InputGate {
    public:
        static constexpr int kHoldFrames = kInputGateHoldFrames;

        bool process(float level_dbfs, std::optional<float> threshold_dbfs, bool voice);

        void reset() noexcept;

    private:
        int hold_ = 0;
    };

    class MicrophoneMonitor {
    public:
        using Clock = utils::MetricsClock;
        static constexpr auto kStale = kMicrophoneStale;

        void set_threshold(std::optional<float> threshold_dbfs) noexcept;

        [[nodiscard]] std::optional<float> threshold() const noexcept;

        void set_noise_suppression(NoiseSuppression mode) noexcept;
        [[nodiscard]] NoiseSuppression noise_suppression() const noexcept;
        void set_rnnoise_threshold(float percent) noexcept;
        [[nodiscard]] float rnnoise_threshold() const noexcept;

        void set_input_gain(float gain) noexcept;
        [[nodiscard]] float input_gain() const noexcept;

        void copy_settings_from(const MicrophoneMonitor& other);

        void publish(float level_dbfs, bool open, Clock::time_point now) noexcept;

        [[nodiscard]] float level_dbfs(Clock::time_point now = Clock::now()) const noexcept;

        [[nodiscard]] bool open(Clock::time_point now = Clock::now()) const noexcept;

    private:
        [[nodiscard]] bool fresh(Clock::time_point now) const noexcept;

        std::atomic<bool> automatic_{false};
        std::atomic<NoiseSuppression> noise_suppression_{NoiseSuppression::Off};
        std::atomic<float> rnnoise_threshold_{kSpeechProbability * 100.0f};
        std::atomic<float> input_gain_{1.0f};
        std::atomic<float> threshold_dbfs_{kSilenceDbfs};
        std::atomic<float> level_dbfs_{kSilenceDbfs};
        std::atomic<bool> open_{false};
        std::atomic<Clock::rep> last_frame_{0};
    };

    class MonitorDelayLine {
    public:
        static constexpr size_t kMaxFrameSamples = kFramesPer10ms;

        MonitorDelayLine(size_t delay_frames, size_t slack_frames);

        bool push(std::span<const int16_t> samples) noexcept;

        template<typename Read>
        size_t pop(Read&& read) {
            size_t popped = 0;
            frames_.pop(1, [&read, &popped](std::span<const Frame> frames) {
                const Frame& frame = frames.front();
                read(std::span<const int16_t>(frame.samples.data(), frame.size));
                popped = frame.size;
            });
            return popped;
        }

        [[nodiscard]] size_t queued() const noexcept;

    private:
        struct Frame {
            std::array<int16_t, kMaxFrameSamples> samples{};
            size_t size = 0;
        };

        sysaudio::PrimedRing<Frame> frames_;
    };

} // namespace driscord::media
