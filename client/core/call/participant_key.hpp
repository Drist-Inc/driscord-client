#pragma once

#include "api/gen/schemas.hpp"
#include "media/types.hpp"
#include "utils/match.hpp"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace driscord {

    using ParticipantKey = std::variant<handlers::UserId, handlers::Username, handlers::PeerId>;

    [[nodiscard]] ParticipantKey participant_key(const handlers::User& user, const handlers::PeerId& peer);

    [[nodiscard]] std::string to_string(const ParticipantKey& key);

    [[nodiscard]] std::optional<ParticipantKey> parse_participant_key(std::string_view text);

    [[nodiscard]] std::optional<handlers::UserId> identity_user_id(std::string_view identity);

    [[nodiscard]] std::string participant_key_from_identity(const std::string& identity);

    [[nodiscard]] std::optional<std::string> identity_from_key(std::string_view key);

} // namespace driscord
