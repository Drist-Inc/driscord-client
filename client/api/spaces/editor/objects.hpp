#pragma once

#include "api/spaces/scene/scene.hpp"

namespace driscord::spaces {
    [[nodiscard]] std::expected<int, Error> place_object(Scene&, Asset, Cell, Facing camera);
    [[nodiscard]] std::expected<void, Error> edit_monitor(Scene&, int id, int width, bool diagonal, Facing camera);
    [[nodiscard]] std::expected<void, Error> edit_spawn(Scene&, Cell);
    [[nodiscard]] std::expected<void, Error> edit_blocking(Scene&, int id, bool blocks);
    [[nodiscard]] std::expected<void, Error> edit_mirror(Scene&, int id, bool mirrored);
    // Both operations return the object that should remain selected, or zero.
    [[nodiscard]] std::expected<int, Error> remove_object(Scene&, int id, int selected);
    [[nodiscard]] std::expected<int, Error> edit_decoration(Scene&, int selected, int slot, std::optional<Asset>);

    struct DecorationSlot {
        const Object* item = nullptr;
        std::vector<Asset> choices;
    };
    [[nodiscard]] const Object* support_object(const Scene&, const Object& selected);
    [[nodiscard]] std::vector<DecorationSlot>
    decoration_slots(const Scene&, const Object& support, std::string_view pack);
} // namespace driscord::spaces
