#include "activities/Activities.h"
#include "api/ProxyManager.h"
#include "api/ProxyVersionCatalog.h"
#include "api/ServerRoute.h"
#include "api/gen/schemas.hpp"
#include "app/AppConfig.h"
#include "app/Application.h"
#include "app/CrashSentinel.h"
#include "app/LanguageSettings.h"
#include "app/LogExporter.h"
#include "app/ServerSelection.h"
#include "calls/CallEngine.h"
#include "core/support/minisign_signer.hpp"
#include "driscord/client_build_config.hpp"
#include "driscord/version.hpp"
#include "media/AudioEngine.h"
#include "session/AuthManager.h"
#include "storage/SecretStore.h"
#include "support/auth_harness.h"
#include "support/fs_helpers.h"
#include "support/http_fixture.h"
#include "support/session_storage.h"
#include "update/UpdateManager.h"
#include "window/SystemTray.h"

#include <QCloseEvent>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QWindow>

#include <algorithm>
#include <limits>
#include <optional>

using Screen = Application::Screen;
using test_support::HttpRequest;
using test_support::HttpResponse;

namespace {

    struct ScriptedApi {
        ScriptedApi() {
            http.setHandler([this](const HttpRequest& request) { return respond(request); });
        }

        HttpResponse respond(const HttpRequest& request) const {
            if (request.path == "/auth/refresh")
                return refresh;
            if (request.path == "/auth/login")
                return login.value_or(
                    test_support::tokenResponse(QStringLiteral("acc-login"), QStringLiteral("ref-login"), loginUserId));
            if (request.path == "/users/42")
                return account42;
            if (request.path == "/users/43")
                return account43;
            if (request.path == "/servers")
                return servers;
            if (request.path == "/servers/1" && server1)
                return *server1;
            if (request.path == "/servers/1/channels/10/livekit-token" && livekitToken)
                return *livekitToken;
            if (request.path == "/servers/1/channels/10/activities") {
                if (request.method == "POST" && activityLaunch)
                    return *activityLaunch;
                if (activities)
                    return *activities;
            }
            if (request.method == "DELETE" && request.path.startsWith("/servers/1/channels/10/activities/"))
                return {.status = 204};
            return {};
        }

        bool asked(const QByteArray& path) const {
            return std::any_of(http.requests().cbegin(), http.requests().cend(), [&path](const HttpRequest& request) {
                return request.path == path;
            });
        }

        qsizetype count(const QByteArray& path) const {
            return std::ranges::count(http.requests(), path, &HttpRequest::path);
        }

        void enableVoiceServer() {
            auto doc = test_support::server(1,
                                            "Home",
                                            handlers::Role::Owner,
                                            {test_support::channel(10, "voice")},
                                            {test_support::user(42, "alice", 1, "Alice")});
            handlers::ServerSummary summary{
                .id = doc.id,
                .name = doc.name,
                .role = doc.role,
                .owner_id = doc.owner_id,
                .authorization_mode = doc.authorization_mode,
                .permissions = doc.permissions,
                .avatar_url = {},
                .version = doc.version,
                .tag = doc.tag,
            };
            servers = {
                .body = QByteArray::fromStdString(driscord::api::write(std::vector<handlers::ServerSummary>{summary}))};
            server1 = HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(doc))};
            livekitToken = HttpResponse{.hold = true};
            activities = HttpResponse{
                .body = QByteArray::fromStdString(
                    driscord::api::write(handlers::ActivityList{.apps = {{.app_id = "board", .name = "Board game"}}})),
            };
            activityLaunch = HttpResponse{
                .body = QByteArray::fromStdString(driscord::api::write(handlers::ActivityLaunch{
                    .activity_id = "activity-one",
                    .app_id = "board",
                    .app_name = "Board game",
                    .url = "https://apps.example.test/board/index.html",
                    .origin = "https://apps.example.test",
                    .sdk_version = 1,
                })),
            };
        }

        test_support::HttpFixture http;
        HttpResponse refresh{.status = 401, .body = R"({"detail":"expired"})"};
        std::optional<HttpResponse> login;
        HttpResponse account42 = test_support::accountResponse();
        HttpResponse account43 = test_support::accountResponse(43, QStringLiteral("bob"));
        HttpResponse servers{.body = "[]"};
        std::optional<HttpResponse> server1;
        std::optional<HttpResponse> livekitToken;
        std::optional<HttpResponse> activities;
        std::optional<HttpResponse> activityLaunch;
        int loginUserId = 42;
    };

    class ScopedEnvVar {
    public:
        ScopedEnvVar(const char* name, const std::optional<QByteArray>& value)
            : m_name(name)
            , m_previous(qgetenv(name)) {
            if (value)
                qputenv(m_name, *value);
            else
                qunsetenv(m_name);
        }

        ~ScopedEnvVar() {
            if (m_previous.isNull())
                qunsetenv(m_name);
            else
                qputenv(m_name, m_previous);
        }

    private:
        const char* m_name;
        QByteArray m_previous;
    };

    void drainEvents() {
        QEventLoop loop;
        QTimer::singleShot(0, &loop, &QEventLoop::quit);
        loop.exec();
    }

    void connectVoiceCall(Application& app, const ScriptedApi& api) {
        QTRY_VERIFY(api.asked("/servers/1/channels/10/livekit-token"));
        drainEvents();
        auto* engine = app.findChild<CallEngine*>();
        QVERIFY(engine);
        auto* call = app.session()->call();
        QVERIFY(call);
        emit engine->stateChanged(call->id(),
                                  driscord::call::Phase{driscord::call::Connected{}},
                                  handlers::ServerId{1},
                                  handlers::ChannelId{10},
                                  std::nullopt);
        QTRY_VERIFY(call->connected());
    }

    handlers::ActivityUpdateFrame runningBoardActivity() {
        return {
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{10},
            .activity =
                handlers::ActivitySummary{
                    .activity_id = "activity-one",
                    .app_id = "board",
                    .app_name = "Board game",
                    .participant_count = 1,
                    .participant_user_ids = {handlers::UserId{7}},
                },
        };
    }

    QByteArray fakeAppImageBytes() {
        QByteArray bytes = QByteArrayLiteral("\x7f"
                                             "ELF\x02\x01\x01\x00"
                                             "AI\x02\x00");
        bytes.append(2048, 'x');
        return bytes;
    }

    struct SignedAppImageFeed {
        test_support::MinisignKeyPair key = test_support::MinisignKeyPair::generate();
        test_support::HttpFixture http;
        QByteArray manifest;
        QByteArray signature;
        QByteArray image;
        QString fileName;
        bool holdPayload = false;

        explicit SignedAppImageFeed(const QString& version) {
            image = fakeAppImageBytes();
            fileName = QStringLiteral("driscord-client-%1-linux-x86_64.AppImage").arg(version);
            manifest = QByteArray::fromStdString(test_support::update_manifest(version.toStdString(),
                                                                               fileName.toStdString(),
                                                                               image.toStdString(),
                                                                               "stable",
                                                                               false,
                                                                               "linux/amd64",
                                                                               driscord::kUpdateProject));
            signature = QByteArray::fromStdString(key.sign_content(manifest.toStdString()));
            http.setHandler([this, version](const HttpRequest& request) -> HttpResponse {
                if (request.path == "/stable/linux-amd64/latest.json")
                    return {200, manifest, "application/json"};
                if (request.path == "/stable/linux-amd64/latest.json.minisig")
                    return {200, signature, "text/plain"};
                if (request.path == "/stable/linux-amd64/" + version.toUtf8() + "/" + fileName.toUtf8()) {
                    if (holdPayload)
                        return {.status = 200, .body = {}, .contentType = "application/octet-stream", .hold = true};
                    return {200, image, "application/octet-stream"};
                }
                return {404, {}, "text/plain"};
            });
        }
    };

    struct Told {
        explicit Told(Application& app) {
            QObject::connect(&app, &Application::sessionChanged, &app, [this, &app] {
                said << (app.session() ? QStringLiteral("session") : QStringLiteral("no session"));
            });
            QObject::connect(&app, &Application::screenChanged, &app, [this, &app] {
                said << QString::fromLatin1(QMetaEnum::fromType<Screen>().valueToKey(int(app.screen())));
            });
        }

        QStringList said;
    };

} // namespace

