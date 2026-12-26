#pragma once

#include "api/spaces/scene/scene.hpp"
#include <map>

namespace driscord::spaces {
    // Keep an editable fringe without creating a visual item for every gap on sparse floors.
    [[nodiscard]] bool show_ground_cell(const Scene& scene, Cell cell, bool show_inactive);

    // Separate the projected terrain and monitors before fading adjacent floors.
    [[nodiscard]] std::map<int, double> floor_offsets(const Scene& scene, Facing camera, bool show_inactive);
} // namespace driscord::spaces
