#pragma once

#include "calls/VoiceMode.h"
#include "media/enums.hpp"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <utility>

class MockAudio final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int voice READ voice WRITE setVoice NOTIFY ownVoiceChanged)
    Q_PROPERTY(int announcedVoice READ announcedVoice NOTIFY ownVoiceChanged)
    Q_PROPERTY(double masterVolume MEMBER masterVolume_ NOTIFY settingsChanged)
    Q_PROPERTY(double notificationVolume MEMBER notificationVolume_ NOTIFY settingsChanged)
    Q_PROPERTY(double inputVolume MEMBER inputVolume_ NOTIFY settingsChanged)
    Q_PROPERTY(bool echoCancellation MEMBER echoCancellation_ NOTIFY settingsChanged)
    Q_PROPERTY(QString noiseSuppression MEMBER noiseSuppression_ NOTIFY settingsChanged)
    Q_PROPERTY(bool autoGainControl MEMBER autoGainControl_ NOTIFY settingsChanged)
    Q_PROPERTY(double inputSensitivity MEMBER inputSensitivity_ NOTIFY settingsChanged)
    Q_PROPERTY(double rnnoiseThreshold MEMBER rnnoiseThreshold_ NOTIFY settingsChanged)
    Q_PROPERTY(bool inputSensitivityAutomatic MEMBER inputSensitivityAutomatic_ NOTIFY settingsChanged)
    Q_PROPERTY(QString inputDevice MEMBER inputDevice_ NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList inputDevices READ devices NOTIFY audioDevicesChanged)
    Q_PROPERTY(QVariantList outputDevices READ devices NOTIFY audioDevicesChanged)
    Q_PROPERTY(int inputDeviceIndex READ inputDeviceIndex NOTIFY deviceChoiceChanged)
    Q_PROPERTY(int outputDeviceIndex READ outputDeviceIndex NOTIFY deviceChoiceChanged)
    Q_PROPERTY(QString deviceError MEMBER deviceError_ NOTIFY deviceErrorChanged)
    Q_PROPERTY(int microphoneTest MEMBER microphoneTest_ NOTIFY microphoneTestChanged)
    Q_PROPERTY(bool meterEnabled MEMBER meterEnabled_ NOTIFY meterEnabledChanged)
    Q_PROPERTY(double inputLevel MEMBER inputLevel_ NOTIFY meterChanged)
    Q_PROPERTY(bool inputGateOpen MEMBER inputGateOpen_ NOTIFY meterChanged)
    Q_PROPERTY(double silenceLevel READ silenceLevel CONSTANT)

    Q_PROPERTY(QString lastInputDevice MEMBER lastInputDevice_ NOTIFY testHooksChanged)
    Q_PROPERTY(bool outputDeviceSucceeds MEMBER outputDeviceSucceeds_ NOTIFY testHooksChanged)
    Q_PROPERTY(QString lastOutputDevice MEMBER lastOutputDevice_ NOTIFY testHooksChanged)
    Q_PROPERTY(bool microphoneTestSucceeds MEMBER microphoneTestSucceeds_ NOTIFY testHooksChanged)
    Q_PROPERTY(int startTestCalls MEMBER startTestCalls_ NOTIFY testHooksChanged)
    Q_PROPERTY(int stopTestCalls MEMBER stopTestCalls_ NOTIFY testHooksChanged)
    Q_PROPERTY(int toggleMuteCalls MEMBER toggleMuteCalls_ NOTIFY ownVoiceChanged)
    Q_PROPERTY(int toggleDeafenCalls MEMBER toggleDeafenCalls_ NOTIFY ownVoiceChanged)
    Q_PROPERTY(bool pushToTalkEnabled MEMBER pushToTalkEnabled_ NOTIFY ownVoiceChanged)
    Q_PROPERTY(bool pushToTalkHeld MEMBER pushToTalkHeld_ NOTIFY ownVoiceChanged)

