#include "app/InviteActivation.h"
#include "driscord/client_build_config.hpp"
#include "support/test_suites.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#endif

#ifdef Q_OS_UNIX
#include <cerrno>
#include <cstring>
#include <limits>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using Result = InviteActivation::Result;

namespace {
    const QString kApi = QStringLiteral("http://127.0.0.1:9006");
    const QString kNative = QStringLiteral("%1://invite?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006")
                                .arg(QString::fromLatin1(driscord::kInviteScheme));
    QString currentScheme(QString input) {
        input.replace(QLatin1StringView("driscord://"),
                      QString::fromLatin1(driscord::kInviteScheme) + QStringLiteral("://"));
        return input;
    }

    Result result(const QSignalSpy& spy) { return qvariant_cast<Result>(spy.first().first()); }
} // namespace

class TestInviteActivation final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("invite-activation-test");
    }

    void inviteInputStaysOnTheConfiguredOrigin_data() {
        QTest::addColumn<QString>("input");
        QTest::addColumn<QString>("expected");
        QTest::newRow("native") << kNative << "Ab12Cd34";
        QTest::newRow("Windows Shell root slash")
            << currentScheme("driscord://invite/?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006") << "Ab12Cd34";
        QTest::newRow("code") << "Ab12Cd34" << "Ab12Cd34";
        QTest::newRow("http link") << kApi + "/invites/Ab12Cd34" << "Ab12Cd34";
        QTest::newRow("other API") << currentScheme("driscord://invite?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9003")
                                   << "";
        QTest::newRow("root slash other API")
            << currentScheme("driscord://invite/?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9003") << "";
        QTest::newRow("other host") << currentScheme(
                                           "driscord://invite?code=Ab12Cd34&api=http%3A%2F%2Flocalhost%3A9006")
                                    << "";
        QTest::newRow("other scheme") << currentScheme(
                                             "driscord://invite?code=Ab12Cd34&api=https%3A%2F%2F127.0.0.1%3A9006")
                                      << "";
        QTest::newRow("other HTTP origin") << "http://127.0.0.1:9003/invites/Ab12Cd34" << "";
        QTest::newRow("extra query") << kNative + "&profile=other" << "";
        QTest::newRow("duplicate code") << kNative + "&code=Ef56Gh78" << "";
        QTest::newRow("wrong environment scheme")
            << "driscord-other://invite?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006" << "";
        QTest::newRow("missing API") << currentScheme("driscord://invite?code=Ab12Cd34") << "";
        QTest::newRow("missing code") << currentScheme("driscord://invite?api=http%3A%2F%2F127.0.0.1%3A9006") << "";
        QTest::newRow("short code") << currentScheme("driscord://invite?code=Ab12Cd3&api=http%3A%2F%2F127.0.0.1%3A9006")
                                    << "";
        QTest::newRow("code punctuation")
            << currentScheme("driscord://invite?code=Ab12Cd3!&api=http%3A%2F%2F127.0.0.1%3A9006") << "";
        QTest::newRow("unicode code") << currentScheme(
                                             "driscord://invite?code=Ab12Cd3%C3%A9&api=http%3A%2F%2F127.0.0.1%3A9006")
                                      << "";
        QTest::newRow("URI credentials")
            << currentScheme("driscord://user:secret@invite?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006") << "";
        QTest::newRow("empty URI credentials")
            << currentScheme("driscord://@invite?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006") << "";
        QTest::newRow("API credentials")
            << currentScheme("driscord://invite?code=Ab12Cd34&api=http%3A%2F%2Fuser%3Asecret%40127.0.0.1%3A9006") << "";
        QTest::newRow("API path") << kNative + "%2Fapi" << "";
        QTest::newRow("API query") << kNative + "%3Fprofile%3Dother" << "";
        QTest::newRow("fragment") << kNative + "#fragment" << "";
        QTest::newRow("URI port") << currentScheme(
                                         "driscord://invite:9?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006")
                                  << "";
        QTest::newRow("URI path") << currentScheme(
                                         "driscord://invite/path?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006")
                                  << "";
        QTest::newRow("URI double slash")
            << currentScheme("driscord://invite//?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006") << "";
        QTest::newRow("URI encoded slash")
            << currentScheme("driscord://invite/%2F?code=Ab12Cd34&api=http%3A%2F%2F127.0.0.1%3A9006") << "";
    }

    void inviteInputStaysOnTheConfiguredOrigin() {
        QFETCH(QString, input);
        QFETCH(QString, expected);
        QCOMPARE(InviteActivation::parseInvite(input, kApi).value_or(QString()), expected);
    }

    void productionInviteHostsAreAcceptedOnlyForTheProductionApi() {
        const QString productionApi = QStringLiteral("https://api.driscord.org");
        for (const auto& host : {QStringLiteral("https://web.driscord.org"),
                                 QStringLiteral("https://beta.web.driscord.org"),
                                 productionApi}) {
            QCOMPARE(InviteActivation::parseInvite(host + QStringLiteral("/invites/Ab12Cd34"), productionApi)
                         .value_or(QString()),
                     QStringLiteral("Ab12Cd34"));
        }
        QVERIFY(!InviteActivation::parseInvite(QStringLiteral("https://web.driscord.org/invites/Ab12Cd34"), kApi));
        QVERIFY(!InviteActivation::parseInvite(QStringLiteral("https://beta.web.driscord.org/invites/Ab12Cd34"), kApi));
    }

    void theLockFileKeepsItsExistingIdentity() {
        InviteActivation activation("/install", "local-go", kApi);
        const QString name =
            QStringLiteral("driscord-invite-b41fe6cd2a5e85cda7ff64ef622f68c6d08f1db41faf92c3c4b3b7a1b8057de6");
        QCOMPARE(QFileInfo(activation.lockFilePath()).fileName(), name + QStringLiteral(".lock"));
#ifdef Q_OS_WIN
        QCOMPARE(activation.serverName(), name);
#endif
    }

    void anInviteIsHandedToTheExistingClientAsynchronously() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        InviteActivation owner(directory.path(), "local-go", kApi);
        QSignalSpy started(&owner, &InviteActivation::finished);
        QSignalSpy received(&owner, &InviteActivation::inviteReceived);
        owner.start();
        QCOMPARE(started.size(), 0);
        QTRY_COMPARE(started.size(), 1);
        QCOMPARE(result(started), Result::Launch);

        InviteActivation sender(directory.path(), "local-go", kApi);
        QSignalSpy delivered(&sender, &InviteActivation::finished);
        sender.start("Ab12Cd34");
        QCOMPARE(delivered.size(), 0);
        QTRY_COMPARE(delivered.size(), 1);
        QCOMPARE(result(delivered), Result::Delivered);
        QCOMPARE(received.size(), 1);
        QCOMPARE(received.first().first().toString(), "Ab12Cd34");
    }

    void aSecondLaunchShowsTheOwnerWithoutOpeningAnotherClient() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        InviteActivation owner(directory.path(), "local-go", kApi);
        QSignalSpy started(&owner, &InviteActivation::finished);
        QSignalSpy shown(&owner, &InviteActivation::showRequested);
        QSignalSpy received(&owner, &InviteActivation::inviteReceived);
        owner.start();
        QTRY_COMPARE(started.size(), 1);
        QCOMPARE(result(started), Result::Launch);

        InviteActivation sender(directory.path(), "local-go", kApi);
        QSignalSpy delivered(&sender, &InviteActivation::finished);
        sender.start();
        QCOMPARE(delivered.size(), 0);
        QTRY_COMPARE(delivered.size(), 1);
        QCOMPARE(result(delivered), Result::Delivered);
        QCOMPARE(started.size(), 1);
        QCOMPARE(shown.size(), 1);
        QCOMPARE(received.size(), 0);
    }

    void aReleasedEndpointLetsTheNextLaunchBecomeTheClient() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        InviteActivation owner(directory.path(), "local-go", kApi);
        QSignalSpy started(&owner, &InviteActivation::finished);
        QSignalSpy shown(&owner, &InviteActivation::showRequested);
        owner.start();
        QTRY_COMPARE(started.size(), 1);
        QCOMPARE(result(started), Result::Launch);
        owner.release();

        InviteActivation relaunched(directory.path(), "local-go", kApi);
        QSignalSpy launched(&relaunched, &InviteActivation::finished);
        relaunched.start();
        QTRY_COMPARE(launched.size(), 1);
        QCOMPARE(result(launched), Result::Launch);
        QCOMPARE(shown.size(), 0);
    }

