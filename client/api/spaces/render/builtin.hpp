#pragma once
#include "api/spaces/render/depth.hpp"
#include "api/spaces/render/projection.hpp"

namespace driscord::spaces::render {
    // Scenes without a catalogue use fixed-size artwork and procedural monitors.
    struct BuiltinPanel {
        std::array<ScreenPoint, 4> quad;
        ScreenPoint standBase;
        bool front;
    };
    struct BuiltinSprite {
        Bounds bounds;
        std::optional<BuiltinPanel> panel;
        double layer;
        std::vector<int> rearWalls;
    };
    std::vector<BuiltinSprite> builtinSprites(const SpaceProjection&, std::span<const DrawObject>);
    DepthMask panelMask(const std::map<int, BuiltinSprite>& sprites, int wall, Bounds bounds, double layer);
} // namespace driscord::spaces::render
