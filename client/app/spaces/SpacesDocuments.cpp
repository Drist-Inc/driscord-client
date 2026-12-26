#include "spaces/SpacesDocuments.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <cmath>
#include <limits>

namespace spaces_documents {
    namespace {
        using namespace driscord::spaces;
        constexpr qint64 max_bytes = 16 * 1024 * 1024;
        QJsonArray cell(Cell value) { return {value.x, value.y}; }
        struct Reader {
            bool valid = true;
            int integer(const QJsonValue& value, int minimum, int maximum) {
                const double number = value.toDouble(NAN);
                if (!std::isfinite(number) || number != std::floor(number) || number < minimum || number > maximum) {
                    valid = false;
                    return minimum;
                }
                return static_cast<int>(number);
            }
            bool boolean(const QJsonValue& value) {
                valid = value.isBool() && valid;
                return value.toBool();
            }
            std::string string(const QJsonValue& value, int limit) {
                valid = value.isString() && value.toString().size() <= limit && valid;
                return value.toString().toStdString();
            }
            QJsonArray array(const QJsonValue& value, int limit) {
                valid = value.isArray() && value.toArray().size() <= limit && valid;
                return valid ? value.toArray() : QJsonArray{};
            }
            Cell point(const QJsonValue& value) {
                const auto pair = array(value, 2);
                valid = pair.size() == 2 && valid;
                if (pair.size() != 2)
                    return {0, 0};
                return {integer(pair.at(0), -1024, kMaxEdge), integer(pair.at(1), -1024, kMaxEdge)};
            }
        };
    } // namespace
    QByteArray encode(const Scenes& scenes) {
        QJsonArray spaces;
        for (const auto& scene : scenes) {
            const auto document = scene.document();
            QJsonArray tiles, objects, rooms, floors, walls;
            for (const auto& floor : document.floors) {
                QJsonArray floorTiles;
                for (const auto& tile : floor.tiles)
                    floorTiles.append(QJsonObject{{"terrain", static_cast<int>(tile.terrain)},
                                                  {"active", tile.active},
                                                  {"style",
                                                   tile.style.empty() ? QJsonValue(QJsonValue::Undefined)
                                                                      : QJsonValue(QString::fromStdString(tile.style))},
                                                  {"elevation", tile.elevation}});
                QJsonObject entry{{"level", floor.level}, {"tiles", floorTiles}};
                if (floor.bounds) {
                    entry.insert("origin", cell(floor.bounds->origin));
                    entry.insert("width", floor.bounds->width);
                    entry.insert("height", floor.bounds->height);
                }
                floors.append(entry);
            }
            for (const auto& tile : document.tiles)
                tiles.append(QJsonObject{{"terrain", static_cast<int>(tile.terrain)},
                                         {"active", tile.active},
                                         {"style",
                                          tile.style.empty() ? QJsonValue(QJsonValue::Undefined)
                                                             : QJsonValue(QString::fromStdString(tile.style))},
                                         {"elevation", tile.elevation}});
            for (const auto& wall : document.walls)
                walls.append(QJsonObject{{"id", wall.id},
                                         {"cell", cell(wall.cell)},
                                         {"floor", wall.cell.floor},
                                         {"axis", wall.axis},
                                         {"style",
                                          wall.style.empty() ? QJsonValue(QJsonValue::Undefined)
                                                             : QJsonValue(QString::fromStdString(wall.style))},
                                         {"finish_a", QString::fromStdString(wall.finish_a)},
                                         {"finish_b", QString::fromStdString(wall.finish_b)}});
            for (const auto& object : document.objects) {
                QJsonObject value{{"id", object.id},
                                  {"asset", static_cast<int>(object.asset)},
                                  {"blocks_avatars", object.blocks_avatars},
                                  {"mirrored", object.mirrored}};
                value.insert("door_open", object.door_open);
                if (!object.style.empty())
                    value.insert("style", QString::fromStdString(object.style));
                if (object.draw_priority != 0)
                    value.insert("draw_priority", object.draw_priority);
                if (object.asset == Asset::Monitor) {
                    value.insert("monitor_width", object.monitor_width);
                    value.insert("monitor_diagonal", object.monitor_diagonal);
                }
                if (const auto* ground = std::get_if<GroundPlacement>(&object.placement)) {
                    value.insert("kind", "ground");
                    value.insert("cell", cell(ground->cell));
                    value.insert("floor", ground->cell.floor);
                    value.insert("facing", static_cast<int>(ground->facing));
                } else if (const auto* mount = std::get_if<WallMount>(&object.placement)) {
                    value.insert("kind", "wall");
                    value.insert("wall_id", mount->wall);
                    value.insert("wall_side", mount->side);
                    value.insert("wall_offset", mount->offset);
                    value.insert("wall_height", mount->height);
                    value.insert("facing", 0);
                } else {
                    const auto& attachment = std::get<Attachment>(object.placement);
                    value.insert("kind", "attachment");
                    value.insert("parent", attachment.parent);
                    value.insert("slot", attachment.slot);
                    value.insert("facing", static_cast<int>(attachment.facing));
                }
                objects.append(value);
            }
            for (const auto& room : document.rooms) {
                QJsonArray polygon;
                for (auto point : room.polygon) polygon.append(cell(point));
                QJsonArray connections;
                for (const auto& connection : room.connections) {
                    QJsonArray monitors;
                    for (const auto id : connection.monitors) monitors.append(id);
                    QString source;
                    switch (connection.source) {
                        case VideoConnectionSource::Any:
                            source = QStringLiteral("any");
                            break;
                        case VideoConnectionSource::Activity:
                            source = QStringLiteral("activity");
                            break;
                        case VideoConnectionSource::UserBroadcast:
                            source = QStringLiteral("user");
                            break;
                    }
                    QJsonObject entry{{"id", connection.id}, {"source", source}, {"monitors", monitors}};
                    if (connection.source == VideoConnectionSource::UserBroadcast)
                        entry.insert("user_id", static_cast<qint64>(connection.user_id));
                    connections.append(entry);
                }
                rooms.append(QJsonObject{{"floor", room.floor},
                                         {"global", room.global},
                                         {"id", room.id},
                                         {"name", QString::fromStdString(room.name)},
                                         {"polygon", polygon},
                                         {"voice", room.voice},
                                         {"subrooms", static_cast<int>(room.allow_subrooms)},
                                         {"building", static_cast<int>(room.building)},
                                         {"color", static_cast<int>(room.color)},
                                         {"fill_opacity", room.fill_opacity},
                                         {"connections", connections}});
            }
            spaces.append(QJsonObject{{"id", QString::fromStdString(document.id)},
                                      {"origin", cell(document.origin)},
                                      {"width", document.width},
                                      {"height", document.height},
                                      {"avatar", cell(document.avatar)},
                                      {"avatar_floor", document.avatar.floor},
                                      {"spawn_floor", document.spawn.floor},
                                      {"floors", floors},
                                      {"spawn", cell(document.spawn)},
                                      {"tiles", tiles},
                                      {"objects", objects},
                                      {"walls", walls},
                                      {"rooms", rooms}});
        }
        return QJsonDocument(QJsonObject{{"format", "driscord-spaces"}, {"version", 8}, {"spaces", spaces}})
            .toJson(QJsonDocument::Compact);
    }
    std::expected<Scenes, QString> decode(const QByteArray& bytes) {
        const auto invalid = [] {
            return std::unexpected(
                QStringLiteral("Invalid or unsupported Spaces document. Current scenes were preserved."));
        };
        if (bytes.size() > max_bytes)
            return invalid();
        QJsonParseError error;
        const auto json = QJsonDocument::fromJson(bytes, &error);
        const auto root = json.object();
        if (error.error != QJsonParseError::NoError || !json.isObject() ||
            root.value("format") != QJsonValue("driscord-spaces") ||
            (root.value("version") != QJsonValue(1) && root.value("version") != QJsonValue(2) &&
             root.value("version") != QJsonValue(3) && root.value("version") != QJsonValue(4) &&
             root.value("version") != QJsonValue(5) && root.value("version") != QJsonValue(6) &&
             root.value("version") != QJsonValue(7) && root.value("version") != QJsonValue(8)))
            return invalid();
        const bool legacy = root.value("version") == QJsonValue(1);
        const bool properties = root.value("version").toInt() >= 3;
        Reader reader;
        const auto spaces = reader.array(root.value("spaces"), 3);
        if (spaces.size() != 3)
            return invalid();
        Scenes result{Scene::demonstration(false, "workshop"),
                      Scene::demonstration(true, "garden"),
                      Scene::demonstration(false, "quiet")};
        for (int index = 0; index < 3; ++index) {
            const auto value = spaces.at(index).toObject();
            SceneDocument document;
            document.id = reader.string(value.value("id"), 128);
            if (document.id != result[static_cast<std::size_t>(index)].id())
                return invalid();
            document.origin = legacy ? Cell{0, 0} : reader.point(value.value("origin"));
            document.width = reader.integer(value.value("width"), 1, kMaxExtent);
            document.height = reader.integer(value.value("height"), 1, kMaxExtent);
            document.avatar = reader.point(value.value("avatar"));
            if (value.contains("spawn"))
                document.spawn = reader.point(value.value("spawn"));
            if (value.contains("avatar_floor"))
                document.avatar.floor = reader.integer(value.value("avatar_floor"), -kMaxFloor, kMaxFloor);
            if (value.contains("spawn_floor"))
                document.spawn.floor = reader.integer(value.value("spawn_floor"), -kMaxFloor, kMaxFloor);
            if (value.contains("floors"))
                for (const auto& item : reader.array(value.value("floors"), 8)) {
                    const auto floor = item.toObject();
                    FloorDocument decoded{reader.integer(floor.value("level"), -kMaxFloor, kMaxFloor), {}};
                    if (floor.contains("origin") || floor.contains("width") || floor.contains("height"))
                        decoded.bounds = FloorBounds{reader.point(floor.value("origin")),
                                                     reader.integer(floor.value("width"), 1, kMaxExtent),
                                                     reader.integer(floor.value("height"), 1, kMaxExtent)};
                    for (const auto& value : reader.array(floor.value("tiles"), kMaxFloorTiles)) {
                        const auto tile = value.toObject();
                        decoded.tiles.push_back({static_cast<Terrain>(reader.integer(tile.value("terrain"), 0, 5)),
                                                 reader.boolean(tile.value("active")),
                                                 reader.integer(tile.value("elevation"), -4, 4),
                                                 tile.contains("style") ? reader.string(tile.value("style"), 48) : ""});
                    }
                    document.floors.push_back(std::move(decoded));
                }
            for (const auto& item : reader.array(value.value("tiles"), kMaxFloorTiles)) {
                const auto tile = item.toObject();
                document.tiles.push_back(
                    {static_cast<Terrain>(
                         reader.integer(tile.value("terrain"), 0, static_cast<int>(Terrain::NeonPink))),
                     reader.boolean(tile.value("active")),
                     reader.integer(tile.value("elevation"), -4, 4),
                     tile.contains("style") ? reader.string(tile.value("style"), 48) : ""});
            }
            if (value.contains("walls"))
                for (const auto& item : reader.array(value.value("walls"), 4096)) {
                    const auto wall = item.toObject();
                    auto at = reader.point(wall.value("cell"));
                    at.floor = reader.integer(wall.value("floor"), -4, 4);
                    document.walls.push_back({reader.integer(wall.value("id"), 1, std::numeric_limits<int>::max() - 1),
                                              at,
                                              reader.integer(wall.value("axis"), 0, 1),
                                              reader.string(wall.value("finish_a"), 48),
                                              reader.string(wall.value("finish_b"), 48),
                                              wall.contains("style") ? reader.string(wall.value("style"), 48) : ""});
                }
            for (const auto& item : reader.array(value.value("objects"), 1024)) {
                const auto object = item.toObject();
                const int id = reader.integer(object.value("id"), 1, std::numeric_limits<int>::max() - 1);
                const auto asset =
                    static_cast<Asset>(reader.integer(object.value("asset"), 0, static_cast<int>(Asset::Succulent)));
                const auto facing = static_cast<Facing>(reader.integer(object.value("facing"), 0, 3));
                if (object.value("kind") == QJsonValue("ground"))
                    document.objects.push_back(
                        {id,
                         asset,
                         GroundPlacement{[&] {
                                             auto point = reader.point(object.value("cell"));
                                             if (object.contains("floor"))
                                                 point.floor =
                                                     reader.integer(object.value("floor"), -kMaxFloor, kMaxFloor);
                                             return point;
                                         }(),
                                         facing}});
                else if (object.value("kind") == QJsonValue("attachment"))
                    document.objects.push_back(
                        {id,
                         asset,
                         Attachment{reader.integer(object.value("parent"), 1, std::numeric_limits<int>::max() - 1),
                                    reader.integer(object.value("slot"), 0, 2),
                                    facing}});
                else if (object.value("kind") == QJsonValue("wall"))
                    document.objects.push_back(
                        {id,
                         asset,
                         WallMount{reader.integer(object.value("wall_id"), 1, std::numeric_limits<int>::max() - 1),
                                   reader.integer(object.value("wall_side"), 0, 1),
                                   reader.integer(object.value("wall_offset"), 0, 16),
                                   reader.integer(object.value("wall_height"), 0, kWallHeight)}});
                else
                    reader.valid = false;
                if (properties && !document.objects.empty()) {
                    if (object.contains("door_open"))
                        document.objects.back().door_open = reader.boolean(object.value("door_open"));
                    document.objects.back().blocks_avatars = reader.boolean(object.value("blocks_avatars"));
                    document.objects.back().mirrored = reader.boolean(object.value("mirrored"));
                    if (object.contains("style"))
                        document.objects.back().style = reader.string(object.value("style"), 48);
                    if (object.contains("draw_priority"))
                        document.objects.back().draw_priority = reader.integer(object.value("draw_priority"), -1, 1);
                    if (object.contains("monitor_width"))
                        document.objects.back().monitor_width = reader.integer(object.value("monitor_width"), 2, 8);
                    if (object.contains("monitor_diagonal"))
                        document.objects.back().monitor_diagonal = reader.boolean(object.value("monitor_diagonal"));
                }
            }
            for (const auto& item : reader.array(value.value("rooms"), 257)) {
                const auto object = item.toObject();
                Room room;
                if (object.contains("global"))
                    room.global = reader.boolean(object.value("global"));
                if (object.contains("floor"))
                    room.floor = reader.integer(object.value("floor"), -kMaxFloor, kMaxFloor);
                room.id = reader.integer(object.value("id"), 1, std::numeric_limits<int>::max() - 1);
                room.name = reader.string(object.value("name"), 128);
                for (const auto& point : reader.array(object.value("polygon"), 64))
                    room.polygon.push_back(reader.point(point));
                room.voice = reader.boolean(object.value("voice"));
                room.allow_subrooms = static_cast<RuleValue>(reader.integer(object.value("subrooms"), 0, 2));
                room.building = static_cast<RuleValue>(reader.integer(object.value("building"), 0, 2));
                room.color = legacy ? std::uint32_t{0x5865f2}
                                    : static_cast<std::uint32_t>(reader.integer(object.value("color"), 0, 0xffffff));
                if (object.contains("fill_opacity"))
                    room.fill_opacity = reader.integer(object.value("fill_opacity"), 0, 100);
                else if (room.global)
                    room.fill_opacity = 0;
                if (object.contains("connections"))
                    for (const auto& entry : reader.array(object.value("connections"), 1024)) {
                        const auto encoded = entry.toObject();
                        VideoConnection connection{
                            reader.integer(encoded.value("id"), 1, std::numeric_limits<int>::max() - 1)};
                        const auto source = reader.string(encoded.value("source"), 8);
                        if (source == "any")
                            connection.source = VideoConnectionSource::Any;
                        else if (source == "activity")
                            connection.source = VideoConnectionSource::Activity;
                        else if (source == "user")
                            connection.source = VideoConnectionSource::UserBroadcast;
                        else
                            reader.valid = false;
                        if (encoded.contains("user_id")) {
                            const auto value = encoded.value("user_id");
                            connection.user_id = value.toInteger(-1);
                            if (!value.isDouble() || connection.user_id <= 0 ||
                                value.toDouble() != static_cast<double>(connection.user_id))
                                reader.valid = false;
                        }
                        for (const auto& id : reader.array(encoded.value("monitors"), 1024))
                            connection.monitors.push_back(reader.integer(id, 1, std::numeric_limits<int>::max() - 1));
                        room.connections.push_back(std::move(connection));
                    }
                document.rooms.push_back(std::move(room));
            }
            if (!reader.valid)
                return invalid();
            auto scene = Scene::from_document(std::move(document));
            if (!scene)
                return std::unexpected(QStringLiteral("Invalid scene: %1. Current scenes were preserved.")
                                           .arg(QString::fromUtf8(error_text(scene.error()))));
            result[static_cast<std::size_t>(index)] = std::move(*scene);
        }
        return result;
    }
    std::expected<void, QString> save(const QString& path, const QByteArray& bytes) {
        if (bytes.size() > max_bytes)
            return std::unexpected(QStringLiteral("Document exceeds the 16 MiB limit; existing save was preserved."));
        if (!QDir().mkpath(QFileInfo(path).absolutePath()))
            return std::unexpected(QStringLiteral("Could not create the save directory."));
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            return std::unexpected(QStringLiteral("Could not save: %1").arg(file.errorString()));
        return {};
    }
    std::expected<Scenes, QString> load(const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return std::unexpected(QStringLiteral("Could not open: %1").arg(file.errorString()));
        if (file.size() > max_bytes)
            return std::unexpected(QStringLiteral("Document exceeds the 16 MiB limit."));
        return decode(file.read(max_bytes + 1));
    }
} // namespace spaces_documents
