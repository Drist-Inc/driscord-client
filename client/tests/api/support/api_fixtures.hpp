#pragma once

#include "api/gen/schemas.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace test_support {

    inline std::string base64url(std::string_view bytes, bool padded = false) {
        constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string out;
        std::size_t i = 0;
        for (; i + 2 < bytes.size(); i += 3) {
            const unsigned v = (static_cast<unsigned char>(bytes[i]) << 16) |
                               (static_cast<unsigned char>(bytes[i + 1]) << 8) |
                               static_cast<unsigned char>(bytes[i + 2]);
            out += alphabet[(v >> 18) & 63];
            out += alphabet[(v >> 12) & 63];
            out += alphabet[(v >> 6) & 63];
            out += alphabet[v & 63];
        }
        const std::size_t rest = bytes.size() - i;
        if (rest == 1) {
            const unsigned v = static_cast<unsigned char>(bytes[i]) << 16;
            out += alphabet[(v >> 18) & 63];
            out += alphabet[(v >> 12) & 63];
            out += padded ? "==" : "";
        } else if (rest == 2) {
            const unsigned v =
                (static_cast<unsigned char>(bytes[i]) << 16) | (static_cast<unsigned char>(bytes[i + 1]) << 8);
            out += alphabet[(v >> 18) & 63];
            out += alphabet[(v >> 12) & 63];
            out += alphabet[(v >> 6) & 63];
            out += padded ? "=" : "";
        }
        return out;
    }

    inline std::string jwt(std::string_view claims, bool padded = false) {
        return base64url(R"({"alg":"HS256","typ":"JWT"})", padded) + "." + base64url(claims, padded) + ".c2ln";
    }

    inline std::string jwt_expiring_at(std::int64_t seconds) {
        return jwt(R"({"exp":)" + std::to_string(seconds) + "}");
    }

    inline handlers::User
    user(std::int64_t id, std::string username, std::int64_t version = 1, std::string display_name = {}) {
        return {
            .id = handlers::UserId{id},
            .username = handlers::Username{std::move(username)},
            .display_name = display_name.empty() ? driscord::api::Nullable<std::string>{}
                                                 : driscord::api::Nullable<std::string>{std::move(display_name)},
            .avatar_url = driscord::api::Nullable<std::string>{"/users/" + std::to_string(id) +
                                                               "/avatar?v=" + std::to_string(version)},
            .email = std::nullopt,
            .version = version,
        };
    }

    inline handlers::ServerSummary
    summary(std::int64_t id, std::string name, handlers::Role role = handlers::Role::Member, std::int64_t version = 1) {
        return {.id = handlers::ServerId{id},
                .name = std::move(name),
                .role = role,
                .avatar_url = {},
                .version = version};
    }

    inline handlers::Channel
    channel(std::int64_t id, std::string name, handlers::ChannelKind kind = handlers::ChannelKind::Voice) {
        return {.id = handlers::ChannelId{id}, .name = std::move(name), .kind = kind, .position = 0};
    }

    inline handlers::Server server(std::int64_t id,
                                   std::string name,
                                   handlers::Role role,
                                   std::vector<handlers::Channel> channels,
                                   std::vector<handlers::User> members = {},
                                   std::int64_t version = 1) {
        handlers::Server document{
            .id = handlers::ServerId{id},
            .name = std::move(name),
            .description = {},
            .role = role,
            .created_at = "2026-10-05T12:00:00Z",
            .avatar_url = {},
            .channels = std::move(channels),
            .members = {},
            .version = version,
        };
        for (auto& member : members) {
            document.members.push_back(
                {.user = std::move(member), .role = handlers::Role::Member, .joined_at = "2026-10-05T12:00:00Z"});
        }
        return document;
    }

    inline handlers::Attachment attachment(std::int64_t id, std::string filename = "file.bin", std::int64_t size = 10) {
        return {.id = handlers::AttachmentId{id},
                .kind = handlers::AttachmentKind::File,
                .filename = std::move(filename),
                .size = size};
    }

    inline handlers::Message
    channel_message(std::int64_t id, std::int64_t author, std::string content, std::int64_t channel = 10) {
        return {.id = handlers::MessageId{id},
                .author_id = handlers::UserId{author},
                .content = std::move(content),
                .created_at = "2026-10-14T12:00:00Z",
                .attachments = {},
                .server_id = handlers::ServerId{2},
                .channel_id = handlers::ChannelId{channel}};
    }

    inline handlers::Message
    direct_message(std::int64_t id, std::int64_t author, std::int64_t recipient, std::string content) {
        return {.id = handlers::MessageId{id},
                .author_id = handlers::UserId{author},
                .content = std::move(content),
                .created_at = "2026-10-14T12:00:00Z",
                .attachments = {},
                .recipient_id = handlers::UserId{recipient}};
    }

    inline handlers::PresenceRoom
    room(std::int64_t channel, std::vector<handlers::User> users, std::int64_t elapsed_ms = 1000) {
        handlers::PresenceRoom room{.channel_id = handlers::ChannelId{channel}, .elapsed_ms = elapsed_ms, .peers = {}};
        int peer = 0;
        for (auto& user : users) {
            room.peers.push_back({.id = handlers::PeerId{"p" + std::to_string(++peer)},
                                  .user = std::move(user),
                                  .voice = handlers::VoiceMode::Active,
                                  .publishing = {}});
        }
        return room;
    }

} // namespace test_support
