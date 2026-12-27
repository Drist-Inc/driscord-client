#include "media/AudioEngine.h"
#include "storage/AudioSettingsStore.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QMetaProperty>
#include <QObject>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <limits>

#include "media/audio/controls.hpp"
#include "media/audio/format.hpp"
#include "media/context.hpp"

using namespace driscord::media;

namespace {

    struct CoreAudio {
        CoreAudio();

        QObject events;
        template<typename Handler>
        auto post(Handler handler) {
            return [this, handler](auto... args) {
                QMetaObject::invokeMethod(
                    &events,
                    [this, handler, ... args = std::move(args)]() mutable { (engine.*handler)(std::move(args)...); },
                    Qt::QueuedConnection);
            };
        }
        MediaContext context;
        AudioEngine engine{context.audio()};
    };

    CoreAudio::CoreAudio()
        : context(MediaContext::Callbacks{
              .audio =
                  {
                      .on_settings_changed = post(&AudioEngine::onSettingsChanged),
                      .on_devices_listed = post(&AudioEngine::onDevicesListed),
                      .on_device_applied = post(&AudioEngine::onDeviceApplied),
                      .on_refused_choice_changed = post(&AudioEngine::onRefusedChoiceChanged),
                      .on_microphone_test_changed = post(&AudioEngine::onMicrophoneTestChanged),
                      .on_own_voice_changed = post(&AudioEngine::onOwnVoiceChanged),
                  },
          }) {}

} // namespace

class TestAudioEngine : public QObject {
    Q_OBJECT