#ifdef Q_OS_UNIX
    void activationWorksWithLongTemporaryDirectories_data() {
        QTest::addColumn<bool>("differentDirectory");
        QTest::newRow("same TMPDIR") << false;
        QTest::newRow("different TMPDIR") << true;
    }

    void activationWorksWithLongTemporaryDirectories() {
        QFETCH(bool, differentDirectory);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString first = directory.filePath(QStringLiteral("first-") + QString(140, QLatin1Char('t')));
        const QString second = directory.filePath(QStringLiteral("second-") + QString(140, QLatin1Char('t')));
        QVERIFY(QDir().mkpath(first));
        QVERIFY(QDir().mkpath(second));
        const bool hadTmpDir = qEnvironmentVariableIsSet("TMPDIR");
        const auto originalTmpDir = qgetenv("TMPDIR");
        const auto restoreTmpDir = qScopeGuard([hadTmpDir, originalTmpDir] {
            if (hadTmpDir)
                qputenv("TMPDIR", originalTmpDir);
            else
                qunsetenv("TMPDIR");
        });
        QVERIFY(qputenv("TMPDIR", QFile::encodeName(first)));
        constexpr qsizetype nativePathBytes = sizeof(sockaddr_un::sun_path);
        QVERIFY(QFile::encodeName(QDir::tempPath()).size() > nativePathBytes);
        InviteActivation owner(directory.path(), "local-go", kApi);
        QSignalSpy started(&owner, &InviteActivation::finished);
        QSignalSpy received(&owner, &InviteActivation::inviteReceived);
        QSignalSpy shown(&owner, &InviteActivation::showRequested);
        owner.start();
        QCOMPARE(started.size(), 0);
        QTRY_COMPARE(started.size(), 1);
        QCOMPARE(result(started), Result::Launch);
        QVERIFY(QFile::encodeName(owner.serverName()).size() + 1 <= nativePathBytes);
        struct stat status;
        const auto socketDirectory = QFile::encodeName(QFileInfo(owner.serverName()).absolutePath());
        QCOMPARE(::lstat(socketDirectory.constData(), &status), 0);
        QVERIFY(S_ISDIR(status.st_mode));
        QCOMPARE(status.st_uid, ::geteuid());
        QCOMPARE(status.st_mode & 07777, mode_t(0700));

        if (differentDirectory)
            QVERIFY(qputenv("TMPDIR", QFile::encodeName(second)));
        InviteActivation sender(directory.path(), "local-go", kApi);
        QSignalSpy delivered(&sender, &InviteActivation::finished);
        sender.start("Ab12Cd34");
        QCOMPARE(delivered.size(), 0);
        QTRY_COMPARE(delivered.size(), 1);
        QCOMPARE(result(delivered), Result::Delivered);
        QCOMPARE(received.size(), 1);
        QCOMPARE(received.first().first().toString(), "Ab12Cd34");

        InviteActivation normalLaunch(directory.path(), "local-go", kApi);
        QSignalSpy activated(&normalLaunch, &InviteActivation::finished);
        normalLaunch.start();
        QTRY_COMPARE(activated.size(), 1);
        QCOMPARE(result(activated), Result::Delivered);
        QCOMPARE(shown.size(), 1);
        QCOMPARE(started.size(), 1);
    }

    void aCrashedClientsLockAndSocketAreReplaced() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QString socketName;
        QString lockFilePath;
        const auto cleanup = qScopeGuard([&] {
            if (!socketName.isEmpty())
                QLocalServer::removeServer(socketName);
            if (!lockFilePath.isEmpty())
                QFile::remove(lockFilePath);
        });
        InviteActivation owner(directory.path(), "local-go", kApi);
        socketName = owner.serverName();
        lockFilePath = owner.lockFilePath();
        QVERIFY(QDir().mkpath(QFileInfo(socketName).absolutePath(),
                              QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QDir().mkpath(QFileInfo(lockFilePath).absolutePath()));

        constexpr auto crashedPid = std::numeric_limits<pid_t>::max();
        QCOMPARE(::kill(crashedPid, 0), -1);
        QCOMPARE(errno, ESRCH);
        QFile staleLock(lockFilePath);
        QVERIFY(staleLock.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        // QLockFile accepts this legacy three-line format and detects the dead PID.
        const auto contents = QByteArray::number(crashedPid) + "\ncrashed-driscord\n\n";
        QCOMPARE(staleLock.write(contents), contents.size());
        staleLock.close();

        int descriptor = ::socket(AF_UNIX, SOCK_STREAM, 0);
        QVERIFY(descriptor >= 0);
        const auto closeSocket = qScopeGuard([&] {
            if (descriptor >= 0)
                ::close(descriptor);
        });
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
#ifdef Q_OS_MACOS
        address.sun_len = sizeof(address);
#endif
        const auto encodedName = QFile::encodeName(socketName);
        QVERIFY(encodedName.size() + 1 <= static_cast<qsizetype>(sizeof(address.sun_path)));
        std::memcpy(address.sun_path, encodedName.constData(), encodedName.size() + 1);
        QCOMPARE(::bind(descriptor, reinterpret_cast<sockaddr*>(&address), sizeof(address)), 0);
        QCOMPARE(::close(descriptor), 0);
        descriptor = -1;
        QVERIFY(QFile::exists(socketName));

        QSignalSpy started(&owner, &InviteActivation::finished);
        QSignalSpy received(&owner, &InviteActivation::inviteReceived);
        owner.start();
        QTRY_COMPARE(started.size(), 1);
        QCOMPARE(result(started), Result::Launch);
        InviteActivation sender(directory.path(), "local-go", kApi);
        QSignalSpy delivered(&sender, &InviteActivation::finished);
        sender.start("Ab12Cd34");
        QTRY_COMPARE(delivered.size(), 1);
        QCOMPARE(result(delivered), Result::Delivered);
        QCOMPARE(received.size(), 1);
    }
#endif

#ifdef Q_OS_WIN
    void theNativePipeIdentifiesTheOwnerForForegroundPermission() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        InviteActivation owner(directory.path(), "local-go", kApi);
        QSignalSpy started(&owner, &InviteActivation::finished);
        owner.start();
        QTRY_COMPARE(started.size(), 1);
        QLocalSocket socket;
        socket.connectToServer(owner.serverName());
        QTRY_COMPARE(socket.state(), QLocalSocket::ConnectedState);
        ULONG processId = 0;
        QVERIFY(GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(socket.socketDescriptor()), &processId));
        QCOMPARE(processId, static_cast<ULONG>(QCoreApplication::applicationPid()));
    }
