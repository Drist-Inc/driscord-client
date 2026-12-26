#pragma once

#include "api/gen/schemas.hpp"
#include "api/spaces/scene/document.hpp"

namespace driscord::spaces {
    [[nodiscard]] std::expected<SceneDocument, std::string>
    decode_document(const handlers::SpaceDocument& wire, std::shared_ptr<const Catalog> catalog = {});
    [[nodiscard]] handlers::SpaceDocument encode_document(const SceneDocument& document);
} // namespace driscord::spaces
