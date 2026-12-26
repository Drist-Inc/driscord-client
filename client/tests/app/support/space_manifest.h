#pragma once

#include "api/spaces/session/service.hpp"
#include "support/space_layout.hpp"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace test_support {
    inline QByteArray spaceManifest(const SpaceLayout& layout) {
        using namespace driscord::spaces;
        QJsonArray images, required, items, grounds;
        QSet<QString> hashes;
        const auto image = [&](QImage bitmap, double pivotX, double pivotY) {
            if (bitmap.isNull()) {
                bitmap = QImage(128, 112, QImage::Format_ARGB32);
                bitmap.fill(Qt::transparent);
            }
            bitmap = bitmap.scaled(bitmap.size() * 2);
            QByteArray bytes;
            QBuffer buffer(&bytes);
            buffer.open(QIODevice::WriteOnly);
            bitmap.save(&buffer, "PNG");
            const auto hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
            const auto root =
                QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/spaces/catalog/images";
            QDir().mkpath(root);
            QFile file(root + '/' + hash + ".png");
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
                qFatal("Could not prepare verified Space fixture cache");
            if (!hashes.contains(hash)) {
                hashes.insert(hash);
                images.append(QJsonObject{{"hash", hash}, {"bytes", bytes.size()}});
                required.append(hash);
            }
            return QJsonObject{{"hash", hash},
                               {"width", bitmap.width()},
                               {"height", bitmap.height()},
                               {"pivot_x", pivotX * 2},
                               {"pivot_y", pivotY * 2}};
        };
        const auto id = [](int asset, int width, bool diagonal) {
            return asset == 5 ? QString("fixture-monitor-%1-%2").arg(width).arg(diagonal)
                              : QString("fixture-item-%1").arg(asset);
        };
        for (int asset = 0; asset < 17; ++asset) {
            const bool monitor = asset == 5 || asset >= 10;
            const int width = asset < 10 ? 2 : 2 * (1 + (asset - 9) / 2);
            const bool diagonal = asset >= 10 && (asset % 2 == 0);
            const auto legacy = static_cast<Asset>(monitor ? 5 : asset);
            QJsonArray footprint, supports, fits, views;
            footprint.append(QJsonArray{0, 0});
            if (asset == 0)
                footprint.append(QJsonArray{1, 0});
            if (monitor)
                for (int i = 1; i < width; ++i) footprint.append(QJsonArray{i, diagonal ? i : 0});
            for (const auto& slot : support_slots(legacy))
                supports.append(QJsonObject{{"id", QString::fromStdString(slot.name)},
                                            {"kind", slot.computer ? "computer" : "decoration"},
                                            {"at", QJsonArray{slot.anchor.x, slot.anchor.y, slot.anchor.z}}});
            if (asset >= 2)
                fits.append(asset == 2 || monitor ? "computer" : "decoration");
            for (int facing = 0; facing < 4; ++facing) {
                const int frame = asset_appearance(legacy).frames == 1 ? 0 : facing;
                const auto sprite =
                    image(QImage(QString(":/spaces/%1-%2.png").arg(QString::fromUtf8(asset_name(legacy))).arg(frame)),
                          64,
                          96);
                QJsonArray screens;
                if (monitor) {
                    auto document = Scene::demonstration().document();
                    document.objects = {{1,
                                         Asset::Monitor,
                                         GroundPlacement{{0, 0}, static_cast<Facing>(facing)},
                                         true,
                                         false,
                                         width,
                                         diagonal}};
                    auto scene = Scene::from_document(document);
                    if (scene) {
                        const auto geometry = scene->monitor_geometry(1);
                        const auto anchor =
                            project({kSubcells / 2, kSubcells / 2, scene->elevation({0, 0}) * kHeightStep});
                        if (geometry && geometry->front) {
                            QJsonArray quad;
                            for (const auto& p : geometry->corners)
                                quad.append(QJsonArray{(p.x - anchor.x + 64) * 2, (p.y - anchor.y + 96) * 2});
                            screens.append(QJsonObject{{"id", "main"}, {"quad", quad}});
                        }
                    }
                }
                for (bool mirror : {false, true})
                    views.append(QJsonObject{{"variant", "default"},
                                             {"facing", facing},
                                             {"mirrored", mirror},
                                             {"image", sprite},
                                             {"screens", screens}});
            }
            items.append(QJsonObject{
                {"id", id(monitor ? 5 : asset, width, diagonal)},
                {"asset", asset},
                {"name", QString::fromUtf8(asset_name(legacy))},
                {"category", "fixture"},
                {"placement", asset == 2 || asset == 4 || (asset >= 6 && asset <= 9) ? "attachment" : "floor"},
                {"footprint", footprint},
                {"supports", supports},
                {"fits", fits},
                {"blocks_avatars", true},
                {"mirrorable", asset_appearance(legacy).mirrorable},
                {"monitor_width", monitor ? width : 0},
                {"monitor_diagonal", diagonal},
                {"views", views}});
        }
        for (int terrain = 0; terrain < 6; ++terrain) {
            const auto legacy = static_cast<Terrain>(terrain);
            QJsonArray patterns;
            QJsonObject preview;
            for (const auto& pattern : terrain_variants(legacy)) {
                preview =
                    image(QImage(QString(":/spaces/ground-%1.png").arg(QString::fromUtf8(pattern.texture))), 0, 0);
                patterns.append(QJsonObject{{"id", QString::fromUtf8(pattern.texture)},
                                            {"weight", pattern.weight},
                                            {"texture", preview}});
            }
            const auto appearance = terrain_appearance(legacy);
            grounds.append(QJsonObject{{"id", QString("fixture-ground-%1").arg(terrain)},
                                       {"terrain", terrain},
                                       {"name", QString::fromUtf8(terrain_name(legacy))},
                                       {"category", "ground"},
                                       {"thickness", appearance.thickness},
                                       {"pattern", terrain == 0 ? "random" : "fixed"},
                                       {"emissive", appearance.emissive},
                                       {"translucent", appearance.translucent},
                                       {"patterns", patterns},
                                       {"preview", preview}});
        }
        auto document =
            QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(layout.document))).object();
        auto objects = document["objects"].toArray();
        for (int i = 0; i < objects.size(); ++i) {
            auto object = objects[i].toObject();
            if (!object.contains("item_id"))
                object["item_id"] = id(object["asset"].toInt(),
                                       object.value("monitor_width").toInt(2),
                                       object["monitor_diagonal"].toBool());
            objects[i] = object;
        }
        document["objects"] = objects;
        return QJsonDocument(QJsonObject{{"revision", static_cast<qint64>(layout.revision)},
                                         {"document", document},
                                         {"catalog", "legacy-fixture"},
                                         {"style", "clay"},
                                         {"styles", QJsonArray{"clay"}},
                                         {"scale", 2},
                                         {"required", required},
                                         {"images", images},
                                         {"items", items},
                                         {"ground", grounds}})
            .toJson(QJsonDocument::Compact);
    }
    inline QByteArray spaceManifest(const QByteArray& layout) {
        const auto parsedJson = QJsonDocument::fromJson(layout).object();
        const auto parsed = driscord::api::parse<handlers::SpaceDocument>(
            QJsonDocument(parsedJson.value("document").toObject()).toJson(QJsonDocument::Compact).toStdString());
        const auto revision = parsedJson.value("revision").toInteger();
        return parsed ? spaceManifest(SpaceLayout{revision, *parsed}) : QByteArray{};
    }
} // namespace test_support
