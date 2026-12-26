#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace test_util {

    constexpr auto kDefaultTimeout = std::chrono::seconds(10);

    constexpr auto kDisconnectNoticeTimeout = std::chrono::seconds(15);

    template<typename Pred>
    bool wait_until(Pred&& pred,
                    std::chrono::milliseconds timeout = kDefaultTimeout,
                    std::chrono::milliseconds poll = std::chrono::milliseconds(20)) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!pred()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return pred();
            }
            std::this_thread::sleep_for(poll);
        }
        return true;
    }

    template<typename T>
    class EventCollector {
    public:
        void push(T value) {
            std::scoped_lock lk(m_);
            items_.push_back(std::move(value));
            cv_.notify_all();
        }

        bool wait_for_count(size_t n, std::chrono::milliseconds timeout = kDefaultTimeout) {
            std::unique_lock lk(m_);
            return cv_.wait_for(lk, timeout, [&] { return items_.size() >= n; });
        }

        std::vector<T> snapshot() const {
            std::scoped_lock lk(m_);
            return items_;
        }

    private:
        mutable std::mutex m_;
        std::condition_variable cv_;
        std::vector<T> items_;
    };

} // namespace test_util
