#pragma once

#include "api/spaces/scene/coordinates.hpp"
#include "api/spaces/scene/document.hpp"

namespace driscord::spaces {
    struct TileChange;
    struct StyleBrush {
        std::string style{};
        bool floor = true;
        bool walls = true;
        bool objects = true;
    };
    void drop_invalid_wall_objects(SceneDocument& document);

    [[nodiscard]] Facing turned(Facing facing);
    [[nodiscard]] std::string_view asset_name(Asset asset);
    [[nodiscard]] AssetAppearance asset_appearance(Asset asset);
    [[nodiscard]] std::string_view terrain_name(Terrain terrain);
    [[nodiscard]] TerrainAppearance terrain_appearance(Terrain terrain);
    [[nodiscard]] std::span<const TerrainVariant> terrain_variants(Terrain terrain);
    [[nodiscard]] int terrain_variant(Terrain terrain, Cell cell, PatternMode mode);
    [[nodiscard]] std::string_view error_text(Error error);
    [[nodiscard]] std::span<const Slot> support_slots(Asset asset);
    [[nodiscard]] bool slot_accepts(const Slot& slot, Asset asset);
    [[nodiscard]] RoomGrid room_grid(const std::vector<Cell>& polygon);

    class Scene {
    public:
        [[nodiscard]] static std::expected<Scene, Error> from_document(SceneDocument document);
        [[nodiscard]] SceneDocument document() const;
        [[nodiscard]] std::expected<void, Error> restore_document(SceneDocument document);
        static Scene demonstration(bool garden = false, std::string id = "local");
        [[nodiscard]] const std::string& id() const;
        [[nodiscard]] const std::string& style() const;

        [[nodiscard]] std::shared_ptr<const Catalog> catalog() const;
        [[nodiscard]] bool has_asset(Asset asset) const;
        [[nodiscard]] bool has_terrain(Terrain terrain) const;
        [[nodiscard]] bool has_screen(int id) const;
        [[nodiscard]] TerrainAppearance terrain_appearance(Terrain terrain) const;
        [[nodiscard]] AssetAppearance asset_appearance(Asset asset) const;
        [[nodiscard]] std::span<const Slot> support_slots(Asset asset) const;
        [[nodiscard]] bool slot_accepts(const Slot& slot, Asset asset) const;

        [[nodiscard]] Cell avatar() const;
        [[nodiscard]] std::expected<void, Error> accept_avatar(Cell cell);
        [[nodiscard]] Cell spawn() const;
        [[nodiscard]] bool free_cell(Cell cell, std::span<const Cell> occupied = {}) const;
        [[nodiscard]] std::expected<Cell, Error> nearest_free_cell(Cell preferred,
                                                                   std::span<const Cell> occupied = {}) const;
        [[nodiscard]] std::expected<Cell, Error> nearest_room_cell(int room, std::span<const Cell> occupied = {}) const;
        [[nodiscard]] std::expected<void, Error> teleport(Cell cell, std::span<const Cell> occupied = {});

        [[nodiscard]] Cell origin(int floor = 0) const;
        [[nodiscard]] int width(int floor = 0) const;
        [[nodiscard]] int height(int floor = 0) const;
        [[nodiscard]] bool has_floor(int floor) const;
        [[nodiscard]] std::vector<int> floors() const;
        [[nodiscard]] std::expected<void, Error> add_floor(int floor);
        [[nodiscard]] std::expected<void, Error> remove_floor(int floor);
        [[nodiscard]] const Tile& tile(Cell cell) const;
        [[nodiscard]] std::expected<int, Error> paint_style(std::span<const Cell> cells, const StyleBrush& brush);
        [[nodiscard]] std::expected<void, Error> set_object_style(int id, std::string_view style);
        [[nodiscard]] Terrain terrain(Cell cell) const;
        [[nodiscard]] bool active(Cell cell) const;
        [[nodiscard]] int elevation(Cell cell) const;
        [[nodiscard]] GroundSides ground_sides(Cell cell, Facing camera = Facing::NorthEast) const;
        [[nodiscard]] std::expected<void, Error> set_ground(Cell cell, bool active);
        [[nodiscard]] std::expected<void, Error> set_elevation(Cell cell, int elevation);
        [[nodiscard]] std::expected<void, Error> resize(int width, int height);
        [[nodiscard]] std::expected<void, Error> resize_bounds(Cell origin, int width, int height);
        [[nodiscard]] std::expected<void, Error>
        resize_floor_bounds(int floor, FloorBounds bounds, bool fill_new_ground = true);
        [[nodiscard]] std::expected<void, Error> paint(Cell cell, Terrain terrain);
        [[nodiscard]] std::expected<void, Error> apply_tiles(std::span<const TileChange> changes,
                                                             std::span<const Cell> occupied = {});