#endif

    void handoffIsScopedToTheExecutableProfileAndApi_data() {
        QTest::addColumn<QString>("scope");
        QTest::newRow("profile") << "profile";
        QTest::newRow("api") << "api";
        QTest::newRow("executable directory") << "directory";
    }

    void handoffIsScopedToTheExecutableProfileAndApi() {
        QFETCH(QString, scope);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString otherDirectory = scope == "directory" ? directory.path() + "/other" : directory.path();
        const QString otherProfile = scope == "profile" ? "other" : "local-go";
        const QString otherApi = scope == "api" ? "http://127.0.0.1:9003" : kApi;
        InviteActivation first(directory.path(), "local-go", kApi);
        InviteActivation second(otherDirectory, otherProfile, otherApi);
        QSignalSpy firstReady(&first, &InviteActivation::finished);
        QSignalSpy secondReady(&second, &InviteActivation::finished);
        QSignalSpy firstReceived(&first, &InviteActivation::inviteReceived);
        QSignalSpy secondReceived(&second, &InviteActivation::inviteReceived);
        first.start();
        second.start();
        QTRY_COMPARE(firstReady.size(), 1);
        QTRY_COMPARE(secondReady.size(), 1);
        QCOMPARE(result(firstReady), Result::Launch);
        QCOMPARE(result(secondReady), Result::Launch);
        QVERIFY(first.serverName() != second.serverName());

        InviteActivation sender(otherDirectory, otherProfile, otherApi);
        QSignalSpy done(&sender, &InviteActivation::finished);
        sender.start("Ef56Gh78");
        QTRY_COMPARE(done.size(), 1);
        QCOMPARE(result(done), Result::Delivered);
        QCOMPARE(firstReceived.size(), 0);
        QCOMPARE(secondReceived.size(), 1);
    }

    void anUnresponsiveClientKeepsItsEndpointAndPreventsAnotherInviteClient() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        InviteActivation sender(directory.path(), "local-go", kApi);
        QVERIFY(QDir().mkpath(QFileInfo(sender.lockFilePath()).absolutePath()));
        QLockFile ownerLock(sender.lockFilePath());
        ownerLock.setStaleLockTime(0);
        QVERIFY(ownerLock.tryLock(0));
        QLocalServer unresponsive;
        unresponsive.setSocketOptions(QLocalServer::UserAccessOption);
