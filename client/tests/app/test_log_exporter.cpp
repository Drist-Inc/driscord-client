#include "app/CrashSentinel.h"
#include "app/LogExporter.h"
#include "app/Notices.h"

#include <QDateTime>
#include <QFile>
#include <QFutureWatcher>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

class TestLogExporter final : public QObject {
    Q_OBJECT

private:
    static bool createLog(const QString& directory) {
        QFile file(directory + QStringLiteral("/driscord.log"));
        return file.open(QIODevice::WriteOnly) && file.write("diagnostic log\n") == 15;
    }

private slots:
    void cleanExitRemovesSentinel() {
        QTemporaryDir directory;
        const auto path = directory.filePath("run");
        {
            CrashSentinel sentinel(path);
            QVERIFY(!CrashSentinel::takePendingReport(true));
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto data = file.readAll();
            QVERIFY(
                data.startsWith("version=" + QCoreApplication::applicationVersion().toLatin1() + "\nstart_utc_ms="));
            QVERIFY(data.endsWith("\npid=" + QByteArray::number(QCoreApplication::applicationPid()) + '\n'));
        }
        QVERIFY(!QFile::exists(path));
    }

    void previousExit_data() {
        QTest::addColumn<QByteArray>("marker");
        QTest::addColumn<QString>("operation");
        QTest::newRow("unclean") << QByteArray{} << QStringLiteral("unclean_exit");
        QTest::newRow("segv") << QByteArray("signal=SIGSEGV\n") << QStringLiteral("signal_sigsegv");
        QTest::newRow("abrt") << QByteArray("signal=SIGABRT\n") << QStringLiteral("signal_sigabrt");
        QTest::newRow("fpe") << QByteArray("signal=SIGFPE\n") << QStringLiteral("signal_sigfpe");
        QTest::newRow("bus") << QByteArray("signal=SIGBUS\n") << QStringLiteral("signal_sigbus");
        QTest::newRow("windows") << QByteArray("exception=c0000005\n") << QStringLiteral("exception_c0000005");
        QTest::newRow("truncated") << QByteArray("signal=SIG") << QString{};
        QTest::newRow("untrusted") << QByteArray("signal=untrusted/text\n") << QString{};
        QTest::newRow("oversize") << QByteArray(1024, 'x') << QString{};
    }

