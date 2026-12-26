#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace driscord::spaces {
    struct Catalog;
    inline constexpr int kSubcells = 16;
    inline constexpr int kFloorHeight = 64;
    inline constexpr int kFloorDepth = 10000;
    inline constexpr int kMaxFloor = 4;
    inline constexpr int kHeightStep = 4;
    inline constexpr int kMaxExtent = 256;
    inline constexpr int kMaxFloorTiles = kMaxExtent * kMaxExtent;
    inline constexpr int kMaxTiles = 2 * kMaxFloorTiles;
    inline constexpr int kMaxOrigin = 1024;
    inline constexpr int kMaxEdge = kMaxOrigin + kMaxExtent;
    inline constexpr int kTileWidth = 64;
    inline constexpr int kTileHeight = 32;
    inline constexpr int kSpriteWidth = 128;
    inline constexpr int kSpriteHeight = 112;
    inline constexpr int kSpritePivotX = 64;
    inline constexpr int kSpritePivotY = 96;
    inline constexpr int kMonitorStandHeight = 16;
    inline constexpr int kWallHeight = 32;
    inline constexpr int kWallStubHeight = 2;
    inline constexpr int kWallHalfThickness = 1;

    enum class Facing
    {
        NorthEast,
        SouthEast,
        SouthWest,
        NorthWest
    };
    enum class Terrain
    {
        Grass,
        Stone,
        Wood,
        NaturalStone,
        NeonCyan,
        NeonPink
    };
    enum class Asset
    {
        Desk,
        Chair,
        Computer,
        Planter,
        Mug,
        Monitor,
        MiniPc,
        PcTower,
        Headphones,
        Succulent
    };
    enum class Error
    {
        Outside,
        Occupied,
        MissingObject,
        InvalidSlot,
        SlotOccupied,
        Incompatible,
        AttachedObject,
        InvalidDocument,
        InvalidPolygon,
        RoomConflict,
        MissingRoom,
        RuleDenied,
        ProtectedGround,
        UnevenGround,
        WallIntersection,
        Unreachable,
        Full
    };

    struct Cell {
        int x;
        int y;
        int floor = 0;
        bool operator==(const Cell&) const = default;
    };
    struct GridEdge {
        Cell from;
        Cell to;
    };
    struct RoomGrid {
        std::vector<Cell> cells;
        std::vector<GridEdge> border;
    };
    struct Position {
        int x;
        int y;
        int z;
    };
    struct ScreenPoint {
        double x;
        double y;
    };
    struct GroundFace {
        int offset;
        int height;
        bool operator==(const GroundFace&) const = default;
    };
    struct GroundSides {
        std::vector<GroundFace> east;
        std::vector<GroundFace> south;
    };
    enum class PatternMode
    {
        Fixed,
        Cycle,
        Random
    };
    struct TerrainAppearance {
        int thickness;
        PatternMode pattern;
        bool emissive = false;
        bool translucent = false;
    };
    struct TerrainVariant {
        std::string_view texture;
        int weight;
    };
    struct GroundPlacement {
        Cell cell;
        Facing facing;
        bool operator==(const GroundPlacement&) const = default;
    };
    struct Attachment {
        int parent;
        int slot;
        Facing facing;
        bool operator==(const Attachment&) const = default;
    };
    struct Wall {
        int id;
        Cell cell;
        int axis = 0;
        std::string finish_a = "wall-plaster", finish_b = "wall-plaster";
        std::string style{};
        bool operator==(const Wall&) const = default;
    };
    struct WallMount {
        int wall;
        int side = 1;
        int offset = 8;
        int height = 0;
        bool operator==(const WallMount&) const = default;
    };
    struct Object {
        int id;
        Asset asset;
        std::variant<GroundPlacement, Attachment, WallMount> placement;
        bool blocks_avatars = true;
        bool mirrored = false;
        int monitor_width = 2;
        bool monitor_diagonal = false;
        std::string item_id{};
        bool door_open = false;
        int draw_priority = 0;
        std::string style{};
        bool operator==(const Object&) const = default;
    };
    struct AssetAppearance {
        int frames;
        bool mirrorable;
    };
    struct Slot {
        std::string name;
        Position anchor;
        bool computer;
        std::string kind{};
        std::vector<Cell> render_coverage{};
    };
    struct DrawObject {
        int id;
        Asset asset;
        Position position;
        Facing facing;
        double depth;
        bool mirrored = false;
        int floor = 0;
        Position depth_axis{};
        std::string style{};
    };

    enum class RuleValue
    {
        Inherit,
        Allow,
        Deny
    };
    enum class Rule
    {
        AllowSubrooms,
        Building
    };
    struct Tile {
        Terrain terrain = Terrain::Grass;
        bool active = true;
        int elevation = 0;
        std::string style{};
        bool operator==(const Tile&) const = default;
    };
    enum class VideoConnectionSource
    {
        Any,
        Activity,
        UserBroadcast
    };
    struct VideoConnection {
        int id;
        VideoConnectionSource source = VideoConnectionSource::Any;
        std::int64_t user_id = 0;
        std::vector<int> monitors{};
        bool operator==(const VideoConnection&) const = default;
    };
    struct MonitorGeometry {
        std::array<ScreenPoint, 4> corners;
        bool front;
        int stand_height;
    };
    struct Room {
        int id;
        std::string name;
        std::vector<Cell> polygon;
        RuleValue allow_subrooms = RuleValue::Inherit;
        RuleValue building = RuleValue::Inherit;
        bool voice = false;
        std::uint32_t color = 0x5865f2;
        int floor = 0;
        std::int64_t voice_channel_id = 0;
        int fill_opacity = 20;
        std::vector<VideoConnection> connections{};
        bool global = false;
        bool operator==(const Room&) const = default;
    };
    struct FloorBounds {
        Cell origin;
        int width, height;
        [[nodiscard]] bool valid() const;
        [[nodiscard]] static std::optional<FloorBounds> from_edges(int left, int top, int right, int bottom);
        bool operator==(const FloorBounds&) const = default;
    };
    struct FloorDocument {
        int level;
        std::vector<Tile> tiles;
        std::optional<FloorBounds> bounds = {}; // Absent in legacy documents: use floor zero bounds.
        bool operator==(const FloorDocument&) const = default;
    };
    struct SceneDocument {
        std::string id;
        int width;
        int height;
        Cell avatar;
        std::vector<Tile> tiles;
        std::vector<Object> objects;
        std::vector<Room> rooms;
        Cell origin{0, 0};
        Cell spawn{2, 7};
        std::vector<FloorDocument> floors;
        std::string style = "clay";
        std::shared_ptr<const Catalog> catalog;
        std::vector<Wall> walls;
        bool operator==(const SceneDocument&) const;
    };
} // namespace driscord::spaces
