#include "activities/Activities.h"
#include "activities/ActivityBridge.h"
#include "activities/cef/CefActivityBrowser.h"
#include "api/activities/protocol.hpp"
#include "config.hpp"
#include "data/UserDirectory.h"
#include "storage/ActivitySettingsStore.h"
#include "storage/AudioSettingsStore.h"
#include "storage/SecretStore.h"
#include "support/session_harness.h"

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaMethod>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <limits>
#include <optional>

using test_support::SessionHarness;

namespace {
    class CompletingCefBrowser final : public CefActivityBrowser {
    public:
        using CefActivityBrowser::classBegin;
        using CefActivityBrowser::componentComplete;
    };
    const QString kOrigin = QStringLiteral("https://apps.example.test");

    ActivitySession* activitySession(SessionHarness& h) {
        // Instance tests drive their own media demand. Coordinator tests below
        // use Activities directly, which owns demand from registered surfaces.
        const auto name = QStringLiteral("activity-instance-under-test");
        if (auto* instance = h.session->findChild<ActivitySession*>(name, Qt::FindDirectChildrenOnly))
            return instance;
        auto* instance = new ActivitySession(&h.auth,
                                             &h.api,
                                             h.session->users(),
                                             h.http.baseUrl(),
                                             QStringLiteral("board"),
                                             h.session.get(),
                                             &h.activitySocket);
        instance->setObjectName(name);
        QObject::connect(h.session.get(), &Session::callChanged, instance, [&h, instance] {
            if (h.session->ended())
                instance->end();
            else
                instance->setCall(h.session->call());
        });
        QObject::connect(instance, &ActivitySession::failed, &h.notices, QOverload<const QString&>::of(&Notices::show));
        instance->setCall(h.session->call());
        return instance;
    }

    QByteArray snapshot(std::int64_t revision = 1, const std::string& appId = "board") {
        const handlers::ActivitySnapshotFrame value{
            .activity_id = "activity-one",
            .app_id = appId,
            .revision = revision,
            .server_time_ms = 100'000,
            .participants = {{.user_id = handlers::UserId{42}}, {.user_id = handlers::UserId{7}}},
            .state = *driscord::api::parse<rfl::Generic>(R"({"turn":1,"pieces":["king","rook"]})"),
        };
        return QByteArray::fromStdString(driscord::api::write(handlers::ActivityServerFrame{value}));
    }

    bool voiceReady(SessionHarness& h) {
        if (!h.ready())
            return false;
        h.session->joinVoiceChannel(1, 10);
        h.calls.simulateConnected(h.session->call()->id());
        return QTest::qWaitFor([&h] { return h.session->call() && h.session->call()->connected(); });
    }

    bool activityReady(SessionHarness& h, const QString& appId = QStringLiteral("board")) {
        auto* activities = activitySession(h);
        activities->open();
        if (!QTest::qWaitFor([activities] { return !activities->apps().empty(); }))
            return false;
        activities->choose(appId);
        if (!QTest::qWaitFor([&h] { return h.activitySocket.isOpen(); }))
            return false;
        h.activitySocket.frame(snapshot(1, appId.toStdString()).toStdString());
        return QTest::qWaitFor([activities] { return activities->connected(); });
    }

    void countActivityPosts(SessionHarness& h, int& posts, int failFirst = 0, int failureStatus = 500) {
        h.http.setHandler([&h, &posts, failFirst, failureStatus](const test_support::HttpRequest& request) {
            if (request.method == "POST" && request.path.endsWith("/activities")) {
                ++posts;
                if (posts <= failFirst)
                    return test_support::HttpResponse{.status = failureStatus};
            }
            return h.respond(request);
        });
    }

    void verifyListenerRetryStopped(ActivitySession* activities) {
        // The listener retry is the session's only direct timer. An unchanged POST count alone can pass too early.
        QCoreApplication::processEvents();
        QVERIFY(!activities->pending());
        const auto timers = activities->findChildren<QTimer*>(Qt::FindDirectChildrenOnly);
        QCOMPARE(timers.size(), 1);
        QVERIFY(timers.first()->isSingleShot());
        QVERIFY(!timers.first()->isActive());
    }

    handlers::ActivityUpdateFrame audioActivity(std::string id = "activity-one") {
        return {.server_id = handlers::ServerId{1},
                .channel_id = handlers::ChannelId{10},
                .activity = handlers::ActivitySummary{.activity_id = std::move(id),
                                                      .app_id = "board",
                                                      .app_name = "Board game",
                                                      .participant_count = 2,
                                                      .preview = handlers::ActivityPreview{.audio = true}}};
    }

    bool runtimeFixture(const QString& root) {
        const auto directory = root + QStringLiteral("/board");
        if (!QDir().mkpath(directory))
            return false;
        const auto entry = QFileInfo(QStringLiteral(DRISCORD_ACTIVITY_RUNTIME_FIXTURE)).fileName();
        const auto fixturePath = QDir(QCoreApplication::applicationDirPath()).filePath(entry);
        const auto executablePath = directory + QLatin1Char('/') + entry;
        if (!QFile::copy(fixturePath, executablePath))
            return false;
        QFile executable(executablePath);
        if (!executable.open(QIODevice::ReadOnly))
            return false;
        const auto hash =
            QString::fromLatin1(QCryptographicHash::hash(executable.readAll(), QCryptographicHash::Sha256).toHex());
        QFile manifest(directory + QStringLiteral("/manifest.json"));
        const QJsonObject descriptor{{QStringLiteral("version"), 1},
                                     {QStringLiteral("appId"), QStringLiteral("board")},
                                     {QStringLiteral("entry"), entry},
                                     {QStringLiteral("files"), QJsonObject{{entry, hash}}}};
        return manifest.open(QIODevice::WriteOnly) &&
               manifest.write(QJsonDocument(descriptor).toJson(QJsonDocument::Compact)) > 0;
    }

    QJsonObject authorizationPolicy() {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        return {
            {QStringLiteral("version"), 1},
            {QStringLiteral("mode"), QStringLiteral("browser_session")},
            {QStringLiteral("url"), QStringLiteral("https://auth.example.test/signin")},
            {QStringLiteral("allowedOrigins"),
             QJsonArray{QStringLiteral("https://auth.example.test"), QStringLiteral("https://identity.example.test")}},
            {QStringLiteral("server_now_ms"), now},
            {QStringLiteral("expires_at_ms"), now + 60000},
            {QStringLiteral("cookiePolicy"),
             QJsonObject{{QStringLiteral("url"), QStringLiteral("https://auth.example.test/")},
                         {QStringLiteral("domains"), QJsonArray{QStringLiteral(".example.test")}},
                         {QStringLiteral("names"), QJsonArray{QStringLiteral("session_key")}},
                         {QStringLiteral("requiredNames"), QJsonArray{QStringLiteral("session_key")}},
                         {QStringLiteral("path"), QStringLiteral("/")},
                         {QStringLiteral("requireSecure"), true}}},
            {QStringLiteral("resourceCompletion"),
             QJsonObject{
                 {QStringLiteral("resourcePath"), QStringLiteral("session/finish")},
                 {QStringLiteral("params"), QJsonObject{{QStringLiteral("flow"), QStringLiteral("server-flow")}}}}}};
    }

    QJsonArray authorizationCookies() {
        return {QJsonObject{{QStringLiteral("name"), QStringLiteral("session_key")},
                            {QStringLiteral("value"), QStringLiteral("private-cookie-value")},
                            {QStringLiteral("domain"), QStringLiteral(".example.test")},
                            {QStringLiteral("path"), QStringLiteral("/")},
                            {QStringLiteral("expires"), -1},
                            {QStringLiteral("secure"), true},
                            {QStringLiteral("httpOnly"), true}}};
    }

    QString authorizationRequest(const QString& requestId) {
        const QJsonObject descriptor{
            {QStringLiteral("url"),
             QStringLiteral("https://login.example.test/authorize?state=request-state-123456789")},
            {QStringLiteral("redirectUri"), QStringLiteral("https://app.example.test/callback")},
            {QStringLiteral("state"), QStringLiteral("request-state-123456789")}};
        return QString::fromUtf8(
            QJsonDocument(QJsonObject{{QStringLiteral("source"), QStringLiteral("driscord-activity-app")},
                                      {QStringLiteral("type"), QStringLiteral("openAuthorization")},
                                      {QStringLiteral("requestId"), requestId},
                                      {QStringLiteral("payload"), descriptor}})
                .toJson(QJsonDocument::Compact));
    }
} // namespace

class ActivitiesTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QVERIFY(m_settingsDirectory.isValid());
        m_previousFormat = QSettings::defaultFormat();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDirectory.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsDirectory.path());
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("activities-test");
    }
    void cleanupTestCase() { QSettings::setDefaultFormat(m_previousFormat); }
    void init() {
        QSettings().remove(QStringLiteral("audio/activities"));
        QSettings().remove(QStringLiteral("activities"));
    }

    void legacyChannelMuteRemainsTheDefaultUntilEachAppOverridesIt() {
        const handlers::ServerId server{1};
        const handlers::ChannelId channel{10};
        audio_settings_store::saveActivityMuted(server, channel, true);
        QVERIFY(audio_settings_store::activityMuted(server, channel, QStringLiteral("board")));
        QVERIFY(audio_settings_store::activityMuted(server, channel, QStringLiteral("other")));
        audio_settings_store::saveActivityMuted(server, channel, false, QStringLiteral("board"));
        QVERIFY(!audio_settings_store::activityMuted(server, channel, QStringLiteral("board")));
        QVERIFY(audio_settings_store::activityMuted(server, channel, QStringLiteral("other")));
        audio_settings_store::saveActivityMuted(server, channel, true, QStringLiteral("other"));
        audio_settings_store::saveActivityMuted(server, channel, false);
        QVERIFY(!audio_settings_store::activityMuted(server, channel, QStringLiteral("board")));
        QVERIFY(audio_settings_store::activityMuted(server, channel, QStringLiteral("other")));
    }

    void favoriteActivitiesPersistForTheAccountWithoutLaunchingAnApp() {
        SessionHarness h;
        const auto appId = QStringLiteral("custom-provider");
        h.activityList.apps.front().app_id = appId.toStdString();
        h.activityList.apps.front().category = "games";
        QVERIFY(voiceReady(h));
        auto* picker = h.session->activities();
        picker->showPicker();
        QTRY_COMPARE(picker->apps().size(), 1);
        const auto favorite = QStringLiteral("favorite");
        QCOMPARE(picker->apps().front().toMap().value(QStringLiteral("category")).toString(), QStringLiteral("games"));
        QVERIFY(!picker->apps().front().toMap().value(favorite).toBool());
        picker->toggleFavorite(QStringLiteral("unlisted"));
        picker->toggleFavorite(appId);
        QVERIFY(picker->apps().front().toMap().value(favorite).toBool());
        QCOMPARE(picker->view(), Activities::View::Picker);
        QVERIFY(picker->sessions().isEmpty());
        QVERIFY(activity_settings_store::load(appId)->isEmpty());

        const auto account = SecretStore::namespaceId(h.http.baseUrl(), h.auth.userId());
        QCOMPARE(activity_settings_store::favorites(account), QStringList{appId});
        QVERIFY(activity_settings_store::favorites(SecretStore::namespaceId(h.http.baseUrl(), 7)).isEmpty());
        QVERIFY(activity_settings_store::favorites(SecretStore::namespaceId(kOrigin, h.auth.userId())).isEmpty());

        Activities reopened(&h.auth, &h.api, h.session->users(), h.http.baseUrl());
        reopened.setCall(h.session->call());
        reopened.showPicker();
        QTRY_COMPARE(reopened.apps().size(), 1);
        QVERIFY(reopened.apps().front().toMap().value(favorite).toBool());
        reopened.toggleFavorite(appId);
        QVERIFY(!reopened.apps().front().toMap().value(favorite).toBool());
        QVERIFY(activity_settings_store::favorites(account).isEmpty());
    }

    void serverIconMetadataReachesEachGenericModelWithoutProviderRules() {
        SessionHarness h;
        const auto appId = QStringLiteral("custom-provider");
        const auto icon =
            QStringLiteral("/gateway/activities/apps/custom-provider/icon.svg?v=") + QString(64, QLatin1Char('a'));
        h.activityList.apps.front().app_id = appId.toStdString();
        h.activityList.apps.front().icon_url = icon.toStdString();
        h.activityLaunch.app_id = appId.toStdString();
        auto summary = *audioActivity().activity;
        summary.app_id = appId.toStdString();
        summary.icon_url = icon.toStdString();
        h.activityList.activity = summary;
        QVERIFY(voiceReady(h));
        auto* coordinator = h.session->activities();
        coordinator->showPicker();
        QTRY_COMPARE(coordinator->apps().size(), 1);
        const auto expected = h.http.baseUrl() + icon;
        QCOMPARE(coordinator->apps().front().toMap().value(QStringLiteral("iconUrl")).toString(), expected);
        const auto summaries = coordinator->channelActivities().value(QStringLiteral("1:10")).toList();
        QCOMPARE(summaries.size(), 1);
        QCOMPARE(summaries.front().toMap().value(QStringLiteral("iconUrl")).toString(), expected);
        coordinator->replaceAvailability({});
        QVERIFY(coordinator->channelActivities().isEmpty());
        coordinator->choose(appId);
        auto* instance = coordinator->currentSession();
        QVERIFY(instance);
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot(1, appId.toStdString()).toStdString());
        QTRY_VERIFY(instance->connected());
        QCOMPARE(instance->apps().front().toMap().value(QStringLiteral("iconUrl")).toString(), expected);

        const auto foreignIcon = std::string("https://foreign.example.test/icon.svg");
        summary.icon_url = foreignIcon;
        coordinator->updateAvailability(
            {.server_id = handlers::ServerId{1}, .channel_id = handlers::ChannelId{10}, .activity = summary});
        QVERIFY(coordinator->channelActivities()
                    .value(QStringLiteral("1:10"))
                    .toList()
                    .front()
                    .toMap()
                    .value(QStringLiteral("iconUrl"))
                    .toString()
                    .isEmpty());
        h.activityList.apps.front().icon_url = foreignIcon;
        coordinator->showPicker();
        QTRY_VERIFY(coordinator->apps().front().toMap().value(QStringLiteral("iconUrl")).toString().isEmpty());
        coordinator->choose(appId);
        QVERIFY(instance->apps().front().toMap().value(QStringLiteral("iconUrl")).toString().isEmpty());
    }

    void discoveryCannotRevokeAcceptedMembership_data() {
        QTest::addColumn<bool>("listener");
        QTest::addColumn<int>("closeCode");
        QTest::newRow("participant-closed") << false << 4004;
        QTest::newRow("participant-revoked") << false << 4003;
        QTest::newRow("listener-closed") << true << 4004;
        QTest::newRow("listener-revoked") << true << 4003;
    }

    void discoveryCannotRevokeAcceptedMembership() {
        QFETCH(bool, listener);
        QFETCH(int, closeCode);
        SessionHarness h;
        auto entry = audioActivity();
        entry.activity->preview->video = true;
        h.activityList.activity = entry.activity;
        int leaves = 0;
        h.http.setHandler([&](const test_support::HttpRequest& request) {
            if (request.method == "DELETE" && request.path.contains("/activities/"))
                ++leaves;
            return h.respond(request);
        });
        QVERIFY(voiceReady(h));
        auto* coordinator = h.session->activities();
        coordinator->updateAvailability(entry);
        if (listener) {
            coordinator->setAutoListen(true);
        } else {
            coordinator->showPicker();
            QTRY_VERIFY(!coordinator->apps().empty());
            coordinator->choose(QStringLiteral("board"));
        }
        auto* instance = coordinator->currentSession();
        QVERIFY(instance);
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(instance->connected());
        QVERIFY(instance->audioEnabled());
        auto* bridge = instance->bridge();
        QVERIFY(bridge);
        auto stale = *entry.activity;
        stale.activity_id = "activity-before-join";
        coordinator->updateAvailability({.server_id = handlers::ServerId{1},
                                         .channel_id = handlers::ChannelId{10},
                                         .activity = entry.activity,
                                         .activities = std::vector<handlers::ActivitySummary>{}});
        coordinator->replaceAvailability({});
        coordinator->updateAvailability({.server_id = handlers::ServerId{1},
                                         .channel_id = handlers::ChannelId{10},
                                         .activities = std::vector{stale}});
        QTest::qWait(40);
        QCOMPARE(leaves, 0);
        QVERIFY(instance->connected());
        QVERIFY(h.activitySocket.isOpen());
        QCOMPARE(instance->activityId(), QStringLiteral("activity-one"));
        QCOMPARE(instance->bridge(), bridge);
        QVERIFY(instance->audioEnabled());
        QCOMPARE(instance->media().value(QStringLiteral("id")).toString(), QStringLiteral("activity-one"));
        QVERIFY(h.calls.activityPreviewSources.contains(QStringLiteral("activity-one")));
        h.activitySocket.closed({.code = closeCode, .http_status = {}});
        QVERIFY(!instance->joined());
        QVERIFY(!instance->bridge());
        QVERIFY(!instance->audioEnabled());
        QVERIFY(!h.activitySocket.isOpen());
        coordinator->end();
        QCOMPARE(leaves, 0);
    }

    void automaticListenerUsesLatestDiscoveryAfterItsExactSocketCloses() {
        SessionHarness h;
        auto entry = audioActivity();
        h.activityList.activity = entry.activity;
        QStringList joinedIds;
        h.http.setHandler([&](const test_support::HttpRequest& request) {
            if (request.method == "POST" && request.path.endsWith("/activities"))
                joinedIds.append(QJsonDocument::fromJson(request.body)
                                     .object()
                                     .value(QStringLiteral("expected_activity_id"))
                                     .toString());
            return h.respond(request);
        });
        QVERIFY(voiceReady(h));
        auto* coordinator = h.session->activities();
        coordinator->updateAvailability(entry);
        coordinator->setAutoListen(true);
        auto* instance = coordinator->currentSession();
        QVERIFY(instance);
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(instance->connected());
        QCOMPARE(joinedIds, QStringList{QStringLiteral("activity-one")});
        h.activityLaunch.activity_id = "activity-two";
        coordinator->updateAvailability(audioActivity("activity-two"));
        QTest::qWait(40);
        QCOMPARE(joinedIds.size(), 1);
        QCOMPARE(instance->activityId(), QStringLiteral("activity-one"));
        QVERIFY(instance->audioEnabled());
        h.activitySocket.closed({.code = 4004, .http_status = {}});
        QVERIFY(!instance->joined());
        QTRY_COMPARE(joinedIds.size(), 2);
        QCOMPARE(joinedIds.back(), QStringLiteral("activity-two"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().replace("activity-one", "activity-two").toStdString());
        QTRY_VERIFY(instance->connected());
        QCOMPARE(instance->activityId(), QStringLiteral("activity-two"));
        QVERIFY(instance->audioEnabled());
        coordinator->end();
    }

    void cefBrowserCanBeDestroyedWhileAttachedToQuickWindow() {
        QQuickWindow window;
        auto* browser = new CefActivityBrowser(window.contentItem());
        QVERIFY(browser->window() == &window);

        QSignalSpy windowChanges(browser, &QQuickItem::windowChanged);
        QPointer<CefActivityBrowser> guardedBrowser = browser;
        delete browser;

        QVERIFY(guardedBrowser.isNull());
        QVERIFY(windowChanges.count() > 0);
    }

    void muteNeverEnablesAudioWithoutAutomaticListeningOrParticipation() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        QVERIFY(!activities->autoListen());
        activities->updateAvailability(audioActivity());
        QTest::qWait(40);
        QVERIFY(!activities->joined());
        QVERIFY(!activities->audioListening());
        QVERIFY(h.activitySocket.urls.empty());

        activities->setAudioMuted(true);
        QVERIFY(activities->audioMuted());
        activities->setAudioMuted(false);
        QVERIFY(!activities->autoListen());
        QVERIFY(!activities->audioMuted());
        QVERIFY(!activities->audioListening());
        QVERIFY(!activities->joined());
        QVERIFY(h.activitySocket.urls.empty());

        activities->setVideoSurfaceRequested(true);
        activities->joinForVideoSurface(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        activities->setAudioMuted(true);
        activities->setAudioMuted(false);
        QVERIFY(!activities->audioListening());
        QVERIFY(!activities->audioEnabled());
        QCOMPARE(activities->view(), ActivitySession::View::Call);

        activities->open();
        QTRY_VERIFY(activities->audioEnabled());
        activities->minimize();
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        activities->setAudioSuppressed(true);
        QVERIFY(activities->audioListening());
        QVERIFY(!activities->audioEnabled());
        activities->setAudioSuppressed(false);
        QVERIFY(activities->audioEnabled());
        activities->leave();
        QVERIFY(!activities->joined());
        QVERIFY(!activities->audioEnabled());
        activities->joinForVideoSurface(QStringLiteral("board"));
        QTest::qWait(40);
        QVERIFY(!activities->joined());
        activities->setAudioMuted(true);
        activities->setAudioMuted(false);
        QVERIFY(!activities->audioListening());
        QVERIFY(!activities->audioEnabled());
        activities->setVideoSurfaceRequested(false);
        QVERIFY(!activities->joined());
    }

    void automaticListeningCanBeEnabledAndDisabledWithoutMutingExplicitPlayback() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        activities->updateAvailability(audioActivity());
        activities->setAutoListen(true);
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->audioEnabled());
        activities->setAutoListen(false);
        QVERIFY(!activities->joined());
        QVERIFY(!activities->audioMuted());
        QVERIFY(!QSettings().value(QStringLiteral("audio/activities/autoListen")).toBool());

        activities->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->audioEnabled());
        QVERIFY(!activities->autoListen());
        activities->minimize();
        QVERIFY(activities->audioEnabled());
        activities->leave();
        QVERIFY(!activities->joined());
        QVERIFY(!activities->audioMuted());
    }

    void explicitLeaveStopsAutomaticAudioAndVideoUntilTheUserReopensTheActivity() {
        SessionHarness h;
        h.activityList.activity = audioActivity().activity;
        int joins = 0;
        countActivityPosts(h, joins);
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        activities->setAutoListen(true);
        activities->setVideoSurfaceRequested(true);
        activities->updateAvailability(audioActivity());
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->audioEnabled());
        activities->open();
        QTRY_COMPARE(joins, 2);
        activities->minimize();
        QVERIFY(activities->connected());
        QVERIFY(activities->audioEnabled());
        activities->leave();
        QVERIFY(!activities->joined());
        QVERIFY(!activities->audioListening());
        QVERIFY(!activities->bridge());
        const auto previousJoins = joins;
        activities->updateAvailability(audioActivity());
        activities->setVideoSurfaceRequested(false);
        activities->setVideoSurfaceRequested(true);
        activities->joinForVideoSurface(QStringLiteral("board"));
        activities->setAudioMuted(true);
        activities->setAudioMuted(false);
        QTest::qWait(100);
        QCOMPARE(joins, previousJoins);
        QVERIFY(!activities->joined());
        auto* call = h.session->call();
        QVERIFY(call->connected());
        h.calls.simulateState(call->id(), driscord::call::Reconnecting{});
        QTRY_VERIFY(!call->connected());
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(call->connected());
        QTest::qWait(100);
        QCOMPARE(joins, previousJoins);
        QVERIFY(!activities->joined());
        QVERIFY(!activities->audioListening());
        QVERIFY(!activities->audioEnabled());
        QVERIFY(!activities->bridge());
        QVERIFY(!h.activitySocket.isOpen());
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        activities->open();
        QTRY_VERIFY(!activities->apps().empty());
        activities->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->audioEnabled());
    }

    void openingTheSwitcherPreservesTheCurrentLaunchBridgeAndVoiceConnection() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        auto* bridge = activities->bridge();
        const auto activityId = activities->activityId();
        QSignalSpy stopped(activities, &ActivitySession::runtimeStopped);
        activities->showPicker();
        QCOMPARE(activities->view(), ActivitySession::View::Picker);
        QTRY_VERIFY(!activities->apps().empty());
        QCOMPARE(activities->bridge(), bridge);
        QCOMPARE(activities->activityId(), activityId);
        QVERIFY(activities->connected());
        QVERIFY(h.activitySocket.isOpen());
        QVERIFY(stopped.isEmpty());
        QVERIFY(h.session->call()->connected());
        activities->open();
        QCOMPARE(activities->view(), ActivitySession::View::Activity);
        QCOMPARE(activities->bridge(), bridge);
    }

    void differentAppsKeepIndependentMembershipsBehindTheSharedView() {
        SessionHarness h;
        auto other = h.activityList.apps.front();
        other.app_id = "other";
        other.name = "Other app";
        h.activityList.apps.push_back(other);
        int joins = 0;
        QStringList left;
        h.http.setHandler([&](const test_support::HttpRequest& request) {
            if (request.method == "DELETE" && request.path.contains("/activities/"))
                left.append(request.path);
            if (request.method == "POST" && request.path.endsWith("/activities")) {
                ++joins;
                const auto app = QJsonDocument::fromJson(request.body).object().value("app_id").toString();
                auto launch = h.activityLaunch;
                if (app == QLatin1StringView("other")) {
                    launch.activity_id = "activity-two";
                    launch.app_id = "other";
                    launch.app_name = "Other app";
                }
                return test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(launch))};
            }
            return h.respond(request);
        });
        QVERIFY(voiceReady(h));
        test_support::FakeGatewaySocket firstSocket, secondSocket;
        int sockets = 0;
        Activities coordinator(
            &h.auth,
            &h.api,
            h.session->users(),
            h.http.baseUrl(),
            nullptr,
            nullptr,
            [&]() -> driscord::gateway::Socket* { return sockets++ == 0 ? &firstSocket : &secondSocket; });
        QAbstractItemModelTester modelTester(coordinator.sessionsModel(),
                                             QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy modelResets(coordinator.sessionsModel(), &QAbstractItemModel::modelReset);
        coordinator.setCall(h.session->call());
        coordinator.showPicker();
        QTRY_VERIFY(!coordinator.apps().empty());
        coordinator.choose(QStringLiteral("board"));
        QTRY_VERIFY(firstSocket.isOpen());
        firstSocket.frame(snapshot().toStdString());
        auto* first = coordinator.currentSession();
        QTRY_VERIFY(first->connected());
        QObject launchOwner;
        coordinator.setVideoSurface(&launchOwner, first->activityId(), true);
        QVERIFY(first->videoSurfaceRequested());
        coordinator.setVideoSurface(&launchOwner, first->activityId(), false);
        QVERIFY(!first->videoSurfaceRequested());
        auto* firstBridge = first->bridge();
        QPersistentModelIndex firstRow(coordinator.sessionsModel()->index(0, 0));
        const auto sessionRole = coordinator.sessionsModel()->roleNames().key(QByteArrayLiteral("session"));
        coordinator.choose(QStringLiteral("other"));
        auto* second = coordinator.currentSession();
        QVERIFY(second != first);
        QTRY_VERIFY(secondSocket.isOpen());
        auto frame = *driscord::api::parse<handlers::ActivitySnapshotFrame>(snapshot().toStdString());
        frame.activity_id = "activity-two";
        frame.app_id = "other";
        secondSocket.frame(driscord::api::write(handlers::ActivityServerFrame{frame}));
        QTRY_VERIFY(second->connected());
        QVERIFY(first->connected());
        QCOMPARE(coordinator.view(), Activities::View::Activity);
        QCOMPARE(first->view(), ActivitySession::View::Call);
        QCOMPARE(second->view(), ActivitySession::View::Activity);
        QVERIFY(!first->audioAvailable());
        QVERIFY(first->audioEnabled());
        QVERIFY(second->audioEnabled());
        QVERIFY(firstRow.isValid());
        QCOMPARE(firstRow.data(sessionRole).value<ActivitySession*>(), first);
        QVERIFY(modelResets.empty());
        QVERIFY(firstSocket.isOpen());
        QCOMPARE(first->bridge(), firstBridge);
        QVERIFY(first->bridge() != second->bridge());
        QVERIFY(first->authorization() != second->authorization());
        QCOMPARE(coordinator.sessions().size(), 2);
        coordinator.popOut(nullptr);
        coordinator.present(nullptr);
        QCOMPARE(coordinator.currentSession(), second);
        coordinator.popOut(first);
        QVERIFY(first->pictureInPicture());
        QCOMPARE(second->view(), ActivitySession::View::Activity);
        coordinator.minimize();
        QVERIFY(first->pictureInPicture());
        coordinator.present(second);
        QVERIFY(first->pictureInPicture());
        coordinator.popOut(second);
        QVERIFY(!first->pictureInPicture());
        QVERIFY(second->pictureInPicture());
        QCOMPARE(coordinator.view(), Activities::View::Call);
        coordinator.present(first);
        QCOMPARE(coordinator.currentSession(), first);
        QVERIFY(second->pictureInPicture());
        coordinator.present(second);
        QCOMPARE(coordinator.currentSession(), second);
        QCOMPARE(first->view(), ActivitySession::View::Call);
        QCOMPARE(second->view(), ActivitySession::View::Activity);
        QCOMPARE(first->bridge(), firstBridge);
        QCOMPARE(joins, 2);
        auto firstSummary = *audioActivity().activity;
        firstSummary.preview->video = true;
        auto secondSummary = firstSummary;
        secondSummary.activity_id = "activity-two";
        secondSummary.app_id = "other";
        coordinator.updateAvailability({.server_id = handlers::ServerId{1},
                                        .channel_id = handlers::ChannelId{10},
                                        .activities = std::vector{firstSummary, secondSummary}});
        QVERIFY(h.calls.activityPreviewSources.contains(QStringLiteral("activity-one")));
        QVERIFY(h.calls.activityPreviewSources.contains(QStringLiteral("activity-two")));
        QObject firstVideoOwner, secondVideoOwner;
        coordinator.setVideoSurface(&firstVideoOwner, first->activityId(), true);
        coordinator.setVideoSurface(&secondVideoOwner, second->activityId(), true);
        QVERIFY(first->videoSurfaceRequested());
        QVERIFY(second->videoSurfaceRequested());
        coordinator.setVideoSurface(&firstVideoOwner, first->activityId(), false);
        QVERIFY(!first->videoSurfaceRequested());
        QVERIFY(second->videoSurfaceRequested());
        first->setAudioMuted(true);
        QVERIFY(first->audioMuted());
        QVERIFY(!second->audioMuted());
        QVERIFY(!first->audioEnabled());
        QVERIFY(second->audioEnabled());
        coordinator.setAudioSuppressed(true);
        QVERIFY(first->audioSuppressed());
        QVERIFY(second->audioSuppressed());
        coordinator.setAudioSuppressed(false);
        auto* secondBridge = second->bridge();
        firstSocket.closed();
        QVERIFY(secondSocket.isOpen());
        QVERIFY(second->connected());
        QCOMPARE(second->bridge(), secondBridge);
        QTRY_VERIFY(firstSocket.isOpen());
        firstSocket.frame(snapshot().toStdString());
        QTRY_VERIFY(first->connected());
        QVERIFY(left.isEmpty());
        QCOMPARE(joins, 2);
        coordinator.choose(QStringLiteral("board"));
        QCOMPARE(coordinator.currentSession(), first);
        QCOMPARE(coordinator.view(), Activities::View::Activity);
        QCOMPARE(first->view(), ActivitySession::View::Activity);
        QCOMPARE(second->view(), ActivitySession::View::Call);
        QCOMPARE(first->bridge(), firstBridge);
        QCOMPARE(second->bridge(), secondBridge);
        coordinator.choose(QStringLiteral("board"));
        QCOMPARE(joins, 2);
        coordinator.minimize();
        QCOMPARE(coordinator.view(), Activities::View::Call);
        QCOMPARE(first->view(), ActivitySession::View::Call);
        QCOMPARE(second->view(), ActivitySession::View::Call);
        QVERIFY(first->joined());
        QVERIFY(second->connected());
        QVERIFY(second->audioEnabled());
        coordinator.open();
        QCOMPARE(coordinator.currentSession(), first);
        QCOMPARE(coordinator.view(), Activities::View::Activity);
        QCOMPARE(first->bridge(), firstBridge);
        coordinator.showPicker();
        QCOMPARE(coordinator.view(), Activities::View::Picker);
        QCOMPARE(first->view(), ActivitySession::View::Call);
        QVERIFY(first->connected());
        QCOMPARE(first->bridge(), firstBridge);
        coordinator.choose(QStringLiteral("board"));
        first->leave();
        QCOMPARE(coordinator.view(), Activities::View::Call);
        QVERIFY(!firstSocket.isOpen());
        QVERIFY(secondSocket.isOpen());
        QVERIFY(second->connected());
        QVERIFY(second->videoSurfaceRequested());
        QCOMPARE(h.calls.activityPreviewSources, QStringList{QStringLiteral("activity-two")});
        QTRY_COMPARE(left.size(), 1);
        QVERIFY(left.front().endsWith("/activities/activity-one"));
        coordinator.open();
        QCOMPARE(coordinator.currentSession(), second);
        QCOMPARE(coordinator.view(), Activities::View::Activity);
        QCOMPARE(second->bridge(), secondBridge);
        QVERIFY(modelResets.empty());
        QVERIFY(firstRow.isValid());
        coordinator.end();
        QVERIFY(!secondSocket.isOpen());
        QVERIFY(first->ended());
        QVERIFY(second->ended());
        QVERIFY(!coordinator.videoSurfaceRequested());
        QVERIFY(h.calls.activityPreviewSources.empty());
        coordinator.choose(QStringLiteral("board"));
        QCOMPARE(joins, 2);
    }

    void passiveJoinIsCancelledWhenItsAudioOrVideoDemandDisappears_data() {
        QTest::addColumn<bool>("audio");
        QTest::newRow("auto-audio-disabled") << true;
        QTest::newRow("last-video-surface-hidden") << false;
    }

    void automaticListeningKeepsEachAppsAudioAndDemandIndependent() {
        SessionHarness h;
        std::vector<bool> listenerModes;
        h.http.setHandler([&h, &listenerModes](const test_support::HttpRequest& request) {
            if (request.method == "POST" && request.path.endsWith("/activities")) {
                const auto body = QJsonDocument::fromJson(request.body).object();
                listenerModes.push_back(body.value(QStringLiteral("listener")).toBool());
                auto launch = h.activityLaunch;
                if (body.value(QStringLiteral("app_id")).toString() == QLatin1StringView("other")) {
                    launch.activity_id = "activity-two";
                    launch.app_id = "other";
                    launch.app_name = "Other app";
                }
                return test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(launch))};
            }
            return h.respond(request);
        });
        QVERIFY(voiceReady(h));
        test_support::FakeGatewaySocket firstSocket, secondSocket;
        int sockets = 0;
        Activities coordinator(
            &h.auth,
            &h.api,
            h.session->users(),
            h.http.baseUrl(),
            nullptr,
            nullptr,
            [&]() -> driscord::gateway::Socket* { return sockets++ == 0 ? &firstSocket : &secondSocket; });
        coordinator.setCall(h.session->call());
        auto firstSummary = *audioActivity().activity;
        firstSummary.preview->video = true;
        auto secondSummary = firstSummary;
        secondSummary.activity_id = "activity-two";
        secondSummary.app_id = "other";
        coordinator.updateAvailability({.server_id = handlers::ServerId{1},
                                        .channel_id = handlers::ChannelId{10},
                                        .activities = std::vector{firstSummary, secondSummary}});
        coordinator.setAutoListen(true);
        QTRY_VERIFY(firstSocket.isOpen() && secondSocket.isOpen());
        firstSocket.frame(snapshot().toStdString());
        auto frame = *driscord::api::parse<handlers::ActivitySnapshotFrame>(snapshot().toStdString());
        frame.activity_id = "activity-two";
        frame.app_id = "other";
        secondSocket.frame(driscord::api::write(handlers::ActivityServerFrame{frame}));
        auto* first = coordinator.sessionForActivity(QStringLiteral("activity-one"));
        auto* second = coordinator.sessionForActivity(QStringLiteral("activity-two"));
        QVERIFY(first);
        QVERIFY(second);
        QTRY_VERIFY(first->audioEnabled() && second->audioEnabled());
        QCOMPARE(listenerModes, std::vector<bool>({true, true}));
        first->setAudioMuted(true);
        QVERIFY(!first->audioEnabled());
        QVERIFY(second->audioEnabled());
        coordinator.setAudioSuppressed(true);
        QVERIFY(first->audioSuppressed());
        QVERIFY(second->audioSuppressed());
        QVERIFY(!second->audioEnabled());
        coordinator.setAudioSuppressed(false);
        QVERIFY(!first->audioEnabled());
        QVERIFY(second->audioEnabled());
        first->setAudioMuted(false);
        QObject firstOwner, secondOwner;
        coordinator.setVideoSurface(&firstOwner, first->activityId(), true);
        coordinator.setVideoSurface(&secondOwner, second->activityId(), true);
        coordinator.setVideoSurface(&firstOwner, first->activityId(), false);
        QVERIFY(!first->videoSurfaceRequested());
        QVERIFY(second->videoSurfaceRequested());
        coordinator.choose(QStringLiteral("board"));
        QTRY_COMPARE(listenerModes.size(), 3);
        QVERIFY(!listenerModes.back());
        QCOMPARE(first->view(), ActivitySession::View::Activity);
        coordinator.updateAvailability({.server_id = handlers::ServerId{1},
                                        .channel_id = handlers::ChannelId{10},
                                        .activities = std::vector{secondSummary}});
        QVERIFY(first->audioEnabled());
        QVERIFY(second->audioEnabled());
        QCOMPARE(first->view(), ActivitySession::View::Activity);
        firstSocket.closed({.code = 4004, .http_status = {}});
        QVERIFY(!first->joined());
        QVERIFY(second->connected());
        QVERIFY(second->audioEnabled());
        QVERIFY(second->videoSurfaceRequested());
        coordinator.choose(QStringLiteral("other"));
        QTRY_COMPARE(listenerModes.size(), 4);
        coordinator.setAutoListen(false);
        QVERIFY(second->connected());
        QVERIFY(second->audioEnabled());
        QCOMPARE(second->view(), ActivitySession::View::Activity);
        coordinator.end();
    }

    void coordinatorCancelsAPendingListenerWhenItsLastDemandDisappears_data() {
        QTest::addColumn<bool>("audio");
        QTest::newRow("automatic-audio") << true;
        QTest::newRow("monitor-video") << false;
    }

    void coordinatorCancelsAPendingListenerWhenItsLastDemandDisappears() {
        QFETCH(bool, audio);
        SessionHarness h;
        int posts = 0;
        h.http.setHandler([&h, &posts](const test_support::HttpRequest& request) {
            auto response = h.respond(request);
            if (request.method == "POST" && request.path.endsWith("/activities")) {
                ++posts;
                response.delayMs = 120;
            }
            return response;
        });
        QVERIFY(voiceReady(h));
        auto entry = audioActivity();
        entry.activity->preview->audio = audio;
        entry.activity->preview->video = true;
        auto* coordinator = h.session->activities();
        coordinator->updateAvailability(entry);
        QObject owner;
        if (audio)
            coordinator->setAutoListen(true);
        else {
            coordinator->setVideoSurface(&owner, QStringLiteral("activity-one"), true);
            coordinator->joinForVideoSurface(QStringLiteral("board"));
        }
        auto* instance = coordinator->currentSession();
        QVERIFY(instance);
        QTRY_COMPARE(posts, 1);
        QVERIFY(instance->pending());
        QCOMPARE(instance->videoSurfaceRequested(), !audio);
        if (audio)
            coordinator->setAutoListen(false);
        else
            coordinator->setVideoSurface(&owner, QStringLiteral("activity-one"), false);
        QTRY_VERIFY(std::ranges::any_of(h.http.requests(), [](const test_support::HttpRequest& request) {
            return request.method == "DELETE" && request.path.endsWith("/activities/activity-one");
        }));
        QVERIFY(!instance->joined());
        QVERIFY(!instance->pending());
        QVERIFY(!instance->bridge());
        QVERIFY(h.activitySocket.urls.empty());
    }

    void passiveJoinIsCancelledWhenItsAudioOrVideoDemandDisappears() {
        QFETCH(bool, audio);
        SessionHarness h;
        int posts = 0;
        h.http.setHandler([&h, &posts](const test_support::HttpRequest& request) {
            auto response = h.respond(request);
            if (request.method == "POST" && request.path.endsWith("/activities")) {
                ++posts;
                response.delayMs = 120;
            }
            return response;
        });
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        activities->updateAvailability(audioActivity());
        if (audio) {
            activities->setAutoListen(true);
        } else {
            activities->setVideoSurfaceRequested(true);
            activities->joinForVideoSurface(QStringLiteral("board"));
        }
        QTRY_COMPARE(posts, 1);
        if (audio)
            activities->setAutoListen(false);
        else
            activities->setVideoSurfaceRequested(false);
        QTRY_VERIFY(std::ranges::any_of(h.http.requests(), [](const test_support::HttpRequest& request) {
            return request.method == "DELETE" && request.path.endsWith("/activities/activity-one");
        }));
        QVERIFY(!activities->joined());
        QVERIFY(!activities->pending());
        QVERIFY(!activities->bridge());
        QVERIFY(h.activitySocket.urls.empty());
    }

    void automaticAudioPreferenceDoesNotRetainAnUnusedVideoOnlyListener() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        activities->setAutoListen(true);
        auto entry = audioActivity();
        entry.activity->preview->audio = false;
        entry.activity->preview->video = true;
        activities->updateAvailability(entry);
        activities->setVideoSurfaceRequested(true);
        activities->joinForVideoSurface(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        activities->setVideoSurfaceRequested(false);
        QVERIFY(!activities->joined());
        QVERIFY(!activities->bridge());
        QVERIFY(activities->autoListen());
    }

    void disablingAutomaticAudioKeepsAnExistingVideoListenerSilent() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        auto entry = audioActivity();
        entry.activity->preview->video = true;
        activities->setVideoSurfaceRequested(true);
        activities->updateAvailability(entry);
        activities->setAutoListen(true);
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        QVERIFY(activities->audioEnabled());
        const auto* bridge = activities->bridge();
        activities->setAutoListen(false);
        QVERIFY(activities->connected());
        QVERIFY(activities->videoSurfaceRequested());
        QCOMPARE(activities->bridge(), bridge);
        QVERIFY(!activities->audioListening());
        QVERIFY(!activities->audioEnabled());
        activities->setVideoSurfaceRequested(false);
        QTRY_VERIFY(!activities->joined());
        QVERIFY(!activities->bridge());
    }

    void pictureInPictureRetainsInteractiveCapabilitiesAuthorizationAndVideoDemand() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activity = activitySession(h);
        activity->setPictureInPicture(true);
        QVERIFY(!activity->pictureInPicture());
        QVERIFY(activityReady(h));
        QSignalSpy navigations(activity, &ActivitySession::navigationChanged);
        QVERIFY(activity->allowsNavigation(activity->browserUrl(), true));
        QCOMPARE(navigations.count(), 0);
        QVERIFY(activity->acceptNavigation(activity->browserUrl(), true));
        QCOMPARE(navigations.count(), 1);
        auto* bridge = activity->bridge();
        const auto navigation = activity->previewNavigation();
        QQuickItem video;
        video.setSize({320, 180});
        activity->setVideoItem(bridge, &video);
        const QRectF videoRect(10, 20, 200, 100);
        activity->submitVideoRect(bridge, navigation, activity->previewRevision(), videoRect);
        QVERIFY(activity->videoRect().isEmpty());
        QSignalSpy replies(bridge, &ActivityBridge::message);
        bridge->relay(navigation, kOrigin, authorizationRequest(QStringLiteral("pip-login")));
        QVERIFY(activity->authorization()->active());

        activity->setPictureInPicture(true);
        QCOMPARE(activity->view(), ActivitySession::View::PictureInPicture);
        activity->submitVideoRect(nullptr, navigation, activity->previewRevision(), videoRect);
        activity->submitVideoRect(bridge, QStringLiteral("stale"), activity->previewRevision(), videoRect);
        QVERIFY(activity->videoRect().isEmpty());
        activity->submitVideoRect(bridge, navigation, activity->previewRevision(), videoRect);
        QCOMPARE(activity->videoRect(), videoRect);
        activity->setVideoSurfaceRequested(true);
        activity->setVideoSurfaceRequested(false);
        QCOMPARE(activity->videoRect(), videoRect);
        activity->minimize();
        QVERIFY(activity->pictureInPicture());
        QVERIFY(activity->authorization()->active());
        QVERIFY(activity->canUseBrowserCapabilities(bridge));
        QVERIFY(!activity->canUseBrowserCapabilities(nullptr));
        QCOMPARE(activity->bridge(), bridge);
        QVERIFY(replies.empty()); // Still demands video; no disable/re-enable pulse.
        const QUrl callback(
            QStringLiteral("https://app.example.test/callback#state=request-state-123456789&result=opaque"));
        activity->authorization()->complete(callback);
        QTRY_COMPARE(replies.size(), 1);
        auto reply = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(reply.value(QStringLiteral("type")).toString(), QStringLiteral("authorization"));
        QCOMPARE(reply.value(QStringLiteral("requestId")).toString(), QStringLiteral("pip-login"));

        bridge->relay(navigation, kOrigin, authorizationRequest(QStringLiteral("pip-close")));
        QVERIFY(activity->authorization()->active());
        activity->setPictureInPicture(false);
        QVERIFY(activity->videoRect().isEmpty());
        QVERIFY(!activity->authorization()->active());
        QCOMPARE(activity->view(), ActivitySession::View::Call);
        QVERIFY(activity->joined());
        QVERIFY(!activity->canUseBrowserCapabilities(bridge));
        reply = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(reply.value(QStringLiteral("type")).toString(), QStringLiteral("media-demand"));
        QVERIFY(!reply.value(QStringLiteral("video")).toBool());
        activity->setPictureInPicture(true);
        reply = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QVERIFY(reply.value(QStringLiteral("video")).toBool());
        activity->open();
        QCOMPARE(activity->view(), ActivitySession::View::Activity);
        QVERIFY(!activity->pictureInPicture());
        activity->setPictureInPicture(true);
        activity->leave();
        QVERIFY(!activity->pictureInPicture());
        QVERIFY(!activity->joined());
    }

    void videoDemandIsIndependentOfAutomaticAudioAndWindowVisibility() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        auto entry = audioActivity();
        entry.activity->preview->video = true;
        activities->updateAvailability(entry);
        activities->setVideoSurfaceRequested(true);
        activities->joinForVideoSurface(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        QVERIFY(!activities->autoListen());
        QVERIFY(!activities->audioEnabled());
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy events(bridge, &ActivityBridge::message);
        bridge->relay(
            activities->previewNavigation(),
            kOrigin,
            QStringLiteral(R"({"source":"driscord-activity-app","type":"getContext","requestId":"media-context"})"));
        QCOMPARE(events.size(), 1);
        const auto context = QJsonDocument::fromJson(events.back().front().toString().toUtf8())
                                 .object()
                                 .value(QStringLiteral("context"))
                                 .toObject();
        QVERIFY(context.value(QStringLiteral("mediaDemand")).toObject().value(QStringLiteral("video")).toBool());

        activities->setPictureInPicture(true);
        QVERIFY(activities->pictureInPicture());
        QVERIFY(activities->audioListening());
        QCOMPARE(activities->bridge(), bridge);
        QVERIFY(activities->canUseBrowserCapabilities(bridge));
        activities->minimize();
        QVERIFY(activities->pictureInPicture());
        activities->setPictureInPicture(false);
        activities->open();
        QVERIFY(activities->audioListening());
        activities->setVideoSurfaceRequested(false);
        events.clear();
        activities->minimize();
        QCOMPARE(events.size(), 1);
        auto demand = QJsonDocument::fromJson(events.back().front().toString().toUtf8()).object();
        QCOMPARE(demand.value(QStringLiteral("type")).toString(), QStringLiteral("media-demand"));
        QVERIFY(!demand.value(QStringLiteral("video")).toBool());
        QVERIFY(activities->audioEnabled());

        emit h.calls.activityPreviewDemandChanged(h.session->call()->id(), QStringLiteral("activity-one"), true);
        demand = QJsonDocument::fromJson(events.back().front().toString().toUtf8()).object();
        QVERIFY(demand.value(QStringLiteral("video")).toBool());
        QVERIFY(!activities->autoListen());
        emit h.calls.activityPreviewDemandChanged(h.session->call()->id(), QStringLiteral("activity-one"), false);
        demand = QJsonDocument::fromJson(events.back().front().toString().toUtf8()).object();
        QVERIFY(!demand.value(QStringLiteral("video")).toBool());
    }

    void transientAudioJoinFailureRetriesWithoutOpeningTheActivity_data() {
        QTest::addColumn<int>("status");
        QTest::newRow("voice-proof-not-ready") << 403;
        QTest::newRow("transient-server-failure") << 500;
    }

    void transientAudioJoinFailureRetriesWithoutOpeningTheActivity() {
        QFETCH(int, status);
        int posts = 0;
        SessionHarness h;
        countActivityPosts(h, posts, 1, status);
        QVERIFY(h.ready());
        auto* activities = activitySession(h);
        QSignalSpy failed(activities, &ActivitySession::failed);
        h.notices.inform(QStringLiteral("Unrelated notice"));
        activities->setAutoListen(true);
        activities->updateAvailability(audioActivity());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_COMPARE(posts, 1);
        QVERIFY(!activities->joined());
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        QCOMPARE(failed.size(), 0);
        QVERIFY(activities->error().isEmpty());
        QCOMPARE(h.notices.text(), QStringLiteral("Unrelated notice"));

        QTRY_COMPARE(posts, 2);
        QVERIFY(QTest::qWaitFor([&h] { return h.activitySocket.isOpen(); }));
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        QVERIFY(activities->audioEnabled());
        QCOMPARE(failed.size(), 0);
        QVERIFY(activities->error().isEmpty());
        QCOMPARE(h.notices.text(), QStringLiteral("Unrelated notice"));
    }

    void failedAutomaticAudioJoinReportsOnceAfterItsRetryBudget_data() {
        transientAudioJoinFailureRetriesWithoutOpeningTheActivity_data();
    }

    void failedAutomaticAudioJoinReportsOnceAfterItsRetryBudget() {
        QFETCH(int, status);
        int posts = 0;
        SessionHarness h;
        countActivityPosts(h, posts, 10, status);
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        QSignalSpy failed(activities, &ActivitySession::failed);
        activities->setAutoListen(true);
        activities->updateAvailability(audioActivity());
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(posts, 3);
        QVERIFY(!activities->joined());
        QVERIFY(!activities->pending());
        QVERIFY(!activities->error().isEmpty());
        QCOMPARE(h.notices.text(), activities->error());
        verifyListenerRetryStopped(activities);
        QCOMPARE(posts, 3);
        QCOMPARE(failed.size(), 1);
    }

    void monitorStartedListenerRetriesAfterVoiceBecomesConnected_data() {
        QTest::addColumn<bool>("recover");
        QTest::addColumn<int>("audioMode");
        QTest::newRow("automatic-audio-recovers") << true << 0;
        QTest::newRow("automatic-audio-exhausted") << false << 0;
        QTest::newRow("automatic-audio-off-recovers") << true << 1;
        QTest::newRow("automatic-audio-off-exhausted") << false << 1;
        QTest::newRow("muted-audio-recovers") << true << 2;
        QTest::newRow("muted-audio-exhausted") << false << 2;
        QTest::newRow("video-only-recovers") << true << 3;
        QTest::newRow("video-only-exhausted") << false << 3;
    }

    void monitorStartedListenerRetriesAfterVoiceBecomesConnected() {
        QFETCH(bool, recover);
        QFETCH(int, audioMode);
        int posts = 0;
        SessionHarness h;
        countActivityPosts(h, posts, recover ? 1 : 10, 403);
        QVERIFY(h.ready());
        auto* activities = activitySession(h);
        activities->setAutoListen(audioMode != 1);
        auto entry = audioActivity();
        entry.activity->preview->audio = audioMode != 3;
        entry.activity->preview->video = true;
        activities->updateAvailability(entry);
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        activities->setAudioMuted(audioMode == 2);

        // A monitor can react to Connected before Activities' state handler.
        // That handler refreshes the pending listener and clears its POST guard.
        activities->setCall(nullptr);
        const auto monitor = connect(call, &Call::stateChanged, activities, [activities, call] {
            if (call->connected()) {
                activities->setVideoSurfaceRequested(true);
                activities->joinForVideoSurface(QStringLiteral("board"));
            }
        });
        activities->setCall(call);
        QSignalSpy failed(activities, &ActivitySession::failed);
        h.notices.inform(QStringLiteral("Unrelated notice"));
        h.calls.simulateConnected(call->id());
        QTRY_COMPARE(posts, 1);
        QCOMPARE(failed.size(), 0);
        QVERIFY(activities->error().isEmpty());
        QCOMPARE(h.notices.text(), QStringLiteral("Unrelated notice"));

        // No new availability event should be required to recover the listener.
        QTRY_COMPARE_WITH_TIMEOUT(posts, recover ? 2 : 3, 2500);
        if (recover) {
            QTRY_VERIFY(h.activitySocket.isOpen());
            h.activitySocket.frame(snapshot().toStdString());
            QTRY_VERIFY(activities->connected());
            QCOMPARE(activities->audioEnabled(), audioMode == 0);
            QCOMPARE(failed.size(), 0);
            QCOMPARE(h.notices.text(), QStringLiteral("Unrelated notice"));
            QCOMPARE(h.session->call(), call);
            QCOMPARE(activities->view(), ActivitySession::View::Call);
            activities->setVideoSurfaceRequested(false);
            if (audioMode == 0)
                QVERIFY(activities->audioEnabled());
            else if (audioMode == 2)
                QVERIFY(!activities->audioEnabled());
            else
                QVERIFY(!activities->joined());
        } else {
            QTRY_COMPARE(failed.size(), 1);
            QVERIFY(!activities->joined());
            verifyListenerRetryStopped(activities);
            QCOMPARE(posts, 3);
            QCOMPARE(failed.size(), 1);
        }
        disconnect(monitor);
    }

    void monitorListenerRetryStopsWhenTheLastSurfaceClosesAndReopens_data() {
        QTest::addColumn<bool>("mutedPending");
        QTest::newRow("video-only-after-failure") << false;
        QTest::newRow("muted-audio-during-request") << true;
    }

    void monitorListenerRetryStopsWhenTheLastSurfaceClosesAndReopens() {
        QFETCH(bool, mutedPending);
        int posts = 0;
        SessionHarness h;
        h.http.setHandler([&h, &posts, mutedPending](const test_support::HttpRequest& request) {
            if (request.method == "POST" && request.path.endsWith("/activities")) {
                ++posts;
                if (posts == 1)
                    return test_support::HttpResponse{.status = 403, .delayMs = mutedPending ? 150 : 0};
            }
            return h.respond(request);
        });
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        auto entry = audioActivity();
        entry.activity->preview->audio = mutedPending;
        entry.activity->preview->video = true;
        activities->updateAvailability(entry);
        activities->setAudioMuted(mutedPending);
        activities->setAutoListen(mutedPending);
        QSignalSpy failed(activities, &ActivitySession::failed);
        activities->setVideoSurfaceRequested(true);
        QTRY_COMPARE(posts, 1);
        if (mutedPending)
            QVERIFY(activities->pending());
        else
            QTRY_VERIFY(!activities->pending());
        QCOMPARE(failed.size(), 0);
        activities->setVideoSurfaceRequested(false);
        if (mutedPending)
            QTest::qWait(900); // Cover the delayed HTTP failure and a possible retry after cancellation.
        verifyListenerRetryStopped(activities);
        QCOMPARE(posts, 1);
        QVERIFY(!activities->pending());
        QVERIFY(!activities->joined());
        activities->setVideoSurfaceRequested(true);
        QTRY_COMPARE(posts, 2);
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        QVERIFY(!activities->audioEnabled());
        QCOMPARE(activities->autoListen(), mutedPending);
        QCOMPARE(failed.size(), 0);
    }

    void aMonitorCannotReplaceAnExplicitActivityPicker_data() {
        QTest::addColumn<bool>("choose");
        QTest::newRow("explicit-choice") << true;
        QTest::newRow("resume-monitor-after-dismissal") << false;
    }

    void aMonitorCannotReplaceAnExplicitActivityPicker() {
        QFETCH(bool, choose);
        SessionHarness h;
        QVERIFY(voiceReady(h));
        std::vector<bool> listenerModes;
        h.activityList.activity = audioActivity().activity;
        h.activityList.activity->preview->video = true;
        h.http.setHandler([&h, &listenerModes](const test_support::HttpRequest& request) {
            auto response = h.respond(request);
            if (request.path.endsWith("/activities")) {
                if (request.method == "GET")
                    response.delayMs = 120;
                else if (request.method == "POST")
                    listenerModes.push_back(
                        QJsonDocument::fromJson(request.body).object().value(QStringLiteral("listener")).toBool());
            }
            return response;
        });
        auto* activities = activitySession(h);
        activities->setVideoSurfaceRequested(true);
        activities->open();
        QTRY_COMPARE(activities->apps().size(), 1);
        QCOMPARE(activities->view(), ActivitySession::View::Picker);
        QVERIFY(listenerModes.empty());
        activities->joinForVideoSurface(QStringLiteral("board"));
        QTest::qWait(40);
        QCOMPARE(activities->view(), ActivitySession::View::Picker);
        QVERIFY(listenerModes.empty());
        if (choose)
            activities->choose(QStringLiteral("board"));
        else
            activities->minimize();
        QTRY_COMPARE(listenerModes.size(), 1);
        QCOMPARE(listenerModes.front(), !choose);
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        QCOMPARE(activities->audioEnabled(), choose);
        QCOMPARE(activities->view(), choose ? ActivitySession::View::Activity : ActivitySession::View::Call);
        QVERIFY(!activities->autoListen());
    }

    void explicitActivityJoinFailureStillReportsImmediately() {
        int posts = 0;
        SessionHarness h;
        countActivityPosts(h, posts, 10, 403);
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        activities->updateAvailability(audioActivity());
        QSignalSpy failed(activities, &ActivitySession::failed);
        activities->choose(QStringLiteral("board"));
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(posts, 1);
        QCOMPARE(h.notices.text(), activities->error());
    }

    void openingAndMinimizingAPendingAutomaticJoinKeepsExplicitFailureVisible() {
        int posts = 0;
        SessionHarness h;
        h.http.setHandler([&h, &posts](const test_support::HttpRequest& request) {
            if (request.method == "POST" && request.path.endsWith("/activities")) {
                ++posts;
                return test_support::HttpResponse{.status = 403, .delayMs = 120};
            }
            return h.respond(request);
        });
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        QSignalSpy failed(activities, &ActivitySession::failed);
        activities->setAutoListen(true);
        activities->updateAvailability(audioActivity());
        QTRY_COMPARE(posts, 1);
        activities->open();
        activities->minimize();
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(posts, 2);
        QCOMPARE(h.notices.text(), activities->error());
        verifyListenerRetryStopped(activities);
        QCOMPARE(posts, 2);
        QCOMPARE(failed.size(), 1);
    }

    void stoppingDuringAudioRetryCancelsItAndPersistsMute() {
        int posts = 0;
        SessionHarness h;
        countActivityPosts(h, posts, 10);
        QVERIFY(h.ready());
        auto* activities = activitySession(h);
        activities->setAutoListen(true);
        activities->updateAvailability(audioActivity());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_COMPARE(posts, 1);
        auto* retry = activities->findChild<QTimer*>(Qt::FindDirectChildrenOnly);
        QVERIFY(retry);
        QTRY_VERIFY(retry->isActive());
        QVERIFY(!activities->joined());

        activities->setAudioMuted(true);
        QVERIFY(activities->audioMuted());
        QSettings().sync();
        QVERIFY(audio_settings_store::activityMuted(handlers::ServerId{1},
                                                    handlers::ChannelId{10},
                                                    QStringLiteral("board")));
        verifyListenerRetryStopped(activities);
        QCOMPARE(posts, 1);
        QVERIFY(!activities->joined());
    }

    void changingAudioSourceCancelsThePreviousRetryTimer() {
        int posts = 0;
        SessionHarness h;
        countActivityPosts(h, posts, 1);
        QVERIFY(h.ready());
        auto* activities = activitySession(h);
        activities->setAutoListen(true);
        activities->updateAvailability(audioActivity());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_COMPARE(posts, 1);
        auto* retry = activities->findChild<QTimer*>(Qt::FindDirectChildrenOnly);
        QVERIFY(retry);
        QTRY_VERIFY(retry->isActive());
        QVERIFY(!activities->joined());

        h.activityLaunch.activity_id = "activity-two";
        activities->updateAvailability(audioActivity("activity-two"));
        QTRY_COMPARE(posts, 2);
        QVERIFY(QTest::qWaitFor([&h] { return h.activitySocket.isOpen(); }));
        h.activitySocket.frame(snapshot().replace("activity-one", "activity-two").toStdString());
        QTRY_VERIFY(activities->connected());
        verifyListenerRetryStopped(activities);
        QCOMPARE(posts, 2);
        QCOMPARE(activities->activityId(), QStringLiteral("activity-two"));
    }

    void browserFailureKeepsTheAudioPreferenceUnmutedAndBoundsRetries() {
        int posts = 0;
        SessionHarness h;
        countActivityPosts(h, posts);
        QVERIFY(h.ready());
        auto* activities = activitySession(h);
        activities->setAutoListen(true);
        activities->updateAvailability(audioActivity());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_COMPARE(posts, 1);
        QVERIFY(QTest::qWaitFor([&h] { return h.activitySocket.isOpen(); }));
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());

        for (int attempt = 2; attempt <= 3; ++attempt) {
            activities->browserFailed();
            QTRY_COMPARE(posts, attempt);
            QVERIFY(QTest::qWaitFor([&h] { return h.activitySocket.isOpen(); }));
            h.activitySocket.frame(snapshot().toStdString());
            QTRY_VERIFY(activities->connected());
            QVERIFY(!activities->audioMuted());
        }
        QVERIFY(!QSettings().contains(QStringLiteral("audio/activities/1:10/") +
                                      QString::fromLatin1(QByteArrayLiteral("board").toHex()) +
                                      QStringLiteral("/muted")));
        activities->browserFailed();
        verifyListenerRetryStopped(activities);
        QCOMPARE(posts, 3);
        QVERIFY(!activities->audioMuted());
    }

    void audioPreviewAutoJoinsQuietlyAndMutePersistsForItsVoiceRoom() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* activities = activitySession(h);
        activities->setAutoListen(true);
        activities->updateAvailability({
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{10},
            .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                  .app_id = "board",
                                                  .app_name = "Board game",
                                                  .participant_count = 2,
                                                  .preview = handlers::ActivityPreview{.audio = true}},
        });
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QVERIFY(QTest::qWaitFor([&h] { return h.activitySocket.isOpen(); }));
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        QVERIFY(activities->audioAvailable());
        QVERIFY(activities->audioEnabled());

        activities->setAudioMuted(true);
        QVERIFY(activities->audioMuted());
        QVERIFY(!activities->audioEnabled());
        QSettings().sync();
        QVERIFY(audio_settings_store::activityMuted(handlers::ServerId{1},
                                                    handlers::ChannelId{10},
                                                    QStringLiteral("board")));
        activities->open();
        QCOMPARE(activities->view(), ActivitySession::View::Activity);
        QVERIFY(activities->audioMuted());
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QSignalSpy blocked(activities, &ActivitySession::audioEnableBlocked);
        const auto requestAudio = [&] {
            activities->bridge()->relay(
                activities->previewNavigation(),
                kOrigin,
                QStringLiteral(R"({"source":"driscord-activity-app","type":"requestAudio","requestId":"audio"})"));
        };
        requestAudio();
        QCOMPARE(blocked.count(), 1);
        QVERIFY(activities->audioMuted());
        activities->setAudioMuted(false);
        requestAudio();
        QCOMPARE(blocked.count(), 1);
        activities->setAudioSuppressed(true);
        requestAudio();
        QCOMPARE(blocked.count(), 2);
        QVERIFY(!activities->audioMuted());
        activities->setAudioSuppressed(false);
        activities->setAudioMuted(true);
        activities->minimize();
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        QVERIFY(activities->audioMuted());

        activities->leave();
        QVERIFY(activities->audioMuted());
        h.session->leaveCall();
        h.session->joinVoiceChannel(1, 10);
        auto* rejoinedCall = h.session->call();
        QVERIFY(rejoinedCall);
        h.calls.simulateConnected(rejoinedCall->id());
        QTRY_VERIFY(rejoinedCall->connected());
        activities = activitySession(h);
        QVERIFY(activities->audioMuted());
        QVERIFY(!activities->audioEnabled());

        h.session->leaveCall();
        h.session->joinVoiceChannel(1, 11);
        auto* otherRoomCall = h.session->call();
        QVERIFY(otherRoomCall);
        h.calls.simulateConnected(otherRoomCall->id());
        QTRY_VERIFY(otherRoomCall->connected());
        activities = activitySession(h);
        QVERIFY(!activities->audioMuted());
        activities->setAudioMuted(true);
        QSettings().sync();
        QVERIFY(audio_settings_store::activityMuted(handlers::ServerId{1},
                                                    handlers::ChannelId{11},
                                                    QStringLiteral("board")));
    }

    void openingAndMinimizingKeepBackgroundAudioAndTheSamePlayer() {
        SessionHarness h;
        std::vector<bool> listenerModes;
        h.http.setHandler([&h, &listenerModes](const test_support::HttpRequest& request) {
            if (request.method == "POST" && request.path.endsWith("/activities")) {
                const auto body = QJsonDocument::fromJson(request.body).object();
                listenerModes.push_back(body.value(QStringLiteral("listener")).toBool());
            }
            return h.respond(request);
        });
        QVERIFY(h.ready());
        auto* activities = activitySession(h);
        activities->setAutoListen(true);
        activities->updateAvailability(audioActivity());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        QTRY_COMPARE(listenerModes.size(), 1);
        QVERIFY(listenerModes.front());
        auto* bridge = activities->bridge();
        const auto browserUrl = activities->browserUrl();
        const auto connections = h.activitySocket.urls.size();
        QSignalSpy bridgeChanges(activities, &ActivitySession::bridgeChanged);

        activities->open();
        QTRY_COMPARE(listenerModes.size(), 2);
        QVERIFY(!listenerModes.back());
        QCOMPARE(activities->view(), ActivitySession::View::Activity);
        activities->minimize();
        QTest::qWait(40);
        QCOMPARE(listenerModes.size(), 2);
        QVERIFY(activities->connected());
        QVERIFY(activities->audioEnabled());
        QVERIFY(!activities->audioMuted());
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        QCOMPARE(activities->bridge(), bridge);
        QCOMPARE(activities->browserUrl(), browserUrl);
        QCOMPARE(h.activitySocket.urls.size(), connections);
        QCOMPARE(bridgeChanges.size(), 0);
        QVERIFY(call->connected());
    }

    void backgroundActivityStaysHiddenWhenVoiceRebindsItsBrowser() {
        int posts = 0;
        SessionHarness h;
        countActivityPosts(h, posts);
        QVERIFY(h.ready());
        auto* activities = activitySession(h);
        activities->setAutoListen(true);
        activities->updateAvailability(audioActivity());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        activities->open();
        QTRY_COMPARE(posts, 2);
        activities->minimize();
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        h.activityLaunch.url = "https://apps.example.test/board/rebound.html";
        h.calls.simulateState(call->id(), driscord::call::Reconnecting{});
        QTRY_VERIFY(!activities->connected());
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(h.activitySocket.isOpen() && h.activitySocket.urls.size() == 2);
        h.activitySocket.frame(snapshot(2).toStdString());
        QTRY_VERIFY(activities->connected());
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        QVERIFY(activities->audioEnabled());
    }

    void videoOnlyAndLegacyActivitySummariesDoNotAutoJoin() {
        const auto check = [](std::optional<handlers::ActivityPreview> preview) {
            SessionHarness h;
            if (!h.ready())
                return false;
            activitySession(h)->updateAvailability({
                .server_id = handlers::ServerId{1},
                .channel_id = handlers::ChannelId{10},
                .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                      .app_id = "board",
                                                      .app_name = "Board game",
                                                      .participant_count = 2,
                                                      .preview = std::move(preview)},
            });
            h.session->joinVoiceChannel(1, 10);
            auto* call = h.session->call();
            if (!call)
                return false;
            h.calls.simulateConnected(call->id());
            if (!QTest::qWaitFor([&call] { return call->connected(); }))
                return false;
            QTest::qWait(40);
            return !activitySession(h)->audioAvailable() && !activitySession(h)->joined() &&
                   h.activitySocket.urls.empty();
        };
        QVERIFY(check(handlers::ActivityPreview{.title = "Video", .video = true}));
        QVERIFY(check(std::nullopt));
    }

    void explicitJoinMinimizeAndLeaveKeepTheVoiceCall() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        auto* call = h.session->call();
        QVERIFY(!activities->joined());
        QVERIFY(h.activitySocket.urls.empty());
        QVERIFY(activityReady(h));
        QVERIFY(!activities->audioAvailable());
        QVERIFY(activities->joined());
        QPointer<ActivityBridge> bridge = activities->bridge();
        QVERIFY(bridge);
        QCOMPARE(activities->view(), ActivitySession::View::Activity);
        activities->minimize();
        QVERIFY(activities->joined());
        QCOMPARE(activities->bridge(), bridge.data());
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        activities->open();
        QCOMPARE(activities->bridge(), bridge.data());
        activities->leave();
        QVERIFY(!activities->joined());
        QVERIFY(!h.activitySocket.isOpen());
        QCOMPARE(h.session->call(), call);
        QVERIFY(call->connected());
        QVERIFY(std::ranges::none_of(h.calls.log, [](const auto& line) { return line.startsWith("leave:"); }));
    }

    void channelChoiceWaitsForVoiceAndReopensTheSameActivity() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* coordinator = h.session->activities();
        coordinator->updateAvailability(
            {.server_id = handlers::ServerId{1},
             .channel_id = handlers::ChannelId{10},
             .activity = handlers::ActivitySummary{
                 .activity_id = "activity-one",
                 .app_id = "board",
                 .app_name = "Board game",
                 .participant_count = 2,
                 .preview =
                     handlers::ActivityPreview{.title = "A video title", .subtitle = "Paused - 3:23", .video = true}}});
        const auto summary = coordinator->channelActivities().value(QStringLiteral("1:10")).toList().front().toMap();
        QCOMPARE(summary.value(QStringLiteral("previewTitle")).toString(), QStringLiteral("A video title"));
        QCOMPARE(summary.value(QStringLiteral("previewSubtitle")).toString(), QStringLiteral("Paused - 3:23"));
        QVERIFY(summary.value(QStringLiteral("previewVideo")).toBool());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        coordinator->choose(QStringLiteral("board"));
        auto* activities = coordinator->currentSession();
        QVERIFY(activities);
        QVERIFY(activities->pending());
        QVERIFY(!h.activitySocket.isOpen());
        h.calls.simulateConnected(call->id());
        QVERIFY(QTest::qWaitFor([&h] { return h.activitySocket.isOpen(); }));
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        auto* bridge = activities->bridge();
        activities->minimize();
        h.session->joinVoiceChannel(1, 10);
        activities->choose(QStringLiteral("board"));
        QCOMPARE(activities->view(), ActivitySession::View::Activity);
        QCOMPARE(activities->bridge(), bridge);
        QCOMPARE(h.session->call(), call);
    }

    void cefFailureReleasesTheMonitorAndPreviewSourceAfterItsCallbackReturns() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        h.activityList.activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                            .app_id = "board",
                                                            .app_name = "Video app",
                                                            .participant_count = 2,
                                                            .preview = handlers::ActivityPreview{.video = true}};
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QQuickItem surface;
        surface.setSize({320, 180});
        activities->setVideoSurfaceRequested(true);
        activities->setVideoItem(bridge, &surface);
        activities->submitVideoRect(bridge, activities->previewNavigation(), 1, QRectF(0, 0, 320, 180));
        emit h.calls.activityPreviewDemandChanged(h.session->call()->id(), QStringLiteral("activity-one"), true);
        QVERIFY(activities->previewRequested());
        QVERIFY(!activities->videoRect().isEmpty());
        QSignalSpy failures(activities, &ActivitySession::failed);
        CompletingCefBrowser browser;
        browser.classBegin();
        browser.setActivities(activities);
        browser.setBridge(bridge);
        // This test target intentionally has no CEF runtime. Its creation
        // failure exercises the same fatal-error path as renderer termination.
        browser.componentComplete();
        QVERIFY(!browser.error().isEmpty());
        QCOMPARE(activities->bridge(), bridge);
        browser.setSize({640, 360});
        QTRY_VERIFY(!activities->bridge());
        QVERIFY(!activities->videoItem());
        QVERIFY(activities->videoRect().isEmpty());
        QVERIFY(!activities->previewRequested());
        QVERIFY(h.calls.activityPreviewSource.isEmpty());
        QCOMPARE(failures.count(), 1);
        QVERIFY(h.session->call()->connected());
    }

    void delayedCefFailureCannotEndANewerPageOrAnAuthorizationContext_data() {
        QTest::addColumn<bool>("authorization");
        QTest::newRow("new-navigation") << false;
        QTest::newRow("authorization-context") << true;
    }

    void delayedCefFailureCannotEndANewerPageOrAnAuthorizationContext() {
        QFETCH(bool, authorization);
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        CompletingCefBrowser browser;
        browser.classBegin();
        browser.setActivities(activities);
        browser.setBridge(bridge);
        browser.componentComplete();
        QVERIFY(!browser.error().isEmpty());
        if (authorization)
            browser.setAuthorization(activities->authorization());
        else
            QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QTest::qWait(1);
        QCOMPARE(activities->bridge(), bridge);
        QVERIFY(activities->connected());
    }

    void previewCaptureRequiresCurrentDemandBridgeNavigationAndRevision() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        h.activityList.activity =
            handlers::ActivitySummary{.activity_id = "activity-one",
                                      .app_id = "board",
                                      .app_name = "Video app",
                                      .participant_count = 2,
                                      .preview = handlers::ActivityPreview{.title = "A video", .video = true}};
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QCOMPARE(h.calls.activityPreviewSource, QStringLiteral("activity-one"));
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        const auto navigation = activities->previewNavigation();
        const QByteArray jpeg = QByteArray::fromHex("ffd8ffd9");
        const auto image = QStringLiteral("data:image/jpeg;base64,") + QString::fromLatin1(jpeg.toBase64());

        activities->submitPreview(bridge, navigation, 1, image);
        QVERIFY(h.calls.activityPreviewFrame.isEmpty());
        const auto currentCallId = h.session->call()->id();
        emit h.calls.activityPreviewDemandChanged(currentCallId + 99, QStringLiteral("activity-one"), true);
        QVERIFY(!activities->previewRequested());
        emit h.calls.activityPreviewDemandChanged(currentCallId, QStringLiteral("other-activity"), true);
        QVERIFY(!activities->previewRequested());
        emit h.calls.activityPreviewDemandChanged(currentCallId, QStringLiteral("activity-one"), true);
        QVERIFY(activities->previewRequested());
        // A stale CallId with the same activityId must not clear active demand either.
        emit h.calls.activityPreviewDemandChanged(currentCallId + 99, QStringLiteral("activity-one"), false);
        QVERIFY(activities->previewRequested());
        activities->submitPreview(bridge, QStringLiteral("previous-navigation"), 1, image);
        activities->submitPreview(bridge, navigation, 0, image);
        activities->submitPreview(nullptr, navigation, 1, image);
        activities->submitPreview(bridge, navigation, 1, QStringLiteral("data:image/jpeg;base64,invalid!"));
        QVERIFY(h.calls.activityPreviewFrame.isEmpty());
        activities->submitPreview(bridge, navigation, 1, image);
        QCOMPARE(h.calls.activityPreviewFrameSource, QStringLiteral("activity-one"));
        QCOMPARE(h.calls.activityPreviewFrame, jpeg);

        h.calls.activityPreviewFrame.clear();
        activities->minimize();
        QVERIFY(activities->previewRequested());
        emit h.calls.activityPreviewDemandChanged(currentCallId, QStringLiteral("activity-one"), false);
        QVERIFY(!activities->previewRequested());
        activities->submitPreview(bridge, navigation, 1, image);
        QVERIFY(h.calls.activityPreviewFrame.isEmpty());
        activities->leave();
        QVERIFY(h.calls.activityPreviewSource.isEmpty());
        QVERIFY(!activities->previewRequested());
    }

    void rawVideoRequiresDemandAndCurrentDocumentAndRetainsPixels() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        h.activityList.activity = handlers::ActivitySummary{
            .activity_id = "activity-one",
            .app_id = "board",
            .app_name = "Video app",
            .participant_count = 2,
            .preview = handlers::ActivityPreview{.video = true},
        };
        QVERIFY(activityReady(h));
        auto* activity = activitySession(h);
        QVERIFY(activity->acceptNavigation(activity->browserUrl(), true));
        auto* bridge = activity->bridge();
        const auto navigation = activity->previewNavigation();
        auto pixels = std::make_shared<std::vector<uint8_t>>(160 * 90 * 4, 127);
        driscord::media::BgraVideoFrameView frame{
            .data = pixels->data(),
            .stride = 160 * 4,
            .width = 160,
            .height = 90,
            .keep_alive = pixels,
        };
        activity->submitVideoFrame(bridge, navigation, 1, frame);
        QVERIFY(!h.calls.activityRawFrame.data);

        activity->setVideoSurfaceRequested(true);
        activity->submitVideoFrame(nullptr, navigation, 1, frame);
        activity->submitVideoFrame(bridge, QStringLiteral("old-document"), 1, frame);
        activity->submitVideoFrame(bridge, navigation, 0, frame);
        auto invalid = frame;
        invalid.keep_alive.reset();
        activity->submitVideoFrame(bridge, navigation, 1, invalid);
        invalid = frame;
        invalid.width = 3841;
        activity->submitVideoFrame(bridge, navigation, 1, invalid);
        QVERIFY(!h.calls.activityRawFrame.data);

        activity->submitVideoFrame(bridge, navigation, 1, frame);
        QCOMPARE(h.calls.activityRawFrame.data, pixels->data());
        QCOMPARE(h.calls.activityPreviewFrameSource, QStringLiteral("activity-one"));
        h.calls.activityRawFrame = {};
        activity->setVideoSurfaceRequested(false);
        activity->submitVideoFrame(bridge, navigation, 1, frame);
        QVERIFY(!h.calls.activityRawFrame.data);
        emit h.calls.activityPreviewDemandChanged(h.session->call()->id(), QStringLiteral("activity-one"), true);
        activity->submitVideoFrame(bridge, navigation, 1, frame);
        QVERIFY(h.calls.activityRawFrame.data);
        activity->leave();
        h.calls.activityRawFrame = {};
        activity->submitVideoFrame(bridge, navigation, 1, frame);
        QVERIFY(!h.calls.activityRawFrame.data);
    }

    void videoSurfaceJoinsSilentlyAndAcceptsOnlyTheCurrentBoundedPlayerRectangle() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        activities->updateAvailability({
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{10},
            .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                  .app_id = "board",
                                                  .app_name = "Video app",
                                                  .participant_count = 2},
        });
        activities->setVideoSurfaceRequested(true);
        activities->joinForVideoSurface(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        QCOMPARE(activities->view(), ActivitySession::View::Call);
        QCOMPARE(activities->activityId(), QStringLiteral("activity-one"));
        auto* bridge = activities->bridge();
        auto surface = std::make_unique<QQuickItem>();
        surface->setSize({320, 180});
        activities->setVideoItem(nullptr, surface.get());
        QVERIFY(!activities->videoItem());
        activities->setVideoItem(bridge, surface.get());
        QCOMPARE(activities->videoItem(), surface.get());
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        const auto navigation = activities->previewNavigation();
        const QRectF rectangle(-10, -10, 200, 100);
        activities->submitVideoRect(nullptr, navigation, 1, rectangle);
        activities->submitVideoRect(bridge, QStringLiteral("stale"), 1, rectangle);
        activities->submitVideoRect(bridge, navigation, 0, rectangle);
        QVERIFY(activities->videoRect().isEmpty());
        activities->submitVideoRect(bridge, navigation, 1, rectangle);
        QCOMPARE(activities->videoRect(), QRectF(0, 0, 190, 90));
        activities->submitVideoRect(bridge, navigation, 1, QRectF(0, 0, std::numeric_limits<qreal>::infinity(), 10));
        QVERIFY(activities->videoRect().isEmpty());
        activities->submitVideoRect(bridge, navigation, 1, rectangle);
        activities->open();
        QCOMPARE(activities->view(), ActivitySession::View::Activity);
        QCOMPARE(activities->bridge(), bridge);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QVERIFY(activities->videoRect().isEmpty());
        activities->submitVideoRect(bridge, navigation, 1, rectangle);
        QVERIFY(activities->videoRect().isEmpty());
        surface.reset();
        QVERIFY(!activities->videoItem());
        activities->leave();
        QVERIFY(activities->activityId().isEmpty());
        QVERIFY(activities->videoRect().isEmpty());
    }

    void activityHoverSelectsAlternativeProducersWithoutJoiningVoice() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->voiceRooms()->core().replace({handlers::PresenceRoom{
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{10},
            .peers =
                {
                    handlers::Peer{.id = handlers::PeerId{"PA_bob"}, .user = {.id = handlers::UserId{7}}},
                    handlers::Peer{.id = handlers::PeerId{"PA_carol"}, .user = {.id = handlers::UserId{8}}},
                },
        }});
        h.session->activities()->updateAvailability({
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{10},
            .activity =
                handlers::ActivitySummary{.activity_id = "activity-one",
                                          .app_id = "board",
                                          .app_name = "Video app",
                                          .participant_count = 0,
                                          .participant_user_ids = {},
                                          .media_user_ids = std::vector{handlers::UserId{7}, handlers::UserId{8}},
                                          .preview = handlers::ActivityPreview{.title = "A video", .video = true}},
        });
        QObject owner;
        const auto summary =
            h.session->activities()->channelActivities().value(QStringLiteral("1:10")).toList().front().toMap();
        const auto lease = static_cast<quint64>(reinterpret_cast<std::uintptr_t>(&owner));
        QVERIFY(summary.value(QStringLiteral("participantUserIds")).toList().empty());
        QCOMPARE(summary.value(QStringLiteral("mediaUserIds")).toList().size(), 2);
        QCOMPARE(h.session->setRoomActivityPreview(&owner, 1, 10, QStringLiteral("activity-one"), 0),
                 QStringLiteral("PA_bob"));
        QVERIFY(h.calls.videoPreviews.contains(lease));
        QCOMPARE(h.calls.videoPreviews.value(lease).user.value, 7);
        QCOMPARE(h.calls.videoPreviews.value(lease).activity, "activity-one");
        QCOMPARE(h.session->setRoomActivityPreview(&owner, 1, 10, QStringLiteral("activity-one"), 1),
                 QStringLiteral("PA_carol"));
        QCOMPARE(h.calls.videoPreviews.value(lease).user.value, 8);
        QObject hover;
        const auto hoverLease = static_cast<quint64>(reinterpret_cast<std::uintptr_t>(&hover));
        QCOMPARE(h.session->setRoomActivityPreview(&hover, 1, 10, QStringLiteral("activity-one"), 0),
                 QStringLiteral("PA_bob"));
        QCOMPARE(h.calls.videoPreviews.size(), 2);
        h.session->setRoomActivityPreview(&hover, 1, 10, {});
        QVERIFY(!h.calls.videoPreviews.contains(hoverLease));
        QVERIFY(h.calls.videoPreviews.contains(lease));
        QVERIFY(h.openServer(2, 1));
        QCOMPARE(h.session->setRoomActivityPreview(&owner, 1, 10, QStringLiteral("activity-one"), 1),
                 QStringLiteral("PA_carol"));
        QCOMPARE(h.calls.videoPreviews.value(lease).server.value, 1);
        QVERIFY(h.session->setRoomActivityPreview(&owner, 1, 10, QStringLiteral("activity-one"), 2).isEmpty());
        QVERIFY(h.calls.videoPreviews.contains(lease));
        h.session->setRoomActivityPreview(&owner, 1, 10, {});
        QVERIFY(!h.calls.videoPreviews.contains(lease));
        QVERIFY(h.calls.joins.isEmpty());
        QVERIFY(!h.session->activities()->joined());
    }

    void bridgeRejectsOriginsNavigationGenerationsAndOversizedMessages() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        auto* bridge = activities->bridge();
        bridge->setNavigation(QStringLiteral("nav-1"), kOrigin);
        const QString command = QStringLiteral(
            R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"move-1","payload":{"move":{"x":2,"y":4}}})");
        bridge->relay(QStringLiteral("old-nav"), kOrigin, command);
        bridge->relay(QStringLiteral("nav-1"), QStringLiteral("https://iframe.example.test"), command);
        bridge->relay(QStringLiteral("nav-1"),
                      kOrigin,
                      QString(driscord::activity_config::kCommandBytes + 1, QLatin1Char('x')));
        QVERIFY(h.activitySocket.sent.empty());
        bridge->relay(QStringLiteral("nav-1"), kOrigin, command);
        QCOMPARE(h.activitySocket.sent.size(), 1);
        const auto frame =
            driscord::api::parse<handlers::ActivityCommandFrame>(h.activitySocket.sent.back().toStdString());
        QVERIFY(frame);
        QCOMPARE(frame->request_id, std::string("move-1"));
        QCOMPARE(driscord::api::write(frame->payload), std::string(R"({"move":{"x":2,"y":4}})"));
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        bridge->relay(QStringLiteral("nav-1"), kOrigin, command);
        QCOMPARE(h.activitySocket.sent.size(), 1);
    }

    void pictureInPictureRequestsUseTheCurrentInteractivePageAndThePresentationOwner() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        auto* bridge = activities->bridge();
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        const auto navigation = activities->previewNavigation();
        QSignalSpy requested(activities, &ActivitySession::pictureInPictureRequested);
        QSignalSpy replies(bridge, &ActivityBridge::message);
        const auto request =
            QStringLiteral(R"({"source":"driscord-activity-app","type":"requestPictureInPicture","requestId":"pip"})");
        bridge->relay(QStringLiteral("stale"), kOrigin, request);
        bridge->relay(navigation, QStringLiteral("https://iframe.example.test"), request);
        QVERIFY(requested.isEmpty());
        QVERIFY(replies.isEmpty());

        bridge->relay(navigation, kOrigin, request);
        QCOMPARE(requested.size(), 1);
        QVERIFY(!activities->pictureInPicture());
        auto response = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(response.value(QStringLiteral("code")).toString(), QStringLiteral("picture_in_picture_unavailable"));
        connect(activities, &ActivitySession::pictureInPictureRequested, activities, [activities] {
            activities->setPictureInPicture(true);
        });
        bridge->relay(navigation, kOrigin, request);
        QCOMPARE(requested.size(), 2);
        QVERIFY(activities->pictureInPicture());
        QCOMPARE(activities->bridge(), bridge);
        response = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(response.value(QStringLiteral("type")).toString(), QStringLiteral("ack"));
        QCOMPARE(response.value(QStringLiteral("requestId")).toString(), QStringLiteral("pip"));
        QVERIFY(h.activitySocket.sent.empty());

        activities->setPictureInPicture(false);
        bridge->relay(navigation, kOrigin, request);
        QCOMPARE(requested.size(), 2);
        QVERIFY(!activities->pictureInPicture());
        response = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(response.value(QStringLiteral("code")).toString(), QStringLiteral("picture_in_picture_unavailable"));
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        activities->open();
        bridge->relay(navigation, kOrigin, request);
        QCOMPARE(requested.size(), 2);
        QVERIFY(!activities->pictureInPicture());
    }

    void settingsStayLocalUseTheTrustedApplicationAndRejectStalePages() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        auto* bridge = activities->bridge();
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        const auto navigation = activities->previewNavigation();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        const QString write = QStringLiteral(
            R"({"source":"driscord-activity-app","type":"writeSettings","requestId":"write","appId":"music","payload":{"mode":"custom","nested":{"enabled":true},"appId":"application-data"}})");
        bridge->relay(QStringLiteral("stale"), kOrigin, write);
        bridge->relay(navigation, QStringLiteral("https://iframe.example.test"), write);
        QVERIFY(replies.isEmpty());
        QVERIFY(activity_settings_store::load(QStringLiteral("board"))->isEmpty());
        bridge->relay(navigation, kOrigin, write);
        QCOMPARE(replies.size(), 1);
        auto frame = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(frame.value(QStringLiteral("type")).toString(), QStringLiteral("settings"));
        QCOMPARE(frame.value(QStringLiteral("requestId")).toString(), QStringLiteral("write"));
        const auto settings = frame.value(QStringLiteral("settings")).toObject();
        QCOMPARE(settings.value(QStringLiteral("appId")).toString(), QStringLiteral("application-data"));
        QCOMPARE(*activity_settings_store::load(QStringLiteral("board")), settings);
        QVERIFY(activity_settings_store::load(QStringLiteral("music"))->isEmpty());
        QVERIFY(h.activitySocket.sent.empty());
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        const auto currentNavigation = activities->previewNavigation();
        bridge->relay(
            navigation,
            kOrigin,
            QStringLiteral(
                R"({"source":"driscord-activity-app","type":"writeSettings","requestId":"stale-write","payload":{}})"));
        QCOMPARE(replies.size(), 1);
        bridge->relay(
            currentNavigation,
            kOrigin,
            QStringLiteral(
                R"({"source":"driscord-activity-app","type":"readSettings","requestId":"read","appId":"music"})"));
        QCOMPARE(replies.size(), 2);
        frame = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(frame.value(QStringLiteral("requestId")).toString(), QStringLiteral("read"));
        QCOMPARE(frame.value(QStringLiteral("settings")).toObject(), settings);
        activities->leave();
        bridge->relay(currentNavigation, kOrigin, write);
        QCOMPARE(replies.size(), 2);
        QCOMPARE(*activity_settings_store::load(QStringLiteral("board")), settings);
        QVERIFY(h.activitySocket.sent.empty());
    }

    void contextUsesImmutableCallLocationAndContainsNoCredentials() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        auto* bridge = activities->bridge();
        bridge->setNavigation(QStringLiteral("nav"), kOrigin);
        QVERIFY(h.openServer(2, 1));
        h.directory()->selectChannel(20);
        QSignalSpy replies(bridge, &ActivityBridge::message);
        bridge->relay(
            QStringLiteral("nav"),
            kOrigin,
            QStringLiteral(
                R"({"source":"driscord-activity-app","type":"getContext","requestId":"ctx","serverId":999,"channelId":999})"));
        QCOMPARE(replies.size(), 1);
        const auto text = replies.front().front().toString();
        const auto frame = QJsonDocument::fromJson(text.toUtf8()).object();
        const auto context = frame.value(QStringLiteral("context")).toObject();
        QCOMPARE(context.value(QStringLiteral("serverId")).toInt(), 1);
        QCOMPARE(context.value(QStringLiteral("channelId")).toInt(), 10);
        QCOMPARE(context.value(QStringLiteral("userId")).toInt(), 42);
        QCOMPARE(context.value(QStringLiteral("appId")).toString(), QStringLiteral("board"));
        QVERIFY(context.value(QStringLiteral("capabilities"))
                    .toObject()
                    .value(QStringLiteral("pictureInPicture"))
                    .toBool());
        QVERIFY(!text.contains(h.auth.accessToken()));
        QVERIFY(!context.contains(QStringLiteral("token")));
        QVERIFY(!context.contains(QStringLiteral("url")));
    }

    void contextCarriesTheInterfaceLanguageAndFollowsItsChanges() {
        SessionHarness h;
        h.api.setLanguage(QStringLiteral("ru"));
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QCOMPARE(activities->browserLanguages(), QStringList({"ru", "en"}));
        auto* bridge = activities->bridge();
        bridge->setNavigation(QStringLiteral("nav"), kOrigin);
        QSignalSpy replies(bridge, &ActivityBridge::message);
        bridge->relay(QStringLiteral("nav"),
                      kOrigin,
                      QStringLiteral(R"({"source":"driscord-activity-app","type":"getContext","requestId":"ctx"})"));
        QCOMPARE(replies.size(), 1);
        const auto locale = [](const QVariant& text) {
            return QJsonDocument::fromJson(text.toString().toUtf8())
                .object()
                .value(QStringLiteral("context"))
                .toObject()
                .value(QStringLiteral("locale"))
                .toString();
        };
        QCOMPARE(locale(replies.front().front()), QStringLiteral("ru"));

        h.api.setLanguage(QStringLiteral("en"));
        QCOMPARE(replies.size(), 2);
        const auto frame = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(frame.value(QStringLiteral("type")).toString(), QStringLiteral("context"));
        QCOMPARE(locale(replies.back().front()), QStringLiteral("en"));
        QCOMPARE(activities->browserLanguages(), QStringList({"en"}));
    }

    void voiceReconnectKeepsTheBridgeButRejectsCommandsUntilAFreshSnapshot() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        auto* call = h.session->call();
        auto* bridge = activities->bridge();
        bridge->setNavigation(QStringLiteral("nav"), kOrigin);
        QSignalSpy replies(bridge, &ActivityBridge::message);
        bridge->relay(
            QStringLiteral("nav"),
            kOrigin,
            QStringLiteral(
                R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"before-voice","payload":{"move":1}})"));
        QCOMPARE(h.activitySocket.sent.size(), 1);
        h.calls.simulateState(call->id(), driscord::call::Reconnecting{});
        QVERIFY(QTest::qWaitFor([call] { return call->state() == Call::State::Reconnecting; }));
        QVERIFY(activities->joined());
        QVERIFY(!activities->connected());
        QCOMPARE(activities->bridge(), bridge);
        QVERIFY(!h.activitySocket.isOpen());
        QCOMPARE(QJsonDocument::fromJson(replies.back().front().toString().toUtf8())
                     .object()
                     .value(QStringLiteral("code"))
                     .toString(),
                 QStringLiteral("voice_reconnecting"));
        bridge->relay(
            QStringLiteral("nav"),
            kOrigin,
            QStringLiteral(
                R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"during-voice","payload":{"move":2}})"));
        QCOMPARE(h.activitySocket.sent.size(), 1);
        QCOMPARE(QJsonDocument::fromJson(replies.back().front().toString().toUtf8())
                     .object()
                     .value(QStringLiteral("code"))
                     .toString(),
                 QStringLiteral("voice_reconnecting"));
        bridge->relay(
            QStringLiteral("nav"),
            kOrigin,
            QStringLiteral(R"({"source":"driscord-activity-app","type":"readState","requestId":"during-state"})"));
        QVERIFY(std::ranges::any_of(replies, [](const auto& reply) {
            const auto frame = QJsonDocument::fromJson(reply.front().toString().toUtf8()).object();
            return frame.value(QStringLiteral("type")) == QStringLiteral("state") &&
                   frame.value(QStringLiteral("requestId")) == QStringLiteral("during-state");
        }));
        h.calls.simulateConnected(call->id());
        QVERIFY(QTest::qWaitFor([&h] { return h.activitySocket.isOpen() && h.activitySocket.urls.size() == 2; }));
        QCOMPARE(activities->bridge(), bridge);
        QVERIFY(!activities->connected());
        h.activitySocket.frame(snapshot(2).toStdString());
        QVERIFY(activities->connected());
        QCOMPARE(h.session->call(), call);
        bridge->relay(
            QStringLiteral("nav"),
            kOrigin,
            QStringLiteral(
                R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"after-voice","payload":{"move":3}})"));
        QCOMPARE(h.activitySocket.sent.size(), 2);
    }

    void anUntrustedRegistryAddressFailsBeforeOpeningTheActivitySocket() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        auto* call = h.session->call();
        h.activityLaunch.url = "http://apps.example.test/board/index.html";
        h.activityLaunch.origin = "http://apps.example.test";
        activities->open();
        QVERIFY(QTest::qWaitFor([activities] { return !activities->apps().empty(); }));
        activities->choose(QStringLiteral("board"));
        QVERIFY(QTest::qWaitFor([activities] { return !activities->error().isEmpty(); }));
        QVERIFY(!activities->joined());
        QVERIFY(!activities->bridge());
        QVERIFY(h.activitySocket.urls.empty());
        QCOMPARE(h.session->call(), call);
        QVERIFY(call->connected());
    }

    void browserFailureDisarmsTheBridgeAndLeavesOnlyTheActivity() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        auto* call = h.session->call();
        QPointer<ActivityBridge> old = activities->bridge();
        old->setNavigation(QStringLiteral("nav"), kOrigin);
        activities->browserFailed();
        QVERIFY(!activities->joined());
        QVERIFY(!activities->bridge());
        QVERIFY(!h.activitySocket.isOpen());
        old->relay(
            QStringLiteral("nav"),
            kOrigin,
            QStringLiteral(
                R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"late","payload":{"move":1}})"));
        QVERIFY(h.activitySocket.sent.empty());
        QCOMPARE(h.session->call(), call);
        QVERIFY(call->connected());
    }

    void leavingOrSwitchingVoiceDisarmsTheBridgeBeforeTheCallChanges() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        QPointer<ActivitySession> activities = activitySession(h);
        QPointer<ActivityBridge> old = activities->bridge();
        old->setNavigation(QStringLiteral("nav"), kOrigin);
        h.session->joinVoiceChannel(1, 11);
        QVERIFY(!activities || !activities->joined());
        QVERIFY(!h.activitySocket.isOpen());
        if (old) {
            old->relay(
                QStringLiteral("nav"),
                kOrigin,
                QStringLiteral(
                    R"({"source":"driscord-activity-app","type":"sendCommand","requestId":"late","payload":{"move":1}})"));
        }
        QVERIFY(h.activitySocket.sent.empty());
        QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{11});
    }

    void endingTheSessionClosesTheActivityAndPreventsReentry() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* coordinator = h.session->activities();
        coordinator->showPicker();
        QTRY_VERIFY(!coordinator->apps().empty());
        coordinator->choose(QStringLiteral("board"));
        auto* activities = coordinator->currentSession();
        QVERIFY(activities);
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(activities->connected());
        h.session->end();
        QVERIFY(activities->ended());
        QVERIFY(!activities->joined());
        QVERIFY(!h.activitySocket.isOpen());
        activities->open();
        QCOMPARE(activities->view(), ActivitySession::View::Call);
    }

    void activityBridgeExposesOnlyTheScopedRelay() {
        const auto& meta = ActivityBridge::staticMetaObject;
        QCOMPARE(meta.propertyCount(), QObject::staticMetaObject.propertyCount());
        QStringList methods;
        for (int index = meta.methodOffset(); index < meta.methodCount(); ++index) {
            const auto method = meta.method(index);
            if (method.methodType() != QMetaMethod::Signal)
                methods.append(QString::fromLatin1(method.name()));
        }
        QCOMPARE(methods, QStringList{QStringLiteral("relay")});
    }

    void fullscreenNeedsACurrentRegisteredPageAndStopsWithTheActivity() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* activities = activitySession(h);
        QVERIFY(!activities->allowFullscreen(QUrl(kOrigin), activities->bridge()));
        QVERIFY(activityReady(h));
        QVERIFY(!activities->allowFullscreen(QUrl(kOrigin), activities->bridge()));
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QVERIFY(activities->allowFullscreen(QUrl(kOrigin), activities->bridge()));
        QVERIFY(!activities->allowFullscreen(QUrl(kOrigin), nullptr));
        QVERIFY(
            !activities->allowFullscreen(QUrl(QStringLiteral("https://iframe.example.test")), activities->bridge()));
        auto* bridge = activities->bridge();
        activities->leave();
        QVERIFY(!activities->allowFullscreen(QUrl(kOrigin), bridge));
    }

    void authorizationReturnsOnlyToItsCurrentPageWithoutSendingSharedCommands() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        const auto navigation = activities->previewNavigation();
        const auto commands = h.activitySocket.sent.size();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        bridge->relay(navigation,
                      QStringLiteral("https://other.example.test"),
                      authorizationRequest(QStringLiteral("wrong-origin")));
        bridge->relay(QStringLiteral("stale"), kOrigin, authorizationRequest(QStringLiteral("wrong-navigation")));
        QVERIFY(!activities->authorization()->active());
        bridge->relay(navigation, kOrigin, authorizationRequest(QStringLiteral("login-1")));
        QVERIFY(activities->authorization()->active());
        QCOMPARE(h.activitySocket.sent.size(), commands);
        const QUrl callback(
            QStringLiteral("https://app.example.test/callback#state=request-state-123456789&result=opaque"));
        activities->authorization()->complete(callback);
        QTRY_COMPARE(replies.size(), 1);
        QVERIFY(!activities->authorization()->active());
        auto frame = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(frame.value(QStringLiteral("type")).toString(), QStringLiteral("authorization"));
        QCOMPARE(frame.value(QStringLiteral("requestId")).toString(), QStringLiteral("login-1"));
        QCOMPARE(frame.value(QStringLiteral("callbackUrl")).toString(), callback.toString(QUrl::FullyEncoded));
        QCOMPARE(h.activitySocket.sent.size(), commands);

        bridge->relay(navigation, kOrigin, authorizationRequest(QStringLiteral("login-2")));
        QVERIFY(activities->authorization()->active());
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QVERIFY(!activities->authorization()->active());
        frame = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(frame.value(QStringLiteral("code")).toString(), QStringLiteral("authorization_navigation_changed"));
        QCOMPARE(frame.value(QStringLiteral("requestId")).toString(), QStringLiteral("login-2"));
        const auto replyCount = replies.size();
        activities->authorization()->complete(callback);
        bridge->relay(navigation, kOrigin, authorizationRequest(QStringLiteral("late")));
        QVERIFY(!activities->authorization()->active());
        QCOMPARE(replies.size(), replyCount);
        bridge->relay(activities->previewNavigation(), kOrigin, authorizationRequest(QStringLiteral("login-3")));
        QVERIFY(activities->authorization()->active());
        activities->minimize();
        QVERIFY(!activities->authorization()->active());
        activities->authorization()->complete(callback);
        QCOMPARE(h.activitySocket.sent.size(), commands);
    }

    void privateAuthorizationCompletesOnTheServerWithoutPublishingItsCallback() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        int resources = 0;
        bridge->relay(
            activities->previewNavigation(),
            kOrigin,
            QStringLiteral(R"({"source":"driscord-activity-app","type":"getContext","requestId":"resource-context"})"));
        QCOMPARE(replies.size(), 1);
        const auto context = QJsonDocument::fromJson(replies.front().front().toString().toUtf8())
                                 .object()
                                 .value(QStringLiteral("context"))
                                 .toObject();
        QVERIFY(context.value(QStringLiteral("capabilities"))
                    .toObject()
                    .value(QStringLiteral("resourceAuthorization"))
                    .toBool());
        replies.clear();
        test_support::HttpRequest captured;
        h.http.setHandler([&](const test_support::HttpRequest& request) {
            if (request.path == "/gateway/activities/native/activity-one/resources") {
                ++resources;
                captured = request;
                return test_support::HttpResponse{.body = R"({"connected":true})", .delayMs = 200};
            }
            return h.respond(request);
        });
        auto request =
            QJsonDocument::fromJson(authorizationRequest(QStringLiteral("private-server-login")).toUtf8()).object();
        auto descriptor = request.value(QStringLiteral("payload")).toObject();
        descriptor.insert(QStringLiteral("resourceCompletion"),
                          QJsonObject{{QStringLiteral("resourcePath"), QStringLiteral("private/complete")},
                                      {QStringLiteral("params"),
                                       QJsonObject{{QStringLiteral("request"), QStringLiteral("opaque")}}}});
        request.insert(QStringLiteral("payload"), descriptor);
        const auto send = [&] {
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
        };
        const auto commands = h.activitySocket.sent.size();
        send();
        QVERIFY(activities->authorization()->active());
        const QUrl callback(
            QStringLiteral("https://app.example.test/callback#state=request-state-123456789&code=private-server-code"));
        activities->authorization()->complete(callback);
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(resources, 1);
        QCOMPARE(captured.method, QByteArray("POST"));
        QVERIFY(captured.headers.value("authorization").startsWith("Bearer "));
        const auto body = QJsonDocument::fromJson(captured.body).object();
        QCOMPARE(body.value(QStringLiteral("resource_path")).toString(), QStringLiteral("private/complete"));
        const auto payload = body.value(QStringLiteral("payload")).toObject();
        QCOMPARE(payload.value(QStringLiteral("request")).toString(), QStringLiteral("opaque"));
        QCOMPARE(payload.value(QStringLiteral("callbackUrl")).toString(), callback.toString(QUrl::FullyEncoded));
        const auto reply = QJsonDocument::fromJson(replies.front().front().toString().toUtf8()).object();
        QCOMPARE(reply.value(QStringLiteral("type")).toString(), QStringLiteral("authorization"));
        QVERIFY(reply.value(QStringLiteral("result")).toObject().value(QStringLiteral("connected")).toBool());
        QVERIFY(!QJsonDocument(reply).toJson().contains("private-server-code"));
        QVERIFY(!reply.contains(QStringLiteral("callbackUrl")));
        QCOMPARE(h.activitySocket.sent.size(), commands);

        replies.clear();
        send();
        activities->authorization()->complete(callback);
        QTRY_COMPARE(resources, 2);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QTest::qWait(250);
        QVERIFY(replies.isEmpty());
    }

    void privateAuthorizationRejectsResourceTraversalReservedCallbacksAndAmbiguousCompletions() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        for (const auto& completion :
             {QJsonObject{{QStringLiteral("resourcePath"), QStringLiteral("../private")},
                          {QStringLiteral("params"), QJsonObject{}}},
              QJsonObject{{QStringLiteral("resourcePath"), QStringLiteral("https://other.test/private")},
                          {QStringLiteral("params"), QJsonObject{}}},
              QJsonObject{{QStringLiteral("resourcePath"), QStringLiteral("private/complete")},
                          {QStringLiteral("params"),
                           QJsonObject{{QStringLiteral("callbackUrl"), QStringLiteral("caller-controlled")}}}}}) {
            auto request =
                QJsonDocument::fromJson(authorizationRequest(QStringLiteral("invalid-resource")).toUtf8()).object();
            auto descriptor = request.value(QStringLiteral("payload")).toObject();
            descriptor.insert(QStringLiteral("resourceCompletion"), completion);
            request.insert(QStringLiteral("payload"), descriptor);
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
            QVERIFY(!activities->authorization()->active());
            QVERIFY(!replies.isEmpty());
            const auto reply = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
            QCOMPARE(reply.value(QStringLiteral("code")).toString(), QStringLiteral("invalid_authorization"));
        }
        auto request =
            QJsonDocument::fromJson(authorizationRequest(QStringLiteral("ambiguous-resource")).toUtf8()).object();
        auto descriptor = request.value(QStringLiteral("payload")).toObject();
        descriptor.insert(QStringLiteral("resourceCompletion"),
                          QJsonObject{{QStringLiteral("resourcePath"), QStringLiteral("private/complete")},
                                      {QStringLiteral("params"), QJsonObject{}}});
        descriptor.insert(QStringLiteral("runtimeCompletion"),
                          QJsonObject{{QStringLiteral("method"), QStringLiteral("private.complete")},
                                      {QStringLiteral("params"), QJsonObject{}}});
        request.insert(QStringLiteral("payload"), descriptor);
        bridge->relay(activities->previewNavigation(),
                      kOrigin,
                      QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
        QVERIFY(!activities->authorization()->active());
        const auto reply = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(reply.value(QStringLiteral("code")).toString(), QStringLiteral("invalid_authorization"));
    }

    void trustedServerPolicyCompletesPrivatelyForAnyActivity() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        int policies = 0;
        int completions = 0;
        QByteArray requestedPolicyBody;
        test_support::HttpRequest captured;
        h.http.setHandler([&](const test_support::HttpRequest& request) {
            if (request.path == "/gateway/activities/native/activity-one/resources") {
                const auto body = QJsonDocument::fromJson(request.body).object();
                if (body.value(QStringLiteral("resource_path")).toString() ==
                    QLatin1StringView("authorization/policy")) {
                    ++policies;
                    requestedPolicyBody = request.body;
                    return test_support::HttpResponse{
                        .body = QJsonDocument(authorizationPolicy()).toJson(QJsonDocument::Compact)};
                }
                if (body.value(QStringLiteral("resource_path")).toString() == QLatin1StringView("session/finish")) {
                    ++completions;
                    captured = request;
                    return test_support::HttpResponse{.body = R"({"connected":true})", .delayMs = 200};
                }
            }
            return h.respond(request);
        });
        const auto send = [&] {
            bridge->relay(
                activities->previewNavigation(),
                kOrigin,
                QString::fromUtf8(
                    QJsonDocument(QJsonObject{{QStringLiteral("source"), QStringLiteral("driscord-activity-app")},
                                              {QStringLiteral("type"), QStringLiteral("openAuthorization")},
                                              {QStringLiteral("requestId"), QStringLiteral("private-session-login")},
                                              {QStringLiteral("payload"),
                                               QJsonObject{{QStringLiteral("policyRef"),
                                                            QStringLiteral("opaque-policy-reference")}}}})
                        .toJson(QJsonDocument::Compact)));
        };
        send();
        QTRY_VERIFY(activities->authorization()->active());
        QCOMPARE(policies, 1);
        QCOMPARE(QJsonDocument::fromJson(requestedPolicyBody)
                     .object()
                     .value(QStringLiteral("payload"))
                     .toObject()
                     .value(QStringLiteral("reference"))
                     .toString(),
                 QStringLiteral("opaque-policy-reference"));
        QVERIFY(replies.isEmpty());
        QVERIFY(!activities->authorization()->externalBrowser());
        activities->authorization()->submitBrowserSessionCookies(
            activities->authorization()->browserSessionGeneration(),
            authorizationCookies());
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(completions, 1);
        const auto body = QJsonDocument::fromJson(captured.body).object();
        QCOMPARE(body.value(QStringLiteral("resource_path")).toString(), QStringLiteral("session/finish"));
        const auto payload = body.value(QStringLiteral("payload")).toObject();
        QCOMPARE(payload.value(QStringLiteral("flow")).toString(), QStringLiteral("server-flow"));
        QCOMPARE(payload.value(QStringLiteral("cookies")).toArray(), authorizationCookies());
        QVERIFY(!payload.contains(QStringLiteral("callbackUrl")));
        const auto reply = replies.front().front().toString();
        QVERIFY(reply.contains(QStringLiteral("connected")));
        for (const auto& secret : {QStringLiteral("private-cookie-value"),
                                   QStringLiteral("server-flow"),
                                   QStringLiteral("cookiePolicy"),
                                   QStringLiteral("auth.example.test")})
            QVERIFY2(!reply.contains(secret), qPrintable(secret));
        replies.clear();
        send();
        QTRY_VERIFY(activities->authorization()->active());
        activities->authorization()->submitBrowserSessionCookies(
            activities->authorization()->browserSessionGeneration(),
            authorizationCookies());
        QTRY_COMPARE(completions, 2);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QTest::qWait(250);
        QVERIFY(replies.isEmpty());
    }

    void pendingServerPolicyIsCancelledBeforeItsReplyCanOpenABrowser_data() {
        QTest::addColumn<ActivityAuthorization::CancelReason>("reason");
        QTest::newRow("navigation") << ActivityAuthorization::CancelReason::NavigationChanged;
        QTest::newRow("owner-hidden-restored") << ActivityAuthorization::CancelReason::OwnerHidden;
        QTest::newRow("host-hidden-restored") << ActivityAuthorization::CancelReason::HostHidden;
        QTest::newRow("host-destroyed") << ActivityAuthorization::CancelReason::HostDestroyed;
        QTest::newRow("replacement") << ActivityAuthorization::CancelReason::BridgeChanged;
    }
    void pendingServerPolicyIsCancelledBeforeItsReplyCanOpenABrowser() {
        QFETCH(ActivityAuthorization::CancelReason, reason);
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        int policies = 0;
        h.http.setHandler([&](const test_support::HttpRequest& request) {
            if (request.path == "/gateway/activities/native/activity-one/resources") {
                ++policies;
                return test_support::HttpResponse{
                    .body = QJsonDocument(authorizationPolicy()).toJson(QJsonDocument::Compact),
                    .delayMs = policies == 1 ? 300 : 600};
            }
            return h.respond(request);
        });
        bridge->relay(
            activities->previewNavigation(),
            kOrigin,
            QStringLiteral(
                R"({"source":"driscord-activity-app","type":"openAuthorization","requestId":"pending-policy","payload":{"policyRef":"opaque-reference"}})"));
        QTRY_COMPARE(policies, 1);
        QVERIFY(!activities->authorization()->active());
        const auto navigation = activities->previewNavigation();
        if (reason == ActivityAuthorization::CancelReason::NavigationChanged) {
            QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        } else {
            QVERIFY(QMetaObject::invokeMethod(activities,
                                              "cancelAuthorization",
                                              Qt::DirectConnection,
                                              Q_ARG(ActivityAuthorization::CancelReason, reason)));
            QCOMPARE(activities->previewNavigation(), navigation);
            QCOMPARE(activities->view(), ActivitySession::View::Activity);
        }
        QTRY_COMPARE(replies.size(), 1);
        const auto failure = QJsonDocument::fromJson(replies.front().front().toString().toUtf8()).object();
        QCOMPARE(failure.value(QStringLiteral("requestId")).toString(), QStringLiteral("pending-policy"));
        QCOMPARE(failure.value(QStringLiteral("code")).toString(), QStringLiteral("authorization_cancelled"));
        if (reason == ActivityAuthorization::CancelReason::BridgeChanged) {
            replies.clear();
            bridge->relay(
                activities->previewNavigation(),
                kOrigin,
                QStringLiteral(
                    R"({"source":"driscord-activity-app","type":"openAuthorization","requestId":"pending-policy","payload":{"policyRef":"opaque-reference"}})"));
            QTRY_COMPARE(policies, 2);
            QTest::qWait(400);
            QVERIFY(!activities->authorization()->active());
            QVERIFY(replies.isEmpty());
            QTRY_VERIFY(activities->authorization()->active());
            activities->cancelAuthorization(ActivityAuthorization::CancelReason::UserCancelled);
            QTRY_COMPARE(replies.size(), 1);
            return;
        }
        QTest::qWait(400);
        QVERIFY(!activities->authorization()->active());
        QCOMPARE(replies.size(), 1);
        QVERIFY(!replies.front().front().toString().contains(QStringLiteral("cookiePolicy")));
    }

    void activityJavascriptCannotSupplyCookiePolicyOrCompletion() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        int resources = 0;
        h.http.setHandler([&](const test_support::HttpRequest& request) {
            if (request.path == "/gateway/activities/native/activity-one/resources")
                ++resources;
            return h.respond(request);
        });
        const QList<QJsonObject> invalid{
            authorizationPolicy(),
            {{QStringLiteral("policyRef"), QStringLiteral("opaque")},
             {QStringLiteral("url"), QStringLiteral("https://untrusted.test/")}},
            {{QStringLiteral("policyRef"), QStringLiteral("opaque")}, {QStringLiteral("cookiePolicy"), QJsonObject{}}},
            {{QStringLiteral("policyRef"), 17}},
            {{QStringLiteral("policyRef"), QString(513, QLatin1Char('a'))}}};
        for (const auto& descriptor : invalid) {
            bridge->relay(
                activities->previewNavigation(),
                kOrigin,
                QString::fromUtf8(
                    QJsonDocument(QJsonObject{{QStringLiteral("source"), QStringLiteral("driscord-activity-app")},
                                              {QStringLiteral("type"), QStringLiteral("openAuthorization")},
                                              {QStringLiteral("requestId"), QStringLiteral("untrusted-policy")},
                                              {QStringLiteral("payload"), descriptor}})
                        .toJson(QJsonDocument::Compact)));
            QVERIFY(!activities->authorization()->active());
            QVERIFY(!replies.isEmpty());
            const auto failure = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
            QCOMPARE(failure.value(QStringLiteral("code")).toString(), QStringLiteral("invalid_authorization"));
        }
        QCOMPARE(resources, 0);
    }
    void privateAuthorizationCompletesInTheInstalledRuntimeWithoutPublishingItsCallback() {
        QTemporaryDir temporary;
        QVERIFY(runtimeFixture(temporary.path()));
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        activities->configureRuntime(temporary.path(), true);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        QSignalSpy stopped(activities, &ActivitySession::runtimeStopped);
        const auto commands = h.activitySocket.sent.size();
        const auto send = [&](const QString& type, const QString& id, const QJsonObject& payload) {
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("source"),
                                                                       QStringLiteral("driscord-activity-app")},
                                                                      {QStringLiteral("type"), type},
                                                                      {QStringLiteral("requestId"), id},
                                                                      {QStringLiteral("payload"), payload}})
                                                .toJson(QJsonDocument::Compact)));
        };
        send(QStringLiteral("runtimeRequest"),
             QStringLiteral("runtime-init"),
             {{QStringLiteral("method"), QStringLiteral("initialize")}, {QStringLiteral("params"), QJsonObject{}}});
        QTRY_COMPARE(replies.size(), 1);
        auto frame = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QVERIFY2(frame.value(QStringLiteral("type")).toString() != QLatin1StringView("error"),
                 qPrintable(frame.value(QStringLiteral("code")).toString()));
        QCOMPARE(frame.value(QStringLiteral("type")).toString(), QStringLiteral("runtime-response"));
        auto authorization = QJsonDocument::fromJson(authorizationRequest(QStringLiteral("private-login")).toUtf8())
                                 .object()
                                 .value(QStringLiteral("payload"))
                                 .toObject();
        authorization.insert(QStringLiteral("runtimeCompletion"),
                             QJsonObject{{QStringLiteral("method"), QStringLiteral("private.complete")},
                                         {QStringLiteral("params"), QJsonObject{}}});
        send(QStringLiteral("openAuthorization"), QStringLiteral("private-login"), authorization);
        QVERIFY(activities->authorization()->active());
        activities->authorization()->complete(QUrl(QStringLiteral(
            "https://app.example.test/callback#state=request-state-123456789&response=opaque-private-callback")));
        QTRY_COMPARE(replies.size(), 2);
        frame = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(frame.value(QStringLiteral("type")).toString(), QStringLiteral("authorization"));
        QCOMPARE(frame.value(QStringLiteral("result")).toObject().value(QStringLiteral("status")).toString(),
                 QStringLiteral("connected"));
        QVERIFY(frame.value(QStringLiteral("result")).toObject().value(QStringLiteral("captured")).toBool());
        QVERIFY(!frame.contains(QStringLiteral("callbackUrl")));
        QVERIFY(!QJsonDocument(frame).toJson().contains("opaque-private-callback"));
        activities->minimize();
        send(QStringLiteral("runtimeRequest"),
             QStringLiteral("after-minimize"),
             {{QStringLiteral("method"), QStringLiteral("test.emit")}, {QStringLiteral("params"), QJsonObject{}}});
        QTRY_VERIFY(std::ranges::any_of(replies, [](const auto& reply) {
            const auto value = QJsonDocument::fromJson(reply.front().toString().toUtf8()).object();
            return value.value(QStringLiteral("requestId")).toString() == QLatin1StringView("after-minimize") &&
                   value.value(QStringLiteral("type")).toString() == QLatin1StringView("runtime-response");
        }));
        QCOMPARE(h.activitySocket.sent.size(), commands);
        stopped.clear();
        activities->leave();
        QTRY_VERIFY(!stopped.isEmpty());
    }

    void profileUpdatesPublishOnlyAuthorizedParticipantsWithoutResettingState() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        auto* bridge = activities->bridge();
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        bridge->setNavigation(QStringLiteral("nav"), kOrigin);
        QSignalSpy replies(bridge, &ActivityBridge::message);
        bridge->relay(QStringLiteral("nav"),
                      kOrigin,
                      QStringLiteral(R"({"source":"driscord-activity-app","type":"readState","requestId":"state"})"));
        QCOMPARE(replies.size(), 2);
        auto participants = QJsonDocument::fromJson(replies.back().front().toString().toUtf8())
                                .object()
                                .value(QStringLiteral("participants"))
                                .toArray();
        QCOMPARE(participants.size(), 2);
        QCOMPARE(participants.at(0).toObject().value(QStringLiteral("displayName")).toString(), QStringLiteral("Neo"));
        QCOMPARE(participants.at(1).toObject().value(QStringLiteral("displayName")).toString(),
                 QStringLiteral("Bob B"));
        replies.clear();
        h.session->users()->cache().offer(test_support::user(99, "outsider", 2, "Private profile"));
        QVERIFY(replies.empty());
        auto profile = test_support::user(7, "bob", 2, "<b>Public name</b>");
        profile.avatar_url = driscord::api::Nullable<std::string>{"image://avatars/private-token"};
        h.session->users()->cache().offer(profile);
        QCOMPARE(replies.size(), 1);
        const auto frame = QJsonDocument::fromJson(replies.front().front().toString().toUtf8()).object();
        QCOMPARE(frame.value(QStringLiteral("type")).toString(), QStringLiteral("participants"));
        QVERIFY(!frame.contains(QStringLiteral("state")));
        QVERIFY(!frame.contains(QStringLiteral("serverTimeMs")));
        participants = frame.value(QStringLiteral("participants")).toArray();
        const auto shown = participants.at(1).toObject();
        QCOMPARE(shown.value(QStringLiteral("userId")).toInt(), 7);
        QCOMPARE(shown.value(QStringLiteral("displayName")).toString(), QStringLiteral("<b>Public name</b>"));
        QVERIFY(!shown.contains(QStringLiteral("avatarUrl")));
        QVERIFY(!shown.contains(QStringLiteral("email")));
        replies.clear();
        profile = test_support::user(42, "alice", 2, "New name");
        const auto avatarPath = QStringLiteral("/users/42/avatar/") + QString(64, QLatin1Char('a'));
        profile.avatar_url = driscord::api::Nullable<std::string>{avatarPath.toStdString()};
        profile.avatar_animation =
            handlers::AvatarAnimation{.url = "/users/42/avatar-animation/bb", .frames = 24, .fps = 12};
        h.session->users()->cache().offer(profile);
        QCOMPARE(replies.size(), 1);
        participants = QJsonDocument::fromJson(replies.front().front().toString().toUtf8())
                           .object()
                           .value(QStringLiteral("participants"))
                           .toArray();
        QCOMPARE(participants.at(0).toObject().value(QStringLiteral("avatarUrl")).toString(),
                 h.http.baseUrl() + avatarPath);
        QCOMPARE(activities->bridge(), bridge);
        replies.clear();
        activities->leave();
        h.session->users()->cache().offer(test_support::user(7, "bob", 3, "Late profile"));
        QVERIFY(replies.empty());
    }

    void localPresentationIsScopedToItsPageItemAndVisiblePictureInPicture() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        const auto navigation = activities->previewNavigation();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        auto descriptor = QJsonDocument::fromJson(R"({
            "token":"presentation-1","mediaId":"item-1","title":"<b>Unknown app</b>",
            "actions":[{"id":"flip","label":"Flip","icon":"rotate-left","enabled":true}],
            "timeline":{"position":10,"duration":100,"rate":0,"seekable":true},
            "volume":{"value":70,"maximum":100,"muted":false}})")
                              .object();
        auto actions = descriptor.value("actions").toArray();
        actions.append(
            QJsonObject{{"id", "previous"}, {"label", "Previous"}, {"icon", "skip-back"}, {"enabled", true}});
        descriptor["actions"] = actions;
        descriptor["visualId"] = QStringLiteral("visual-source");
        descriptor["visualKind"] = QStringLiteral("canvas");
        const auto send = [&](const QJsonObject& value, const QString& nav = QString{}) {
            const QJsonObject message{{QStringLiteral("source"), QStringLiteral("driscord-activity-app")},
                                      {QStringLiteral("type"), QStringLiteral("publishPresentation")},
                                      {QStringLiteral("requestId"), QStringLiteral("presentation-update")},
                                      {QStringLiteral("payload"), value}};
            bridge->relay(nav.isEmpty() ? activities->previewNavigation() : nav,
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        send(descriptor);
        QCOMPARE(activities->presentation().value("title").toString(), QStringLiteral("<b>Unknown app</b>"));
        QCOMPARE(activities->presentation().value("visualKind").toString(), QStringLiteral("canvas"));
        QCOMPARE(activities->presentation().value("layout").toString(), QStringLiteral("video"));
        descriptor["layout"] = QStringLiteral("audio");
        descriptor["artist"] = QStringLiteral("<b>Artist</b>");
        descriptor["backgroundColor"] = QStringLiteral("#442b43");
        send(descriptor);
        QCOMPARE(activities->presentation().value("layout").toString(), QStringLiteral("audio"));
        QCOMPARE(activities->presentation().value("artist").toString(), QStringLiteral("<b>Artist</b>"));
        QCOMPARE(activities->presentation().value("backgroundColor").toString(), QStringLiteral("#442b43"));
        for (const auto& field :
             {QStringLiteral("layout"), QStringLiteral("artist"), QStringLiteral("backgroundColor")}) {
            auto bad = descriptor;
            bad[field] =
                field == QLatin1StringView("artist") ? QString(257, QLatin1Char('x')) : QStringLiteral("invalid");
            send(bad);
            QCOMPARE(activities->presentation().value("layout").toString(), QStringLiteral("audio"));
            QCOMPARE(activities->presentation().value("artist").toString(), QStringLiteral("<b>Artist</b>"));
        }
        descriptor["layout"] = QStringLiteral("cef");
        send(descriptor);
        QCOMPARE(activities->presentation().value("layout").toString(), QStringLiteral("cef"));
        QCOMPARE(activities->presentationLayout(), QStringLiteral("cef"));
        const auto pipId = activities->setVideoPresentation(bridge, QStringLiteral("picture-in-picture"), 420, 128, 30);
        send(QJsonObject{{"token", "presentation-1"}, {"clear", true}});
        QVERIFY(activities->presentation().isEmpty());
        QCOMPARE(activities->presentationLayout(), QStringLiteral("cef"));
        QCOMPARE(activities->setVideoPresentation(bridge, QStringLiteral("picture-in-picture"), 420, 128, 30), pipId);
        send(descriptor);
        QCOMPARE(activities->presentationPosition(), 10.0);
        QVERIFY(!activities->invokePresentationAction("presentation-1", "item-1", "flip"));

        QQuickWindow pip;
        activities->setPresentationWindow(bridge, &pip);
        activities->setPictureInPicture(true);
        pip.show();
        replies.clear();
        QVERIFY(activities->invokePresentationAction("presentation-1", "item-1", "flip"));
        auto response = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(response.value("type").toString(), QStringLiteral("presentation-command"));
        QCOMPARE(response.value("actionId").toString(), QStringLiteral("flip"));
        QVERIFY(activities->invokePresentationAction("presentation-1", "item-1", "previous"));
        response = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(response.value("actionId").toString(), QStringLiteral("previous"));
        QVERIFY(activities->seekPresentation("presentation-1", "item-1", 900));
        response = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(response.value("position").toDouble(), 100.0);
        QVERIFY(activities->setPresentationVolume("presentation-1", "item-1", 900, false));
        response = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(response.value("value").toDouble(), 100.0);
        QVERIFY(!activities->seekPresentation("presentation-1", "item-1", std::numeric_limits<double>::quiet_NaN()));
        QVERIFY(!activities->setPresentationVolume("presentation-1",
                                                   "item-1",
                                                   std::numeric_limits<double>::infinity(),
                                                   false));

        pip.hide();
        QVERIFY(!activities->invokePresentationAction("presentation-1", "item-1", "flip"));
        descriptor["timeline"] = QJsonObject{{"position", 20}, {"duration", 100}, {"rate", 0}, {"seekable", false}};
        descriptor["actions"] = QJsonArray{QJsonObject{{"id", "flip"}, {"label", "Flip"}, {"enabled", false}}};
        send(descriptor);
        QCOMPARE(activities->presentationPosition(), 20.0);
        pip.show();
        QVERIFY(!activities->invokePresentationAction("presentation-1", "item-1", "flip"));
        QVERIFY(!activities->seekPresentation("presentation-1", "item-1", 30));

        descriptor["token"] = QStringLiteral("presentation-2");
        descriptor["mediaId"] = QStringLiteral("item-2");
        send(descriptor);
        send(QJsonObject{{"token", "presentation-1"}, {"clear", true}});
        QVERIFY(!activities->presentation().isEmpty());
        QVERIFY(!activities->setPresentationVolume("presentation-1", "item-1", 50, false));
        auto invalid = descriptor;
        invalid["title"] = QString(driscord::activity_config::kPresentationTitleCharacters + 1, QLatin1Char('x'));
        send(invalid);
        QCOMPARE(activities->presentation().value("token").toString(), QStringLiteral("presentation-2"));

        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QVERIFY(activities->presentation().isEmpty());
        QCOMPARE(activities->presentationLayout(), QStringLiteral("video"));
        send(descriptor, navigation);
        QVERIFY(activities->presentation().isEmpty());
        send(descriptor);
        QVERIFY(!activities->presentation().isEmpty());
        activities->leave();
        QVERIFY(activities->presentation().isEmpty());
    }

    void localVolumeTakesOverSavedMuteWithoutASecondNativeOverride() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        activities->setAudioMuted(true);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        auto descriptor = QJsonDocument::fromJson(R"({"token":"local-audio","mediaId":"first","title":"Audio",
            "actions":[],"volume":{"value":70,"maximum":100,"muted":false}})")
                              .object();
        const auto send = [&] {
            const QJsonObject message{{"source", "driscord-activity-app"},
                                      {"type", "publishPresentation"},
                                      {"requestId", "volume-state"},
                                      {"payload", descriptor}};
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        const auto last = [&] { return QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object(); };
        send();
        QVERIFY(activities->audioMuted());
        QVERIFY(!activities->audioEnabled());
        QCOMPARE(replies.size(), 1);
        QCOMPARE(last().value("kind").toString(), QStringLiteral("volume"));
        QCOMPARE(last().value("value").toDouble(), 70.0);
        QVERIFY(last().value("muted").toBool());
        send();
        QCOMPARE(replies.size(), 1);
        descriptor["mediaId"] = QStringLiteral("replacement");
        send();
        QCOMPARE(replies.size(), 2);
        QCOMPARE(last().value("mediaId").toString(), QStringLiteral("replacement"));
        descriptor["volume"] = QJsonObject{{"value", 70}, {"maximum", 100}, {"muted", true}};
        send();
        QVERIFY(activities->audioMuted());
        QVERIFY(activities->audioListening());
        QVERIFY(activities->audioEnabled());
        activities->setAudioMuted(false);
        QVERIFY(!last().value("muted").toBool());
        QCOMPARE(last().value("value").toDouble(), 70.0);
        QVERIFY(activities->audioMuted());
        descriptor["volume"] = QJsonObject{{"value", 32}, {"maximum", 100}, {"muted", false}};
        send();
        QVERIFY(!activities->audioMuted());
        QVERIFY(activities->audioEnabled());
        activities->setAudioMuted(true);
        QCOMPARE(last().value("value").toDouble(), 32.0);
        QVERIFY(last().value("muted").toBool());
        QVERIFY(!activities->audioMuted());
        descriptor["volume"] = QJsonObject{{"value", 32}, {"maximum", 100}, {"muted", true}};
        send();
        QVERIFY(activities->audioMuted());
        QVERIFY(activities->audioEnabled());
        QSignalSpy blocked(activities, &ActivitySession::audioEnableBlocked);
        const auto requestAudio = [&] {
            bridge->relay(
                activities->previewNavigation(),
                kOrigin,
                QStringLiteral(R"({"source":"driscord-activity-app","type":"requestAudio","requestId":"play"})"));
        };
        requestAudio();
        QVERIFY(blocked.isEmpty());
        activities->setAudioSuppressed(true);
        QVERIFY(!activities->audioEnabled());
        requestAudio();
        QCOMPARE(blocked.size(), 1);
        activities->setAudioSuppressed(false);
        QVERIFY(activities->audioEnabled());
        descriptor["volume"] = QJsonObject{{"value", 0}, {"maximum", 100}, {"muted", false}};
        send();
        QVERIFY(activities->audioMuted());
        descriptor = QJsonObject{{"token", "local-audio"}, {"clear", true}};
        send();
        QVERIFY(!activities->audioEnabled());
        descriptor = QJsonObject{{"token", "next-registration"},
                                 {"mediaId", "third"},
                                 {"title", "Audio"},
                                 {"actions", QJsonArray{}},
                                 {"volume", QJsonObject{{"value", 0}, {"maximum", 100}, {"muted", true}}}};
        send();
        QVERIFY(activities->audioEnabled());
        activities->setAudioMuted(false);
        QCOMPARE(last().value("value").toDouble(), 32.0);
        QVERIFY(!last().value("muted").toBool());
        descriptor["volume"] = QJsonObject{{"value", 45}, {"maximum", 100}, {"muted", false}};
        replies.clear();
        send();
        QVERIFY(replies.isEmpty());
        QVERIFY(!activities->audioMuted());
        QVERIFY(!audio_settings_store::activityMuted(handlers::ServerId{1},
                                                     handlers::ChannelId{10},
                                                     QStringLiteral("board")));
        activities->setAutoListen(false);
        QVERIFY(activities->audioEnabled());
    }

    void pendingLocalVolumeFollowsMediaUntilAcknowledgedWithoutOverridingAppEdits() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        activities->setAudioMuted(true);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        auto descriptor = QJsonDocument::fromJson(R"({"token":"audio","mediaId":"first","title":"Audio",
            "actions":[],"volumeCommandAck":true,"volume":{"value":70,"maximum":100,"muted":false}})")
                              .object();
        const auto send = [&] {
            const QJsonObject message{{"source", "driscord-activity-app"},
                                      {"type", "publishPresentation"},
                                      {"requestId", "volume-state"},
                                      {"payload", descriptor}};
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        const auto last = [&] { return QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object(); };
        send();
        const auto startupRequest = last().value("volumeRequestId").toString();
        QVERIFY(!activities->audioEnabled());
        descriptor["volume"] = QJsonObject{{"value", 70}, {"maximum", 100}, {"muted", true}};
        send();
        QVERIFY(!activities->audioEnabled());
        descriptor["volumeRequestId"] = startupRequest;
        send();
        QVERIFY(activities->audioEnabled());
        descriptor.remove("volumeRequestId");
        descriptor["volume"] = QJsonObject{{"value", 70}, {"maximum", 100}, {"muted", false}};
        send();
        QVERIFY(!activities->audioMuted());
        replies.clear();
        activities->setAudioMuted(true);
        const auto oldRequest = last().value("volumeRequestId").toString();
        QVERIFY(!oldRequest.isEmpty());
        descriptor["token"] = QStringLiteral("replacement");
        descriptor["mediaId"] = QStringLiteral("second");
        send();
        QCOMPARE(replies.size(), 2);
        QVERIFY(last().value("muted").toBool());
        QCOMPARE(last().value("mediaId").toString(), QStringLiteral("second"));
        const auto currentRequest = last().value("volumeRequestId").toString();
        QVERIFY(currentRequest != oldRequest);
        descriptor["volume"] = QJsonObject{{"value", 70}, {"maximum", 100}, {"muted", true}};
        descriptor["volumeRequestId"] = oldRequest;
        send();
        QVERIFY(activities->audioMuted());
        QVERIFY(activities->audioEnabled());
        descriptor["volume"] = QJsonObject{{"value", 45}, {"maximum", 100}, {"muted", false}};
        descriptor["volumeRequestId"] = currentRequest;
        send();
        QVERIFY(!activities->audioMuted());
        QVERIFY(activities->audioEnabled());
        replies.clear();
        descriptor.remove("volumeRequestId");
        descriptor["mediaId"] = QStringLiteral("third");
        send();
        QVERIFY(replies.isEmpty());
        QQuickWindow pip;
        activities->setPresentationWindow(bridge, &pip);
        activities->setPictureInPicture(true);
        pip.show();
        QVERIFY(activities->setPresentationVolume("replacement", "third", 80, false));
        descriptor["mediaId"] = QStringLiteral("fourth");
        send();
        QCOMPARE(replies.size(), 2);
        QCOMPARE(last().value("value").toDouble(), 80.0);
        QVERIFY(!last().value("muted").toBool());
        descriptor["volumeRequestId"] = last().value("volumeRequestId");
        descriptor["volume"] = QJsonObject{{"value", 80}, {"maximum", 100}, {"muted", false}};
        send();
        replies.clear();
        descriptor.remove("volumeRequestId");
        descriptor["token"] = QStringLiteral("latest-registration");
        descriptor["mediaId"] = QStringLiteral("fifth");
        send();
        QVERIFY(replies.isEmpty());
        const auto clear = [&] {
            descriptor = QJsonObject{{"token", descriptor.value("token")}, {"clear", true}};
            send();
            QVERIFY(!activities->audioEnabled());
        };
        const auto restore = [&](bool muted) {
            descriptor = QJsonObject{{"token", "restored"},
                                     {"mediaId", "restored-item"},
                                     {"title", "Audio"},
                                     {"actions", QJsonArray{}},
                                     {"volumeCommandAck", true},
                                     {"volume", QJsonObject{{"value", 80}, {"maximum", 100}, {"muted", muted}}}};
            send();
        };
        clear();
        activities->setAudioMuted(true);
        restore(false);
        QVERIFY(last().value("muted").toBool());
        QVERIFY(!activities->audioEnabled());
        descriptor["volume"] = QJsonObject{{"value", 80}, {"maximum", 100}, {"muted", true}};
        descriptor["volumeRequestId"] = last().value("volumeRequestId");
        send();
        QVERIFY(activities->audioEnabled());
        QVERIFY(activities->audioMuted());
        clear();
        activities->setAudioMuted(false);
        restore(true);
        QVERIFY(!last().value("muted").toBool());
        QCOMPARE(last().value("value").toDouble(), 80.0);
        descriptor["volume"] = QJsonObject{{"value", 80}, {"maximum", 100}, {"muted", false}};
        descriptor["volumeRequestId"] = last().value("volumeRequestId");
        send();
        QVERIFY(activities->audioEnabled());
        QVERIFY(!activities->audioMuted());
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        activities->setAudioMuted(true);
        activities->setAudioMuted(false);
        descriptor = QJsonObject{{"token", "initially-loading"},
                                 {"mediaId", "ready"},
                                 {"title", "Audio"},
                                 {"actions", QJsonArray{}},
                                 {"volumeCommandAck", true},
                                 {"volume", QJsonObject{{"value", 40}, {"maximum", 100}, {"muted", true}}}};
        send();
        QVERIFY(!last().value("muted").toBool());
        QCOMPARE(last().value("value").toDouble(), 40.0);
        descriptor["volume"] = QJsonObject{{"value", 40}, {"maximum", 100}, {"muted", false}};
        descriptor["volumeRequestId"] = last().value("volumeRequestId");
        send();
        QVERIFY(!activities->audioMuted());
        QVERIFY(activities->audioEnabled());
    }

    void audioCommandsTrackSourceReplacementAndReplayDeferredMute_data() {
        QTest::addColumn<bool>("registered");
        QTest::newRow("presentation") << false;
        QTest::newRow("local-audio") << true;
    }

    void audioCommandsTrackSourceReplacementAndReplayDeferredMute() {
        QFETCH(bool, registered);
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        activities->setAudioMuted(true);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        QString token = QStringLiteral("audio");
        QString media = QStringLiteral("first");
        const auto ackField = registered ? QStringLiteral("audioRequestId") : QStringLiteral("volumeRequestId");
        const auto publish = [&](double value, bool muted, bool ready, const QString& ack = {}) {
            QJsonObject payload{{"token", token}};
            if (registered) {
                payload.insert("volume", value);
                payload.insert("maximum", 100);
                payload.insert("muted", muted);
                payload.insert("ready", ready);
            } else {
                payload.insert("mediaId", media);
                payload.insert("title", "Audio");
                payload.insert("actions", QJsonArray{});
                payload.insert("volumeCommandAck", true);
                if (ready)
                    payload.insert("volume", QJsonObject{{"value", value}, {"maximum", 100}, {"muted", muted}});
            }
            if (!ack.isEmpty())
                payload.insert(ackField, ack);
            const QJsonObject message{{"source", "driscord-activity-app"},
                                      {"type", registered ? "publishAudio" : "publishPresentation"},
                                      {"requestId", "state"},
                                      {"payload", payload}};
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        const auto last = [&] { return QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object(); };
        publish(70, false, true);
        QCOMPARE(replies.size(), 1);
        const auto oldRequest = last().value(ackField).toString();
        QVERIFY(!oldRequest.isEmpty());
        QVERIFY(!activities->audioEnabled());

        // Legacy media changes within one registration; independent audio replaces its registration.
        if (registered)
            token = QStringLiteral("replacement");
        else
            media = QStringLiteral("second");
        publish(70, false, true, oldRequest);
        QCOMPARE(replies.size(), 2);
        const auto currentRequest = last().value(ackField).toString();
        QVERIFY(currentRequest != oldRequest);
        QVERIFY(last().value("muted").toBool());
        if (registered)
            QVERIFY(!last().contains("mediaId"));
        else
            QCOMPARE(last().value("mediaId").toString(), media);
        publish(0, true, true, oldRequest);
        QCOMPARE(replies.size(), 2);
        QVERIFY(!activities->audioEnabled());
        publish(0, true, true, currentRequest);
        QVERIFY(activities->audioEnabled());
        QVERIFY(activities->audioMuted());

        activities->setAudioMuted(false);
        publish(55, false, true, last().value(ackField).toString());
        QVERIFY(!activities->audioMuted());
        replies.clear();
        publish(0, true, true);
        QVERIFY(activities->audioMuted());
        publish(25, false, true);
        QVERIFY(!activities->audioMuted());
        QVERIFY(replies.isEmpty());

        publish(0, true, false);
        activities->setAudioMuted(true);
        activities->setAudioMuted(true);
        QVERIFY(replies.isEmpty());
        publish(25, false, true);
        QCOMPARE(replies.size(), 1);
        QVERIFY(last().value("muted").toBool());
        QVERIFY(!activities->audioEnabled());
        publish(25, false, true);
        QCOMPARE(replies.size(), 1);
        publish(0, true, true, last().value(ackField).toString());
        QVERIFY(activities->audioEnabled());
        QVERIFY(activities->audioMuted());
        QCOMPARE(replies.size(), 1);
    }

    void independentAudioApiOwnsMuteWithoutAnyVideoPresentation() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        activities->setAudioMuted(true);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        auto state =
            QJsonObject{{"token", "audio-one"}, {"volume", 0}, {"maximum", 100}, {"muted", true}, {"ready", false}};
        const auto send = [&](QString type, QJsonObject payload) {
            const QJsonObject message{{"source", "driscord-activity-app"},
                                      {"type", type},
                                      {"requestId", "audio-state"},
                                      {"payload", payload}};
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        const auto report = [&](double volume, bool ready = true, QString ack = {}) {
            state["volume"] = volume;
            state["muted"] = volume == 0;
            state["ready"] = ready;
            if (ack.isEmpty())
                state.remove("audioRequestId");
            else
                state["audioRequestId"] = ack;
            send("publishAudio", state);
        };
        const auto last = [&] { return QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object(); };
        report(0, false);
        QVERIFY(!activities->audioEnabled());
        QVERIFY(replies.isEmpty());
        report(70);
        QCOMPARE(last().value("type").toString(), QStringLiteral("audio-command"));
        QCOMPARE(last().value("kind").toString(), QStringLiteral("setMuted"));
        QVERIFY(last().value("muted").toBool());
        QVERIFY(!last().contains("mediaId"));
        QVERIFY(!last().contains("value"));
        QVERIFY(!activities->audioEnabled());
        report(0, true, last().value("audioRequestId").toString());
        QVERIFY(activities->audioEnabled());
        QVERIFY(activities->audioMuted());
        QVERIFY(activities->presentation().isEmpty());
        activities->setAudioMuted(false);
        QVERIFY(!last().value("muted").toBool());
        report(70, true, last().value("audioRequestId").toString());
        QVERIFY(!activities->audioMuted());
        send("publishPresentation",
             QJsonObject{{"token", "video"},
                         {"mediaId", "track"},
                         {"title", "Video"},
                         {"actions", QJsonArray{}},
                         {"volume", QJsonObject{{"value", 0}, {"maximum", 100}, {"muted", true}}}});
        QVERIFY(!activities->audioMuted());
        send("publishPresentation", QJsonObject{{"token", "video"}, {"clear", true}});
        QVERIFY(activities->presentation().isEmpty());
        QVERIFY(activities->audioEnabled());
        QVERIFY(activities->setLocalAudioVolume("audio-one", 35));
        QCOMPARE(last().value("kind").toString(), QStringLiteral("setVolume"));
        QCOMPARE(last().value("value").toDouble(), 35.0);
        QVERIFY(!last().contains("muted"));
        report(35, true, last().value("audioRequestId").toString());
        report(0);
        QVERIFY(activities->audioMuted());
        QVERIFY(activities->audioEnabled());
        report(55);
        QVERIFY(!activities->audioMuted());
        activities->setAudioSuppressed(true);
        QVERIFY(!activities->audioEnabled());
        report(80);
        QVERIFY(!activities->audioEnabled());
        QVERIFY(!activities->audioMuted());
        activities->setAudioSuppressed(false);
        QVERIFY(activities->audioEnabled());
        auto invalid = state;
        invalid["muted"] = true;
        send("publishAudio", invalid);
        QCOMPARE(last().value("code").toString(), QStringLiteral("invalid_audio"));
        QCOMPARE(activities->localAudio().value("volume").toDouble(), 80.0);
        send("publishAudio", QJsonObject{{"token", "audio-one"}, {"clear", true}});
        QVERIFY(!activities->audioEnabled());
        activities->setAudioMuted(true);
        state["token"] = QStringLiteral("audio-two");
        report(0, false);
        QVERIFY(!activities->audioEnabled());
        report(80);
        QCOMPARE(last().value("kind").toString(), QStringLiteral("setMuted"));
        QVERIFY(last().value("muted").toBool());
        QVERIFY(!activities->audioEnabled());
        report(0, true, last().value("audioRequestId").toString());
        QVERIFY(activities->audioEnabled());
        QVERIFY(activities->audioMuted());
        QVERIFY(!activities->setLocalAudioMuted("audio-one", false));
        QVERIFY(!activities->setLocalAudioVolume("audio-one", 20));
        activities->setAudioMuted(false);
        report(80, true, last().value("audioRequestId").toString());
        QVERIFY(!activities->audioMuted());
        report(0);
        QVERIFY(activities->audioMuted());
        QVERIFY(!audio_settings_store::activityMuted(handlers::ServerId{1},
                                                     handlers::ChannelId{10},
                                                     QStringLiteral("board")));
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QVERIFY(activities->localAudio().isEmpty());
        QVERIFY(!activities->setLocalAudioVolume("audio-two", 20));
        state["token"] = QStringLiteral("after-navigation");
        replies.clear();
        report(40);
        QVERIFY(replies.isEmpty());
        QVERIFY(!activities->audioMuted());
        QVERIFY(activities->audioEnabled());
    }

    void independentVideoSourceSurvivesPresentationChangesAndKeepsAudioSeparate() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);
        QSignalSpy video(activities, &ActivitySession::videoChanged);
        const auto send = [&](QString type, QJsonObject payload) {
            const QJsonObject message{{"source", "driscord-activity-app"},
                                      {"type", type},
                                      {"requestId", "video-state"},
                                      {"payload", payload}};
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        send("publishAudio",
             QJsonObject{{"token", "sound"}, {"volume", 42}, {"maximum", 100}, {"muted", false}, {"ready", true}});
        QVERIFY(activities->audioEnabled());
        auto source = QJsonObject{{"token", "video-one"},
                                  {"sourceId", "source-one"},
                                  {"kind", "video"},
                                  {"ready", true},
                                  {"width", 1920},
                                  {"height", 1080}};
        send("publishVideo", source);
        QCOMPARE(video.size(), 1);
        const auto identity = activities->videoSourceIdentity();
        QCOMPARE(identity[0], QStringLiteral("video-one"));
        QVERIFY(identity[1].isEmpty());
        QCOMPARE(identity[2], QStringLiteral("source-one"));
        QCOMPARE(activities->localVideo().value("aspectRatio").toDouble(), 16.0 / 9.0);
        auto metadata = QJsonObject{{"token", "controls"},
                                    {"mediaId", "first"},
                                    {"title", "First"},
                                    {"actions", QJsonArray{}},
                                    {"visualId", "legacy-source"},
                                    {"visualKind", "canvas"}};
        send("publishPresentation", metadata);
        metadata["mediaId"] = QStringLiteral("replacement");
        metadata["title"] = QStringLiteral("Second");
        send("publishPresentation", metadata);
        send("publishPresentation", QJsonObject{{"token", "controls"}, {"clear", true}});
        QVERIFY(activities->presentation().isEmpty());
        QCOMPARE(video.size(), 1);
        QCOMPARE(activities->videoSourceIdentity(), identity);
        source["ready"] = false;
        send("publishVideo", source);
        QCOMPARE(video.size(), 2);
        QVERIFY(activities->videoSourceIdentity() != identity);
        QCOMPARE(activities->videoSourceIdentity()[2], identity[2]);
        QVERIFY(activities->audioEnabled());
        send("publishVideo", QJsonObject{{"token", "video-one"}, {"clear", true}});
        QCOMPARE(activities->localVideo().value("kind").toString(), QStringLiteral("none"));
        QVERIFY(!activities->localVideo().value("ready").toBool());
        QVERIFY(activities->audioEnabled());
        send("publishPresentation", metadata);
        QCOMPARE(activities->localVideo().value("kind").toString(), QStringLiteral("none"));
        send("publishVideo", source);
        QCOMPARE(activities->localVideo().value("kind").toString(), QStringLiteral("none"));
        auto canvas = QJsonObject{{"token", "video-two"},
                                  {"sourceId", "canvas"},
                                  {"kind", "canvas"},
                                  {"ready", true},
                                  {"width", 1024},
                                  {"height", 1024},
                                  {"lockAspectRatio", false}};
        send("publishVideo", canvas);
        QCOMPARE(activities->localVideo().value("token").toString(), QStringLiteral("video-two"));
        QVERIFY(!activities->localVideo().value("lockAspectRatio").toBool());
        QCOMPARE(activities->localVideo().value("aspectRatio").toDouble(), 1.0);
        send("publishVideo", QJsonObject{{"token", "video-one"}, {"clear", true}});
        QCOMPARE(activities->localVideo().value("sourceId").toString(), QStringLiteral("canvas"));
        auto bad = canvas;
        bad["width"] = -1;
        send("publishVideo", bad);
        const auto error = QJsonDocument::fromJson(replies.back().front().toString().toUtf8()).object();
        QCOMPARE(error.value("code").toString(), QStringLiteral("invalid_video"));
        QCOMPARE(activities->localVideo().value("width").toInt(), 1024);
        const auto presentationId = activities->setVideoPresentation(bridge, "picture-in-picture", 480, 270, 30);
        canvas["surfaceMode"] = QStringLiteral("picture-in-picture");
        canvas["surfaceId"] = QStringLiteral("stale-surface");
        canvas["cefSurface"] = true;
        send("publishVideo", canvas);
        QVERIFY(!activities->localVideo().contains("surfaceId"));
        canvas["surfaceId"] = presentationId;
        send("publishVideo", canvas);
        QCOMPARE(activities->localVideo().value("surfaceId").toString(), presentationId);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        QVERIFY(activities->localVideo().isEmpty());
    }

    void leaveOrEndDuringAcceptNavigationNotificationReturnsFalseSafely() {
        for (const bool endSession : {false, true}) {
            SessionHarness h;
            QVERIFY(voiceReady(h));
            QVERIFY(activityReady(h));
            auto* session = activitySession(h);
            const QUrl url = session->browserUrl();
            QVERIFY(session->acceptNavigation(url, true));
            auto* bridge = session->bridge();
            QVERIFY(bridge != nullptr);

            const QJsonObject message{
                {QStringLiteral("source"), QStringLiteral("driscord-activity-app")},
                {QStringLiteral("type"), QStringLiteral("publishPresentation")},
                {QStringLiteral("requestId"), QStringLiteral("reent-pres")},
                {QStringLiteral("payload"),
                 QJsonObject{{QStringLiteral("token"), QStringLiteral("tok-reent")},
                             {QStringLiteral("mediaId"), QStringLiteral("item-1")},
                             {QStringLiteral("title"), QStringLiteral("Reent")},
                             {QStringLiteral("actions"), QJsonArray{}}}},
            };
            bridge->relay(session->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
            QVERIFY(!session->presentation().isEmpty());

            bool triggered = false;
            const auto conn = QObject::connect(
                session,
                &ActivitySession::presentationChanged,
                session,
                [session, endSession, &triggered] {
                    if (triggered)
                        return;
                    triggered = true;
                    if (endSession)
                        session->end();
                    else
                        session->leave();
                },
                Qt::DirectConnection);

            QVERIFY(!session->acceptNavigation(url, true));
            QObject::disconnect(conn);
            QVERIFY(triggered);
            QVERIFY(!session->connected());
            QVERIFY(session->presentation().isEmpty());
            if (endSession)
                QVERIFY(session->ended());
        }
    }

    void coordinatorShutdownAndSessionMutationDuringNotificationsStaySafe() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* coordinator = h.session->activities();
        QVERIFY(coordinator != nullptr);

        coordinator->open();
        QTRY_VERIFY(!coordinator->apps().empty());
        coordinator->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(coordinator->sessionForActivity(QStringLiteral("activity-one")) != nullptr);
        auto* liveSession = coordinator->sessionForActivity(QStringLiteral("activity-one"));
        QTRY_VERIFY(liveSession->connected());

        // 1. Reentrant mutation during setCall(nullptr) detaching retiring sessions.
        bool mutatedOnCallClear = false;
        const auto sessionConn = QObject::connect(
            liveSession,
            &ActivitySession::changed,
            coordinator,
            [coordinator, &mutatedOnCallClear] {
                if (mutatedOnCallClear)
                    return;
                mutatedOnCallClear = true;
                coordinator->setAutoListen(false);
                coordinator->setAudioSuppressed(true);
                coordinator->setCall(nullptr);
            },
            Qt::DirectConnection);
        coordinator->setCall(nullptr);
        QObject::disconnect(sessionConn);
        QVERIFY(mutatedOnCallClear);
        QVERIFY(coordinator->sessionForActivity(QStringLiteral("activity-one")) == nullptr);

        // 2. Reentrant end() and open() calls during coordinator shutdown.
        coordinator->setCall(h.session->call());
        coordinator->open();
        QTRY_VERIFY(!coordinator->apps().empty());
        bool reenteredEnd = false;
        const auto endConn = QObject::connect(
            coordinator,
            &Activities::changed,
            coordinator,
            [coordinator, &reenteredEnd] {
                if (reenteredEnd)
                    return;
                reenteredEnd = true;
                coordinator->end();
                coordinator->open();
                coordinator->choose(QStringLiteral("board"));
            },
            Qt::DirectConnection);
        coordinator->end();
        QObject::disconnect(endConn);
        QVERIFY(reenteredEnd);
        QVERIFY(coordinator->ended());
    }

    void staleRuntimeResponseAfterNavigationChangeIsDropped() {
        QTemporaryDir temporary;
        QVERIFY(runtimeFixture(temporary.path()));
        SessionHarness h;
        QVERIFY(voiceReady(h));
        QVERIFY(activityReady(h));
        auto* activities = activitySession(h);
        activities->configureRuntime(temporary.path(), true);
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        auto* bridge = activities->bridge();
        QSignalSpy replies(bridge, &ActivityBridge::message);

        const auto sendRuntime = [&](const QString& id, const QString& method) {
            const QJsonObject message{
                {QStringLiteral("source"), QStringLiteral("driscord-activity-app")},
                {QStringLiteral("type"), QStringLiteral("runtimeRequest")},
                {QStringLiteral("requestId"), id},
                {QStringLiteral("payload"),
                 QJsonObject{{QStringLiteral("method"), method}, {QStringLiteral("params"), QJsonObject{}}}},
            };
            bridge->relay(activities->previewNavigation(),
                          kOrigin,
                          QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };

        sendRuntime(QStringLiteral("rt-init"), QStringLiteral("initialize"));
        QTRY_COMPARE(replies.size(), 1);
        replies.clear();

        // Issue a request on the old navigation and immediately navigate before the reply is read.
        sendRuntime(QStringLiteral("rt-stale"), QStringLiteral("test.echo"));
        QVERIFY(activities->acceptNavigation(activities->browserUrl(), true));
        sendRuntime(QStringLiteral("rt-current"), QStringLiteral("test.echo"));

        QTRY_VERIFY(!replies.isEmpty());
        for (const auto& entry : replies) {
            const auto frame = QJsonDocument::fromJson(entry.front().toString().toUtf8()).object();
            QVERIFY(frame.value(QStringLiteral("requestId")).toString() != QLatin1StringView("rt-stale"));
        }
        QCOMPARE(QJsonDocument::fromJson(replies.back().front().toString().toUtf8())
                     .object()
                     .value(QStringLiteral("requestId"))
                     .toString(),
                 QStringLiteral("rt-current"));
    }

    void leaveOrEndDuringNavigationChangedReturnsFalse() {
        for (const bool endSession : {false, true}) {
            SessionHarness h;
            QVERIFY(voiceReady(h));
            QVERIFY(activityReady(h));
            auto* session = activitySession(h);
            const QUrl url = session->browserUrl();
            QVERIFY(session->acceptNavigation(url, true));

            bool triggered = false;
            const auto conn = QObject::connect(
                session,
                &ActivitySession::navigationChanged,
                session,
                [session, endSession, &triggered] {
                    if (triggered)
                        return;
                    triggered = true;
                    if (endSession)
                        session->end();
                    else
                        session->leave();
                },
                Qt::DirectConnection);

            QVERIFY(!session->acceptNavigation(url, true));
            QObject::disconnect(conn);
            QVERIFY(triggered);
            QVERIFY(!session->connected());
            if (endSession)
                QVERIFY(session->ended());
        }
    }

    void setCallSurvivesRetiringSessionDeletionAndTrailingReentrancy() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* coordinator = h.session->activities();
        QVERIFY(coordinator != nullptr);

        coordinator->open();
        QTRY_VERIFY(!coordinator->apps().empty());
        coordinator->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(coordinator->sessionForActivity(QStringLiteral("activity-one")) != nullptr);
        QPointer<ActivitySession> retiring = coordinator->sessionForActivity(QStringLiteral("activity-one"));
        QTRY_VERIFY(retiring && retiring->connected());

        // 1. Synchronous deletion of the retiring session inside session->end() must not UAF on deleteLater().
        bool deletedDuringEnd = false;
        const auto deleteConn = QObject::connect(
            retiring,
            &ActivitySession::changed,
            coordinator,
            [&retiring, &deletedDuringEnd] {
                if (deletedDuringEnd || !retiring)
                    return;
                deletedDuringEnd = true;
                delete retiring.data();
            },
            Qt::DirectConnection);
        coordinator->setCall(nullptr);
        QObject::disconnect(deleteConn);
        QVERIFY(deletedDuringEnd);
        QVERIFY(retiring.isNull());

        // 2. Reentrant end() during trailing sessionsChanged() must stop remaining notifications cleanly.
        coordinator->setCall(h.session->call());
        QSignalSpy audioSpy(coordinator, &Activities::audioChanged);
        bool endedDuringSessionsChanged = false;
        const auto reentConn = QObject::connect(
            coordinator,
            &Activities::sessionsChanged,
            coordinator,
            [coordinator, &endedDuringSessionsChanged] {
                if (endedDuringSessionsChanged)
                    return;
                endedDuringSessionsChanged = true;
                coordinator->end();
            },
            Qt::DirectConnection);
        coordinator->setCall(nullptr);
        QObject::disconnect(reentConn);
        QVERIFY(endedDuringSessionsChanged);
        QVERIFY(coordinator->ended());
        QCOMPARE(audioSpy.size(), 0);
    }

    void leaveDuringOnChangedDropBridgeDoesNotDereferenceStaleLaunch() {
        SessionHarness h;
        QVERIFY(voiceReady(h));
        auto* session = activitySession(h);
        // Start in passive listener mode with an active bridge (generation 1).
        session->updateAvailability(audioActivity());
        session->setVideoSurfaceRequested(true);
        session->joinForVideoSurface(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.activitySocket.frame(snapshot().toStdString());
        QTRY_VERIFY(session->connected());
        QVERIFY(session->bridge() != nullptr);
        QVERIFY(session->acceptNavigation(session->browserUrl(), true));

        bool leftDuringDrop = false;
        const auto conn = QObject::connect(
            session,
            &ActivitySession::bridgeChanged,
            session,
            [session, &leftDuringDrop] {
                if (leftDuringDrop || session->bridge() != nullptr)
                    return;
                leftDuringDrop = true;
                session->leave();
            },
            Qt::DirectConnection);

        // Promoting to participant via open() when the server returns a new activity_id bumps
        // generation_ while launch_ is set, entering onChanged() -> dropBridge() before trustedActivityLaunch().
        h.activityLaunch.activity_id = "activity-two";
        session->open();
        QTRY_VERIFY(leftDuringDrop);
        QObject::disconnect(conn);
        QVERIFY(!session->connected());
        QVERIFY(session->bridge() == nullptr);
    }

private:
    QTemporaryDir m_settingsDirectory;
    QSettings::Format m_previousFormat = QSettings::NativeFormat;
};

QTEST_MAIN(ActivitiesTest)
#include "test_activities.moc"
