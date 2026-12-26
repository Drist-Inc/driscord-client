#pragma once

#include <cstdint>
#include <functional>
#include <string_view>

namespace driscord::spaces::render {
    // The adapter retains the pixel storage for the lifetime of the sampler.
    // Pixels are straight-alpha 0xAARRGGBB, including packed catalogue depth.
    struct Pixels {
        int width = 0, height = 0;
        std::function<std::uint32_t(int, int)> sample;
        std::uint32_t pixel(int x, int y) const {
            return x >= 0 && y >= 0 && x < width && y < height && sample ? sample(x, y) : 0;
        }
    };
    using ImageSource = std::function<Pixels(std::string_view)>;
} // namespace driscord::spaces::render