    QTemporaryDir m_settingsRoot;

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("audio-engine-test");
        QVERIFY(m_settingsRoot.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsRoot.filePath("user"));
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsRoot.filePath("system"));
    }

    void init() { QSettings().remove(QStringLiteral("audio")); }
    void cleanup() { QSettings().remove(QStringLiteral("audio")); }

    void coreEventsBecomeSignals() {
        MediaContext context;
        AudioEngine audio(context.audio());
        QSignalSpy settingsChanged(&audio, &AudioEngine::settingsChanged);
        QSignalSpy devicesChanged(&audio, &AudioEngine::audioDevicesChanged);
        QSignalSpy choiceChanged(&audio, &AudioEngine::deviceChoiceChanged);
        QSignalSpy deviceError(&audio, &AudioEngine::deviceErrorChanged);
        QSignalSpy microphoneTest(&audio, &AudioEngine::microphoneTestChanged);
        QSignalSpy ownVoice(&audio, &AudioEngine::ownVoiceChanged);

        AudioSettings changed;
        changed.master_volume = 0.25f;
        changed.processing.noise_suppression = NoiseSuppression::Off;
        audio.onSettingsChanged(changed);
        QCOMPARE(settingsChanged.count(), 1);
        QCOMPARE(choiceChanged.count(), 1);
        QVERIFY(!(audio_settings_store::load() == changed));
        QTRY_VERIFY(audio_settings_store::load() == changed);

        audio.onDevicesListed({});
        QCOMPARE(devicesChanged.count(), 1);
        QCOMPARE(choiceChanged.count(), 2);
        QCOMPARE(deviceError.count(), 1);

        audio.onDeviceApplied(AudioDirection::Input, "mic", "mic");
        QCOMPARE(choiceChanged.count(), 3);
        audio.onRefusedChoiceChanged(std::nullopt, "");
        QCOMPARE(deviceError.count(), 2);

        audio.onMicrophoneTestChanged(MicrophoneTestState::Starting);
        QCOMPARE(microphoneTest.count(), 1);

        audio.onOwnVoiceChanged(handlers::VoiceMode::Muted, handlers::VoiceMode::Muted);
        QCOMPARE(ownVoice.count(), 1);
    }

    void itShowsAndChangesTheCoresAudio() {
        MediaContext context;
        AudioSettings stored;
        stored.input_device = "usb-mic";
        stored.output_device = "headphones";
        stored.master_volume = 0.5f;
        stored.notification_volume = 0.25f;
        stored.input_volume = 1.5f;
        stored.processing = {
            .echo_cancellation = false,
            .noise_suppression = NoiseSuppression::Off,
            .auto_gain_control = false,
        };
        stored.input_sensitivity_dbfs = -30.0f;
        context.audio().load(stored);

        AudioEngine audio(context.audio());
        QCOMPARE(audio.property("masterVolume").toDouble(), 0.5);
        QCOMPARE(audio.property("notificationVolume").toDouble(), 0.25);
        QCOMPARE(audio.property("inputVolume").toDouble(), 1.5);
        QVERIFY(!audio.property("echoCancellation").toBool());
        QCOMPARE(audio.property("noiseSuppression").toString(), QStringLiteral("off"));
        QVERIFY(!audio.property("autoGainControl").toBool());
        QCOMPARE(audio.property("inputSensitivity").toDouble(), -30.0);
        QCOMPARE(audio.property("rnnoiseThreshold").toDouble(), 80.0);
        QVERIFY(!audio.property("inputSensitivityAutomatic").toBool());
        QCOMPARE(audio.property("microphoneTest").value<QmlMicrophoneTest::Value>(), QmlMicrophoneTest::Off);
        QCOMPARE(audio.property("silenceLevel").toDouble(), static_cast<double>(kSilenceDbfs));
        QVERIFY(audio.inputDevices().isEmpty());
        QCOMPARE(audio.inputDeviceIndex(), -1);

        audio.setMasterVolume(0.75);
        QCOMPARE(context.audio().settings().master_volume, 0.75F);
        audio.setNotificationVolume(0.125);
        QCOMPARE(context.audio().settings().notification_volume, 0.125F);
        QCOMPARE(audio.masterVolume(), 0.75);
        audio.setNotificationVolume(2);
        QCOMPARE(audio.notificationVolume(), 1.0);
        audio.setNotificationVolume(-1);
        QCOMPARE(audio.notificationVolume(), 0.0);
        audio.setNoiseSuppression(QStringLiteral("rnnoise"));
        QCOMPARE(context.audio().settings().processing.noise_suppression, NoiseSuppression::Rnnoise);
        QVERIFY(audio.inputSensitivityAutomatic());
        audio.setRnnoiseThreshold(35);
        QCOMPARE(context.audio().settings().rnnoise_threshold, 35.0f);
        audio.setRnnoiseThreshold(120);
        QCOMPARE(context.audio().settings().rnnoise_threshold, 100.0f);
        audio.setNoiseSuppression(QStringLiteral("loud"));
        QCOMPARE(audio.noiseSuppression(), QStringLiteral("rnnoise"));
        audio.setEchoCancellation(true);
        QVERIFY(context.audio().settings().processing.echo_cancellation);
    }

    void theSettingsNotifyAsTheCoreReportsThem() {
        const QMetaObject& meta = AudioEngine::staticMetaObject;
        for (const char* name : {"masterVolume",
                                 "notificationVolume",
                                 "inputVolume",
                                 "echoCancellation",
                                 "noiseSuppression",
                                 "autoGainControl",
                                 "inputSensitivity",
                                 "rnnoiseThreshold",
                                 "inputSensitivityAutomatic"}) {
            const QMetaProperty property = meta.property(meta.indexOfProperty(name));
            QVERIFY2(property.isValid(), name);
            QCOMPARE(property.notifySignal().name(), QByteArray("settingsChanged"));
        }
        for (const char* name : {"inputDevices", "outputDevices"}) {
            const QMetaProperty property = meta.property(meta.indexOfProperty(name));
            QCOMPARE(property.notifySignal().name(), QByteArray("audioDevicesChanged"));
        }

        CoreAudio core;
        AudioEngine& audio = core.engine;
        QSignalSpy settings(&audio, &AudioEngine::settingsChanged);
        audio.setInputVolume(0.5);
        QCOMPARE(audio.property("inputVolume").toDouble(), 0.5);
        QTRY_COMPARE(settings.count(), 1);
        audio.setNoiseSuppression(QStringLiteral("off"));
        QTRY_COMPARE(settings.count(), 2);
        QVERIFY(!audio.property("inputSensitivityAutomatic").toBool());
        audio.setInputSensitivity(-20.0);
        QTRY_COMPARE(settings.count(), 3);
        QCOMPARE(audio.property("inputSensitivity").toDouble(), -20.0);
    }

    void goneDevicesAreHiddenWithoutOverwritingPreferences() {
        CoreAudio core;
        AudioSettings stored;
        stored.input_device = "name:Driscord Gone Microphone#0";
        stored.output_device = "guid:driscord-gone-output";
        core.context.audio().load(stored);
        AudioEngine& audio = core.engine;
        QSignalSpy listed(&audio, &AudioEngine::audioDevicesChanged);
        audio.refreshAudioDevices();
        QTRY_COMPARE(listed.count(), 1);

        const auto checkDevices = [](const QVariantList& devices, int selected) {
            int fallback = -1;
            for (int index = 0; index < devices.size(); ++index) {
                const auto device = devices.at(index).toMap();
                QVERIFY(device.value("available").toBool());
                if (device.value("id").toString() == QStringLiteral("default"))
                    fallback = index;
            }
            QCOMPARE(selected, fallback);
        };
        checkDevices(audio.inputDevices(), audio.inputDeviceIndex());
        checkDevices(audio.outputDevices(), audio.outputDeviceIndex());
        QCOMPARE(core.context.audio().settings().input_device, stored.input_device);
        QCOMPARE(core.context.audio().settings().output_device, stored.output_device);
    }

    void theMicrophoneTestIsTheCores() {
        CoreAudio core;
        AudioEngine& audio = core.engine;
        QSignalSpy changed(&audio, &AudioEngine::microphoneTestChanged);
        audio.startMicrophoneTest();
        QVERIFY(audio.microphoneTest() != QmlMicrophoneTest::Off);
        audio.stopMicrophoneTest();
        QTRY_COMPARE_WITH_TIMEOUT(changed.count(), 3, 25000);
        QCOMPARE(audio.microphoneTest(), QmlMicrophoneTest::Off);
    }

    void aRefusedChoiceIsTheCores() {
        CoreAudio core;
        AudioEngine& audio = core.engine;
        QSignalSpy deviceError(&audio, &AudioEngine::deviceErrorChanged);
        QVERIFY(audio.deviceError().isEmpty());
        audio.setOutputDevice(QStringLiteral("name:Broken Speaker#0"));
        QTRY_COMPARE(audio.deviceError(), QStringLiteral("Could not switch to Broken Speaker"));
        audio.setInputDevice(QStringLiteral("driscord-gone"));
        QTRY_COMPARE(audio.deviceError(), QStringLiteral("Could not switch to driscord-gone"));
        QTRY_VERIFY(deviceError.count() >= 3);
        audio.refreshAudioDevices();
        QTRY_VERIFY(audio.deviceError().isEmpty());
    }

    void theMeterRunsOnlyWhileEnabled() {
        MediaContext context;
        AudioEngine audio(context.audio());
        auto* timer = audio.findChild<QTimer*>();
        QVERIFY(timer);
        QVERIFY(!timer->isActive());
        QVERIFY(!audio.meterEnabled());
        QCOMPARE(audio.inputLevel(), AudioEngine::silenceLevel());
        QVERIFY(!audio.inputGateOpen());

        QSignalSpy enabled(&audio, &AudioEngine::meterEnabledChanged);
        QSignalSpy meterChanged(&audio, &AudioEngine::meterChanged);
        audio.setProperty("meterEnabled", true);
        QCOMPARE(enabled.count(), 1);
        QCOMPARE(meterChanged.count(), 1);
        QVERIFY(timer->isActive());
        QCOMPARE(timer->interval(), AudioEngine::kMeterIntervalMs);
        audio.setMeterEnabled(true);
        QCOMPARE(enabled.count(), 1);
        QTest::qWait(3 * AudioEngine::kMeterIntervalMs);
        QCOMPARE(audio.inputLevel(), AudioEngine::silenceLevel());
        QCOMPARE(meterChanged.count(), 1);

        audio.setMeterEnabled(false);
        QCOMPARE(enabled.count(), 2);
        QCOMPARE(meterChanged.count(), 2);
        QVERIFY(!timer->isActive());
        QCOMPARE(audio.inputLevel(), AudioEngine::silenceLevel());
        QVERIFY(!audio.inputGateOpen());
    }

    void theMeterPausesWhenMutedDeafenedPttIdleOrDisallowedAndResumes() {
        CoreAudio core;
        AudioEngine& audio = core.engine;
        auto* timer = audio.findChild<QTimer*>();
        QVERIFY(timer);

        audio.setMeterEnabled(true);
        QVERIFY(audio.meterEnabled());
        QVERIFY(timer->isActive());

        // Muting suspends the 50ms polling timer while preserving requested meterEnabled.
        audio.toggleMute();
        QVERIFY(audio.meterEnabled());
        QVERIFY(!timer->isActive());
        QCOMPARE(audio.inputLevel(), AudioEngine::silenceLevel());
        QVERIFY(!audio.inputGateOpen());

        // Unmuting resumes polling immediately.
        audio.toggleMute();
        QVERIFY(audio.meterEnabled());
        QVERIFY(timer->isActive());

        // Deafening suspends polling; undeafening resumes.
        audio.toggleDeafen();
        QVERIFY(audio.meterEnabled());
        QVERIFY(!timer->isActive());
        audio.toggleDeafen();
        QVERIFY(timer->isActive());

        // Push-to-talk released suspends polling; holding resumes immediately.
        audio.setPushToTalk(true, false);
        QVERIFY(audio.meterEnabled());
        QVERIFY(!timer->isActive());
        audio.setPushToTalk(true, true);
        QVERIFY(timer->isActive());
        audio.setPushToTalk(false, false);
        QVERIFY(timer->isActive());

        // Role publishing prohibition suspends polling once core notifies voice state.
        core.context.audio().set_publishing_allowed(false);
        QTRY_VERIFY(!timer->isActive());
        QVERIFY(audio.meterEnabled());
        core.context.audio().set_publishing_allowed(true);
        QTRY_VERIFY(timer->isActive());

        // A failed or starting microphone test while muted must not leave polling stuck on.
        audio.toggleMute();
        QVERIFY(!timer->isActive());
        audio.onMicrophoneTestChanged(MicrophoneTestState::Failed);
        QVERIFY(!timer->isActive());

        audio.setMeterEnabled(false);
        QVERIFY(!audio.meterEnabled());
        QVERIFY(!timer->isActive());
    }

    void ourVoiceChangesAsTheCoreReportsIt() {
        CoreAudio core;
        AudioEngine& audio = core.engine;
        QSignalSpy voice(&audio, &AudioEngine::ownVoiceChanged);

        audio.toggleMute();
        QCOMPARE(audio.voice(), VoiceMode::Muted);
        QCOMPARE(voice.count(), 0);
        QTRY_COMPARE(voice.count(), 1);
        audio.toggleDeafen();
        QTRY_COMPARE(voice.count(), 2);
        QCOMPARE(audio.voice(), VoiceMode::Deafened);
    }

    void itStoresTheCoresSettingsAsItGoes() {
        MediaContext context;
        {
            AudioEngine audio(context.audio());
            audio.setInputVolume(0.5);
        }
        QCOMPARE(audio_settings_store::load().input_volume, 0.5F);
    }

    void ourMuteAndDeafenPreferencesSurviveAnApplicationRestart() {
        {
            CoreAudio core;
            core.engine.toggleMute();
            core.engine.toggleDeafen();
            QTRY_VERIFY(audio_settings_store::loadVoice() ==
                        (VoicePreferences{.microphone_muted = true, .deafened = true}));
        }
        CoreAudio restarted;
        QCOMPARE(restarted.engine.voice(), VoiceMode::Deafened);
        restarted.engine.toggleDeafen();
        QCOMPARE(restarted.engine.voice(), VoiceMode::Muted);
    }

    void roleRestrictionsDoNotBecomeTheSavedMutePreference() {
        {
            CoreAudio core;
            core.context.audio().set_publishing_allowed(false);
            QTRY_COMPARE(core.engine.announcedVoice(), VoiceMode::Muted);
            QCOMPARE(core.engine.voice(), VoiceMode::Active);
            QCOMPARE(audio_settings_store::loadVoice(), VoicePreferences{});
        }
        CoreAudio restarted;
        QCOMPARE(restarted.engine.voice(), VoiceMode::Active);
    }

    void teardownBeforeDeferredDeviceInitFlushesPendingSettings() {
        MediaContext context;
        {
            AudioEngine audio(context.audio());
            audio.setMasterVolume(0.25f);
            audio.onSettingsChanged(context.audio().settings());
            QCOMPARE(audio_settings_store::load().master_volume, AudioSettings{}.master_volume);
        }
        QCOMPARE(audio_settings_store::load().master_volume, 0.25f);
        QTest::qWait(300);
        QCOMPARE(audio_settings_store::load().master_volume, 0.25f);
    }

    void rapidSettingsChangesAreDebouncedAndFlushedOnDestruction() {
        MediaContext context;
        {
            AudioEngine audio(context.audio());
            AudioSettings first;
            first.master_volume = 0.25f;
            AudioSettings second;
            second.master_volume = 0.65f;
            audio.onSettingsChanged(first);
            audio.onSettingsChanged(second);
            // Still debounced immediately after rapid slider updates.
            QCOMPARE(audio_settings_store::load().master_volume, AudioSettings{}.master_volume);
            // Timer fires and commits the latest value.
            QTRY_COMPARE(audio_settings_store::load().master_volume, 0.65f);

            // A pending debounced save is also flushed on destruction.
            audio.setMasterVolume(0.4f);
            AudioSettings pending;
            pending.master_volume = 0.4f;
            audio.onSettingsChanged(pending);
            QCOMPARE(audio_settings_store::load().master_volume, 0.65f);
        }
        QCOMPARE(audio_settings_store::load().master_volume, 0.4f);
    }
};

QTEST_MAIN(TestAudioEngine)
#include "test_audio_engine.moc"
