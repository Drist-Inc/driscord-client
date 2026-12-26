#include "media/audio/microphone/processor.hpp"
#include "media/audio/denoisers/webrtc/stream.hpp"
#include "media/media_config.hpp"

#include "media/audio/format.hpp"
#include "media/audio/pcm.hpp"

#include "common_audio/vad/include/vad.h"
#include "modules/audio_processing/audio_buffer.h"

#include "utils/log.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {
    using namespace driscord;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    class MicrophoneProcessor final : public webrtc::CustomProcessing {
    public:
        explicit MicrophoneProcessor(std::shared_ptr<MicrophoneMonitor> monitor)
            : monitor_(std::move(monitor))
            , vad_(webrtc::CreateVad(webrtc::Vad::kVadAggressive)) {}

        void Initialize(int sample_rate_hz, int) override {
            sample_rate_hz_ = sample_rate_hz;
            denoiser_.initialize(sample_rate_hz);
            reset();
        }

        void Process(webrtc::AudioBuffer* audio) override {
            const auto now = MicrophoneMonitor::Clock::now();
            const auto mode = monitor_->noise_suppression();
            if (mode != mode_ || (last_frame_ && now - *last_frame_ > kGap)) {
                reset();
            }
            mode_ = mode;
            last_frame_ = now;

            const size_t frames = audio->num_frames();
            const bool exact_zero = apply_input_gain(*audio);
            const bool can_track_zero = exact_zero && sample_rate_hz_ == kSampleRateHz && audio->num_channels() == 1 &&
                                        frames == kFramesPer10ms;
            if (!can_track_zero) {
                zero_frames_ = 0;
            }

            const auto threshold = monitor_->threshold();
            const bool rnnoise_zero_threshold =
                !threshold && mode == NoiseSuppression::Rnnoise && monitor_->rnnoise_threshold() <= 0.0f;
            const bool bypass_dsp =
                can_track_zero && zero_frames_ >= kZeroDrainFrames && gain_ == 0.0f && !rnnoise_zero_threshold;

            float level = kSilenceDbfs;
            bool voice = false;
            if (!bypass_dsp) {
                const auto speech_probability = denoiser_.process(mode, *audio);
                const std::span<const float> first(audio->channels_const()[0], frames);
                level = rms_dbfs(first);
                voice = !threshold &&
                        ((speech_probability && *speech_probability >= monitor_->rnnoise_threshold() / 100.0f) ||
                         voice_activity(first));
                if (can_track_zero && zero_frames_ < kZeroDrainFrames) {
                    ++zero_frames_;
                }
            }
            const bool open = gate_.process(level, threshold, voice);

            const float gain = open ? 1.0f : 0.0f;
            if ((gain != 1.0f || gain_ != 1.0f) && !(bypass_dsp && gain == 0.0f && gain_ == 0.0f)) {
                for (size_t channel = 0; channel < audio->num_channels(); ++channel) {
                    ramp(std::span<float>(audio->channels()[channel], frames), gain_, gain);
                }
            }
            gain_ = gain;
            monitor_->publish(meter_.update(level), open, now);
        }

        std::string ToString() const override { return "DriscordMicrophoneProcessor"; }

    private:
        static constexpr auto kGap = kProcessingGap;
        static constexpr size_t kZeroDrainFrames = kInputGateHoldFrames;

        void reset() {
            gate_.reset();
            meter_.reset();
            gain_ = 0.0f;
            zero_frames_ = 0;
            last_frame_.reset();
            denoiser_.reset();
            if (vad_) {
                vad_->Reset();
            }
        }

        static bool all_zero(const webrtc::AudioBuffer& audio) noexcept {
            const size_t frames = audio.num_frames();
            for (size_t channel = 0; channel < audio.num_channels(); ++channel) {
                const float* data = audio.channels_const()[channel];
                for (size_t i = 0; i < frames; ++i) {
                    if (data[i] != 0.0f) {
                        return false;
                    }
                }
            }
            return true;
        }

        bool apply_input_gain(webrtc::AudioBuffer& audio) const {
            const float gain = monitor_->input_gain();
            if (gain == 0.0f) {
                for (size_t channel = 0; channel < audio.num_channels(); ++channel) {
                    std::fill_n(audio.channels()[channel], audio.num_frames(), 0.0f);
                }
                return true;
            }
            if (gain != 1.0f) {
                for (size_t channel = 0; channel < audio.num_channels(); ++channel) {
                    scale_float_s16(std::span<float>(audio.channels()[channel], audio.num_frames()), gain);
                }
            }
            return all_zero(audio);
        }

        bool voice_activity(std::span<const float> samples) {
            if (!vad_) {
                return true;
            }
            if (samples.size() <= kFramesPer10ms) {
                std::array<int16_t, kFramesPer10ms> stack_pcm;
                float_s16_to_s16(samples, std::span<int16_t>(stack_pcm.data(), samples.size()));
                return vad_->VoiceActivity(stack_pcm.data(), samples.size(), sample_rate_hz_) == webrtc::Vad::kActive;
            }
            pcm_.resize(samples.size());
            float_s16_to_s16(samples, pcm_);
            return vad_->VoiceActivity(pcm_.data(), pcm_.size(), sample_rate_hz_) == webrtc::Vad::kActive;
        }

        static void ramp(std::span<float> samples, float from, float to) {
            if (from == 0.0f && to == 0.0f) {
                std::ranges::fill(samples, 0.0f);
                return;
            }
            const float step = (to - from) / static_cast<float>(samples.size());
            for (size_t i = 0; i < samples.size(); ++i) {
                samples[i] *= from + step * static_cast<float>(i + 1);
            }
        }

        const std::shared_ptr<MicrophoneMonitor> monitor_;
        std::unique_ptr<webrtc::Vad> vad_;
        int sample_rate_hz_ = kSampleRateHz;
        InputGate gate_;
        LevelMeter meter_;
        float gain_ = 0.0f;
        size_t zero_frames_ = 0;
        std::optional<MicrophoneMonitor::Clock::time_point> last_frame_;
        std::vector<int16_t> pcm_;
        denoisers::Stream denoiser_;
        NoiseSuppression mode_ = NoiseSuppression::Rnnoise;
    };
} // namespace

