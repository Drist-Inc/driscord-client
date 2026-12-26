#include "activities/ActivityBrowserPolicy.h"
#include "config.hpp"

#include <QJSEngine>
#include <QTest>

namespace {
    handlers::ActivityLaunch launch(const QString& url = QStringLiteral("https://apps.example.test/board/index.html"),
                                    const QString& origin = QStringLiteral("https://apps.example.test")) {
        return {.activity_id = "activity-one",
                .app_id = "board",
                .app_name = "Board game",
                .url = url.toStdString(),
                .origin = origin.toStdString(),
                .sdk_version = 1};
    }
} // namespace

class ActivityBrowserPolicyTest final : public QObject {
    Q_OBJECT
private slots:
    void mediaCaptureSelectsTheSameEligiblePlayer_data() {
        QTest::addColumn<QString>("ineligible");
        for (const auto& kind : {"loading",
                                 "seeking",
                                 "hidden",
                                 "collapsed",
                                 "transparent",
                                 "display-none",
                                 "offscreen",
                                 "zero-size",
                                 "no-dimensions",
                                 "ancestor-transparent"})
            QTest::newRow(kind) << QString::fromLatin1(kind);
    }

    void mediaCaptureSelectsTheSameEligiblePlayer() {
        QFETCH(QString, ineligible);
        QJSEngine engine;
        engine.globalObject().setProperty(QStringLiteral("globalThis"), engine.globalObject());
        engine.globalObject().setProperty(QStringLiteral("ineligible"), ineligible);
        const auto setup = engine.evaluate(QStringLiteral(R"JS(
            var window = globalThis; window.top = window;
            var innerWidth = 1280, innerHeight = 720;
            var captured = null, drawn = '', selections = 0;
            window.cefQuery = function(query) {captured = JSON.parse(query.request);};
            function player(name, x, y) {
                return {name: name, dataset: {}, readyState: 2, seeking: false,
                    videoWidth: 1920, videoHeight: 1080, bounds:{x:x,y:y,width:320,height:180},
                    style:{display:'block',visibility:'visible',opacity:'1',objectFit:'contain'},
                    getBoundingClientRect: function() {return this.bounds;}};
            }
            var first = player('preload',0,0), second = player('main',200,100);
            if (ineligible === 'loading') first.readyState = 0;
            if (ineligible === 'seeking') first.seeking = true;
            if (ineligible === 'hidden') first.style.visibility = 'hidden';
            if (ineligible === 'collapsed') first.style.visibility = 'collapse';
            if (ineligible === 'transparent') first.style.opacity = '0';
            if (ineligible === 'display-none') first.style.display = 'none';
            if (ineligible === 'offscreen') first.bounds.x = -1000;
            if (ineligible === 'zero-size') first.bounds.width = 0;
            if (ineligible === 'no-dimensions') first.videoWidth = 0;
            if (ineligible === 'ancestor-transparent')
                first.checkVisibility = function(options) {return !options.opacityProperty;};
            var canvas = {width:0,height:0,
                getContext:function() {return {drawImage:function(video) {drawn = video.name;}};},
                toDataURL:function() {return 'data:image/jpeg;base64,/9j/';}};
            var document = {querySelectorAll:function() {++selections;return [first,second];},
                createElement:function() {return canvas;}};
            function getComputedStyle(video) {return video.style;}
        )JS"));
        QVERIFY2(!setup.isError(), qPrintable(setup.toString()));
        const auto script = activityCefMediaCaptureSource(QStringLiteral("nav"), QStringLiteral("1"), 1, true);
        const auto result = engine.evaluate(script);
        QVERIFY2(!result.isError(), qPrintable(result.toString()));
        QCOMPARE(engine.globalObject().property(QStringLiteral("selections")).toInt(), 1);
        QCOMPARE(engine.globalObject().property(QStringLiteral("drawn")).toString(), QStringLiteral("main"));
        auto rect = engine.globalObject().property(QStringLiteral("captured")).property(QStringLiteral("rect"));
        QCOMPARE(rect.property(0).toInt(), 200);
        QCOMPARE(rect.property(1).toInt(), 100);
        QCOMPARE(rect.property(2).toInt(), 320);
        const auto standalone = engine.evaluate(activityPreviewCaptureSource(960, 540, 90));
        QVERIFY2(!standalone.isError(), qPrintable(standalone.toString()));
        QCOMPARE(standalone.toString(), QStringLiteral("data:image/jpeg;base64,/9j/"));
        QCOMPARE(engine.globalObject().property(QStringLiteral("drawn")).toString(), QStringLiteral("main"));
        engine.evaluate(QStringLiteral("second.readyState = 0; drawn = '';"));
        QVERIFY(!engine.evaluate(script).isError());
        const auto unavailable = engine.globalObject().property(QStringLiteral("captured"));
        QCOMPARE(unavailable.property(QStringLiteral("rect")).property(2).toInt(), 0);
        QCOMPARE(unavailable.property(QStringLiteral("image")).toString(), QString{});
        QCOMPARE(engine.globalObject().property(QStringLiteral("drawn")).toString(), QString{});
    }

    void cefMediaCaptureKeepsLocalVideoIndependentOfRemotePreview() {
        QJSEngine engine;
        engine.globalObject().setProperty(QStringLiteral("globalThis"), engine.globalObject());
        QVERIFY(!engine
                     .evaluate(QStringLiteral(R"JS(
            var window = globalThis; window.top = window;
            var innerWidth = 640, innerHeight = 480;
            var captured = null;
            window.cefQuery = function(query) { captured = JSON.parse(query.request); };
            var video = {dataset: {driscordPreview: 'unavailable'}, readyState: 2,
                         videoWidth: 1920, videoHeight: 1080, seeking: false,
                         getBoundingClientRect: function() {return {x: 10, y: 20, width: 320, height: 240};}};
            var document = {querySelectorAll: function() {return video ? [video] : [];}};
            var fit = 'contain';
            function getComputedStyle() {return {display: 'block', visibility: 'visible', opacity: '1', objectFit: fit};}
        )JS"))
                     .isError());
        const auto navigation = QStringLiteral("nav-\"escaped\"");
        const auto script = activityCefMediaCaptureSource(navigation, QStringLiteral("7"), 42, true);
        const auto result = engine.evaluate(script);
        QVERIFY2(!result.isError(), qPrintable(result.toString()));
        auto captured = engine.globalObject().property(QStringLiteral("captured"));
        QCOMPARE(captured.property(QStringLiteral("navigation")).toString(), navigation);
        QCOMPARE(captured.property(QStringLiteral("request")).toString(), QStringLiteral("7"));
        QCOMPARE(captured.property(QStringLiteral("revision")).toString(), QStringLiteral("42"));
        QCOMPARE(captured.property(QStringLiteral("image")).toString(), QString{});
        auto rect = captured.property(QStringLiteral("rect"));
        QCOMPARE(rect.property(0).toNumber(), 10.0);
        QCOMPARE(rect.property(1).toNumber(), 50.0);
        QCOMPARE(rect.property(2).toNumber(), 320.0);
        QCOMPARE(rect.property(3).toNumber(), 180.0);
        for (const auto& fit : {QStringLiteral("fill"), QStringLiteral("cover")}) {
            engine.globalObject().setProperty(QStringLiteral("fit"), fit);
            QVERIFY(
                !engine.evaluate(activityCefMediaCaptureSource(navigation, QStringLiteral("8"), 42, false)).isError());
            rect = engine.globalObject().property(QStringLiteral("captured")).property(QStringLiteral("rect"));
            QCOMPARE(rect.property(1).toNumber(), 20.0);
            QCOMPARE(rect.property(3).toNumber(), 240.0);
        }
        engine.evaluate(QStringLiteral("video = null;"));
        QVERIFY(!engine.evaluate(activityCefMediaCaptureSource(navigation, QStringLiteral("8"), 43, false)).isError());
        rect = engine.globalObject().property(QStringLiteral("captured")).property(QStringLiteral("rect"));
        QCOMPARE(rect.property(2).toNumber(), 0.0);
    }

    void cefMediaCaptureSuppliesBoundedVideoFrames() {
        QJSEngine engine;
        engine.globalObject().setProperty(QStringLiteral("globalThis"), engine.globalObject());
        QVERIFY(!engine
                     .evaluate(QStringLiteral(R"JS(
            var window = globalThis; window.top = window;
            var innerWidth = 1280, innerHeight = 720;
            var captured = null, drawn = null;
            window.cefQuery = function(query) {captured = JSON.parse(query.request);};
            var canvas = {width: 0, height: 0,
                getContext: function() {return {drawImage: function(v,x,y,w,h) {drawn = [w,h];}};},
                toDataURL: function(type, quality) {return 'data:image/jpeg;base64,/9j/';}};
            var video = {dataset: {}, readyState: 2, seeking: false, videoWidth: 3840, videoHeight: 2160,
                getBoundingClientRect: function() {return {x:0,y:0,width:1280,height:720};}};
            var document = {querySelectorAll: function() {return [video];}, createElement: function() {return canvas;}};
            function getComputedStyle() {return {display:'block',visibility:'visible',opacity:'1'};}
        )JS"))
                     .isError());
        auto result =
            engine.evaluate(activityCefMediaCaptureSource(QStringLiteral("nav"), QStringLiteral("1"), 1, true));
        QVERIFY2(!result.isError(), qPrintable(result.toString()));
        QCOMPARE(engine.globalObject().property(QStringLiteral("drawn")).property(0).toInt(), 960);
        QCOMPARE(engine.globalObject().property(QStringLiteral("drawn")).property(1).toInt(), 540);
        QCOMPARE(
            engine.globalObject().property(QStringLiteral("captured")).property(QStringLiteral("image")).toString(),
            QStringLiteral("data:image/jpeg;base64,/9j/"));
        engine.evaluate(QStringLiteral("canvas.toDataURL = function() {throw Error('tainted canvas');};"));
        result = engine.evaluate(activityCefMediaCaptureSource(QStringLiteral("nav"), QStringLiteral("2"), 1, true));
        QVERIFY2(!result.isError(), qPrintable(result.toString()));
        const auto captured = engine.globalObject().property(QStringLiteral("captured"));
        QCOMPARE(captured.property(QStringLiteral("image")).toString(), QString{});
        QCOMPARE(captured.property(QStringLiteral("rect")).property(2).toInt(), 1280);
    }

    void registryAddressesRequireHttpsAndAnExactCanonicalOrigin() {
        const QUrl api(QStringLiteral("https://api.example.test"));
        QVERIFY(trustedActivityLaunch(launch(), api, false));
        for (const auto& entry : {
                 launch(QStringLiteral("http://apps.example.test/board"), QStringLiteral("http://apps.example.test")),
                 launch(QStringLiteral("file:///tmp/board.html"), QStringLiteral("file://")),
                 launch(QStringLiteral("data:text/html,hello"), QStringLiteral("null")),
                 launch(QStringLiteral("https://user:pass@apps.example.test/board")),
                 launch(QStringLiteral("https://apps.example.test/board#fragment")),
                 launch(QStringLiteral("https://apps.example.test/board?query=1")),
                 launch(QStringLiteral("https://other.example.test/board")),
                 launch(QStringLiteral("https://apps.example.test/board"),
                        QStringLiteral("https://apps.example.test/")),
                 launch(QStringLiteral("https://apps.example.test/board"),
                        QStringLiteral("https://apps.example.test?x=1")),
             }) {
            QVERIFY(!trustedActivityLaunch(entry, api, false));
        }
        auto future = launch();
        future.sdk_version = 2;
        QVERIFY(!trustedActivityLaunch(future, api, false));
    }

    void localHttpNeedsExplicitPermissionAndTheSameLoopbackApiOrigin() {
        const QUrl localApi(QStringLiteral("http://127.0.0.1:9003"));
        const auto local =
            launch(QStringLiteral("http://127.0.0.1:9003/board/index.html"), QStringLiteral("http://127.0.0.1:9003"));
        QVERIFY(!trustedActivityLaunch(local, localApi, false));
        QVERIFY(trustedActivityLaunch(local, localApi, true));
        QVERIFY(!trustedActivityLaunch(local, QUrl(QStringLiteral("https://127.0.0.1:9003")), true));
        QVERIFY(!trustedActivityLaunch(local, QUrl(QStringLiteral("http://127.0.0.1:9004")), true));
        QVERIFY(!trustedActivityLaunch(local, QUrl(QStringLiteral("http://api.example.test:9003")), true));
        QVERIFY(!trustedActivityLaunch(launch(QStringLiteral("http://localhost.example.test/board"),
                                              QStringLiteral("http://localhost.example.test")),
                                       QUrl(QStringLiteral("http://localhost.example.test")),
                                       true));
        const auto ipv6 = launch(QStringLiteral("http://[::1]:9003/board"), QStringLiteral("http://[::1]:9003"));
        QVERIFY(trustedActivityLaunch(ipv6, QUrl(QStringLiteral("http://[::1]:9003")), true));
    }

    void mainFrameCannotNavigateBeyondItsRegisteredDocument() {
        const auto entry = launch();
        QVERIFY(activityNavigationAllowed(QUrl(QString::fromStdString(entry.url)), entry, true));
        for (const auto& url : {QStringLiteral("https://other.example.test/board/index.html"),
                                QStringLiteral("https://apps.example.test/account"),
                                QStringLiteral("https://apps.example.test/board/index.html?different=1"),
                                QStringLiteral("https://apps.example.test/board/index.html#different"),
                                QStringLiteral("javascript:alert(1)"),
                                QStringLiteral("file:///tmp/board.html")}) {
            QVERIFY(!activityNavigationAllowed(QUrl(url), entry, true));
        }
        QVERIFY(activityNavigationAllowed(QUrl(QStringLiteral("https://embed.example.test/player")), entry, false));
        QVERIFY(activityNavigationAllowed(QUrl(QStringLiteral("about:blank")), entry, false));
        QVERIFY(!activityNavigationAllowed(QUrl(QStringLiteral("file:///tmp/secret")), entry, false));
        QVERIFY(!activityNavigationAllowed(QUrl(QStringLiteral("http://embed.example.test/player")), entry, false));
    }

    void fullscreenIsScopedToTheRegisteredApplicationOrigin() {
        QVERIFY(activityFullscreenAllowed(QUrl(QStringLiteral("https://apps.example.test")), launch()));
        QVERIFY(activityFullscreenAllowed(QUrl(QStringLiteral("https://apps.example.test:443")), launch()));
        for (const auto& url : {QStringLiteral("https://iframe.example.test"),
                                QStringLiteral("https://apps.example.test:444"),
                                QStringLiteral("http://apps.example.test"),
                                QStringLiteral("https://apps.example.test/board"),
                                QStringLiteral("https://user:pass@apps.example.test"),
                                QStringLiteral("https://apps.example.test?token=secret"),
                                QStringLiteral("null")})
            QVERIFY(!activityFullscreenAllowed(QUrl(url), launch()));
    }

    void fullscreenResponseRequiresTheExactSelfPolicy_data() {
        QTest::addColumn<QString>("permissionsPolicy");
        QTest::addColumn<bool>("allowed");

        QTest::newRow("exact") << QStringLiteral("fullscreen=(self)") << true;
        QTest::newRow("HTTP optional whitespace") << QStringLiteral(" \tfullscreen=(self)\t ") << true;
        QTest::newRow("absent") << QString{} << false;
        QTest::newRow("wildcard") << QStringLiteral("fullscreen=*") << false;
        QTest::newRow("other origin") << QStringLiteral("fullscreen=(https://apps.example.test)") << false;
        QTest::newRow("multiple directives") << QStringLiteral("fullscreen=(self), camera=()") << false;
        QTest::newRow("duplicate directive") << QStringLiteral("fullscreen=(self), fullscreen=(self)") << false;
        QTest::newRow("malformed") << QStringLiteral("fullscreen=self") << false;
        QTest::newRow("substring") << QStringLiteral("xfullscreen=(self)") << false;
        QTest::newRow("CR and LF") << QStringLiteral("\r\nfullscreen=(self)\r\n") << false;
        QTest::newRow("NBSP") << QString(QChar(0x00a0)) + QStringLiteral("fullscreen=(self)") << false;
        QTest::newRow("vertical tab") << QStringLiteral("\vfullscreen=(self)") << false;
        QTest::newRow("Unicode space") << QString(QChar(0x2003)) + QStringLiteral("fullscreen=(self)") << false;
    }

    void fullscreenResponseRequiresTheExactSelfPolicy() {
        QFETCH(QString, permissionsPolicy);
        QFETCH(bool, allowed);
        QCOMPARE(activityFullscreenResponseAllowed(permissionsPolicy), allowed);
    }

    void participantImagesUseOnlyThePublicApiAvatarRoutes() {
        const QUrl api(QStringLiteral("https://api.example.test/gateway"));
        const handlers::UserId user{42};
        for (const auto& path : {QStringLiteral("/users/42/avatar"),
                                 QStringLiteral("/users/42/avatar?v=7"),
                                 QStringLiteral("/users/42/avatar/") + QString(64, QLatin1Char('a'))}) {
            const auto url = api.toString() + path;
            QCOMPARE(activityParticipantAvatar(url, user, api), url);
        }
        for (const auto& url :
             {QStringLiteral("image://avatars/42"),
              QStringLiteral("file:///tmp/42.png"),
              QStringLiteral("https://external.example.test/users/42/avatar"),
              QStringLiteral("https://api.example.test/gateway/users/43/avatar"),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar?token=secret"),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar?v=7&token=secret"),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar/private"),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar/7"),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar/") + QString(63, QLatin1Char('a')),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar/") + QString(65, QLatin1Char('a')),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar/") + QString(64, QLatin1Char('A')),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar/") + QString(64, QLatin1Char('g')),
              QStringLiteral("https://api.example.test/gateway/users/43/avatar/") + QString(64, QLatin1Char('a')),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar/") + QString(64, QLatin1Char('a')) +
                  QStringLiteral("?v=7"),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar/7?v=7"),
              QStringLiteral("https://api.example.test/gateway/users/42/avatar#private"),
              QStringLiteral("https://user:pass@api.example.test/gateway/users/42/avatar")})
            QVERIFY(activityParticipantAvatar(url, user, api).isEmpty());
    }

    void applicationIconsUseOnlyHttpAssetsAtTheApiOrigin() {
        const QUrl api(QStringLiteral("https://api.example.test/gateway"));
        const auto path = QStringLiteral("/gateway/activities/apps/custom-app/icon.svg");
        const auto absolute = QStringLiteral("https://api.example.test") + path;
        QCOMPARE(activityIconUrl(path, api), absolute);
        QCOMPARE(activityIconUrl(absolute, api), absolute);
        const auto versioned = absolute + QStringLiteral("?v=0123456789abcdef");
        QCOMPARE(activityIconUrl(versioned, api), versioned);
        const auto explicitPort = QStringLiteral("https://api.example.test:443") + path;
        QCOMPARE(activityIconUrl(explicitPort, api), explicitPort);
        const QUrl local(QStringLiteral("http://127.0.0.1:9003/gateway"));
        QCOMPARE(activityIconUrl(path, local), QStringLiteral("http://127.0.0.1:9003") + path);
        for (const auto& icon : {QString{},
                                 QStringLiteral("file:///private/icon.svg"),
                                 QStringLiteral("qrc:/icons/custom.svg"),
                                 QStringLiteral("image://icons/custom"),
                                 QStringLiteral("data:image/svg+xml,<svg/>"),
                                 QStringLiteral("javascript:alert(1)"),
                                 QStringLiteral("https://external.example.test/icon.svg"),
                                 QStringLiteral("//external.example.test/icon.svg"),
                                 QStringLiteral("http://api.example.test/icon.svg"),
                                 QStringLiteral("https://api.example.test:444/icon.svg"),
                                 QStringLiteral("https://user:pass@api.example.test/icon.svg"),
                                 QStringLiteral("https://@api.example.test/icon.svg")})
            QVERIFY2(activityIconUrl(icon, api).isEmpty(), qPrintable(icon));
    }

    void browserDiagnosticsAreBoundedAndRemoveCredentials() {
        const auto text = activityDiagnosticText(QStringLiteral(
            "failed https://user:pass@apps.example.test/app.js?token=query-secret#private\n"
            "Bearer old-session access_token=access-secret refreshToken:refresh-secret password=\"pw secret phrase\" "
            "eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.signature"));
        QVERIFY(text.contains(QStringLiteral("https://apps.example.test/app.js")));
        for (const auto& secret : {QStringLiteral("user:pass"),
                                   QStringLiteral("query-secret"),
                                   QStringLiteral("old-session"),
                                   QStringLiteral("access-secret"),
                                   QStringLiteral("refresh-secret"),
                                   QStringLiteral("pw secret phrase"),
                                   QStringLiteral("eyJhbGci"),
                                   QStringLiteral("\n")})
            QVERIFY(!text.contains(secret));
        QCOMPARE(activityDiagnosticText(QString(100'000, QLatin1Char('x'))).size(),
                 driscord::activity_config::kDiagnosticCharacters);
    }
};

QTEST_GUILESS_MAIN(ActivityBrowserPolicyTest)
#include "test_activity_browser_policy.moc"
