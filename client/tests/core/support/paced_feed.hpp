#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <thread>

namespace test_util {

    class PacedFeed {
    public:
        PacedFeed(std::chrono::nanoseconds period, std::function<void(size_t)> tick);
        ~PacedFeed();

        PacedFeed(const PacedFeed&) = delete;
        PacedFeed& operator=(const PacedFeed&) = delete;

        void stop();
        [[nodiscard]] size_t ticks() const;
        [[nodiscard]] size_t late() const;

    private:
        std::atomic<bool> stop_{false};
        std::atomic<size_t> ticks_{0};
        std::atomic<size_t> late_{0};
        std::thread thread_;
    };

} // namespace test_util
