#pragma once

#include "media/audio/settings.hpp"

#include <optional>
#include <utility>
#include <vector>

namespace driscord::media {

    class DeviceSelection final {
    public:
        [[nodiscard]] std::vector<AudioDirection> listed(AudioDevices listed, const AudioSettings& settings);

        [[nodiscard]] bool chose(const AudioSettings& settings);

        [[nodiscard]] bool request(AudioDirection direction);
        [[nodiscard]] bool
        applied(AudioDirection direction, const std::string& requested, const std::optional<std::string>& device);
        [[nodiscard]] bool refused(std::optional<AudioDirection> direction, std::string requested = {});

        [[nodiscard]] const AudioDevices& shown() const noexcept;
        [[nodiscard]] std::optional<AudioDirection> refused_direction() const noexcept;
        [[nodiscard]] const std::string& refused_requested() const noexcept;

    private:
        std::optional<AudioDevices> listed_;
        AudioDevices shown_;
        enum class State
        {
            Ready,
            Requested,
            Applied,
            Refused
        };
        State state_ = State::Ready;
        AudioDirection direction_ = AudioDirection::Input;
        std::string refused_requested_;
    };

} // namespace driscord::media
