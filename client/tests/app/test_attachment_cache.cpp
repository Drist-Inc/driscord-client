#include "data/AttachmentCache.h"
#include <QDateTime>
#include <QFile>
#include <QImage>
#include <QScopeGuard>
#include <QSemaphore>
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
    void posterChecksRunOffThread() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AttachmentCache cache(dir.path(), 1000000, {}, {});
        const handlers::AttachmentId id{12};
        const auto path = cache.videoPosterPath(id);
        QImage picture(32, 18, QImage::Format_RGB32);
        picture.fill(Qt::blue);
        QVERIFY(picture.save(path, "JPEG"));
        auto* pool = QThreadPool::globalInstance();
        QVERIFY(pool->waitForDone(5000));
        const int threads = pool->maxThreadCount();
        pool->setMaxThreadCount(1);
        QSemaphore gate;
        pool->start([&gate] { gate.acquire(); });
        auto release = qScopeGuard([&] {
            gate.release();
            pool->waitForDone(5000);
            pool->setMaxThreadCount(threads);
        });
        QStringList results;
        QObject first, second;
        const auto done = [&](const auto& url) { results.append(url.value()); };
        cache.checkVideoPoster(id, &first, done);
        cache.checkVideoPoster(id, &second, done);
        QVERIFY(results.isEmpty());
        QVERIFY(QFile::remove(path));
        gate.release();
        QTRY_COMPARE(results.size(), 2);
        QVERIFY(results.first().isEmpty());
        QVERIFY(results.last().isEmpty());
    }

    void duplicateViewersShareOneReadAndRetryAfterCorruption() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AttachmentCache cache(dir.path(), 1000000, {}, {});
        const handlers::AttachmentId id{42};
        const auto path = cache.videoPosterPath(id);
        QVERIFY(oldFile(path)); // Not a JPEG.
        auto* pool = QThreadPool::globalInstance();
        QObject first, second;
        QStringList results;
        const auto done = [&](const auto& url) { results.append(url.value()); };
        cache.checkVideoPoster(id, &first, done);
        QVERIFY(pool->waitForDone(5000));

        // Replace the file after the first read but before its queued reply.
        // Another read would see blue instead of the same cache miss.
        QImage picture(32, 18, QImage::Format_RGB32);
        picture.fill(Qt::blue);
        QVERIFY(picture.save(path, "JPEG"));
        cache.checkVideoPoster(id, &second, done);
        QTRY_COMPARE(results.size(), 2);
        QCOMPARE(results, QStringList({QString{}, QString{}}));
        cache.checkVideoPoster(id, &first, done);
        QTRY_COMPARE(results.size(), 3);
        QCOMPARE(QUrl(results.last()).toLocalFile(), path);
        QVERIFY(pool->waitForDone(5000));

        // A previous hit must not authorize a different file at the same path.
        cache.checkVideoPoster(id, &first, done);
        QTRY_COMPARE(results.size(), 4);
        QCOMPARE(results.last(), results.at(2));
        QFile replacement(path);
        const auto size = replacement.size();
        QVERIFY(replacement.open(QIODevice::WriteOnly));
        QCOMPARE(replacement.write(QByteArray(size, 'x')), size);
        replacement.close();
        cache.checkVideoPoster(id, &first, done);
        QTRY_COMPARE(results.size(), 5);
        QVERIFY(results.last().isEmpty());
    }

    void cancellationIsPerViewerAndStaleResultsCannotFinishANewRead() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AttachmentCache cache(dir.path(), 1000000, {}, {});
        const handlers::AttachmentId id{42};
        auto* pool = QThreadPool::globalInstance();
        QObject remaining;
        QList<std::optional<QString>> results;
        const auto done = [&](const auto& url) { results.append(url); };
        {
            QObject first;
            cache.checkVideoPoster(id, &first, done);
            cache.checkVideoPoster(id, &remaining, done);
        }
        QVERIFY(pool->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(results.size(), 1);
        QVERIFY(results.first() && results.first()->isEmpty());

        {
            QObject last;
            cache.checkVideoPoster(id, &last, done);
            QVERIFY(pool->waitForDone(5000));
        }
        QImage picture(32, 18, QImage::Format_RGB32);
        picture.fill(Qt::green);
        const auto path = cache.videoPosterPath(id);
        QVERIFY(picture.save(path, "JPEG"));
        cache.checkVideoPoster(id, &remaining, done);
        QTRY_COMPARE(results.size(), 2);
        QCOMPARE(QUrl(results.last().value()).toLocalFile(), path);

        cache.checkVideoPoster(id, &remaining, done);
        QVERIFY(pool->waitForDone(5000));
        cache.forgetShown();
        QCOMPARE(results.size(), 3);
        QVERIFY(!results.last());
        cache.checkVideoPoster(id, &remaining, done);
        cache.stop();
        QVERIFY(pool->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(results.size(), 3);
    }

    void trimBetweenPosterReadAndDeliveryDoesNotInvalidateTheUrl() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AttachmentCache cache(dir.path(), 5, {}, {});
        const handlers::AttachmentId id{42};
        const auto path = cache.videoPosterPath(id);
        QImage picture(32, 18, QImage::Format_RGB32);
        picture.fill(Qt::blue);
        QVERIFY(picture.save(path, "JPEG"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addDays(-2), QFileDevice::FileModificationTime));
        file.close();

        auto* pool = QThreadPool::globalInstance();
        QObject viewer;
        QStringList results;
        cache.checkVideoPoster(id, &viewer, [&](const auto& url) { results.append(url.value()); });
        QVERIFY(pool->waitForDone(5000));
        QVERIFY(results.isEmpty());
        cache.trim();
        QVERIFY(pool->waitForDone(5000));
        QTRY_COMPARE(results.size(), 1);
        QCOMPARE(QUrl(results.first()).toLocalFile(), path);
        QVERIFY(pool->waitForDone(5000));
        QCOMPARE(QImage(path).size(), picture.size());
    }

    void posterChecksDuringTrimWaitForTheNewContents() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AttachmentCache cache(dir.path(), 5, {}, {});
        const handlers::AttachmentId id{42};
        const auto path = cache.videoPosterPath(id);
        auto* pool = QThreadPool::globalInstance();
        cache.trim();
        QVERIFY(pool->waitForDone(5000));

        // Until trim's queued reply is processed, its snapshot still owns the file.
        QStringList results;
        QObject remaining;
        const auto done = [&](const auto& url) { results.append(url.value()); };
        {
            QObject first;
            cache.checkVideoPoster(id, &first, done);
            cache.checkVideoPoster(id, &remaining, done);
        }
        QVERIFY(pool->waitForDone(5000));
        QImage picture(32, 18, QImage::Format_RGB32);
        picture.fill(Qt::blue);
        QVERIFY(picture.save(path, "JPEG"));
        QTRY_COMPARE(results.size(), 1);
        QCOMPARE(QUrl(results.first()).toLocalFile(), path);
        QVERIFY(pool->waitForDone(5000));
    }

    void touchingEvictedFilesDoesNotRecreateThem() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AttachmentCache cache(dir.path(), 5, {}, {});
        const auto path = cache.videoPosterPath(handlers::AttachmentId{42});
        cache.handOut(path.toStdString());
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QVERIFY(!QFileInfo::exists(path));
    }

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
