#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ratio>

namespace utils {
    using MetricsClock = std::chrono::steady_clock;

    template<typename Value>
    struct Samples {
        uint64_t count = 0;
        Value total = 0;
        Value max = 0;

        void add(Value value) {
            ++count;
            total += value;
            max = std::max(max, value);
        }

        [[nodiscard]] Value average() const { return count ? total / static_cast<Value>(count) : 0; }
        [[nodiscard]] double average_over(uint64_t denominator) const {
            return denominator ? static_cast<double>(total) / static_cast<double>(denominator) : 0;
        }
    };

    template<typename Unit>
    struct DurationSamples : Samples<typename Unit::rep> {
        void record(MetricsClock::duration elapsed) { this->add(std::chrono::duration_cast<Unit>(elapsed).count()); }
    };

    using MillisecondSamples = DurationSamples<std::chrono::duration<double, std::milli>>;

    template<typename Stats>
    class ScopedDuration {
    public:
        explicit ScopedDuration(Stats* stats)
            : stats_(stats)
            , started_(stats ? MetricsClock::now() : MetricsClock::time_point{}) {}

        ~ScopedDuration() { finish(); }
        ScopedDuration(const ScopedDuration&) = delete;
        ScopedDuration& operator=(const ScopedDuration&) = delete;

        void finish() {
            if (!stats_)
                return;

            stats_->record(MetricsClock::now() - started_);
            stats_ = nullptr;
        }

    private:
        Stats* stats_;
        const MetricsClock::time_point started_;
    };

    [[nodiscard]] inline double seconds(MetricsClock::duration elapsed) {
        return std::chrono::duration<double>(elapsed).count();
    }
} // namespace utils
