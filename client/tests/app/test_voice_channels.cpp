#include "calls/Call.h"
#include "calls/Participants.h"
#include "calls/VoiceMode.h"
#include "data/RecordModel.h"
#include "data/VoiceChannels.h"
#include "session/Session.h"
#include "support/session_harness.h"

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QDateTime>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

#include <memory>

namespace {

    constexpr qint64 kNow = 1'700'000'000'000;

    struct Channels {
        Channels()
            : model(nullptr, [this] { return now; })
            , tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest) {}

        QVariant at(int channelId, const char* role) const {
            return model.get(model.indexOfId(channelId)).value(QString::fromLatin1(role));
        }
        QAbstractItemModel* members(int channelId) const {
            return qobject_cast<QAbstractItemModel*>(at(channelId, "members").value<QObject*>());
        }
        int count(int channelId) const { return members(channelId)->rowCount(); }
        QVariant member(int channelId, int row, const char* role) const {
            const auto* list = members(channelId);
            const QByteArray name(role);
            const auto roles = list->roleNames();
            return list->index(row, 0).data(roles.key(name));
        }

        qint64 now = kNow;
        VoiceChannels model;
        QAbstractItemModelTester tester;
    };

    VoiceRooms::RoomSnapshot room(qint64 startedAtMs, std::vector<VoiceRooms::MemberSnapshot> members) {
        return {.startedAtMs = startedAtMs, .members = std::move(members)};
    }

    VoiceRooms::MemberSnapshot
    listed(const QString& id, const QString& label, VoiceMode::Value voice = VoiceMode::Active) {
        VoiceRooms::MemberSnapshot member;
        member.id = id;
        member.username = label.toLower();
        member.label = label;
        member.voice = static_cast<int>(voice);
        return member;
    }

    QList<int> rolesOf(const QList<QVariant>& dataChanged) { return dataChanged.value(2).value<QList<int>>(); }

    QList<int> roleIds(const VoiceChannels& model, std::initializer_list<const char*> names) {
        QList<int> ids;
        const auto roles = model.roleNames();
        for (const char* name : names) ids << roles.key(QByteArray(name));
        return ids;
    }

    struct SessionChannels : test_support::SessionHarness {
        VoiceChannels* channels() const { return session->voiceChannels(); }
        QVariant at(int channelId, const char* role) const {
            return channels()->get(channels()->indexOfId(channelId)).value(QString::fromLatin1(role));
        }
        int count(int channelId) const {
            return qobject_cast<QAbstractItemModel*>(at(channelId, "members").value<QObject*>())->rowCount();
        }
        QVariant member(int channelId, int row, const char* role) const {
            const auto* members = qobject_cast<QAbstractItemModel*>(at(channelId, "members").value<QObject*>());
            return members->index(row, 0).data(members->roleNames().key(QByteArray(role)));
        }
    };

} // namespace

