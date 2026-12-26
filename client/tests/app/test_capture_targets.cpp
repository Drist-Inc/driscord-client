#include "media/CaptureTargets.h"
#include "media/ThumbnailProvider.h"

#include <QAbstractItemModelTester>
#include <QColor>
#include <QImage>
#include <QPersistentModelIndex>
#include <QSignalSpy>
#include <QTest>

#include <cstdint>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace {

    namespace media = driscord::media;
    using Kind = media::DesktopCaptureKind;

    media::CaptureSelection selection(Kind kind, int64_t id) { return {.kind = kind, .id = id}; }

    media::DesktopCaptureTarget desktop(Kind kind, int64_t id, const std::string& title) {
        return {.selection = selection(kind, id), .title = title};
    }

    bool sameSelection(const std::optional<media::CaptureSelection>& a, const media::CaptureSelection& b) {
        return a && a->kind == b.kind && a->id == b.id;
    }

    media::DesktopCaptureThumbnail thumbnail(int width, int height, uint8_t value) {
        return {.rgba = std::vector<uint8_t>(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, value),
                .width = width,
                .height = height};
    }

} // namespace

class TestCaptureTargets : public QObject {
    Q_OBJECT

private slots:
    void screensAndWindowsAreListedInOrder() {
        CaptureTargets targets;
        QAbstractItemModelTester tester(&targets, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy listed(&targets, &CaptureTargets::listed);
        QSignalSpy reset(&targets, &QAbstractItemModel::modelReset);
        QSignalSpy inserted(&targets, &QAbstractItemModel::rowsInserted);

        targets.showVideo({desktop(Kind::Screen, 1, "Screen 1"), desktop(Kind::Window, 42, "Editor")});
        QCOMPARE(listed.count(), 1);
        QCOMPARE(reset.count(), 0);
        QCOMPARE(inserted.count(), 1);
        QCOMPARE(targets.count(), 2);
        QCOMPARE(targets.rowCount(), 2);
        QCOMPARE(targets.preselected(), -1);
        const auto row = [&targets](int at, CaptureTargets::Role role) { return targets.index(at).data(role); };
        QCOMPARE(row(0, CaptureTargets::TargetIdRole).toString(), QStringLiteral("1"));
        QCOMPARE(row(0, CaptureTargets::NameRole).toString(), QStringLiteral("Screen 1"));
        QCOMPARE(row(0, CaptureTargets::ThumbnailRole).toString(), QString());
        QCOMPARE(row(0, CaptureTargets::PortalRole).toBool(), false);
        QCOMPARE(row(1, CaptureTargets::NameRole).toString(), QStringLiteral("Editor"));
        QVERIFY(sameSelection(targets.selection(0), selection(Kind::Screen, 1)));
        QVERIFY(sameSelection(targets.selection(1), selection(Kind::Window, 42)));
        QVERIFY(!targets.selection(2));
        QVERIFY(!targets.selection(-1));
        const auto roles = targets.roleNames();
        for (const auto* name : {"targetId", "name", "thumbnail", "portal"})
            QVERIFY2(roles.values().contains(name), name);

        targets.showVideo({desktop(Kind::Screen, 2, "Screen 2")});
        QCOMPARE(listed.count(), 2);
        QCOMPARE(targets.count(), 1);
        QCOMPARE(row(0, CaptureTargets::TargetIdRole).toString(), QStringLiteral("2"));
    }

    void thePortalsPickerIsChosenAtOnce() {
        CaptureTargets targets;
        QAbstractItemModelTester tester(&targets, QAbstractItemModelTester::FailureReportingMode::QtTest);
        targets.showVideo({desktop(Kind::Portal, 7, {})});
        QCOMPARE(targets.preselected(), 0);
        const auto portal = targets.index(0);
        QCOMPARE(portal.data(CaptureTargets::PortalRole).toBool(), true);
        QCOMPARE(portal.data(CaptureTargets::NameRole).toString(), QStringLiteral("Screen or window"));
        QVERIFY(sameSelection(targets.selection(0), selection(Kind::Portal, 7)));
        targets.showVideo({});
        QCOMPARE(targets.preselected(), -1);
        QCOMPARE(targets.count(), 0);
    }

    void aThumbnailFillsItsRowInPlace() {
        CaptureTargets targets;
        QAbstractItemModelTester tester(&targets, QAbstractItemModelTester::FailureReportingMode::QtTest);
        targets.showVideo({desktop(Kind::Screen, 1, "Screen 1"), desktop(Kind::Window, 1, "Window 1")});
        QSignalSpy changed(&targets, &QAbstractItemModel::dataChanged);
        QSignalSpy reset(&targets, &QAbstractItemModel::modelReset);

        QVERIFY(!targets.setThumbnail(selection(Kind::Window, 1), {}));
        QVERIFY(!targets.setThumbnail(selection(Kind::Window, 1), {.rgba = {1, 2, 3}, .width = 2, .height = 2}));
        QCOMPARE(changed.count(), 0);
        QVERIFY(targets.setThumbnail(selection(Kind::Window, 1), thumbnail(2, 3, 0x40)));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.at(0).at(0).toModelIndex().row(), 1);
        QCOMPARE(changed.at(0).at(1).toModelIndex().row(), 1);
        QCOMPARE(changed.at(0).at(2).value<QList<int>>(), QList<int>{CaptureTargets::ThumbnailRole});
        QCOMPARE(targets.index(1).data(CaptureTargets::ThumbnailRole).toString(), QStringLiteral("image://thumbs/1:1"));
        QCOMPARE(targets.index(0).data(CaptureTargets::ThumbnailRole).toString(), QString());

        QVERIFY(targets.setThumbnail(selection(Kind::Window, 1), thumbnail(2, 3, 0x40)));
        QCOMPARE(changed.count(), 1);
        QVERIFY(!targets.setThumbnail(selection(Kind::Screen, 9), thumbnail(2, 3, 0x40)));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(reset.count(), 0);
    }

