#include "media/CaptureTargets.h"
#include "media/LocalMedia.h"
#include "media/ThumbnailProvider.h"
#include "media/VideoSinks.h"
#include "storage/VideoSettingsStore.h"

#include <QAbstractItemModelTester>
#include <QColor>
#include <QCoreApplication>
#include <QEvent>
#include <QImage>
#include <QMetaObject>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoSink>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "media/context.hpp"

namespace media = driscord::media;
using Failure = LocalMedia::Failure;

namespace {

    class FakeFrame final : public media::GpuFrame {
    public:
        FakeFrame(QSize size, uint8_t y, uint8_t u, uint8_t v)
            : GpuFrame(media::GpuFrameBackend::ReadBackOnly)
            , m_size(size)
            , m_pixels(std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(size.width()) * size.height() * 3 / 2,
                                                              y)) {
            for (size_t i = static_cast<size_t>(size.width()) * size.height(); i < m_pixels->size(); i += 2) {
                (*m_pixels)[i] = u;
                (*m_pixels)[i + 1] = v;
            }
        }

        std::optional<media::DecodedVideoFrameView> read_back(const media::GpuVideoFrameView& view) const override {
            const uint8_t* pixels = m_pixels->data();
            return media::DecodedVideoFrameView{.y = pixels,
                                                .u = pixels + static_cast<size_t>(m_size.width()) * m_size.height(),
                                                .y_stride = m_size.width(),
                                                .u_stride = m_size.width(),
                                                .width = m_size.width(),
                                                .height = m_size.height(),
                                                .encoded_width = view.encoded_width,
                                                .encoded_height = view.encoded_height,
                                                .timestamp_us = view.timestamp_us,
                                                .color = view.color,
                                                .format = media::DecodedVideoFormat::Nv12,
                                                .keep_alive = m_pixels};
        }

        [[nodiscard]] const uint8_t* pixels() const { return m_pixels->data(); }
        [[nodiscard]] long pixelOwners() const { return m_pixels.use_count(); }

    private:
        QSize m_size;
        std::shared_ptr<std::vector<uint8_t>> m_pixels;
    };

    struct Harness {
        Harness();

        ~Harness() { local.reset(); }

        template<typename Handler>
        auto post(Handler handler) {
            return [this, handler](auto... args) {
                QMetaObject::invokeMethod(
                    &events,
                    [this, handler, ... args = std::move(args)]() mutable {
                        if (local)
                            (local.get()->*handler)(std::move(args)...);
                    },
                    Qt::QueuedConnection);
            };
        }

        QObject events;
        MediaContext context;
        VideoSinks sinks;
        std::unique_ptr<LocalMedia> local;
    };

    Harness::Harness()
        : context(MediaContext::Callbacks{
              .sharing =
                  {
                      .on_start_finished = post(&LocalMedia::finishSharingStart),
                      .on_targets_listed = post(&LocalMedia::onTargetsListed),
                      .on_thumbnail = post(&LocalMedia::onThumbnail),
                      .on_changed = post(&LocalMedia::onSharingChanged),
                  },
              .camera =
                  {
                      .on_start_finished = post(&LocalMedia::finishCameraStart),
                      .on_changed = post(&LocalMedia::onCameraChanged),
                      .on_failed = post(&LocalMedia::cameraFailed),
                      .on_device_chosen = post(&LocalMedia::onCameraDeviceChosen),
                  },
          }) {
        local = std::make_unique<LocalMedia>(context, &sinks);
    }

    std::pair<std::vector<media::DesktopCaptureTarget>, std::vector<AudioCaptureTarget>> twoScreens() {
        return {
            {
                {.selection = {.kind = media::DesktopCaptureKind::Screen, .id = 1}, .title = "Screen 1"},
                {.selection = {.kind = media::DesktopCaptureKind::Window, .id = 42}, .title = "Editor"},
            },
            {{}, {.scope = AudioCaptureScope::Device, .id = "sink-1", .name = "Speakers"}},
        };
    }

} // namespace

class TestLocalMedia : public QObject {
    Q_OBJECT