public:
    MockAudio() { connect(this, &MockAudio::settingsChanged, this, &MockAudio::deviceChoiceChanged); }

    Q_INVOKABLE void refreshAudioDevices() {
        setDeviceError({});
        later([this] {
            emit audioDevicesChanged();
            emit deviceChoiceChanged();
        });
    }
    Q_INVOKABLE void setInputDevice(const QString& id) { chooseDevice(true, id); }
    Q_INVOKABLE void setOutputDevice(const QString& id) { chooseDevice(false, id); }
    Q_INVOKABLE void setMasterVolume(double value) { setSetting(masterVolume_, value); }
    Q_INVOKABLE void setNotificationVolume(double value) { setSetting(notificationVolume_, value); }
    Q_INVOKABLE void setInputVolume(double value) { setSetting(inputVolume_, value); }
    Q_INVOKABLE void setEchoCancellation(bool enabled) { setSetting(echoCancellation_, enabled); }
    Q_INVOKABLE void setNoiseSuppression(const QString& mode) {
        inputSensitivityAutomatic_ = mode != QStringLiteral("off");
        setSetting(noiseSuppression_, mode);
    }
    Q_INVOKABLE void setAutoGainControl(bool enabled) { setSetting(autoGainControl_, enabled); }
    Q_INVOKABLE void setInputSensitivity(double dbfs) { setSetting(inputSensitivity_, dbfs); }
    Q_INVOKABLE void setRnnoiseThreshold(double percent) { setSetting(rnnoiseThreshold_, percent); }
    Q_INVOKABLE void setPushToTalk(bool enabled, bool held) {
        pushToTalkEnabled_ = enabled;
        pushToTalkHeld_ = enabled && held;
        emit ownVoiceChanged();
    }

    Q_INVOKABLE void startMicrophoneTest() {
        ++startTestCalls_;
        emit testHooksChanged();
        if (microphoneTest_ == kTestOff || microphoneTest_ == kTestFailed)
            setMicrophoneTest(kTestStarting);
        const auto answer = microphoneTestSucceeds_ ? kTestOn : kTestFailed;
        later([this, answer] { setMicrophoneTest(answer); });
    }
    Q_INVOKABLE void stopMicrophoneTest() {
        ++stopTestCalls_;
        emit testHooksChanged();
        later([this] { setMicrophoneTest(kTestOff); });
    }

    int voice() const { return voice_; }
    int announcedVoice() const { return microphoneTest_ == kTestOn ? int(VoiceMode::Deafened) : voice_; }
    void setVoice(int value) {
        voice_ = value;
        emit ownVoiceChanged();
    }
    Q_INVOKABLE void toggleMute() {
        ++toggleMuteCalls_;
        setVoice(voice_ == VoiceMode::Active ? VoiceMode::Muted : VoiceMode::Active);
    }
    Q_INVOKABLE void toggleDeafen() {
        ++toggleDeafenCalls_;
        if (voice_ == VoiceMode::Deafened) {
            setVoice(voiceRestore_);
            return;
        }
        voiceRestore_ = voice_;
        setVoice(VoiceMode::Deafened);
    }

    static double silenceLevel() { return -100.0; }

    void reset() {
        masterVolume_ = 1.0;
        notificationVolume_ = 1.0;
        inputVolume_ = 1.0;
        echoCancellation_ = true;
        noiseSuppression_ = QStringLiteral("rnnoise");
        rnnoiseThreshold_ = 80.0;
        autoGainControl_ = true;
        inputSensitivity_ = -50.0;
        inputSensitivityAutomatic_ = true;
        inputDevice_ = QStringLiteral("default");
        outputDevice_ = QStringLiteral("default");
        deviceError_.clear();
        microphoneTest_ = kTestOff;
        meterEnabled_ = false;
        inputLevel_ = silenceLevel();
        inputGateOpen_ = false;
        lastInputDevice_.clear();
        outputDeviceSucceeds_ = true;
        lastOutputDevice_.clear();
        microphoneTestSucceeds_ = true;
        startTestCalls_ = 0;
        stopTestCalls_ = 0;
        voice_ = VoiceMode::Active;
        voiceRestore_ = VoiceMode::Active;
        toggleMuteCalls_ = 0;
        toggleDeafenCalls_ = 0;
        pushToTalkEnabled_ = false;
        pushToTalkHeld_ = false;
        emit settingsChanged();
        emit audioDevicesChanged();
        emit deviceChoiceChanged();
        emit deviceErrorChanged();
        emit microphoneTestChanged();
        emit meterEnabledChanged();
        emit meterChanged();
        emit testHooksChanged();
        emit ownVoiceChanged();
    }

