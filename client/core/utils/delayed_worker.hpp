#pragma once

#include "log.hpp"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <expected>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>

namespace utils {

    class DelayedWorker final {
    public:
        using Clock = std::chrono::steady_clock;

        DelayedWorker() = default;
        ~DelayedWorker();

        DelayedWorker(const DelayedWorker&) = delete;
        DelayedWorker& operator=(const DelayedWorker&) = delete;

        bool schedule(std::function<void()> task) noexcept;

        bool schedule_after(Clock::duration delay, std::function<void()> task) noexcept;

        bool run_and_wait(std::function<void()> task) noexcept;

        void stop() noexcept;

        [[nodiscard]] bool on_worker_thread() const noexcept;

    private:
        void run();

        mutable std::mutex mutex_;
        std::condition_variable ready_;
        std::multimap<Clock::time_point, std::function<void()>> queue_;
        std::thread worker_;
        std::atomic<std::thread::id> worker_id_{};
        bool stopping_ = false;
    };

    class WorkerInbox final {
    public:
        explicit WorkerInbox(DelayedWorker& worker);
        void post(std::function<void()> task);
        void close();

    private:
        std::mutex mutex_;
        DelayedWorker* worker_;
    };

    struct Timeout {};

    class DeadlineWorker final {
    public:
        using Clock = std::chrono::steady_clock;

        DeadlineWorker() = default;
        ~DeadlineWorker();

        DeadlineWorker(const DeadlineWorker&) = delete;
        DeadlineWorker& operator=(const DeadlineWorker&) = delete;

        template<typename Function>
        [[nodiscard]] auto run(Clock::duration deadline, Function function)
            -> std::expected<std::invoke_result_t<Function&>, Timeout> {
            using Result = std::invoke_result_t<Function&>;
            struct Call {
                std::mutex mutex;
                std::condition_variable done;
                std::optional<Result> result;
            };
            auto call = std::make_shared<Call>();
            const bool posted = post([call, function = std::optional<Function>(std::move(function))]() mutable {
                Result result = (*function)();
                // Release operation guards before callers can observe completion.
                function.reset();
                {
                    std::scoped_lock lock(call->mutex);
                    call->result.emplace(std::move(result));
                }
                call->done.notify_one();
            });
            if (!posted) {
                return std::unexpected(Timeout{});
            }
            std::unique_lock lock(call->mutex);
            if (!call->done.wait_for(lock, deadline, [&call] { return call->result.has_value(); })) {
                lock.unlock();
                abandon();
                return std::unexpected(Timeout{});
            }
            return std::move(*call->result);
        }

    private:
        struct Thread;

        bool post(std::function<void()> task);
        void abandon();

        std::mutex mutex_;
        std::shared_ptr<Thread> thread_;
        std::thread handle_;
    };

    template<typename Function, typename... Args>
    void notify(const Function& function, Args&&... args) {
        if (function)
            function(std::forward<Args>(args)...);
    }

} // namespace utils
