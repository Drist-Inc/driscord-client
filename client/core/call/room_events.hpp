#pragma once

#include "api/gen/call_room.hpp"
#include "utils/log.hpp"

#include <string>

namespace driscord::call {

    [[nodiscard]] constexpr bool streaming(Stream stream) {
        switch (stream) {
            case Stream::Off:
                return false;
            case Stream::Live:
            case Stream::Watched:
                return true;
        }
        LOG_ERROR() << "Unknown stream " << static_cast<int>(stream);
        return false;
    }

    [[nodiscard]] constexpr bool watched(Stream stream) {
        switch (stream) {
            case Stream::Off:
            case Stream::Live:
                return false;
            case Stream::Watched:
                return true;
        }
        LOG_ERROR() << "Unknown stream " << static_cast<int>(stream);
        return false;
    }

    [[nodiscard]] constexpr Stream stream_of(bool streaming, bool watched) noexcept {
        if (!streaming) {
            return Stream::Off;
        }
        return watched ? Stream::Watched : Stream::Live;
    }

} // namespace driscord::call