namespace driscord::media::detail {

    webrtc::AudioOptions to_audio_options(const AudioProcessingSettings& settings) {
        webrtc::AudioOptions options;
        options.echo_cancellation = settings.echo_cancellation;
        options.noise_suppression = settings.noise_suppression == NoiseSuppression::WebRtc;
        options.auto_gain_control = settings.auto_gain_control;
        options.highpass_filter = true;
        return options;
    }

    webrtc::AudioProcessing::Config to_audio_processing_config(const AudioProcessingSettings& settings) {
        using Config = webrtc::AudioProcessing::Config;
        const auto options = to_audio_options(settings);
        Config config;
        config.pipeline.maximum_internal_processing_rate = kSampleRateHz;
        config.echo_canceller.enabled = options.echo_cancellation.value_or(false);
        config.gain_controller1.enabled = options.auto_gain_control.value_or(false);
        config.gain_controller1.mode = Config::GainController1::kAdaptiveAnalog;
        config.high_pass_filter.enabled = options.highpass_filter.value_or(false);
        config.noise_suppression.enabled = settings.noise_suppression == NoiseSuppression::WebRtc;
        config.noise_suppression.level = Config::NoiseSuppression::Level::kHigh;
        return config;
    }

    std::unique_ptr<webrtc::CustomProcessing> make_microphone_processor(std::shared_ptr<MicrophoneMonitor> monitor) {
        return std::make_unique<MicrophoneProcessor>(std::move(monitor));
    }

} // namespace driscord::media::detail
