#include "app/InviteUrlEvents.h"
#include "driscord/client_build_config.hpp"

#include <QCoreApplication>
#include <QFileOpenEvent>
#include <QSignalSpy>
#include <QTest>
#include <QUrl>

class TestInviteUrlEvents final : public QObject {
    Q_OBJECT
private slots:
    void systemUrlsReachAnAlreadyRunningClient() {
        InviteUrlEvents events(*QCoreApplication::instance());
        QSignalSpy received(&events, &InviteUrlEvents::inviteReceived);
        const QUrl url(QStringLiteral("%1://invite?code=Ab12Cd34&api=https%3A%2F%2Fapi.driscord.test")
                           .arg(QString::fromLatin1(driscord::kInviteScheme)));
        QFileOpenEvent first(url);
        QVERIFY(QCoreApplication::sendEvent(QCoreApplication::instance(), &first));
        QTRY_COMPARE(received.size(), 1);
        QCOMPARE(received.first().first().toString(), url.toString(QUrl::FullyEncoded));
        QFileOpenEvent second(url);
        QVERIFY(QCoreApplication::sendEvent(QCoreApplication::instance(), &second));
        QTRY_COMPARE(received.size(), 2);
    }

    void aStartupUrlWaitsUntilMainHasConnectedItsListener() {
        InviteUrlEvents events(*QCoreApplication::instance());
        const QUrl url(QStringLiteral("%1://invite?code=Ab12Cd34&api=https%3A%2F%2Fapi.driscord.test")
                           .arg(QString::fromLatin1(driscord::kInviteScheme)));
        QFileOpenEvent startup(url);
        QVERIFY(QCoreApplication::sendEvent(QCoreApplication::instance(), &startup));
        QSignalSpy received(&events, &InviteUrlEvents::inviteReceived);
        QTRY_COMPARE(received.size(), 1);
        QCOMPARE(received.first().first().toString(), url.toString(QUrl::FullyEncoded));
    }

    void unrelatedFilesAndUrlsAreNotConsumed() {
        InviteUrlEvents events(*QCoreApplication::instance());
        QSignalSpy received(&events, &InviteUrlEvents::inviteReceived);
        QFileOpenEvent file(QStringLiteral("/tmp/example.txt"));
        QCoreApplication::sendEvent(QCoreApplication::instance(), &file);
        QFileOpenEvent url(QUrl(QStringLiteral("https://api.driscord.test")));
        QCoreApplication::sendEvent(QCoreApplication::instance(), &url);
        QCOMPARE(received.size(), 0);
    }
};

int runInviteUrlEventsTests(int argc, char** argv) {
    TestInviteUrlEvents test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_invite_url_events.moc"
