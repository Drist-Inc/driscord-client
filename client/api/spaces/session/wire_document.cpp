#include "api/spaces/session/wire_document.hpp"
#include "api/spaces/scene/catalog.hpp"
#include "api/spaces/scene/scene.hpp"
#include <limits>
#include <utility>

namespace driscord::spaces {
    std::expected<SceneDocument, std::string> decode_document(const handlers::SpaceDocument& wire,
                                                              std::shared_ptr<const Catalog> catalog) {
        const auto invalid = [] {
            return std::unexpected(std::string{"The server returned an invalid Space layout."});
        };
        const auto cell = [](const auto& values) -> std::optional<Cell> {
            if (values.size() != 2 || values[0] < -1024 || values[0] > kMaxEdge || values[1] < -1024 ||
                values[1] > kMaxEdge)
                return {};
            return Cell{static_cast<int>(values[0]), static_cast<int>(values[1])};
        };
        auto origin = cell(wire.origin), avatar = cell(wire.avatar), spawn = cell(wire.spawn);
        if (!origin || !avatar || !spawn || wire.width < 1 || wire.width > kMaxExtent || wire.height < 1 ||
            wire.height > kMaxExtent || wire.tiles.size() > kMaxFloorTiles || wire.objects.size() > 1024 ||
            wire.rooms.size() > 257)
            return invalid();
        SceneDocument result;
        result.catalog = std::move(catalog);
        result.style = wire.style.value_or("clay");
        result.id = wire.id;
        result.origin = *origin;
        result.avatar = *spawn;
        result.spawn = *spawn;
        const auto validFloor = [](std::int64_t floor) { return floor >= -kMaxFloor && floor <= kMaxFloor; };
        if (!validFloor(wire.spawn_floor.value_or(0)) || !validFloor(wire.avatar_floor.value_or(0)))
            return invalid();
        result.spawn.floor = static_cast<int>(wire.spawn_floor.value_or(0));
        result.avatar.floor = result.spawn.floor;
        if (wire.floors) {
            if (wire.floors->size() > 8)
                return invalid();
            for (const auto& floor : *wire.floors) {
                if (!validFloor(floor.level) || floor.tiles.size() > kMaxFloorTiles)
                    return invalid();
                FloorDocument decoded{static_cast<int>(floor.level), {}};
                if (floor.origin || floor.width || floor.height) {
                    if (!floor.origin || !floor.width || !floor.height)
                        return invalid();
                    const auto at = cell(*floor.origin);
                    if (!at || *floor.width < 1 || *floor.width > kMaxExtent || *floor.height < 1 ||
                        *floor.height > kMaxExtent)
                        return invalid();
                    decoded.bounds = FloorBounds{*at, static_cast<int>(*floor.width), static_cast<int>(*floor.height)};
                }
                for (const auto& tile : floor.tiles) {
                    if (tile.terrain < 0 || tile.terrain > (result.catalog ? 4095 : 5) || tile.elevation < -4 ||
                        tile.elevation > 4)
                        return invalid();
                    decoded.tiles.push_back({static_cast<Terrain>(tile.terrain),
                                             tile.active,
                                             static_cast<int>(tile.elevation),
                                             tile.style.value_or("")});
                }
                result.floors.push_back(std::move(decoded));
            }
        }
        result.width = static_cast<int>(wire.width);
        result.height = static_cast<int>(wire.height);
        for (const auto& item : wire.tiles) {
            if (item.terrain < 0 || item.terrain > (result.catalog ? 4095 : static_cast<int>(Terrain::NeonPink)) ||
                item.elevation < -4 || item.elevation > 4)
                return invalid();
            result.tiles.push_back({static_cast<Terrain>(item.terrain),
                                    item.active,
                                    static_cast<int>(item.elevation),
                                    item.style.value_or("")});
        }
        if (wire.walls) {
            if (wire.walls->size() > 4096)
                return invalid();
            for (const auto& item : *wire.walls) {
                auto at = cell(item.cell);
                if (!at || !validFloor(item.floor) || item.id < 1 || item.id >= std::numeric_limits<int>::max() ||
                    item.axis < 0 || item.axis > 1)
                    return invalid();
                at->floor = static_cast<int>(item.floor);
                result.walls.push_back({static_cast<int>(item.id),
                                        *at,
                                        static_cast<int>(item.axis),
                                        item.finish_a,
                                        item.finish_b,
                                        item.style.value_or("")});
            }
        }
        for (const auto& item : wire.objects) {
            if (item.id < 1 || item.id >= std::numeric_limits<int>::max() || item.asset < 0 ||
                item.asset > (result.catalog ? 4095 : static_cast<int>(Asset::Succulent)) || item.facing < 0 ||
                item.facing > 3)
                return invalid();
            Object object{static_cast<int>(item.id), static_cast<Asset>(item.asset), GroundPlacement{}};
            object.item_id = item.item_id.value_or("");
            object.blocks_avatars = item.blocks_avatars.value_or(true);
            object.mirrored = item.mirrored.value_or(false);
            if (item.draw_priority.value_or(0) < -1 || item.draw_priority.value_or(0) > 1)
                return invalid();
            object.style = item.style.value_or("");
            object.draw_priority = static_cast<int>(item.draw_priority.value_or(0));
            object.monitor_width = static_cast<int>(item.monitor_width.value_or(2));
            object.monitor_diagonal = item.monitor_diagonal.value_or(false);
            object.door_open = item.door_open.value_or(false);
            if (item.kind == handlers::SpaceObjectKind::Ground) {
                if (!item.cell || item.parent || item.slot)
                    return invalid();
                auto position = cell(*item.cell);
                if (!position)
                    return invalid();
                if (!validFloor(item.floor.value_or(0)))
                    return invalid();
                position->floor = static_cast<int>(item.floor.value_or(0));
                object.placement = GroundPlacement{*position, static_cast<Facing>(item.facing)};
            } else if (item.kind == handlers::SpaceObjectKind::Attachment) {
                if (item.cell || !item.parent || !item.slot || *item.parent < 1 ||
                    *item.parent >= std::numeric_limits<int>::max() || *item.slot < 0 ||
                    *item.slot > (result.catalog ? 15 : 2))
                    return invalid();
                object.placement = Attachment{static_cast<int>(*item.parent),
                                              static_cast<int>(*item.slot),
                                              static_cast<Facing>(item.facing)};
            } else if (item.kind == handlers::SpaceObjectKind::Wall) {
                if (!item.wall_id || item.cell || item.parent || item.slot || *item.wall_id < 1 ||
                    *item.wall_id >= std::numeric_limits<int>::max() || item.wall_side.value_or(1) < 0 ||
                    item.wall_side.value_or(1) > 1 || item.wall_offset.value_or(8) < 0 ||
                    item.wall_offset.value_or(8) > 16 || item.wall_height.value_or(0) < 0 ||
                    item.wall_height.value_or(0) > kWallHeight)
                    return invalid();
                object.placement = WallMount{static_cast<int>(*item.wall_id),
                                             static_cast<int>(item.wall_side.value_or(1)),
                                             static_cast<int>(item.wall_offset.value_or(8)),
                                             static_cast<int>(item.wall_height.value_or(0))};
            } else
                return invalid();
            result.objects.push_back(std::move(object));
        }
        for (const auto& item : wire.rooms) {
            if (item.id < 1 || item.id >= std::numeric_limits<int>::max() || item.subrooms < 0 || item.subrooms > 2 ||
                item.building < 0 || item.building > 2 || item.color < 0 || item.color > 0xffffff ||
                item.polygon.size() > 64)
                return invalid();
            Room room;
            if (!validFloor(item.floor.value_or(0)))
                return invalid();
            room.floor = static_cast<int>(item.floor.value_or(0));
            room.global = item.global.value_or(false);
            room.id = static_cast<int>(item.id);
            room.name = item.name;
            room.voice = item.voice;
            room.voice_channel_id = item.voice_channel_id ? item.voice_channel_id->value : 0;
            room.allow_subrooms = static_cast<RuleValue>(item.subrooms);
            room.building = static_cast<RuleValue>(item.building);
            const auto opacity = item.fill_opacity.value_or(item.global.value_or(false) ? 0 : 20);
            if (opacity < 0 || opacity > 100)
                return invalid();
            room.fill_opacity = static_cast<int>(opacity);
            room.color = static_cast<std::uint32_t>(item.color);
            if (item.connections) {
                if (item.connections->size() > 1024)
                    return invalid();
                for (const auto& encoded : *item.connections) {
                    if (encoded.id < 1 || encoded.id >= std::numeric_limits<int>::max() ||
                        encoded.monitors.size() > 1024)
                        return invalid();
                    VideoConnection connection{static_cast<int>(encoded.id)};
                    switch (encoded.source) {
                        case handlers::SpaceRoomConnectionSource::Unknown:
                            return invalid();
                        case handlers::SpaceRoomConnectionSource::Any:
                            connection.source = VideoConnectionSource::Any;
                            break;
                        case handlers::SpaceRoomConnectionSource::Activity:
                            connection.source = VideoConnectionSource::Activity;
                            break;
                        case handlers::SpaceRoomConnectionSource::User:
                            connection.source = VideoConnectionSource::UserBroadcast;
                            break;
                    }
                    connection.user_id = encoded.user_id ? encoded.user_id->value : 0;
                    for (const auto id : encoded.monitors) {
                        if (id < 1 || id >= std::numeric_limits<int>::max())
                            return invalid();
                        connection.monitors.push_back(static_cast<int>(id));
                    }
                    room.connections.push_back(std::move(connection));
                }
            }
            for (const auto& point : item.polygon) {
                const auto position = cell(point);
                if (!position)
                    return invalid();
                room.polygon.push_back(*position);
            }
            result.rooms.push_back(std::move(room));
        }
        auto checked = Scene::from_document(std::move(result));
        if (!checked)
            return invalid();
        auto document = checked->document();
        if (const auto& catalog = document.catalog) {
            for (const auto& object : document.objects)
                if (!catalog->downloaded(object.asset, object.style))
                    return invalid();
            if (!catalog->walls_downloaded(document))
                return invalid();
            for (const auto& tile : document.tiles)
                if (tile.active && !catalog->downloaded(tile.terrain, tile.style))
                    return invalid();
            for (const auto& floor : document.floors)
                for (const auto& tile : floor.tiles)
                    if (tile.active && !catalog->downloaded(tile.terrain, tile.style))
                        return invalid();
        }
        return document;
    }

