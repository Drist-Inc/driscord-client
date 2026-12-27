#include "activities/authorization/ActivityAuthorization.h"
#include "activities/authorization/BrowserSessionAuthorization.h"
#include "support/test_suites.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <utility>

namespace {
    QJsonObject descriptor() {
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
             QJsonObject{
                 {QStringLiteral("url"), QStringLiteral("https://auth.example.test/")},
                 {QStringLiteral("domains"),
                  QJsonArray{QStringLiteral(".example.test"), QStringLiteral("auth.example.test")}},
                 {QStringLiteral("names"), QJsonArray{QStringLiteral("session_key"), QStringLiteral("optional_key")}},
                 {QStringLiteral("requiredNames"), QJsonArray{QStringLiteral("session_key")}},
                 {QStringLiteral("path"), QStringLiteral("/")},
                 {QStringLiteral("requireSecure"), true}}}};
    }
    QJsonObject cookie(const QString& name = QStringLiteral("session_key"),
                       const QString& domain = QStringLiteral(".example.test")) {
        return {{QStringLiteral("name"), name},
                {QStringLiteral("value"), QStringLiteral("private-cookie-value")},
                {QStringLiteral("domain"), domain},
                {QStringLiteral("path"), QStringLiteral("/")},
                {QStringLiteral("expires"), -1},
                {QStringLiteral("secure"), true},
                {QStringLiteral("httpOnly"), true}};
    }
} // namespace

class BrowserSessionAuthorizationTest final : public QObject {
    Q_OBJECT
private slots:
    void trustedPolicyControlsEmbeddedNavigationAndPrivateCookieSelection() {
        ActivityAuthorization authorization(nullptr);
        QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
        QVERIFY(authorization.begin(descriptor()));
        QVERIFY(!authorization.externalBrowser());
        QVERIFY(authorization.allowsNavigation(authorization.startUrl()));
        QVERIFY(authorization.allowsNavigation(QUrl(QStringLiteral("https://identity.example.test/login"))));
        QVERIFY(!authorization.allowsNavigation(QUrl(QStringLiteral("https://other.example.test/login"))));
        QVERIFY(!authorization.allowsNavigation(QUrl(QStringLiteral("http://auth.example.test/login"))));
        QCOMPARE(authorization.browserSessionCookieUrl(), QUrl(QStringLiteral("https://auth.example.test/")));
        const auto generation = authorization.browserSessionGeneration();
        QVERIFY(generation != 0);
        authorization.submitBrowserSessionCookies(
            generation,
            QJsonArray{cookie(),
                       cookie(QStringLiteral("unrelated_key")),
                       cookie(QStringLiteral("session_key"), QStringLiteral(".foreign.test"))});
        QCOMPARE(finished.size(), 0);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(finished[0][0].toString().isEmpty());
        QVERIFY(finished[0][1].toString().isEmpty());
        const auto captured = authorization.takeBrowserSessionCookies();
        QCOMPARE(captured.size(), 1);
        QCOMPARE(captured.first().toObject(), cookie());
        QVERIFY(authorization.takeBrowserSessionCookies().isEmpty());
        QVERIFY(!authorization.active());
        QCOMPARE(authorization.metaObject()->indexOfMethod("submitBrowserSessionCookies(quint64,QJsonArray)"), -1);
    }

