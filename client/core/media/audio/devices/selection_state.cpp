#include "media/audio/devices/selection_state.hpp"

#include <algorithm>

namespace driscord::media {
    namespace {
        std::optional<AudioDeviceInfo> entry(const std::vector<AudioDeviceInfo>& devices, const std::string& id) {
            const auto it = std::ranges::find(devices, id, &AudioDeviceInfo::id);
            return it == devices.end() ? std::nullopt : std::optional(*it);
        }
    } // namespace

    std::vector<AudioDirection> DeviceSelection::listed(AudioDevices listed, const AudioSettings& settings) {
        std::vector<AudioDirection> changed;
        if (listed_ && entry(listed_->inputs, settings.input_device) != entry(listed.inputs, settings.input_device)) {
            changed.push_back(AudioDirection::Input);
        }
        if (listed_ &&
            entry(listed_->outputs, settings.output_device) != entry(listed.outputs, settings.output_device)) {
            changed.push_back(AudioDirection::Output);
        }
        shown_ = with_chosen_devices(listed, settings, shown_);
        listed_ = std::move(listed);
        return changed;
    }

    bool DeviceSelection::chose(const AudioSettings& settings) {
        if (!listed_) {
            return false;
        }
        auto shown = with_chosen_devices(*listed_, settings, shown_);
        if (shown == shown_) {
            return false;
        }
        shown_ = std::move(shown);
        return true;
    }

    bool DeviceSelection::request(AudioDirection direction) {
        const bool changed = refused(std::nullopt);
        state_ = State::Requested;
        direction_ = direction;
        return changed;
    }

    bool DeviceSelection::applied(AudioDirection direction,
                                  const std::string& requested,
                                  const std::optional<std::string>& device) {
        const bool changed = refused(device == requested ? std::nullopt : std::optional(direction), requested);
        if (device == requested) {
            state_ = State::Applied;
            direction_ = direction;
        }
        return changed;
    }

    bool DeviceSelection::refused(std::optional<AudioDirection> direction, std::string requested) {
        if (!direction) {
            requested.clear();
        }
        const bool changed = direction != refused_direction() || requested != refused_requested_;
        state_ = direction ? State::Refused : State::Ready;
        if (direction) {
            direction_ = *direction;
        }
        refused_requested_ = std::move(requested);
        return changed;
    }

    const AudioDevices& DeviceSelection::shown() const noexcept { return shown_; }

    std::optional<AudioDirection> DeviceSelection::refused_direction() const noexcept {
        return state_ == State::Refused ? std::optional(direction_) : std::nullopt;
    }

    const std::string& DeviceSelection::refused_requested() const noexcept { return refused_requested_; }

} // namespace driscord::media
