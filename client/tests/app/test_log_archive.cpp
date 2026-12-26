#include "app/LogArchive.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <filesystem>
#include <system_error>

namespace {
    bool writeFile(const QString& path, const QByteArray& bytes) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    }

    QByteArray readFile(const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return file.readAll();
    }
} // namespace

class TestLogArchive final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
#if defined(Q_OS_LINUX)
        m_path = qgetenv("PATH");
        qputenv("PATH", "");
#endif
    }
    void cleanupTestCase() {
#if defined(Q_OS_LINUX)
        qputenv("PATH", m_path);
#endif
    }
    void zipIsReadableByPythonAndContainsOnlyClientDiagnostics() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString logs = root.filePath(QStringLiteral("logs with spaces"));
        QVERIFY(QDir().mkpath(logs));
        QByteArray current(150000, 'x');
        current.append('\0');
        current.append(char(0xff));
        QVERIFY(writeFile(logs + QStringLiteral("/driscord.log"), current));
        QVERIFY(writeFile(logs + QStringLiteral("/driscord.previous.log"), QByteArray("previous\n")));
        QVERIFY(writeFile(logs + QStringLiteral("/driscord.stderr.log"), {}));
        QVERIFY(writeFile(logs + QStringLiteral("/startup.json"), QByteArray("{\"app_version\":\"test\"}")));
        QVERIFY(writeFile(logs + QStringLiteral("/settings.ini"), QByteArray("private")));
        QVERIFY(writeFile(logs + QStringLiteral("/another.log"), QByteArray("unrelated")));
        QVERIFY(QDir().mkpath(logs + QStringLiteral("/nested")));
        QVERIFY(writeFile(logs + QStringLiteral("/nested/driscord.log"), QByteArray("nested")));
        const QString archive = root.filePath(QStringLiteral("client logs.zip"));
        QVERIFY(writeLogArchive(logs, archive));

        // A standard independent reader validates headers, central directory,
        // descriptors, checksums and extraction, including multi-chunk data.
        QProcess python;
        const QString script = QString::fromLatin1(R"PY(
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    assert z.namelist() == ['driscord.log', 'driscord.previous.log', 'driscord.stderr.log', 'startup.json', 'diagnostics.txt']
    assert z.testzip() is None
    assert z.read('driscord.log') == b'x' * 150000 + b'\x00\xff'
    assert z.read('driscord.previous.log') == b'previous\n'
    assert z.read('driscord.stderr.log') == b''
    assert z.read('startup.json') == b'{"app_version":"test"}'
    assert all(i.compress_type == zipfile.ZIP_DEFLATED for i in z.infolist())
    assert all('/' not in i.filename and '\\' not in i.filename for i in z.infolist())
)PY");
        python.start(QStringLiteral(DRISCORD_TEST_PYTHON), {QStringLiteral("-c"), script, archive});
        QVERIFY(python.waitForFinished(10000));
        QCOMPARE(python.exitStatus(), QProcess::NormalExit);
        QCOMPARE(python.exitCode(), 0);
        QVERIFY2(python.readAllStandardError().isEmpty(), "Python ZIP validation failed");
    }

    void includesNewestCrashAndReportsOversizedDump() {
        QTemporaryDir root;
        QVERIFY(writeFile(root.filePath("driscord.log"), "log"));
        QVERIFY(writeFile(root.filePath("driscord-crash-old.dmp"), "old"));
        QFile old(root.filePath("driscord-crash-old.dmp"));
        QVERIFY(old.open(QIODevice::ReadWrite));
        QVERIFY(old.setFileTime(QDateTime::currentDateTime().addDays(-1), QFileDevice::FileModificationTime));
        old.close();
        QVERIFY(writeFile(root.filePath("driscord-crash-new.dmp"), QByteArray(150000, 'c')));
        QVERIFY(writeFile(root.filePath("unrelated.dmp"), "private"));
        const QString archive = root.filePath("report.zip");
        QVERIFY(writeLogArchive(root.path(), archive));
        QVERIFY(QFileInfo(archive).size() < 5000);
        QProcess python;
        python.start(QStringLiteral(DRISCORD_TEST_PYTHON),
                     {"-c",
                      QString::fromLatin1(R"PY(
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    assert z.namelist() == ['driscord.log', 'driscord-crash-new.dmp', 'diagnostics.txt']
    assert z.read('driscord-crash-new.dmp') == b'c' * 150000
    assert b'older reports omitted: 1' in z.read('diagnostics.txt')
    assert z.testzip() is None
)PY"),
                      archive});
        QVERIFY(python.waitForFinished(10000));
        QCOMPARE(python.exitCode(), 0);
        QFile large(root.filePath("driscord-crash-new.dmp"));
        QVERIFY(large.open(QIODevice::ReadWrite));
        QVERIFY(large.resize(qint64(1) << 32));
        large.close();
        QVERIFY(writeLogArchive(root.path(), archive));
        python.start(QStringLiteral(DRISCORD_TEST_PYTHON),
                     {"-c",
                      QString::fromLatin1(R"PY(
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    assert z.namelist() == ['driscord.log', 'diagnostics.txt']
    assert b'omitted: size limit' in z.read('diagnostics.txt')
    assert z.read('driscord.log') == b'log'
    assert z.testzip() is None
)PY"),
                      archive});
        QVERIFY(python.waitForFinished(10000));
        QCOMPARE(python.exitCode(), 0);
    }

    void systemCoreCollectionIsScopedAndDiscardsFailedOutput() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        QTemporaryDir root;
        const QString tool = root.filePath("coredumpctl");
        QVERIFY(writeFile(tool, "#!/bin/sh\nprintf '%s\\n' \"$@\"\n"));
        QVERIFY(QFile::setPermissions(tool, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        qputenv("PATH", root.path().toUtf8());
        QVERIFY(writeFile(root.filePath("driscord.log"), "log"));
        QVERIFY(writeFile(root.filePath("driscord-crash-systemd.core"), "local core"));
        const QString archive = root.filePath("report.zip");
        QVERIFY(writeLogArchive(root.path(), archive));
        QProcess python;
        python.start(QStringLiteral(DRISCORD_TEST_PYTHON),
                     {"-c",
                      QString::fromLatin1(R"PY(
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    assert z.read('driscord-crash-systemd.core') == b'local core'
    args = z.read('driscord-crash-systemd-collected.core').decode().splitlines()
    assert args == ['--no-pager', '--since=-14days', 'dump', 'COREDUMP_EXE=' + os.path.realpath(sys.argv[2]), 'COREDUMP_UID=' + str(os.getuid())]
    assert z.testzip() is None
)PY"),
                      archive,
                      QCoreApplication::applicationFilePath()});
        QVERIFY(python.waitForFinished(10000));
        QCOMPARE(python.exitCode(), 0);
        QVERIFY(writeFile(tool, "#!/bin/sh\nprintf 'partial core'\nexit 1\n"));
        QVERIFY(writeLogArchive(root.path(), archive));
        python.start(QStringLiteral(DRISCORD_TEST_PYTHON),
                     {"-c",
                      QString::fromLatin1(R"PY(
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    assert z.namelist() == ['driscord.log', 'driscord-crash-systemd.core', 'diagnostics.txt']
    assert b'omitted: unreadable' in z.read('diagnostics.txt')
    assert z.testzip() is None
)PY"),
                      archive});
        QVERIFY(python.waitForFinished(10000));
        QCOMPARE(python.exitCode(), 0);
        QVERIFY(writeFile(tool, "#!/no-such-interpreter\n"));
        QVERIFY(writeLogArchive(root.path(), archive));
        python.start(QStringLiteral(DRISCORD_TEST_PYTHON),
                     {"-c",
                      QString::fromLatin1(R"PY(
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as z:
    assert z.namelist() == ['driscord.log', 'driscord-crash-systemd.core', 'diagnostics.txt']
    assert b'omitted: unreadable' in z.read('diagnostics.txt')
    assert z.testzip() is None
)PY"),
                      archive});
        QVERIFY(python.waitForFinished(10000));
        QCOMPARE(python.exitCode(), 0);
#endif
    }

    void cleanup() {
#if defined(Q_OS_LINUX)
        qputenv("PATH", "");
#endif
    }

    void absentLogsDoNotCreateOrOverwriteAnArchive() {
        QTemporaryDir root;
        const QString archive = root.filePath(QStringLiteral("existing.zip"));
        QVERIFY(writeFile(archive, QByteArray("keep")));
        const auto result = writeLogArchive(root.filePath(QStringLiteral("missing")), archive);
        QVERIFY(!result);
        QCOMPARE(result.error(), LogArchiveError::NoLogs);
        QCOMPARE(readFile(archive), QByteArray("keep"));
    }

    void symlinksAndDirectoriesCannotExportOtherFiles() {
        QTemporaryDir root;
        const QString logs = root.filePath(QStringLiteral("logs"));
        QVERIFY(QDir().mkpath(logs + QStringLiteral("/driscord.previous.log")));
        const QString secret = root.filePath(QStringLiteral("outside.log"));
        QVERIFY(writeFile(secret, QByteArray("private")));
        const QString link = logs + QStringLiteral("/driscord.log");
        // QFile::link creates a Windows shortcut, which does not exercise
        // the archive's symbolic-link exclusion.
        std::error_code error;
        std::filesystem::create_symlink(QFileInfo(secret).filesystemFilePath(),
                                        QFileInfo(link).filesystemFilePath(),
                                        error);
        if (error == std::errc::operation_not_permitted || error == std::errc::permission_denied ||
            error == std::errc::function_not_supported)
            QSKIP("This host does not permit creating symbolic links");
        QVERIFY2(!error, error.message().c_str());
        QVERIFY(QFileInfo(link).isSymbolicLink());
        const auto result = writeLogArchive(logs, root.filePath(QStringLiteral("logs.zip")));
        QVERIFY(!result);
        QCOMPARE(result.error(), LogArchiveError::NoLogs);
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("logs.zip"))));
    }

    void saveFailuresPreserveTheDestination() {
        QTemporaryDir root;
        const QString destination = root.filePath(QStringLiteral("existing.zip"));
        QVERIFY(writeFile(destination, QByteArray("original")));
        const auto missing = saveLogArchive(root.filePath(QStringLiteral("missing.zip")), destination);
        QVERIFY(!missing);
        QCOMPARE(missing.error(), LogArchiveError::Unreadable);
        QCOMPARE(readFile(destination), QByteArray("original"));

        const auto blocked = saveLogArchive(destination, root.path());
        QVERIFY(!blocked);
        QCOMPARE(blocked.error(), LogArchiveError::WriteFailed);
        QCOMPARE(readFile(destination), QByteArray("original"));
    }

    void saveCopiesThePreparedSnapshot() {
        QTemporaryDir root;
        QVERIFY(writeFile(root.filePath(QStringLiteral("driscord.log")), QByteArray("snapshot\n")));
        const QString prepared = root.filePath(QStringLiteral("prepared.zip"));
        QVERIFY(writeLogArchive(root.path(), prepared));
        const QByteArray bytes = readFile(prepared);
        QVERIFY(writeFile(root.filePath(QStringLiteral("driscord.log")), QByteArray("changed\n")));
        const QString saved = root.filePath(QStringLiteral("saved.zip"));
        QVERIFY(saveLogArchive(prepared, saved));
        QCOMPARE(readFile(saved), bytes);
    }

private:
    QByteArray m_path;
};

QTEST_GUILESS_MAIN(TestLogArchive)
#include "test_log_archive.moc"
