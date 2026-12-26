#include "data/ChatFeedModel.h"
#include "data/RecordModel.h"

#include <QAbstractItemModelTester>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QTest>
#include <limits>
#include <memory>

namespace {

    QVariantMap record(int id, const QString& name, const QString& kind) {
        return QVariantMap{{"id", id}, {"name", name}, {"kind", kind}};
    }

    int roleFor(const RecordModel& model, const QByteArray& key) {
        const auto roles = model.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
            if (it.value() == key)
                return it.key();
        }
        return -1;
    }

} // namespace

class TestRecordModel : public QObject {
    Q_OBJECT

private slots:
    void feedMergesStableIdentitiesAndFollowsSources() {
        RecordModel conversations({"id", "displayName", "savedMessages", "groupId", "lastMessageId"});
        RecordModel servers({"id", "name"});
        conversations.setRecords(
            {QVariantMap{{"id", 1}, {"displayName", "Saved"}, {"savedMessages", true}},
             QVariantMap{{"id", 2}, {"displayName", "Alice"}, {"lastMessageId", 30}},
             QVariantMap{{"id", -3}, {"groupId", 3}, {"displayName", "Group"}, {"lastMessageId", 10}}});
        servers.setRecords({QVariantMap{{"id", 2}, {"name", "Team"}}});
        ChatFeedModel feed;
        QAbstractItemModelTester tester(&feed, QAbstractItemModelTester::FailureReportingMode::QtTest);
        feed.setConversations(&conversations);
        feed.setServers(&servers);
        feed.setServerPreviews({{"2", QVariantMap{{"lastMessageId", 20}, {"preview", "Hello"}}}});
        feed.setUnreadServers({{"2", true}});
        QTRY_COMPARE(feed.count(), 4);
        QTRY_COMPARE(feed.get(2).value("id").toString(), QStringLiteral("server:2"));
        QCOMPARE(feed.get(0).value("id").toString(), QStringLiteral("chat:1"));
        QCOMPARE(feed.get(1).value("id").toString(), QStringLiteral("chat:2"));
        QCOMPARE(feed.get(3).value("groupId").toInt(), 3);
        QVERIFY(feed.get(2).value("unread").toBool());
        QPersistentModelIndex held(feed.index(2, 0));
        QSignalSpy resets(&feed, &QAbstractItemModel::modelReset);
        feed.setServerPreviews({{"2", QVariantMap{{"lastMessageId", 40}, {"preview", "New"}}}});
        QTRY_COMPARE(feed.get(1).value("id").toString(), QStringLiteral("server:2"));
        QCOMPARE(held.row(), 1);
        QCOMPARE(resets.count(), 0);
        feed.setSearch(" ALI ");
        QCOMPARE(feed.count(), 1);
        QCOMPARE(feed.get(0).value("id").toString(), QStringLiteral("chat:2"));
        feed.setSearch("");
        servers.setRecords({});
        QTRY_COMPARE(feed.count(), 3);
        auto replacement = std::make_unique<RecordModel>(QList<QByteArray>{"id", "name"});
        replacement->setRecords({QVariantMap{{"id", 7}, {"name", "Temporary"}}});
        feed.setServers(replacement.get());
        QCOMPARE(feed.count(), 4);
        replacement.reset();
        QTRY_COMPARE(feed.count(), 3);
    }

    void initialSetRecordsInsertsEveryRow() {
        RecordModel model({"id", "name", "kind"});
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);

