#include "app/AppConfig.h"
#include "driscord/client_build_config.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

namespace {
#ifdef Q_OS_WIN
    constexpr auto kConfigHome = "LOCALAPPDATA";
#else
    constexpr auto kConfigHome = "XDG_CONFIG_HOME";
#endif
    const QString kStorageDir = QString::fromLatin1(driscord::kStorageName);

    class ConfigDirectory {
    public:
        ConfigDirectory()
            : m_hadConfigHome(qEnvironmentVariableIsSet(kConfigHome))
            , m_previousConfigHome(qgetenv(kConfigHome))
            , m_previousWorkingDirectory(QDir::currentPath()) {
            qputenv(kConfigHome, m_directory.path().toUtf8());
            QDir::setCurrent(m_directory.path());
        }

        ~ConfigDirectory() {
            QDir::setCurrent(m_previousWorkingDirectory);
            if (m_hadConfigHome)
                qputenv(kConfigHome, m_previousConfigHome);
            else
                qunsetenv(kConfigHome);
        }

        bool valid() const { return m_directory.isValid(); }

        bool write(const QString& relativePath, const QByteArray& content) const {
            const QString path = m_directory.filePath(relativePath);
            if (!QDir().mkpath(QFileInfo(path).absolutePath()))
                return false;
            QFile config(path);
            return config.open(QFile::WriteOnly) && config.write(content) == content.size();
        }

    private:
        QTemporaryDir m_directory;
        bool m_hadConfigHome;
        QByteArray m_previousConfigHome;
        QString m_previousWorkingDirectory;
    };
} // namespace

class TestAppConfig : public QObject {
    Q_OBJECT

private slots:
    void defaultsAreApplicationSettingsOnly() {
        AppConfig cfg;
        QCOMPARE(cfg.screenFps, 60);
    }

    void loadReadsUserSettingsFromPlatformDirectory() {
        ConfigDirectory directory;
        QVERIFY(directory.valid());
        QVERIFY(directory.write(kStorageDir + "/config.json",
                                "{\n"
                                "  \"server\": \"wss:\\/\\/ignored.example\",\n"
                                "  \"api\": \"https:\\/\\/ignored.example\",\n"
                                "  \"screen_fps\": 30,\n"
                                "  \"stun_servers\": [\"stun:stun.example:3478\"]\n"
                                "}\n"));
        QCOMPARE(AppConfig::load().screenFps, 30);
    }

    void malformedConfigWarnsAndUsesDefaults() {
        ConfigDirectory directory;
        QVERIFY(directory.valid());
        QVERIFY(directory.write(kStorageDir + "/config.json", "{ \"screen_fps\": 30, \"stun_servers\": ["));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("config\\.json is not valid JSON")));
        QCOMPARE(AppConfig::load().screenFps, 60);
    }

    void namedProfilesReadTheirOwnConfiguration() {
        ConfigDirectory directory;
        QVERIFY(directory.valid());
        QVERIFY(directory.write(kStorageDir + "/config.json",
                                "{\"screen_fps\":15,\"update_url\":\"https://shared.test\"}"));
        QVERIFY(directory.write("config.json", "{\"screen_fps\":240,\"update_url\":\"https://cwd.test\"}"));
        QVERIFY(
            directory.write(kStorageDir + "/profiles/alice/config.json",
                            "{\"screen_fps\":30,\"update_url\":\"https://alice.test\",\"update_channel\":\"beta\"}"));
        QVERIFY(directory.write(
            kStorageDir + "/profiles/bob/config.json",
            "{\"screen_fps\":120,\"update_url\":\"https://bob.test\",\"update_public_key\":\"bob-key\"}"));

        const AppConfig alice = AppConfig::load(QStringLiteral("alice"));
        QCOMPARE(alice.screenFps, 30);
        QCOMPARE(alice.updateUrl, QStringLiteral("https://alice.test"));
        QCOMPARE(alice.updateChannel, QStringLiteral("beta"));
        QVERIFY(alice.updatePublicKey.isEmpty());
        const AppConfig bob = AppConfig::load(QStringLiteral("bob"));
        QCOMPARE(bob.screenFps, 120);
        QCOMPARE(bob.updateUrl, QStringLiteral("https://bob.test"));
        QCOMPARE(bob.updatePublicKey, QStringLiteral("bob-key"));
        QVERIFY(bob.updateChannel.isEmpty());
        QCOMPARE(AppConfig::load().screenFps, 15);
    }

    void defaultPlatformConfigTakesPrecedenceOverProductionWorkingDirectoryFallback() {
        ConfigDirectory directory;
        QVERIFY(directory.valid());
        QVERIFY(directory.write(kStorageDir + "/config.json", "{\"screen_fps\":30}"));
        QVERIFY(directory.write("config.json", "{\"screen_fps\":120}"));

        QCOMPARE(AppConfig::load().screenFps, 30);
    }

    void missingNamedProfileDoesNotReadSharedOrWorkingDirectoryConfiguration() {
        ConfigDirectory directory;
        QVERIFY(directory.valid());
        QVERIFY(directory.write(kStorageDir + "/config.json",
                                "{\"screen_fps\":30,\"update_url\":\"https://shared.test\"}"));
        QVERIFY(directory.write("config.json", "{\"screen_fps\":120,\"update_channel\":\"beta\"}"));
        QVERIFY(directory.write("driscord.json", "{\"screen_fps\":240,\"update_public_key\":\"cwd-key\"}"));
        const AppConfig cfg = AppConfig::load(QStringLiteral("alice"));
        QCOMPARE(cfg.screenFps, 60);
        QVERIFY(cfg.updateUrl.isEmpty());
        QVERIFY(cfg.updateChannel.isEmpty());
        QVERIFY(cfg.updatePublicKey.isEmpty());
    }

    void defaultProfileKeepsWorkingDirectoryFallback_data() {
        QTest::addColumn<QString>("filename");
        if (kStorageDir == QLatin1String("driscord"))
            QTest::newRow("production config.json") << QStringLiteral("config.json");
        QTest::newRow("environment config") << kStorageDir + QStringLiteral(".json");
    }

    void defaultProfileKeepsWorkingDirectoryFallback() {
        QFETCH(QString, filename);
        ConfigDirectory directory;
        QVERIFY(directory.valid());
        QVERIFY(directory.write(filename, "{\"screen_fps\":30}"));
        QCOMPARE(AppConfig::load().screenFps, 30);
        QCOMPARE(AppConfig::load(QString()).screenFps, 30);
    }

    void testingBuildIgnoresProductionWorkingDirectoryFallbacks() {
        if (kStorageDir != QLatin1String("driscord-testing"))
            QSKIP("testing-only configuration isolation");

        ConfigDirectory directory;
        QVERIFY(directory.valid());
        QVERIFY(directory.write("config.json", "{\"screen_fps\":120}"));
        QVERIFY(directory.write("driscord.json", "{\"screen_fps\":240}"));

        QCOMPARE(AppConfig::load().screenFps, 60);
        QCOMPARE(AppConfig::load(QString()).screenFps, 60);
    }
};

QTEST_APPLESS_MAIN(TestAppConfig)
#include "test_app_config.moc"
