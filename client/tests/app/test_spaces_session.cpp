#include "activities/Activities.h"
#include "api/spaces/session/service.hpp"
#include "api/spaces/session/wire_changes.hpp"
#include "api/spaces/session/wire_document.hpp"
#include "calls/Call.h"
#include "data/Messages.h"
#include "session/Session.h"
#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceCanvas.h"
#include "spaces/SpaceEditSession.h"
#include "spaces/SpacesDocuments.h"
#include "spaces/SpacesScene.h"
#include "support/session_harness.h"
#include "support/space_manifest.h"

#include <QCoreApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTranslator>
#include <algorithm>
#include <cmath>
#include <map>

namespace {
    using namespace driscord::spaces;
    QPointF center(Cell cell) {
        const auto point = project({cell.x * kSubcells + kSubcells / 2, cell.y * kSubcells + kSubcells / 2, 0});
        return {point.x, point.y};
    }
    QPointF corner(Cell cell) {
        const auto point = project({cell.x * kSubcells, cell.y * kSubcells, 0});
        return {point.x, point.y};
    }
    bool requested(const test_support::SessionHarness& h, const QByteArray& path) {
        return std::ranges::any_of(h.http.requests(),
                                   [&path](const auto& request) { return request.path.split('?').front() == path; });
    }
    std::optional<test_support::SpaceLayout> parseSpaceLayout(const QByteArray& bytes) {
        const auto json = QJsonDocument::fromJson(bytes).object();
        const auto document = driscord::api::parse<handlers::SpaceDocument>(
            QJsonDocument(json.value("document").toObject()).toJson(QJsonDocument::Compact).toStdString());
        if (!document)
            return {};
        return test_support::SpaceLayout{json.value("revision").toInteger(), *document};
    }
    QByteArray serializeSpaceLayout(const test_support::SpaceLayout& layout) {
        const auto document =
            QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(layout.document))).object();
        return QJsonDocument(QJsonObject{{"revision", static_cast<qint64>(layout.revision)}, {"document", document}})
            .toJson(QJsonDocument::Compact);
    }
    std::optional<SceneDocument> editedDocument(const test_support::SessionHarness& h,
                                                const test_support::HttpRequest& request) {
        if (!h.session)
            return {};
        const auto batch = driscord::api::parse<handlers::SpaceEditRequest>(request.body.toStdString());
        const auto stored = parseSpaceLayout(h.session->property("spaceFixtureBaseline").toByteArray());
        if (!batch || !stored)
            return {};
        auto draft = decode_document(stored->document);
        if (!draft)
            return {};
        for (const auto& operation : batch->operations) {
            if (operation.changes) {
                auto next = apply_wire_changes(*draft, *operation.changes);
                if (!next)
                    return {};
                draft = std::move(*next);
            }
            if (operation.kind == handlers::SpaceEditOperationKind::RotateObject) {
                if (!operation.object_id)
                    return {};
                auto scene = Scene::from_document(*draft);
                if (!scene || !scene->turn(static_cast<int>(*operation.object_id)))
                    return {};
                draft = scene->document();
            }
        }
        return *draft;
    }
    void setSpaceHandler(test_support::SessionHarness& h,
                         std::function<test_support::HttpResponse(const test_support::HttpRequest&)> handler) {
        h.http.setHandler([&h,
                           handler = std::move(handler),
                           saved = std::optional<test_support::SpaceLayout>{},
                           savedManifestPath = QByteArray{}](const auto& request) mutable {
            const bool command = request.path.endsWith("/space/commands");
            const bool preview = request.path.endsWith("/space/preview");
            std::optional<handlers::SpaceEditRequest> batch;
            std::optional<SceneDocument> baseline;
            std::optional<SceneDocument> resultDocument;
            if (command || preview) {
                auto parsed = driscord::api::parse<handlers::SpaceEditRequest>(request.body.toStdString());
                if (!parsed || !h.session)
                    return test_support::HttpResponse{.status = 422};
                batch = *parsed;
                auto stored = parseSpaceLayout(h.session->property("spaceFixtureBaseline").toByteArray());
                if (!stored)
                    return test_support::HttpResponse{.status = 422};
                auto decoded = decode_document(stored->document);
                if (!decoded)
                    return test_support::HttpResponse{.status = 422};
                baseline = *decoded;
                auto draft = *baseline;
                for (const auto& operation : batch->operations) {
                    if (operation.changes) {
                        auto next = apply_wire_changes(draft, *operation.changes);
                        if (!next)
                            return test_support::HttpResponse{.status = 422};
                        draft = std::move(*next);
                    }
                    if (operation.kind == handlers::SpaceEditOperationKind::RotateObject) {
                        if (!operation.object_id)
                            return test_support::HttpResponse{.status = 422};
                        const auto id = static_cast<int>(*operation.object_id);
                        auto scene = Scene::from_document(draft);
                        if (!scene || !scene->turn(id))
                            return test_support::HttpResponse{.status = 409};
                        draft = scene->document();
                    }
                }
                resultDocument = std::move(draft);
            }
            auto response = handler(request);
            if (request.method == "GET" && request.path.split('?').front() == savedManifestPath && saved &&
                response.status == 200)
                response.body = test_support::spaceManifest(*saved);
            if (h.session && response.status == 200) {
                const auto json = QJsonDocument::fromJson(response.body).object();
                if (request.method == "GET" && request.path.endsWith("/space/manifest")) {
                    const auto full = QJsonDocument(QJsonObject{{"revision", json.value("revision")},
                                                                {"document", json.value("document")}})
                                          .toJson(QJsonDocument::Compact);
                    h.session->setProperty("spaceFixtureBaseline", full);
                }
            }
            if ((command || preview) && batch && baseline && resultDocument &&
                (response.status == 200 || response.status == 404)) {
                const auto json = QJsonDocument::fromJson(response.body).object();
                if (response.status == 404 || !json.contains("base_revision")) {
                    const auto revision = batch->revision + (command ? 1 : 0);
                    const handlers::SpaceLayoutPatch patch{.base_revision = batch->revision,
                                                           .revision = revision,
                                                           .catalog = batch->catalog,
                                                           .changes =
                                                               encode_changes(difference(*baseline, *resultDocument)),
                                                           .navigation = {}};
                    response = {.body = QByteArray::fromStdString(driscord::api::write(patch)),
                                .delayMs = response.delayMs};
                }
                if (command) {
                    saved = test_support::SpaceLayout{.revision = batch->revision + 1,
                                                      .document = encode_document(*resultDocument)};
                    savedManifestPath =
                        request.path.left(request.path.lastIndexOf("/space/commands")) + "/space/manifest";
                    if (h.session) {
                        h.session->setProperty("spaceFixtureBaseline", serializeSpaceLayout(*saved));
                    }
                }
            }
            return response;
        });
    }
    bool openSpace(test_support::SessionHarness& h,
                   bool voice = true,
                   bool enter = true,
                   bool monitor = false,
                   const SceneDocument* custom = nullptr) {
        auto scene = Scene::demonstration();
        if (custom) {
            auto configured = Scene::from_document(*custom);
            if (!configured)
                return false;
            scene = std::move(*configured);
        } else {
            // Existing room identities are deliberately retained in this legacy layout fixture.
            auto legacy = scene.document();
            legacy.rooms = {{1, "Hall", {{0, 0}, {4, 0}, {4, 5}, {0, 5}}}};
            if (monitor)
                legacy.rooms.push_back({2, "Side room", {{4, 0}, {7, 0}, {7, 5}, {4, 5}}});
            auto normalized = Scene::from_document(std::move(legacy));
            if (!normalized)
                return false;
            scene = std::move(*normalized);
            const int id = scene.room_at({0, 1});
            auto room = *scene.room(id);
            room.voice = voice;
            room.voice_channel_id = voice ? 1200 + room.id : 0;
            if (!scene.update_room(room))
                return false;
            if (monitor) {
                const auto object = scene.place(Asset::Monitor, {6, 7});
                const auto connection = scene.add_video_connection(id, VideoConnectionSource::Any, 0);
                if (!object || !connection || !scene.set_video_connection_monitor(id, *connection, *object, true))
                    return false;
            }
        }
        const auto layout = test_support::SpaceLayout{.revision = 1, .document = encode_document(scene.document())};
        setSpaceHandler(h, [&h, layout](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/channels/12/space/manifest" && request.method == "GET")
                return {.body = test_support::spaceManifest(layout)};
            if (request.path.endsWith("/space/enter"))
                return {
                    .body =
                        R"({"occupancy_revision":1,"occupants":[{"user_id":42,"cell":[0,1],"room_id":1},{"user_id":7,"cell":[1,4],"room_id":1,"voice":"deafened"},{"user_id":8,"cell":[8,7],"room_id":0,"voice":"muted"}]})"};
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            if (request.path.endsWith("/space/occupancy"))
                return {.body = R"({"occupancy_revision":2,"occupants":[]})"};
            return h.respond(request);
        });
        if (!h.ready())
            return false;
        auto document = h.documents.value(1);
        auto channel = test_support::channel(12, "Studio", handlers::ChannelKind::Space);
        document.channels.push_back(channel);
        document.channels.push_back(test_support::channel(13, "chat", handlers::ChannelKind::Text));
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        if (!QTest::qWaitFor(
                [&] {
                    return h.directory()->core().channel(handlers::ChannelId{12}) &&
                           h.directory()->spaceChannels().size() == (h.directory()->spacesEnabled() ? 1 : 0);
                },
                test_support::kHarnessWaitMs))
            return false;
        h.directory()->selectChannel(12);
        if (!enter)
            return true;
        h.session->joinSpace(1, 12);
        return QTest::qWaitFor([&] { return !h.session->spaceScene()->members().isEmpty(); },
                               test_support::kHarnessWaitMs);
    }
} // namespace

class TestSpacesSession : public QObject {
    Q_OBJECT
private slots:
    void wallDrawStrokesStayOnOneLine_data() {
        QTest::addColumn<int>("orientation");
        QTest::addColumn<int>("axis");
        for (int orientation = 0; orientation < 4; ++orientation)
            for (int axis = 0; axis < 2; ++axis)
                QTest::addRow("camera-%d-axis-%d", orientation, axis) << orientation << axis;
    }

    void wallDrawStrokesStayOnOneLine() {
        QFETCH(int, orientation);
        QFETCH(int, axis);
        const auto facing = static_cast<Facing>(orientation);
        const bool alongX = axis == 0;
        const auto cellAt = [&](int along) { return alongX ? Cell{along, 3} : Cell{3, along}; };
        const auto pointAt = [&](int along) {
            const auto cell = cellAt(along);
            const auto point = project({cell.x * kSubcells + (alongX ? kSubcells / 2 : 0),
                                        cell.y * kSubcells + (alongX ? 0 : kSubcells / 2),
                                        0},
                                       facing);
            return QPointF(point.x, point.y);
        };

        auto document = Scene::demonstration().document();
        document.walls = {{1, cellAt(3), axis, "wall-brick", "wall-brick"},
                          {2, cellAt(5), axis, "wall-planks", "wall-planks"},
                          {3, cellAt(6), 1 - axis}};
        SpacesScene view(nullptr, false);
        view.configureLive("Wall drawing", true);
        view.editor()->setLiveLayout(document);
        view.editor()->setEditing(true);
        view.canvas()->setCameraOrientation(orientation);
        view.canvas()->setWallMode(SpaceCanvas::WallMode::ShowAllWalls);
        view.editor()->setTool(SpaceEditSession::Tool::DrawWalls);

        view.editor()->beginStroke(pointAt(3));
        view.editor()->continueStroke(pointAt(3) + QPointF(0, kTileHeight));
        QCOMPARE(view.editor()->document().walls.size(), document.walls.size());
        view.editor()->continueStroke(pointAt(7) + QPointF(0, kTileHeight));
        view.editor()->continueStroke(pointAt(2));
        view.editor()->endStroke();

        const auto walls = view.editor()->document().walls;
        QCOMPARE(walls.size(), document.walls.size() + 4);
        for (const auto& existing : document.walls) QVERIFY(std::ranges::find(walls, existing) != walls.end());
        for (int along = 2; along <= 7; ++along)
            QVERIFY(std::ranges::any_of(walls, [&](const Wall& wall) {
                return wall.axis == axis && wall.cell == cellAt(along);
            }));
        QVERIFY(view.editor()->canUndo());
        view.editor()->undoEdit();
        QVERIFY(view.editor()->document().walls == document.walls);
        view.editor()->redoEdit();
        QVERIFY(view.editor()->document().walls == walls);
    }

