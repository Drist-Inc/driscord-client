#pragma once

#include "media/enums.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace driscord::media {

    enum class CameraFailure
    {
        Permission,
        NoCamera,
        Device,
    };

    std::string_view to_string(CameraFailure failure);

    class CameraState final {
    public:
        using State = camera::State;

        enum class Source
        {
            Keep,
            Open,
            Reopen,
            Close,
        };

        [[nodiscard]] Source open_preview();
        [[nodiscard]] Source close_preview();
        [[nodiscard]] Source send();
        [[nodiscard]] Source stop();
        [[nodiscard]] Source fail(CameraFailure failure = CameraFailure::Device);
        [[nodiscard]] Source choose_device();

        [[nodiscard]] State state() const;
        [[nodiscard]] bool open() const;
        [[nodiscard]] std::optional<CameraFailure> failure() const;

    private:
        State state_ = State::Off;
        CameraFailure failure_ = CameraFailure::Device;
    };

    std::optional<size_t>
    pick_camera_device(std::string_view chosen, std::span<const std::string> ids, std::optional<size_t> system_default);

} // namespace driscord::media
