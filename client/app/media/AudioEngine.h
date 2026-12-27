#pragma once
#include "app/QmlEnums.h"
#include "calls/VoiceMode.h"
#include "config.hpp"
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "media/enums.hpp"

#if defined(Q_OS_WASM)
#include "media/audio/settings.hpp"
#include "media/audio/voice_mode.hpp"

class WebCallBackend;
#else
#include "media/audio/controls.hpp"
#include <QMediaDevices>
#include <QTimer>

namespace driscord::media {
    class AudioControls;
}
#endif

class AudioEngine final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Audio)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(VoiceMode::Value voice READ voice NOTIFY ownVoiceChanged)
    Q_PROPERTY(VoiceMode::Value announcedVoice READ announcedVoice NOTIFY ownVoiceChanged)
    Q_PROPERTY(double masterVolume READ masterVolume NOTIFY settingsChanged)
    Q_PROPERTY(double notificationVolume READ notificationVolume NOTIFY settingsChanged)
    Q_PROPERTY(double inputVolume READ inputVolume NOTIFY settingsChanged)
    Q_PROPERTY(bool echoCancellation READ echoCancellation NOTIFY settingsChanged)
    Q_PROPERTY(QString noiseSuppression READ noiseSuppression NOTIFY settingsChanged)
    Q_PROPERTY(bool autoGainControl READ autoGainControl NOTIFY settingsChanged)
    Q_PROPERTY(double inputSensitivity READ inputSensitivity NOTIFY settingsChanged)
    Q_PROPERTY(double rnnoiseThreshold READ rnnoiseThreshold NOTIFY settingsChanged)
    Q_PROPERTY(bool inputSensitivityAutomatic READ inputSensitivityAutomatic NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList inputDevices READ inputDevices NOTIFY audioDevicesChanged)
    Q_PROPERTY(QVariantList outputDevices READ outputDevices NOTIFY audioDevicesChanged)
    Q_PROPERTY(int inputDeviceIndex READ inputDeviceIndex NOTIFY deviceChoiceChanged)
    Q_PROPERTY(int outputDeviceIndex READ outputDeviceIndex NOTIFY deviceChoiceChanged)
    Q_PROPERTY(QString deviceError READ deviceError NOTIFY deviceErrorChanged)
    Q_PROPERTY(QmlMicrophoneTest::Value microphoneTest READ microphoneTest NOTIFY microphoneTestChanged)
    Q_PROPERTY(bool meterEnabled READ meterEnabled WRITE setMeterEnabled NOTIFY meterEnabledChanged)
    Q_PROPERTY(double inputLevel READ inputLevel NOTIFY meterChanged)
    Q_PROPERTY(bool inputGateOpen READ inputGateOpen NOTIFY meterChanged)
    Q_PROPERTY(double silenceLevel READ silenceLevel CONSTANT)
public:
    static constexpr int kMeterIntervalMs = driscord::client_config::kMeterIntervalMs;

#if defined(Q_OS_WASM)
    explicit AudioEngine(WebCallBackend& backend, QObject* parent = nullptr);
#else
    explicit AudioEngine(driscord::media::AudioControls& controls, QObject* parent = nullptr);
#endif
    ~AudioEngine() override;

    void retranslate();
#if !defined(Q_OS_WASM)
    void onSettingsChanged(driscord::media::AudioSettings settings);
    void onDevicesListed(driscord::media::AudioDevices devices);
    void onDeviceApplied(driscord::media::AudioDirection direction,
                         std::string requested,
                         std::optional<std::string> applied);
    void onRefusedChoiceChanged(std::optional<driscord::media::AudioDirection> direction, std::string requested);
    void onMicrophoneTestChanged(driscord::media::MicrophoneTestState state);
    void onOwnVoiceChanged(handlers::VoiceMode voice, handlers::VoiceMode announced);
