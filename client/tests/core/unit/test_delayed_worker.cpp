#include "utils/delayed_worker.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {

    struct DropProbe {
        std::function<void()> on_drop;
        ~DropProbe() {
            if (on_drop) {
                on_drop();
            }
        }
    };

} // namespace

TEST(DelayedWorker, ImmediateTasksRunInTheOrderScheduled) {
    utils::DelayedWorker worker;
    std::mutex mutex;
    std::vector<int> ran;
    std::promise<void> done;
    constexpr int kTasks = 200;
    for (int i = 0; i < kTasks; ++i) {
        worker.schedule([&, i] {
            std::scoped_lock lock(mutex);
            ran.push_back(i);
            if (i == kTasks - 1) {
                done.set_value();
            }
        });
    }
    ASSERT_EQ(done.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);
    std::scoped_lock lock(mutex);
    ASSERT_EQ(ran.size(), static_cast<size_t>(kTasks));
    for (int i = 0; i < kTasks; ++i) {
        EXPECT_EQ(ran[i], i);
    }
}

TEST(DelayedWorker, StopDropsQueuedTasksOutsideItsLock) {
    utils::DelayedWorker worker;
    std::atomic<bool> dropped{false};
    std::atomic<bool> rescheduled_ran{false};
    auto probe = std::make_shared<DropProbe>();
    probe->on_drop = [&] {
        worker.schedule([&] { rescheduled_ran = true; });
        dropped = true;
    };
    worker.schedule_after(std::chrono::hours(1), [probe = std::move(probe)] {});

    auto stopped = std::async(std::launch::async, [&] { worker.stop(); });
    ASSERT_EQ(stopped.wait_for(std::chrono::seconds(10)), std::future_status::ready)
        << "stop() deadlocked on a dropped task";
    EXPECT_TRUE(dropped);
    EXPECT_FALSE(rescheduled_ran);
}

TEST(DelayedWorker, StopWaitsForTheRunningTaskBeforeDroppingTheRest) {
    utils::DelayedWorker worker;
    std::promise<void> started;
    std::promise<void> release;
    auto released = release.get_future().share();
    std::atomic<bool> running_finished{false};
    std::atomic<bool> dropped_while_running{false};
    worker.schedule([&, released] {
        started.set_value();
        released.wait();
        running_finished = true;
    });
    auto probe = std::make_shared<DropProbe>();
    probe->on_drop = [&] { dropped_while_running = !running_finished; };
    worker.schedule_after(std::chrono::hours(1), [probe = std::move(probe)] {});
    ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);

    auto stopped = std::async(std::launch::async, [&] { worker.stop(); });
    EXPECT_EQ(stopped.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);
    release.set_value();
    ASSERT_EQ(stopped.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    EXPECT_TRUE(running_finished);
    EXPECT_FALSE(dropped_while_running);
}

TEST(DelayedWorker, RunAndWaitRunsAfterWhatWasScheduledBefore) {
    utils::DelayedWorker worker;
    std::vector<int> ran;
    std::thread::id scheduled_on;
    for (int i = 0; i < 50; ++i) {
        worker.schedule([&ran, &scheduled_on, i] {
            scheduled_on = std::this_thread::get_id();
            ran.push_back(i);
        });
    }
    std::thread::id waited_on;
    EXPECT_TRUE(worker.run_and_wait([&] {
        waited_on = std::this_thread::get_id();
        ran.push_back(50);
    }));
    EXPECT_EQ(waited_on, scheduled_on);
    EXPECT_NE(waited_on, std::this_thread::get_id());
    ASSERT_EQ(ran.size(), 51u);
    for (int i = 0; i <= 50; ++i) {
        EXPECT_EQ(ran[i], i);
    }
}

TEST(DelayedWorker, ScheduleReportsWhetherItQueuedTheTask) {
    utils::DelayedWorker worker;
    std::promise<void> ran;
    EXPECT_TRUE(worker.schedule([&ran] { ran.set_value(); }));
    EXPECT_TRUE(worker.schedule_after(std::chrono::hours(1), [] {}));
    ASSERT_EQ(ran.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);
    worker.stop();
    auto dropped = std::make_shared<std::atomic<bool>>(false);
    auto probe = std::make_shared<DropProbe>();
    probe->on_drop = [dropped] { *dropped = true; };
    EXPECT_FALSE(worker.schedule([probe = std::move(probe)] {}));
    EXPECT_TRUE(*dropped);
    EXPECT_FALSE(worker.schedule_after(std::chrono::milliseconds(1), [] {}));
}

TEST(DelayedWorker, RunAndWaitDoesNothingOnceStopped) {
    utils::DelayedWorker worker;
    worker.stop();
    bool ran = false;
    EXPECT_FALSE(worker.run_and_wait([&ran] { ran = true; }));
    EXPECT_FALSE(ran);
}