signals:
    void settingsChanged();
    void audioDevicesChanged();
    void deviceChoiceChanged();
    void deviceErrorChanged();
    void microphoneTestChanged();
    void meterEnabledChanged();
    void meterChanged();
    void ownVoiceChanged();
    void testHooksChanged();

private:
    template<typename Task>
    void later(Task task) {
        QMetaObject::invokeMethod(this, std::move(task), Qt::QueuedConnection);
    }

    void chooseDevice(bool input, const QString& id) {
        (input ? lastInputDevice_ : lastOutputDevice_) = id;
        emit testHooksChanged();
        setDeviceError({});
        const bool applied = input || outputDeviceSucceeds_;
        later([this, input, id, applied] {
            if (applied)
                setSetting(input ? inputDevice_ : outputDevice_, id);
            else
                setDeviceError(QStringLiteral("Could not switch to %1").arg(deviceName(id)));
            emit deviceChoiceChanged();
        });
    }

    void setDeviceError(const QString& error) {
        if (deviceError_ == error)
            return;
        deviceError_ = error;
        emit deviceErrorChanged();
    }

    void setMicrophoneTest(int state) {
        microphoneTest_ = state;
        emit microphoneTestChanged();
        emit ownVoiceChanged();
    }

    int inputDeviceIndex() const { return deviceIndex(inputDevice_); }
    int outputDeviceIndex() const { return deviceIndex(outputDevice_); }

    static int deviceIndex(const QString& id) {
        const auto listed = devices();
        for (int i = 0; i < listed.size(); ++i) {
            if (listed.at(i).toMap().value(QStringLiteral("id")).toString() == id)
                return i;
        }
        return -1;
    }

    static QString deviceName(const QString& id) {
        for (const auto& device : devices()) {
            const auto map = device.toMap();
            if (map.value(QStringLiteral("id")).toString() == id)
                return map.value(QStringLiteral("name")).toString();
        }
        return id;
    }

    static QVariantList devices() {
        return {QVariantMap{{"id", "default"}, {"name", "Default"}, {"available", true}},
                QVariantMap{{"id", "usb"}, {"name", "USB Audio"}, {"available", true}}};
    }

    template<typename T>
    void setSetting(T& setting, T value) {
        setting = value;
        emit settingsChanged();
    }

    double masterVolume_ = 1.0;
    double notificationVolume_ = 1.0;
    double inputVolume_ = 1.0;
    bool echoCancellation_ = true;
    QString noiseSuppression_ = QStringLiteral("rnnoise");
    bool autoGainControl_ = true;
    double inputSensitivity_ = -50.0;
    double rnnoiseThreshold_ = 80.0;
    bool inputSensitivityAutomatic_ = true;
    QString inputDevice_ = QStringLiteral("default");
    QString outputDevice_ = QStringLiteral("default");
    QString deviceError_;
    static constexpr int kTestOff = static_cast<int>(driscord::media::MicrophoneTestState::Off);
    static constexpr int kTestStarting = static_cast<int>(driscord::media::MicrophoneTestState::Starting);
    static constexpr int kTestOn = static_cast<int>(driscord::media::MicrophoneTestState::On);
    static constexpr int kTestFailed = static_cast<int>(driscord::media::MicrophoneTestState::Failed);
    int microphoneTest_ = kTestOff;
    bool meterEnabled_ = false;
    double inputLevel_ = silenceLevel();
    bool inputGateOpen_ = false;
    QString lastInputDevice_;
    bool outputDeviceSucceeds_ = true;
    QString lastOutputDevice_;
    bool microphoneTestSucceeds_ = true;
    int startTestCalls_ = 0;
    int stopTestCalls_ = 0;
    int voice_ = VoiceMode::Active;
    int voiceRestore_ = VoiceMode::Active;
    int toggleMuteCalls_ = 0;
    int toggleDeafenCalls_ = 0;
    bool pushToTalkEnabled_ = false;
    bool pushToTalkHeld_ = false;
};