#endif

    [[nodiscard]] VoiceMode::Value voice() const;
    [[nodiscard]] VoiceMode::Value announcedVoice() const;
    Q_INVOKABLE void toggleMute();
    Q_INVOKABLE void toggleDeafen();
    Q_INVOKABLE void setPushToTalk(bool enabled, bool held);
    void playMessageSound();
    void startRinging(int durationMs);
    void startOutgoingRinging(int durationMs);
    void stopRinging();

    [[nodiscard]] double masterVolume() const;
    Q_INVOKABLE void setMasterVolume(double volume);
    [[nodiscard]] double notificationVolume() const;
    Q_INVOKABLE void setNotificationVolume(double volume);
    [[nodiscard]] double inputVolume() const;
    Q_INVOKABLE void setInputVolume(double volume);
    [[nodiscard]] bool echoCancellation() const;
    Q_INVOKABLE void setEchoCancellation(bool enabled);
    [[nodiscard]] QString noiseSuppression() const;
    Q_INVOKABLE void setNoiseSuppression(const QString& mode);
    [[nodiscard]] bool autoGainControl() const;
    Q_INVOKABLE void setAutoGainControl(bool enabled);
    [[nodiscard]] double inputSensitivity() const;
    Q_INVOKABLE void setInputSensitivity(double dbfs);
    [[nodiscard]] double rnnoiseThreshold() const;
    Q_INVOKABLE void setRnnoiseThreshold(double percent);
    [[nodiscard]] bool inputSensitivityAutomatic() const;

    [[nodiscard]] QVariantList inputDevices() const;
    [[nodiscard]] QVariantList outputDevices() const;
    [[nodiscard]] int inputDeviceIndex() const;
    [[nodiscard]] int outputDeviceIndex() const;
    [[nodiscard]] QString deviceError() const;
    Q_INVOKABLE void refreshAudioDevices();
    Q_INVOKABLE void setInputDevice(const QString& id);
    Q_INVOKABLE void setOutputDevice(const QString& id);

    [[nodiscard]] QmlMicrophoneTest::Value microphoneTest() const;
    Q_INVOKABLE void startMicrophoneTest();
    Q_INVOKABLE void stopMicrophoneTest();

    [[nodiscard]] bool meterEnabled() const;
    void setMeterEnabled(bool enabled);
    [[nodiscard]] double inputLevel() const;
    [[nodiscard]] bool inputGateOpen() const;
    [[nodiscard]] static double silenceLevel();

signals:
    void settingsChanged();
    void audioDevicesChanged();
    void deviceChoiceChanged();
    void deviceErrorChanged();
    void microphoneTestChanged();
    void meterEnabledChanged();
    void meterChanged();
    void ownVoiceChanged();

private:
#if defined(Q_OS_WASM)
    void updateVoice();
    void updateSettings();
    void updateBrowserAudioSettings(const QByteArray& json);
    [[nodiscard]] bool noiseSuppressionUnavailable() const;

    WebCallBackend& m_backend;
    driscord::media::AudioSettings m_settings;
    driscord::media::OwnVoice m_ownVoice;
    driscord::media::LocalVoiceState m_localVoice;
    unsigned m_browserObserver = 0;
    QVariantList m_inputDevices;
    QVariantList m_outputDevices;
    driscord::media::MicrophoneTestState m_microphoneTest = driscord::media::MicrophoneTestState::Off;
    double m_testLevel = 0;
    bool m_inputDeviceError = false;
    bool m_outputDeviceError = false;
    bool m_testNoiseSuppressionUnavailable = false;
#else
    void pollMeter();
    bool syncMeterPolling();
    void startRinging(int durationMs, driscord::media::Ringtone tone);
    void flushPendingSettings();
    driscord::media::AudioControls& m_controls;
    QTimer m_meter{this};
    QTimer m_ringing{this};
    QTimer m_saveSettingsTimer{this};
    std::optional<driscord::media::AudioSettings> m_pendingSettingsSave;
    std::unique_ptr<QMediaDevices> m_devices;
    double m_lastInputLevel = driscord::media::kSilenceDbfs;
    bool m_lastInputGateOpen = false;
#endif
    bool m_meterEnabled = false;
};