    QTemporaryDir m_settingsRoot;

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("local-media-test");
        QVERIFY(m_settingsRoot.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsRoot.filePath("user"));
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsRoot.filePath("system"));
    }

    void init() { QSettings().remove(QStringLiteral("video")); }
    void cleanup() { QSettings().remove(QStringLiteral("video")); }

    void theWindowCaptureMethodIsTheCoresProperty() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy changed(&local, &LocalMedia::windowCaptureMethodChanged);
        QCOMPARE(local.property("windowCaptureMethod").toString(), QStringLiteral("wgc"));

        QVERIFY(local.setProperty("windowCaptureMethod", QStringLiteral("gdi")));
        QCOMPARE(changed.count(), 1);
        QVERIFY(harness.context.sharing().window_capture_method() == media::WindowCaptureMethod::Gdi);
        QVERIFY(video_settings_store::loadWindowCaptureMethod() == media::WindowCaptureMethod::Gdi);
        local.setWindowCaptureMethod(QStringLiteral("gdi"));
        local.setWindowCaptureMethod(QStringLiteral("dxgi"));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(local.windowCaptureMethod(), QStringLiteral("gdi"));
    }

    void refreshingListsWhatCanBeShared() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy video(local.captureTargets(), &CaptureTargets::listed);
        QSignalSpy audio(local.audioTargets(), &CaptureTargets::listed);
        local.refreshCaptureTargets(240, 150);
        QTRY_COMPARE(audio.count(), 1);
        QCOMPARE(video.count(), 1);
        const auto* audioTargets = local.audioTargets();
        QVERIFY(audioTargets->count() >= 3);
        QCOMPARE(audioTargets->index(0).data(CaptureTargets::NameRole).toString(),
                 QStringLiteral("Shared window or screen"));
        QCOMPARE(audioTargets->index(1).data(CaptureTargets::NameRole).toString(), QStringLiteral("No sound"));
        QCOMPARE(audioTargets->index(2).data(CaptureTargets::NameRole).toString(), QStringLiteral("All applications"));
    }

    void bitrateModeChangesTheCoreAndIsSaved() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy changed(&local, &LocalMedia::bitrateModeChanged);
        QCOMPARE(local.bitrateMode(), QmlVideoBitrateMode::Static);
        QCOMPARE(harness.context.video_bitrate_mode(), media::VideoBitrateMode::Static);
        local.setBitrateMode(QmlVideoBitrateMode::Adaptive);
        QCOMPARE(harness.context.video_bitrate_mode(), media::VideoBitrateMode::Adaptive);
        QCOMPARE(video_settings_store::loadBitrateMode(), media::VideoBitrateMode::Adaptive);
        QCOMPARE(changed.count(), 1);
        local.setBitrateMode(QmlVideoBitrateMode::Adaptive);
        QCOMPARE(changed.count(), 1);
        local.setBitrateMode(QmlVideoBitrateMode::Static);
        QCOMPARE(harness.context.video_bitrate_mode(), media::VideoBitrateMode::Static);
        QCOMPARE(video_settings_store::loadBitrateMode(), media::VideoBitrateMode::Static);
        QCOMPARE(changed.count(), 2);
    }

    void screenEncoderChangesOnlyTheScreenCodec() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy changed(&local, &LocalMedia::screenEncoderChanged);
        QSignalSpy deviceChanged(&local, &LocalMedia::videoEncoderChanged);
        QCOMPARE(local.screenEncoder(), QmlScreenEncoder::Automatic);
        QCOMPARE(local.screenH264Available(), harness.context.screen_h264_available());

        QVERIFY(local.setProperty("screenEncoder", QVariant::fromValue(QmlScreenEncoder::Av1)));
        QCOMPARE(local.screenEncoder(), QmlScreenEncoder::Av1);
        QCOMPARE(harness.context.screen_encoder(), media::ScreenEncoder::Av1);
        QCOMPARE(video_settings_store::loadScreenEncoder(), media::ScreenEncoder::Av1);
        QCOMPARE(changed.count(), 1);
        int changes = 1;
        for (const auto encoder : {QmlScreenEncoder::H264, QmlScreenEncoder::HybridTile}) {
            local.setScreenEncoder(encoder);
            const auto expected = local.screenH264Available() ? encoder : QmlScreenEncoder::Av1;
            QCOMPARE(local.screenEncoder(), expected);
            QCOMPARE(harness.context.screen_encoder(), QmlScreenEncoder::toCore(expected));
            QCOMPARE(video_settings_store::loadScreenEncoder(), QmlScreenEncoder::toCore(expected));
            if (local.screenH264Available())
                ++changes;
            QCOMPARE(changed.count(), changes);
            local.setScreenEncoder(encoder);
            QCOMPARE(changed.count(), changes);
        }
        local.setScreenEncoder(QmlScreenEncoder::Automatic);
        QCOMPARE(harness.context.screen_encoder(), media::ScreenEncoder::Automatic);
        QCOMPARE(video_settings_store::loadScreenEncoder(), media::ScreenEncoder::Automatic);
        QCOMPARE(changed.count(), changes + 1);
        QCOMPARE(local.videoEncoder(), QStringLiteral("auto"));
        QCOMPARE(deviceChanged.count(), 0);
    }

    void dynamicStreamPreviewPreferenceSurvivesReopening() {
        {
            Harness harness;
            LocalMedia& local = *harness.local;
            QSignalSpy changed(&local, &LocalMedia::dynamicStreamPreviewDisabledChanged);
            QVERIFY(!local.dynamicStreamPreviewDisabled());
            QVERIFY(local.setProperty("dynamicStreamPreviewDisabled", true));
            QVERIFY(video_settings_store::loadDynamicStreamPreviewDisabled());
            QCOMPARE(changed.count(), 1);
            local.setDynamicStreamPreviewDisabled(true);
            QCOMPARE(changed.count(), 1);
        }
        {
            Harness harness;
            LocalMedia& local = *harness.local;
            QVERIFY(local.dynamicStreamPreviewDisabled());
            local.setDynamicStreamPreviewDisabled(false);
            QVERIFY(!video_settings_store::loadDynamicStreamPreviewDisabled());
        }
        Harness reopened;
        QVERIFY(!reopened.local->dynamicStreamPreviewDisabled());
    }

    void screenPreferencesSurviveReopening() {
        {
            Harness harness;
            LocalMedia& local = *harness.local;
            QCOMPARE(local.screenResolution(), QSize());
            QCOMPARE(local.screenFps(), local.defaultScreenFps());
            QSignalSpy resolutionChanged(&local, &LocalMedia::screenResolutionChanged);
            QSignalSpy fpsChanged(&local, &LocalMedia::screenFpsChanged);
            QVERIFY(local.setProperty("screenResolution", QSize(1280, 720)));
            QVERIFY(local.setProperty("screenFps", 144));
            QCOMPARE(video_settings_store::loadScreenResolution(), QSize(1280, 720));
            QCOMPARE(video_settings_store::loadScreenFps(60), 144);
            QCOMPARE(resolutionChanged.count(), 1);
            QCOMPARE(fpsChanged.count(), 1);
            local.setScreenResolution(QSize(1280, 720));
            local.setScreenResolution(QSize(123, 456));
            local.setScreenFps(144);
            local.setScreenFps(0);
            local.setScreenFps(999);
            QCOMPARE(resolutionChanged.count(), 1);
            QCOMPARE(fpsChanged.count(), 1);
        }
        Harness reopened;
        QCOMPARE(reopened.local->screenResolution(), QSize(1280, 720));
        QCOMPARE(reopened.local->screenFps(), 144);
    }

    void localPreviewFpsSurvivesReopeningIndependentlyOfStreamFps() {
        {
            Harness harness;
            auto& local = *harness.local;
            QCOMPARE(local.localPreviewFps(), media::kDefaultLocalPreviewFps);
            QVariantList options{media::kLocalPreviewFollowsStream};
            options.append(local.screenFrameRates());
            QCOMPARE(local.localPreviewFpsOptions(), options);
            QSignalSpy changed(&local, &LocalMedia::localPreviewFpsChanged);
            const int screenFps = local.screenFps();

            QVERIFY(local.setProperty("localPreviewFps", 240));
            QCOMPARE(local.localPreviewFps(), 240);
            local.setLocalPreviewFps(241);
            QCOMPARE(changed.count(), 1);

            local.setLocalPreviewFps(media::kLocalPreviewFollowsStream);
            QCOMPARE(local.localPreviewFps(), media::kLocalPreviewFollowsStream);
            QCOMPARE(local.screenFps(), screenFps);
            QCOMPARE(changed.count(), 2);
        }
        Harness reopened;
        QCOMPARE(reopened.local->localPreviewFps(), media::kLocalPreviewFollowsStream);
    }

    void activityVideoProfileIsBoundedAndSaved() {
        {
            Harness harness;
            auto& local = *harness.local;
            QCOMPARE(local.activityVideoResolution(), QSize(960, 540));
            QCOMPARE(local.activityVideoFps(), 30);
            local.setActivityVideoResolution(QSize(1920, 1080));
            local.setActivityVideoFps(60);
            local.setActivityVideoResolution(QSize(3840, 2160));
            local.setActivityVideoResolution(QSize(0, 540));
            local.setActivityVideoFps(120);
            QCOMPARE(local.activityVideoResolution(), QSize(1920, 1080));
            QCOMPARE(local.activityVideoFps(), 60);
        }
        {
            Harness harness;
            QCOMPARE(harness.local->activityVideoResolution(), QSize(1920, 1080));
            QCOMPARE(harness.local->activityVideoFps(), 60);
            harness.local->setActivityVideoFps(0);
            QCOMPARE(video_settings_store::loadActivityVideoFps(), 0);
        }
        QSettings().setValue("video/activityResolution", QSize(99999, 99999));
        QSettings().setValue("video/activityFps", -1);
        Harness harness;
        QCOMPARE(harness.local->activityVideoResolution(), QSize(960, 540));
        QCOMPARE(harness.local->activityVideoFps(), 30);
    }

    void pausedActivityFrameIsSharedWithNewSinksAndReleasedOnClear() {
        VideoSinks sinks;
        auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, 127);
        const std::weak_ptr<const void> lifetime = pixels;
        sinks.hold("preview:activity:test",
                   {
                       .data = pixels->data(),
                       .stride = 16 * 4,
                       .width = 16,
                       .height = 9,
                       .keep_alive = pixels,
                   });
        pixels.reset();
        QVideoSink first, second;
        sinks.registerSink("preview:activity:test", &first);
        sinks.registerSink("preview:activity:test", &second);
        QVERIFY(first.videoFrame().isValid());
        QCOMPARE(first.videoFrame().size(), QSize(16, 9));
        QVERIFY(second.videoFrame().isValid());
        QVERIFY(!lifetime.expired());
        sinks.forget("preview:activity:test");
        QVERIFY(first.videoFrame().isValid());
        QVideoSink nextHover;
        sinks.registerSink("preview:activity:test", &nextHover);
        QVERIFY(!nextHover.videoFrame().isValid());
        sinks.clear("preview:activity:test");
        QVERIFY(!first.videoFrame().isValid());
        QVERIFY(!second.videoFrame().isValid());
        QVERIFY(lifetime.expired());
    }
    void firstRawFrameCanReleaseItsLeaseSynchronously() {
        VideoSinks sinks;
        QVideoSink first;
        sinks.registerSink("activity", &first);
        QObject::connect(&first, &QVideoSink::videoFrameChanged, &sinks, [&] { sinks.forget("activity"); });
        const auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 9 * 4, 127);
        sinks.hold("activity",
                   {
                       .data = pixels->data(),
                       .stride = 16 * 4,
                       .width = 16,
                       .height = 9,
                       .keep_alive = pixels,
                   });
        QVERIFY(first.videoFrame().isValid());
        QVideoSink next;
        sinks.registerSink("activity", &next);
        QVERIFY(!next.videoFrame().isValid());
        sinks.clear("activity");
        QVERIFY(!first.videoFrame().isValid());
    }
    void aLocalActivitySourceTakesPriorityOverRemoteFallbackFrames() {
        VideoSinks sinks;
        QVideoSink sink;
        sinks.registerSink("activity", &sink);
        const auto pixels = std::make_shared<std::vector<uint8_t>>(32 * 18 * 4, 127);
        media::BgraVideoFrameView local{
            .data = pixels->data(),
            .stride = 16 * 4,
            .width = 16,
            .height = 9,
            .keep_alive = pixels,
        };
        media::BgraVideoFrameView remote{
            .data = pixels->data(),
            .stride = 32 * 4,
            .width = 32,
            .height = 18,
            .keep_alive = pixels,
        };
        sinks.hold("activity", local);
        sinks.show("activity", remote);
        QCOMPARE(sink.videoFrame().size(), QSize(16, 9));
        sinks.show("activity", QVideoFrame());
        QVERIFY(sink.videoFrame().isValid());
        sinks.forget("activity");
        sinks.show("activity", remote);
        QCOMPARE(sink.videoFrame().size(), QSize(32, 18));
        sinks.hold("activity", local);
        QCOMPARE(sink.videoFrame().size(), QSize(16, 9));
    }

    void changingScreenResolutionLowersAndSavesAnUnsupportedFrameRate() {
        Harness harness;
        LocalMedia& local = *harness.local;
        local.setScreenResolution(QSize(1920, 1080));
        local.setScreenFps(240);
        QSignalSpy resolutionChanged(&local, &LocalMedia::screenResolutionChanged);
        QSignalSpy fpsChanged(&local, &LocalMedia::screenFpsChanged);

        local.setScreenResolution(QSize(3840, 2160));
        QCOMPARE(local.screenFps(), 120);
        QCOMPARE(video_settings_store::loadScreenFps(60), 120);
        QCOMPARE(fpsChanged.count(), 1);
        local.setScreenFps(240);
        QCOMPARE(local.screenFps(), 120);
        QCOMPARE(fpsChanged.count(), 1);

        local.setScreenResolution(QSize(2560, 1440));
        QCOMPARE(local.screenFps(), 120);
        local.setScreenFps(160);
        QCOMPARE(local.screenFps(), 160);
        local.setScreenResolution(QSize(854, 480));
        QCOMPARE(local.screenFps(), 60);
        local.setScreenResolution(QSize(640, 360));
        QCOMPARE(local.screenFps(), 30);
        local.setScreenFps(60);
        QCOMPARE(local.screenFps(), 30);
        QCOMPARE(video_settings_store::loadScreenFps(60), 30);
        local.setScreenResolution(QSize(1280, 720));
        QCOMPARE(local.screenFps(), 30);
        QCOMPARE(resolutionChanged.count(), 5);
        QCOMPARE(fpsChanged.count(), 4);
    }

    void anOlderSavedFrameRateIsNormalizedForItsResolutionWhenLoaded() {
        video_settings_store::saveScreenResolution(QSize(640, 360));
        video_settings_store::saveScreenFps(240);
        Harness harness;
        QCOMPARE(harness.local->screenResolution(), QSize(640, 360));
        QCOMPARE(harness.local->screenFps(), 30);
        QCOMPARE(video_settings_store::loadScreenFps(60), 30);
    }

    void videoEncoderListIsReusedUntilExplicitRefresh() {
        Harness harness;
        LocalMedia& local = *harness.local;
        local.ensureVideoEncoders();
        QVERIFY(local.loadingVideoEncoders());
        QTRY_VERIFY_WITH_TIMEOUT(!local.loadingVideoEncoders(), 15000);
        QVERIFY(!local.videoEncoders().empty());
        QSignalSpy changed(&local, &LocalMedia::videoEncodersChanged);
        local.ensureVideoEncoders();
        QVERIFY(!local.loadingVideoEncoders());
        QCOMPARE(changed.count(), 0);
        local.refreshVideoEncoders();
        QVERIFY(local.loadingVideoEncoders());
        QCOMPARE(changed.count(), 1);
        local.refreshVideoEncoders();
        local.refreshVideoEncoders();
        QCOMPARE(changed.count(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!local.loadingVideoEncoders(), 30000);
        QCOMPARE(changed.count(), 3);
    }

    void videoEncoderChoosesTheDeviceInTheCoreAndSavesIt() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy changed(&local, &LocalMedia::videoEncoderChanged);
        QCOMPARE(local.videoEncoder(), QStringLiteral("auto"));
        QCOMPARE(harness.context.video_encoder(), "auto");
        local.setVideoEncoder(QStringLiteral("nvenc:1"));
        QCOMPARE(harness.context.video_encoder(), "nvenc:1");
        QCOMPARE(video_settings_store::loadVideoEncoder(), QStringLiteral("nvenc:1"));
        QCOMPARE(changed.count(), 1);
        local.setVideoEncoder(QStringLiteral("nvenc:1"));
        QCOMPARE(changed.count(), 1);
        local.setVideoEncoder(QStringLiteral("software"));
        QCOMPARE(harness.context.video_encoder(), "software");
        QCOMPARE(video_settings_store::loadVideoEncoder(), QStringLiteral("software"));
        QCOMPARE(changed.count(), 2);
    }

    void aThumbnailFillsItsTile() {
        Harness harness;
        LocalMedia& local = *harness.local;
        auto* targets = local.captureTargets();
        QAbstractItemModelTester tester(targets, QAbstractItemModelTester::FailureReportingMode::QtTest);
        local.onTargetsListed(twoScreens().first, twoScreens().second);
        QCOMPARE(targets->count(), 2);
        QCOMPARE(local.audioTargets()->count(), 4);
        QSignalSpy changed(targets, &QAbstractItemModel::dataChanged);

        local.onThumbnail({media::DesktopCaptureKind::Window, 42}, {});
        QCOMPARE(changed.count(), 0);

        media::DesktopCaptureThumbnail image{.rgba = std::vector<uint8_t>(2 * 3 * 4, 0x80), .width = 2, .height = 3};
        local.onThumbnail({media::DesktopCaptureKind::Window, 42}, image);
        QCOMPARE(changed.count(), 1);
        const auto url = targets->index(1).data(CaptureTargets::ThumbnailRole).toString();
        QVERIFY2(url.startsWith(QStringLiteral("image://thumbs/")), qPrintable(url));
        QCOMPARE(targets->index(0).data(CaptureTargets::ThumbnailRole).toString(), QString());
        ThumbnailProvider provider(targets->thumbnails());
        QSize size;
        const auto stored = provider.requestImage(url.mid(QStringLiteral("image://thumbs/").size()), &size, {});
        QCOMPARE(size, QSize(2, 3));
        QCOMPARE(stored.pixelColor(0, 0).red(), 0x80);
    }

    void aShareWithoutACallSaysSo() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy finished(&local, &LocalMedia::sharingStartFinished);
        QSignalSpy failed(&local, &LocalMedia::failed);

        local.startSharing(0, 1280, 720, 30, 1);
        QCOMPARE(finished.count(), 0);
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(!finished.at(0).at(0).toBool());
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).value<Failure>(), Failure::ShareStart);

        local.onTargetsListed(twoScreens().first, twoScreens().second);
        local.startSharing(1, 1280, 720, 30, 3);
        QTRY_COMPARE(finished.count(), 2);
        QVERIFY(!finished.at(1).at(0).toBool());
        QCOMPARE(failed.count(), 2);
        QCOMPARE(failed.at(1).at(0).value<Failure>(), Failure::ShareStart);
        QVERIFY(!local.sharing());

        local.startSharing(1, 1280, 720, 30, 99);
        QTRY_COMPARE(finished.count(), 3);
        QCOMPARE(failed.count(), 3);
    }

    void onlyTheLatestSharingAnswerIsRelayed() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy finished(&local, &LocalMedia::sharingStartFinished);
        QSignalSpy failed(&local, &LocalMedia::failed);
        local.onTargetsListed(twoScreens().first, twoScreens().second);

        local.startSharing(0, 1280, 720, 30, 1);
        local.finishSharingStart(1, media::StartResult::Overtaken);
        QCOMPARE(finished.count(), 1);
        QVERIFY(!finished.at(0).at(0).toBool());
        QCOMPARE(failed.count(), 0);
        local.startSharing(0, 1280, 720, 30, 1);
        local.finishSharingStart(1, media::StartResult::Started);
        QCOMPARE(finished.count(), 1);
        local.finishSharingStart(2, media::StartResult::Started);
        QCOMPARE(finished.count(), 2);
        QVERIFY(finished.at(1).at(0).toBool());
        QCOMPARE(failed.count(), 0);
        local.startSharing(1, 1280, 720, 30, 0);
        local.finishSharingStart(3, media::StartResult::StartedWithoutAudio);
        QCOMPARE(finished.count(), 3);
        QVERIFY(finished.at(2).at(0).toBool());
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).value<Failure>(), Failure::ShareAudio);
        QVERIFY(!LocalMedia::failureNotice(Failure::ShareAudio, {}).isEmpty());
        QCOMPARE(local.sharingSource(), QStringLiteral("Editor"));
        QCoreApplication::processEvents();
        QCOMPARE(finished.count(), 3);
        QCOMPARE(failed.count(), 1);
    }

    void updatingAnEndedShareDoesNotStartItOrSaveTheDraft() {
        Harness harness;
        LocalMedia& local = *harness.local;
        local.onTargetsListed(twoScreens().first, twoScreens().second);
        const auto resolution = local.screenResolution();
        const auto fps = local.screenFps();
        QSignalSpy finished(&local, &LocalMedia::sharingStartFinished);
        QSignalSpy failed(&local, &LocalMedia::failed);

        local.updateSharing(1, 640, 360, 30, 1);
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(!finished.at(0).at(0).toBool());
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).value<Failure>(), Failure::ShareUpdate);
        QVERIFY(!local.sharing());
        QCOMPARE(local.sharingTarget(), -1);
        QCOMPARE(local.sharingAudioTarget(), -1);
        QCOMPARE(local.screenResolution(), resolution);
        QCOMPARE(local.screenFps(), fps);
        QCOMPARE(local.sharingResolution(), resolution);
        QCOMPARE(local.sharingFps(), fps);
        QVERIFY(!LocalMedia::failureNotice(Failure::ShareUpdate, {}).isEmpty());
    }

    void stoppingSharingDiscardsItsPendingAnswer() {
        Harness harness;
        LocalMedia& local = *harness.local;
        local.onTargetsListed(twoScreens().first, twoScreens().second);
        QSignalSpy finished(&local, &LocalMedia::sharingStartFinished);
        QSignalSpy failed(&local, &LocalMedia::failed);
        local.startSharing(0, 1280, 720, 30, 1);
        local.stopSharing();
        local.finishSharingStart(1, media::StartResult::Started);
        QCoreApplication::processEvents();
        QCOMPARE(finished.count(), 0);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(local.sharingSource(), QString());
    }

    void theDefaultFrameRateIsTheCores() {
        Harness harness;
        QCOMPARE(harness.local->defaultScreenFps(), media::kDefaultScreenFps);
        harness.context.sharing().set_default_fps(30);
        QCOMPARE(harness.local->property("defaultScreenFps").toInt(), 30);
    }

    void teardownBeforeDeferredCameraRefresh() {
        Harness harness;
        harness.local.reset();
        // Exercise the deferred camera refresh after teardown to catch use-after-free crashes.
        QTest::qWait(150);
    }

    void theChosenCameraIsTheCoresAndStored() {
        Harness harness;
        LocalMedia& local = *harness.local;
        // Device enumeration emits both signals. Only a choice emits the singular signal alone.
        QSignalSpy devices(&local, &LocalMedia::cameraDevicesChanged);
        QSignalSpy device(&local, &LocalMedia::cameraDeviceChanged);
        QVERIFY(local.setProperty("cameraDevice", QStringLiteral("cam-x")));
        QTRY_COMPARE(device.count() - devices.count(), 1);
        QCOMPARE(harness.context.camera().device(), std::string("cam-x"));
        QCOMPARE(video_settings_store::loadCameraDevice(), QStringLiteral("cam-x"));
        QCOMPARE(local.property("cameraDevices").toList().size(), local.cameraDevices().size());

        local.setCameraDevice(QStringLiteral("cam-x"));
        QTRY_COMPARE(device.count() - devices.count(), 2);
        QCOMPARE(video_settings_store::loadCameraDevice(), QStringLiteral("cam-x"));
    }

    void aCameraStartWithoutACallSaysSo() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy failed(&local, &LocalMedia::failed);
        QSignalSpy changed(&local, &LocalMedia::cameraChanged);
        local.startCamera();
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).value<Failure>(), Failure::CameraStart);
        QVERIFY(!local.cameraOn());
        QCOMPARE(changed.count(), 0);
    }

    void aFailingPreviewIsTheCamerasState() {
        Harness harness;
        LocalMedia& local = *harness.local;
        auto& camera = harness.context.camera();
        struct Opened final : media::CameraSource {
            void open(uint64_t opening, const std::string&) override { last = opening; }
            void close() override {}
            std::atomic<uint64_t> last = 0;
        } source;
        camera.set_source(&source);
        QSignalSpy changed(&local, &LocalMedia::cameraChanged);
        QSignalSpy failed(&local, &LocalMedia::failed);
        QCOMPARE(local.property("cameraState").value<QmlCameraState::Value>(), QmlCameraState::Off);

        local.openCameraPreview();
        QTRY_COMPARE(local.cameraState(), QmlCameraState::Previewing);
        QTRY_VERIFY(source.last != 0);
        camera.source_failed(source.last, media::CameraFailure::Permission);
        QTRY_COMPARE(local.cameraState(), QmlCameraState::Failed);
        QCOMPARE(local.property("cameraFailure").toString(), QStringLiteral("permission"));
        QTRY_COMPARE(changed.count(), 2);
        QCOMPARE(failed.count(), 0);

        local.closeCameraPreview();
        QTRY_COMPARE(local.cameraState(), QmlCameraState::Off);
        QCOMPARE(local.cameraFailure(), QString());
        camera.set_source(nullptr);
    }

    void aCameraThatFailsWhileSentIsANotice() {
        Harness harness;
        LocalMedia& local = *harness.local;
        QSignalSpy failed(&local, &LocalMedia::failed);

        local.cameraFailed(media::CameraFailure::Permission, media::CameraState::State::Previewing);
        QCOMPARE(failed.count(), 0);

        local.cameraFailed(media::CameraFailure::Device, media::CameraState::State::Sending);
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).value<Failure>(), Failure::CameraStopped);
        QCOMPARE(failed.at(0).at(1).toString(), QStringLiteral("device"));
    }

    void aDecodedFrameIsWrappedWithoutCopyingAndKeepsItsColour() {
        std::vector<uint8_t> y(16 * 4, 1);
        std::vector<uint8_t> u(8 * 2, 2);
        std::vector<uint8_t> v(8 * 2, 3);
        auto owner = std::make_shared<int>(0);
        media::DecodedVideoFrameView view{.y = y.data(),
                                          .u = u.data(),
                                          .v = v.data(),
                                          .y_stride = 16,
                                          .u_stride = 8,
                                          .v_stride = 8,
                                          .width = 16,
                                          .height = 4,
                                          .color = media::VideoColor::Bt601Full,
                                          .keep_alive = owner};
        QVideoFrame frame = VideoSinks::wrap(view);
        view.keep_alive.reset();
        QCOMPARE(owner.use_count(), 2);
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(static_cast<const void*>(frame.bits(0)), static_cast<const void*>(y.data()));
        QCOMPARE(static_cast<const void*>(frame.bits(1)), static_cast<const void*>(u.data()));
        QCOMPARE(static_cast<const void*>(frame.bits(2)), static_cast<const void*>(v.data()));
        QCOMPARE(frame.bytesPerLine(1), 8);
        frame.unmap();
        QVERIFY(!frame.map(QVideoFrame::WriteOnly));
        QCOMPARE(frame.surfaceFormat().colorSpace(), QVideoFrameFormat::ColorSpace_BT601);
        QCOMPARE(frame.surfaceFormat().colorRange(), QVideoFrameFormat::ColorRange_Full);
        QCOMPARE(frame.surfaceFormat().pixelFormat(), QVideoFrameFormat::Format_YUV420P);
        frame = QVideoFrame();
        QCOMPARE(owner.use_count(), 1);
    }

    void aFrameWithoutKeepAliveIsCopiedAndDefaultsToBt709Limited() {
        std::vector<uint8_t> y(16 * 4, 9);
        std::vector<uint8_t> u(8 * 2, 8);
        std::vector<uint8_t> v(8 * 2, 7);
        QVideoFrame frame = VideoSinks::wrap(media::DecodedVideoFrameView{.y = y.data(),
                                                                          .u = u.data(),
                                                                          .v = v.data(),
                                                                          .y_stride = 16,
                                                                          .u_stride = 8,
                                                                          .v_stride = 8,
                                                                          .width = 16,
                                                                          .height = 4});
        y.assign(y.size(), 0);
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(frame.bits(0)[0], uchar(9));
        QCOMPARE(frame.bits(2)[0], uchar(7));
        frame.unmap();
        QCOMPARE(frame.surfaceFormat().colorSpace(), QVideoFrameFormat::ColorSpace_BT709);
        QCOMPARE(frame.surfaceFormat().colorRange(), QVideoFrameFormat::ColorRange_Video);
    }

    void anNv12FrameKeepsItsPlanesAndOwnerWithoutConversion() {
        auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 4 + 16 * 2, 150);
        for (size_t i = 16 * 4; i < pixels->size(); i += 2) {
            (*pixels)[i] = 44;
            (*pixels)[i + 1] = 21;
        }
        media::DecodedVideoFrameView view{
            .y = pixels->data(),
            .u = pixels->data() + 16 * 4,
            .y_stride = 16,
            .u_stride = 16,
            .width = 16,
            .height = 4,
            .color = media::VideoColor::Bt601Full,
            .format = media::DecodedVideoFormat::Nv12,
            .keep_alive = pixels,
        };
        QVideoFrame frame = VideoSinks::wrap(view);
        view.keep_alive.reset();
        QCOMPARE(pixels.use_count(), 2);
        QCOMPARE(frame.surfaceFormat().pixelFormat(), QVideoFrameFormat::Format_NV12);
        QCOMPARE(frame.surfaceFormat().colorSpace(), QVideoFrameFormat::ColorSpace_BT601);
        QCOMPARE(frame.surfaceFormat().colorRange(), QVideoFrameFormat::ColorRange_Full);
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(frame.planeCount(), 2);
        QCOMPARE(static_cast<const void*>(frame.bits(0)), static_cast<const void*>(view.y));
        QCOMPARE(static_cast<const void*>(frame.bits(1)), static_cast<const void*>(view.u));
        QCOMPARE(frame.bytesPerLine(1), 16);
        QCOMPARE(frame.bits(1)[0], uchar(44));
        QCOMPARE(frame.bits(1)[1], uchar(21));
        frame.unmap();
        QVERIFY(!frame.map(QVideoFrame::WriteOnly));
        const auto image = frame.toImage();
        QVERIFY(!image.isNull());
        const auto color = image.pixelColor(8, 2);
        QVERIFY(color.green() > 220);
        QVERIFY(color.red() < 30);
        QVERIFY(color.blue() < 30);
        frame = {};
        QCOMPARE(pixels.use_count(), 1);
    }

    void anUnownedNv12FrameCopiesPaddedPlanesAndOddDimensions() {
        std::vector<uint8_t> y(12 * 3, 99);
        std::vector<uint8_t> uv(14 * 2, 0);
        for (int row = 0; row < 2; ++row) {
            for (int x = 0; x < 10; x += 2) {
                uv[row * 14 + x] = 71;
                uv[row * 14 + x + 1] = 181;
            }
        }
        QVideoFrame frame = VideoSinks::wrap(media::DecodedVideoFrameView{
            .y = y.data(),
            .u = uv.data(),
            .y_stride = 12,
            .u_stride = 14,
            .width = 9,
            .height = 3,
            .format = media::DecodedVideoFormat::Nv12,
            .keep_alive = {},
        });
        y.assign(y.size(), 0);
        uv.assign(uv.size(), 0);
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(frame.planeCount(), 2);
        QCOMPARE(frame.bytesPerLine(0), 9);
        QCOMPARE(frame.bytesPerLine(1), 10);
        QCOMPARE(frame.bits(0)[2 * 9 + 8], uchar(99));
        QCOMPARE(frame.bits(1)[10 + 8], uchar(71));
        QCOMPARE(frame.bits(1)[10 + 9], uchar(181));
        frame.unmap();
    }

    void aDesktopPreviewKeepsRgbPixelsAndIgnoresTheUndefinedAlphaByte() {
        auto pixels = std::make_shared<std::vector<uint8_t>>(16 * 4 * 4, 37);
        media::BgraVideoFrameView view{.data = pixels->data(),
                                       .stride = 16 * 4,
                                       .width = 16,
                                       .height = 4,
                                       .keep_alive = pixels};
        QVideoFrame frame = VideoSinks::wrap(view);
        view.keep_alive.reset();
        QCOMPARE(pixels.use_count(), 2);
        QCOMPARE(frame.surfaceFormat().pixelFormat(), QVideoFrameFormat::Format_BGRX8888);
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(static_cast<const void*>(frame.bits(0)), static_cast<const void*>(pixels->data()));
        QCOMPARE(frame.bytesPerLine(0), 64);
        frame.unmap();
        QVERIFY(!frame.map(QVideoFrame::WriteOnly));
        frame = {};
        QCOMPARE(pixels.use_count(), 1);

        view.keep_alive.reset();
        frame = VideoSinks::wrap(view);
        pixels->assign(pixels->size(), 0);
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(frame.bits(0)[0], uchar(37));
        frame.unmap();
    }

    void aGpuFrameIsAnEvenNv12TextureCroppedToItsPicture() {
        auto gpu = std::make_shared<const FakeFrame>(QSize(1366, 768), 63, 102, 240);
        QVideoFrame frame = VideoSinks::wrap(media::GpuVideoFrameView{.frame = gpu,
                                                                      .width = 1365,
                                                                      .height = 767,
                                                                      .encoded_width = 1365,
                                                                      .encoded_height = 767,
                                                                      .color = media::VideoColor::Bt601Full});
        QCOMPARE(gpu.use_count(), 2);
        QCOMPARE(frame.handleType(), QVideoFrame::RhiTextureHandle);
        QCOMPARE(frame.surfaceFormat().pixelFormat(), QVideoFrameFormat::Format_NV12);
        QCOMPARE(frame.size(), QSize(1366, 768));
        QCOMPARE(frame.surfaceFormat().viewport(), QRect(0, 0, 1365, 767));
        QCOMPARE(frame.surfaceFormat().colorSpace(), QVideoFrameFormat::ColorSpace_BT601);
        QCOMPARE(frame.surfaceFormat().colorTransfer(), QVideoFrameFormat::ColorTransfer_BT601);
        QCOMPARE(frame.surfaceFormat().colorRange(), QVideoFrameFormat::ColorRange_Full);
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(frame.planeCount(), 2);
        QCOMPARE(static_cast<const void*>(frame.bits(0)), static_cast<const void*>(gpu->pixels()));
        QCOMPARE(frame.bytesPerLine(0), 1366);
        QCOMPARE(frame.bytesPerLine(1), 1366);
        QCOMPARE(frame.bits(0)[0], uchar(63));
        QCOMPARE(frame.bits(1)[0], uchar(102));
        QCOMPARE(frame.bits(1)[1], uchar(240));
        QCOMPARE(gpu->pixelOwners(), 2);
        frame.unmap();
        QCOMPARE(gpu->pixelOwners(), 1);
        QVERIFY(!frame.map(QVideoFrame::WriteOnly));
        frame = {};
        QCOMPARE(gpu.use_count(), 1);
    }

    void aGpuFrameBecomesAnImageThroughItsReadBack() {
        const QVideoFrame frame = VideoSinks::wrap(
            media::GpuVideoFrameView{.frame = std::make_shared<const FakeFrame>(QSize(64, 32), 63, 102, 240),
                                     .width = 64,
                                     .height = 32,
                                     .color = media::VideoColor::Bt709Limited});
        const QImage image = frame.toImage();
        QCOMPARE(image.size(), QSize(64, 32));
        const QColor colour = image.pixelColor(32, 16);
        QVERIFY2(colour.red() > 200 && colour.green() < 40 && colour.blue() < 40, qPrintable(colour.name()));
    }

    void aGpuFrameReachesItsSinks() {
        VideoSinks sinks;
        QVideoSink sink;
        sinks.registerSink(QStringLiteral("u:1"), &sink);
        sinks.show(QStringLiteral("u:1"),
                   media::VideoFrameView{media::GpuVideoFrameView{
                       .frame = std::make_shared<const FakeFrame>(QSize(640, 360), 16, 128, 128),
                       .width = 640,
                       .height = 360}});
        QCOMPARE(sink.videoSize(), QSize(640, 360));
        QCOMPARE(sink.videoFrame().handleType(), QVideoFrame::RhiTextureHandle);
    }

    void queuedFramesRespectBorrowedPixelsAndLocalPreviewLeases() {
        VideoSinks sinks;
        const QString id = QStringLiteral("u:1");
        QVideoSink first, second;
        sinks.registerSink(id, &first);
        sinks.registerSink(id, &second);
        connect(&first, &QVideoSink::videoFrameChanged, this, [&] { sinks.unregisterSink(id, &second); });
        std::vector<uint8_t> pixels(64, 37);
        const media::BgraVideoFrameView view{.data = pixels.data(),
                                             .stride = 16,
                                             .width = 4,
                                             .height = 4,
                                             .keep_alive = {}};
        const auto queue = [&] { std::jthread([&] { sinks.show(id, media::VideoFrameView{view}); }).join(); };
        queue();
        pixels[0] = 77;
        QCoreApplication::sendPostedEvents(&sinks, QEvent::MetaCall);
        QVERIFY(!second.videoFrame().isValid());
        auto frame = first.videoFrame();
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(frame.bits(0)[0], uchar(37));
        frame.unmap();

        queue();
        pixels[0] = 99;
        sinks.hold(id, view);
        QCoreApplication::sendPostedEvents(&sinks, QEvent::MetaCall);
        frame = first.videoFrame();
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        QCOMPARE(frame.bits(0)[0], uchar(99));
        frame.unmap();
    }

    void aStalledUiRetainsOnlyTheLatestFrameOfEachStream() {
        VideoSinks sinks;
        const QString firstId = QStringLiteral("u:1");
        const QString secondId = QStringLiteral("u:2");
        QVideoSink first, second;
        sinks.registerSink(firstId, &first);
        sinks.registerSink(secondId, &second);
        QSignalSpy firstFrames(&first, &QVideoSink::videoFrameChanged);
        QSignalSpy secondFrames(&second, &QVideoSink::videoFrameChanged);
        auto submit = [&](const QString& id, int width) {
            auto frame = std::make_shared<const FakeFrame>(QSize(width, 32), 16, 128, 128);
            sinks.show(id,
                       media::VideoFrameView{media::GpuVideoFrameView{.frame = frame, .width = width, .height = 32}});
            return std::weak_ptr<const FakeFrame>(frame);
        };
        std::weak_ptr<const FakeFrame> discarded, latest, other;
        std::jthread([&] {
            discarded = submit(firstId, 64);
            other = submit(secondId, 96);
            latest = submit(firstId, 128);
        }).join();
        QVERIFY(discarded.expired());
        QVERIFY(!latest.expired());
        QVERIFY(!other.expired());
        QCOMPARE(firstFrames.size(), 0);
        QCOMPARE(secondFrames.size(), 0);

        QCoreApplication::sendPostedEvents(&sinks, QEvent::MetaCall);
        QCOMPARE(firstFrames.size(), 1);
        QCOMPARE(secondFrames.size(), 1);
        QCOMPARE(first.videoSize(), QSize(128, 32));
        QCOMPARE(second.videoSize(), QSize(96, 32));

        std::weak_ptr<const FakeFrame> ended, removed;
        std::jthread([&] {
            ended = submit(firstId, 64);
            sinks.show(firstId, QVideoFrame());
            removed = submit(secondId, 128);
        }).join();
        sinks.unregisterSink(secondId, &second);
        sinks.registerSink(secondId, &second);
        QVERIFY(ended.expired());
        QVERIFY(removed.expired());
        QCoreApplication::sendPostedEvents(&sinks, QEvent::MetaCall);
        QVERIFY(!first.videoFrame().isValid());
        QVERIFY(!second.videoFrame().isValid());
        QCOMPARE(firstFrames.size(), 2);
        QCOMPARE(secondFrames.size(), 2);
    }
};

QTEST_MAIN(TestLocalMedia)
#include "test_local_media.moc"
