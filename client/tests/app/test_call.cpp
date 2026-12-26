#include "app/NetworkWatcher.h"

struct NetworkWatcherTestPeer {
    static int timerInterval(const NetworkWatcher& w) { return w.m_timer.interval(); }
    static bool timerActive(const NetworkWatcher& w) { return w.m_timer.isActive(); }
    static bool coalesceActive(const NetworkWatcher& w) { return w.m_coalesce.isActive(); }
    static void scheduleBurst(NetworkWatcher& w) { w.scheduleCoalescedPoll(); }
    static void triggerFallback(NetworkWatcher& w) { w.fallbackToPolling(); }
};
#include "app/Notices.h"
#include "calls/Call.h"
#include "calls/Participants.h"
#include "calls/VoiceMode.h"
#include "data/Directory.h"
#include "data/UserDirectory.h"
#include "data/VoiceRooms.h"
#include "session/Profile.h"
#include "session/Session.h"
#include "support/fake_call_backend.h"
#include "support/session_harness.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHostAddress>
#include <QPointer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

#include <algorithm>

using test_support::HttpRequest;
using State = Call::State;
namespace core = driscord::call;

namespace {

    struct CallHarness : test_support::SessionHarness {
        Call* call() const { return session->call(); }

        bool joined(int channelId = 10) {
            session->joinVoiceChannel(session->directory()->selectedServerId(), channelId);
            if (!call())
                return false;
            calls.simulateConnected(call()->id());
            return QTest::qWaitFor([this] { return call() && call()->state() == State::Connected; },
                                   test_support::kHarnessWaitMs);
        }

        int rows() const { return call()->participants()->rowCount(); }
        QVariant at(int row, int role) const { return call()->participants()->index(row, 0).data(role); }
    };

} // namespace