        [[nodiscard]] std::span<const Room> rooms() const;
        [[nodiscard]] const Room* room(int id) const;
        [[nodiscard]] const Room* default_room() const;
        [[nodiscard]] int room_at(Cell cell) const;
        [[nodiscard]] int parent_room(int id) const;
        [[nodiscard]] bool effective_rule(int id, Rule rule) const;
        [[nodiscard]] int voice_room() const;
        [[nodiscard]] std::expected<int, Error>
        add_room(std::string name, std::vector<Cell> polygon, std::uint32_t color = 0x5865f2, int floor = 0);
        [[nodiscard]] std::expected<int, Error> add_room(Room room, std::span<const Room> saved);
        [[nodiscard]] std::expected<void, Error> update_room(Room room);
        [[nodiscard]] std::expected<void, Error> remove_room(int id);

        [[nodiscard]] std::span<const Wall> walls() const;
        [[nodiscard]] const Wall* wall(int id) const;
        [[nodiscard]] int wall_base(const Wall& wall) const;
        [[nodiscard]] bool can_cross(Cell from, Cell to) const;
        [[nodiscard]] bool wall_clear_line(Cell from, Cell to) const;
        [[nodiscard]] std::expected<int, Error> add_wall(Cell cell, int axis, std::string finish);
        [[nodiscard]] std::expected<void, Error> remove_wall(int id);
        [[nodiscard]] std::expected<void, Error> paint_wall(int id, int side, std::string finish, bool both);
        [[nodiscard]] std::expected<int, Error> mount(Asset asset, int wall, int side, int height = 0);
        [[nodiscard]] std::expected<void, Error> set_door_open(int id, bool open);
        [[nodiscard]] std::expected<void, Error> set_wall_height(int id, int height);

        [[nodiscard]] std::span<const Object> objects() const;
        [[nodiscard]] const Object* object(int id) const;
        [[nodiscard]] int object_floor(const Object& object) const;
        [[nodiscard]] std::optional<int> mirror_x_sum(const Object& object) const;
        [[nodiscard]] std::vector<Cell> footprint(const Object& object) const;
        [[nodiscard]] std::vector<Cell> wall_clearance_cells(const Object& object) const;
        [[nodiscard]] std::vector<DrawObject> draw_objects(Facing camera = Facing::NorthEast) const;
        [[nodiscard]] std::expected<void, Error> set_draw_priority(int id, int priority);
        [[nodiscard]] std::expected<int, Error> place(Asset asset, Cell cell, Facing facing = Facing::NorthEast);
        [[nodiscard]] std::expected<int, Error> attach(int parent, int slot, Asset asset);
        [[nodiscard]] std::expected<int, Error> set_attachment(int parent, int slot, std::optional<Asset> asset);
        [[nodiscard]] std::expected<void, Error> move(int id, Cell cell);
        [[nodiscard]] std::expected<void, Error> turn(int id);
        [[nodiscard]] std::expected<void, Error> set_properties(int id, bool blocks_avatars, bool mirrored);
        [[nodiscard]] std::expected<void, Error> remove(int id);

        [[nodiscard]] std::optional<MonitorGeometry> monitor_geometry(int id, Facing camera = Facing::NorthEast) const;
        [[nodiscard]] std::expected<void, Error>
        set_monitor_properties(int id, int width, bool diagonal, std::optional<Facing> facing = std::nullopt);
        [[nodiscard]] std::expected<int, Error>
        add_video_connection(int room, VideoConnectionSource source, std::int64_t user_id);
        [[nodiscard]] std::expected<void, Error> remove_video_connection(int room, int connection);
        [[nodiscard]] std::expected<void, Error>
        set_video_connection_monitor(int room, int connection, int monitor, bool assigned);

    private:
        explicit Scene(std::string id);

        [[nodiscard]] std::expected<void, Error> validate_terrain() const;
        [[nodiscard]] std::expected<void, Error> prepare_objects();
        [[nodiscard]] std::expected<void, Error> validate_objects();
        [[nodiscard]] std::expected<void, Error> validate_walls() const;
        [[nodiscard]] std::expected<void, Error> validate_rooms();

        [[nodiscard]] std::span<const Tile> tiles(int floor) const;
        [[nodiscard]] std::span<Tile> tiles(int floor);
        [[nodiscard]] bool contains(Cell cell) const;
        [[nodiscard]] std::expected<void, Error> validate(const Object& object) const;
        [[nodiscard]] std::expected<void, Error> validate_placement(const Object& object) const;
        [[nodiscard]] bool object_crosses_walls(const Object& object, std::span<const Wall> walls) const;
        [[nodiscard]] Position position(const Object& object) const;
        [[nodiscard]] Facing facing(const Object& object) const;

        std::string style_ = "clay";
        std::shared_ptr<const Catalog> catalog_;
        std::string id_;
        Cell origin_{0, 0};
        int width_ = 12;
        int height_ = 10;
        int next_id_ = 1;
        Cell avatar_{2, 7};
        Cell spawn_{2, 7};
        std::vector<Tile> terrain_;
        std::vector<FloorDocument> floors_;
        std::vector<Room> rooms_;
        int next_room_id_ = 1;
        std::vector<Object> objects_;
        std::vector<Wall> walls_;
    };
} // namespace driscord::spaces
