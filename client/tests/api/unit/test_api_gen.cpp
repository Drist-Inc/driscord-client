#include "api/gen/operations.hpp"
#include "api/gen/schemas.hpp"
#include "api/query.hpp"
#include "api/response.hpp"
#include "fake_api.hpp"
#include "test_types.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace {

    using namespace driscord::api;
    using namespace handlers;

    Reply ok(std::string body, int status = 200) { return {.status = status, .body = std::move(body)}; }

    constexpr std::string_view kUser =
        R"({"id":7,"username":"neo","display_name":null,"avatar_url":"/users/7/avatar?v=ab","version":2})";

    User neo() {
        return {.id = handlers::UserId{7},
                .username = handlers::Username{"neo"},
                .display_name = std::nullopt,
                .avatar_url = "/users/7/avatar?v=ab",
                .email = std::nullopt,
                .version = 2};
    }

    TEST(ApiGen, WebSocketTargetAndQueryAreGeneratedFromTheContract) { EXPECT_EQ(gateway_get(), "/gateway"); }

    TEST(ApiGen, DiagnosticsLinkRetriesAndReportDecodeFailureOnce) {
        test_support::FakeApi client;
        std::vector<Diagnostic> events;
        client.observe([&](const Diagnostic& event) { events.push_back(event); });
        const ServersList op{};
        RestApi(client).servers_list(op, [](auto answer) { EXPECT_FALSE(answer); });
        const auto trace = client.options(op)->trace;
        ASSERT_TRUE(trace);
        trace->begin_attempt();
        trace->end_attempt(401, "untrusted-header");
        trace->begin_attempt();
        trace->end_attempt(200, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
        client.reply(encode(op), ok("<html>"));
        ASSERT_EQ(events.size(), 3u);
        EXPECT_EQ(events[0].operation_id, "servers_list");
        EXPECT_EQ(events[0].fault, Fault::Unauthorized);
        EXPECT_TRUE(events[0].request_id.empty());
        EXPECT_EQ(events[1].request_id, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
        EXPECT_EQ(events[0].trace_id, events[1].trace_id);
        EXPECT_EQ(events[0].trace_id.size(), 32u);
        EXPECT_EQ(events[0].span_id.size(), 16u);
        EXPECT_NE(events[0].span_id, events[1].span_id);
        EXPECT_FALSE(events[1].fault);
        EXPECT_EQ(events[2].trace_id, events[1].trace_id);
        EXPECT_TRUE(events[2].span_id.empty());
        EXPECT_EQ(events[2].attempts, 2);
        EXPECT_EQ(events[2].fault, Fault::NotJson);
        EXPECT_GE(events[2].duration, events[1].duration);

        RestApi(client).servers_list(op, [](auto answer) { EXPECT_FALSE(answer); });
        client.reply(encode(op), {.failure = Failure{.fault = Fault::Refused}});
        ASSERT_EQ(events.size(), 4u);
        EXPECT_NE(events[3].trace_id, events[2].trace_id);
        EXPECT_EQ(events[3].attempts, 0);
        EXPECT_FALSE(events[3].status);
        client.observe({});
        EXPECT_FALSE(client.trace("servers_list"));
    }

    TEST(ApiGen, BooleanQueryScalarsRoundTripAndRejectMalformedValues) {
        EXPECT_EQ(query_scalar<bool>("true"), std::optional(true));
        EXPECT_EQ(query_scalar<bool>("false"), std::optional(false));
        EXPECT_FALSE(query_scalar<bool>("1"));
        EXPECT_FALSE(query_scalar<bool>("TRUE"));
        EXPECT_FALSE(query_scalar<bool>("yes"));

        for (const bool value : {true, false}) {
            std::string target = "/activities";
            append_query(target, "client_beta", value);
            EXPECT_EQ(query_value<bool>(target, "client_beta"), std::optional(value));
        }
        EXPECT_FALSE(query_value<bool>("/activities?client_beta=1", "client_beta"));
    }

    TEST(ApiGen, ActivityListClientBuildQueryRoundTrips) {
        const ListActivities operation{.server_id = ServerId{7},
                                       .channel_id = ChannelId{9},
                                       .client_version = "1.2.3",
                                       .client_beta = true};
        const auto request = encode(operation);
        EXPECT_EQ(request.path, "/servers/7/channels/9/activities?client_version=1.2.3&client_beta=true");
        EXPECT_EQ(decode_list_activities(request), std::optional(operation));

        auto malformed = request;
        malformed.path = "/servers/7/channels/9/activities?client_version=1.2.3&client_beta=1";
        EXPECT_FALSE(decode_list_activities(malformed));

        const auto stable = encode(ListActivities{.server_id = ServerId{7},
                                                  .channel_id = ChannelId{9},
                                                  .client_version = "1.2.3",
                                                  .client_beta = false});
        EXPECT_EQ(stable.path, "/servers/7/channels/9/activities?client_version=1.2.3&client_beta=false");
        EXPECT_EQ(decode_list_activities(stable)->client_beta, std::optional(false));
    }

    std::string server_json() {
        return std::string(
                   R"({"id":1,"name":"Zion","description":null,"role":"owner","created_at":"2026-10-05T12:00:00Z",)") +
               R"("avatar_url":null,"channels":[{"id":2,"name":"General","kind":"voice","position":0},)" +
               R"({"id":3,"name":"notes","kind":"text","position":1}],)" + R"("members":[{"user":)" +
               std::string(kUser) + R"(,"role":"member","joined_at":"2026-10-05T12:00:00Z"}],"version":3})";
    }

    TEST(ApiGen, AServerWithItsMembersAndChannelsRoundTrips) {
        const auto server = read<Server>(ok(server_json()));
        ASSERT_TRUE(server) << to_string(server.error().fault);
        EXPECT_EQ(server->name, "Zion");
        EXPECT_FALSE(server->description.has_value());
        EXPECT_EQ(server->role, Role::Owner);
        ASSERT_EQ(server->channels.size(), 2u);
        EXPECT_EQ(server->channels[1].kind, ChannelKind::Text);
        ASSERT_EQ(server->members.size(), 1u);
        EXPECT_EQ(server->members[0].user, neo());
        EXPECT_EQ(server->members[0].role, Role::Member);

        const auto again = parse<Server>(write(*server));
        ASSERT_TRUE(again) << again.error();
        EXPECT_EQ(*again, *server);
    }

    TEST(ApiGen, ChannelAudioLimitsAndRoundTripsPreserve384KbpsAndLegacyValues) {
        EXPECT_EQ(limits::kChannelMediaVoiceBitrate.minimum, 8);
        EXPECT_EQ(limits::kChannelMediaVoiceBitrate.maximum, 384);
        EXPECT_EQ(limits::kChannelMediaStreamAudioBitrate.minimum, 32);
        EXPECT_EQ(limits::kChannelMediaStreamAudioBitrate.maximum, 384);
        for (const auto media : {ChannelMedia{.voice_bitrate = 8, .stream_audio_bitrate = 32},
                                 ChannelMedia{.voice_bitrate = 64, .stream_audio_bitrate = 128},
                                 ChannelMedia{.voice_bitrate = 384, .stream_audio_bitrate = 384},
                                 ChannelMedia{.voice_bitrate = 91, .stream_audio_bitrate = 173},
                                 ChannelMedia{.voice_bitrate = 129, .stream_audio_bitrate = 257}}) {
            const Channel channel{.id = ChannelId{2},
                                  .name = "Voice",
                                  .kind = ChannelKind::Voice,
                                  .position = 0,
                                  .media = media};
            const auto decoded = parse<Channel>(write(channel));
            ASSERT_TRUE(decoded) << decoded.error();
            ASSERT_TRUE(decoded->media);
            EXPECT_EQ(*decoded->media, media);
            const ServersChannelsPatch operation{.server_id = ServerId{1},
                                                 .channel_id = channel.id,
                                                 .body = {.media = media}};
            const auto request = encode(operation);
            const auto patch = parse<decltype(operation.body)>(request.body);
            ASSERT_TRUE(patch) << patch.error();
            ASSERT_TRUE(patch->media);
            EXPECT_EQ(*patch->media, media);
        }
        EXPECT_FALSE(parse<ChannelMedia>(R"({"voice_bitrate":"384","stream_audio_bitrate":384})"));
        EXPECT_FALSE(parse<ChannelMedia>(R"({"voice_bitrate":384})"));
    }

    TEST(ApiGen, ANullableFieldIsWrittenAsNullAndAnUnsetOptionalIsLeftOut) {
        EXPECT_EQ(write(neo()), kUser);

        auto own = neo();
        own.email = "neo@example.com";
        EXPECT_EQ(parse<User>(write(own)).value().email, "neo@example.com");

        EXPECT_EQ(write(UserUpdate{}), "{}");
        EXPECT_EQ(write(UserUpdate{.display_name = Nullable<std::string>{}}), R"({"display_name":null})");
        EXPECT_EQ(write(UserUpdate{.display_name = Nullable<std::string>{"Neo"}}), R"({"display_name":"Neo"})");
        EXPECT_EQ(parse<ServerUpdate>(R"({"description":null})").value().description,
                  std::optional(Nullable<std::string>{}));
        EXPECT_EQ(parse<ServerUpdate>(R"({})").value().description, std::nullopt);
    }

    TEST(ApiGen, APresenceRoomRoundTrips) {
        const PresenceRoom room{.channel_id = handlers::ChannelId{2},
                                .elapsed_ms = 1500,
                                .peers = {{.id = handlers::PeerId{"p1"},
                                           .user = neo(),
                                           .voice = VoiceMode::Muted,
                                           .publishing = {ConnectionId::Screen, ConnectionId::Camera}}}};
        const auto json = write(room);
        EXPECT_NE(json.find(R"("voice":"muted")"), std::string::npos);
        EXPECT_NE(json.find(R"("publishing":["screen","camera"])"), std::string::npos);
        EXPECT_EQ(parse<PresenceRoom>(json).value(), room);
    }

    TEST(ApiGen, RepliesAreReadStrictly) {
        EXPECT_FALSE(parse<User>(R"({"id":7,"username":"neo","display_name":null,"version":2})"))
            << "a required nullable field missing";
        EXPECT_FALSE(parse<User>(R"({"id":7,"username":null,"display_name":null,"avatar_url":null,"version":2})"))
            << "null in a non-nullable field";
        EXPECT_FALSE(parse<User>(R"({"id":"7","username":"neo","display_name":null,"avatar_url":null,"version":2})"))
            << "a field of the wrong type";
        EXPECT_EQ(
            parse<User>(R"({"id":7,"username":"neo","display_name":null,"avatar_url":null,"version":2,"email":null})")
                .value()
                .email,
            std::nullopt)
            << "null in a field not required reads as missing";
        EXPECT_EQ(read<Server>(ok(R"({"id":1})")).error().fault, Fault::Malformed);
        EXPECT_EQ(read<Server>(ok("<html>portal</html>")).error().fault, Fault::NotJson);
        EXPECT_EQ(read<Server>(ok("{}", 404)).error().fault, Fault::NotFound);
    }

    TEST(ApiGen, AnUnknownFieldIsIgnored) {
        const auto user = parse<User>(
            R"({"id":7,"username":"neo","display_name":null,"avatar_url":"/users/7/avatar?v=ab","version":2,"badge":"gold"})");
        ASSERT_TRUE(user) << user.error();
        EXPECT_EQ(*user, neo());
    }

    TEST(ApiGen, AnUnknownEnumValueReadsAsUnknownAndIsLogged) {
        testing::internal::CaptureStdout();
        const auto channel = parse<Channel>(R"({"id":2,"name":"stage","kind":"stage","position":0})");
        const auto logged = testing::internal::GetCapturedStdout();
        ASSERT_TRUE(channel) << channel.error();
        EXPECT_EQ(channel->kind, ChannelKind::Unknown);
        EXPECT_NE(logged.find("unknown ChannelKind 'stage'"), std::string::npos) << logged;

        EXPECT_EQ(from_string<VoiceMode>("deafened"), VoiceMode::Deafened);
        EXPECT_EQ(from_string<VoiceMode>("loud"), std::nullopt);
        EXPECT_EQ(to_string(Role::Member), "member");
        EXPECT_EQ(to_string(Role::Unknown), "unknown");
    }

    TEST(ApiGen, UnknownIsNeverWritten) {
        testing::internal::CaptureStderr();
        const auto json = write(ChannelCreate{.name = "a", .kind = ChannelKind::Unknown, .position = std::nullopt});
        const auto logged = testing::internal::GetCapturedStderr();
        EXPECT_EQ(json, R"({"name":"a","kind":"text"})");
        EXPECT_NE(logged.find("cannot write ChannelKind"), std::string::npos) << logged;
    }

    TEST(ApiGen, FramesGoByTheirType) {
        const auto subscribe = parse<ClientFrame>(R"({"type":"subscribe","space_channel_ids":[],"server_id":4})");
        ASSERT_TRUE(subscribe) << subscribe.error();
        const auto* frame = std::get_if<SubscribeFrame>(&*subscribe);
        ASSERT_NE(frame, nullptr);
        ASSERT_TRUE(frame->space_channel_ids);
        EXPECT_TRUE(frame->space_channel_ids->empty());
        EXPECT_EQ(frame->server_id, Nullable<handlers::ServerId>{handlers::ServerId{4}});

        EXPECT_EQ(write(ClientFrame{
                      SubscribeFrame{.space_channel_ids = std::vector<ChannelId>{}, .server_id = std::nullopt}}),
                  R"({"type":"subscribe","space_channel_ids":[],"server_id":null})");
        EXPECT_EQ(write(ServerFrame{SessionRevokedFrame{}}), R"({"type":"session_revoked"})");
        EXPECT_EQ(write(ServerFrame{ServerDeletedFrame{.server_id = handlers::ServerId{9}}}),
                  R"({"type":"server_deleted","server_id":9})");

        const auto ready = parse<ServerFrame>(std::string(R"({"type":"ready","self":)") + std::string(kUser) +
                                              R"(,"servers":[],"presence":[]})");
        ASSERT_TRUE(ready) << ready.error();
        const auto* readied = std::get_if<ReadyFrame>(&*ready);
        ASSERT_NE(readied, nullptr);
        EXPECT_EQ(readied->self, neo());

        EXPECT_FALSE(parse<ClientFrame>(R"({"type":"ready"})"));
        EXPECT_FALSE(parse<ClientFrame>(R"({"server_id":4})"));
        EXPECT_FALSE(parse<ClientFrame>(R"({"type":"subscribe","space_channel_ids":"invalid","server_id":4})"));
    }

    TEST(ApiGen, SpaceWatchesAreOptionalForOrdinaryGatewaySubscriptions) {
        const auto subscribe = parse<ClientFrame>(R"({"type":"subscribe","server_id":4})");
        ASSERT_TRUE(subscribe) << subscribe.error();
        const auto* frame = std::get_if<SubscribeFrame>(&*subscribe);
        ASSERT_NE(frame, nullptr);
        EXPECT_FALSE(frame->space_channel_ids);
        EXPECT_EQ(frame->server_id, Nullable<ServerId>{ServerId{4}});
        EXPECT_EQ(write(*subscribe), R"({"type":"subscribe","server_id":4})");

        const auto null_watches = parse<ClientFrame>(R"({"type":"subscribe","space_channel_ids":null,"server_id":4})");
        ASSERT_TRUE(null_watches) << null_watches.error();
        EXPECT_EQ(*null_watches, *subscribe);
    }

    TEST(ApiGen, AccountVisibilityAndPresenceRoundTripWithoutChangingVoicePresence) {
        EXPECT_EQ(write(UserUpdate{.visibility = UserVisibility::Invisible}), R"({"visibility":"invisible"})");
        const auto parsed = parse<ServerFrame>(R"({"type":"user_presence","user_id":7,"status":"offline"})");
        ASSERT_TRUE(parsed) << parsed.error();
        const auto* presence = std::get_if<UserPresenceFrame>(&*parsed);
        ASSERT_NE(presence, nullptr);
        EXPECT_EQ(presence->user_id, UserId{7});
        EXPECT_EQ(presence->status, UserStatus::Offline);
        EXPECT_EQ(write(*parsed), R"({"type":"user_presence","user_id":7,"status":"offline"})");
        auto own = neo();
        own.visibility = UserVisibility::Invisible;
        const ReadyFrame snapshot{
            .self = own,
            .user_presence = std::vector<UserPresence>{{.user_id = UserId{7}, .status = UserStatus::Invisible}}};
        const auto decoded = parse<ReadyFrame>(write(snapshot));
        ASSERT_TRUE(decoded) << decoded.error();
        EXPECT_EQ(*decoded, snapshot);
    }

    TEST(ApiGen, ObjectAlternativesAreStrictAndTriedInOrder) {
        const auto number = parse<ObjectChoice>(R"({"value":{"number":7}})");
        ASSERT_TRUE(number) << number.error();
        EXPECT_EQ(number->value.index(), 0u);
        EXPECT_EQ(write(*number), R"({"value":{"number":7}})");
        const auto text = parse<ObjectChoice>(R"({"value":{"text":"seven"}})");
        ASSERT_TRUE(text) << text.error();
        EXPECT_EQ(text->value.index(), 1u);
        EXPECT_EQ(write(*text), R"({"value":{"text":"seven"}})");
        const auto both = parse<ObjectChoice>(R"({"value":{"number":7,"text":"seven"}})");
        ASSERT_TRUE(both) << both.error();
        EXPECT_EQ(both->value.index(), 0u);
        EXPECT_FALSE(parse<ObjectChoice>(R"({"value":{"number":"7"}})"));
        EXPECT_FALSE(parse<ObjectChoice>(R"({"value":{}})"));
        EXPECT_FALSE(parse<ObjectChoice>(R"({"value":null})"));
    }

    TEST(ApiGen, NamedAlternativesIncludeNumbersArraysAndEnums) {
        static_assert(std::is_same_v<std::variant_alternative_t<2, DataChoice>, std::vector<ObjectChoice>>);
        const auto integer = parse<DataChoice>("7");
        ASSERT_TRUE(integer) << integer.error();
        EXPECT_EQ(integer->index(), 0u);
        const auto number = parse<DataChoice>("7.5");
        ASSERT_TRUE(number) << number.error();
        EXPECT_EQ(number->index(), 1u);
        EXPECT_EQ(write(*number), "7.5");
        const auto array = parse<DataChoice>(R"([{"value":{"number":7}}])");
        ASSERT_TRUE(array) << array.error();
        EXPECT_EQ(array->index(), 2u);
        EXPECT_EQ(write(*array), R"([{"value":{"number":7}}])");
        const auto literal = parse<DataChoice>(R"("fixed")");
        ASSERT_TRUE(literal) << literal.error();
        EXPECT_EQ(literal->index(), 3u);
        EXPECT_EQ(write(*literal), R"("fixed")");
        EXPECT_FALSE(parse<DataChoice>("true"));
    }

    TEST(ApiGen, OperationsEncodeMethodPathAuthAndBody) {
        EXPECT_EQ(encode(handlers::AuthLogin{.body = {.username = handlers::Username{"neo"}, .password = "pw"}}),
                  (Request{.method = Method::Post,
                           .path = "/auth/login",
                           .body = R"({"username":"neo","password":"pw"})",
                           .auth = Auth::Anonymous}));
        EXPECT_EQ(encode(handlers::ServersGet{.server_id = handlers::ServerId{12}}),
                  (Request{.method = Method::Get,
                           .path = "/servers/12",
                           .body = {},
                           .auth = Auth::Bearer,
                           .retry_safe = true}));
        EXPECT_EQ(encode(handlers::ServersChannelsPatch{.server_id = handlers::ServerId{1},
                                                        .channel_id = handlers::ChannelId{2},
                                                        .body = {.name = "Lobby", .position = std::nullopt}}),
                  (Request{.method = Method::Patch,
                           .path = "/servers/1/channels/2",
                           .body = R"({"name":"Lobby"})",
                           .auth = Auth::Bearer}));
        EXPECT_EQ(
            encode(handlers::ServersInvitesDelete{.server_id = handlers::ServerId{1}, .code = std::string("a/b c")})
                .path,
            "/servers/1/invites/a%2Fb%20c");
        EXPECT_EQ(encode(handlers::UsersAvatarGet{.user_id = handlers::UserId{7}}).auth, Auth::Anonymous);
        EXPECT_EQ(encode(handlers::UsersMeAvatarPut{.file = {}}).method, Method::Put);
        EXPECT_EQ(
            encode(handlers::LivekitToken{.server_id = handlers::ServerId{1}, .channel_id = handlers::ChannelId{2}})
                .path,
            "/servers/1/channels/2/livekit-token");
        EXPECT_EQ(kGatewayPath, "/gateway");

        static_assert(std::is_same_v<ServersCreate::Reply, Server>);
        static_assert(std::is_same_v<ServersList::Reply, std::vector<ServerSummary>>);
        static_assert(std::is_same_v<ServersDelete::Reply, NoContent>);
        static_assert(std::is_same_v<UsersAvatarGet::Reply, Binary>);
        EXPECT_TRUE(read<ServersDelete::Reply>(ok("", 204)));
        EXPECT_EQ(encode(handlers::ServersList{}).method, Method::Get);
        EXPECT_EQ(encode(handlers::ServersList{}).path, "/servers");
        EXPECT_EQ(encode(handlers::ServersInvitesList{.server_id = handlers::ServerId{1}}).method, Method::Get);
        EXPECT_EQ(success<ServersDelete>({}).status, 204);
        const auto upload = encode(
            handlers::UsersMeAvatarPut{.file = {.name = "avatar.png", .bytes = "png", .mime_type = "image/png"}});
        ASSERT_TRUE(upload.file);
        EXPECT_EQ(upload.file->field_name, "file");
        EXPECT_EQ(upload.file->bytes, "png");
    }

    TEST(ApiGen, LimitsAndDefaultsComeFromTheSchemas) {
        static_assert(limits::kUsername.max_length == 32 && limits::kUsername.strip);
        static_assert(limits::kNewPassword.min_length == 6 && limits::kNewPassword.max_utf8_bytes == 72);
        static_assert(limits::kInviteCode.pattern == "^[A-Za-z0-9]{8}$");
        static_assert(limits::kUserFilterIds.max_items == 100);
        static_assert(limits::kMessageContent.max_length == 4000 && limits::kMessageContent.max_utf8_bytes == 16000);
        static_assert(limits::kMessageCreateAttachmentIds.max_items == 10);
        static_assert(limits::kChannelCreatePosition.maximum == 1000000);
        static_assert(limits::kServerCreateDescription.strip && limits::kServerCreateDescription.min_length == 0);
        static_assert(defaults::kChannelCreateKind == ChannelKind::Voice);
        static_assert(defaults::kUserFilterLimit == 50);
    }

    TEST(ApiGen, OperationsRoundTripAndRejectBadRequests) {
        const ServersChannelsPatch patch{.server_id = ServerId{1},
                                         .channel_id = ChannelId{2},
                                         .body = {.name = "Lobby"}};
        EXPECT_EQ(decode_servers_channels_patch(encode(patch)), patch);
        const ServersInvitesDelete escaped{.server_id = ServerId{1}, .code = "a/b c"};
        EXPECT_EQ(decode_servers_invites_delete(encode(escaped)), escaped);
        const UsersMeAvatarPut upload{
            .file = {.name = "avatar.png", .bytes = std::string("a\0b", 3), .mime_type = "image/png"}};
        EXPECT_EQ(decode_users_me_avatar_put(encode(upload)), upload);
        EXPECT_EQ(decode_servers_list(encode(ServersList{})), ServersList{});
        EXPECT_FALSE(decode_users_get({.method = Method::Get, .path = "/users/not-an-id", .body = {}}));
        EXPECT_FALSE(decode_users_get({.method = Method::Get, .path = "/users/0", .body = {}}));
        EXPECT_FALSE(decode_users_get({.method = Method::Get, .path = "/users/9223372036854775808", .body = {}}));
        EXPECT_FALSE(decode_users_get({.method = Method::Get, .path = "/users/7/extra", .body = {}}));
        EXPECT_FALSE(
            decode_servers_channels_patch({.method = Method::Patch, .path = "/servers/1/channels/2", .body = "bad"}));
        EXPECT_FALSE(decode_users_me_avatar_put({.method = Method::Put, .path = "/users/me/avatar", .body = {}}));
        EXPECT_EQ(read<Binary>(success<UsersAvatarGet>({.bytes = "png"}))->bytes, "png");
    }

    TEST(ApiGen, RetrySafetyComesFromTheContract) {
        static_assert(ServersGet::kRetrySafe && UsersMeAvatarPut::kRetrySafe && ServersDelete::kRetrySafe);
        static_assert(ServersSearch::kRetrySafe);
        static_assert(!AuthRefresh::kRetrySafe && !ServersCreate::kRetrySafe && !UsersMePatch::kRetrySafe);
        EXPECT_TRUE(encode(ServersSearch{}).retry_safe);
        EXPECT_FALSE(encode(AuthRefresh{}).retry_safe);
    }

    TEST(ApiGen, ServiceClientAndFakeKeepOperationTypesAndSuccessStatuses) {
        test_support::FakeApi wire;
        RestApi rest(wire);
        const ServersCreate create{.body = {.name = "Zion"}};
        std::optional<driscord::api::Answer<ServersCreate>> created;
        rest.servers_create(create, [&](auto reply) { created = std::move(reply); });
        EXPECT_EQ(wire.asked<ServersCreate>(), std::vector{create});
        const auto server = parse<Server>(server_json()).value();
        wire.answer(create, server);
        ASSERT_TRUE(created && *created);
        EXPECT_EQ(**created, server);
        EXPECT_EQ(success<ServersCreate>(server).status, ServersCreate::kSuccessStatus);
        const ServersDelete erase{.server_id = ServerId{1}};
        std::optional<driscord::api::Answer<ServersDelete>> erased;
        rest.servers_delete(erase, [&](auto reply) { erased = std::move(reply); });
        wire.answer(erase, NoContent{});
        ASSERT_TRUE(erased && *erased);
        EXPECT_EQ((*erased)->status, ServersDelete::kSuccessStatus);
        EXPECT_FALSE((*erased)->retry_after.has_value());
        EXPECT_TRUE(wire.asked<ServersDelete>().empty());
        const AuthPasswordResetEmailRequest reset{.body = {.email = "user@example.com"}};
        std::optional<driscord::api::Answer<AuthPasswordResetEmailRequest>> reset_reply;
        rest.auth_password_reset_email_request(reset, [&](auto reply) { reset_reply = std::move(reply); });
        wire.answer(reset, NoContent{.status = 202, .retry_after = 60});
        ASSERT_TRUE(reset_reply && *reset_reply);
        EXPECT_EQ((*reset_reply)->status, 202);
        EXPECT_EQ((*reset_reply)->retry_after, std::optional(60));
        rest.servers_delete(erase, [&](auto reply) { erased = std::move(reply); });
        wire.fail(erase, 403);
        ASSERT_TRUE(erased && !*erased);
        EXPECT_EQ(erased->error().fault, Fault::Forbidden);
        rest.auth_password_reset_email_request(reset, [&](auto reply) { reset_reply = std::move(reply); });
        wire.fail(reset, 429, 30);
        ASSERT_TRUE(reset_reply && !*reset_reply);
        EXPECT_EQ(reset_reply->error().status, 429);
        EXPECT_EQ(reset_reply->error().retry_after, std::optional(30));
    }

    TEST(ApiGen, TypedCallsLogUnreadableRepliesWithoutCredentials) {
        test_support::FakeApi wire;
        const UsersGet op{.user_id = UserId{7}};
        for (const auto& body : {"<html>portal</html>", "{}", ""}) {
            std::optional<driscord::api::Answer<UsersGet>> answer;
            RestApi{wire}.users_get(op,
                                    [&](auto value) { answer = std::move(value); },
                                    {.bearer_token = "secret-token"});
            testing::internal::CaptureStdout();
            wire.reply(encode(op), {.status = 200, .body = body});
            const auto log = testing::internal::GetCapturedStdout();
            ASSERT_TRUE(answer && !*answer);
            EXPECT_NE(log.find("unreadable reply for /users/{user_id}"), std::string::npos);
            EXPECT_EQ(log.find("secret-token"), std::string::npos);
        }
    }

} // namespace
