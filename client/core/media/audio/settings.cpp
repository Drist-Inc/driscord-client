#include "media/audio/settings.hpp"
#include <cmath>

namespace driscord::media {
    std::string audio_device_name(std::string_view id) {
        if (id == kDefaultAudioDeviceId) {
            return std::string(kDefaultAudioDeviceName);
        }
        constexpr std::string_view kNamePrefix = "name:";
        const auto ordinal = id.rfind('#');
        if (!id.starts_with(kNamePrefix) || ordinal == std::string_view::npos || ordinal < kNamePrefix.size()) {
            return {};
        }
        return std::string(id.substr(kNamePrefix.size(), ordinal - kNamePrefix.size()));
    }

    float clamp_input_sensitivity(float threshold_dbfs) {
        if (threshold_dbfs != threshold_dbfs) {
            return kDefaultInputSensitivityDbfs;
        }
        return std::clamp(threshold_dbfs, kSilenceDbfs, 0.0f);
    }

    float clamp_rnnoise_threshold(float percent) {
        return std::isfinite(percent) ? std::clamp(percent, 0.0f, 100.0f) : kSpeechProbability * 100.0f;
    }

    AudioSettings AudioSettings::normalized() const {
        const AudioSettings defaults;
        AudioSettings result = *this;
        if (result.input_device.empty()) {
            result.input_device = defaults.input_device;
        }
        if (result.output_device.empty()) {
            result.output_device = defaults.output_device;
        }
        result.master_volume = clamp_gain(master_volume);
        result.notification_volume = std::min(clamp_gain(notification_volume), 1.0f);
        result.input_volume = clamp_gain(input_volume);
        result.input_sensitivity_dbfs = clamp_input_sensitivity(input_sensitivity_dbfs);
        result.rnnoise_threshold = clamp_rnnoise_threshold(rnnoise_threshold);
        switch (processing.noise_suppression) {
            case NoiseSuppression::Off:
            case NoiseSuppression::WebRtc:
            case NoiseSuppression::Rnnoise:
                return result;
        }
        LOG_ERROR() << "Audio settings: unknown noise suppression " << static_cast<int>(processing.noise_suppression);
        result.processing.noise_suppression = defaults.processing.noise_suppression;
        return result;
    }
    std::optional<float> input_gate_threshold(const AudioSettings& settings) {
        const auto mode = settings.processing.noise_suppression;
        switch (mode) {
            case NoiseSuppression::Off:
                return settings.input_sensitivity_dbfs;
            case NoiseSuppression::WebRtc:
            case NoiseSuppression::Rnnoise:
                return std::nullopt;
        }
        LOG_ERROR() << "Audio settings: unknown noise suppression " << static_cast<int>(mode);
        return settings.input_sensitivity_dbfs;
    }
    std::vector<AudioDeviceInfo> with_chosen_device(std::vector<AudioDeviceInfo> listed,
                                                    const std::string& chosen,
                                                    const std::vector<AudioDeviceInfo>& shown) {
        const auto is_chosen = [&chosen](const AudioDeviceInfo& device) { return device.id == chosen; };
        if (std::ranges::any_of(listed, is_chosen)) {
            return listed;
        }
        AudioDeviceInfo gone{.id = chosen, .name = audio_device_name(chosen), .available = false};
        if (const auto known = std::ranges::find_if(shown, is_chosen); known != shown.end()) {
            gone.name = known->name;
        }
        listed.push_back(std::move(gone));
        return listed;
    }
    AudioDevices with_chosen_devices(AudioDevices listed, const AudioSettings& settings, const AudioDevices& shown) {
        return {
            .inputs = with_chosen_device(std::move(listed.inputs), settings.input_device, shown.inputs),
            .outputs = with_chosen_device(std::move(listed.outputs), settings.output_device, shown.outputs),
        };
    }
} // namespace driscord::media
