#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <thread>

namespace utils {

    // A single FIFO worker with a limit covering both queued and running work.
    // Stop revokes queued jobs without waiting for the current value-only job.
    class SerialWorker final {
    public:
        SerialWorker(std::size_t max_jobs, std::size_t max_bytes);
        ~SerialWorker();
        SerialWorker(const SerialWorker&) = delete;
        SerialWorker& operator=(const SerialWorker&) = delete;

        bool post(std::size_t bytes, std::function<void()> task);
        void stop();

    private:
        struct State;
        static void run(const std::shared_ptr<State>& state);

        const std::shared_ptr<State> state_;
        std::thread thread_;
    };

} // namespace utils
