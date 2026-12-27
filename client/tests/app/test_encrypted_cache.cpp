#include "storage/EncryptedCache.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <optional>

namespace {
    using Kind = EncryptedCache::Kind;
    using Status = EncryptedCache::Status;

    Status write(EncryptedCache& cache, Kind kind, const QString& id, const QByteArray& bytes) {
        QEventLoop loop;
        Status result = Status::IoError;
        cache.write(kind, id, bytes, &loop, [&](Status status) {
            result = status;
            loop.quit();
        });
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        loop.exec();
        return result;
    }

    EncryptedCache::ReadResult read(EncryptedCache& cache, Kind kind, const QString& id) {
        QEventLoop loop;
        EncryptedCache::ReadResult result{Status::IoError, {}};
        cache.read(kind, id, &loop, [&](EncryptedCache::ReadResult value) {
            result = std::move(value);
            loop.quit();
        });
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        loop.exec();
        return result;
    }

    QString
    onlyFile(const QString& root, const EncryptedCache& cache, const QString& kind = QStringLiteral("metadata")) {
        QDir directory(root + QLatin1Char('/') + cache.namespaceToken() + QLatin1Char('/') + kind);
        const auto files = directory.entryList({QStringLiteral("*.cache")}, QDir::Files);
        return files.size() == 1 ? directory.filePath(files.first()) : QString();
    }

    bool age(const QString& path, int days) {
        QFile file(path);
        return file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly) &&
               file.setFileTime(QDateTime::currentDateTimeUtc().addDays(-days), QFileDevice::FileModificationTime);
    }

    void agePair(const QString& first) {
        const auto files = QFileInfo(first).dir().entryInfoList({QStringLiteral("*.cache")}, QDir::Files);
        QCOMPARE(files.size(), 2);
        for (const auto& file : files) QVERIFY(age(file.filePath(), file.filePath() == first ? 2 : 1));
    }

    QByteArray contents(const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return file.readAll();
    }
} // namespace