        QVERIFY(model.setRecords({record(1, "Team", "text"), record(2, "Lounge", "voice")}));
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(model.count(), 2);
        QCOMPARE(resetSpy.size(), 0);
        QCOMPARE(model.get(0).value("name").toString(), QStringLiteral("Team"));
        QCOMPARE(model.indexOfId(2), 1);
        QCOMPARE(model.indexOfId(99), -1);
    }

    void unchangedRecordsLeaveTheModelAlone() {
        RecordModel model({"id", "name"});
        model.setRecords({record(1, "Team", "")});
        QSignalSpy dataSpy(&model, &QAbstractItemModel::dataChanged);
        QSignalSpy rowsSpy(&model, &QAbstractItemModel::rowsInserted);

        QVERIFY(!model.setRecords({record(1, "Team", "")}));
        QCOMPARE(dataSpy.size(), 0);
        QCOMPARE(rowsSpy.size(), 0);
    }

    void insertAndRemoveNeverReset() {
        RecordModel model({"id", "name"});
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRecords({record(1, "A", ""), record(2, "B", ""), record(3, "C", "")});

        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
        QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removeSpy(&model, &QAbstractItemModel::rowsRemoved);

        QVERIFY(model.setRecords({record(1, "A", ""), record(3, "C", ""), record(4, "D", "")}));
        QCOMPARE(resetSpy.size(), 0);
        QCOMPARE(removeSpy.size(), 1);
        QCOMPARE(insertSpy.size(), 1);
        QCOMPARE(model.rowCount(), 3);
        QCOMPARE(model.get(0).value("id").toInt(), 1);
        QCOMPARE(model.get(1).value("id").toInt(), 3);
        QCOMPARE(model.get(2).value("id").toInt(), 4);
    }

    void reorderMovesRowsInsteadOfResetting() {
        RecordModel model({"id", "name"});
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRecords({record(1, "A", ""), record(2, "B", ""), record(3, "C", "")});

        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
        QSignalSpy moveSpy(&model, &QAbstractItemModel::rowsMoved);
        QSignalSpy removeSpy(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);

        QVERIFY(model.setRecords({record(3, "C", ""), record(1, "A", ""), record(2, "B", "")}));
        QCOMPARE(resetSpy.size(), 0);
        QCOMPARE(removeSpy.size(), 0);
        QCOMPARE(insertSpy.size(), 0);
        QVERIFY(moveSpy.size() >= 1);
        QCOMPARE(model.get(0).value("id").toInt(), 3);
        QCOMPARE(model.get(1).value("id").toInt(), 1);
        QCOMPARE(model.get(2).value("id").toInt(), 2);
    }

    void renameEmitsDataChangedForTheChangedRoleOnlyAndKeepsThePersistentIndex() {
        RecordModel model({"id", "name", "kind"});
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRecords({record(1, "Team", "text"), record(2, "Lounge", "voice")});

        const QPersistentModelIndex persistent = model.index(1, 0);
        QSignalSpy dataSpy(&model, &QAbstractItemModel::dataChanged);
        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);

        QVERIFY(model.setRecords({record(1, "Team", "text"), record(2, "General", "voice")}));
        QCOMPARE(resetSpy.size(), 0);
        QCOMPARE(dataSpy.size(), 1);
        const auto roles = dataSpy.at(0).at(2).value<QList<int>>();
        QCOMPARE(roles.size(), 1);
        QCOMPARE(roles.first(), roleFor(model, "name"));

        QVERIFY(persistent.isValid());
        QCOMPARE(persistent.row(), 1);
        QCOMPARE(model.data(persistent, roleFor(model, "name")).toString(), QStringLiteral("General"));
    }

    void movingOneMemberToTheEndUsesOneMoveAndKeepsItsPersistentIndex() {
        RecordModel model({"id", "name", "kind"});
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QVariantList records;
        for (int id = 0; id < 128; ++id) records.append(record(id, QString::number(id), QStringLiteral("online")));
        model.setRecords(records);
        const QPersistentModelIndex first = model.index(0, 0);
        QSignalSpy moves(&model, &QAbstractItemModel::rowsMoved);
        QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        auto offline = records.takeFirst().toMap();
        offline["kind"] = QStringLiteral("offline");
        records.append(offline);
        QVERIFY(model.setRecords(records));
        QCOMPARE(moves.count(), 1);
        QCOMPARE(resets.count(), 0);
        QCOMPARE(removed.count(), 0);
        QVERIFY(first.isValid());
        QCOMPARE(first.row(), 127);
        QCOMPARE(model.data(first, roleFor(model, "kind")).toString(), QStringLiteral("offline"));
    }

    void stringAndMixedIntegerIdsKeepTheirExistingIdentity() {
        RecordModel model({"id", "name"});
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRecords({QVariantMap{{"id", QStringLiteral("a")}}, QVariantMap{{"id", QStringLiteral("b")}}});
        QVERIFY(model.setRecords({QVariantMap{{"id", QStringLiteral("b")}}, QVariantMap{{"id", QStringLiteral("c")}}}));
        QCOMPARE(model.indexOfId(QStringLiteral("b")), 0);
        QCOMPARE(model.indexOfId(QStringLiteral("a")), -1);
        model.setRecords({QVariantMap{{"id", 1}}, QVariantMap{{"id", QStringLiteral("peer")}}});
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        QVERIFY(model.setRecords({QVariantMap{{"id", QStringLiteral("peer")}}, QVariantMap{{"id", qint64{1}}}}));
        QCOMPARE(removed.count(), 0);
        QCOMPARE(inserted.count(), 0);
        QCOMPARE(model.indexOfId(1), 1);
    }

    void unsignedIdsKeepQtVariantIdentityAndPersistentIndices() {
        RecordModel model({"id", "name"});
        model.setRecords({QVariantMap{{"id", int{-1}}, {"name", QStringLiteral("Before")}}});
        const QPersistentModelIndex held = model.index(0, 0);
        QSignalSpy removed(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        const QVariant unsignedId = std::numeric_limits<uint>::max();
        QVERIFY(QVariant(int{-1}) == unsignedId);
        QVERIFY(model.setRecords({QVariantMap{{"id", unsignedId}, {"name", QStringLiteral("After")}}}));
        QCOMPARE(removed.count(), 0);
        QCOMPARE(inserted.count(), 0);
        QCOMPARE(reset.count(), 0);
        QVERIFY(held.isValid());
        QCOMPARE(held.row(), 0);
        QCOMPARE(model.data(held, roleFor(model, "name")).toString(), QStringLiteral("After"));
    }

    void getAndIndexOfIdMatchQmlFacingBehaviour() {
        RecordModel model({"id", "name"});
        model.setRecords({record(5, "Five", ""), record(7, "Seven", "")});

        QCOMPARE(model.indexOfId(5), 0);
        QCOMPARE(model.indexOfId(7), 1);
        QCOMPARE(model.indexOfId(6), -1);
        QVERIFY(model.get(-1).isEmpty());
        QVERIFY(model.get(5).isEmpty());
        QCOMPARE(model.get(1).value("name").toString(), QStringLiteral("Seven"));
    }

    void reentrantClearReplacementAndMovementStayConsistentUnderModelTester() {
        // 1) Synchronous clear during multi-row insertion drains cleanly to empty.
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            bool cleared = false;
            QObject::connect(
                &model,
                &QAbstractItemModel::rowsInserted,
                &model,
                [&] {
                    if (!std::exchange(cleared, true))
                        model.setRecords({});
                },
                Qt::DirectConnection);
            model.setRecords({record(1, "A", ""), record(2, "B", ""), record(3, "C", "")});
            QVERIFY(cleared);
            QCOMPARE(model.rowCount(), 0);
        }

        // 2) Multiple nested reentrant replacements retain the latest requested projection.
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            bool replaced = false;
            QObject::connect(
                &model,
                &QAbstractItemModel::rowsInserted,
                &model,
                [&] {
                    if (!std::exchange(replaced, true)) {
                        model.setRecords({record(10, "Intermediate", "")});
                        model.setRecords({record(20, "FinalA", ""), record(21, "FinalB", "")});
                    }
                },
                Qt::DirectConnection);
            model.setRecords({record(1, "A", ""), record(2, "B", ""), record(3, "C", "")});
            QVERIFY(replaced);
            QCOMPARE(model.rowCount(), 2);
            QCOMPARE(model.get(0).value("id").toInt(), 20);
            QCOMPARE(model.get(1).value("id").toInt(), 21);
        }

        // 3) Reentrant movement during rowsMoved settles cleanly and keeps persistent indexes valid.
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            model.setRecords({record(1, "A", ""), record(2, "B", ""), record(3, "C", "")});
            const QPersistentModelIndex kept(model.index(1, 0));
            bool movedAgain = false;
            QObject::connect(
                &model,
                &QAbstractItemModel::rowsMoved,
                &model,
                [&] {
                    if (!std::exchange(movedAgain, true))
                        model.setRecords({record(2, "B2", ""), record(3, "C", ""), record(1, "A", "")});
                },
                Qt::DirectConnection);
            model.setRecords({record(3, "C", ""), record(1, "A", ""), record(2, "B", "")});
            QVERIFY(movedAgain);
            QCOMPARE(model.rowCount(), 3);
            QCOMPARE(model.get(0).value("id").toInt(), 2);
            QCOMPARE(model.get(1).value("id").toInt(), 3);
            QCOMPARE(model.get(2).value("id").toInt(), 1);
            QVERIFY(kept.isValid());
            QCOMPARE(kept.row(), 0);
            QCOMPARE(model.data(kept, roleFor(model, "name")).toString(), QStringLiteral("B2"));
        }
    }

    void reentrantUpdatesAndDestructionDuringRemovalAndDataChangedAreSafe() {
        // 1) Reentrant setRecords during rowsRemoved settles to the latest projection under ModelTester.
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            model.setRecords({record(1, "A", ""), record(2, "B", ""), record(3, "C", "")});
            const QPersistentModelIndex kept(model.index(0, 0));
            bool replaced = false;
            QObject::connect(
                &model,
                &QAbstractItemModel::rowsRemoved,
                &model,
                [&] {
                    if (!std::exchange(replaced, true))
                        model.setRecords({record(1, "A-updated", ""), record(4, "D", "")});
                },
                Qt::DirectConnection);
            model.setRecords({record(1, "A", "")});
            QVERIFY(replaced);
            QCOMPARE(model.rowCount(), 2);
            QCOMPARE(model.get(0).value("id").toInt(), 1);
            QCOMPARE(model.get(0).value("name").toString(), QStringLiteral("A-updated"));
            QCOMPARE(model.get(1).value("id").toInt(), 4);
            QVERIFY(kept.isValid());
            QCOMPARE(kept.row(), 0);
        }

        // 2) Reentrant setRecords during dataChanged settles cleanly under ModelTester.
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            model.setRecords({record(1, "A", ""), record(2, "B", "")});
            const QPersistentModelIndex second(model.index(1, 0));
            bool replaced = false;
            QObject::connect(
                &model,
                &QAbstractItemModel::dataChanged,
                &model,
                [&] {
                    if (!std::exchange(replaced, true))
                        model.setRecords({record(2, "B-final", ""), record(3, "C-final", "")});
                },
                Qt::DirectConnection);
            model.setRecords({record(1, "A-mid", ""), record(2, "B-mid", "")});
            QVERIFY(replaced);
            QCOMPARE(model.rowCount(), 2);
            QCOMPARE(model.get(0).value("id").toInt(), 2);
            QCOMPARE(model.get(0).value("name").toString(), QStringLiteral("B-final"));
            QCOMPARE(model.get(1).value("id").toInt(), 3);
            QVERIFY(second.isValid());
            QCOMPARE(second.row(), 0);
        }

        // 3) Reentrant destruction during rowsRemoved, rowsInserted, and dataChanged unwinds cleanly.
        {
            auto model = std::make_unique<RecordModel>(QList<QByteArray>{"id", "name", "kind"});
            model->setRecords({record(1, "A", ""), record(2, "B", "")});
            bool destroyed = false;
            QObject::connect(
                model.get(),
                &QAbstractItemModel::rowsRemoved,
                model.get(),
                [&] {
                    destroyed = true;
                    model.reset();
                },
                Qt::DirectConnection);
            model->setRecords({});
            QVERIFY(destroyed);
            QVERIFY(!model);
        }
        {
            auto model = std::make_unique<RecordModel>(QList<QByteArray>{"id", "name", "kind"});
            bool destroyed = false;
            QObject::connect(
                model.get(),
                &QAbstractItemModel::rowsInserted,
                model.get(),
                [&] {
                    destroyed = true;
                    model.reset();
                },
                Qt::DirectConnection);
            model->setRecords({record(1, "A", ""), record(2, "B", "")});
            QVERIFY(destroyed);
            QVERIFY(!model);
        }
        {
            auto model = std::make_unique<RecordModel>(QList<QByteArray>{"id", "name", "kind"});
            model->setRecords({record(1, "A", ""), record(2, "B", "")});
            bool destroyed = false;
            QObject::connect(
                model.get(),
                &QAbstractItemModel::dataChanged,
                model.get(),
                [&] {
                    destroyed = true;
                    model.reset();
                },
                Qt::DirectConnection);
            model->setRecords({record(1, "A2", ""), record(2, "B2", "")});
            QVERIFY(destroyed);
            QVERIFY(!model);
        }
    }

    void updateRowAndUpdateFieldEmitTargetedDataChangedAndPreservePersistentIndexes() {
        RecordModel model({"id", "name", "kind"});
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRecords({record(1, "A", "text"), record(2, "B", "voice"), record(3, "C", "text")});

        const QPersistentModelIndex second(model.index(1, 0));
        QSignalSpy dataSpy(&model, &QAbstractItemModel::dataChanged);
        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
        QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removeSpy(&model, &QAbstractItemModel::rowsRemoved);

        QVERIFY(!model.updateRow(99, record(99, "Missing", "text")));
        QVERIFY(!model.updateRow(2, record(2, "B", "voice")));
        QCOMPARE(dataSpy.size(), 0);

        QVERIFY(model.updateRow(2, record(2, "B-renamed", "voice")));
        QCOMPARE(dataSpy.size(), 1);
        QCOMPARE(dataSpy.at(0).at(0).toModelIndex().row(), 1);
        QCOMPARE(dataSpy.at(0).at(1).toModelIndex().row(), 1);
        QCOMPARE(dataSpy.at(0).at(2).value<QList<int>>(), QList<int>{roleFor(model, "name")});
        QVERIFY(second.isValid());
        QCOMPARE(second.row(), 1);
        QCOMPARE(model.data(second, roleFor(model, "name")).toString(), QStringLiteral("B-renamed"));

        QVERIFY(!model.updateField(99, QStringLiteral("kind"), QStringLiteral("space")));
        QVERIFY(!model.updateField(2, QStringLiteral("kind"), QStringLiteral("voice")));
        QCOMPARE(dataSpy.size(), 1);

        QVERIFY(model.updateField(2, QStringLiteral("kind"), QStringLiteral("space")));
        QCOMPARE(dataSpy.size(), 2);
        QCOMPARE(dataSpy.at(1).at(0).toModelIndex().row(), 1);
        QCOMPARE(dataSpy.at(1).at(2).value<QList<int>>(), QList<int>{roleFor(model, "kind")});
        QCOMPARE(model.get(1).value("kind").toString(), QStringLiteral("space"));
        QCOMPARE(resetSpy.size(), 0);
        QCOMPARE(insertSpy.size(), 0);
        QCOMPARE(removeSpy.size(), 0);
    }

    void contiguousInsertionsAndRemovalsBatchNotifications() {
        RecordModel model({"id", "name", "kind"});
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removeSpy(&model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);

        QVERIFY(model.setRecords(
            {record(1, "A", ""), record(2, "B", ""), record(3, "C", ""), record(4, "D", ""), record(5, "E", "")}));
        QCOMPARE(insertSpy.size(), 1);
        QCOMPARE(insertSpy.at(0).at(1).toInt(), 0);
        QCOMPARE(insertSpy.at(0).at(2).toInt(), 4);

        const QPersistentModelIndex kept(model.index(4, 0));
        QVERIFY(model.setRecords({record(1, "A", ""), record(5, "E", "")}));
        QCOMPARE(removeSpy.size(), 1);
        QCOMPARE(removeSpy.at(0).at(1).toInt(), 1);
        QCOMPARE(removeSpy.at(0).at(2).toInt(), 3);
        QVERIFY(kept.isValid());
        QCOMPARE(kept.row(), 1);

        insertSpy.clear();
        QVERIFY(model.setRecords(
            {record(1, "A", ""), record(10, "X", ""), record(11, "Y", ""), record(12, "Z", ""), record(5, "E", "")}));
        QCOMPARE(insertSpy.size(), 1);
        QCOMPARE(insertSpy.at(0).at(1).toInt(), 1);
        QCOMPARE(insertSpy.at(0).at(2).toInt(), 3);
        QCOMPARE(kept.row(), 4);
        QCOMPARE(resetSpy.size(), 0);
    }

    void reentrantUpdateFieldAndUpdateRowDuringSignalsAreApplied() {
        // 1) Reentrant updateField and updateRow during rowsInserted (with no pending setRecords).
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            bool ran = false;
            QObject::connect(
                &model,
                &QAbstractItemModel::rowsInserted,
                &model,
                [&] {
                    if (!std::exchange(ran, true)) {
                        QVERIFY(model.updateField(1, QStringLiteral("kind"), QStringLiteral("voice")));
                        QVERIFY(model.updateRow(2, record(2, QStringLiteral("B-reentrant"), QStringLiteral("space"))));
                    }
                },
                Qt::DirectConnection);
            QVERIFY(model.setRecords({record(1, "A", "text"), record(2, "B", "text"), record(3, "C", "text")}));
            QVERIFY(ran);
            QCOMPARE(model.rowCount(), 3);
            QCOMPARE(model.get(0).value("name").toString(), QStringLiteral("A"));
            QCOMPARE(model.get(0).value("kind").toString(), QStringLiteral("voice"));
            QCOMPARE(model.get(1).value("name").toString(), QStringLiteral("B-reentrant"));
            QCOMPARE(model.get(1).value("kind").toString(), QStringLiteral("space"));
            QCOMPARE(model.get(2).value("name").toString(), QStringLiteral("C"));
        }

        // 2) Reentrant updateField and updateRow during dataChanged (triggered by setRecords and updateField).
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            model.setRecords({record(1, "A", "text"), record(2, "B", "text"), record(3, "C", "text")});
            int phase = 0;
            QObject::connect(
                &model,
                &QAbstractItemModel::dataChanged,
                &model,
                [&](const QModelIndex&, const QModelIndex&, const QList<int>&) {
                    if (phase == 0) {
                        phase = 1;
                        QVERIFY(model.updateField(2, QStringLiteral("kind"), QStringLiteral("pinned")));
                        QVERIFY(model.updateRow(3, record(3, QStringLiteral("C-reentrant"), QStringLiteral("voice"))));
                    }
                },
                Qt::DirectConnection);
            QVERIFY(model.setRecords(
                {record(1, "A-updated", "text"), record(2, "B-updated", "text"), record(3, "C", "text")}));
            QCOMPARE(phase, 1);
            QCOMPARE(model.get(0).value("name").toString(), QStringLiteral("A-updated"));
            QCOMPARE(model.get(1).value("name").toString(), QStringLiteral("B-updated"));
            QCOMPARE(model.get(1).value("kind").toString(), QStringLiteral("pinned"));
            QCOMPARE(model.get(2).value("name").toString(), QStringLiteral("C-reentrant"));
            QCOMPARE(model.get(2).value("kind").toString(), QStringLiteral("voice"));

            bool chained = false;
            QObject::connect(
                &model,
                &QAbstractItemModel::dataChanged,
                &model,
                [&](const QModelIndex&, const QModelIndex&, const QList<int>&) {
                    if (!std::exchange(chained, true)) {
                        QVERIFY(model.updateField(1, QStringLiteral("kind"), QStringLiteral("chained")));
                        QVERIFY(model.updateRow(2, record(2, QStringLiteral("B-chained"), QStringLiteral("space"))));
                    }
                },
                Qt::DirectConnection);
            QVERIFY(model.updateField(1, QStringLiteral("name"), QStringLiteral("A-chained")));
            QVERIFY(chained);
            QCOMPARE(model.get(0).value("name").toString(), QStringLiteral("A-chained"));
            QCOMPARE(model.get(0).value("kind").toString(), QStringLiteral("chained"));
            QCOMPARE(model.get(1).value("name").toString(), QStringLiteral("B-chained"));
            QCOMPARE(model.get(1).value("kind").toString(), QStringLiteral("space"));
        }
    }

    void flatRoleStorageHandlesExtraMissingKeysReversalAndReentrantUnchangedReturn() {
        // 1) Extra keys not in roleKeys and missing role keys preserve get()/data()/updateField() contracts.
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            QSignalSpy dataSpy(&model, &QAbstractItemModel::dataChanged);

            QVERIFY(model.setRecords(
                {QVariantMap{{"id", 1}, {"name", QStringLiteral("One")}, {"extra", QStringLiteral("hello")}}}));
            QCOMPARE(model.data(model.index(0, 0), roleFor(model, "name")).toString(), QStringLiteral("One"));
            QVERIFY(!model.data(model.index(0, 0), roleFor(model, "kind")).isValid());
            QVERIFY(!model.data(model.index(0, 0), Qt::UserRole + 99).isValid());

            const QVariantMap row = model.get(0);
            QCOMPARE(row.value("id").toInt(), 1);
            QCOMPARE(row.value("name").toString(), QStringLiteral("One"));
            QCOMPARE(row.value("extra").toString(), QStringLiteral("hello"));
            QVERIFY(!row.contains("kind"));

            QVERIFY(!model.updateField(1, QStringLiteral("extra"), QStringLiteral("hello")));
            QVERIFY(model.updateField(1, QStringLiteral("extra"), QStringLiteral("world")));
            QCOMPARE(dataSpy.count(), 0);
            QCOMPARE(model.get(0).value("extra").toString(), QStringLiteral("world"));

            QVERIFY(model.updateField(1, QStringLiteral("kind"), QStringLiteral("text")));
            QCOMPARE(dataSpy.count(), 1);
            QCOMPARE(dataSpy.at(0).at(2).value<QList<int>>(), QList<int>{roleFor(model, "kind")});
            QCOMPARE(model.data(model.index(0, 0), roleFor(model, "kind")).toString(), QStringLiteral("text"));
            QCOMPARE(model.get(0).value("kind").toString(), QStringLiteral("text"));
        }

        // 2) Models whose roleKeys omit "id" still index by id and expose role values cleanly.
        {
            RecordModel model({"tile"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            QVERIFY(model.setRecords({QVariantMap{{"id", QStringLiteral("t1")}, {"tile", QStringLiteral("grass")}},
                                      QVariantMap{{"id", QStringLiteral("t2")}, {"tile", QStringLiteral("stone")}}}));
            QCOMPARE(model.indexOfId(QStringLiteral("t2")), 1);
            QCOMPARE(model.data(model.index(1, 0), roleFor(model, "tile")).toString(), QStringLiteral("stone"));
            QVERIFY(model.updateField(QStringLiteral("t1"), QStringLiteral("tile"), QStringLiteral("water")));
            QCOMPARE(model.data(model.index(0, 0), roleFor(model, "tile")).toString(), QStringLiteral("water"));
            QCOMPARE(model.get(0).value("id").toString(), QStringLiteral("t1"));
        }

        // 3) Reentrant setRecords returns false when queued records match current rows, and true when different.
        {
            RecordModel model({"id", "name", "kind"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            const QVariantList initial{record(1, "A", "text"), record(2, "B", "text")};
            bool sameResult = true;
            bool diffResult = false;
            int calls = 0;
            QObject::connect(
                &model,
                &QAbstractItemModel::rowsInserted,
                &model,
                [&] {
                    ++calls;
                    if (calls == 1)
                        sameResult = model.setRecords(initial);
                },
                Qt::DirectConnection);
            QVERIFY(model.setRecords(initial));
            QCOMPARE(calls, 1);
            QVERIFY(!sameResult);

            QObject::disconnect(&model, &QAbstractItemModel::rowsInserted, &model, nullptr);
            calls = 0;
            QObject::connect(
                &model,
                &QAbstractItemModel::dataChanged,
                &model,
                [&] {
                    ++calls;
                    if (calls == 1)
                        diffResult = model.setRecords({record(1, "A3", "text"), record(2, "B", "text")});
                },
                Qt::DirectConnection);
            QVERIFY(model.setRecords({record(1, "A2", "text"), record(2, "B", "text")}));
            QCOMPARE(calls, 2);
            QVERIFY(diffResult);
            QCOMPARE(model.get(0).value("name").toString(), QStringLiteral("A3"));
        }

        // 4) Full reversal of 64 rows preserves every persistent index via Fenwick-tracked moves.
        {
            RecordModel model({"id", "name"});
            QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
            QVariantList forward;
            QVariantList reversed;
            for (int i = 0; i < 64; ++i) forward.append(QVariantMap{{"id", i}, {"name", QString::number(i)}});
            for (int i = 63; i >= 0; --i) reversed.append(QVariantMap{{"id", i}, {"name", QString::number(i)}});

            QVERIFY(model.setRecords(forward));
            QList<QPersistentModelIndex> indexes;
            for (int i = 0; i < 64; ++i) indexes.append(model.index(i, 0));

            QVERIFY(model.setRecords(reversed));
            for (int i = 0; i < 64; ++i) {
                QVERIFY(indexes.at(i).isValid());
                QCOMPARE(indexes.at(i).row(), 63 - i);
                QCOMPARE(model.data(indexes.at(i), roleFor(model, "name")).toString(), QString::number(i));
            }
        }
    }
};

QTEST_GUILESS_MAIN(TestRecordModel)
#include "test_record_model.moc"