TEST(DelayedWorker, RunAndWaitReturnsWhenStopDropsItsTask) {
    utils::DelayedWorker worker;
    std::promise<void> started;
    std::promise<void> release;
    auto released = release.get_future().share();
    worker.schedule([&started, released] {
        started.set_value();
        released.wait();
    });
    ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);

    std::atomic<bool> ran{false};
    auto waited = std::async(std::launch::async, [&] { return worker.run_and_wait([&ran] { ran = true; }); });
    EXPECT_EQ(waited.wait_for(std::chrono::milliseconds(100)), std::future_status::timeout);
    auto stopped = std::async(std::launch::async, [&] { worker.stop(); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (worker.schedule([] {}) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    release.set_value();
    ASSERT_EQ(stopped.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    ASSERT_EQ(waited.wait_for(std::chrono::seconds(10)), std::future_status::ready)
        << "run_and_wait() outlived its dropped task";
    EXPECT_FALSE(waited.get());
    EXPECT_FALSE(ran);
}

TEST(DelayedWorker, RunAndWaitWhileStopJoinsIsRefusedAtOnce) {
    utils::DelayedWorker worker;
    std::promise<void> started;
    std::promise<void> release;
    auto released = release.get_future().share();
    worker.schedule([&started, released] {
        started.set_value();
        released.wait();
    });
    ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);

    auto stopped = std::async(std::launch::async, [&] { worker.stop(); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (worker.schedule([] {}) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::atomic<bool> ran{false};
    auto waited = std::async(std::launch::async, [&] { return worker.run_and_wait([&ran] { ran = true; }); });
    const bool at_once = waited.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    release.set_value();
    ASSERT_EQ(stopped.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    ASSERT_TRUE(at_once) << "run_and_wait() waited for the task stop() joins";
    EXPECT_FALSE(waited.get());
    EXPECT_FALSE(ran);
}

TEST(DeadlineWorker, ReturnsTheResultOnTheDriverThreadAndReusesIt) {
    utils::DeadlineWorker worker;
    const auto caller = std::this_thread::get_id();
    auto first = worker.run(std::chrono::seconds(5), [] { return std::this_thread::get_id(); });
    auto second = worker.run(std::chrono::seconds(5), [] { return std::this_thread::get_id(); });
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    EXPECT_NE(*first, caller);
    EXPECT_EQ(*first, *second);
}

TEST(DeadlineWorker, ReleasesTaskResourcesBeforeReturningTheResult) {
    utils::DeadlineWorker worker;
    auto dropping = std::make_shared<std::promise<void>>();
    auto dropped = dropping->get_future();
    std::promise<void> release;
    auto released = release.get_future().share();
    auto probe = std::make_shared<DropProbe>();
    probe->on_drop = [dropping, released] {
        dropping->set_value();
        released.wait();
    };
    auto result = std::async(std::launch::async, [&worker, probe = std::move(probe)]() mutable {
        return worker.run(std::chrono::seconds(5), [probe = std::move(probe)] { return 42; });
    });
    const auto drop_status = dropped.wait_for(std::chrono::seconds(2));
    const auto result_status = result.wait_for(std::chrono::milliseconds(100));
    release.set_value();

    ASSERT_EQ(drop_status, std::future_status::ready);
    EXPECT_EQ(result_status, std::future_status::timeout);
    ASSERT_EQ(result.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const auto completed = result.get();
    ASSERT_TRUE(completed);
    EXPECT_EQ(*completed, 42);
}

TEST(DeadlineWorker, TimedOutTasksKeepTheirResourcesUntilTheyActuallyFinish) {
    utils::DeadlineWorker worker;
    std::promise<void> release;
    auto released = release.get_future().share();
    auto dropping = std::make_shared<std::promise<void>>();
    auto dropped = dropping->get_future();
    auto probe = std::make_shared<DropProbe>();
    probe->on_drop = [dropping] { dropping->set_value(); };
    const auto result = worker.run(std::chrono::milliseconds(100), [released, probe = std::move(probe)] {
        released.wait();
        return 42;
    });
    const auto drop_status = dropped.wait_for(std::chrono::milliseconds(0));
    release.set_value();

    EXPECT_FALSE(result);
    EXPECT_EQ(drop_status, std::future_status::timeout);
    EXPECT_EQ(dropped.wait_for(std::chrono::seconds(5)), std::future_status::ready);
}

TEST(DeadlineWorker, TimesOutOnABlockedCallAndRunsLaterCallsOnAFreshThread) {
    utils::DeadlineWorker worker;
    auto release = std::make_shared<std::promise<void>>();
    auto finished = std::make_shared<std::atomic<bool>>(false);
    auto blocked_thread = std::make_shared<std::atomic<std::thread::id>>();
    const auto started = std::chrono::steady_clock::now();
    auto blocked =
        worker.run(std::chrono::milliseconds(100), [gate = release->get_future().share(), finished, blocked_thread] {
            blocked_thread->store(std::this_thread::get_id());
            gate.wait();
            finished->store(true);
            return 1;
        });
    EXPECT_FALSE(blocked);
    EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(2));
    EXPECT_FALSE(finished->load());
    auto later = worker.run(std::chrono::seconds(5), [] { return std::this_thread::get_id(); });
    ASSERT_TRUE(later);
    EXPECT_NE(*later, blocked_thread->load());
    EXPECT_FALSE(finished->load());
    release->set_value();
    for (int i = 0; i < 500 && !finished->load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(finished->load());
}

TEST(DeadlineWorker, DestroyingAnIdleWorkerJoinsItsThread) {
    auto alive = std::make_shared<int>(0);
    {
        utils::DeadlineWorker worker;
        ASSERT_TRUE(worker.run(std::chrono::seconds(5), [alive] { return *alive; }));
    }
    EXPECT_EQ(alive.use_count(), 1);
}