#ifdef Q_OS_UNIX
        QVERIFY(QDir().mkpath(QFileInfo(sender.serverName()).absolutePath(),
                              QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
#endif
        QVERIFY(unresponsive.listen(sender.serverName()));
        QSignalSpy done(&sender, &InviteActivation::finished);
        sender.start("Ab12Cd34");
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
        QCOMPARE(result(done), Result::Unavailable);
        QVERIFY(unresponsive.isListening());

        QLocalSocket probe;
        probe.connectToServer(sender.serverName());
        QTRY_COMPARE(probe.state(), QLocalSocket::ConnectedState);
        QVERIFY(ownerLock.isLocked());
        unresponsive.close();
    }

    void anUnresponsiveClientAlsoRejectsASecondNormalLaunch() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        InviteActivation sender(directory.path(), "local-go", kApi);
        QVERIFY(QDir().mkpath(QFileInfo(sender.lockFilePath()).absolutePath()));
        QLockFile ownerLock(sender.lockFilePath());
        ownerLock.setStaleLockTime(0);
        QVERIFY(ownerLock.tryLock(0));
        QLocalServer unresponsive;
        unresponsive.setSocketOptions(QLocalServer::UserAccessOption);
#ifdef Q_OS_UNIX
        QVERIFY(QDir().mkpath(QFileInfo(sender.serverName()).absolutePath(),
                              QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
#endif
        QVERIFY(unresponsive.listen(sender.serverName()));
        QSignalSpy done(&sender, &InviteActivation::finished);
        sender.start();
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
        QCOMPARE(result(done), Result::Unavailable);
        QVERIFY(unresponsive.isListening());
        QVERIFY(ownerLock.isLocked());
    }

    void incomingMessagesAreBoundedAndValidated_data() {
        QTest::addColumn<QByteArray>("message");
        QTest::newRow("invalid code") << QByteArray("Ab12Cd3!\n");
        QTest::newRow("extra bytes") << QByteArray("Ab12Cd34\nX");
        QTest::newRow("extra show bytes") << QByteArray("\nAb12Cd34\n");
        QTest::newRow("URI instead of code") << kNative.toUtf8();
    }

    void incomingMessagesAreBoundedAndValidated() {
        QFETCH(QByteArray, message);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        InviteActivation owner(directory.path(), "local-go", kApi);
        QSignalSpy started(&owner, &InviteActivation::finished);
        QSignalSpy received(&owner, &InviteActivation::inviteReceived);
        owner.start();
        QTRY_COMPARE(started.size(), 1);
        QLocalSocket socket;
        socket.connectToServer(owner.serverName());
        QTRY_COMPARE(socket.state(), QLocalSocket::ConnectedState);
        QCOMPARE(socket.write(message), message.size());
        QTRY_COMPARE(socket.state(), QLocalSocket::UnconnectedState);
        QCOMPARE(received.size(), 0);
        QVERIFY(socket.readAll().isEmpty());
    }

    void aFragmentedCodeIsAcknowledgedAfterItsCompleteLineArrives() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        InviteActivation owner(directory.path(), "local-go", kApi);
        QSignalSpy started(&owner, &InviteActivation::finished);
        QSignalSpy received(&owner, &InviteActivation::inviteReceived);
        owner.start();
        QTRY_COMPARE(started.size(), 1);
        QLocalSocket socket;
        socket.connectToServer(owner.serverName());
        QTRY_COMPARE(socket.state(), QLocalSocket::ConnectedState);
        QCOMPARE(socket.write("Ab12"), qint64(4));
        QTest::qWait(20);
        QCOMPARE(received.size(), 0);
        QCOMPARE(socket.write("Cd34\n"), qint64(5));
        QTRY_COMPARE(received.size(), 1);
        QTRY_COMPARE(socket.bytesAvailable(), qint64(3));
        QCOMPARE(socket.readAll(), "OK\n");
        QCOMPARE(received.first().first().toString(), "Ab12Cd34");
    }
};

int runInviteProtocolTests(int argc, char** argv);
int runLinuxInviteProtocolTests(int argc, char** argv);
int runInviteUrlEventsTests(int argc, char** argv);

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return test_support::runSuites(argc,
                                   argv,
                                   {{"protocol", runInviteProtocolTests},
                                    {"linux_protocol", runLinuxInviteProtocolTests},
                                    {"url_events", runInviteUrlEventsTests},
                                    {"activation", test_support::runSuite<TestInviteActivation>}});
}

#include "test_invite_activation.moc"