class TestCall : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("call-test");
    }

    void init() { session_storage::clear(); }

    void aJoinIsTheControllers() {
        CallHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        QVERIFY(h.call());
        QCOMPARE(h.calls.log, QStringList{QStringLiteral("join:1:10")});
        QCOMPARE(h.calls.joins.value(0).serverId.value, std::int64_t(1));
        QVERIFY(h.calls.joins.value(0).user.id == handlers::UserId{42});
        QCOMPARE(h.calls.joins.value(0).user.username.value, std::string("alice"));
        QCOMPARE(h.call()->state(), State::Connecting);
        QCOMPARE(h.call()->property("serverId").toInt(), 1);
        QCOMPARE(h.call()->property("channelId").toInt(), 10);
        QVERIFY(!h.call()->connected());
        QCOMPARE(h.call()->roomStartedAtMs(), -1.0);
    }

    void channelMediaIsForwardedOnJoinAndWhenTheDirectoryChanges() {
        CallHarness h;
        auto home = h.documents.value(1);
        home.channels[0].media = handlers::ChannelMedia{.voice_bitrate = 32,
                                                        .stream_audio_bitrate = 96,
                                                        .stream_max_bitrate = std::nullopt,
                                                        .stream_max_height = 720,
                                                        .stream_max_fps = std::nullopt};
        h.documents.insert(1, home);
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        QVERIFY(h.calls.mediaLog.contains(QStringLiteral("media:1:32:96:0:720:0")));
        QCOMPARE(h.call()->streamMaxHeight(), 720);
        QCOMPARE(h.call()->streamMaxFps(), 0);

        home.channels[0].media = handlers::ChannelMedia{.voice_bitrate = 32,
                                                        .stream_audio_bitrate = 96,
                                                        .stream_max_bitrate = 4000,
                                                        .stream_max_height = std::nullopt,
                                                        .stream_max_fps = 60};
        home.version += 1;
        h.documents.insert(1, home);
        h.sendDocument(1);
        QTRY_VERIFY(h.calls.mediaLog.contains(QStringLiteral("media:1:32:96:4000:0:60")));
        QCOMPARE(h.call()->streamMaxHeight(), 0);
        QCOMPARE(h.call()->streamMaxFps(), 60);

        const auto sent = h.calls.mediaLog.size();
        h.sendDocument(1);
        QTest::qWait(50);
        QCOMPARE(h.calls.mediaLog.size(), sent);
    }

    void aChannelThatIsGoneIsNotJoined() {
        CallHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 99);
        QVERIFY(!h.call());
        QVERIFY(h.calls.log.isEmpty());
        QVERIFY(!h.notices.text().isEmpty());
    }

    void switchingChannelsKeepsTheNewSession() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        const QPointer<Call> old = h.call();
        const auto oldId = old->id();
        h.calls.simulatePeer(oldId, "u:7");
        QTRY_COMPARE(h.rows(), 1);

        h.calls.simulatePeer(oldId, "u:8");
        h.calls.log.clear();
        QSignalSpy changed(h.session.get(), &Session::callChanged);
        h.session->joinVoiceChannel(1, 11);

        QVERIFY(h.call() != old);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(h.call()->channelId().value, std::int64_t(11));
        QCOMPARE(h.calls.log, (QStringList{QStringLiteral("leave:1"), QStringLiteral("join:2:11")}));
        QTest::qWait(50);
        QCOMPARE(h.call()->state(), State::Connecting);
        QCOMPARE(h.rows(), 0);

        h.calls.simulateConnected(h.call()->id());
        QTRY_COMPARE(h.call()->state(), State::Connected);
        QTRY_VERIFY(old.isNull());
        QVERIFY(h.notices.text().isEmpty());
        QCOMPARE(h.call()->channelId().value, std::int64_t(11));
    }

    void clickingTheJoinedChannelKeepsTheCall() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        h.calls.log.clear();

        h.session->joinVoiceChannel(1, 10);
        QCOMPARE(h.call(), call);
        QCOMPARE(h.calls.log, QStringList{QStringLiteral("retryNow:1")});
    }

    void clickingTheOpenServerKeepsTheCall() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        h.calls.simulatePeer(call->id(), "u:7");
        QTRY_COMPARE(h.rows(), 1);
        h.calls.log.clear();

        h.session->directory()->selectServer(1);
        QTest::qWait(100);
        QCOMPARE(h.call(), call);
        QCOMPARE(call->channelId().value, std::int64_t(10));
        QCOMPARE(call->state(), State::Connected);
        QCOMPARE(h.directory()->voiceChannels().size(), qsizetype(2));
        QCOMPARE(h.rows(), 1);
        QVERIFY(h.calls.log.isEmpty());
    }

    void switchingServersKeepsTheCall() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        h.calls.log.clear();

        QVERIFY(h.openServer(2, 1));
        QVERIFY(h.directory()->core().voice_channel_ids() == std::vector{handlers::ChannelId{20}});
        QTest::qWait(50);
        QCOMPARE(h.call(), call);
        QCOMPARE(call->state(), State::Connected);
        QCOMPARE(call->serverId().value, std::int64_t(1));
        QCOMPARE(call->channelId().value, std::int64_t(10));
        QCOMPARE(call->property("serverId").toInt(), 1);
        QCOMPARE(call->property("channelId").toInt(), 10);

        QVERIFY(h.openServer(1, 2));
        QCOMPARE(h.call(), call);
        QVERIFY(h.calls.log.isEmpty());
    }

    void callShowsItsOwnServerAndChannel() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        QCOMPARE(call->serverName(), QStringLiteral("Home"));
        QCOMPARE(call->channelName(), QStringLiteral("a"));

        QVERIFY(h.openServer(2, 1));
        QTRY_COMPARE(h.directory()->selectedServerName(), QStringLiteral("Work"));
        QCOMPARE(call->serverName(), QStringLiteral("Home"));
        QCOMPARE(call->channelName(), QStringLiteral("a"));

        QVERIFY(h.openServer(1, 2));
        QSignalSpy names(call, &Call::namesChanged);
        auto renamed = h.documents.value(1);
        renamed.channels[0].name = "lounge";
        renamed.version = 2;
        h.documents.insert(1, renamed);
        h.sendDocument(1);
        QTRY_COMPARE(call->channelName(), QStringLiteral("lounge"));
        QCOMPARE(call->serverName(), QStringLiteral("Home"));
        QVERIFY(names.count() >= 1);

        renamed.name = "House";
        renamed.version = 3;
        h.documents.insert(1, renamed);
        h.gateway.frame(handlers::ServerFrame{handlers::ServersFrame{
            .servers = {test_support::summaryOf(renamed), test_support::summaryOf(h.documents.value(2))}}});
        QTRY_COMPARE(call->serverName(), QStringLiteral("House"));
    }

    void callEndsWhenItsServerGoes() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        QVERIFY(h.openServer(2, 1));
        h.calls.log.clear();

        h.gateway.frame(std::string(R"({"type":"servers","servers":"none"})"));
        QTest::qWait(100);
        QVERIFY(h.call());
        QVERIFY(h.calls.log.isEmpty());

        h.gateway.frame(
            handlers::ServerFrame{handlers::ServersFrame{.servers = {test_support::summaryOf(h.documents.value(2))}}});
        QTRY_VERIFY(!h.call());
        QCOMPARE(h.calls.log, QStringList{QStringLiteral("leave:1")});
        // No error about the call: only the news that the server is gone.
        QCOMPARE(h.notices.text(), QStringLiteral("You were removed from Home"));
        QCOMPARE(h.notices.kind(), Notices::Kind::Info);
        QCOMPARE(h.session->directory()->selectedServerId(), 2);
    }

    void endingTheSessionLeavesTheCall() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        const QPointer<Call> call = h.call();
        h.calls.log.clear();

        h.session->end();
        QVERIFY(!h.call());
        QCOMPARE(h.calls.log, (QStringList{QStringLiteral("roomPreview:"), QStringLiteral("leave:1")}));
        QTRY_VERIFY(call.isNull());
        QVERIFY(h.notices.text().isEmpty());

        h.session->end();
        h.session->joinVoiceChannel(1, 10);
        QVERIFY(!h.call());
        QCOMPARE(h.calls.log.size(), 2);
    }

    void leavingEndsTheCall() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        const QPointer<Call> call = h.call();
        h.calls.log.clear();

        h.session->leaveCall();
        QVERIFY(!h.call());
        QCOMPARE(h.calls.log, QStringList{QStringLiteral("leave:1")});
        QTRY_VERIFY(call.isNull());
        QVERIFY(h.notices.text().isEmpty());
    }

    void anEndSaysWhy_data() {
        QTest::addColumn<int>("reason");
        QTest::addColumn<QString>("notice");
        QTest::newRow("replaced") << static_cast<int>(core::EndReason::SessionReplaced)
                                  << QStringLiteral("somewhere else");
        QTest::newRow("not allowed") << static_cast<int>(core::EndReason::NoLongerAllowed)
                                     << QStringLiteral("no longer join");
        QTest::newRow("no token") << static_cast<int>(core::EndReason::TokenUnavailable) << QStringLiteral("renew");
        QTest::newRow("afk") << static_cast<int>(core::EndReason::Afk) << QStringLiteral("AFK");
    }
    void anEndSaysWhy() {
        QFETCH(int, reason);
        QFETCH(QString, notice);
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        QSignalSpy ended(h.call(), qOverload<core::EndReason>(&Call::ended));
        bool disconnectedOnEnd = false;
        auto* activeCall = h.call();
        connect(activeCall, qOverload<core::EndReason>(&Call::ended), this, [&] {
            disconnectedOnEnd = !activeCall->connected() && activeCall->state() == State::Ended;
        });
        QSignalSpy changed(h.session.get(), &Session::callChanged);

        h.calls.simulateEnded(h.call()->id(), static_cast<core::EndReason>(reason));
        QTRY_VERIFY(!h.call());
        QCOMPARE(changed.count(), 1);
        QCOMPARE(ended.count(), 1);
        QVERIFY(disconnectedOnEnd);
        QVERIFY2(h.notices.text().contains(notice), qPrintable(h.notices.text()));
    }

    void tileGeometryReachesTheBackend() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        QObject tile;
        h.call()->setTileViewport(&tile, QmlTileKind::Participant, QStringLiteral("u:7"), 640, 360);
        QCOMPARE(h.calls.viewports.size(), size_t{1});
        const auto& view = h.calls.viewports.back();
        QCOMPARE(view.id, reinterpret_cast<uintptr_t>(&tile));
        QCOMPARE(view.key, std::string("u:7"));
        QCOMPARE(view.width, 640);
        QCOMPARE(view.height, 360);
    }

    void pictureInPictureValidatesSelectionAndKeepsNavigationCleanupSeparateFromStop() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined());
        auto* call = h.call();
        core::ParticipantView peer{.key = "u:7", .stream = core::Stream::Watched};
        h.calls.simulateRow(call->id(), peer);
        QTRY_COMPARE(h.rows(), 1);
        h.calls.log.clear();
        call->setPictureInPictureKey(QStringLiteral("missing"));
        QVERIFY(call->pictureInPictureKey().isEmpty());
        call->setPictureInPictureKey(QStringLiteral("u:7"));
        QCOMPARE(call->pictureInPictureKey(), QStringLiteral("u:7"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("watch:1:u:7:Pin"));
        h.calls.log.clear();
        call->leaveStreams();
        QVERIFY(h.calls.log.isEmpty());
        call->setPictureInPictureKey({});
        QCOMPARE(h.calls.log.last(), QStringLiteral("watch:1:u:7:Unpin"));
        call->setPictureInPictureKey(QStringLiteral("u:7"));
        call->leaveStream(QStringLiteral("u:7"));
        QVERIFY(call->pictureInPictureKey().isEmpty());
        QCOMPARE(h.calls.log.last(), QStringLiteral("watch:1:u:7:Leave"));
        call->setPictureInPictureKey(QStringLiteral("u:7"));
        peer.stream = core::Stream::Off;
        h.calls.simulateRow(call->id(), peer);
        QTRY_VERIFY(call->pictureInPictureKey().isEmpty());
    }

    void previewRequestsFollowTheirOwnerLifetime() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        auto owner = std::make_unique<QObject>();
        const auto ownerId = QString::number(reinterpret_cast<uintptr_t>(owner.get()));
        call->setStreamPreview(nullptr, QStringLiteral("u:7"));
        call->setStreamPreview(owner.get(), QStringLiteral("u:7"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("preview:1:%1:u:7").arg(ownerId));
        call->setStreamPreview(owner.get(), QStringLiteral("u:8"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("preview:1:%1:u:8").arg(ownerId));
        call->joinStream(QStringLiteral("u:8"));
        owner.reset();
        QCOMPARE(h.calls.log.last(), QStringLiteral("preview:1:%1:").arg(ownerId));
        QCOMPARE(h.calls.log.count(QStringLiteral("watch:1:u:8:Switch")), 1);
        call->openStream(QStringLiteral("u:8"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("openStream:1:u:8"));
        QObject cleared;
        call->setStreamPreview(&cleared, QStringLiteral("u:7"));
        call->setStreamPreview(&cleared, {});
        const auto count = h.calls.log.size();
        call->setStreamPreview(&cleared, {});
        QCOMPARE(h.calls.log.size(), count);
    }

    void theCallMirrorsItsState() {
        CallHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.call();
        QSignalSpy changed(call, &Call::stateChanged);

        const qint64 startedAt = QDateTime::currentMSecsSinceEpoch() - 90'000;
        h.calls.simulateConnected(call->id(), startedAt);
        QTRY_COMPARE(call->state(), State::Connected);
        QVERIFY(call->connected());
        QCOMPARE(call->roomStartedAtMs(), static_cast<double>(startedAt));
        QCOMPARE(changed.count(), 1);

        h.calls.simulateState(call->id(), core::Reconnecting{core::Retry::Lost, 1}, startedAt);
        QTRY_COMPARE(call->state(), State::Reconnecting);
        QVERIFY(!call->connected());
        QCOMPARE(call->roomStartedAtMs(), static_cast<double>(startedAt));

        h.calls.simulateConnected(call->id() + 1);
        h.calls.simulatePeer(call->id() + 1, "u:9");
        QTest::qWait(50);
        QCOMPARE(call->state(), State::Reconnecting);
        QCOMPARE(h.rows(), 0);
    }

    void theRoomIsTheCoresRows() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        const auto id = call->id();
        h.calls.simulatePeer(id, "u:7", "bob", 7, handlers::VoiceMode::Muted, core::Stream::Live, true);
        h.calls.simulateSelf(id);
        QTRY_COMPARE(h.rows(), 2);
        QVERIFY(h.at(0, Participants::IsYouRole).toBool());
        QCOMPARE(h.at(0, Participants::KeyRole).toString(), QStringLiteral("u:42"));
        QCOMPARE(h.at(1, Participants::KeyRole).toString(), QStringLiteral("u:7"));
        QCOMPARE(h.at(1, Participants::VoiceRole).value<VoiceMode::Value>(), VoiceMode::Muted);
        QVERIFY(h.at(1, Participants::StreamingRole).toBool());
        QVERIFY(!h.at(1, Participants::WatchingRole).toBool());
        QVERIFY(h.at(1, Participants::CameraRole).toBool());

        call->joinStream(QStringLiteral("u:7"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("watch:1:u:7:Switch"));
        call->watchAlongside(QStringLiteral("u:7"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("watch:1:u:7:Add"));
        h.calls.simulatePeer(id, "u:7", "bob", 7, handlers::VoiceMode::Active, core::Stream::Watched, false);
        QTRY_VERIFY(h.at(1, Participants::WatchingRole).toBool());
        QCOMPARE(h.rows(), 2);
        QCOMPARE(h.at(1, Participants::VoiceRole).value<VoiceMode::Value>(), VoiceMode::Active);
        QVERIFY(!h.at(1, Participants::CameraRole).toBool());
        call->leaveStream(QStringLiteral("u:7"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("watch:1:u:7:Leave"));

        h.calls.simulateLeft(id, "u:7");
        QTRY_COMPARE(h.rows(), 1);
        QVERIFY(!call->participants()->contains(QStringLiteral("u:7")));
    }

    void aJoinNamesThePeer() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        h.calls.simulatePeer(h.call()->id(), "u:7", "bob", 7, handlers::VoiceMode::Muted);
        h.calls.simulatePeer(h.call()->id(), "p:9");
        QTRY_COMPARE(h.rows(), 2);
        QCOMPARE(h.at(0, Participants::VoiceRole).value<VoiceMode::Value>(), VoiceMode::Muted);
        QTRY_COMPARE(h.at(0, Participants::LabelRole).toString(), QStringLiteral("Bob B"));
        QVERIFY(h.at(0, Participants::AvatarUrlRole).toString().endsWith(QStringLiteral("/users/7/avatar?v=1")));
        h.gateway.frame(handlers::ServerFrame{handlers::UserFrame{.user = test_support::user(7, "bob", 2, "Robert")}});
        QCOMPARE(h.at(0, Participants::LabelRole).toString(), QStringLiteral("Robert"));
        QCOMPARE(h.at(1, Participants::LabelRole).toString(), QStringLiteral("p:9"));
    }

    void switchingChannelsInsertsKnownAvatarsBeforeNotifyingViews_data() {
        QTest::addColumn<bool>("self");
        QTest::newRow("cached peer") << false;
        QTest::newRow("our profile") << true;
    }

    void switchingChannelsInsertsKnownAvatarsBeforeNotifyingViews() {
        QFETCH(bool, self);
        CallHarness h;
        QVERIFY(h.ready());
        const auto cached = h.session->users()->user(handlers::UserId{7});
        QVERIFY(cached.has_value());
        const QString avatar =
            self ? h.session->profile()->avatarUrl() : cached->value(QStringLiteral("avatarUrl")).toString();
        const QString label = self ? h.session->profile()->displayName() : QStringLiteral("Bob B");
        QVERIFY(!avatar.isEmpty());
        for (const int channel : {10, 11}) {
            QVERIFY(h.joined(channel));
            auto* participants = h.call()->participants();
            auto* tiles = h.call()->tiles();
            QStringList participantAvatars;
            QStringList tileAvatars;
            const auto participantConnection =
                connect(participants, &Participants::rowsInserted, this, [&](const QModelIndex&, int first, int last) {
                    for (int row = first; row <= last; ++row) {
                        participantAvatars.append(
                            participants->index(row).data(Participants::AvatarUrlRole).toString());
                        QCOMPARE(participants->index(row).data(Participants::LabelRole).toString(), label);
                    }
                });
            const auto tileConnection =
                connect(tiles, &Tiles::rowsInserted, this, [&](const QModelIndex&, int first, int last) {
                    for (int row = first; row <= last; ++row)
                        tileAvatars.append(tiles->index(row).data(Participants::AvatarUrlRole).toString());
                });
            if (self)
                h.calls.simulateSelf(h.call()->id(), "u:42", handlers::VoiceMode::Active, core::Stream::Live);
            else
                h.calls.simulatePeer(h.call()->id(), "u:7", "bob", 7, handlers::VoiceMode::Active, core::Stream::Live);
            QTRY_COMPARE(h.rows(), 1);
            QCOMPARE(participantAvatars, QStringList{avatar});
            QCOMPARE(tileAvatars, (QStringList{avatar, avatar}));
            disconnect(participantConnection);
            disconnect(tileConnection);
        }
    }

    void ourRowIsOurProfile() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* profile = h.session->profile();
        QTRY_VERIFY(!profile->email().isEmpty());
        h.calls.simulateSelf(h.call()->id(), "u:42", handlers::VoiceMode::Deafened, core::Stream::Live, true);
        QTRY_COMPARE(h.rows(), 1);
        QCOMPARE(h.at(0, Participants::LabelRole).toString(), profile->displayName());
        QCOMPARE(h.at(0, Participants::VoiceRole).value<VoiceMode::Value>(), VoiceMode::Deafened);
        QVERIFY(h.at(0, Participants::StreamingRole).toBool());
        QVERIFY(h.at(0, Participants::CameraRole).toBool());

        profile->updateDisplayName(QStringLiteral("Al"));
        QTRY_COMPARE(h.at(0, Participants::LabelRole).toString(), profile->displayName());
    }

    void theFocusIsTheControllers() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        const auto id = call->id();
        h.calls.simulatePeer(id, "u:7", "bob", 7, handlers::VoiceMode::Active, core::Stream::Live);
        QTRY_COMPARE(h.rows(), 1);
        QCOMPARE(call->focusKey(), QString());
        QCOMPARE(call->tiles()->focusedRow(), -1);

        call->toggleFocus(QmlTileKind::Stream, QStringLiteral("u:7"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("focus:1:Stream:u:7"));
        call->toggleFocus(QmlTileKind::Participant, QStringLiteral("u:7"));
        QCOMPARE(h.calls.log.last(), QStringLiteral("focus:1:Participant:u:7"));
        call->clearFocus();
        QCOMPARE(h.calls.log.last(), QStringLiteral("unfocus:1"));

        QSignalSpy focusChanged(call, &Call::focusChanged);
        h.calls.simulateFocus(id, core::StreamFocus{.key = "u:7", .phase = core::StreamFocus::Phase::Live});
        QTRY_COMPARE(call->focusKey(), QStringLiteral("u:7"));
        QVERIFY(!call->focusEnded());
        QCOMPARE(call->tiles()->focusedRow(), 1);
        QCOMPARE(call->tiles()->index(1, 0).data(Participants::KindRole).value<QmlTileKind::Value>(),
                 QmlTileKind::Stream);

        h.calls.simulateFocus(id, core::StreamFocus{.key = "u:7", .phase = core::StreamFocus::Phase::Ended});
        QTRY_VERIFY(call->focusEnded());
        QCOMPARE(call->tiles()->focusedRow(), 1);

        h.calls.simulateFocus(id + 1, core::ParticipantFocus{.key = "u:7"});
        h.calls.simulateFocus(id, core::ParticipantFocus{.key = "u:7"});
        QTRY_VERIFY(!call->focusEnded());
        QCOMPARE(call->tiles()->focusedRow(), 0);
        QCOMPARE(focusChanged.count(), 3);

        h.calls.simulateFocus(id, core::NoFocus{});
        QTRY_COMPARE(call->focusKey(), QString());
        QCOMPARE(call->tiles()->focusedRow(), -1);
    }

    void aRejectedWatchSaysWhy() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        h.calls.simulateWatchRejected(h.call()->id(), "u:7", driscord::call::WatchRejectReason::Capacity);
        QTRY_VERIFY(h.notices.text().contains(QStringLiteral("slot")));
        h.calls.simulateWatchRejected(h.call()->id(), "u:7", driscord::call::WatchRejectReason::NotStreaming);
        QTRY_VERIFY(h.notices.text().contains(QStringLiteral("already stopped")));
    }

    void speakersFollowTheCore() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        const auto id = h.call()->id();
        h.calls.simulateSelf(id);
        h.calls.simulatePeer(id, "u:7");
        h.calls.simulateSpeaking(id, {"u:42", "u:8"});
        QTRY_VERIFY(h.at(0, Participants::SpeakingRole).toBool());
        QVERIFY(!h.at(1, Participants::SpeakingRole).toBool());

        h.calls.simulatePeer(id, "u:8");
        QTRY_COMPARE(h.rows(), 3);
        QVERIFY(h.at(2, Participants::SpeakingRole).toBool());

        h.calls.simulateSpeaking(id, {});
        QTRY_VERIFY(!h.at(0, Participants::SpeakingRole).toBool());
        QVERIFY(!h.at(2, Participants::SpeakingRole).toBool());
    }

    void statsAreTheCores() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        QCOMPARE(call->stats().value("avgRttMs").toInt(), -1);
        QSignalSpy changed(call, &Call::statsChanged);

        h.calls.simulateStats(h.call()->id(),
                              core::CallStatsSnapshot{
                                  .avg_rtt_ms = 25,
                                  .last_rtt_ms = std::nullopt,
                                  .history = {{.at_ms = 1'000, .rtt_ms = 25}, {.at_ms = 3'000, .rtt_ms = std::nullopt}},
                                  .packets_lost = 3,
                                  .remote_tracks = 2,
                              });
        QTRY_COMPARE(changed.count(), 1);
        const auto stats = call->stats();
        QCOMPARE(stats.value("avgRttMs").toInt(), 25);
        QCOMPARE(stats.value("lastRttMs").toInt(), -1);
        QCOMPARE(stats.value("packetsLost").toLongLong(), qint64(3));
        QCOMPARE(stats.value("remoteVoiceTracks").toInt(), 2);
        const auto history = stats.value("rttHistory").toList();
        QCOMPARE(history.size(), 2);
        QCOMPARE(history.at(0).toMap().value("t").toLongLong(), qint64(1'000));
        QCOMPARE(history.at(0).toMap().value("rtt").toInt(), 25);
        QCOMPARE(history.at(1).toMap().value("rtt").toInt(), -1);

        h.calls.simulateStats(h.call()->id(),
                              core::CallStatsSnapshot{
                                  .avg_rtt_ms = 25,
                                  .last_rtt_ms = std::nullopt,
                                  .history = {{.at_ms = 1'000, .rtt_ms = 25}, {.at_ms = 3'000, .rtt_ms = std::nullopt}},
                                  .packets_lost = 3,
                                  .remote_tracks = 2,
                              });
        QTest::qWait(50);
        QCOMPARE(changed.count(), 1);
    }

    void aTokenIsFreshOrRenewed() {
        CallHarness h;
        const auto first = test_support::fakeJwt(3600, QStringLiteral("first"));
        h.loginResponse = test_support::tokenResponse(first);
        const QString renewed = test_support::fakeJwt(3600, QStringLiteral("renewed"));
        h.refreshResponse = test_support::tokenResponse(renewed, QStringLiteral("ref-2"));
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        const auto id = h.call()->id();
        h.calls.log.clear();

        h.calls.simulateTokenNeeded(id, 1, driscord::api::Freshness::Fresh);
        QTRY_COMPARE(h.calls.log, QStringList{QStringLiteral("token:1:1:livekit.jwt")});

        QVERIFY(h.calls.access);
        QCOMPARE(h.calls.access->url, std::string("wss://livekit.test"));
        QCOMPARE(h.livekitRequests.size(), 1);
        QCOMPARE(h.livekitRequests.front().path, QByteArray("/servers/1/channels/10/livekit-token"));
        QCOMPARE(h.livekitRequests.front().method, QByteArray("POST"));
        QCOMPARE(h.livekitRequests.front().headers.value("authorization"), QByteArray("Bearer ") + first.toUtf8());

        h.calls.simulateTokenNeeded(id, 2, driscord::api::Freshness::Renewed);
        QTRY_COMPARE(h.calls.log.size(), 2);
        QCOMPARE(h.calls.log.last(), QStringLiteral("token:1:2:livekit.jwt"));

        QCOMPARE(h.livekitRequests.size(), 2);
        QCOMPARE(h.livekitRequests.back().headers.value("authorization"), QByteArray("Bearer ") + renewed.toUtf8());
        h.refreshResponse = {.status = 500};
        h.calls.simulateTokenNeeded(id, 3, driscord::api::Freshness::Renewed);
        QTRY_COMPARE(h.calls.log.size(), 3);
        QCOMPARE(h.calls.log.last(), QStringLiteral("token:1:3:none"));
    }

    void failedAndLateLiveKitTokenReplies() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined());
        const auto id = h.call()->id();
        h.calls.log.clear();
        h.livekitResponse = {.status = 503};
        h.calls.simulateTokenNeeded(id, 1, driscord::api::Freshness::Fresh);
        QTRY_COMPARE(h.calls.log, QStringList{QStringLiteral("token:1:1:none")});
        h.replyDelayMs = 150;
        h.livekitResponse = {.body = "{\"url\":\"wss://old.test\",\"token\":\"old\"}"};
        h.calls.simulateTokenNeeded(id, 2, driscord::api::Freshness::Fresh);
        QTRY_COMPARE(h.livekitRequests.size(), 2);
        h.replyDelayMs = 0;
        h.livekitResponse = {.body = "{\"url\":\"wss://new.test\",\"token\":\"new\"}"};
        h.calls.simulateTokenNeeded(id, 3, driscord::api::Freshness::Fresh);
        QTRY_COMPARE(h.calls.log.size(), 2);
        QCOMPARE(h.calls.access->url, std::string("wss://new.test"));
        QTest::qWait(200);
        QCOMPARE(h.calls.log.size(), 2);
        h.replyDelayMs = 100;
        h.calls.simulateTokenNeeded(id, 4, driscord::api::Freshness::Fresh);
        QTRY_COMPARE(h.livekitRequests.size(), 4);
        h.calls.simulateEnded(id, core::EndReason::Left);
        QTest::qWait(150);
        QCOMPARE(h.calls.log.size(), 2);
    }

    void pauseAndQualityFlowFromBackendToParticipantModel() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined());
        core::ParticipantView row{.key = "u:7",
                                  .user = {.id = handlers::UserId{7}},
                                  .stream = core::Stream::Watched,
                                  .camera = true,
                                  .screen_paused = true,
                                  .camera_paused = true,
                                  .connection_quality = 0};
        h.calls.simulateRow(h.call()->id(), row);
        QTRY_COMPARE(h.rows(), 1);
        QVERIFY(h.at(0, Participants::ScreenPausedRole).toBool());
        QVERIFY(h.at(0, Participants::CameraPausedRole).toBool());
        QCOMPARE(h.at(0, Participants::ConnectionQualityRole).toInt(), 0);
        row.screen_paused = false;
        row.camera_paused = false;
        row.connection_quality = 2;
        h.calls.simulateRow(h.call()->id(), row);
        QTRY_VERIFY(!h.at(0, Participants::ScreenPausedRole).toBool());
        QVERIFY(!h.at(0, Participants::CameraPausedRole).toBool());
        QCOMPARE(h.at(0, Participants::ConnectionQualityRole).toInt(), 2);
    }

    void anExpiringTokenIsRenewedFirst() {
        CallHarness h;
        h.loginResponse = test_support::tokenResponse(test_support::fakeJwt(10));
        const QString renewed = test_support::fakeJwt(3600, QStringLiteral("renewed"));
        h.refreshResponse = test_support::tokenResponse(renewed, QStringLiteral("ref-2"));
        h.refreshResponse.delayMs = 50;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        h.calls.log.clear();

        h.calls.simulateTokenNeeded(h.call()->id(), 1, driscord::api::Freshness::Fresh);
        QTRY_COMPARE(h.calls.log, QStringList{QStringLiteral("token:1:1:livekit.jwt")});
    }

    void theNetworkWatcherForwards() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* watcher = h.call()->findChild<NetworkWatcher*>();
        QVERIFY(watcher);
        h.calls.log.clear();

        emit watcher->changed();
        QCOMPARE(h.calls.log, QStringList{QStringLiteral("networkChanged:1")});
    }

    void theNetworkFingerprintIgnoresIpv6() {
        for (const auto& entry : NetworkWatcher::fingerprint())
            QCOMPARE(QHostAddress(entry.section(QLatin1Char('/'), 1)).protocol(), QAbstractSocket::IPv4Protocol);
    }

    void theNetworkWatcherUsesEventNotificationsOrCustomInterval() {
        NetworkWatcher defaultWatcher;
        QVERIFY(NetworkWatcherTestPeer::timerActive(defaultWatcher));
        if (defaultWatcher.usingNetlink()) {
            QCOMPARE(NetworkWatcherTestPeer::timerInterval(defaultWatcher), NetworkWatcher::kNetlinkReconcileMs);
            // Runtime read failure must cleanly close netlink and fall back to polling.
            NetworkWatcherTestPeer::triggerFallback(defaultWatcher);
            QVERIFY(!defaultWatcher.usingNetlink());
            QCOMPARE(NetworkWatcherTestPeer::timerInterval(defaultWatcher), driscord::client_config::kNetworkPollMs);
        } else {
            QCOMPARE(NetworkWatcherTestPeer::timerInterval(defaultWatcher), driscord::client_config::kNetworkPollMs);
        }

        // Bounded burst coalescing: repeated triggers must not indefinitely defer the coalesce timer.
        NetworkWatcher burstWatcher(nullptr, 250);
        QVERIFY(!burstWatcher.usingNetlink());
        QCOMPARE(NetworkWatcherTestPeer::timerInterval(burstWatcher), 250);
        QElapsedTimer elapsed;
        elapsed.start();
        NetworkWatcherTestPeer::scheduleBurst(burstWatcher);
        QVERIFY(NetworkWatcherTestPeer::coalesceActive(burstWatcher));
        while (NetworkWatcherTestPeer::coalesceActive(burstWatcher) && elapsed.elapsed() < 400) {
            QTest::qWait(20);
            if (NetworkWatcherTestPeer::coalesceActive(burstWatcher))
                NetworkWatcherTestPeer::scheduleBurst(burstWatcher);
        }
        QVERIFY2(!NetworkWatcherTestPeer::coalesceActive(burstWatcher),
                 "Coalesce timer was postponed past its bounded delay");
        QVERIFY(elapsed.elapsed() < 250);
    }

    void theNetworkWatcherInitializesBaselineAsynchronouslyWithoutSpuriousChange() {
        NetworkWatcher watcher(nullptr, 60000);
        QSignalSpy changed(&watcher, &NetworkWatcher::changed);
        QTest::qWait(50);
        QCOMPARE(changed.count(), 0);
    }

    void volumesAreTheControllers() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined(10));
        auto* call = h.call();
        const auto key = QStringLiteral("u:7");
        call->setPeerVolume(key, 0.5F);
        call->setStreamMuted(key, true);
        QCOMPARE(h.calls.volume(key, driscord::media::Kind::Voice), 0.5F);
        QVERIFY(h.calls.muted(key, driscord::media::Kind::Screen));
        QCOMPARE(call->peerVolume(key), 0.5F);
        QCOMPARE(call->streamVolume(key), 1.0F);
        QVERIFY(call->streamMuted(key));
        QVERIFY(!call->peerMuted(key));
        call->setPeerMuted(key, true);
        call->setStreamVolume(key, 0.25F);
        QVERIFY(call->peerMuted(key));
        QCOMPARE(call->streamVolume(key), 0.25F);
        h.calls.screenStatsValue.measured_kbps = 1200;
        QCOMPARE(call->screenStats(key).measured_kbps, 1200);
        QCOMPARE(h.calls.screenStatsAsked, QStringList{key});
    }

    void roleRightsDowngradeAndUpgradeReconnectWithoutLosingTheCall() {
        CallHarness h;
        using P = handlers::Permission;
        auto document = h.documents.value(1);
        document.owner_id = handlers::UserId{7};
        document.authorization_mode = handlers::AuthorizationMode::Roles;
        document.roles = std::vector<handlers::ServerRole>{};
        document.permissions = std::vector{P::ViewChannel, P::Connect, P::Speak, P::Video, P::Stream};
        for (auto& channel : document.channels) channel.permissions = document.permissions;
        h.documents.insert(1, document);
        QVERIFY(h.ready());
        QVERIFY(h.joined());
        const auto* original = h.call();
        QVERIFY(h.call()->canSpeak());
        h.calls.publishingPermissions.clear();
        document.channels[0].permissions = std::vector{P::ViewChannel, P::Connect};
        document.version++;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(!h.call()->canSpeak());
        QVERIFY(!h.call()->canVideo());
        QVERIFY(!h.call()->canStream());
        QCOMPARE(h.call(), original);
        QCOMPARE(h.calls.publishingPermissions.size(), 1);
        QVERIFY(h.calls.publishingPermissions.last().reconnect);
        QVERIFY(!h.calls.publishingPermissions.last().speak);
        document.channels[0].permissions = document.permissions;
        document.version++;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(h.call()->canSpeak());
        QCOMPARE(h.calls.publishingPermissions.size(), 2);
        QVERIFY(h.calls.publishingPermissions.last().reconnect);
        QVERIFY(h.calls.publishingPermissions.last().video);
        QCOMPARE(h.call(), original);
    }

    void RevokingConnectEndsTheCallAndStopsPublishing() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined());
        auto document = h.documents.value(1);
        document.owner_id = handlers::UserId{7};
        document.authorization_mode = handlers::AuthorizationMode::Roles;
        document.roles = std::vector<handlers::ServerRole>{};
        document.permissions = std::vector{handlers::Permission::ViewChannel};
        document.channels[0].permissions = document.permissions;
        document.version++;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(!h.call());
        QVERIFY(!h.calls.publishingPermissions.isEmpty());
        QVERIFY(!h.calls.publishingPermissions.last().speak);
        QVERIFY(!h.calls.publishingPermissions.last().video);
        QVERIFY(!h.calls.publishingPermissions.last().stream);
    }

    void leavingCallIgnoresTokenRequestsInFlightRepliesAndRetryBeforeEnded() {
        CallHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joined());
        const auto id = h.call()->id();
        h.calls.log.clear();

        // Start a delayed token request, then call leave() before Ended arrives.
        h.replyDelayMs = 150;
        h.livekitResponse = {.body = "{\"url\":\"wss://late.test\",\"token\":\"late\"}"};
        h.calls.simulateTokenNeeded(id, 1, driscord::api::Freshness::Fresh);
        QTRY_COMPARE(h.livekitRequests.size(), 1);

        QSignalSpy spaceTargetChanged(h.call(), &Call::spaceTargetChanged);
        h.call()->leave();
        QCOMPARE(h.calls.log, QStringList{QStringLiteral("leave:1")});

        // A new tokenNeeded or retryNow between leave() and Ended must issue no REST fetch or backend command.
        h.calls.simulateTokenNeeded(id, 2, driscord::api::Freshness::Fresh);
        h.call()->retryNow();
        QTest::qWait(220);
        QCOMPARE(h.livekitRequests.size(), 1);
        QCOMPARE(spaceTargetChanged.count(), 0);
        QCOMPARE(h.calls.log, QStringList{QStringLiteral("leave:1")});
    }
};

QTEST_MAIN(TestCall)
#include "test_call.moc"
