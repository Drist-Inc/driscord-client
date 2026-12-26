#pragma once

#include "call/enums.hpp"
#include <cstdint>
#include <string>

namespace driscord::call {
    struct TileViewport {
        uint64_t id;
        TileKind kind;
        std::string key;
        int width;
        int height;
    };
} // namespace driscord::call
