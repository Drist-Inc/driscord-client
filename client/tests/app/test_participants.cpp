#include "call/enums.hpp"
#include "calls/Participants.h"
#include "calls/TileControls.h"
#include "calls/Tiles.h"
#include "calls/VoiceMode.h"

#include <QAbstractItemModelTester>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QTest>
#include <algorithm>

namespace {

    using Row = driscord::call::ParticipantView;
    using Stream = driscord::call::Stream;
    using TileKind = driscord::call::TileKind;
    using Voice = handlers::VoiceMode;
    namespace call = driscord::call;

    QVariant roleAt(const QAbstractItemModel& model, int row, int role) { return model.index(row, 0).data(role); }

    TileKind kindAt(const QAbstractItemModel& model, int row) {
        return QmlTileKind::toCore(roleAt(model, row, Participants::KindRole).value<QmlTileKind::Value>());
    }

    Row row(const QString& key,
            const QString& username,
            Stream stream = Stream::Off,
            Voice voice = Voice::Active,
            bool camera = false,
            bool self = false) {
        return Row{
            .key = key.toStdString(),
            .user = {.id = std::nullopt, .username = handlers::Username{username.toStdString()}},
            .voice = voice,
            .stream = stream,
            .camera = camera,
            .self = self,
        };
    }

    Row
    peer(const QString& key, const QString& username = {}, Stream stream = Stream::Off, Voice voice = Voice::Active) {
        return row(key, username, stream, voice);
    }

    Row self(const QString& key = QStringLiteral("u:1"), Stream stream = Stream::Off) {
        return row(key, QStringLiteral("me"), stream, Voice::Active, false, true);
    }

} // namespace

class TestParticipants : public QObject {
    Q_OBJECT

private slots:
    void modelPassesAbstractItemModelTester() {
        Participants model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.upsert(peer("u:2", "alice"));
        model.upsert(self());
        model.upsert(peer("u:3", "bob", Stream::Off, Voice::Muted));
        model.upsert(peer("u:2", "alice", Stream::Live));
        model.upsert(peer("u:2", "alice", Stream::Watched));
        model.upsert(self("u:9"));
        model.upsert(peer("u:2", "alice"));
        model.setSpeaking({"u:2", "u:9"});
        model.remove("u:3");
    }

    void selfRowIsAlwaysFirst() {
        Participants model;
        model.upsert(peer("u:2", "alice"));
        model.upsert(self());
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(roleAt(model, 0, Participants::KeyRole).toString(), QStringLiteral("u:1"));
        QCOMPARE(roleAt(model, 0, Participants::IsYouRole).toBool(), true);
        QCOMPARE(kindAt(model, 0), TileKind::Participant);
        QCOMPARE(roleAt(model, 1, Participants::KeyRole).toString(), QStringLiteral("u:2"));

        model.upsert(self("n:me"));
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(roleAt(model, 0, Participants::KeyRole).toString(), QStringLiteral("n:me"));
        QVERIFY(model.contains("n:me"));
        QVERIFY(!model.contains("u:1"));
    }

