#include "app/LinuxInviteProtocol.h"
#include "driscord/client_build_config.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

class TestLinuxInviteProtocol final : public QObject {
    Q_OBJECT
private slots:
    void desktopCommandPreservesThePathAndFixedLaunchConfiguration() {
        const auto entry =
            linuxInviteDesktopEntry("/home/alice/My App 100%.AppImage", "https://api.driscord.test", "alice");
        QVERIFY(entry.has_value());
        QVERIFY(entry->contains("NoDisplay=true\n"));
        const auto scheme = QString::fromLatin1(driscord::kInviteScheme);
        QVERIFY(entry->contains("MimeType=x-scheme-handler/" + scheme.toUtf8() + ";\n"));
        QVERIFY(entry->contains(
            "Exec=/usr/bin/env -- \"/home/alice/My App 100%%.AppImage\" --api-url \"https://api.driscord.test\" "
            "--profile \"alice\" --invite %u\n"));
        QVERIFY(!entry->contains("\"%u\""));
    }

    void executableCharactersCannotBecomeDesktopFieldsOrCommandExpansion() {
        const auto entry = linuxInviteDesktopEntry("/tmp/a\"$`\\%.AppImage", "https://api.driscord.test", "");
        QVERIFY(entry.has_value());
        QVERIFY(entry->contains("a\\\\\"\\\\$\\\\`\\\\\\\\%%.AppImage"));
        QVERIFY(!entry->contains(" --profile "));
        QVERIFY(!linuxInviteDesktopEntry("relative.AppImage", "https://api.driscord.test", ""));
        QVERIFY(!linuxInviteDesktopEntry("/tmp/app\nExec=other", "https://api.driscord.test", ""));
        QVERIFY(!linuxInviteDesktopEntry("/tmp/app=other.AppImage", "https://api.driscord.test", ""));
    }

