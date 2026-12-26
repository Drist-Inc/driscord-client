#pragma once

#include "api/gen/schemas.hpp"
#include "media/audio/format.hpp"
#include "media/audio/microphone/voice_processing.hpp"
#include "media/types.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace driscord::media {

    [[nodiscard]] std::string audio_device_name(std::string_view id);

    struct AudioSettings {
        std::string input_device{kDefaultAudioDeviceId};
        std::string output_device{kDefaultAudioDeviceId};
        float master_volume = 1.0f;
        float notification_volume = 1.0f;
        float input_volume = 1.0f;
        AudioProcessingSettings processing{
            .echo_cancellation = true,
            .noise_suppression = NoiseSuppression::Rnnoise,
            .auto_gain_control = true,
        };
        float input_sensitivity_dbfs = kDefaultInputSensitivityDbfs;
        float rnnoise_threshold = kSpeechProbability * 100.0f;

        [[nodiscard]] AudioSettings normalized() const;

        bool operator==(const AudioSettings&) const = default;
    };

    [[nodiscard]] float clamp_input_sensitivity(float threshold_dbfs);
    [[nodiscard]] float clamp_rnnoise_threshold(float percent);

    [[nodiscard]] std::optional<float> input_gate_threshold(const AudioSettings& settings);

    enum class AudioDirection
    {
        Input,
        Output,
    };

    struct AudioDevices {
        std::vector<AudioDeviceInfo> inputs;
        std::vector<AudioDeviceInfo> outputs;

        bool operator==(const AudioDevices&) const = default;
    };

    [[nodiscard]] std::vector<AudioDeviceInfo> with_chosen_device(std::vector<AudioDeviceInfo> listed,
                                                                  const std::string& chosen,
                                                                  const std::vector<AudioDeviceInfo>& shown);

    [[nodiscard]] AudioDevices
    with_chosen_devices(AudioDevices listed, const AudioSettings& settings, const AudioDevices& shown);

} // namespace driscord::media
