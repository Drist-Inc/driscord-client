#include "data/AttachmentCache.h"
#include <QDateTime>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

class TestAttachmentCache final : public QObject {
    Q_OBJECT
    static bool oldFile(const QString& path) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write("1234567890") == 10 && file.flush() &&
               file.setFileTime(QDateTime::currentDateTime().addDays(-2), QFileDevice::FileModificationTime);
    }

private slots:
    void trimCoalescesAndProtectsCurrentFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AttachmentCache cache(dir.path(), 5, {}, {});
        const auto first = dir.filePath("1");
        const auto second = dir.filePath("2");
        QVERIFY(oldFile(first));
        auto* pool = QThreadPool::globalInstance();
        cache.trim();
        QVERIFY(pool->waitForDone(5000));
        QVERIFY(!QFileInfo::exists(first));

        // The worker has returned, but the owner has not processed its result yet.
        QVERIFY(oldFile(second));
        cache.trim();
        cache.trim();
        QVERIFY(pool->waitForDone(5000));
        QVERIFY(QFileInfo::exists(second));
        QTRY_VERIFY(!QFileInfo::exists(second));
        QVERIFY(pool->waitForDone(5000));
        QCoreApplication::processEvents();

        QVERIFY(oldFile(first));
        cache.handOut(first.toStdString());
        QVERIFY(pool->waitForDone(5000));
        QVERIFY(oldFile(first));
        cache.trim();
        QVERIFY(pool->waitForDone(5000));
        QCoreApplication::processEvents();
        QVERIFY(QFileInfo::exists(first));
        cache.forgetShown();
        cache.trim();
        QTRY_VERIFY(!QFileInfo::exists(first));
        QVERIFY(pool->waitForDone(5000));
    }

    void trimsOldestFirstAndKeepsRecentFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AttachmentCache cache(dir.path(), 30, {}, {});
        const auto old = dir.filePath("1");
        const auto older = dir.filePath("2");
        const auto fresh = dir.filePath("3");
        QVERIFY(oldFile(old));
        QVERIFY(oldFile(older));
        QFile backdated(older);
        QVERIFY(backdated.open(QIODevice::ReadWrite));
        QVERIFY(backdated.setFileTime(QDateTime::currentDateTime().addDays(-3), QFileDevice::FileModificationTime));
        backdated.close();
        QFile recent(fresh);
        QVERIFY(recent.open(QIODevice::WriteOnly));
        QCOMPARE(recent.write("123456789012"), 12);
        recent.close();

        auto* pool = QThreadPool::globalInstance();
        cache.trim();
        QVERIFY(pool->waitForDone(5000));
        QVERIFY(!QFileInfo::exists(older));
        QVERIFY(QFileInfo::exists(old));
        QVERIFY(QFileInfo::exists(fresh));
        QCoreApplication::processEvents();

        // Even when the newest file alone exceeds the quota, leave it alone.
        QVERIFY(recent.open(QIODevice::Append));
        QCOMPARE(recent.write(QByteArray(32, 'x')), 32);
        recent.close();
        cache.trim();
        QVERIFY(pool->waitForDone(5000));
        QVERIFY(!QFileInfo::exists(old));
        QVERIFY(QFileInfo::exists(fresh));
    }
};
QTEST_GUILESS_MAIN(TestAttachmentCache)
#include "test_attachment_cache.moc"