    void accountIdIsIndependentOfTheParticipantKey() {
        Participants model;
        auto participant = peer("opaque-peer", "alice");
        participant.user.id = handlers::UserId{42};
        model.upsert(participant);
        QCOMPARE(roleAt(model, 0, Participants::UserIdRole).toInt(), 42);
        QCOMPARE(roleAt(model, 0, Participants::KeyRole).toString(), QStringLiteral("opaque-peer"));
        QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
        participant.user.id = handlers::UserId{7};
        model.upsert(participant);
        QCOMPARE(roleAt(model, 0, Participants::UserIdRole).toInt(), 7);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.first().at(2).value<QList<int>>(), QList<int>{Participants::UserIdRole});
    }

    void anUpsertReportsOnlyWhatChanged() {
        Participants model;
        model.upsert(peer("p:1", "peer1"));
        QSignalSpy dataChanged(&model, &Participants::dataChanged);

        model.upsert(peer("p:1", "peer1"));
        QCOMPARE(dataChanged.count(), 0);

        model.upsert(peer("p:1", "peer1", Stream::Off, Voice::Deafened));
        QCOMPARE(dataChanged.count(), 1);
        QCOMPARE(dataChanged.at(0).at(2).value<QList<int>>(), QList<int>{Participants::VoiceRole});
        QCOMPARE(roleAt(model, 0, Participants::VoiceRole).value<VoiceMode::Value>(), VoiceMode::Deafened);

        model.upsert(peer("p:1", "peer1", Stream::Watched, Voice::Deafened));
        QCOMPARE(dataChanged.count(), 2);
        QCOMPARE(dataChanged.at(1).at(2).value<QList<int>>(),
                 (QList<int>{Participants::StreamingRole, Participants::WatchingRole, Participants::SinkIdRole}));
    }

    void aRowIsFoundByItsKey() {
        Participants model;
        model.upsert(peer("p:1", "peer1", Stream::Live));
        QVERIFY(model.contains("p:1"));
        QVERIFY(!model.contains("p:404"));
        QVERIFY(!model.participant("p:404").has_value());
        QCOMPARE(model.participant("p:1"), std::optional(peer("p:1", "peer1", Stream::Live)));
    }

    void aStreamGoingOffIsNoLongerWatched() {
        Participants model;
        model.upsert(peer("p:1", "peer1", Stream::Watched));
        QVERIFY(roleAt(model, 0, Participants::StreamingRole).toBool());
        QVERIFY(roleAt(model, 0, Participants::WatchingRole).toBool());

        QSignalSpy dataChanged(&model, &Participants::dataChanged);
        model.upsert(peer("p:1", "peer1"));
        QVERIFY(!roleAt(model, 0, Participants::StreamingRole).toBool());
        QVERIFY(!roleAt(model, 0, Participants::WatchingRole).toBool());
        QCOMPARE(dataChanged.count(), 1);
        QCOMPARE(dataChanged.at(0).at(2).value<QList<int>>(),
                 (QList<int>{Participants::StreamingRole, Participants::WatchingRole, Participants::SinkIdRole}));
    }

    void tilesNameTheirSinks() {
        Participants participants;
        Tiles tiles(&participants);
        participants.upsert(self());
        participants.upsert(peer("u:2", "alice", Stream::Live));
        QCOMPARE(roleAt(tiles, 0, Participants::SinkIdRole).toString(), QString());
        QCOMPARE(roleAt(tiles, 1, Participants::SinkIdRole).toString(), QString());
        QCOMPARE(kindAt(tiles, 2), TileKind::Stream);
        QCOMPARE(roleAt(tiles, 2, Participants::SinkIdRole).toString(), QString());

        QSignalSpy dataChanged(&tiles, &Tiles::dataChanged);
        participants.upsert(row("u:2", "alice", Stream::Watched, Voice::Active, true));
        const auto streamChanged = std::any_of(dataChanged.cbegin(), dataChanged.cend(), [](const auto& args) {
            const auto index = args.at(0).toModelIndex();
            return index.data(Participants::KindRole).template value<QmlTileKind::Value>() == QmlTileKind::Stream &&
                   index.data(Participants::KeyRole).toString() == QStringLiteral("u:2") &&
                   args.at(2).template value<QList<int>>().contains(Participants::SinkIdRole);
        });
        QVERIFY(streamChanged);
        QVERIFY(!participants.roleNames().contains(Participants::StreamSinkIdRole));

        participants.upsert(row("u:1", "me", Stream::Live, Voice::Active, true, true));
        QCOMPARE(roleAt(tiles, 0, Participants::SinkIdRole).toString(), QStringLiteral("cam:self"));
        QCOMPARE(roleAt(tiles, 1, Participants::SinkIdRole).toString(), QStringLiteral("u:1"));
        QCOMPARE(roleAt(tiles, 1, Participants::IsYouRole).toBool(), true);
        QCOMPARE(roleAt(tiles, 2, Participants::SinkIdRole).toString(), QStringLiteral("cam:u:2"));
        QCOMPARE(roleAt(tiles, 3, Participants::SinkIdRole).toString(), QStringLiteral("u:2"));
    }

    void tilesKnowTheFocusedRow() {
        Participants participants;
        Tiles tiles(&participants);
        QAbstractItemModelTester tester(&tiles, QAbstractItemModelTester::FailureReportingMode::QtTest);
        participants.upsert(self());
        participants.upsert(peer("u:2", "alice", Stream::Watched));
        QCOMPARE(tiles.focusedRow(), -1);

        tiles.setFocus(TileKind::Participant, QStringLiteral("u:2"));
        QCOMPARE(tiles.focusedRow(), 1);
        tiles.setFocus(TileKind::Stream, QStringLiteral("u:2"));
        QCOMPARE(tiles.focusedRow(), 2);
        QCOMPARE(roleAt(tiles, 2, Participants::SinkIdRole).toString(), QStringLiteral("u:2"));

        participants.upsert(peer("u:3", "bob", Stream::Live));
        QCOMPARE(tiles.focusedRow(), 2);

        participants.upsert(peer("u:2", "alice"));
        QCOMPARE(tiles.rowCount(), 5);
        QCOMPARE(tiles.focusedRow(), 2);
        QCOMPARE(kindAt(tiles, 2), TileKind::Stream);
        QCOMPARE(roleAt(tiles, 2, Participants::SinkIdRole).toString(), QString());

        tiles.setFocus(TileKind::Participant, QString());
        QCOMPARE(tiles.focusedRow(), -1);
        QCOMPARE(tiles.rowCount(), 4);

        tiles.setFocus(TileKind::Participant, QStringLiteral("u:3"));
        participants.remove("u:2");
        QCOMPARE(tiles.focusedRow(), 1);
        participants.remove("u:3");
        QCOMPARE(tiles.focusedRow(), -1);
    }

    void tileControlsFollowTheRow() {
        Participants participants;
        participants.upsert(self());
        participants.upsert(peer("u:2", "alice", Stream::Live));
        TileControls controls;
        QSignalSpy gone(&controls, &TileControls::gone);
        controls.setParticipants(&participants);
        controls.setKind(QmlTileKind::Stream);
        controls.setKey(QStringLiteral("u:2"));
        QVERIFY(controls.present());
        QVERIFY(controls.watch());
        QVERIFY(!controls.leaveStream());
        QVERIFY(controls.volume());
        QVERIFY(controls.streamStats());
        QVERIFY(!controls.ownVoice());
        QVERIFY(!controls.stopSharing());

        QSignalSpy changed(&controls, &TileControls::changed);
        participants.upsert(peer("u:2", "alice", Stream::Watched));
        QCOMPARE(changed.count(), 1);
        QVERIFY(!controls.watch());
        QVERIFY(controls.leaveStream());
        participants.setSpeaking({"u:2"});
        QCOMPARE(changed.count(), 1);

        participants.upsert(peer("u:2", "alice"));
        QVERIFY(!controls.present());
        QCOMPARE(gone.count(), 1);

        controls.setKind(QmlTileKind::Participant);
        QVERIFY(controls.present());
        QVERIFY(controls.volume());
        participants.remove("u:2");
        QCOMPARE(gone.count(), 2);

        controls.setKey(QStringLiteral("u:1"));
        QVERIFY(controls.ownVoice());
        QVERIFY(!controls.volume());
        controls.setKind(QmlTileKind::Stream);
        QVERIFY(!controls.present());
        participants.upsert(self(QStringLiteral("u:1"), Stream::Live));
        QVERIFY(controls.stopSharing());
    }

    void setSpeakingEmitsOnlyForChangedRows() {
        Participants model;
        model.upsert(peer("p:1"));
        model.upsert(peer("p:2"));
        model.upsert(peer("p:3"));
        model.setSpeaking({"p:1"});

        QSignalSpy dataChangedSpy(&model, &Participants::dataChanged);
        model.setSpeaking({"p:1", "p:2"});

        QCOMPARE(dataChangedSpy.size(), 1);
        const QModelIndex changedIndex = dataChangedSpy.at(0).at(0).toModelIndex();
        QCOMPARE(changedIndex.row(), 1);
        const auto roles = dataChangedSpy.at(0).at(2).value<QList<int>>();
        QCOMPARE(roles, QList<int>{Participants::SpeakingRole});
        QVERIFY(roleAt(model, 1, Participants::SpeakingRole).toBool());
        QVERIFY(!roleAt(model, 2, Participants::SpeakingRole).toBool());
    }

    void aRowThatComesLaterSpeaksAsTheLastSetSaid() {
        Participants model;
        model.setSpeaking({"p:2"});
        model.upsert(peer("p:1"));
        model.upsert(peer("p:2"));
        QVERIFY(!roleAt(model, 0, Participants::SpeakingRole).toBool());
        QVERIFY(roleAt(model, 1, Participants::SpeakingRole).toBool());
    }

    void removeDropsTheRow() {
        Participants model;
        model.upsert(peer("p:1"));
        model.upsert(peer("p:2"));

        QSignalSpy removedSpy(&model, &Participants::rowsRemoved);
        model.remove("p:1");

        QCOMPARE(removedSpy.size(), 1);
        QCOMPARE(model.rowCount(), 1);
        QVERIFY(!model.contains("p:1"));

        model.remove("p:404");
        QCOMPARE(removedSpy.size(), 1);
    }

    void identityNamesTheRow() {
        Participants model;
        model.upsert(peer("p:1"));
        model.upsert(peer("u:2", "bob"));
        QCOMPARE(roleAt(model, 0, Participants::LabelRole).toString(), QStringLiteral("p:1"));
        QCOMPARE(roleAt(model, 1, Participants::LabelRole).toString(), QStringLiteral("bob"));

        QSignalSpy dataChanged(&model, &Participants::dataChanged);
        model.setIdentity("u:2", "Bob B", "https://a/2.png");
        QCOMPARE(roleAt(model, 1, Participants::AvatarUrlRole).toString(), QStringLiteral("https://a/2.png"));
        QCOMPARE(roleAt(model, 1, Participants::LabelRole).toString(), QStringLiteral("Bob B"));
        QCOMPARE(dataChanged.count(), 1);
        QCOMPARE(dataChanged.at(0).at(2).value<QList<int>>(),
                 (QList<int>{Participants::AvatarUrlRole, Participants::LabelRole}));

        model.upsert(peer("u:2", "bob", Stream::Live));
        QCOMPARE(roleAt(model, 1, Participants::LabelRole).toString(), QStringLiteral("Bob B"));
    }

    void insertedRowsAndTheirTilesAlreadyHaveIdentity() {
        Participants participants;
        Tiles tiles(&participants);
        QStringList avatars;
        for (QAbstractItemModel* model :
             {static_cast<QAbstractItemModel*>(&participants), static_cast<QAbstractItemModel*>(&tiles)}) {
            connect(model,
                    &QAbstractItemModel::rowsInserted,
                    this,
                    [&, model](const QModelIndex&, int first, int last) {
                        for (int row = first; row <= last; ++row) {
                            QCOMPARE(roleAt(*model, row, Participants::LabelRole).toString(), QStringLiteral("Bob B"));
                            avatars.append(roleAt(*model, row, Participants::AvatarUrlRole).toString());
                        }
                    });
        }
        participants.upsert(peer("u:2", "bob", Stream::Live), "Bob B", "https://a/2.png");
        QCOMPARE(avatars, (QStringList{"https://a/2.png", "https://a/2.png", "https://a/2.png"}));

        QSignalSpy changed(&participants, &Participants::dataChanged);
        participants.upsert(peer("u:2", "bob", Stream::Live), "Robert", "https://a/3.png");
        QCOMPARE(roleAt(participants, 0, Participants::LabelRole).toString(), QStringLiteral("Robert"));
        QCOMPARE(roleAt(participants, 0, Participants::AvatarUrlRole).toString(), QStringLiteral("https://a/3.png"));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.front().at(2).value<QList<int>>(),
                 (QList<int>{Participants::AvatarUrlRole, Participants::LabelRole}));
    }

    void streamViewersResolveLiveIdentityAndReachTheTileModel() {
        Participants participants;
        Tiles tiles(&participants);
        participants.upsert(peer("u:2", "bob"));
        auto own = self("u:1", Stream::Live);
        own.viewers = {"u:2"};
        participants.upsert(own);
        const auto stream = tiles.index(1);
        auto viewers = stream.data(Participants::ViewersRole).toList();
        QCOMPARE(viewers.size(), 1);
        QCOMPARE(viewers.front().toMap().value("label").toString(), QString("bob"));
        QSignalSpy changed(&tiles, &Tiles::dataChanged);
        participants.setIdentity("u:2", "Bob B", "https://a/2.png");
        viewers = stream.data(Participants::ViewersRole).toList();
        QCOMPARE(viewers.front().toMap().value("label").toString(), QString("Bob B"));
        QCOMPARE(viewers.front().toMap().value("avatarUrl").toString(), QString("https://a/2.png"));
        QVERIFY(std::ranges::any_of(changed, [](const auto& signal) {
            return signal.at(0).template value<QModelIndex>().row() == 1 &&
                   signal.at(2).template value<QList<int>>().contains(Participants::ViewersRole);
        }));
        participants.upsert(peer("u:3", "carol"));
        own.viewers.push_back("u:3");
        participants.upsert(own);
        QCOMPARE(stream.data(Participants::ViewersRole).toList().size(), 2);
        own.viewers.clear();
        participants.upsert(own);
        QVERIFY(stream.data(Participants::ViewersRole).toList().empty());
    }

    void tilesPassAbstractItemModelTester() {
        Participants participants;
        Tiles tiles(&participants);
        QAbstractItemModelTester tester(&tiles, QAbstractItemModelTester::FailureReportingMode::QtTest);
        participants.upsert(self());
        participants.upsert(peer("u:2", "alice"));
        participants.upsert(self("u:1", Stream::Live));
        participants.upsert(peer("u:2", "alice", Stream::Live));
        participants.upsert(self());
        participants.upsert(peer("u:3", "bob", Stream::Live));
        participants.upsert(peer("u:4", "carol", Stream::Watched));
        participants.remove("u:2");
        participants.upsert(self("u:9", Stream::Live));
        participants.remove("u:3");
    }

    void aPeerJoiningWhileStreamingGetsBothTiles() {
        Participants participants;
        Tiles tiles(&participants);
        QAbstractItemModelTester tester(&tiles, QAbstractItemModelTester::FailureReportingMode::QtTest);
        participants.upsert(self());
        participants.upsert(peer("u:2", "alice", Stream::Live));
        participants.upsert(peer("u:3", "bob"));

        const QPersistentModelIndex stream(tiles.index(2, 0));
        QCOMPARE(kindAt(tiles, 2), TileKind::Stream);
        QCOMPARE(stream.data(Participants::KeyRole).toString(), QStringLiteral("u:2"));
        QCOMPARE(roleAt(tiles, 3, Participants::KeyRole).toString(), QStringLiteral("u:3"));

        participants.upsert(peer("u:4", "carol", Stream::Live));
        QCOMPARE(tiles.rowCount(), 6);
        QCOMPARE(kindAt(tiles, 4), TileKind::Participant);
        QCOMPARE(kindAt(tiles, 5), TileKind::Stream);
        QCOMPARE(roleAt(tiles, 5, Participants::KeyRole).toString(), QStringLiteral("u:4"));
        QCOMPARE(stream.row(), 2);

        participants.upsert(peer("u:4", "carol"));
        QVERIFY(stream.isValid());
        QCOMPARE(stream.data(Participants::KeyRole).toString(), QStringLiteral("u:2"));
        QCOMPARE(tiles.rowCount(), 5);
    }

    void eachStreamFollowsItsOwner() {
        Participants participants;
        Tiles tiles(&participants);

        participants.upsert(self());
        participants.upsert(peer("u:2", "alice"));
        participants.upsert(peer("u:3", "bob"));
        participants.upsert(self("u:1", Stream::Live));
        participants.upsert(peer("u:2", "alice", Stream::Live));

        const QList<std::pair<TileKind, QString>> expected{
            {TileKind::Participant, QStringLiteral("u:1")},
            {TileKind::Stream, QStringLiteral("u:1")},
            {TileKind::Participant, QStringLiteral("u:2")},
            {TileKind::Stream, QStringLiteral("u:2")},
            {TileKind::Participant, QStringLiteral("u:3")},
        };
        QCOMPARE(tiles.rowCount(), expected.size());
        for (int at = 0; at < expected.size(); ++at) {
            QCOMPARE(kindAt(tiles, at), expected.at(at).first);
            QCOMPARE(roleAt(tiles, at, Participants::KeyRole).toString(), expected.at(at).second);
        }
        QCOMPARE(roleAt(tiles, 1, Participants::IsYouRole).toBool(), true);
    }

    void tileRowsStayStableAcrossIdentityWatchingAndSpeakingChanges() {
        Participants participants;
        Tiles tiles(&participants);

        participants.upsert(self());
        participants.upsert(peer("u:2", "alice", Stream::Live));

        const QPersistentModelIndex peerRow(tiles.index(1, 0));
        const QPersistentModelIndex streamRow(tiles.index(2, 0));
        QVERIFY(peerRow.isValid());
        QVERIFY(streamRow.isValid());

        participants.setIdentity("u:2", "Alice", "https://a/2.png");
        participants.upsert(peer("u:2", "alice", Stream::Watched, Voice::Muted));
        participants.setSpeaking({"u:2"});

        QVERIFY(peerRow.isValid());
        QCOMPARE(peerRow.row(), 1);
        QCOMPARE(peerRow.data(Participants::LabelRole).toString(), QStringLiteral("Alice"));
        QCOMPARE(peerRow.data(Participants::SpeakingRole).toBool(), true);

        QVERIFY(streamRow.isValid());
        QCOMPARE(streamRow.row(), 2);
        QCOMPARE(streamRow.data(Participants::KindRole).value<QmlTileKind::Value>(), QmlTileKind::Stream);
        QVERIFY(streamRow.data(Participants::WatchingRole).toBool());

        participants.upsert(peer("u:2", "alice", Stream::Off, Voice::Muted));
        QVERIFY(peerRow.isValid());
        QVERIFY(!streamRow.isValid());
        QCOMPARE(tiles.rowCount(), 2);
    }
    void detachedStreamIsExcludedWithoutRemovingItsParticipantAndFocusMapsThroughTheProxy() {
        Participants participants;
        Tiles source(&participants);
        VisibleTiles visible;
        visible.setTiles(&source);
        QAbstractItemModelTester tester(&visible, QAbstractItemModelTester::FailureReportingMode::QtTest);
        participants.upsert(self());
        participants.upsert(peer("u:2", "alice", Stream::Watched));
        participants.upsert(peer("u:3", "bob", Stream::Watched));
        QCOMPARE(source.rowCount(), 5);
        source.setFocus(TileKind::Stream, "u:2");
        QCOMPARE(visible.focusedRow(), 2);
        visible.setExcludedStream("u:2");
        QCOMPARE(source.rowCount(), 5);
        QCOMPARE(visible.rowCount(), 4);
        QCOMPARE(visible.focusedRow(), -1);
        QCOMPARE(visible.index(1, 0).data(Participants::KindRole).value<QmlTileKind::Value>(),
                 QmlTileKind::Participant);
        QCOMPARE(visible.index(1, 0).data(Participants::KeyRole).toString(), QStringLiteral("u:2"));
        source.setFocus(TileKind::Stream, "u:3");
        QCOMPARE(visible.focusedRow(), 3);
        const QPersistentModelIndex bob(visible.index(3, 0));
        visible.setExcludedStream({});
        QVERIFY(bob.isValid());
        QCOMPARE(bob.row(), 4);
        QCOMPARE(visible.focusedRow(), 4);
    }

    void keyIndexAndDirectRoleDiffStayConsistentAcrossMovesRenamesAndRemovals() {
        Participants model;
        model.upsert(peer("p:1", "alice"));
        model.upsert(peer("p:2", "bob"));
        model.upsert(peer("p:3", "carol"));
        QCOMPARE(model.indexOf("p:1"), 0);
        QCOMPARE(model.indexOf("p:2"), 1);
        QCOMPARE(model.indexOf("p:3"), 2);

        // Inserting self at row 0 shifts every existing peer index.
        model.upsert(self("u:1"));
        QCOMPARE(model.indexOf("u:1"), 0);
        QCOMPARE(model.indexOf("p:1"), 1);
        QCOMPARE(model.indexOf("p:2"), 2);
        QCOMPARE(model.indexOf("p:3"), 3);

        // Renaming self updates the index map without leaving a stale key.
        model.upsert(self("u:9"));
        QCOMPARE(model.indexOf("u:1"), -1);
        QCOMPARE(model.indexOf("u:9"), 0);

        // Removing a middle peer shifts trailing peer indices.
        model.remove("p:2");
        QCOMPARE(model.indexOf("p:2"), -1);
        QCOMPARE(model.indexOf("p:1"), 1);
        QCOMPARE(model.indexOf("p:3"), 2);

        // Display name masks username changes so LabelRole is not falsely emitted.
        model.setIdentity("p:1", "Alice Display", {}, "glow", "mono", "#112233");
        QSignalSpy changed(&model, &Participants::dataChanged);
        auto updated = peer("p:1", "alice_renamed");
        updated.voice = Voice::Unknown;
        model.upsert(updated);
        QCOMPARE(changed.count(), 0);

        // Direct field diff emits exact roles for camera/pause/quality/peerId changes.
        updated.camera = true;
        updated.screen_paused = true;
        updated.camera_paused = true;
        updated.connection_quality = 2;
        updated.peer_id = "peer-42";
        model.upsert(updated);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.first().at(2).value<QList<int>>(),
                 (QList<int>{Participants::CameraRole,
                             Participants::SinkIdRole,
                             Participants::ScreenPausedRole,
                             Participants::CameraPausedRole,
                             Participants::ConnectionQualityRole,
                             Participants::PeerIdRole}));
    }
};

QTEST_GUILESS_MAIN(TestParticipants)
#include "test_participants.moc"
