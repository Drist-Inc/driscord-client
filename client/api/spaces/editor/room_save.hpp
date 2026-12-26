#pragma once

#include "api/spaces/scene/document.hpp"

namespace driscord::spaces {
    [[nodiscard]] std::optional<SceneDocument>
    prepare_room_save(SceneDocument current, const SceneDocument& draft, int room_id);
} // namespace driscord::spaces
