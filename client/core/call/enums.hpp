#pragma once

namespace driscord::call {

    enum class TileKind
    {
        Participant,
        Stream,
    };

    enum class WatchChange
    {
        Switch,
        Add,
        Leave,
        Pin,   // Retain an already watched broadcast across ordinary stream switches.
        Unpin, // Release retention without stopping playback.
    };

} // namespace driscord::call