    void previousExit() {
        QFETCH(QByteArray, marker);
        QFETCH(QString, operation);
        QTemporaryDir directory;
        QFile file(directory.filePath("run"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto data = "version=1.2.3-beta.1\nstart_utc_ms=1700000000000\npid=123\n" + marker;
        QCOMPARE(file.write(data), data.size());
        QVERIFY(file.flush());
        QVERIFY(file.setFileTime(QDateTime::fromMSecsSinceEpoch(1700000005000), QFileDevice::FileModificationTime));
        file.close();
        {
            CrashSentinel sentinel(file.fileName());
            auto report = CrashSentinel::takePendingReport(true);
            QVERIFY(!CrashSentinel::takePendingReport(true));
            QCOMPARE(report.has_value(), !operation.isEmpty());
            if (report) {
                QCOMPARE(report->version, QStringLiteral("1.2.3-beta.1"));
                QCOMPARE(report->startUtcMs, 1700000000000LL);
                QCOMPARE(report->uptimeMs, marker.isEmpty() ? 0 : 5000);
                QCOMPARE(report->startUtcMs + report->uptimeMs, marker.isEmpty() ? 1700000000000LL : 1700000005000LL);
                QCOMPARE(report->operationId, operation.toStdString());
                QCOMPARE(report->outcome, std::string(marker.isEmpty() ? "unclean_exit" : "crash"));
            }
            QVERIFY(file.open(QIODevice::ReadOnly));
            QVERIFY(file.readAll() != data);
            file.close();
        }
        QVERIFY(!file.exists());
    }

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    void fatalSignalIsRecordedAndStillTerminatesTheProcess() {
        QTemporaryDir directory;
        QFile file(directory.filePath("run"));
        CrashSentinel sentinel(file.fileName());
        QVERIFY(file.exists());
        const auto child = ::fork();
        if (child == 0) {
            ::prctl(PR_SET_DUMPABLE, 0);
            ::raise(SIGABRT);
            ::_exit(1);
        }
        QVERIFY(child > 0);
        int status = 0;
        QCOMPARE(::waitpid(child, &status, 0), child);
        QVERIFY(WIFSIGNALED(status));
        QCOMPARE(WTERMSIG(status), SIGABRT);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().endsWith("signal=SIGABRT\n"));
    }
#endif

    void telemetryDefaultsOnOnlyWithAnAccountAndRemembersOptOut() {
        QTemporaryDir directory;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
        QCoreApplication::setOrganizationName("DriscordTest");
        LogExporter exporter(directory.path());
        QVERIFY(!exporter.telemetryEnabled());
        QVERIFY(!exporter.mediaTelemetryEnabled());
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(exporter.telemetryEnabled());
        QVERIFY(exporter.mediaTelemetryEnabled());
        exporter.setTelemetryEnabled(false);
        QVERIFY(!exporter.telemetryEnabled());
        QVERIFY(exporter.mediaTelemetryEnabled());
        exporter.setTelemetryAccount("production/7");
        QVERIFY(exporter.telemetryEnabled());
        exporter.setTelemetryAccount("testing/8");
        QVERIFY(exporter.telemetryEnabled());
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(!exporter.telemetryEnabled());
        exporter.setTelemetryAccount({});
        QVERIFY(!exporter.telemetryEnabled());
        QVERIFY(!exporter.mediaTelemetryEnabled());

        LogExporter nextSession(directory.path());
        nextSession.setTelemetryAccount("testing/7");
        QVERIFY(!nextSession.telemetryEnabled());
        QVERIFY(nextSession.mediaTelemetryEnabled());
        nextSession.setTelemetryEnabled(true);
        QVERIFY(nextSession.telemetryEnabled());
    }

    void mediaTelemetryChoiceIsSeparateFromApiAndPerAccount() {
        QTemporaryDir directory;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
        QCoreApplication::setOrganizationName("DriscordTest");
        QSettings().setValue("testing/7/media", false);
        LogExporter exporter(directory.path());
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(!exporter.mediaTelemetryEnabled());
        QVERIFY(exporter.telemetryEnabled());
        exporter.setTelemetryAccount("production/7");
        QVERIFY(exporter.mediaTelemetryEnabled());
        exporter.setMediaTelemetryEnabled(false);
        QVERIFY(!exporter.mediaTelemetryEnabled());
        QVERIFY(exporter.telemetryEnabled());
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(!exporter.mediaTelemetryEnabled());
        exporter.setMediaTelemetryEnabled(true);
        QVERIFY(exporter.mediaTelemetryEnabled());
        exporter.setTelemetryAccount("production/7");
        QVERIFY(!exporter.mediaTelemetryEnabled());
    }

    void unavailableSettingsDoNotEnableTelemetry() {
        QTemporaryDir directory;
        const auto blockedPath = directory.filePath(QStringLiteral("not-a-directory"));
        QFile file(blockedPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, blockedPath);
        QCoreApplication::setOrganizationName("DriscordTest");
        QVERIFY(!QSettings().isWritable());
        LogExporter exporter(directory.path());
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(!exporter.telemetryEnabled());
        QVERIFY(!exporter.mediaTelemetryEnabled());
    }

    void explainsMissingServerMessagesAndPreservesLocalizedReasons() {
        using namespace driscord::api;
        const auto text = [](Fault fault, std::optional<int> status = {}, const char* code = "") {
            return Notices::errorText(Failure{.fault = fault, .status = status, .code = code});
        };
        QVERIFY(text(Fault::Offline).contains(QStringLiteral("connection")));
        QVERIFY(text(Fault::Offline, {}, "request_timeout").contains(QStringLiteral("timed out")));
        QVERIFY(text(Fault::Offline, {}, "file_write_failed").contains(QStringLiteral("disk space")));
        QVERIFY(text(Fault::Refused, {}, "file_unreadable").contains(QStringLiteral("read")));
        QVERIFY(text(Fault::Unauthorized).contains(QStringLiteral("Sign in")));
        QVERIFY(text(Fault::Forbidden).contains(QStringLiteral("permission")));
        QVERIFY(text(Fault::Refused, 413).contains(QStringLiteral("too large")));
        QVERIFY(text(Fault::Refused, 415).contains(QStringLiteral("type")));
        QVERIFY(text(Fault::Refused, 429).contains(QStringLiteral("Too many requests")));
        QVERIFY(text(Fault::ServerFailed, 502).contains(QStringLiteral("temporarily unavailable")));
        const Failure localized{.fault = Fault::Refused,
                                .status = 413,
                                .code = "file_too_large",
                                .message = "Файл слишком большой: предел - 50 МБ."};
        QCOMPARE(Notices::errorText(localized), QString::fromStdString(localized.message));
        QCOMPARE(Notices::errorText(localized, QStringLiteral("Upload")),
                 QStringLiteral("Upload: ") + QString::fromStdString(localized.message));
    }

    void rejectsAnOverlongDescriptionBeforePreparingLogs() {
        QTemporaryDir directory;
        LogExporter exporter(directory.path());
        exporter.setSender([](const QString&, const QString&, auto) { QFAIL("No report may be sent"); });
        exporter.sendToAdmin(QString(100000, QLatin1Char('x')));
        QVERIFY(!exporter.busy());
        QVERIFY(exporter.failed());
        QVERIFY(exporter.statusText().contains(QStringLiteral("description is too long")));
    }

    void preparesThenSavesWithoutBlockingTheCaller() {
        QTemporaryDir directory;
        QVERIFY(createLog(directory.path()));
        LogExporter exporter(directory.path());
        QSignalSpy ready(&exporter, &LogExporter::archiveReady);
        exporter.prepare();
        QVERIFY(exporter.busy());
        QCOMPARE(ready.count(), 0);
        QVERIFY(exporter.suggestedFile().isLocalFile());
        QVERIFY(exporter.suggestedFile().fileName().startsWith(QStringLiteral("driscord-logs-")));
        QVERIFY(exporter.suggestedFile().fileName().endsWith(QStringLiteral(".zip")));
        QTRY_COMPARE(ready.count(), 1);
        exporter.prepare();
        QCOMPARE(ready.count(), 1);

        const QString saved = directory.filePath(QStringLiteral("saved logs.zip"));
        exporter.save(QUrl::fromLocalFile(saved));
        QVERIFY(exporter.busy());
        QTRY_VERIFY(!exporter.busy());
        QVERIFY(!exporter.failed());
        QFile archive(saved);
        QVERIFY(archive.open(QIODevice::ReadOnly));
        QCOMPARE(archive.read(4), QByteArray("PK\x03\x04", 4));
        QVERIFY(!exporter.statusText().isEmpty());
    }

    void sendsPreparedArchiveAndKeepsItUntilCompletion() {
        QTemporaryDir directory;
        QVERIFY(createLog(directory.path()));
        LogExporter exporter(directory.path());
        QSignalSpy ready(&exporter, &LogExporter::archiveReady);
        QSignalSpy sent(&exporter, &LogExporter::sent);
        QString archive;
        std::function<void(LogExporter::Result)> finish;
        exporter.setSender([&](const QString& path, const QString& description, auto done) {
            archive = path;
            QCOMPARE(description, QStringLiteral("audio problem"));
            QFile zip(path);
            QVERIFY(zip.open(QIODevice::ReadOnly));
            QCOMPARE(zip.read(4), QByteArray("PK\x03\x04", 4));
            finish = std::move(done);
        });
        exporter.sendToAdmin(QStringLiteral("  audio problem  "));
        exporter.sendToAdmin(QStringLiteral("duplicate"));
        exporter.discard();
        QTRY_VERIFY(bool(finish));
        QCOMPARE(ready.count(), 0);
        QVERIFY(exporter.busy());
        exporter.discard();
        QVERIFY(QFile::exists(archive));
        finish({});
        QVERIFY(!exporter.busy());
        QVERIFY(!exporter.failed());
        QCOMPARE(sent.count(), 1);
        QTRY_VERIFY(!QFile::exists(archive));
    }

    void failedSendCanBeRetriedAndLogoutIgnoresLateCompletion() {
        QTemporaryDir directory;
        QVERIFY(createLog(directory.path()));
        LogExporter exporter(directory.path());
        std::function<void(LogExporter::Result)> finish;
        exporter.setSender([&](const QString&, const QString&, auto done) { finish = std::move(done); });
        exporter.sendToAdmin({});
        QTRY_VERIFY(bool(finish));
        finish(
            std::unexpected(driscord::api::Failure{.fault = driscord::api::Fault::Refused,
                                                   .status = 413,
                                                   .code = "log_report_too_large",
                                                   .message = "The log report is too large; the limit is 300 MiB."}));
        QVERIFY(exporter.failed());
        QVERIFY(exporter.statusText().contains(QStringLiteral("300 MiB")));
        QVERIFY(!exporter.busy());
        finish = {};
        exporter.sendToAdmin({});
        QTRY_VERIFY(bool(finish));
        exporter.setSender({});
        QVERIFY(!exporter.busy());
        finish({});
        QVERIFY(exporter.statusText().isEmpty());
    }

    void noLogsReportsAnErrorWithoutOpeningTheDialog() {
        QTemporaryDir directory;
        LogExporter exporter(directory.path());
        QSignalSpy ready(&exporter, &LogExporter::archiveReady);
        exporter.prepare();
        QTRY_VERIFY(!exporter.busy());
        QVERIFY(exporter.failed());
        QCOMPARE(ready.count(), 0);
        QVERIFY(!exporter.statusText().isEmpty());
        QVERIFY(!exporter.statusText().contains(directory.path()));
    }

    void canceledPreparationCannotOpenTheDialogLater() {
        QTemporaryDir directory;
        QVERIFY(createLog(directory.path()));
        LogExporter exporter(directory.path());
        QSignalSpy ready(&exporter, &LogExporter::archiveReady);
        exporter.prepare();
        exporter.discard();
        // The abandoned job stays busy until it releases its temporary data,
        // so repeated retries cannot queue concurrent archive jobs.
        QVERIFY(exporter.busy());
        exporter.prepare();
        QTRY_VERIFY(!exporter.busy());
        QTRY_VERIFY(exporter.findChildren<QFutureWatcherBase*>().isEmpty());
        QCOMPARE(ready.count(), 0);
        exporter.prepare();
        QTRY_COMPARE(ready.count(), 1);
        exporter.discard();
        QVERIFY(!exporter.busy());
        QVERIFY(exporter.statusText().isEmpty());
    }

    void invalidDestinationIsRecoverable() {
        QTemporaryDir directory;
        QVERIFY(createLog(directory.path()));
        LogExporter exporter(directory.path());
        QSignalSpy ready(&exporter, &LogExporter::archiveReady);
        exporter.prepare();
        QTRY_COMPARE(ready.count(), 1);
        exporter.save(QUrl(QStringLiteral("https://example.invalid/logs.zip")));
        QVERIFY(exporter.failed());
        QVERIFY(!exporter.busy());
        exporter.prepare();
        QTRY_COMPARE(ready.count(), 2);
        exporter.save(QUrl::fromLocalFile(directory.path()));
        QTRY_VERIFY(!exporter.busy());
        QVERIFY(exporter.failed());
        QVERIFY(!exporter.statusText().contains(directory.path()));
    }

    void destroyingTheOwnerWhilePreparingIsSafe() {
        QTemporaryDir directory;
        QVERIFY(createLog(directory.path()));
        auto* exporter = new LogExporter(directory.path());
        exporter->prepare();
        delete exporter;
        QVERIFY(QThreadPool::globalInstance()->waitForDone(1000));
    }
};

QTEST_GUILESS_MAIN(TestLogExporter)
#include "test_log_exporter.moc"
