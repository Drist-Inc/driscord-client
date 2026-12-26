#include "call/participant_key.hpp"

namespace driscord {

    ParticipantKey participant_key(const handlers::User& user, const handlers::PeerId& peer) {
        if (user.id) {
            return *user.id;
        }
        if (!user.username.value.empty()) {
            return user.username;
        }
        return peer;
    }

    std::string to_string(const ParticipantKey& key) {
        return utils::Match(
            key,
            [](const handlers::UserId& id) { return "u:" + std::to_string(id.value); },
            [](const handlers::Username& name) { return "n:" + name.value; },
            [](const handlers::PeerId& peer) { return "p:" + peer.value; });
    }

    std::optional<ParticipantKey> parse_participant_key(std::string_view text) {
        if (text.size() < 2 || text[1] != ':') {
            return std::nullopt;
        }
        const auto rest = text.substr(2);
        switch (text[0]) {
            case 'u': {
                int64_t id = 0;
                const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), id);
                if (error != std::errc{} || end != rest.data() + rest.size()) {
                    return std::nullopt;
                }
                return handlers::UserId{id};
            }
            case 'n':
                return handlers::Username{std::string(rest)};
            case 'p':
                return handlers::PeerId{std::string(rest)};
            default:
                return std::nullopt;
        }
    }

    std::optional<handlers::UserId> identity_user_id(std::string_view identity) {
        int64_t id = 0;
        const auto [end, error] = std::from_chars(identity.data(), identity.data() + identity.size(), id);
        if (error != std::errc{} || end != identity.data() + identity.size() || id <= 0)
            return std::nullopt;
        return handlers::UserId{id};
    }

    std::string participant_key_from_identity(const std::string& identity) {
        if (const auto id = identity_user_id(identity))
            return to_string(ParticipantKey{*id});
        return to_string(ParticipantKey{handlers::PeerId{identity}});
    }

    std::optional<std::string> identity_from_key(std::string_view key) {
        const auto participant = parse_participant_key(key);
        if (!participant)
            return std::nullopt;
        return utils::Match(
            *participant,
            [](const handlers::UserId& id) { return std::optional(std::to_string(id.value)); },
            [](const handlers::Username&) { return std::optional<std::string>(); },
            [](const handlers::PeerId& peer) { return std::optional(peer.value); });
    }

} // namespace driscord
