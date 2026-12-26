#pragma once

#include "api/gen/operations.hpp"

namespace test_support {
    struct SpaceLayout {
        std::int64_t revision = 0;
        handlers::SpaceDocument document;
    };
} // namespace test_support