    void theThumbnailsOutliveWhicheverGoesFirst() {
        auto targets = std::make_unique<CaptureTargets>();
        targets->showVideo({desktop(Kind::Screen, 1, "Screen 1")});
        auto provider = std::make_unique<ThumbnailProvider>(targets->thumbnails());
        QVERIFY(targets->setThumbnail(selection(Kind::Screen, 1), thumbnail(4, 2, 0x80)));
        QSize size;
        QCOMPARE(provider->requestImage(QStringLiteral("0:1"), &size, {}).pixelColor(0, 0).red(), 0x80);
        QCOMPARE(size, QSize(4, 2));

        auto store = targets->thumbnails();
        provider.reset();
        QVERIFY(targets->setThumbnail(selection(Kind::Screen, 1), thumbnail(4, 2, 0x20)));
        QCOMPARE(store->image(QStringLiteral("0:1")).pixelColor(0, 0).red(), 0x20);

        provider = std::make_unique<ThumbnailProvider>(targets->thumbnails());
        targets.reset();
        QCOMPARE(provider->requestImage(QStringLiteral("0:1"), &size, {}).size(), QSize(4, 2));
    }

    void aNewListingPreservesUnchangedThumbnailsAndDropsDepartedOnes() {
        CaptureTargets targets;
        QAbstractItemModelTester tester(&targets, QAbstractItemModelTester::FailureReportingMode::QtTest);
        targets.showVideo({desktop(Kind::Screen, 1, "Screen 1"), desktop(Kind::Window, 42, "Editor")});
        QVERIFY(targets.setThumbnail(selection(Kind::Screen, 1), thumbnail(2, 2, 0x10)));
        QVERIFY(targets.setThumbnail(selection(Kind::Window, 42), thumbnail(2, 2, 0x30)));

        const QPersistentModelIndex keptScreen(targets.index(0));
        QSignalSpy reset(&targets, &QAbstractItemModel::modelReset);
        QSignalSpy dataSpy(&targets, &QAbstractItemModel::dataChanged);
        QSignalSpy removed(&targets, &QAbstractItemModel::rowsRemoved);
        QSignalSpy inserted(&targets, &QAbstractItemModel::rowsInserted);

        targets.showVideo({desktop(Kind::Screen, 1, "Screen 1 Renamed"), desktop(Kind::Window, 99, "Terminal")});
        QCOMPARE(reset.count(), 0);
        QCOMPARE(removed.count(), 1);
        QCOMPARE(inserted.count(), 1);
        QVERIFY(keptScreen.isValid());
        QCOMPARE(keptScreen.row(), 0);
        QCOMPARE(targets.index(0).data(CaptureTargets::NameRole).toString(), QStringLiteral("Screen 1 Renamed"));
        QCOMPARE(targets.index(0).data(CaptureTargets::ThumbnailRole).toString(), QStringLiteral("image://thumbs/0:1"));
        QCOMPARE(targets.thumbnails()->image(QStringLiteral("0:1")).pixelColor(0, 0).red(), 0x10);
        QVERIFY(targets.thumbnails()->image(QStringLiteral("1:42")).isNull());
        QCOMPARE(targets.index(1).data(CaptureTargets::TargetIdRole).toString(), QStringLiteral("99"));
        QCOMPARE(targets.index(1).data(CaptureTargets::ThumbnailRole).toString(), QString());
        QCOMPARE(dataSpy.count(), 1);
        QCOMPARE(dataSpy.at(0).at(2).value<QList<int>>(), QList<int>{CaptureTargets::NameRole});
    }