class TestApplication : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("application-test");
    }

    void init() {
        QSettings().setValue("interface/language", "en");
        session_storage::clear();
        QSettings().remove("layout");
        QSettings().remove("interface/scale");
        QSettings().remove("notifications");
        QSettings().remove("audio/ownVoice");
        QSettings().remove("audio/outputVolume");
        QSettings().remove("audio/activities");
        QSettings().remove("updates");
    }

    void crashConsentBelongsToFirstAccount_data() {
        QTest::addColumn<bool>("firstEnabled");
        QTest::newRow("both-disabled-then-account-switch") << false;
        QTest::newRow("first-account-opted-in") << true;
    }

    void crashConsentBelongsToFirstAccount() {
        QFETCH(bool, firstEnabled);
        QTemporaryDir directory;
        QFile file(directory.filePath("run"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray data = "version=1.2.3\nstart_utc_ms=1700000000000\npid=123\nsignal=SIGABRT\n";
        QCOMPARE(file.write(data), data.size());
        QVERIFY(file.flush());
        QVERIFY(file.setFileTime(QDateTime::fromMSecsSinceEpoch(1700000005000), QFileDevice::FileModificationTime));
        file.close();
        CrashSentinel sentinel(file.fileName());
        ScriptedApi api;
        const auto origin = api.http.baseUrl();
        const auto digest =
            QCryptographicHash::hash(SecretStore::canonicalOrigin(origin).toUtf8(), QCryptographicHash::Sha256).toHex();
        const auto group = QStringLiteral("network/apiOrigins/") + QString::fromLatin1(digest) + "/telemetry";
        QSettings settings;
        const auto cleanup = qScopeGuard([&] { settings.remove(group); });
        settings.setValue(group + "/enabled/7", firstEnabled);
        settings.setValue(group + "/enabled/7/media", false);
        settings.setValue(group + "/enabled/8", true);
        Application app(AppConfig{}, origin, session_storage::port());
        auto* logs = app.findChild<LogExporter*>();
        QVERIFY(logs);
        logs->setTelemetryAccount(group + "/enabled/7");
        QCOMPARE(logs->telemetryEnabled(), firstEnabled);
        QVERIFY(!logs->mediaTelemetryEnabled());
        if (!firstEnabled) {
            logs->setTelemetryAccount(group + "/enabled/8");
            QVERIFY(logs->telemetryEnabled());
        }
        const auto queue = settings.value(group + "/queue/" + QString::number(app.auth()->userId())).toByteArray();
        QVERIFY(!CrashSentinel::takePendingReport(true));
        if (!firstEnabled) {
            QVERIFY(queue.isEmpty());
            return;
        }
        const auto batches = driscord::api::parse<std::vector<handlers::TelemetryBatch>>(queue.toStdString());
        QVERIFY(batches);
        QCOMPARE(batches->size(), 1u);
        const auto& batch = batches->front();
        QCOMPARE(batch.client_version, std::string("1.2.3"));
        QCOMPARE(batch.events.size(), 1u);
        QCOMPARE(batch.events.front().kind, std::string("client.crash"));
        QCOMPARE(batch.events.front().utc_ms, 1700000005000LL);
        QCOMPARE(batch.events.front().duration_ms, 5000);
    }

    void interfaceScalePersistsWithoutReplacingTheSessionAndRejectsInvalidValues() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Screen::Main);
        const auto* session = app.session();
        QSignalSpy changed(&app, &Application::uiScaleChanged);
        QCOMPARE(app.uiScale(), 1.0);
        app.setUiScale(1.5);
        QCOMPARE(app.uiScale(), 1.5);
        QCOMPARE(QSettings().value("interface/scale").toDouble(), 1.5);
        for (const auto value :
             {1.5, 0.0, 0.79, 1.51, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
            app.setUiScale(value);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(app.uiScale(), 1.5);
        QCOMPARE(app.session(), session);
        app.setUiScale(0.8);
        QCOMPARE(app.uiScale(), 0.8);
        QCOMPARE(changed.count(), 2);
        // uiScale() reads the in-memory cache rather than re-reading QSettings; a corrupted stored value falls back on
        // load.
        QSettings().setValue("interface/scale", "corrupted");
        QCOMPARE(app.uiScale(), 0.8);
        Application reloaded(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QCOMPARE(reloaded.uiScale(), 1.0);
    }

    void changingLanguagePreservesTheLoggedInSession() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Screen::Main);
        auto* session = app.session();
        QVERIFY(session);
        auto* language = app.findChild<LanguageSettings*>();
        QVERIFY(language);
        QSignalSpy sessions(&app, &Application::sessionChanged);
        QSignalSpy screens(&app, &Application::screenChanged);
        language->setLanguage("ru");
        QCOMPARE(QCoreApplication::translate("GeneralSettingsPage", "General"), QStringLiteral("Общие"));
        language->setLanguage("en");
        QCOMPARE(QCoreApplication::translate("GeneralSettingsPage", "General"), QStringLiteral("General"));
        QCOMPARE(app.session(), session);
        QCOMPARE(app.screen(), Screen::Main);
        QCOMPARE(sessions.count(), 0);
        QCOMPARE(screens.count(), 0);
    }

    void activityAudioSuppressionTracksDeafenAndSilentOutputButNotMicrophoneMute() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session());
        auto* engine = app.findChild<CallEngine*>();
        QVERIFY(engine);
        auto* audio = engine->audio();
        QVERIFY(audio);
        auto* activities = app.session()->activities();
        QVERIFY(activities);
        QVERIFY(!activities->audioSuppressed());

        audio->toggleMute();
        QTRY_COMPARE(audio->voice(), VoiceMode::Muted);
        QVERIFY(!activities->audioSuppressed());
        QVERIFY(!activities->audioMuted());

        audio->toggleDeafen();
        QTRY_COMPARE(audio->voice(), VoiceMode::Deafened);
        QTRY_VERIFY(activities->audioSuppressed());
        audio->toggleDeafen();
        QTRY_COMPARE(audio->voice(), VoiceMode::Muted);
        QTRY_VERIFY(!activities->audioSuppressed());
        audio->toggleMute();
        QTRY_COMPARE(audio->voice(), VoiceMode::Active);

        audio->setMasterVolume(0);
        QTRY_VERIFY(activities->audioSuppressed());
        audio->setMasterVolume(0.5);
        QTRY_VERIFY(!activities->audioSuppressed());
        QVERIFY(!activities->audioMuted());
        QVERIFY(!QSettings().contains(QStringLiteral("audio/activities/1:10/muted")));
    }

    void notificationModesDefaultToAllAndPreserveAnExplicitLegacyOptOut() {
        ScriptedApi api;
        {
            Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
            QCOMPARE(app.findChild<SystemTray*>()->notificationMode(), SystemTray::NotificationMode::All);
        }
        QSettings().setValue("notifications/enabled", false);
        {
            Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
            auto* tray = app.findChild<SystemTray*>();
            QCOMPARE(tray->notificationMode(), SystemTray::NotificationMode::None);
            tray->setNotificationMode(SystemTray::NotificationMode::Mentions);
        }
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QCOMPARE(app.findChild<SystemTray*>()->notificationMode(), SystemTray::NotificationMode::Mentions);
    }

    void doNotDisturbSuppressesMessagesPokesAndCalls() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        auto* tray = app.findChild<SystemTray*>();
        QVERIFY(tray);
        QSignalSpy directs(tray, &SystemTray::directShown);
        QSignalSpy groups(tray, &SystemTray::groupShown);
        QSignalSpy channels(tray, &SystemTray::channelShown);
        QSignalSpy pokes(tray, &SystemTray::pokeShown);
        QSignalSpy calls(tray, &SystemTray::callShown);
        QSignalSpy quiet(tray, &SystemTray::doNotDisturbChanged);
        tray->setDoNotDisturb(true);
        QCOMPARE(quiet.count(), 1);
        tray->showDirect(7, "Direct", "Message", {});
        tray->showGroup(8, "Group", "Message", {});
        tray->showChannel(1, 12, "Channel", "Message");
        tray->showPoke(7, "Sender", "Poke", {});
        tray->showCall(9, "Incoming", 1000);
        tray->showOutgoingCall(10, 1000);
        QCOMPARE(directs.count(), 0);
        QCOMPARE(groups.count(), 0);
        QCOMPARE(channels.count(), 0);
        QCOMPARE(pokes.count(), 0);
        QCOMPARE(calls.count(), 0);
        tray->stopCall(9);
        tray->setDoNotDisturb(false);
        QCOMPARE(quiet.count(), 2);
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
        tray->showDirect(7, "Direct", "Message", {});
        QCOMPARE(directs.count(), 1);