    void selectorValuesAreDataRatherThanBuiltInAccountRules() {
        auto policy = descriptor();
        policy.insert(QStringLiteral("url"), QStringLiteral("https://accounts.different.test/login"));
        policy.insert(QStringLiteral("allowedOrigins"), QJsonArray{QStringLiteral("https://accounts.different.test")});
        auto selection = policy.value(QStringLiteral("cookiePolicy")).toObject();
        selection.insert(QStringLiteral("url"), QStringLiteral("https://accounts.different.test/account"));
        selection.insert(QStringLiteral("domains"), QJsonArray{QStringLiteral("accounts.different.test")});
        selection.insert(QStringLiteral("names"), QJsonArray{QStringLiteral("ticket")});
        selection.insert(QStringLiteral("requiredNames"), QJsonArray{QStringLiteral("ticket")});
        selection.insert(QStringLiteral("path"), QStringLiteral("/account"));
        selection.insert(QStringLiteral("requireSecure"), false);
        policy.insert(QStringLiteral("cookiePolicy"), selection);
        auto candidate = cookie(QStringLiteral("ticket"), QStringLiteral("accounts.different.test"));
        candidate.insert(QStringLiteral("path"), QStringLiteral("/account"));
        candidate.insert(QStringLiteral("secure"), false);
        ActivityAuthorization authorization(nullptr);
        QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
        QVERIFY(authorization.begin(policy));
        authorization.submitBrowserSessionCookies(authorization.browserSessionGeneration(), {candidate});
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(authorization.takeBrowserSessionCookies(), QJsonArray{candidate});
    }

    void malformedOrOutOfScopePolicyIsRejected() {
        const QList<QJsonObject> changes{
            {{QStringLiteral("url"), QStringLiteral("http://auth.example.test/")}},
            {{QStringLiteral("domains"), QJsonArray{QStringLiteral(".foreign.test")}}},
            {{QStringLiteral("requiredNames"), QJsonArray{QStringLiteral("missing_key")}}},
            {{QStringLiteral("names"), QJsonArray{QStringLiteral("session_key"), QStringLiteral("session_key")}}},
            {{QStringLiteral("path"), QStringLiteral("relative")}},
            {{QStringLiteral("requireSecure"), QStringLiteral("true")}}};
        for (const auto& change : changes) {
            auto policy = descriptor();
            auto selection = policy.value(QStringLiteral("cookiePolicy")).toObject();
            for (auto item = change.begin(); item != change.end(); ++item) selection.insert(item.key(), item.value());
            policy.insert(QStringLiteral("cookiePolicy"), selection);
            ActivityAuthorization authorization(nullptr);
            QVERIFY(!authorization.begin(policy));
            QVERIFY(!authorization.active());
        }
        auto expired = descriptor();
        expired.insert(QStringLiteral("expires_at_ms"), expired.value(QStringLiteral("server_now_ms")));
        ActivityAuthorization authorization(nullptr);
        QVERIFY(!authorization.begin(expired));
    }

