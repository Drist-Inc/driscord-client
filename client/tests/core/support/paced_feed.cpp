#include "paced_feed.hpp"

#include <utility>

namespace test_util {

    PacedFeed::PacedFeed(std::chrono::nanoseconds period, std::function<void(size_t)> tick)
        : thread_([this, period, tick = std::move(tick)] {
            auto next = std::chrono::steady_clock::now();
            for (size_t index = 0; !stop_.load(std::memory_order_acquire); ++index) {
                std::this_thread::sleep_until(next);
                if (stop_.load(std::memory_order_acquire)) {
                    break;
                }
                const auto lag = std::chrono::steady_clock::now() - next;
                if (lag > period) {
                    ++late_;
                }
                if (lag > std::chrono::seconds(1)) {
                    next += lag;
                }
                tick(index);
                ++ticks_;
                next += period;
            }
        }) {}

    PacedFeed::~PacedFeed() { stop(); }

    void PacedFeed::stop() {
        stop_.store(true, std::memory_order_release);
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    size_t PacedFeed::ticks() const { return ticks_; }

    size_t PacedFeed::late() const { return late_; }

} // namespace test_util
