#include "api/spaces/scene/catalog.hpp"
#include "api/spaces/scene/scene.hpp"
#include <algorithm>
#include <array>
#include <iostream>

namespace driscord::spaces {
    namespace {
        const std::array<Slot, 3> desk_slots{{
            {"computer", {7, -2, 12}, true, {}, {{0, -1}, {1, -1}}},
            {"decoration-left", {-4, 3, 12}, false, {}, {{-1, 0}, {0, 1}}},
            {"decoration-right", {18, 3, 12}, false, {}, {{1, 1}}},
        }};
    } // namespace

    std::string_view asset_name(Asset asset) {
        switch (asset) {
            case Asset::Desk:
                return "desk";
            case Asset::Chair:
                return "chair";
            case Asset::Computer:
                return "computer";
            case Asset::Planter:
                return "planter";
            case Asset::Mug:
                return "mug";
            case Asset::Monitor:
                return "monitor";
            case Asset::MiniPc:
                return "mini-pc";
            case Asset::PcTower:
                return "pc-tower";
            case Asset::Headphones:
                return "headphones";
            case Asset::Succulent:
                return "succulent";
        }
        std::cerr << "Invalid Space asset: " << static_cast<int>(asset) << '\n';
        return "";
    }

    std::string_view terrain_name(Terrain terrain) {
        switch (terrain) {
            case Terrain::Grass:
                return "grass";
            case Terrain::Stone:
                return "stone";
            case Terrain::Wood:
                return "wood";
            case Terrain::NaturalStone:
                return "natural-stone";
            case Terrain::NeonCyan:
                return "neon-cyan";
            case Terrain::NeonPink:
                return "neon-pink";
        }
        std::cerr << "Invalid Space terrain: " << static_cast<int>(terrain) << '\n';
        return "";
    }
    TerrainAppearance terrain_appearance(Terrain terrain) {
        switch (terrain) {
            case Terrain::Grass:
                return {8, PatternMode::Random};
            case Terrain::Stone:
                return {16, PatternMode::Fixed};
            case Terrain::Wood:
                return {8, PatternMode::Fixed};
            case Terrain::NaturalStone:
                return {32, PatternMode::Fixed};
            case Terrain::NeonCyan:
            case Terrain::NeonPink:
                return {1, PatternMode::Fixed, true, true};
        }
        std::cerr << "Invalid Space terrain: " << static_cast<int>(terrain) << '\n';
        return {0, PatternMode::Cycle};
    }
    std::span<const TerrainVariant> terrain_variants(Terrain terrain) {
        static constexpr std::array grass{TerrainVariant{"grass", 70},
                                          TerrainVariant{"grass-tufts", 18},
                                          TerrainVariant{"grass-clover", 10},
                                          TerrainVariant{"grass-flowers", 2}};
        static constexpr std::array stone{TerrainVariant{"stone", 100}};
        static constexpr std::array wood{TerrainVariant{"wood", 100}};
        static constexpr std::array naturalStone{TerrainVariant{"natural-stone", 100}};
        static constexpr std::array neonCyan{TerrainVariant{"neon-cyan", 100}};
        static constexpr std::array neonPink{TerrainVariant{"neon-pink", 100}};
        switch (terrain) {
            case Terrain::Grass:
                return grass;
            case Terrain::Stone:
                return stone;
            case Terrain::Wood:
                return wood;
            case Terrain::NaturalStone:
                return naturalStone;
            case Terrain::NeonCyan:
                return neonCyan;
            case Terrain::NeonPink:
                return neonPink;
        }
        std::cerr << "Invalid Space terrain: " << static_cast<int>(terrain) << '\n';
        return {};
    }
    int terrain_variant(Terrain terrain, Cell cell, PatternMode mode) {
        const auto variants = terrain_variants(terrain);
        if (variants.empty())
            return 0;
        switch (mode) {
            case PatternMode::Fixed:
                return 0;
            case PatternMode::Cycle: {
                const auto count = static_cast<int>(variants.size());
                return ((cell.x % count + count) % count + (cell.y % count + count) % count) % count;
            }
            case PatternMode::Random: {
                std::uint32_t value = static_cast<std::uint32_t>(cell.x) * 0x9e3779b9u ^
                                      static_cast<std::uint32_t>(cell.y) * 0x85ebca6bu ^
                                      (static_cast<std::uint32_t>(terrain) + 1u) * 0xc2b2ae35u;
                value ^= value >> 16;
                value *= 0x7feb352du;
                value ^= value >> 15;
                value *= 0x846ca68bu;
                value ^= value >> 16;
                int total = 0;
                for (const auto& variant : variants) total += variant.weight;
                int pick = static_cast<int>(value % static_cast<std::uint32_t>(total));
                for (int i = 0; i < static_cast<int>(variants.size()); ++i) {
                    if (pick < variants[i].weight)
                        return i;
                    pick -= variants[i].weight;
                }
                break;
            }
        }
        std::cerr << "Invalid Space material variant selection\n";
        return 0;
    }
    AssetAppearance asset_appearance(Asset asset) {
        switch (asset) {
            case Asset::Planter:
            case Asset::Succulent:
                return {1, true};
            case Asset::Desk:
            case Asset::Chair:
            case Asset::Computer:
            case Asset::Mug:
            case Asset::Monitor:
            case Asset::MiniPc:
            case Asset::PcTower:
            case Asset::Headphones:
                return {4, false};
        }
        std::cerr << "Invalid Space asset: " << static_cast<int>(asset) << '\n';
        return {0, false};
    }

