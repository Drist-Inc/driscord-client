#include "app/Notices.h"
#include "calls/VoiceMode.h"
#include "data/Directory.h"
#include "data/Gateway.h"
#include "data/UserDirectory.h"
#include "data/VoiceRooms.h"
#include "session/Profile.h"
#include "session/Session.h"
#include "support/session_harness.h"

#include <QBuffer>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPersistentModelIndex>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QVector>
#include <QWindow>
#include <QtEndian>

#include <algorithm>
#include <chrono>
#include <future>

using test_support::HttpRequest;
using test_support::SessionHarness;
using test_support::user;

namespace {

    bool requested(const SessionHarness& h, const QByteArray& method, const QByteArray& path) {
        return std::any_of(h.http.requests().cbegin(), h.http.requests().cend(), [&](const HttpRequest& request) {
            return request.method == method && request.path == path;
        });
    }

    test_support::HttpResponse acceptedInvite(const handlers::Server& server, std::optional<int> target) {
        return {
            .body = QByteArray::fromStdString(driscord::api::write(handlers::ContextualInviteAcceptance{
                .server = server,
                .target_channel_id = target ? driscord::api::Nullable<handlers::ChannelId>{handlers::ChannelId{*target}}
                                            : driscord::api::Nullable<handlers::ChannelId>{},
            }))};
    }

    handlers::ConfiguredServerInvite configuredInvite(const handlers::ServerInvite& invite) {
        return {.code = invite.code,
                .creator_id = invite.creator_id,
                .created_at = invite.created_at,
                .creator = invite.creator,
                .expires_at = {},
                .max_uses = {},
                .uses_count = "0",
                .target_channel_id = {},
                .status = handlers::ConfiguredServerInviteStatus::Active,
                .usage_count_since = "2026-10-12T00:00:00Z"};
    }

    QByteArray inviteCollection(const std::vector<handlers::ServerInvite>& invites) {
        handlers::ServerInviteCollection collection{.items = {}, .server_time = "2026-10-14T12:00:00Z"};
        for (const auto& invite : invites) collection.items.push_back(configuredInvite(invite));
        return QByteArray::fromStdString(driscord::api::write(collection));
    }

    handlers::PresenceRoom room(std::int64_t channel,
                                handlers::User user,
                                handlers::VoiceMode voice = handlers::VoiceMode::Active,
                                std::vector<handlers::ConnectionId> publishing = {},
                                std::int64_t elapsedMs = 60'000) {
        return {.channel_id = handlers::ChannelId{channel},
                .elapsed_ms = elapsedMs,
                .peers = {{.id = handlers::PeerId{"p9"},
                           .user = std::move(user),
                           .voice = voice,
                           .publishing = std::move(publishing)}}};
    }

    std::vector<handlers::Permission> allPermissions() {
        return {handlers::Permission::ViewChannel,
                handlers::Permission::Connect,
                handlers::Permission::Speak,
                handlers::Permission::Video,
                handlers::Permission::Stream,
                handlers::Permission::CreateInvite,
                handlers::Permission::ManageInvites,
                handlers::Permission::ManageChannels,
                handlers::Permission::ManageServer,
                handlers::Permission::ManageRoles,
                handlers::Permission::AddMembers,
                handlers::Permission::KickMembers,
                handlers::Permission::EditSpaces,
                handlers::Permission::ManageSpaceRooms,
                handlers::Permission::Administrator};
    }

    void withRoles(SessionHarness& h, handlers::AuthorizationMode mode = handlers::AuthorizationMode::Roles) {
        auto document = h.documents.value(1);
        document.owner_id = handlers::UserId{42};
        document.authorization_mode = mode;
        document.permissions = allPermissions();
        document.roles = std::vector<handlers::ServerRole>{
            {.id = handlers::RoleId{100},
             .server_id = document.id,
             .name = "@everyone",
             .position = 0,
             .permissions = {handlers::Permission::ViewChannel, handlers::Permission::Connect},
             .is_everyone = true},
            {.id = handlers::RoleId{101},
             .server_id = document.id,
             .name = "Builders",
             .position = 3,
             .hoist = true,
             .permissions = {handlers::Permission::ViewChannel}},
            {.id = handlers::RoleId{102},
             .server_id = document.id,
             .name = "Players",
             .color = "#7db7ff",
             .position = 2,
             .permissions = {handlers::Permission::ViewChannel}},
            {.id = handlers::RoleId{103},
             .server_id = document.id,
             .name = "Builders",
             .color = "#f5c56c",
             .position = 1,
             .hoist = true,
             .permissions = {handlers::Permission::ViewChannel}},
        };
        document.members[0].role_ids = std::vector{handlers::RoleId{102}};
        document.members[1].role_ids = std::vector{handlers::RoleId{101}, handlers::RoleId{102}};
        document.members.push_back({.user = user(8, "carol", 1, "Carol"),
                                    .role = handlers::Role::Member,
                                    .role_ids = std::vector{handlers::RoleId{103}}});
        document.members.push_back({.user = user(9, "dave", 1, "Dave"),
                                    .role = handlers::Role::Member,
                                    .role_ids = std::vector{handlers::RoleId{101}}});
        for (auto& channel : document.channels) channel.permissions = allPermissions();
        h.documents.insert(1, document);
        h.userPresence = {{.user_id = handlers::UserId{42}, .status = handlers::UserStatus::Online},
                          {.user_id = handlers::UserId{7}, .status = handlers::UserStatus::Online},
                          {.user_id = handlers::UserId{8}, .status = handlers::UserStatus::Online},
                          {.user_id = handlers::UserId{9}, .status = handlers::UserStatus::Offline}};
    }

    void withTextChannels(SessionHarness& h) {
        auto document = h.documents.value(1);
        document.channels.push_back(test_support::channel(12, "general", handlers::ChannelKind::Text));
        document.channels.push_back(test_support::channel(13, "news", handlers::ChannelKind::Text));
        h.documents.insert(1, document);
    }

    bool openDocument(SessionHarness& h, int serverId, qsizetype voiceChannels) {
        h.directory()->selectServer(serverId);
        h.sendDocument(serverId);
        if (!QTest::qWaitFor([&h, voiceChannels] { return h.directory()->voiceChannels().size() == voiceChannels; },
                             test_support::kHarnessWaitMs))
            return false;
        QCoreApplication::processEvents();
        return true;
    }

    QVariantMap memberOf(const Directory& directory, int id) {
        for (const auto& value : directory.members()) {
            const auto record = value.toMap();
            if (record.value("id").toInt() == id)
                return record;
        }
        return {};
    }

    std::string callExpiryAfter(int milliseconds) {
        auto expiry = QDateTime::currentDateTimeUtc().addMSecs(milliseconds).toString(Qt::ISODateWithMs);
        expiry.chop(1);
        return (expiry + QStringLiteral("123456Z")).toStdString();
    }

} // namespace