class TestEncryptedCache : public QObject {
    Q_OBJECT
private slots:
    void authenticatedRoundTripAndFreshNonces() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        const auto name = EncryptedCache::accountNamespace(QStringLiteral("https://api.example.test"),
                                                           QStringLiteral("personal"),
                                                           QStringLiteral("alice"));
        QVERIFY(cache.activate(name, QByteArray(32, 'k')));
        const QByteArray bytes("Sensitive Alice directory snapshot");
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("directory"), bytes), Status::Stored);
        const auto path = onlyFile(directory.path(), cache);
        QVERIFY(!path.isEmpty());
        const auto first = contents(path);
        QVERIFY(!first.contains(bytes));
        QVERIFY(!path.contains(QStringLiteral("alice")));
        auto result = read(cache, Kind::Metadata, QStringLiteral("directory"));
        QCOMPARE(result.status, Status::Hit);
        QCOMPARE(result.bytes, bytes);

        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("directory"), bytes), Status::Stored);
        QVERIFY(contents(path) != first);
        result = read(cache, Kind::Metadata, QStringLiteral("directory"));
        QCOMPARE(result.status, Status::Hit);
        QCOMPARE(result.bytes, bytes);
    }

    void refreshingTheSameAccountKeyPreservesGenerationAndPendingReads() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        const auto name = QStringLiteral("account");
        const QByteArray key(32, 'k');
        QVERIFY(cache.activate(name, key));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("state"), "private"), Status::Stored);
        const auto generation = cache.generation();
        QSignalSpy changed(&cache, &EncryptedCache::stateChanged);
        std::optional<EncryptedCache::ReadResult> result;
        cache.read(Kind::Metadata, QStringLiteral("state"), this, [&](EncryptedCache::ReadResult value) {
            result = std::move(value);
        });
        QVERIFY(cache.activate(name, key));
        QCOMPARE(cache.generation(), generation);
        QVERIFY(changed.isEmpty());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->status, Status::Hit);
        QCOMPARE(result->bytes, QByteArray("private"));
    }

    void tamperAndWrongKeyNeverReturnPlaintext() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        const auto name = QStringLiteral("origin/profile/account");
        QVERIFY(cache.activate(name, QByteArray(32, 'a')));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("state"), "private"), Status::Stored);
        const auto path = onlyFile(directory.path(), cache);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.seek(file.size() - 1));
        const auto byte = file.read(1);
        QVERIFY(file.seek(file.size() - 1));
        QCOMPARE(file.write(QByteArray(1, byte.front() ^ 1)), 1);
        file.close();
        auto result = read(cache, Kind::Metadata, QStringLiteral("state"));
        QCOMPARE(result.status, Status::Rejected);
        QVERIFY(result.bytes.isEmpty());
        QVERIFY(!QFile::exists(path));

        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("state"), "private"), Status::Stored);
        QVERIFY(cache.activate(name, QByteArray(32, 'b')));
        result = read(cache, Kind::Metadata, QStringLiteral("state"));
        QCOMPARE(result.status, Status::Rejected);
        QVERIFY(result.bytes.isEmpty());
    }

    void namespaceIsAuthenticatedAndPartitionsOriginsAndProfiles() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        const auto first = EncryptedCache::accountNamespace(QStringLiteral("https://api.example.test"),
                                                            QStringLiteral("one"),
                                                            QStringLiteral("user"));
        const auto second = EncryptedCache::accountNamespace(QStringLiteral("https://api.example.test"),
                                                             QStringLiteral("two"),
                                                             QStringLiteral("user"));
        const auto third = EncryptedCache::accountNamespace(QStringLiteral("https://other.example.test"),
                                                            QStringLiteral("one"),
                                                            QStringLiteral("user"));
        QVERIFY(first != second && first != third);
        QVERIFY(cache.activate(first, QByteArray(32, 'k')));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("state"), "first"), Status::Stored);
        const auto stolen = contents(onlyFile(directory.path(), cache));
        QVERIFY(cache.activate(second, QByteArray(32, 'k')));
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("state")).status, Status::Miss);
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("state"), "second"), Status::Stored);
        QFile destination(onlyFile(directory.path(), cache));
        QVERIFY(destination.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(destination.write(stolen), stolen.size());
        destination.close();
        const auto result = read(cache, Kind::Metadata, QStringLiteral("state"));
        QCOMPARE(result.status, Status::Rejected);
        QVERIFY(result.bytes.isEmpty());
        QVERIFY(cache.activate(third, QByteArray(32, 'k')));
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("state")).status, Status::Miss);
    }

    void accountNamespacesUseCanonicalOrigins() {
        const auto name = [](const QString& origin) {
            return EncryptedCache::accountNamespace(origin, QStringLiteral("profile"), QStringLiteral("account"));
        };
        QCOMPARE(name(QStringLiteral("HTTPS://EXAMPLE.TEST:443/path?query#fragment")),
                 name(QStringLiteral("https://example.test")));
        QCOMPARE(name(QStringLiteral("http://EXAMPLE.TEST:80/")), name(QStringLiteral("http://example.test")));
        QVERIFY(name(QStringLiteral("https://example.test:444")) != name(QStringLiteral("https://example.test")));
        QVERIFY(name(QStringLiteral("http://example.test")) != name(QStringLiteral("https://example.test")));
        QVERIFY(name(QStringLiteral("file:///private/cache")).isEmpty());
        QVERIFY(name(QStringLiteral("https:///missing-host")).isEmpty());
    }

    void boundedReadsRejectOversizedFilesBeforeDecrypting() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("state"), "private"), Status::Stored);
        QFile file(onlyFile(directory.path(), cache));
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.resize(driscord::client_config::kMetadataSnapshotBytes + 100));
        file.close();
        const auto result = read(cache, Kind::Metadata, QStringLiteral("state"));
        QCOMPARE(result.status, Status::Rejected);
        QVERIFY(result.bytes.isEmpty());
    }

    void trimRemovesOversizedSnapshotEvenBelowAccountQuota() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("catalogue"), "old"), Status::Stored);
        const auto snapshot = onlyFile(directory.path(), cache);
        QVERIFY(QFile::resize(snapshot, driscord::client_config::kMetadataSnapshotBytes + 100));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/1"), "new"), Status::Stored);
        QVERIFY(!QFile::exists(snapshot));
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("server/1")).bytes, QByteArray("new"));
    }

    void equalAgeEvictionUsesDescendingFilename() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path(), nullptr, 500, 500);
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        const QByteArray bytes(200, 'a');
        QCOMPARE(write(cache, Kind::Avatar, QStringLiteral("one"), bytes), Status::Stored);
        QCOMPARE(write(cache, Kind::Avatar, QStringLiteral("two"), bytes), Status::Stored);
        const QDir avatars(directory.path() + QLatin1Char('/') + cache.namespaceToken() + QStringLiteral("/avatars"));
        const auto files = avatars.entryInfoList(QDir::Files, QDir::Name);
        QCOMPARE(files.size(), 2);
        for (const auto& entry : files) {
            QFile file(entry.filePath());
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::fromSecsSinceEpoch(1700000000), QFileDevice::FileModificationTime));
        }
        QCOMPARE(write(cache, Kind::Avatar, QStringLiteral("three"), bytes), Status::Stored);
        QVERIFY(QFile::exists(files.first().filePath()));
        QVERIFY(!QFile::exists(files.last().filePath()));
        QCOMPARE(read(cache, Kind::Avatar, QStringLiteral("three")).bytes, bytes);
    }

    void writeRecreatesExternallyDeletedCacheDirectory() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        EncryptedCache cache(directory.path());
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        const auto id = QStringLiteral("avatar");
        QCOMPARE(write(cache, Kind::Avatar, id, "old"), Status::Stored);
        const auto account = directory.filePath(cache.namespaceToken());
        const auto avatars = account + QStringLiteral("/avatars");
        QVERIFY(QDir(avatars).exists());
        QVERIFY(QDir(account).removeRecursively());
        QCOMPARE(write(cache, Kind::Avatar, id, "new"), Status::Stored);
        for (const auto& path : {account, avatars}) {
            QVERIFY(QFileInfo(path).isDir());
#ifdef Q_OS_UNIX
            const auto owner = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
            const auto others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                                QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
            QCOMPARE(QFile::permissions(path) & (owner | others), owner);
#endif
        }
        const auto result = read(cache, Kind::Avatar, id);
        QCOMPARE(result.status, Status::Hit);
        QCOMPARE(result.bytes, QByteArray("new"));
    }

    void avatarQuotaReconcilesExternalChangesOnThe64thWrite() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        constexpr qint64 quota = 500;
        EncryptedCache cache(directory.path(), nullptr, quota, quota);
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        const QByteArray bytes(200, 'a');
        const auto id = QStringLiteral("current");
        QCOMPARE(write(cache, Kind::Avatar, QStringLiteral("removed"), bytes), Status::Stored);
        const auto removed = onlyFile(directory.path(), cache, QStringLiteral("avatars"));
        QVERIFY(!removed.isEmpty());
        // The initial scan is followed by one tracked write before the external changes.
        QCOMPARE(write(cache, Kind::Avatar, id, bytes), Status::Stored);
        const auto avatars = QFileInfo(removed).dir();
        const auto oldest = avatars.filePath(QStringLiteral("oldest.cache"));
        const auto recent = avatars.filePath(QStringLiteral("recent.cache"));
        QVERIFY(QFile::copy(removed, oldest));
        QVERIFY(QFile::copy(removed, recent));
        QVERIFY(QFile::remove(removed));
        QVERIFY(age(oldest, 2));
        QVERIFY(age(recent, 1));

        for (int i = 1; i < 64; ++i) QCOMPARE(write(cache, Kind::Avatar, id, bytes), Status::Stored);
        QVERIFY(QFile::exists(oldest));
        QCOMPARE(write(cache, Kind::Avatar, id, bytes), Status::Stored);
        QVERIFY(!QFile::exists(oldest));
        QVERIFY(QFile::exists(recent));
        qint64 total = 0;
        for (const auto& file : avatars.entryInfoList(QDir::Files)) total += file.size();
        QVERIFY(total <= quota);
        QCOMPARE(read(cache, Kind::Avatar, id).bytes, bytes);
    }

    void avatarWritesBelowQuota() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        const QDir avatars(directory.path() + QLatin1Char('/') + cache.namespaceToken() + QStringLiteral("/avatars"));
        QVERIFY(QDir().mkpath(avatars.path()));
        // Trim inspects only file metadata. Prefill outside the timed writes.
        for (int i = 0; i < 1024; ++i) {
            QFile file(avatars.filePath(QStringLiteral("%1.cache").arg(i, 64, 16, QLatin1Char('0'))));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.resize(4096));
        }
        const QByteArray payload(4096, 'a');
        const auto id = QStringLiteral("avatar");
        QCOMPARE(write(cache, Kind::Avatar, id, payload), Status::Stored);
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 10; ++i) QCOMPARE(write(cache, Kind::Avatar, id, payload), Status::Stored);
        qInfo() << "CACHE_AVATAR_10_WRITES_US" << timer.nsecsElapsed() / 1000;
        QCOMPARE(read(cache, Kind::Avatar, id).bytes, payload);
        QCOMPARE(avatars.entryList(QDir::Files).size(), 1025);
    }

    void quotasEvictLeastRecentlyUsedAndKeepKindsSeparate() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path(), nullptr, 500, 500);
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        const QByteArray bytes(200, 'a');
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("first"), bytes), Status::Stored);
        const auto first = onlyFile(directory.path(), cache);
        QVERIFY(!first.isEmpty());
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("second"), bytes), Status::Stored);
        agePair(first);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("first")).status, Status::Hit);
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("third"), bytes), Status::Stored);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("second")).status, Status::Miss);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("first")).status, Status::Hit);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("third")).status, Status::Hit);
        QCOMPARE(write(cache, Kind::Avatar, QStringLiteral("avatar"), bytes), Status::Stored);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("third")).status, Status::Hit);
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("oversized"), QByteArray(500, 'a')), Status::Rejected);
    }

    void logoutRevokesQueuedReadsAndWritesAndCannotRecreateDirectory() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        const auto name = QStringLiteral("account");
        QVERIFY(cache.activate(name, QByteArray(32, 'k')));
        const auto accountPath = directory.path() + QLatin1Char('/') + cache.namespaceToken();
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("state"), "private"), Status::Stored);
        std::optional<EncryptedCache::ReadResult> result;
        cache.read(Kind::Metadata, QStringLiteral("state"), this, [&](EncryptedCache::ReadResult value) {
            result = std::move(value);
        });
        for (int i = 0; i < 8; ++i) cache.write(Kind::Metadata, QString::number(i), QByteArray(1024 * 1024, 'a'));
        std::optional<Status> erased;
        cache.erase(name, this, [&](Status value) { erased = value; });
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("late"), "late"), Status::Disabled);
        QTRY_VERIFY(erased.has_value());
        QCOMPARE(*erased, Status::Removed);
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->status, Status::Stale);
        QVERIFY(result->bytes.isEmpty());
        QVERIFY(!QFile::exists(accountPath));
    }

    void unavailableKeyDisablesPersistenceAndCallbacksRemainAsynchronous() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        QVERIFY(!cache.activate(QStringLiteral("account"), QByteArray(31, 'k')));
        bool answered = false;
        cache.read(Kind::Metadata, QStringLiteral("state"), this, [&](EncryptedCache::ReadResult result) {
            answered = true;
            QCOMPARE(result.status, Status::Disabled);
        });
        QVERIFY(!answered);
        QTRY_VERIFY(answered);
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("state"), "private"), Status::Disabled);
        QVERIFY(QDir(directory.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
    }

    void categoryCountsKeepRecentServerAndChatSnapshotsWithoutExposingIds() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        const QDir metadata(directory.path() + QLatin1Char('/') + cache.namespaceToken() + QStringLiteral("/metadata"));
        // Filesystem timestamps can tie across consecutive writes. Age only the
        // eviction candidates, then let a real read refresh the oldest server.
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/100000"), "server"), Status::Stored);
        const auto first = metadata.entryList({QStringLiteral("server-*.cache")}, QDir::Files);
        QCOMPARE(first.size(), 1);
        QVERIFY(age(metadata.filePath(first.front()), 2));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/100001"), "server"), Status::Stored);
        auto second = metadata.entryList({QStringLiteral("server-*.cache")}, QDir::Files);
        second.removeAll(first.front());
        QCOMPARE(second.size(), 1);
        QVERIFY(age(metadata.filePath(second.front()), 1));
        for (int i = 2; i < 32; ++i)
            QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/%1").arg(100000 + i), "server"),
                     Status::Stored);
        const auto oversized = metadata.filePath(QStringLiteral("server-oversized.cache"));
        QVERIFY(QFile::copy(metadata.filePath(first.front()), oversized));
        QVERIFY(QFile::resize(oversized, driscord::client_config::kMetadataSnapshotBytes + 100));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("catalogue"), "index"), Status::Stored);
        QVERIFY(!QFile::exists(oversized));
        QCOMPARE(metadata.entryList({QStringLiteral("server-*.cache")}, QDir::Files).size(), 32);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("server/100000")).status, Status::Hit);
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/100032"), "server"), Status::Stored);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("server/100001")).status, Status::Miss);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("server/100000")).status, Status::Hit);
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("chat/direct/200000"), "chat"), Status::Stored);
        const auto chat = metadata.entryList({QStringLiteral("chat-*.cache")}, QDir::Files);
        QCOMPARE(chat.size(), 1);
        QVERIFY(age(metadata.filePath(chat.front()), 1));
        for (int i = 1; i < 33; ++i)
            QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("chat/direct/%1").arg(200000 + i), "chat"),
                     Status::Stored);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("chat/direct/200000")).status, Status::Miss);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("chat/direct/200032")).status, Status::Hit);
        QCOMPARE(metadata.entryList({QStringLiteral("server-*.cache")}, QDir::Files).size(), 32);
        QCOMPARE(metadata.entryList({QStringLiteral("chat-*.cache")}, QDir::Files).size(), 32);
        for (const auto& name : metadata.entryList(QDir::Files)) {
            QVERIFY(!name.contains(QStringLiteral("100000")));
            QVERIFY(!name.contains(QStringLiteral("200000")));
        }
    }

    void byteQuotaPinsCatalogueWhileEvictingOtherMetadata() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path(), nullptr, 600, 600);
        QVERIFY(cache.activate(QStringLiteral("account"), QByteArray(32, 'k')));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("catalogue"), QByteArray(300, 'c')), Status::Stored);
        const auto catalogue = onlyFile(directory.path(), cache);
        QVERIFY(!catalogue.isEmpty());
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/100000"), QByteArray(200, 'a')), Status::Stored);
        agePair(catalogue);
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("chat/direct/200000"), QByteArray(200, 'b')),
                 Status::Stored);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("catalogue")).status, Status::Hit);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("server/100000")).status, Status::Miss);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("chat/direct/200000")).status, Status::Hit);
    }

    void removeIsAsynchronousIdempotentAndGenerationGuarded() {
        QTemporaryDir directory;
        EncryptedCache cache(directory.path());
        const QByteArray key(32, 'k');
        QVERIFY(cache.activate(QStringLiteral("first"), key));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/1"), "first"), Status::Stored);
        std::optional<Status> removed;
        cache.remove(Kind::Metadata, QStringLiteral("server/1"), this, [&](Status status) { removed = status; });
        QVERIFY(!removed.has_value());
        QTRY_VERIFY(removed.has_value());
        QCOMPARE(*removed, Status::Removed);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("server/1")).status, Status::Miss);
        removed.reset();
        cache.remove(Kind::Metadata, QStringLiteral("server/1"), this, [&](Status status) { removed = status; });
        QTRY_VERIFY(removed.has_value());
        QCOMPARE(*removed, Status::Removed);

        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/1"), "old"), Status::Stored);
        removed.reset();
        cache.remove(Kind::Metadata, QStringLiteral("server/1"), this, [&](Status status) { removed = status; });
        QVERIFY(cache.activate(QStringLiteral("second"), key));
        QCOMPARE(write(cache, Kind::Metadata, QStringLiteral("server/1"), "new"), Status::Stored);
        QTRY_VERIFY(removed.has_value());
        QCOMPARE(*removed, Status::Stale);
        QCOMPARE(read(cache, Kind::Metadata, QStringLiteral("server/1")).bytes, QByteArray("new"));
    }
};

QTEST_GUILESS_MAIN(TestEncryptedCache)
#include "test_encrypted_cache.moc"
