#pragma once

#include "utils/metrics.hpp"

#include <array>
#include <cstdint>

namespace driscord::media {
    struct TimingStats : utils::MillisecondSamples {
        std::array<uint64_t, 256> bins{};

        void add(utils::MetricsClock::duration duration);
        [[nodiscard]] double percentile(double percent) const;
    };
} // namespace driscord::media
