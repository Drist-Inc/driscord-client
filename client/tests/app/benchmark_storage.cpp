#include "data/AttachmentCache.h"
#include "storage/EncryptedCache.h"
#include "support/bench_harness.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>

#include <cstdlib>
#include <string_view>
#include <vector>

DRISCORD_BENCH_INSTALL_MALLOC_HOOKS()

namespace {
    using driscord_bench::print;
    using driscord_bench::run;
    using Kind = EncryptedCache::Kind;
    using Status = EncryptedCache::Status;

    constexpr std::string_view kSuite = "storage";

    Status syncWrite(EncryptedCache& cache, Kind kind, const QString& id, const QByteArray& bytes) {
        QEventLoop loop;
        Status result = Status::IoError;
        cache.write(kind, id, bytes, &loop, [&](Status status) {
            result = status;
            loop.quit();
        });
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        return result;
    }

    EncryptedCache::ReadResult syncRead(EncryptedCache& cache, Kind kind, const QString& id) {
        QEventLoop loop;
        EncryptedCache::ReadResult result{Status::IoError, {}};
        cache.read(kind, id, &loop, [&](EncryptedCache::ReadResult value) {
            result = std::move(value);
            loop.quit();
        });
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        return result;
    }

    void benchEncryptedCache(int rounds) {
        QTemporaryDir dir;
        EncryptedCache cache(dir.path());
        const auto ns = EncryptedCache::accountNamespace(QStringLiteral("https://api.example.test"),
                                                         QStringLiteral("bench"),
                                                         QStringLiteral("user1"));
        cache.activate(ns, QByteArray(32, 'k'));

        const QByteArray payload(16384, 'A'); // 16 KiB typical avatar/metadata entry
        constexpr int kPopulated = 500;
        for (int i = 0; i < kPopulated; ++i) {
            syncWrite(cache, Kind::Avatar, QStringLiteral("avatar_%1").arg(i), payload);
        }

        // Batch of 50 sequential reads (hits) with 500 files already in cache
        print(kSuite, "encrypted_cache.read_50_hits_in_500", run(1, 3, rounds, [&](int iter) {
                  for (int i = 0; i < 50; ++i) {
                      const int idx = (iter * 50 + i) % kPopulated;
                      (void) syncRead(cache, Kind::Avatar, QStringLiteral("avatar_%1").arg(idx));
                  }
              }));

        // Batch of 50 sequential reads (misses) with 500 files already in cache
        print(kSuite, "encrypted_cache.read_50_misses_in_500", run(1, 3, rounds, [&](int iter) {
                  for (int i = 0; i < 50; ++i) {
                      (void) syncRead(cache, Kind::Avatar, QStringLiteral("missing_%1_%2").arg(iter).arg(i));
                  }
              }));

        // Batch of 25 sequential writes with 500 files already in cache
        print(kSuite, "encrypted_cache.write_25_in_500", run(1, 3, rounds, [&](int iter) {
                  for (int i = 0; i < 25; ++i) {
                      const int idx = (iter * 25 + i) % kPopulated;
                      (void) syncWrite(cache, Kind::Avatar, QStringLiteral("avatar_%1").arg(idx), payload);
                  }
              }));
    }

    void benchAttachmentCache(int rounds) {
        QTemporaryDir dir;
        constexpr int kFiles = 500;
        const QByteArray data(8192, 'B');
        for (int i = 0; i < kFiles; ++i) {
            QFile f(dir.filePath(QStringLiteral("att_%1.bin").arg(i)));
            if (f.open(QIODevice::WriteOnly)) {
                f.write(data);
                f.close();
            }
        }
        // Limit above current size (~4 MB vs 64 MB limit): tests under-quota scan path.
        AttachmentCache underQuota(dir.path(), 64LL * 1024 * 1024, {}, {});
        print(kSuite, "attachment_cache.trim_under_quota_500", run(2, 10, rounds, [&](int) {
                  underQuota.trim();
                  QThreadPool::globalInstance()->waitForDone();
                  QCoreApplication::processEvents();
              }));
    }
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 5;

    benchEncryptedCache(rounds);
    benchAttachmentCache(rounds);
    return 0;
}
