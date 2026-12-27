#include "activities/authorization/ActivityAuthorization.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTest>
#include <QUrlQuery>

#include <iostream>
#include <sstream>
#include <utility>

namespace {
    const QString kState = QStringLiteral("request-state-123456789");

    QJsonObject descriptor() {
        return {{QStringLiteral("url"), QStringLiteral("https://login.example.test/authorize?state=") + kState},
                {QStringLiteral("redirectUri"), QStringLiteral("https://app.example.test/callback")},
                {QStringLiteral("state"), kState},
                {QStringLiteral("allowedOrigins"), QJsonArray{QStringLiteral("https://identity.example.test")}}};
    }

    class LogCapture final {
    public:
        LogCapture()
            : m_previous(std::cout.rdbuf(m_output.rdbuf()))
            , m_previousLevel(qgetenv("DRISCORD_LOG_LEVEL"))
            , m_levelWasSet(qEnvironmentVariableIsSet("DRISCORD_LOG_LEVEL")) {
            qputenv("DRISCORD_LOG_LEVEL", "info");
        }
        ~LogCapture() {
            std::cout.rdbuf(m_previous);
            if (m_levelWasSet)
                qputenv("DRISCORD_LOG_LEVEL", m_previousLevel);
            else
                qunsetenv("DRISCORD_LOG_LEVEL");
        }
        QString text() const { return QString::fromStdString(m_output.str()); }

    private:
        std::ostringstream m_output;
        std::streambuf* m_previous;
        QByteArray m_previousLevel;
        bool m_levelWasSet;
    };

    QString callbackLog(ActivityAuthorization& authorization, const QUrl& url) {
        LogCapture capture;
        authorization.isCallback(url);
        return capture.text();
    }
} // namespace

