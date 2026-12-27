#include "app/InviteProtocol.h"
#include "driscord/client_build_config.hpp"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

#ifdef Q_OS_WIN
#include <QUuid>
#include <QtCore/qt_windows.h>
#include <shellapi.h>
#endif

namespace {
    const QString kApi = QStringLiteral("https://driscord.example.test");
    const QString kCommandKey = QStringLiteral("shell/open/command/.");
    const QString kOwnerKey = QStringLiteral("DriscordProtocolOwner");

    QString createExecutable(const QString& directory) {
        const auto path = QDir(directory).filePath(QStringLiteral("Driscord client.exe"));
        QFile executable(path);
        if (!executable.open(QFile::WriteOnly))
            return {};
        return path;
    }
} // namespace

class TestInviteProtocol final : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_directory;
    std::unique_ptr<QSettings> m_userRegistration;
    std::unique_ptr<QSettings> m_effectiveRegistration;
    QString m_executable;

private slots:
    void init() {
        m_directory = std::make_unique<QTemporaryDir>();
        QVERIFY(m_directory->isValid());
        m_executable = createExecutable(m_directory->path());
        QVERIFY(!m_executable.isEmpty());
        m_userRegistration = std::make_unique<QSettings>(m_directory->filePath("user.ini"), QSettings::IniFormat);
        m_effectiveRegistration =
            std::make_unique<QSettings>(m_directory->filePath("effective.ini"), QSettings::IniFormat);
        m_userRegistration->setFallbacksEnabled(false);
        m_effectiveRegistration->setFallbacksEnabled(false);
    }

    void cleanup() {
        m_effectiveRegistration.reset();
        m_userRegistration.reset();
        m_directory.reset();
    }

    void onlyOrdinaryLaunchesRefreshTheHandler_data() {
        QTest::addColumn<QStringList>("arguments");
        QTest::addColumn<bool>("refresh");
        QTest::newRow("default") << QStringList{"driscord_client.exe"} << true;
        QTest::newRow("local API and named profile")
            << QStringList{"driscord_client.exe", "--api-url", "http://127.0.0.1:9006", "--profile", "local-go"}
            << true;
        QTest::newRow("inline API and named profile")
            << QStringList{"driscord_client.exe", "--api-url=http://127.0.0.1:9006", "--profile=local-go"} << true;
        QTest::newRow("invite") << QStringList{"driscord_client.exe", "--invite", "Ab12Cd34"} << false;
        QTest::newRow("inline invite") << QStringList{"driscord_client.exe", "--invite=Ab12Cd34"} << false;
        QTest::newRow("local invite") << QStringList{"driscord_client.exe",
                                                     "--api-url",
                                                     "http://127.0.0.1:9006",
                                                     "--profile",
                                                     "local-go",
                                                     "--invite",
                                                     "Ab12Cd34"}
                                      << false;
        QTest::newRow("smoke test") << QStringList{"driscord_client.exe", "--smoke-test"} << false;
        QTest::newRow("help") << QStringList{"driscord_client.exe", "--help"} << false;
        QTest::newRow("short help") << QStringList{"driscord_client.exe", "-h"} << false;
        QTest::newRow("version") << QStringList{"driscord_client.exe", "--version"} << false;
        QTest::newRow("short version") << QStringList{"driscord_client.exe", "-V"} << false;
        QTest::newRow("no command") << QStringList{} << false;
    }

    void onlyOrdinaryLaunchesRefreshTheHandler() {
        QFETCH(QStringList, arguments);
        QFETCH(bool, refresh);
        const auto key = "DRISCORD_TEST_NO_INVITE_REGISTRATION";
        const auto previous = qgetenv(key);
        const auto restore = qScopeGuard([&] { previous.isNull() ? qunsetenv(key) : qputenv(key, previous); });
        QVERIFY(qputenv(key, "0"));
        QCOMPARE(isInviteProtocolRegistrationLaunch(arguments), refresh);
        QVERIFY(qputenv(key, "1"));
        QVERIFY(!isInviteProtocolRegistrationLaunch(arguments));
    }

    void anUnregisteredSchemeUsesThisExecutableAndTheFixedApi() {
        InviteProtocol protocol(*m_userRegistration, *m_effectiveRegistration);
        const auto registered = protocol.registerClient(m_executable, kApi, {});
        QVERIFY2(registered.has_value(), registered ? "" : qPrintable(registered.error()));
        const auto appName = QString::fromLatin1(driscord::kApplicationName);
        QCOMPARE(m_userRegistration->value(".").toString(), "URL:" + appName + " Invite Protocol");
        QVERIFY(m_userRegistration->contains("URL Protocol"));
        QCOMPARE(m_userRegistration->value(kOwnerKey).toString(), appName + " client");
        QCOMPARE(m_userRegistration->value("shell/.").toString(), "open");
        QCOMPARE(m_userRegistration->value(kCommandKey).toString(),
                 '"' + QDir::toNativeSeparators(m_executable) + "\" --api-url \"" + kApi + "\" --invite \"%1\"");
        QVERIFY(m_effectiveRegistration->allKeys().isEmpty());
    }

    void knownDriscordRegistrationsCanBeRefreshed_data() {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("owner");
        QTest::newRow("client") << kOwnerKey << (QString::fromLatin1(driscord::kApplicationName) + " client");
        QTest::newRow("legacy production") << kOwnerKey << "Driscord production client";
        QTest::newRow("local Go") << QStringLiteral("DriscordLocalGoOwner") << "Driscord local Go launcher";
    }

    void knownDriscordRegistrationsCanBeRefreshed() {
        QFETCH(QString, key);
        QFETCH(QString, owner);
        for (auto* registration : {m_userRegistration.get(), m_effectiveRegistration.get()}) {
            registration->setValue(key, owner);
            registration->setValue(kCommandKey, "\"old-client.exe\" --invite \"%1\"");
        }
        m_userRegistration->setValue("shell/open/ddeexec/.", "old activation");
        m_userRegistration->setValue("shell/open/command/DelegateExecute", "old delegate");
        InviteProtocol protocol(*m_userRegistration, *m_effectiveRegistration);
        const auto registered = protocol.registerClient(m_executable, "http://127.0.0.1:9006", "local-go");
        QVERIFY2(registered.has_value(), registered ? "" : qPrintable(registered.error()));
        QCOMPARE(m_userRegistration->value(kOwnerKey).toString(),
                 QString::fromLatin1(driscord::kApplicationName) + " client");
        QVERIFY(!m_userRegistration->contains("DriscordLocalGoOwner"));
        QVERIFY(!m_userRegistration->contains("shell/open/ddeexec/."));
        QVERIFY(!m_userRegistration->contains("shell/open/command/DelegateExecute"));
        QCOMPARE(m_userRegistration->value(kCommandKey).toString(),
                 '"' + QDir::toNativeSeparators(m_executable) +
                     "\" --api-url \"http://127.0.0.1:9006\" --profile \"local-go\" --invite \"%1\"");
    }

    void foreignRegistrationsAreNeverChanged_data() {
        QTest::addColumn<bool>("user");
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("owner");
        QTest::newRow("user unmarked") << true << QStringLiteral(".") << "Another application";
        QTest::newRow("machine unmarked") << false << QStringLiteral(".") << "Another application";
        QTest::newRow("unknown client owner") << true << kOwnerKey << "Another application";
        QTest::newRow("wrong local marker") << true << QStringLiteral("DriscordLocalGoOwner") << "Another application";
    }

    void foreignRegistrationsAreNeverChanged() {
        QFETCH(bool, user);
        QFETCH(QString, key);
        QFETCH(QString, owner);
        auto& foreign = user ? *m_userRegistration : *m_effectiveRegistration;
        foreign.setValue(key, owner);
        foreign.setValue(kCommandKey, "\"another.exe\" \"%1\"");
        foreign.sync();
        const auto previousKeys = foreign.allKeys();
        InviteProtocol protocol(*m_userRegistration, *m_effectiveRegistration);
        const auto registered = protocol.registerClient(m_executable, kApi, {});
        QVERIFY(!registered);
        QCOMPARE(foreign.allKeys(), previousKeys);
        QCOMPARE(foreign.value(key).toString(), owner);
        QCOMPARE(foreign.value(kCommandKey).toString(), "\"another.exe\" \"%1\"");
        if (!user)
            QVERIFY(m_userRegistration->allKeys().isEmpty());
    }

    void launchingAnotherCopyRefreshesItsPathApiAndProfile() {
        InviteProtocol protocol(*m_userRegistration, *m_effectiveRegistration);
        QVERIFY(protocol.registerClient(m_executable, "http://127.0.0.1:9006", "local-go"));
        QTemporaryDir nextDirectory;
        QVERIFY(nextDirectory.isValid());
        const auto nextExecutable = createExecutable(nextDirectory.path());
        QVERIFY(!nextExecutable.isEmpty());
        QVERIFY(protocol.registerClient(nextExecutable, kApi, {}));
        const auto command = m_userRegistration->value(kCommandKey).toString();
        QVERIFY(command.startsWith('"' + QDir::toNativeSeparators(nextExecutable) + '"'));
        QVERIFY(!command.contains(m_executable));
        QVERIFY(!command.contains("--profile"));
        QVERIFY(command.contains(kApi));
        QVERIFY(command.endsWith(" --invite \"%1\""));
        QVERIFY(protocol.registerClient(nextExecutable, kApi, {}));
        QCOMPARE(m_userRegistration->value(kCommandKey).toString(), command);
    }

    void aMissingExecutableDoesNotChangeTheRegistration() {
        InviteProtocol protocol(*m_userRegistration, *m_effectiveRegistration);
        QVERIFY(!protocol.registerClient("driscord_client.exe", kApi, {}));
        QVERIFY(!protocol.registerClient(m_directory->filePath("missing.exe"), kApi, {}));
        QVERIFY(m_userRegistration->allKeys().isEmpty());
    }