    void aRealDesktopLauncherPassesExactlyOneInviteAndTheFixedArguments_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("spaces") << QStringLiteral("probe with spaces.AppImage");
        QTest::newRow("quote") << QStringLiteral("probe \"quote.AppImage");
        QTest::newRow("dollar") << QStringLiteral("probe $cash.AppImage");
        QTest::newRow("backtick") << QStringLiteral("probe `tick.AppImage");
        QTest::newRow("backslash") << QStringLiteral("probe \\slash.AppImage");
        QTest::newRow("percent") << QStringLiteral("probe 100%.AppImage");
    }

    void aRealDesktopLauncherPassesExactlyOneInviteAndTheFixedArguments() {
#ifndef Q_OS_LINUX
        QSKIP("Linux desktop integration");
#else
        const auto gio = QStandardPaths::findExecutable(QStringLiteral("gio"));
        if (gio.isEmpty())
            QSKIP("GIO desktop launcher is unavailable");
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFETCH(QString, name);
        const auto executable = directory.filePath(name);
        const auto capturedPath = directory.filePath("arguments");
        QFile probe(executable);
        QVERIFY(probe.open(QIODevice::WriteOnly));
        // GIO can return before the probe finishes writing its arguments.
        probe.write("#!/bin/sh\n"
                    "printf '%s\\n' \"$@\" > \"$DRISCORD_TEST_DESKTOP_ARGS.tmp\" &&\n"
                    "mv \"$DRISCORD_TEST_DESKTOP_ARGS.tmp\" \"$DRISCORD_TEST_DESKTOP_ARGS\"\n");
        probe.close();
        QVERIFY(probe.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto entry = linuxInviteDesktopEntry(executable, "https://api.driscord.test", "alice");
        QVERIFY(entry.has_value());
        const auto desktopPath = directory.filePath("probe.desktop");
        QFile desktop(desktopPath);
        QVERIFY(desktop.open(QIODevice::WriteOnly));
        const auto text = entry->toUtf8();
        QCOMPARE(desktop.write(text), text.size());
        desktop.close();
        const QString invite = QStringLiteral("%1://invite?code=Ab12Cd34&api=https%3A%2F%2Fapi.driscord.test")
                                   .arg(QString::fromLatin1(driscord::kInviteScheme));
        QProcess launcher;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("DRISCORD_TEST_DESKTOP_ARGS", capturedPath);
        launcher.setProcessEnvironment(environment);
        launcher.start(gio, {QStringLiteral("launch"), desktopPath, invite});
        QVERIFY(launcher.waitForFinished(5000));
        QVERIFY2(launcher.exitCode() == 0, qPrintable(QString::fromUtf8(launcher.readAllStandardError())));
        QTRY_VERIFY(QFileInfo::exists(capturedPath));
        QFile captured(capturedPath);
        QVERIFY(captured.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(captured.readAll()),
                 QStringLiteral("--api-url\nhttps://api.driscord.test\n--profile\nalice\n--invite\n") + invite + '\n');
#endif
    }

    void registrationUsesTheStableAppImageAndRunsXdgMimeAsynchronously() {
#ifndef Q_OS_LINUX
        QSKIP("Linux desktop integration");
#else
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto previousPath = qgetenv("PATH");
        const auto previousData = qgetenv("XDG_DATA_HOME");
        const auto previousImage = qgetenv("APPIMAGE");
        const auto logPath = directory.filePath("calls");
        const auto desktopId = QString::fromLatin1(driscord::kStorageName) + QStringLiteral("-invite.desktop");
        QFile script(directory.filePath("xdg-mime"));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write((QStringLiteral("#!/bin/sh\nprintf '%s\\n' \"$*\" >> \"$DRISCORD_TEST_XDG_LOG\"\n") +
                      QStringLiteral("if [ \"$1\" = query ]; then printf '") + desktopId + "\\n'; fi\n")
                         .toUtf8());
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        qputenv("PATH", directory.path().toUtf8());
        qputenv("XDG_DATA_HOME", directory.filePath("data").toUtf8());
        qputenv("APPIMAGE", directory.filePath("Driscord current.AppImage").toUtf8());
        qputenv("DRISCORD_TEST_XDG_LOG", logPath.toUtf8());
        const auto registered = registerLinuxInviteProtocol("https://api.driscord.test", "alice");
        qputenv("PATH", previousPath);
        qputenv("XDG_DATA_HOME", previousData);
        qputenv("APPIMAGE", previousImage);
        QVERIFY(registered.has_value());
        QFile entry(directory.filePath("data/applications/") + desktopId);
        QVERIFY(entry.open(QIODevice::ReadOnly));
        const auto text = entry.readAll();
        QVERIFY(text.contains(directory.filePath("Driscord current.AppImage").toUtf8()));
        QVERIFY(!text.contains(QCoreApplication::applicationFilePath().toUtf8()));
        const auto associated = [&] {
            QFile log(logPath);
            return log.open(QIODevice::ReadOnly) &&
                   log.readAll().contains("default " + desktopId.toUtf8() + " x-scheme-handler/" +
                                          QString::fromLatin1(driscord::kInviteScheme).toUtf8());
        };
        QTRY_VERIFY(associated());
        QTRY_VERIFY(QCoreApplication::instance()->findChildren<QProcess*>().isEmpty());
        qunsetenv("DRISCORD_TEST_XDG_LOG");
#endif
    }

    void aMarkerInsideACommentDoesNotOwnTheDesktopEntry() {
#ifndef Q_OS_LINUX
        QSKIP("Linux desktop integration");
#else
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto previousData = qgetenv("XDG_DATA_HOME");
        const auto restore = qScopeGuard([previousData] { qputenv("XDG_DATA_HOME", previousData); });
        qputenv("XDG_DATA_HOME", directory.path().toUtf8());
        QVERIFY(QDir().mkpath(directory.filePath("applications")));
        const auto desktopPath =
            directory.filePath("applications/") + QString::fromLatin1(driscord::kStorageName) + "-invite.desktop";
        const QByteArray foreign = "[Desktop Entry]\nType=Application\nName=Another application\n"
                                   "Comment=X-Driscord-InviteHandler=true\nExec=another\n";
        QFile desktop(desktopPath);
        QVERIFY(desktop.open(QIODevice::WriteOnly));
        QCOMPARE(desktop.write(foreign), foreign.size());
        desktop.close();
        QVERIFY(!registerLinuxInviteProtocol("https://api.driscord.test", ""));
        QVERIFY(desktop.open(QIODevice::ReadOnly));
        QCOMPARE(desktop.readAll(), foreign);
#endif
    }
};

int runLinuxInviteProtocolTests(int argc, char** argv) {
    TestLinuxInviteProtocol test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_linux_invite_protocol.moc"
