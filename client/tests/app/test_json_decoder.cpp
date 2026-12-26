#include "api/JsonDecoder.h"
#include "config.hpp"

#include <QCoreApplication>
#include <QTest>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <vector>

namespace {
    struct Gate {
        std::promise<void> promise;
        std::shared_future<void> future = promise.get_future().share();
        ~Gate() { release(); }
        void release() {
            if (!released.exchange(true))
                promise.set_value();
        }
        std::atomic_bool released = false;
    };
} // namespace

class TestJsonDecoder : public QObject {
    Q_OBJECT

private slots:
    void parsesOffTheOwnerThreadWithoutBlockingTimersAndDeliversInOrder() {
        JsonDecoder decoder(*this);
        const auto owner = std::this_thread::get_id();
        Gate gate;
        auto started = std::make_shared<std::atomic_bool>(false);
        auto workerThread = std::make_shared<std::atomic_bool>(false);
        auto delivered = std::make_shared<std::vector<int>>();
        QVERIFY(decoder.submit(10, [started, workerThread, delivered, owner, future = gate.future] {
            *workerThread = std::this_thread::get_id() != owner;
            *started = true;
            future.wait_for(std::chrono::seconds(2));
            return [delivered, owner] {
                QCOMPARE(std::this_thread::get_id(), owner);
                delivered->push_back(1);
            };
        }));
        QVERIFY(decoder.submit(10, [delivered, owner] {
            return [delivered, owner] {
                QCOMPARE(std::this_thread::get_id(), owner);
                delivered->push_back(2);
            };
        }));
        auto timer = std::make_shared<std::atomic_bool>(false);
        QTimer::singleShot(0, this, [timer] { *timer = true; });
        QTRY_VERIFY(started->load());
        QTRY_VERIFY(timer->load());
        QVERIFY(workerThread->load());
        QVERIFY(delivered->empty());
        gate.release();
        QTRY_COMPARE(*delivered, std::vector<int>({1, 2}));
    }

    void cancelsQueuedWorkAndCompletedDeliveryFromAnOldGeneration() {
        JsonDecoder decoder(*this);
        Gate gate;
        auto started = std::make_shared<std::atomic_bool>(false);
        auto queuedRan = std::make_shared<std::atomic_bool>(false);
        auto delivered = std::make_shared<int>(0);
        QVERIFY(decoder.submit(1, [started, delivered, future = gate.future] {
            *started = true;
            future.wait_for(std::chrono::seconds(2));
            return [delivered] { ++*delivered; };
        }));
        QVERIFY(decoder.submit(1, [queuedRan, delivered] {
            *queuedRan = true;
            return [delivered] { ++*delivered; };
        }));
        QTRY_VERIFY(started->load());
        decoder.cancel();
        gate.release();
        QVERIFY(decoder.submit(1, [delivered] { return [delivered] { *delivered += 10; }; }));
        QTRY_COMPARE(*delivered, 10);
        QVERIFY(!queuedRan->load());
    }

    void rejectsWorkBeyondThePendingByteLimit() {
        JsonDecoder decoder(*this);
        Gate gate;
        auto started = std::make_shared<std::atomic_bool>(false);
        QVERIFY(decoder.submit(driscord::client_config::kDecodeQueueBytes, [started, future = gate.future] {
            *started = true;
            future.wait_for(std::chrono::seconds(2));
            return [] {};
        }));
        QTRY_VERIFY(started->load());
        QVERIFY(!decoder.submit(1, [] { return [] {}; }));
        gate.release();
    }

    void destructionDoesNotWaitForAnActiveParseAndNeverDeliversToItsDestroyedOwner() {
        auto owner = std::make_unique<QObject>();
        auto decoder = std::make_unique<JsonDecoder>(*owner);
        Gate gate;
        auto started = std::make_shared<std::atomic_bool>(false);
        auto queuedRan = std::make_shared<std::atomic_bool>(false);
        auto delivered = std::make_shared<std::atomic_int>(0);
        auto completed = std::make_shared<std::promise<void>>();
        auto finished = completed->get_future();
        QVERIFY(decoder->submit(1, [started, delivered, completed, future = gate.future] {
            *started = true;
            future.wait_for(std::chrono::seconds(2));
            completed->set_value();
            return [delivered] { ++*delivered; };
        }));
        QVERIFY(decoder->submit(1, [queuedRan] {
            *queuedRan = true;
            return [] {};
        }));
        QTRY_VERIFY(started->load());
        const auto began = std::chrono::steady_clock::now();
        decoder.reset();
        owner.reset();
        const auto elapsed = std::chrono::steady_clock::now() - began;
        gate.release();
        QVERIFY2(elapsed < std::chrono::milliseconds(250), "Destruction waited for the active parse");
        QTRY_VERIFY(finished.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
        QCoreApplication::processEvents();
        QCOMPARE(delivered->load(), 0);
        QVERIFY(!queuedRan->load());
    }

    void destructionDiscardsPendingDeliveryAndWork() {
        auto delivered = std::make_shared<int>(0);
        auto decoder = std::make_unique<JsonDecoder>(*this);
        auto completed = std::make_shared<std::atomic_bool>(false);
        QVERIFY(decoder->submit(1, [delivered, completed] {
            *completed = true;
            return [delivered] { ++*delivered; };
        }));
        // Avoid processing the event queue until after destruction.
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!completed->load() && std::chrono::steady_clock::now() < until) std::this_thread::yield();
        decoder.reset();
        QCoreApplication::processEvents();
        QCOMPARE(*delivered, 0);
    }
};

QTEST_GUILESS_MAIN(TestJsonDecoder)
#include "test_json_decoder.moc"