    std::span<const Slot> support_slots(Asset asset) {
        switch (asset) {
            case Asset::Desk:
                return desk_slots;
            case Asset::Chair:
            case Asset::Computer:
            case Asset::Planter:
            case Asset::Mug:
            case Asset::Monitor:
            case Asset::MiniPc:
            case Asset::PcTower:
            case Asset::Headphones:
            case Asset::Succulent:
                return {};
        }
        std::cerr << "Invalid Space asset: " << static_cast<int>(asset) << '\n';
        return {};
    }

    bool slot_accepts(const Slot& slot, Asset asset) {
        if (slot.computer)
            return asset == Asset::Computer || asset == Asset::Monitor;
        switch (asset) {
            case Asset::Planter:
            case Asset::Mug:
            case Asset::MiniPc:
            case Asset::PcTower:
            case Asset::Headphones:
            case Asset::Succulent:
                return true;
            case Asset::Desk:
            case Asset::Chair:
            case Asset::Computer:
            case Asset::Monitor:
                return false;
        }
        return false;
    }

    bool Scene::has_asset(Asset asset) const {
        return catalog_ ? catalog_->items.contains(asset) : asset >= Asset::Desk && asset <= Asset::Succulent;
    }
    bool Scene::has_terrain(Terrain terrain) const {
        return catalog_ ? catalog_->ground.contains(terrain) && !catalog_->ground.at(terrain).wall_finish
                        : terrain >= Terrain::Grass && terrain <= Terrain::NeonPink;
    }
    bool Scene::has_screen(int id) const {
        const auto* o = object(id);
        if (!o)
            return false;
        if (!catalog_)
            return o->asset == Asset::Monitor;
        const auto* view = catalog_->view(o->asset, Facing::NorthEast, false, o->style);
        if (view && !view->screens.empty())
            return true;
        const auto found = catalog_->items.find(o->asset);
        return found != catalog_->items.end() &&
               std::ranges::any_of(found->second.views, [](const auto& v) { return !v.screens.empty(); });
    }
    TerrainAppearance Scene::terrain_appearance(Terrain terrain) const {
        if (catalog_) {
            const auto found = catalog_->ground.find(terrain);
            return found == catalog_->ground.end() ? TerrainAppearance{} : found->second.appearance;
        }
        return driscord::spaces::terrain_appearance(terrain);
    }
    AssetAppearance Scene::asset_appearance(Asset asset) const {
        if (catalog_) {
            const auto found = catalog_->items.find(asset);
            return {4, found != catalog_->items.end() && found->second.mirrorable};
        }
        return driscord::spaces::asset_appearance(asset);
    }
    std::span<const Slot> Scene::support_slots(Asset asset) const {
        if (catalog_) {
            const auto found = catalog_->items.find(asset);
            return found == catalog_->items.end() ? std::span<const Slot>{}
                                                  : std::span<const Slot>{found->second.supports};
        }
        return driscord::spaces::support_slots(asset);
    }
    bool Scene::slot_accepts(const Slot& slot, Asset asset) const {
        if (catalog_) {
            const auto found = catalog_->items.find(asset);
            return found != catalog_->items.end() &&
                   std::ranges::find(found->second.fits, slot.kind) != found->second.fits.end();
        }
        return driscord::spaces::slot_accepts(slot, asset);
    }
} // namespace driscord::spaces
