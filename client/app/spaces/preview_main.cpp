#include "spaces/SpaceCanvas.h"
#include "spaces/SpaceEditSession.h"
#include "spaces/SpacesDocuments.h"
#include "spaces/SpacesScene.h"
#include <QCommandLineParser>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPersistentModelIndex>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({QStringLiteral("self-test"), QStringLiteral("Exercise real QML clicks and exit")});
    parser.addOption({QStringLiteral("smoke-test"), QStringLiteral("Load QML and exit")});
    parser.addOption({QStringLiteral("bounds-preview"), QStringLiteral("Show a bounds preview in the screenshot")});
    parser.addOption(
        {QStringLiteral("screenshot"), QStringLiteral("Save the native scene to a PNG"), QStringLiteral("path")});
    parser.process(app);
    QCoreApplication::setOrganizationName(QStringLiteral("Driscord"));
    QCoreApplication::setApplicationName(QStringLiteral("SpacesPreview"));
    SpacesScene scene(nullptr,
                      !parser.isSet(QStringLiteral("self-test")) && !parser.isSet(QStringLiteral("smoke-test")) &&
                          !parser.isSet(QStringLiteral("screenshot")));
    if (parser.isSet(QStringLiteral("self-test")))
        scene.setMovementMode(0); // Interaction checks below deliberately exercise instant placement.
    else if (!parser.isSet(QStringLiteral("smoke-test")) && !parser.isSet(QStringLiteral("screenshot")))
        scene.restoreMovementPreference();
    QQmlApplicationEngine engine;
    space_view::installImageProvider(engine);
    bool warnings = false;
    QObject::connect(&engine, &QQmlEngine::warnings, &app, [&warnings] { warnings = true; });
    engine.setInitialProperties({{QStringLiteral("scene"), QVariant::fromValue(&scene)}});
    engine.loadFromModule("driscord", "SpacesWindow");
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
    if (!window)
        return 1;
    if (parser.isSet(QStringLiteral("self-test")) || parser.isSet(QStringLiteral("smoke-test")) ||
        parser.isSet(QStringLiteral("screenshot"))) {
        QTimer::singleShot(350, &app, [&] {
            bool passed = !warnings;
            if (parser.isSet(QStringLiteral("self-test"))) {
                using namespace driscord::spaces;
                const auto check = [&](bool ok, const char* stage) {
                    if (!ok)
                        qWarning() << "Spaces preview check failed:" << stage;
                    passed = ok && passed;
                };
                auto* origin = window->findChild<QQuickItem*>(QStringLiteral("spaceOrigin"));
                check(origin != nullptr, "shared map renderer loaded");
                if (!origin) {
                    app.exit(2);
                    return;
                }
                scene.editor()->setEditing(true);
                auto* tiles = scene.canvas()->tileModel(0);
                const int row = tiles->indexOfId(QStringLiteral("0:0"));
                check(row >= 0, "keyed tile model");
                const QPersistentModelIndex retained(tiles->index(row));
                const auto click = [&](Cell cell) {
                    const auto point =
                        project({cell.x * kSubcells + kSubcells / 2, cell.y * kSubcells + kSubcells / 2, 0});
                    QTest::mouseClick(window,
                                      Qt::LeftButton,
                                      Qt::NoModifier,
                                      origin->mapToScene({point.x, point.y}).toPoint());
                    QCoreApplication::processEvents();
                };
                const auto before = scene.editor()->document();
                scene.editor()->setTool(SpaceEditSession::Tool::PaintWood);
                click({0, 0});
                check(scene.editor()->document().tiles[0].terrain == Terrain::Wood, "QML terrain brush click");
                scene.editor()->undoEdit();
                check(scene.editor()->document() == before, "sparse brush undo");
                scene.editor()->redoEdit();
                check(scene.editor()->document().tiles[0].terrain == Terrain::Wood && retained.isValid(),
                      "redo retains tile identity");
                const auto count = scene.canvas()->objects().size();
                scene.editor()->setTool(SpaceEditSession::Tool::PlacePlanter);
                click({0, 1});
                check(scene.canvas()->objects().size() == count + 1, "place object through canvas");
                scene.editor()->removeSelection();
                check(scene.canvas()->objects().size() == count, "remove selected object");
                scene.editor()->undoEdit();
                check(scene.canvas()->objects().size() == count + 1, "restore object from inverse changes");
                scene.editor()->setEditing(false);
                scene.editor()->setEditing(true);
                auto* floors = scene.canvas()->floorModel();
                const QPersistentModelIndex groundFloor(floors->index(floors->indexOfId(0)));
                scene.editor()->addFloor(-1);
                check(scene.canvas()->floors().contains(-1) && groundFloor.isValid(),
                      "negative floor preserves ground model identity");
                scene.editor()->removeFloor();
                check(!scene.canvas()->floors().contains(-1) && groundFloor.isValid(),
                      "remove viewed floor without replacing ground");
                scene.editor()->setEditing(false);
                scene.editor()->startRoomEditing();
                const auto roomCount = scene.editor()->rooms().size();
                scene.editor()->beginRoom();
                for (const auto vertex : {Cell{0, 0}, Cell{2, 0}, Cell{2, 2}, Cell{0, 2}}) {
                    const auto point = project({vertex.x * kSubcells, vertex.y * kSubcells, 0});
                    scene.editor()->click({point.x, point.y});
                }
                check(scene.editor()->roomDraft().size() == 4, "separate room creation draft");
                scene.editor()->finishRoom(QStringLiteral("Preview room"));
                check(scene.editor()->rooms().size() == roomCount + 1 && scene.editor()->roomDraft().isEmpty(),
                      "save room while retaining global room");
                const auto checked = Scene::from_document(scene.editor()->document());
                check(checked.has_value(), "resulting scene validates");
                if (checked) {
                    spaces_documents::Scenes documents{*checked,
                                                       Scene::demonstration(true, "garden"),
                                                       Scene::demonstration(false, "quiet")};
                    const auto decoded = spaces_documents::decode(spaces_documents::encode(documents));
                    check(decoded.has_value(), "local document roundtrip");
                }
                QTemporaryDir directory;
                check(directory.isValid(), "temporary document directory");
                scene.editor()->setDocumentPath(directory.filePath(QStringLiteral("neighborhood.json")));
                scene.editor()->saveDocument();
                const bool idle = QTest::qWaitFor([&] { return !scene.editor()->busy(); }, 5000);
                check(idle && QFile::exists(scene.editor()->documentPath()), "asynchronous local save");
                scene.editor()->loadDocument();
                check(QTest::qWaitFor([&] { return !scene.editor()->busy(); }, 5000), "asynchronous local reload");
                qInfo() << "Spaces preview renderer/model/edit/save checks:" << (passed ? "passed" : "FAILED");
            }
            if (parser.isSet(QStringLiteral("screenshot"))) {
                using namespace driscord::spaces;
                const auto polygon = [&](std::initializer_list<Cell> vertices, const QString& name) {
                    scene.editor()->beginRoom();
                    for (auto cell : vertices) {
                        const auto point = project({cell.x * kSubcells, cell.y * kSubcells, 0});
                        scene.editor()->click({point.x, point.y});
                    }
                    scene.editor()->finishRoom(name);
                };
                polygon({{0, 0}, {11, 0}, {11, 9}, {0, 9}}, QStringLiteral("Workshop hall"));
                scene.editor()->updateRoom(QStringLiteral("Workshop hall"), true, 0);
                scene.editor()->setRoomColor(scene.editor()->roomColors().at(2).value<QColor>());
                polygon({{1, 1}, {6, 1}, {3, 5}, {1, 4}}, QStringLiteral("Quiet corner"));
                scene.editor()->updateRoom(QStringLiteral("Quiet corner"), false, 0);
                scene.editor()->setRoomColor(scene.editor()->roomColors().at(0).value<QColor>());
                if (auto* editor = window->findChild<QQuickItem*>(QStringLiteral("spaceEditor")))
                    editor->setProperty("currentIndex", 1);
                if (auto* view = window->findChild<QQuickItem*>(QStringLiteral("spaceView")))
                    view->setProperty("zoom", 0.85);
                if (parser.isSet(QStringLiteral("bounds-preview"))) {
                    scene.editor()->previewBounds(-2, -1, 11, 11);
                    if (auto* editor = window->findChild<QQuickItem*>(QStringLiteral("spaceEditor")))
                        editor->setProperty("currentIndex", 2);
                    if (auto* view = window->findChild<QQuickItem*>(QStringLiteral("spaceView")))
                        view->setProperty("zoom", 0.75);
                }
                QCoreApplication::processEvents();
                QTest::qWait(50);
                passed = window->grabWindow().save(parser.value(QStringLiteral("screenshot"))) && passed;
            }
            app.exit(passed && !warnings ? 0 : 1);
        });
    }
    return app.exec();
}
