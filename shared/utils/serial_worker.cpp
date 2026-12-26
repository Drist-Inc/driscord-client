#include "utils/serial_worker.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <utility>

namespace utils {

    struct SerialWorker::State {
        enum class Stage
        {
            Running,
            Stopping
        };
        struct Job {
            std::size_t bytes;
            std::function<void()> task;
        };
        State(std::size_t jobs, std::size_t bytes)
            : max_jobs(jobs)
            , max_bytes(bytes) {}

        const std::size_t max_jobs;
        const std::size_t max_bytes;
        std::mutex mutex;
        std::condition_variable ready;
        std::deque<Job> queue;
        std::size_t jobs = 0;
        std::size_t bytes = 0;
        Stage stage = Stage::Running;
    };

    SerialWorker::SerialWorker(std::size_t max_jobs, std::size_t max_bytes)
        : state_(std::make_shared<State>(max_jobs, max_bytes)) {}

    SerialWorker::~SerialWorker() { stop(); }

    bool SerialWorker::post(std::size_t bytes, std::function<void()> task) {
        {
            std::scoped_lock lock(state_->mutex);
            if (state_->stage == State::Stage::Stopping || state_->jobs >= state_->max_jobs ||
                bytes > state_->max_bytes - state_->bytes)
                return false;
            if (!thread_.joinable())
                thread_ = std::thread([state = state_] { run(state); });
            state_->queue.push_back({bytes, std::move(task)});
            ++state_->jobs;
            state_->bytes += bytes;
        }
        state_->ready.notify_one();
        return true;
    }

    void SerialWorker::stop() {
        {
            std::scoped_lock lock(state_->mutex);
            state_->stage = State::Stage::Stopping;
            // The running thread owns State. Queued captures, potentially large
            // response bodies, are discarded there rather than on the UI thread.
            if (thread_.joinable())
                thread_.detach();
        }
        state_->ready.notify_one();
    }

    void SerialWorker::run(const std::shared_ptr<State>& state) {
        for (;;) {
            State::Job job;
            {
                std::unique_lock lock(state->mutex);
                state->ready.wait(lock,
                                  [&state] { return state->stage == State::Stage::Stopping || !state->queue.empty(); });
                if (state->stage == State::Stage::Stopping) {
                    auto discarded = std::move(state->queue);
                    state->jobs = 0;
                    state->bytes = 0;
                    lock.unlock();
                    discarded.clear();
                    return;
                }
                job = std::move(state->queue.front());
                state->queue.pop_front();
            }
            job.task();
            {
                std::scoped_lock lock(state->mutex);
                --state->jobs;
                state->bytes -= job.bytes;
            }
        }
    }

} // namespace utils