class ActivityAuthorizationTest final : public QObject {
    Q_OBJECT
private slots:
    void callbackIsOpaqueAndBoundToTheExactAddressAndState() {
        ActivityAuthorization authorization(nullptr);
        QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
        QVERIFY(authorization.begin(descriptor()));
        const QUrl callback(QStringLiteral("https://app.example.test/callback#state=") + kState +
                            QStringLiteral("&access_token=opaque-response"));
        QVERIFY(authorization.isCallback(callback));
        for (const auto& url :
             {QStringLiteral("https://app.example.test/other#state=") + kState,
              QStringLiteral("https://app.example.test:444/callback#state=") + kState,
              QStringLiteral("https://app.example.test.evil.test/callback#state=") + kState,
              QStringLiteral("https://user@app.example.test/callback#state=") + kState,
              QStringLiteral("https://app.example.test/callback#state=wrong"),
              QStringLiteral("https://app.example.test/callback?state=") + kState + QStringLiteral("#state=") + kState,
              QStringLiteral("https://app.example.test/callback?state=") + kState + QStringLiteral("&state=") +
                  kState}) {
            QVERIFY2(!authorization.isCallback(QUrl(url)), qPrintable(url));
        }
        QVERIFY(!authorization.allowsNavigation(QUrl(QStringLiteral("https://app.example.test/callback#state=wrong"))));
        authorization.complete(callback);
        // The browser navigation callback must return before observers can
        // destroy its browser through activeChanged/finished.
        QCOMPARE(finished.size(), 0);
        QVERIFY(authorization.active());
        QVERIFY(!authorization.isCallback(callback));
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished[0][0].toString(), callback.toString(QUrl::FullyEncoded));
        QVERIFY(finished[0][1].toString().isEmpty());
        QVERIFY(!authorization.active());
        authorization.complete(callback);
        authorization.cancel(ActivityAuthorization::CancelReason::UserCancelled);
        QCOMPARE(finished.size(), 1);
    }

    void cancellationInvalidatesDeferredCompletionBeforeAnotherRequestBegins() {
        ActivityAuthorization authorization(nullptr);
        QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
        const QUrl callback(QStringLiteral("https://app.example.test/callback#state=") + kState +
                            QStringLiteral("&code=private-response"));
        QVERIFY(authorization.begin(descriptor()));
        authorization.complete(callback);
        authorization.complete(callback);
        QCOMPARE(finished.size(), 0);
        authorization.cancel(ActivityAuthorization::CancelReason::UserCancelled);
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished[0][0].toString().isEmpty());
        QCOMPARE(finished[0][1].toString(), QStringLiteral("authorization_cancelled"));
        QVERIFY(authorization.begin(descriptor()));
        QCoreApplication::processEvents();
        QVERIFY(authorization.active());
        QCOMPARE(finished.size(), 1);
        authorization.complete(callback);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(finished[1][0].toString(), callback.toString(QUrl::FullyEncoded));
    }

    void completionParametersWaitForAnOutcomeWhileAllowingIntermediateCallbacks() {
        for (const auto& outcome :
             {QStringLiteral("access_token=opaque-response"), QStringLiteral("error=access_denied")}) {
            ActivityAuthorization authorization(nullptr);
            QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
            auto request = descriptor();
            request.insert(QStringLiteral("completionParameters"),
                           QJsonArray{QStringLiteral("access_token"), QStringLiteral("error")});
            QVERIFY(authorization.begin(request));
            for (const auto& callback : {QUrl(QStringLiteral("https://app.example.test/callback?state=") + kState),
                                         QUrl(QStringLiteral("https://app.example.test/callback#state=") + kState),
                                         QUrl(QStringLiteral("https://app.example.test/callback?state=") + kState +
                                              QStringLiteral("#payload=opaque-intermediate-response"))}) {
                QVERIFY(authorization.allowsNavigation(callback));
                QVERIFY(!authorization.isCallback(callback));
                authorization.complete(callback);
                QCoreApplication::processEvents();
                QVERIFY(authorization.active());
                QCOMPARE(finished.size(), 0);
            }
            const QUrl wrongState(QStringLiteral("https://app.example.test/callback#state=wrong&") + outcome);
            QVERIFY(!authorization.allowsNavigation(wrongState));
            QVERIFY(!authorization.isCallback(wrongState));
            const QUrl callback(QStringLiteral("https://app.example.test/callback?state=") + kState + QLatin1Char('#') +
                                outcome);
            QVERIFY(authorization.allowsNavigation(callback));
            QVERIFY(authorization.isCallback(callback));
            authorization.complete(callback);
            QTRY_COMPARE(finished.size(), 1);
            QCOMPARE(finished[0][0].toString(), callback.toString(QUrl::FullyEncoded));
            QVERIFY(!authorization.active());
            QVERIFY(authorization.begin(descriptor()));
            QVERIFY(
                authorization.isCallback(QUrl(QStringLiteral("https://app.example.test/callback#state=") + kState)));
        }
    }

    void completionParametersAreOptionalAndBounded() {
        QJsonArray tooMany;
        for (int index = 0; index < 17; ++index) tooMany.append(QStringLiteral("field%1").arg(index));
        const QJsonArray invalidParameters{
            QStringLiteral("access_token"),
            1,
            QJsonValue::Null,
            QJsonArray{},
            QJsonArray{1},
            QJsonArray{QString{}},
            QJsonArray{QStringLiteral("invalid field")},
            QJsonArray{QStringLiteral("error"), QStringLiteral("error")},
            QJsonArray{QString(129, QLatin1Char('a'))},
            tooMany,
        };
        for (const auto& parameters : invalidParameters) {
            ActivityAuthorization authorization(nullptr);
            auto request = descriptor();
            request.insert(QStringLiteral("completionParameters"), parameters);
            QVERIFY(!authorization.begin(request));
            QVERIFY(!authorization.active());
        }
    }

    void callbackDiagnosticsContainOnlyFixedFlagsAndBoundedCounts() {
        ActivityAuthorization authorization(nullptr);
        auto request = descriptor();
        request.insert(QStringLiteral("redirectUri"),
                       QStringLiteral("https://app.example.test/callback?flow=private-required-flow"));
        request.insert(QStringLiteral("completionParameters"),
                       QJsonArray{QStringLiteral("access_token"), QStringLiteral("error")});
        QVERIFY(authorization.begin(request));
        const QUrl callback(
            QStringLiteral("https://private-host.example.test/callback?state=") + kState +
            QStringLiteral("&state=private-second-state&state=private-third-state&access_token=private-query-token"
                           "&error=private-query-error&code=private-query-code&payload=private-query-payload"
                           "&silent_token=private-query-silent&uuid=private-query-uuid"
                           "&private-query-key=private-query-value#state=private-fragment-state"
                           "&access_token=private-fragment-token&access_token=private-second-token"
                           "&access_token=private-third-token&error=private-fragment-error&code=private-fragment-code"
                           "&payload=private-fragment-payload&silent_token=private-fragment-silent"
                           "&uuid=private-fragment-uuid&private-fragment-key=private-fragment-value"));
        const auto output = callbackLog(authorization, callback);
        const auto marker = QStringLiteral("[activity authorization] callback_shape ");
        QCOMPARE(output.count(marker), 1);
        const auto json = output.mid(output.indexOf(marker) + marker.size()).trimmed();
        const auto shape = QJsonDocument::fromJson(json.toUtf8());
        QVERIFY(shape.isObject());
        const QJsonObject expected{
            {QStringLiteral("address_match"), false},           {QStringLiteral("state_match"), false},
            {QStringLiteral("fixed_parameters_match"), false},  {QStringLiteral("completion_filter_configured"), true},
            {QStringLiteral("completion_present"), true},       {QStringLiteral("query_state_count"), 2},
            {QStringLiteral("fragment_state_count"), 1},        {QStringLiteral("query_access_token_count"), 1},
            {QStringLiteral("fragment_access_token_count"), 2}, {QStringLiteral("query_error_count"), 1},
            {QStringLiteral("fragment_error_count"), 1},        {QStringLiteral("query_code_count"), 1},
            {QStringLiteral("fragment_code_count"), 1},         {QStringLiteral("query_payload_count"), 1},
            {QStringLiteral("fragment_payload_count"), 1},      {QStringLiteral("query_silent_token_count"), 1},
            {QStringLiteral("fragment_silent_token_count"), 1}, {QStringLiteral("query_uuid_count"), 1},
            {QStringLiteral("fragment_uuid_count"), 1},
        };
        QCOMPARE(shape.object(), expected);
        QVERIFY(!output.contains(callback.toString(QUrl::FullyEncoded)));
        QVERIFY(!output.contains(QStringLiteral("private-host")));
        QVERIFY(!output.contains(QStringLiteral("private-required-flow")));
        QVERIFY(!output.contains(QStringLiteral("private-query-key")));
        QVERIFY(!output.contains(QStringLiteral("private-fragment-key")));
        auto items = QUrlQuery(callback).queryItems(QUrl::FullyDecoded);
        items.append(QUrlQuery(callback.fragment(QUrl::FullyEncoded)).queryItems(QUrl::FullyDecoded));
        for (const auto& item : items)
            QVERIFY2(!output.contains(item.second), "Callback diagnostic leaked a private parameter value");
    }

    void callbackDiagnosticsRequireAnOpenSecureCallbackCandidate() {
        ActivityAuthorization authorization(nullptr);
        const QUrl callback(QStringLiteral("https://app.example.test/callback#state=") + kState);
        QVERIFY(callbackLog(authorization, callback).isEmpty());
        QVERIFY(authorization.begin(descriptor()));
        for (const auto& value : {QStringLiteral("https://app.example.test/other#state=") + kState,
                                  QStringLiteral("http://app.example.test/callback#state=") + kState,
                                  QStringLiteral("https://user@app.example.test/callback#state=") + kState})
            QVERIFY(callbackLog(authorization, QUrl(value)).isEmpty());
        auto output = callbackLog(authorization, callback);
        const auto marker = QStringLiteral("[activity authorization] callback_shape ");
        const auto shape =
            QJsonDocument::fromJson(output.mid(output.indexOf(marker) + marker.size()).toUtf8()).object();
        QCOMPARE(shape.value(QStringLiteral("address_match")), QJsonValue(true));
        QCOMPARE(shape.value(QStringLiteral("state_match")), QJsonValue(true));
        QCOMPARE(shape.value(QStringLiteral("fixed_parameters_match")), QJsonValue(true));
        QCOMPARE(shape.value(QStringLiteral("completion_filter_configured")), QJsonValue(false));
        QCOMPARE(shape.value(QStringLiteral("completion_present")), QJsonValue(false));
        QCOMPARE(shape.value(QStringLiteral("fragment_access_token_count")), QJsonValue(0));
        authorization.complete(callback);
        QVERIFY(callbackLog(authorization, callback).isEmpty());
    }

    void originsAreExplicitAndBounded() {
        ActivityAuthorization authorization(nullptr);
        QVERIFY(authorization.begin(descriptor()));
        QVERIFY(authorization.allowsNavigation(QUrl(QStringLiteral("https://login.example.test/account"))));
        QVERIFY(authorization.allowsNavigation(QUrl(QStringLiteral("https://identity.example.test/login"))));
        QVERIFY(!authorization.allowsNavigation(QUrl(QStringLiteral("https://undeclared.example.test/login"))));
        QVERIFY(!authorization.allowsNavigation(QUrl(QStringLiteral("http://identity.example.test/login"))));
        QVERIFY(!authorization.allowsNavigation(QUrl(QStringLiteral("file:///private.txt"))));
        QVERIFY(!authorization.begin(descriptor()));
        authorization.cancel(ActivityAuthorization::CancelReason::UserCancelled);
        auto request = descriptor();
        request.insert(QStringLiteral("allowedOrigins"),
                       QJsonArray{QStringLiteral("https://identity.example.test/path")});
        QVERIFY(!authorization.begin(request));
        QJsonArray origins;
        for (int index = 0; index < 17; ++index)
            origins.append(QStringLiteral("https://identity%1.example.test").arg(index));
        request.insert(QStringLiteral("allowedOrigins"), origins);
        QVERIFY(!authorization.begin(request));
        request = descriptor();
        request.insert(QStringLiteral("url"), QStringLiteral("https://user@login.example.test/authorize"));
        QVERIFY(!authorization.begin(request));
    }

    void fixedRedirectParametersAndQueryStateArePreserved() {
        ActivityAuthorization authorization(nullptr);
        auto request = descriptor();
        request.insert(QStringLiteral("redirectUri"), QStringLiteral("https://app.example.test/callback?flow=login"));
        QVERIFY(authorization.begin(request));
        QVERIFY(authorization.isCallback(
            QUrl(QStringLiteral("https://app.example.test/callback?flow=login&code=opaque&state=") + kState)));
        QVERIFY(!authorization.isCallback(
            QUrl(QStringLiteral("https://app.example.test/callback?flow=other&state=") + kState)));
    }

    void cancellationAndTimeoutSettleOnlyOnceAndClearTheDescriptor() {
        ActivityAuthorization authorization(nullptr);
        QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
        QVERIFY(authorization.begin(descriptor()));
        authorization.cancel(ActivityAuthorization::CancelReason::UserCancelled);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished[0][1].toString(), QStringLiteral("authorization_cancelled"));
        QVERIFY(authorization.startUrl().isEmpty());
        QVERIFY(authorization.begin(descriptor()));
        auto* timer = authorization.findChild<QTimer*>();
        QVERIFY(timer);
        QCOMPARE(timer->interval(), 15 * 60 * 1000);
        QVERIFY(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection));
        QCOMPARE(finished.size(), 2);
        QCOMPARE(finished[1][1].toString(), QStringLiteral("authorization_timeout"));
        QVERIFY(!authorization.active());
    }

    void cancellationReasonsAreFixedAndSettleTheRequestOnlyOnce() {
        using Reason = ActivityAuthorization::CancelReason;
        for (const auto& [reason, expected] : {std::pair{Reason::UserCancelled, "authorization_cancelled"},
                                               std::pair{Reason::WindowClosed, "authorization_window_closed"},
                                               std::pair{Reason::OwnerHidden, "authorization_owner_hidden"},
                                               std::pair{Reason::OwnerUnavailable, "authorization_owner_unavailable"},
                                               std::pair{Reason::ViewChanged, "authorization_view_changed"},
                                               std::pair{Reason::BridgeChanged, "authorization_bridge_changed"},
                                               std::pair{Reason::NavigationChanged, "authorization_navigation_changed"},
                                               std::pair{Reason::HostHidden, "authorization_host_hidden"},
                                               std::pair{Reason::HostDestroyed, "authorization_host_destroyed"},
                                               std::pair{Reason::Shutdown, "authorization_shutdown"}}) {
            ActivityAuthorization authorization(nullptr);
            QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
            QVERIFY(authorization.begin(descriptor()));
            authorization.cancel(reason);
            QCOMPARE(finished.size(), 1);
            QVERIFY(finished[0][0].toString().isEmpty());
            QCOMPARE(finished[0][1].toString(), QString::fromLatin1(expected));
            QVERIFY(authorization.startUrl().isEmpty());
            authorization.cancel(Reason::Shutdown);
            QCOMPARE(finished.size(), 1);
        }
    }
};

int runActivityAuthorizationTests(int argc, char** argv) {
    ActivityAuthorizationTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_activity_authorization.moc"
