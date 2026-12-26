#pragma once

#include "api/gen/schemas.hpp"
#include "app/Notices.h"
#include "data/Directory.h"
#include "session/Session.h"
#include "support/auth_harness.h"
#include "support/fake_call_backend.h"
#include "support/fake_gateway_socket.h"

#include <QMap>
#include <QString>
#include <QTest>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace test_support {

    inline constexpr int kHarnessWaitMs = 30'000;

    inline handlers::ServerSummary summaryOf(const handlers::Server& server) {
        return {.id = server.id,
                .name = server.name,
                .role = server.role,
                .owner_id = server.owner_id,
                .authorization_mode = server.authorization_mode,
                .permissions = server.permissions,
                .avatar_url = {},
                .version = server.version,
                .tag = server.tag};
    }

    struct SessionHarness : AuthHarness {
        SessionHarness() {
            http.setHandler([this](const HttpRequest& request) {
                auto response = respond(request);
                response.delayMs = replyDelayMs;
                return response;
            });
            documents.insert(1,
                             server(1,
                                    "Home",
                                    handlers::Role::Owner,
                                    {channel(10, "a"), channel(11, "b")},
                                    {user(42, "alice", 1, "Neo"), user(7, "bob", 1, "Bob B")}));
            documents.insert(
                2,
                server(2, "Work", handlers::Role::Member, {channel(20, "w")}, {user(42, "alice", 1, "Neo")}));
        }

        bool login() {
            auth.login(QStringLiteral("alice"), QStringLiteral("pw"));
            return QTest::qWaitFor([this] { return auth.loggedIn(); }, kHarnessWaitMs);
        }

        void startSession() {
            session = std::make_unique<Session>(&auth,
                                                &api,
                                                &notices,
                                                &calls,
                                                http.baseUrl(),
                                                nullptr,
                                                &gateway,
                                                &activitySocket);
        }

        handlers::ReadyFrame readyFrame() const {
            handlers::ReadyFrame ready{.self = user(42, "alice", 1, "Neo"), .servers = {}, .presence = presence};
            ready.self.email = "alice@example.test";
            ready.self.visibility = visibility;
            ready.user_presence = userPresence;
            for (auto& status : *ready.user_presence) {
                if (status.user_id == handlers::UserId{42})
                    status.status = visibility == handlers::UserVisibility::Invisible ? handlers::UserStatus::Invisible
                                    : visibility == handlers::UserVisibility::DoNotDisturb
                                        ? handlers::UserStatus::Dnd
                                        : handlers::UserStatus::Online;
            }
            for (const auto& document : documents) ready.servers.push_back(summaryOf(document));
            return ready;
        }

        void sendReady() { gateway.frame(handlers::ServerFrame{readyFrame()}); }

        void sendDocument(std::int64_t id) {
            gateway.frame(handlers::ServerFrame{handlers::ServerDocumentFrame{.server = documents.value(id)}});
        }

        bool openServer(int serverId, qsizetype voiceChannels) {
            session->directory()->selectServer(serverId);
            sendDocument(serverId);
            return QTest::qWaitFor(
                [this, voiceChannels] { return session->directory()->voiceChannels().size() == voiceChannels; },
                kHarnessWaitMs);
        }

        bool ready() {
            if (!login())
                return false;
            startSession();
            if (!QTest::qWaitFor([this] { return gateway.isOpen(); }, kHarnessWaitMs))
                return false;
            sendReady();
            return openServer(1, 2);
        }

        Directory* directory() const { return session->directory(); }

        HttpResponse respond(const HttpRequest& request) {
            if (request.method == "GET" && request.path == "/users/me/blocks")
                return {.body = blocksBody};
            if (request.method == "POST" &&
                (request.path.endsWith("/messages/history") || request.path.endsWith("/messages/browse")))
                return {.body = R"({"messages":[],"has_more":false})"};
            if (request.method == "PUT" && request.path.endsWith("/read"))
                return {.status = 204};
            if (request.method == "GET" && request.path == "/servers")
                return {.body = QByteArray::fromStdString(driscord::api::write(readyFrame().servers))};
            const auto segments = request.path.split('?').front().split('/');
            if (segments.size() >= 3 && segments[1] == "servers") {
                const auto serverId = segments[2].toLongLong();
                const auto document = documents.value(serverId);
                if (segments.size() == 4 && segments[3] == "soundboard") {
                    if (request.method == "GET")
                        return {.body = "[]"};
                    if (request.method == "POST")
                        return {.status = 201, .body = R"({"id":3,"name":"clip","samples":480})"};
                }
                if (segments.size() == 5 && segments[3] == "soundboard" && request.method == "GET")
                    return {.body = QJsonDocument(QJsonObject{{"pcm", QString::fromLatin1(soundboardPCM.toBase64())}})
                                        .toJson()};
                if (request.method == "POST" && segments.size() == 6 && segments[3] == "channels" &&
                    segments[5] == "poke")
                    return pokeResponse.value_or(HttpResponse{.status = 204});
                if (segments.size() == 6 && segments[3] == "channels" && segments[5] == "activities") {
                    if (request.method == "GET")
                        return {.body = QByteArray::fromStdString(driscord::api::write(activityList))};
                    if (request.method == "POST")
                        return {.body = QByteArray::fromStdString(driscord::api::write(activityLaunch))};
                }
                if (request.method == "DELETE" && segments.size() == 7 && segments[3] == "channels" &&
                    segments[5] == "activities")
                    return {.status = 204};
                if (request.method == "GET" && segments.size() == 3 && documents.contains(serverId))
                    return {.body = QByteArray::fromStdString(driscord::api::write(document))};
                if (request.method == "DELETE" && segments.size() == 5 && segments[3] == "members" &&
                    documents.contains(serverId)) {
                    if (kickResponse)
                        return *kickResponse;
                    auto updated = document;
                    const handlers::UserId kicked{segments[4].toLongLong()};
                    std::erase_if(updated.members, [kicked](const auto& member) { return member.user.id == kicked; });
                    ++updated.version;
                    documents.insert(serverId, updated);
                    for (auto& members : channelMembers)
                        std::erase_if(members, [kicked](const auto& member) { return member.user.id == kicked; });
                    return HttpResponse{.status = 204};
                }
                if (request.method == "GET" && segments.size() == 6 && segments[3] == "channels" &&
                    segments[5] == "members") {
                    const auto channelId = segments[4].toLongLong();
                    return {.body = QByteArray::fromStdString(
                                driscord::api::write(channelMembers.value(channelId, document.members)))};
                }
                if (request.method == "GET" && segments.size() == 6 && segments[3] == "channels" &&
                    segments[5] == "overwrites")
                    return overwritesResponse.value_or(
                        HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(overwrites))});
                const bool roleWrite = request.path.contains("/roles") || request.path.contains("/overwrites") ||
                                       request.path.endsWith("/owner") ||
                                       request.path.endsWith("/permissions/activate");
                if (request.method != "GET" && roleWrite && documents.contains(serverId))
                    return roleResponse.value_or(
                        HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(document))});
            }
            if (request.path.endsWith("/livekit-token") || request.path.endsWith("/preview-token")) {
                livekitRequests.append(request);
                if (request.path.contains("/space/rooms/") && livekitResponse.status == 200) {
                    auto response = livekitResponse;
                    auto body = QJsonDocument::fromJson(response.body).object();
                    body.insert("channel_id", 1200 + request.path.split('/').at(7).toInt());
                    response.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
                    return response;
                }
                return livekitResponse;
            }
            if (request.path == "/auth/login")
                return loginResponse;
            if (request.path == "/auth/refresh")
                return refreshResponse;
            if (request.method == "GET" && request.path == "/users/42")
                return account;
            if (request.path == "/users/search")
                return {.body = usersBody};
            if (request.path == "/servers/1/members/8")
                return {.status = 409, .body = R"({"detail":"Already a member"})"};
            if (request.method == "PATCH" && request.path == "/servers/1/channels/11") {
                auto renamed = documents.value(1);
                renamed.channels[1].name = "renamed";
                renamed.version += 1;
                documents.insert(1, renamed);
                return {.body = QByteArray::fromStdString(driscord::api::write(renamed))};
            }
            if (request.method == "PATCH" && request.path == "/servers/1") {
                auto renamed = documents.value(1);
                renamed.name = QJsonDocument::fromJson(request.body).object().value("name").toString().toStdString();
                renamed.version += 1;
                documents.insert(1, renamed);
                return {.body = QByteArray::fromStdString(driscord::api::write(renamed))};
            }
            if (request.method == "PUT" && request.path == "/servers/1/avatar") {
                auto pictured = documents.value(1);
                pictured.avatar_url = std::string("/servers/1/avatar/abc");
                pictured.version += 1;
                documents.insert(1, pictured);
                return {.body = QByteArray::fromStdString(driscord::api::write(pictured))};
            }
            if (request.method == "GET" && request.path == "/servers/1/avatar/abc")
                return avatar;
            if (request.method == "PATCH" && request.path == "/users/me/appearance" && profilePatchResponse)
                return *profilePatchResponse;
            if (request.method == "PATCH" && request.path == "/users/me") {
                if (profilePatchResponse)
                    return *profilePatchResponse;
                const auto body = QJsonDocument::fromJson(request.body).object();
                if (body.contains("visibility"))
                    visibility = body.value("visibility").toString() == "invisible"
                                     ? handlers::UserVisibility::Invisible
                                 : body.value("visibility").toString() == "do_not_disturb"
                                     ? handlers::UserVisibility::DoNotDisturb
                                     : handlers::UserVisibility::Online;
                auto updated = user(42, "alice", ++profileVersion, "Al");
                updated.visibility = visibility;
                return {.body = QByteArray::fromStdString(driscord::api::write(updated))};
            }
            if (request.method == "GET" && request.path == "/users/42/avatar")
                return avatar;
            if (request.method == "PUT" && request.path == "/users/me/avatar")
                return {.body = QByteArray::fromStdString(driscord::api::write(user(42, "alice", 3, "Neo")))};
            if (request.method == "PUT" && request.path.startsWith("/users/me/avatar-animation/")) {
                auto animated = user(42, "alice", 4, "Neo");
                animated.avatar_animation =
                    handlers::AvatarAnimation{.url = "/users/42/avatar-animation/reel", .frames = 3, .fps = 5};
                return {.body = QByteArray::fromStdString(driscord::api::write(animated))};
            }
            if (request.path == "/servers")
                return {.body = QByteArray::fromStdString(
                            driscord::api::write(server(9, "New", handlers::Role::Owner, {}, {})))};
            return {};
        }

        QMap<std::int64_t, handlers::Server> documents;
        QMap<std::int64_t, std::vector<handlers::ServerMember>> channelMembers;
        handlers::ChannelOverwrites overwrites;
        std::optional<HttpResponse> roleResponse;
        std::optional<HttpResponse> kickResponse;
        std::optional<HttpResponse> pokeResponse;
        std::optional<HttpResponse> overwritesResponse;
        std::vector<handlers::PresenceRoom> presence;
        std::vector<handlers::UserPresence> userPresence{
            {.user_id = handlers::UserId{42}, .status = handlers::UserStatus::Online},
            {.user_id = handlers::UserId{7}, .status = handlers::UserStatus::Online},
        };
        handlers::UserVisibility visibility = handlers::UserVisibility::Online;
        std::optional<HttpResponse> profilePatchResponse;
        std::int64_t profileVersion = 1;
        QByteArray usersBody = "[]";
        QByteArray blocksBody = "[]";
        HttpResponse avatar{.status = 404};
        int replyDelayMs = 0;

        QList<HttpRequest> livekitRequests;
        QByteArray soundboardPCM = QByteArray::fromHex("e803e803e803e803");
        HttpResponse livekitResponse{.body = "{\"url\":\"wss://livekit.test\",\"token\":\"livekit.jwt\"}"};
        HttpResponse loginResponse = tokenResponse();
        HttpResponse refreshResponse{.status = 401};
        Notices notices;
        FakeCallBackend calls;
        FakeGatewaySocket gateway;
        FakeGatewaySocket activitySocket;
        handlers::ActivityList activityList{
            .apps = {{.app_id = "board",
                      .name = "Board game",
                      .url = "https://apps.example.test/board/index.html",
                      .origin = "https://apps.example.test",
                      .sdk_version = 1}},
            .activity = std::nullopt,
        };
        handlers::ActivityLaunch activityLaunch{
            .activity_id = "activity-one",
            .app_id = "board",
            .app_name = "Board game",
            .url = "https://apps.example.test/board/index.html",
            .origin = "https://apps.example.test",
            .sdk_version = 1,
        };
        std::unique_ptr<Session> session;
    };

} // namespace test_support
