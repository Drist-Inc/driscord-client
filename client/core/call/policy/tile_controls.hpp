#pragma once

#include "call/enums.hpp"
#include "call/room_events.hpp"

#include <optional>

namespace driscord::call {

    struct TileControls {
        enum class Watch
        {
            None,
            Offer,
            Leave,
        };
        enum class Sound
        {
            None,
            Own,
            Voice,
            Stream,
        };

        Watch watch = Watch::None;
        Sound sound = Sound::None;
        bool stream_stats = false;
        bool stop_sharing = false;

        friend bool operator==(const TileControls&, const TileControls&) = default;
    };

    [[nodiscard]] std::optional<TileControls> tile_controls(TileKind kind, const ParticipantView& row);

} // namespace driscord::call
