#include "api/spaces/scene/catalog.hpp"
#include <algorithm>

namespace driscord::spaces {
    const CatalogSprite& CatalogView::hit_image() const { return coverage ? *coverage : image; }
    std::string_view CatalogItem::palette_group() const {
        if (placement == "wall")
            return wall_kind == "decoration" ? "wall-decor" : "openings";
        if (category == "tables" || category == "storage" || category == "seating")
            return "furniture";
        if (category == "plants" || category == "lighting" || category == "accessories")
            return "decoration";
        if (category == "appliances")
            return "electronics";
        return category;
    }

    bool Catalog::can_edit_styles() const {
        // A viewer manifest (or a legacy server) may only include the
        // artwork used by the current layout.
        if (selected_pack.empty() || styles.empty())
            return false;
        return std::ranges::any_of(ground,
                                   [this](const auto& entry) {
                                       return entry.second.pack_id == selected_pack &&
                                              entry.second.style_patterns.size() + 1 == styles.size();
                                   }) ||
               std::ranges::any_of(items, [this](const auto& entry) {
                   return entry.second.pack_id == selected_pack && entry.second.style_views.size() + 1 == styles.size();
               });
    }
    std::string Catalog::editor_pack(std::string_view preferred) const {
        const auto available = [](const CatalogPack& pack) { return pack.available && !pack.id.empty(); };
        for (const auto id : {preferred, std::string_view(selected_pack), std::string_view("preview-version")}) {
            if (id.empty())
                continue;
            const auto it = std::ranges::find(packs, id, &CatalogPack::id);
            if (it != packs.end() && available(*it))
                return it->id;
        }
        const auto first = std::ranges::find_if(packs, available);
        return first == packs.end() ? std::string{} : first->id;
    }

    const CatalogItem* Catalog::item(std::string_view id) const {
        for (const auto& [asset, item] : items)
            if (item.id == id)
                return &item;
        return nullptr;
    }
    const CatalogView* Catalog::view(Asset asset, Facing facing, bool mirrored, std::string_view look) const {
        const auto found = items.find(asset);
        if (found == items.end())
            return nullptr;
        const auto* variants = &found->second.views;
        if (!look.empty() && look != style) {
            const auto group = found->second.style_views.find(look);
            if (group == found->second.style_views.end())
                return nullptr;
            variants = &group->second;
        }
        const auto view = std::ranges::find_if(*variants, [=](const auto& v) {
            return v.variant == "default" && v.facing == facing && v.mirrored == mirrored;
        });
        return view == variants->end() ? nullptr : &*view;
    }
    bool Catalog::downloaded(Asset asset, std::string_view look) const {
        const auto found = items.find(asset);
        if (found == items.end())
            return false;
        for (int facing = 0; facing < 4; ++facing)
            for (bool mirrored : {false, true}) {
                const auto* v = view(asset, static_cast<Facing>(facing), mirrored, look);
                if (!v || v->image.source.empty() || (v->shadow && v->shadow->source.empty()) ||
                    (v->coverage && v->coverage->source.empty()))
                    return false;
            }
        return true;
    }
    bool Catalog::downloaded(Terrain terrain, std::string_view look) const {
        const auto found = ground.find(terrain);
        if (found == ground.end())
            return false;
        const auto& g = found->second;
        const auto loaded = [](const auto& p) { return !p.texture.source.empty(); };
        if (look.empty() || look == style)
            return !g.preview.source.empty() && std::ranges::all_of(g.patterns, loaded);
        const auto group = g.style_patterns.find(look);
        return group != g.style_patterns.end() && group->second.size() == g.patterns.size() &&
               std::ranges::all_of(group->second, loaded);
    }
    bool Catalog::walls_downloaded(const SceneDocument& document) const {
        const auto finish_ready = [&](const std::string& id, std::string_view look) {
            return std::ranges::any_of(ground, [&](const auto& entry) {
                return entry.second.id == id && entry.second.wall_finish && downloaded(entry.first, look);
            });
        };
        for (const auto& wall : document.walls)
            if (!finish_ready(wall.finish_a, wall.style) || !finish_ready(wall.finish_b, wall.style))
                return false;
        for (const auto& object : document.objects) {
            const auto* definition = item(object.item_id);
            if (definition && definition->wall_kind == "door" && !object.door_open &&
                !finish_ready("wall-planks", object.style))
                return false;
        }
        return true;
    }
    const CatalogSprite* Catalog::wall_texture(std::string_view id, std::string_view look) const {
        for (const auto& [terrain, g] : ground)
            if (g.wall_finish && g.id == id) {
                if (look.empty() || look == style)
                    return g.patterns.empty() ? nullptr : &g.patterns.front().texture;
                const auto group = g.style_patterns.find(look);
                return group == g.style_patterns.end() || group->second.empty() ? nullptr
                                                                                : &group->second.front().texture;
            }
        return nullptr;
    }
    const CatalogPattern* Catalog::pattern(Terrain terrain, Cell cell, std::string_view look) const {
        const auto found = ground.find(terrain);
        if (found == ground.end() || found->second.patterns.empty())
            return nullptr;
        const auto& g = found->second;
        const auto* variants = &g.patterns;
        if (!look.empty() && look != style) {
            const auto group = g.style_patterns.find(look);
            if (group == g.style_patterns.end() || group->second.empty())
                return nullptr;
            variants = &group->second;
        }
        const auto& patterns = *variants;
        if (g.appearance.pattern == PatternMode::Fixed)
            return &patterns.front();
        if (g.appearance.pattern == PatternMode::Cycle) {
            const int count = static_cast<int>(patterns.size());
            return &patterns[((cell.x % count + count) % count + (cell.y % count + count) % count) % count];
        }
        std::uint32_t hash = static_cast<std::uint32_t>(cell.x) * 0x9e3779b9u ^
                             static_cast<std::uint32_t>(cell.y) * 0x85ebca6bu ^
                             (static_cast<std::uint32_t>(terrain) + 1u) * 0xc2b2ae35u;
        hash ^= hash >> 16;
        hash *= 0x7feb352du;
        hash ^= hash >> 15;
        hash *= 0x846ca68bu;
        hash ^= hash >> 16;
        int total = 0;
        for (const auto& p : patterns) total += p.weight;
        if (total <= 0)
            return nullptr;
        int pick = static_cast<int>(hash % static_cast<unsigned>(total));
        for (const auto& p : patterns) {
            if (pick < p.weight)
                return &p;
            pick -= p.weight;
        }
        return nullptr;
    }
} // namespace driscord::spaces
