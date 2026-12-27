#include "api/ProxyVersionCatalog.h"
#include "api/ProxyVersions.h"
#include "support/test_suites.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>

namespace {
    class Reply final : public QNetworkReply {
    public:
        Reply(const QNetworkRequest& request, QByteArray bytes, QObject* parent)
            : QNetworkReply(parent)
            , m_data(std::move(bytes)) {
            setUrl(request.url());
            setRequest(request);
            open(QIODevice::ReadOnly);
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
            QTimer::singleShot(0, this, [this] {
                if (isFinished())
                    return;
                emit readyRead();
                setFinished(true);
                emit finished();
            });
        }
        void abort() override {
            setFinished(true);
            setError(OperationCanceledError, "cancelled");
            emit finished();
        }
        qint64 bytesAvailable() const override { return m_data.size() - m_offset + QNetworkReply::bytesAvailable(); }

    protected:
        qint64 readData(char* target, qint64 count) override {
            const auto size = qMin<qint64>(m_data.size() - m_offset, count);
            if (!size)
                return -1;
            memcpy(target, m_data.constData() + m_offset, size);
            m_offset += size;
            return size;
        }

    private:
        QByteArray m_data;
        qint64 m_offset = 0;
    };

    class Network final : public QNetworkAccessManager {
    public:
        QByteArray payload;
        QUrl requested;

    protected:
        QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override {
            requested = request.url();
            return new Reply(request, payload, this);
        }
    };
} // namespace

class TestProxyVersions final : public QObject {
    Q_OBJECT
    static void createDamagedEngine(const QString& path) {
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
        QFile damaged(path);
        QVERIFY(damaged.open(QIODevice::WriteOnly));
        QCOMPARE(damaged.write("damaged"), 7);
        damaged.close();
        QVERIFY(damaged.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DriscordTest");
        QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::Id128));
        if (proxy_versions::releases().size() < 3)
            QSKIP("Desktop engines only");
    }
    void cleanup() { QSettings().remove("network/singBoxVersion"); }
    void progressDoesNotRebuildVersionList() {
        Network network;
        ProxyVersions manager(nullptr, &network);
        manager.download(proxy_versions::releases().at(1).version);
        auto* reply = network.findChild<QNetworkReply*>();
        QVERIFY(reply);
        QSignalSpy listChanged(&manager, &ProxyVersions::changed);
        for (int i = 1; i <= 100; ++i) emit reply->downloadProgress(i, 100);
        QCOMPARE(manager.progress(), 99);
        QCOMPARE(listChanged.count(), 0);
        manager.cancel();
    }
    void rejectsUnknownOrCorruptDownloadsAndCanCancel() {
        Network network;
        network.payload = "invalid archive";
        ProxyVersions manager(nullptr, &network);
        const auto releases = proxy_versions::releases();
        const auto candidate = releases.at(1);
        QCOMPARE(manager.current(), releases.first().version);
        QVERIFY(ProxyVersions::executable("../unsafe").isEmpty());
        manager.download("unknown");
        QVERIFY(network.requested.isEmpty());
        manager.download(candidate.version);
        QCOMPARE(network.requested.host(), "github.com");
        QCOMPARE(network.requested.fileName(), candidate.filename);
        manager.cancel();
        QVERIFY(manager.downloading().isEmpty());
        manager.download(candidate.version);
        QTRY_VERIFY(!manager.error().isEmpty());
        QVERIFY(!QFile::exists(ProxyVersions::executable(candidate.version)));
        manager.select(candidate.version);
        QCOMPARE(manager.current(), releases.first().version);
    }
    void inactiveEngineWithoutExecutePermissionCanBeRemoved() {
#ifndef Q_OS_WIN
        const auto release = proxy_versions::releases().at(1);
        const auto path = ProxyVersions::executable(release.version);
        createDamagedEngine(path);
        QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner));
        ProxyVersions manager(nullptr);
        const auto row = manager.versions().at(1).toMap();
        QVERIFY(row.value("installed").toBool());
        QVERIFY(row.value("unavailable").toBool());
        manager.select(release.version);
        QVERIFY(manager.current() != release.version);
        manager.remove(release.version);
        QVERIFY(!QFile::exists(path));
        QVERIFY(!manager.versions().at(1).toMap().value("installed").toBool());
