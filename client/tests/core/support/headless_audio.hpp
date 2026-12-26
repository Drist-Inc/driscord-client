#pragma once

#include "media/runtime.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace test_util {

    inline void discard_audio(std::span<const int16_t>, int, size_t) {}

    inline driscord::media::WebRtcRuntimeConfig
    headless_audio_runtime(driscord::media::InjectedAudioDeviceConfig device = {}) {
        driscord::media::WebRtcRuntimeConfig config;
        config.injected_audio_device = std::move(device);
        return config;
    }

} // namespace test_util
