#include "config.hpp"
#include "storage/ActivitySettingsStore.h"
#include "storage/AudioSettingsStore.h"
#include "storage/VideoSettingsStore.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <limits>

using driscord::call::PeerSound;
using driscord::media::AudioSettings;
using driscord::media::Kind;
using driscord::media::NoiseSuppression;
using driscord::media::WindowCaptureMethod;

Q_DECLARE_METATYPE(NoiseSuppression)

class TestSettingsStore : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QVERIFY(m_settingsDirectory.isValid());
        m_previousFormat = QSettings::defaultFormat();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDirectory.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsDirectory.path());
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("settings-store-test");
        QCOMPARE(QSettings().format(), QSettings::IniFormat);
        QVERIFY(QSettings().fileName().startsWith(m_settingsDirectory.path()));
    }

    void cleanupTestCase() { QSettings::setDefaultFormat(m_previousFormat); }

    void init() {
        QSettings().remove(QStringLiteral("audio"));
        QSettings().remove(QStringLiteral("video"));
        QSettings().remove(QStringLiteral("activities"));
    }

    void activitySettingsPersistAnOpaqueObjectPerApplication() {
        const auto settings =
            QJsonDocument::fromJson(
                R"({"layout":{"theme":"dark","columns":3},"items":[1,true,null],"appId":"application-data"})")
                .object();
        auto loaded = activity_settings_store::load(QStringLiteral("board"));
        QVERIFY(loaded);
        QVERIFY(loaded->isEmpty());
        QVERIFY(activity_settings_store::save(QStringLiteral("board"), settings));
        loaded = activity_settings_store::load(QStringLiteral("board"));
        QVERIFY(loaded);
        QCOMPARE(*loaded, settings);
        loaded = activity_settings_store::load(QStringLiteral("music"));
        QVERIFY(loaded);
        QVERIFY(loaded->isEmpty());
        const QJsonObject other{{QStringLiteral("enabled"), false}};
        QVERIFY(activity_settings_store::save(QStringLiteral("music"), other));
        QCOMPARE(*activity_settings_store::load(QStringLiteral("board")), settings);
        QCOMPARE(*activity_settings_store::load(QStringLiteral("music")), other);
        QVERIFY(activity_settings_store::save(QStringLiteral("board"), {}));
        QVERIFY(activity_settings_store::load(QStringLiteral("board"))->isEmpty());
        QCOMPARE(*activity_settings_store::load(QStringLiteral("music")), other);
    }

    void activitySettingsEncodeApplicationIdsWithoutSharingSettingsGroups() {
        const QJsonObject first{{QStringLiteral("first"), true}};
        const QJsonObject second{{QStringLiteral("second"), true}};
        QVERIFY(activity_settings_store::save(QStringLiteral("a/b"), first));
        QVERIFY(activity_settings_store::save(QStringLiteral("a"), second));
        QCOMPARE(*activity_settings_store::load(QStringLiteral("a/b")), first);
        QCOMPARE(*activity_settings_store::load(QStringLiteral("a")), second);
        QVERIFY(!activity_settings_store::save(QString{}, first));
        QVERIFY(!activity_settings_store::load(QString{}));
    }

    void invalidActivitySettingsDoNotReplaceTheLastSavedObject() {
        const auto appId = QStringLiteral("board");
        const QJsonObject previous{{QStringLiteral("saved"), true}};
        QVERIFY(activity_settings_store::save(appId, previous));
        QJsonObject invalid{
            {QStringLiteral("large"), QString(driscord::activity_config::kCommandBytes, QLatin1Char('x'))}};
        QVERIFY(!activity_settings_store::save(appId, invalid));
        QJsonObject deep;
        for (std::size_t depth = 0; depth <= driscord::activity_config::kJsonDepth; ++depth)
            deep = {{QStringLiteral("nested"), deep}};
        QVERIFY(!activity_settings_store::save(appId, deep));
        QJsonArray many;
        for (std::size_t node = 0; node < driscord::activity_config::kJsonNodes; ++node) many.append(0);
        QVERIFY(!activity_settings_store::save(appId, {{QStringLiteral("items"), many}}));
        QCOMPARE(*activity_settings_store::load(appId), previous);
    }

    void malformedStoredActivitySettingsReturnAnEmptyObject() {
        const auto appId = QStringLiteral("board");
        const auto key = QStringLiteral("activities/apps/626f617264/settings");
        for (const auto& json :
             {QByteArray("broken"),
              QByteArray("[]"),
              QByteArray("null"),
              QByteArray("{\"text\":\"") + QByteArray(driscord::activity_config::kCommandBytes, 'x') + "\"}"}) {
            QSettings().setValue(key, json);
            const auto loaded = activity_settings_store::load(appId);
            QVERIFY(loaded);
            QVERIFY(loaded->isEmpty());
        }
    }

    void audioDefaultsAreTheCores() { QCOMPARE(audio_settings_store::load(), AudioSettings{}); }

    void automaticActivityListeningIsOffByDefaultAndPersists() {
        QVERIFY(!audio_settings_store::activityAutoListen());
        audio_settings_store::saveActivityAutoListen(true);
        QSettings().sync();
        QVERIFY(audio_settings_store::activityAutoListen());
        audio_settings_store::saveActivityAutoListen(false);
        QVERIFY(!audio_settings_store::activityAutoListen());
        QSettings().setValue(QStringLiteral("audio/activities/autoListen"), QStringLiteral("invalid"));
        QVERIFY(!audio_settings_store::activityAutoListen());
    }

    void ownVoicePreferencesRoundTripWithoutLosingMuteBeforeDeafen() {
        QCOMPARE(audio_settings_store::loadVoice(), driscord::media::VoicePreferences{});
        for (const bool muted : {false, true}) {
            for (const bool deafened : {false, true}) {
                const driscord::media::VoicePreferences preferences{.microphone_muted = muted, .deafened = deafened};
                audio_settings_store::saveVoice(preferences);
                QSettings().sync();
                QCOMPARE(audio_settings_store::loadVoice(), preferences);
                QCOMPARE(QSettings().value("audio/ownVoice/muted").toBool(), muted);
                QCOMPARE(QSettings().value("audio/ownVoice/deafened").toBool(), deafened);
            }
        }
    }

    void malformedOwnVoicePreferencesDefaultToActive() {
        QSettings stored;
        stored.setValue("audio/ownVoice/muted", QStringLiteral("broken"));
        stored.setValue("audio/ownVoice/deafened", 2);
        QCOMPARE(audio_settings_store::loadVoice(), driscord::media::VoicePreferences{});
    }

    void existingAudioSettingsDefaultNotificationsToFullVolume() {
        QSettings().setValue("audio/outputVolume", 0.25);
        const auto loaded = audio_settings_store::load();
        QCOMPARE(loaded.master_volume, 0.25f);
        QCOMPARE(loaded.notification_volume, 1.0f);
    }

    void audioSettingsRoundTrip() {
        AudioSettings settings;
        settings.input_device = "usb-mic";
        settings.output_device = "headphones";
        settings.master_volume = 0.5f;
        settings.notification_volume = 0.25f;
        settings.input_volume = 1.5f;
        settings.processing = {
            .echo_cancellation = false,
            .noise_suppression = NoiseSuppression::WebRtc,
            .auto_gain_control = false,
        };
        settings.input_sensitivity_dbfs = -30.0f;
        settings.rnnoise_threshold = 25.0f;
        audio_settings_store::save(settings);
        QCOMPARE(audio_settings_store::load(), settings);
    }

    void legacyDrispSettingsFallBackToDefaultDenoiserAndArePrunedOnSave() {
        for (const auto* legacyMode : {"krisp", "drisp"}) {
            QSettings stored;
            stored.clear();
            stored.setValue("audio/noiseSuppression", QString::fromLatin1(legacyMode));
            stored.setValue("audio/inputVolume", 0.5);
            stored.setValue("audio/echoCancellation", false);
            stored.setValue("audio/drisp/strength", 150.0);
            stored.setValue("audio/drisp/smoothingMs", 60);
            stored.setValue("audio/drisp/minimumGain", 10.0);
            stored.setValue("audio/drisp/gateMode", QStringLiteral("disabled"));
            stored.setValue("audio/drisp/gateHoldMs", 0);

            const auto loaded = audio_settings_store::load();
            QCOMPARE(loaded.processing.noise_suppression, AudioSettings{}.processing.noise_suppression);
            QCOMPARE(loaded.input_volume, 0.5f);
            QCOMPARE(loaded.processing.echo_cancellation, false);

            audio_settings_store::save(loaded);
            QCOMPARE(stored.value("audio/noiseSuppression").toString(), QStringLiteral("rnnoise"));
            QVERIFY(!stored.contains("audio/drisp/strength"));
            QVERIFY(!stored.contains("audio/drisp/smoothingMs"));
            QVERIFY(!stored.contains("audio/drisp/minimumGain"));
            QVERIFY(!stored.contains("audio/drisp/gateMode"));
            QVERIFY(!stored.contains("audio/drisp/gateHoldMs"));
        }
    }

    void audioSettingsKeepTheirKeys() {
        AudioSettings settings;
        settings.input_device = "usb-mic";
        settings.output_device = "headphones";
        settings.master_volume = 0.5f;
        settings.notification_volume = 0.25f;
        settings.input_volume = 1.5f;
        settings.processing.noise_suppression = NoiseSuppression::Off;
        settings.input_sensitivity_dbfs = -30.0f;
        settings.rnnoise_threshold = 25.0f;
        audio_settings_store::save(settings);

        const QSettings stored;
        QCOMPARE(stored.value("audio/inputDevice").toString(), QStringLiteral("usb-mic"));
        QCOMPARE(stored.value("audio/outputDevice").toString(), QStringLiteral("headphones"));
        QCOMPARE(stored.value("audio/outputVolume").toDouble(), 0.5);
        QCOMPARE(stored.value("audio/notificationVolume").toDouble(), 0.25);
        QCOMPARE(stored.value("audio/inputVolume").toDouble(), 1.5);
        QCOMPARE(stored.value("audio/echoCancellation").toBool(), true);
        QCOMPARE(stored.value("audio/noiseSuppression").toString(), QStringLiteral("off"));
        QCOMPARE(stored.value("audio/autoGainControl").toBool(), true);
        QCOMPARE(stored.value("audio/inputSensitivity").toDouble(), -30.0);
        QCOMPARE(stored.value("audio/rnnoiseThreshold").toDouble(), 25.0);
    }

    void loadedAudioSettingsAreNormalized() {
        QSettings stored;
        stored.setValue("audio/inputDevice", QString());
        stored.setValue("audio/outputVolume", 3.0);
        stored.setValue("audio/notificationVolume", 9.0);
        stored.setValue("audio/inputVolume", -1.0);
        stored.setValue("audio/inputSensitivity", 12.0);
        stored.setValue("audio/rnnoiseThreshold", 150.0);
        const auto loaded = audio_settings_store::load();
        QCOMPARE(loaded.input_device, AudioSettings{}.input_device);
        QCOMPARE(loaded.master_volume, driscord::media::kMaxGain);
        QCOMPARE(loaded.notification_volume, 1.0f);
        QCOMPARE(loaded.input_volume, 0.0f);
        QCOMPARE(loaded.input_sensitivity_dbfs, 0.0f);
        QCOMPARE(loaded.rnnoise_threshold, 100.0f);
    }

    void peersDefaultToFullVolumeAndUnmuted() {
        PeerSound sound;
        audio_settings_store::loadPeers(sound);
        const driscord::ParticipantKey key = handlers::UserId{7};
        QCOMPARE(sound.volume(key, Kind::Voice), 1.0f);
        QCOMPARE(sound.volume(key, Kind::Screen), 1.0f);
        QVERIFY(!sound.muted(key, Kind::Voice));
        QVERIFY(!sound.muted(key, Kind::Screen));
        QVERIFY(!sound.preferences_of(key));
    }

    void peerSettingsRoundTripPerUserAndKind() {
        const driscord::ParticipantKey first = handlers::UserId{7};
        const driscord::ParticipantKey second = handlers::UserId{42};
        audio_settings_store::savePeer(
            first,
            {.voice = {.volume = 0.25f, .muted = true}, .stream = {.volume = 1.75f, .muted = false}});
        audio_settings_store::savePeer(
            second,
            {.voice = {.volume = 0.75f, .muted = {}}, .stream = {.volume = {}, .muted = true}});
        QSettings().sync();

        PeerSound sound;
        audio_settings_store::loadPeers(sound);
        QCOMPARE(sound.volume(first, Kind::Voice), 0.25f);
        QCOMPARE(sound.volume(first, Kind::Screen), 1.75f);
        QVERIFY(sound.muted(first, Kind::Voice));
        QVERIFY(!sound.muted(first, Kind::Screen));
        QCOMPARE(sound.volume(second, Kind::Voice), 0.75f);
        QCOMPARE(sound.volume(second, Kind::Screen), 1.0f);
        QVERIFY(!sound.muted(second, Kind::Voice));
        QVERIFY(sound.muted(second, Kind::Screen));
        const auto firstPreferences = sound.preferences_of(first);
        const auto secondPreferences = sound.preferences_of(second);
        QVERIFY(firstPreferences);
        QVERIFY(secondPreferences);
        QVERIFY(firstPreferences->stream.muted.has_value());
        QVERIFY(!secondPreferences->voice.muted.has_value());
        QVERIFY(!secondPreferences->stream.volume.has_value());
        QVERIFY(!sound.preferences_of(handlers::UserId{99}));
    }

    void peerSettingsKeepExplicitDefaultsAndRemoveMissingFields() {
        const driscord::ParticipantKey key = handlers::UserId{7};
        audio_settings_store::savePeer(
            key,
            {.voice = {.volume = 0.25f, .muted = true}, .stream = {.volume = 0.5f, .muted = true}});
        audio_settings_store::savePeer(key, {.voice = {.volume = 1.0f, .muted = false}, .stream = {}});
        const QSettings stored;
        QVERIFY(stored.contains("audio/peers/u:7/voice/volume"));
        QVERIFY(stored.contains("audio/peers/u:7/voice/muted"));
        QVERIFY(!stored.contains("audio/peers/u:7/stream/volume"));
        QVERIFY(!stored.contains("audio/peers/u:7/stream/muted"));

        PeerSound sound;
        audio_settings_store::loadPeers(sound);
        const auto preferences = sound.preferences_of(key);
        QVERIFY(preferences);
        QVERIFY(preferences->voice.volume.has_value());
        QCOMPARE(*preferences->voice.volume, 1.0f);
        QVERIFY(preferences->voice.muted.has_value());
        QVERIFY(!*preferences->voice.muted);
        QVERIFY(!preferences->stream.volume.has_value());
        QVERIFY(!preferences->stream.muted.has_value());

        audio_settings_store::savePeer(key, {});
        PeerSound reset;
        audio_settings_store::loadPeers(reset);
        QVERIFY(!reset.preferences_of(key));
    }

    void peerVolumesClampGainsAndIgnoreMalformedValues() {
        QSettings stored;
        stored.setValue("audio/peers/u:7/voice/volume", -5.0);
        stored.setValue("audio/peers/u:7/stream/volume", 9.0);
        stored.setValue("audio/peers/u:8/voice/volume", QStringLiteral("broken"));
        stored.setValue("audio/peers/u:8/stream/volume", std::numeric_limits<double>::infinity());
        stored.setValue("audio/peers/u:9/voice/volume", std::numeric_limits<double>::quiet_NaN());
        stored.setValue("audio/peers/u:9/stream/volume", -std::numeric_limits<double>::infinity());
        stored.setValue("audio/peers/u:10/voice/volume", QStringLiteral("0.75"));
        stored.setValue("audio/peers/u:10/stream/volume", QString());
        stored.setValue("audio/peers/u:11/voice/volume", true);

        PeerSound sound;
        audio_settings_store::loadPeers(sound);
        QCOMPARE(sound.volume(std::string{"u:7"}, Kind::Voice), 0.0f);
        QCOMPARE(sound.volume(std::string{"u:7"}, Kind::Screen), driscord::media::kMaxGain);
        QVERIFY(!sound.preferences_of(handlers::UserId{8}));
        QVERIFY(!sound.preferences_of(handlers::UserId{9}));
        QCOMPARE(sound.volume(std::string{"u:10"}, Kind::Voice), 0.75f);
        QCOMPARE(sound.volume(std::string{"u:10"}, Kind::Screen), 1.0f);
        QVERIFY(!sound.preferences_of(handlers::UserId{11}));
        const auto preferences = sound.preferences_of(handlers::UserId{10});
        QVERIFY(preferences);
        QVERIFY(!preferences->stream.volume.has_value());
    }

    void peerMuteValuesRequireBooleans() {
        QSettings stored;
        stored.setValue("audio/peers/u:7/voice/muted", true);
        stored.setValue("audio/peers/u:7/stream/muted", false);
        stored.setValue("audio/peers/u:8/voice/muted", QStringLiteral("TRUE"));
        stored.setValue("audio/peers/u:8/stream/muted", QStringLiteral("false"));
        stored.setValue("audio/peers/u:9/voice/muted", 1);
        stored.setValue("audio/peers/u:9/stream/muted", 0);
        stored.setValue("audio/peers/u:10/voice/muted", QStringLiteral("broken"));
        stored.setValue("audio/peers/u:10/stream/muted", 2);

        PeerSound sound;
        audio_settings_store::loadPeers(sound);
        for (const auto user : {7, 8, 9}) {
            const driscord::ParticipantKey key = handlers::UserId{user};
            QVERIFY(sound.muted(key, Kind::Voice));
            QVERIFY(!sound.muted(key, Kind::Screen));
            const auto preferences = sound.preferences_of(key);
            QVERIFY(preferences);
            QVERIFY(preferences->stream.muted.has_value());
        }
        QVERIFY(!sound.preferences_of(handlers::UserId{10}));
    }

    void peerSettingsIgnoreUnsupportedIdentities() {
        const PeerSound::Preferences preferences{.voice = {.volume = 0.25f, .muted = true}, .stream = {}};
        audio_settings_store::savePeer(handlers::Username{"alice"}, preferences);
        audio_settings_store::savePeer(handlers::PeerId{"connection"}, preferences);
        audio_settings_store::savePeer(handlers::UserId{0}, preferences);
        audio_settings_store::savePeer(handlers::UserId{-7}, preferences);
        QSettings stored;
        stored.beginGroup("audio/peers");
        QVERIFY(stored.childGroups().isEmpty());
        for (const auto& group : {"n:alice", "p:connection", "u:0", "u:-7", "u:broken", "unknown"})
            stored.setValue(QString::fromLatin1(group) + QStringLiteral("/voice/muted"), true);

        PeerSound sound;
        audio_settings_store::loadPeers(sound);
        QVERIFY(!sound.preferences_of(handlers::Username{"alice"}));
        QVERIFY(!sound.preferences_of(handlers::PeerId{"connection"}));
        QVERIFY(!sound.preferences_of(handlers::UserId{0}));
        QVERIFY(!sound.preferences_of(handlers::UserId{-7}));
    }

    void noiseSuppressionMigratesFromTheSwitch_data() {
        QTest::addColumn<QVariant>("stored");
        QTest::addColumn<NoiseSuppression>("expected");
        QTest::newRow("switched off") << QVariant(false) << NoiseSuppression::Off;
        QTest::newRow("switched on") << QVariant(true) << NoiseSuppression::Rnnoise;
        QTest::newRow("off") << QVariant(QStringLiteral("off")) << NoiseSuppression::Off;
        QTest::newRow("webrtc") << QVariant(QStringLiteral("webrtc")) << NoiseSuppression::WebRtc;
        QTest::newRow("rnnoise") << QVariant(QStringLiteral("rnnoise")) << NoiseSuppression::Rnnoise;
        QTest::newRow("not a mode") << QVariant(QStringLiteral("loud")) << NoiseSuppression::Rnnoise;
    }

    void noiseSuppressionMigratesFromTheSwitch() {
        QFETCH(QVariant, stored);
        QFETCH(NoiseSuppression, expected);
        QSettings().setValue("audio/noiseSuppression", stored);
        QCOMPARE(audio_settings_store::load().processing.noise_suppression, expected);
    }

    void windowCaptureMethodRoundTrips() {
        QCOMPARE(video_settings_store::loadWindowCaptureMethod(), driscord::media::kDefaultWindowCaptureMethod);
        video_settings_store::saveWindowCaptureMethod(WindowCaptureMethod::Gdi);
        QCOMPARE(QSettings().value("video/windowCaptureMethod").toString(), QStringLiteral("gdi"));
        QCOMPARE(video_settings_store::loadWindowCaptureMethod(), WindowCaptureMethod::Gdi);

        QSettings().setValue("video/windowCaptureMethod", QStringLiteral("dxgi"));
        QCOMPARE(video_settings_store::loadWindowCaptureMethod(), driscord::media::kDefaultWindowCaptureMethod);
    }

    void screenPreferencesDefaultToTheConfiguredFrameRateAndLargestQuality() {
        QCOMPARE(video_settings_store::loadScreenResolution(), QSize());
        QCOMPARE(video_settings_store::loadScreenFps(30), 30);
        QCOMPARE(video_settings_store::loadScreenFps(120), 120);
    }

    void screenPreferencesRoundTrip() {
        for (const auto& preset : stream_defaults::kScreenResolutions) {
            const QSize resolution(preset.width, preset.height);
            video_settings_store::saveScreenResolution(resolution);
            QSettings().sync();
            QCOMPARE(video_settings_store::loadScreenResolution(), resolution);
        }
        for (const int fps : stream_defaults::kScreenFrameRates) {
            video_settings_store::saveScreenFps(fps);
            QSettings().sync();
            QCOMPARE(video_settings_store::loadScreenFps(60), fps);
        }
    }

    void invalidScreenPreferencesUseDefaults() {
        for (const QVariant& resolution : {QVariant(QSize(123, 456)), QVariant(QSize()), QVariant("broken")}) {
            QSettings().setValue("video/screenResolution", resolution);
            QCOMPARE(video_settings_store::loadScreenResolution(), QSize());
        }
        for (const QVariant& fps : {QVariant(0), QVariant(-30), QVariant(999), QVariant("broken")}) {
            QSettings().setValue("video/screenFps", fps);
            QCOMPARE(video_settings_store::loadScreenFps(120), 120);
        }
    }

    void videoEncoderDefaultsToAutoAndMigratesTheOldSwitch() {
        QCOMPARE(video_settings_store::loadVideoEncoder(), QStringLiteral("auto"));
        QSettings().setValue("video/hardwareAcceleration", false);
        QCOMPARE(video_settings_store::loadVideoEncoder(), QStringLiteral("software"));
        QSettings().setValue("video/hardwareAcceleration", true);
        QCOMPARE(video_settings_store::loadVideoEncoder(), QStringLiteral("nvenc"));
        for (const auto& id :
             {"auto", "software", "nvenc:1", "mf:123", "vaapi:/dev/dri/renderD129", "videotoolbox:apple-h264"}) {
            video_settings_store::saveVideoEncoder(QString::fromLatin1(id));
            QCOMPARE(video_settings_store::loadVideoEncoder(), QString::fromLatin1(id));
        }
        QSettings().setValue("video/encoder", "unknown");
        QCOMPARE(video_settings_store::loadVideoEncoder(), QStringLiteral("software"));
    }

    void screenEncoderDefaultsAndRoundTripsIndependentlyOfTheDevice() {
        using Encoder = driscord::media::ScreenEncoder;
        video_settings_store::saveVideoEncoder(QStringLiteral("nvenc:1"));
        QCOMPARE(video_settings_store::loadScreenEncoder(), Encoder::Automatic);
        for (const auto encoder : {Encoder::H264, Encoder::HybridTile, Encoder::Av1, Encoder::Automatic}) {
            video_settings_store::saveScreenEncoder(encoder);
            QCOMPARE(video_settings_store::loadScreenEncoder(), encoder);
            QCOMPARE(video_settings_store::loadVideoEncoder(), QStringLiteral("nvenc:1"));
        }
        QSettings().setValue("video/screenEncoder", QStringLiteral("unknown"));
        QCOMPARE(video_settings_store::loadScreenEncoder(), Encoder::Automatic);
    }

    void cameraDeviceRoundTrips() {
        QVERIFY(video_settings_store::loadCameraDevice().isEmpty());
        video_settings_store::saveCameraDevice(QStringLiteral("cam"));
        QCOMPARE(QSettings().value("video/cameraDevice").toString(), QStringLiteral("cam"));
        QCOMPARE(video_settings_store::loadCameraDevice(), QStringLiteral("cam"));
    }

    void bitrateModeDefaultsAndRoundTrips() {
        using Mode = driscord::media::VideoBitrateMode;
        QCOMPARE(video_settings_store::loadBitrateMode(), Mode::Static);
        video_settings_store::saveBitrateMode(Mode::Static);
        QCOMPARE(QSettings().value("video/bitrateMode").toString(), QStringLiteral("static"));
        QCOMPARE(video_settings_store::loadBitrateMode(), Mode::Static);
        video_settings_store::saveBitrateMode(Mode::Adaptive);
        QCOMPARE(QSettings().value("video/bitrateMode").toString(), QStringLiteral("adaptive"));
        QCOMPARE(video_settings_store::loadBitrateMode(), Mode::Adaptive);
        QSettings().setValue("video/bitrateMode", QStringLiteral("unknown"));
        QCOMPARE(video_settings_store::loadBitrateMode(), Mode::Static);
    }

private:
    QTemporaryDir m_settingsDirectory;
    QSettings::Format m_previousFormat = QSettings::NativeFormat;
};

QTEST_MAIN(TestSettingsStore)
#include "test_settings_store.moc"