    void continuousWallsOmitInternalEndCaps() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        document.walls = {{1, {3, 3}, 0}};
        SpacesScene scene(nullptr, false);
        scene.configureLive("Wall join", false);
        scene.canvas()->setCameraOrientation(0);
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::ShowAllWalls);
        scene.editor()->setLiveLayout(document);
        const auto exposedEnd = scene.canvas()->wallSurfaces().front().toMap();
        const auto ground = scene.canvas()->tiles();
        const auto support = std::ranges::find_if(ground, [](const QVariant& value) {
            const auto tile = value.toMap();
            return tile.value("cellX").toInt() == 3 && tile.value("cellY").toInt() == 3;
        });
        QVERIFY(support != ground.end());
        QVERIFY(exposedEnd.value("depth").toDouble() > support->toMap().value("depth").toDouble());
        document.walls.push_back({2, {4, 3}, 0});
        scene.editor()->setLiveLayout(document);
        const auto joined = scene.canvas()->wallSurfaces().front().toMap();
        QCOMPARE(joined.value("width"), exposedEnd.value("width"));
        QVERIFY(joined.value("source") != exposedEnd.value("source"));
        QCOMPARE(scene.canvas()->wallSurfaces().back().toMap().value("source"), exposedEnd.value("source"));

        const auto foreground = std::ranges::find_if(ground, [](const QVariant& value) {
            const auto tile = value.toMap();
            return tile.value("cellX").toInt() == 4 && tile.value("cellY").toInt() == 3;
        });
        QVERIFY(foreground != ground.end());
        QVERIFY(exposedEnd.value("depth").toDouble() < foreground->toMap().value("depth").toDouble());
    }

    void wallCornersJoinBothVisibleFacesWithoutAnEndCap() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        SpacesScene scene(nullptr, false);
        scene.configureLive("Wall corners", false);
        scene.canvas()->setCameraOrientation(0);
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::ShowAllWalls);
        const QColor face("#d7d3ca");
        for (bool near : {true, false}) {
            document.walls = near ? std::vector<Wall>{{1, {3, 4}, 0}, {2, {4, 3}, 1}}
                                  : std::vector<Wall>{{1, {4, 4}, 0}, {2, {4, 4}, 1}};
            scene.editor()->setLiveLayout(document);
            const auto records = scene.canvas()->wallSurfaces();
            QCOMPARE(records.size(), near ? 4 : 2);
            std::vector<std::pair<QPointF, QImage>> surfaces;
            for (const auto& value : records) {
                const auto wall = value.toMap();
                const auto image = space_view::resourceImage(wall.value("source").toString().toStdString());
                QVERIFY(!image.isNull());
                surfaces.emplace_back(QPointF(wall.value("x").toDouble(), wall.value("y").toDouble()), image);
            }
            for (const double y : {64.25, 100.25})
                for (const double x : {-1.25, -.25, .25, 1.25}) {
                    int covered = 0;
                    for (const auto& [anchor, image] : surfaces) {
                        const auto point = (QPointF(x, y) - anchor) * 2;
                        const QPoint pixel(std::floor(point.x()), std::floor(point.y()));
                        if (!image.rect().contains(pixel) || !qAlpha(image.pixel(pixel)))
                            continue;
                        ++covered;
                        QCOMPARE(image.pixel(pixel), (y < 66 ? face.lighter(110) : face).rgba());
                    }
                    QCOMPARE(covered, 1);
                }
        }
    }

    void wallCornerFootDrawsOverItsLevelDiagonalTile() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        SpacesScene scene(nullptr, false);
        scene.configureLive("Wall corner foot", false);
        for (int orientation = 0; orientation < 4; ++orientation) {
            const auto camera = static_cast<Facing>(orientation);
            const auto viewX = rotated({1, 0, 0}, camera), viewY = rotated({0, 1, 0}, camera);
            const bool positiveX = viewX.x + viewX.y > 0, positiveY = viewY.x + viewY.y > 0;
            document.walls = {{1, {positiveX ? 3 : 4, 4}, 0}, {2, {4, positiveY ? 3 : 4}, 1}};
            const Cell foreground{positiveX ? 4 : 3, positiveY ? 4 : 3};
            scene.canvas()->setCameraOrientation(orientation);
            scene.editor()->setLiveLayout(document);
            const auto ground = scene.canvas()->tiles();
            const auto tile = std::ranges::find_if(ground, [&](const QVariant& value) {
                const auto record = value.toMap();
                return record.value("cellX").toInt() == foreground.x && record.value("cellY").toInt() == foreground.y;
            });
            QVERIFY(tile != ground.end());
            const double depth = tile->toMap().value("depth").toDouble();
            const auto vertex = project({4 * kSubcells, 4 * kSubcells, 0}, camera);
            for (auto mode : {SpaceCanvas::WallMode::ShowAllWalls, SpaceCanvas::WallMode::ShowLowWalls}) {
                scene.canvas()->setWallMode(mode);
                for (double x : {-.5, .5})
                    QVERIFY(scene.canvas()->wallOccludes(QPointF(vertex.x + x, vertex.y + 1), depth, 0));
                QCOMPARE(scene.canvas()->wallSurfaces().size(), 4);
            }

            auto raised = Scene::from_document(document);
            QVERIFY(raised);
            QVERIFY(raised->set_elevation(foreground, 2));
            scene.editor()->setLiveLayout(raised->document());
            QCOMPARE(scene.canvas()->wallSurfaces().size(), 2);
        }
    }

    void wallCutawaysFollowEveryAvatarAndRestoreWithoutRebuildingTheCanvas() {
        auto document = Scene::demonstration(false, "cutaway").document();
        document.objects.clear();
        document.rooms.clear();
        document.walls.clear();
        document.avatar = {0, 9};
        int id = 1;
        for (int x = 3; x < 7; ++x) {
            document.walls.push_back({id++, {x, 3}, 0});
            document.walls.push_back({id++, {x, 7}, 0});
        }
        for (int y = 3; y < 7; ++y) {
            document.walls.push_back({id++, {3, y}, 1});
            document.walls.push_back({id++, {7, y}, 1});
        }
        SpacesScene scene(nullptr, false);
        scene.configureLive("Cutaway", true);
        scene.editor()->setLiveLayout(document);
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::CutawayWalls);
        const auto shortened = [&] {
            QSet<int> result;
            for (const auto& value : scene.canvas()->wallSurfaces()) {
                const auto wall = value.toMap();
                if (wall.value("short").toBool())
                    result.insert(wall.value("wallId").toInt());
            }
            return result;
        };
        QCOMPARE(shortened().size(), 0);
        QSignalSpy canvas(scene.canvas(), &SpaceCanvas::renderChanged);
        QSignalSpy wallUpdates(scene.canvas(), &SpaceCanvas::wallRenderChanged);
        QVariantMap remote{{"userId", 8}, {"cellX", 4}, {"cellY", 4}, {"floor", 0}, {"voice", 0}};
        scene.setLiveOccupants({remote}, document.avatar);
        QVERIFY(!shortened().isEmpty());
        QVERIFY(wallUpdates.count() > 0);
        QCOMPARE(canvas.count(), 0);
        wallUpdates.clear();
        const auto occupiedVisibility = shortened();
        remote["voice"] = 1;
        remote["displayName"] = "Renamed";
        scene.setLiveOccupants({remote}, document.avatar);
        QCOMPARE(shortened(), occupiedVisibility);
        QCOMPARE(wallUpdates.count(), 0);
        remote["cellX"] = 0;
        remote["cellY"] = 8;
        scene.setLiveOccupants({remote}, document.avatar);
        QCOMPARE(shortened().size(), 0);
        QCOMPARE(canvas.count(), 0);
        QVERIFY(wallUpdates.count() > 0);
        scene.setLiveOccupants({}, {4, 4});
        QVERIFY(!shortened().isEmpty());
        scene.setLiveOccupants({}, document.avatar);
        wallUpdates.clear();
        scene.avatars()->animateMovement({0, document.avatar, {4, 4}, MoveKind::Jump});
        // Motion arrives before the destination presence snapshot.
        QVERIFY(!shortened().isEmpty());
        scene.setLiveOccupants({}, {4, 4});
        QTRY_VERIFY(!scene.avatars()->avatarMoving());
        QVERIFY(!shortened().isEmpty());
        QCOMPARE(wallUpdates.count(), 1);
        scene.avatars()->animateMovement({0, {4, 4}, document.avatar, MoveKind::Jump});
        scene.setLiveOccupants({}, document.avatar);
        QCOMPARE(shortened().size(), 0);
        QTRY_VERIFY(!scene.avatars()->avatarMoving());
        QCOMPARE(wallUpdates.count(), 2);

        // A path through the room keeps the walls at the final destination.
        wallUpdates.clear();
        scene.setLiveMovementTarget(Cell{0, 8});
        scene.setLiveOccupants({}, {4, 4});
        scene.setLiveOccupants({}, {5, 4});
        scene.setLiveOccupants({}, {0, 8});
        scene.setLiveMovementTarget(std::nullopt);
        QCOMPARE(wallUpdates.count(), 0);
        scene.setLiveMovementTarget(Cell{4, 4});
        QCOMPARE(shortened(), occupiedVisibility);
        scene.setLiveOccupants({}, {0, 9});
        QCOMPARE(wallUpdates.count(), 1);
        // Cancelling before arrival restores visibility at the actual position.
        scene.setLiveMovementTarget(std::nullopt);
        QCOMPARE(shortened().size(), 0);
        QCOMPARE(wallUpdates.count(), 2);
        QCOMPARE(canvas.count(), 0);
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::ShowAllWalls);
        QCOMPARE(shortened().size(), 0);
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::ShowLowWalls);
        QCOMPARE(shortened().size(), static_cast<qsizetype>(document.walls.size()));
    }
    void freeStandingWallsOnlyLowerWhileTheyActuallyCoverAnAvatar_data() {
        QTest::addColumn<int>("orientation");
        for (int orientation = 0; orientation < 4; ++orientation)
            QTest::newRow(qPrintable(QString::number(orientation))) << orientation;
    }
    void freeStandingWallsOnlyLowerWhileTheyActuallyCoverAnAvatar() {
        QFETCH(int, orientation);
        auto document = Scene::demonstration(false, "occlusion").document();
        document.objects.clear();
        document.rooms.clear();
        document.walls = {{1, {3, 3}, 0}};
        document.avatar = {0, 9};
        SpacesScene scene(nullptr, false);
        scene.configureLive("Occlusion", true);
        scene.editor()->setLiveLayout(document);
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::CutawayWalls);
        scene.canvas()->setCameraOrientation(orientation);
        const auto low = [&] { return scene.canvas()->wallSurfaces().front().toMap().value("short").toBool(); };
        QVERIFY(!low());
        // The avatar stands behind this open wall; there is no enclosed room.
        const auto normal = rotated({0, 1, 0}, static_cast<Facing>(orientation));
        const bool positive = normal.x + normal.y > 0;
        scene.setLiveOccupants({}, positive ? Cell{3, 2} : Cell{3, 3});
        QVERIFY(low());
        scene.setLiveOccupants({}, positive ? Cell{3, 3} : Cell{3, 2});
        QVERIFY(!low());
        scene.setLiveOccupants({}, document.avatar);
        QVERIFY(!low());
    }
    void toolOptionsPreserveRenderModelsAndGuidelineChangesStillRefresh() {
        SpacesScene scene(nullptr, false);
        scene.editor()->setTool(SpaceEditSession::Tool::EraseGround);
        scene.editor()->click(center({0, 0}));
        QVERIFY(!scene.editor()->document().tiles.front().active);
        auto* model = scene.canvas()->tileModel(0);
        QCOMPARE(model->count(), 120);
        QSignalSpy renders(scene.canvas(), &SpaceCanvas::renderChanged);
        scene.editor()->setBrushSize(4);
        scene.editor()->setGroundLevel(2);
        scene.editor()->setBrushTouchesObjects(true);
        scene.editor()->setGroundMaterial(1);
        scene.editor()->setTool(SpaceEditSession::Tool::PaintStone);
        QCOMPARE(renders.count(), 0);
        QCOMPARE(model->count(), 120);
        scene.editor()->setTool(SpaceEditSession::Tool::SelectObject);
        QCOMPARE(renders.count(), 1);
        QCOMPARE(model->count(), 119);
        scene.editor()->setTool(SpaceEditSession::Tool::PaintGrass);
        QCOMPARE(renders.count(), 2);
        QCOMPARE(model->count(), 120);
    }
    void acceptedPresenceKeepsTheEditorHistoryAndDoesNotInvalidateGeometry() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        scene->editor()->setEditing(true);
        scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
        scene->editor()->click(center({0, 0}));
        QVERIFY(scene->editor()->canUndo());
        auto document = scene->editor()->document();
        QSignalSpy renders(scene->canvas(), &SpaceCanvas::renderChanged);
        auto people = scene->avatars()->occupants();
        scene->setLiveOccupants(people, {1, 1}, 1);
        document.avatar = {1, 1};
        QCOMPARE(scene->editor()->document(), document);
        QVERIFY(scene->editor()->canUndo());
        QCOMPARE(renders.count(), 0);
        QSignalSpy presence(scene, &SpacesScene::presenceChanged);
        scene->setLiveOccupants(people, {1, 1}, 1);
        QCOMPARE(presence.count(), 0);
    }
    void blockedMovementStatusFollowsTheInterfaceLanguage() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        const auto target = std::get<GroundPlacement>(scene->editor()->document().objects.front().placement).cell;
        QTranslator russian;
        QVERIFY(russian.load(QFINDTESTDATA("../../translations/driscord_ru.qm")));
        QVERIFY(QCoreApplication::installTranslator(&russian));
        const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&russian); });
        scene->moveRequested(target.x, target.y, target.floor, 0);
        QTRY_COMPARE(scene->editor()->status(), QStringLiteral("Эта клетка непроходима или занята."));
        QVERIFY(!requested(h, "/servers/1/channels/12/space/move"));
        QCoreApplication::removeTranslator(&russian);
        h.session->retranslate();
        QCOMPARE(scene->editor()->status(), QStringLiteral("That tile is blocked or occupied."));
    }
    void goRotationTransformsOnlyTheDraftAndPreservesUndoAndCancel() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto source = Scene::from_document(document).value();
        const auto desk = source.place(Asset::Desk, {5, 4});
        QVERIFY(desk);
        QVERIFY(source.place(Asset::Chair, {5, 5}));
        document = source.document();
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false, true, false, &document));
        auto* scene = h.session->spaceScene();
        QTRY_VERIFY(!scene->editor()->busy());
        int rotations = 0;
        int saves = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path.endsWith("/space/commands"))
                ++saves;
            if (request.path.endsWith("/space/preview")) {
                ++rotations;
                const auto body = driscord::api::parse<handlers::SpaceEditRequest>(request.body.toStdString());
                if (!body || body->revision != 1 || std::ranges::none_of(body->operations, [&](const auto& operation) {
                        return operation.kind == handlers::SpaceEditOperationKind::RotateObject &&
                               operation.object_id == *desk;
                    }))
                    return {.status = 422};
                return {.delayMs = 80};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        scene->editor()->setEditing(true);
        const auto before = scene->editor()->document();
        scene->editor()->rotateSelection(*desk);
        QVERIFY(scene->editor()->busy());
        QCOMPARE(scene->editor()->document(), before);
        scene->editor()->saveDocument();
        QCOMPARE(saves, 0);
        QTRY_COMPARE(rotations, 1);
        QTRY_VERIFY(!scene->editor()->busy());
        QVERIFY(scene->editor()->editing());
        const auto rotated = Scene::from_document(scene->editor()->document()).value();
        QCOMPARE(std::get<GroundPlacement>(rotated.object(*desk)->placement).facing, Facing::SouthEast);
        QCOMPARE(std::get<GroundPlacement>(rotated.object(*desk)->placement).cell, (Cell{6, 3}));
        QVERIFY(scene->editor()->canUndo());
        scene->editor()->undoEdit();
        QCOMPARE(scene->editor()->document(), before);
        scene->editor()->redoEdit();
        QCOMPARE(std::get<GroundPlacement>(Scene::from_document(scene->editor()->document())->object(*desk)->placement)
                     .facing,
                 Facing::SouthEast);
        scene->editor()->setEditing(false);
        QCOMPARE(scene->editor()->document(), before);
    }

    void failedOrCancelledGoRotationKeepsTheDraft_data() {
        QTest::addColumn<bool>("cancel");
        QTest::addColumn<bool>("reopen");
        QTest::newRow("failed") << false << false;
        QTest::newRow("cancelled-before-reply") << true << false;
        QTest::newRow("new-edit-session-before-reply") << true << true;
    }
    void failedOrCancelledGoRotationKeepsTheDraft() {
        QFETCH(bool, cancel);
        QFETCH(bool, reopen);
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto source = Scene::from_document(document).value();
        const auto desk = source.place(Asset::Desk, {5, 4});
        QVERIFY(desk);
        document = source.document();
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false, true, false, &document));
        auto* scene = h.session->spaceScene();
        QTRY_VERIFY(!scene->editor()->busy());
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path.endsWith("/space/preview") && cancel) {
                const auto body = driscord::api::parse<handlers::SpaceEditRequest>(request.body.toStdString());
                if (!body)
                    return {.status = 422};
                return {.delayMs = 100};
            }
            if (request.path.endsWith("/space/preview"))
                return {.status = 409, .body = R"({"detail":"occupied"})", .delayMs = 100};
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        scene->editor()->setEditing(true);
        scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
        scene->editor()->click(center({0, 0}));
        const auto draft = scene->editor()->document();
        const auto object = draft.objects.front().id;
        scene->editor()->rotateSelection(object);
        QVERIFY(scene->editor()->busy());
        if (cancel)
            scene->editor()->setEditing(false);
        if (reopen)
            scene->editor()->setEditing(true);
        QTRY_VERIFY(requested(h, "/servers/1/channels/12/space/preview"));
        QTest::qWait(150);
        QVERIFY(!scene->editor()->busy());
        QCOMPARE(scene->editor()->editing(), !cancel || reopen);
        if (cancel) {
            QVERIFY(scene->editor()->document().tiles.front().terrain != Terrain::Wood);
            QCOMPARE(
                std::get<GroundPlacement>(Scene::from_document(scene->editor()->document())->object(*desk)->placement)
                    .facing,
                Facing::NorthEast);
        } else {
            QCOMPARE(scene->editor()->document(), draft);
            QVERIFY(scene->editor()->unsavedChanges());
        }
    }

    void liveRoomAndVoiceFollowTheAcceptedRoomIdInsteadOfLocalGeometry() {
        auto layout = Scene::demonstration();
        const auto roomId = layout.add_room("Accepted room", {{8, 0}, {11, 0}, {11, 3}, {8, 3}});
        QVERIFY(roomId);
        auto room = *layout.room(*roomId);
        room.voice = true;
        room.voice_channel_id = 1200 + room.id;
        QVERIFY(layout.update_room(room));
        const auto document = layout.document();
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, true, false, &document));
        QVERIFY(layout.room_at({0, 1}) != *roomId);
        const auto accepted = [&](int revision, int id) {
            h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
                .server_id = handlers::ServerId{1},
                .channel_id = handlers::ChannelId{12},
                .occupancy_revision = revision,
                .occupants = {{.user_id = handlers::UserId{42}, .cell = {0, 1}, .room_id = id}}}});
        };
        accepted(2, *roomId);
        QTRY_COMPARE(h.session->spaceScene()->currentRoom(), QStringLiteral("Accepted room"));
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->spaceRoomId(), *roomId);
        QVERIFY(h.session->spaceScene()->voiceTarget().contains(QStringLiteral("Accepted room")));
        accepted(3, 0);
        QTRY_VERIFY(!h.session->call());
        QCOMPARE(h.session->spaceScene()->currentRoom(), QStringLiteral("Outside all rooms"));
        QVERIFY(!h.session->spaceScene()->voiceTarget().contains(QStringLiteral("Accepted room")));
    }

    void catalogPublicationRefreshesArtworkWithoutReplacingAnEditorDraft() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        auto* scene = h.session->spaceScene();
        const auto original = scene->editor()->document();
        const auto layout = test_support::SpaceLayout{.revision = 1, .document = encode_document(original)};
        auto manifest = QJsonDocument::fromJson(test_support::spaceManifest(layout)).object();
        manifest["catalog"] = "republished-fixture";
        int fetches = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path.endsWith("/space/manifest")) {
                ++fetches;
                return {.body = QJsonDocument(manifest).toJson(QJsonDocument::Compact)};
            }
            if (request.path.endsWith("/space/occupancy") || request.path.endsWith("/space/enter"))
                return {.body = R"({"occupancy_revision":1,"occupants":[{"user_id":42,"cell":[0,1],"room_id":1}]})"};
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        scene->editor()->setEditing(true);
        scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
        scene->editor()->click(center({0, 0}));
        QCOMPARE(scene->editor()->document().tiles.front().terrain, Terrain::Wood);
        QVERIFY(scene->editor()->unsavedChanges());
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceCatalogUpdatedFrame{}});
        QTRY_COMPARE(fetches, 1);
        QTRY_COMPARE(scene->editor()->document().catalog->version, std::string("republished-fixture"));
        QVERIFY(scene->editor()->editing());
        QVERIFY(scene->editor()->unsavedChanges());
        QCOMPARE(scene->editor()->document().tiles.front().terrain, Terrain::Wood);
        scene->editor()->setEditing(false);
        QCOMPARE(scene->editor()->document().tiles.front().terrain, original.tiles.front().terrain);
        QCOMPARE(scene->editor()->document().catalog->version, std::string("republished-fixture"));
    }

    void resourcePackSelectionValidatesAndRevalidatesPerEditingSession() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        auto* scene = h.session->spaceScene();
        const auto layout =
            test_support::SpaceLayout{.revision = 1, .document = encode_document(scene->editor()->document())};
        auto manifest = QJsonDocument::fromJson(test_support::spaceManifest(layout)).object();
        manifest["packs"] =
            QJsonArray{QJsonObject{{"id", "preview-version"}, {"name", "Preview version"}, {"available", true}}};
        int manifests = 0;
        int catalogRequests = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "GET" && request.path.endsWith("/space/manifest")) {
                ++manifests;
                return {.body = QJsonDocument(manifest).toJson(QJsonDocument::Compact)};
            }
            if (request.method == "GET" && request.path.contains("/space/catalog?pack=preview-version")) {
                ++catalogRequests;
                auto catalog = manifest;
                catalog["selected_pack"] = catalogRequests == 1 ? "another-pack" : "preview-version";
                return {.body = QJsonDocument(catalog).toJson(QJsonDocument::Compact)};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            if (request.path.endsWith("/space/occupancy") || request.path.endsWith("/space/enter"))
                return {.body = R"({"occupancy_revision":1,"occupants":[{"user_id":42,"cell":[0,1],"room_id":1}]})"};
            return h.respond(request);
        });

        scene->editor()->loadDocument();
        QTRY_COMPARE(manifests, 1);
        QTRY_VERIFY(!scene->editor()->fetchingResources());
        QCOMPARE(scene->editor()->resourcePacks().size(), 1);
        QCOMPARE(scene->editor()->resourcePacks().front().toMap().value("id").toString(),
                 QStringLiteral("preview-version"));

        QCOMPARE(catalogRequests, 0);
        scene->editor()->setEditing(true);
        QVERIFY(scene->editor()->editing());
        QCOMPARE(scene->editor()->selectedPack(), QStringLiteral("preview-version"));
        QTRY_COMPARE(catalogRequests, 1);
        QTRY_VERIFY(!scene->editor()->fetchingResources());
        QVERIFY(!scene->editor()->resourcePacks().front().toMap().value("validated").toBool());

        scene->editor()->selectResourcePack(QStringLiteral("preview-version"));
        QTRY_COMPARE(catalogRequests, 2);
        QTRY_VERIFY(!scene->editor()->fetchingResources());
        QVERIFY(scene->editor()->resourcePacks().front().toMap().value("validated").toBool());

        scene->editor()->selectResourcePack(QStringLiteral("preview-version"));
        QCOMPARE(catalogRequests, 2);

        scene->editor()->setEditing(false);
        scene->editor()->setEditing(true);
        QTRY_COMPARE(catalogRequests, 3);
        QTRY_VERIFY(!scene->editor()->fetchingResources());
        QVERIFY(scene->editor()->resourcePacks().front().toMap().value("validated").toBool());
    }

    void sidebarRoomClickExplicitlyJoinsWhenAutomaticVoiceIsDisabled() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        auto* scene = h.session->spaceScene();
        const bool automatic = scene->autoJoinVoice();
        const auto restore = qScopeGuard([scene, automatic] { scene->setAutoJoinVoice(automatic); });
        scene->setAutoJoinVoice(false);
        h.session->leaveCall();
        QTRY_VERIFY(!h.session->call());
        const auto rooms = scene->voiceRooms();
        const auto room =
            std::ranges::find_if(rooms, [](const auto& value) { return value.toMap().value("current").toBool(); });
        QVERIFY(room != rooms.end());
        const auto target = room->toMap();
        const auto avatar = scene->editor()->document().avatar;
        h.session->joinSpaceRoom(1, 12, target.value("id").toInt(), target.value("floor").toInt());
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->spaceRoomId(), target.value("id").toInt());
        QCOMPARE(scene->editor()->document().avatar, avatar);
        QVERIFY(scene->live());
    }

    void sidebarRoomClickCanJoinAnotherFloor_data() {
        QTest::addColumn<bool>("globalTarget");
        QTest::newRow("ordinary") << false;
        QTest::newRow("global-fallback") << true;
    }
    void sidebarRoomClickCanJoinAnotherFloor() {
        QFETCH(bool, globalTarget);
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(2));
        QVERIFY(source.teleport({6, 7}));
        const int global = source.default_room()->id;
        auto common = *source.default_room();
        common.voice_channel_id = 1200 + global;
        QVERIFY(source.update_room(common));
        const auto upper = source.add_room("Upstairs", {{0, 0}, {4, 0}, {4, 5}, {0, 5}}, 0x23a559, 2);
        QVERIFY(upper);
        auto room = *source.room(*upper);
        room.voice = true;
        room.voice_channel_id = 1200 + *upper;
        QVERIFY(source.update_room(room));
        const auto document = source.document();
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false, false, &document));
        const auto layout = test_support::SpaceLayout{.revision = 1, .document = encode_document(document)};
        const int destination = globalTarget ? global : *upper;
        int enters = 0;
        QJsonObject target;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path.endsWith("/space/manifest") && request.method == "GET")
                return {.body = test_support::spaceManifest(layout)};
            if (request.path.endsWith("/space/enter")) {
                ++enters;
                target = QJsonDocument::fromJson(request.body).object().value("target").toObject();
                const bool moved = enters > 1;
                const QJsonArray cell = moved && !globalTarget ? QJsonArray{0, 1} : QJsonArray{6, 7};
                const QJsonArray people{QJsonObject{{"user_id", 42},
                                                    {"cell", cell},
                                                    {"floor", moved ? 2 : 0},
                                                    {"room_id", moved ? destination : global}}};
                return {.body = QJsonDocument(QJsonObject{{"occupancy_revision", enters}, {"occupants", people}})
                                    .toJson(QJsonDocument::Compact)};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        auto* scene = h.session->spaceScene();
        const bool automatic = scene->autoJoinVoice();
        const auto restore = qScopeGuard([scene, automatic] { scene->setAutoJoinVoice(automatic); });
        scene->setAutoJoinVoice(false);
        h.session->joinSpace(1, 12);
        QTRY_COMPARE(scene->members().size(), 1);
        QVERIFY(!h.session->call());
        h.session->joinSpaceRoom(1, 12, destination, 2);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(scene->avatars()->avatarFloor(), globalTarget ? 0 : 2);
        QCOMPARE(h.session->call()->spaceRoomId(), destination);
        QCOMPARE(h.calls.joins.size(), 1);
        QCOMPARE(enters, globalTarget ? 1 : 2);
        if (globalTarget)
            QVERIFY(target.isEmpty());
        else {
            QCOMPARE(target.value("room_id").toInt(), destination);
            QCOMPARE(target.value("floor").toInt(), 2);
        }
    }

    void voiceRoomSidebarUsesSavedRoomsAndActualGlobalFloorDuringEditing() {
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(2));
        const auto upper = source.add_room("Upstairs", {{0, 0}, {4, 0}, {4, 5}, {0, 5}}, 0x23a559, 2);
        QVERIFY(upper);
        auto room = *source.room(*upper);
        room.voice = true;
        room.voice_channel_id = 1200 + *upper;
        QVERIFY(source.update_room(room));
        SpacesScene view(nullptr, false);
        view.configureLive("Sidebar", true, true);
        view.editor()->setLiveLayout(source.document());
        view.setLiveOccupants({}, {6, 7, 2});
        const int global = source.default_room()->id;
        const auto find = [&](int id) {
            for (const auto& value : view.voiceRooms())
                if (value.toMap().value("id").toInt() == id)
                    return value.toMap();
            return QVariantMap{};
        };
        QCOMPARE(find(global).value("floor").toInt(), 2);
        view.canvas()->setViewedFloor(0);
        QCOMPARE(find(global).value("floor").toInt(), 2);
        view.canvas()->setViewedFloor(2);
        view.editor()->startRoomEditing();
        view.editor()->selectRoom(*upper);
        QVERIFY(view.editor()->updateRoom("Pending rename", false, 0));
        QCOMPARE(find(*upper).value("name").toString(), QStringLiteral("Upstairs - floor 2"));
        QVERIFY(find(*upper).value("voice").toBool());
        view.editor()->removeRoom();
        QVERIFY(!find(*upper).isEmpty());
        view.setLiveOccupants({}, {6, 7, 0});
        QCOMPARE(find(global).value("floor").toInt(), 0);
    }

    void globalMonitorClickJoinsWithoutChangingFloors() {
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(2));
        const int global = source.default_room()->id;
        auto settings = *source.default_room();
        settings.voice_channel_id = 1200 + global;
        QVERIFY(source.update_room(settings));
        const auto monitor = source.place(Asset::Monitor, {1, 3, 2});
        const auto connection = source.add_video_connection(global, VideoConnectionSource::Any, 0);
        QVERIFY(monitor && connection);
        QVERIFY(source.set_video_connection_monitor(global, *connection, *monitor, true));
        const auto document = source.document();
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false, false, &document));
        const auto layout = test_support::SpaceLayout{.revision = 1, .document = encode_document(document)};
        int enters = 0;
        QJsonObject target;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/channels/12/space/manifest" && request.method == "GET")
                return {.body = test_support::spaceManifest(layout)};
            if (request.path.endsWith("/space/enter")) {
                ++enters;
                target = QJsonDocument::fromJson(request.body).object().value("target").toObject();
                // The requested floor can fill before admission; global coverage permits this fallback.
                const QJsonArray people{QJsonObject{{"user_id", 42},
                                                    {"cell", QJsonArray{6, 7}},
                                                    {"floor", enters == 1 ? 2 : 0},
                                                    {"room_id", global}}};
                return {.body = QJsonDocument(QJsonObject{{"occupancy_revision", enters}, {"occupants", people}})
                                    .toJson(QJsonDocument::Compact)};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        auto* scene = h.session->spaceScene();
        const bool autoJoin = scene->autoJoinVoice();
        const auto restoreAutoJoin = qScopeGuard([scene, autoJoin] { scene->setAutoJoinVoice(autoJoin); });
        scene->setAutoJoinVoice(false);
        h.session->joinSpace(1, 12);
        QTRY_COMPARE(scene->avatars()->avatarFloor(), 2);
        QVERIFY(!h.session->call());
        h.session->openMonitor(*monitor);
        QTRY_COMPARE(scene->avatars()->avatarFloor(), 2);
        QVERIFY(target.isEmpty());
        QCOMPARE(enters, 1);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->spaceRoomId(), global);
        QCOMPARE(h.calls.joins.size(), 1);
    }

    void globalRoomHasNoTerritorialAppearanceOnAnyFloor() {
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(1));
        QVERIFY(source.add_floor(2));
        const int global = source.default_room()->id;
        auto settings = *source.default_room();
        settings.color = 0xee1144;
        settings.fill_opacity = 65;
        QVERIFY(source.update_room(settings));
        const auto ordinary = source.add_room("Upper", {{0, 0}, {2, 0}, {2, 2}, {0, 2}}, 0x2244ee, 1);
        QVERIFY(ordinary);
        QVERIFY(source.set_ground({11, 9, 2}, false));
        SpacesScene adapter(nullptr, false);
        adapter.configureLive("Global fill", true, true);
        adapter.editor()->setLiveLayout(source.document());
        const auto tile = [&](Cell cell) {
            for (const auto& value : adapter.canvas()->tiles()) {
                const auto entry = value.toMap();
                if (entry.value("cellX").toInt() == cell.x && entry.value("cellY").toInt() == cell.y &&
                    entry.value("floor").toInt() == cell.floor)
                    return entry;
            }
            return QVariantMap{};
        };
        QCOMPARE(tile({8, 8, 0}).value("roomTintId").toInt(), 0);
        QCOMPARE(tile({8, 8, 1}).value("roomTintId").toInt(), 0);
        QCOMPARE(tile({8, 8, 2}).value("roomTintId").toInt(), 0);
        const auto fill = tile({8, 8, 2}).value("roomTint").value<QColor>();
        QCOMPARE(fill.alpha(), 0);
        QCOMPARE(tile({0, 0, 1}).value("roomTintId").toInt(), *ordinary);
        QCOMPARE(tile({0, 0, 1}).value("roomTint").value<QColor>().rgb() & 0xffffff, QRgb(0x2244ee));
        QVERIFY(tile({11, 9, 2}).isEmpty());
        adapter.canvas()->setViewedFloor(2);
        QCOMPARE(tile({8, 8, 0}).value("roomTintId").toInt(), 0);
        QCOMPARE(Scene::from_document(adapter.editor()->document())->room_at({8, 8, 2}), global);
        for (const auto& outline : adapter.canvas()->roomOutlines())
            QVERIFY(outline.toMap().value("id").toInt() != global);
    }

    void globalRoomKeepsVoiceAndMonitorIdentityAcrossFloorsAndUsesNormalJoinLeave() {
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(2));
        const int global = source.default_room()->id;
        auto settings = *source.default_room();
        settings.voice_channel_id = 1200 + global;
        QVERIFY(source.update_room(settings));
        const auto quiet = source.add_room("Quiet", {{0, 0}, {2, 0}, {2, 2}, {0, 2}}, 0x5865f2, 2);
        const auto monitor = source.place(Asset::Monitor, {1, 3, 2});
        const auto connection = source.add_video_connection(global, VideoConnectionSource::Any, 0);
        QVERIFY(quiet && monitor && connection);
        QVERIFY(source.set_video_connection_monitor(global, *connection, *monitor, true));
        const auto document = source.document();
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false, false, &document));
        const auto layout = test_support::SpaceLayout{.revision = 1, .document = encode_document(document)};
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/channels/12/space/manifest" && request.method == "GET")
                return {.body = test_support::spaceManifest(layout)};
            if (request.path.endsWith("/space/enter")) {
                const QJsonArray people{
                    QJsonObject{{"user_id", 42}, {"cell", QJsonArray{6, 7}}, {"floor", 2}, {"room_id", global}},
                    QJsonObject{{"user_id", 7}, {"cell", QJsonArray{8, 7}}, {"floor", 0}, {"room_id", global}}};
                return {.body = QJsonDocument(QJsonObject{{"occupancy_revision", 1}, {"occupants", people}})
                                    .toJson(QJsonDocument::Compact)};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        auto* scene = h.session->spaceScene();
        const bool autoJoin = scene->autoJoinVoice();
        const auto restoreAutoJoin = qScopeGuard([scene, autoJoin] { scene->setAutoJoinVoice(autoJoin); });
        scene->setAutoJoinVoice(false);
        h.session->joinSpace(1, 12);
        QTRY_COMPARE(scene->avatars()->avatarFloor(), 2);
        QVERIFY(!h.session->call());
        h.session->openMonitor(*monitor);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(scene->avatars()->avatarFloor(), 2);
        QCOMPARE(h.session->monitorVideos().value(QString::number(*monitor)).toMap().value("floor").toInt(), 2);
        const auto call = h.session->call()->id();
        QCOMPARE(h.session->call()->spaceRoomId(), global);
        h.calls.simulateConnected(call);
        h.calls.simulatePeer(call, "u:7", "bob", 7, handlers::VoiceMode::Active, driscord::call::Stream::Live);
        QTRY_VERIFY(h.session->call()->connected());
        const auto remote = [&] {
            const auto members = scene->members();
            const auto found = std::ranges::find_if(members, [](const auto& value) {
                return value.toMap().value("userId").toInt() == 7;
            });
            return found == members.end() ? QVariantMap{} : found->toMap();
        };
        QTRY_VERIFY(remote().value("sameRoom").toBool());
        QTRY_VERIFY(remote().value("streaming").toBool());
        const auto move = [&](int revision, int floor, int room, std::vector<std::int64_t> cell = {6, 7}) {
            h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
                .server_id = handlers::ServerId{1},
                .channel_id = handlers::ChannelId{12},
                .occupancy_revision = revision,
                .occupants = {
                    {.user_id = handlers::UserId{42}, .floor = floor, .cell = std::move(cell), .room_id = room},
                    {.user_id = handlers::UserId{7}, .floor = 0, .cell = {8, 7}, .room_id = global}}}});
        };
        move(2, 0, global);
        QTRY_COMPARE(scene->avatars()->avatarFloor(), 0);
        QCOMPARE(h.session->call()->id(), call);
        QCOMPARE(h.calls.joins.size(), 1);
        move(3, 2, global);
        QTRY_COMPARE(scene->avatars()->avatarFloor(), 2);
        QCOMPARE(h.session->call()->id(), call);
        QCOMPARE(h.session->monitorVideos().value(QString::number(*monitor)).toMap().value("floor").toInt(), 2);
        h.session->leaveCall();
        QTRY_VERIFY(!h.session->call());
        move(4, 0, global);
        move(5, 2, global);
        QCoreApplication::processEvents();
        QVERIFY(!h.session->call());
        h.session->joinSpaceVoice();
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.calls.joins.size(), 2);
        const auto rejoined = h.session->call()->id();
        move(6, 2, *quiet, {0, 1});
        QTRY_COMPARE(scene->currentRoom(), QStringLiteral("Quiet"));
        QVERIFY(h.session->call());
        QCOMPARE(h.session->call()->id(), rejoined);
    }

    void retainedActivityVideoUsesItsSpaceCallAuthorizationContext() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false));
        h.session->spaceScene()->setAutoJoinVoice(false);
        h.session->joinSpaceRoom(1, 12, 1, 0);
        QTRY_VERIFY(h.session->call());
        const auto call = h.session->call()->id();
        h.calls.simulateConnected(call);
        h.calls.simulateRow(call, {.key = "u:7", .peer_id = "PA_bob", .user = {.id = handlers::UserId{7}}});
        h.calls.simulateRow(call,
                            {.key = "u:42", .peer_id = "PA_self", .user = {.id = handlers::UserId{42}}, .self = true});
        QTRY_VERIFY(h.session->call()->connected());
        QTRY_COMPARE(h.session->call()->participants()->rowCount(), 2);
        const auto channel = h.session->call()->channelId();
        QVERIFY(!h.directory()->core().server_channel(handlers::ServerId{1}, channel));
        QVERIFY(!h.session->voiceRooms()->core().room(channel));
        h.session->activities()->updateAvailability({
            .server_id = handlers::ServerId{1},
            .channel_id = channel,
            .activity =
                handlers::ActivitySummary{.activity_id = "space-video",
                                          .app_id = "board",
                                          .app_name = "Video app",
                                          .media_user_ids = std::vector{handlers::UserId{7}, handlers::UserId{42}},
                                          .preview = handlers::ActivityPreview{.title = "Video", .video = true}},
        });
        auto owner = std::make_unique<QObject>();
        const auto lease = static_cast<quint64>(reinterpret_cast<std::uintptr_t>(owner.get()));
        QVERIFY(
            !h.session->setRoomActivityPreview(owner.get(), 1, channel.value, QStringLiteral("space-video")).isEmpty());
        QVERIFY(h.calls.videoPreviews.contains(lease));
        const auto target = h.calls.videoPreviews.value(lease);
        QCOMPARE(target.server.value, 1);
        QCOMPARE(target.channel, channel);
        QCOMPARE(target.user.value, 7);
        QCOMPARE(target.peer.value, "PA_bob");
        QCOMPARE(target.activity, "space-video");
        QCOMPARE(target.space_channel_id, 12);
        QCOMPARE(target.space_room_id, 1);
        QVERIFY(!h.session->setRoomActivityPreview(owner.get(), 1, channel.value, QStringLiteral("space-video"), 1)
                     .isEmpty());
        QCOMPARE(h.calls.videoPreviews.value(lease).user.value, 42);
        QCOMPARE(h.calls.videoPreviews.value(lease).peer.value, "PA_self");
        h.calls.simulateRow(
            call,
            {.key = "u:42", .peer_id = "PA_self_rejoined", .user = {.id = handlers::UserId{42}}, .self = true});
        QTRY_COMPARE(h.session->voiceRooms()
                         ->core()
                         .member_in_server(handlers::UserId{42}, handlers::ServerId{1})
                         ->peer.id.value,
                     "PA_self_rejoined");
        QVERIFY(!h.session->setRoomActivityPreview(owner.get(), 1, channel.value, QStringLiteral("space-video"), 1)
                     .isEmpty());
        QCOMPARE(h.calls.videoPreviews.value(lease).peer.value, "PA_self_rejoined");
        owner.reset();
        QVERIFY(!h.calls.videoPreviews.contains(lease));

        h.activityLaunch.activity_id = "space-video";
        h.activityList.activity = handlers::ActivitySummary{
            .activity_id = "space-video",
            .app_id = "board",
            .app_name = "Video app",
            .media_user_ids = std::vector{handlers::UserId{7}, handlers::UserId{42}},
            .preview = handlers::ActivityPreview{.title = "Video", .video = true},
        };
        auto* coordinator = h.session->activities();
        coordinator->showPicker();
        QTRY_VERIFY(!coordinator->apps().empty());
        coordinator->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        const handlers::ActivitySnapshotFrame snapshot{
            .activity_id = "space-video",
            .app_id = "board",
            .revision = 1,
            .server_time_ms = 100'000,
            .participants = {{.user_id = handlers::UserId{42}}, {.user_id = handlers::UserId{7}}},
            .state = *driscord::api::parse<rfl::Generic>(R"({"turn":1})"),
        };
        h.activitySocket.frame(driscord::api::write(handlers::ActivityServerFrame{snapshot}));
        QTRY_VERIFY(coordinator->sessionForActivity(QStringLiteral("space-video")));
        auto* local = coordinator->sessionForActivity(QStringLiteral("space-video"));
        QTRY_VERIFY(local->connected());

        QObject ownViewer, remoteViewer;
        const auto ownLease = static_cast<quint64>(reinterpret_cast<std::uintptr_t>(&ownViewer));
        const auto remoteLease = static_cast<quint64>(reinterpret_cast<std::uintptr_t>(&remoteViewer));
        QCOMPARE(h.session->setRoomActivityPreview(&ownViewer, 1, channel.value, QStringLiteral("space-video")),
                 QStringLiteral("local"));
        QVERIFY(!h.calls.videoPreviews.contains(ownLease));
        QVERIFY(local->videoSurfaceRequested());
        h.session->setMonitorActivity(&ownViewer, 0, false);
        QVERIFY(local->videoSurfaceRequested());
        QVERIFY(!h.session->setRoomActivityPreview(&remoteViewer, 1, channel.value, QStringLiteral("space-video"), 1)
                     .isEmpty());
        QCOMPARE(h.calls.videoPreviews.value(remoteLease).user.value, 7);
        QCOMPARE(h.calls.videoPreviews.value(remoteLease).space_channel_id, 12);
        QCOMPARE(h.calls.videoPreviews.value(remoteLease).space_room_id, 1);
        QVERIFY(local->videoSurfaceRequested());
        h.session->setRoomActivityPreview(&ownViewer, 1, channel.value, {});
        QVERIFY(!local->videoSurfaceRequested());
    }

    void explicitDefaultVoiceDoesNotMoveAndRemainsIndependentOfPhysicalRooms() {
        auto source = Scene::demonstration();
        auto doc = source.document();
        doc.objects.clear();
        const int global = source.default_room()->id;
        doc.rooms = {*source.default_room()};
        doc.rooms.front().voice_channel_id = 1200 + global;
        auto configured = Scene::from_document(doc).value();
        const auto quiet = configured.add_room("Quiet", {{0, 0}, {4, 0}, {4, 5}, {0, 5}}, 0x5865f2);
        QVERIFY(quiet);
        QVERIFY(configured.add_floor(2));
        doc = configured.document();
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false, false, &doc));
        const auto layout = test_support::SpaceLayout{.revision = 1, .document = encode_document(doc)};
        int enters = 0, moves = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path.endsWith("/space/manifest"))
                return {.body = test_support::spaceManifest(layout)};
            if (request.path.endsWith("/space/enter")) {
                ++enters;
                const auto body = QJsonDocument::fromJson(request.body).object();
                if (body.contains("target") && !body.value("target").isNull())
                    return {.status = 422};
                return {
                    .body =
                        QJsonDocument(
                            QJsonObject{
                                {"occupancy_revision", 1},
                                {"occupants",
                                 QJsonArray{
                                     QJsonObject{{"user_id", 42}, {"cell", QJsonArray{0, 1}}, {"room_id", *quiet}},
                                     QJsonObject{{"user_id", 7}, {"cell", QJsonArray{1, 1}}, {"room_id", *quiet}}}}})
                            .toJson()};
            }
            if (request.path.endsWith("/space/move")) {
                ++moves;
                return {.status = 409};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        auto* scene = h.session->spaceScene();
        scene->setAutoJoinVoice(false);
        h.session->joinSpaceRoom(1, 12, global, 0);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(enters, 1);
        QCOMPARE(moves, 0);
        QCOMPARE(scene->editor()->document().avatar, (Cell{0, 1, 0}));
        QCOMPARE(scene->currentRoom(), QStringLiteral("Quiet"));
        QCOMPARE(h.session->call()->spaceRoomId(), global);
        const auto call = h.session->call()->id();
        h.calls.simulateConnected(call);
        h.calls.simulatePeer(call, "u:7", "bob", 7, handlers::VoiceMode::Active);
        QTRY_VERIFY(h.session->call()->connected());
        const auto card = [&](int id) {
            const auto rooms = scene->voiceRooms();
            const auto found =
                std::ranges::find_if(rooms, [id](const auto& v) { return v.toMap().value("id").toInt() == id; });
            return found == rooms.end() ? QVariantMap{} : found->toMap();
        };
        QTRY_COMPARE(card(global).value("members").toList().size(), 2);
        for (const auto& v : card(global).value("members").toList()) QVERIFY(v.toMap().value("inVoice").toBool());
        for (const auto& v : card(*quiet).value("members").toList()) QVERIFY(!v.toMap().value("inVoice").toBool());
        const auto move = [&](int rev, int floor, int room) {
            h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
                .server_id = handlers::ServerId{1},
                .channel_id = handlers::ChannelId{12},
                .occupancy_revision = rev,
                .occupants = {{.user_id = handlers::UserId{42}, .floor = floor, .cell = {1, 2}, .room_id = room},
                              {.user_id = handlers::UserId{7}, .cell = {1, 1}, .room_id = *quiet}}}});
        };
        move(2, 2, global);
        QTRY_COMPARE(scene->avatars()->avatarFloor(), 2);
        QCOMPARE(h.session->call()->id(), call);
        move(3, 0, *quiet);
        QTRY_COMPARE(scene->currentRoom(), QStringLiteral("Quiet"));
        QCOMPARE(h.session->call()->id(), call);
        h.session->leaveCall();
        QTRY_VERIFY(!h.session->call());
        move(4, 2, global);
        move(5, 0, *quiet);
        QCoreApplication::processEvents();
        QVERIFY(!h.session->call());
        h.session->joinSpaceRoom(1, 12, global, 0);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->spaceRoomId(), global);
        QCOMPARE(enters, 1);
        QCOMPARE(moves, 0);
        QCOMPARE(scene->editor()->document().avatar, (Cell{1, 2, 0}));
        const auto retainedCall = h.session->call()->id();
        h.session->joinSpaceRoom(1, 12, 9999, 0); // A stale room link is rejected by admission.
        QTRY_COMPARE(enters, 2);
        QTRY_VERIFY(!scene->editor()->status().isEmpty());
        QVERIFY(h.session->call());
        QCOMPARE(h.session->call()->id(), retainedCall);
        QCOMPARE(h.session->call()->spaceRoomId(), global);
        QCOMPARE(scene->editor()->document().avatar, (Cell{1, 2, 0}));
    }

    void diagonalMonitorBoundsIncludeItsStand() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto source = Scene::from_document(document);
        QVERIFY(source);
        const auto monitor = source->place(Asset::Monitor, {1, 1});
        QVERIFY(monitor);
        QVERIFY(source->set_monitor_properties(*monitor, 4, true));
        SpacesScene scene(nullptr, false);
        scene.configureLive("Monitor", false, false);
        scene.editor()->setLiveLayout(source->document());
        scene.canvas()->setCameraOrientation(3);
        const auto object = scene.canvas()->objects().front().toMap();
        const auto quad = object.value("quad").toList();
        const auto stand = object.value("standBase").toPointF();
        QVERIFY(object.value("front").toBool());
        QCOMPARE(quad.size(), 4);
        QCOMPARE(stand.y(), (quad[2].toPointF().y() + quad[3].toPointF().y()) / 2.0 + 32.0);
        QVERIFY(stand.x() - 13 >= 0);
        QVERIFY(stand.x() + 13 <= object.value("width").toDouble());
        QVERIFY(stand.y() + 3 <= object.value("height").toDouble());
    }

    void monitorBoundsAndTextureOrientationFollowEveryFacing() {
        for (const bool diagonal : {false, true}) {
            for (int facing = 0; facing < 4; ++facing) {
                auto document = Scene::demonstration().document();
                document.objects.clear();
                auto source = Scene::from_document(document);
                QVERIFY(source);
                const auto cell = std::array<Cell, 4>{{{1, 1}, {9, 1}, {9, 8}, {1, 9}}}[facing];
                const auto monitor = source->place(Asset::Monitor, cell, static_cast<Facing>(facing));
                QVERIFY(monitor);
                QVERIFY(source->set_monitor_properties(*monitor, 8, diagonal));
                SpacesScene scene(nullptr, false);
                scene.configureLive("Monitor", false, false);
                scene.editor()->setLiveLayout(source->document());
                for (int camera = 0; camera < 4; ++camera) {
                    scene.canvas()->setCameraOrientation(camera);
                    const auto object = scene.canvas()->objects().front().toMap();
                    const auto quad = object.value("quad").toList();
                    QVERIFY(quad[1].toPointF().x() >= quad[0].toPointF().x());
                    QVERIFY(scene.canvas()->origin().y() + object.value("drawY").toDouble() >= 0);
                    QVERIFY(scene.canvas()->origin().x() + object.value("drawX").toDouble() >= 0);
                    QVERIFY(scene.canvas()->origin().y() + object.value("drawY").toDouble() +
                                object.value("height").toDouble() <=
                            scene.canvas()->extent().height());
                }
            }
        }
    }

    void newMonitorsFaceTheCameraAndDiagonalChangesKeepTheFrontVisible() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        for (int camera = 0; camera < 4; ++camera) {
            SpacesScene scene(nullptr, false);
            scene.configureLive("Monitor", true, true);
            scene.editor()->setLiveLayout(document);
            scene.canvas()->setCameraOrientation(camera);
            scene.editor()->setEditing(true);
            scene.editor()->setTool(SpaceEditSession::Tool::PlaceMonitor);
            const auto point =
                project({5 * kSubcells + kSubcells / 2, 5 * kSubcells + kSubcells / 2, 0}, static_cast<Facing>(camera));
            scene.editor()->click({point.x, point.y});
            QCOMPARE(scene.editor()->monitors().size(), 1);
            const int monitor = scene.editor()->monitors().front().toMap().value("id").toInt();
            QVERIFY(scene.canvas()->objects().front().toMap().value("front").toBool());
            scene.editor()->setMonitorProperties(4, true, monitor);
            QVERIFY(scene.editor()->objectInfo(monitor).value("monitorDiagonal").toBool());
            QVERIFY(scene.canvas()->objects().front().toMap().value("front").toBool());
            const auto saved = scene.editor()->document();
            scene.editor()->setLiveLayout(saved);
            QCOMPARE(scene.editor()->document(), saved);
            scene.editor()->setEditing(true);
            scene.editor()->rotateSelection(monitor);
            scene.editor()->rotateSelection(monitor);
            QVERIFY(!scene.canvas()->objects().front().toMap().value("front").toBool());
            const auto explicitFacing =
                std::get<GroundPlacement>(scene.editor()->document().objects.front().placement).facing;
            scene.editor()->setMonitorProperties(4, false, monitor);
            QCOMPARE(std::get<GroundPlacement>(scene.editor()->document().objects.front().placement).facing,
                     explicitFacing);
        }
    }

    void savingOneRoomPrunesOverwrittenBindingAndKeepsOtherConnectionEditsPending() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, true, true));
        auto* scene = h.session->spaceScene();
        const auto original = scene->editor()->document();
        const int monitor = scene->editor()->monitors().front().toMap().value("id").toInt();
        std::optional<SceneDocument> submitted;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path.endsWith("/space/commands")) {
                submitted = editedDocument(h, request);
                if (!submitted)
                    return {.status = 422};
                return {};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        scene->editor()->startRoomEditing();
        scene->editor()->selectRoom(1);
        QCOMPARE(scene->editor()->roomVideoConnections().size(), 1);
        scene->editor()->addVideoConnection(QStringLiteral("activity"), 0);
        QCOMPARE(scene->editor()->roomVideoConnections().size(), 2);
        scene->editor()->selectRoom(2);
        scene->editor()->addVideoConnection(QStringLiteral("activity"), 0);
        const int selectedConnection = scene->editor()->roomVideoConnections().front().toMap().value("id").toInt();
        scene->editor()->setVideoConnectionMonitor(selectedConnection, monitor, true);
        scene->editor()->saveRoom();
        QTRY_VERIFY(submitted.has_value());
        const auto savedFirst = std::ranges::find(submitted->rooms, 1, &Room::id);
        const auto savedSecond = std::ranges::find(submitted->rooms, 2, &Room::id);
        QVERIFY(savedFirst != submitted->rooms.end() && savedSecond != submitted->rooms.end());
        QCOMPARE(savedFirst->connections.size(), std::size_t(1));
        QCOMPARE(savedFirst->connections.front().source, VideoConnectionSource::Any);
        QVERIFY(savedFirst->connections.front().monitors.empty());
        QCOMPARE(savedSecond->connections.size(), std::size_t(1));
        QCOMPARE(savedSecond->connections.front().monitors, std::vector<int>{monitor});
        QCOMPARE(savedSecond->connections.front().source, VideoConnectionSource::Activity);
        QTRY_VERIFY(!scene->editor()->busy());
        QVERIFY(scene->editor()->roomEditing());
        const auto remaining = scene->editor()->document();
        const auto pendingFirst = std::ranges::find(remaining.rooms, 1, &Room::id);
        QVERIFY(pendingFirst != remaining.rooms.end());
        QCOMPARE(pendingFirst->connections.size(), std::size_t(2));
        QCOMPARE(pendingFirst->connections.back().source, VideoConnectionSource::Activity);
        QVERIFY(pendingFirst->connections.front().monitors.empty());
        QVERIFY(Scene::from_document(remaining));
        QCOMPARE(scene->editor()->monitorConnections().size(), 1);
        QCOMPARE(scene->editor()->monitorConnections().front().toMap().value("roomId").toInt(), 2);
        QCOMPARE(scene->editor()->selectedRoom(), 2);
        QVERIFY(scene->editor()->unsavedChanges());
        QCOMPARE(remaining.objects, original.objects);
    }

    void wallTilesDrawOnEitherSideOfOneWideMonitor() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        document.walls.clear();
        auto source = Scene::from_document(document);
        QVERIFY(source);
        const auto monitor = source->place(Asset::Monitor, {1, 1});
        QVERIFY(monitor);
        QVERIFY(source->set_monitor_properties(*monitor, 4, false));
        document = source->document();

        SpacesScene scene(nullptr, false);
        scene.configureLive("Monitor", true, false);
        scene.canvas()->setCameraOrientation(0);
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::ShowAllWalls);
        const QPointF overlap(102, 60);
        document.walls = {{1, {4, 1}, 0}};
        scene.editor()->setLiveLayout(document);
        const auto screen = scene.canvas()->objects().front().toMap();
        const auto wall = scene.canvas()->wallSurfaces().front().toMap();
        const auto depth = screen.value("depth").toDouble();
        QVERIFY(!screen.contains("depthParts"));
        QVERIFY(depth > wall.value("depth").toDouble());
        QVERIFY(!scene.canvas()->wallOccludes(overlap, depth, 0));
        QCOMPARE(scene.canvas()->monitorAt(overlap), *monitor);
        scene.editor()->setEditing(true);
        scene.editor()->setTool(SpaceEditSession::Tool::SelectObject);
        auto* objects = scene.canvas()->objectModel(0);
        QSignalSpy changes(objects, &QAbstractItemModel::dataChanged);
        QSignalSpy geometry(scene.canvas(), &SpaceCanvas::renderChanged);
        QSignalSpy walls(scene.canvas(), &SpaceCanvas::wallRenderChanged);
        scene.editor()->click(overlap);
        QCOMPARE(scene.editor()->selectedObject().value("id").toInt(), *monitor);
        QVERIFY(objects->get(0).value("object").toMap().value("selected").toBool());
        scene.editor()->click(overlap);
        QCOMPARE(changes.count(), 1);
        scene.editor()->click(center({0, 9}));
        QVERIFY(!objects->get(0).value("object").toMap().value("selected").toBool());
        QCOMPARE(changes.count(), 2);
        QCOMPARE(geometry.count(), 0);
        QCOMPARE(walls.count(), 0);

        document.objects.front().draw_priority = static_cast<int>(SpaceEditSession::DrawOrder::DrawBehind);
        scene.editor()->setLiveLayout(document);
        const auto behindDepth = scene.canvas()->objects().front().toMap().value("depth").toDouble();
        QVERIFY(scene.canvas()->wallOccludes(overlap, behindDepth, 0));
        QCOMPARE(scene.canvas()->monitorAt(overlap), 0);

        document.objects.front().draw_priority = static_cast<int>(SpaceEditSession::DrawOrder::AutomaticDrawOrder);
        document.walls.push_back({2, {5, 2}, 0});
        scene.editor()->setLiveLayout(document);
        const auto screenDepth = scene.canvas()->objects().front().toMap().value("depth").toDouble();
        for (const auto& value : scene.canvas()->wallSurfaces()) {
            const auto surface = value.toMap();
            const double depth = surface.value("depth").toDouble();
            if (surface.value("wallId").toInt() == 1)
                QVERIFY(depth < screenDepth);
            if (surface.value("wallId").toInt() == 2)
                QVERIFY(screenDepth < depth);
        }
        QCOMPARE(scene.canvas()->monitorAt(overlap), 0);
        scene.editor()->setEditing(true);
        scene.editor()->setTool(SpaceEditSession::Tool::SelectObject);
        scene.editor()->click(overlap);
        QVERIFY(scene.editor()->selectedObject().isEmpty());

        document.objects.front().draw_priority = static_cast<int>(SpaceEditSession::DrawOrder::DrawInFront);
        scene.editor()->setLiveLayout(document);
        const auto frontDepth = scene.canvas()->objects().front().toMap().value("depth").toDouble();
        QCOMPARE(frontDepth, screenDepth);
        QVERIFY(scene.canvas()->wallOccludes(overlap, frontDepth, 0));
        QCOMPARE(scene.canvas()->monitorAt(overlap), 0);

        // A legacy wall crossing at the panel's own depth still honors the explicit tie-break.
        document.walls = {{1, {4, 1}, 1}};
        document.objects.front().draw_priority = static_cast<int>(SpaceEditSession::DrawOrder::AutomaticDrawOrder);
        scene.editor()->setLiveLayout(document);
        const auto sameLevelWall = scene.canvas()->wallSurfaces().front().toMap().value("depth").toDouble();
        QVERIFY(scene.canvas()->objects().front().toMap().value("depth").toDouble() < sameLevelWall);
        document.objects.front().draw_priority = static_cast<int>(SpaceEditSession::DrawOrder::DrawInFront);
        scene.editor()->setLiveLayout(document);
        QVERIFY(scene.canvas()->objects().front().toMap().value("depth").toDouble() > sameLevelWall);
        QVERIFY(source->place(Asset::Chair, {4, 1}));
    }

    void wideMonitorIsOneObjectAboveItsSupport() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto source = Scene::from_document(document);
        QVERIFY(source);
        const auto monitor = source->place(Asset::Monitor, {1, 1});
        QVERIFY(monitor);
        QVERIFY(source->set_monitor_properties(*monitor, 8, false));
        SpacesScene scene(nullptr, false);
        scene.configureLive("Monitor", false, false);
        scene.canvas()->setCameraOrientation(0);
        scene.editor()->setLiveLayout(source->document());
        const auto screen = scene.canvas()->objects().front().toMap();
        QCOMPARE(scene.canvas()->objects().size(), 1);
        QVERIFY(!screen.contains("depthParts"));
        const auto support = source->footprint(*source->object(*monitor));
        for (const auto cell : support) QVERIFY(screen.value("depth").toDouble() >= scene.canvas()->cellDepth(cell));
    }

    void wideMonitorOccludesRearWallWithoutCoveringNearerPartition() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto layout = Scene::from_document(document);
        QVERIFY(layout);
        const auto monitor = layout->place(Asset::Monitor, {1, 1});
        QVERIFY(monitor);
        QVERIFY(layout->set_monitor_properties(*monitor, 8, false));
        document = layout->document();
        const Wall rear{1, {8, 1}, 0};
        const Wall partition{2, {5, 2}, 1};
        document.walls = {rear, partition};

        SpacesScene scene(nullptr, false);
        scene.configureLive("Monitor", true, false);
        auto* canvas = scene.canvas();
        canvas->setCameraOrientation(0);
        canvas->setWallMode(SpaceCanvas::WallMode::ShowAllWalls);

        const QPointF rearOverlap(232, 110), rearBelowScreen(232, 138), partitionOverlap(92, 56);
        auto partitionOnly = document;
        partitionOnly.walls = {partition};
        scene.editor()->setLiveLayout(partitionOnly);
        QCOMPARE(canvas->monitorAt(partitionOverlap), 0);
        auto rearOnly = document;
        rearOnly.walls = {rear};
        scene.editor()->setLiveLayout(rearOnly);
        QCOMPARE(canvas->monitorAt(partitionOverlap), *monitor);
        const auto rearSurface = canvas->wallSurfaces().front().toMap();
        QVERIFY(canvas->wallOccludes(rearOverlap, rearSurface.value("depth").toDouble() - .01, 0));

        for (const auto priority :
             {SpaceEditSession::DrawOrder::AutomaticDrawOrder, SpaceEditSession::DrawOrder::DrawInFront}) {
            document.objects.front().draw_priority = static_cast<int>(priority);
            scene.editor()->setLiveLayout(document);
            QCOMPARE(canvas->objects().size(), 1);
            const auto screen = canvas->objects().front().toMap();
            QVERIFY(!screen.contains("depthParts"));
            const double depth = screen.value("depth").toDouble();
            QVERIFY(depth < canvas->wallSurfaces().front().toMap().value("depth").toDouble());
            QVERIFY(canvas->wallOccludes(partitionOverlap, depth, 0));
            QVERIFY(canvas->wallOccludes(rearBelowScreen, depth, 0));
            QVERIFY(!canvas->wallOccludes(rearOverlap, depth, 0));
            QCOMPARE(canvas->monitorAt(rearOverlap), *monitor);
            QCOMPARE(canvas->monitorAt(partitionOverlap), 0);
        }
    }

    void groupedMonitorAndBoundaryWallsKeepWholeArtworkAcrossAllCameras() {
        auto catalog = std::make_shared<Catalog>();
        catalog->version = "group-order-fixture";
        catalog->style = "clay";
        catalog->styles = {"clay"};
        CatalogGround grass;
        grass.id = "grass";
        grass.terrain = Terrain::Grass;
        grass.appearance = {8, PatternMode::Fixed};
        catalog->ground.emplace(Terrain::Grass, grass);
        auto finish = grass;
        finish.id = "wall-plaster";
        finish.terrain = Terrain::NaturalStone;
        finish.wall_finish = true;
        catalog->ground.emplace(finish.terrain, finish);
        QImage image(16, 16, QImage::Format_ARGB32);
        image.fill(Qt::white);
        const space_view::Raster raster(image);
        const auto source = raster.source();
        CatalogItem monitor;
        monitor.id = "monitor-8";
        monitor.asset = Asset::Monitor;
        monitor.placement = "floor";
        monitor.footprint = {{3, 0}, {4, 0}};
        monitor.monitor_width = 8;
        for (int camera = 0; camera < 4; ++camera) {
            CatalogView view;
            view.variant = "default";
            view.facing = static_cast<Facing>(camera);
            view.image = {"fixture", source.toStdString(), 16, 16, 8, 16};
            view.screens = {{"main", {{{0, 0}, {16, 0}, {16, 16}, {0, 16}}}}};
            monitor.views.push_back(std::move(view));
        }
        catalog->items.emplace(monitor.asset, monitor);
        auto document = Scene::demonstration().document();
        document.objects = {{1, Asset::Monitor, GroundPlacement{{1, 1}, Facing::NorthEast}}};
        document.rooms.clear();
        document.tiles.assign(document.width * document.height, Tile{});
        document.catalog = catalog;
        document.avatar = document.spawn = {0, 0};
        document.walls.clear();
        for (int x = 1; x <= 8; ++x) document.walls.push_back({x, {x, 1}, 0});
        document.walls.push_back({20, {5, 2}, 1});
        QVERIFY(Scene::from_document(document));
        SpacesScene scene(nullptr, false);
        scene.configureLive("Grouped monitor", true, false);
        scene.editor()->setLiveLayout(document);
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::ShowAllWalls);
        for (int camera = 0; camera < 4; ++camera) {
            scene.canvas()->setCameraOrientation(camera);
            auto* objects = scene.canvas()->objectModel(0);
            QCOMPARE(objects->rowCount(), 1);
            const auto object = objects->get(0).value("object").toMap();
            QCOMPARE(object.value("source").toString(), source);
            QVERIFY(!object.contains("depthParts"));
            QVERIFY(!object.contains("depthMask"));
            auto* tiles = scene.canvas()->tileModel(0);
            for (int i = 0; i < tiles->rowCount(); ++i) {
                const auto tile = tiles->get(i).value("tile").toMap();
                if (tile.value("cellY").toInt() == 1 && tile.value("cellX").toInt() >= 1 &&
                    tile.value("cellX").toInt() <= 8)
                    QVERIFY(tile.value("depth").toDouble() < object.value("depth").toDouble());
            }
            const auto normal = rotated({0, 1, 0}, static_cast<Facing>(camera));
            auto* walls = scene.canvas()->wallModel(0);
            const auto raw = scene.canvas()->wallSurfaces();
            for (int i = 0; i < walls->rowCount(); ++i) {
                const auto wall = walls->get(i).value("wallRecord").toMap();
                QCOMPARE(wall.value("source"), raw[i].toMap().value("source"));
                if (wall.value("wallId").toInt() <= 8)
                    QCOMPARE(object.value("depth").toDouble() > wall.value("depth").toDouble(),
                             normal.x + normal.y > 0);
            }
        }
    }

    void maskedArtworkKeepsOriginalPixelsAcrossCacheEviction() {
        space_view::ArtworkCache cache;
        QImage original(8, 8, QImage::Format_ARGB32_Premultiplied);
        original.fill(Qt::red);
        space_view::Raster raster(original);
        const auto source = raster.source();
        auto masked = cache.image(source);
        QCOMPARE(masked.cacheKey(), original.cacheKey());
        masked.setPixelColor(2, 3, Qt::transparent);
        QCOMPARE(cache.image(source).pixelColor(2, 3), QColor(Qt::red));
        cache.clear();
        const auto restored = cache.image(source);
        QCOMPARE(restored.convertToFormat(original.format()), original);
        QCOMPARE(cache.image(source).cacheKey(), restored.cacheKey());
        raster = {};
        QVERIFY(cache.image(source).isNull());
    }

    void groupedGroundPreservesStraightWallBasesAcrossAllCameras() {
        auto catalog = std::make_shared<Catalog>();
        catalog->version = "wall-base-overlap";
        catalog->style = "clay";
        catalog->styles = {"clay"};
        CatalogGround grass;
        grass.id = "grass";
        grass.terrain = Terrain::Grass;
        grass.appearance = {8, PatternMode::Fixed};
        catalog->ground.emplace(grass.terrain, grass);
        auto finish = grass;
        finish.id = "wall-plaster";
        finish.terrain = Terrain::NaturalStone;
        finish.wall_finish = true;
        catalog->ground.emplace(finish.terrain, finish);
        auto document = Scene::demonstration().document();
        document.catalog = catalog;
        document.objects.clear();
        document.rooms.clear();
        document.tiles.assign(document.width * document.height, Tile{});
        document.avatar = document.spawn = {0, 0};
        SpacesScene scene(nullptr, false);
        scene.configureLive("Wall base", false);
        for (const int axis : {0, 1}) {
            document.walls.clear();
            for (int along = 3; along <= 5; ++along)
                document.walls.push_back({along, axis == 0 ? Cell{along, 3} : Cell{3, along}, axis});
            QVERIFY(Scene::from_document(document));
            scene.editor()->setLiveLayout(document);
            for (int camera = 0; camera < 4; ++camera) {
                scene.canvas()->setCameraOrientation(camera);
                const auto facing = static_cast<Facing>(camera);
                const auto normal = rotated(axis == 0 ? Position{0, 1, 0} : Position{1, 0, 0}, facing);
                const int across = normal.x + normal.y > 0 ? kWallHalfThickness : -kWallHalfThickness;
                for (const auto mode : {SpaceCanvas::WallMode::ShowAllWalls, SpaceCanvas::WallMode::ShowLowWalls}) {
                    scene.canvas()->setWallMode(mode);
                    auto* tiles = scene.canvas()->tileModel(0);
                    // Ground must leave the physical wall base visible even though the tile draws later.
                    for (const auto& wall : document.walls) {
                        auto cell = wall.cell;
                        if (across < 0) {
                            if (axis == 0)
                                --cell.y;
                            else
                                --cell.x;
                        }
                        QVariantMap tile;
                        for (int row = 0; row < tiles->rowCount(); ++row) {
                            const auto value = tiles->get(row).value("tile").toMap();
                            if (value.value("cellX").toInt() == cell.x && value.value("cellY").toInt() == cell.y)
                                tile = value;
                        }
                        QVERIFY(!tile.isEmpty());
                        const auto mask = space_view::resourceImage(tile.value("depthMask").toString().toStdString());
                        QVERIFY(!mask.isNull());
                        const auto top = space_view::resourceImage(tile.value("topDepthMask").toString().toStdString());
                        QVERIFY(!top.isNull());
                        QCOMPARE(top.width(), mask.width() / 2);
                        QCOMPARE(top.height(), top.width());
                        // Only the edge at the wall is cut away. Its opposite edge must
                        // meet the next full tile without a transparent strip.
                        for (int i = top.width() / 4; i < 3 * top.width() / 4; ++i) {
                            const auto alpha = [&](int distance) {
                                return qAlpha(normal.x ? top.pixel(distance, i) : top.pixel(i, distance));
                            };
                            QCOMPARE(alpha(1), 0);
                            QCOMPARE(alpha(top.width() / 2), 255);
                            QCOMPARE(alpha(top.width() - 1), 255);
                        }
                        for (const int along : {1, 8, 15}) {
                            const auto foot = project({wall.cell.x * kSubcells + (axis == 0 ? along : across),
                                                       wall.cell.y * kSubcells + (axis == 0 ? across : along),
                                                       0},
                                                      facing);
                            const QPointF point(foot.x, foot.y - .5);
                            const int x = std::floor((point.x() - tile.value("x").toDouble()) *
                                                     driscord::spaces::render::kDepthSamplesPerPixel);
                            const int y = std::floor((point.y() - tile.value("y").toDouble()) *
                                                     driscord::spaces::render::kDepthSamplesPerPixel);
                            QVERIFY(mask.valid(x, y));
                            QCOMPARE(qAlpha(mask.pixel(x, y)), 0);
                        }
                    }
                }
            }
        }
    }

    void groupedWallDecorationsRespectMountedSideAcrossAllCameras() {
        auto catalog = std::make_shared<Catalog>();
        catalog->version = "wall-decoration-order";
        catalog->style = "clay";
        catalog->styles = {"clay"};
        CatalogGround grass;
        grass.id = "grass";
        grass.terrain = Terrain::Grass;
        grass.appearance = {8, PatternMode::Fixed};
        catalog->ground.emplace(grass.terrain, grass);
        auto finish = grass;
        finish.id = "wall-plaster";
        finish.terrain = Terrain::NaturalStone;
        finish.wall_finish = true;
        catalog->ground.emplace(finish.terrain, finish);
        QImage image(16, 16, QImage::Format_ARGB32);
        image.fill(Qt::white);
        const space_view::Raster raster(image);
        const auto source = raster.source();
        for (const auto asset : {Asset::Chair, Asset::Succulent}) {
            CatalogItem item;
            item.id = asset == Asset::Chair ? "decoration" : "window";
            item.asset = asset;
            item.placement = "wall";
            item.wall_kind = item.id;
            item.wall_max_height = kWallHeight;
            for (int facing = 0; facing < 4; ++facing) {
                CatalogView view;
                view.variant = "default";
                view.facing = static_cast<Facing>(facing);
                view.image = {"fixture", source.toStdString(), 16, 16, 8, 16};
                item.views.push_back(std::move(view));
            }
            catalog->items.emplace(asset, std::move(item));
        }
        for (const int axis : {0, 1}) {
            auto document = Scene::demonstration().document();
            document.catalog = catalog;
            document.objects = {{1, Asset::Chair, WallMount{1, 0, 8, 16}},
                                {2, Asset::Chair, WallMount{1, 1, 8, 16}},
                                {3, Asset::Succulent, WallMount{2, 0, 8, 0}}};
            document.walls = {{1, {2, 2}, axis}, {2, {4, 4}, axis}};
            document.rooms.clear();
            document.tiles.assign(document.width * document.height, Tile{});
            document.avatar = document.spawn = {0, 0};
            QVERIFY(Scene::from_document(document));
            SpacesScene scene(nullptr, false);
            scene.configureLive("Decorations", true, false);
            scene.editor()->setLiveLayout(document);
            scene.canvas()->setWallMode(SpaceCanvas::WallMode::ShowAllWalls);
            for (int camera = 0; camera < 4; ++camera) {
                scene.canvas()->setCameraOrientation(camera);
                const auto normal =
                    rotated(axis == 0 ? Position{0, 1, 0} : Position{1, 0, 0}, static_cast<Facing>(camera));
                const int front = normal.x + normal.y > 0 ? 1 : 0;
                const auto walls = scene.canvas()->wallSurfaces();
                for (const auto& value : scene.canvas()->objects()) {
                    const auto object = value.toMap();
                    const int id = object.value("id").toInt();
                    const int host = id == 3 ? 2 : 1;
                    const bool inFront = id == 3 || id - 1 == front;
                    for (const auto& surface : walls) {
                        const auto wall = surface.toMap();
                        if (wall.value("wallId").toInt() == host)
                            QCOMPARE(object.value("depth").toDouble() > wall.value("depth").toDouble(), inFront);
                    }
                }
            }
        }
    }

    void overlappingObjectPriorityAppliesToTheWholeChairAndMonitor() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto source = Scene::from_document(document);
        QVERIFY(source);
        const auto monitor = source->place(Asset::Monitor, {1, 1});
        QVERIFY(monitor);
        QVERIFY(source->set_monitor_properties(*monitor, 4, false));
        const auto chair = source->place(Asset::Chair, {4, 0});
        QVERIFY(chair);
        const auto closerChair = source->place(Asset::Chair, {4, 1});
        QVERIFY(closerChair);
        SpacesScene scene(nullptr, false);
        scene.configureLive("Monitor", true, false);
        scene.canvas()->setCameraOrientation(0);
        scene.editor()->setLiveLayout(source->document());
        scene.editor()->setEditing(true);
        const auto depth = [&](int id) {
            for (const auto& value : scene.canvas()->objects()) {
                const auto object = value.toMap();
                if (object.value("id").toInt() == id)
                    return object.contains("depthParts") ? std::numeric_limits<double>::quiet_NaN()
                                                         : object.value("depth").toDouble();
            }
            return std::numeric_limits<double>::quiet_NaN();
        };
        const auto inFront = [&](int front, int back) { return depth(front) > depth(back); };
        QVERIFY(inFront(*chair, *monitor));
        scene.editor()->setObjectDrawPriority(*chair, SpaceEditSession::DrawOrder::DrawBehind);
        QCOMPARE(scene.editor()->objectInfo(*chair).value("drawPriority").toInt(), -1);
        QVERIFY(inFront(*monitor, *chair));
        QVERIFY(depth(*chair) >= scene.canvas()->cellDepth({4, 0}));
        QVERIFY(scene.editor()->canUndo());
        scene.editor()->undoEdit();
        QCOMPARE(scene.editor()->objectInfo(*chair).value("drawPriority").toInt(), 0);
        QVERIFY(inFront(*chair, *monitor));
        scene.editor()->setObjectDrawPriority(*monitor, SpaceEditSession::DrawOrder::DrawInFront);
        QCOMPARE(scene.editor()->objectInfo(*monitor).value("drawPriority").toInt(), 1);
        QVERIFY(inFront(*monitor, *chair));
        QVERIFY(inFront(*closerChair, *monitor));
    }

    void monitorHitTestingKeepsForegroundAvatarInteractions() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        auto source = Scene::from_document(document);
        QVERIFY(source);
        const auto monitor = source->place(Asset::Monitor, {1, 1});
        QVERIFY(monitor);
        QVERIFY(source->set_monitor_properties(*monitor, 4, false));
        QVERIFY(source->set_elevation({3, 2}, 2));
        SpacesScene scene(nullptr, false);
        scene.configureLive("Monitor", false, false);
        scene.editor()->setLiveLayout(source->document());
        const QPointF overlap(32, 30);
        QCOMPARE(scene.canvas()->monitorAt(overlap), *monitor);
        scene.setLiveOccupants({QVariantMap{{"userId", 7}, {"cellX", 3}, {"cellY", 2}, {"floor", 0}}}, {2, 7});
        QCOMPARE(scene.canvas()->monitorAt(overlap), 0);
        QCOMPARE(scene.canvas()->memberAt(overlap), 7);
        scene.setLiveOccupants({}, {2, 7});
        QCOMPARE(scene.canvas()->monitorAt(overlap), *monitor);
        scene.canvas()->setCameraOrientation(2);
        const auto back = scene.canvas()->objects().front().toMap();
        QVERIFY(!back.value("front").toBool());
        QPointF center;
        for (const auto& point : back.value("quad").toList()) center += point.toPointF() / 4.0;
        center += QPointF(back.value("x").toDouble(), back.value("y").toDouble());
        QCOMPARE(scene.canvas()->monitorAt(center), 0);
    }

    void monitorsUseDetachedLeasesAndDisabledPlaybackStillOpensTheirRoomViewer() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false, true));
        auto* scene = h.session->spaceScene();
        scene->setAutoJoinVoice(false);
        h.session->joinSpace(1, 12);
        QTRY_VERIFY(!scene->members().isEmpty());
        scene->setMonitorPlaybackEnabled(false);
        QVERIFY(!h.session->call());
        const int object = scene->editor()->monitors().front().toMap().value("id").toInt();
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = handlers::ChannelId{1201},
                                             .elapsed_ms = 1000,
                                             .peers = {{.id = handlers::PeerId{"PA_bob"},
                                                        .user = test_support::user(7, "bob", 1, "Bob B"),
                                                        .voice = handlers::VoiceMode::Active,
                                                        .publishing = {handlers::ConnectionId::Screen}}}}}});
        QTRY_VERIFY(h.session->monitorVideos().contains(QString::number(object)));
        QVERIFY(h.calls.joins.isEmpty());
        QVERIFY(h.calls.videoPreviews.isEmpty());
        QObject first, second;
        const auto sink = h.session->setMonitorPreview(&first, object, true);
        QCOMPARE(sink, QStringLiteral("preview:PA_bob"));
        QCOMPARE(h.calls.videoPreviews.size(), 1);
        const auto target = h.calls.videoPreviews.constBegin().value();
        QCOMPARE(target.channel, handlers::ChannelId{1201});
        QCOMPARE(target.space_channel_id, 12);
        QCOMPARE(target.space_room_id, 1);
        QCOMPARE(h.session->setMonitorPreview(&second, object, true), sink);
        QCOMPARE(h.calls.videoPreviews.size(), 2);
        h.session->setMonitorPreview(&first, object, false);
        QCOMPARE(h.calls.videoPreviews.size(), 1);
        h.session->setMonitorPreview(&second, object, false);
        QVERIFY(h.calls.videoPreviews.isEmpty());
        {
            QObject transient;
            h.session->setMonitorPreview(&transient, object, true);
            QCOMPARE(h.calls.videoPreviews.size(), 1);
        }
        QVERIFY(h.calls.videoPreviews.isEmpty());
        QSignalSpy viewer(h.session.get(), &Session::monitorViewerRequested);
        h.session->openMonitor(object);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{1201});
        QCOMPARE(h.session->call()->spaceChannelId(), handlers::ChannelId{12});
        h.calls.simulateConnected(h.session->call()->id());
        QTest::qWait(30);
        QCOMPARE(viewer.count(), 0);
        h.calls.simulatePeer(h.session->call()->id(),
                             "u:7",
                             "bob",
                             7,
                             handlers::VoiceMode::Active,
                             driscord::call::Stream::Live);
        QTRY_COMPARE(viewer.count(), 1);
        QCOMPARE(viewer.front()[0].toInt(), 7);
        QVERIFY(!scene->monitorPlaybackEnabled());
        QVERIFY(h.calls.videoPreviews.isEmpty());
        QTRY_COMPARE(h.session->monitorVideos().value(QString::number(object)).toMap().value("sinkId").toString(),
                     QStringLiteral("u:7"));
        QCOMPARE(h.session->monitorVideos().value(QString::number(object)).toMap().value("previewSinkId").toString(),
                 sink);
        QObject joinedPreview;
        QCOMPARE(h.session->setMonitorPreview(&joinedPreview, object, true), sink);
        QCOMPARE(h.calls.videoPreviews.size(), 1);
        h.session->setMonitorPreview(&joinedPreview, object, false);
        QVERIFY(h.calls.videoPreviews.isEmpty());
    }

    void leavingSpaceCancelsThePendingMonitorViewer() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false, true));
        auto* scene = h.session->spaceScene();
        scene->setAutoJoinVoice(false);
        h.session->joinSpace(1, 12);
        QTRY_VERIFY(!scene->members().isEmpty());
        const int monitor = scene->editor()->monitors().front().toMap().value("id").toInt();
        QSignalSpy viewer(h.session.get(), &Session::monitorViewerRequested);
        h.session->openMonitor(monitor);
        QTRY_VERIFY(h.session->call());
        const auto oldCall = h.session->call()->id();
        QCOMPARE(viewer.count(), 0);
        h.session->leaveSpace();
        QTRY_VERIFY(!h.session->call());
        h.calls.simulateConnected(oldCall);
        QTest::qWait(50);
        QCOMPARE(viewer.count(), 0);
        QVERIFY(!h.session->call());
    }

    void monitorRoutingAndClickTargetsStayRoomScopedAcrossThreeFloors() {
        auto document = Scene::demonstration().document();
        document.objects.clear();
        document.rooms.clear();
        document.floors = {{1, document.tiles}, {2, document.tiles}};
        for (int floor = 0; floor < 3; ++floor) {
            Room room{.id = floor + 1,
                      .name = "Floor " + std::to_string(floor),
                      .polygon = {{0, 0}, {4, 0}, {4, 5}, {0, 5}},
                      .voice = true,
                      .floor = floor,
                      .voice_channel_id = 1201 + floor};
            document.rooms.push_back(std::move(room));
        }
        document.objects = {
            {101, Asset::Monitor, GroundPlacement{{6, 7, 2}, Facing::NorthEast}},
            {102, Asset::Monitor, GroundPlacement{{6, 7, 1}, Facing::NorthEast}},
            {103, Asset::Monitor, GroundPlacement{{6, 7, 0}, Facing::NorthEast}},
            {104, Asset::Monitor, GroundPlacement{{9, 7, 2}, Facing::NorthEast}},
            {105, Asset::Monitor, GroundPlacement{{9, 7, 0}, Facing::NorthEast}},
            {106, Asset::Monitor, GroundPlacement{{9, 7, 1}, Facing::NorthEast}},
        };
        document.rooms[0].connections = {{1, VideoConnectionSource::Any, 0, {101, 102}}};
        document.rooms[1].connections = {{1, VideoConnectionSource::UserBroadcast, 8, {103, 104}}};
        document.rooms[2].connections = {{1, VideoConnectionSource::Any, 0, {105, 106}}};
        QVERIFY(Scene::from_document(document));

        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false, false, &document));
        auto* scene = h.session->spaceScene();
        scene->setAutoJoinVoice(false);
        h.session->joinSpace(1, 12);
        QTRY_VERIFY(!scene->members().isEmpty());
        QVERIFY(!h.session->call());
        const auto publish = [&h](int room, const std::vector<int>& users) {
            handlers::PresenceRoom presence{.channel_id = handlers::ChannelId{1200 + room}, .elapsed_ms = 1000};
            for (const int user : users)
                presence.peers.push_back({.id = handlers::PeerId{"PA_" + std::to_string(user)},
                                          .user = test_support::user(user, "user" + std::to_string(user)),
                                          .voice = handlers::VoiceMode::Active,
                                          .publishing = {handlers::ConnectionId::Screen}});
            h.gateway.frame(handlers::ServerFrame{handlers::PresenceFrame{.room = std::move(presence)}});
        };
        const auto info = [&h](int monitor) {
            return h.session->monitorVideos().value(QString::number(monitor)).toMap();
        };
        publish(1, {7, 10});
        publish(2, {8});
        publish(3, {9});
        QTRY_VERIFY(info(101).value("available").toBool() && info(102).value("available").toBool() &&
                    info(103).value("available").toBool() && info(105).value("available").toBool());
        QCOMPARE(info(103), info(104));
        QVERIFY(!info(106).value("available").toBool());
        const auto firstAssignment = info(101).value("userId");
        const auto secondAssignment = info(102).value("userId");
        QVERIFY(firstAssignment != secondAssignment);
        QCOMPARE(QSet<int>({firstAssignment.toInt(), secondAssignment.toInt()}), QSet<int>({7, 10}));
        for (const auto& [monitor, room] :
             std::array<std::pair<int, int>, 6>{{{101, 1}, {102, 1}, {103, 2}, {104, 2}, {105, 3}, {106, 3}}}) {
            QCOMPARE(info(monitor).value("roomId").toInt(), room);
            QCOMPARE(info(monitor).value("floor").toInt(), room - 1);
            QCOMPARE(info(monitor).value("channelId").toInt(), 1200 + room);
            QVERIFY(!info(monitor).value("joined").toBool());
        }
        publish(1, {10, 7});
        QTest::qWait(30);
        QCOMPARE(info(101).value("userId"), firstAssignment);
        QCOMPARE(info(102).value("userId"), secondAssignment);
        for (int floor = 0; floor < 3; ++floor) {
            scene->canvas()->setViewedFloor(floor);
            QCOMPARE(info(103).value("floor").toInt(), 1);
            QCOMPARE(info(105).value("floor").toInt(), 2);
        }

        QObject lowerSource, middleSource, upperSource;
        h.session->setMonitorPreview(&lowerSource, 101, true);
        h.session->setMonitorPreview(&middleSource, 103, true);
        h.session->setMonitorPreview(&upperSource, 105, true);
        QCOMPARE(h.calls.videoPreviews.size(), 3);
        for (const auto& target : h.calls.videoPreviews) {
            QCOMPARE(target.space_channel_id, 12);
            QCOMPARE(target.space_floor, target.space_room_id - 1);
            QCOMPARE(target.channel.value, 1200 + target.space_room_id);
        }

        const auto layout = test_support::SpaceLayout{.revision = 1, .document = encode_document(document)};
        QJsonObject enteredTarget;
        int occupancyRevision = 1;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.path == "/servers/1/channels/12/space/manifest" && request.method == "GET")
                return {.body = test_support::spaceManifest(layout)};
            if (request.path.endsWith("/space/enter")) {
                enteredTarget = QJsonDocument::fromJson(request.body).object().value("target").toObject();
                const QJsonObject occupant{{"user_id", 42},
                                           {"cell", QJsonArray{0, 1}},
                                           {"room_id", enteredTarget.value("room_id")},
                                           {"floor", enteredTarget.value("floor")}};
                return {.body = QJsonDocument(QJsonObject{{"occupancy_revision", ++occupancyRevision},
                                                          {"occupants", QJsonArray{occupant}}})
                                    .toJson(QJsonDocument::Compact)};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        QSignalSpy viewers(h.session.get(), &Session::monitorViewerRequested);
        // The clicked monitor is on floor zero, but its source room is on floor two.
        scene->canvas()->setViewedFloor(0);
        h.session->openMonitor(105);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(enteredTarget.value("room_id").toInt(), 3);
        QCOMPARE(enteredTarget.value("floor").toInt(), 2);
        QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{1203});
        h.calls.simulateConnected(h.session->call()->id());
        h.calls.simulatePeer(h.session->call()->id(),
                             "u:9",
                             "upper",
                             9,
                             handlers::VoiceMode::Active,
                             driscord::call::Stream::Live);
        QTRY_COMPARE(viewers.count(), 1);
        QCOMPARE(viewers.back()[0].toInt(), 9);
        QTRY_VERIFY(info(105).value("joined").toBool());
        QCOMPARE(info(105).value("sinkId").toString(), QStringLiteral("u:9"));
        QVERIFY(!info(103).value("joined").toBool());
        QVERIFY(!info(101).value("joined").toBool());

        // The next clicked monitor is on floor two and leads to the middle floor instead.
        scene->canvas()->setViewedFloor(2);
        h.session->openMonitor(104);
        QTRY_VERIFY(h.session->call() && h.session->call()->channelId() == handlers::ChannelId{1202});
        QCOMPARE(enteredTarget.value("room_id").toInt(), 2);
        QCOMPARE(enteredTarget.value("floor").toInt(), 1);
        h.calls.simulateConnected(h.session->call()->id());
        h.calls.simulatePeer(h.session->call()->id(),
                             "u:8",
                             "middle",
                             8,
                             handlers::VoiceMode::Active,
                             driscord::call::Stream::Live);
        QTRY_COMPARE(viewers.count(), 2);
        QCOMPARE(viewers.back()[0].toInt(), 8);
        QTRY_COMPARE(info(103).value("sinkId").toString(), QStringLiteral("u:8"));
        QCOMPARE(info(104).value("sinkId").toString(), QStringLiteral("u:8"));
        QCOMPARE(info(105).value("sinkId").toString(), QStringLiteral("preview:PA_9"));
        QVERIFY(!info(105).value("joined").toBool());
        QCOMPARE(info(101).value("userId"), firstAssignment);
        QCOMPARE(info(102).value("userId"), secondAssignment);
        h.session->setMonitorPreview(&lowerSource, 101, false);
        h.session->setMonitorPreview(&middleSource, 103, false);
        h.session->setMonitorPreview(&upperSource, 105, false);
        QVERIFY(h.calls.videoPreviews.isEmpty());
    }

    void monitorsAndConnectionsRoundTripLocalDocuments() {
        spaces_documents::Scenes scenes{Scene::demonstration(false, "workshop"),
                                        Scene::demonstration(true, "garden"),
                                        Scene::demonstration(false, "quiet")};
        auto document = scenes[0].document();
        document.objects.clear();
        auto configured = Scene::from_document(document);
        QVERIFY(configured);
        const auto monitor = configured->place(Asset::Monitor, {0, 0});
        const auto room = configured->add_room("Video", {{7, 0}, {12, 0}, {12, 5}, {7, 5}});
        QVERIFY(monitor && room);
        QVERIFY(configured->set_monitor_properties(*monitor, 6, true));
        const auto connection = configured->add_video_connection(*room, VideoConnectionSource::UserBroadcast, 42);
        QVERIFY(connection);
        QVERIFY(configured->set_video_connection_monitor(*room, *connection, *monitor, true));
        scenes[0] = std::move(*configured);
        const auto decoded = spaces_documents::decode(spaces_documents::encode(scenes));
        QVERIFY(decoded);
        QCOMPARE((*decoded)[0].document(), scenes[0].document());
    }

    void monitorPlaybackDefaultsOnPersistsAndDoesNotEditTheScene() {
        QSettings settings;
        const auto previous = settings.value("spaces/monitorPlaybackEnabled");
        const auto restore = qScopeGuard([&] {
            if (previous.isValid())
                settings.setValue("spaces/monitorPlaybackEnabled", previous);
            else
                settings.remove("spaces/monitorPlaybackEnabled");
        });
        settings.remove("spaces/monitorPlaybackEnabled");
        SpacesScene scene(nullptr, false);
        QVERIFY(scene.monitorPlaybackEnabled());
        scene.restoreMovementPreference();
        QVERIFY(scene.monitorPlaybackEnabled());
        QSignalSpy changed(&scene, &SpacesScene::changed);
        QSignalSpy preference(&scene, &SpacesScene::monitorPlaybackEnabledChanged);
        scene.setMonitorPlaybackEnabled(false);
        QVERIFY(!scene.monitorPlaybackEnabled());
        QCOMPARE(preference.count(), 1);
        QCOMPARE(changed.count(), 0);
        SpacesScene restored(nullptr, false);
        restored.restoreMovementPreference();
        QVERIFY(!restored.monitorPlaybackEnabled());
        scene.setMonitorPlaybackEnabled(true);
        restored.restoreMovementPreference();
        QVERIFY(restored.monitorPlaybackEnabled());
    }

    void physicalOccupantsUpdateWhenRemoteVoicePresenceChanges() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        auto* scene = h.session->spaceScene();
        const auto inVoice = [scene] {
            for (const auto& value : scene->members())
                if (value.toMap().value("userId").toInt() == 7)
                    return value.toMap().value("inVoice").toBool();
            return false;
        };
        QVERIFY(!inVoice());
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = handlers::ChannelId{1201},
                                             .elapsed_ms = 60'000,
                                             .peers = {{.id = handlers::PeerId{"p9"},
                                                        .user = test_support::user(7, "bob", 1, "Bob B"),
                                                        .voice = handlers::VoiceMode::Active,
                                                        .publishing = {}}}}}});
        QTRY_VERIFY(inVoice());
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = handlers::ChannelId{1201}, .elapsed_ms = 0, .peers = {}}}});
        QTRY_VERIFY(!inVoice());
        QCOMPARE(scene->members().size(), 3);
        const auto conversations = scene->voiceRooms();
        QCOMPARE(conversations.front().toMap().value("members").toList().size(), 2);
    }
    void targetedObjectPropertiesAndDeleteToolKeepParentSelection() {
        SpacesScene view(nullptr, false);
        auto source = Scene::demonstration();
        view.configureLive("Objects", true, true);
        view.editor()->setLiveLayout(source.document());
        view.editor()->setEditing(true);
        view.editor()->selectObject(1);
        const auto slotValues = view.editor()->selectedObject().value("slots").toList();
        const int child = slotValues[2].toMap().value("objectId").toInt();
        QVERIFY(child > 0);
        view.editor()->setObjectMirrored(true, child);
        QVERIFY(view.editor()->objectInfo(child).value("mirrored").toBool());
        QCOMPARE(view.editor()->selectedObject().value("id").toInt(), 1);
        view.editor()->removeSelection(child);
        QVERIFY(view.editor()->objectInfo(child).isEmpty());
        QCOMPARE(view.editor()->selectedObject().value("id").toInt(), 1);
        view.editor()->undoEdit();
        QVERIFY(!view.editor()->objectInfo(child).isEmpty());
        view.editor()->selectObject(child);
        view.editor()->removeSelection(child);
        QCOMPARE(view.editor()->selectedObject().value("id").toInt(), 1);
        view.editor()->undoEdit();
        view.editor()->setTool(SpaceEditSession::Tool::DeleteObject);
        const auto before = view.editor()->document();
        view.editor()->click(center({0, 0}));
        QCOMPARE(view.editor()->document(), before);
        // Hit an opaque sprite pixel, using the same draw anchor as the renderer.
        auto document = source.document();
        document.objects = {{1, Asset::Planter, GroundPlacement{{0, 0}, Facing::NorthEast}}};
        view.editor()->setLiveLayout(document);
        view.editor()->setEditing(true);
        view.editor()->setTool(SpaceEditSession::Tool::DeleteObject);
        const QImage image(QStringLiteral(":/spaces/planter-0.png"));
        bool hit = false;
        for (const auto& value : view.canvas()->objects()) {
            const auto draw = value.toMap();
            if (draw.value("id").toInt() != 1)
                continue;
            const QPointF position(draw.value("x").toDouble(), draw.value("y").toDouble());
            for (int y = 0; y < image.height() && !hit; ++y)
                for (int x = 0; x < image.width() && !hit; ++x)
                    if (qAlpha(image.pixel(x, y))) {
                        view.editor()->click(position + QPointF(x, y));
                        hit = view.editor()->objectInfo(1).isEmpty();
                    }
        }
        QVERIFY(hit);
        QCOMPARE(view.editor()->tool(), SpaceEditSession::Tool::DeleteObject);
        view.editor()->undoEdit();
        QVERIFY(!view.editor()->objectInfo(1).isEmpty());
        view.editor()->setLivePermissions(false);
        const auto protectedDocument = view.editor()->document();
        view.editor()->removeSelection(1);
        view.editor()->setObjectMirrored(true, 1);
        QCOMPARE(view.editor()->document(), protectedDocument);
    }
    void roomColorPreviewDoesNotMutateTheDraftOrHistory() {
        SpacesScene view(nullptr, false);
        auto source = Scene::demonstration();
        const auto id = source.add_room("Preview", {{0, 0}, {4, 0}, {4, 4}, {0, 4}});
        QVERIFY(id);
        view.configureLive("Rooms", false, true);
        view.editor()->setLiveLayout(source.document());
        view.editor()->startRoomEditing();
        view.editor()->selectRoom(*id);
        const auto before = view.editor()->document();
        const auto original = view.editor()->roomColor();
        view.editor()->previewRoomAppearance(QColor("#12a87e"), 73);
        QCOMPARE(view.editor()->roomColor(), QColor("#12a87e"));
        QVERIFY(view.editor()->document() == before);
        QVERIFY(!view.editor()->canUndo());
        QVERIFY(!view.editor()->unsavedChanges());
        bool painted = false;
        for (const auto& tile : view.canvas()->tiles()) {
            const auto t = tile.toMap();
            if (t.value("cellX").toInt() == 0 && t.value("cellY").toInt() == 0) {
                const auto tint = t.value("roomTint").value<QColor>();
                QCOMPARE(tint.name(), QString("#12a87e"));
                QVERIFY(std::abs(tint.alphaF() - 0.73) < 0.01);
                painted = true;
            }
        }
        QVERIFY(painted);
        view.editor()->clearRoomAppearancePreview();
        QCOMPARE(view.editor()->roomColor(), original);
        QVERIFY(view.editor()->document() == before);
        view.editor()->previewRoomAppearance(QColor("#12a87e"), 73);
        view.editor()->setRoomAppearance(QColor("#12a87e"), 73);
        view.editor()->undoEdit();
        QVERIFY(view.editor()->document() == before);
    }
    void touchingRoomTintMatchesAuthoritativeRoomWithReorderedIds() {
        auto document = Scene::demonstration().document();
        document.rooms = {{9, "Upper", {{0, 0}, {2, 0}, {2, 2}}}, {2, "Lower", {{0, 0}, {2, 2}, {0, 2}}}};
        document.rooms[0].color = 0xff0000;
        document.rooms[1].color = 0x0000ff;
        auto source = Scene::from_document(document);
        QVERIFY(source);
        QCOMPARE(source->room_at({0, 0}), 2);
        SpacesScene view(nullptr, false);
        view.configureLive("Touching", true, true);
        view.editor()->setLiveLayout(document);
        for (const auto& item : view.canvas()->tiles()) {
            const auto tile = item.toMap();
            if (tile.value("cellX").toInt() == 0 && tile.value("cellY").toInt() == 0) {
                const auto tint = tile.value("roomTint").value<QColor>();
                QCOMPARE(tint.blue(), 255);
                QCOMPARE(tint.red(), 0);
                return;
            }
        }
        QFAIL("Missing shared cell");
    }
    void sharedRoomBordersHaveOneOwnerAndEqualColorPortions() {
        auto source = Scene::demonstration();
        QVERIFY(source.add_room("Left", {{0, 0}, {4, 0}, {4, 4}, {0, 4}}, 0xff0000));
        QVERIFY(source.add_room("Right", {{4, 0}, {8, 0}, {8, 4}, {4, 4}}, 0x00ff00));
        QVERIFY(source.add_room("Child", {{0, 0}, {4, 0}, {4, 2}, {0, 2}}, 0x0000ff));
        SpacesScene view(nullptr, false);
        view.configureLive("Shared", true, true);
        view.editor()->setLiveLayout(source.document());
        for (int camera = 0; camera < 4; ++camera) {
            view.canvas()->setCameraOrientation(camera);
            std::map<int, int> counts;
            for (const auto& tile : view.canvas()->tiles())
                for (const auto& value : tile.toMap().value("roomEdges").toList()) {
                    const auto edge = value.toMap();
                    if (edge.value("sharedCount").toInt() != 3)
                        continue;
                    ++counts[edge.value("roomId").toInt()];
                    const auto from = edge.value("from").toPointF(), to = edge.value("to").toPointF();
                    const auto length = std::hypot(to.x() - from.x(), to.y() - from.y());
                    QVERIFY(std::abs(length - std::hypot(32.0, 16.0) / 3) < 0.001);
                }
            QCOMPARE(counts.size(), std::size_t(3));
            for (const auto& [id, count] : counts) QCOMPARE(count, 2);
        }
    }
    void roomOnlyEditingRejectsCanvasChangesAndRevokesIndependently() {
        SpacesScene view(nullptr, false);
        auto source = Scene::demonstration();
        const auto id = source.add_room("Hall", {{0, 0}, {4, 0}, {4, 5}, {0, 5}});
        QVERIFY(id);
        view.configureLive("Rooms", false, true);
        view.editor()->setLiveLayout(source.document());
        view.editor()->startRoomEditing();
        QVERIFY(view.editor()->editing());
        QVERIFY(view.editor()->roomEditing());
        const auto before = view.editor()->document();
        view.editor()->setTool(SpaceEditSession::Tool::PaintNeonPink);
        QCOMPARE(view.editor()->tool(), SpaceEditSession::Tool::SelectRoom);
        view.editor()->beginStroke(center({0, 0}));
        view.editor()->endStroke();
        view.editor()->addFloor(-1);
        view.editor()->resizeGround(4, 4);
        view.editor()->previewBounds(-1, 0, 12, 10);
        QVERIFY(!view.editor()->boundsPending());
        QVERIFY(view.editor()->document() == before);
        QVERIFY(!view.editor()->canUndo());
        view.editor()->selectRoom(*id);
        view.editor()->setRoomAppearance(QColor("#139b7e"), 70);
        QCOMPARE(view.editor()->roomFillOpacity(), 70);
        QVERIFY(view.editor()->canUndo());
        view.editor()->undoEdit();
        QCOMPARE(view.editor()->roomFillOpacity(), 20);
        QSignalSpy saved(view.editor(), &SpaceEditSession::saveRequested);
        view.editor()->saveDocument();
        QCOMPARE(saved.size(), 1);
        view.editor()->setLivePermissions(false, true);
        QVERIFY(view.editor()->roomEditing());
        view.editor()->setLivePermissions(true, false);
        QVERIFY(!view.editor()->editing());
        QVERIFY(!view.editor()->roomEditing());
        QVERIFY(view.editor()->document() == before);
        view.editor()->setEditing(true);
        view.editor()->beginRoom();
        QCOMPARE(view.editor()->tool(), SpaceEditSession::Tool::Teleport);
        view.editor()->selectRoom(*id);
        view.editor()->setRoomFillOpacity(85);
        QCOMPARE(view.editor()->roomFillOpacity(), 20);
    }
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("spaces-session-test");
    }
    void init() {
        qputenv("DRISCORD_ENABLE_SPACES", "1");
        QSettings().remove("spaces/autoJoinVoice");
        session_storage::clear();
    }
    void cleanup() {
        QSettings().remove("spaces/autoJoinVoice");
        qunsetenv("DRISCORD_ENABLE_SPACES");
    }

    void palettePreviewsAreFixedScaleAndStableAcrossSceneChanges() {
        SpacesScene view(nullptr, false);
        const auto materials = view.editor()->groundMaterials();
        QCOMPARE(materials.size(), 6);
        QList<QImage> images;
        for (const auto& item : materials) {
            const auto source = item.toMap().value("preview").toString();
            QVERIFY(source.startsWith("image://spaces/"));
            const auto image = space_view::resourceImage(source.toStdString());
            QCOMPARE(image.size(), QSize(136, 112));
            QVERIFY(qAlpha(image.pixel(68, 30)) > 0);
            images.push_back(image);
        }
        QCOMPARE(qAlpha(images[0].pixel(70, 110)), 0);
        QVERIFY(qAlpha(images[3].pixel(70, 110)) > 0); // Tall rock reaches the shared crop, grass does not.
        view.canvas()->setCameraOrientation(2);
        view.editor()->setTool(SpaceEditSession::Tool::PaintGrass);
        QCOMPARE(view.editor()->groundMaterials(), materials);
    }
    void slotInspectorTargetsReplacesClearsAndUndoes() {
        SpacesScene view(nullptr, false);
        view.configureLive("Slots", true, true);
        view.editor()->setLiveLayout(Scene::demonstration().document());
        view.editor()->setEditing(true);
        view.editor()->selectObject(1);
        const auto slotsBefore = view.editor()->selectedObject().value("slots").toList();
        QCOMPARE(slotsBefore.size(), 3);
        QCOMPARE(slotsBefore[0].toMap().value("choices").toList().size(), 2);
        QCOMPARE(slotsBefore[1].toMap().value("choices").toList().size(), 6);
        const auto before = view.editor()->document();
        view.editor()->setDecoration(0, static_cast<int>(Asset::Monitor));
        const auto desktop = view.editor()->selectedObject().value("slots").toList()[0].toMap();
        const int monitor = desktop.value("objectId").toInt();
        QVERIFY(monitor > 0);
        QVERIFY(view.editor()->objectInfo(monitor).value("monitor").toBool());
        QVERIFY(!view.editor()->objectInfo(monitor).value("ground").toBool());
        QVERIFY(std::ranges::any_of(view.editor()->monitors(), [monitor](const QVariant& item) {
            return item.toMap().value("id").toInt() == monitor;
        }));
        const auto fixed = view.editor()->document();
        view.editor()->setMonitorProperties(8, true, monitor);
        QCOMPARE(view.editor()->document(), fixed);
        view.editor()->undoEdit();
        QCOMPARE(view.editor()->document(), before);
        for (auto asset : {Asset::MiniPc, Asset::PcTower, Asset::Headphones, Asset::Succulent}) {
            view.editor()->selectObject(1);
            view.editor()->setDecoration(1, static_cast<int>(asset));
            const auto accessorySlots = view.editor()->selectedObject().value("slots").toList();
            QCOMPARE(accessorySlots.size(), 3);
            const auto accessory = accessorySlots[1].toMap();
            QCOMPARE(accessory.value("asset").toInt(), static_cast<int>(asset));
            QVERIFY(!accessory.value("preview").toString().isEmpty());
            view.editor()->undoEdit();
            QCOMPARE(view.editor()->document(), before);
        }
        view.editor()->selectObject(1);
        view.editor()->setDecoration(1, 2);
        QCOMPARE(view.editor()->document(), before);
        view.editor()->setDecoration(1, 3);
        QVERIFY(view.editor()->selectedObject().value("slots").toList()[1].toMap().value("source").toString().contains(
            "planter"));
        view.editor()->undoEdit();
        QCOMPARE(view.editor()->document(), before);
        view.editor()->selectObject(1);
        view.editor()->setDecoration(1, -1);
        QCOMPARE(view.editor()->selectedObject().value("slots").toList()[1].toMap().value("objectId").toInt(), 0);
        view.editor()->setLivePermissions(false);
        const auto unchanged = view.editor()->document();
        view.editor()->setDecoration(0, -1);
        QCOMPARE(view.editor()->document(), unchanged);
    }
    void roomFillOpacityPersistsDefaultsAndUndo() {
        auto source = Scene::demonstration(false, "workshop");
        const auto roomId = source.add_room("Hall", {{0, 0}, {2, 0}, {2, 2}, {0, 2}}, 0xed4245);
        QVERIFY(roomId);
        auto room = *source.room(*roomId);
        room.voice = true;
        QVERIFY(source.update_room(room));
        SpacesScene view(nullptr, false);
        view.configureLive("Color", true, true);
        view.editor()->setLiveLayout(source.document());
        view.setLiveOccupants({}, {0, 0});
        view.editor()->setEditing(true);
        view.editor()->selectRoom(*roomId);
        const auto fill = [roomId](const SceneDocument& document) {
            return std::ranges::find(document.rooms, *roomId, &Room::id)->fill_opacity;
        };
        QCOMPARE(view.editor()->roomFillOpacity(), 20);
        view.editor()->setRoomFillOpacity(80);
        QCOMPARE(fill(view.editor()->document()), 80);
        QCOMPARE(view.voiceRooms()[0].toMap().value("color").value<QColor>(), QColor(0xed, 0x42, 0x45));
        for (const auto& value : view.canvas()->tiles()) {
            const auto tile = value.toMap();
            if (tile.value("cellX").toInt() == 0 && tile.value("cellY").toInt() == 0)
                QVERIFY(std::abs(tile.value("roomTint").value<QColor>().alphaF() - .8) < .001);
        }
        QVERIFY(view.editor()->unsavedChanges());
        view.editor()->undoEdit();
        QCOMPARE(view.editor()->roomFillOpacity(), 20);
        view.editor()->redoEdit();
        QCOMPARE(view.editor()->roomFillOpacity(), 80);
        view.editor()->setRoomFillOpacity(101);
        QCOMPARE(view.editor()->roomFillOpacity(), 80);
        for (int opacity : {0, 20, 80, 100}) {
            auto document = source.document();
            std::ranges::find(document.rooms, *roomId, &Room::id)->fill_opacity = opacity;
            const auto restored = decode_document(encode_document(document));
            QVERIFY(restored);
            QCOMPARE(fill(*restored), opacity);
            spaces_documents::Scenes scenes{*Scene::from_document(document),
                                            Scene::demonstration(true, "garden"),
                                            Scene::demonstration(false, "quiet")};
            const auto local = spaces_documents::decode(spaces_documents::encode(scenes));
            QVERIFY(local);
            QCOMPARE((*local)[0].room(*roomId)->fill_opacity, opacity);
        }
        auto wire = encode_document(source.document());
        const auto wireRoom = std::ranges::find(wire.rooms, *roomId, &handlers::SpaceRoom::id);
        wireRoom->fill_opacity.reset();
        const auto legacy = decode_document(wire);
        QVERIFY(legacy);
        QCOMPARE(fill(*legacy), 20);
        wireRoom->fill_opacity = 101;
        QVERIFY(!decode_document(wire));
        auto invalid = source.document();
        std::ranges::find(invalid.rooms, *roomId, &Room::id)->fill_opacity = -1;
        QVERIFY(!Scene::from_document(invalid));
        view.editor()->setEditing(false);
        view.editor()->setEditing(true);
        view.editor()->selectRoom(*roomId);
        view.editor()->redrawRoom();
        view.editor()->setRoomFillOpacity(60);
        QVERIFY(view.editor()->unsavedChanges());
        view.editor()->cancelRoom();
        QVERIFY(!view.editor()->unsavedChanges());
        view.editor()->setLivePermissions(false);
        view.editor()->setRoomFillOpacity(0);
        QCOMPARE(fill(view.editor()->document()), 20);
    }
    void dirtyDraftTracksLayoutAndPendingEdits() {
        SpacesScene view(nullptr, false);
        view.configureLive("Draft", true, true);
        view.editor()->setLiveLayout(Scene::demonstration().document());
        view.editor()->setEditing(true);
        QVERIFY(!view.editor()->unsavedChanges());
        view.editor()->setTool(SpaceEditSession::Tool::PaintGrass);
        view.canvas()->setCameraOrientation(1);
        QVERIFY(!view.editor()->unsavedChanges());
        view.canvas()->setCameraOrientation(0);
        view.editor()->setTool(SpaceEditSession::Tool::RaiseGround);
        view.editor()->click(center({0, 0}));
        QVERIFY(view.editor()->unsavedChanges());
        view.editor()->undoEdit();
        QVERIFY(!view.editor()->unsavedChanges());
        view.editor()->redoEdit();
        QVERIFY(view.editor()->unsavedChanges());
        view.editor()->setEditing(false);
        QVERIFY(!view.editor()->unsavedChanges());
        view.editor()->setEditing(true);
        QVERIFY(!view.editor()->unsavedChanges());
        view.editor()->previewBounds(-1, 0, 12, 10);
        QVERIFY(view.editor()->unsavedChanges());
        view.editor()->cancelBounds();
        QVERIFY(!view.editor()->unsavedChanges());
        view.editor()->beginRoom();
        view.editor()->click(center({0, 0}));
        QVERIFY(view.editor()->unsavedChanges());
        view.editor()->cancelRoom();
        auto roomScene = Scene::demonstration();
        const auto room = roomScene.add_room("Hall", {{0, 0}, {2, 0}, {2, 2}, {0, 2}});
        QVERIFY(room);
        view.editor()->setLiveLayout(roomScene.document());
        view.editor()->setEditing(true);
        view.editor()->selectRoom(*room);
        QVERIFY(!view.editor()->unsavedChanges());
        view.editor()->setRoomName("Renamed");
        QVERIFY(view.editor()->unsavedChanges());
        view.editor()->setRoomName("Hall");
        QVERIFY(!view.editor()->unsavedChanges());
        view.editor()->setRoomVoice(true);
        QVERIFY(view.editor()->unsavedChanges());
        view.editor()->setRoomVoice(false);
        view.editor()->setRoomSubrooms(1);
        QVERIFY(view.editor()->unsavedChanges());
    }
    void floorSpacingUsesResizedNeighborFootprints() {
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(1));
        QVERIFY(source.resize_floor_bounds(1, {{-5, -4}, 12, 10}));
        SpacesScene view(nullptr, false);
        view.configureLive("Spacing", true, true);
        view.editor()->setLiveLayout(source.document());
        view.canvas()->setViewedFloor(1);
        view.editor()->setEditing(true);
        for (int camera = 0; camera < 4; ++camera) {
            view.canvas()->setCameraOrientation(camera);
            const auto large = view.canvas()->floorOffset(1);
            view.editor()->previewBounds(0, 0, 2, 2);
            QVERIFY(view.editor()->boundsValid());
            view.editor()->applyBounds();
            QVERIFY(view.canvas()->floorOffset(1) < large);
            double upperBottom = -1e9, lowerTop = 1e9;
            for (const auto& value : view.canvas()->tiles()) {
                const auto tile = value.toMap();
                if (tile.value("floor").toInt() == 1)
                    upperBottom =
                        std::max(upperBottom, tile.value("y").toDouble() + 32 + tile.value("thickness").toDouble());
                else if (tile.value("floor").toInt() == 0)
                    lowerTop = std::min(lowerTop, tile.value("y").toDouble() - 96);
            }
            QVERIFY(upperBottom + 31 < lowerTop);
            view.editor()->undoEdit();
            QCOMPARE(view.canvas()->floorOffset(1), large);
        }
        const auto pair = view.canvas()->floorOffset(1);
        view.editor()->addFloor(-1);
        QCOMPARE(view.canvas()->floorOffset(1), pair);
    }
    void resizeRechecksOccupantsAtApplyTime() {
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(1));
        QVERIFY(source.resize_floor_bounds(1, {{-1, -1}, 4, 4}));
        SpacesScene view(nullptr, false);
        view.configureLive("Bounds", true, true);
        view.editor()->setLiveLayout(source.document());
        view.canvas()->setViewedFloor(1);
        view.editor()->setEditing(true);
        const auto before = view.editor()->document();
        view.editor()->previewBounds(0, 0, 1, 1);
        QVERIFY(view.editor()->boundsValid());
        const QVariantMap occupant{{"userId", 8}, {"cellX", -1}, {"cellY", -1}, {"floor", 1}, {"voice", 0}};
        view.setLiveOccupants({occupant}, before.avatar);
        view.editor()->applyBounds();
        QVERIFY(!view.editor()->boundsValid());
        QVERIFY(view.editor()->document() == before);
        QVERIFY(view.editor()->boundsPending());
    }

    void independentFloorsResizeAndRenderWithTheirOwnBounds() {
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(-1));
        QVERIFY(source.resize_floor_bounds(-1, {{-3, 2}, 3, 2}));
        SpacesScene view(nullptr, false);
        view.configureLive("Independent", true, true);
        view.editor()->setLiveLayout(source.document());
        QSignalSpy moves(&view, &SpacesScene::moveRequested);
        view.canvas()->setViewedFloor(-1);
        QCOMPARE(view.editor()->mapLeft(), -3);
        QCOMPARE(view.editor()->mapTop(), 2);
        QCOMPARE(view.editor()->mapRight(), 0);
        QCOMPARE(view.editor()->mapBottom(), 4);
        for (int angle = 0; angle < 4; ++angle) {
            view.canvas()->setCameraOrientation(angle);
            int count = 0;
            for (const auto& value : view.canvas()->tiles()) {
                const auto tile = value.toMap();
                if (tile.value("floor").toInt() != -1)
                    continue;
                ++count;
                view.editor()->click(QPointF(tile.value("x").toDouble() + 32, tile.value("y").toDouble() + 16));
                QVERIFY(!moves.empty());
                QCOMPARE(moves.last()[2].toInt(), -1);
            }
            QCOMPARE(count, 6);
        }
        view.editor()->setEditing(true);
        view.editor()->previewBounds(-4, 1, 1, 5);
        QVERIFY(view.editor()->boundsValid());
        view.editor()->applyBounds();
        QCOMPARE(view.editor()->document().width, 12);
        QCOMPARE(view.editor()->document().floors[0].bounds->width, 5);
        spaces_documents::Scenes scenes{*Scene::from_document(view.editor()->document()),
                                        Scene::demonstration(true, "garden"),
                                        Scene::demonstration(false, "quiet")};
        // The first local slot must retain its canonical identifier.
        auto local = scenes[0].document();
        local.id = "workshop";
        scenes[0] = *Scene::from_document(local);
        const auto restored = spaces_documents::decode(spaces_documents::encode(scenes));
        QVERIFY(restored);
        QCOMPARE((*restored)[0].origin(-1), (Cell{-4, 1}));
        QCOMPARE((*restored)[0].width(-1), 5);
    }
    void movementPreferencePersistsOutsideLayout() {
        QSettings().remove("spaces/movementMode");
        SpacesScene first(nullptr, false);
        first.restoreMovementPreference();
        QCOMPARE(first.movementMode(), 1);
        first.setMovementMode(2);
        SpacesScene second(nullptr, false);
        second.restoreMovementPreference();
        QCOMPARE(second.movementMode(), 2);
        second.editor()->setLiveLayout(Scene::demonstration().document());
        QCOMPARE(second.movementMode(), 2);
        QSettings().remove("spaces/movementMode");
    }
    void editorStrokesUndoAndResetOnAuthoritativeReplacement() {
        SpacesScene adapter(nullptr, false);
        adapter.configureLive("Edit", true, true);
        adapter.editor()->setLiveLayout(Scene::demonstration().document());
        adapter.editor()->setEditing(true);
        adapter.editor()->setTool(SpaceEditSession::Tool::RaiseGround);
        adapter.editor()->beginStroke(center({0, 0}));
        adapter.editor()->continueStroke(center({0, 3}));
        adapter.editor()->endStroke();
        QVERIFY(adapter.editor()->canUndo());
        QCOMPARE(adapter.editor()->document().tiles[0].elevation, 1);
        QCOMPARE(adapter.editor()->document().tiles[12].elevation, 1);
        adapter.editor()->undoEdit();
        QVERIFY(!adapter.editor()->canUndo());
        QVERIFY(adapter.editor()->canRedo());
        QCOMPARE(adapter.editor()->document().tiles[0].elevation, 0);
        adapter.editor()->redoEdit();
        QCOMPARE(adapter.editor()->document().tiles[0].elevation, 1);
        adapter.editor()->setLiveLayout(Scene::demonstration().document());
        QVERIFY(!adapter.editor()->canUndo());
        QVERIFY(!adapter.editor()->canRedo());
        QVERIFY(!adapter.editor()->editing());
    }
    void liveSaveKeepsBrushAndSeparatesRemoteHistory() {
        SpacesScene view(nullptr, false);
        const auto initial = Scene::demonstration().document();
        view.configureLive("Studio", true, true);
        auto* editor = view.editor();
        editor->setLiveLayout(initial);
        editor->setEditing(true);
        editor->setTool(SpaceEditSession::Tool::PaintNeonPink);
        editor->click(center({0, 0}));
        const auto sent = editor->document();
        editor->setLiveStatus("Saving", false, true);
        QSignalSpy saves(editor, &SpaceEditSession::saveRequested);
        editor->saveDocument();
        QCOMPARE(saves.size(), 0);
        editor->beginStroke(center({1, 0}));
        int room = 0;
        QCOMPARE(editor->reconcile(sent, sent, room), DraftState::Stroking);
        editor->setLiveStatus({}, false);
        editor->continueStroke(center({3, 0}));
        editor->endStroke();
        QCOMPARE(editor->document().tiles[3].terrain, Terrain::NeonPink);
        auto remote = sent;
        remote.tiles[4].terrain = Terrain::Stone;
        QCOMPARE(editor->reconcile(sent, remote, room), DraftState::Dirty);
        QVERIFY(editor->editing());
        editor->undoEdit();
        QVERIFY(editor->document() == remote);
    }

    void localEditorCannotPaintWhileSavingAndPermissionRevocationResetsHistory() {
        SpacesScene local(nullptr, false);
        local.editor()->setTool(SpaceEditSession::Tool::PaintNeonPink);
        const auto before = local.editor()->document();
        local.editor()->setLiveStatus("Saving", true);
        local.editor()->beginStroke(center({0, 0}));
        local.editor()->continueStroke(center({0, 3}));
        local.editor()->endStroke();
        QVERIFY(local.editor()->document() == before);
        QVERIFY(!local.editor()->canUndo());
        SpacesScene live(nullptr, false);
        live.configureLive("Edit", true, true);
        live.editor()->setLiveLayout(before);
        live.editor()->setEditing(true);
        live.editor()->setTool(SpaceEditSession::Tool::PaintNeonPink);
        live.editor()->click(center({0, 0}));
        QVERIFY(live.editor()->canUndo());
        live.editor()->setLivePermissions(false);
        QVERIFY(!live.editor()->editing());
        QVERIFY(!live.editor()->canUndo());
        QVERIFY(live.editor()->document() == before);
    }
    void cameraRotationPreservesWorldCellsAndDrafts() {
        using namespace driscord::spaces;
        SpacesScene view(nullptr, false);
        auto document = Scene::demonstration().document();
        document.origin = {-3, -2};
        document.objects.clear();
        document.rooms.clear();
        document.avatar = {-2, -1};
        document.spawn = document.avatar;
        document.floors.push_back({-1, document.tiles});
        document.tiles[3 * document.width + 4].elevation = 2;
        view.configureLive("Rotated", true, true);
        view.editor()->setLiveLayout(document);
        QSignalSpy moved(&view, &SpacesScene::moveRequested), saved(view.editor(), &SpaceEditSession::saveRequested);
        const Cell target{0, 1, -1};
        view.canvas()->setViewedFloor(-1);
        view.setLiveOccupants(
            {QVariantMap{{"userId", 7}, {"cellX", target.x}, {"cellY", target.y}, {"floor", target.floor}}},
            document.avatar);
        for (int turn = 0; turn < 4; ++turn) {
            view.canvas()->setCameraOrientation(turn);
            QCOMPARE(moved.count(), 0);
            QCOMPARE(saved.count(), 0);
            const auto camera = static_cast<Facing>(turn);
            const auto expected = project({target.x * kSubcells + 8, target.y * kSubcells + 8, 0}, camera);
            const auto occupant = view.avatars()->occupants().front().toMap();
            QCOMPARE(occupant.value("x").toDouble(), expected.x);
            QCOMPARE(occupant.value("y").toDouble(), expected.y);
            QCOMPARE(view.canvas()->memberAt({expected.x, expected.y - 32}), 7);
            view.editor()->click({expected.x, expected.y});
            QCOMPARE(moved.count(), 1);
            const auto args = moved.takeFirst();
            QCOMPARE(args[0].toInt(), target.x);
            QCOMPARE(args[1].toInt(), target.y);
            QCOMPARE(args[2].toInt(), target.floor);
            const auto vertex = view.canvas()->projectVertex({-2, 1});
            QCOMPARE(view.canvas()->gridVertex(vertex), QPointF(-2, 1));
            for (const auto& item : view.canvas()->tiles()) {
                const auto tile = item.toMap();
                const auto at =
                    view.canvas()->origin() + QPointF(tile.value("x").toDouble(), tile.value("y").toDouble());
                if (tile.value("floor").toInt() != -1)
                    continue;
                QVERIFY(at.x() >= 0 && at.x() + 64 <= view.canvas()->extent().width());
                QVERIFY(at.y() >= 0 && at.y() + 32 <= view.canvas()->extent().height());
            }
        }
        view.editor()->setEditing(true);
        view.editor()->beginRoom();
        for (const QPointF vertex : {QPointF(-2, -1), QPointF(0, -1), QPointF(0, 1), QPointF(-2, 1)})
            view.editor()->click(view.canvas()->projectVertex(vertex));
        const auto draft = view.editor()->roomDraftGrid();
        view.canvas()->setCameraOrientation(1);
        QCOMPARE(view.editor()->roomDraftGrid().value("tiles").toList().size(), draft.value("tiles").toList().size());
        view.editor()->finishRoom("Basement");
        const auto result = view.editor()->document();
        QCOMPARE(result.rooms.size(), std::size_t(2));
        const auto basement = std::ranges::find(result.rooms, std::string("Basement"), &Room::name);
        QVERIFY(basement != result.rooms.end());
        QCOMPARE(basement->floor, -1);
        QCOMPARE(basement->polygon.front(), (Cell{-2, -1}));
        QCOMPARE(saved.count(), 0);
        QCOMPARE(result.avatar, document.avatar);
    }

    void cameraRotatesSpritePickingAndRaisedGround() {
        SpacesScene view(nullptr, false);
        auto document = Scene::demonstration().document();
        document.objects = {{1, Asset::Chair, GroundPlacement{{4, 3}, Facing::NorthEast}}};
        document.rooms.clear();
        document.avatar = document.spawn = {0, 0};
        document.tiles.assign(document.width * document.height, Tile{});
        document.tiles[7 * document.width + 8].elevation = 4;
        document.tiles[7 * document.width + 8].terrain = Terrain::NaturalStone;
        view.configureLive("Picking", true, true);
        view.editor()->setLiveLayout(document);
        view.editor()->setEditing(true);
        for (int turn = 0; turn < 4; ++turn) {
            view.canvas()->setCameraOrientation(turn);
            view.editor()->setTool(SpaceEditSession::Tool::SelectObject);
            const auto draw = view.canvas()->objects().front().toMap();
            QCOMPARE(draw.value("source").toString(), QStringLiteral("qrc:/spaces/chair-%1.png").arg(turn));
            const QImage image(draw.value("source").toString().mid(3));
            QVERIFY(!image.isNull());
            QPoint pixel(-1, -1);
            for (int y = 0; y < image.height() && pixel.x() < 0; ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (qAlpha(image.pixel(x, y)) == 255) {
                        pixel = {x, y};
                        break;
                    }
            QVERIFY(pixel.x() >= 0);
            view.editor()->click(
                {draw.value("x").toDouble() + pixel.x() + .5, draw.value("y").toDouble() + pixel.y() + .5});
            QCOMPARE(view.editor()->selectedObject().value("id").toInt(), 1);
            view.editor()->setTool(SpaceEditSession::Tool::PaintStone);
            const auto center =
                project({8 * kSubcells + 8, 7 * kSubcells + 8, 4 * kHeightStep}, static_cast<Facing>(turn));
            view.editor()->click({center.x, center.y});
            QCOMPARE(view.editor()->document().tiles[7 * document.width + 8].terrain, Terrain::Stone);
            QCOMPARE(view.editor()->document().tiles[7 * document.width + 7].terrain, Terrain::Grass);
            view.editor()->setLiveLayout(document);
            view.editor()->setEditing(true);
        }
    }

    void sidebarRosterArrivesBeforeJoiningAndSurvivesTextSelection() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false));
        QVERIFY(!h.session->spaceScene()->live());
        handlers::SpaceRoster roster{
            .channel_id = {12},
            .layout_revision = 1,
            .occupancy_revision = 2,
            .rooms = {{.room_id = 1, .floor = 0, .name = "Hall", .count = 2, .preview_user_ids = {{7}, {8}}}},
            .other_count = 1};
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceRosterFrame{.server_id = {1}, .spaces = {roster}}});
        QTRY_VERIFY(h.session->spaceRosters().contains("12"));
        auto summary = h.session->spaceRosters().value("12").toMap();
        QCOMPARE(summary.value("rooms").toList().size(), 1);
        QCOMPARE(summary.value("otherCount").toInt(), 1);
        QCOMPARE(summary.value("serverId").toInt(), 1);
        QCOMPARE(summary.value("channelId").toInt(), 12);
        QCOMPARE(summary.value("count").toInt(), 3);
        QCOMPARE(summary.value("previews").toList().size(), 2);
        QVERIFY(!requested(h, "/servers/1/channels/12/space/enter"));
        h.directory()->selectChannel(13);
        QVERIFY(h.session->spaceRosters().contains("12"));
        QVERIFY(!h.session->spaceScene()->live());
        h.session->joinSpaceRoom(1, 12, 1, 0);
        QTRY_VERIFY(requested(h, "/servers/1/channels/12/space/enter"));
        const auto requests = h.http.requests();
        auto request = std::ranges::find_if(requests, [](const auto& r) { return r.path.endsWith("/space/enter"); });
        QVERIFY(request != requests.end());
        const auto target = QJsonDocument::fromJson(request->body).object().value("target").toObject();
        QCOMPARE(target.value("room_id").toInt(), 1);
        QCOMPARE(target.value("floor").toInt(), 0);
        h.gateway.closed();
        QTRY_VERIFY(h.session->spaceRosters().isEmpty());
    }

    void disabledSpacesRejectInteractions() {
        qunsetenv("DRISCORD_ENABLE_SPACES");
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false));
        QVERIFY(!h.directory()->spacesEnabled());
        QVERIFY(h.directory()->spaceChannels().isEmpty());
        QVERIFY(!h.directory()->canEditSelectedSpace());
        QVERIFY(!h.directory()->canManageChannel(12));
        QVERIFY(!h.directory()->canConnectChannel(12));
        QVERIFY(!h.directory()->canDeleteChannel(12));
        QVERIFY(!h.directory()->canEditChannelOverwrites(12));
        QVERIFY(h.directory()->channelMedia(12).isEmpty());
        for (const auto& option : h.directory()->permissionOptions()) {
            QVERIFY(option.toMap().value("id").toString() != QStringLiteral("edit_spaces"));
            QVERIFY(option.toMap().value("id").toString() != QStringLiteral("manage_space_rooms"));
        }
        QVERIFY(h.directory()->selectedChannelId() != 12);
        h.session->joinSpace(1, 12);
        h.session->setSpaceVoice(1);
        h.directory()->createChannel("Hidden", "space");
        h.directory()->renameChannel(12, "Hidden");
        h.directory()->deleteChannel(12);
        h.directory()->loadChannelOverwrites(12);
        emit h.session->spaceScene()->editor()->reloadRequested();
        emit h.session->spaceScene()->moveRequested(1, 1, 0, 0);
        emit h.session->spaceScene()->editor()->saveRequested();
        QCoreApplication::processEvents();
        QVERIFY(h.session->content() != Session::Content::SpaceChannel);
        QVERIFY(h.session->spaceScene()->members().isEmpty());
        for (const auto& request : h.http.requests()) {
            QVERIFY(!request.path.contains("/space"));
            QVERIFY(!(request.path == "/servers/1/channels" && request.method == "POST"));
            QVERIFY(!(request.path == "/servers/1/channels/12" && request.method != "GET"));
            QVERIFY(!request.path.contains("/12/overwrites"));
        }
    }

    void localDocumentsVersionPropertiesAndLegacyDefaults() {
        spaces_documents::Scenes scenes{Scene::demonstration(false, "workshop"),
                                        Scene::demonstration(true, "garden"),
                                        Scene::demonstration(false, "quiet")};
        const auto plant = scenes[0].place(Asset::Planter, {0, 0});
        QVERIFY(plant);
        QVERIFY(scenes[0].set_properties(*plant, false, true));
        const auto encoded = spaces_documents::encode(scenes);
        auto root = QJsonDocument::fromJson(encoded).object();
        QCOMPARE(root.value("version").toInt(), 8);
        auto restored = spaces_documents::decode(encoded);
        QVERIFY(restored);
        QVERIFY(!(*restored)[0].object(*plant)->blocks_avatars);
        QVERIFY((*restored)[0].object(*plant)->mirrored);
        auto spaces = root.value("spaces").toArray();
        auto first = spaces[0].toObject();
        auto objects = first.value("objects").toArray();
        auto object = objects[0].toObject();
        object["blocks_avatars"] = "false";
        objects[0] = object;
        first["objects"] = objects;
        spaces[0] = first;
        root["spaces"] = spaces;
        QVERIFY(!spaces_documents::decode(QJsonDocument(root).toJson()));
        root = QJsonDocument::fromJson(encoded).object();
        root["version"] = 2;
        restored = spaces_documents::decode(QJsonDocument(root).toJson());
        QVERIFY(restored);
        QVERIFY((*restored)[0].object(*plant)->blocks_avatars);
        QVERIFY(!(*restored)[0].object(*plant)->mirrored);
    }
    void mirroredArtworkAndPickingUseTheSamePixels() {
        const QImage image(QStringLiteral(":/spaces/planter-0.png"));
        QVERIFY(!image.isNull());
        QPoint sample(-1, -1);
        for (int y = 0; y < image.height() && sample.x() < 0; ++y)
            for (int x = 0; x < image.width(); ++x)
                if (qAlpha(image.pixel(x, y)) && !qAlpha(image.pixel(image.width() - 1 - x, y))) {
                    sample = {x, y};
                    break;
                }
        QVERIFY(sample.x() >= 0);
        auto document = Scene::demonstration().document();
        document.objects = {{1, Asset::Planter, GroundPlacement{{0, 0}, Facing::SouthWest}}};
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Studio"), true, true);
        adapter.editor()->setLiveLayout(document);
        adapter.editor()->setEditing(true);
        adapter.editor()->setTool(SpaceEditSession::Tool::SelectObject);
        const auto draw = adapter.canvas()->objects().front().toMap();
        QCOMPARE(draw.value("source").toString(), QStringLiteral("qrc:/spaces/planter-0.png"));
        const QPointF topLeft(draw.value("x").toDouble(), draw.value("y").toDouble());
        adapter.editor()->click(topLeft + sample + QPointF(0.5, 0.5));
        QCOMPARE(adapter.editor()->selectedObject().value("id").toInt(), 1);
        adapter.editor()->setObjectMirrored(true);
        QVERIFY(adapter.canvas()->objects().front().toMap().value("mirrored").toBool());
        adapter.editor()->click(topLeft + sample + QPointF(0.5, 0.5));
        QVERIFY(adapter.editor()->selectedObject().isEmpty());
        adapter.editor()->click(topLeft + QPointF(image.width() - 1 - sample.x(), sample.y()) + QPointF(0.5, 0.5));
        QCOMPARE(adapter.editor()->selectedObject().value("id").toInt(), 1);
        adapter.editor()->setObjectBlocking(false);
        QVERIFY(!adapter.editor()->document().objects.front().blocks_avatars);
    }

    void selectionAndServerSwitchingDoNotEnterSpaces() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false, false));
        QVERIFY(!h.session->spaceScene()->live());
        QCOMPARE(h.session->content(), Session::Content::ServerHome);
        QVERIFY(!requested(h, "/servers/1/channels/12/space"));
        QVERIFY(!requested(h, "/servers/1/channels/12/space/enter"));
        QVERIFY(h.openServer(2, 1));
        QVERIFY(h.openServer(1, 2));
        QTest::qWait(100);
        QVERIFY(!h.session->spaceScene()->live());
        QVERIFY(!requested(h, "/servers/1/channels/12/space/enter"));
        h.session->joinSpace(1, 12);
        QTRY_VERIFY(!h.session->spaceScene()->members().isEmpty());
        QCOMPARE(h.session->content(), Session::Content::SpaceChannel);
        QCOMPARE(h.session->spaceScene()->serverId(), 1);
        QCOMPARE(h.session->spaceScene()->channelId(), 12);
    }

    void failedSaveKeepsDraftAndError_data() {
        QTest::addColumn<int>("status");
        QTest::newRow("conflict") << 409;
        QTest::newRow("validation") << 422;
    }
    void broadcastsFollowOnlyTheCurrentRoomCallAndIgnoreMute() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QTRY_VERIFY(h.session->call());
        const auto id = h.session->call()->id();
        h.calls.simulateSelf(id, "u:42", handlers::VoiceMode::Muted, driscord::call::Stream::Live);
        h.calls.simulatePeer(id, "u:7", {}, 7, handlers::VoiceMode::Deafened, driscord::call::Stream::Live);
        h.calls.simulatePeer(id, "u:8", {}, 8, handlers::VoiceMode::Active, driscord::call::Stream::Live);
        auto* scene = h.session->spaceScene();
        QTRY_VERIFY(scene->selfStreaming());
        QCOMPARE(scene->selfUserId(), 42);
        QTRY_VERIFY(scene->avatars()->occupants().front().toMap().value("streaming").toBool());
        QVERIFY(!scene->avatars()->occupants().back().toMap().value("streaming").toBool());
        h.calls.simulatePeer(id, "u:7");
        QTRY_VERIFY(!scene->avatars()->occupants().front().toMap().value("streaming").toBool());
        h.calls.simulateEnded(id, driscord::call::EndReason::Disconnected);
        QTRY_VERIFY(!scene->selfStreaming());
    }
    void speakingFollowsTheCurrentRoomCall() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QTRY_VERIFY(h.session->call());
        const auto call = h.session->call()->id();
        h.calls.simulateSelf(call);
        h.calls.simulatePeer(call, "u:7");
        h.calls.simulatePeer(call, "u:8");
        h.calls.simulateSpeaking(call, {"u:42", "u:7", "u:8"});
        auto* scene = h.session->spaceScene();
        QTRY_VERIFY(scene->selfSpeaking());
        // A participant from another room must never light up from this call.
        for (const auto& value : scene->avatars()->occupants())
            QVERIFY(!scene->speakingUsers().value(value.toMap().value("userId").toString()).toBool());
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{12},
            .occupancy_revision = 2,
            .occupants = {{.user_id = handlers::UserId{42}, .cell = {0, 1}, .room_id = 1},
                          {.user_id = handlers::UserId{7}, .cell = {1, 4}, .room_id = 1}}}});
        QTRY_VERIFY(scene->speakingUsers().value("7").toBool());
        const auto members = scene->members();
        const auto occupants = scene->avatars()->occupants();
        const auto rooms = scene->voiceRooms();
        QSignalSpy presence(scene, &SpacesScene::presenceChanged);
        QSignalSpy render(scene->canvas(), &SpaceCanvas::renderChanged);
        QSignalSpy rosters(h.session.get(), &Session::spaceRostersChanged);
        QSignalSpy speaking(scene, &SpacesScene::speakingChanged);
        h.calls.simulateSpeaking(call, {});
        QTRY_VERIFY(!scene->selfSpeaking());
        QTRY_VERIFY(!scene->speakingUsers().value("7").toBool());
        h.calls.simulateSpeaking(call, {"u:42", "u:7"});
        QTRY_VERIFY(scene->selfSpeaking());
        QTRY_VERIFY(scene->speakingUsers().value("7").toBool());
        QVERIFY(!speaking.isEmpty());
        QCOMPARE(scene->members(), members);
        QCOMPARE(scene->avatars()->occupants(), occupants);
        QCOMPARE(scene->voiceRooms(), rooms);
        QCOMPARE(presence.size(), 0);
        QCOMPARE(render.size(), 0);
        QCOMPARE(rosters.size(), 0);
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{12},
            .occupancy_revision = 3,
            .occupants = {{.user_id = handlers::UserId{42}, .cell = {0, 1}, .room_id = 1},
                          {.user_id = handlers::UserId{7}, .cell = {1, 4}, .room_id = 1}}}});
        QTest::qWait(20);
        QCOMPARE(scene->members(), members);
        QCOMPARE(scene->avatars()->occupants(), occupants);
        QCOMPARE(scene->voiceRooms(), rooms);
        QCOMPARE(presence.size(), 0);
        QCOMPARE(render.size(), 0);
        h.calls.simulateEnded(call, driscord::call::EndReason::Disconnected);
        QTRY_VERIFY(!scene->selfSpeaking());
    }
    void changingSpaceClearsSpeakingWithoutRetainingThePreviousSpeakers() {
        SpacesScene scene(nullptr, false);
        const QVariantList members{QVariantMap{{"userId", 42}, {"isYou", true}, {"speaking", true}},
                                   QVariantMap{{"userId", 7}, {"speaking", true}}};
        scene.configureLive(QStringLiteral("First"), false, false);
        scene.setLiveMembers(members, 0);
        QVERIFY(scene.selfSpeaking());
        QVERIFY(scene.speakingUsers().value("7").toBool());
        scene.configureLive(QStringLiteral("Second"), false, false);
        QVERIFY(scene.speakingUsers().isEmpty());
        QVERIFY(!scene.selfSpeaking());
        scene.setLiveMembers(members, 0);
        QVERIFY(scene.selfSpeaking());
        scene.clearLive();
        QVERIFY(scene.speakingUsers().isEmpty());
        QVERIFY(!scene.selfSpeaking());
    }
    void roomButtonRequestsFreeGroundWithoutMovingOptimistically() {
        auto model = Scene::demonstration();
        const auto roomId = model.add_room("Small room", {{0, 0}, {2, 0}, {2, 2}, {0, 2}});
        QVERIFY(roomId);
        auto room = *model.room(*roomId);
        room.voice = true;
        room.voice_channel_id = 1200 + room.id;
        QVERIFY(model.update_room(room));
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Studio"), true, true);
        adapter.editor()->setLiveLayout(model.document());
        QVariantList members;
        for (const auto cell : {Cell{0, 0}, Cell{1, 0}, Cell{0, 1}})
            members.push_back(QVariantMap{{"isYou", false}, {"cellX", cell.x}, {"cellY", cell.y}});
        adapter.setLiveMembers(members, 0);
        QSignalSpy moves(&adapter, &SpacesScene::moveRequested);
        adapter.moveToRoom(*roomId);
        QCOMPARE(moves.size(), 1);
        QCOMPARE(moves.front()[0].toInt(), 1);
        QCOMPARE(moves.front()[1].toInt(), 1);
        QCOMPARE(moves.front()[3].toInt(), 0);
        adapter.moveToRoom(*roomId, true);
        QCOMPARE(moves.size(), 2);
        QCOMPARE(moves.back().mid(0, 3), moves.front().mid(0, 3));
        QCOMPARE(moves.back()[3].toInt(), *roomId);
        QCOMPARE(adapter.editor()->document().avatar, model.avatar());
        members.push_back(QVariantMap{{"isYou", false}, {"cellX", 1}, {"cellY", 1}});
        adapter.setLiveMembers(members, 0);
        adapter.moveToRoom(*roomId, true);
        QCOMPARE(moves.size(), 2);
        QVERIFY(adapter.editor()->status().contains(QStringLiteral("No free ground")));
        adapter.editor()->setEditing(true);
        adapter.setLiveMembers({}, 0);
        adapter.moveToRoom(*roomId);
        QCOMPARE(moves.size(), 2);
    }
    void concurrentInvalidationDoesNotDiscardAFailedSave_data() {
        QTest::addColumn<bool>("rooms");
        QTest::newRow("terrain-editor") << false;
        QTest::newRow("rooms-editor") << true;
    }
    void concurrentInvalidationDoesNotDiscardAFailedSave() {
        QFETCH(bool, rooms);
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        const auto authority = scene->editor()->document();
        if (rooms) {
            scene->editor()->startRoomEditing();
            QVERIFY(scene->editor()->roomEditing());
            const auto room = std::ranges::find_if(authority.rooms, [](const auto& value) { return !value.global; });
            QVERIFY(room != authority.rooms.end());
            scene->editor()->selectRoom(room->id);
            QVERIFY(
                scene->editor()->updateRoom(QStringLiteral("Kept room draft"), false, scene->editor()->roomSubrooms()));
        } else {
            scene->editor()->setEditing(true);
            scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
            scene->editor()->click(center({0, 0}));
        }
        QVERIFY(scene->editor()->editing());
        QVERIFY(scene->editor()->canUndo());
        const auto draft = scene->editor()->document();
        auto remote = authority;
        if (rooms)
            std::ranges::find(remote.rooms, scene->editor()->selectedRoom(), &Room::id)->name = "Concurrent rename";
        else
            remote.tiles[0].terrain = Terrain::Stone;
        int writes = 0, manifests = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "GET" && request.path.endsWith("/space/manifest")) {
                ++manifests;
                return {
                    .body = test_support::spaceManifest(
                        test_support::SpaceLayout{.revision = 2, .document = encode_document(remote)}),
                    .delayMs = manifests == 2 ? 200 : 0,
                };
            }
            if (request.method == "POST" && request.path.endsWith("/space/commands")) {
                ++writes;
                return {.status = 409, .delayMs = 150};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            if (request.path.endsWith("/space/occupancy") || request.path.endsWith("/space/enter"))
                return {.body = R"({"occupancy_revision":2,"occupants":[{"user_id":42,"cell":[0,1],"room_id":1}]})"};
            return h.respond(request);
        });
        if (rooms)
            scene->editor()->saveRoom();
        else
            scene->editor()->saveDocument();
        QTRY_COMPARE(writes, 1);
        QVERIFY(scene->editor()->saving());
        QCOMPARE(scene->editor()->busy(), rooms);
        h.gateway.frame(
            handlers::ServerFrame{handlers::SpaceUpdatedFrame{.server_id = {1}, .channel_id = {12}, .revision = 2}});
        QTRY_VERIFY(!scene->editor()->saving() && !scene->editor()->busy());
        QTRY_COMPARE(manifests, 1);
        QTRY_VERIFY(!scene->editor()->fetchingResources());
        QVERIFY(scene->editor()->status().contains(QStringLiteral("draft is kept")));
        QVERIFY(scene->editor()->editing());
        QCOMPARE(scene->editor()->roomEditing(), rooms);
        QVERIFY(scene->editor()->canUndo());
        QVERIFY(scene->editor()->document() == draft);
        scene->editor()->discardEdits();
        QTRY_COMPARE(manifests, 2);
        QVERIFY(scene->editor()->busy());
        QVERIFY(scene->editor()->fetchingResources());
        QTRY_VERIFY(!scene->editor()->fetchingResources());
        QCOMPARE(scene->editor()->document().rooms, remote.rooms);
        QVERIFY(!scene->editor()->editing());
        QVERIFY(!scene->editor()->canUndo());
        QCOMPARE(scene->editor()->document().tiles[0].terrain, remote.tiles[0].terrain);
    }
    void failedSaveKeepsDraftAndError() {
        QFETCH(int, status);
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        const auto authority = scene->editor()->document();
        scene->editor()->setEditing(true);
        QVERIFY(scene->editor()->editing());
        scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
        scene->editor()->click(center({0, 0}));
        QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
        bool reject = true;
        int writes = 0;
        std::int64_t savedRevision = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "GET" && request.path.endsWith("/space/manifest"))
                return {
                    .body = test_support::spaceManifest(
                        test_support::SpaceLayout{.revision = reject ? 1 : 2, .document = encode_document(authority)})};
            if (request.method == "POST" && request.path.endsWith("/space/commands")) {
                ++writes;
                const auto batch = driscord::api::parse<handlers::SpaceEditRequest>(request.body.toStdString());
                if (!batch)
                    return {.status = 422};
                if (reject)
                    return {.status = status};
                savedRevision = batch->revision;
                return {};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            if (request.path.endsWith("/space/occupancy") || request.path.endsWith("/space/enter"))
                return {.body = R"({"occupancy_revision":2,"occupants":[{"user_id":42,"cell":[0,1],"room_id":1}]})"};
            return h.respond(request);
        });
        scene->editor()->saveDocument();
        QTRY_VERIFY(!scene->editor()->busy());
        QTRY_VERIFY(scene->editor()->status().contains(status == 409 ? QStringLiteral("changed while")
                                                                     : QStringLiteral("Could not save")));
        const auto error = scene->editor()->status();
        QVERIFY(scene->editor()->editing());
        QVERIFY(scene->editor()->canEdit());
        QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{12},
            .occupancy_revision = 2,
            .occupants = {{.user_id = handlers::UserId{42}, .cell = {0, 1}, .room_id = 1}}}});
        QCoreApplication::processEvents();
        QCOMPARE(scene->editor()->status(), error);
        QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
        reject = false;
        if (status == 409) {
            scene->editor()->loadDocument();
            QTRY_COMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Grass);
            QVERIFY(!scene->editor()->editing());
            scene->editor()->setEditing(true);
            scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
            scene->editor()->click(center({0, 0}));
        }
        scene->editor()->saveDocument();
        QTRY_COMPARE(writes, 2);
        QTRY_VERIFY(!scene->editor()->saving() && !scene->editor()->busy());
        QCOMPARE(savedRevision, status == 409 ? 2 : 1);
        QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
        QVERIFY(scene->editor()->editing());
        QVERIFY(!scene->editor()->status().contains(QStringLiteral("Could not save")));
    }
    void failedRoomVoiceRetriesOnlyOnExplicitSpaceSelection_data() {
        QTest::addColumn<int>("reason");
        QTest::newRow("token") << static_cast<int>(driscord::call::EndReason::TokenUnavailable);
        QTest::newRow("disconnect") << static_cast<int>(driscord::call::EndReason::Disconnected);
    }
    void failedRoomVoiceRetriesOnlyOnExplicitSpaceSelection() {
        QFETCH(int, reason);
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QTRY_VERIFY(h.session->call());
        const auto old = h.session->call()->id();
        const auto joins = h.calls.joins.size();
        h.calls.simulateEnded(old, static_cast<driscord::call::EndReason>(reason));
        QTRY_VERIFY(!h.session->call());
        QVERIFY(h.session->spaceScene()->live());
        for (int i = 2; i < 5; ++i)
            h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
                .server_id = handlers::ServerId{1},
                .channel_id = handlers::ChannelId{12},
                .occupancy_revision = i,
                .occupants = {{.user_id = handlers::UserId{42}, .cell = {0, 1}, .room_id = 1}}}});
        QCoreApplication::processEvents();
        QCOMPARE(h.calls.joins.size(), joins);
        h.session->joinSpace(1, 12);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.calls.joins.size(), joins + 1);
        QVERIFY(h.session->call()->id() != old);
        QCOMPARE(h.session->call()->spaceRoomId(), 1);
    }
    void spaceEditingIsNotAChannelOverride() {
        test_support::SessionHarness h;
        QVERIFY(h.ready());
        int found = 0;
        for (const auto& item : h.directory()->permissionOptions()) {
            const auto option = item.toMap();
            if (option.value("id").toString() == QStringLiteral("edit_spaces") ||
                option.value("id").toString() == QStringLiteral("manage_space_rooms")) {
                ++found;
                QVERIFY(!option.value("channel").toBool());
            }
        }
        QCOMPARE(found, 2);
    }

    void directoryRetranslationOnlyNotifiesTranslatedOptions() {
        test_support::SessionHarness h;
        QVERIFY(h.ready());
        auto* directory = h.directory();
        QSignalSpy translations(directory, &Directory::translationsChanged);
        QSignalSpy selection(directory, &Directory::selectionChanged);
        QSignalSpy selectedServer(directory, &Directory::selectedServerChanged);
        QSignalSpy roles(directory, &Directory::rolesChanged);

        directory->retranslate();

        QCOMPARE(translations.size(), 1);
        QCOMPARE(selection.size(), 0);
        QCOMPARE(selectedServer.size(), 0);
        QCOMPARE(roles.size(), 0);
    }

    void refreshAndReloadRespectTheDraft_data() {
        QTest::addColumn<bool>("explicitReload");
        QTest::addColumn<bool>("rejectFirst");
        QTest::addColumn<int>("revision");
        QTest::newRow("unchanged-reconnect") << false << false << 1;
        QTest::newRow("changed-layout") << false << false << 2;
        QTest::newRow("explicit-unchanged-reload") << true << false << 1;
        QTest::newRow("failed-reload-keeps-draft") << true << true << 1;
    }
    void refreshAndReloadRespectTheDraft() {
        QFETCH(bool, explicitReload);
        QFETCH(bool, rejectFirst);
        QFETCH(int, revision);
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        const auto authority = scene->editor()->document();
        scene->editor()->setEditing(true);
        scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
        scene->editor()->click(center({0, 0}));
        QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
        int reads = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "GET" && request.path.endsWith("/space/manifest")) {
                ++reads;
                if (rejectFirst)
                    return {.status = 422};
                return {.body = test_support::spaceManifest(
                            test_support::SpaceLayout{.revision = revision, .document = encode_document(authority)})};
            }
            if (request.path.endsWith("/space/enter"))
                return {.body = R"({"occupancy_revision":2,"occupants":[{"user_id":42,"cell":[0,1],"room_id":1}]})"};
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        if (explicitReload)
            scene->editor()->loadDocument();
        else
            QVERIFY(QMetaObject::invokeMethod(h.session->gateway(), "connected", Q_ARG(bool, true)));
        QTRY_COMPARE(reads, 1);
        if (rejectFirst) {
            QTRY_VERIFY(scene->editor()->status().contains(QStringLiteral("Could not load")));
            QVERIFY(scene->editor()->editing());
            QVERIFY(scene->editor()->canEdit());
            QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
            rejectFirst = false;
            scene->editor()->loadDocument();
            QTRY_COMPARE(reads, 2);
        }
        if (explicitReload) {
            QTRY_COMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Grass);
            QVERIFY(!scene->editor()->editing());
        } else {
            // Let both the layout and occupancy refresh replies reach Session.
            QTest::qWait(100);
            QVERIFY(scene->editor()->editing());
            QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
        }
    }
    void ownSaveAndGatewayOrderingKeepTheEditor_data() {
        QTest::addColumn<bool>("invalidationFirst");
        QTest::newRow("gateway-first") << true;
        QTest::newRow("http-first") << false;
    }
    void ownSaveAndGatewayOrderingKeepTheEditor() {
        QFETCH(bool, invalidationFirst);
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        scene->editor()->setEditing(true);
        scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
        scene->editor()->click(center({0, 0}));
        int frames = 0;
        int writes = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path.endsWith("/space/commands")) {
                ++writes;
                QTimer::singleShot(invalidationFirst ? 0 : 400, h.session.get(), [&] {
                    ++frames;
                    h.gateway.frame(
                        handlers::ServerFrame{handlers::SpaceUpdatedFrame{.server_id = handlers::ServerId{1},
                                                                          .channel_id = handlers::ChannelId{12},
                                                                          .revision = 2}});
                });
                return {.delayMs = invalidationFirst ? 200 : 0};
            }
            if (request.path.endsWith("/space/enter"))
                return {.body = R"({"occupancy_revision":2,"occupants":[{"user_id":42,"cell":[0,1],"room_id":1}]})"};
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        scene->editor()->saveDocument();
        QTRY_COMPARE(writes, 1);
        QTRY_COMPARE(frames, 1);
        QTRY_VERIFY(!scene->editor()->saving() && !scene->editor()->busy());
        QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
        QVERIFY(scene->editor()->editing());
    }
    void aSaveReplyDoesNotReenterEditingAfterNavigation() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        scene->editor()->setEditing(true);
        scene->editor()->setTool(SpaceEditSession::Tool::PaintWood);
        scene->editor()->click(center({0, 0}));
        int writes = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path.endsWith("/space/commands")) {
                ++writes;
                return {.delayMs = 200};
            }
            if (request.path.endsWith("/space/occupancy/heartbeat"))
                return {.status = 204};
            return h.respond(request);
        });
        scene->editor()->saveDocument();
        QTRY_COMPARE(writes, 1);
        h.directory()->selectChannel(13);
        QVERIFY(!scene->editor()->editing());
        QTRY_VERIFY(!scene->editor()->saving() && !scene->editor()->busy());
        QCOMPARE(scene->editor()->document().tiles[0].terrain, Terrain::Wood);
        QVERIFY(!scene->editor()->editing());
        QCOMPARE(h.session->content(), Session::Content::TextChannel);
    }
    void applyingOneRoomPreservesPendingDeletionsUntilConfirmation() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        scene->editor()->startRoomEditing();
        scene->editor()->selectRoom(1);
        scene->editor()->removeRoom();
        QCOMPARE(scene->editor()->pendingRoomDeletions(), 1);
        scene->editor()->beginRoom();
        for (const auto cell : {Cell{8, 0}, Cell{10, 0}, Cell{10, 2}, Cell{8, 2}}) scene->editor()->click(corner(cell));
        scene->editor()->finishRoom("Studio");
        const int created = scene->editor()->selectedRoom();
        QVERIFY(created > 1);
        QJsonArray submitted;
        int writes = 0;
        bool reject = false;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path.endsWith("/space/commands")) {
                ++writes;
                if (reject)
                    return {.status = 503, .body = R"({"detail":"Temporarily unavailable"})"};
                const auto document = editedDocument(h, request);
                if (!document)
                    return {.status = 422};
                const auto wire = driscord::api::write(encode_document(*document));
                submitted = QJsonDocument::fromJson(QByteArray::fromStdString(wire)).object().value("rooms").toArray();
                return {};
            }
            return h.respond(request);
        });
        scene->editor()->saveRoom();
        QTRY_COMPARE(writes, 1);
        QTRY_VERIFY(!scene->editor()->busy());
        QCOMPARE(submitted.size(), 3);
        QCOMPARE(scene->editor()->pendingRoomDeletions(), 1);
        QCOMPARE(scene->editor()->selectedRoom(), created);
        QCOMPARE(scene->editor()->rooms().size(), 2);
        QVERIFY(scene->editor()->updateRoom("Updated Studio", false, 0));
        reject = true;
        scene->editor()->saveRoom();
        QTRY_COMPARE(writes, 2);
        QTRY_VERIFY(!scene->editor()->busy());
        QVERIFY(scene->editor()->roomEditing());
        QCOMPARE(scene->editor()->pendingRoomDeletions(), 1);
        QCOMPARE(scene->editor()->roomName(), QStringLiteral("Updated Studio"));
        reject = false;
        scene->editor()->saveRoom();
        QTRY_COMPARE(writes, 3);
        QTRY_VERIFY(!scene->editor()->busy());
        QCOMPARE(submitted.size(), 3);
        QCOMPARE(scene->editor()->pendingRoomDeletions(), 1);
        QCOMPARE(scene->editor()->roomName(), QStringLiteral("Updated Studio"));
        scene->editor()->setRoomName("Unapplied title");
        scene->editor()->saveRoomDeletions();
        QTRY_COMPARE(writes, 4);
        QTRY_VERIFY(!scene->editor()->busy());
        QCOMPARE(submitted.size(), 2);
        QCOMPARE(scene->editor()->pendingRoomDeletions(), 0);
        QCOMPARE(scene->editor()->selectedRoom(), created);
        QCOMPARE(scene->editor()->roomName(), QStringLiteral("Unapplied title"));
        QVERIFY(scene->editor()->unsavedChanges());
    }
    void roomAppearanceDoesNotInvalidateTheScene() {
        auto source = Scene::demonstration();
        const auto id = source.add_room("Hall", {{0, 0}, {4, 0}, {4, 5}, {0, 5}});
        QVERIFY(id);
        SpacesScene scene(nullptr, false);
        scene.configureLive("Studio", true, true);
        scene.editor()->setLiveLayout(source.document());
        scene.editor()->startRoomEditing();
        scene.editor()->selectRoom(*id);
        QSignalSpy rebuilt(&scene, &SpacesScene::changed);
        QSignalSpy appearance(scene.editor(), &SpaceEditSession::roomAppearanceChanged);
        scene.editor()->previewRoomAppearance(QColor("#139b7e"), 75);
        scene.editor()->clearRoomAppearancePreview();
        scene.editor()->setRoomAppearance(QColor("#139b7e"), 75);
        QCOMPARE(rebuilt.count(), 0);
        QCOMPARE(appearance.count(), 3);
        QVERIFY(scene.editor()->canUndo());
        QVERIFY(scene.editor()->unsavedChanges());
    }
    void roomSaveResumesTheRoomMenuAndStartsFreshHistory() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        auto* scene = h.session->spaceScene();
        QVERIFY(scene->editor()->canManageRooms());
        scene->editor()->startRoomEditing();
        scene->editor()->beginRoom();
        scene->editor()->click(corner({8, 0}));
        scene->editor()->click(corner({10, 0}));
        scene->editor()->click(corner({10, 2}));
        scene->editor()->click(corner({8, 2}));
        scene->editor()->finishRoom("New room");
        const int createdRoom = scene->editor()->selectedRoom();
        QVERIFY(createdRoom > 1);
        scene->editor()->setRoomFillOpacity(73);
        int writes = 0;
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "POST" && request.path.endsWith("/space/commands")) {
                ++writes;
                return {};
            }
            return h.respond(request);
        });
        scene->editor()->saveDocument();
        QTRY_COMPARE(writes, 1);
        QTRY_VERIFY(!scene->editor()->saving() && !scene->editor()->busy());
        QVERIFY(scene->editor()->editing());
        QVERIFY(scene->editor()->roomEditing());
        QVERIFY(!scene->editor()->canUndo());
        QCOMPARE(scene->editor()->selectedRoom(), createdRoom);
        QCOMPARE(scene->editor()->roomFillOpacity(), 73);
        QVERIFY(!scene->editor()->unsavedChanges());
    }
    void textAndDirectNavigationKeepSpaceAndVoice() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QTRY_VERIFY(h.session->call());
        const auto id = h.session->call()->id();
        h.session->spaceScene()->editor()->setEditing(true);
        h.directory()->selectChannel(13);
        QTRY_COMPARE(h.session->content(), Session::Content::TextChannel);
        QVERIFY(h.session->spaceScene()->live());
        QCOMPARE(h.session->spaceScene()->channelId(), 12);
        QVERIFY(!h.session->spaceScene()->editor()->editing());
        QCOMPARE(h.session->call()->id(), id);
        QVERIFY(!requested(h, "/servers/1/channels/12/space/occupancy"));
        h.session->openDirect(7);
        QTRY_COMPARE(h.session->content(), Session::Content::Direct);
        QCOMPARE(h.session->call()->id(), id);
        QCOMPARE(h.session->spaceScene()->members().size(), 3);
        QVERIFY(h.openServer(2, 1));
        auto document = h.documents.value(2);
        document.channels.push_back(test_support::channel(22, "Other Space", handlers::ChannelKind::Space));
        ++document.version;
        h.documents.insert(2, document);
        h.sendDocument(2);
        QTRY_COMPARE(h.directory()->spaceChannels().size(), 1);
        h.directory()->selectChannel(22);
        QCOMPARE(h.session->content(), Session::Content::ServerHome);
        QCOMPARE(h.session->call()->id(), id);
        QVERIFY(h.session->spaceScene()->live());
        QCOMPARE(h.session->spaceScene()->serverId(), 1);
        QCOMPARE(h.session->spaceScene()->channelId(), 12);
        QVERIFY(!requested(h, "/servers/2/channels/22/space/enter"));
        QVERIFY(h.openServer(1, 2));
        h.directory()->selectChannel(12);
        QCOMPARE(h.session->content(), Session::Content::SpaceChannel);
        QCOMPARE(h.session->call()->id(), id);
    }
    void spaceRoomInvitationTargetsParentAndJoinsVoiceWithAutojoinDisabled() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QTRY_VERIFY(h.session->call());
        h.session->inviteToCall(8);
        const auto path = QByteArray("/users/8/dm/messages");
        QTRY_VERIFY(requested(h, path));
        const auto sent = std::ranges::find_if(h.http.requests(), [&path](const auto& request) {
            return request.path == path && request.method == "POST";
        });
        QVERIFY(sent != h.http.requests().end());
        const auto link = QJsonDocument::fromJson(sent->body).object().value("content").toString();
        QCOMPARE(link, h.http.baseUrl() + "/servers/1/channels/12/floors/0/rooms/1");
        h.session->leaveSpace();
        h.session->spaceScene()->setAutoJoinVoice(false);
        QVERIFY(h.session->messages()->openInternal(link));
        QTRY_VERIFY(h.session->spaceScene()->live());
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->spaceRoomId(), 1);
        QCOMPARE(h.session->call()->spaceChannelId(), handlers::ChannelId{12});
    }
    void disabledVoiceAutojoinAllowsManualJoinAndDoesNotFollowRooms() {
        QSettings().setValue("spaces/autoJoinVoice", false);
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QVERIFY(!h.session->spaceScene()->autoJoinVoice());
        QVERIFY(!h.session->call());
        h.session->joinSpaceVoice();
        QTRY_VERIFY(h.session->call());
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{12},
            .occupancy_revision = 2,
            .occupants = {{.user_id = handlers::UserId{42}, .cell = {8, 7}, .room_id = 0}}}});
        QTRY_VERIFY(!h.session->call());
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{12},
            .occupancy_revision = 3,
            .occupants = {{.user_id = handlers::UserId{42}, .cell = {0, 1}, .room_id = 1}}}});
        QCoreApplication::processEvents();
        QVERIFY(!h.session->call());
        h.session->joinSpaceVoice();
        QTRY_VERIFY(h.session->call());
        h.session->spaceScene()->setAutoJoinVoice(true);
        QCOMPARE(QSettings().value("spaces/autoJoinVoice").toBool(), true);
    }
    void leavingRoomVoiceKeepsSpaceAndRejoinsOnlyOnRequest() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QTRY_VERIFY(h.session->call());
        const auto oldCall = h.session->call()->id();
        const auto position = h.session->spaceScene()->editor()->document().avatar;
        h.session->leaveCall();
        QVERIFY(!h.session->call());
        QVERIFY(h.session->spaceScene()->live());
        QCOMPARE(h.session->spaceScene()->editor()->document().avatar, position);
        QVERIFY(!requested(h, "/servers/1/channels/12/space/occupancy"));
        h.sendDocument(1);
        h.directory()->selectChannel(13);
        h.directory()->selectChannel(12);
        h.session->setSpaceVoice(1);
        QCoreApplication::processEvents();
        QVERIFY(!h.session->call());
        h.session->joinSpaceVoice();
        QTRY_VERIFY(h.session->call());
        QVERIFY(h.session->call()->id() != oldCall);
        QCOMPARE(h.session->call()->spaceRoomId(), 1);
        QCOMPARE(h.session->spaceScene()->editor()->document().avatar, position);
        QVERIFY(!requested(h, "/servers/1/channels/12/space/occupancy"));
        h.session->leaveSpace();
        QVERIFY(!h.session->call());
        QVERIFY(!h.session->spaceScene()->live());
    }
    void quietSpaceHasExplicitLeaveAndDoesNotRejoinOnRefresh() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, false));
        QVERIFY(!h.session->call());
        h.session->leaveCall();
        QTRY_VERIFY(requested(h, "/servers/1/channels/12/space/occupancy"));
        QVERIFY(!h.session->spaceScene()->live());
        QVERIFY(h.session->spaceScene()->members().isEmpty());
        QCOMPARE(h.session->spaceScene()->channelId(), 0);
        h.sendDocument(1);
        h.directory()->selectChannel(12);
        QCoreApplication::processEvents();
        QVERIFY(!h.session->spaceScene()->live());
        QCOMPARE(h.session->content(), Session::Content::ServerHome);
    }
    void joiningVoiceReleasesSpace() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        h.session->joinVoiceChannel(1, 10);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->spaceRoomId(), 0);
        QCOMPARE(h.session->call()->qmlChannelId(), 10);
        QVERIFY(!h.session->spaceScene()->live());
        QTRY_VERIFY(requested(h, "/servers/1/channels/12/space/occupancy"));
    }
    void removedServerEndsSpaceEvenWhileBrowsingAnotherServer() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QVERIFY(h.openServer(2, 1));
        h.documents.remove(1);
        h.sendReady();
        QTRY_VERIFY(!h.session->spaceScene()->live());
        QVERIFY(!h.session->call());
    }
    void replacedRoomSessionReleasesSpacePresence() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QTRY_VERIFY(h.session->call());
        h.calls.simulateEnded(h.session->call()->id(), driscord::call::EndReason::SessionReplaced);
        QTRY_VERIFY(!h.session->spaceScene()->live());
        QTRY_VERIFY(requested(h, "/servers/1/channels/12/space/occupancy"));
    }
    void rosterGroupsByExactRoomAndCarriesVoiceState() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        const auto members = h.session->spaceScene()->members();
        const auto conversations = h.session->spaceScene()->voiceRooms();
        QCOMPARE(conversations.size(), 2);
        QVERIFY(conversations.back().toMap().value("global").toBool());
        QCOMPARE(conversations.front().toMap().value("members").toList().size(), 2);
        QCOMPARE(members.size(), 3);
        QVERIFY(members[0].toMap().value("sameRoom").toBool());
        QVERIFY(members[1].toMap().value("sameRoom").toBool());
        const auto other = members[2].toMap();
        QVERIFY(!other.value("sameRoom").toBool());
        QVERIFY(other.value("dividerBefore").toBool());
        QCOMPARE(other.value("roomName").toString(), QStringLiteral("Outside rooms"));
        QCOMPARE(other.value("voice").toInt(), 1);
        const auto people = h.session->spaceScene()->avatars()->occupants();
        QCOMPARE(people[0].toMap().value("voice").toInt(), 2);
        h.session->setSpaceVoice(2);
        QTRY_COMPARE(h.session->spaceScene()->selfVoice(), 2);
        QTRY_VERIFY(requested(h, "/servers/1/channels/12/space/occupancy/heartbeat"));
    }
    void raisedGroundUsesTexturedSidesAndWallClicksDoNotTeleport() {
        SpacesScene adapter(nullptr, false);
        auto document = Scene::demonstration().document();
        document.width = 2;
        document.height = 2;
        document.origin = {0, 0};
        document.avatar = document.spawn = {0, 0};
        document.objects.clear();
        document.rooms.clear();
        document.tiles.assign(4, Tile{});
        document.tiles[0].elevation = 2;
        document.tiles[0].terrain = Terrain::Stone;
        adapter.configureLive(QStringLiteral("Hills"), false);
        adapter.editor()->setLiveLayout(document);
        const auto tiles = adapter.canvas()->tiles();
        const auto top = tiles.front().toMap();
        const auto east = top.value("eastFaces").toList();
        QCOMPARE(east.size(), 1);
        QCOMPARE(east.front().toMap().value("offset").toInt(), 0);
        QCOMPARE(east.front().toMap().value("height").toInt(), 16);
        QCOMPARE(top.value("southFaces").toList(), east);
        QCOMPARE(top.value("thickness").toInt(), 32);
        QVERIFY(top.value("source").toString().endsWith(QStringLiteral("ground-stone.png")));
        QVERIFY(!top.contains(QStringLiteral("eastSource")));
        QVERIFY(!top.contains(QStringLiteral("southSource")));
        QCOMPARE(top.value("depth").toInt(), 2);
        QSignalSpy moves(&adapter, &SpacesScene::moveRequested);
        adapter.editor()->click(QPointF(16, 16)); // Visible front wall below the raised top.
        QCOMPARE(moves.size(), 0);
        adapter.editor()->click(QPointF(0, 0)); // Raised top center.
        QCOMPARE(moves.size(), 1);
        QCOMPARE(moves.front()[0].toInt(), 0);
        QCOMPARE(moves.front()[1].toInt(), 0);
    }
    void localFloorViewingResetsAndInvisibleAvatarCannotBlockGround() {
        SpacesScene adapter(nullptr, false);
        QCOMPARE(adapter.movementMode(), 1);
        adapter.editor()->addFloor(2);
        QCOMPARE(adapter.canvas()->viewedFloor(), 2);
        adapter.editor()->openSpace(QStringLiteral("garden"));
        QCOMPARE(adapter.canvas()->viewedFloor(), 0);
        adapter.editor()->openSpace(QStringLiteral("workshop"));
        QCOMPARE(adapter.canvas()->viewedFloor(), 0);
        adapter.canvas()->setViewedFloor(2);
        adapter.editor()->resizeGround(32, 32);
        adapter.editor()->setTool(SpaceEditSession::Tool::Teleport);
        adapter.editor()->click(QPointF(-160, 384));
        QCOMPARE(adapter.editor()->document().avatar, (Cell{9, 14, 2}));
        adapter.returnToSpawn();
        QTRY_COMPARE(adapter.canvas()->viewedFloor(), 0);
        QCOMPARE(adapter.editor()->document().avatar, adapter.editor()->document().spawn);
        adapter.configureLive(QStringLiteral("Live"), true, true);
        auto source = Scene::demonstration();
        QVERIFY(source.add_floor(1));
        auto doc = source.document();
        doc.avatar.floor = doc.spawn.floor = 1;
        adapter.editor()->setLiveLayout(doc);
        QCOMPARE(adapter.canvas()->viewedFloor(), 1);
        adapter.clearLive();
        QCOMPARE(adapter.canvas()->viewedFloor(), 0);
    }
    void floorsKeepViewingSeparateFromPresenceAndPersist() {
        SpacesScene adapter(nullptr, false);
        auto source = Scene::demonstration(false, "workshop");
        QVERIFY(source.add_floor(1));
        QVERIFY(source.place(Asset::Desk, {0, 0, 1}));
        adapter.configureLive(QStringLiteral("Floors"), true, true);
        adapter.editor()->setLiveLayout(source.document());
        QSignalSpy moves(&adapter, &SpacesScene::moveRequested);
        adapter.canvas()->setViewedFloor(1);
        QCOMPARE(adapter.editor()->document().avatar.floor, 0);
        QCOMPARE(moves.size(), 0);
        adapter.editor()->click(center({2, 7}));
        QCOMPARE(moves.size(), 1);
        QCOMPARE(moves.front()[2].toInt(), 1);
        adapter.setLiveOccupants({}, {2, 7, 1});
        QCOMPARE(adapter.editor()->document().avatar.floor, 1);
        adapter.editor()->setEditing(true);
        adapter.editor()->setTool(SpaceEditSession::Tool::PaintNeonCyan);
        adapter.editor()->click(center({2, 7}));
        QCOMPARE(adapter.editor()->document().floors[0].tiles[7 * 12 + 2].terrain, Terrain::NeonCyan);
        const auto restored = Scene::from_document(adapter.editor()->document());
        QVERIFY(restored);
        const spaces_documents::Scenes scenes{*restored,
                                              Scene::demonstration(true, "garden"),
                                              Scene::demonstration(false, "quiet")};
        const auto loaded = spaces_documents::decode(spaces_documents::encode(scenes));
        QVERIFY(loaded);
        QCOMPARE((*loaded)[0].avatar().floor, 1);
        QCOMPARE((*loaded)[0].terrain({2, 7, 1}), Terrain::NeonCyan);
    }
    void newMaterialsPaintPersistAndKeepAlpha() {
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Materials"), true, true);
        adapter.editor()->setLiveLayout(Scene::demonstration(false, "workshop").document());
        adapter.editor()->setEditing(true);
        for (const auto [tool, material] : {std::pair{SpaceEditSession::Tool::PaintNaturalStone, Terrain::NaturalStone},
                                            std::pair{SpaceEditSession::Tool::PaintNeonCyan, Terrain::NeonCyan},
                                            std::pair{SpaceEditSession::Tool::PaintNeonPink, Terrain::NeonPink}}) {
            adapter.editor()->setTool(tool);
            adapter.editor()->click(center({0, 0}));
            QCOMPARE(adapter.editor()->document().tiles[0].terrain, material);
            auto loaded = Scene::from_document(adapter.editor()->document());
            QVERIFY(loaded);
            const spaces_documents::Scenes scenes{*loaded,
                                                  Scene::demonstration(true, "garden"),
                                                  Scene::demonstration(false, "quiet")};
            const auto restored = spaces_documents::decode(spaces_documents::encode(scenes));
            QVERIFY(restored);
            QCOMPARE((*restored)[0].terrain({0, 0}), material);
            const auto name = terrain_name(material);
            const QImage image(
                QStringLiteral(":/spaces/ground-%1.png").arg(QString::fromUtf8(name.data(), name.size())));
            QVERIFY(!image.isNull());
            QCOMPARE(image.size(), QSize(32, 32));
            QCOMPARE(image.pixelColor(0, 0).alpha(), 255);
            if (material != Terrain::NaturalStone) {
                QVERIFY(image.pixelColor(16, 16).alpha() > 0);
                QVERIFY(image.pixelColor(16, 16).alpha() < 100);
            }
        }
    }
    void grassVariantsHaveDistinctArtworkAndRareFlowers() {
        const auto variants = terrain_variants(Terrain::Grass);
        QCOMPARE(variants.size(), 4u);
        const QImage plain(QStringLiteral(":/spaces/ground-grass.png"));
        QVERIFY(!plain.isNull());
        for (const auto& variant : variants) {
            const auto path = QStringLiteral(":/spaces/ground-%1.png")
                                  .arg(QString::fromUtf8(variant.texture.data(), variant.texture.size()));
            const QImage image(path);
            QVERIFY2(!image.isNull(), qPrintable(path));
            QCOMPARE(image.size(), QSize(32, 32));
            if (variant.texture != "grass")
                QVERIFY(image != plain);
        }
        const QImage flowers(QStringLiteral(":/spaces/ground-grass-flowers.png"));
        QVERIFY(qRed(flowers.pixel(16, 16)) > 200);
        QVERIFY(variants.back().weight < variants.front().weight);
    }
    void finiteGroundGapsDoNotInventTeleportDestinations() {
        SpacesScene adapter(nullptr, false);
        auto document = Scene::demonstration().document();
        document.width = document.height = 1;
        document.origin = document.avatar = document.spawn = {0, 0};
        document.objects.clear();
        document.rooms.clear();
        document.tiles = {{Terrain::Wood, true, 4}};
        adapter.configureLive(QStringLiteral("Pane"), false);
        adapter.editor()->setLiveLayout(document);
        QSignalSpy moves(&adapter, &SpacesScene::moveRequested);
        adapter.editor()->click(QPointF(0, 24)); // Empty space below the finite slab.
        QCOMPARE(moves.size(), 0);
        adapter.editor()->click(QPointF(-16, -7)); // The actual half-block border side.
        QCOMPARE(moves.size(), 0);
        adapter.editor()->click(QPointF(0, -16)); // Surface still uses elevation, not thickness.
        QCOMPARE(moves.size(), 1);
    }
    void finiteGroundOccludesSpritesAndAvatarsOnlyWhereItIsDrawn() {
        SpacesScene adapter(nullptr, false);
        auto document = Scene::demonstration().document();
        document.width = document.height = 2;
        document.origin = {0, 0};
        document.avatar = document.spawn = {1, 1};
        document.objects = {{1, Asset::Planter, GroundPlacement{{0, 0}, Facing::NorthEast}}};
        document.rooms.clear();
        document.tiles = {{Terrain::Grass, true, -4},
                          {Terrain::Stone, true, 4},
                          {Terrain::Grass, false, 0},
                          {Terrain::Grass, true, -4}};
        adapter.configureLive(QStringLiteral("Occlusion"), true, true);
        adapter.editor()->setLiveLayout(document);
        adapter.editor()->setEditing(true);
        adapter.editor()->setTool(SpaceEditSession::Tool::SelectObject);
        const QImage sprite(QStringLiteral(":/spaces/planter-0.png"));
        QVERIFY(!sprite.isNull());
        QPointF sample;
        bool found = false;
        for (int y = 25; y < 35 && !found; ++y)
            for (int x = 2; x < 15 && !found; ++x)
                if (qAlpha(sprite.pixel(x + kSpritePivotX, y - 32 + kSpritePivotY))) {
                    sample = QPointF(x, y);
                    found = true;
                }
        QVERIFY(found);
        adapter.editor()->click(sample);
        QCOMPARE(adapter.editor()->selectedObject().value("id").toInt(), 0);
        const auto occupants = QVariantList{QVariantMap{
            {"userId", 7},
            {"x", sample.x()},
            {"y", sample.y() + adapter.avatars()->avatarSize().height() - adapter.avatars()->avatarSize().width() / 2},
            {"depth", 2.9}}};
        adapter.setLiveOccupants(occupants, {1, 1});
        QCOMPARE(adapter.canvas()->memberAt(sample), 0);
        document.tiles[1].terrain = Terrain::Wood;
        adapter.editor()->setLiveLayout(document);
        adapter.editor()->setEditing(true);
        adapter.editor()->setTool(SpaceEditSession::Tool::SelectObject);
        adapter.editor()->click(sample);
        QCOMPARE(adapter.editor()->selectedObject().value("id").toInt(), 1);
        adapter.setLiveOccupants(occupants, {1, 1});
        QCOMPARE(adapter.canvas()->memberAt(sample), 7);
    }
    void foregroundRaisedGroundOccludesAvatarPicking() {
        SpacesScene adapter(nullptr, false);
        auto document = Scene::demonstration().document();
        document.width = 2;
        document.height = 2;
        document.origin = {0, 0};
        document.avatar = document.spawn = {0, 1};
        document.objects.clear();
        document.rooms.clear();
        document.tiles.assign(4, Tile{});
        document.tiles[1].elevation = 4;
        adapter.configureLive(QStringLiteral("Cliff"), false);
        adapter.editor()->setLiveLayout(document);
        adapter.setLiveOccupants({QVariantMap{{"userId", 7}, {"x", 0}, {"y", 16}, {"depth", 2.9}}}, {0, 1});
        QCOMPARE(adapter.canvas()->memberAt(QPointF(5, -1)), 0);  // Covered by the front tile's raised top.
        QCOMPARE(adapter.canvas()->memberAt(QPointF(0, -25)), 7); // Visible head above it stays clickable.
        document.tiles[1].terrain = Terrain::NeonCyan;
        adapter.editor()->setLiveLayout(document);
        QCOMPARE(adapter.canvas()->memberAt(QPointF(5, -1)), 7); // Translucent center shows the member behind it.
        QCOMPARE(adapter.canvas()->memberAt(QPointF(1, 0)), 0);  // Opaque rim still hides the member.
    }
    void catalogGroundPickingUsesTheRenderedPatternAndRotation_data() {
        QTest::addColumn<int>("camera");
        QTest::addColumn<int>("textureHeight");
        for (int camera = 0; camera < 4; ++camera)
            for (const int height : {48, 64})
                QTest::newRow(qPrintable(QString("camera-%1-height-%2").arg(camera).arg(height))) << camera << height;
    }
    void catalogGroundPickingUsesTheRenderedPatternAndRotation() {
        QFETCH(int, camera);
        QFETCH(int, textureHeight);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QImage texture(64, textureHeight, QImage::Format_ARGB32);
        texture.fill(QColor(0, 200, 255, 120));
        for (int y = 0; y < textureHeight / 2; ++y)
            for (int x = 0; x < 32; ++x) texture.setPixelColor(x, y, QColor(0, 200, 255, 255));
        const auto file = directory.filePath("translucent.png");
        QVERIFY(texture.save(file));
        const CatalogSprite sprite{"fixture", QUrl::fromLocalFile(file).toString().toStdString(), 64, textureHeight};
        auto catalog = std::make_shared<Catalog>();
        catalog->version = "ground-picking";
        catalog->style = "clay";
        catalog->styles = {"clay"};
        const auto custom = static_cast<Terrain>(42);
        for (const auto terrain : {Terrain::Grass, custom}) {
            CatalogGround ground;
            ground.id = terrain == custom ? "custom-glass" : "grass";
            ground.terrain = terrain;
            ground.appearance = {8, PatternMode::Fixed, false, terrain == custom};
            ground.patterns = {{"plain", 1, sprite}};
            ground.preview = sprite;
            catalog->ground.emplace(terrain, std::move(ground));
        }
        auto document = Scene::demonstration().document();
        document.width = document.height = 8;
        document.origin = {0, 0};
        document.avatar = document.spawn = {7, 7};
        document.rooms.clear();
        document.objects.clear();
        document.tiles.assign(64, Tile{});
        document.tiles[1] = {custom, true, 4};
        document.catalog = catalog;
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Catalog ground"), false);
        adapter.editor()->setLiveLayout(document);
        adapter.canvas()->setCameraOrientation(camera);
        QVariantMap tile;
        for (const auto& value : adapter.canvas()->tiles()) {
            const auto record = value.toMap();
            if (record.value("cellX").toInt() == 1 && record.value("cellY").toInt() == 0)
                tile = record;
        }
        QVERIFY(!tile.isEmpty());
        // The top's unrotated upper-left quadrant becomes opaque only in view 0.
        const QPointF point(tile.value("x").toDouble() + 32, tile.value("y").toDouble() + 8.5);
        adapter.setLiveOccupants({QVariantMap{{"userId", 7},
                                              {"x", point.x()},
                                              {"y",
                                               point.y() + adapter.avatars()->avatarSize().height() -
                                                   adapter.avatars()->avatarSize().width() / 2},
                                              {"depth", tile.value("depth").toDouble() - .1}}},
                                 document.avatar);
        QCOMPARE(adapter.canvas()->memberAt(point), camera == 0 ? 0 : 7);

        // Side images tile at their native resolution and do not rotate with the top.
        texture.fill(QColor(0, 200, 255, 120));
        for (int y = 0; y < textureHeight; ++y)
            for (int x = 0; x < 6; ++x) texture.setPixelColor(x, y, QColor(0, 200, 255, 255));
        QVERIFY(texture.save(file));
        adapter.canvas()->clearWallArtwork();
        const QPointF side(tile.value("x").toDouble() + 32 + 4.5, tile.value("y").toDouble() + 32 - 4.5 / 2 + 3.5);
        adapter.setLiveOccupants({QVariantMap{{"userId", 7},
                                              {"x", side.x()},
                                              {"y",
                                               side.y() + adapter.avatars()->avatarSize().height() -
                                                   adapter.avatars()->avatarSize().width() / 2},
                                              {"depth", tile.value("depth").toDouble() - .1}}},
                                 document.avatar);
        QCOMPARE(adapter.canvas()->memberAt(side), 0);
        texture.fill(QColor(0, 200, 255, 120));
        QVERIFY(texture.save(file));
        adapter.canvas()->clearWallArtwork();
        QCOMPARE(adapter.canvas()->memberAt(side), 7);
    }
    void catalogHaloPixelsDoNotSelectOrOccludeGeometry() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QImage visual(16, 16, QImage::Format_ARGB32), coverage(16, 16, QImage::Format_ARGB32);
        visual.fill(QColor(255, 0, 180, 100));
        coverage.fill(Qt::transparent);
        for (int y = 6; y <= 10; ++y)
            for (int x = 6; x <= 10; ++x) {
                visual.setPixelColor(x, y, Qt::white);
                coverage.setPixelColor(x, y, Qt::white);
            }
        const auto artFile = directory.filePath("art.png"), maskFile = directory.filePath("coverage.png");
        QVERIFY(visual.save(artFile));
        QVERIFY(coverage.save(maskFile));
        auto catalog = std::make_shared<Catalog>();
        catalog->version = "neon-picking";
        catalog->style = "neon";
        catalog->styles = {"neon"};
        const CatalogSprite art{"art", QUrl::fromLocalFile(artFile).toString().toStdString(), 16, 16, 8, 12};
        const CatalogSprite mask{"mask", QUrl::fromLocalFile(maskFile).toString().toStdString(), 16, 16, 8, 12};
        CatalogGround ground;
        ground.id = "grass";
        ground.terrain = Terrain::Grass;
        ground.appearance = {8, PatternMode::Fixed};
        ground.patterns = {{"plain", 1, art}};
        ground.preview = art;
        catalog->ground.emplace(Terrain::Grass, ground);
        CatalogItem item;
        item.id = "screen";
        item.name = "Neon screen";
        item.asset = Asset::Chair;
        item.placement = "floor";
        item.footprint = {{0, 0}};
        for (int facing = 0; facing < 4; ++facing)
            for (const bool mirrored : {false, true}) {
                CatalogView view;
                view.variant = "default";
                view.facing = static_cast<Facing>(facing);
                view.mirrored = mirrored;
                view.image = art;
                view.coverage = mask;
                view.screens = {{"main", {{{0, 0}, {16, 0}, {16, 16}, {0, 16}}}}};
                item.views.push_back(view);
            }
        catalog->items.emplace(Asset::Chair, item);
        auto document = Scene::demonstration().document();
        document.width = document.height = 4;
        document.origin = {0, 0};
        document.avatar = document.spawn = {3, 3};
        document.rooms.clear();
        document.tiles.assign(16, Tile{});
        document.objects = {{1, Asset::Chair, GroundPlacement{{1, 0}, Facing::NorthEast}}};
        document.catalog = catalog;
        document.style = "neon";
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Neon"), true);
        adapter.editor()->setLiveLayout(document);
        QCOMPARE(adapter.editor()->styleNames(), QStringList{QStringLiteral("Neon")});
        QVERIFY(!adapter.canvas()->objects().isEmpty());
        const auto record = adapter.canvas()->objects().front().toMap();
        const QPointF halo(record.value("x").toDouble() + 2.5 / 2, record.value("y").toDouble() + 8.5 / 2);
        const QPointF body(record.value("x").toDouble() + 8.5 / 2, record.value("y").toDouble() + 8.5 / 2);
        QCOMPARE(adapter.canvas()->monitorAt(halo), 0);
        QCOMPARE(adapter.canvas()->monitorAt(body), 1);
        const auto object = adapter.canvas()->objectModel(0)->get(0).value("object").toMap();
        const auto surfaces = object.value("surfaces").toList();
        QCOMPARE(surfaces.size(), 1);
        const auto screenMask =
            space_view::resourceImage(surfaces.front().toMap().value("depthMask").toString().toStdString());
        QCOMPARE(screenMask.size(), coverage.size());
        QCOMPARE(qAlpha(screenMask.pixel(2, 8)), 0);
        QCOMPARE(qAlpha(screenMask.pixel(8, 8)), 255);
        adapter.editor()->setEditing(true);
        adapter.editor()->setTool(SpaceEditSession::Tool::SelectObject);
        adapter.editor()->click(halo);
        QCOMPARE(adapter.editor()->selectedObject().value("id").toInt(), 0);
        adapter.editor()->click(body);
        QCOMPARE(adapter.editor()->selectedObject().value("id").toInt(), 1);
        adapter.editor()->setEditing(false);
        adapter.setLiveOccupants({QVariantMap{{"userId", 7},
                                              {"x", halo.x()},
                                              {"y",
                                               halo.y() + adapter.avatars()->avatarSize().height() -
                                                   adapter.avatars()->avatarSize().width() / 2},
                                              {"depth", record.value("depth").toDouble() - .1}}},
                                 document.avatar);
        QCOMPARE(adapter.canvas()->memberAt(halo), 7);
        QCOMPARE(adapter.canvas()->memberAt(body), 0);
    }
    void explicitDiscardReloadsOnceAndSystemEditingChangesStayLocal() {
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Draft"), true);
        adapter.editor()->setLiveLayout(Scene::demonstration().document());
        QSignalSpy reload(adapter.editor(), &SpaceEditSession::reloadRequested);
        adapter.editor()->setEditing(true);
        adapter.editor()->setEditing(false);
        QCOMPARE(reload.size(), 0);
        adapter.editor()->setEditing(true);
        adapter.editor()->discardEdits();
        QCOMPARE(reload.size(), 1);
        QVERIFY(!adapter.editor()->editing());
        adapter.editor()->discardEdits();
        QCOMPARE(reload.size(), 1);
        adapter.editor()->setEditing(true);
        adapter.editor()->setLiveStatus({}, true);
        adapter.editor()->discardEdits();
        QVERIFY(adapter.editor()->editing());
        QCOMPARE(reload.size(), 1);
        adapter.editor()->setLiveStatus({}, false);
        adapter.editor()->discardEdits();
        QCOMPARE(reload.size(), 2);
    }
    void offlineRoomsCanExitWithoutRequestingALiveReload() {
        SpacesScene adapter(nullptr, true);
        QSignalSpy reload(adapter.editor(), &SpaceEditSession::reloadRequested);
        adapter.editor()->startRoomEditing();
        QVERIFY(adapter.editor()->roomEditing());
        adapter.editor()->discardEdits();
        QVERIFY(!adapter.editor()->roomEditing());
        QVERIFY(!adapter.editor()->editing());
        QCOMPARE(reload.size(), 0);
    }
    void visitorsRequestTeleportsWithoutMovingOptimistically() {
        SpacesScene adapter(nullptr, false);
        const auto document = Scene::demonstration().document();
        adapter.configureLive(QStringLiteral("Studio"), true, true);
        adapter.editor()->setLiveLayout(document);
        QVERIFY(adapter.live());
        QVERIFY(adapter.editor()->canEdit());
        QVERIFY(!adapter.editor()->editing());
        QSignalSpy moves(&adapter, &SpacesScene::moveRequested);
        const auto before = adapter.avatars()->avatarPosition();
        adapter.editor()->setTool(SpaceEditSession::Tool::PaintGrass);
        QCOMPARE(adapter.editor()->tool(), SpaceEditSession::Tool::Teleport);
        adapter.editor()->click(center({0, 0}));
        QCOMPARE(moves.size(), 1);
        QCOMPARE(moves.front().at(0).toInt(), 0);
        QCOMPARE(moves.front().at(1).toInt(), 0);
        QCOMPARE(adapter.avatars()->avatarPosition(), before);
        QCOMPARE(adapter.editor()->document().tiles.front().terrain, Terrain::Grass);
        adapter.editor()->beginRoom();
        QVERIFY(adapter.editor()->roomDraft().isEmpty());
        adapter.editor()->previewBounds(-1, -1, 13, 11);
        QVERIFY(!adapter.editor()->boundsPending());
    }

    void permissionLossExitsEditingAndDiscardsUnappliedChanges() {
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Studio"), false);
        adapter.editor()->setLiveLayout(Scene::demonstration().document());
        adapter.editor()->setEditing(true);
        QVERIFY(!adapter.editor()->editing());
        adapter.editor()->setLivePermissions(true, true);
        QVERIFY(!adapter.editor()->editing());
        adapter.editor()->setEditing(true);
        QVERIFY(adapter.editor()->editing());
        adapter.editor()->setTool(SpaceEditSession::Tool::PaintWood);
        adapter.editor()->click(center({0, 0}));
        QCOMPARE(adapter.editor()->document().tiles.front().terrain, Terrain::Wood);
        adapter.editor()->beginRoom();
        adapter.editor()->click(center({0, 0}));
        QVERIFY(!adapter.editor()->roomDraft().isEmpty());
        adapter.editor()->previewBounds(-1, -1, 13, 11);
        adapter.editor()->setLivePermissions(false);
        QVERIFY(!adapter.editor()->editing());
        QVERIFY(!adapter.editor()->canEdit());
        QCOMPARE(adapter.editor()->tool(), SpaceEditSession::Tool::Teleport);
        QVERIFY(adapter.editor()->roomDraft().isEmpty());
        QVERIFY(!adapter.editor()->boundsPending());
        QCOMPARE(adapter.editor()->document().tiles.front().terrain, Terrain::Grass);
    }

    void aRemoteLayoutEndsEditingAndDropsTheOldDraft() {
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Studio"), true, true);
        auto document = Scene::demonstration().document();
        adapter.editor()->setLiveLayout(document);
        adapter.editor()->setEditing(true);
        adapter.editor()->setTool(SpaceEditSession::Tool::PaintWood);
        adapter.editor()->click(center({0, 0}));
        QCOMPARE(adapter.editor()->document().tiles.front().terrain, Terrain::Wood);
        adapter.editor()->beginRoom();
        adapter.editor()->click(center({0, 0}));
        QVERIFY(!adapter.editor()->roomDraft().isEmpty());
        document.tiles.front().terrain = Terrain::Stone;
        adapter.editor()->setLiveLayout(document);
        QVERIFY(!adapter.editor()->editing());
        QCOMPARE(adapter.editor()->tool(), SpaceEditSession::Tool::Teleport);
        QVERIFY(adapter.editor()->roomDraft().isEmpty());
        QVERIFY(!adapter.editor()->boundsPending());
        QCOMPARE(adapter.editor()->document().tiles.front().terrain, Terrain::Stone);
        // Fresh data never enters authoring on behalf of the user.
        QVERIFY(adapter.editor()->canEdit());
        QVERIFY(!adapter.editor()->editing());
    }

    void memberPickingUsesTheAvatarCircle() {
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Studio"), false);
        adapter.editor()->setLiveLayout(Scene::demonstration().document());
        const auto anchor = center({9, 9});
        adapter.setLiveOccupants({QVariantMap{{"userId", 7},
                                              {"x", anchor.x()},
                                              {"y", anchor.y()},
                                              {"depth", 20.9},
                                              {"name", "Bob"},
                                              {"avatarUrl", ""}}},
                                 {2, 7});
        QCOMPARE(adapter.canvas()->memberAt(anchor + QPointF(0, -32)), 7);
        QCOMPARE(adapter.canvas()->memberAt(anchor + QPointF(45, -32)), 0);
        adapter.setLiveOccupants({}, {2, 7});
        QCOMPARE(adapter.canvas()->memberAt(anchor + QPointF(0, -32)), 0);
    }

    void presenceAndStatusDoNotInvalidateLayoutModels() {
        SpacesScene adapter(nullptr, false);
        auto scene = Scene::demonstration();
        const auto roomId = scene.add_room("Conversation", {{9, 8}, {12, 8}, {12, 10}, {9, 10}});
        QVERIFY(roomId);
        auto room = *scene.room(*roomId);
        room.voice = true;
        QVERIFY(scene.update_room(room));
        adapter.configureLive(QStringLiteral("Studio"), true, true);
        adapter.editor()->setLiveLayout(scene.document());
        QSignalSpy layout(&adapter, &SpacesScene::changed);
        QSignalSpy presence(&adapter, &SpacesScene::presenceChanged);
        QSignalSpy status(adapter.editor(), &SpaceEditSession::statusChanged);
        adapter.setLiveOccupants({QVariantMap{{"userId", 7}, {"name", "Bob"}, {"x", 12}, {"y", 34}}}, {9, 9});
        QCOMPARE(layout.size(), 0);
        QCOMPARE(presence.size(), 1);
        QCOMPARE(status.size(), 0);
        QCOMPARE(adapter.avatars()->occupants().front().toMap().value("name").toString(), QStringLiteral("Bob"));
        QCOMPARE(adapter.currentRoom(), QStringLiteral("Conversation"));
        QVERIFY(adapter.voiceTarget().contains(QStringLiteral("Conversation")));
        adapter.setLiveOccupants({QVariantMap{{"userId", 7}, {"name", "Robert"}, {"x", 56}, {"y", 78}}}, {0, 0});
        QCOMPARE(layout.size(), 0);
        QCOMPARE(presence.size(), 2);
        QCOMPARE(adapter.avatars()->occupants().front().toMap().value("x").toInt(), 56);
        QVERIFY(adapter.currentRoom() != QStringLiteral("Conversation"));
        QVERIFY(adapter.voiceTarget().contains(QStringLiteral("Default room")));
        adapter.editor()->setLiveStatus(QStringLiteral("Connected"), false);
        QCOMPARE(layout.size(), 0);
        QCOMPARE(status.size(), 1);
    }

    void liveReadyStatusRemainsEmpty() {
        SpacesScene adapter(nullptr, false);
        adapter.configureLive(QStringLiteral("Studio"), true, true);
        adapter.editor()->setLiveStatus(QString{}, false);
        QVERIFY(adapter.live());
        QVERIFY(adapter.editor()->status().isEmpty());
    }

    void roomVoiceUsesTheExistingCallAndExactRoomTokenRoute() {
        test_support::SessionHarness h;
        auto scene = Scene::demonstration();
        const auto parent = scene.add_room("Conversation", {{0, 0}, {4, 0}, {4, 5}, {0, 5}});
        QVERIFY(parent);
        auto room = *scene.room(*parent);
        room.voice = true;
        room.voice_channel_id = 1200 + room.id;
        QVERIFY(scene.update_room(room));
        const auto child = scene.add_room("Quiet child", {{1, 1}, {3, 1}, {3, 3}, {1, 3}});
        QVERIFY(child);
        const test_support::SpaceLayout layout{.revision = 1, .document = encode_document(scene.document())};
        setSpaceHandler(h, [&](const test_support::HttpRequest& request) -> test_support::HttpResponse {
            if (request.method == "GET" && request.path == "/servers/1/channels/12/space/manifest")
                return {.body = test_support::spaceManifest(layout)};
            if (request.path == "/servers/1/channels/12/space/enter")
                return {.body = QJsonDocument(QJsonObject{{"occupancy_revision", 1},
                                                          {"occupants",
                                                           QJsonArray{QJsonObject{{"user_id", 42},
                                                                                  {"cell", QJsonArray{0, 1}},
                                                                                  {"room_id", *parent}}}}})
                                    .toJson(QJsonDocument::Compact)};
            if (request.path.endsWith("/space/occupancy"))
                return {.status = 204};
            return h.respond(request);
        });
        QVERIFY(h.ready());
        auto document = h.documents.value(1);
        auto channel = test_support::channel(12, "Studio", handlers::ChannelKind::Space);
        channel.permissions = std::vector{handlers::Permission::ViewChannel,
                                          handlers::Permission::Connect,
                                          handlers::Permission::Speak,
                                          handlers::Permission::Video,
                                          handlers::Permission::Stream};
        document.channels.push_back(channel);
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_COMPARE(h.directory()->spaceChannels().size(), 1);
        h.session->joinSpace(1, 12);
        QTRY_COMPARE(h.session->content(), Session::Content::SpaceChannel);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->spaceRoomId(), *parent);
        QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{1200 + *parent});
        QCOMPARE(h.session->call()->spaceChannelId(), handlers::ChannelId{12});
        h.session->showCallChannel();
        QCOMPARE(h.session->content(), Session::Content::SpaceChannel);
        QVERIFY(!h.session->spaceScene()->editor()->editing());
        const auto call = h.session->call()->id();
        h.calls.simulateTokenNeeded(call, 101, driscord::api::Freshness::Fresh);
        QTRY_VERIFY(
            requested(h, "/servers/1/channels/12/space/rooms/" + QByteArray::number(*parent) + "/livekit-token"));
        QTRY_VERIFY(h.calls.access.has_value());
        QCOMPARE(h.calls.access->channel_id, std::optional(handlers::ChannelId{1200 + *parent}));
        QVERIFY(!requested(h, "/servers/1/channels/12/livekit-token"));
        h.calls.simulateConnected(call);
        QTRY_VERIFY(h.session->call() && h.session->call()->connected());
        auto* activities = h.session->activities();
        activities->open();
        QTRY_VERIFY(!activities->apps().isEmpty());
        QVERIFY(requested(h, "/servers/1/channels/" + QByteArray::number(1200 + *parent) + "/activities"));
        QVERIFY(!requested(h, "/servers/1/channels/12/activities"));
        activities->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{12},
            .occupancy_revision = 2,
            .occupants = {{.user_id = handlers::UserId{42}, .cell = {1, 1}, .room_id = *child}}}});
        QTRY_VERIFY(!h.session->call());
        QTRY_VERIFY(!h.activitySocket.isOpen());
        // Older snapshots must not restore the parent conversation.
        h.gateway.frame(handlers::ServerFrame{handlers::SpaceOccupancyFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{12},
            .occupancy_revision = 1,
            .occupants = {{.user_id = handlers::UserId{42}, .cell = {0, 1}, .room_id = *parent}}}});
        QCoreApplication::processEvents();
        QVERIFY(!h.session->call());
    }

    void reentrantOrdinaryJoinDuringSpaceEntryKeepsNewCall_data() {
        QTest::addColumn<bool>("autoJoinVoice");
        QTest::newRow("auto-join-off") << false;
        QTest::newRow("auto-join-on") << true;
    }

    void reentrantOrdinaryJoinDuringSpaceEntryKeepsNewCall() {
        QFETCH(bool, autoJoinVoice);
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false));
        auto* scene = h.session->spaceScene();
        const bool originalAuto = scene->autoJoinVoice();
        const auto restoreAuto = qScopeGuard([scene, originalAuto] { scene->setAutoJoinVoice(originalAuto); });
        scene->setAutoJoinVoice(autoJoinVoice);

        h.session->joinVoiceChannel(1, 10);
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{10});

        bool switched = false;
        const auto conn = QObject::connect(h.session.get(), &Session::callChanged, h.session.get(), [&] {
            if (!switched && !h.session->call()) {
                switched = true;
                h.session->joinVoiceChannel(1, 11);
            }
        });
        h.session->joinSpace(1, 12);
        QObject::disconnect(conn);
        QCoreApplication::processEvents();

        QVERIFY(switched);
        QVERIFY(h.session->call());
        QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{11});
        QCOMPARE(h.session->call()->spaceRoomId(), 0);
        QVERIFY(!h.session->spaceScene()->live());
        QCOMPARE(h.calls.log, (QStringList{"join:1:10", "leave:1", "join:2:11"}));
    }

    void sessionReplacedReentrantJoinStillLeavesOnSessionEnd() {
        test_support::SessionHarness h;
        QVERIFY(h.ready());

        h.session->joinVoiceChannel(1, 10);
        QTRY_VERIFY(h.session->call());
        const auto firstId = h.session->call()->id();
        h.calls.simulateConnected(firstId);
        QTRY_VERIFY(h.session->call()->connected());

        bool rejoined = false;
        const auto conn =
            QObject::connect(h.session->voiceRooms(), &VoiceRooms::memberPresenceChanged, h.session.get(), [&] {
                if (!rejoined && !h.session->call()) {
                    rejoined = true;
                    h.session->joinVoiceChannel(1, 11);
                }
            });
        h.calls.simulateEnded(firstId, driscord::call::EndReason::SessionReplaced);
        QTRY_VERIFY(rejoined);
        QObject::disconnect(conn);
        QCoreApplication::processEvents();
        QVERIFY(h.session->call());
        const auto secondId = h.session->call()->id();
        QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{11});

        h.session->end();
        QVERIFY(h.session->ended());
        QVERIFY(!h.session->call());
        QVERIFY(h.calls.log.contains(QStringLiteral("leave:%1").arg(QString::number(secondId))));
    }

    void reopeningSameSpaceDuringLeaveSpaceKeepsNewVisit() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h));
        QTRY_VERIFY(h.session->call());
        QCOMPARE(h.session->call()->spaceChannelId(), handlers::ChannelId{12});

        bool reopened = false;
        const auto conn = QObject::connect(h.session.get(), &Session::callChanged, h.session.get(), [&] {
            if (!reopened && !h.session->call()) {
                reopened = true;
                h.session->joinSpace(1, 12);
            }
        });
        h.session->leaveSpace();
        QObject::disconnect(conn);

        QVERIFY(reopened);
        QTRY_VERIFY(h.session->spaceScene()->live());
        QCOMPARE(h.directory()->selectedChannelId(), 12);
    }

    void spaceInitCallbacksDoNotDisconnectNewerOrdinaryCallOrLoseExplicitExit() {
        // Reentrant ordinary join from SpacesScene::changed during enterSpace keeps channel 11 active.
        {
            test_support::SessionHarness h;
            QVERIFY(openSpace(h, true, false));
            auto* scene = h.session->spaceScene();
            const bool originalAuto = scene->autoJoinVoice();
            const auto restoreAuto = qScopeGuard([scene, originalAuto] { scene->setAutoJoinVoice(originalAuto); });
            scene->setAutoJoinVoice(false);

            h.session->joinVoiceChannel(1, 10);
            QTRY_VERIFY(h.session->call());
            bool switched = false;
            const auto conn = QObject::connect(scene, &SpacesScene::changed, h.session.get(), [&] {
                if (!switched && scene->live()) {
                    switched = true;
                    h.session->joinVoiceChannel(1, 11);
                }
            });
            h.session->joinSpace(1, 12);
            QObject::disconnect(conn);
            QCoreApplication::processEvents();

            QVERIFY(switched);
            QVERIFY(h.session->call());
            QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{11});
            QVERIFY(!scene->live());
            QCOMPARE(h.calls.log, (QStringList{"join:1:10", "leave:1", "join:2:11"}));
        }

        // Explicit leaveSpace() during old call disappearance cancels pending Space entry.
        {
            test_support::SessionHarness h;
            QVERIFY(openSpace(h, true, false));
            h.session->joinVoiceChannel(1, 10);
            QTRY_VERIFY(h.session->call());
            bool exited = false;
            const auto conn = QObject::connect(h.session.get(), &Session::callChanged, h.session.get(), [&] {
                if (!exited && !h.session->call()) {
                    exited = true;
                    h.session->leaveSpace();
                }
            });
            h.session->joinSpace(1, 12);
            QObject::disconnect(conn);
            QCoreApplication::processEvents();

            QVERIFY(exited);
            QVERIFY(!h.session->spaceScene()->live());
            QVERIFY(!h.session->call());
            QCOMPARE(h.calls.log, (QStringList{"join:1:10", "leave:1"}));
        }
    }

    void reopeningSameSpaceDuringActivitiesDetachAndClearLiveKeepsSceneAndSelection() {
        // Reopening during Activities::sessionsChanged inside detach keeps live scene, selection, and call consistent.
        {
            test_support::SessionHarness h;
            QVERIFY(openSpace(h));
            QTRY_VERIFY(h.session->call());
            bool reopened = false;
            const auto conn =
                QObject::connect(h.session->activities(), &Activities::sessionsChanged, h.session.get(), [&] {
                    if (!reopened && !h.session->call()) {
                        reopened = true;
                        h.session->joinSpace(1, 12);
                    }
                });
            h.session->leaveSpace();
            QObject::disconnect(conn);

            QVERIFY(reopened);
            QTRY_VERIFY(h.session->spaceScene()->live());
            QCOMPARE(h.directory()->selectedChannelId(), 12);
            QTRY_VERIFY(h.session->call());
            const auto callId = h.session->call()->id();
            h.session->end();
            QVERIFY(!h.session->call());
            QVERIFY(h.calls.log.contains(QStringLiteral("leave:%1").arg(QString::number(callId))));
        }

        // Reopening from SpacesScene::speakingChanged during clearLive keeps live scene and selection intact.
        {
            test_support::SessionHarness h;
            QVERIFY(openSpace(h));
            QTRY_VERIFY(h.session->call());
            auto* scene = h.session->spaceScene();
            bool reopened = false;
            const auto conn = QObject::connect(scene, &SpacesScene::speakingChanged, h.session.get(), [&] {
                if (!reopened && !scene->live()) {
                    reopened = true;
                    h.session->joinSpace(1, 12);
                }
            });
            h.session->leaveSpace();
            QObject::disconnect(conn);

            QVERIFY(reopened);
            QTRY_VERIFY(scene->live());
            QCOMPARE(h.directory()->selectedChannelId(), 12);
        }
    }

    void leavingSpaceFromPresenceChangedDoesNotRestoreStaleOccupants() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, false));
        auto* scene = h.session->spaceScene();
        bool left = false;
        const auto conn = QObject::connect(scene, &SpacesScene::presenceChanged, h.session.get(), [&] {
            if (!left && !scene->members().isEmpty()) {
                left = true;
                h.session->leaveSpace();
            }
        });
        h.session->joinSpace(1, 12);
        QTRY_VERIFY(left);
        QObject::disconnect(conn);
        QCoreApplication::processEvents();

        QVERIFY(!scene->live());
        QVERIFY(scene->members().isEmpty());
        QVERIFY(scene->avatars()->occupants().isEmpty());
    }

    void cancellingDuringIncomingCallStoppedPreventsPrivateAccept() {
        test_support::SessionHarness h;
        QVERIFY(h.ready());
        handlers::PrivateConversation conversation;
        conversation.id = handlers::ConversationId{8};
        conversation.user_ids = {handlers::UserId{42}, handlers::UserId{7}};
        conversation.peer_id = handlers::UserId{7};
        conversation.version = 1;
        h.gateway.frame(handlers::ServerFrame{handlers::ConversationFrame{.conversation = conversation}});

        handlers::PrivateCall invitation;
        invitation.id = handlers::PrivateCallId{77};
        invitation.conversation_id = conversation.id;
        invitation.caller_id = handlers::UserId{7};
        invitation.state = handlers::PrivateCallState::Ringing;
        invitation.participant_ids = {handlers::UserId{7}};
        invitation.ringing_user_ids = {handlers::UserId{42}};
        invitation.started_at = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
        invitation.expires_at = QDateTime::currentDateTimeUtc().addSecs(60).toString(Qt::ISODate).toStdString();
        invitation.version = 1;
        h.gateway.frame(handlers::ServerFrame{handlers::CallFrame{.call = invitation}});
        QTRY_VERIFY(!h.session->privateCalls().isEmpty());

        bool cancelled = false;
        const auto conn = QObject::connect(h.session.get(), &Session::incomingCallStopped, h.session.get(), [&](int) {
            if (!cancelled) {
                cancelled = true;
                h.session->leaveCall();
            }
        });
        h.session->acceptCall(77);
        QVERIFY(!h.session->callPending());
        QObject::disconnect(conn);
        QCoreApplication::processEvents();

        QVERIFY(cancelled);
        QVERIFY(!h.session->call());
        QVERIFY(h.calls.log.isEmpty());
        QVERIFY(!requested(h, "/users/me/conversations/8/calls/77/accept"));
    }

    void reentrantNoOpRequestsDoNotCancelOrdinaryHangup() {
        for (const bool callLeaveSpace : {true, false}) {
            test_support::SessionHarness h;
            QVERIFY(h.ready());
            h.session->joinVoiceChannel(1, 10);
            QTRY_VERIFY(h.session->call());
            h.calls.simulateConnected(h.session->call()->id());
            QTRY_VERIFY(h.session->call()->connected());

            bool triggered = false;
            const auto conn = QObject::connect(h.session.get(), &Session::privateCallsChanged, h.session.get(), [&] {
                if (!triggered) {
                    triggered = true;
                    if (callLeaveSpace)
                        h.session->leaveSpace();
                    else
                        h.session->acceptCall(999);
                }
            });
            h.session->leaveCall();
            QObject::disconnect(conn);
            QCoreApplication::processEvents();

            QVERIFY(triggered);
            QVERIFY(!h.session->call());
            QCOMPARE(h.calls.log, (QStringList{"join:1:10", "leave:1"}));
        }
    }

    void reopeningSameSpaceFromMovementOrEditorClearKeepsNewVisit() {
        for (const bool fromMovement : {true, false}) {
            test_support::SessionHarness h;
            QVERIFY(openSpace(h));
            QTRY_VERIFY(h.session->call());
            auto* scene = h.session->spaceScene();
            bool reopened = false;
            QMetaObject::Connection conn;
            if (fromMovement) {
                conn = QObject::connect(scene, &SpacesScene::movementChanged, h.session.get(), [&] {
                    if (!reopened && !scene->live()) {
                        reopened = true;
                        h.session->joinSpace(1, 12);
                    }
                });
            } else {
                conn = QObject::connect(scene->editor(), &SpaceEditSession::statusChanged, h.session.get(), [&] {
                    if (!reopened && !scene->live()) {
                        reopened = true;
                        h.session->joinSpace(1, 12);
                    }
                });
            }
            h.session->leaveSpace();
            QObject::disconnect(conn);

            QVERIFY(reopened);
            QTRY_VERIFY(scene->live());
            QCOMPARE(h.directory()->selectedChannelId(), 12);
        }
    }

    void monitorOwnersCleanUpCombinedPreviewAndActivityBindingsOnDestroy() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, true, true));
        auto* scene = h.session->spaceScene();
        QTRY_VERIFY(h.session->call());
        h.calls.simulateConnected(h.session->call()->id());
        QTRY_VERIFY(h.session->call()->connected());

        const int monitor = scene->editor()->monitors().front().toMap().value("id").toInt();
        const auto channel = h.session->call()->channelId();
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = channel,
                                             .elapsed_ms = 1000,
                                             .peers = {{.id = handlers::PeerId{"PA_self"},
                                                        .user = test_support::user(42, "me", 1, "Me"),
                                                        .voice = handlers::VoiceMode::Active},
                                                       {.id = handlers::PeerId{"PA_bob"},
                                                        .user = test_support::user(7, "bob", 1, "Bob B"),
                                                        .voice = handlers::VoiceMode::Active}}}}});
        h.gateway.frame(handlers::ServerFrame{handlers::ActivityUpdateFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = channel,
            .activity =
                handlers::ActivitySummary{
                    .activity_id = "mon-act",
                    .app_id = "board",
                    .app_name = "Video app",
                    .media_user_ids = std::vector{handlers::UserId{42}, handlers::UserId{7}},
                    .preview = handlers::ActivityPreview{.title = "Video", .video = true},
                },
        }});
        h.activityLaunch.activity_id = "mon-act";
        h.activityList.activity = handlers::ActivitySummary{
            .activity_id = "mon-act",
            .app_id = "board",
            .app_name = "Video app",
            .media_user_ids = std::vector{handlers::UserId{42}, handlers::UserId{7}},
            .preview = handlers::ActivityPreview{.title = "Video", .video = true},
        };
        QTRY_COMPARE(h.session->monitorVideos().value(QString::number(monitor)).toMap().value("activityId").toString(),
                     QStringLiteral("mon-act"));

        auto* coordinator = h.session->activities();
        coordinator->showPicker();
        QTRY_VERIFY(!coordinator->apps().empty());
        coordinator->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        const handlers::ActivitySnapshotFrame snapshot{
            .activity_id = "mon-act",
            .app_id = "board",
            .revision = 1,
            .server_time_ms = 100'000,
            .participants = {{.user_id = handlers::UserId{42}}, {.user_id = handlers::UserId{7}}},
            .state = *driscord::api::parse<rfl::Generic>(R"({"turn":1})"),
        };
        h.activitySocket.frame(driscord::api::write(handlers::ActivityServerFrame{snapshot}));
        QTRY_VERIFY(coordinator->sessionForActivity(QStringLiteral("mon-act")));
        auto* local = coordinator->sessionForActivity(QStringLiteral("mon-act"));
        QTRY_VERIFY(local->connected());

        // Owner A holds both a remote preview lease (producer=1) and monitor activity; owner B holds monitor activity.
        QObject ownerB;
        h.session->setMonitorActivity(&ownerB, monitor, true);
        QVERIFY(local->videoSurfaceRequested());
        {
            QObject ownerA;
            const auto leaseA = static_cast<quint64>(reinterpret_cast<std::uintptr_t>(&ownerA));
            QCOMPARE(h.session->setMonitorPreview(&ownerA, monitor, true, 1),
                     QStringLiteral("preview:activity:mon-act"));
            h.session->setMonitorActivity(&ownerA, monitor, true);
            QVERIFY(h.calls.videoPreviews.contains(leaseA));
            QVERIFY(local->videoSurfaceRequested());
        }
        // Destroying ownerA clears its backend lease via single destroyed handler while ownerB keeps surface demand.
        QVERIFY(h.calls.videoPreviews.isEmpty());
        QVERIFY(local->videoSurfaceRequested());

        // Turning off ownerB preview (never set) must preserve its monitor activity demand.
        h.session->setMonitorPreview(&ownerB, monitor, false);
        QVERIFY(local->videoSurfaceRequested());

        // Releasing ownerB monitor activity clears the last demand.
        h.session->setMonitorActivity(&ownerB, monitor, false);
        QVERIFY(!local->videoSurfaceRequested());
    }

    void combinedOwnerDestroyAndVideoSurfaceReentrancyPreserveBackendLeases() {
        test_support::SessionHarness h;
        QVERIFY(openSpace(h, true, true, true));
        auto* scene = h.session->spaceScene();
        QTRY_VERIFY(h.session->call());
        h.calls.simulateConnected(h.session->call()->id());
        QTRY_VERIFY(h.session->call()->connected());

        const int monitor = scene->editor()->monitors().front().toMap().value("id").toInt();
        const auto channel = h.session->call()->channelId();
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = handlers::ChannelId{10},
                                             .elapsed_ms = 1000,
                                             .peers = {{.id = handlers::PeerId{"PA_hover"},
                                                        .user = test_support::user(7, "bob", 1, "Bob B"),
                                                        .voice = handlers::VoiceMode::Active,
                                                        .publishing = {handlers::ConnectionId::Screen}}}}}});
        h.gateway.frame(handlers::ServerFrame{
            handlers::PresenceFrame{.room = {.channel_id = channel,
                                             .elapsed_ms = 1000,
                                             .peers = {{.id = handlers::PeerId{"PA_self"},
                                                        .user = test_support::user(42, "me", 1, "Me"),
                                                        .voice = handlers::VoiceMode::Active},
                                                       {.id = handlers::PeerId{"PA_bob"},
                                                        .user = test_support::user(7, "bob", 1, "Bob B"),
                                                        .voice = handlers::VoiceMode::Active}}}}});
        h.gateway.frame(handlers::ServerFrame{handlers::ActivityUpdateFrame{
            .server_id = handlers::ServerId{1},
            .channel_id = channel,
            .activity =
                handlers::ActivitySummary{
                    .activity_id = "reent-act",
                    .app_id = "board",
                    .app_name = "Video app",
                    .media_user_ids = std::vector{handlers::UserId{42}, handlers::UserId{7}},
                    .preview = handlers::ActivityPreview{.title = "Video", .video = true},
                },
        }});
        h.activityLaunch.activity_id = "reent-act";
        h.activityList.activity = handlers::ActivitySummary{
            .activity_id = "reent-act",
            .app_id = "board",
            .app_name = "Video app",
            .media_user_ids = std::vector{handlers::UserId{42}, handlers::UserId{7}},
            .preview = handlers::ActivityPreview{.title = "Video", .video = true},
        };
        QTRY_COMPARE(h.session->monitorVideos().value(QString::number(monitor)).toMap().value("activityId").toString(),
                     QStringLiteral("reent-act"));

        auto* coordinator = h.session->activities();
        coordinator->showPicker();
        QTRY_VERIFY(!coordinator->apps().empty());
        coordinator->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        const handlers::ActivitySnapshotFrame snapshot{
            .activity_id = "reent-act",
            .app_id = "board",
            .revision = 1,
            .server_time_ms = 100'000,
            .participants = {{.user_id = handlers::UserId{42}}, {.user_id = handlers::UserId{7}}},
            .state = *driscord::api::parse<rfl::Generic>(R"({"turn":1})"),
        };
        h.activitySocket.frame(driscord::api::write(handlers::ActivityServerFrame{snapshot}));
        QTRY_VERIFY(coordinator->sessionForActivity(QStringLiteral("reent-act")));
        auto* local = coordinator->sessionForActivity(QStringLiteral("reent-act"));
        QTRY_VERIFY(local->connected());

        // 1. Destroying combined ownerA (room stream + monitor activity) while surface listener hands
        // room stream to ownerB must NOT clear ownerB's room stream preview.
        QObject ownerB;
        bool handoffToB = false;
        const auto handoffConn = QObject::connect(coordinator, &Activities::videoSurfaceRequestedChanged, &ownerB, [&] {
            if (handoffToB) {
                handoffToB = false;
                h.session->setRoomStreamPreview(&ownerB, 10, QStringLiteral("PA_hover"));
            }
        });
        {
            QObject ownerA;
            h.session->setRoomStreamPreview(&ownerA, 10, QStringLiteral("PA_hover"));
            h.session->setMonitorActivity(&ownerA, monitor, true);
            QVERIFY(h.calls.roomPreviewTarget.has_value());
            handoffToB = true;
        }
        QObject::disconnect(handoffConn);
        QVERIFY(h.calls.roomPreviewTarget.has_value());
        QCOMPARE(h.calls.roomPreviewTarget->peer.value, std::string("PA_hover"));
        h.session->setRoomStreamPreview(&ownerB, 10, {});
        QVERIFY(!h.calls.roomPreviewTarget.has_value());

        // 2. Destroying owner synchronously inside setVideoSurface() during setMonitorPreview() must
        // leave no orphaned videoPreview lease in the backend.
        auto transient = std::make_unique<QObject>();
        bool destroyOnSurface = true;
        const auto destroyConn =
            QObject::connect(coordinator, &Activities::videoSurfaceRequestedChanged, h.session.get(), [&] {
                if (destroyOnSurface) {
                    destroyOnSurface = false;
                    transient.reset();
                }
            });
        h.session->setMonitorPreview(transient.get(), monitor, true, 1);
        QObject::disconnect(destroyConn);
        QVERIFY(!transient);
        QVERIFY(h.calls.videoPreviews.isEmpty());
    }

    void spaceAvatarsClockStopsWithoutSpuriousChangedWhenIdle() {
        const auto scene = Scene::demonstration();
        std::map<int, double> offsets;
        SpaceAvatars avatars([] { return false; },
                             [&] { return render::SpaceProjection(scene, offsets, Facing{}, 0); });
        QSignalSpy changed(&avatars, &SpaceAvatars::changed);
        avatars.startClock();
        QTest::qWait(60);
        QCOMPARE(changed.count(), 0);
    }

    void signalIsolationModelsAndAsyncShadows() {
        auto source = Scene::demonstration();
        const auto roomId = source.add_room("Studio", {{0, 0}, {3, 0}, {3, 3}, {0, 3}});
        QVERIFY(roomId);
        SpacesScene scene(nullptr, false);
        scene.configureLive("Perf", true, true);
        scene.editor()->setLiveLayout(source.document());
        scene.editor()->setEditing(true);
        auto* tiles = scene.canvas()->tileModel(0);
        auto* walls = scene.canvas()->wallModel(0);

        QSignalSpy sceneChanged(&scene, &SpacesScene::changed);
        QSignalSpy presence(&scene, &SpacesScene::presenceChanged);
        QSignalSpy canvasChanged(scene.canvas(), &SpaceCanvas::changed);
        QSignalSpy render(scene.canvas(), &SpaceCanvas::renderChanged);
        QSignalSpy wallRender(scene.canvas(), &SpaceCanvas::wallRenderChanged);
        QSignalSpy roomEditor(scene.editor(), &SpaceEditSession::roomEditorChanged);
        QSignalSpy status(scene.editor(), &SpaceEditSession::statusChanged);
        QSignalSpy tileUpdates(tiles, &QAbstractItemModel::dataChanged);
        QSignalSpy wallUpdates(walls, &QAbstractItemModel::dataChanged);

        // Accessing existing wallModel/objectModel must not rebuild tiles or walls.
        QCOMPARE(scene.canvas()->wallModel(0), walls);
        auto* objects = scene.canvas()->objectModel(0);
        QVERIFY(objects != nullptr);
        QCOMPARE(tileUpdates.count(), 0);
        QCOMPARE(wallUpdates.count(), 0);

        // Brush/option edits must not fan out to scene/presence/canvas/roomEditor/status.
        scene.editor()->setBrushSize(3);
        scene.editor()->setGroundLevel(1);
        scene.editor()->setBrushTouchesObjects(true);
        QCOMPARE(sceneChanged.count(), 0);
        QCOMPARE(presence.count(), 0);
        QCOMPARE(canvasChanged.count(), 0);
        QCOMPARE(render.count(), 0);
        QCOMPARE(wallRender.count(), 0);
        QCOMPARE(roomEditor.count(), 0);
        QCOMPARE(status.count(), 0);

        // Room form text edits must not rebuild geometry or fire presenceChanged.
        scene.editor()->selectRoom(*roomId);
        sceneChanged.clear();
        presence.clear();
        render.clear();
        wallRender.clear();
        scene.editor()->setRoomName("Renamed Studio");
        scene.editor()->setRoomVoice(true);
        QCOMPARE(sceneChanged.count(), 0);
        QCOMPARE(presence.count(), 0);
        QCOMPARE(render.count(), 0);
        QCOMPARE(wallRender.count(), 0);

        // Wall mode and camera rotation must not emit SpacesScene::changed or presenceChanged.
        scene.canvas()->setWallMode(SpaceCanvas::WallMode::ShowLowWalls);
        QCOMPARE(sceneChanged.count(), 0);
        QCOMPARE(presence.count(), 0);
        QCOMPARE(canvasChanged.count(), 0);
        QCOMPARE(wallRender.count(), 1);
        QCOMPARE(render.count(), 1);
        scene.canvas()->setCameraOrientation(1);
        QCOMPARE(sceneChanged.count(), 0);
        QCOMPARE(presence.count(), 0);
        QCOMPARE(canvasChanged.count(), 1);

        // Shadow layers compute off-thread via QThreadPool and notify via shadowLayersChanged.
        QImage sprite(16, 16, QImage::Format_ARGB32_Premultiplied);
        sprite.fill(Qt::white);
        space_view::Raster spriteRaster(sprite);
        QImage shadow(16, 16, QImage::Format_ARGB32_Premultiplied);
        shadow.fill(QColor(0, 0, 0, 140));
        space_view::Raster shadowRaster(shadow);
        CatalogSprite art{
            .hash = "art-hash",
            .source = spriteRaster.source().toStdString(),
            .width = 16,
            .height = 16,
            .pivot_x = 8,
            .pivot_y = 8,
        };
        CatalogSprite shadowArt{
            .hash = "shadow-hash",
            .source = shadowRaster.source().toStdString(),
            .width = 16,
            .height = 16,
            .pivot_x = 8,
            .pivot_y = 8,
        };
        auto catalog = std::make_shared<Catalog>();
        catalog->version = "async-shadow";
        catalog->style = "clay";
        catalog->styles = {"clay"};
        catalog->scale = 1;
        CatalogGround grass;
        grass.id = "grass";
        grass.terrain = Terrain::Grass;
        grass.appearance = {8, PatternMode::Fixed};
        catalog->ground.emplace(grass.terrain, grass);
        CatalogItem item;
        item.id = "chair";
        item.name = "Chair";
        item.asset = Asset::Chair;
        item.placement = "floor";
        item.footprint = {{0, 0}};
        for (int facing = 0; facing < 4; ++facing)
            for (const bool mirrored : {false, true}) {
                CatalogView view;
                view.variant = "default";
                view.facing = static_cast<Facing>(facing);
                view.mirrored = mirrored;
                view.image = art;
                view.shadow = shadowArt;
                item.views.push_back(view);
            }
        catalog->items.emplace(Asset::Chair, item);
        auto doc = Scene::demonstration().document();
        doc.width = doc.height = 4;
        doc.origin = {0, 0};
        doc.avatar = doc.spawn = {3, 3};
        doc.rooms.clear();
        doc.walls.clear();
        doc.tiles.assign(16, Tile{});
        doc.objects = {{1, Asset::Chair, GroundPlacement{{1, 1}, Facing::NorthEast}}};
        doc.catalog = catalog;
        scene.editor()->setLiveLayout(doc);
        QSignalSpy shadowsReady(scene.canvas(), &SpaceCanvas::shadowLayersChanged);
        QVERIFY(scene.canvas()->shadowLayers().isEmpty());
        QTRY_COMPARE(shadowsReady.count(), 1);
        const auto layers = scene.canvas()->shadowLayers();
        QCOMPARE(layers.size(), 1);
        QCOMPARE(layers.front().toMap().value("floor").toInt(), 0);
        QVERIFY(!layers.front().toMap().value("source").toString().isEmpty());
        // Subsequent call hits the cache without re-queuing.
        QCOMPARE(scene.canvas()->shadowLayers(), layers);
    }
};

QTEST_MAIN(TestSpacesSession)
#include "test_spaces_session.moc"
