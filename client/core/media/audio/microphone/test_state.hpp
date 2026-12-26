#pragma once

#include "media/enums.hpp"
#include "utils/log.hpp"

#include <cstdint>

namespace driscord::media {

    class MicrophoneTestRequests final {
    public:
        [[nodiscard]] uint64_t request(bool on);

        [[nodiscard]] bool latest(uint64_t request) const noexcept;
        [[nodiscard]] uint64_t latest_request() const noexcept;

        void opened() noexcept;

        void failed(uint64_t request) noexcept;

        void stopped() noexcept;

        [[nodiscard]] MicrophoneTestState state() const noexcept;

        [[nodiscard]] bool running() const;

    private:
        enum class State
        {
            Off,
            Starting,
            On,
            Failed,
            StoppingStart,
            StoppingOn,
            StoppingFailed
        };
        [[nodiscard]] bool requested() const noexcept;

        State state_ = State::Off;
        uint64_t requests_ = 0;
    };

} // namespace driscord::media
