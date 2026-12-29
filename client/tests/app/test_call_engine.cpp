#include "app/AppConfig.h"
#include "call/state.hpp"
#include "calls/CallEngine.h"
#include "media/AudioEngine.h"
#include "media/LocalMedia.h"
#include "storage/AudioSettingsStore.h"
#include "storage/VideoSettingsStore.h"

#include <QCameraDevice>
#include <QCoreApplication>
#include <QMediaDevices>
#include <QQuickWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <variant>

using ConnectionId = driscord::media::Kind;
using Failure = LocalMedia::Failure;

class TestCallEngine : public QObject {
    Q_OBJECT

    QTemporaryDir m_settingsRoot;

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("call-engine-test");
        QVERIFY(m_settingsRoot.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsRoot.filePath("user"));
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsRoot.filePath("system"));
    }

    void init() { clearSettings(); }
    void cleanup() { clearSettings(); }

    void theStoredSettingsAreTheCoresFromTheStart() {
        driscord::media::AudioSettings stored;
        stored.input_device = "usb-mic";
        stored.master_volume = 0.5f;
        audio_settings_store::save(stored);
        video_settings_store::saveWindowCaptureMethod(driscord::media::WindowCaptureMethod::Gdi);
        video_settings_store::saveBitrateMode(driscord::media::VideoBitrateMode::Static);
        video_settings_store::saveVideoEncoder(QStringLiteral("mf:123"));
        video_settings_store::saveScreenEncoder(driscord::media::ScreenEncoder::HybridTile);

        CallEngine engine{AppConfig{}};
        QCOMPARE(engine.audio()->masterVolume(), 0.5);
        QCOMPARE(engine.media()->windowCaptureMethod(), QStringLiteral("gdi"));
        QCOMPARE(engine.media()->bitrateMode(), QmlVideoBitrateMode::Static);
        QCOMPARE(engine.media()->videoEncoder(), QStringLiteral("mf:123"));
        QCOMPARE(engine.media()->screenEncoder(),
                 engine.media()->screenH264Available() ? QmlScreenEncoder::HybridTile : QmlScreenEncoder::Automatic);
        QCOMPARE(video_settings_store::loadScreenEncoder(), driscord::media::ScreenEncoder::HybridTile);
        QCOMPARE(engine.media()->defaultScreenFps(), AppConfig{}.screenFps);
    }

    void volumesAreKeptPerParticipantAndKind() {
        CallEngine engine{AppConfig{}};
        const auto key = QStringLiteral("u:7");
        engine.setVolume(key, ConnectionId::Voice, 0.5F);
        engine.setMuted(key, ConnectionId::Screen, true);
        QCOMPARE(engine.volume(key, ConnectionId::Voice), 0.5F);
        QCOMPARE(engine.volume(key, ConnectionId::Screen), 1.0F);
        QVERIFY(engine.muted(key, ConnectionId::Screen));
        QVERIFY(!engine.muted(key, ConnectionId::Voice));
        QCOMPARE(engine.volume(key, ConnectionId::Camera), 1.0F);
        QVERIFY(!engine.muted(key, ConnectionId::Camera));
        QVERIFY(engine.screenStats(key) == driscord::media::ScreenStreamStats{});
    }

    void screenFrameRateFallsBackToConfigUntilAChoiceIsSaved() {
        AppConfig config;
        config.screenFps = 120;
        {
            CallEngine engine{config};
            QCOMPARE(engine.media()->defaultScreenFps(), 120);
            QCOMPARE(engine.media()->screenFps(), 120);
            engine.media()->setScreenFps(30);
            engine.media()->setScreenResolution(QSize(1920, 1080));
        }
        CallEngine reopened{config};
        QCOMPARE(reopened.media()->defaultScreenFps(), 120);
        QCOMPARE(reopened.media()->screenFps(), 30);
        QCOMPARE(reopened.media()->screenResolution(), QSize(1920, 1080));
    }

    void explicitlyChoosingTheDefaultFrameRatePersistsIt() {
        AppConfig config;
        config.screenFps = 60;
        {
            CallEngine engine{config};
            QSignalSpy changed(engine.media(), &LocalMedia::screenFpsChanged);
            engine.media()->setScreenFps(60);
            QCOMPARE(changed.count(), 0);
        }
        config.screenFps = 120;
        CallEngine reopened{config};
        QCOMPARE(reopened.media()->screenFps(), 60);
    }

    void participantSoundSettingsSurviveAnEngineRestart() {
        const auto first = QStringLiteral("u:7");
        const auto second = QStringLiteral("u:8");
        {
            CallEngine engine{AppConfig{}};
            engine.setVolume(first, ConnectionId::Voice, 0.5F);
            engine.setVolume(first, ConnectionId::Screen, 1.5F);
            engine.setMuted(first, ConnectionId::Voice, true);
            engine.setVolume(second, ConnectionId::Voice, 1.75F);
            engine.setVolume(second, ConnectionId::Screen, 0.25F);
            engine.setMuted(second, ConnectionId::Screen, true);
            // Debounced writes commit asynchronously after the timer elapses.
            QTRY_VERIFY([&] {
                driscord::call::PeerSound saved;
                audio_settings_store::loadPeers(saved);
                return saved.volume(first.toStdString(), ConnectionId::Voice) == 0.5F &&
                       saved.volume(first.toStdString(), ConnectionId::Screen) == 1.5F &&
                       saved.muted(first.toStdString(), ConnectionId::Voice) &&
                       saved.muted(second.toStdString(), ConnectionId::Screen);
            }());
        }
        {
            CallEngine engine{AppConfig{}};
            QCOMPARE(engine.volume(first, ConnectionId::Voice), 0.5F);
            QCOMPARE(engine.volume(first, ConnectionId::Screen), 1.5F);
            QVERIFY(engine.muted(first, ConnectionId::Voice));
            QVERIFY(!engine.muted(first, ConnectionId::Screen));
            QCOMPARE(engine.volume(second, ConnectionId::Voice), 1.75F);
            QCOMPARE(engine.volume(second, ConnectionId::Screen), 0.25F);
            QVERIFY(!engine.muted(second, ConnectionId::Voice));
            QVERIFY(engine.muted(second, ConnectionId::Screen));
            QCOMPARE(engine.volume(QStringLiteral("u:9"), ConnectionId::Voice), 1.0F);
            QCOMPARE(engine.volume(QStringLiteral("u:9"), ConnectionId::Screen), 1.0F);
            engine.setVolume(first, ConnectionId::Voice, 1.0F);
            engine.setMuted(first, ConnectionId::Voice, false);
            engine.setVolume(second, ConnectionId::Screen, 1.0F);
            engine.setMuted(second, ConnectionId::Screen, false);
        }
        CallEngine engine{AppConfig{}};
        QCOMPARE(engine.volume(first, ConnectionId::Voice), 1.0F);
        QVERIFY(!engine.muted(first, ConnectionId::Voice));
        QCOMPARE(engine.volume(first, ConnectionId::Screen), 1.5F);
        QCOMPARE(engine.volume(second, ConnectionId::Screen), 1.0F);
        QVERIFY(!engine.muted(second, ConnectionId::Screen));
        QCOMPARE(engine.volume(second, ConnectionId::Voice), 1.75F);
    }

    void participantSoundSettingsSurviveChannelChanges() {
        CallEngine engine{AppConfig{}};
        const auto key = QStringLiteral("u:7");
        engine.setVolume(key, ConnectionId::Voice, 0.5F);
        engine.setVolume(key, ConnectionId::Screen, 1.5F);
        engine.setMuted(key, ConnectionId::Voice, true);
        engine.setMuted(key, ConnectionId::Screen, true);
        QSignalSpy tokens(&engine, &CallBackend::tokenNeeded);
        const handlers::User user{.id = handlers::UserId{42}, .username = handlers::Username{"alice"}};
        const auto first = engine.join(handlers::ServerId{1}, handlers::ChannelId{10}, user);
        QTRY_COMPARE(tokens.count(), 1);
        engine.leave(first);
        const auto second = engine.join(handlers::ServerId{2}, handlers::ChannelId{11}, user);
        QTRY_COMPARE(tokens.count(), 2);
        QCOMPARE(engine.volume(key, ConnectionId::Voice), 0.5F);
        QCOMPARE(engine.volume(key, ConnectionId::Screen), 1.5F);
        QVERIFY(engine.muted(key, ConnectionId::Voice));
        QVERIFY(engine.muted(key, ConnectionId::Screen));
        engine.leave(second);
    }

    void aCallsEventsComeInOrder() {
        CallEngine engine{AppConfig{}};
        QList<std::pair<driscord::call::CallId, QString>> order;
        QList<driscord::call::Phase> phases;
        QList<handlers::ChannelId> channels;
        QList<driscord::api::Freshness> freshness;
        connect(&engine,
                &CallBackend::stateChanged,
                this,
                [&](driscord::call::CallId call,
                    const driscord::call::Phase& phase,
                    handlers::ServerId,
                    handlers::ChannelId channel,
                    std::optional<int64_t>) {
                    order.append({call, QStringLiteral("state")});
                    phases.append(phase);
                    channels.append(channel);
                });
        connect(&engine,
                &CallBackend::tokenNeeded,
                this,
                [&](driscord::call::CallId call, uint64_t, driscord::api::Freshness value) {
                    order.append({call, QStringLiteral("token")});
                    freshness.append(value);
                });

        const auto first = engine.join(handlers::ServerId{1},
                                       handlers::ChannelId{10},
                                       {.id = handlers::UserId{42}, .username = handlers::Username{"alice"}});
        QTRY_COMPARE(order.size(), 2);
        QCOMPARE(order.at(0), std::make_pair(first, QStringLiteral("state")));
        QVERIFY(std::holds_alternative<driscord::call::Connecting>(phases.at(0)));
        QCOMPARE(channels.at(0).value, int64_t(10));
        QCOMPARE(order.at(1), std::make_pair(first, QStringLiteral("token")));
        QVERIFY(freshness.at(0) == driscord::api::Freshness::Fresh);

        order.clear();
        phases.clear();
        engine.leave(first);
        const auto second = engine.join(handlers::ServerId{1},
                                        handlers::ChannelId{11},
                                        {.id = handlers::UserId{42}, .username = handlers::Username{"alice"}});
        QVERIFY(second != first);
        QTRY_COMPARE(order.size(), 3);
        QCOMPARE(order.at(0), std::make_pair(first, QStringLiteral("state")));
        QVERIFY(std::holds_alternative<driscord::call::Ended>(phases.at(0)));
        QCOMPARE(order.at(1), std::make_pair(second, QStringLiteral("state")));
        QCOMPARE(order.at(2), std::make_pair(second, QStringLiteral("token")));

        order.clear();
        phases.clear();
        engine.leave(second);
        QTRY_COMPARE(order.size(), 1);
        QCOMPARE(order.at(0), std::make_pair(second, QStringLiteral("state")));
        QVERIFY(std::holds_alternative<driscord::call::Ended>(phases.at(0)));
    }

    void aFailingCameraIsTheDialogsOrTheCalls() {
        if (!QMediaDevices::videoInputs().isEmpty())
            QSKIP("A camera is attached: the test would open it");
        CallEngine engine{AppConfig{}};
        LocalMedia& media = *engine.media();
        QSignalSpy failed(&media, &LocalMedia::failed);

        media.openCameraPreview();
        QTRY_COMPARE(media.cameraState(), QmlCameraState::Failed);
        QCOMPARE(media.cameraFailure(), QStringLiteral("none"));
        media.closeCameraPreview();
        QTRY_COMPARE(media.cameraState(), QmlCameraState::Off);
        QCOMPARE(media.cameraFailure(), QString());
        QTest::qWait(50);
        QCOMPARE(failed.count(), 0);

        media.startCamera();
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).value<Failure>(), Failure::CameraStart);
        QTest::qWait(100);
        QCOMPARE(media.cameraState(), QmlCameraState::Off);
        QVERIFY(!media.cameraOn());
        QCOMPARE(failed.count(), 1);
    }

    void soundboardOperationsAfterShutdownAreSafe() {
        CallEngine engine{AppConfig{}};
        engine.shutdown();
        engine.shutdown();
        engine.playSoundboard({100, -100, 50}, 0.5f);
        engine.setSoundboardVolume(0.25f);
        engine.stopSoundboard();
    }

    void renderAdapterWatcherTearsDownSafelyWithoutPostShutdownDelivery() {
        QQuickWindow window;
        {
            CallEngine engine{AppConfig{}};
            engine.watchRenderAdapter(window);
            engine.shutdown();
            // Calling watchRenderAdapter after shutdown is a safe no-op.
            engine.watchRenderAdapter(window);
            // Emitting sceneGraphInitialized after shutdown must not touch the torn-down controller.
            QMetaObject::invokeMethod(&window, "sceneGraphInitialized", Qt::DirectConnection);
            QCoreApplication::processEvents();
        }
        // Emitting sceneGraphInitialized after CallEngine destruction must also be safe.
        QMetaObject::invokeMethod(&window, "sceneGraphInitialized", Qt::DirectConnection);
        QCoreApplication::processEvents();
    }

private:
    static void clearSettings() {
        QSettings().remove(QStringLiteral("audio"));
        QSettings().remove(QStringLiteral("video"));
    }
};

QTEST_MAIN(TestCallEngine)
#include "test_call_engine.moc"
