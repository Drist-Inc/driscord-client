#include "activities/cef/CefActivityGpuPool.h"

#include <QTest>

#include <algorithm>
#include <vector>

namespace {
    struct Storage {
        bool ready() const { return completed; }
        QSize size;
        bool completed = true;
    };
} // namespace

class TestCefGpuPool final : public QObject {
    Q_OBJECT
private slots:
    void alternatingSizesKeepTheirSpareWithinTheIdleBudget() {
        CefActivityGpuPool<Storage> pool;
        const QSize large(3840, 2160);
        const QSize small(1920, 1080);
        auto* slot = pool.available(large);
        *slot = std::make_shared<Storage>();
        (*slot)->size = large;
        auto largeFrame = *slot;
        slot = pool.available(small);
        *slot = std::make_shared<Storage>();
        (*slot)->size = small;
        auto smallFrame = *slot;
        const auto* largeBacking = largeFrame.get();
        const auto* smallBacking = smallFrame.get();
        largeFrame.reset();
        smallFrame.reset();
        QCOMPARE(pool.available(small)->get(), smallBacking);
        QCOMPARE(pool.available(large)->get(), largeBacking);
    }

    void idleTrimWaitsForGpuAndReleasesUnusedBacking() {
        CefActivityGpuPool<Storage> pool;
        const QSize size(3840, 2160);
        auto* slot = pool.available(size);
        *slot = std::make_shared<Storage>();
        (*slot)->size = size;
        auto frame = *slot;
        std::weak_ptr<Storage> weak = frame;
        QVERIFY(pool.trim(0));
        QVERIFY(!weak.expired());
        frame->completed = false;
        auto* storage = frame.get();
        frame.reset();
        QVERIFY(pool.trim(0));
        QVERIFY(!weak.expired());
        storage->completed = true;
        QVERIFY(!pool.trim(0));
        QVERIFY(weak.expired());
    }

    void oversizedIdleCacheKeepsOnlyOneSpareOfTheCurrentSize() {
        CefActivityGpuPool<Storage> pool;
        const QSize size(7680, 4320);
        std::vector<std::shared_ptr<Storage>> frames;
        std::vector<std::weak_ptr<Storage>> backing;
        for (int index = 0; index < 3; ++index) {
            auto* slot = pool.available(size);
            *slot = std::make_shared<Storage>();
            (*slot)->size = size;
            frames.push_back(*slot);
            backing.push_back(*slot);
        }
        frames.clear();
        pool.trim();
        QCOMPARE(std::count_if(backing.begin(), backing.end(), [](const auto& ref) { return !ref.expired(); }), 1);
        pool.available(QSize(640, 360));
        QVERIFY(std::all_of(backing.begin(), backing.end(), [](const auto& ref) { return ref.expired(); }));
    }

    void browserCountGrowsAndShrinksThePoolWithoutDroppingLeases() {
        CefActivityGpuPool<Storage> pool;
        const QSize size(640, 360);
        std::vector<std::shared_ptr<Storage>> frames;
        for (std::size_t index = 0; index < pool.capacity * 2; ++index) {
            auto* slot = pool.available(size, pool.capacity * 2);
            QVERIFY(slot);
            *slot = std::make_shared<Storage>();
            (*slot)->size = size;
            frames.push_back(*slot);
        }
        QVERIFY(!pool.available(size, pool.capacity));
        frames.erase(frames.begin(), frames.begin() + pool.capacity);
        QVERIFY(!pool.available(size, pool.capacity));
        const auto* released = frames.front().get();
        frames.front().reset();
        auto* slot = pool.available(size, pool.capacity);
        QVERIFY(slot);
        QCOMPARE(slot->get(), released);
    }

    void heldFramesAndPendingGpuReadsAreNeverReused() {
        CefActivityGpuPool<Storage> pool;
        const QSize size(1920, 1080);
        std::vector<std::shared_ptr<Storage>> frames;
        for (std::size_t index = 0; index < pool.capacity; ++index) {
            auto* slot = pool.available(size);
            QVERIFY(slot);
            *slot = std::make_shared<Storage>();
            (*slot)->size = size;
            frames.push_back(*slot);
        }
        QVERIFY(!pool.available(size));
        QVERIFY(!pool.available(QSize(1280, 720)));
        auto imported = frames.front();
        frames.front().reset();
        QVERIFY(!pool.available(size));
        auto* storage = imported.get();
        storage->completed = false;
        imported.reset();
        QVERIFY(!pool.available(size));
        storage->completed = true;
        auto* reused = pool.available(size);
        QVERIFY(reused);
        QCOMPARE(reused->get(), storage);
    }

    void matchingSizeIsPreferredAndOldFramesSurviveResize() {
        CefActivityGpuPool<Storage> pool;
        const QSize large(1920, 1080);
        const QSize small(320, 180);
        auto* first = pool.available(large);
        *first = std::make_shared<Storage>();
        (*first)->size = large;
        auto held = *first;
        auto* second = pool.available(small);
        QVERIFY(second != first);
        *second = std::make_shared<Storage>();
        (*second)->size = small;
        held.reset();
        QCOMPARE(pool.available(small), second);
        QCOMPARE(pool.available(large), first);
        held = *first;
        *second = std::make_shared<Storage>();
        (*second)->size = QSize(640, 360);
        QCOMPARE(held->size, large);
    }
};

QTEST_GUILESS_MAIN(TestCefGpuPool)
#include "test_cef_gpu_pool.moc"
