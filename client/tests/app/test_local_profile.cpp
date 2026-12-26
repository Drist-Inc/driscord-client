#include "app/LocalProfile.h"
#include "driscord/client_build_config.hpp"
#include "storage/AudioSettingsStore.h"
#include "support/session_storage.h"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <string>

namespace {
    driscord::account::StoredSession
    storedSession(const std::string& token, const std::string& username, std::int64_t userId) {
        return {.refresh_token = token, .username = handlers::Username{username}, .user_id = handlers::UserId{userId}};
    }

    void savePreferences(const QString& keybind, const QString& camera, const QString& track) {
        QSettings settings;
        settings.setValue("keybinds/ToggleMute", keybind);
        settings.setValue("video/cameraDevice", camera);
        settings.setValue("updates/track", track);
    }
} // namespace

class TestLocalProfile : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_settingsRoot;

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("driscord-local-profile-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
    }

    void init() {
        m_settingsRoot = std::make_unique<QTemporaryDir>();
        QVERIFY(m_settingsRoot->isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsRoot->filePath("user"));
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsRoot->filePath("system"));
        QVERIFY(selectLocalProfile({}));
    }

    void cleanup() {
        selectLocalProfile({});
        m_settingsRoot.reset();
    }

    void validNames_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("default") << QString();
        QTest::newRow("one letter") << QStringLiteral("a");
        QTest::newRow("one number") << QStringLiteral("0");
        QTest::newRow("username") << QStringLiteral("alice");
        QTest::newRow("separators") << QStringLiteral("alice_2-test");
        QTest::newRow("maximum length") << QString(64, QLatin1Char('a'));
    }

    void validNames() {
        QFETCH(QString, name);
        QVERIFY(selectLocalProfile(QStringLiteral("previous")));
        QVERIFY(selectLocalProfile(name));
        const auto applicationName = QString::fromLatin1(driscord::kApplicationName);
        QCOMPARE(QCoreApplication::applicationName(),
                 name.isEmpty() ? applicationName : applicationName + QStringLiteral("-profile-") + name);
    }

    void invalidNamesLeaveTheCurrentProfileUntouched_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("uppercase") << QStringLiteral("Alice");
        QTest::newRow("leading underscore") << QStringLiteral("_alice");
        QTest::newRow("leading hyphen") << QStringLiteral("-alice");
        QTest::newRow("parent directory") << QStringLiteral("..");
        QTest::newRow("relative path") << QStringLiteral("../alice");
        QTest::newRow("slash") << QStringLiteral("alice/bob");
        QTest::newRow("backslash") << QStringLiteral("alice\\bob");
        QTest::newRow("dot") << QStringLiteral("alice.bob");
        QTest::newRow("space") << QStringLiteral("alice bob");
        QTest::newRow("unicode") << QString::fromUtf8("профиль");
        QTest::newRow("newline") << QStringLiteral("alice\n");
        QTest::newRow("tab") << QStringLiteral("alice\tbob");
        QTest::newRow("null") << QStringLiteral("alice") + QChar(0) + QStringLiteral("bob");
        QTest::newRow("too long") << QString(65, QLatin1Char('a'));
    }

    void invalidNamesLeaveTheCurrentProfileUntouched() {
        QFETCH(QString, name);
        QVERIFY(selectLocalProfile(QStringLiteral("alice")));
        const QString selected = QCoreApplication::applicationName();
        const QString settingsPath = QSettings().fileName();
        QVERIFY(!selectLocalProfile(name));
        QCOMPARE(QCoreApplication::applicationName(), selected);
        QCOMPARE(QSettings().fileName(), settingsPath);
    }

    void sessionsSettingsAndLogoutStayWithinTheSelectedProfile() {
        const auto legacy = storedSession("default-token", "default-user", 7);
        const auto alice = storedSession("alice-token", "alice", 42);
        const auto bob = storedSession("bob-token", "bob", 43);
        const QString defaultSettingsPath = QSettings().fileName();
        session_storage::save(legacy);
        driscord::media::AudioSettings defaultAudio;
        defaultAudio.master_volume = 0.3f;
        audio_settings_store::save(defaultAudio);
        savePreferences(QStringLiteral("Alt+F7"), QStringLiteral("default-camera"), QStringLiteral("stable"));

        QVERIFY(selectLocalProfile(QStringLiteral("alice")));
        QVERIFY(QSettings().fileName() != defaultSettingsPath);
        QVERIFY(!session_storage::load());
        QCOMPARE(audio_settings_store::load(), driscord::media::AudioSettings{});
        session_storage::save(alice);
        driscord::media::AudioSettings aliceAudio;
        aliceAudio.master_volume = 0.5f;
        audio_settings_store::save(aliceAudio);
        savePreferences(QStringLiteral("Alt+F8"), QStringLiteral("alice-camera"), QStringLiteral("beta"));
        const QString aliceSettingsPath = QSettings().fileName();

        QVERIFY(selectLocalProfile(QStringLiteral("bob")));
        QVERIFY(QSettings().fileName() != aliceSettingsPath);
        QVERIFY(!session_storage::load());
        QCOMPARE(audio_settings_store::load(), driscord::media::AudioSettings{});
        QVERIFY(!QSettings().contains("keybinds/ToggleMute"));
        QVERIFY(!QSettings().contains("video/cameraDevice"));
        QVERIFY(!QSettings().contains("updates/track"));
        session_storage::save(bob);
        QCOMPARE(session_storage::load(), std::optional(bob));
        session_storage::clear();
        QVERIFY(!session_storage::load());

        QVERIFY(selectLocalProfile(QStringLiteral("alice")));
        QCOMPARE(session_storage::load(), std::optional(alice));
        QCOMPARE(audio_settings_store::load(), aliceAudio);
        QCOMPARE(QSettings().value("keybinds/ToggleMute").toString(), QStringLiteral("Alt+F8"));
        QCOMPARE(QSettings().value("video/cameraDevice").toString(), QStringLiteral("alice-camera"));
        QCOMPARE(QSettings().value("updates/track").toString(), QStringLiteral("beta"));

        QVERIFY(selectLocalProfile({}));
        QCOMPARE(QSettings().fileName(), defaultSettingsPath);
        QCOMPARE(session_storage::load(), std::optional(legacy));
        QCOMPARE(audio_settings_store::load(), defaultAudio);
        QCOMPARE(QSettings().value("keybinds/ToggleMute").toString(), QStringLiteral("Alt+F7"));
        QCOMPARE(QSettings().value("video/cameraDevice").toString(), QStringLiteral("default-camera"));
        QCOMPARE(QSettings().value("updates/track").toString(), QStringLiteral("stable"));

        QVERIFY(selectLocalProfile(QStringLiteral("bob")));
        QVERIFY(!session_storage::load());
    }

    void cacheLogsAndFallbackUpdatesHaveDistinctDirectories() {
        const auto directories = [] {
            return QStringList{
                QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath("http"),
                QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("logs"),
                QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath("updates"),
                QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("cef"),
            };
        };
        const QStringList defaultDirectories = directories();
        QVERIFY(selectLocalProfile(QStringLiteral("alice")));
        const QStringList aliceDirectories = directories();
        QVERIFY(selectLocalProfile(QStringLiteral("bob")));
        const QStringList bobDirectories = directories();
        for (qsizetype index = 0; index < defaultDirectories.size(); ++index) {
            QVERIFY(!defaultDirectories[index].isEmpty());
            QVERIFY(aliceDirectories[index] != defaultDirectories[index]);
            QVERIFY(bobDirectories[index] != defaultDirectories[index]);
            QVERIFY(aliceDirectories[index] != bobDirectories[index]);
        }
        QVERIFY(selectLocalProfile({}));
        QCOMPARE(directories(), defaultDirectories);
    }
};

QTEST_GUILESS_MAIN(TestLocalProfile)
#include "test_local_profile.moc"
