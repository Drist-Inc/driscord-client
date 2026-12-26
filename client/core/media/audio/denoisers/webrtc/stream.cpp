#include "media/audio/denoisers/webrtc/stream.hpp"
#include "common_audio/include/audio_util.h"
#include "common_audio/resampler/include/push_resampler.h"
#include "media/audio/denoisers/rnnoise/denoiser.hpp"
#include "modules/audio_processing/audio_buffer.h"
#include "utils/log.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace driscord::media::denoisers {
    struct Stream::Impl {
        struct Resamplers {
            webrtc::PushResampler<float> input;
            webrtc::PushResampler<float> output;
        };

        Impl() {
            auto created = rnnoise::create();
            if (created)
                denoiser = std::move(*created);
            else
                init_error = created.error();
        }

        int sample_rate = Denoiser::kSampleRate;
        NoiseSuppression mode = NoiseSuppression::Off;
        std::unique_ptr<Denoiser> denoiser;
        std::string init_error;
        std::vector<float> mono;
        std::optional<Resamplers> resamplers;
        bool format_logged = false;
        bool failure_logged = false;

        void reset();
        static void downmix(const webrtc::AudioBuffer& audio, std::span<float> mono);
    };

    void Stream::Impl::reset() {
        if (denoiser)
            denoiser->reset();
        resamplers.reset();
    }

    void Stream::Impl::downmix(const webrtc::AudioBuffer& audio, std::span<float> mono) {
        std::copy_n(audio.channels_const()[0], mono.size(), mono.begin());
        const auto channels = audio.num_channels();
        if (channels < 2)
            return;
        for (size_t channel = 1; channel < channels; ++channel) {
            const auto* other = audio.channels_const()[channel];
            for (size_t i = 0; i < mono.size(); ++i) mono[i] += other[i];
        }
        const float scale = 1.0f / static_cast<float>(channels);
        for (auto& sample : mono) sample *= scale;
    }

    Stream::Stream()
        : impl_(std::make_unique<Impl>()) {}
    Stream::~Stream() = default;
    void Stream::initialize(int sample_rate) {
        impl_->sample_rate = sample_rate;
        impl_->mono.clear();
        reset();
    }
    void Stream::reset() { impl_->reset(); }

    std::optional<float> Stream::process(NoiseSuppression mode, webrtc::AudioBuffer& audio) {
        auto& impl = *impl_;
        if (impl.mode != mode) {
            impl.mode = mode;
            impl.reset();
        }
        if (mode != NoiseSuppression::Rnnoise)
            return std::nullopt;
        const size_t frames = audio.num_frames();
        const size_t channels = audio.num_channels();
        if (channels == 0 || impl.sample_rate <= 0 || frames != static_cast<size_t>(impl.sample_rate / 100)) {
            if (!impl.format_logged) {
                impl.format_logged = true;
                LOG_WARNING() << "Noise suppression needs 10 ms frames; microphone format is " << impl.sample_rate
                              << " Hz, " << frames << " samples";
            }
            return std::nullopt;
        }
        if (!impl.denoiser) {
            if (!impl.failure_logged) {
                impl.failure_logged = true;
                LOG_WARNING() << "Noise suppression failed: "
                              << (impl.init_error.empty() ? "RNNoise is unavailable" : impl.init_error);
            }
            return std::nullopt;
        }

        // Fast path: 48 kHz mono (the default microphone format) denoises in-place with zero copies.
        if (channels == 1 && frames == Denoiser::kFrame) {
            auto result = impl.denoiser->process(std::span<float>(audio.channels()[0], Denoiser::kFrame));
            if (!result) {
                if (!impl.failure_logged) {
                    impl.failure_logged = true;
                    LOG_WARNING() << "Noise suppression failed: " << result.error();
                }
                return std::nullopt;
            }
            return *result;
        }

        if (impl.mono.size() != frames) {
            impl.mono.resize(frames);
        }
        Impl::downmix(audio, impl.mono);
        const std::span<float> samples(impl.mono);
        std::array<float, Denoiser::kFrame> converted;
        const bool resample = frames != Denoiser::kFrame;
        if (resample) {
            if (!impl.resamplers) {
                impl.resamplers.emplace();
            }
            impl.resamplers->input.Resample(webrtc::MonoView<const float>(samples.data(), frames),
                                            webrtc::MonoView<float>(converted.data(), converted.size()));
        }
        auto block = resample ? std::span<float>(converted) : samples;
        auto result = impl.denoiser->process(block);
        if (!result) {
            if (!impl.failure_logged) {
                impl.failure_logged = true;
                LOG_WARNING() << "Noise suppression failed: " << result.error();
            }
            return std::nullopt;
        }
        if (resample)
            impl.resamplers->output.Resample(webrtc::MonoView<const float>(converted.data(), converted.size()),
                                             webrtc::MonoView<float>(samples.data(), frames));
        for (size_t channel = 0; channel < channels; ++channel) std::ranges::copy(samples, audio.channels()[channel]);
        return *result;
    }
} // namespace driscord::media::denoisers