#ifdef Q_OS_WIN
    void windowsArgumentsRoundTripWithoutChangingTheInvite() {
        InviteProtocol protocol(*m_userRegistration, *m_effectiveRegistration);
        const QString api = QStringLiteral("https://example.test/quoted\"path\\");
        const QString profile = QStringLiteral("profile with \"quotes\" and trailing\\");
        QVERIFY(protocol.registerClient(m_executable, api, profile));
        auto command = m_userRegistration->value(kCommandKey).toString();
        const auto invite =
            QString::fromLatin1(driscord::kInviteScheme) + "://invite?code=Ab12Cd34&api=https%3A%2F%2Fexample.test";
        command.replace("%1", invite);
        int count = 0;
        auto* arguments = CommandLineToArgvW(reinterpret_cast<const wchar_t*>(command.utf16()), &count);
        QVERIFY(arguments);
        const auto cleanup = qScopeGuard([arguments] { LocalFree(arguments); });
        QCOMPARE(count, 7);
        QCOMPARE(QString::fromWCharArray(arguments[0]), QDir::toNativeSeparators(m_executable));
        QCOMPARE(QString::fromWCharArray(arguments[2]), api);
        QCOMPARE(QString::fromWCharArray(arguments[4]), profile);
        QCOMPARE(QString::fromWCharArray(arguments[5]), "--invite");
        QCOMPARE(QString::fromWCharArray(arguments[6]), invite);
    }

    void nativeRegistryDefaultValuesUseOnlyAnIsolatedTestKey() {
        const QString key = QStringLiteral("Software\\DriscordInviteProtocolTests\\") +
                            QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto cleanup =
            qScopeGuard([&key] { RegDeleteTreeW(HKEY_CURRENT_USER, reinterpret_cast<const wchar_t*>(key.utf16())); });
        QSettings registration(QStringLiteral("HKEY_CURRENT_USER\\") + key, QSettings::NativeFormat);
        InviteProtocol protocol(registration, *m_effectiveRegistration);
        QVERIFY(protocol.registerClient(m_executable, kApi, {}));
        wchar_t label[128] = {};
        DWORD labelBytes = sizeof(label);
        QCOMPARE(RegGetValueW(HKEY_CURRENT_USER,
                              reinterpret_cast<const wchar_t*>(key.utf16()),
                              nullptr,
                              RRF_RT_REG_SZ,
                              nullptr,
                              label,
                              &labelBytes),
                 ERROR_SUCCESS);
        QCOMPARE(QString::fromWCharArray(label), "URL:Driscord Invite Protocol");
        const QString commandKey = key + QStringLiteral("\\shell\\open\\command");
        wchar_t command[4096] = {};
        DWORD commandBytes = sizeof(command);
        QCOMPARE(RegGetValueW(HKEY_CURRENT_USER,
                              reinterpret_cast<const wchar_t*>(commandKey.utf16()),
                              nullptr,
                              RRF_RT_REG_SZ,
                              nullptr,
                              command,
                              &commandBytes),
                 ERROR_SUCCESS);
        QVERIFY(QString::fromWCharArray(command).endsWith(" --invite \"%1\""));
    }
#endif
};

int runInviteProtocolTests(int argc, char** argv) {
    TestInviteProtocol test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_invite_protocol.moc"
