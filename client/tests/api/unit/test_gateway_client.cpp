#include "api/gateway/client.hpp"
#include "api/gen/operations.hpp"
#include "api_fixtures.hpp"
#include "fake_api.hpp"
#include "fake_gateway.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

    using namespace driscord;
    using gateway::GatewayClient;
    using namespace std::chrono_literals;
    using gateway::Closed;
    using P = GatewayClient;
    using Phase = P::Phase;
    using test_support::jwt_expiring_at;
    const P::Clock::time_point kStart{};
    const api::WallClock::time_point kWall{std::chrono::seconds(10'000)};
    const std::string kPolicyToken = jwt_expiring_at(10'000 + 1800);

    using test_support::channel;
    using test_support::room;
    using test_support::server;
    using test_support::summary;
    using test_support::user;

    const std::string kToken = test_support::jwt_expiring_at(4'000'000'000);

    class GatewayClientTest : public testing::Test {
    protected:
        GatewayClient::Ports ports() {
            return {
                .token =
                    [this](api::Freshness freshness, GatewayClient::TokenDone done) {
                        log.push_back(freshness == api::Freshness::Fresh ? "token fresh" : "token renewed");
                        tokens.push_back(std::move(done));
                    },
                .wake =
                    [this](GatewayClient::Clock::time_point at, std::function<void()> wake) {
                        log.push_back(
                            "wake +" +
                            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(at - kStart).count()) +
                            "ms");
                        wakes.push_back(std::move(wake));
                    },
                .now = [] { return kStart; },
                .wall_now = [] { return kWall; },
            };
        }

        directory::Directory::Listener directory_listener() {
            return {
                .servers = [] {},
                .channels = [] {},
                .selection = [](bool) {},
                .users = [] {},
                .notice = [](directory::Directory::Problem) {},
                .subscribe = [this](std::optional<handlers::ServerId> server) { client->subscribe(server); },
            };
        }

        void connect(std::optional<std::string> token = kToken) {
            client->start();
            ASSERT_EQ(tokens.size(), 1u);
            std::exchange(tokens, {}).front()(token);
            ASSERT_TRUE(socket.is_open());
        }

        void ready_connection() {
            client->start();
            tokens.back()(kPolicyToken);
            client->receive(api::write(
                handlers::ReadyFrame{.servers = {summary(5, "five"), summary(6, "six"), summary(7, "seven")}}));
            log.clear();
        }
        auto take() { return std::exchange(log, {}); }

        void frame(const handlers::ServerFrame& frame) { socket.frame(api::write(frame)); }

        handlers::ReadyFrame ready() {
            auto self = user(1, "me", 2, "Me");
            self.email = "me@example.test";
            return {.self = self,
                    .servers = {summary(2, "a"), summary(3, "b")},
                    .presence = {room(10, {user(5, "e")})}};
        }

        std::vector<std::string> log;
        test_support::FakeApi api;
        test_support::FakeGatewaySocket socket;
        std::vector<handlers::UserId> users_changed;
        directory::UserCache users{handlers::RestApi{api},
                                   [this](handlers::UserId id) { users_changed.push_back(id); }};
        int rooms_changed = 0;
        presence::Rooms rooms{[this] { ++rooms_changed; }};
        std::unique_ptr<GatewayClient> client;
        directory::Directory dir{handlers::UserId{1}, handlers::RestApi{api}, users, directory_listener()};
        std::vector<GatewayClient::TokenDone> tokens;
        std::vector<std::function<void()>> wakes;
        std::vector<handlers::User> selves;
        int signed_out = 0;
        std::vector<bool> transport_ready;
        std::vector<bool> connected;
        std::vector<std::vector<handlers::DirectConversation>> directs;
        std::vector<std::pair<handlers::ServerId, std::vector<handlers::ChannelRead>>> reads;
        std::vector<std::vector<handlers::ServerId>> unread_servers;
        std::vector<handlers::Message> messages;
        std::vector<handlers::MessageId> deleted_messages;
        std::vector<handlers::MessageReadFrame> receipts;
        std::vector<handlers::UserPokedFrame> pokes;
        int message_resyncs = 0;

        void TearDown() override { client.reset(); }

        void SetUp() override {
            socket.record = [this](const std::string& entry) { log.push_back(entry); };
            client = std::make_unique<GatewayClient>(
                gateway::gateway_url("https://api.example/"),
                socket,
                dir,
                users,
                rooms,
                ports(),
                GatewayClient::Listener{
                    .self = [this](const handlers::User& self) { selves.push_back(self); },
                    .signed_out =
                        [this] {
                            log.push_back("signed out");
                            ++signed_out;
                        },
                    .connected = [this](bool ready) { connected.push_back(ready); },
                    .directs =
                        [this](const std::vector<handlers::DirectConversation>& list) { directs.push_back(list); },
                    .reads =
                        [this](handlers::ServerId server, const std::vector<handlers::ChannelRead>& list) {
                            reads.emplace_back(server, list);
                        },
                    .unread_servers = [this](const auto& servers) { unread_servers.push_back(servers); },
                    .message = [this](const handlers::Message& message) { messages.push_back(message); },
                    .message_deleted = [this](handlers::MessageId message) { deleted_messages.push_back(message); },
                    .resync_messages = [this] { ++message_resyncs; },
                    .poked = [this](const handlers::UserPokedFrame& poke) { pokes.push_back(poke); },
                    .transport_ready = [this](bool ready) { transport_ready.push_back(ready); },
                    .message_read = [this](const auto& receipt) { receipts.push_back(receipt); },
                });
        }
    };

    TEST(GatewayUrl, TheApisBaseOverWebSocket) {
        EXPECT_EQ(gateway::gateway_url("https://api.example"), "wss://api.example/gateway");
        EXPECT_EQ(gateway::gateway_url("http://localhost:9002/"), "ws://localhost:9002/gateway");
    }

    TEST_F(GatewayClientTest, MessageReadJsonDispatchesThroughAndScopeWithoutCreatingAMessage) {
        connect();
        frame(ready());
        socket.frame(R"({"type":"message_read","message_id":50,"server_id":2,"channel_id":10,"thread_root_id":7})");
        ASSERT_EQ(receipts.size(), 1U);
        EXPECT_EQ(receipts.back().message_id, handlers::MessageId{50});
        EXPECT_EQ(receipts.back().server_id, handlers::ServerId{2});
        EXPECT_EQ(receipts.back().channel_id, handlers::ChannelId{10});
        EXPECT_EQ(receipts.back().thread_root_id, handlers::MessageId{7});
        socket.frame(R"({"type":"message_read","message_id":60,"recipient_id":5})");
        ASSERT_EQ(receipts.size(), 2U);
        EXPECT_EQ(receipts.back().recipient_id, handlers::UserId{5});
        socket.frame(R"({"type":"message_read","message_id":70,"conversation_id":9})");
        ASSERT_EQ(receipts.size(), 3U);
        EXPECT_EQ(receipts.back().conversation_id, handlers::ConversationId{9});
        EXPECT_TRUE(messages.empty());
        EXPECT_TRUE(deleted_messages.empty());
    }

    TEST_F(GatewayClientTest, ItOpensWithTheTokenInTheHeader) {
        connect();
        ASSERT_EQ(socket.opened.size(), 1u);
        EXPECT_EQ(socket.opened.front().first, "wss://api.example/gateway");
        EXPECT_EQ(socket.opened.front().second, kToken);
    }

    TEST_F(GatewayClientTest, ReadyFeedsUsTheDirectoryTheUsersAndTheRooms) {
        connect();
        frame(ready());
        ASSERT_EQ(selves.size(), 1u);
        EXPECT_EQ(selves.front().email, "me@example.test");
        EXPECT_EQ(dir.servers().size(), 2u);
        ASSERT_NE(users.find(handlers::UserId{5}), nullptr) << "a room's peer";
        ASSERT_NE(users.find(handlers::UserId{1}), nullptr);
        EXPECT_EQ(rooms.rooms().size(), 1u);
        EXPECT_EQ(rooms_changed, 1);
        EXPECT_EQ(client->phase(), GatewayClient::Phase::Ready);
        EXPECT_TRUE(api.asked().empty()) << "no REST for what the gateway brings";
    }

    handlers::UserPokedFrame poke_frame() {
        return {.id = "0123456789abcdef0123456789abcdef",
                .user_id = handlers::UserId{5},
                .recipient_id = handlers::UserId{1},
                .server_id = handlers::ServerId{2},
                .channel_id = handlers::ChannelId{10},
                .message = "Come back",
                .expires_at = "1970-01-01T02:46:55Z"};
    }

    TEST_F(GatewayClientTest, PokesAreImmediatePrivateAndDeduplicatedAcrossReconnects) {
        connect();
        auto poke = poke_frame();
        frame(poke);
        EXPECT_TRUE(pokes.empty()) << "no alerts before ready";
        frame(ready());
        frame(poke);
        frame(poke);
        ASSERT_EQ(pokes.size(), 1u);
        EXPECT_EQ(pokes.front().message, "Come back");
        EXPECT_TRUE(messages.empty()) << "a poke is not a direct message";

        client->stop();
        client->receive(api::write(handlers::ServerFrame{poke}));
        EXPECT_EQ(pokes.size(), 1u);
        connect();
        frame(ready());
        frame(poke);
        EXPECT_EQ(pokes.size(), 1u) << "a replay must not play the alert twice";
        poke.id = "1123456789abcdef0123456789abcdef";
        poke.message.clear();
        frame(poke);
        ASSERT_EQ(pokes.size(), 2u);
        EXPECT_TRUE(pokes.back().message.empty());
    }

    TEST_F(GatewayClientTest, PokesRejectWrongRecipientsSelfAndExpiredOrMalformedTimes) {
        connect();
        frame(ready());
        auto poke = poke_frame();
        poke.recipient_id = handlers::UserId{7};
        frame(poke);
        poke.recipient_id = handlers::UserId{1};
        poke.user_id = handlers::UserId{1};
        frame(poke);
        poke.user_id = handlers::UserId{5};
        for (const auto* invalid : {"1970-01-01T02:46:40Z",
                                    "1970-01-01T02:46:39.999999999Z",
                                    "1970-02-30T02:46:55Z",
                                    "1970-01-01T24:46:55Z",
                                    "1970-01-01T-0:46:55Z",
                                    "1970-01-01T02:46:55.Z",
                                    "1970-01-01T02:46:55+25:00",
                                    "bad"}) {
            poke.expires_at = invalid;
            frame(poke);
        }
        EXPECT_TRUE(pokes.empty());
        poke.expires_at = "1970-01-01T03:46:40.000001+01:00";
        frame(poke);
        ASSERT_EQ(pokes.size(), 1u) << "fractional seconds and RFC3339 offsets are supported";
    }

    TEST_F(GatewayClientTest, UnreadSnapshotsAndAllServerSubscriptionsKeepHomeUnselected) {
        connect();
        auto initial = ready();
        initial.unread_servers = std::vector{handlers::ServerId{2}, handlers::ServerId{3}};
        frame(initial);
        ASSERT_EQ(unread_servers.size(), 1u);
        EXPECT_EQ(unread_servers.back(), *initial.unread_servers);
        EXPECT_EQ(socket.sent,
                  std::vector<std::string>{
                      R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[2,3]})"});
        EXPECT_EQ(dir.selection().server, std::nullopt);

        frame(handlers::UnreadServersFrame{.server_ids = {handlers::ServerId{3}}});
        ASSERT_EQ(unread_servers.size(), 2u);
        EXPECT_EQ(unread_servers.back(), std::vector{handlers::ServerId{3}});
        frame(handlers::UnreadServersFrame{.server_ids = {}});
        ASSERT_EQ(unread_servers.size(), 3u);
        EXPECT_TRUE(unread_servers.back().empty());
        client->stop();
        client->receive(
            api::write(handlers::ServerFrame{handlers::UnreadServersFrame{.server_ids = {handlers::ServerId{2}}}}));
        EXPECT_EQ(unread_servers.size(), 3u);
    }

    TEST_F(GatewayClientTest, DetailedSpaceWatchesPreserveServerSubscriptionsAndIgnoreRepeatedChoices) {
        connect();
        frame(ready());
        socket.sent.clear();

        client->watch_space(handlers::ChannelId{10});
        ASSERT_EQ(socket.sent.size(), 1u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[10],"server_id":null,"server_ids":[2,3]})");
        client->watch_space(handlers::ChannelId{10});
        EXPECT_EQ(socket.sent.size(), 1u);

        client->subscribe(handlers::ServerId{2});
        ASSERT_EQ(socket.sent.size(), 2u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[10],"server_id":2,"server_ids":[2,3]})");
        client->watch_space(std::nullopt);
        ASSERT_EQ(socket.sent.size(), 3u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":2,"server_ids":[2,3]})");
        client->watch_space(std::nullopt);
        EXPECT_EQ(socket.sent.size(), 3u);
    }

    TEST_F(GatewayClientTest, SelectingAServerSubscribesAndItsDocumentArrives) {
        connect();
        frame(ready());
        dir.select_server(handlers::ServerId{2});
        ASSERT_EQ(socket.sent.size(), 2u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":2,"server_ids":[2,3]})");
        frame(handlers::ServerDocumentFrame{
            .server = server(2, "a", handlers::Role::Member, {channel(10, "Voice")}, {user(6, "f")})});
        EXPECT_EQ(dir.voice_channel_ids(), std::vector<handlers::ChannelId>{handlers::ChannelId{10}});
        EXPECT_NE(users.find(handlers::UserId{6}), nullptr);

        frame(handlers::ServersFrame{.servers = {summary(2, "renamed")}});
        EXPECT_EQ(dir.servers().front().name, "renamed");
        frame(handlers::ServerDeletedFrame{.server_id = handlers::ServerId{2}});
        EXPECT_EQ(dir.selection().server, std::nullopt);
        EXPECT_EQ(socket.sent.size(), 4u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[]})");
    }

    TEST_F(GatewayClientTest, AReconnectSubscribesAgainAfterReady) {
        connect();
        frame(ready());
        dir.select_server(handlers::ServerId{3});
        socket.sent.clear();
        wakes.clear();
        socket.closed_by_server({.code = 1012, .http_status = std::nullopt});
        ASSERT_EQ(wakes.size(), 1u);
        wakes.front()();
        ASSERT_EQ(tokens.size(), 1u);
        tokens.front()(kToken);
        EXPECT_EQ(socket.opened.size(), 2u);
        EXPECT_TRUE(socket.sent.empty());
        frame(ready());
        EXPECT_EQ(socket.sent,
                  std::vector<std::string>{
                      R"({"type":"subscribe","space_channel_ids":[],"server_id":3,"server_ids":[2,3]})"});
    }

    TEST_F(GatewayClientTest, TransportReadinessFollowsRestartsWithoutChangingPresence) {
        connect();
        frame(ready());
        EXPECT_EQ(transport_ready, std::vector{true});
        wakes.clear();
        socket.closed_by_server({.code = 1012, .http_status = std::nullopt});
        EXPECT_EQ(transport_ready, (std::vector{true, false}));
        EXPECT_EQ(connected, std::vector{true});
        ASSERT_EQ(wakes.size(), 1u);
        wakes.front()();
        ASSERT_EQ(tokens.size(), 1u);
        tokens.front()(kToken);
        frame(ready());
        EXPECT_EQ(transport_ready, (std::vector{true, false, true}));
        EXPECT_EQ(connected, std::vector{true});
        socket.closed_by_server({.code = 1006, .http_status = std::nullopt});
        EXPECT_EQ(transport_ready, (std::vector{true, false, true, false}));
        EXPECT_EQ(connected, (std::vector{true, false}));
    }

    TEST_F(GatewayClientTest, StoppingTheGatewayClearsTransportReadiness) {
        connect();
        frame(ready());
        client->stop();
        EXPECT_EQ(transport_ready, (std::vector{true, false}));
    }

    TEST_F(GatewayClientTest, EveryJoinedServerStaysSubscribedAtHomeAndAcrossReconnects) {
        connect();
        frame(ready());
        dir.select_server(handlers::ServerId{2});
        dir.select_server(handlers::ServerId{3});
        ASSERT_EQ(socket.sent.size(), 3u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":3,"server_ids":[2,3]})");
        dir.select_server(handlers::ServerId{2});
        dir.select_server(std::nullopt);
        EXPECT_EQ(socket.sent.size(), 5u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[2,3]})");
        frame(ready());
        EXPECT_EQ(socket.sent.size(), 5u) << "periodic ready does not resubscribe";

        socket.sent.clear();
        wakes.clear();
        socket.closed_by_server({.code = 1012, .http_status = std::nullopt});
        wakes.front()();
        tokens.front()(kToken);
        frame(ready());
        ASSERT_EQ(socket.sent.size(), 1u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[2,3]})");

        frame(handlers::ServerDeletedFrame{.server_id = handlers::ServerId{2}});
        dir.select_server(handlers::ServerId{3});
        EXPECT_EQ(socket.sent.size(), 3u);
        EXPECT_EQ(socket.sent.back(), R"({"type":"subscribe","space_channel_ids":[],"server_id":3,"server_ids":[3]})");
    }

    TEST_F(GatewayClientTest, UnselectedServerDocumentsCacheRolesAndReadsWithoutRestRequests) {
        connect();
        frame(ready());
        ASSERT_EQ(socket.sent.size(), 1u);
        auto background = server(3,
                                 "b",
                                 handlers::Role::Member,
                                 {channel(30, "Text", handlers::ChannelKind::Text)},
                                 {user(1, "me"), user(6, "f")});
        background.roles = std::vector<handlers::ServerRole>{
            {.id = handlers::RoleId{31}, .server_id = background.id, .name = "Players"}};
        background.members.front().role_ids = std::vector{handlers::RoleId{31}};
        const std::vector marks{
            handlers::ChannelRead{.channel_id = handlers::ChannelId{30}, .last_message_id = 8, .last_read_id = 4}};
        frame(handlers::ServerDocumentFrame{.server = background, .reads = marks});
        ASSERT_NE(dir.document(background.id), nullptr);
        EXPECT_EQ(dir.document(background.id)->roles, background.roles);
        EXPECT_EQ(dir.document(background.id)->members.front().role_ids, background.members.front().role_ids);
        EXPECT_EQ(dir.selection().server, std::nullopt);
        EXPECT_EQ(reads, (std::vector{std::pair{background.id, marks}}));
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(GatewayClientTest, MembershipSnapshotsReplaceTheWatchSetOnceAndKeepUnknownFocusSeparate) {
        connect();
        frame(ready());
        socket.sent.clear();
        frame(handlers::ServersFrame{.servers = {summary(2, "a"), summary(3, "b"), summary(4, "joined")}});
        ASSERT_EQ(socket.sent.size(), 1u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[2,3,4]})");
        client->subscribe(handlers::ServerId{99});
        ASSERT_EQ(socket.sent.size(), 2u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":99,"server_ids":[2,3,4]})");
        frame(handlers::ServerDeletedFrame{.server_id = handlers::ServerId{99}});
        ASSERT_EQ(socket.sent.size(), 3u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[2,3,4]})");
        dir.select_server(handlers::ServerId{4});
        socket.sent.clear();
        frame(handlers::ServersFrame{.servers = {summary(2, "a"), summary(3, "b")}});
        ASSERT_EQ(socket.sent.size(), 1u) << "losing the selected server sends only the final replacement";
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[2,3]})");
        EXPECT_EQ(dir.selection().server, std::nullopt);
        frame(handlers::ServersFrame{.servers = {summary(2, "a"), summary(3, "b")}});
        EXPECT_EQ(socket.sent.size(), 1u);
    }

    TEST_F(GatewayClientTest, ReadyKeepsUnknownFocusOutsideTheMembershipWatchSet) {
        client->subscribe(handlers::ServerId{99});
        connect();
        frame(ready());
        EXPECT_EQ(socket.sent,
                  std::vector<std::string>{
                      R"({"type":"subscribe","space_channel_ids":[],"server_id":99,"server_ids":[2,3]})"});
    }

    TEST_F(GatewayClientTest, AnUnknownFocusIsResolvedEvenWithoutJoinedServers) {
        client->subscribe(handlers::ServerId{99});
        connect();
        frame(handlers::ReadyFrame{.self = user(1, "me")});
        EXPECT_EQ(
            socket.sent,
            std::vector<std::string>{R"({"type":"subscribe","space_channel_ids":[],"server_id":99,"server_ids":[]})"});
        frame(handlers::ServerDeletedFrame{.server_id = handlers::ServerId{99}});
        ASSERT_EQ(socket.sent.size(), 2u);
        EXPECT_EQ(socket.sent.back(),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[]})");
    }

    TEST_F(GatewayClientTest, UsersAndPresenceFramesGoWhereTheyBelong) {
        connect();
        frame(ready());
        frame(handlers::UserFrame{.user = user(5, "e", 9, "Eve")});
        EXPECT_EQ(users.find(handlers::UserId{5})->display_name, driscord::api::Nullable<std::string>{"Eve"});
        EXPECT_EQ(selves.size(), 1u) << "not ours";
        frame(handlers::UserFrame{.user = user(1, "me", 3, "New me")});
        ASSERT_EQ(selves.size(), 2u);
        EXPECT_EQ(selves.back().display_name, driscord::api::Nullable<std::string>{"New me"});

        frame(handlers::PresenceFrame{.room = room(10, {})});
        EXPECT_TRUE(rooms.rooms().empty());
        frame(handlers::PresenceFrame{.room = room(11, {user(7, "g")})});
        EXPECT_NE(rooms.room(handlers::ChannelId{11}), nullptr);
        EXPECT_NE(users.find(handlers::UserId{7}), nullptr);
    }

    TEST_F(GatewayClientTest, OnlyAMissedEventResnapshotInvalidatesMessageHistory) {
        connect();
        frame(ready());
        frame(ready());
        EXPECT_EQ(message_resyncs, 0);
        auto missed = ready();
        missed.resync_messages = true;
        frame(missed);
        EXPECT_EQ(message_resyncs, 1);
    }

    TEST_F(GatewayClientTest, ARevokedSessionSignsOut) {
        connect();
        frame(ready());
        frame(handlers::SessionRevokedFrame{});
        EXPECT_EQ(signed_out, 1);
        EXPECT_FALSE(socket.is_open());
    }

    TEST_F(GatewayClientTest, AccountStatusIsSharedByAllServersAndReplacedOnResnapshot) {
        using S = handlers::UserStatus;
        connect();
        auto snapshot = ready();
        snapshot.user_presence =
            std::vector<handlers::UserPresence>{{.user_id = handlers::UserId{1}, .status = S::Invisible},
                                                {.user_id = handlers::UserId{5}, .status = S::Online}};
        frame(snapshot);
        EXPECT_EQ(connected, std::vector{true});
        EXPECT_EQ(users.status(handlers::UserId{1}), S::Invisible);
        dir.select_server(handlers::ServerId{2});
        frame(handlers::UserPresenceFrame{.user_id = handlers::UserId{5}, .status = S::Offline});
        dir.select_server(handlers::ServerId{3});
        EXPECT_EQ(users.status(handlers::UserId{5}), S::Offline);
        EXPECT_EQ(users.status(handlers::UserId{1}), S::Invisible);
        snapshot.user_presence =
            std::vector<handlers::UserPresence>{{.user_id = handlers::UserId{1}, .status = S::Online}};
        frame(snapshot);
        EXPECT_EQ(users.status(handlers::UserId{1}), S::Online);
        EXPECT_EQ(connected, std::vector{true});
        frame(ready());
        EXPECT_EQ(users.status(handlers::UserId{1}), S::Unknown) << "older servers omit user presence";
    }

    TEST_F(GatewayClientTest, TransportLossClearsStatusesUntilReconnectIsReady) {
        connect();
        auto snapshot = ready();
        snapshot.user_presence = std::vector<handlers::UserPresence>{
            {.user_id = handlers::UserId{5}, .status = handlers::UserStatus::Online}};
        frame(snapshot);
        EXPECT_EQ(users.activity(handlers::UserId{5}).voice_channel, handlers::ChannelId{10});
        auto stale = socket.attempts.back();
        socket.closed_by_server({.code = 1006, .http_status = std::nullopt});
        EXPECT_EQ(connected, (std::vector{true, false}));
        EXPECT_EQ(users.status(handlers::UserId{5}), handlers::UserStatus::Offline);
        EXPECT_EQ(users.activity(handlers::UserId{5}), directory::UserCache::Activity{});
        EXPECT_TRUE(rooms.rooms().empty());
        stale.on_message(api::write(snapshot));
        EXPECT_EQ(users.status(handlers::UserId{5}), handlers::UserStatus::Offline);
        wakes.back()();
        tokens.back()(kToken);
        EXPECT_EQ(connected, (std::vector{true, false}));
        frame(snapshot);
        EXPECT_EQ(connected, (std::vector{true, false, true}));
        EXPECT_EQ(users.status(handlers::UserId{5}), handlers::UserStatus::Online);
        EXPECT_NE(rooms.room(handlers::ChannelId{10}), nullptr);
        client->stop();
        EXPECT_EQ(connected, (std::vector{true, false, true, false}));
        EXPECT_EQ(users.status(handlers::UserId{5}), handlers::UserStatus::Offline);
    }

    TEST_F(GatewayClientTest, ARestartCloseKeepsStatusesAndRoomsAndReportsNoDisconnect) {
        connect();
        auto snapshot = ready();
        snapshot.user_presence = std::vector<handlers::UserPresence>{
            {.user_id = handlers::UserId{5}, .status = handlers::UserStatus::Online}};
        frame(snapshot);
        socket.closed_by_server({.code = 1012, .http_status = std::nullopt});
        EXPECT_EQ(client->phase(), Phase::Backoff);
        EXPECT_EQ(connected, (std::vector{true}));
        EXPECT_EQ(users.status(handlers::UserId{5}), handlers::UserStatus::Online);
        EXPECT_NE(rooms.room(handlers::ChannelId{10}), nullptr);
        wakes.back()();
        tokens.back()(kToken);
        frame(snapshot);
        EXPECT_EQ(connected, (std::vector{true}));
        EXPECT_EQ(users.status(handlers::UserId{5}), handlers::UserStatus::Online);
        EXPECT_NE(rooms.room(handlers::ChannelId{10}), nullptr);
    }

    TEST_F(GatewayClientTest, AFailedReconnectAfterARestartCloseClearsOnce) {
        connect();
        auto snapshot = ready();
        snapshot.user_presence = std::vector<handlers::UserPresence>{
            {.user_id = handlers::UserId{5}, .status = handlers::UserStatus::Online}};
        frame(snapshot);
        socket.closed_by_server({.code = 1012, .http_status = std::nullopt});
        wakes.back()();
        tokens.back()(kToken);
        socket.closed_by_server({.code = 1006, .http_status = std::nullopt});
        EXPECT_EQ(connected, (std::vector{true, false}));
        EXPECT_EQ(users.status(handlers::UserId{5}), handlers::UserStatus::Offline);
        EXPECT_TRUE(rooms.rooms().empty());
        wakes.back()();
        tokens.back()(kToken);
        socket.closed_by_server({.code = 1006, .http_status = std::nullopt});
        EXPECT_EQ(connected, (std::vector{true, false}));
    }

    TEST_F(GatewayClientTest, LegacyVoiceEvidenceIsClearedWhenItsGatewayDisconnects) {
        connect();
        frame(ready());
        EXPECT_EQ(users.status(handlers::UserId{5}), handlers::UserStatus::Unknown);
        EXPECT_NE(rooms.room(handlers::ChannelId{10}), nullptr);
        socket.closed_by_server({.code = 1006, .http_status = std::nullopt});
        EXPECT_TRUE(rooms.rooms().empty());
        EXPECT_EQ(users.activity(handlers::UserId{5}), directory::UserCache::Activity{});
    }

    TEST_F(GatewayClientTest, VoiceActivityFramesUpdateTheSameUserAcrossServers) {
        connect();
        frame(ready());
        auto stream = room(10, {user(5, "e")});
        stream.peers.front().publishing = {handlers::ConnectionId::Screen};
        stream.peers.front().watching = true;
        frame(handlers::PresenceFrame{.room = stream});
        EXPECT_TRUE(users.activity(handlers::UserId{5}).streaming);
        EXPECT_TRUE(users.activity(handlers::UserId{5}).watching);
        dir.select_server(handlers::ServerId{3});
        EXPECT_EQ(users.activity(handlers::UserId{5}).voice_channel, handlers::ChannelId{10});
        frame(handlers::PresenceFrame{.room = room(10, {})});
        EXPECT_EQ(users.activity(handlers::UserId{5}), directory::UserCache::Activity{});
    }

    TEST_F(GatewayClientTest, AnUnreadableFrameIsSkipped) {
        connect();
        socket.frame(R"({"type":"party","at":"once"})");
        socket.frame("not json");
        frame(ready());
        EXPECT_EQ(dir.servers().size(), 2u);
    }

    TEST_F(GatewayClientTest, ATokenAfterTheClientIsGoneDoesNothing) {
        client->start();
        client.reset();
        tokens.front()(kToken);
        EXPECT_TRUE(socket.opened.empty());
    }

    TEST_F(GatewayClientTest, StartAsksAFreshTokenAndOpensWithIt) {
        client->start();
        const auto started = take();
        EXPECT_EQ(started, std::vector<std::string>{"token fresh"});
        EXPECT_EQ(client->phase(), Phase::Waiting);
        client->start();
        EXPECT_TRUE(take().empty());
        auto tokenDone = tokens.at(tokens.size() - 1);
        tokenDone(kPolicyToken);
        const auto opened = take();
        ASSERT_EQ(opened.size(), 2u);
        EXPECT_EQ(socket.opened.back().second, kPolicyToken);
        EXPECT_EQ(client->phase(), Phase::Connecting);
    }

    TEST_F(GatewayClientTest, MissingReadyRetriesAndIgnoresTheOldSocket) {
        connect();
        const auto timeout = wakes.back();
        const auto old = socket.attempts.back();
        timeout();
        EXPECT_EQ(client->phase(), Phase::Backoff);
        EXPECT_FALSE(socket.is_open());
        const auto retry = wakes.back();
        retry();
        tokens.back()(kToken);
        old.on_message(api::write(ready()));
        EXPECT_EQ(client->phase(), Phase::Connecting);
        frame(ready());
        EXPECT_EQ(client->phase(), Phase::Ready);
        timeout();
        EXPECT_EQ(client->phase(), Phase::Ready);
    }

    TEST_F(GatewayClientTest, ReadyWithoutTokenExpiryCancelsTheConnectionDeadline) {
        connect("opaque-token");
        const auto timeout = wakes.back();
        frame(ready());
        timeout();
        EXPECT_EQ(client->phase(), Phase::Ready);
        EXPECT_TRUE(socket.is_open());
    }

    TEST_F(GatewayClientTest, ReadySubscribesTheShownServerAndSchedulesTheRenewal) {
        client->subscribe(handlers::ServerId{5});
        (void) take();
        client->start();
        (void) take();
        const auto request = tokens.size() - 1;
        auto tokenDone = tokens.at(request);
        tokenDone(kPolicyToken);
        (void) take();
        client->receive(
            api::write(handlers::ReadyFrame{.servers = {summary(5, "five"), summary(6, "six"), summary(7, "seven")}}));
        EXPECT_EQ(take(),
                  (std::vector<std::string>{
                      R"(send {"type":"subscribe","space_channel_ids":[],"server_id":5,"server_ids":[5,6,7]})",
                      "wake +1770000ms"}))
            << "30 s before the token expires";
        EXPECT_EQ(client->phase(), Phase::Ready);
        client->subscribe(handlers::ServerId{6});
        EXPECT_EQ(take(),
                  std::vector<std::string>{
                      R"(send {"type":"subscribe","space_channel_ids":[],"server_id":6,"server_ids":[5,6,7]})"});
        client->subscribe(std::nullopt);
        EXPECT_EQ(take(),
                  std::vector<std::string>{
                      R"(send {"type":"subscribe","space_channel_ids":[],"server_id":null,"server_ids":[5,6,7]})"});
        client->subscribe(std::nullopt);
        EXPECT_TRUE(take().empty());
    }

    TEST_F(GatewayClientTest, ASelectionWhileConnectingWaitsForReady) {
        client->start();
        (void) take();
        const auto request = tokens.size() - 1;
        auto tokenDone = tokens.at(request);
        tokenDone(kPolicyToken);
        (void) take();
        client->subscribe(handlers::ServerId{7});
        EXPECT_TRUE(take().empty());
        client->receive(
            api::write(handlers::ReadyFrame{.servers = {summary(5, "five"), summary(6, "six"), summary(7, "seven")}}));
        EXPECT_EQ(take().front(),
                  R"(send {"type":"subscribe","space_channel_ids":[],"server_id":7,"server_ids":[5,6,7]})");
        client->receive(
            api::write(handlers::ReadyFrame{.servers = {summary(5, "five"), summary(6, "six"), summary(7, "seven")}}));
        EXPECT_TRUE(take().empty()) << "periodic ready keeps the existing subscription";
    }

    TEST_F(GatewayClientTest, TheRenewalTimerSendsAFreshTokenAsAFrame) {
        client->start();
        (void) take();
        const auto request = tokens.size() - 1;
        auto tokenDone = tokens.at(request);
        tokenDone(kPolicyToken);
        (void) take();
        client->receive(
            api::write(handlers::ReadyFrame{.servers = {summary(5, "five"), summary(6, "six"), summary(7, "seven")}}));
        (void) take();
        const auto serial = wakes.size() - 1;
        auto wakeCallback = wakes.at(serial);
        wakeCallback();
        const auto asked = take();
        EXPECT_EQ(asked, std::vector<std::string>{"token fresh"});
        const auto next = jwt_expiring_at(10'000 + 3600);
        auto tokenDone2 = tokens.at(tokens.size() - 1);
        tokenDone2(next);
        const auto sent = take();
        EXPECT_EQ(
            sent,
            (std::vector<std::string>{R"(send {"type":"token","access_token":")" + next + R"("})", "wake +3570000ms"}));
        auto wake2Callback = wakes.at(serial);
        wake2Callback();
        EXPECT_TRUE(take().empty()) << "an old timer";
    }

    TEST_F(GatewayClientTest, ATokenRenewedElsewhereGoesOutOnceAndOnlyWhenNewer) {
        ready_connection();
        const auto next = jwt_expiring_at(10'000 + 3600);
        client->renewed(next);
        EXPECT_EQ(take().size(), 2u);
        client->renewed(next);
        EXPECT_TRUE(take().empty());
        client->renewed(kPolicyToken);
        EXPECT_TRUE(take().empty());
    }

    TEST_F(GatewayClientTest, NoTokenBacksOff) {
        client->start();
        (void) take();
        const auto request = tokens.size() - 1;
        auto tokenDone = tokens.at(request);
        tokenDone(std::nullopt);
        const auto effects = take();
        EXPECT_EQ(effects, std::vector<std::string>{"wake +1000ms"});
        EXPECT_EQ(client->phase(), Phase::Backoff);
        auto wakeCallback = wakes.at(wakes.size() - 1);
        wakeCallback();
        EXPECT_EQ(take(), std::vector<std::string>{"token fresh"});
    }

    TEST_F(GatewayClientTest, ClosesBackOffOneTwoFourEightFifteenAndReadyStartsOver) {
        const std::vector<std::string> expected{"wake +1000ms",
                                                "wake +2000ms",
                                                "wake +4000ms",
                                                "wake +8000ms",
                                                "wake +15000ms",
                                                "wake +15000ms"};
        client->start();
        (void) take();
        auto request = tokens.size() - 1;
        for (const auto& wake : expected) {
            auto tokenDone = tokens.at(request);
            tokenDone(kPolicyToken);
            (void) take();
            auto onClosed = socket.attempts.back().on_closed;
            onClosed({.code = 1006, .http_status = std::nullopt});
            const auto effects = take();
            EXPECT_EQ(effects, std::vector<std::string>{wake});
            auto wakeCallback = wakes.at(wakes.size() - 1);
            wakeCallback();
            (void) take();
            request = tokens.size() - 1;
        }
        auto tokenDone2 = tokens.at(request);
        tokenDone2(kPolicyToken);
        (void) take();
        client->receive(
            api::write(handlers::ReadyFrame{.servers = {summary(5, "five"), summary(6, "six"), summary(7, "seven")}}));
        (void) take();
        auto onClosed2 = socket.attempts.back().on_closed;
        onClosed2({.code = 1006, .http_status = std::nullopt});
        EXPECT_EQ(take(), std::vector<std::string>{"wake +1000ms"});
    }

    struct CloseCase {
        Closed closed;
        std::vector<std::string> then;
        Phase phase;
    };

    class GatewayCloses
        : public GatewayClientTest
        , public testing::WithParamInterface<CloseCase> {};

    TEST_P(GatewayCloses, WhatAClosingSocketLeadsTo) {
        ready_connection();
        auto onClosed = socket.attempts.back().on_closed;
        onClosed(GetParam().closed);
        EXPECT_EQ(take(), GetParam().then);
        EXPECT_EQ(client->phase(), GetParam().phase);
    }

    INSTANTIATE_TEST_SUITE_P(
        Table,
        GatewayCloses,
        testing::Values(CloseCase{{.code = 4003, .http_status = std::nullopt}, {"signed out"}, Phase::Ended},
                        CloseCase{{.code = 4001, .http_status = std::nullopt}, {"token renewed"}, Phase::Waiting},
                        CloseCase{{.code = std::nullopt, .http_status = 401}, {"token renewed"}, Phase::Waiting},
                        CloseCase{{.code = 1012, .http_status = std::nullopt}, {"wake +250ms"}, Phase::Backoff},
                        CloseCase{{.code = 1006, .http_status = std::nullopt}, {"wake +1000ms"}, Phase::Backoff},
                        CloseCase{{.code = 1000, .http_status = std::nullopt}, {"wake +1000ms"}, Phase::Backoff},
                        CloseCase{{.code = std::nullopt, .http_status = 503}, {"wake +1000ms"}, Phase::Backoff}));

    TEST_F(GatewayClientTest, ASecondExpiryBeforeReadyBacksOff) {
        ready_connection();
        auto onClosed = socket.attempts.back().on_closed;
        onClosed({.code = 4001, .http_status = std::nullopt});
        (void) take();
        const auto renew = tokens.size() - 1;
        auto tokenDone = tokens.at(renew);
        tokenDone(kPolicyToken);
        EXPECT_EQ(take(), (std::vector<std::string>{"wake +15000ms", "open"}));
        auto onClosed2 = socket.attempts.back().on_closed;
        onClosed2({.code = std::nullopt, .http_status = 401});
        EXPECT_EQ(take(), std::vector<std::string>{"wake +1000ms"});
    }

    TEST_F(GatewayClientTest, ARevokedFrameClosesAndSignsOut) {
        ready_connection();
        client->receive(api::write(handlers::SessionRevokedFrame{}));
        EXPECT_EQ(take(), (std::vector<std::string>{"close", "signed out"}));
        auto onClosed = socket.attempts.back().on_closed;
        onClosed({.code = 4003, .http_status = std::nullopt});
        EXPECT_TRUE(take().empty());
        client->start();
        EXPECT_TRUE(take().empty()) << "ended";
    }

    TEST_F(GatewayClientTest, StopClosesAndDropsWhatIsOnItsWay) {
        client->start();
        (void) take();
        const auto request = tokens.size() - 1;
        client->stop();
        EXPECT_TRUE(take().empty()) << "nothing open yet";
        auto tokenDone = tokens.at(request);
        tokenDone(kPolicyToken);
        EXPECT_TRUE(take().empty());
        ready_connection();
        client->stop();
        EXPECT_EQ(take(), std::vector<std::string>{"close"});
        EXPECT_EQ(client->phase(), Phase::Stopped);
        auto onClosed = socket.attempts.back().on_closed;
        onClosed({.code = 1000, .http_status = std::nullopt});
        EXPECT_TRUE(take().empty());
    }

    TEST_F(GatewayClientTest, ReadyBringsOurConversationsWhenTheServerSendsThem) {
        connect();
        frame(ready());
        EXPECT_TRUE(directs.empty()) << "an older server omits them";
        auto with = ready();
        with.dms = std::vector{
            handlers::DirectConversation{.user_id = handlers::UserId{7}, .last_message_id = 9, .last_read_id = 4}};
        frame(with);
        ASSERT_EQ(directs.size(), 1u);
        EXPECT_EQ(directs.back(), *with.dms);
        with.dms = std::vector<handlers::DirectConversation>{};
        frame(with);
        ASSERT_EQ(directs.size(), 2u) << "an empty list still replaces";
        EXPECT_TRUE(directs.back().empty());
    }

    TEST_F(GatewayClientTest, AServerDocumentBringsItsChannelMarksWhenSent) {
        connect();
        frame(ready());
        dir.select_server(handlers::ServerId{2});
        const auto document =
            server(2, "a", handlers::Role::Member, {channel(10, "text", handlers::ChannelKind::Text)});
        frame(handlers::ServerDocumentFrame{.server = document});
        EXPECT_TRUE(reads.empty()) << "an older server omits them";
        const std::vector marks{
            handlers::ChannelRead{.channel_id = handlers::ChannelId{10}, .last_message_id = 5, .last_read_id = 2}};
        frame(handlers::ServerDocumentFrame{.server = document, .reads = marks});
        ASSERT_EQ(reads.size(), 1u);
        EXPECT_EQ(reads.back().first, handlers::ServerId{2});
        EXPECT_EQ(reads.back().second, marks);
        EXPECT_EQ(dir.channels().size(), 1u) << "the document itself still goes to the directory";
    }

    TEST_F(GatewayClientTest, MessageFramesReachTheListener) {
        connect();
        frame(ready());
        const auto direct = test_support::direct_message(5, 7, 1, "hi");
        auto posted = test_support::channel_message(6, 7, "there");
        posted.attachments = {test_support::attachment(31, "a.png", 90)};
        frame(handlers::MessageFrame{.message = direct});
        frame(handlers::MessageFrame{.message = posted});
        frame(handlers::MessageDeletedFrame{.message_id = handlers::MessageId{5}});
        EXPECT_EQ(messages, (std::vector{direct, posted}));
        EXPECT_EQ(deleted_messages, std::vector{handlers::MessageId{5}});
        EXPECT_TRUE(directs.empty());
        EXPECT_TRUE(reads.empty());
    }

    TEST_F(GatewayClientTest, MessageFramesWithoutAListenerAreDropped) {
        client = std::make_unique<GatewayClient>(gateway::gateway_url("https://api.example/"),
                                                 socket,
                                                 dir,
                                                 users,
                                                 rooms,
                                                 ports(),
                                                 GatewayClient::Listener{});
        connect();
        auto with = ready();
        with.dms = std::vector{
            handlers::DirectConversation{.user_id = handlers::UserId{7}, .last_message_id = 9, .last_read_id = 4}};
        frame(with);
        dir.select_server(handlers::ServerId{2});
        frame(handlers::ServerDocumentFrame{
            .server = server(2, "a", handlers::Role::Member, {channel(10, "text", handlers::ChannelKind::Text)}),
            .reads = std::vector{handlers::ChannelRead{.channel_id = handlers::ChannelId{10},
                                                       .last_message_id = 5,
                                                       .last_read_id = 2}}});
        frame(handlers::MessageFrame{.message = test_support::direct_message(5, 7, 1, "hi")});
        frame(handlers::MessageDeletedFrame{.message_id = handlers::MessageId{5}});
        EXPECT_EQ(client->phase(), Phase::Ready);
        EXPECT_EQ(dir.channels().size(), 1u);
        EXPECT_TRUE(directs.empty());
        EXPECT_TRUE(reads.empty());
        EXPECT_TRUE(messages.empty());
        EXPECT_TRUE(deleted_messages.empty());
    }

} // namespace