class TestSession : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("session-test");
    }

    void init() {
        session_storage::clear();
        QSettings().remove(QStringLiteral("audio/soundboard/mutedUsers"));
    }

    void cleanup() { QSettings().remove(QStringLiteral("audio/soundboard/mutedUsers")); }

    void gatewayReconnectKeepsTheSessionAndDoesNotRestartAfterEnd() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        auto* profile = h.session->profile();
        const auto initialOpens = h.gateway.urls.size();
        const auto logicalUrl = h.gateway.urls.last();

        h.session->reconnectGateway();
        QTRY_COMPARE(h.gateway.urls.size(), initialOpens + 1);
        QCOMPARE(h.gateway.urls.last(), logicalUrl);
        QCOMPARE(h.gateway.tokens.last(), h.auth.accessToken());
        QCOMPARE(h.directory(), directory);
        QCOMPARE(h.session->profile(), profile);
        QVERIFY(h.auth.loggedIn());
        h.sendReady();
        QTRY_COMPARE(profile->displayName(), QStringLiteral("Neo"));

        h.session->end();
        h.session->reconnectGateway();
        QCoreApplication::processEvents();
        QVERIFY(!h.gateway.isOpen());
        QCOMPARE(h.gateway.urls.size(), initialOpens + 1);
    }

    void soundboardDecodesLocalAudioAndRejectsLongClips() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(call->connected());
        auto* board = h.session->soundboard();
        QVERIFY(board->canManage());
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto writeWav = [&](const QString& path, int frames) {
            QByteArray bytes(44 + frames * 2, '\0');
            bytes.replace(0, 4, "RIFF");
            bytes.replace(8, 8, "WAVEfmt ");
            bytes.replace(36, 4, "data");
            qToLittleEndian<quint32>(bytes.size() - 8, bytes.data() + 4);
            qToLittleEndian<quint32>(16, bytes.data() + 16);
            qToLittleEndian<quint16>(1, bytes.data() + 20);
            qToLittleEndian<quint16>(1, bytes.data() + 22);
            qToLittleEndian<quint32>(44100, bytes.data() + 24);
            qToLittleEndian<quint32>(88200, bytes.data() + 28);
            qToLittleEndian<quint16>(2, bytes.data() + 32);
            qToLittleEndian<quint16>(16, bytes.data() + 34);
            qToLittleEndian<quint32>(frames * 2, bytes.data() + 40);
            for (int i = 0; i < frames; ++i) qToLittleEndian<qint16>(1000, bytes.data() + 44 + i * 2);
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        const auto shortPath = temporary.filePath("short.wav");
        QVERIFY(writeWav(shortPath, 441));
        board->upload(QUrl::fromLocalFile(shortPath), QStringLiteral("clip"));
        QTRY_VERIFY_WITH_TIMEOUT(requested(h, "POST", "/servers/1/soundboard"), 10000);
        QTRY_VERIFY(!board->busy());
        const auto requests = h.http.requests();
        const auto found = std::find_if(requests.cbegin(), requests.cend(), [](const auto& request) {
            return request.method == "POST" && request.path == "/servers/1/soundboard";
        });
        QVERIFY(found != requests.cend());
        const auto body = QJsonDocument::fromJson(found->body).object();
        const auto pcm = QByteArray::fromBase64(body.value("pcm").toString().toLatin1());
        QVERIFY(!pcm.isEmpty());
        QCOMPARE(pcm.size() % 2, 0);
        QVERIFY(pcm.size() <= 1000);
        QVERIFY(board->error().isEmpty());

        const auto longPath = temporary.filePath("long.wav");
        QVERIFY(writeWav(longPath, 44100 * 21));
        board->upload(QUrl::fromLocalFile(longPath), QStringLiteral("too long"));
        QTRY_VERIFY_WITH_TIMEOUT(!board->busy(), 10000);
        QVERIFY(board->error().contains(QStringLiteral("20 seconds")));
        int uploads = 0;
        for (const auto& request : h.http.requests())
            if (request.method == "POST" && request.path == "/servers/1/soundboard")
                ++uploads;
        QCOMPARE(uploads, 1);
    }

    void soundboardPlaybackHonorsLocalMuteAndStopsWhenLeaving() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(call->connected());
        auto* board = h.session->soundboard();
        board->setVolume(1);
        QSignalSpy started(board, &Soundboard::playbackStarted);
        handlers::SoundboardPlayedFrame frame{
            .id = std::string(32, 'a'),
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{10},
            .user_id = handlers::UserId{7},
            .sound_id = 3,
            .expires_at = QDateTime::currentDateTimeUtc().addSecs(4).toString(Qt::ISODateWithMs).toStdString(),
        };
        board->receive(frame);
        QTRY_COMPARE(h.calls.soundboardPlays, 1);
        QCOMPARE(started.size(), 1);
        QCOMPARE(started.first().first().toInt(), 7);
        QCOMPARE(started.first().at(1).toInt(), 2200);
        QCOMPARE(h.calls.soundboardSamples, (std::vector<int16_t>{1000, 1000, 1000, 1000}));
        const auto beforeMute = h.calls.soundboardStops;
        call->setPeerMuted(QStringLiteral("u:7"), true);
        QCOMPARE(h.calls.soundboardStops, beforeMute + 1);
        frame.id = std::string(32, 'b');
        board->receive(frame);
        QTest::qWait(50);
        QCOMPARE(h.calls.soundboardPlays, 1);
        call->setPeerMuted(QStringLiteral("u:7"), false);
        frame.id = std::string(32, 'c');
        board->receive(frame);
        QTRY_COMPARE(h.calls.soundboardPlays, 2);
        QCOMPARE(started.size(), 2);
        board->preview(3);
        QTRY_COMPARE(h.calls.soundboardPlays, 3);
        QCOMPARE(started.size(), 2);
        const auto beforeLeave = h.calls.soundboardStops;
        h.session->leaveCall();
        QTRY_VERIFY(h.calls.soundboardStops > beforeLeave);
        QVERIFY(h.calls.soundboardSamples.empty());
    }

    void soundboardUserMuteStopsOnlyThatUsersPlayback() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(call->connected());
        auto* board = h.session->soundboard();
        board->setVolume(1);
        call->setPeerMuted(QStringLiteral("u:7"), false);
        handlers::SoundboardPlayedFrame frame{
            .id = std::string(32, 'a'),
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{10},
            .user_id = handlers::UserId{7},
            .sound_id = 3,
            .expires_at = QDateTime::currentDateTimeUtc().addSecs(4).toString(Qt::ISODateWithMs).toStdString(),
        };
        board->receive(frame);
        QTRY_COMPARE(h.calls.soundboardPlays, 1);
        const auto beforeMute = h.calls.soundboardStops;
        board->setUserMuted(8, true);
        QCOMPARE(h.calls.soundboardStops, beforeMute);
        QVERIFY(!h.calls.soundboardSamples.empty());

        board->setUserMuted(7, true);
        QCOMPARE(h.calls.soundboardStops, beforeMute + 1);
        QVERIFY(h.calls.soundboardSamples.empty());
        QVERIFY(!call->peerMuted(QStringLiteral("u:7")));
        frame.id = std::string(32, 'b');
        board->receive(frame);
        QTest::qWait(50);
        QCOMPARE(h.calls.soundboardPlays, 1);

        board->setUserMuted(7, false);
        frame.id = std::string(32, 'c');
        board->receive(frame);
        QTRY_COMPARE(h.calls.soundboardPlays, 2);
        QVERIFY(!call->peerMuted(QStringLiteral("u:7")));
    }

    void soundboardUserMutePersistsAndOnlyNotifiesOnChanges() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* board = h.session->soundboard();
        QSignalSpy changes(board, &Soundboard::userMutesChanged);
        QVERIFY(!board->userMuted(7));
        board->setUserMuted(7, true);
        board->setUserMuted(7, true);
        board->setUserMuted(0, true);
        board->setUserMuted(-1, true);
        QCOMPARE(changes.size(), 1);
        QVERIFY(board->userMuted(7));
        QVERIFY(!board->userMuted(0));
        QVERIFY(!board->userMuted(-1));

        Soundboard restored(&h.api, &h.calls, h.directory(), handlers::UserId{42});
        QVERIFY(restored.userMuted(7));
        QVERIFY(!restored.userMuted(8));
        restored.setUserMuted(7, false);
        Soundboard cleared(&h.api, &h.calls, h.directory(), handlers::UserId{42});
        QVERIFY(!cleared.userMuted(7));
    }

    void aPokeUsesTheTargetsLiveVoiceChannelWithoutOpeningADirect() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"))};
        QVERIFY(h.ready());
        QSignalSpy sent(h.session.get(), &Session::pokeSent);
        QSignalSpy failed(h.session.get(), &Session::pokeFailed);

        h.session->pokeUser(1, 7, QStringLiteral("Hello, Bob!"));

        QTRY_COMPARE(sent.size(), 1);
        QVERIFY(failed.isEmpty());
        const auto sentArgs = sent.takeFirst();
        QCOMPARE(sentArgs.at(0).toInt(), 1);
        QCOMPARE(sentArgs.at(1).toInt(), 7);
        const auto requests = h.http.requests();
        const auto request = std::find_if(requests.cbegin(), requests.cend(), [](const auto& item) {
            return item.method == "POST" && item.path == "/servers/1/channels/11/poke";
        });
        QVERIFY(request != requests.cend());
        const auto body = QJsonDocument::fromJson(request->body).object();
        QCOMPARE(body.value(QStringLiteral("user_id")).toInt(), 7);
        QCOMPARE(body.value(QStringLiteral("message")).toString(), QStringLiteral("Hello, Bob!"));
        QCOMPARE(h.session->messages()->place(), Messages::Place::None);
    }

    void aPokeUsesManagedSpaceVoicePresenceWithoutExposingAnOrdinaryJoinTarget() {
        SessionHarness h;
        auto managed = room(1201, user(7, "bob"));
        managed.server_id = handlers::ServerId{1};
        h.presence = {managed};
        QVERIFY(h.ready());
        QVERIFY(!h.directory()->core().channel(managed.channel_id));
        QTRY_VERIFY(h.directory()->memberProfile(7).value("inVoice").toBool());
        QCOMPARE(h.directory()->memberProfile(7).value("channelId").toInt(), -1);
        QSignalSpy sent(h.session.get(), &Session::pokeSent);
        h.session->pokeUser(1, 7, QStringLiteral("Hello from the Space"));
        QTRY_COMPARE(sent.size(), 1);
        QVERIFY(requested(h, "POST", "/servers/1/channels/1201/poke"));

        managed.peers.clear();
        h.session->voiceRooms()->core().update(managed);
        QTRY_VERIFY(!h.directory()->memberProfile(7).value("inVoice").toBool());
        QSignalSpy failed(h.session.get(), &Session::pokeFailed);
        h.session->pokeUser(1, 7, {});
        QCOMPARE(failed.size(), 1);
    }

    void aPokeCanTargetAUserInTheCurrentCallRoster() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        h.calls.simulatePeer(call->id(), "u:7", "bob", 7);
        h.calls.simulateSelf(call->id());
        QTRY_COMPARE(call->participants()->rowCount(), 2);

        QSignalSpy sent(h.session.get(), &Session::pokeSent);
        h.session->pokeUser(1, 7, {});

        QTRY_COMPARE(sent.size(), 1);
        const auto requests = h.http.requests();
        const auto request = std::find_if(requests.cbegin(), requests.cend(), [](const auto& item) {
            return item.method == "POST" && item.path == "/servers/1/channels/10/poke";
        });
        QVERIFY(request != requests.cend());
        const auto body = QJsonDocument::fromJson(request->body).object();
        QCOMPARE(body.value(QStringLiteral("user_id")).toInt(), 7);
        QVERIFY(!body.contains(QStringLiteral("message")));
    }

    void aPokeRequiresAnotherUserToBePresentInVoice() {
        SessionHarness h;
        QVERIFY(h.ready());
        QSignalSpy failed(h.session.get(), &Session::pokeFailed);

        h.session->pokeUser(1, 7, {});
        h.session->pokeUser(1, 42, {});

        QCOMPARE(failed.size(), 2);
        QVERIFY(std::ranges::none_of(h.http.requests(),
                                     [](const auto& request) { return request.path.endsWith("/poke"); }));
    }

    void endingASessionAbortsItsPendingPokeWithoutRefreshingOrReplayingIt() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"))};
        QVERIFY(h.ready());
        h.pokeResponse = test_support::HttpResponse{.status = 401};
        h.replyDelayMs = 100;
        QSignalSpy sent(h.session.get(), &Session::pokeSent);
        QSignalSpy failed(h.session.get(), &Session::pokeFailed);

        h.session->pokeUser(1, 7, {});
        QTRY_VERIFY(requested(h, "POST", "/servers/1/channels/11/poke"));
        h.session->end();
        QTest::qWait(250);

        const auto requests = h.http.requests();
        QCOMPARE(std::ranges::count_if(
                     requests,
                     [](const auto& request) { return request.method == "POST" && request.path.endsWith("/poke"); }),
                 1);
        QVERIFY(std::ranges::none_of(requests, [](const auto& request) { return request.path == "/auth/refresh"; }));
        QVERIFY(sent.isEmpty());
        QVERIFY(failed.isEmpty());
    }

    void aProfileCanChooseOneMembershipTagAndClearItWithoutOverlappingRequests() {
        SessionHarness h;
        auto document = h.documents.value(1);
        document.tag = driscord::api::Nullable<handlers::ServerTag>{
            handlers::ServerTag{.text = "AbC12", .icon = "shield", .color = "#123ABC"}};
        h.documents.insert(1, document);
        QVERIFY(h.ready());
        auto* profile = h.session->profile();
        QCOMPARE(profile->selectedServerTagId(), 0);
        QCOMPARE(h.directory()->serverTagOptions().size(), 1);
        QCOMPARE(h.directory()->serverTagOptions().front().toMap().value("id").toInt(), 1);

        const auto patches = [&h] {
            QList<HttpRequest> requests;
            for (const auto& request : h.http.requests()) {
                if (request.method == "PATCH" && request.path == "/users/me")
                    requests.append(request);
            }
            return requests;
        };
        auto chosen = user(42, "alice", 2, "Neo");
        chosen.server_tag =
            driscord::api::Nullable<handlers::UserServerTag>{handlers::UserServerTag{.server_id = document.id,
                                                                                     .server_name = document.name,
                                                                                     .text = "AbC12",
                                                                                     .icon = "shield",
                                                                                     .color = "#123ABC"}};
        h.profilePatchResponse =
            test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(chosen))};
        h.replyDelayMs = 40;
        profile->selectServerTag(1);
        QVERIFY(profile->serverTagSaving());
        profile->selectServerTag(2);
        QTRY_VERIFY(!profile->serverTagSaving());
        QCOMPARE(profile->selectedServerTagId(), 1);
        QCOMPARE(profile->serverTag(), QStringLiteral("AbC12"));
        QCOMPARE(profile->serverTagIcon(), QStringLiteral("shield"));
        QCOMPARE(profile->serverTagColor(), QStringLiteral("#123ABC"));
        QCOMPARE(profile->serverTagServerName(), QStringLiteral("Home"));
        QCOMPARE(patches().size(), 1);
        const auto selectedBody = QJsonDocument::fromJson(patches().back().body).object();
        QCOMPARE(selectedBody.size(), 1);
        QCOMPARE(selectedBody.value("server_tag_server_id").toInteger(), 1);

        chosen.version = 3;
        chosen.server_tag = driscord::api::Nullable<handlers::UserServerTag>{};
        h.profilePatchResponse =
            test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(chosen))};
        profile->selectServerTag(0);
        QTRY_VERIFY(!profile->serverTagSaving());
        QCOMPARE(profile->selectedServerTagId(), 0);
        QVERIFY(profile->serverTag().isEmpty());
        QVERIFY(profile->serverTagServerName().isEmpty());
        QCOMPARE(patches().size(), 2);
        QVERIFY(QJsonDocument::fromJson(patches().back().body).object().value("server_tag_server_id").isNull());

        profile->selectServerTag(0);
        profile->selectServerTag(-1);
        QCOMPARE(patches().size(), 2);
    }

    void profileCosmeticsUseOnePatchAndPreserveOmittedChoices() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* profile = h.session->profile();
        QList<QJsonObject> patches;
        const auto collectPatches = [&] {
            patches.clear();
            for (const auto& request : h.http.requests())
                if (request.method == "PATCH" && request.path == "/users/me/appearance")
                    patches.append(QJsonDocument::fromJson(request.body).object());
        };
        auto saved = user(42, "alice", 2);
        saved.avatar_frame = std::string("signal-circuit");
        saved.profile_effect = std::string("polar-aurora");
        saved.profile_frame = std::string("prism-edge");
        saved.display_name_style = std::string("blueprint");
        saved.display_name_font = std::string("serif");
        saved.display_name_color = std::string("#ABC123");
        h.profilePatchResponse =
            test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(saved))};
        profile->setProfileCosmetics({{"avatarFrame", QStringLiteral("signal-circuit")},
                                      {"profileEffect", QStringLiteral("polar-aurora")},
                                      {"profileFrame", QStringLiteral("prism-edge")},
                                      {"displayNameStyle", QStringLiteral("blueprint")},
                                      {"displayNameFont", QStringLiteral("serif")},
                                      {"displayNameColor", QStringLiteral("#abc123")}});
        QVERIFY(profile->detailsSaving());
        QTRY_VERIFY(!profile->detailsSaving());

        collectPatches();
        QCOMPARE(patches.size(), 1);
        const QJsonObject selected{{"avatar_frame", "signal-circuit"},
                                   {"profile_effect", "polar-aurora"},
                                   {"profile_frame", "prism-edge"},
                                   {"display_name_style", "blueprint"},
                                   {"display_name_font", "serif"},
                                   {"display_name_color", "#abc123"}};
        QCOMPARE(patches.front(), selected);
        QCOMPARE(profile->profileEffect(), QStringLiteral("polar-aurora"));
        QCOMPARE(profile->profileFrame(), QStringLiteral("prism-edge"));
        QCOMPARE(profile->displayNameStyle(), QStringLiteral("blueprint"));
        QCOMPARE(profile->displayNameFont(), QStringLiteral("serif"));
        QCOMPARE(profile->displayNameColor(), QStringLiteral("#ABC123"));
        QCOMPARE(h.directory()->memberProfile(42).value("profileFrame").toString(), QStringLiteral("prism-edge"));

        ++*saved.version;
        saved.profile_effect = driscord::api::Nullable<std::string>{};
        h.profilePatchResponse =
            test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(saved))};
        profile->setProfileCosmetics({{"avatarFrame", QStringLiteral("signal-circuit")}, {"profileEffect", QString{}}});
        QTRY_VERIFY(!profile->detailsSaving());
        QVERIFY(profile->profileEffect().isEmpty());
        QCOMPARE(profile->avatarFrame(), QStringLiteral("signal-circuit"));
        QCOMPARE(profile->displayNameFont(), QStringLiteral("serif"));
        collectPatches();
        QCOMPARE(patches.size(), 2);
        QCOMPARE(patches.back().size(), 1);
        QVERIFY(patches.back().value("profile_effect").isNull());
        QVERIFY(!requested(h, "PATCH", "/users/me"));

        ++*saved.version;
        saved.pronouns = std::string("they");
        h.profilePatchResponse =
            test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(saved))};
        profile->updateDetails(QStringLiteral("they"), profile->bio());
        QTRY_COMPARE(profile->pronouns(), QStringLiteral("they"));
        QVERIFY(requested(h, "PATCH", "/users/me"));
        collectPatches();
        QCOMPARE(patches.size(), 2);
    }

    void serverAndChannelAppearanceUseDedicatedPatches() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QJsonObject serverPatch;
        QList<QJsonObject> channelPatches;
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            const bool isServer = request.path == "/servers/1/appearance";
            const bool isChannel = request.path == "/servers/1/channels/10/appearance";
            if (request.method != "PATCH" || (!isServer && !isChannel))
                return h.respond(request);

            const auto patch = QJsonDocument::fromJson(request.body).object();
            const auto accent = patch.value("appearance_accent");
            const auto stored = accent.isNull() ? driscord::api::Nullable<std::string>{}
                                                : driscord::api::Nullable<std::string>{accent.toString().toStdString()};
            auto document = h.documents.value(1);
            ++document.version;
            if (isServer) {
                serverPatch = patch;
                document.appearance_accent = stored;
            } else {
                channelPatches.append(patch);
                document.channels.front().appearance_accent = stored;
            }
            h.documents.insert(1, document);
            return {.body = QByteArray::fromStdString(driscord::api::write(document))};
        });

        directory->setServerAppearanceAccent(QStringLiteral("#aabbcc"));
        QTRY_COMPARE(directory->selectedServerAppearanceAccent(), QStringLiteral("#AABBCC"));
        QCOMPARE(serverPatch, (QJsonObject{{"appearance_accent", "#AABBCC"}}));

        directory->setChannelAppearanceAccent(10, QStringLiteral("#112233"));
        QTRY_COMPARE(directory->channelAppearanceAccent(10), QStringLiteral("#112233"));
        QCOMPARE(channelPatches.size(), 1);
        QCOMPARE(channelPatches.front(), (QJsonObject{{"appearance_accent", "#112233"}}));

        directory->setChannelAppearanceAccent(10, {});
        QTRY_VERIFY(directory->channelAppearanceAccent(10).isEmpty());
        QCOMPARE(channelPatches.size(), 2);
        QCOMPARE(channelPatches.back(), (QJsonObject{{"appearance_accent", QJsonValue::Null}}));
        QCOMPARE(directory->selectedServerAppearanceAccent(), QStringLiteral("#AABBCC"));
        QVERIFY(!requested(h, "PATCH", "/servers/1"));
        QVERIFY(!requested(h, "PATCH", "/servers/1/channels/10"));
    }

    void mentionsFollowTheCurrentChannelRosterAndProfileChanges() {
        SessionHarness h;
        withTextChannels(h);
        withRoles(h);
        const auto doc = h.documents.value(1);
        h.channelMembers.insert(12, {doc.members[0], doc.members[1]});
        h.channelMembers.insert(13, {doc.members[0], doc.members[2]});
        QVERIFY(h.ready());
        auto* messages = h.session->messages();
        QTRY_COMPARE(messages->channelId(), 12);
        QTRY_COMPARE(messages->mentionUsers().size(), 6);
        const auto candidates = messages->mentionUsers();
        QCOMPARE(candidates[0].toMap().value("id").toInt(), 42);
        QCOMPARE(candidates[1].toMap().value("id").toInt(), 7);
        QStringList roleTokens;
        for (const auto& candidate : candidates.mid(2))
            roleTokens.append(candidate.toMap().value("insertion").toString());
        QCOMPARE(roleTokens, (QStringList{"<@&100>", "<@&101>", "<@&102>", "<@&103>"}));
        QCOMPARE(messages->mentionUser(QStringLiteral("user:7")), 7);
        QCOMPARE(messages->mentionUser(QStringLiteral("user:8")), -1);
        QCOMPARE(messages->mentionStart(QStringLiteral("кот @бо")), 4);
        h.session->users()->cache().offer(user(7, "renamed", 2));
        QTRY_COMPARE(messages->mentionUsers()[1].toMap().value("username").toString(), QStringLiteral("renamed"));
        h.directory()->selectChannel(13);
        QTRY_COMPARE(messages->mentionUser(QStringLiteral("user:8")), 8);
        QCOMPARE(messages->mentionUser(QStringLiteral("user:7")), -1);
        messages->openDirect(7);
        QVERIFY(messages->mentionUsers().isEmpty());
    }

    void serversAreLoadedBeforeTheGatewayReadyFrame() {
        SessionHarness h;
        QVERIFY(h.login());
        h.startSession();
        QTRY_VERIFY(h.gateway.isOpen());
        QTRY_COMPARE(h.directory()->serverIds().size(), 2);
        QVERIFY(requested(h, "GET", "/servers"));
        QCOMPARE(h.directory()->serverName(handlers::ServerId{1}), QStringLiteral("Home"));
        QCOMPARE(h.directory()->selectedServerId(), -1);
        h.directory()->selectServer(1);
        QVERIFY(h.gateway.sent.isEmpty());
        QVERIFY(h.directory()->voiceChannels().isEmpty());

        auto renamed = h.documents.value(1);
        renamed.name = "Renamed";
        ++renamed.version;
        h.documents.insert(1, renamed);
        h.sendReady();
        QCOMPARE(h.directory()->serverName(handlers::ServerId{1}), QStringLiteral("Renamed"));
        QVERIFY(h.openServer(1, 2));
        QCOMPARE(h.gateway.sent.value(0),
                 QByteArray(R"({"type":"subscribe","space_channel_ids":[],"server_id":1,"server_ids":[1,2]})"));
    }

    void aLateInitialServerListDoesNotRestoreAServerRemovedByTheGateway() {
        SessionHarness h;
        QVERIFY(h.login());
        h.replyDelayMs = 100;
        h.startSession();
        QTRY_VERIFY(h.gateway.isOpen());
        QTRY_VERIFY(requested(h, "GET", "/servers"));
        h.documents.remove(2);
        h.sendReady();
        QCOMPARE(h.directory()->serverIds().size(), 1);
        QTest::qWait(200);
        QCOMPARE(h.directory()->serverIds().size(), 1);
        QCOMPARE(h.directory()->serverIds().front(), handlers::ServerId{1});
    }

    void theGatewayOpensWithOurTokenAndNothingIsPolled() {
        SessionHarness h;
        QVERIFY(h.ready());
        QCOMPARE(h.gateway.urls.value(0), QString(h.http.baseUrl()).replace("http://", "ws://") + "/gateway");
        QCOMPARE(h.gateway.tokens.value(0), QStringLiteral("acc-1"));
        QCOMPARE(h.gateway.sent.value(0),
                 QByteArray(R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[1,2]})"));
        QCOMPARE(h.gateway.sent.back(),
                 QByteArray(R"({"type":"subscribe","space_channel_ids":[],"server_id":1,"server_ids":[1,2]})"));
        QTRY_VERIFY(requested(h, "GET", "/servers"));
        QTRY_VERIFY(requested(h, "GET", "/users/me/blocks"));
        const auto asked = h.http.requests().size();
        QTest::qWait(200);
        QCOMPARE(h.http.requests().size(), asked);
        QCOMPARE(h.directory()->selectedServerName(), QStringLiteral("Home"));
    }

    void theProfileIsTheAccountAndFollowsTheGateway() {
        SessionHarness h;
        QVERIFY(h.login());
        h.startSession();
        QTRY_VERIFY(h.gateway.isOpen());
        const auto* profile = h.session->profile();
        QCOMPARE(profile->id(), 42);
        QCOMPARE(profile->username(), QStringLiteral("alice"));
        QCOMPARE(profile->displayName(), QStringLiteral("Neo"));
        QCOMPARE(profile->email(), QStringLiteral("alice@example.test"));
        QVERIFY(profile->avatarUrl().endsWith(QStringLiteral("/users/42/avatar?v=1")));

        h.gateway.frame(handlers::ServerFrame{handlers::UserFrame{.user = user(42, "alice", 5, "")}});
        QCOMPARE(profile->displayName(), QStringLiteral("alice"));
        QVERIFY(profile->customDisplayName().isEmpty());
        QCOMPARE(profile->email(), QStringLiteral("alice@example.test"));
        QVERIFY(profile->avatarUrl().endsWith(QStringLiteral("?v=5")));
    }

    void invisibleIsSavedForTheAccountAndFollowsAnotherClient() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* profile = h.session->profile();
        QCOMPARE(profile->status(), QStringLiteral("online"));
        profile->updateStatus(QStringLiteral("invisible"));
        QVERIFY(profile->statusSaving());
        QTRY_VERIFY(!profile->statusSaving());
        QCOMPARE(profile->statusPreference(), QStringLiteral("invisible"));
        QCOMPARE(profile->status(), QStringLiteral("invisible"));
        const auto patch =
            std::find_if(h.http.requests().cbegin(), h.http.requests().cend(), [](const HttpRequest& request) {
                return request.method == "PATCH" && request.path == "/users/me";
            });
        QVERIFY(patch != h.http.requests().cend());
        const auto body = QJsonDocument::fromJson(patch->body).object();
        QCOMPARE(body.value("visibility").toString(), QStringLiteral("invisible"));
        QVERIFY(!body.contains("server_id"));
        QVERIFY(h.openServer(2, 1));
        QCOMPARE(profile->status(), QStringLiteral("invisible"));
        QVERIFY(h.openServer(1, 2));
        QCOMPARE(profile->status(), QStringLiteral("invisible"));

        auto external = user(42, "alice", 10, "Neo");
        external.visibility = handlers::UserVisibility::Online;
        h.profileVersion = external.version.value();
        h.gateway.frame(handlers::ServerFrame{handlers::UserFrame{.user = external}});
        QCOMPARE(profile->statusPreference(), QStringLiteral("online"));
        QCOMPARE(profile->status(), QStringLiteral("online"));

        profile->updateStatus(QStringLiteral("dnd"));
        QTRY_VERIFY(!profile->statusSaving());
        QVERIFY(profile->doNotDisturb());
        QCOMPARE(profile->statusPreference(), QStringLiteral("dnd"));
        QCOMPARE(profile->status(), QStringLiteral("dnd"));
        const auto dndPatch =
            std::find_if(h.http.requests().crbegin(), h.http.requests().crend(), [](const HttpRequest& request) {
                return request.method == "PATCH" && request.path == "/users/me";
            });
        QVERIFY(dndPatch != h.http.requests().crend());
        const auto dndBody = QJsonDocument::fromJson(dndPatch->body).object();
        QCOMPARE(dndBody.value("visibility").toString(), QStringLiteral("do_not_disturb"));
        h.gateway.closed();
        QCOMPARE(profile->status(), QStringLiteral("offline"));
        QVERIFY(profile->doNotDisturb());
    }

    void aLegacyApiKeepsMembersAndVoiceWithoutSendingUnsupportedStatusUpdates() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"))};
        QVERIFY(h.login());
        h.startSession();
        QTRY_VERIFY(h.gateway.isOpen());
        auto ready = h.readyFrame();
        ready.self.visibility.reset();
        ready.user_presence.reset();
        h.gateway.frame(handlers::ServerFrame{ready});
        QVERIFY(h.openServer(1, 2));
        auto* profile = h.session->profile();
        QVERIFY(!profile->statusAvailable());
        QCOMPARE(profile->status(), QStringLiteral("unknown"));
        QCOMPARE(h.directory()->memberCount(), 2);
        QCOMPARE(h.directory()->voiceMemberCount(), 1);
        const auto first = h.directory()->members().first().toMap();
        QCOMPARE(first.value("id").toInt(), 7);
        QCOMPARE(first.value("status").toString(), QStringLiteral("unknown"));
        QCOMPARE(first.value("channelName").toString(), QStringLiteral("b"));
        QTRY_VERIFY(requested(h, "GET", "/servers"));
        QTRY_VERIFY(requested(h, "GET", "/users/me/blocks"));
        const auto asked = h.http.requests().size();
        profile->updateStatus(QStringLiteral("invisible"));
        QTest::qWait(100);
        QCOMPARE(h.http.requests().size(), asked);
        QVERIFY(!requested(h, "PATCH", "/users/me"));
        QVERIFY(!profile->statusSaving());
        h.profilePatchResponse = test_support::HttpResponse{
            .body = QByteArray::fromStdString(driscord::api::write(user(42, "alice", 2, "Legacy name")))};
        profile->updateDisplayName(QStringLiteral("Legacy name"));
        QTRY_COMPARE(profile->displayName(), QStringLiteral("Legacy name"));
        QVERIFY(!profile->statusAvailable());
        h.gateway.closed();
        QCOMPARE(profile->status(), QStringLiteral("offline"));
        QVERIFY(h.session->voiceRooms()->core().rooms().empty());
        QVERIFY(h.session->voiceChannels()->rooms().isEmpty());
        QTRY_COMPARE(h.directory()->voiceMemberCount(), 0);
    }

    void savedInvisibleStartsOfflineAndReturnsAfterGatewayReconnects() {
        SessionHarness h;
        h.visibility = handlers::UserVisibility::Invisible;
        h.presence = {room(11, user(42, "alice"), handlers::VoiceMode::Active, {handlers::ConnectionId::Screen})};
        auto identity = user(42, "alice", 1, "Neo");
        identity.visibility = handlers::UserVisibility::Invisible;
        h.account.body = QByteArray::fromStdString(driscord::api::write(identity));
        QVERIFY(h.login());
        h.startSession();
        auto* profile = h.session->profile();
        QCOMPARE(profile->statusPreference(), QStringLiteral("invisible"));
        QCOMPARE(profile->status(), QStringLiteral("offline"));
        QTRY_VERIFY(h.gateway.isOpen());
        h.sendReady();
        QCOMPARE(profile->status(), QStringLiteral("invisible"));
        QVERIFY(h.openServer(1, 2));
        const auto members = h.directory()->members();
        const auto self = std::find_if(members.cbegin(), members.cend(), [](const QVariant& value) {
            return value.toMap().value("isYou").toBool();
        });
        QVERIFY(self != members.cend());
        QCOMPARE(self->toMap().value("section").toString(), QStringLiteral("Offline"));
        QVERIFY(!self->toMap().value("inVoice").toBool());
        QVERIFY(!self->toMap().value("activity").toMap().value("streaming").toBool());
        h.gateway.closed();
        QCOMPARE(profile->status(), QStringLiteral("offline"));
        QCOMPARE(profile->statusPreference(), QStringLiteral("invisible"));
        QTRY_VERIFY(h.gateway.isOpen());
        QCOMPARE(profile->status(), QStringLiteral("offline"));
        h.sendReady();
        QCOMPARE(profile->status(), QStringLiteral("invisible"));
    }

    void aFailedStatusSaveKeepsThePreviousPreference() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.profilePatchResponse = test_support::HttpResponse{.status = 500};
        auto* profile = h.session->profile();
        profile->updateStatus(QStringLiteral("dnd"));
        QTRY_VERIFY(!profile->statusSaving());
        QVERIFY(!profile->doNotDisturb());
        QCOMPARE(profile->status(), QStringLiteral("online"));
        QVERIFY(!h.notices.text().isEmpty());
    }

    void memberPresenceFollowsGatewayAcrossServers() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"), handlers::VoiceMode::Active, {handlers::ConnectionId::Screen})};
        h.presence.front().peers.front().watching = true;
        h.userPresence = {{.user_id = handlers::UserId{42}, .status = handlers::UserStatus::Online}};
        auto work = h.documents.value(2);
        work.members.push_back({.user = user(7, "bob", 1, "Bob B"), .role = handlers::Role::Member});
        h.documents.insert(2, work);
        QVERIFY(h.ready());
        const auto memberStatus = [&h](int id) {
            for (const auto& value : h.directory()->members()) {
                const auto member = value.toMap();
                if (member.value("id").toInt() == id)
                    return member.value("status").toString();
            }
            return QString();
        };
        const auto memberActivity = [&h](int id) {
            for (const auto& value : h.directory()->members()) {
                const auto member = value.toMap();
                if (member.value("id").toInt() == id)
                    return member.value("activity").toMap();
            }
            return QVariantMap();
        };
        QCOMPARE(memberStatus(7), QStringLiteral("offline"));
        QCOMPARE(h.directory()->members().at(0).toMap().value("id").toInt(), 42);
        QCOMPARE(h.directory()->members().at(1).toMap().value("section").toString(), QStringLiteral("Offline"));
        QCOMPARE(memberActivity(7).value("voiceChannelId").toInt(), 0);
        QVERIFY(!memberActivity(7).value("streaming").toBool());
        h.gateway.frame(handlers::ServerFrame{
            handlers::UserPresenceFrame{.user_id = handlers::UserId{7}, .status = handlers::UserStatus::Online}});
        QTRY_COMPARE(memberStatus(7), QStringLiteral("online"));
        QCOMPARE(h.directory()->members().at(0).toMap().value("id").toInt(), 7);
        QCOMPARE(h.directory()->members().at(0).toMap().value("section").toString(), QStringLiteral("Online"));
        QCOMPARE(memberActivity(7).value("voiceChannelId").toInt(), 11);
        QVERIFY(memberActivity(7).value("streaming").toBool());
        QVERIFY(memberActivity(7).value("watching").toBool());
        QVERIFY(h.openServer(2, 1));
        QCOMPARE(memberStatus(7), QStringLiteral("online"));
        // Bob's room is Home's; Work shows him online but not in its voice.
        QCOMPARE(memberActivity(7).value("voiceChannelId").toInt(), 0);
        QVERIFY(!memberActivity(7).value("streaming").toBool());
        QVERIFY(!memberActivity(7).value("watching").toBool());
        const auto bobOnWork = h.directory()->memberProfile(7);
        QVERIFY(!bobOnWork.value("inVoice").toBool());
        QCOMPARE(bobOnWork.value("activity").toMap().value("voiceChannelId").toInt(), 0);
        QVERIFY(!bobOnWork.value("activity").toMap().value("streaming").toBool());
        QVERIFY(!bobOnWork.value("activity").toMap().value("watching").toBool());
        h.gateway.frame(handlers::ServerFrame{
            handlers::UserPresenceFrame{.user_id = handlers::UserId{7}, .status = handlers::UserStatus::Offline}});
        QTRY_COMPARE(memberStatus(7), QStringLiteral("offline"));
        QCOMPARE(memberActivity(7).value("voiceChannelId").toInt(), 0);
        QVERIFY(!memberActivity(7).value("streaming").toBool());
        QVERIFY(!memberActivity(7).value("watching").toBool());
        QVERIFY(h.openServer(1, 2));
        QCOMPARE(memberStatus(7), QStringLiteral("offline"));
        h.gateway.closed();
        QTRY_COMPARE(memberStatus(42), QStringLiteral("offline"));
    }

    void aSearchCanSendAnInvitationWithoutAddingTheRecipient() {
        SessionHarness h;
        h.usersBody = QByteArray::fromStdString(
            driscord::api::write(std::vector{user(42, "alice"), user(7, "bob"), user(8, "carol")}));
        QVERIFY(h.ready());
        QVERIFY(h.directory()->canManageSelectedServer());
        h.directory()->setUserSearch(QStringLiteral(" car "));
        QTRY_COMPARE(h.directory()->users().size(), 1);
        QVERIFY(h.directory()->usersSearched());
        QCOMPARE(h.directory()->users().value(0).toMap().value("username").toString(), QStringLiteral("carol"));
        const auto listed = std::find_if(h.http.requests().cbegin(),
                                         h.http.requests().cend(),
                                         [](const HttpRequest& request) { return request.path == "/users/search"; });
        QVERIFY(listed != h.http.requests().cend());
        QCOMPARE(QJsonDocument::fromJson(listed->body).object().value("query").toString(), QStringLiteral("car"));

        const auto link = h.http.baseUrl() + QStringLiteral("/invites/aB3dE6gH");
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path == "/servers/1/invites/configured") {
                const handlers::ServerInvite invite{.code = "aB3dE6gH",
                                                    .creator_id = handlers::UserId{42},
                                                    .created_at = "2026-10-12T12:00:00Z"};
                return {.status = 201,
                        .body = QByteArray::fromStdString(driscord::api::write(configuredInvite(invite)))};
            }
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details")
                return {.body = inviteCollection({})};
            if (request.method == "POST" && request.path == "/users/8/dm/messages") {
                const handlers::Message message{.id = handlers::MessageId{10},
                                                .author_id = handlers::UserId{42},
                                                .content = link.toStdString(),
                                                .created_at = "2026-10-14T12:00:00Z",
                                                .attachments = {},
                                                .recipient_id = handlers::UserId{8}};
                return {.status = 201, .body = QByteArray::fromStdString(driscord::api::write(message))};
            }
            return h.respond(request);
        });
        const auto members = h.directory()->members();
        h.directory()->inviteUser(8);
        QVERIFY(h.directory()->users().first().toMap().value("invitePending").toBool());
        QTRY_VERIFY(h.directory()->users().first().toMap().value("inviteSent").toBool());
        QVERIFY(!h.directory()->users().first().toMap().value("invitePending").toBool());
        QCOMPARE(h.directory()->members(), members);
        QVERIFY(!requested(h, "POST", "/servers/1/members/8"));
        QVERIFY(!requested(h, "POST", "/invites/aB3dE6gH/accept-context"));
        const auto sent = std::find_if(h.http.requests().cbegin(), h.http.requests().cend(), [](const auto& request) {
            return request.method == "POST" && request.path == "/users/8/dm/messages";
        });
        QVERIFY(sent != h.http.requests().cend());
        QCOMPARE(QJsonDocument::fromJson(sent->body).object().value("content").toString(), link);
        QVERIFY(h.notices.text().isEmpty());
    }

    void inviteOwnProjectionAndRevocationRemainAvailableWithoutCreateOrManage() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto document = h.documents.value(1);
        document.role = handlers::Role::Member;
        document.owner_id = handlers::UserId{7};
        document.authorization_mode = handlers::AuthorizationMode::Roles;
        document.permissions = std::vector<handlers::Permission>{};
        for (auto& channel : document.channels) channel.permissions = std::vector{handlers::Permission::ViewChannel};
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        auto* directory = h.directory();
        QTRY_VERIFY(!directory->canCreateSelectedInvite());
        QVERIFY(!directory->canManageSelectedInvites());
        QVERIFY(directory->canViewSelectedInvites());
        QCOMPARE(directory->inviteTargetOptions().size(), 1);
        bool revoked = false;
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/invites/own/details")
                return {.body = inviteCollection(
                            revoked ? std::vector<handlers::ServerInvite>{}
                                    : std::vector{handlers::ServerInvite{.code = "Owned123",
                                                                         .creator_id = handlers::UserId{42}}})};
            if (request.method == "DELETE" && request.path == "/servers/1/invites/Owned123") {
                revoked = true;
                return {.status = 204, .body = {}};
            }
            return h.respond(request);
        });
        directory->loadOwnInvite();
        QTRY_COMPARE(directory->ownInviteModel()->count(), 1);
        QVERIFY(directory->ownInviteModel()->get(0).value("canRevoke").toBool());
        directory->deleteInvite(QStringLiteral("Owned123"));
        QTRY_VERIFY(revoked && !directory->inviteBusy());
        QCOMPARE(directory->ownInviteModel()->count(), 0);
        QVERIFY(directory->canViewSelectedInvites());
        QVERIFY(!requested(h, "GET", "/servers/1/invites/details"));
        QVERIFY(!requested(h, "POST", "/servers/1/invites/configured"));
    }

    void inviteDetailedProjectionKeepsExactHistoryAndServerClock() {
        SessionHarness h;
        QVERIFY(h.ready());
        handlers::ServerInviteCollection collection{.server_time = "2001-01-01T00:00:00.000Z"};
        // Detailed collections arrive in authoritative created_at DESC, id DESC order.
        for (int at = 152; at >= 0; --at) {
            auto invite = configuredInvite({.code = "Inv" + std::to_string(10000 + at),
                                            .creator_id = handlers::UserId{42},
                                            .created_at = at == 152 ? "2000-12-31T23:59:59Z" : "2000-12-30T00:00:00Z"});
            invite.max_uses = std::string{"9223372036854775808"};
            invite.uses_count = "9007199254740993";
            invite.target_channel_id = handlers::ChannelId{9999};
            invite.expires_at = std::string{"2001-01-01T00:00:00.300Z"};
            collection.items.push_back(std::move(invite));
        }
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details")
                return {.body = QByteArray::fromStdString(driscord::api::write(collection))};
            return h.respond(request);
        });
        auto* directory = h.directory();
        directory->loadInvites();
        QTRY_COMPARE(directory->inviteModel()->count(), 153);
        auto record = directory->inviteModel()->get(0);
        QCOMPARE(record.value("code").toString(), QStringLiteral("Inv10152"));
        QCOMPARE(record.value("maxUses").metaType(), QMetaType::fromType<QString>());
        QCOMPARE(record.value("maxUses").toString(), QStringLiteral("9223372036854775808"));
        QCOMPARE(record.value("usesCount").toString(), QStringLiteral("9007199254740993"));
        QCOMPARE(record.value("targetName").toString(), QStringLiteral("Unavailable voice channel"));
        QCOMPARE(record.value("status").toString(), QStringLiteral("active"));
        QCOMPARE(directory->allInvites().value("serverTime").toString(), QStringLiteral("2001-01-01T00:00:00.000Z"));
        QTest::qWait(200);
        directory->loadInvites();
        QTRY_VERIFY(!directory->inviteBusy());
        QTest::qWait(150);
        // A repeated snapshot and busy notification must not restart the server anchor.
        record = directory->allInvites().value("items").toList().first().toMap();
        QCOMPARE(record.value("status").toString(), QStringLiteral("expired"));
        QVERIFY(!requested(h, "POST", "/servers/1/invites/configured"));
        collection.items.back().status = handlers::ConfiguredServerInviteStatus::Exhausted;
        collection.items.back().uses_count = "9223372036854775808";
        directory->loadInvites();
        QTRY_VERIFY(!directory->inviteBusy());
        const auto updated =
            directory->inviteModel()->get(directory->inviteModel()->indexOfId(QStringLiteral("Inv10000")));
        QCOMPARE(updated.value("status").toString(), QStringLiteral("expired"));
        QCOMPARE(updated.value("usesCount").toString(), QStringLiteral("9223372036854775808"));
    }

    void inviteHistoryPreservesBackendTiesAndSubMillisecondOrderInBothScopes() {
        SessionHarness h;
        QVERIFY(h.ready());
        handlers::ServerInviteCollection collection{.server_time = "2001-01-01T00:00:00Z"};
        const std::vector<std::pair<std::string, std::string>> ordered{
            {"Zulu0001", "2000-12-31T23:59:59.001000Z"},
            {"Aaaa0001", "2000-12-31T23:59:59.001000Z"},
            {"Zulu0002", "2000-12-31T23:59:59.000900Z"},
            {"Aaaa0002", "2000-12-31T23:59:59.000100Z"},
        };
        for (const auto& [code, created] : ordered)
            collection.items.push_back(
                configuredInvite({.code = code, .creator_id = handlers::UserId{42}, .created_at = created}));
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details")
                return {.body = QByteArray::fromStdString(driscord::api::write(collection))};
            return h.respond(request);
        });
        auto* directory = h.directory();
        directory->loadInvites();
        directory->loadOwnInvite();
        QTRY_COMPARE(directory->inviteModel()->count(), 4);
        QTRY_COMPARE(directory->ownInviteModel()->count(), 4);
        const auto all = directory->allInvites().value("items").toList();
        const auto own = directory->ownInvites().value("items").toList();
        for (int at = 0; at < 4; ++at) {
            const auto code = QString::fromStdString(ordered[at].first);
            QCOMPARE(directory->inviteModel()->get(at).value("code").toString(), code);
            QCOMPARE(directory->ownInviteModel()->get(at).value("code").toString(), code);
            QCOMPARE(all[at].toMap().value("code").toString(), code);
            QCOMPARE(own[at].toMap().value("code").toString(), code);
        }
        QVERIFY(!requested(h, "POST", "/servers/1/invites/configured"));
    }

    void exhaustedInviteExpiresInBothScopesWithoutHttpOrAnchorRestart() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto exhausted = configuredInvite({.code = "Spent123", .creator_id = handlers::UserId{42}});
        exhausted.status = handlers::ConfiguredServerInviteStatus::Exhausted;
        exhausted.max_uses = std::string{"1"};
        exhausted.uses_count = "1";
        exhausted.expires_at = std::string{"2001-01-01T00:00:00.600Z"};
        const handlers::ServerInviteCollection collection{.items = {exhausted},
                                                          .server_time = "2001-01-01T00:00:00.000Z"};
        int historyReads = 0;
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details") {
                ++historyReads;
                return {.body = QByteArray::fromStdString(driscord::api::write(collection))};
            }
            return h.respond(request);
        });
        auto* directory = h.directory();
        directory->loadInvites();
        directory->loadOwnInvite();
        QTRY_COMPARE(directory->inviteModel()->count(), 1);
        QTRY_COMPARE(directory->ownInviteModel()->count(), 1);
        QCOMPARE(directory->inviteModel()->get(0).value("status").toString(), QStringLiteral("exhausted"));
        QCOMPARE(directory->ownInviteModel()->get(0).value("status").toString(), QStringLiteral("exhausted"));
        QCOMPARE(historyReads, 2);
        QTest::qWait(350);
        directory->retranslate();
        QTest::qWait(350);
        // Translation/target projections must not restart either server-time anchor.
        QCOMPARE(directory->allInvites().value("items").toList().first().toMap().value("status").toString(),
                 QStringLiteral("expired"));
        QCOMPARE(directory->ownInvites().value("items").toList().first().toMap().value("status").toString(),
                 QStringLiteral("expired"));
        // With only exhausted rows displayed, the ticker must still update the models.
        QTRY_COMPARE(directory->inviteModel()->get(0).value("status").toString(), QStringLiteral("expired"));
        QTRY_COMPARE(directory->ownInviteModel()->get(0).value("status").toString(), QStringLiteral("expired"));
        QCOMPARE(directory->inviteModel()->get(0).value("usesCount").toString(), QStringLiteral("1"));
        QCOMPARE(historyReads, 2);
        QVERIFY(!requested(h, "POST", "/servers/1/invites/configured"));
    }

    void inviteConfiguredOptionsValidateWithoutCappingDecimals() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QCOMPARE(directory->inviteLifetimeOptions().size(), 9);
        QVERIFY(!directory->canCreateInvite("bad", "", 0));
        QVERIFY(!directory->canCreateInvite("30d", "0", 0));
        QVERIFY(!directory->canCreateInvite("30d", "1e3", 0));
        QVERIFY(!directory->canCreateInvite("30d", "1", 9999));
        directory->createConfiguredInvite("30d", "0", 0);
        QVERIFY(!requested(h, "POST", "/servers/1/invites/configured"));
        QVERIFY(directory->canCreateInvite("never", QString(40000, QLatin1Char('9')), 0));
        QJsonObject sentOptions;
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details")
                return {.body = inviteCollection(
                            {handlers::ServerInvite{.code = "Fresh123", .creator_id = handlers::UserId{42}}})};
            if (request.method == "POST" && request.path == "/servers/1/invites/configured") {
                sentOptions = QJsonDocument::fromJson(request.body).object();
                return {.status = 201,
                        .body = QByteArray::fromStdString(driscord::api::write(
                            configuredInvite({.code = "Fresh123", .creator_id = handlers::UserId{42}})))};
            }
            return h.respond(request);
        });
        directory->createConfiguredInvite("never", "0009223372036854775808", 0, {}, {}, {{"appearanceFont", "serif"}});
        QTRY_COMPARE(directory->createdInviteCode(), QStringLiteral("Fresh123"));
        QCOMPARE(sentOptions.value("lifetime").toString(), QStringLiteral("never"));
        QCOMPARE(sentOptions.value("max_uses").toString(), QStringLiteral("9223372036854775808"));
        QCOMPARE(sentOptions.value("appearance_font").toString(), QStringLiteral("serif"));
    }

    void inviteDecorationsPreserveOmittedChoicesAndRefreshEffectivePreview() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        const auto code = QStringLiteral("Fresh123");
        QJsonObject linkPatch;
        QJsonObject templatePatch;
        auto link = configuredInvite({.code = code.toStdString(), .creator_id = handlers::UserId{42}});
        link.appearance_effect = std::string("polar-aurora");
        link.appearance_frame = std::string("prism-edge");
        link.appearance_font = std::string("monospace");
        handlers::InviteTemplate inviteTemplate{
            .appearance_effect = std::string("paper-parade"),
            .appearance_frame = std::string("signal-panel"),
            .appearance_font = std::string("serif"),
        };

        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details") {
                return {.body = QByteArray::fromStdString(driscord::api::write(handlers::ServerInviteCollection{
                            .items = {link},
                            .server_time = "2026-10-14T12:00:00Z",
                        }))};
            }
            if (request.path == "/servers/1/invites/Fresh123/appearance" && request.method == "PATCH") {
                linkPatch = QJsonDocument::fromJson(request.body).object();
                if (linkPatch.contains("appearance_effect"))
                    link.appearance_effect = driscord::api::Nullable<std::string>{};
                if (linkPatch.contains("appearance_font"))
                    link.appearance_font = driscord::api::Nullable<std::string>{};
                return {.status = 204, .body = {}};
            }
            if (request.path == "/servers/1/invite-template") {
                if (request.method == "PATCH") {
                    templatePatch = QJsonDocument::fromJson(request.body).object();
                    inviteTemplate.appearance_frame = driscord::api::Nullable<std::string>{};
                    inviteTemplate.appearance_font = templatePatch.value("appearance_font").toString().toStdString();
                    return {.status = 204, .body = {}};
                }
                return {.body = QByteArray::fromStdString(driscord::api::write(inviteTemplate))};
            }
            if (request.path == "/invites/Fresh123/preview") {
                const auto effect = link.appearance_effect && *link.appearance_effect
                                        ? link.appearance_effect
                                        : inviteTemplate.appearance_effect;
                const auto font = link.appearance_font && *link.appearance_font ? link.appearance_font
                                                                                : inviteTemplate.appearance_font;
                return {.body = QByteArray::fromStdString(driscord::api::write(handlers::InvitePreview{
                            .server_name = "Server",
                            .appearance_effect = effect,
                            .appearance_frame = link.appearance_frame,
                            .appearance_font = font,
                        }))};
            }
            return h.respond(request);
        });
        const auto allInvitesEntry = [&] { return directory->allInvites().value("items").toList().value(0).toMap(); };

        directory->loadInvites();
        directory->loadInviteTemplate();
        directory->loadInviteCard(code);
        QTRY_COMPARE(allInvitesEntry().value("appearanceFrame").toString(), QStringLiteral("prism-edge"));
        QTRY_COMPARE(directory->inviteTemplate().value("appearanceEffect").toString(), QStringLiteral("paper-parade"));
        QTRY_COMPARE(directory->inviteCard(code).value("appearanceEffect").toString(), QStringLiteral("polar-aurora"));
        QCOMPARE(allInvitesEntry().value("appearanceFont").toString(), QStringLiteral("monospace"));
        QCOMPARE(directory->inviteTemplate().value("appearanceFont").toString(), QStringLiteral("serif"));
        QCOMPARE(directory->inviteCard(code).value("appearanceFont").toString(), QStringLiteral("monospace"));

        directory->updateInviteAppearance(code, {}, {}, {{"appearanceEffect", QString{}}});
        QCOMPARE(directory->inviteCard(code).value("state").toString(), QStringLiteral("ready"));
        QCOMPARE(allInvitesEntry().value("appearanceEffect").toString(), QStringLiteral("polar-aurora"));
        QTRY_COMPARE(directory->inviteCard(code).value("appearanceEffect").toString(), QStringLiteral("paper-parade"));
        QTRY_VERIFY(allInvitesEntry().value("appearanceEffect").toString().isEmpty());
        QCOMPARE(allInvitesEntry().value("appearanceFrame").toString(), QStringLiteral("prism-edge"));
        QVERIFY(linkPatch.value("appearance_effect").isNull());
        QVERIFY(!linkPatch.contains("appearance_frame"));
        QVERIFY(!linkPatch.contains("appearance_font"));

        directory->updateInviteTemplate({}, {}, {{"appearanceFrame", QString{}}, {"appearanceFont", "rounded"}});
        QCOMPARE(directory->inviteTemplate().value("appearanceFrame").toString(), QStringLiteral("signal-panel"));
        QTRY_VERIFY(!directory->inviteTemplateLoading());
        QVERIFY(directory->inviteTemplate().value("appearanceFrame").toString().isEmpty());
        QCOMPARE(directory->inviteTemplate().value("appearanceEffect").toString(), QStringLiteral("paper-parade"));
        QVERIFY(templatePatch.value("appearance_frame").isNull());
        QVERIFY(!templatePatch.contains("appearance_effect"));
        QCOMPARE(templatePatch.value("appearance_font").toString(), QStringLiteral("rounded"));
        QCOMPARE(directory->inviteTemplate().value("appearanceFont").toString(), QStringLiteral("rounded"));

        directory->updateInviteAppearance(code, {}, {}, {{"appearanceFont", QString{}}});
        QTRY_COMPARE(directory->inviteCard(code).value("appearanceFont").toString(), QStringLiteral("rounded"));
        QTRY_VERIFY(allInvitesEntry().value("appearanceFont").toString().isEmpty());
        QVERIFY(linkPatch.value("appearance_font").isNull());
        directory->previewInvite(code);
        QTRY_COMPARE(directory->invitePreview().value("appearanceFont").toString(), QStringLiteral("rounded"));
    }

    void invitesCanBeCreatedCopiedListedAndRevoked() {
        SessionHarness h;
        QVERIFY(h.ready());
        const handlers::ServerInvite invite{.code = "aB3dE6gH",
                                            .creator_id = handlers::UserId{42},
                                            .created_at = "2026-10-12T12:00:00Z"};
        bool revoked = false;
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path == "/servers/1/invites/configured")
                return {.status = 201,
                        .body = QByteArray::fromStdString(driscord::api::write(configuredInvite(invite)))};
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details")
                return {.body =
                            inviteCollection(revoked ? std::vector<handlers::ServerInvite>{} : std::vector{invite})};
            if (request.method == "DELETE" && request.path == "/servers/1/invites/aB3dE6gH") {
                revoked = true;
                return {.status = 204, .body = {}};
            }
            return h.respond(request);
        });
        auto* directory = h.directory();
        QVERIFY(directory->canCreateSelectedInvite());
        QVERIFY(directory->canManageSelectedInvites());
        QSignalSpy changed(directory, &Directory::invitesChanged);
        directory->createInvite();
        QVERIFY(directory->inviteBusy());
        QTRY_COMPARE(directory->createdInviteCode(), QStringLiteral("aB3dE6gH"));
        QTRY_VERIFY(!directory->inviteBusy());
        QVERIFY(directory->inviteError().isEmpty());
        QCOMPARE(directory->invites().size(), 1);
        const auto record = directory->invites().first().toMap();
        QCOMPARE(record.value("creatorId").toInt(), 42);
        QCOMPARE(record.value("createdAt").toString(), QStringLiteral("2026-10-12T12:00:00Z"));
        const auto link = h.http.baseUrl() + QStringLiteral("/invites/aB3dE6gH");
        QCOMPARE(record.value("link").toString(), link);
        directory->copyInviteCode(QStringLiteral(" aB3dE6gH "));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("aB3dE6gH"));
        directory->copyInviteLink(QStringLiteral("aB3dE6gH"));
        QCOMPARE(QGuiApplication::clipboard()->text(), link);
        directory->copyInviteCode(QStringLiteral("invalid"));
        QCOMPARE(QGuiApplication::clipboard()->text(), link);
        directory->loadInvites();
        QTRY_VERIFY(!directory->inviteBusy());
        QVERIFY(requested(h, "GET", "/servers/1/invites/details"));
        QCOMPARE(directory->invites().size(), 1);
        directory->deleteInvite(QStringLiteral("aB3dE6gH"));
        QTRY_VERIFY(revoked && !directory->inviteBusy());
        QVERIFY(directory->invites().isEmpty());
        QVERIFY(directory->createdInviteCode().isEmpty());
        QVERIFY(changed.count() >= 6);
        const auto creation =
            std::find_if(h.http.requests().cbegin(), h.http.requests().cend(), [](const auto& request) {
                return request.method == "POST" && request.path == "/servers/1/invites/configured";
            });
        QVERIFY(creation != h.http.requests().cend());
        QCOMPARE(creation->headers.value("authorization"), QByteArray("Bearer acc-1"));
    }

    void inviteRowsStayStableDuringRequestsAndUnrelatedChanges() {
        SessionHarness h;
        QVERIFY(h.ready());
        const handlers::ServerInvite older{.code = "Older123",
                                           .creator_id = handlers::UserId{42},
                                           .created_at = "2026-10-12T11:00:00Z"};
        const handlers::ServerInvite retained{.code = "Other456",
                                              .creator_id = handlers::UserId{42},
                                              .created_at = "2026-10-12T10:00:00Z"};
        const handlers::ServerInvite created{.code = "Fresh123",
                                             .creator_id = handlers::UserId{42},
                                             .created_at = "2026-10-12T12:00:00Z"};
        bool wasCreated = false;
        bool wasDeleted = false;
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path == "/servers/1/invites/configured") {
                wasCreated = true;
                return {.status = 201,
                        .body = QByteArray::fromStdString(driscord::api::write(configuredInvite(created)))};
            }
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details") {
                std::vector items{retained};
                if (!wasDeleted)
                    items.insert(items.begin(), older);
                if (wasCreated)
                    items.insert(items.begin(), created);
                return {.body = inviteCollection(items)};
            }
            if (request.method == "DELETE" && request.path == "/servers/1/invites/Older123") {
                wasDeleted = true;
                return {.status = 204, .body = {}};
            }
            return h.respond(request);
        });
        auto* directory = h.directory();
        auto* model = directory->inviteModel();
        directory->loadInvites();
        QTRY_COMPARE(model->count(), 2);
        const QPersistentModelIndex retainedIndex(model->index(model->indexOfId(QStringLiteral("Other456"))));
        QVERIFY(retainedIndex.isValid());
        QSignalSpy reset(model, &QAbstractItemModel::modelReset);
        QSignalSpy inserted(model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy moved(model, &QAbstractItemModel::rowsMoved);
        QSignalSpy changed(model, &QAbstractItemModel::dataChanged);

        directory->loadInvites();
        QVERIFY(directory->inviteBusy());
        QCOMPARE(inserted.count(), 0);
        QCOMPARE(removed.count(), 0);
        QTRY_VERIFY(!directory->inviteBusy());
        QCOMPARE(inserted.count(), 0);
        QCOMPARE(removed.count(), 0);
        QCOMPARE(moved.count(), 0);
        QCOMPARE(changed.count(), 0);

        directory->createInvite();
        QVERIFY(directory->inviteBusy());
        QCOMPARE(inserted.count(), 0);
        QTRY_COMPARE(model->count(), 3);
        QTRY_VERIFY(!directory->inviteBusy());
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(removed.count(), 0);
        QVERIFY(retainedIndex.isValid());
        QCOMPARE(model->get(retainedIndex.row()).value("code").toString(), QStringLiteral("Other456"));

        directory->deleteInvite(QStringLiteral("Older123"));
        QVERIFY(directory->inviteBusy());
        QCOMPARE(removed.count(), 0);
        QTRY_COMPARE(model->count(), 2);
        QCOMPARE(removed.count(), 1);
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(reset.count(), 0);
        QVERIFY(retainedIndex.isValid());
        QCOMPARE(model->get(retainedIndex.row()).value("code").toString(), QStringLiteral("Other456"));
        QCOMPARE(directory->invites().size(), 2);
    }

    void ownInvitesAndCreatorsAreRestoredFromTheServer() {
        SessionHarness h;
        QVERIFY(h.ready());
        const auto creator = user(77, "former-member");
        const handlers::ServerInvite own{.code = "Saved123",
                                         .creator_id = handlers::UserId{42},
                                         .created_at = "2026-10-12T12:00:00Z",
                                         .creator = user(42, "alice")};
        const handlers::ServerInvite departed{.code = "Other456",
                                              .creator_id = handlers::UserId{77},
                                              .created_at = "2026-10-11T12:00:00Z",
                                              .creator = creator};
        bool revoked = false;
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/invites/own/details")
                return {.body = inviteCollection(revoked ? std::vector<handlers::ServerInvite>{} : std::vector{own})};
            if (request.path == "/servers/1/invites/details")
                return {.body = inviteCollection(revoked ? std::vector{departed} : std::vector{own, departed})};
            if (request.method == "DELETE" && request.path == "/servers/1/invites/Saved123") {
                revoked = true;
                return {.status = 204, .body = {}};
            }
            return h.respond(request);
        });
        auto* directory = h.directory();
        directory->loadOwnInvite();
        QVERIFY(directory->ownInviteLoading());
        QTRY_VERIFY(directory->ownInviteKnown());
        QCOMPARE(directory->ownInviteCode(), QStringLiteral("Saved123"));
        directory->loadInvites();
        QTRY_COMPARE(directory->inviteModel()->count(), 2);
        const auto row = directory->inviteModel()->get(1);
        QCOMPARE(row.value("creatorUsername").toString(), QStringLiteral("former-member"));
        QVERIFY(!row.value("creatorName").toString().isEmpty());
        QVERIFY(h.session->users()->cache().find(handlers::UserId{77}) != nullptr);
        QCOMPARE(std::ranges::count_if(
                     h.http.requests(),
                     [](const auto& request) { return request.method == "POST" && request.path == "/users/search"; }),
                 0);
        directory->deleteInvite(QStringLiteral("Saved123"));
        QTRY_VERIFY(revoked && !directory->inviteBusy());
        QVERIFY(directory->ownInviteCode().isEmpty());
        QVERIFY(directory->ownInviteKnown());
        directory->loadOwnInvite();
        QTRY_VERIFY(!directory->ownInviteLoading());
        QVERIFY(directory->ownInviteCode().isEmpty());
    }

    void invitePreviewUsesTheConfiguredApiWithoutJoining() {
        SessionHarness h;
        QVERIFY(h.ready());
        const handlers::InvitePreview preview{.server_name = "<b>Team</b>",
                                              .server_description = std::string("A place to talk"),
                                              .avatar_url = std::string("https://cdn.example.test/icon.png"),
                                              .member_count = 42,
                                              .online_count = 8};
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "GET" && request.path == "/invites/aB3dE6gH/preview")
                return {.body = QByteArray::fromStdString(driscord::api::write(preview))};
            return h.respond(request);
        });
        auto* directory = h.directory();
        const auto link = h.http.baseUrl() + QStringLiteral("/invites/aB3dE6gH");
        QSignalSpy changed(directory, &Directory::invitePreviewChanged);
        directory->previewInvite(link);
        QVERIFY(directory->invitePreviewLoading());
        QVERIFY(directory->invitePreview().isEmpty());
        QTRY_VERIFY(!directory->invitePreviewLoading());
        const auto card = directory->invitePreview();
        QCOMPARE(card.value("serverName").toString(), QStringLiteral("<b>Team</b>"));
        QCOMPARE(card.value("serverDescription").toString(), QStringLiteral("A place to talk"));
        QCOMPARE(card.value("avatarUrl").toString(), QStringLiteral("https://cdn.example.test/icon.png"));
        QCOMPARE(card.value("memberCount").toInt(), 42);
        QCOMPARE(card.value("onlineCount").toInt(), 8);
        QCOMPARE(directory->invitePreviewCode(), QStringLiteral("aB3dE6gH"));
        QCOMPARE(directory->selectedServerId(), 1);
        QVERIFY(directory->invitePreviewError().isEmpty());
        QVERIFY(h.notices.text().isEmpty());
        QVERIFY(requested(h, "GET", "/invites/aB3dE6gH/preview"));
        QVERIFY(!requested(h, "POST", "/invites/aB3dE6gH/accept-context"));
        QVERIFY(changed.count() >= 2);
        directory->previewInvite({});
        QVERIFY(directory->invitePreview().isEmpty());
        QVERIFY(directory->invitePreviewCode().isEmpty());
    }

    void invitePreviewErrorsStayLocalAndNullableMetadataIsSupported() {
        SessionHarness h;
        QVERIFY(h.ready());
        const handlers::InvitePreview preview{.server_name = "Team",
                                              .server_description = {},
                                              .avatar_url = {},
                                              .member_count = 0,
                                              .online_count = 0};
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/invites/aB3dE6gH/preview")
                return {.status = 404, .body = R"({"detail":"Invalid invite code"})"};
            if (request.path == "/invites/Ab12Cd34/preview")
                return {.status = 500, .body = R"({"detail":"Internal error"})"};
            if (request.path == "/invites/Ef56Gh78/preview")
                return {.body = QByteArray::fromStdString(driscord::api::write(preview))};
            return h.respond(request);
        });
        auto* directory = h.directory();
        directory->previewInvite(QStringLiteral("aB3dE6gH"));
        QTRY_VERIFY(directory->invitePreviewError().contains(QStringLiteral("invalid")));
        QVERIFY(directory->invitePreview().isEmpty());
        directory->previewInvite(QStringLiteral("Ab12Cd34"));
        QTRY_VERIFY(directory->invitePreviewError().contains(QStringLiteral("Couldn't load")));
        QVERIFY(!directory->invitePreviewLoading());
        directory->previewInvite(QStringLiteral("https://foreign.test/invites/Ef56Gh78"));
        QVERIFY(directory->invitePreviewError().contains(QStringLiteral("invalid")));
        QVERIFY(!requested(h, "GET", "/invites/Ef56Gh78/preview"));
        directory->previewInvite(QStringLiteral("Ef56Gh78"));
        QTRY_VERIFY(!directory->invitePreviewLoading());
        QVERIFY(directory->invitePreviewError().isEmpty());
        const auto card = directory->invitePreview();
        QCOMPARE(card.value("serverDescription").toString(), QString{});
        QCOMPARE(card.value("avatarUrl").toString(), QString{});
        QCOMPARE(card.value("memberCount").toInt(), 0);
        QVERIFY(h.notices.text().isEmpty());
        QCOMPARE(directory->selectedServerId(), 1);
        QVERIFY(!requested(h, "POST", "/invites/Ef56Gh78/accept"));
    }

    void anInviteLinkJoinsItsServerThroughTheConfiguredApi() {
        SessionHarness h;
        QVERIFY(h.ready());
        const auto joined = test_support::server(9, "Joined", handlers::Role::Member, {}, {});
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path == "/invites/aB3dE6gH/accept-context")
                return {.body = QByteArray::fromStdString(driscord::api::write(
                            handlers::ContextualInviteAcceptance{.server = joined, .target_channel_id = {}}))};
            return h.respond(request);
        });
        auto* directory = h.directory();
        const auto link = h.http.baseUrl() + QStringLiteral("/invites/aB3dE6gH");
        QVERIFY(directory->canAcceptInvite(link));
        QVERIFY(directory->canAcceptInvite(QStringLiteral(" aB3dE6gH ")));
        QVERIFY(!directory->canAcceptInvite(QStringLiteral("https://another.test/invites/aB3dE6gH")));
        QVERIFY(!directory->canAcceptInvite(link + QStringLiteral("?redirect=elsewhere")));
        directory->acceptInvite(QStringLiteral("https://another.test/invites/aB3dE6gH"));
        QVERIFY(!requested(h, "POST", "/invites/aB3dE6gH/accept-context"));
        directory->acceptInvite(QStringLiteral("  ") + link + QStringLiteral("\n"));
        QTRY_COMPARE(directory->selectedServerId(), 9);
        QCOMPARE(directory->selectedServerName(), QStringLiteral("Joined"));
        QVERIFY(requested(h, "POST", "/invites/aB3dE6gH/accept-context"));
        QVERIFY(h.calls.joins.isEmpty());
        QVERIFY(h.notices.text().isEmpty());
    }

    void inviteFailuresHaveSpecificMessages() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/invites/configured")
                return {.status = 409, .body = R"({"detail":"Invite limit reached"})"};
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details")
                return {.body = inviteCollection({})};
            if (request.path == "/invites/aB3dE6gH/accept-context")
                return {.status = 500, .body = R"({"detail":"Internal error"})"};
            if (request.path == "/invites/Ab12Cd34/accept-context")
                return {.status = 404,
                        .body = R"({"code":"invite_invalid","detail":"This invitation is no longer available"})"};
            return h.respond(request);
        });
        auto* directory = h.directory();
        directory->createInvite();
        QTRY_VERIFY(!directory->inviteBusy());
        QVERIFY(directory->inviteError().contains(QStringLiteral("invite limit")));
        QVERIFY(directory->createdInviteCode().isEmpty());
        directory->acceptInvite(QStringLiteral("aB3dE6gH"));
        QTRY_COMPARE(h.notices.text(), QStringLiteral("Failed to join the server. Try again. Internal error"));
        directory->acceptInvite(QStringLiteral("Ab12Cd34"));
        QTRY_COMPARE(
            h.notices.text(),
            QStringLiteral("This invite is invalid or has been revoked: This invitation is no longer available"));
        QCOMPARE(directory->selectedServerId(), 1);
    }

    void inviteTargetJoinsAfterMembership() {
        SessionHarness h;
        QVERIFY(h.ready());
        const auto joined =
            test_support::server(9, "Joined", handlers::Role::Member, {test_support::channel(90, "Voice")}, {});
        h.http.setHandler([&](const HttpRequest& request) {
            if (request.path == "/invites/aB3dE6gH/accept-context")
                return acceptedInvite(joined, 90);
            return h.respond(request);
        });
        QSignalSpy failure(h.session.get(), &Session::inviteVoiceUnavailable);
        QSignalSpy accepted(h.directory(), &Directory::inviteAccepted);
        h.directory()->acceptInvite(QStringLiteral("aB3dE6gH"));
        h.directory()->previewInvite({});
        QTRY_COMPARE(h.calls.joins.size(), 1);
        QCOMPARE(accepted.count(), 1);
        QCOMPARE(accepted.front()[0].toLongLong(), 9);
        QCOMPARE(accepted.front()[1].toLongLong(), 90);
        QVERIFY(accepted.front()[2].toULongLong() > 0);
        QCOMPARE(h.directory()->selectedServerId(), 9);
        QCOMPARE(h.directory()->selectedChannelId(), 90);
        QCOMPARE(h.calls.joins.front().channelId, handlers::ChannelId{90});
        QVERIFY(h.directory()->core().server(handlers::ServerId{9}));
        QVERIFY(!requested(h, "GET", "/servers/9"));
        auto* call = h.session->call();
        QVERIFY(call);
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(call->connected());
        h.calls.simulateEnded(call->id(), driscord::call::EndReason::Disconnected);
        QTRY_VERIFY(!h.session->call());
        QCOMPARE(failure.count(), 0);
        QCOMPARE(h.notices.text(), QStringLiteral("The server ended the call."));
        QCOMPARE(h.calls.joins.size(), 1);
    }

    void applicationProxyChangeReplacesCallTransports() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(call->connected());
        h.calls.log.clear();
        h.session->routeChanged(true);
        QVERIFY(h.calls.log.contains(QStringLiteral("proxyChanged:%1").arg(call->id())));
        QVERIFY(h.calls.log.contains(QStringLiteral("roomPreview:")));
        QCOMPARE(h.session->call(), call);
    }

    void inviteCurrentConnectedTargetDoesNotRejoin() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        h.calls.simulateConnected(call->id());
        QTRY_VERIFY(call->connected());
        h.http.setHandler([&](const HttpRequest& request) {
            if (request.path == "/invites/aB3dE6gH/accept-context")
                return acceptedInvite(h.documents.value(1), 10);
            return h.respond(request);
        });
        h.calls.log.clear();
        QSignalSpy accepted(h.directory(), &Directory::inviteAccepted);
        h.directory()->acceptInvite(QStringLiteral("aB3dE6gH"));
        QTRY_COMPARE(accepted.count(), 1);
        QCOMPARE(h.session->call(), call);
        QCOMPARE(h.calls.joins.size(), 1);
        QVERIFY(h.calls.log.isEmpty());
    }

    void inviteTargetFailureKeepsServerMembership_data() {
        QTest::addColumn<int>("reason");
        QTest::newRow("media-denied") << int(driscord::call::EndReason::NoLongerAllowed);
        QTest::newRow("initial-connect-failed") << int(driscord::call::EndReason::Disconnected);
        QTest::newRow("token-unavailable") << int(driscord::call::EndReason::TokenUnavailable);
    }

    void inviteTargetFailureKeepsServerMembership() {
        QFETCH(int, reason);
        SessionHarness h;
        QVERIFY(h.ready());
        const auto joined =
            test_support::server(9, "Joined", handlers::Role::Member, {test_support::channel(90, "Voice")}, {});
        int accepts = 0;
        h.http.setHandler([&](const HttpRequest& request) {
            if (request.path == "/invites/aB3dE6gH/accept-context") {
                ++accepts;
                return acceptedInvite(joined, 90);
            }
            return h.respond(request);
        });
        QSignalSpy failure(h.session.get(), &Session::inviteVoiceUnavailable);
        h.directory()->acceptInvite(QStringLiteral("aB3dE6gH"));
        QTRY_VERIFY(h.session->call());
        const auto id = h.session->call()->id();
        if (reason == int(driscord::call::EndReason::NoLongerAllowed)) {
            h.livekitResponse = {.status = 403, .body = R"({"detail":"Media admission denied"})"};
            h.calls.simulateTokenNeeded(id, 44, driscord::api::Freshness::Fresh);
            QTRY_VERIFY(h.calls.log.contains(QStringLiteral("token:%1:44:none").arg(id)));
            QVERIFY(requested(h, "POST", "/servers/9/channels/90/livekit-token"));
            QVERIFY(!h.calls.access);
        }
        h.calls.simulateEnded(id, static_cast<driscord::call::EndReason>(reason));
        QTRY_COMPARE(failure.count(), 1);
        QCOMPARE(failure.front().front().toString(),
                 QStringLiteral("Could not connect to the voice channel. You joined the server and can choose another "
                                "available channel."));
        QVERIFY(h.notices.text().isEmpty());
        QVERIFY(h.directory()->core().server(handlers::ServerId{9}));
        QCOMPARE(h.directory()->selectedServerId(), 9);
        h.calls.simulateEnded(id, driscord::call::EndReason::Disconnected);
        QTest::qWait(30);
        QCOMPARE(failure.count(), 1);
        QCOMPARE(accepts, 1);
        QVERIFY(!requested(h, "DELETE", "/servers/9/members/me"));
    }

    void inviteWhileAnotherCallUsesNormalSwitching() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        const auto oldId = h.session->call()->id();
        h.calls.simulateConnected(oldId);
        QTRY_VERIFY(h.session->call()->connected());
        h.http.setHandler([&](const HttpRequest& request) {
            if (request.path == "/invites/aB3dE6gH/accept-context")
                return acceptedInvite(h.documents.value(1), 11);
            return h.respond(request);
        });
        QSignalSpy failure(h.session.get(), &Session::inviteVoiceUnavailable);
        h.directory()->acceptInvite(QStringLiteral("aB3dE6gH"));
        QTRY_COMPARE(h.calls.joins.size(), 2);
        const auto newId = h.session->call()->id();
        QVERIFY(newId != oldId);
        QVERIFY(h.calls.log.contains(QStringLiteral("leave:%1").arg(oldId)));
        h.calls.simulateEnded(oldId, driscord::call::EndReason::NoLongerAllowed);
        QTest::qWait(30);
        QCOMPARE(failure.count(), 0);
        QCOMPARE(h.session->call()->id(), newId);
        h.calls.simulateEnded(newId, driscord::call::EndReason::NoLongerAllowed);
        QTRY_COMPARE(failure.count(), 1);
    }

    void inviteTargetDeletedOrForbiddenAfterAccept_data() {
        QTest::addColumn<bool>("afterAccept");
        QTest::addColumn<bool>("forbidden");
        QTest::addColumn<int>("terminalReason");
        QTest::addColumn<bool>("queuedConnected");
        const auto denied = int(driscord::call::EndReason::NoLongerAllowed);
        const auto disconnected = int(driscord::call::EndReason::Disconnected);
        QTest::newRow("missing-viewer-target") << false << false << denied << false;
        QTest::newRow("forbidden-viewer-target") << false << true << denied << false;
        QTest::newRow("deleted-before-connect-denied") << true << false << denied << false;
        QTest::newRow("deleted-before-connect-disconnected") << true << false << disconnected << false;
        QTest::newRow("permission-lost-before-connect-denied") << true << true << denied << false;
        QTest::newRow("permission-lost-before-connect-disconnected") << true << true << disconnected << false;
        QTest::newRow("deleted-queued-connected-denied") << true << false << denied << true;
        QTest::newRow("deleted-queued-connected-disconnected") << true << false << disconnected << true;
        QTest::newRow("permission-lost-queued-connected-denied") << true << true << denied << true;
        QTest::newRow("permission-lost-queued-connected-disconnected") << true << true << disconnected << true;
    }

    void inviteTargetDeletedOrForbiddenAfterAccept() {
        QFETCH(bool, afterAccept);
        QFETCH(bool, forbidden);
        QFETCH(int, terminalReason);
        QFETCH(bool, queuedConnected);
        SessionHarness h;
        QVERIFY(h.ready());
        auto joined =
            test_support::server(9, "Joined", handlers::Role::Member, {test_support::channel(90, "Voice")}, {});
        const auto invalidateTarget = [&] {
            if (forbidden) {
                joined.authorization_mode = handlers::AuthorizationMode::Roles;
                joined.permissions = std::vector{handlers::Permission::ViewChannel};
                joined.channels.front().permissions = std::vector{handlers::Permission::ViewChannel};
            } else
                joined.channels.clear();
            ++joined.version;
        };
        if (!afterAccept)
            invalidateTarget();
        h.http.setHandler([&](const HttpRequest& request) {
            if (request.path == "/invites/aB3dE6gH/accept-context")
                return acceptedInvite(joined, 90);
            return h.respond(request);
        });
        QSignalSpy failure(h.session.get(), &Session::inviteVoiceUnavailable);
        driscord::call::CallId callId = 0;
        connect(h.session.get(), &Session::inviteVoiceUnavailable, h.session.get(), [&] {
            if (callId) {
                if (queuedConnected)
                    h.calls.simulateConnected(callId);
                h.calls.simulateEnded(callId, static_cast<driscord::call::EndReason>(terminalReason));
            }
        });
        h.directory()->acceptInvite(QStringLiteral("aB3dE6gH"));
        if (afterAccept) {
            QTRY_VERIFY(h.session->call());
            callId = h.session->call()->id();
            invalidateTarget();
            h.documents.insert(9, joined);
            h.sendDocument(9);
        }
        QTRY_COMPARE(failure.count(), 1);
        if (afterAccept)
            QTRY_VERIFY(!h.session->call());
        QCOMPARE(failure.count(), 1);
        QVERIFY(h.directory()->core().server(handlers::ServerId{9}));
        QCOMPARE(h.directory()->selectedServerId(), 9);
        QVERIFY(h.notices.text().isEmpty());
        QCOMPARE(h.calls.joins.size(), afterAccept ? 1 : 0);
    }

    void ordinaryCallFailureKeepsItsNormalNotice_data() {
        QTest::addColumn<int>("reason");
        QTest::addColumn<QString>("message");
        QTest::newRow("denied") << int(driscord::call::EndReason::NoLongerAllowed)
                                << QStringLiteral("You can no longer join this voice channel.");
        QTest::newRow("disconnected") << int(driscord::call::EndReason::Disconnected)
                                      << QStringLiteral("The server ended the call.");
    }

    void ordinaryCallFailureKeepsItsNormalNotice() {
        QFETCH(int, reason);
        QFETCH(QString, message);
        SessionHarness h;
        QVERIFY(h.ready());
        QSignalSpy failure(h.session.get(), &Session::inviteVoiceUnavailable);
        h.session->joinVoiceChannel(1, 10);
        QVERIFY(h.session->call());
        h.calls.simulateEnded(h.session->call()->id(), static_cast<driscord::call::EndReason>(reason));
        QTRY_VERIFY(!h.session->call());
        QCOMPARE(h.notices.text(), message);
        QCOMPARE(failure.count(), 0);
    }

    void invitePresentedFailureConsumesOnlyItsTerminalNotice_data() {
        QTest::addColumn<int>("nextAction");
        QTest::addColumn<bool>("queuedConnected");
        QTest::newRow("new-invite-request") << 0 << false;
        QTest::newRow("selection-change") << 1 << false;
        QTest::newRow("ordinary-call-switch") << 2 << false;
        QTest::newRow("new-invite-request-queued-connected") << 0 << true;
        QTest::newRow("selection-change-queued-connected") << 1 << true;
        QTest::newRow("ordinary-call-switch-queued-connected") << 2 << true;
    }

    void invitePresentedFailureConsumesOnlyItsTerminalNotice() {
        QFETCH(int, nextAction);
        QFETCH(bool, queuedConnected);
        SessionHarness h;
        QVERIFY(h.ready());
        auto joined = test_support::server(9,
                                           "Joined",
                                           handlers::Role::Member,
                                           {test_support::channel(90, "Target"), test_support::channel(91, "Other")},
                                           {});
        h.http.setHandler([&](const HttpRequest& request) {
            if (request.path == "/invites/aB3dE6gH/accept-context")
                return acceptedInvite(joined, 90);
            if (request.path == "/invites/Ab12Cd34/accept-context")
                return acceptedInvite(joined, std::nullopt);
            return h.respond(request);
        });
        QSignalSpy failure(h.session.get(), &Session::inviteVoiceUnavailable);
        h.directory()->acceptInvite(QStringLiteral("aB3dE6gH"));
        QTRY_VERIFY(h.session->call());
        const auto oldId = h.session->call()->id();
        connect(h.session.get(), &Session::inviteVoiceUnavailable, h.session.get(), [&] {
            if (nextAction == 0)
                h.directory()->acceptInvite(QStringLiteral("Ab12Cd34"));
            else if (nextAction == 1)
                h.directory()->selectServer(2);
            else
                h.session->joinVoiceChannel(9, 91);
            if (queuedConnected)
                h.calls.simulateConnected(oldId);
            h.calls.simulateEnded(oldId, driscord::call::EndReason::NoLongerAllowed);
        });
        joined.channels.erase(joined.channels.begin());
        ++joined.version;
        h.documents.insert(9, joined);
        h.sendDocument(9);
        QTRY_COMPARE(failure.count(), 1);
        QTRY_VERIFY(!h.session->call() || h.session->call()->id() != oldId);
        QVERIFY(h.notices.text().isEmpty());
        if (nextAction != 2) {
            h.directory()->selectServer(9);
            h.session->joinVoiceChannel(9, 91);
        }
        QVERIFY(h.session->call());
        QVERIFY(h.session->call()->id() != oldId);
        h.calls.simulateEnded(h.session->call()->id(), driscord::call::EndReason::Disconnected);
        QTRY_VERIFY(!h.session->call());
        QCOMPARE(h.notices.text(), QStringLiteral("The server ended the call."));
        QCOMPARE(failure.count(), 1);
    }

    void staleInviteVoiceReplyIsIgnored_data() {
        QTest::addColumn<int>("cancel");
        QTest::newRow("selection-roundtrip") << 0;
        QTest::newRow("new-invite-request") << 1;
        QTest::newRow("server-only-invite") << 2;
        QTest::newRow("account-ended") << 3;
        QTest::newRow("user-leave") << 4;
        QTest::newRow("normal-channel-switch") << 5;
        QTest::newRow("server-selection-roundtrip") << 6;
    }

    void staleInviteVoiceReplyIsIgnored() {
        QFETCH(int, cancel);
        SessionHarness h;
        QVERIFY(h.ready());
        h.http.setHandler([&](const HttpRequest& request) {
            if (request.path == "/invites/aB3dE6gH/accept-context")
                return acceptedInvite(h.documents.value(1), 10);
            if (request.path == "/invites/Ab12Cd34/accept-context") {
                auto response = acceptedInvite(h.documents.value(1), std::nullopt);
                response.delayMs = cancel == 1 ? 100 : 0;
                return response;
            }
            return h.respond(request);
        });
        QSignalSpy failure(h.session.get(), &Session::inviteVoiceUnavailable);
        h.directory()->acceptInvite(QStringLiteral("aB3dE6gH"));
        QTRY_VERIFY(h.session->call());
        const auto id = h.session->call()->id();
        if (cancel == 0) {
            h.directory()->selectChannel(11);
            h.directory()->selectChannel(10);
        } else if (cancel == 1 || cancel == 2) {
            h.directory()->acceptInvite(QStringLiteral("Ab12Cd34"));
            if (cancel == 2)
                QTest::qWait(50);
        } else if (cancel == 3)
            h.session->end();
        else if (cancel == 4)
            h.session->leaveCall();
        else if (cancel == 5)
            h.session->joinVoiceChannel(1, 11);
        else {
            h.directory()->selectServer(2);
            h.directory()->selectServer(1);
            h.directory()->selectChannel(10);
        }
        h.calls.simulateEnded(id, driscord::call::EndReason::NoLongerAllowed);
        QTest::qWait(150);
        QCOMPARE(failure.count(), 0);
    }

    void customRolesGroupOnlineMembersAndUseTheHighestAvailableColour() {
        SessionHarness h;
        withRoles(h);
        h.presence = {room(11, user(7, "bob", 1, "Bob B"))};
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QCOMPARE(directory->memberCount(), 4);
        const auto bob = memberOf(*directory, 7);
        QCOMPARE(bob.value("roleId").toInt(), 101);
        QCOMPARE(bob.value("roleLabel").toString(), QStringLiteral("Builders"));
        QCOMPARE(bob.value("roleColor").toString(), QStringLiteral("#7db7ff"));
        QCOMPARE(bob.value("section").toString(), QStringLiteral("Builders"));
        QCOMPARE(bob.value("sectionCount").toInt(), 1);
        QVERIFY(bob.value("inVoice").toBool());
        QCOMPARE(memberOf(*directory, 8).value("section").toString(), QStringLiteral("Builders"));
        QCOMPARE(memberOf(*directory, 8).value("sectionCount").toInt(), 1);
        QVERIFY(memberOf(*directory, 8).value("startsSection").toBool());
        QCOMPARE(memberOf(*directory, 42).value("section").toString(), QStringLiteral("Online"));
        QCOMPARE(memberOf(*directory, 9).value("section").toString(), QStringLiteral("Offline"));
        QCOMPARE(directory->members().at(0).toMap().value("id").toInt(), 7);
        QCOMPARE(directory->members().at(1).toMap().value("id").toInt(), 8);
        QCOMPARE(directory->members().at(2).toMap().value("id").toInt(), 42);
        QCOMPARE(directory->members().at(3).toMap().value("id").toInt(), 9);
        const auto profile = directory->memberProfile(7);
        QCOMPARE(profile.value("roles").toList().size(), 2);
        QVERIFY(profile.value("rolesSupported").toBool());
        QVERIFY(!profile.value("isYou").toBool());
        QCOMPARE(profile.value("roleColor").toString(), QStringLiteral("#7db7ff"));
        QVERIFY(profile.value("inVoice").toBool());
        QCOMPARE(profile.value("channelId").toInt(), 11);
        QCOMPARE(profile.value("channelName").toString(), directory->channelName(handlers::ChannelId{11}));
        QCOMPARE(profile.value("peerKey").toString(), QStringLiteral("p9"));
        QVERIFY(profile.value("roles").toList().first().toMap().value("canAssign").toBool());
        QVERIFY(!profile.value("isOwner").toBool());
        QVERIFY(directory->memberProfile(42).value("isOwner").toBool());
        QVERIFY(directory->memberProfile(42).value("isYou").toBool());

        h.gateway.frame(handlers::ServerFrame{
            handlers::UserPresenceFrame{.user_id = handlers::UserId{42}, .status = handlers::UserStatus::Dnd}});
        QTRY_COMPARE(memberOf(*directory, 42).value("status").toString(), QStringLiteral("dnd"));
        QCOMPARE(memberOf(*directory, 42).value("section").toString(), QStringLiteral("Online"));

        h.gateway.frame(handlers::ServerFrame{
            handlers::UserPresenceFrame{.user_id = handlers::UserId{7}, .status = handlers::UserStatus::Offline}});
        QTRY_COMPARE(memberOf(*directory, 7).value("section").toString(), QStringLiteral("Offline"));
        QVERIFY(!memberOf(*directory, 7).value("inVoice").toBool());
        QCOMPARE(memberOf(*directory, 7).value("roleColor").toString(), QStringLiteral("#7db7ff"));
        const auto offlineProfile = directory->memberProfile(7);
        QVERIFY(!offlineProfile.value("inVoice").toBool());
        QCOMPARE(offlineProfile.value("channelId").toInt(), -1);
        QVERIFY(offlineProfile.value("channelName").toString().isEmpty());
        QVERIFY(offlineProfile.value("peerKey").toString().isEmpty());
    }

    void ordinaryServerActivityExcludesSpaceVoiceAndUsesUnselectedDocuments() {
        SessionHarness h;
        auto normal = room(20, user(7, "bob"));
        normal.server_id = handlers::ServerId{2};
        auto managed = room(1201, user(8, "carol"));
        managed.server_id = normal.server_id;
        managed.peers.front().publishing = {handlers::ConnectionId::Screen};
        h.presence = {normal, managed};
        QVERIFY(h.ready());
        h.sendDocument(2);
        QTRY_COMPARE(h.directory()->normalServerActivity().value("2").toString(), QStringLiteral("voice"));
        QCOMPARE(h.directory()->selectedServerId(), 1);
        normal.peers.clear();
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = normal}});
        QTRY_VERIFY(h.directory()->normalServerActivity().isEmpty());
        managed.peers.clear();
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = managed}});
        normal = room(20, user(7, "bob"));
        normal.server_id = handlers::ServerId{2};
        normal.peers.front().publishing = {handlers::ConnectionId::Screen};
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = normal}});
        QTRY_COMPARE(h.directory()->normalServerActivity().value("2").toString(), QStringLiteral("stream"));
    }
    void memberProfileUsesTheMembersScreenPublishingPeer() {
        SessionHarness h;
        withRoles(h);
        auto presence = room(11, user(7, "bob"));
        auto streaming = presence.peers.front();
        streaming.id = handlers::PeerId{"bob-screen"};
        streaming.publishing = {handlers::ConnectionId::Screen};
        presence.peers.push_back(streaming);
        streaming.id = handlers::PeerId{"alice-screen"};
        streaming.user = user(42, "alice");
        presence.peers.insert(presence.peers.begin(), streaming);
        h.presence = {presence};
        QVERIFY(h.ready());

        const auto profile = h.directory()->memberProfile(7);
        QVERIFY(profile.value("inVoice").toBool());
        QCOMPARE(profile.value("channelId").toInt(), 11);
        QCOMPARE(profile.value("peerKey").toString(), QStringLiteral("bob-screen"));

        presence.peers.erase(presence.peers.begin() + 2);
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = presence}});
        QCOMPARE(h.directory()->memberProfile(7).value("peerKey").toString(), QStringLiteral("p9"));

        presence.peers.erase(presence.peers.begin() + 1);
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = presence}});
        const auto absentProfile = h.directory()->memberProfile(7);
        QVERIFY(!absentProfile.value("inVoice").toBool());
        QCOMPARE(absentProfile.value("channelId").toInt(), -1);
        QVERIFY(absentProfile.value("peerKey").toString().isEmpty());
    }

    void memberProfileFallsBackToCachedPublicUsersOutsideTheServer() {
        QVariantMap profile;
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        const auto publicUser = user(77, "group-peer", 3, "Group Peer");
        h.usersBody = QByteArray::fromStdString(driscord::api::write(std::vector{publicUser}));
        connect(directory, &Directory::serverMembersChanged, directory, [directory, &profile] {
            profile = directory->memberProfile(77);
        });
        QVERIFY(directory->memberProfile(77).isEmpty());
        QVERIFY(directory->memberProfile(77).isEmpty());
        QTRY_COMPARE(profile.value("username").toString(), QStringLiteral("group-peer"));
        QCOMPARE(std::ranges::count_if(
                     h.http.requests(),
                     [](const auto& request) { return request.method == "POST" && request.path == "/users/search"; }),
                 1);
        QCOMPARE(profile.value("displayName").toString(), QStringLiteral("Group Peer"));
        QVERIFY(!profile.value("isOwner").toBool());
        QVERIFY(!profile.value("isYou").toBool());
        QVERIFY(!profile.value("rolesSupported").toBool());
        QVERIFY(!profile.value("canKick").toBool());
        QVERIFY(!profile.contains(QStringLiteral("roles")));
        QVERIFY(!profile.contains(QStringLiteral("assignableRoles")));
        QVERIFY(!profile.contains(QStringLiteral("inVoice")));
        QVERIFY(!profile.contains(QStringLiteral("channelId")));
        QVERIFY(!profile.contains(QStringLiteral("peerKey")));

        directory->selectServer(-1);
        QVERIFY(directory->memberProfile(77).contains(QStringLiteral("username")));
    }

    void memberProfilesUseTheConfirmedCallBeforeGatewayPresence() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(!directory->memberProfile(42).value("inVoice").toBool());

        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        QVERIFY(call);
        QVERIFY(!directory->memberProfile(42).value("inVoice").toBool());
        h.calls.simulateConnected(call->id());
        h.calls.simulateSelf(call->id());
        h.calls.simulatePeer(call->id(), "u:7", "bob", 7);
        QTRY_COMPARE(call->participants()->rowCount(), 2);
        QCOMPARE(directory->memberProfile(42).value("channelId").toInt(), 10);
        QCOMPARE(directory->memberProfile(7).value("channelId").toInt(), 10);
        QTRY_COMPARE(memberOf(*directory, 42).value("channelId").toInt(), 10);
        QTRY_COMPARE(memberOf(*directory, 7).value("channelId").toInt(), 10);

        auto stale = room(11, user(7, "bob"));
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = stale}});
        QCOMPARE(directory->memberProfile(42).value("channelId").toInt(), 10);
        QCOMPARE(directory->memberProfile(7).value("channelId").toInt(), 10);
        h.calls.simulateState(call->id(), driscord::call::Reconnecting{});
        QTRY_COMPARE(call->state(), Call::State::Reconnecting);
        QCOMPARE(directory->memberProfile(42).value("channelId").toInt(), 10);
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = room(10, user(42, "alice"))}});
        QCOMPARE(directory->memberProfile(7).value("channelId").toInt(), 10);

        h.calls.simulateLeft(call->id(), "u:7");
        QTRY_COMPARE(call->participants()->rowCount(), 1);
        QVERIFY(!directory->memberProfile(7).value("inVoice").toBool());
        h.session->leaveCall();
        QVERIFY(!directory->memberProfile(42).value("inVoice").toBool());
        QVERIFY(!directory->memberProfile(7).value("inVoice").toBool());
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = room(10, user(42, "alice"))}});
        QVERIFY(!directory->memberProfile(42).value("inVoice").toBool());
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = stale}});
        QVERIFY(!directory->memberProfile(42).value("inVoice").toBool());
        QVERIFY(!directory->memberProfile(7).value("inVoice").toBool());

        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = handlers::ChannelId{11}, .elapsed_ms = 0, .peers = {}}}});
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = room(11, user(7, "bob"))}});
        QCOMPARE(directory->memberProfile(7).value("channelId").toInt(), 11);
    }

    void switchingCallsDoesNotRestoreAnOldMembersChannel() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        const auto oldId = h.session->call()->id();
        h.calls.simulateConnected(oldId);
        h.calls.simulateSelf(oldId);
        QTRY_COMPARE(h.session->call()->participants()->rowCount(), 1);
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = room(10, user(42, "alice"))}});

        h.session->joinVoiceChannel(1, 11);
        auto* current = h.session->call();
        QVERIFY(current && current->id() != oldId);
        QVERIFY(!h.directory()->memberProfile(42).value("inVoice").toBool());
        h.calls.simulateConnected(current->id());
        h.calls.simulateSelf(current->id());
        QTRY_COMPARE(current->participants()->rowCount(), 1);
        QCOMPARE(h.directory()->memberProfile(42).value("channelId").toInt(), 11);
        h.calls.simulateSelf(oldId);
        h.calls.simulateEnded(oldId, driscord::call::EndReason::Left);
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = room(10, user(42, "alice"))}});
        QCoreApplication::processEvents();
        QCOMPARE(h.session->call(), current);
        QCOMPARE(h.directory()->memberProfile(42).value("channelId").toInt(), 11);
    }

    void localCallMembersStillRespectPresenceVisibility() {
        SessionHarness h;
        withRoles(h);
        h.visibility = handlers::UserVisibility::Invisible;
        for (auto& status : h.userPresence) {
            if (status.user_id == handlers::UserId{7})
                status.status = handlers::UserStatus::Offline;
        }
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        auto* call = h.session->call();
        h.calls.simulateConnected(call->id());
        h.calls.simulateSelf(call->id());
        h.calls.simulatePeer(call->id(), "u:7", "bob", 7);
        QTRY_COMPARE(call->participants()->rowCount(), 2);
        QVERIFY(!h.directory()->memberProfile(42).value("inVoice").toBool());
        QVERIFY(!h.directory()->memberProfile(7).value("inVoice").toBool());
        QTRY_COMPARE(h.directory()->voiceMemberCount(), 0);
    }

    void anOpenGroupProfileFollowsPublicUserUpdatesOutsideTheServer() {
        QVariantMap openedProfile;
        SessionHarness h;
        QVERIFY(h.ready());
        auto carol = user(8, "carol", 1, "Carol");
        QVERIFY(h.session->users()->cache().offer(carol));
        h.session->users()->cache().presence({.user_id = handlers::UserId{8}, .status = handlers::UserStatus::Online});
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{8};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.name = "Friends";
        group.version = 1;
        h.gateway.frame(handlers::ServerFrame{handlers::ConversationFrame{.conversation = group}});
        h.session->openGroup(8);
        auto* directory = h.directory();
        QCOMPARE(directory->selectedServerId(), -1);
        openedProfile = directory->memberProfile(8);
        QCOMPARE(openedProfile.value("displayName").toString(), QStringLiteral("Carol"));
        QCOMPARE(openedProfile.value("status").toString(), QStringLiteral("online"));
        QVERIFY(!openedProfile.value("rolesSupported").toBool());
        QVERIFY(!openedProfile.value("canKick").toBool());
        connect(directory, &Directory::serverMembersChanged, directory, [directory, &openedProfile] {
            openedProfile = directory->memberProfile(8);
        });

        carol = user(8, "carol", 2, "Carol Updated");
        carol.avatar_url = std::string("https://cdn.example.test/carol-v2.png");
        QVERIFY(h.session->users()->cache().offer(carol));
        QTRY_COMPARE(openedProfile.value("displayName").toString(), QStringLiteral("Carol Updated"));
        QCOMPARE(openedProfile.value("avatarUrl").toString(), QStringLiteral("https://cdn.example.test/carol-v2.png"));
        h.session->users()->cache().presence({.user_id = handlers::UserId{8}, .status = handlers::UserStatus::Offline});
        QTRY_COMPARE(openedProfile.value("status").toString(), QStringLiteral("offline"));
        QVERIFY(!openedProfile.value("rolesSupported").toBool());
        QVERIFY(!openedProfile.value("canKick").toBool());
        h.session->end();
    }

    void roleMetadataAndAssignmentsUseTheTypedApiAndRefreshTheQtModel() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(directory->selectedServerRolesEnabled());
        QVERIFY(directory->isSelectedServerOwner());
        QCOMPARE(directory->selectedServerOwnerId(), 42);
        QVERIFY(directory->canManageSelectedRoles());
        QCOMPARE(directory->roles().first().toMap().value("id").toInt(), 101);
        QVERIFY(!directory->roles().first().toMap().value("canMoveUp").toBool());
        QVERIFY(directory->roles().first().toMap().value("canMoveDown").toBool());
        const auto options = directory->permissionOptions();
        QCOMPARE(options.size(), directory->spacesEnabled() ? 18 : 16);
        const auto spaceOption = std::ranges::find_if(options, [](const QVariant& value) {
            return value.toMap().value("id").toString() == QStringLiteral("edit_spaces");
        });
        QCOMPARE(spaceOption != options.end(), directory->spacesEnabled());
        const auto roomOption = std::ranges::find_if(options, [](const QVariant& value) {
            return value.toMap().value("id").toString() == QStringLiteral("manage_space_rooms");
        });
        QCOMPARE(roomOption != options.end(), directory->spacesEnabled());
        if (roomOption != options.end())
            QVERIFY(!roomOption->toMap().value("channel").toBool());
        for (const auto* id : {"send_messages", "attach_files", "manage_messages"}) {
            const auto option = std::ranges::find_if(options, [id](const QVariant& value) {
                return value.toMap().value("id").toString() == QLatin1String(id);
            });
            QVERIFY(option != options.end());
            QVERIFY(option->toMap().value("channel").toBool());
            QVERIFY(!option->toMap().value("label").toString().isEmpty());
            QVERIFY(!option->toMap().value("description").toString().isEmpty());
        }
        QVERIFY(directory->canCreateSelectedChannel());
        QVERIFY(directory->canInviteSelectedUsers());

        auto document = h.documents.value(1);
        document.version += 1;
        (*document.roles)[1].name = "Team";
        (*document.roles)[1].permissions = {handlers::Permission::ViewChannel, handlers::Permission::Speak};
        h.documents.insert(1, document);
        directory->updateRole(101,
                              QStringLiteral(" Team "),
                              QString{},
                              true,
                              {QStringLiteral("view_channel"), QStringLiteral("speak")});
        QVERIFY(directory->roleSaving());
        QTRY_VERIFY(!directory->roleSaving());
        QTRY_COMPARE(directory->roles().first().toMap().value("name").toString(), QStringLiteral("Team"));
        const auto patch = std::ranges::find_if(h.http.requests(), [](const auto& request) {
            return request.method == "PATCH" && request.path == "/servers/1/roles/101";
        });
        QVERIFY(patch != h.http.requests().end());
        const auto body = QJsonDocument::fromJson(patch->body).object();
        QCOMPARE(body.value("name").toString(), QStringLiteral("Team"));
        QVERIFY(body.value("color").isNull());
        QVERIFY(body.value("hoist").toBool());
        QCOMPARE(body.value("permissions").toArray().size(), 2);
        directory->setMemberRole(7, 103, true);
        QTRY_VERIFY(!directory->roleSaving());
        QVERIFY(requested(h, "PUT", "/servers/1/members/7/roles/103"));
        const auto asked = h.http.requests().size();
        directory->updateRole(101, QStringLiteral("Team"), QStringLiteral("red"), true, {});
        QVERIFY(!directory->roleError().isEmpty());
        QCOMPARE(h.http.requests().size(), asked);
    }

    void overwriteResultBelongsToTheWriteAndItsReload() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        directory->loadChannelOverwrites(11);
        QTRY_COMPARE(directory->channelOverwritesChannelId(), 11);
        QSignalSpy finished(directory, &Directory::channelOverwriteFinished);
        const auto write = [&] {
            return directory->setChannelOverwrite(11, QStringLiteral("member"), 7, {QStringLiteral("connect")}, {});
        };
        h.overwritesResponse =
            test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(h.overwrites)),
                                       .delayMs = 100};
        const auto first = write();
        QVERIFY(first);
        QCOMPARE(write(), 0u);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished[0][0].toUInt(), first);
        QVERIFY(finished[0][1].toBool());
        h.overwritesResponse = test_support::HttpResponse{.status = 403, .body = "{}"};
        const auto second = write();
        QVERIFY(second > first);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(finished[1][0].toUInt(), second);
        QVERIFY(!finished[1][1].toBool());
        QVERIFY(!directory->roleSaving());
        h.overwritesResponse.reset();
        const auto last = write();
        QVERIFY(last > second);
        directory->loadChannelOverwrites(10);
        QTRY_COMPARE(finished.size(), 3);
        QCOMPARE(finished[2][0].toUInt(), last);
        QVERIFY(!finished[2][1].toBool());
        QTRY_COMPARE(directory->channelOverwritesChannelId(), 10);
        QCOMPARE(finished.size(), 3);
    }

    void channelMemberListsUseThePermittedRosterAndChannelSpecificManagementRights() {
        SessionHarness h;
        withRoles(h);
        h.channelMembers.insert(10, {h.documents.value(1).members.front()});
        QVERIFY(h.ready());
        auto* directory = h.directory();
        directory->selectChannel(10);
        QVERIFY(directory->membersLoading());
        QVERIFY(directory->members().isEmpty());
        QTRY_VERIFY(!directory->membersLoading());
        QCOMPARE(directory->memberCount(), 1);
        QCOMPARE(directory->serverMembers().size(), 4);
        QCOMPARE(directory->members().first().toMap().value("id").toInt(), 42);
        QVERIFY(requested(h, "GET", "/servers/1/channels/10/members"));
        QVERIFY(directory->canEditSelectedChannelOverwrites());
        QVERIFY(directory->canEditChannelOverwrites(11));
        QVERIFY(!directory->canEditChannelOverwrites(999));
        h.overwrites = {.roles = {{.role_id = handlers::RoleId{100},
                                   .allow = {handlers::Permission::ViewChannel},
                                   .deny = {handlers::Permission::Speak}}}};
        directory->loadChannelOverwrites(11);
        QTRY_COMPARE(directory->channelOverwrites().size(), 1);
        const auto overwrite = directory->channelOverwrites().first().toMap();
        QCOMPARE(overwrite.value("targetType").toString(), QStringLiteral("role"));
        QCOMPARE(overwrite.value("targetId").toInt(), 100);
        QCOMPARE(overwrite.value("allow").toList().first().toString(), QStringLiteral("view_channel"));
        QCOMPARE(overwrite.value("deny").toList().first().toString(), QStringLiteral("speak"));
        directory->setChannelOverwrite(11,
                                       QStringLiteral("member"),
                                       7,
                                       {QStringLiteral("connect")},
                                       {QStringLiteral("speak")});
        QTRY_VERIFY(!directory->roleSaving());
        QVERIFY(requested(h, "PUT", "/servers/1/channels/11/overwrites/members/7"));
    }

    void memberProfileAllowsRemovingUngrantableRolesButNeverOffersToAssignThem() {
        SessionHarness h;
        withRoles(h);
        auto document = h.documents.value(1);
        document.owner_id = handlers::UserId{7};
        document.permissions = std::vector{handlers::Permission::ViewChannel,
                                           handlers::Permission::Connect,
                                           handlers::Permission::ManageRoles};
        document.members.front().role_ids = std::vector{handlers::RoleId{101}};
        document.roles->at(1).position = 4;
        document.roles->at(2).position = 3;
        document.roles->at(2).permissions = {handlers::Permission::Administrator};
        document.roles->at(3).position = 2;
        document.roles->at(3).permissions = {handlers::Permission::Administrator};
        document.roles->push_back({.id = handlers::RoleId{104},
                                   .server_id = document.id,
                                   .name = "Listeners",
                                   .position = 1,
                                   .permissions = {handlers::Permission::ViewChannel}});
        h.documents.insert(1, document);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(directory->canManageSelectedRoles());
        QVERIFY(!directory->isSelectedServerOwner());
        const auto profile = directory->memberProfile(8);
        const auto roles = profile.value("assignableRoles").toList();
        const auto role = [&roles](int id) {
            const auto found = std::ranges::find_if(roles, [id](const auto& value) {
                return value.toMap().value("id").toInt() == id;
            });
            return found != roles.end() ? found->toMap() : QVariantMap{};
        };
        QVERIFY(role(103).value("assigned").toBool());
        QVERIFY(role(103).value("canAssign").toBool());
        QVERIFY(!role(102).value("assigned").toBool());
        QVERIFY(!role(102).value("canAssign").toBool());
        QVERIFY(role(102).value("assignmentReason").toString().contains("permissions you do not have"));
        QVERIFY(role(104).value("canAssign").toBool());
        QVERIFY(role(104).value("assignmentReason").toString().isEmpty());
        directory->setMemberRole(8, 103, false);
        QTRY_VERIFY(!directory->roleSaving());
        QVERIFY(requested(h, "DELETE", "/servers/1/members/8/roles/103"));
    }

    void channelRoleRefreshUpdatesRowsWithoutClearingOrRecreatingThePermittedRoster() {
        SessionHarness h;
        withRoles(h);
        auto document = h.documents.value(1);
        h.channelMembers.insert(10, {document.members[0], document.members[1]});
        QVERIFY(h.ready());
        auto* directory = h.directory();
        directory->selectChannel(10);
        QTRY_VERIFY(!directory->membersLoading());
        QCOMPARE(directory->memberCount(), 2);
        auto* model = directory->memberModel();
        const QPersistentModelIndex member = model->index(model->indexOfId(7));
        QVERIFY(member.isValid());
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QSignalSpy removals(model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy insertions(model, &QAbstractItemModel::rowsInserted);
        QSignalSpy changed(directory, &Directory::membersChanged);
        h.replyDelayMs = 200;
        document.members[1].role_ids = std::vector{handlers::RoleId{103}};
        document.roles->at(3).name = "Readers";
        document.roles->at(3).color = "#22aa44";
        ++document.version;
        h.documents.insert(1, document);
        h.channelMembers.insert(10, {document.members[0], document.members[1]});
        h.sendDocument(1);

        QVERIFY(!directory->membersLoading());
        QCOMPARE(directory->memberCount(), 2);
        QVERIFY(member.isValid());
        QCOMPARE(memberOf(*directory, 7).value("roleLabel").toString(), QStringLiteral("Readers"));
        QCOMPARE(memberOf(*directory, 7).value("roleColor").toString(), QStringLiteral("#22aa44"));
        QCOMPARE(resets.count(), 0);
        QCOMPARE(removals.count(), 0);
        QCOMPARE(insertions.count(), 0);
        const auto refreshChanges = changed.count();
        QTRY_VERIFY(changed.count() > refreshChanges);
        QVERIFY(!directory->membersLoading());
        QCOMPARE(directory->memberCount(), 2);
        QVERIFY(member.isValid());
        QCOMPARE(model->get(member.row()).value("id").toInt(), 7);
        QCOMPARE(resets.count(), 0);
        QCOMPARE(removals.count(), 0);
        QCOMPARE(insertions.count(), 0);
    }

    void memberProfileExplainsTheRoleHierarchyAndAllowsSafeSelfAssignment() {
        SessionHarness h;
        withRoles(h);
        auto document = h.documents.value(1);
        document.owner_id = handlers::UserId{7};
        h.documents.insert(1, document);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        const auto role = [directory](int memberId, int roleId) {
            for (const auto& value : directory->memberProfile(memberId).value("assignableRoles").toList()) {
                const auto row = value.toMap();
                if (row.value("id").toInt() == roleId)
                    return row;
            }
            return QVariantMap{};
        };
        const auto ownHighest = role(8, 102);
        QVERIFY(!ownHighest.value("canAssign").toBool());
        QVERIFY(ownHighest.value("assignmentReason").toString().contains("Having this role"));
        QVERIFY(role(8, 103).value("canAssign").toBool());
        QVERIFY(role(8, 103).value("assignmentReason").toString().isEmpty());
        QVERIFY(role(42, 103).value("canAssign").toBool());
        QVERIFY(role(42, 103).value("assignmentReason").toString().isEmpty());
        QVERIFY(role(7, 103).value("assignmentReason").toString().contains("owner's roles"));
        QVERIFY(role(9, 103).value("assignmentReason").toString().contains("member's highest role"));

        document.permissions = std::vector{handlers::Permission::ViewChannel};
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(!directory->canManageSelectedRoles());
        QVERIFY(role(8, 103).value("assignmentReason").toString().contains("Manage roles permission"));

        document.owner_id = handlers::UserId{42};
        document.permissions = allPermissions();
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(directory->isSelectedServerOwner());
        QVERIFY(role(9, 101).value("canAssign").toBool());
        QVERIFY(role(9, 101).value("assignmentReason").toString().isEmpty());
    }

    void ownerWithNoCustomRolesCanAssignAndRemoveTheirOwnRoles() {
        SessionHarness h;
        withRoles(h);
        auto document = h.documents.value(1);
        document.members.resize(1);
        document.members.front().role_ids = std::vector<handlers::RoleId>{};
        document.roles->at(1).permissions.clear();
        h.documents.insert(1, document);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QCOMPARE(directory->selectedServerOwnerId(), 42);
        QVERIFY(directory->isSelectedServerOwner());
        QVERIFY(directory->canManageSelectedRoles());
        const auto profile = directory->memberProfile(42);
        QVERIFY(profile.value("isYou").toBool());
        QVERIFY(profile.value("isOwner").toBool());
        QVERIFY(profile.value("roles").toList().isEmpty());
        const auto ownRole = [directory] {
            for (const auto& value : directory->memberProfile(42).value("assignableRoles").toList()) {
                const auto row = value.toMap();
                if (row.value("id").toInt() == 101)
                    return row;
            }
            return QVariantMap{};
        };
        QVERIFY(ownRole().value("canAssign").toBool());
        QVERIFY(!ownRole().value("assigned").toBool());
        QVERIFY(ownRole().value("assignmentReason").toString().isEmpty());

        document.members.front().role_ids->push_back(handlers::RoleId{101});
        ++document.version;
        h.roleResponse = test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(document))};
        directory->setMemberRole(42, 101, true);
        QTRY_VERIFY(!directory->roleSaving());
        QVERIFY(requested(h, "PUT", "/servers/1/members/42/roles/101"));
        QTRY_VERIFY(ownRole().value("assigned").toBool());
        QVERIFY(ownRole().value("canAssign").toBool());

        document.members.front().role_ids->clear();
        ++document.version;
        h.roleResponse = test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(document))};
        directory->setMemberRole(42, 101, false);
        QTRY_VERIFY(!directory->roleSaving());
        QVERIFY(requested(h, "DELETE", "/servers/1/members/42/roles/101"));
        QTRY_VERIFY(!ownRole().value("assigned").toBool());
        QVERIFY(ownRole().value("canAssign").toBool());
    }

    void roleReorderingPreservesModelRowsAndPermissionCapabilities() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        auto* model = directory->roleModel();
        QCOMPARE(model->count(), 4);
        const auto initialRoles = directory->roles();
        const auto assignable = directory->memberProfile(8).value("assignableRoles");
        QList<QPersistentModelIndex> rows;
        QList<int> ids;
        for (int row = 0; row < model->count(); ++row) {
            rows.append(QPersistentModelIndex(model->index(row)));
            ids.append(model->get(row).value("id").toInt());
        }
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QSignalSpy removals(model, &QAbstractItemModel::rowsRemoved);
        QSignalSpy insertions(model, &QAbstractItemModel::rowsInserted);
        QSignalSpy moves(model, &QAbstractItemModel::rowsMoved);
        QSignalSpy changes(model, &QAbstractItemModel::dataChanged);

        auto reordered = h.documents.value(1);
        std::swap(reordered.roles->at(1).position, reordered.roles->at(2).position);
        ++reordered.version;
        h.roleResponse = test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(reordered))};
        h.replyDelayMs = 150;
        directory->moveRole(102, 1);
        QVERIFY(directory->roleSaving());
        QVERIFY(directory->roleReordering());
        QCOMPARE(directory->roles(), initialRoles);
        QCOMPARE(directory->memberProfile(8).value("assignableRoles"), assignable);
        QCOMPARE(changes.count(), 0);
        QCOMPARE(moves.count(), 0);
        directory->moveRole(102, 1);
        QTRY_VERIFY(!directory->roleSaving());
        QVERIFY(!directory->roleReordering());
        QVERIFY(moves.count() > 0);
        QVERIFY(changes.count() > 0);
        QCOMPARE(model->get(0).value("id").toInt(), 102);
        QCOMPARE(model->get(1).value("id").toInt(), 101);
        QVERIFY(!model->get(0).value("canMoveUp").toBool());
        QVERIFY(model->get(1).value("canMoveUp").toBool());
        for (int at = 0; at < rows.size(); ++at) {
            QVERIFY(rows.at(at).isValid());
            QCOMPARE(model->get(rows.at(at).row()).value("id").toInt(), ids.at(at));
        }
        QCOMPARE(resets.count(), 0);
        QCOMPARE(removals.count(), 0);
        QCOMPARE(insertions.count(), 0);
        const auto orders =
            std::count_if(h.http.requests().cbegin(), h.http.requests().cend(), [](const auto& request) {
                return request.method == "PUT" && request.path == "/servers/1/roles/order";
            });
        QCOMPARE(orders, 1);

        reordered.owner_id = handlers::UserId{7};
        reordered.permissions = std::vector{handlers::Permission::ViewChannel};
        ++reordered.version;
        h.documents.insert(1, reordered);
        h.sendDocument(1);
        QVERIFY(!directory->canManageSelectedRoles());
        for (const auto& row : rows) {
            QVERIFY(row.isValid());
            QVERIFY(!model->get(row.row()).value("canEdit").toBool());
            QVERIFY(!model->get(row.row()).value("canMoveUp").toBool());
            QVERIFY(!model->get(row.row()).value("canMoveDown").toBool());
        }
        QCOMPARE(resets.count(), 0);
        QCOMPARE(removals.count(), 0);
        QCOMPARE(insertions.count(), 0);
        directory->selectServer(2);
        QCOMPARE(directory->roleModel(), model);
        QCOMPARE(model->count(), 0);
        QVERIFY(!rows.front().isValid());
    }

    void dragRoleReorderUsesOneTypedRequestWithEveryoneFirst() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(directory->canMoveRoleTo(103, 101, true));
        directory->moveRoleTo(103, 101, true);
        QTRY_VERIFY(!directory->roleSaving());
        QList<HttpRequest> orders;
        for (const auto& request : h.http.requests())
            if (request.method == "PUT" && request.path == "/servers/1/roles/order")
                orders.append(request);
        QCOMPARE(orders.size(), 1);
        const auto body = QJsonDocument::fromJson(orders.first().body).object();
        QCOMPARE(body.value("role_ids").toArray(), (QJsonArray{100, 102, 101, 103}));
    }

    void kickingUsesTheTypedDeleteAndRefreshesServerAndChannelMembers() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        directory->selectChannel(10);
        QTRY_VERIFY(!directory->membersLoading());
        QVERIFY(directory->memberProfile(8).value("canKick").toBool());
        QVERIFY(!directory->memberProfile(42).value("canKick").toBool());
        const auto initialCount = directory->memberCount();
        directory->kickMember(8);
        QVERIFY(directory->memberKicking());
        directory->kickMember(8);
        QTRY_VERIFY(directory->core().document() &&
                    std::ranges::none_of(directory->core().document()->members,
                                         [](const auto& member) { return member.user.id == handlers::UserId{8}; }));
        QTRY_COMPARE(directory->memberCount(), initialCount - 1);
        QTRY_VERIFY(memberOf(*directory, 8).isEmpty());
        const auto publicProfile = directory->memberProfile(8);
        QCOMPARE(publicProfile.value("id").toInt(), 8);
        QCOMPARE(publicProfile.value("username").toString(), QStringLiteral("carol"));
        QCOMPARE(publicProfile.value("displayName").toString(), QStringLiteral("Carol"));
        QVERIFY(!publicProfile.value("isOwner").toBool());
        QVERIFY(!publicProfile.value("rolesSupported").toBool());
        QVERIFY(!publicProfile.value("canKick").toBool());
        QVERIFY(publicProfile.value("roles").toList().isEmpty());
        QVERIFY(publicProfile.value("assignableRoles").toList().isEmpty());
        QVERIFY(!publicProfile.value("inVoice").toBool());
        QVERIFY(!publicProfile.value("inCurrentCall").toBool());
        QVERIFY(!publicProfile.contains("channelId"));
        QVERIFY(!publicProfile.contains("peerKey"));
        QVERIFY(!directory->memberKicking());
        QVERIFY(directory->kickError().isEmpty());
        QCOMPARE(directory->selectedServerId(), 1);
        int deletes = 0;
        for (const auto& request : h.http.requests())
            if (request.method == "DELETE" && request.path == "/servers/1/members/8")
                ++deletes;
        QCOMPARE(deletes, 1);
        QVERIFY(requested(h, "GET", "/servers/1"));
        QVERIFY(requested(h, "GET", "/servers/1/channels/10/members"));
        bool hasKickOption = false;
        for (const auto& value : directory->permissionOptions()) {
            const auto option = value.toMap();
            if (option.value("id").toString() == QStringLiteral("kick_members")) {
                hasKickOption = true;
                QVERIFY(!option.value("channel").toBool());
            }
        }
        QVERIFY(hasKickOption);
    }

    void kickingFailureRetainsMemberAndReportsPermissionRevocation() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(directory->memberProfile(8).value("canKick").toBool());
        const auto initialCount = directory->memberCount();
        h.kickResponse = test_support::HttpResponse{.status = 403};
        auto revoked = h.documents.value(1);
        ++revoked.version;
        revoked.owner_id = handlers::UserId{7};
        revoked.permissions = std::vector{handlers::Permission::ViewChannel, handlers::Permission::Connect};
        for (auto& channel : revoked.channels) channel.permissions = revoked.permissions;
        h.documents.insert(1, revoked);
        directory->kickMember(8);
        QVERIFY(directory->memberKicking());
        QTRY_VERIFY(!directory->memberKicking());
        QTRY_VERIFY(requested(h, "GET", "/servers/1"));
        QTRY_VERIFY(!directory->memberProfile(8).value("canKick").toBool());
        QVERIFY(directory->core().document());
        QVERIFY(std::ranges::any_of(directory->core().document()->members,
                                    [](const auto& member) { return member.user.id == handlers::UserId{8}; }));
        QCOMPARE(directory->memberCount(), initialCount);
        QVERIFY(!directory->memberProfile(8).isEmpty());
        QVERIFY(directory->kickError().contains(QStringLiteral("permissions or role hierarchy")));
    }

    void legacyRolesCanBePreparedByTheOwnerOrALowerRoleManager() {
        SessionHarness h;
        withRoles(h, handlers::AuthorizationMode::Legacy);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(!directory->selectedServerRolesEnabled());
        QVERIFY(directory->canManageSelectedRoles());
        QVERIFY(directory->canEditChannelOverwrites(10));
        QVERIFY(!directory->overwriteTargets(10).isEmpty());
        QVERIFY(directory->roles().first().toMap().value("canEdit").toBool());
        QVERIFY(
            directory->memberProfile(7).value("assignableRoles").toList().first().toMap().value("canAssign").toBool());
        directory->setMemberRole(7, 103, true);
        QTRY_VERIFY(!directory->roleSaving());
        QVERIFY(requested(h, "PUT", "/servers/1/members/7/roles/103"));
        QVERIFY(!requested(h, "POST", "/servers/1/permissions/activate"));

        auto document = h.documents.value(1);
        document.owner_id = handlers::UserId{7};
        document.members.front().role_ids = std::vector<handlers::RoleId>{};
        document.version += 1;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(!directory->canManageSelectedRoles());
        QVERIFY(!directory->canEditChannelOverwrites(10));
        QVERIFY(!directory->roles().first().toMap().value("canEdit").toBool());

        document.members.front().role_ids = std::vector{handlers::RoleId{102}};
        document.version += 1;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(directory->canManageSelectedRoles());
        QVERIFY(directory->canEditChannelOverwrites(10));
        QVERIFY(!directory->roles().first().toMap().value("canEdit").toBool());
        QVERIFY(directory->roles().at(2).toMap().value("canEdit").toBool());
    }

    void legacyRoleActivationRequiresAReviewOfTheCurrentServerVersion() {
        SessionHarness h;
        withRoles(h, handlers::AuthorizationMode::Legacy);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(!directory->selectedServerRolesEnabled());
        QVERIFY(directory->activationPreview().isEmpty());
        directory->activateRoles();
        QVERIFY(!requested(h, "POST", "/servers/1/permissions/activate"));
        directory->previewRoleActivation();
        QCOMPARE(directory->activationPreview().value("affectedMembers").toInt(), 3);
        QCOMPARE(directory->activationPreview().value("everyonePermissions").toList().size(), 2);
        auto changed = h.documents.value(1);
        changed.version += 1;
        h.documents.insert(1, changed);
        h.sendDocument(1);
        QVERIFY(directory->activationPreview().isEmpty());
        directory->activateRoles();
        QVERIFY(!requested(h, "POST", "/servers/1/permissions/activate"));
        directory->previewRoleActivation();
        changed.authorization_mode = handlers::AuthorizationMode::Roles;
        changed.version += 1;
        h.documents.insert(1, changed);
        directory->activateRoles();
        QTRY_VERIFY(directory->selectedServerRolesEnabled());
        QVERIFY(requested(h, "POST", "/servers/1/permissions/activate"));
        QVERIFY(directory->activationPreview().isEmpty());

        changed.owner_id = handlers::UserId{7};
        changed.version += 1;
        h.documents.insert(1, changed);
        directory->transferOwnership(7);
        QTRY_COMPARE(directory->selectedServerOwnerId(), 7);
        QVERIFY(!directory->isSelectedServerOwner());
        QVERIFY(directory->memberProfile(7).value("isOwner").toBool());
    }

    void deniedRoleChangesRefreshCapabilitiesAndKeepAReadableError() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        h.roleResponse = test_support::HttpResponse{.status = 403};
        auto revoked = h.documents.value(1);
        revoked.version += 1;
        revoked.owner_id = handlers::UserId{7};
        revoked.permissions = std::vector{handlers::Permission::ViewChannel, handlers::Permission::Connect};
        for (auto& channel : revoked.channels) channel.permissions = revoked.permissions;
        h.documents.insert(1, revoked);
        directory->deleteRole(103);
        QTRY_VERIFY(!directory->roleSaving());
        QTRY_VERIFY(!directory->canManageSelectedRoles());
        QVERIFY(!directory->roleError().isEmpty());
        QVERIFY(requested(h, "GET", "/servers/1"));
        QVERIFY(!directory->canCreateSelectedChannel());
        QVERIFY(!directory->canInviteSelectedUsers());
        QVERIFY(!directory->canRenameChannel(10, QStringLiteral("Changed name")));
        const auto asked = h.http.requests().size();
        directory->renameChannel(10, QStringLiteral("Changed name"));
        directory->setMemberRole(7, 103, true);
        QTest::qWait(100);
        QCOMPARE(h.http.requests().size(), asked);
    }

    void theChannelsAreTheSubscribedDocument() {
        SessionHarness h;
        QVERIFY(h.ready());
        QSignalSpy channelsChanged(h.directory(), &Directory::voiceChannelsChanged);
        h.sendDocument(1);
        QCOMPARE(channelsChanged.count(), 0);

        auto document = h.documents.value(1);
        document.channels.push_back(test_support::channel(12, "c"));
        document.version = 2;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QCOMPARE(h.directory()->voiceChannels().size(), qsizetype(3));
        QCOMPARE(channelsChanged.count(), 1);
    }

    void renamingAChannelTakesTheReturnedDocument() {
        SessionHarness h;
        QVERIFY(h.ready());
        QVERIFY(!h.directory()->canRenameChannel(11, QStringLiteral(" b ")));
        h.directory()->renameChannel(11, QStringLiteral(" b "));
        h.directory()->createChannel(QString(65, QLatin1Char('x')), QStringLiteral("voice"));
        h.directory()->acceptInvite(QStringLiteral("abc-1234"));
        QTest::qWait(50);
        QVERIFY(!requested(h, "PATCH", "/servers/1/channels/11"));
        QVERIFY(!requested(h, "POST", "/servers/1/channels"));

        h.directory()->renameChannel(11, QStringLiteral("  renamed "));
        QTRY_COMPARE(h.directory()->voiceChannels().value(1).name, QStringLiteral("renamed"));
        const auto patched = std::find_if(h.http.requests().cbegin(),
                                          h.http.requests().cend(),
                                          [](const HttpRequest& request) { return request.method == "PATCH"; });
        QVERIFY(patched != h.http.requests().cend());
        QCOMPARE(patched->body, QByteArray(R"({"name":"renamed"})"));
    }

    void theSelectedServerFollowsTheWindow() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QSignalSpy selected(directory, &Directory::selectedServerChanged);

        QVERIFY(h.openServer(2, 1));
        QCOMPARE(h.gateway.sent.last(),
                 QByteArray(R"({"type":"subscribe","space_channel_ids":[],"server_id":2,"server_ids":[1,2]})"));
        QVERIFY(selected.count() >= 1);
        QCOMPARE(directory->selectedServerName(), QStringLiteral("Work"));
        QVERIFY(!directory->canManageSelectedServer());
        QVERIFY(directory->core().voice_channel_ids() == std::vector{handlers::ChannelId{20}});
        QVERIFY(directory->core().is_voice_channel(handlers::ChannelId{20}));
        QVERIFY(!directory->core().is_voice_channel(handlers::ChannelId{10}));
        QCOMPARE(directory->selectedChannelId(), -1);

        selected.clear();
        h.gateway.frame(
            handlers::ServerFrame{handlers::ServersFrame{.servers = {test_support::summaryOf(h.documents.value(1)),
                                                                     {.id = handlers::ServerId{2},
                                                                      .name = "Office",
                                                                      .role = handlers::Role::Member,
                                                                      .avatar_url = {},
                                                                      .version = 2}}}});
        QCOMPARE(directory->selectedServerName(), QStringLiteral("Office"));
        QVERIFY(selected.count() >= 1);

        h.gateway.frame(handlers::ServerFrame{handlers::ServerDeletedFrame{.server_id = handlers::ServerId{2}}});
        QCOMPARE(directory->selectedServerId(), -1);
        QCOMPARE(directory->voiceChannels().size(), qsizetype(0));
        QVERIFY(directory->selectedServerName().isEmpty());
    }

    void adjacentServersWrapAround() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QCOMPARE(directory->selectedServerId(), 1);
        directory->selectAdjacentServer(1);
        QCOMPARE(directory->selectedServerId(), 2);
        directory->selectAdjacentServer(1);
        QCOMPARE(directory->selectedServerId(), 1);
        directory->selectAdjacentServer(-1);
        QCOMPARE(directory->selectedServerId(), 2);
    }

    void voiceRoomsComeFromTheGateway() {
        SessionHarness h;
        h.presence = {
            room(11, user(7, "bob", 1, "Bob B"), handlers::VoiceMode::Muted, {handlers::ConnectionId::Screen})};
        QVERIFY(h.ready());
        QTRY_VERIFY(requested(h, "GET", "/servers"));
        const auto asked = h.http.requests().size();
        const auto* rooms = h.session->voiceChannels();
        const auto bobOf = [rooms] {
            return rooms->rooms().value("11").toMap().value("members").toList().value(0).toMap();
        };
        const auto bob = bobOf();
        QCOMPARE(bob.value("label").toString(), QStringLiteral("Bob B"));
        QCOMPARE(bob.value("voice").toInt(), static_cast<int>(VoiceMode::Muted));
        QVERIFY(bob.value("streaming").toBool());
        QVERIFY(!bob.value("camera").toBool());
        QVERIFY(bob.value("avatarUrl").toString().endsWith(QStringLiteral("/users/7/avatar?v=1")));
        const qint64 age =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count() -
            rooms->rooms().value("11").toMap().value("startedAtMs").toLongLong();
        QVERIFY2(age >= 60'000 && age < 70'000, qPrintable(QString::number(age)));

        h.gateway.frame(handlers::ServerFrame{handlers::UserFrame{.user = user(7, "bob", 2, "Robert")}});
        QCOMPARE(bobOf().value("label").toString(), QStringLiteral("Robert"));

        h.gateway.frame("{\"type\":\"presence\",\"room\":5}");
        QVERIFY(!rooms->rooms().isEmpty());
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = handlers::ChannelId{11}, .elapsed_ms = 0, .peers = {}}}});
        QVERIFY(rooms->rooms().isEmpty());
        QCOMPARE(h.http.requests().size(), asked);
    }

    void serverMembersFollowMembershipProfilesAndSelection() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(!directory->membersLoading());
        QCOMPARE(directory->members().size(), 2);
        QCOMPARE(directory->members().at(0).toMap().value("displayName").toString(), QStringLiteral("Bob B"));
        const auto self = directory->members().at(1).toMap();
        QCOMPARE(self.value("id").toInt(), 42);
        QVERIFY(self.value("isYou").toBool());
        QVERIFY(!self.value("inVoice").toBool());

        QSignalSpy changed(directory, &Directory::membersChanged);
        h.gateway.frame(handlers::ServerFrame{handlers::UserFrame{.user = user(7, "bob", 3, "Zed")}});
        QTRY_VERIFY(!changed.isEmpty());
        QCOMPARE(directory->members().at(1).toMap().value("displayName").toString(), QStringLiteral("Zed"));
        QVERIFY(directory->members().at(1).toMap().value("avatarUrl").toString().endsWith(QStringLiteral("?v=3")));

        auto document = h.documents.value(1);
        document.version += 1;
        document.members.erase(document.members.begin() + 1);
        changed.clear();
        h.gateway.frame(handlers::ServerFrame{handlers::ServerDocumentFrame{.server = document}});
        QVERIFY(!changed.isEmpty());
        QCOMPARE(directory->voiceChannels().size(), 2);
        QCOMPARE(directory->members().size(), 1);
        QCOMPARE(directory->members().at(0).toMap().value("id").toInt(), 42);

        directory->selectServer(2);
        QVERIFY(directory->membersLoading());
        QVERIFY(directory->members().isEmpty());
        h.sendDocument(1);
        QVERIFY(directory->members().isEmpty());
        QVERIFY(directory->membersLoading());
        h.sendDocument(2);
        QVERIFY(!directory->membersLoading());
        QCOMPARE(directory->members().size(), 1);
        directory->selectServer(-1);
        QVERIFY(!directory->membersLoading());
        QVERIFY(directory->members().isEmpty());
    }

    void serverMemberVoicePresenceIsRestrictedToTheSelectedServersVoiceChannels() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob", 1, "Bob B")), room(20, user(42, "alice", 1, "Neo"))};
        QVERIFY(h.ready());
        auto* directory = h.directory();
        auto members = directory->members();
        const auto bob = members.at(0).toMap();
        QVERIFY(bob.value("inVoice").toBool());
        QCOMPARE(bob.value("channelId").toInt(), 11);
        QCOMPARE(bob.value("channelName").toString(), QStringLiteral("b"));
        const auto alice = members.at(1).toMap();
        QVERIFY(!alice.value("inVoice").toBool());
        QCOMPARE(alice.value("channelId").toInt(), -1);
        QVERIFY(alice.value("channelName").toString().isEmpty());

        QSignalSpy changed(directory, &Directory::membersChanged);
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = handlers::ChannelId{11}, .elapsed_ms = 0, .peers = {}}}});
        QTRY_VERIFY(!changed.isEmpty());
        members = directory->members();
        QVERIFY(!members.at(0).toMap().value("inVoice").toBool());
        QVERIFY(!members.at(1).toMap().value("inVoice").toBool());

        auto document = h.documents.value(1);
        document.version += 1;
        document.channels.at(1).kind = handlers::ChannelKind::Text;
        h.gateway.frame(handlers::ServerFrame{handlers::ServerDocumentFrame{.server = document}});
        h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = room(11, user(7, "bob"))}});
        QVERIFY(!directory->members().at(0).toMap().value("inVoice").toBool());

        directory->end();
        QVERIFY(directory->members().isEmpty());
        QVERIFY(!directory->membersLoading());
    }

    void aRevokedSessionIsTheApplicationsToSignOutOf() {
        SessionHarness h;
        QVERIFY(h.ready());
        QSignalSpy revoked(h.session.get(), &Session::revoked);
        h.gateway.frame(handlers::ServerFrame{handlers::SessionRevokedFrame{}});
        QCOMPARE(revoked.count(), 1);
        QVERIFY(!h.gateway.isOpen());
    }

    void aBurstOfPresenceUpdatesRefreshesMembersOnceWithoutRequestsOrResets() {
        SessionHarness h;
        QVERIFY(h.ready());
        QTRY_VERIFY(requested(h, "GET", "/servers"));
        QTRY_VERIFY(requested(h, "GET", "/users/me/blocks"));
        QSignalSpy changed(h.directory(), &Directory::membersChanged);
        QSignalSpy resets(h.directory()->memberModel(), &QAbstractItemModel::modelReset);
        const auto asked = h.http.requests().size();
        for (int i = 0; i < 100; ++i) {
            h.gateway.frame(handlers::ServerFrame{handlers::UserPresenceFrame{
                .user_id = handlers::UserId{7},
                .status = i % 2 ? handlers::UserStatus::Online : handlers::UserStatus::Offline}});
        }
        QCOMPARE(changed.count(), 0);
        QTRY_COMPARE(changed.count(), 1);
        QCOMPARE(resets.count(), 0);
        QCOMPARE(h.http.requests().size(), asked);
        QCOMPARE(h.directory()->members().first().toMap().value("status").toString(), QStringLiteral("online"));
    }

    void roomPreviewUsesPresenceIdentityAndDoesNotJoinVoice() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"), handlers::VoiceMode::Active, {handlers::ConnectionId::Screen})};
        QVERIFY(h.ready());
        QObject owner;
        h.session->setRoomStreamPreview(&owner, 11, QStringLiteral("p9"));
        QVERIFY(h.calls.roomPreviewTarget);
        const auto target = *h.calls.roomPreviewTarget;
        QCOMPARE(target.server.value, 1);
        QCOMPARE(target.channel.value, 11);
        QCOMPARE(target.user.value, 7);
        QCOMPARE(target.peer.value, std::string("p9"));
        QVERIFY(!h.session->call());
        QVERIFY(h.calls.joins.isEmpty());

        emit h.calls.roomPreviewTokenNeeded(8, target);
        QTRY_VERIFY(h.calls.roomPreviewAccess);
        QCOMPARE(h.calls.roomPreviewRequest, uint64_t(8));
        QCOMPARE(h.livekitRequests.size(), 1);
        QCOMPARE(h.livekitRequests[0].path, QByteArray("/servers/1/channels/11/preview-token"));
        const auto body = QJsonDocument::fromJson(h.livekitRequests[0].body).object();
        QCOMPARE(body.value("target_user_id").toInt(), 7);
        QCOMPARE(body.value("target_peer_id").toString(), QStringLiteral("p9"));
        QVERIFY(h.calls.joins.isEmpty());
    }

    void roomPreviewStopsWithItsOwnerAndRejectsLateTokenAfterEnd() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"), handlers::VoiceMode::Active, {handlers::ConnectionId::Screen})};
        QVERIFY(h.ready());
        auto owner = std::make_unique<QObject>();
        h.session->setRoomStreamPreview(owner.get(), 11, QStringLiteral("p9"));
        QVERIFY(h.calls.roomPreviewTarget);
        owner.reset();
        QVERIFY(!h.calls.roomPreviewTarget);
        QCOMPARE(h.calls.roomPreviewStops, 0);

        QObject nextOwner;
        h.session->setRoomStreamPreview(&nextOwner, 11, QStringLiteral("p9"));
        QVERIFY(h.calls.roomPreviewTarget);
        h.replyDelayMs = 100;
        emit h.calls.roomPreviewTokenNeeded(9, *h.calls.roomPreviewTarget);
        QTRY_COMPARE(h.livekitRequests.size(), 1);
        h.session->end();
        QVERIFY(!h.calls.roomPreviewTarget);
        QCOMPARE(h.calls.roomPreviewStops, 1);
        h.session->end();
        QCOMPARE(h.calls.roomPreviewStops, 1);
        QTest::qWait(150);
        QVERIFY(!h.calls.roomPreviewAccess);
    }

    void serverRemovalEndsVoiceAndDetachedPreviewAndClearsSelection() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"), handlers::VoiceMode::Active, {handlers::ConnectionId::Screen})};
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        QVERIFY(h.session->call());
        QObject owner;
        h.session->setRoomStreamPreview(&owner, 11, QStringLiteral("p9"));
        QVERIFY(h.calls.roomPreviewTarget);
        h.directory()->previewServer(1);
        h.replyDelayMs = 100;
        emit h.calls.roomPreviewTokenNeeded(9, *h.calls.roomPreviewTarget);
        QTRY_COMPARE(h.livekitRequests.size(), 1);
        h.documents.remove(1);
        h.gateway.frame(handlers::ServerFrame{handlers::ServerDeletedFrame{.server_id = handlers::ServerId{1}}});
        QVERIFY(!h.session->call());
        QVERIFY(!h.calls.roomPreviewTarget);
        QCOMPARE(h.directory()->selectedServerId(), -1);
        QCOMPARE(h.directory()->selectedChannelId(), -1);
        QCOMPARE(h.directory()->previewServerId(), -1);
        QVERIFY(h.directory()->members().isEmpty());
        QTest::qWait(150);
        QVERIFY(!h.calls.roomPreviewAccess);
    }

    void roomPreviewAcceptsOnlyCurrentScreenPublishers() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"))};
        QVERIFY(h.ready());
        QObject owner;
        h.session->setRoomStreamPreview(&owner, 11, QStringLiteral("p9"));
        QVERIFY(!h.calls.roomPreviewTarget);
        h.session->setRoomStreamPreview(&owner, 11, QStringLiteral("absent"));
        QVERIFY(!h.calls.roomPreviewTarget);
        h.session->setRoomStreamPreview(&owner, 20, QStringLiteral("p9"));
        QVERIFY(!h.calls.roomPreviewTarget);
        QVERIFY(h.livekitRequests.isEmpty());
    }

    void endedSessionDestructionKeepsTheSuccessorsPreview() {
        SessionHarness h;
        h.presence = {room(11, user(7, "bob"), handlers::VoiceMode::Active, {handlers::ConnectionId::Screen})};
        QVERIFY(h.ready());
        QObject owner;
        h.session->setRoomStreamPreview(&owner, 11, QStringLiteral("p9"));
        QVERIFY(h.calls.roomPreviewTarget);
        const auto target = *h.calls.roomPreviewTarget;
        h.session->end();
        QCOMPARE(h.calls.roomPreviewStops, 1);

        h.calls.setRoomStreamPreview(target);
        h.session.reset();
        QCOMPARE(h.calls.roomPreviewStops, 1);
        QVERIFY(h.calls.roomPreviewTarget == target);
    }

    void unreadableAvatarReportsAnError() {
        SessionHarness h;
        QVERIFY(h.ready());

        h.session->profile()->uploadAvatarCropped(QUrl::fromLocalFile(QStringLiteral("/nonexistent/avatar.png")),
                                                  1,
                                                  0,
                                                  0);
        QTRY_VERIFY(!h.notices.text().isEmpty());
        QVERIFY(h.notices.text().contains(QStringLiteral("/nonexistent/avatar.png")));
        QTest::qWait(50);
        QVERIFY(!requested(h, "PUT", "/users/me/avatar"));
    }

    void aCroppedAvatarIsUploadedAndTheReplyIsTheProfile() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* profile = h.session->profile();
        QTemporaryDir dir;
        QImage image(64, 32, QImage::Format_RGB32);
        image.fill(Qt::red);
        const QString path = dir.filePath(QStringLiteral("avatar.png"));
        QVERIFY(image.save(path));

        profile->uploadAvatarCropped(QUrl::fromLocalFile(path), 4, 0, 0);
        QTRY_VERIFY(requested(h, "PUT", "/users/me/avatar"));
        const auto put = std::find_if(h.http.requests().cbegin(),
                                      h.http.requests().cend(),
                                      [](const HttpRequest& request) { return request.method == "PUT"; });
        QVERIFY(put->body.contains("name=\"file\"; filename=\"avatar.png\""));
        QVERIFY(put->body.contains("image/png"));
        QTRY_VERIFY(profile->avatarUrl().endsWith(QStringLiteral("?v=3")));
        QVERIFY(h.notices.text().isEmpty());
    }

    void anAnimatedFileIsUploadedAsAPictureAndThenItsReel() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* profile = h.session->profile();
        QTemporaryDir dir;
        // Three frames of 40x20, 200 ms each.
        const QByteArray gif = QByteArray::fromHex(
            "4749463839612800140000000021ff0b4e45545343415045322e30030100000021f90400140000002c000000002800140081ff0000"
            "00ff000000ff000000021a848fa9cbed0fa39cb4da8bb3debcfb0f86e24896e689a6ea8a150021f90400140000002c000000002800"
            "140081ff000000ff000000ff000000021a8c8fa9cbed0fa39cb4da8bb3debcfb0f86e24896e689a6ea8a150021f90400140000002c"
            "000000002800140081ff000000ff000000ff000000021a948fa9cbed0fa39cb4da8bb3debcfb0f86e24896e689a6ea8a15003b");
        const QString path = dir.filePath(QStringLiteral("avatar.gif"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(gif) == gif.size());
        file.close();

        profile->uploadAvatarCropped(QUrl::fromLocalFile(path), 4, 0, 0);
        QTRY_VERIFY(requested(h, "PUT", "/users/me/avatar-animation/3/5"));
        const auto& requests = h.http.requests();
        const auto picture = std::find_if(requests.cbegin(), requests.cend(), [](const HttpRequest& request) {
            return request.method == "PUT" && request.path == "/users/me/avatar";
        });
        const auto reel = std::find_if(requests.cbegin(), requests.cend(), [](const HttpRequest& request) {
            return request.method == "PUT" && request.path == "/users/me/avatar-animation/3/5";
        });
        QVERIFY(picture != requests.cend() && picture < reel);
        QVERIFY(picture->body.contains("image/png"));
        QVERIFY(reel->body.contains("name=\"file\"; filename=\"avatar.jpg\""));
        QVERIFY(reel->body.contains("image/jpeg"));
        QTRY_VERIFY(profile->avatarUrl().contains(QStringLiteral("#reel=3,5,")));
        QVERIFY(profile->avatarUrl().endsWith(QStringLiteral("/users/42/avatar-animation/reel")));
        QVERIFY(h.notices.text().isEmpty());
    }

    void theOpenServerIsRenamedAndGivenAnAvatar() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(directory->canEditSelectedServer());
        QVERIFY(!directory->canRenameServer(directory->selectedServerName()));
        directory->renameServer(QStringLiteral(" Renamed "));
        QTRY_COMPARE(directory->selectedServerName(), QStringLiteral("Renamed"));
        QVERIFY(directory->selectedServerAvatarUrl().isEmpty());

        QTemporaryDir dir;
        QImage image(64, 32, QImage::Format_RGB32);
        image.fill(Qt::red);
        const QString path = dir.filePath(QStringLiteral("icon.png"));
        QVERIFY(image.save(path));
        directory->uploadServerAvatarCropped(QUrl::fromLocalFile(path), 4, 0, 0);
        QTRY_VERIFY(requested(h, "PUT", "/servers/1/avatar"));
        const auto put = std::find_if(h.http.requests().cbegin(),
                                      h.http.requests().cend(),
                                      [](const HttpRequest& request) { return request.method == "PUT"; });
        QVERIFY(put->body.contains("name=\"file\"; filename=\"avatar.png\""));
        QVERIFY(put->body.contains("image/png"));
        QTRY_VERIFY(directory->selectedServerAvatarUrl().endsWith(QStringLiteral("/servers/1/avatar/abc")));
        QVERIFY(directory->selectedServerAvatarUrl().startsWith(QStringLiteral("http")));
        const auto* servers = directory->servers();
        const auto roles = servers->roleNames();
        QString railUrl;
        for (int row = 0; row < servers->rowCount(); ++row) {
            const auto index = servers->index(row, 0);
            if (servers->data(index, roles.key("id")).toInt() == 1)
                railUrl = servers->data(index, roles.key("avatarUrl")).toString();
        }
        QCOMPARE(railUrl, directory->selectedServerAvatarUrl());
        QVERIFY(h.notices.text().isEmpty());

        const auto uploads = [&h] {
            return std::count_if(h.http.requests().cbegin(), h.http.requests().cend(), [](const HttpRequest& request) {
                return request.method == "PUT";
            });
        };
        // Without a file the avatar already uploaded is cropped again.
        QBuffer buffer(&h.avatar.body);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG"));
        h.avatar.status = 200;
        h.avatar.contentType = "image/png";
        directory->uploadServerAvatarCropped(QUrl(), 2, 10, 0);
        QTRY_COMPARE(uploads(), 2);
        QVERIFY(requested(h, "GET", "/servers/1/avatar/abc"));
        QVERIFY(h.notices.text().isEmpty());

        directory->uploadServerAvatarCropped(QUrl::fromLocalFile(QStringLiteral("/nonexistent/icon.png")), 1, 0, 0);
        QTRY_VERIFY(h.notices.text().contains(QStringLiteral("/nonexistent/icon.png")));
        QCOMPARE(uploads(), 2);
    }

    void theCurrentAvatarIsCroppedAgainWithoutAFile() {
        SessionHarness h;
        QVERIFY(h.ready());
        QImage image(64, 32, QImage::Format_RGB32);
        image.fill(Qt::red);
        QBuffer buffer(&h.avatar.body);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG"));
        h.avatar.status = 200;
        h.avatar.contentType = "image/png";

        h.session->profile()->uploadAvatarCropped(QUrl(), 2, 10, 0);
        QTRY_VERIFY(requested(h, "PUT", "/users/me/avatar"));
        QVERIFY(requested(h, "GET", "/users/42/avatar"));
        QVERIFY(h.notices.text().isEmpty());
    }

    void aMissingCurrentAvatarReportsAnError() {
        SessionHarness h;
        QVERIFY(h.ready());

        h.session->profile()->uploadAvatarCropped(QUrl(), 1, 0, 0);
        QTRY_VERIFY(!h.notices.text().isEmpty());
        QTest::qWait(50);
        QVERIFY(!requested(h, "PUT", "/users/me/avatar"));
    }

    void theContentFollowsTheSelectionAndTheMessagesPlace() {
        SessionHarness h;
        withTextChannels(h);
        QVERIFY(h.login());
        h.startSession();
        QTRY_VERIFY(h.gateway.isOpen());
        h.sendReady();
        auto* session = h.session.get();
        auto* directory = h.directory();
        auto* messages = session->messages();
        QSignalSpy content(session, &Session::contentChanged);
        QCOMPARE(session->content(), Session::Content::Home);
        QCOMPARE(messages->place(), Messages::Place::None);

        directory->selectServer(1);
        QCOMPARE(session->content(), Session::Content::OpeningChannel);
        h.sendDocument(1);
        QTRY_COMPARE(directory->selectedChannelId(), 12);
        QCOMPARE(session->content(), Session::Content::TextChannel);
        QCOMPARE(messages->place(), Messages::Place::Channel);
        QCOMPARE(messages->channelId(), 12);
        QCOMPARE(messages->title(), QStringLiteral("general"));

        content.clear();
        directory->selectChannel(13);
        QCOMPARE(session->content(), Session::Content::TextChannel);
        QCOMPARE(messages->channelId(), 13);
        QVERIFY(content.isEmpty());

        directory->selectChannel(10);
        QCOMPARE(session->content(), Session::Content::VoiceChannelPreview);
        QCOMPARE(messages->place(), Messages::Place::None);
        QCOMPARE(content.size(), 1);

        directory->selectChannel(-1);
        QCOMPARE(session->content(), Session::Content::ServerHome);

        directory->selectChannel(13);
        QVERIFY(openDocument(h, 2, 1));
        QCOMPARE(session->content(), Session::Content::ServerHome);
        QCOMPARE(directory->selectedChannelId(), -1);
        QCOMPARE(messages->place(), Messages::Place::None);

        QVERIFY(openDocument(h, 1, 2));
        QTRY_COMPARE(directory->selectedChannelId(), 13);
        QCOMPARE(session->content(), Session::Content::TextChannel);
        QCOMPARE(messages->channelId(), 13);

        directory->selectServer(-1);
        QCOMPARE(session->content(), Session::Content::Home);
        QCOMPARE(messages->place(), Messages::Place::None);

        session->openDirect(7);
        QCOMPARE(session->content(), Session::Content::Direct);
        QCOMPARE(messages->peerId(), 7);
        QCOMPARE(directory->selectedServerId(), -1);

        QVERIFY(openDocument(h, 1, 2));
        QTRY_COMPARE(session->content(), Session::Content::TextChannel);
        QCOMPARE(messages->channelId(), 13);

        session->openDirect(7);
        QCOMPARE(directory->selectedServerId(), -1);
        QCOMPARE(session->content(), Session::Content::Direct);
        messages->close();
        QCOMPARE(session->content(), Session::Content::Home);
        QVERIFY(openDocument(h, 2, 1));
        directory->selectServer(-1);
        QCOMPARE(session->content(), Session::Content::Direct);
        QCOMPARE(messages->peerId(), 7);
    }

    void voiceChannelChatOpensWithoutJoiningAndClosingKeepsTheRoomSelected() {
        SessionHarness h;
        withTextChannels(h);
        QVERIFY(h.ready());
        QVERIFY(openDocument(h, 1, 2));
        auto* session = h.session.get();
        auto* directory = h.directory();
        auto* messages = session->messages();

        directory->selectChannel(10);
        QCOMPARE(session->content(), Session::Content::VoiceChannelPreview);
        QVERIFY(!session->voiceChannelChatOpen());

        session->openVoiceChannelChat(1, 10);
        QVERIFY(session->voiceChannelChatOpen());
        QCOMPARE(directory->selectedChannelId(), 10);
        QCOMPARE(session->content(), Session::Content::VoiceChannelPreview);
        QCOMPARE(messages->place(), Messages::Place::Channel);
        QCOMPARE(messages->channelId(), 10);
        QVERIFY(!session->call());

        QSignalSpy chatChanged(session, &Session::voiceChannelChatOpenChanged);
        QSignalSpy placeChanged(messages, &Messages::placeChanged);
        session->openVoiceChannelChat(1, 10);
        QVERIFY(chatChanged.isEmpty());
        QVERIFY(placeChanged.isEmpty());

        messages->core().reads(handlers::ServerId{1},
                               {{.channel_id = handlers::ChannelId{10}, .last_message_id = 8, .last_read_id = 4}});
        QVERIFY(messages->voiceChannelUnread().value(QStringLiteral("10")).toBool());
        QCOMPARE(messages->textChannels()->indexOfId(10), -1);

        session->closeVoiceChannelChat();
        QVERIFY(!session->voiceChannelChatOpen());
        QCOMPARE(directory->selectedChannelId(), 10);
        QCOMPARE(session->content(), Session::Content::VoiceChannelPreview);
        QCOMPARE(messages->place(), Messages::Place::None);
        QVERIFY(!session->call());

        session->openTextChannel(1, 11);
        QVERIFY(session->voiceChannelChatOpen());
        QCOMPARE(directory->selectedChannelId(), 11);
        QCOMPARE(messages->channelId(), 11);
        QVERIFY(!session->call());
    }

    void voiceChatVisibilityTracksNavigationAcrossChannelAndDirectMessages() {
        SessionHarness h;
        withTextChannels(h);
        QVERIFY(h.ready());
        auto* session = h.session.get();
        QList<bool> visibility;
        QObject observer;
        connect(session, &Session::voiceChannelChatOpenChanged, &observer, [&] {
            visibility.append(session->voiceChannelChatOpen());
        });

        session->openVoiceChannelChat(1, 10);
        session->openVoiceChannelChat(1, 11);
        QCOMPARE(session->messages()->channelId(), 11);
        QCOMPARE(visibility, QList<bool>{true});

        session->openDirect(7);
        QCOMPARE(session->messages()->peerId(), 7);
        QCOMPARE(visibility, (QList<bool>{true, false}));
        QVERIFY(!session->call());
    }

    void removingTheSelectedVoiceChannelClosesItsChatOnce() {
        SessionHarness h;
        withTextChannels(h);
        QVERIFY(h.ready());
        auto* session = h.session.get();
        session->openVoiceChannelChat(1, 10);
        QVERIFY(session->voiceChannelChatOpen());
        QSignalSpy changed(session, &Session::voiceChannelChatOpenChanged);

        auto& document = h.documents[1];
        std::erase_if(document.channels, [](const auto& channel) { return channel.id == handlers::ChannelId{10}; });
        ++document.version;
        h.sendDocument(1);

        QTRY_COMPARE(h.directory()->selectedChannelId(), 12);
        QCOMPARE(session->messages()->channelId(), 12);
        QVERIFY(!session->voiceChannelChatOpen());
        QCOMPARE(changed.size(), 1);
        QVERIFY(!session->call());
    }

    void serverSwitchRestoresRememberedChannelWithoutShowingLoadingOrWelcome() {
        SessionHarness h;
        withTextChannels(h);
        h.presence = {room(11, user(7, "bob", 1, "Bob B"))};
        auto work = h.documents.value(2);
        work.channels.push_back(test_support::channel(21, "lobby", handlers::ChannelKind::Text));
        h.documents.insert(2, work);
        for (const auto id : {3, 4})
            h.documents.insert(id, test_support::server(id, "Empty", handlers::Role::Member, {}, {user(42, "alice")}));
        QVERIFY(h.ready());
        auto* session = h.session.get();
        auto* directory = h.directory();
        QTRY_COMPARE(directory->selectedChannelId(), 12);
        QCOMPARE(session->content(), Session::Content::TextChannel);
        directory->selectChannel(13);

        directory->selectServer(2);
        QCOMPARE(session->content(), Session::Content::OpeningChannel);
        h.sendDocument(2);
        QTRY_COMPARE(session->content(), Session::Content::TextChannel);
        QCOMPARE(directory->selectedChannelId(), 21);

        QVector<Session::Content> shownContent;
        QVector<int> memberCounts;
        connect(session, &Session::contentChanged, session, [&] { shownContent.push_back(session->content()); });
        connect(directory, &Directory::membersChanged, session, [&] {
            memberCounts.push_back(directory->memberCount());
        });
        directory->selectServer(1);
        QCOMPARE(session->content(), Session::Content::TextChannel);
        QCOMPARE(directory->selectedChannelId(), 13);
        QCOMPARE(session->messages()->channelId(), 13);
        QVERIFY(!directory->membersLoading());
        QVERIFY(!shownContent.contains(Session::Content::OpeningChannel));
        QVERIFY(!shownContent.contains(Session::Content::ServerHome));
        QVERIFY(!memberCounts.isEmpty());
        QVERIFY(!memberCounts.contains(0));
        const auto* voiceChannels = session->voiceChannels();
        const auto voiceRoom = voiceChannels->get(1);
        QCOMPARE(voiceRoom.value("id").toInt(), 11);
        const auto* participants = qobject_cast<RecordModel*>(voiceRoom.value("members").value<QObject*>());
        QVERIFY(participants);
        QCOMPARE(participants->rowCount(), 1);
        QCOMPARE(participants->get(0).value("label").toString(), QStringLiteral("Bob B"));

        for (const auto id : {3, 4}) {
            directory->selectServer(id);
            QCOMPARE(session->content(), Session::Content::OpeningChannel);
            h.sendDocument(id);
            QTRY_COMPARE(session->content(), Session::Content::ServerHome);
        }

        session->openServer(2);
        QCOMPARE(session->content(), Session::Content::ServerHome);
        QCoreApplication::processEvents();
        QCOMPARE(session->content(), Session::Content::ServerHome);
        QCOMPARE(directory->selectedChannelId(), -1);
    }

    void returningToServersAndDirectsUsesCachedContentWithoutNewHistoryRequests() {
        SessionHarness h;
        withTextChannels(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        auto* messages = h.session->messages();
        QTRY_COMPARE(directory->selectedChannelId(), 12);
        QTRY_COMPARE(messages->history(), Messages::History::Idle);
        auto message = test_support::channel_message(100, 7, "initial", 12);
        message.server_id = handlers::ServerId{1};
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = message}});
        QTRY_COMPARE(messages->messages()->rowCount(), 1);

        h.session->openDirect(7);
        QTRY_COMPARE(messages->history(), Messages::History::Idle);
        message.content = "edited in background";
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = message}});
        QVERIFY(openDocument(h, 2, 1));
        const auto historyRequests = [&h] {
            return std::ranges::count_if(h.http.requests(), [](const auto& request) {
                return request.path.endsWith("/messages/history");
            });
        };
        const auto requests = historyRequests();
        const auto subscriptions = h.gateway.sent.size();

        directory->selectServer(1);
        QTRY_COMPARE(directory->selectedChannelId(), 12);
        QCOMPARE(messages->history(), Messages::History::Idle);
        QCOMPARE(messages->messages()->rowCount(), 1);
        QCOMPARE(messages->core().messages().front().content, "edited in background");
        QCOMPARE(directory->voiceChannels().size(), 2);
        h.session->openDirect(7);
        QCOMPARE(messages->history(), Messages::History::Idle);
        QCOMPARE(messages->peerId(), 7);
        const auto focusedSubscriptions = h.gateway.sent.size();
        for (const auto& frame : h.gateway.sent.mid(subscriptions))
            QCOMPARE(QJsonDocument::fromJson(frame).object().value("server_ids").toArray(), (QJsonArray{1, 2}));
        h.sendReady();
        QTest::qWait(50);
        QCOMPARE(historyRequests(), requests);
        QCOMPARE(h.gateway.sent.size(), focusedSubscriptions);
    }

    void aRememberedChannelThatIsGoneFallsBackToTheFirstTextChannel() {
        SessionHarness h;
        withTextChannels(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QTRY_COMPARE(directory->selectedChannelId(), 12);

        directory->selectChannel(11);
        QCOMPARE(h.session->content(), Session::Content::VoiceChannelPreview);
        QVERIFY(openDocument(h, 2, 1));
        auto document = h.documents.value(1);
        document.channels.erase(document.channels.begin() + 1);
        ++document.version;
        h.documents.insert(1, document);
        QVERIFY(openDocument(h, 1, 1));
        QTRY_COMPARE(directory->selectedChannelId(), 12);
        QCOMPARE(h.session->content(), Session::Content::TextChannel);
    }

    void aCreatedServerOpensOnItsGeneralTextChannel() {
        SessionHarness h;
        const auto created = test_support::server(
            9,
            "New",
            handlers::Role::Owner,
            {test_support::channel(90, "general", handlers::ChannelKind::Text), test_support::channel(91, "general")},
            {user(42, "alice", 1, "Neo")});
        h.http.setHandler([&h, created](const test_support::HttpRequest& request) {
            if (request.method == "POST" && request.path == "/servers")
                return test_support::HttpResponse{.status = 201,
                                                  .body = QByteArray::fromStdString(driscord::api::write(created))};
            return h.respond(request);
        });
        QVERIFY(h.ready());
        h.directory()->createServer(QStringLiteral("New"), {});
        QTRY_COMPARE(h.directory()->selectedServerId(), 9);
        QTRY_COMPARE(h.directory()->selectedChannelId(), 90);
        QCOMPARE(h.session->content(), Session::Content::TextChannel);
        QCOMPARE(h.session->messages()->channelId(), 90);
        QVERIFY(h.notices.text().isEmpty());
    }

    void theCallKeepsRunningWhateverIsSelectedAndCanBeShownAgain() {
        SessionHarness h;
        withTextChannels(h);
        QVERIFY(h.ready());
        auto* session = h.session.get();
        auto* directory = h.directory();
        QTRY_COMPARE(session->content(), Session::Content::TextChannel);

        session->showCallChannel();
        QCOMPARE(session->content(), Session::Content::TextChannel);

        session->joinVoiceChannel(1, 10);
        QCOMPARE(directory->selectedChannelId(), 10);
        QVERIFY(session->call());
        QCOMPARE(session->content(), Session::Content::VoiceChannel);
        auto* call = session->call();
        session->openVoiceChannelChat(1, 10);
        QVERIFY(session->voiceChannelChatOpen());
        QCOMPARE(session->content(), Session::Content::VoiceChannel);
        session->closeVoiceChannelChat();
        QCOMPARE(session->call(), call);
        QVERIFY(!call->ended());

        directory->selectChannel(11);
        QCOMPARE(session->content(), Session::Content::VoiceChannelPreview);
        directory->selectChannel(12);
        QCOMPARE(session->content(), Session::Content::TextChannel);
        directory->selectServer(-1);
        QCOMPARE(session->content(), Session::Content::Home);
        QVERIFY(session->call());
        QVERIFY(!session->call()->ended());

        session->showCallChannel();
        QCOMPARE(directory->selectedServerId(), 1);
        QCOMPARE(directory->selectedChannelId(), 10);
        QCOMPARE(session->content(), Session::Content::VoiceChannel);
        h.sendDocument(1);
        QCoreApplication::processEvents();
        QCOMPARE(directory->selectedChannelId(), 10);
        QCOMPARE(session->content(), Session::Content::VoiceChannel);

        QVERIFY(openDocument(h, 2, 1));
        QCOMPARE(session->content(), Session::Content::ServerHome);
        session->showCallChannel();
        QCOMPARE(directory->selectedServerId(), 1);
        QCOMPARE(session->content(), Session::Content::VoiceChannel);

        QSignalSpy content(session, &Session::contentChanged);
        session->leaveCall();
        QCOMPARE(session->content(), Session::Content::VoiceChannelPreview);
        QCOMPARE(content.size(), 1);
    }

    void backgroundServerUpdatePreservesThread() {
        SessionHarness h;
        withTextChannels(h);
        QVERIFY(h.ready());
        auto* messages = h.session->messages();
        QTRY_COMPARE(messages->channelId(), 12);
        QTRY_COMPARE(messages->core().history(), driscord::messages::Messages::History::Idle);
        handlers::Message root;
        root.id = handlers::MessageId{100};
        root.author_id = handlers::UserId{7};
        root.server_id = handlers::ServerId{1};
        root.channel_id = handlers::ChannelId{12};
        root.content = "Discuss here";
        root.created_at = "2026-10-22T10:00:00Z";
        h.http.setHandler([&h, root](const HttpRequest& request) {
            if (request.path.endsWith("/messages/browse"))
                return test_support::HttpResponse{.body = "{\"messages\":[" +
                                                          QByteArray::fromStdString(driscord::api::write(root)) +
                                                          "],\"has_more\":false}"};
            return h.respond(request);
        });
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = root}});
        messages->openThread(100);
        QVERIFY(messages->inThread());
        QTRY_COMPARE(messages->core().history(), driscord::messages::Messages::History::Idle);
        QSignalSpy changed(h.directory(), &Directory::textChannelsChanged);
        auto document = h.documents.value(1);
        document.channels[2].name = "discussion";
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QVERIFY(!changed.isEmpty());
        QVERIFY(messages->inThread());
        QCOMPARE(messages->threadRoot().value("id").toLongLong(), 100);
        QCOMPARE(h.session->content(), Session::Content::TextChannel);
        h.directory()->selectChannel(13);
        QVERIFY(!messages->inThread());
        QCOMPARE(messages->channelId(), 13);
    }

    void outgoingPrivateCallsStopRingingAtEveryExit_data() {
        QTest::addColumn<QString>("exit");
        for (const auto* exit : {"answer",
                                 "decline",
                                 "cancel",
                                 "timeout",
                                 "disconnect",
                                 "restart",
                                 "restart-resume",
                                 "deadline-extended",
                                 "media-reconnect",
                                 "media-end",
                                 "session-end",
                                 "switch",
                                 "incoming"})
            QTest::newRow(exit) << QString::fromLatin1(exit);
    }

    void outgoingPrivateCallsStopRingingAtEveryExit() {
        QFETCH(QString, exit);
        SessionHarness h;
        QVERIFY(h.ready());
        handlers::PrivateConversation conversation;
        conversation.id = handlers::ConversationId{8};
        conversation.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        conversation.name = "Party";
        conversation.version = 1;
        h.gateway.frame(handlers::ServerFrame{handlers::ConversationFrame{.conversation = conversation}});
        handlers::PrivateCall invitation;
        invitation.id = handlers::PrivateCallId{12};
        invitation.conversation_id = conversation.id;
        invitation.caller_id = handlers::UserId{42};
        invitation.state = handlers::PrivateCallState::Ringing;
        invitation.participant_ids = {handlers::UserId{42}};
        invitation.ringing_user_ids = {handlers::UserId{7}, handlers::UserId{8}};
        invitation.started_at = callExpiryAfter(0);
        invitation.expires_at = callExpiryAfter(exit == QStringLiteral("timeout") ? 1000 : 30'000);
        invitation.version = 1;
        h.http.setHandler([&h, conversation, invitation](const HttpRequest& request) {
            if (request.method == "POST" && request.path == "/users/me/conversations/8/call")
                return test_support::HttpResponse{.status = 201,
                                                  .body = QByteArray::fromStdString(driscord::api::write(invitation))};
            if (request.method == "POST" && request.path == "/users/me/conversations/8/calls/12/leave") {
                auto ended = invitation;
                ended.state = handlers::PrivateCallState::Ended;
                ended.participant_ids.clear();
                ended.ringing_user_ids.clear();
                ended.version += 2;
                return test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(ended))};
            }
            if (request.method == "GET" && request.path == "/users/me/conversations/8")
                return test_support::HttpResponse{.body =
                                                      QByteArray::fromStdString(driscord::api::write(conversation))};
            return h.respond(request);
        });
        QSignalSpy outgoing(h.session.get(), &Session::outgoingCall);
        QSignalSpy stopped(h.session.get(), &Session::outgoingCallStopped);
        QSignalSpy incoming(h.session.get(), &Session::incomingCall);
        h.session->openGroup(8);
        h.session->callConversation();
        QTRY_VERIFY(requested(h, "POST", "/users/me/conversations/8/call"));
        QTRY_COMPARE(outgoing.size(), 1);
        QCOMPARE(outgoing.first().at(0).toInt(), 12);
        QVERIFY(outgoing.first().at(1).toInt() > 0);
        if (exit != QStringLiteral("timeout"))
            QVERIFY(outgoing.first().at(1).toInt() > 12'000);
        h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = invitation}});
        QCOMPARE(outgoing.size(), 1);

        if (exit == QStringLiteral("answer") || exit == QStringLiteral("decline")) {
            auto updated = invitation;
            ++updated.version;
            if (exit == QStringLiteral("answer")) {
                updated.state = handlers::PrivateCallState::Active;
                updated.participant_ids.push_back(handlers::UserId{7});
                updated.ringing_user_ids = {handlers::UserId{8}};
            } else {
                updated.state = handlers::PrivateCallState::Ended;
                updated.participant_ids.clear();
                updated.ringing_user_ids.clear();
            }
            h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = updated}});
        } else if (exit == QStringLiteral("deadline-extended")) {
            auto extended = invitation;
            ++extended.version;
            extended.expires_at = callExpiryAfter(45'000);
            h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = extended}});
            QTRY_COMPARE(outgoing.size(), 2);
            QCOMPARE(outgoing.last().at(0).toInt(), 12);
            QVERIFY(outgoing.last().at(1).toInt() > outgoing.first().at(1).toInt());
            QCOMPARE(stopped.size(), 0);
            h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = extended}});
            QCOMPARE(outgoing.size(), 2);
            h.session->leaveCall();
        } else if (exit == QStringLiteral("cancel"))
            h.session->leaveCall();
        else if (exit == QStringLiteral("timeout"))
            QTRY_COMPARE(stopped.size(), 1);
        else if (exit == QStringLiteral("disconnect"))
            h.gateway.closed();
        else if (exit == QStringLiteral("restart") || exit == QStringLiteral("restart-resume"))
            h.gateway.closed({.code = 1012, .http_status = std::nullopt});
        else if (exit == QStringLiteral("media-reconnect"))
            h.calls.simulateState(h.session->call()->id(), driscord::call::Reconnecting{});
        else if (exit == QStringLiteral("media-end"))
            h.calls.simulateEnded(h.session->call()->id(), driscord::call::EndReason::Disconnected);
        else if (exit == QStringLiteral("session-end"))
            h.session->end();
        else if (exit == QStringLiteral("switch"))
            h.session->joinVoiceChannel(1, 10);
        else {
            auto other = invitation;
            other.id = handlers::PrivateCallId{13};
            other.caller_id = handlers::UserId{7};
            other.participant_ids = {handlers::UserId{7}};
            other.ringing_user_ids = {handlers::UserId{42}};
            h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = other}});
            QCOMPARE(incoming.size(), 1);
        }
        QTRY_COMPARE(stopped.size(), 1);
        QCOMPARE(stopped.first().at(0).toInt(), 12);
        if (exit == QStringLiteral("restart-resume")) {
            QTRY_COMPARE(h.gateway.urls.size(), 2);
            auto ready = h.readyFrame();
            ready.calls = std::vector{invitation};
            h.gateway.frame(handlers::ServerFrame{ready});
            QTRY_COMPARE(outgoing.size(), 2);
            QCOMPARE(outgoing.last().at(0).toInt(), 12);
        }
        h.session->end();
        if (exit == QStringLiteral("restart-resume"))
            QTRY_COMPARE(stopped.size(), 2);
    }

    void incomingPrivateCallsStopRingingAtEveryExit_data() {
        QTest::addColumn<bool>("groupCall");
        QTest::addColumn<QString>("exit");
        for (const bool groupCall : {false, true}) {
            for (const auto* exit : {"accept", "decline", "remote-end", "removal", "session-end"}) {
                if (!groupCall && QByteArrayView(exit) == "removal")
                    continue;
                const auto name = QByteArray(groupCall ? "group-" : "pair-") + exit;
                QTest::newRow(name.constData()) << groupCall << QString::fromLatin1(exit);
            }
        }
    }

    void incomingPrivateCallsStopRingingAtEveryExit() {
        QFETCH(bool, groupCall);
        QFETCH(QString, exit);
        SessionHarness h;
        QVERIFY(h.ready());
        handlers::PrivateConversation conversation;
        conversation.id = handlers::ConversationId{8};
        conversation.user_ids = {handlers::UserId{42}, handlers::UserId{7}};
        if (groupCall)
            conversation.user_ids.push_back(handlers::UserId{8});
        conversation.name = groupCall ? "Party" : "";
        conversation.version = 1;
        h.gateway.frame(handlers::ServerFrame{handlers::ConversationFrame{.conversation = conversation}});
        handlers::PrivateCall invitation;
        invitation.id = handlers::PrivateCallId{12};
        invitation.conversation_id = conversation.id;
        invitation.caller_id = handlers::UserId{7};
        invitation.state = handlers::PrivateCallState::Ringing;
        invitation.participant_ids = {handlers::UserId{7}};
        invitation.ringing_user_ids = {handlers::UserId{42}};
        invitation.expires_at = callExpiryAfter(30'000);
        invitation.version = 1;
        QSignalSpy incoming(h.session.get(), &Session::incomingCall);
        QSignalSpy stopped(h.session.get(), &Session::incomingCallStopped);
        h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = invitation}});
        QCOMPARE(incoming.size(), 1);
        QCOMPARE(incoming.first().at(0).toInt(), 12);
        QVERIFY(!incoming.first().at(1).toString().isEmpty());
        QCOMPARE(incoming.first().at(2).toInt(), 12'000);
        QVERIFY(h.calls.joins.isEmpty());
        h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = invitation}});
        QCOMPARE(incoming.size(), 1);

        auto updated = invitation;
        ++updated.version;
        updated.ringing_user_ids.clear();
        updated.state =
            exit == QStringLiteral("accept") ? handlers::PrivateCallState::Active : handlers::PrivateCallState::Ended;
        if (updated.state == handlers::PrivateCallState::Active)
            updated.participant_ids.push_back(handlers::UserId{42});
        else
            updated.participant_ids.clear();
        h.http.setHandler([&h, updated](const HttpRequest& request) {
            if (request.path.endsWith("/calls/12/accept") || request.path.endsWith("/calls/12/decline"))
                return test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(updated)),
                                                  .delayMs = 200};
            return h.respond(request);
        });
        if (exit == QStringLiteral("accept"))
            h.session->acceptCall(12);
        else if (exit == QStringLiteral("decline"))
            h.session->declineCall(12);
        else if (exit == QStringLiteral("remote-end"))
            h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = updated}});
        else if (exit == QStringLiteral("removal"))
            h.gateway.frame(handlers::ServerFrame{
                handlers::ConversationRemovedFrame{.conversation_id = conversation.id, .version = 2}});
        else
            h.session->end();
        QVERIFY(!stopped.isEmpty());
        QCOMPARE(stopped.first().at(0).toInt(), 12);
        QVERIFY(h.calls.joins.isEmpty());
        if (exit == QStringLiteral("accept")) {
            QTRY_VERIFY(h.session->call());
            QCOMPARE(incoming.size(), 1);
        }
        h.session->end();
    }

    void reconnectUsesTheRemainingRingingDeadlineAndIgnoresExpiredInvitations() {
        SessionHarness h;
        QVERIFY(h.ready());
        handlers::PrivateCall invitation;
        invitation.id = handlers::PrivateCallId{12};
        invitation.conversation_id = handlers::ConversationId{8};
        invitation.caller_id = handlers::UserId{7};
        invitation.state = handlers::PrivateCallState::Ringing;
        invitation.participant_ids = {handlers::UserId{7}};
        invitation.ringing_user_ids = {handlers::UserId{42}};
        invitation.expires_at = callExpiryAfter(500);
        invitation.version = 1;
        QSignalSpy incoming(h.session.get(), &Session::incomingCall);
        QSignalSpy stopped(h.session.get(), &Session::incomingCallStopped);
        auto ready = h.readyFrame();
        ready.calls = std::vector{invitation};
        h.gateway.frame(handlers::ServerFrame{ready});
        QCOMPARE(incoming.size(), 1);
        const auto remaining = incoming.first().at(2).toInt();
        QVERIFY(remaining > 0);
        QVERIFY(remaining <= 500);
        QVERIFY(h.session->privateCalls().first().toMap().value("incoming").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 2000);
        QCOMPARE(stopped.first().at(0).toInt(), 12);
        QVERIFY(!h.session->privateCalls().first().toMap().value("incoming").toBool());
        h.gateway.frame(handlers::ServerFrame{ready});
        QCOMPARE(incoming.size(), 1);
        auto expired = invitation;
        expired.id = handlers::PrivateCallId{13};
        expired.expires_at = callExpiryAfter(-1000);
        ready.calls = std::vector{expired};
        h.gateway.frame(handlers::ServerFrame{ready});
        QCOMPARE(incoming.size(), 1);
        QVERIFY(h.calls.joins.isEmpty());
        h.session->end();
    }

    void privateCallsShareNavigationAndStopOnMembershipRevocation() {
        SessionHarness h;
        QVERIFY(h.ready());
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{8};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.name = "Party";
        group.version = 1;
        h.gateway.frame(handlers::ServerFrame{handlers::ConversationFrame{.conversation = group}});
        handlers::PrivateCall invitation;
        invitation.id = handlers::PrivateCallId{12};
        invitation.conversation_id = group.id;
        invitation.caller_id = handlers::UserId{7};
        invitation.state = handlers::PrivateCallState::Ringing;
        invitation.participant_ids = {handlers::UserId{7}};
        invitation.ringing_user_ids = {handlers::UserId{42}, handlers::UserId{8}};
        invitation.started_at = "2026-10-22T10:00:00Z";
        invitation.expires_at = callExpiryAfter(10'000);
        invitation.version = 1;
        auto accepted = invitation;
        accepted.state = handlers::PrivateCallState::Active;
        accepted.participant_ids.push_back(handlers::UserId{42});
        accepted.ringing_user_ids = {handlers::UserId{8}};
        accepted.version = 2;
        h.http.setHandler([&h, accepted](const HttpRequest& request) {
            if (request.path.endsWith("/calls/12/accept"))
                return test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(accepted))};
            return h.respond(request);
        });
        h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = invitation}});
        QCOMPARE(h.session->privateCalls().size(), 1);
        QVERIFY(h.session->privateCalls().first().toMap().value("incoming").toBool());
        QVERIFY(h.calls.joins.isEmpty());
        h.session->acceptCall(12);
        QTRY_VERIFY(h.session->call());
        QVERIFY(h.session->call()->privateCall());
        QCOMPARE(h.session->call()->conversationId(), 8);
        QCOMPARE(h.session->call()->channelName(), QStringLiteral("Party"));
        QCOMPARE(h.session->content(), Session::Content::PrivateCall);
        h.calls.tokenNeeded(h.session->call()->id(), 1, driscord::api::Freshness::Fresh);
        QTRY_VERIFY(requested(h, "POST", "/users/me/conversations/8/calls/12/livekit-token"));
        h.session->openDirect(7);
        QCOMPARE(h.session->content(), Session::Content::Direct);
        QVERIFY(h.session->call());
        h.session->showCallChannel();
        QCOMPARE(h.session->content(), Session::Content::PrivateCall);
        h.gateway.frame(
            handlers::ServerFrame{handlers::ConversationRemovedFrame{.conversation_id = group.id, .version = 2}});
        QTRY_VERIFY(!h.session->call());
        QVERIFY(h.session->privateCalls().isEmpty());
        QCOMPARE(h.session->content(), Session::Content::Direct);
    }

    void verifiedGroupRemovalStopsItsCallAndClearsRememberedNavigation() {
        SessionHarness h;
        QVERIFY(h.ready());
        QWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QCOMPARE(QGuiApplication::applicationState(), Qt::ApplicationActive);
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{8};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.name = "Party";
        group.version = 1;
        handlers::PrivateCall accepted;
        accepted.id = handlers::PrivateCallId{12};
        accepted.conversation_id = group.id;
        accepted.caller_id = handlers::UserId{42};
        accepted.state = handlers::PrivateCallState::Active;
        accepted.participant_ids = {handlers::UserId{42}, handlers::UserId{7}};
        accepted.ringing_user_ids = {handlers::UserId{8}};
        accepted.started_at = "2026-10-22T10:00:00Z";
        accepted.expires_at = "2026-10-22T10:01:00Z";
        accepted.version = 2;
        h.http.setHandler([&h, group, accepted](const HttpRequest& request) {
            if (request.path == "/users/me/conversations/8")
                return test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(group))};
            if (request.path == "/users/me/conversations/8/call")
                return test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(accepted))};
            return h.respond(request);
        });
        h.gateway.frame(handlers::ServerFrame{handlers::ConversationFrame{.conversation = group}});
        h.session->openGroup(8);
        auto* messages = h.session->messages();
        QSignalSpy incoming(messages, &Messages::groupReceived);
        handlers::Message message;
        message.id = handlers::MessageId{100};
        message.conversation_id = group.id;
        message.author_id = handlers::UserId{7};
        message.content = "Visible message";
        message.created_at = "2026-10-22T10:00:00Z";
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = message}});
        QVERIFY(incoming.isEmpty());
        messages->seen(100);
        QVERIFY(!messages->directUnread());
        h.session->callConversation();
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->content(), Session::Content::PrivateCall);
        message.id = handlers::MessageId{101};
        message.content = "Message while the call covers chat";
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = message}});
        QCOMPARE(incoming.size(), 1);
        QVERIFY(messages->directUnread());
        QCOMPARE(messages->core().groups().front().last_read_id, 100);
        h.session->showCallChat();
        QCOMPARE(messages->groupId(), 8);
        messages->seen(101);
        QVERIFY(!messages->directUnread());
        QVERIFY(h.openServer(2, 1));
        QVERIFY(h.session->call());
        h.http.setHandler([&h](const HttpRequest& request) {
            if (request.path == "/users/me/conversations/8")
                return test_support::HttpResponse{.status = 404};
            return h.respond(request);
        });
        h.session->messages()->core().groups({});
        QTRY_VERIFY(h.session->messages()->core().groups().empty());
        QTRY_VERIFY(!h.session->call());
        QVERIFY(h.session->privateCalls().isEmpty());
        h.directory()->selectServer(-1);
        QCOMPARE(h.session->messages()->place(), Messages::Place::None);
        QCOMPARE(h.session->content(), Session::Content::Home);
    }

    void lateRepliesAfterEndAreIgnored() {
        SessionHarness h;
        QVERIFY(h.ready());
        QTRY_VERIFY(requested(h, "GET", "/servers"));
        QTRY_VERIFY(requested(h, "GET", "/users/me/blocks"));
        auto* directory = h.directory();
        auto* profile = h.session->profile();

        h.replyDelayMs = 300;
        QSignalSpy servers(directory, &Directory::serversChanged);
        QSignalSpy profileChanged(profile, &Profile::changed);
        const auto before = h.http.requests().size();
        profile->updateDisplayName(QStringLiteral("Al"));
        directory->createServer(QStringLiteral("New"), {});
        QTRY_COMPARE(h.http.requests().size(), before + 2);
        QVERIFY(requested(h, "PATCH", "/users/me"));
        QVERIFY(requested(h, "POST", "/servers"));

        h.session->end();
        const auto profileChangesAtEnd = profileChanged.count();
        QVERIFY(h.session->ended());
        QVERIFY(!h.gateway.isOpen());
        QTest::qWait(600);
        QCOMPARE(servers.count(), 0);
        QCOMPARE(profileChanged.count(), profileChangesAtEnd);
        QCOMPARE(profile->status(), QStringLiteral("offline"));
        QCOMPARE(profile->displayName(), QStringLiteral("Neo"));
        QCOMPARE(directory->voiceChannels().size(), qsizetype(2));
        QVERIFY(h.notices.text().isEmpty());
    }

    void reentrantEndFromSpaceRostersChangedRunsOnce() {
        SessionHarness h;
        QVERIFY(h.ready());
        int rosterChanges = 0;
        QObject::connect(h.session.get(), &Session::spaceRostersChanged, h.session.get(), [&] {
            ++rosterChanges;
            QVERIFY(h.session->ended());
            h.session->end();
        });
        QObject owner;
        h.session->setRoomStreamPreview(&owner, 10, QStringLiteral("p9"));
        h.session->end();
        QCOMPARE(rosterChanges, 1);
        QVERIFY(h.session->ended());
        QCOMPARE(h.calls.roomPreviewStops, 1);
    }

    void gatewayDestructionDoesNotLeaveDanglingDirectorySubscriber() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(directory);
        // Attach a standalone Gateway to Directory, destroy it independently, then switch servers.
        {
            auto standalone = std::make_unique<Gateway>(&h.auth,
                                                        directory,
                                                        h.session->users(),
                                                        &h.session->voiceRooms()->core(),
                                                        h.api.baseUrl(),
                                                        nullptr,
                                                        &h.gateway);
            QVERIFY(standalone);
        }
        directory->selectServer(2);
        QCOMPARE(directory->selectedServerId(), 2);
        directory->selectServer(1);
        QCOMPARE(directory->selectedServerId(), 1);

        // Repeated Soundboard::end() is idempotent and does not emit extra changes.
        auto* board = h.session->soundboard();
        board->end();
        QSignalSpy boardChanged(board, &Soundboard::changed);
        board->end();
        QCOMPARE(boardChanged.count(), 0);
    }

    void directoryBackgroundAvatarAndCoverRejectStaleSelectionAndEnd() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QVERIFY(directory->canEditSelectedServer());

        QTemporaryDir dir;
        QImage image(64, 32, QImage::Format_RGB32);
        image.fill(Qt::blue);
        const QString path = dir.filePath(QStringLiteral("icon.png"));
        QVERIFY(image.save(path));

        // 1) A -> B -> A selection switch invalidates an in-flight avatar/cover background operation for A.
        const auto putCount = [&h](const QByteArray& pathFilter = {}) {
            return std::count_if(h.http.requests().cbegin(), h.http.requests().cend(), [&](const HttpRequest& r) {
                return r.method == "PUT" && (pathFilter.isEmpty() || r.path == pathFilter);
            });
        };
        const auto deleteCount = [&h](const QByteArray& pathFilter) {
            return std::count_if(h.http.requests().cbegin(), h.http.requests().cend(), [&](const HttpRequest& r) {
                return r.method == "DELETE" && r.path == pathFilter;
            });
        };
        struct PoolLimitGuard {
            int previous;
            explicit PoolLimitGuard(int limit)
                : previous(QThreadPool::globalInstance()->maxThreadCount()) {
                QThreadPool::globalInstance()->setMaxThreadCount(limit);
            }
            ~PoolLimitGuard() { QThreadPool::globalInstance()->setMaxThreadCount(previous); }
        };
        struct Gate {
            std::promise<void> started;
            std::promise<void> release;
            bool released = false;
            void unlock() {
                if (!std::exchange(released, true))
                    release.set_value();
            }
        };
        struct GateGuard {
            std::shared_ptr<Gate> gate = std::make_shared<Gate>();
            void unlock() { gate->unlock(); }
            ~GateGuard() { gate->unlock(); }
        };
        const auto blockPool = [](GateGuard& guard) {
            auto gate = guard.gate;
            auto future = gate->release.get_future();
            QThreadPool::globalInstance()->start([gate, future = std::move(future)]() mutable {
                gate->started.set_value();
                future.wait();
            });
            QCOMPARE(gate->started.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
        };

        const auto beforePuts = putCount();
        {
            PoolLimitGuard singleThread(1);
            GateGuard gate;
            blockPool(gate);
            directory->uploadServerAvatarCropped(QUrl::fromLocalFile(path), 1, 0, 0);
            directory->uploadInviteTemplateCover(QUrl::fromLocalFile(path));
            directory->selectServer(2);
            directory->selectServer(1);
            gate.unlock();
        }
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(putCount(), beforePuts);

        // 2) Removing the cover invalidates a still-pending background cover read even AFTER DELETE settles to Idle.
        {
            PoolLimitGuard singleThread(1);
            GateGuard gate;
            blockPool(gate);
            directory->uploadInviteTemplateCover(QUrl::fromLocalFile(path));
            directory->removeInviteTemplateCover();
            QTRY_COMPARE(deleteCount("/servers/1/invite-template/cover"), 1);
            QTRY_VERIFY(!directory->inviteTemplateLoading());
            QSignalSpy templateChanged(directory, &Directory::inviteTemplateChanged);
            gate.unlock();
            QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
            QCoreApplication::processEvents();
            // Submitting an upload synchronously transitions template_state_ to Updating and emits inviteTemplateChanged.
            QCOMPARE(templateChanged.count(), 0);
            QVERIFY(!directory->inviteTemplateLoading());
        }
        QCOMPARE(putCount("/servers/1/invite-template/cover"), 0);

        // 3) Positive controls: undisturbed avatar AND template cover uploads both reach the HTTP fixture.
        directory->uploadServerAvatarCropped(QUrl::fromLocalFile(path), 1, 0, 0);
        QTRY_COMPARE(putCount("/servers/1/avatar"), 1);
        directory->uploadInviteTemplateCover(QUrl::fromLocalFile(path));
        QTRY_COMPARE(putCount("/servers/1/invite-template/cover"), 1);
        QTRY_VERIFY(!directory->inviteTemplateLoading());

        // 4) Ending the directory invalidates an in-flight background cover/avatar operation.
        const auto putsBeforeEnd = putCount();
        {
            PoolLimitGuard singleThread(1);
            GateGuard gate;
            blockPool(gate);
            directory->uploadServerAvatarCropped(QUrl::fromLocalFile(path), 1, 0, 0);
            directory->uploadInviteTemplateCover(QUrl::fromLocalFile(path));
            h.session->end();
            gate.unlock();
        }
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QCOMPARE(putCount(), putsBeforeEnd);
    }

    void soundboardReentrantEndWithActiveCallIsSafe() {
        SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        QVERIFY(h.session->call());
        h.calls.simulateConnected(h.session->call()->id());
        QTRY_VERIFY(h.session->call()->connected());

        auto* board = h.session->soundboard();
        int reentrantCalls = 0;
        QObject::connect(
            board,
            &Soundboard::changed,
            board,
            [&] {
                ++reentrantCalls;
                board->end();
            },
            Qt::DirectConnection);
        board->end();
        QVERIFY(!board->canPlay());
        board->setCall(h.session->call());
        QVERIFY(!board->canPlay());
        QVERIFY(reentrantCalls <= 1);

        // Nested Soundboard::end() fired from Service::set_call() -> leave() -> changed() must not restore the call.
        SessionHarness h2;
        QVERIFY(h2.ready());
        auto* board2 = h2.session->soundboard();
        bool endedDuringSetCall = false;
        QObject::connect(
            board2,
            &Soundboard::changed,
            board2,
            [&] {
                if (h2.session->call() && h2.session->call()->connected() && !std::exchange(endedDuringSetCall, true))
                    board2->end();
            },
            Qt::DirectConnection);
        h2.session->joinVoiceChannel(1, 10);
        QVERIFY(h2.session->call());
        h2.calls.simulateConnected(h2.session->call()->id());
        QTRY_VERIFY(endedDuringSetCall);

        const auto soundboardRequests = [&h2] {
            return std::count_if(h2.http.requests().cbegin(), h2.http.requests().cend(), [](const HttpRequest& r) {
                return r.path.contains("/soundboard");
            });
        };
        const auto before = soundboardRequests();
        board2->refresh();
        board2->preview(1);
        board2->play(1);
        board2->remove(1);
        QCoreApplication::processEvents();
        QCOMPARE(soundboardRequests(), before);
        QVERIFY(board2->sounds().isEmpty());
    }

    void reentrantEndDuringIncomingCallDoesNotRearmRingingTimer() {
        SessionHarness h;
        QVERIFY(h.ready());
        handlers::PrivateCall invitation;
        invitation.id = handlers::PrivateCallId{99};
        invitation.conversation_id = handlers::ConversationId{8};
        invitation.caller_id = handlers::UserId{7};
        invitation.state = handlers::PrivateCallState::Ringing;
        invitation.participant_ids = {handlers::UserId{7}};
        invitation.ringing_user_ids = {handlers::UserId{42}};
        invitation.expires_at = callExpiryAfter(5'000);
        invitation.version = 1;

        QSignalSpy incoming(h.session.get(), &Session::incomingCall);
        QSignalSpy stopped(h.session.get(), &Session::incomingCallStopped);
        QObject::connect(
            h.session.get(),
            &Session::incomingCall,
            h.session.get(),
            [&] { h.session->end(); },
            Qt::DirectConnection);

        h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = invitation}});
        QVERIFY(h.session->ended());
        QCOMPARE(incoming.size(), 1);
        QCOMPARE(stopped.size(), 1);
        QCOMPARE(stopped.first().at(0).toInt(), 99);

        for (auto* timer : h.session->findChildren<QTimer*>(Qt::FindDirectChildrenOnly)) {
            if (timer->isSingleShot() && timer->timerType() == Qt::PreciseTimer)
                QVERIFY(!timer->isActive());
        }
    }

    void userSearchDebounceRaceClearsObsoleteResultsAndDropsStaleReply() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();

        int searchRepliesFinished = 0;
        QObject::connect(h.api.network(), &QNetworkAccessManager::finished, directory, [&](QNetworkReply* reply) {
            if (reply && reply->url().path() == QStringLiteral("/users/search"))
                ++searchRepliesFinished;
        });

        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/users/search") {
                const auto query = QJsonDocument::fromJson(request.body).object().value("query").toString();
                if (query == QStringLiteral("al"))
                    return {.body =
                                QByteArray::fromStdString(driscord::api::write(std::vector{user(8, "alice_other")})),
                            .delayMs = 80};
                if (query == QStringLiteral("bo"))
                    return {.body = QByteArray::fromStdString(driscord::api::write(std::vector{user(9, "bobby")}))};
            }
            return h.respond(request);
        });

        // Fire first search immediately so its HTTP request is in flight with an 80 ms delay.
        directory->setUserSearch(QStringLiteral("al"));
        directory->loadUsers();
        QTRY_VERIFY(requested(h, "POST", "/users/search"));

        // User types "bo" while "al" is still in flight (entering the 250 ms debounce window).
        directory->setUserSearch(QStringLiteral("bo"));
        QVERIFY(directory->users().isEmpty());
        QVERIFY(!directory->usersSearched());

        // "al" finishes during the 250 ms debounce window and must be dropped without appearing under "bo".
        QTRY_COMPARE(searchRepliesFinished, 1);
        QCoreApplication::processEvents();
        QVERIFY(directory->users().isEmpty());
        QVERIFY(!directory->usersSearched());

        // Then the debounced "bo" search fires and completes with "bobby".
        QTRY_COMPARE(searchRepliesFinished, 2);
        QTRY_COMPARE(directory->users().size(), 1);
        QCOMPARE(directory->users().first().toMap().value("username").toString(), QStringLiteral("bobby"));
        QVERIFY(directory->usersSearched());
    }

    void obsoleteRoleWriteFailureOnPreviousServerDoesNotAffectCurrentServer() {
        SessionHarness h;
        withRoles(h);
        auto secondDoc = h.documents.value(1);
        secondDoc.id = handlers::ServerId{2};
        secondDoc.name = "Work";
        for (auto& role : *secondDoc.roles) role.server_id = handlers::ServerId{2};
        h.documents.insert(2, secondDoc);
        QVERIFY(h.ready());
        auto* directory = h.directory();

        bool staleRoleReplyFinished = false;
        QObject::connect(h.api.network(), &QNetworkAccessManager::finished, directory, [&](QNetworkReply* reply) {
            if (reply && reply->url().path() == QStringLiteral("/servers/1/roles/101"))
                staleRoleReplyFinished = true;
        });

        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "PATCH" && request.path == "/servers/1/roles/101")
                return {.status = 500, .body = "{}", .delayMs = 80};
            return h.respond(request);
        });

        directory->updateRole(101, QStringLiteral("Renamed"), QString(), false, {});
        QVERIFY(directory->roleSaving());

        directory->selectServer(2);
        h.sendDocument(2);
        QTRY_COMPARE(directory->selectedServerId(), 2);
        QVERIFY(!directory->roleSaving());
        QVERIFY(directory->roleError().isEmpty());
        const auto noticeBefore = h.notices.text();

        // Wait deterministically for server 1's delayed 500 reply to finish; server 2 must remain clean.
        QTRY_VERIFY(staleRoleReplyFinished);
        QCoreApplication::processEvents();
        QVERIFY(!directory->roleSaving());
        QVERIFY(directory->roleError().isEmpty());
        QCOMPARE(h.notices.text(), noticeBefore);
    }

    void channelOverwriteTeardownAndPermissionLossFinishExplicitly() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        directory->loadChannelOverwrites(11);
        QTRY_COMPARE(directory->channelOverwritesChannelId(), 11);

        QSignalSpy finished(directory, &Directory::channelOverwriteFinished);
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "PUT" && request.path.contains("/overwrites/"))
                return {.status = 200,
                        .body = QByteArray::fromStdString(driscord::api::write(h.documents.value(1))),
                        .delayMs = 200};
            return h.respond(request);
        });

        const auto request =
            directory->setChannelOverwrite(11, QStringLiteral("member"), 7, {QStringLiteral("connect")}, {});
        QVERIFY(request > 0u);
        QVERIFY(directory->roleSaving());

        // Ending the session must finish the pending overwrite explicitly with applied=false.
        h.session->end();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished[0][0].toUInt(), request);
        QVERIFY(!finished[0][1].toBool());
        QVERIFY(!directory->roleSaving());
    }

    void channelOverwritePutFailureReloadFailureAndPermissionLossFinishExplicitly() {
        SessionHarness h;
        withRoles(h);
        QVERIFY(h.ready());
        auto* directory = h.directory();
        directory->loadChannelOverwrites(11);
        QTRY_COMPARE(directory->channelOverwritesChannelId(), 11);

        QSignalSpy finished(directory, &Directory::channelOverwriteFinished);
        bool failPut = true;
        bool failReload = false;
        int putDelayMs = 0;
        int putRepliesFinished = 0;
        QObject::connect(h.api.network(), &QNetworkAccessManager::finished, directory, [&](QNetworkReply* reply) {
            if (reply && reply->url().path().contains(QStringLiteral("/overwrites/")))
                ++putRepliesFinished;
        });

        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "PUT" && request.path.contains("/overwrites/")) {
                if (failPut)
                    return {.status = 500, .body = "{}"};
                auto updated = h.documents.value(1);
                ++updated.version;
                h.documents.insert(1, updated);
                return {.status = 200,
                        .body = QByteArray::fromStdString(driscord::api::write(updated)),
                        .delayMs = putDelayMs};
            }
            if (request.method == "GET" && request.path == "/servers/1/channels/11/overwrites" && failReload)
                return {.status = 500, .body = "{}"};
            return h.respond(request);
        });

        // 1) Overwrite PUT failure finishes explicitly with applied=false and unlocks roleSaving.
        const auto req1 =
            directory->setChannelOverwrite(11, QStringLiteral("member"), 7, {QStringLiteral("connect")}, {});
        QVERIFY(req1 > 0u);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.last()[0].toUInt(), req1);
        QVERIFY(!finished.last()[1].toBool());
        QVERIFY(!directory->roleSaving());
        QVERIFY(!directory->roleError().isEmpty());

        // 2) Overwrite PUT succeeds but reload GET fails: finishes explicitly with applied=false.
        failPut = false;
        failReload = true;
        const auto req2 =
            directory->setChannelOverwrite(11, QStringLiteral("member"), 7, {QStringLiteral("connect")}, {});
        QVERIFY(req2 > req1);
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(finished.last()[0].toUInt(), req2);
        QVERIFY(!finished.last()[1].toBool());
        QVERIFY(!directory->roleSaving());
        QVERIFY(!directory->roleError().isEmpty());

        // 3) Permission loss mid-overwrite finishes explicitly before the delayed PUT settles.
        failReload = false;
        putDelayMs = 120;
        const int putsBefore = putRepliesFinished;
        const auto req3 =
            directory->setChannelOverwrite(11, QStringLiteral("member"), 7, {QStringLiteral("connect")}, {});
        QVERIFY(req3 > req2);
        QVERIFY(directory->roleSaving());

        auto revoked = h.documents.value(1);
        ++revoked.version;
        revoked.owner_id = handlers::UserId{9};
        revoked.permissions = std::vector{handlers::Permission::ViewChannel};
        for (auto& ch : revoked.channels) ch.permissions = std::vector{handlers::Permission::ViewChannel};
        h.documents.insert(1, revoked);
        h.sendDocument(1);

        QTRY_COMPARE(finished.size(), 3);
        QCOMPARE(finished.last()[0].toUInt(), req3);
        QVERIFY(!finished.last()[1].toBool());

        // Once the delayed PUT finishes, roleSaving clears with no duplicate completion signal.
        QTRY_COMPARE(putRepliesFinished, putsBefore + 1);
        QTRY_VERIFY(!directory->roleSaving());
        QCOMPARE(finished.size(), 3);
    }

    void profileCoalescesConcurrentDetailsAndAppearanceEdits() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* profile = h.session->profile();

        auto saved = user(42, "alice", 2);
        QList<std::pair<QByteArray, QJsonObject>> patches;
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method != "PATCH" || (request.path != "/users/me/appearance" && request.path != "/users/me"))
                return h.respond(request);
            const auto patch = QJsonDocument::fromJson(request.body).object();
            patches.append({request.path, patch});
            ++*saved.version;
            if (patch.contains("profile_accent"))
                saved.profile_accent = patch.value("profile_accent").toString().toStdString();
            if (patch.contains("avatar_frame"))
                saved.avatar_frame = patch.value("avatar_frame").toString().toStdString();
            if (patch.contains("pronouns"))
                saved.pronouns = patch.value("pronouns").toString().toStdString();
            if (patch.contains("bio"))
                saved.bio = patch.value("bio").toString().toStdString();
            return {.body = QByteArray::fromStdString(driscord::api::write(saved)), .delayMs = 40};
        });

        profile->setAppearanceAccent(QStringLiteral("#aabbcc"));
        QVERIFY(profile->detailsSaving());
        profile->setProfileCosmetics({{"avatarFrame", QStringLiteral("signal-circuit")}});
        profile->setAppearanceAccent(QStringLiteral("#112233"));
        profile->updateDetails(QStringLiteral("they/them"), QStringLiteral("hello world"));

        QTRY_VERIFY(!profile->detailsSaving());
        QCOMPARE(patches.size(), 3);
        QCOMPARE(patches.at(0).first, QByteArray("/users/me/appearance"));
        QCOMPARE(patches.at(0).second, (QJsonObject{{"profile_accent", "#AABBCC"}}));
        QCOMPARE(patches.at(1).first, QByteArray("/users/me/appearance"));
        QCOMPARE(patches.at(1).second,
                 (QJsonObject{{"profile_accent", "#112233"}, {"avatar_frame", "signal-circuit"}}));
        QCOMPARE(patches.at(2).first, QByteArray("/users/me"));
        QCOMPARE(patches.at(2).second, (QJsonObject{{"pronouns", "they/them"}, {"bio", "hello world"}}));
        QCOMPARE(profile->appearanceAccent(), QStringLiteral("#112233"));
        QCOMPARE(profile->avatarFrame(), QStringLiteral("signal-circuit"));
        QCOMPARE(profile->pronouns(), QStringLiteral("they/them"));
        QCOMPARE(profile->bio(), QStringLiteral("hello world"));
    }

    void soundboardVolumeChangesDoNotEmitSoundsChangedAndDebounceSettings() {
        SessionHarness h;
        QVERIFY(h.ready());
        auto* board = h.session->soundboard();
        QSignalSpy volumeSpy(board, &Soundboard::volumeChanged);
        QSignalSpy soundsSpy(board, &Soundboard::soundsChanged);
        QSignalSpy changedSpy(board, &Soundboard::changed);

        board->setVolume(0.75);
        board->setVolume(0.5);
        board->setVolume(0.25);
        QCOMPARE(volumeSpy.count(), 3);
        QCOMPARE(soundsSpy.count(), 0);
        QCOMPARE(changedSpy.count(), 0);

        board->end();
        QCOMPARE(QSettings().value(QStringLiteral("audio/soundboardVolume")).toDouble(), 0.25);
        QSettings().remove(QStringLiteral("audio/soundboardVolume"));
    }

    void userDirectoryBurstCoalescesServerMembersAndSkipsUnrelatedVoiceRooms() {
        SessionHarness h;
        QVERIFY(h.ready());
        QSignalSpy membersSpy(h.directory(), &Directory::serverMembersChanged);
        QSignalSpy presenceSpy(h.session->voiceRooms(), &VoiceRooms::memberPresenceChanged);

        // Unrelated non-members outside watched profile cards must not notify serverMembersChanged.
        for (int id = 200; id < 220; ++id)
            h.session->users()->cache().offer(user(id, "stranger" + std::to_string(id), 1));

        QCoreApplication::processEvents();
        QCOMPARE(presenceSpy.count(), 0);
        QCOMPARE(membersSpy.count(), 0);

        // Multiple updates for selected server members coalesce into a single serverMembersChanged.
        h.session->users()->cache().offer(user(7, "bob", 2, "Bob Two"));
        h.session->users()->cache().offer(user(42, "alice", 2, "Alice Two"));
        QCOMPARE(membersSpy.count(), 0);
        QTRY_COMPARE(membersSpy.count(), 1);
        QCOMPARE(presenceSpy.count(), 0);
    }

    void cachedServerSwitchSkipsTransientEmptyChannelContextAndKeepsPlace() {
        SessionHarness h;
        withTextChannels(h);
        auto role1 = handlers::ServerRole{
            .id = handlers::RoleId{101},
            .server_id = handlers::ServerId{1},
            .name = "Blue",
            .color = "#7db7ff",
            .position = 1,
            .hoist = false,
            .permissions = {},
            .is_everyone = false,
        };
        auto server1 = h.documents.value(1);
        server1.roles = std::vector<handlers::ServerRole>{role1};
        server1.members = {
            handlers::ServerMember{.user = user(42, "alice"), .role = handlers::Role::Owner, .role_ids = std::nullopt},
            handlers::ServerMember{.user = user(7, "bob", 1, "Bob"),
                                   .role = handlers::Role::Member,
                                   .role_ids = std::vector<handlers::RoleId>{handlers::RoleId{101}}},
        };
        h.documents.insert(1, server1);

        auto work = h.documents.value(2);
        work.channels.push_back(test_support::channel(21, "lobby", handlers::ChannelKind::Text));
        h.documents.insert(2, work);

        QVERIFY(h.ready());
        auto* session = h.session.get();
        auto* directory = h.directory();
        auto* messages = session->messages();
        QTRY_COMPARE(directory->selectedChannelId(), 12);
        QCOMPARE(messages->place(), Messages::Place::Channel);

        // Cache server 2 as well.
        directory->selectServer(2);
        h.sendDocument(2);
        QTRY_COMPARE(directory->selectedChannelId(), 21);
        QCOMPARE(messages->channelId(), 21);

        // Switching back to cached server 1 must not close Messages or run a transient empty context.
        QSignalSpy placeSpy(messages, &Messages::placeChanged);
        QVector<Messages::Place> observedPlaces;
        connect(messages, &Messages::placeChanged, messages, [&] { observedPlaces.push_back(messages->place()); });
        directory->selectServer(1);
        QCOMPARE(directory->selectedChannelId(), 12);
        QCOMPARE(messages->channelId(), 12);
        QCOMPARE(messages->place(), Messages::Place::Channel);
        QVERIFY(!observedPlaces.contains(Messages::Place::None));
        QCOMPARE(placeSpy.count(), 1);
    }

    void warmChannelSwitchSkipsServerScopedSignalsAndKeepsMemberRoster() {
        SessionHarness h;
        withTextChannels(h);
        auto server1 = h.documents.value(1);
        server1.channels.push_back(test_support::channel(13, "random", handlers::ChannelKind::Text));
        server1.roles = std::vector<handlers::ServerRole>{
            handlers::ServerRole{
                .id = handlers::RoleId{101},
                .server_id = handlers::ServerId{1},
                .name = "Everyone",
                .color = std::nullopt,
                .position = 0,
                .hoist = false,
                .permissions = {handlers::Permission::ViewChannel, handlers::Permission::SendMessages},
                .is_everyone = true,
            },
        };
        server1.members = {
            handlers::ServerMember{.user = user(42, "alice"), .role = handlers::Role::Owner, .role_ids = std::nullopt},
            handlers::ServerMember{.user = user(7, "bob", 1, "Bob"),
                                   .role = handlers::Role::Member,
                                   .role_ids = std::vector<handlers::RoleId>{handlers::RoleId{101}}},
        };
        h.documents.insert(1, server1);
        h.channelMembers.insert(12, server1.members);
        h.channelMembers.insert(13, server1.members);

        QVERIFY(h.ready());
        auto* directory = h.directory();
        auto* messages = h.session->messages();
        QTRY_COMPARE(directory->selectedChannelId(), 12);
        QTRY_VERIFY(!directory->membersLoading());
        QCOMPARE(directory->memberCount(), 2);

        // Warm both channel member caches first.
        directory->selectChannel(13);
        QTRY_COMPARE(directory->selectedChannelId(), 13);
        QTRY_VERIFY(!directory->membersLoading());
        QCOMPARE(directory->memberCount(), 2);

        // Warm channel switch must not emit server-scoped signals or wipe the member model.
        auto* memberModel = directory->memberModel();
        QSignalSpy rolesSpy(directory, &Directory::rolesChanged);
        QSignalSpy spacesSpy(directory, &Directory::spaceChannelsChanged);
        QSignalSpy serverSpy(directory, &Directory::selectedServerChanged);
        QSignalSpy serverMembersSpy(directory, &Directory::serverMembersChanged);
        QSignalSpy systemChannelsSpy(directory, &Directory::systemChannelOptionsChanged);
        QSignalSpy forwardDestSpy(messages, &Messages::forwardDestinationsChanged);
        QSignalSpy memberRemovals(memberModel, &QAbstractItemModel::rowsRemoved);
        QSignalSpy memberResets(memberModel, &QAbstractItemModel::modelReset);

        directory->selectChannel(12);
        QCOMPARE(directory->selectedChannelId(), 12);
        QCOMPARE(messages->channelId(), 12);
        QCOMPARE(directory->memberCount(), 2);
        QVERIFY(!directory->membersLoading());
        QCOMPARE(rolesSpy.count(), 0);
        QCOMPARE(spacesSpy.count(), 0);
        QCOMPARE(serverSpy.count(), 0);
        QCOMPARE(serverMembersSpy.count(), 0);
        QCOMPARE(systemChannelsSpy.count(), 0);
        QCOMPARE(forwardDestSpy.count(), 0);
        QCOMPARE(memberRemovals.count(), 0);
        QCOMPARE(memberResets.count(), 0);
    }

    void warmChannelSwitchUpdatesCanEditOverwritesAndClearsRoleInputError() {
        SessionHarness h;
        auto server1 = h.documents.value(1);
        server1.role = handlers::Role::Member;
        server1.owner_id = handlers::UserId{7};
        server1.authorization_mode = handlers::AuthorizationMode::Roles;
        server1.permissions = std::vector<handlers::Permission>{handlers::Permission::ManageRoles};
        for (auto& existing : server1.channels) {
            existing.permissions = std::vector<handlers::Permission>{handlers::Permission::ViewChannel};
        }
        auto editable = test_support::channel(12, "general", handlers::ChannelKind::Text);
        editable.permissions =
            std::vector<handlers::Permission>{handlers::Permission::ViewChannel, handlers::Permission::ManageChannels};
        auto locked = test_support::channel(13, "locked", handlers::ChannelKind::Text);
        locked.permissions = std::vector<handlers::Permission>{handlers::Permission::ViewChannel};
        server1.channels.push_back(editable);
        server1.channels.push_back(locked);
        server1.roles = std::vector<handlers::ServerRole>{
            handlers::ServerRole{
                .id = handlers::RoleId{101},
                .server_id = handlers::ServerId{1},
                .name = "Everyone",
                .color = std::nullopt,
                .position = 0,
                .hoist = false,
                .permissions = {handlers::Permission::ViewChannel},
                .is_everyone = true,
            },
            handlers::ServerRole{
                .id = handlers::RoleId{102},
                .server_id = handlers::ServerId{1},
                .name = "Mods",
                .color = std::nullopt,
                .position = 2,
                .hoist = false,
                .permissions = {handlers::Permission::ManageRoles},
                .is_everyone = false,
            },
        };
        server1.members = {
            handlers::ServerMember{.user = user(42, "alice"),
                                   .role = handlers::Role::Member,
                                   .role_ids = std::vector<handlers::RoleId>{handlers::RoleId{102}}},
            handlers::ServerMember{.user = user(7, "bob", 1, "Bob"), .role = handlers::Role::Owner, .role_ids = {}},
        };
        h.documents.insert(1, server1);
        h.channelMembers.insert(12, server1.members);
        h.channelMembers.insert(13, server1.members);

        QVERIFY(h.ready());
        auto* directory = h.directory();
        QTRY_COMPARE(directory->selectedChannelId(), 12);
        QTRY_VERIFY(!directory->membersLoading());
        QVERIFY(directory->canEditSelectedChannelOverwrites());

        // Warm channel 13's member cache too, then return to channel 12.
        directory->selectChannel(13);
        QTRY_COMPARE(directory->selectedChannelId(), 13);
        QTRY_VERIFY(!directory->membersLoading());
        QVERIFY(!directory->canEditSelectedChannelOverwrites());
        directory->selectChannel(12);
        QCOMPARE(directory->selectedChannelId(), 12);
        QVERIFY(directory->canEditSelectedChannelOverwrites());

        // Trigger a client-side role input error before switching channels.
        directory->createRole(QStringLiteral("Bad"), QStringLiteral("invalid-color"), false, {});
        QVERIFY(!directory->roleError().isEmpty());

        QSignalSpy overwritesSpy(directory, &Directory::canEditSelectedChannelOverwritesChanged);
        QSignalSpy rolesSpy(directory, &Directory::rolesChanged);

        // Warm switch 12 -> 13 updates canEditSelectedChannelOverwrites and clears roleInputError.
        directory->selectChannel(13);
        QCOMPARE(directory->selectedChannelId(), 13);
        QVERIFY(!directory->canEditSelectedChannelOverwrites());
        QCOMPARE(overwritesSpy.count(), 1);
        QVERIFY(directory->roleError().isEmpty());
        QCOMPARE(rolesSpy.count(), 1);

        // Warm switch 13 -> 12 with no roleInputError updates canEditSelectedChannelOverwrites without rolesChanged.
        overwritesSpy.clear();
        rolesSpy.clear();
        directory->selectChannel(12);
        QCOMPARE(directory->selectedChannelId(), 12);
        QVERIFY(directory->canEditSelectedChannelOverwrites());
        QCOMPARE(overwritesSpy.count(), 1);
        QCOMPARE(rolesSpy.count(), 0);
    }

    void cachedServerSwitchClearsStaleUserInviteState() {
        SessionHarness h;
        withTextChannels(h);
        auto server1 = h.documents.value(1);
        auto server2 = h.documents.value(2);
        server1.members = {
            handlers::ServerMember{.user = user(42, "alice"), .role = handlers::Role::Owner, .role_ids = {}},
        };
        server2.members = {
            handlers::ServerMember{.user = user(42, "alice"), .role = handlers::Role::Owner, .role_ids = {}},
        };
        h.documents.insert(1, server1);
        h.documents.insert(2, server2);
        h.usersBody = QByteArray::fromStdString(driscord::api::write(std::vector{user(8, "carol", 1, "Carol")}));

        const auto link = h.http.baseUrl() + QStringLiteral("/invites/aB3dE6gH");
        h.http.setHandler([&](const HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path == "/servers/1/invites/configured") {
                const handlers::ServerInvite invite{.code = "aB3dE6gH",
                                                    .creator_id = handlers::UserId{42},
                                                    .created_at = "2026-10-12T12:00:00Z"};
                return {.status = 201,
                        .body = QByteArray::fromStdString(driscord::api::write(configuredInvite(invite)))};
            }
            if (request.path == "/servers/1/invites/details" || request.path == "/servers/1/invites/own/details")
                return {.body = inviteCollection({})};
            if (request.method == "POST" && request.path == "/users/8/dm/messages") {
                const handlers::Message message{.id = handlers::MessageId{10},
                                                .author_id = handlers::UserId{42},
                                                .content = link.toStdString(),
                                                .created_at = "2026-10-14T12:00:00Z",
                                                .attachments = {},
                                                .recipient_id = handlers::UserId{8}};
                return {.status = 201, .body = QByteArray::fromStdString(driscord::api::write(message))};
            }
            return h.respond(request);
        });

        QVERIFY(h.ready());
        auto* directory = h.directory();
        QTRY_COMPARE(directory->selectedServerId(), 1);

        // Warm server 2's cached document, then switch back to server 1.
        directory->selectServer(2);
        h.sendDocument(2);
        QTRY_COMPARE(directory->selectedServerId(), 2);
        QTRY_COMPARE(directory->selectedServerName(), QStringLiteral("Work"));
        directory->selectServer(1);
        QCOMPARE(directory->selectedServerId(), 1);

        // Search and invite user 8 on server 1.
        directory->setUserSearch(QStringLiteral("car"));
        QTRY_COMPARE(directory->users().size(), 1);
        directory->inviteUser(8);
        QTRY_VERIFY(directory->users().first().toMap().value("inviteSent").toBool());
        QVERIFY(!directory->users().first().toMap().value("invitePending").toBool());

        // Switch to cached server 2: user 8 is still invitable, so stale inviteSent must clear.
        QSignalSpy usersSpy(directory, &Directory::usersChanged);
        directory->selectServer(2);
        QCOMPARE(directory->selectedServerId(), 2);
        QCOMPARE(usersSpy.count(), 1);
        QCOMPARE(directory->users().size(), 1);
        QVERIFY(!directory->users().first().toMap().value("inviteSent").toBool());
        QVERIFY(!directory->users().first().toMap().value("invitePending").toBool());

        // Switching back to cached server 1 restores inviteSent for server 1.
        usersSpy.clear();
        directory->selectServer(1);
        QCOMPARE(directory->selectedServerId(), 1);
        QCOMPARE(usersSpy.count(), 1);
        QCOMPARE(directory->users().size(), 1);
        QVERIFY(directory->users().first().toMap().value("inviteSent").toBool());
        QVERIFY(!directory->users().first().toMap().value("invitePending").toBool());
    }
};

QTEST_MAIN(TestSession)
#include "test_session.moc"
