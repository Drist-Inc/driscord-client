#pragma once

#include "api/spaces/scene/document.hpp"
#include <map>

namespace driscord::spaces {
    struct CatalogSprite {
        std::string hash;
        std::string source;
        int width = 0, height = 0;
        double pivot_x = 0, pivot_y = 0;
    };
    struct CatalogScreen {
        std::string id;
        std::array<ScreenPoint, 4> quad;
        std::optional<std::array<double, 4>> depth = {};
    };
    struct CatalogView {
        std::string variant;
        Facing facing;
        bool mirrored = false;
        CatalogSprite image;
        std::optional<CatalogSprite> shadow;
        std::vector<CatalogScreen> screens;
        std::optional<CatalogSprite> coverage = {};
        [[nodiscard]] const CatalogSprite& hit_image() const;
    };
    struct CatalogItem {
        std::string id, name, category, category_name, placement;
        Asset asset;
        std::vector<Cell> footprint;
        std::vector<Slot> supports;
        std::vector<std::string> fits;
        bool blocks_avatars = true, mirrorable = false;
        int monitor_width = 0;
        bool monitor_diagonal = false;
        std::vector<CatalogView> views;
        std::string pack_id = "preview-version";
        std::string wall_kind = "decoration";
        [[nodiscard]] std::string_view palette_group() const;
        int span = 1;
        int wall_min_height = 0, wall_max_height = 0;
        std::array<int, 4> wall_aperture{2, 0, 14, 28};
        std::vector<Cell> wall_clearance{};
        std::vector<Cell> render_coverage{};
        std::map<std::string, std::vector<CatalogView>, std::less<>> style_views{};
    };
    struct CatalogPattern {
        std::string id;
        int weight;
        CatalogSprite texture;
    };
    struct CatalogGround {
        std::string id, name, category, category_name;
        Terrain terrain;
        TerrainAppearance appearance;
        std::vector<CatalogPattern> patterns;
        CatalogSprite preview;
        std::string pack_id = "preview-version";
        bool wall_finish = false;
        std::map<std::string, std::vector<CatalogPattern>, std::less<>> style_patterns{};
    };
    struct CatalogPack {
        std::string id, name;
        bool available = true;
        bool operator==(const CatalogPack&) const = default;
    };
    struct Catalog {
        std::string version, style;
        std::vector<std::string> styles;
        int scale = 2;
        std::map<Asset, CatalogItem> items;
        std::map<Terrain, CatalogGround> ground;
        std::vector<CatalogPack> packs;
        std::string selected_pack;
        [[nodiscard]] bool can_edit_styles() const;
        [[nodiscard]] std::string editor_pack(std::string_view preferred = {}) const;
        [[nodiscard]] const CatalogItem* item(std::string_view id) const;
        [[nodiscard]] const CatalogView*
        view(Asset asset, Facing facing, bool mirrored, std::string_view look = {}) const;
        [[nodiscard]] bool downloaded(Asset asset, std::string_view look = {}) const;
        [[nodiscard]] bool downloaded(Terrain terrain, std::string_view look = {}) const;
        [[nodiscard]] bool walls_downloaded(const SceneDocument& document) const;
        [[nodiscard]] const CatalogPattern* pattern(Terrain terrain, Cell cell, std::string_view look = {}) const;
        [[nodiscard]] const CatalogSprite* wall_texture(std::string_view id, std::string_view look) const;
    };
} // namespace driscord::spaces
