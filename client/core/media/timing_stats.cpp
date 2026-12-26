#include "media/timing_stats.hpp"

#include <algorithm>
#include <cmath>

namespace driscord::media {
    void TimingStats::add(utils::MetricsClock::duration duration) {
        const double ms = std::max(0.0, std::chrono::duration<double, std::milli>(duration).count());
        utils::MillisecondSamples::add(ms);
        ++bins[static_cast<size_t>(std::min(255.0, std::floor(ms * 4)))];
    }

    double TimingStats::percentile(double percent) const {
        if (!count)
            return 0;
        const auto rank = std::max(
            uint64_t{1},
            static_cast<uint64_t>(std::ceil(static_cast<double>(count) * std::clamp(percent, 0.0, 100.0) / 100)));
        uint64_t cumulative = 0;
        for (size_t i = 0; i < bins.size(); ++i) {
            cumulative += bins[i];
            if (cumulative >= rank)
                return i == bins.size() - 1 ? max : std::min(max, static_cast<double>(i + 1) / 4);
        }
        return max;
    }
} // namespace driscord::media
