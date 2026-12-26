#include "calls/OverlayParticipants.h"
#include "calls/Participants.h"

#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>

namespace {
    void appendParticipant(QStandardItemModel& model, const QString& name, bool speaking) {
        const int row = model.rowCount();
        model.insertRow(row);
        const QModelIndex index = model.index(row, 0);
        model.setData(index, name, Qt::DisplayRole);
        model.setData(index, speaking, Participants::SpeakingRole);
    }
} // namespace

class TestOverlayParticipants : public QObject {
    Q_OBJECT

private slots:
    void speakingChangesWakeAnEmptyFilteredProjection() {
        QStandardItemModel source(0, 1);
        appendParticipant(source, QStringLiteral("Alice"), false);

        OverlayParticipants participants;
        participants.setSourceModel(&source);
        participants.setOnlySpeaking(true);
        QAbstractItemModelTester tester(&participants, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy countChanged(&participants, &OverlayParticipants::countChanged);

        QCOMPARE(participants.count(), 0);
        source.setData(source.index(0, 0), true, Participants::SpeakingRole);
        QCOMPARE(participants.count(), 1);
        QVERIFY(countChanged.count() > 0);

        const int insertNotifications = countChanged.count();
        source.setData(source.index(0, 0), false, Participants::SpeakingRole);
        QCOMPARE(participants.count(), 0);
        QVERIFY(countChanged.count() > insertNotifications);
    }

    void filterTogglesRosterRemovalAndSourceReplacementUpdateCount() {
        QStandardItemModel source(0, 1);
        appendParticipant(source, QStringLiteral("Alice"), true);
        appendParticipant(source, QStringLiteral("Bob"), false);
        appendParticipant(source, QStringLiteral("Charlie"), true);

        OverlayParticipants participants;
        participants.setSourceModel(&source);
        QAbstractItemModelTester tester(&participants, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy countChanged(&participants, &OverlayParticipants::countChanged);
        QSignalSpy onlySpeakingChanged(&participants, &OverlayParticipants::onlySpeakingChanged);

        QCOMPARE(participants.count(), 3);
        participants.setOnlySpeaking(true);
        QCOMPARE(participants.count(), 2);
        QCOMPARE(participants.index(0, 0).data().toString(), QStringLiteral("Alice"));
        QCOMPARE(participants.index(1, 0).data().toString(), QStringLiteral("Charlie"));
        QVERIFY(countChanged.count() > 0);
        QCOMPARE(onlySpeakingChanged.count(), 1);

        const int notificationsAfterEnable = countChanged.count();
        participants.setOnlySpeaking(true);
        QCOMPARE(onlySpeakingChanged.count(), 1);
        QCOMPARE(countChanged.count(), notificationsAfterEnable);

        participants.setOnlySpeaking(false);
        QCOMPARE(participants.count(), 3);
        QCOMPARE(onlySpeakingChanged.count(), 2);
        source.removeRow(1);
        QCOMPARE(participants.count(), 2);

        QStandardItemModel replacement(0, 1);
        appendParticipant(replacement, QStringLiteral("Dana"), false);
        const int notificationsBeforeReplacement = countChanged.count();
        participants.setSourceModel(&replacement);
        QCOMPARE(participants.count(), 1);
        QVERIFY(countChanged.count() > notificationsBeforeReplacement);

        participants.setOnlySpeaking(true);
        QCOMPARE(participants.count(), 0);
    }
};

QTEST_GUILESS_MAIN(TestOverlayParticipants)
#include "test_overlay_participants.moc"
