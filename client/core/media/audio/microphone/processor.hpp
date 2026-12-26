#pragma once

#include "media/audio/microphone/voice_processing.hpp"

#include "api/audio/audio_processing.h"
#include "api/audio_options.h"

#include <memory>

namespace driscord::media::detail {

    [[nodiscard]] webrtc::AudioOptions to_audio_options(const AudioProcessingSettings& settings);

    [[nodiscard]] webrtc::AudioProcessing::Config to_audio_processing_config(const AudioProcessingSettings& settings);

    [[nodiscard]] std::unique_ptr<webrtc::CustomProcessing>
    make_microphone_processor(std::shared_ptr<MicrophoneMonitor> monitor);

} // namespace driscord::media::detail
