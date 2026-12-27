#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceCanvas.h"
#include "spaces/SpacesScene.h"
#include "support/bench_harness.hpp"

#include <QGuiApplication>
#include <QVariantList>
#include <QVariantMap>

#include <cstdlib>
#include <string_view>

DRISCORD_BENCH_INSTALL_MALLOC_HOOKS()

namespace {
    using driscord_bench::print;
    using driscord_bench::run;

    constexpr std::string_view kSuite = "spaces";

    QVariantList makeOccupants(int count, int shiftX) {
        QVariantList list;
        list.reserve(count);
        for (int i = 0; i < count; ++i) {
            list.push_back(QVariantMap{
                {"userId", i + 1},
                {"username", QStringLiteral("user_%1").arg(i + 1)},
                {"displayName", QStringLiteral("User %1").arg(i + 1)},
                {"x", (i % 8) + shiftX},
                {"y", (i / 8) + 2},
                {"floor", 0},
                {"voiceRoom", 0},
            });
        }
        return list;
    }
} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 7;

    print(kSuite, "spaces.scene_construct", run(1, 3, rounds, [&](int) {
              SpacesScene scene(nullptr, false);
              (void) scene.canvas()->wallSurfaces();
          }));

    SpacesScene scene(nullptr, false);
    scene.configureLive(QStringLiteral("Benchmark Office"), true, true);
    auto* canvas = scene.canvas();
    canvas->setWallMode(SpaceCanvas::WallMode::CutawayWalls);
    // Warm up floor models so tile/object models are instantiated.
    (void) canvas->tileModel(0);
    (void) canvas->objectModel(0);
    (void) canvas->wallModel(0);

    print(kSuite, "spaces.cutaway_avatar_step_12occ", run(2, 10, rounds, [&](int iter) {
              const int x = 2 + (iter % 6);
              const int y = 2 + ((iter / 6) % 6);
              scene.setLiveOccupants(makeOccupants(12, iter % 2), driscord::spaces::Cell{x, y, 0});
              canvas->refreshWallVisibility();
          }));

    return 0;
}
