#pragma once
#include "api/gen/schemas.hpp"
#include "api/spaces/scene/changes.hpp"

namespace driscord::spaces {
    [[nodiscard]] handlers::SpaceChanges encode_changes(const Changes& changes);
    [[nodiscard]] std::expected<SceneDocument, std::string> apply_wire_changes(const SceneDocument& base,
                                                                               const handlers::SpaceChanges& changes);
} // namespace driscord::spaces
