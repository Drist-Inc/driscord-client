#include "utils/delayed_worker.hpp"

namespace utils {

    WorkerInbox::WorkerInbox(DelayedWorker& worker)
        : worker_(&worker) {}

    void WorkerInbox::post(std::function<void()> task) {
        std::scoped_lock lock(mutex_);
        if (worker_) {
            worker_->schedule(std::move(task));
        }
    }

    void WorkerInbox::close() {
        std::scoped_lock lock(mutex_);
        worker_ = nullptr;
    }

    DelayedWorker::~DelayedWorker() { stop(); }

    bool DelayedWorker::schedule(std::function<void()> task) noexcept {
        return schedule_after(Clock::duration::zero(), std::move(task));
    }

    bool DelayedWorker::schedule_after(Clock::duration delay, std::function<void()> task) noexcept {
        try {
            std::scoped_lock lock(mutex_);
            if (stopping_) {
                return false;
            }
            queue_.emplace(Clock::now() + delay, std::move(task));
            if (!worker_.joinable()) {
                worker_ = std::thread([this] { run(); });
            }
        } catch (const std::exception& error) {
            LOG_ERROR() << "Unable to schedule a task: " << error.what();
            return false;
        }
        ready_.notify_one();
        return true;
    }

    bool DelayedWorker::run_and_wait(std::function<void()> task) noexcept {
        if (on_worker_thread()) {
            assert(false && "DelayedWorker::run_and_wait() on its own thread");
            return false;
        }
        auto done = std::make_shared<std::promise<void>>();
        auto finished = done->get_future();
        if (!schedule([task = std::move(task), done = std::move(done)] {
                task();
                done->set_value();
            })) {
            return false;
        }
        try {
            finished.get();
            return true;
        } catch (const std::future_error&) {
            return false;
        }
    }

    void DelayedWorker::stop() noexcept {
        decltype(queue_) dropped;
        {
            std::scoped_lock lock(mutex_);
            stopping_ = true;
            dropped.swap(queue_);
        }
        ready_.notify_all();
        if (worker_.joinable()) {
            worker_.join();
            worker_id_ = std::thread::id{};
        }
    }

    bool DelayedWorker::on_worker_thread() const noexcept { return worker_id_.load() == std::this_thread::get_id(); }

    void DelayedWorker::run() {
        worker_id_ = std::this_thread::get_id();
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock lock(mutex_);
                for (;;) {
                    if (stopping_) {
                        return;
                    }
                    if (queue_.empty()) {
                        ready_.wait(lock);
                        continue;
                    }
                    const auto due = queue_.begin()->first;
                    if (Clock::now() >= due) {
                        break;
                    }
                    ready_.wait_until(lock, due);
                }
                task = std::move(queue_.begin()->second);
                queue_.erase(queue_.begin());
            }
            task();
        }
    }

    struct DeadlineWorker::Thread {
        std::mutex mutex;
        std::condition_variable ready;
        std::function<void()> task;
        bool stopping = false;
    };

    DeadlineWorker::~DeadlineWorker() {
        std::scoped_lock lock(mutex_);
        if (!thread_) {
            return;
        }
        {
            std::scoped_lock thread_lock(thread_->mutex);
            thread_->stopping = true;
        }
        thread_->ready.notify_one();
        handle_.join();
    }

    bool DeadlineWorker::post(std::function<void()> task) {
        std::scoped_lock lock(mutex_);
        try {
            if (!thread_) {
                thread_ = std::make_shared<Thread>();
                handle_ = std::thread([thread = thread_] {
                    std::unique_lock lock(thread->mutex);
                    while (true) {
                        thread->ready.wait(lock, [&thread] { return thread->task || thread->stopping; });
                        if (!thread->task) {
                            return;
                        }
                        auto task = std::move(thread->task);
                        thread->task = nullptr;
                        lock.unlock();
                        task();
                        lock.lock();
                        if (thread->stopping) {
                            return;
                        }
                    }
                });
            }
        } catch (const std::exception& error) {
            thread_.reset();
            LOG_ERROR() << "Unable to start a deadline worker thread: " << error.what();
            return false;
        }
        {
            std::scoped_lock thread_lock(thread_->mutex);
            thread_->task = std::move(task);
        }
        thread_->ready.notify_one();
        return true;
    }

    void DeadlineWorker::abandon() {
        std::scoped_lock lock(mutex_);
        if (!thread_) {
            return;
        }
        {
            std::scoped_lock thread_lock(thread_->mutex);
            thread_->stopping = true;
        }
        handle_.detach();
        thread_.reset();
    }

} // namespace utils
