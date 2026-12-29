#pragma once

#include "media/types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace webrtc {
    class AudioDeviceModule;
}

namespace driscord::media::detail {

    [[nodiscard]] std::string make_audio_device_id(std::string_view guid, std::string_view name, size_t name_ordinal);

    [[nodiscard]] std::vector<AudioDeviceInfo> list_audio_devices(webrtc::AudioDeviceModule& adm, bool recording);
    [[nodiscard]] std::optional<std::string> echo_output_id(webrtc::AudioDeviceModule& adm, std::string_view id);
    [[nodiscard]] std::optional<std::string>
    select_audio_device(webrtc::AudioDeviceModule& adm, bool recording, std::string_view id);

} // namespace driscord::media::detail