    void theSoundOfTheSharedSourceComesFirstThenSilenceThenTheCoresTargets() {
        CaptureTargets targets;
        QAbstractItemModelTester tester(&targets, QAbstractItemModelTester::FailureReportingMode::QtTest);
        targets.showAudio({
            AudioCaptureTarget{},
            AudioCaptureTarget{.scope = AudioCaptureScope::Application, .id = "app-7", .name = "Player"},
            AudioCaptureTarget{.scope = AudioCaptureScope::Process, .id = "42", .name = "Game"},
            AudioCaptureTarget{.scope = AudioCaptureScope::Device, .id = "sink-1", .name = "Speakers"},
        });
        QCOMPARE(targets.count(), 6);
        const auto name = [&targets](int at) { return targets.index(at).data(CaptureTargets::NameRole).toString(); };
        const auto id = [&targets](int at) { return targets.index(at).data(CaptureTargets::TargetIdRole).toString(); };
        QCOMPARE(name(0), QStringLiteral("Shared window or screen"));
        QCOMPARE(name(1), QStringLiteral("No sound"));
        QCOMPARE(name(2), QStringLiteral("All applications"));
        QCOMPARE(name(3), QStringLiteral("Player"));
        QCOMPARE(name(4), QStringLiteral("Game"));
        QCOMPARE(name(5), QStringLiteral("All applications on Speakers"));
        QCOMPARE(id(0), QString());
        QCOMPARE(id(1), QString());
        QCOMPARE(id(3), QStringLiteral("app-7"));
        QCOMPARE(targets.preselected(), -1);
        QVERIFY(!targets.selection(0));
        QVERIFY(!targets.selection(3));

        const auto choice = [&targets](int row) {
            const auto [audio, target] = targets.audio(row);
            return std::tuple{audio, target.scope, target.id};
        };
        QVERIFY(choice(0) == std::tuple(media::ShareAudio::Source, AudioCaptureScope::Everything, std::string()));
        QVERIFY(choice(1) == std::tuple(media::ShareAudio::Off, AudioCaptureScope::Everything, std::string()));
        QVERIFY(choice(2) == std::tuple(media::ShareAudio::Target, AudioCaptureScope::Everything, std::string()));
        QVERIFY(choice(3) ==
                std::tuple(media::ShareAudio::Target, AudioCaptureScope::Application, std::string("app-7")));
        QVERIFY(choice(4) == std::tuple(media::ShareAudio::Target, AudioCaptureScope::Process, std::string("42")));
        QVERIFY(choice(5) == std::tuple(media::ShareAudio::Target, AudioCaptureScope::Device, std::string("sink-1")));
        QCOMPARE(targets.audio(6).first, media::ShareAudio::Off);
        QCOMPARE(targets.audio(-1).first, media::ShareAudio::Off);

        targets.showAudio({});
        QCOMPARE(targets.count(), 2);
        QCOMPARE(targets.audio(0).first, media::ShareAudio::Source);
    }

    void aScreenRowCarriesNoSound() {
        CaptureTargets targets;
        targets.showVideo({desktop(Kind::Screen, 1, "Screen 1")});
        QCOMPARE(targets.audio(0).first, media::ShareAudio::Off);
    }
};

QTEST_GUILESS_MAIN(TestCaptureTargets)
#include "test_capture_targets.moc"