#endif
    }

    void repairPreservesVersionAndFileOnFailure() {
        Network network;
        network.payload = "invalid archive";
        const auto candidate = proxy_versions::releases().at(1);
        QSettings().setValue("network/singBoxVersion", candidate.version);
        ProxyVersions manager(nullptr, &network);
        QSignalSpy selected(&manager, &ProxyVersions::selected);
        manager.refresh();
        QVERIFY(manager.repairNeeded());
        QCOMPARE(manager.current(), candidate.version);
        QVERIFY(network.requested.isEmpty());
        const auto path = ProxyVersions::executable(candidate.version);
        createDamagedEngine(path);
        QVERIFY(!manager.repairNeeded());
        manager.refresh();
        QTRY_VERIFY(manager.repairNeeded());
        QVERIFY(network.requested.isEmpty());
        manager.repair();
        QCOMPARE(network.requested.fileName(), candidate.filename);
        QTRY_VERIFY(manager.downloading().isEmpty());
        QVERIFY(!manager.error().isEmpty());
        QCOMPARE(manager.current(), candidate.version);
        QVERIFY(manager.repairNeeded());
        QCOMPARE(selected.size(), 0);
        QFile damaged(path);
        QVERIFY(damaged.open(QIODevice::ReadOnly));
        QCOMPARE(damaged.readAll(), "damaged");
        damaged.close();
        QVERIFY(damaged.remove());
        QVERIFY(QDir().rmdir(QFileInfo(path).absolutePath()));
    }
    void repairDownloadedVersion() {
        if (!qEnvironmentVariableIsSet("DRISCORD_TEST_RELEASE_DOWNLOAD"))
            QSKIP("Set DRISCORD_TEST_RELEASE_DOWNLOAD for a live download");
        const auto releases = proxy_versions::releases();
        const auto candidate = releases.at(1);
        QSettings().setValue("network/singBoxVersion", candidate.version);
        ProxyVersions manager(nullptr);
        QSignalSpy selected(&manager, &ProxyVersions::selected);
        const auto path = ProxyVersions::executable(candidate.version);
        createDamagedEngine(path);
        manager.refresh();
        QTRY_VERIFY(manager.repairNeeded());
        manager.repair();
        QTRY_VERIFY_WITH_TIMEOUT(manager.downloading().isEmpty(), 90000);
        QVERIFY2(manager.error().isEmpty(), qPrintable(manager.error()));
        QCOMPARE(manager.current(), candidate.version);
        QCOMPARE(selected.size(), 1);
        QVERIFY(!manager.repairNeeded());
        QVERIFY(ProxyVersions::verifyDownloaded(candidate.version).result());
        manager.select(releases.first().version);
        manager.remove(candidate.version);
        QVERIFY(!QFile::exists(path));
    }
    void selectingIntactDownloadsDoesNotRereadBinaries() {
#if defined(Q_OS_LINUX)
        const auto folder = qEnvironmentVariable("DRISCORD_PROXY_RELEASES");
        if (folder.isEmpty())
            QSKIP("Set DRISCORD_PROXY_RELEASES to exercise the installed file check");
        const auto readBytes = [] {
            QFile io("/proc/self/io");
            if (!io.open(QIODevice::ReadOnly))
                return qint64(-1);
            return io.readLine().split(' ').last().trimmed().toLongLong();
        };
        if (readBytes() < 0)
            QSKIP("Linux process I/O accounting unavailable");
        Network network;
        ProxyVersions manager(nullptr, &network);
        const auto releases = proxy_versions::releases();
        const auto candidate = releases.at(1);
        QFile archive(QDir(folder).filePath(candidate.filename));
        QVERIFY(archive.open(QIODevice::ReadOnly));
        network.payload = archive.readAll();
        manager.download(candidate.version);
        QTRY_VERIFY_WITH_TIMEOUT(manager.downloading().isEmpty(), 90000);
        QVERIFY2(manager.error().isEmpty(), qPrintable(manager.error()));
        const auto before = readBytes();
        manager.select(candidate.version);
        QVERIFY(QThreadPool::globalInstance()->waitForDone(10000));
        const auto read = readBytes() - before;
        qInfo() << "Bytes read while selecting installed version" << read;
        manager.select(releases.first().version);
        QFile binary(ProxyVersions::executable(candidate.version));
        QVERIFY(binary.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(binary.write("changed"), 7);
        binary.close();
        manager.select(candidate.version);
        QTRY_VERIFY(manager.repairNeeded());
        manager.select(releases.first().version);
        manager.remove(candidate.version);
        QVERIFY(read < 1024 * 1024);
#else
        QSKIP("Linux process I/O test");
#endif
    }
    void installSwitchAndRemove() {
        const auto folder = qEnvironmentVariable("DRISCORD_PROXY_RELEASES");
        const auto live = qEnvironmentVariableIsSet("DRISCORD_TEST_RELEASE_DOWNLOAD");
        if (folder.isEmpty() && !live)
            QSKIP("Set DRISCORD_PROXY_RELEASES to a folder containing older sing-box archives");
        Network network;
        ProxyVersions manager(nullptr, live ? nullptr : &network);
        const auto releases = proxy_versions::releases();
        for (const auto& candidate : releases.sliced(1)) {
            if (!live) {
                QFile archive(QDir(folder).filePath(candidate.filename));
                QVERIFY(archive.open(QIODevice::ReadOnly));
                network.payload = archive.readAll();
            }
            manager.download(candidate.version);
            QTRY_VERIFY_WITH_TIMEOUT(manager.downloading().isEmpty(), 90000);
            QVERIFY2(manager.error().isEmpty(), qPrintable(manager.error()));
            manager.select(candidate.version);
            QCOMPARE(ProxyVersions::selectedVersion(), candidate.version);
            manager.remove(candidate.version);
            QVERIFY(QFileInfo(ProxyVersions::executable(candidate.version)).isExecutable());
        }
        manager.select(releases.at(1).version);
        QVERIFY(QFile::exists(ProxyVersions::executable(releases.at(2).version)));
        manager.select(releases.first().version);
        QCOMPARE(manager.current(), releases.first().version);
        for (const auto& candidate : releases.sliced(1)) {
            manager.remove(candidate.version);
            QVERIFY(!QFile::exists(ProxyVersions::executable(candidate.version)));
        }
    }
};

int runProxyArchiveTests(int argc, char** argv);

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return test_support::runSuites(
        argc,
        argv,
        {{"archive", runProxyArchiveTests}, {"versions", test_support::runSuite<TestProxyVersions>}});
}

#include "test_proxy_versions.moc"
