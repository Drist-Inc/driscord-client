#include "app/LogExporter.h"
#include "app/Notices.h"

#include <QFile>
#include <QFutureWatcher>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

class TestLogExporter final : public QObject {
    Q_OBJECT

private:
    static bool createLog(const QString& directory) {
        QFile file(directory + QStringLiteral("/driscord.log"));
        return file.open(QIODevice::WriteOnly) && file.write("diagnostic log\n") == 15;
    }

private slots:
    void telemetryChoiceIsSeparateForEachAccount() {
        QTemporaryDir directory;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
        QCoreApplication::setOrganizationName("DriscordTest");
        LogExporter exporter(directory.path());
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(!exporter.telemetryEnabled());
        exporter.setTelemetryEnabled(true);
        exporter.setTelemetryAccount("production/7");
        QVERIFY(!exporter.telemetryEnabled());
        exporter.setTelemetryAccount("testing/8");
        QVERIFY(!exporter.telemetryEnabled());
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(exporter.telemetryEnabled());
        exporter.setTelemetryEnabled(false);
        exporter.setTelemetryAccount("testing/8");
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(!exporter.telemetryEnabled());
        exporter.setTelemetryAccount({});
        QVERIFY(!exporter.telemetryEnabled());
    }

    void mediaTelemetryChoiceIsSeparateFromApiAndPerAccount() {
        QTemporaryDir directory;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
        QCoreApplication::setOrganizationName("DriscordTest");
        LogExporter exporter(directory.path());
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(!exporter.mediaTelemetryEnabled());
        exporter.setTelemetryEnabled(true);
        QVERIFY(!exporter.mediaTelemetryEnabled());
        exporter.setMediaTelemetryEnabled(true);
        QVERIFY(exporter.mediaTelemetryEnabled());
        QVERIFY(exporter.telemetryEnabled());
        exporter.setTelemetryAccount("production/7");
        QVERIFY(!exporter.mediaTelemetryEnabled());
        QVERIFY(!exporter.telemetryEnabled());
        exporter.setMediaTelemetryEnabled(true);
        exporter.setTelemetryAccount("testing/7");
        QVERIFY(exporter.mediaTelemetryEnabled());
        QVERIFY(exporter.telemetryEnabled());
        exporter.setTelemetryAccount({});
        QVERIFY(!exporter.mediaTelemetryEnabled());
        QVERIFY(!exporter.telemetryEnabled());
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