    void requiredCookieValidationKeepsCapturePending_data() {
        QTest::addColumn<QString>("invalid");
        for (const auto* name : {"missing",
                                 "foreign",
                                 "insecure",
                                 "duplicate",
                                 "oversized",
                                 "expired",
                                 "path",
                                 "separator",
                                 "grant-overflow"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void requiredCookieValidationKeepsCapturePending() {
        QFETCH(QString, invalid);
        QJsonArray candidates;
        auto candidate = cookie();
        if (invalid == QLatin1StringView("foreign"))
            candidate.insert(QStringLiteral("domain"), QStringLiteral(".foreign.test"));
        if (invalid == QLatin1StringView("insecure"))
            candidate.insert(QStringLiteral("secure"), false);
        if (invalid == QLatin1StringView("oversized"))
            candidate.insert(QStringLiteral("value"), QString(8193, QLatin1Char('a')));
        if (invalid == QLatin1StringView("expired"))
            candidate.insert(QStringLiteral("expires"), QDateTime::currentSecsSinceEpoch() - 1);
        if (invalid == QLatin1StringView("path"))
            candidate.insert(QStringLiteral("path"), QStringLiteral("/other"));
        if (invalid == QLatin1StringView("separator"))
            candidate.insert(QStringLiteral("value"), QStringLiteral("invalid;cookie"));
        if (invalid != QLatin1StringView("missing"))
            candidates.append(candidate);
        if (invalid == QLatin1StringView("duplicate"))
            candidates.append(candidate);
        auto policy = descriptor();
        if (invalid == QLatin1StringView("grant-overflow")) {
            auto selection = policy.value(QStringLiteral("cookiePolicy")).toObject();
            auto names = selection.value(QStringLiteral("names")).toArray();
            for (const auto& name :
                 {QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three"), QStringLiteral("four")}) {
                names.append(name);
                auto extra = cookie(name);
                extra.insert(QStringLiteral("value"), QString(8192, QLatin1Char('a')));
                candidates.append(extra);
            }
            selection.insert(QStringLiteral("names"), names);
            policy.insert(QStringLiteral("cookiePolicy"), selection);
        }
        ActivityAuthorization authorization(nullptr);
        QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
        QVERIFY(authorization.begin(policy));
        authorization.submitBrowserSessionCookies(authorization.browserSessionGeneration(), candidates);
        QCoreApplication::processEvents();
        QVERIFY(finished.isEmpty());
        QVERIFY(authorization.active());
        authorization.cancel(ActivityAuthorization::CancelReason::UserCancelled);
        QCOMPARE(finished.size(), 1);
        QVERIFY(authorization.takeBrowserSessionCookies().isEmpty());
    }

    void cancellationInvalidatesDeferredAndLateCookieCompletions() {
        ActivityAuthorization authorization(nullptr);
        QSignalSpy finished(&authorization, &ActivityAuthorization::finished);
        QVERIFY(authorization.begin(descriptor()));
        const auto previous = authorization.browserSessionGeneration();
        authorization.submitBrowserSessionCookies(previous, {cookie()});
        authorization.cancel(ActivityAuthorization::CancelReason::NavigationChanged);
        QCOMPARE(finished.size(), 1);
        QVERIFY(authorization.begin(descriptor()));
        authorization.submitBrowserSessionCookies(previous, {cookie()});
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QVERIFY(authorization.active());
        authorization.submitBrowserSessionCookies(authorization.browserSessionGeneration(), {cookie()});
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(authorization.takeBrowserSessionCookies().size(), 1);
    }

    void serverClockAndFarFutureExpiryHaveABoundedLocalBudget_data() {
        QTest::addColumn<qint64>("offset");
        QTest::addColumn<qint64>("lifetime");
        QTest::newRow("server-ahead") << qint64{5 * 60 * 1000} << qint64{60000};
        QTest::newRow("server-behind") << qint64{-5 * 60 * 1000} << qint64{60000};
        QTest::newRow("future-cap") << qint64{0} << qint64{30LL * 24 * 60 * 60 * 1000};
    }
    void serverClockAndFarFutureExpiryHaveABoundedLocalBudget() {
        QFETCH(qint64, offset);
        QFETCH(qint64, lifetime);
        auto policy = descriptor();
        const auto before = QDateTime::currentMSecsSinceEpoch();
        policy.insert(QStringLiteral("server_now_ms"), before + offset);
        policy.insert(QStringLiteral("expires_at_ms"), before + offset + lifetime);
        BrowserSessionAuthorization authorization(nullptr);
        int finished = 0;
        QString failure;
        QVERIFY(authorization.begin(policy, [&](QJsonArray, QString error) {
            ++finished;
            failure = std::move(error);
        }));
        const auto budget = std::min(lifetime, qint64{15 * 60 * 1000});
        QVERIFY(authorization.m_deadline >= before + budget);
        QVERIFY(authorization.m_deadline <= QDateTime::currentMSecsSinceEpoch() + budget);
        authorization.m_deadline = QDateTime::currentMSecsSinceEpoch();
        authorization.poll();
        QCOMPARE(finished, 1);
        QCOMPARE(failure, QStringLiteral("authorization_timeout"));
    }
};

int runActivityAuthorizationTests(int argc, char** argv);

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return test_support::runSuites(argc,
                                   argv,
                                   {{"activity", runActivityAuthorizationTests},
                                    {"browser_session", test_support::runSuite<BrowserSessionAuthorizationTest>}});
}

#include "test_browser_session_authorization.moc"
