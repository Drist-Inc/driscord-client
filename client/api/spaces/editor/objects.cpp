#include "api/spaces/editor/objects.hpp"
#include "api/spaces/scene/catalog.hpp"

namespace driscord::spaces {
    namespace {
        Facing front_facing(Facing initial, bool diagonal, Facing camera) {
            for (const int turn : {0, 1, 3, 2}) {
                const auto candidate = static_cast<Facing>((static_cast<int>(initial) + turn) % 4);
                const auto normal = rotated(rotated({diagonal ? -1 : 0, 1, 0}, candidate), camera);
                if (normal.x + normal.y > 0)
                    return candidate;
            }
            return initial;
        }
    } // namespace

    std::expected<int, Error> place_object(Scene& scene, Asset asset, Cell cell, Facing camera) {
        bool monitor = asset == Asset::Monitor, diagonal = false;
        if (const auto catalog = scene.catalog()) {
            if (!catalog->downloaded(asset))
                return std::unexpected(Error::Incompatible);
            const auto& item = catalog->items.at(asset);
            monitor = item.monitor_width > 0;
            diagonal = item.monitor_diagonal;
        }
        Facing facing = Facing::NorthEast;
        if (monitor) {
            const auto initial = static_cast<Facing>((4 - static_cast<int>(camera)) % 4);
            facing = front_facing(initial, diagonal, camera);
        }
        return scene.place(asset, cell, facing);
    }

    std::expected<void, Error> edit_monitor(Scene& scene, int id, int width, bool diagonal, Facing camera) {
        std::optional<Facing> facing;
        const auto* object = scene.object(id);
        const auto* ground = object ? std::get_if<GroundPlacement>(&object->placement) : nullptr;
        if (ground && object->monitor_diagonal != diagonal) {
            if (const auto previous = scene.monitor_geometry(id, camera); previous && previous->front)
                facing = front_facing(ground->facing, diagonal, camera);
        }
        return scene.set_monitor_properties(id, width, diagonal, facing);
    }

    std::expected<void, Error> edit_spawn(Scene& scene, Cell target) {
        auto document = scene.document();
        document.spawn = target;
        return scene.restore_document(std::move(document));
    }

    std::expected<void, Error> edit_blocking(Scene& scene, int id, bool blocks) {
        const auto* object = scene.object(id);
        if (!object)
            return std::unexpected(Error::MissingObject);
        if (!std::holds_alternative<GroundPlacement>(object->placement))
            return std::unexpected(Error::Incompatible);
        return scene.set_properties(id, blocks, object->mirrored);
    }

    std::expected<void, Error> edit_mirror(Scene& scene, int id, bool mirrored) {
        const auto* object = scene.object(id);
        if (!object)
            return std::unexpected(Error::MissingObject);
        return scene.set_properties(id, object->blocks_avatars, mirrored);
    }

    std::expected<int, Error> remove_object(Scene& scene, int id, int selected) {
        const auto* object = scene.object(id);
        const auto* attachment = object ? std::get_if<Attachment>(&object->placement) : nullptr;
        const int parent = attachment ? attachment->parent : 0;
        if (const auto result = scene.remove(id); !result)
            return std::unexpected(result.error());
        return scene.object(selected) ? selected : parent;
    }

    const Object* support_object(const Scene& scene, const Object& selected) {
        const auto* attachment = std::get_if<Attachment>(&selected.placement);
        return attachment ? scene.object(attachment->parent) : &selected;
    }

    std::expected<int, Error> edit_decoration(Scene& scene, int selected, int slot, std::optional<Asset> asset) {
        const auto* object = scene.object(selected);
        const auto* support = object ? support_object(scene, *object) : nullptr;
        if (!support)
            return std::unexpected(Error::MissingObject);
        if (asset && (!scene.has_asset(*asset) || (scene.catalog() && !scene.catalog()->downloaded(*asset))))
            return std::unexpected(Error::Incompatible);
        const int id = support->id;
        if (const auto result = scene.set_attachment(id, slot, asset); !result)
            return std::unexpected(result.error());
        return id;
    }

    std::vector<DecorationSlot> decoration_slots(const Scene& scene, const Object& support, std::string_view pack) {
        const auto available = scene.support_slots(support.asset);
        std::vector<DecorationSlot> result(available.size());
        if (result.empty())
            return result;
        for (const auto& candidate : scene.objects()) {
            const auto* child = std::get_if<Attachment>(&candidate.placement);
            if (child && child->parent == support.id && child->slot >= 0 &&
                static_cast<std::size_t>(child->slot) < result.size())
                result[child->slot].item = &candidate;
        }
        const auto add = [&](Asset asset) {
            for (std::size_t i = 0; i < available.size(); ++i)
                if (scene.slot_accepts(available[i], asset))
                    result[i].choices.push_back(asset);
        };
        if (const auto catalog = scene.catalog()) {
            for (const auto& [asset, item] : catalog->items)
                if ((pack.empty() || item.pack_id == pack) && catalog->downloaded(asset))
                    add(asset);
        } else {
            for (int id = static_cast<int>(Asset::Desk); id <= static_cast<int>(Asset::Succulent); ++id)
                add(static_cast<Asset>(id));
        }
        return result;
    }
} // namespace driscord::spaces
