#include "api/ProxyVersionCatalog.h"
#include "api/ProxyVersions.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QStandardPaths>
#include <QTest>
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
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DriscordTest");
        QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::Id128));
        if (proxy_versions::releases().size() < 3)
            QSKIP("Desktop engines only");
    }
    void cleanupTestCase() { QSettings().remove("network/singBoxVersion"); }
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

QTEST_GUILESS_MAIN(TestProxyVersions)
#include "test_proxy_versions.moc"