class TestVoiceChannels : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("voice-channels-test");
    }

    void init() { session_storage::clear(); }

    void serverActivityFollowsGatewayRoomsWithoutOpeningAnyServer() {
        SessionChannels h;
        auto home = test_support::room(10, {test_support::user(7, "bob")});
        home.server_id = handlers::ServerId{1};
        home.peers.front().voice = handlers::VoiceMode::Muted;
        home.peers.front().publishing = {handlers::ConnectionId::Camera};
        auto work = test_support::room(20, {test_support::user(8, "carol")});
        work.server_id = handlers::ServerId{2};
        work.peers.front().publishing = {handlers::ConnectionId::Screen};
        h.presence = {home, work};
        QVERIFY(h.login());
        h.startSession();
        QVERIFY(QTest::qWaitFor([&h] { return h.gateway.isOpen(); }, test_support::kHarnessWaitMs));
        QSignalSpy activityChanged(h.channels(), &VoiceChannels::serverActivityChanged);
        h.sendReady();
        const QVariantMap initial{{"1", "voice"}, {"2", "stream"}};
        QTRY_COMPARE(h.channels()->serverActivity(), initial);
        QCOMPARE(h.directory()->selectedServerId(), -1);
        QVERIFY(h.directory()->voiceChannels().isEmpty());
        QVERIFY(activityChanged.count() > 0);

        work.peers.clear();
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = work}});
        const QVariantMap homeOnly{{"1", "voice"}};
        QTRY_COMPARE(h.channels()->serverActivity(), homeOnly);
        home.peers.front().publishing.push_back(handlers::ConnectionId::Screen);
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = home}});
        const QVariantMap streaming{{"1", "stream"}};
        QTRY_COMPARE(h.channels()->serverActivity(), streaming);

        h.presence.clear();
        h.sendReady();
        QTRY_VERIFY(h.channels()->serverActivity().isEmpty());
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = home}});
        QTRY_COMPARE(h.channels()->serverActivity(), streaming);
        h.session->end();
        QVERIFY(h.channels()->serverActivity().isEmpty());
    }

    void localCallServerActivityAppearsBeforeGatewayPresence() {
        SessionChannels h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateSelf(call->id(), "u:42", handlers::VoiceMode::Muted, driscord::call::Stream::Off, true);
        const QVariantMap voice{{"1", "voice"}};
        QTRY_COMPARE(h.channels()->serverActivity(), voice);
        QVERIFY(h.channels()->rooms().isEmpty());
        h.calls.simulateSelf(call->id(), "u:42", handlers::VoiceMode::Muted, driscord::call::Stream::Live, true);
        const QVariantMap stream{{"1", "stream"}};
        QTRY_COMPARE(h.channels()->serverActivity(), stream);
        h.calls.simulateSelf(call->id(), "u:42", handlers::VoiceMode::Muted, driscord::call::Stream::Off, true);
        QTRY_COMPARE(h.channels()->serverActivity(), voice);
        h.session->directory()->selectServer(2);
        QCOMPARE(h.channels()->serverActivity(), voice);
        h.session->leaveCall();
        QTRY_VERIFY(h.channels()->serverActivity().isEmpty());
    }

    void cancellingJoinIgnoresQueuedConnectionAndRoster() {
        SessionChannels h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        QVERIFY(h.at(10, "joined").toBool());
        QVERIFY(!call->connected());
        h.calls.simulateConnected(call->id());
        h.calls.simulateSelf(call->id());
        h.session->leaveCall();
        QVERIFY(!h.session->call());
        QVERIFY(!h.at(10, "joined").toBool());

        QCoreApplication::sendPostedEvents(&h.calls, QEvent::MetaCall);
        QVERIFY(!h.session->call());
        QCOMPARE(h.count(10), 0);
        QVERIFY(h.at(10, "elapsed").toString().isEmpty());
    }

    void leavingRemovesSelfBeforeTheGatewayConfirmsIt() {
        SessionChannels h;
        auto room = test_support::room(10, {test_support::user(42, "alice"), test_support::user(7, "bob")});
        room.server_id = handlers::ServerId{1};
        h.presence = {room};
        QVERIFY(h.ready());
        QTRY_COMPARE(h.count(10), 2);

        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateSelf(call->id());
        QTRY_COMPARE(h.count(10), 1);
        h.session->leaveCall();
        QCOMPARE(h.count(10), 1);
        QCOMPARE(h.member(10, 0, "userId").toInt(), 7);
    }

    void movingMemberNeverAppearsInBothGatewayRooms() {
        SessionChannels h;
        auto previous = test_support::room(11, {test_support::user(7, "bob")});
        previous.server_id = handlers::ServerId{1};
        previous.peers.front().id = handlers::PeerId{"bob-old"};
        h.presence = {previous};
        QVERIFY(h.ready());
        QTRY_COMPARE(h.count(11), 1);
        QCOMPARE(h.count(10), 0);
        QVERIFY(!h.session->call());

        auto current = test_support::room(10, {test_support::user(7, "bob")});
        current.server_id = handlers::ServerId{1};
        current.peers.front().id = handlers::PeerId{"bob-new"};
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = current}});
        QTRY_COMPARE(h.count(10), 1);
        QTRY_COMPARE(h.count(11), 0);
        QCOMPARE(h.member(10, 0, "userId").toInt(), 7);
        QCOMPARE(h.member(10, 0, "key").toString(), QStringLiteral("bob-new"));

        previous.peers.push_back({.id = handlers::PeerId{"carol"},
                                  .user = test_support::user(8, "carol"),
                                  .voice = handlers::VoiceMode::Active,
                                  .publishing = {}});
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = previous}});
        QTRY_COMPARE(h.count(11), 1);
        QCOMPARE(h.member(11, 0, "userId").toInt(), 8);
        QCOMPARE(h.count(10), 1);
        QCOMPARE(h.member(10, 0, "key").toString(), QStringLiteral("bob-new"));

        previous.peers.front().id = handlers::PeerId{"bob-returned"};
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = previous}});
        QTRY_COMPARE(h.count(11), 2);
        QCOMPARE(h.count(10), 0);
        const auto profile = h.directory()->memberProfile(7);
        QCOMPARE(profile.value("channelId").toInt(), 11);
        QCOMPARE(profile.value("peerKey").toString(), QStringLiteral("bob-returned"));
    }

    void confirmedCallMembersDoNotRemainInOtherGatewayRooms() {
        SessionChannels h;
        auto previous = test_support::room(11, {test_support::user(7, "bob")});
        previous.server_id = handlers::ServerId{1};
        previous.peers.front().id = handlers::PeerId{"bob-old"};
        h.presence = {previous};
        QVERIFY(h.ready());
        QTRY_COMPARE(h.count(11), 1);

        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        h.calls.simulateSelf(call->id());
        h.calls.simulatePeer(call->id(), "u:7", "bob", 7);
        QTRY_COMPARE(h.count(10), 2);
        QTRY_COMPARE(h.count(11), 0);
        QCOMPARE(h.at(10, "members").value<QObject*>(), static_cast<QObject*>(call->participants()));

        previous.peers.push_back({.id = handlers::PeerId{"carol"},
                                  .user = test_support::user(8, "carol"),
                                  .voice = handlers::VoiceMode::Active,
                                  .publishing = {}});
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = previous}});
        QTRY_COMPARE(h.count(11), 1);
        QCOMPARE(h.member(11, 0, "userId").toInt(), 8);
        QCOMPARE(h.count(10), 2);
    }

    void rowsFollowTheDirectory() {
        Channels c;
        c.model.setChannels({{.id = 10, .name = "a"}, {.id = 11, .name = "b"}});
        QCOMPARE(c.model.rowCount(), 2);
        QCOMPARE(c.at(10, "name").toString(), QStringLiteral("a"));
        QCOMPARE(c.model.indexOfId(11), 1);
        QVERIFY(!c.at(10, "joined").toBool());
        QCOMPARE(c.count(10), 0);
        QVERIFY(c.at(10, "elapsed").toString().isEmpty());

        QSignalSpy changed(&c.model, &QAbstractItemModel::dataChanged);
        QSignalSpy inserted(&c.model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(&c.model, &QAbstractItemModel::rowsRemoved);
        c.model.setChannels({{.id = 10, .name = "a"}, {.id = 11, .name = "renamed"}});
        QCOMPARE(changed.count(), 1);
        QCOMPARE(rolesOf(changed.first()), roleIds(c.model, {"name"}));
        QCOMPARE(inserted.count(), 0);
        QCOMPARE(removed.count(), 0);

        c.model.setChannels({{.id = 12, .name = "c"}, {.id = 11, .name = "renamed"}});
        QCOMPARE(removed.count(), 1);
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(c.model.indexOfId(12), 0);
        QCOMPARE(c.model.indexOfId(10), -1);

        c.model.setChannels({});
        QCOMPARE(c.model.rowCount(), 0);
    }

    void activityParticipantIdsAreExposedWithTheChannelSummary() {
        Channels c;
        c.model.setChannels({{.id = 10, .name = "a"}});
        c.model.setSelection(1, -1);
        const auto key = QStringLiteral("1:10");
        QVariantMap activities;
        activities.insert(key,
                          QVariantMap{{QStringLiteral("appId"), QStringLiteral("youtube")},
                                      {QStringLiteral("participantUserIds"), QVariantList{7, 42}}});
        c.model.setActivities(activities);
        QCOMPARE(c.at(10, "activityParticipantUserIds").toList(), QVariantList({7, 42}));

        activities.insert(key,
                          QVariantMap{{QStringLiteral("appId"), QStringLiteral("youtube")},
                                      {QStringLiteral("participantUserIds"), QVariantList{42}}});
        c.model.setActivities(activities);
        QCOMPARE(c.at(10, "activityParticipantUserIds").toList(), QVariantList{42});
    }

    void otherChannelsShowTheirListedRoom() {
        Channels c;
        c.model.setChannels({{.id = 10, .name = "a"}, {.id = 11, .name = "b"}});
        auto* members = c.members(11);
        QVERIFY(members);
        QCOMPARE(members->rowCount(), 0);
        QAbstractItemModelTester membersTester(members, QAbstractItemModelTester::FailureReportingMode::QtTest);

        c.model.setRoomSnapshot({{11, room(kNow - 61'000, {listed("p9", "Bob", VoiceMode::Muted)})}});
        QCOMPARE(c.members(11), members);
        QCOMPARE(members->rowCount(), 1);
        QCOMPARE(c.count(11), 1);
        QCOMPARE(c.at(11, "elapsed").toString(), QStringLiteral("00:01:01"));
        QCOMPARE(c.member(11, 0, "key").toString(), QStringLiteral("p9"));
        QCOMPARE(c.member(11, 0, "label").toString(), QStringLiteral("Bob"));
        QCOMPARE(c.member(11, 0, "voice").toInt(), static_cast<int>(VoiceMode::Muted));
        QVERIFY(!c.member(11, 0, "streaming").toBool());
        QVERIFY(!c.member(11, 0, "camera").toBool());
        QVERIFY(!c.member(11, 0, "speaking").toBool());
        QVERIFY(!c.member(11, 0, "isYou").toBool());
        QCOMPARE(c.count(10), 0);
        QVERIFY(c.at(10, "elapsed").toString().isEmpty());

        auto bob = listed("p9", "Bob", VoiceMode::Muted);
        bob.streaming = true;
        QSignalSpy memberChanged(members, &QAbstractItemModel::dataChanged);
        QSignalSpy rowChanged(&c.model, &QAbstractItemModel::dataChanged);
        c.model.setRoomSnapshot({{11, room(kNow - 61'000, {bob})}});
        QCOMPARE(memberChanged.count(), 1);
        QVERIFY(c.member(11, 0, "streaming").toBool());
        QCOMPARE(rowChanged.count(), 0);

        c.model.setRoomSnapshot({{11, room(kNow - 61'000, {})}});
        QCOMPARE(c.count(11), 0);
        QVERIFY(c.at(11, "elapsed").toString().isEmpty());
    }

    void typedRoomSnapshotKeepsQmlRoomShape() {
        Channels c;
        c.model.setChannels({{.id = 10, .name = "a"}});
        const VoiceRooms::MemberSnapshot bob{.id = QStringLiteral("p9"),
                                             .userId = 7,
                                             .username = QStringLiteral("bob"),
                                             .label = QStringLiteral("Bob"),
                                             .avatarUrl = QStringLiteral("avatar"),
                                             .displayNameStyle = QStringLiteral("bold"),
                                             .displayNameFont = QStringLiteral("font"),
                                             .displayNameColor = QStringLiteral("#ffffff"),
                                             .voice = static_cast<int>(VoiceMode::Muted),
                                             .streaming = true,
                                             .camera = false};
        const VoiceRooms::Snapshot snapshot{{10, {.serverId = 1, .startedAtMs = kNow - 5'000, .members = {bob}}}};
        c.model.setRoomSnapshot(snapshot);

        const auto room = c.model.rooms().value(QStringLiteral("10")).toMap();
        QCOMPARE(room.value(QStringLiteral("serverId")).toInt(), 1);
        QCOMPARE(room.value(QStringLiteral("startedAtMs")).toLongLong(), kNow - 5'000);
        QCOMPARE(room.value(QStringLiteral("members")).toList().size(), 1);
        QCOMPARE(c.member(10, 0, "label").toString(), QStringLiteral("Bob"));
        QCOMPARE(c.member(10, 0, "userId").toInt(), 7);
        QCOMPARE(c.member(10, 0, "voice").toInt(), static_cast<int>(VoiceMode::Muted));
        QVERIFY(c.member(10, 0, "streaming").toBool());
    }

    void negativeSteadyClockStartsAreValid() {
        Channels c;
        c.now = 1'000;
        c.model.setChannels({{.id = 10, .name = "a"}});
        c.model.setRoomSnapshot({{10, room(-59'000, {listed("p9", "Bob")})}});
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:01:00"));
    }

    void theCallsChannelIsTheCalls() {
        Channels c;
        Participants participants;
        c.model.setChannels({{.id = 10, .name = "a"}, {.id = 11, .name = "b"}});
        c.model.setRoomSnapshot({{10, room(kNow - 5'000, {listed("p9", "Carol")})}});
        c.model.setSelection(1, -1);
        participants.upsert(
            {.key = "u:42", .user = {.id = std::nullopt, .username = handlers::Username{"alice"}}, .self = true});
        participants.upsert({.key = "u:7", .user = {.id = std::nullopt, .username = handlers::Username{"bob"}}});

        c.model.setCall(VoiceChannels::CallPlace{.serverId = 1, .channelId = 10, .participants = &participants});
        QVERIFY(c.at(10, "joined").toBool());
        QVERIFY(!c.at(11, "joined").toBool());
        QCOMPARE(c.members(10), static_cast<QAbstractItemModel*>(&participants));
        QCOMPARE(c.count(10), 2);
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:05"));

        c.model.setCall(VoiceChannels::CallPlace{.serverId = 1, .channelId = 10, .participants = &participants});
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:05"));

        participants.upsert({.key = "u:8", .user = {.id = std::nullopt, .username = handlers::Username{"carol"}}});
        QCOMPARE(c.count(10), 3);
        participants.remove("u:7");
        participants.remove("u:8");
        QCOMPARE(c.count(10), 1);

        c.model.setSelection(2, -1);
        QVERIFY(!c.at(10, "joined").toBool());
        QCOMPARE(c.count(10), 1);
        QCOMPARE(c.member(10, 0, "label").toString(), QStringLiteral("Carol"));
        c.model.setSelection(1, -1);
        QVERIFY(c.at(10, "joined").toBool());

        c.model.setCall(std::nullopt);
        QVERIFY(!c.at(10, "joined").toBool());
        QCOMPARE(c.members(10)->rowCount(), 1);
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:05"));
        participants.upsert({.key = "u:9", .user = {.id = std::nullopt, .username = handlers::Username{"dave"}}});
        QCOMPARE(c.count(10), 1);

        c.model.setRoomSnapshot({{10, room(kNow, {})}});
        QCOMPARE(c.count(10), 0);
        QVERIFY(c.at(10, "elapsed").toString().isEmpty());
        c.model.setRoomSnapshot({{10, room(kNow, {listed("p10", "Dave")})}});
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:00"));
    }

    void joinedCallWaitsForApiRoomStart() {
        Channels c;
        Participants participants;
        c.model.setChannels({{.id = 10, .name = "a"}});
        participants.upsert(
            {.key = "u:42", .user = {.id = std::nullopt, .username = handlers::Username{"alice"}}, .self = true});
        c.model.setCall(VoiceChannels::CallPlace{.serverId = 1, .channelId = 10, .participants = &participants});
        QVERIFY(c.at(10, "elapsed").toString().isEmpty());

        c.model.setRoomSnapshot({{10, room(kNow - 1'000, {listed("p9", "Bob")})}});
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:01"));
    }

    void knownCallStartShowsImmediatelyBeforeGatewayAndRoster() {
        Channels c;
        c.now = 1'000;
        Participants participants;
        c.model.setChannels({{.id = 10, .name = "a"}});
        c.model.setSelection(1, 10);
        c.model.setCall(VoiceChannels::CallPlace{.serverId = 1,
                                                 .channelId = 10,
                                                 .participants = &participants,
                                                 .roomElapsedMs = 125'000});
        QCOMPARE(c.count(10), 0);
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:02:05"));

        c.now += 2'000;
        QTRY_COMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:02:07"));
        c.model.setCall(VoiceChannels::CallPlace{.serverId = 1,
                                                 .channelId = 10,
                                                 .participants = &participants,
                                                 .roomElapsedMs = 0});
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:02:07"));
        c.model.setSelection(2, 10);
        QVERIFY(c.at(10, "elapsed").toString().isEmpty());
        c.model.setSelection(1, 10);
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:02:07"));
        c.model.setCall(std::nullopt);
        QVERIFY(c.at(10, "elapsed").toString().isEmpty());
        c.model.setCall(VoiceChannels::CallPlace{.serverId = 1,
                                                 .channelId = 10,
                                                 .participants = &participants,
                                                 .roomElapsedMs = 0});
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:00"));
    }

    void listedClockKeepsPriorityOverTheJoiningCallsStart() {
        Channels c;
        Participants participants;
        c.model.setChannels({{.id = 10, .name = "a"}});
        c.model.setSelection(1, 10);
        c.model.setRoomSnapshot({{10, room(kNow - 90'000, {listed("u:7", "Bob")})}});
        c.model.setCall(VoiceChannels::CallPlace{.serverId = 1,
                                                 .channelId = 10,
                                                 .participants = &participants,
                                                 .roomElapsedMs = 0});
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:01:30"));
        c.now += 2'000;
        QTRY_COMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:01:32"));
    }

    void theSessionShowsKnownStartWhileConnectingBeforeGatewayPresence() {
        SessionChannels h;
        QVERIFY(h.ready());
        h.session->directory()->selectChannel(10);
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        QCOMPARE(h.count(10), 0);
        const qint64 startedAt = QDateTime::currentMSecsSinceEpoch() - 125'000;
        h.calls.simulateState(call->id(), driscord::call::Connecting{}, startedAt);
        QTRY_VERIFY(h.at(10, "elapsed").toString().startsWith(QStringLiteral("00:02:0")));
        QCOMPARE(call->state(), Call::State::Connecting);
        QVERIFY(h.channels()->rooms().isEmpty());
        QCOMPARE(h.count(10), 0);
        h.calls.simulateConnected(call->id(), startedAt);
        QTRY_COMPARE(call->state(), Call::State::Connected);
        QVERIFY(h.at(10, "elapsed").toString().startsWith(QStringLiteral("00:02:0")));
        h.calls.simulateSelf(call->id());
        QTRY_COMPARE(h.count(10), 1);
        QVERIFY(h.channels()->rooms().isEmpty());
        QVERIFY(h.at(10, "elapsed").toString().startsWith(QStringLiteral("00:02:0")));
    }

    void joiningKeepsTheListedRoomUntilTheCallHasParticipants() {
        Channels c;
        Participants participants;
        c.model.setChannels({{.id = 10, .name = "a"}});
        c.model.setSelection(1, 10);
        c.model.setRoomSnapshot({{10, room(kNow - 90'000, {listed("u:7", "Bob")})}});
        auto* listedMembers = c.members(10);
        QSignalSpy changed(&c.model, &QAbstractItemModel::dataChanged);

        c.model.setCall(VoiceChannels::CallPlace{.serverId = 1, .channelId = 10, .participants = &participants});
        QVERIFY(c.at(10, "joined").toBool());
        QCOMPARE(c.members(10), listedMembers);
        QCOMPARE(c.count(10), 1);
        QCOMPARE(c.member(10, 0, "label").toString(), QStringLiteral("Bob"));
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:01:30"));
        QCOMPARE(rolesOf(changed.first()), roleIds(c.model, {"joined"}));

        c.now += 2'000;
        QTRY_COMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:01:32"));
        participants.upsert({.key = "u:7", .user = {.username = handlers::Username{"bob"}}});
        QCOMPARE(c.members(10), static_cast<QAbstractItemModel*>(&participants));
        QCOMPARE(c.count(10), 1);
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:01:32"));

        participants.remove("u:7");
        QCOMPARE(c.members(10), listedMembers);
        QCOMPARE(c.count(10), 1);
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:01:32"));
        c.model.setRoomSnapshot({{10, room(kNow - 90'000, {})}});
        QCOMPARE(c.count(10), 0);
        QVERIFY(c.at(10, "elapsed").toString().isEmpty());
    }

    void selectedIsTheDirectorysChannel() {
        Channels c;
        c.model.setChannels({{.id = 10, .name = "a"}, {.id = 11, .name = "b"}});
        QSignalSpy changed(&c.model, &QAbstractItemModel::dataChanged);
        c.model.setSelection(1, 11);
        QVERIFY(!c.at(10, "selected").toBool());
        QVERIFY(c.at(11, "selected").toBool());
        QCOMPARE(changed.count(), 1);
        QCOMPARE(rolesOf(changed.first()), roleIds(c.model, {"selected"}));
        c.model.setSelection(1, 10);
        QVERIFY(c.at(10, "selected").toBool());
        QVERIFY(!c.at(11, "selected").toBool());
    }

    void theElapsedTimeTicks() {
        Channels c;
        c.model.setChannels({{.id = 10, .name = "a"}});
        c.model.setRoomSnapshot({{10, room(kNow - 59'000, {listed("p9", "Bob")})}});
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:59"));
        QSignalSpy changed(&c.model, &QAbstractItemModel::dataChanged);
        c.now += 2'000;
        QTRY_COMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:01:01"));
        QCOMPARE(rolesOf(changed.first()), roleIds(c.model, {"elapsed"}));
    }

    void theSessionsListFollowsItsParts() {
        SessionChannels h;
        h.presence = {{.channel_id = handlers::ChannelId{11},
                       .elapsed_ms = 60'000,
                       .peers = {{.id = handlers::PeerId{"p9"},
                                  .user = test_support::user(7, "bob", 1, "Bob B"),
                                  .voice = handlers::VoiceMode::Muted,
                                  .publishing = {}}}}};
        QVERIFY(h.ready());
        QAbstractItemModelTester tester(h.channels(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(h.channels()->rowCount(), 2);
        QCOMPARE(h.at(10, "name").toString(), QStringLiteral("a"));
        QCOMPARE(h.at(11, "name").toString(), QStringLiteral("b"));
        QTRY_COMPARE(h.count(11), 1);
        QVERIFY(h.at(11, "elapsed").toString().startsWith(QStringLiteral("00:01:")));
        auto* bob = qobject_cast<QAbstractItemModel*>(h.at(11, "members").value<QObject*>());
        QTRY_COMPARE(bob->index(0, 0).data(bob->roleNames().key("label")).toString(), QStringLiteral("Bob B"));
        QCOMPARE(bob->index(0, 0).data(bob->roleNames().key("userId")).toInt(), 7);
        QCOMPARE(bob->index(0, 0).data(bob->roleNames().key("key")).toString(), QStringLiteral("p9"));

        h.session->directory()->selectChannel(10);
        QVERIFY(h.at(10, "selected").toBool());

        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        QVERIFY(h.at(10, "joined").toBool());
        auto* listedMembers = h.at(10, "members").value<QObject*>();
        QVERIFY(listedMembers != call->participants());
        h.calls.simulateConnected(call->id());
        QCOMPARE(h.at(10, "members").value<QObject*>(), listedMembers);
        h.calls.simulateSelf(call->id());
        QTRY_COMPARE(h.at(10, "members").value<QObject*>(), static_cast<QObject*>(call->participants()));
        h.calls.simulatePeer(call->id(), "u:7", "bob", 7);
        QVERIFY(h.at(10, "elapsed").toString().isEmpty());
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = test_support::room(10, {test_support::user(7, "bob")}, 90'000)}});
        QTRY_COMPARE(h.count(10), 2);
        const auto elapsed = h.at(10, "elapsed").toString();
        QVERIFY(elapsed.startsWith(QStringLiteral("00:01:3")));

        h.session->leaveCall();
        QVERIFY(!h.at(10, "joined").toBool());
        QCOMPARE(h.count(10), 1);
        QCOMPARE(h.at(10, "elapsed").toString(), elapsed);
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = handlers::ChannelId{10}, .elapsed_ms = 0, .peers = {}}}});
        QCOMPARE(h.count(10), 0);
        QVERIFY(h.at(10, "elapsed").toString().isEmpty());

        h.session->directory()->selectServer(2);
        QCOMPARE(h.channels()->rowCount(), 0);
        h.sendDocument(2);
        QCOMPARE(h.channels()->rowCount(), 1);
        QCOMPARE(h.at(20, "name").toString(), QStringLiteral("w"));
    }

    void elapsedTickerSkipsUnchangedSecondsAndHandlesDestroyedParticipants() {
        Channels c;
        c.model.setChannels({{10, QStringLiteral("Voice"), {}}}, 1, -1);
        auto participants = std::make_unique<RecordModel>(QList<QByteArray>{"id", "label"});
        participants->setRecords({QVariantMap{{"id", "u:1"}, {"label", "Alice"}}});
        c.model.setCall(VoiceChannels::CallPlace{
            .serverId = 1,
            .channelId = 10,
            .participants = participants.get(),
            .roomElapsedMs = 5000,
        });
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:05"));

        auto* ticker = c.model.findChild<QTimer*>();
        QVERIFY(ticker);
        QVERIFY(ticker->isActive());

        QSignalSpy dataChanged(&c.model, &QAbstractItemModel::dataChanged);
        // Same second: tick should be a no-op with zero dataChanged emissions.
        QMetaObject::invokeMethod(ticker, "timeout");
        QCOMPARE(dataChanged.count(), 0);

        // Next second: only the elapsed role updates.
        c.now += 1000;
        QMetaObject::invokeMethod(ticker, "timeout");
        QCOMPARE(dataChanged.count(), 1);
        QCOMPARE(rolesOf(dataChanged.takeFirst()), roleIds(c.model, {"elapsed"}));
        QCOMPARE(c.at(10, "elapsed").toString(), QStringLiteral("00:00:06"));

        // Destroying the external participants model must cleanly rebuild without dangling pointers.
        participants.reset();
        QVERIFY(!c.at(10, "joined").toBool());
        QVERIFY(c.at(10, "elapsed").toString().isEmpty());
        QVERIFY(!ticker->isActive());
    }
};

QTEST_MAIN(TestVoiceChannels)
#include "test_voice_channels.moc"