#endif
    }

    void doNotDisturbRestoresFromAccountAndClearsOnLogoutAndAccountChange() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        auto account = QJsonDocument::fromJson(api.account42.body).object();
        account.insert(QStringLiteral("visibility"), QStringLiteral("do_not_disturb"));
        api.account42.body = QJsonDocument(account).toJson(QJsonDocument::Compact);

        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        auto* tray = app.findChild<SystemTray*>();
        QVERIFY(tray);
        QTRY_COMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session());
        QCOMPARE(app.session()->profile()->id(), 42);
        QVERIFY(tray->doNotDisturb());

        auto* auth = app.findChild<AuthManager*>();
        QVERIFY(auth);
        auth->logout();
        QTRY_COMPARE(app.screen(), Screen::Login);
        QVERIFY(!tray->doNotDisturb());

        api.loginUserId = 43;
        auth->login(QStringLiteral("bob"), QStringLiteral("password"));
        QTRY_COMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session());
        QCOMPARE(app.session()->profile()->id(), 43);
        QVERIFY(!tray->doNotDisturb());
    }

    void anApiUrlOverrideIsAnHttpOrigin_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("parsed");
        QTest::newRow("https") << "https://driscord-go.example.org" << "https://driscord-go.example.org";
        QTest::newRow("trailing slash") << "https://driscord-go.example.org/" << "https://driscord-go.example.org";
        QTest::newRow("bare host") << "driscord-go.example.org" << "https://driscord-go.example.org";
        QTest::newRow("bare host with port") << "localhost:9003" << "https://localhost:9003";
        QTest::newRow("http with port") << "http://localhost:9003" << "http://localhost:9003";
        QTest::newRow("empty") << "" << "";
        QTest::newRow("no host") << "https://" << "";
        QTest::newRow("other scheme") << "ftp://example.org" << "";
        QTest::newRow("path") << "https://example.org/api" << "";
        QTest::newRow("credentials") << "https://user:secret@example.org" << "";
        QTest::newRow("query") << "https://example.org?next=1" << "";
        QTest::newRow("space") << "https://exa mple.org" << "";
    }

    void anApiUrlOverrideIsAnHttpOrigin() {
        QFETCH(QString, text);
        QFETCH(QString, parsed);
        QCOMPARE(Application::parseApiBaseUrl(text).value_or(QString()), parsed);
    }

    void manualChoiceWinsOverOutstandingAutomaticProbes() {
        const auto origin = QStringLiteral("https://pending-probes.test");
        const auto group = QStringLiteral("test/pending-probes");
        QSettings settings;
        const auto cleanup = qScopeGuard([&] { settings.remove(group); });
        settings.setValue(group + "/serverSelection", "auto");
        settings.setValue(
            group + "/serverDirectory",
            QByteArray(
                R"({"servers":[{"id":"one","label":"A","address":"198.51.100.11"},{"id":"two","label":"B","address":"198.51.100.12"}]})"));
        QNetworkAccessManager network;
        auto route = std::make_shared<ServerRoute>(QUrl(origin));
        ServerSelection servers(origin, group, route, &network, nullptr);
        QSignalSpy ready(&servers, &ServerSelection::routeReady);
        QSignalSpy changed(&servers, &ServerSelection::addressChanged);
        servers.start();
        const auto pending = network.findChildren<QNetworkReply*>();
        QCOMPARE(pending.size(), 2);
        QCOMPARE(ready.count(), 0);
        servers.select(QStringLiteral("two"));
        for (auto* reply : pending) reply->abort();
        QCOMPARE(servers.selection(), QStringLiteral("two"));
        QCOMPARE(route->address(), QHostAddress(QStringLiteral("198.51.100.12")));
        QCOMPARE(changed.count(), 1);
        servers.select(QStringLiteral("one"));
        QCOMPARE(changed.count(), 2);
        QCOMPARE(ready.count(), 1);
    }

    void restoreWaitsForCompatibilityAndRunsOnce() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        api.http.setHandler([&api](const HttpRequest& request) {
            if (request.path == "/auth/client-compatibility")
                return HttpResponse{.body = R"({"minimum_version":"","max_age_seconds":60})", .delayMs = 100};
            return api.respond(request);
        });
        AppConfig config;
        config.prepareUpdatesBeforeAuth = true;
        Application app(config, api.http.baseUrl(), session_storage::port());
        QTRY_VERIFY(api.asked("/auth/client-compatibility"));
        QVERIFY(!api.asked("/auth/refresh"));
        QTRY_COMPARE(app.screen(), Screen::Main);
        QCOMPARE(std::ranges::count(api.http.requests(), QByteArray("/auth/refresh"), &HttpRequest::path), 1);
    }

    void switchingFromApplicationProxyToCallsOnlyLinkRefreshesCompatibility() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && defined(Q_PROCESSOR_X86_64)
        ScriptedApi api;
        AppConfig config;
        config.prepareUpdatesBeforeAuth = true;
        Application app(config, api.http.baseUrl(), session_storage::port());
        QTRY_VERIFY(api.asked("/auth/client-compatibility"));
        const QVariantMap manual{{"type", "http"}, {"host", "127.0.0.1"}, {"port", 1}, {"allTraffic", true}};
        QVERIFY(app.saveCallProxy(manual, {}, {}).isEmpty());
        // Qt bypasses the proxy for loopback. Account for the request made on the first change.
        QTRY_COMPARE(api.count("/auth/client-compatibility"), 2);
        const QVariantMap link{{"type", "link"}, {"allTraffic", false}, {"link", "hy2://example@127.0.0.1:443"}};
        QVERIFY(app.saveCallProxy(link, {}, {}).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(api.count("/auth/client-compatibility"), 3, 1500);
        for (const auto& saved : app.savedProxies())
            QVERIFY(app.removeCallProxy(saved.toMap().value("id").toString()).isEmpty());
#endif
    }

    void lostProxyCredentialsCanBeReplaced_data() {
        QTest::addColumn<bool>("missing");
        QTest::newRow("missing-file") << true;
        QTest::newRow("previous-revision") << false;
    }

    void lostProxyCredentialsCanBeReplaced() {
        QFETCH(bool, missing);
        const auto origin = QStringLiteral("https://proxy-recovery.test");
        const auto digest =
            QCryptographicHash::hash(SecretStore::canonicalOrigin(origin).toUtf8(), QCryptographicHash::Sha256).toHex();
        const auto group = QStringLiteral("network/apiOrigins/") + QString::fromLatin1(digest);
        const auto key = group + "/callProxy";
        const auto path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/proxies/" +
                          QString::fromLatin1(digest) + ".json";
        QSettings settings;
        const auto before = settings.value(key);
        const auto cleanup = qScopeGuard([&] {
            if (before.isValid())
                settings.setValue(key, before);
            else
                settings.remove(key);
            QFile::remove(path);
        });
        settings.remove(key);
        QFile::remove(path);
        QByteArray previous;
        QString id;
        {
            Application app(AppConfig{}, origin, session_storage::port());
            const QVariantMap manual{{"type", "socks5"},
                                     {"host", "127.0.0.1"},
                                     {"port", "1080"},
                                     {"authenticate", true},
                                     {"allTraffic", true}};
            QVERIFY(app.saveCallProxy(manual, "alice", "old").isEmpty());
            const auto profile = app.callProxySettings();
            id = profile.value("id").toString();
            QTRY_VERIFY(ProxyProfiles(group).contains(id));
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            previous = file.readAll();
            file.close();
            QVERIFY(app.saveCallProxy(profile, "alice", "new").isEmpty());
            QTRY_VERIFY(ProxyProfiles(group).credentials(id).value_or(driscord::media::CallProxy{}).password == "new");
        }
        // Recreate a missing file or an interrupted write that left the old JSON on disk.
        if (missing) {
            QVERIFY(QFile::remove(path));
        } else {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(previous), previous.size());
        }
        Application restarted(AppConfig{}, origin, session_storage::port());
        const auto recovery = restarted.callProxySettings();
        QVERIFY(recovery.value("needsCredentials").toBool());
        QVERIFY(!recovery.contains("id"));
        QVERIFY(restarted.savedProxies().isEmpty());
        QCOMPARE(QNetworkProxy::applicationProxy().port(), 1);
        auto stale = recovery;
        stale["id"] = id;
        QVERIFY(!restarted.checkCallProxy(stale, {}, {}).isEmpty());
        QVERIFY(!restarted.saveCallProxy(stale, {}, {}).isEmpty());
        QVERIFY(!restarted.saveCallProxy(recovery, {}, {}).isEmpty());
        QVERIFY(restarted.saveCallProxy(recovery, "alice", "replacement").isEmpty());
        const auto savedId = restarted.callProxySettings().value("id").toString();
        QVERIFY(!savedId.isEmpty());
        QCOMPARE(QNetworkProxy::applicationProxy().password(), "replacement");
        QTRY_VERIFY(ProxyProfiles(group).credentials(savedId).value_or(driscord::media::CallProxy{}).password ==
                    "replacement");
    }

    void proxyProfilesSurviveRestartAndKeepCredentialsOutOfQml() {
        const auto origin = QStringLiteral("https://proxy-settings.test");
        const auto digest =
            QCryptographicHash::hash(SecretStore::canonicalOrigin(origin).toUtf8(), QCryptographicHash::Sha256).toHex();
        const auto key = QStringLiteral("network/apiOrigins/") + QString::fromLatin1(digest) + "/callProxy";
        QSettings settings;
        const auto before = settings.value(key);
        const auto restore = qScopeGuard([&] {
            if (before.isValid())
                settings.setValue(key, before);
            else
                settings.remove(key);
        });
        settings.remove(key);
        const auto path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/proxies/" +
                          QString::fromLatin1(digest) + ".json";
        QFile::remove(path);
        const auto cleanup = qScopeGuard([&] { QFile::remove(path); });
        QVariantMap manual{{"type", "socks5"}, {"host", "bücher.example"}, {"port", "1080"}, {"authenticate", true}};
        QVariantMap expected{{"type", "socks5"},
                             {"allTraffic", false},
                             {"host", "xn--bcher-kva.example"},
                             {"port", "1080"},
                             {"authenticate", true}};
        {
            Application app(AppConfig{}, origin, session_storage::port());
            QVERIFY(app.callProxySettings().isEmpty());
            QSignalSpy changed(&app, &Application::callProxyChanged);
            QVERIFY(app.saveCallProxy(manual, "alice", "not-for-disk").isEmpty());
            QCOMPARE(changed.count(), 1);
            const auto id = app.callProxySettings().value("id").toString();
            QVERIFY(!id.isEmpty());
            manual["id"] = id;
            expected["id"] = id;
            expected["name"] = "xn--bcher-kva.example:1080";
            QCOMPARE(app.callProxySettings(), expected);
            QCOMPARE(app.savedProxies(), QVariantList{expected});
            auto persisted = settings.value(key).toMap();
            QVERIFY(!persisted.take("revision").toString().isEmpty());
            QCOMPARE(persisted, expected);
            QTRY_VERIFY(QFile::exists(path));
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QVERIFY(file.readAll().contains("not-for-disk"));
#ifndef Q_OS_WIN
            QVERIFY(!(file.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
#endif
            QVERIFY(!app.saveCallProxy(manual, "alice", {}).isEmpty());
            QVERIFY(!app.saveCallProxy(manual, QString(128, u'я'), "password").isEmpty());
            const QVariantMap changes{{"host", "other.test"}, {"port", "8080"}, {"type", "http"}};
            for (const auto& [field, value] : changes.asKeyValueRange()) {
                auto otherEndpoint = manual;
                otherEndpoint[field] = value;
                QVERIFY(!app.saveCallProxy(otherEndpoint, {}, {}).isEmpty());
            }
            QCOMPARE(changed.count(), 1);
            QCOMPARE(app.callProxySettings(), expected);

            auto allTraffic = manual;
            allTraffic["allTraffic"] = true;
            QVERIFY(app.saveCallProxy(allTraffic, {}, {}).isEmpty());
            auto expectedAll = expected;
            expectedAll["allTraffic"] = true;
            QCOMPARE(app.callProxySettings(), expectedAll);
            persisted = settings.value(key).toMap();
            QVERIFY(!persisted.take("revision").toString().isEmpty());
            QCOMPARE(persisted, expectedAll);
            QTRY_COMPARE(ProxyProfiles(key.chopped(10)).entries(), QVariantList{expectedAll});
        }
        {
            Application other(AppConfig{}, QStringLiteral("https://proxy-other.test"), session_storage::port());
            QVERIFY(other.callProxySettings().isEmpty());
        }
        {
            Application restarted(AppConfig{}, origin, session_storage::port());
            QVERIFY(!restarted.callProxySettings().value("needsCredentials").toBool());
            QVERIFY(restarted.callProxySettings().value("allTraffic").toBool());
            QVERIFY(restarted.saveCallProxy(manual, {}, {}).isEmpty());
            QCOMPARE(restarted.callProxySettings(), expected);
            QVERIFY(restarted
                        .saveCallProxy({{"name", "Second"}, {"type", "http"}, {"host", "proxy.test"}, {"port", "3128"}},
                                       {},
                                       {})
                        .isEmpty());
            QCOMPARE(restarted.savedProxies().size(), 2);
            const auto second = restarted.callProxySettings().value("id").toString();
            QVERIFY(restarted.saveCallProxy(restarted.savedProxies().first().toMap(), {}, {}).isEmpty());
            QCOMPARE(restarted.callProxySettings(), expected);
            QVERIFY(restarted.removeCallProxy(second).isEmpty());
            QCOMPARE(restarted.savedProxies(), QVariantList{expected});
            QVERIFY(restarted.removeCallProxy(expected.value("id").toString()).isEmpty());
            QVERIFY(restarted.savedProxies().isEmpty());
            QTRY_VERIFY(ProxyProfiles(key.chopped(10)).entries().isEmpty());
            QVERIFY(restarted.callProxySettings().isEmpty());
        }

        if (proxy_versions::releases().size() > 1) {
            const auto version = proxy_versions::releases().at(1).version;
            const auto versionKey = QStringLiteral("network/singBoxVersion");
            const auto saved = settings.value(versionKey);
            const auto restoreVersion = qScopeGuard([&] {
                if (saved.isValid())
                    settings.setValue(versionKey, saved);
                else
                    settings.remove(versionKey);
            });
            QVERIFY(!QFileInfo::exists(ProxyVersions::executable(version)));
            settings.setValue(versionKey, version);
            ProxyProfiles profiles(key.chopped(10));
            QVariantMap entry{{"type", "link"}, {"allTraffic", true}};
            driscord::media::CallProxy link;
            link.type = driscord::media::CallProxy::Type::Link;
            link.link = "hy2://example@proxy.test:443";
            QVERIFY(profiles.save(entry, link));
            QTRY_VERIFY(ProxyProfiles(key.chopped(10)).contains(entry.value("id").toString()));
            settings.setValue(key, entry);
            Application restarted(AppConfig{}, origin, session_storage::port());
            entry.remove("revision");
            QCOMPARE(restarted.callProxySettings(), entry);
            QVERIFY(restarted.proxyVersions()->repairNeeded());
            QCOMPARE(QNetworkProxy::applicationProxy().hostName(), "127.0.0.1");
            QCOMPARE(QNetworkProxy::applicationProxy().port(), 1);
            QVERIFY(restarted.removeCallProxy(entry.value("id").toString()).isEmpty());
            QTRY_VERIFY(ProxyProfiles(key.chopped(10)).entries().isEmpty());
        }

        settings.setValue(key, QVariantMap{{"type", "link"}, {"allTraffic", true}});
        {
            Application restarted(AppConfig{}, origin, session_storage::port());
            const QVariantMap pending{{"type", "link"}, {"allTraffic", true}, {"needsCredentials", true}};
            QCOMPARE(restarted.callProxySettings(), pending);
            const QVariantMap invalid{{"type", "link"}, {"link", "hy2://missing-password.example"}};
            QVERIFY(!restarted.saveCallProxy(invalid, {}, {}).isEmpty());
            QVERIFY(!restarted.checkCallProxy(invalid, {}, {}).isEmpty());
            QCOMPARE(restarted.callProxyCheck()->status(), QStringLiteral("idle"));
            QCOMPARE(restarted.callProxySettings(), pending);
            QCOMPARE(settings.value(key).toMap().size(), 2);
        }

        settings.setValue(key, QVariantMap{{"type", "socks5"}, {"host", "proxy.test"}, {"port", "0"}});
        Application invalid(AppConfig{}, origin, session_storage::port());
        QCOMPARE(invalid.callProxySettings().value("type").toString(), QStringLiteral("invalid"));
        QVERIFY(invalid.callProxySettings().value("allTraffic").toBool());
        QVERIFY(invalid.saveCallProxy({{"type", "default"}}, {}, {}).isEmpty());
        QVERIFY(invalid.callProxySettings().isEmpty());
        QVERIFY(!settings.contains(key));
    }

    void renamingReadyLinkKeepsTheProcessAndRoute() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && defined(Q_PROCESSOR_X86_64)
        const auto origin = QStringLiteral("https://proxy-rename.test");
        const auto digest =
            QCryptographicHash::hash(SecretStore::canonicalOrigin(origin).toUtf8(), QCryptographicHash::Sha256).toHex();
        const auto group = QStringLiteral("network/apiOrigins/") + QString::fromLatin1(digest);
        const auto key = group + "/callProxy";
        const auto path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/proxies/" +
                          QString::fromLatin1(digest) + ".json";
        QSettings settings;
        const auto versionKey = QStringLiteral("network/singBoxVersion");
        const auto previous = settings.value(versionKey);
        const auto cleanup = qScopeGuard([&] {
            if (previous.isValid())
                settings.setValue(versionKey, previous);
            else
                settings.remove(versionKey);
            settings.remove(key);
            QFile::remove(path);
        });
        settings.remove(versionKey);
        settings.remove(key);
        QFile::remove(path);
        Application app(AppConfig{}, origin, session_storage::port());
        auto* manager = app.findChild<ProxyManager*>();
        QVERIFY(manager);
        QSignalSpy ready(manager, &ProxyManager::routeReady);
        const QVariantMap link{{"type", "link"},
                               {"name", "First"},
                               {"allTraffic", true},
                               {"link", "hy2://example@127.0.0.1:443"}};
        QVERIFY(app.saveCallProxy(link, {}, {}).isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 6000);
        const auto original = QNetworkProxy::applicationProxy().port();
        QVERIFY(original > 1);
        auto profile = app.callProxySettings();
        profile.insert("name", "Second");
        QVERIFY(app.saveCallProxy(profile, {}, {}).isEmpty());
        QCOMPARE(app.callProxySettings().value("name").toString(), "Second");
        QVERIFY(QNetworkProxy::applicationProxy().port() == original);
        QVERIFY(app.saveCallProxy(profile, {}, {}).isEmpty());
        QVERIFY(QNetworkProxy::applicationProxy().port() == original);
        profile.insert("link", "hy2://changed@127.0.0.1:443");
        QVERIFY(app.saveCallProxy(profile, {}, {}).isEmpty());
        QVERIFY(QNetworkProxy::applicationProxy().port() != original);
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 6000);
        QVERIFY(app.removeCallProxy(profile.value("id").toString()).isEmpty());
        QTRY_VERIFY(ProxyProfiles(group).entries().isEmpty());
#endif
    }

    void callProxyValidatesBeforeTestingOrReplacingTheActiveRoute() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        const QVariantMap system{{"type", "system"}, {"allTraffic", false}};
        QVERIFY(app.saveCallProxy(system, {}, {}).isEmpty());
        QCOMPARE(app.callProxySettings(), system);
        QVariantMap manual{{"type", "http"}, {"host", "[2001:db8::1]"}, {"port", "8080"}, {"authenticate", true}};
        QVERIFY(!app.checkCallProxy(manual, "bad:name", "secret").isEmpty());
        QCOMPARE(app.callProxyCheck()->status(), QStringLiteral("idle"));
        for (const auto* host : {"", "http://proxy.test", "proxy.test:8080", "alice@proxy.test", "proxy.test/extra"}) {
            auto invalid = manual;
            invalid["host"] = host;
            QVERIFY(!app.saveCallProxy(invalid, "alice", "password").isEmpty());
        }
        for (const auto* port : {"", "0", "65536", "1.5", "-1"}) {
            auto invalid = manual;
            invalid["port"] = port;
            QVERIFY(!app.saveCallProxy(invalid, "alice", "password").isEmpty());
        }
        QCOMPARE(app.callProxySettings(), system);
        QVERIFY(app.saveCallProxy(manual, "alice", {}).isEmpty());
        QCOMPARE(app.callProxySettings().value("host").toString(), QStringLiteral("2001:db8::1"));
        QVERIFY(app.saveCallProxy({{"type", "default"}}, {}, {}).isEmpty());
    }

    void serverDirectoriesAndSelectionsBelongToTheirApiOrigin() {
        const auto multipleOrigin = QStringLiteral("https://directory-multiple.test");
        const auto singleOrigin = QStringLiteral("https://directory-single.test");
        const auto emptyOrigin = QStringLiteral("https://directory-empty.test");
        const auto settingsGroup = [](const QString& origin) {
            const auto digest =
                QCryptographicHash::hash(SecretStore::canonicalOrigin(origin).toUtf8(), QCryptographicHash::Sha256)
                    .toHex();
            return QStringLiteral("network/apiOrigins/") + QString::fromLatin1(digest);
        };
        struct StoredSetting {
            QString key;
            QVariant value;
            bool present;
        };
        QList<StoredSetting> previous;
        QSettings settings;
        for (const auto& origin : {multipleOrigin, singleOrigin, emptyOrigin}) {
            for (const auto* suffix : {"/serverDirectory", "/serverSelection"}) {
                const auto key = settingsGroup(origin) + QString::fromLatin1(suffix);
                previous.append({key, settings.value(key), settings.contains(key)});
            }
        }
        const auto restore = qScopeGuard([previous] {
            QSettings settings;
            for (const auto& stored : previous) {
                if (stored.present)
                    settings.setValue(stored.key, stored.value);
                else
                    settings.remove(stored.key);
            }
        });
        for (const auto& stored : previous) settings.remove(stored.key);
        settings.setValue(
            settingsGroup(multipleOrigin) + "/serverDirectory",
            QByteArray(
                R"({"servers":[{"id":"primary","label":"First API primary","region":"ru","index":1,"address":"198.51.100.11"},{"id":"other","label":"First API other","region":"cz","index":1,"address":"198.51.100.12"}]})"));
        settings.setValue(settingsGroup(multipleOrigin) + "/serverSelection", "primary");
        settings.setValue(
            settingsGroup(singleOrigin) + "/serverDirectory",
            QByteArray(
                R"({"servers":[{"id":"primary","label":"Second API only","region":"de","index":1,"address":"203.0.113.11"}]})"));
        settings.setValue(settingsGroup(singleOrigin) + "/serverSelection", "primary");

        {
            Application app(AppConfig{}, multipleOrigin, session_storage::port());
            const auto options = app.serverOptions();
            QCOMPARE(options.size(), 2);
            QVERIFY(app.serverSelectionAvailable());
            QCOMPARE(app.serverSelection(), QStringLiteral("primary"));
            QCOMPARE(options.at(0).toMap().value("label").toString(), QStringLiteral("First API primary"));
            QCOMPARE(options.at(1).toMap().value("id").toString(), QStringLiteral("other"));
        }
        {
            Application app(AppConfig{}, singleOrigin, session_storage::port());
            const auto options = app.serverOptions();
            QCOMPARE(options.size(), 1);
            QVERIFY(!app.serverSelectionAvailable());
            QCOMPARE(app.serverSelection(), QStringLiteral("auto"));
            QCOMPARE(options.first().toMap().value("id").toString(), QStringLiteral("primary"));
            QCOMPARE(options.first().toMap().value("label").toString(), QStringLiteral("Second API only"));
            QCOMPARE(options.first().toMap().value("region").toString(), QStringLiteral("de"));
        }
        {
            Application app(AppConfig{}, emptyOrigin, session_storage::port());
            QVERIFY(app.serverOptions().isEmpty());
            QVERIFY(!app.serverSelectionAvailable());
            QCOMPARE(app.serverSelection(), QStringLiteral("auto"));
        }
    }

    void aServerLayoutSurvivesARestartAndBelongsToItsServer() {
        ScriptedApi api;
        {
            Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
            QVERIFY(app.serverLayout(7).isEmpty());
            app.saveServerLayout(7, {{"sidebarWidth", 300.0}, {"membersOpen", false}, {"voiceCollapsed", true}});
            app.saveServerLayout(-1, {{"sidebarWidth", 200.0}});
        }
        QSettings().sync();
        Application restarted(AppConfig{}, api.http.baseUrl(), session_storage::port());
        const auto layout = restarted.serverLayout(7);
        QCOMPARE(layout.size(), 3);
        QCOMPARE(layout.value("sidebarWidth").metaType(), QMetaType::fromType<double>());
        QCOMPARE(layout.value("sidebarWidth").toDouble(), 300.0);
        QCOMPARE(layout.value("membersOpen").metaType(), QMetaType::fromType<bool>());
        QCOMPARE(layout.value("membersOpen").toBool(), false);
        QCOMPARE(layout.value("voiceCollapsed").toBool(), true);
        QVERIFY(restarted.serverLayout(8).isEmpty());
        QVERIFY(restarted.serverLayout(-1).isEmpty());
    }

    void theMembersWidthIsGlobalAndSurvivesARestart() {
        ScriptedApi api;
        {
            Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
            QCOMPARE(app.membersWidth(), 0.0);
            app.setMembersWidth(320.0);
            app.saveServerLayout(7, {{"sidebarWidth", 300.0}});
            app.saveServerLayout(8, {{"sidebarWidth", 200.0}});
            QCOMPARE(app.membersWidth(), 320.0);
            QVERIFY(!app.serverLayout(7).contains("membersWidth"));
            QVERIFY(!app.serverLayout(8).contains("membersWidth"));
        }
        QSettings().sync();
        Application restarted(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QCOMPARE(restarted.membersWidth(), 320.0);
    }

    void theMainWindowSizeSurvivesARestart() {
        ScriptedApi api;
        const auto savedSize = QGuiApplication::primaryScreen()->availableSize() / 2;
        {
            Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
            QVERIFY(!app.mainWindowSize().isValid());
            QWindow window;
            window.resize(savedSize - QSize(40, 30));
            window.show();
            QTRY_COMPARE(window.visibility(), QWindow::Windowed);
            app.watchMainWindow(window);
            window.resize(savedSize);
            QTRY_COMPARE(app.mainWindowSize(), savedSize);

            window.showMaximized();
            QTRY_COMPARE(window.visibility(), QWindow::Maximized);
            QTRY_VERIFY(window.size() != savedSize);
            QTest::qWait(350);
            QCOMPARE(app.mainWindowSize(), savedSize);
        }
        QSettings().sync();
        Application restarted(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QCOMPARE(restarted.mainWindowSize(), savedSize);
    }

    void restoringTheMainWindowCancelsBackgroundTrim() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QWindow window;
        window.show();
        app.watchMainWindow(window);
        auto* idle = window.findChild<QTimer*>(Qt::FindDirectChildrenOnly);
        QVERIFY(idle);
        QVERIFY(!idle->isActive());
        window.hide();
        QTRY_VERIFY(idle->isActive());
        QCOMPARE(idle->interval(), 30000);
        window.show();
        QTRY_VERIFY(!idle->isActive());
        window.showMinimized();
        QTRY_VERIFY(idle->isActive());
        QSignalSpy trimmed(idle, &QTimer::timeout);
        idle->start(0);
        QTRY_COMPARE(trimmed.count(), 1);
        window.showNormal();
        QTRY_VERIFY(!idle->isActive());
    }

    void aSavedMainWindowSizeMustBeUsableOnTheCurrentDisplay() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QSettings settings;
        settings.setValue("layout/mainWindowSize", "corrupted");
        QVERIFY(!app.mainWindowSize().isValid());
        settings.setValue("layout/mainWindowSize", QSize(0, 500));
        QVERIFY(!app.mainWindowSize().isValid());

        const auto available = QGuiApplication::primaryScreen()->availableSize();
        settings.setValue("layout/mainWindowSize", available + QSize(100, 100));
        QCOMPARE(app.mainWindowSize(), available);
    }

    void withoutAStoredSessionTheWindowShowsTheLogin() {
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QCOMPARE(app.screen(), Screen::Restoring);
        QTRY_COMPARE(app.screen(), Screen::Login);
        QVERIFY(!app.session());
        QTest::qWait(50);
        QVERIFY(!api.asked("/auth/refresh"));
    }

    void aStoredSessionIsRestoredIntoTheMainScreen() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        Told told(app);
        QCOMPARE(app.screen(), Screen::Restoring);
        QVERIFY(!app.session());

        QTRY_COMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session());
        QCOMPARE(told.said, (QStringList{QStringLiteral("session"), QStringLiteral("Main")}));

        QQmlApplicationEngine engine;
        app.exposeToQml(engine);
        QVERIFY(engine.imageProvider(QStringLiteral("thumbs")));
        auto* apiCache = qobject_cast<QNetworkDiskCache*>(app.findChild<QNetworkAccessManager*>()->cache());
        auto* qmlCache = qobject_cast<QNetworkDiskCache*>(engine.networkAccessManager()->cache());
        QVERIFY(apiCache);
        QVERIFY(qmlCache);
        QCOMPARE(apiCache->cacheDirectory(), qmlCache->cacheDirectory());
        QCOMPARE(apiCache->maximumCacheSize(), qint64(64 * 1024 * 1024));
        QCOMPARE(qmlCache->maximumCacheSize(), apiCache->maximumCacheSize());
        app.findChild<AuthManager*>()->logout();
        QTRY_COMPARE(app.screen(), Screen::Login);
        QVERIFY(!app.session());
        QCOMPARE(told.said,
                 (QStringList{QStringLiteral("session"),
                              QStringLiteral("Main"),
                              QStringLiteral("no session"),
                              QStringLiteral("Login")}));
    }

    void aRefusedRestoreShowsTheLogin() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        Told told(app);
        QCOMPARE(app.screen(), Screen::Restoring);
        QTRY_COMPARE(app.screen(), Screen::Login);
        QVERIFY(api.asked("/auth/refresh"));
        QVERIFY(!app.session());
        QCOMPARE(told.said, QStringList{QStringLiteral("Login")});
    }

    void anInviteWaitsThroughRestoreAndLoginWithoutJoining() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh.delayMs = 100;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QSignalSpy shown(&app, &Application::showRequested);
        QCOMPARE(app.screen(), Screen::Restoring);
        app.receiveInvite("Ab12Cd34");
        QCOMPARE(app.pendingInvite(), "Ab12Cd34");
        QCOMPARE(shown.size(), 1);

        QTRY_COMPARE(app.screen(), Screen::Login);
        QCOMPARE(app.pendingInvite(), "Ab12Cd34");
        app.findChild<AuthManager*>()->login("alice", "password");
        QTRY_COMPARE(app.screen(), Screen::Main);
        QCOMPARE(app.pendingInvite(), "Ab12Cd34");
        QVERIFY(!api.asked("/invites/Ab12Cd34/accept"));
        QVERIFY(!api.asked("/invites/Ab12Cd34/accept-context"));

        app.clearPendingInvite();
        QVERIFY(app.pendingInvite().isEmpty());
        app.receiveInvite("invalid");
        QVERIFY(app.pendingInvite().isEmpty());
        QCOMPARE(shown.size(), 1);
    }

    void explicitQuitBypassesWindowCloseAndKeepsLaterCleanupRunning() {
        class TrayWindow final : public QWindow {
        public:
            int closeRequests = 0;

        protected:
            void closeEvent(QCloseEvent* event) override {
                ++closeRequests;
                event->ignore();
            }
        };

        ScriptedApi api;
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        TrayWindow window;
        const auto savedSize = QGuiApplication::primaryScreen()->availableSize() / 2;
        window.resize(savedSize - QSize(40, 30));
        window.show();
        app.watchMainWindow(window);
        QSignalSpy resized(&window, &QWindow::widthChanged);
        window.resize(savedSize);
        QTRY_VERIFY(!resized.isEmpty() && resized.last().at(0).toInt() == savedSize.width());
        QVERIFY(!window.close());
        QCOMPARE(window.closeRequests, 1);
        window.hide();

        QTimer watchdog;
        watchdog.setSingleShot(true);
        connect(&watchdog, &QTimer::timeout, qApp, [] { QCoreApplication::exit(1); });
        watchdog.start(500);
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
        const int result = QCoreApplication::exec();
        watchdog.stop();
        QCOMPARE(result, 0);
        QCOMPARE(window.closeRequests, 1);
        QCOMPARE(app.mainWindowSize(), savedSize);

        QEventLoop cleanup;
        bool drained = false;
        QTimer::singleShot(0, &cleanup, &QCoreApplication::quit);
        QTimer::singleShot(10, &cleanup, [&] {
            drained = true;
            cleanup.quit();
        });
        cleanup.exec();
        QVERIFY(drained);
        app.shutdown();
    }

    void compatibilityCacheRespectsMaxAgeExpiryAndBlocksLoginWhenMinimumRises() {
        if constexpr (driscord::kReleaseVersion)
            QSKIP("release builds ignore AppConfig update overrides");
        const ScopedEnvVar noAppImage("APPIMAGE", std::nullopt);
        QSettings().setValue("updates/automatic", false);

        test_support::HttpFixture unavailableUpdates;
        QVERIFY(unavailableUpdates.listening());
        unavailableUpdates.setHandler([](const HttpRequest&) -> HttpResponse { return {503, {}, "text/plain"}; });

        ScriptedApi api;
        api.login = HttpResponse{.status = 401, .body = R"({"detail":"wrong password"})"};
        QByteArray compatibilityBody = R"({"minimum_version":"","revision":"1","max_age_seconds":1})";
        api.http.setHandler([&api, &compatibilityBody](const HttpRequest& request) {
            if (request.path == "/auth/client-compatibility")
                return HttpResponse{.body = compatibilityBody};
            return api.respond(request);
        });

        AppConfig config;
        config.prepareUpdatesBeforeAuth = true;
        config.updateUrl = unavailableUpdates.baseUrl();
        config.updateChannel = QStringLiteral("stable");
        Application app(config, api.http.baseUrl(), session_storage::port());
        auto* updates = app.findChild<UpdateManager*>();
        auto* auth = app.findChild<AuthManager*>();
        QVERIFY(updates);
        QVERIFY(auth);

        QTRY_COMPARE(app.screen(), Screen::Login);
        QTRY_VERIFY(!updates->startupPending());
        QCOMPARE(api.count("/auth/client-compatibility"), 1);
        QVERIFY(!updates->updateRequired());
        QElapsedTimer freshness;
        freshness.start();

        // While within max_age_seconds, login proceeds directly without re-querying compatibility.
        auth->login(QStringLiteral("alice"), QStringLiteral("wrong"));
        QTRY_COMPARE(api.count("/auth/login"), 1);
        QTRY_VERIFY(!auth->authPending());
        QCOMPARE(api.count("/auth/client-compatibility"), 1);

        // Once the clamped 1 s max_age_seconds expires, login re-checks compatibility and blocks when outdated.
        QVERIFY(QTest::qWaitFor([&freshness] { return freshness.elapsed() >= 1100; }, 3000));
        compatibilityBody = R"({"minimum_version":"99.0.0","revision":"2","max_age_seconds":60})";
        auth->login(QStringLiteral("alice"), QStringLiteral("password"));
        QTRY_COMPARE(api.count("/auth/client-compatibility"), 2);
        QTRY_VERIFY(updates->updateRequired());
        QCOMPARE(updates->minimumVersion(), QStringLiteral("99.0.0"));
        QCOMPARE(api.count("/auth/login"), 1);
        QCOMPARE(app.screen(), Screen::Login);
        QVERIFY(!app.session());

        // Subsequent login attempts stay blocked while updateRequired is active.
        auth->login(QStringLiteral("alice"), QStringLiteral("password"));
        drainEvents();
        QCOMPARE(api.count("/auth/login"), 1);
        QCOMPARE(api.count("/auth/client-compatibility"), 2);
    }

    void forcedUpdateViaRefresh426EndsActiveActivitiesAndBlocksUsage() {
        if constexpr (driscord::kReleaseVersion)
            QSKIP("release builds ignore AppConfig update overrides");
        const ScopedEnvVar noAppImage("APPIMAGE", std::nullopt);
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        api.enableVoiceServer();

        // Non-installable loopback update server ensures no background self-install can touch disk.
        test_support::HttpFixture unavailableUpdates;
        QVERIFY(unavailableUpdates.listening());
        unavailableUpdates.setHandler([](const HttpRequest&) -> HttpResponse { return {503, {}, "text/plain"}; });
        AppConfig config;
        config.updateUrl = unavailableUpdates.baseUrl();
        config.updateChannel = QStringLiteral("stable");

        Application app(config, api.http.baseUrl(), session_storage::port());
        const auto shutdownApp = qScopeGuard([&app] { app.shutdown(); });
        auto* updates = app.findChild<UpdateManager*>();
        auto* auth = app.findChild<AuthManager*>();
        QVERIFY(updates);
        QVERIFY(auth);
        QTRY_COMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session());

        QTRY_VERIFY(app.session()->directory()->core().server(handlers::ServerId{1}) != nullptr);
        app.session()->directory()->selectServer(1);
        app.session()->directory()->core().load_server(handlers::ServerId{1});
        QTRY_COMPARE(app.session()->directory()->voiceChannels().size(), 1);
        app.session()->joinVoiceChannel(1, 10);
        QTRY_VERIFY(app.session()->call() != nullptr);
        connectVoiceCall(app, api);

        QPointer<Activities> activities = app.session()->activities();
        QVERIFY(activities);
        activities->replaceAvailability({runningBoardActivity()});
        activities->choose(QStringLiteral("board"));
        QTRY_VERIFY(activities->joined());
        QPointer<ActivitySession> activity = activities->currentSession();
        QVERIFY(activity);
        QVERIFY(activity->joined());
        QCOMPARE(activity->activityId(), QStringLiteral("activity-one"));
        QCOMPARE(activities->view(), Activities::View::Activity);
        QVERIFY(!activities->ended());

        const auto beforeUpdate = session_storage::load();
        // Mid-session refresh 426 preserves the stored session, ends active Activities, and blocks usage.
        api.refresh = HttpResponse{
            .status = 426,
            .body = R"({"code":"client_update_required","minimum_version":"99.0.0"})",
        };
        std::optional<bool> refreshed;
        auth->refreshAccessToken([&refreshed](bool ok) { refreshed = ok; });
        QTRY_VERIFY(refreshed.has_value());
        QVERIFY(!*refreshed);

        QTRY_COMPARE(app.screen(), Screen::Login);
        QVERIFY(!app.session());
        QVERIFY(!activities || (activities->ended() && !activities->joined()));
        QVERIFY(!activity || !activity->joined());
        QVERIFY(updates->updateRequired());
        QCOMPARE(updates->minimumVersion(), QStringLiteral("99.0.0"));
        const auto preserved = session_storage::load();
        QVERIFY(preserved.has_value());
        QVERIFY(preserved == beforeUpdate);

        // Normal sign-in stays blocked until updated.
        auth->login(QStringLiteral("alice"), QStringLiteral("password"));
        drainEvents();
        QCOMPARE(api.count("/auth/login"), 0);
        QCOMPARE(app.screen(), Screen::Login);
        QVERIFY(!app.session());
    }

    void requiredUpdateApplyShutsDownActiveActivitiesBeforeRestart() {
        if constexpr (driscord::kReleaseVersion)
            QSKIP("release builds ignore AppConfig update overrides");
#if !defined(Q_OS_LINUX) || defined(Q_OS_ANDROID)
        QSKIP("AppImage install layout requires desktop Linux");
#endif
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString fakeImage = temp.filePath("Driscord.AppImage");
        QVERIFY(test_support::writeFile(fakeImage, "old image"));
        const ScopedEnvVar appImageEnv("APPIMAGE", fakeImage.toUtf8());

        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        api.enableVoiceServer();

        SignedAppImageFeed feed(QStringLiteral("99.0.0"));
        QVERIFY(feed.http.listening());
        AppConfig config;
        config.updateUrl = feed.http.baseUrl();
        config.updateChannel = QStringLiteral("stable");
        config.updatePublicKey = QString::fromStdString(feed.key.public_key_line());

        Application app(config, api.http.baseUrl(), session_storage::port());
        const auto shutdownApp = qScopeGuard([&app] { app.shutdown(); });
        auto* updates = app.findChild<UpdateManager*>();
        QVERIFY(updates);
        QTRY_COMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session());

        QTRY_VERIFY(app.session()->directory()->core().server(handlers::ServerId{1}) != nullptr);
        app.session()->directory()->selectServer(1);
        app.session()->directory()->core().load_server(handlers::ServerId{1});
        QTRY_COMPARE(app.session()->directory()->voiceChannels().size(), 1);
        app.session()->joinVoiceChannel(1, 10);
        QTRY_VERIFY(app.session()->call() != nullptr);
        connectVoiceCall(app, api);

        auto* activities = app.session()->activities();
        QVERIFY(activities);
        activities->replaceAvailability({runningBoardActivity()});
        activities->choose(QStringLiteral("board"));
        QTRY_VERIFY(activities->joined());
        QPointer<ActivitySession> activity = activities->currentSession();
        QVERIFY(activity);
        QVERIFY(activity->joined());
        QCOMPARE(activity->activityId(), QStringLiteral("activity-one"));
        QCOMPARE(activities->view(), Activities::View::Activity);
        QVERIFY(!activities->ended());

        bool activitiesEndedBeforeSwap = false;
        bool imageUntouchedAtSignal = false;
        QObject::connect(updates, &UpdateManager::aboutToRestart, this, [&] {
            activitiesEndedBeforeSwap = activities->ended() && !activities->joined() &&
                                        (!activity || !activity->joined()) &&
                                        activities->view() == Activities::View::Call;
            QFile current(fakeImage);
            imageUntouchedAtSignal = current.open(QIODevice::ReadOnly) && current.readAll() == "old image";
        });

        QSignalSpy restarting(updates, &UpdateManager::aboutToRestart);
        updates->setMinimumVersion(QStringLiteral("99.0.0"));
        QVERIFY(updates->updateRequired());
        updates->startRequiredUpdate();
        QTRY_COMPARE(restarting.count(), 1);
        QVERIFY(activitiesEndedBeforeSwap);
        QVERIFY(imageUntouchedAtSignal);
        QTRY_COMPARE(updates->state(), QmlUpdateState::Value::Error);
        QCOMPARE(restarting.count(), 1);
    }

    void activeCallDefersUpdateAndCallEndDoesNotAutoRestart() {
        if constexpr (driscord::kReleaseVersion)
            QSKIP("release builds ignore AppConfig update overrides");
#if !defined(Q_OS_LINUX) || defined(Q_OS_ANDROID)
        QSKIP("AppImage install layout requires desktop Linux");
#endif
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString fakeImage = temp.filePath("Driscord.AppImage");
        QVERIFY(test_support::writeFile(fakeImage, "old image"));
        const ScopedEnvVar appImageEnv("APPIMAGE", fakeImage.toUtf8());

        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        api.enableVoiceServer();

        SignedAppImageFeed feed(QStringLiteral("99.0.0"));
        QVERIFY(feed.http.listening());
        feed.holdPayload = true;
        AppConfig config;
        config.updateUrl = feed.http.baseUrl();
        config.updateChannel = QStringLiteral("stable");
        config.updatePublicKey = QString::fromStdString(feed.key.public_key_line());

        Application app(config, api.http.baseUrl(), session_storage::port());
        const auto shutdownApp = qScopeGuard([&app] { app.shutdown(); });
        auto* updates = app.findChild<UpdateManager*>();
        QVERIFY(updates);
        QTRY_COMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session());

        QTRY_VERIFY(app.session()->directory()->core().server(handlers::ServerId{1}) != nullptr);
        app.session()->directory()->selectServer(1);
        app.session()->directory()->core().load_server(handlers::ServerId{1});
        QTRY_COMPARE(app.session()->directory()->voiceChannels().size(), 1);

        QSignalSpy restarting(updates, &UpdateManager::aboutToRestart);
        updates->setTrack(QStringLiteral("stable"));
        updates->setAutomaticUpdates(true);

        // Start an automatic startup update and wait until the payload download request reaches the server.
        const QByteArray payloadPath = "/stable/linux-amd64/99.0.0/" + feed.fileName.toUtf8();
        updates->beginStartup();
        QTRY_COMPARE(updates->state(), QmlUpdateState::Value::Downloading);
        QTRY_VERIFY(std::ranges::any_of(feed.http.requests(),
                                        [&payloadPath](const HttpRequest& r) { return r.path == payloadPath; }));

        // Joining a voice call must trigger Application's deferral wiring and cancel the automatic download.
        app.session()->joinVoiceChannel(1, 10);
        QTRY_VERIFY(app.session()->call() != nullptr);
        QTRY_COMPARE(updates->state(), QmlUpdateState::Value::UpdateAvailable);
        QVERIFY(!updates->startupPending());
        QVERIFY(updates->noticeVisible());
        QVERIFY(updates->installOnRestart());
        QCOMPARE(restarting.count(), 0);

        // Manually staging the update during the call leaves it ready without auto-restarting.
        feed.holdPayload = false;
        updates->downloadUpdate();
        QTRY_COMPARE(updates->state(), QmlUpdateState::Value::ReadyToApply);
        QVERIFY(updates->canApply());
        QVERIFY(updates->noticeVisible());
        QVERIFY(updates->installOnRestart());
        QCOMPARE(restarting.count(), 0);

        // Ending the voice call must never auto-restart; the staged build stays ready for explicit user action.
        app.session()->leaveCall();
        QTRY_VERIFY(app.session()->call() == nullptr);
        updates->beginStartup();
        drainEvents();
        QCOMPARE(restarting.count(), 0);
        QCOMPARE(updates->state(), QmlUpdateState::Value::ReadyToApply);
        QVERIFY(updates->canApply());
        QVERIFY(updates->noticeVisible());
        QVERIFY(updates->installOnRestart());
        QCOMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session() != nullptr);

        // Explicit user action applies the staged update.
        updates->applyAndRestart();
        QCOMPARE(restarting.count(), 1);
        QTRY_COMPARE(updates->state(), QmlUpdateState::Value::Error);
        QCOMPARE(restarting.count(), 1);
    }

    void shutdownIsIdempotentAndDestroysSessionSynchronously() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Screen::Main);
        QPointer<Session> session(app.session());
        QVERIFY(session);

        QSignalSpy sessionChanged(&app, &Application::sessionChanged);
        app.shutdown();
        QVERIFY(!app.session());
        QVERIFY(!session);
        QCOMPARE(sessionChanged.count(), 1);

        // Second shutdown is a safe no-op.
        app.shutdown();
        QVERIFY(!app.session());
        QCOMPARE(sessionChanged.count(), 1);
    }

    void serverLayoutCacheClearsOnLogoutAndIgnoresInvalidOrNoOpSaves() {
        session_storage::save(test_support::storedSession("ref-0"));
        ScriptedApi api;
        api.refresh = test_support::tokenResponse();
        Application app(AppConfig{}, api.http.baseUrl(), session_storage::port());
        QTRY_COMPARE(app.screen(), Screen::Main);
        QVERIFY(app.session());

        auto findLayoutTimer = [&app]() -> QTimer* {
            for (auto* timer : app.findChildren<QTimer*>(Qt::FindDirectChildrenOnly)) {
                if (timer->isSingleShot() && timer->interval() == 250)
                    return timer;
            }
            return nullptr;
        };
        QTimer* layoutTimer = findLayoutTimer();
        QVERIFY(layoutTimer);

        app.saveServerLayout(7, {{"sidebarWidth", 280.0}, {"membersOpen", true}});
        QVERIFY(layoutTimer->isActive());
        QTRY_VERIFY(!layoutTimer->isActive());
        QCOMPARE(QSettings().value("layout/servers/7/sidebarWidth").toDouble(), 280.0);

        // Identical or invalid saves must not dirty the layout or restart the disk flush timer.
        app.saveServerLayout(7, {{"sidebarWidth", 280.0}, {"membersOpen", true}});
        app.saveServerLayout(7, {{"sidebarWidth", 0.0}});
        app.saveServerLayout(7, {{"sidebarWidth", -12.0}});
        app.saveServerLayout(7, {{"sidebarWidth", std::numeric_limits<double>::quiet_NaN()}});
        app.saveServerLayout(7, {{"sidebarWidth", std::numeric_limits<double>::infinity()}});
        QVERIFY(!layoutTimer->isActive());
        QCOMPARE(app.serverLayout(7).value("sidebarWidth").toDouble(), 280.0);
        QCOMPARE(app.serverLayout(7).value("membersOpen").toBool(), true);

        // Logout flushes pending saves and clears m_serverLayoutCache so fresh settings are read.
        app.saveServerLayout(7, {{"sidebarWidth", 310.0}});
        QVERIFY(layoutTimer->isActive());
        app.findChild<AuthManager*>()->logout();
        QTRY_COMPARE(app.screen(), Screen::Login);
        QVERIFY(!layoutTimer->isActive());
        QCOMPARE(QSettings().value("layout/servers/7/sidebarWidth").toDouble(), 310.0);

        QSettings().setValue("layout/servers/7/sidebarWidth", 340.0);
        QCOMPARE(app.serverLayout(7).value("sidebarWidth").toDouble(), 340.0);
    }
};

QTEST_MAIN(TestApplication)
#include "test_application.moc"