    handlers::SpaceDocument encode_document(const SceneDocument& document) {
        handlers::SpaceDocument result;
        result.style = document.style;
        result.id = document.id;
        result.origin = {document.origin.x, document.origin.y};
        result.width = document.width;
        result.height = document.height;
        result.avatar = {document.spawn.x, document.spawn.y};
        result.spawn = {document.spawn.x, document.spawn.y};
        if (document.spawn.floor)
            result.spawn_floor = result.avatar_floor = document.spawn.floor;
        if (!document.floors.empty()) {
            result.floors.emplace();
            for (const auto& floor : document.floors) {
                handlers::SpaceFloor encoded;
                encoded.level = floor.level;
                if (floor.bounds) {
                    encoded.origin = std::vector<std::int64_t>{floor.bounds->origin.x, floor.bounds->origin.y};
                    encoded.width = floor.bounds->width;
                    encoded.height = floor.bounds->height;
                }
                for (const auto& tile : floor.tiles)
                    encoded.tiles.push_back({.style = tile.style.empty() ? std::nullopt : std::optional{tile.style},
                                             .terrain = static_cast<int>(tile.terrain),
                                             .active = tile.active,
                                             .elevation = tile.elevation});
                result.floors->push_back(std::move(encoded));
            }
        }
        for (const auto& item : document.tiles) {
            handlers::SpaceTile tile;
            if (!item.style.empty())
                tile.style = item.style;
            tile.terrain = static_cast<int>(item.terrain);
            tile.active = item.active;
            tile.elevation = item.elevation;
            result.tiles.push_back(std::move(tile));
        }
        if (!document.walls.empty()) {
            result.walls.emplace();
            for (const auto& value : document.walls) {
                handlers::SpaceWall wall;
                wall.id = value.id;
                wall.cell = {value.cell.x, value.cell.y};
                wall.floor = value.cell.floor;
                wall.axis = value.axis;
                if (!value.style.empty())
                    wall.style = value.style;
                wall.finish_a = value.finish_a;
                wall.finish_b = value.finish_b;
                result.walls->push_back(std::move(wall));
            }
        }
        for (const auto& item : document.objects) {
            handlers::SpaceObject object;
            object.id = item.id;
            object.asset = static_cast<int>(item.asset);
            if (!item.item_id.empty())
                object.item_id = item.item_id;
            object.blocks_avatars = item.blocks_avatars;
            object.mirrored = item.mirrored;
            if (!item.style.empty())
                object.style = item.style;
            if (item.draw_priority != 0)
                object.draw_priority = item.draw_priority;
            object.door_open = item.door_open;
            if (item.asset == Asset::Monitor) {
                object.monitor_width = item.monitor_width;
                object.monitor_diagonal = item.monitor_diagonal;
            }
            if (const auto* ground = std::get_if<GroundPlacement>(&item.placement)) {
                object.kind = handlers::SpaceObjectKind::Ground;
                if (ground->cell.floor)
                    object.floor = ground->cell.floor;
                object.cell = std::vector<std::int64_t>{ground->cell.x, ground->cell.y};
                object.facing = static_cast<int>(ground->facing);
            } else if (const auto* mount = std::get_if<WallMount>(&item.placement)) {
                object.kind = handlers::SpaceObjectKind::Wall;
                object.wall_id = mount->wall;
                object.wall_side = mount->side;
                object.wall_offset = mount->offset;
                object.wall_height = mount->height;
                object.facing = 0;
            } else {
                const auto& attachment = std::get<Attachment>(item.placement);
                object.kind = handlers::SpaceObjectKind::Attachment;
                object.parent = attachment.parent;
                object.slot = attachment.slot;
                object.facing = static_cast<int>(attachment.facing);
            }
            result.objects.push_back(std::move(object));
        }
        for (const auto& item : document.rooms) {
            handlers::SpaceRoom room;
            if (item.floor)
                room.floor = item.floor;
            room.id = item.id;
            room.name = item.name;
            room.global = item.global;
            room.voice = item.voice;
            if (item.voice_channel_id > 0)
                room.voice_channel_id = handlers::ChannelId{item.voice_channel_id};
            room.subrooms = static_cast<int>(item.allow_subrooms);
            room.building = static_cast<int>(item.building);
            room.color = item.color;
            room.fill_opacity = item.fill_opacity;
            if (!item.connections.empty()) {
                room.connections.emplace();
                for (const auto& connection : item.connections) {
                    handlers::SpaceRoomConnection encoded;
                    encoded.id = connection.id;
                    switch (connection.source) {
                        case VideoConnectionSource::Any:
                            encoded.source = handlers::SpaceRoomConnectionSource::Any;
                            break;
                        case VideoConnectionSource::Activity:
                            encoded.source = handlers::SpaceRoomConnectionSource::Activity;
                            break;
                        case VideoConnectionSource::UserBroadcast:
                            encoded.source = handlers::SpaceRoomConnectionSource::User;
                            break;
                    }
                    if (connection.source == VideoConnectionSource::UserBroadcast)
                        encoded.user_id = handlers::UserId{connection.user_id};
                    for (const auto id : connection.monitors) encoded.monitors.push_back(id);
                    room.connections->push_back(std::move(encoded));
                }
            }
            for (const auto& point : item.polygon) room.polygon.push_back({point.x, point.y});
            result.rooms.push_back(std::move(room));
        }
        return result;
    }
} // namespace driscord::spaces
