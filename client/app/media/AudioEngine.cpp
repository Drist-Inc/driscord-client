#include "media/AudioEngine.h"
#include "calls/CoreVoiceMode.h"
#include "utils/log.hpp"
#include <QAudioDevice>
#include <QCoreApplication>
#include <QDebug>
#include <QPermissions>
#include <QPointer>
#include <QThreadPool>
#include <QVariantMap>
#include <algorithm>
#include <vector>

#include "media/audio/controls.hpp"
#include "media/audio/format.hpp"
#include "storage/AudioSettingsStore.h"

namespace {
    using driscord::media::AudioDeviceInfo;
    using driscord::media::AudioDirection;

    QString displayName(const AudioDeviceInfo& device) {
        const auto name = QString::fromStdString(device.name);
        if (device.available)
            return name;
        return name.isEmpty() ? AudioEngine::tr("Unavailable device") : AudioEngine::tr("%1 (unavailable)").arg(name);
    }

    QVariantList deviceList(const std::vector<AudioDeviceInfo>& devices) {
        QVariantList out;
        for (const auto& device : devices) {
            if (!device.available)
                continue;
            out.push_back(QVariantMap{
                {QStringLiteral("id"), QString::fromStdString(device.id)},
                {QStringLiteral("name"), displayName(device)},
                {QStringLiteral("available"), device.available},
            });
        }
        return out;
    }

    int deviceIndex(const std::vector<AudioDeviceInfo>& devices, const std::string& chosen) {
        int index = 0;
        int fallback = -1;
        for (const auto& device : devices) {
            if (!device.available)
                continue;
            if (device.id == chosen)
                return index;
            if (device.id == driscord::media::kDefaultAudioDeviceId)
                fallback = index;
            ++index;
        }
        return fallback;
    }
} // namespace

AudioEngine::AudioEngine(driscord::media::AudioControls& controls, QObject* parent)
    : QObject(parent)
    , m_controls(controls) {
    m_controls.load_voice(audio_settings_store::loadVoice());
    m_meter.setInterval(kMeterIntervalMs);
    connect(&m_meter, &QTimer::timeout, this, &AudioEngine::pollMeter);
    m_ringing.setSingleShot(true);
    m_ringing.setTimerType(Qt::PreciseTimer);
    connect(&m_ringing, &QTimer::timeout, this, &AudioEngine::stopRinging);
    m_saveSettingsTimer.setSingleShot(true);
    m_saveSettingsTimer.setInterval(250);
    connect(&m_saveSettingsTimer, &QTimer::timeout, this, &AudioEngine::flushPendingSettings);
    // Defer QMediaDevices construction so Qt Multimedia does not load FFmpeg/PipeWire
    // synchronously during Application cold startup.
    QTimer::singleShot(0, this, [this] {
        QThreadPool::globalInstance()->start([self = QPointer<AudioEngine>(this)] {
            (void) QMediaDevices::audioInputs();
            if (auto* app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(
                    app,
                    [self] {
                        if (!self || self->m_devices)
                            return;
                        self->m_devices = std::make_unique<QMediaDevices>();
                        connect(self->m_devices.get(), &QMediaDevices::audioInputsChanged, self.data(), [self] {
                            if (self)
                                self->m_controls.refresh_devices();
                        });
                        connect(self->m_devices.get(), &QMediaDevices::audioOutputsChanged, self.data(), [self] {
                            if (self)
                                self->m_controls.refresh_devices();
                        });
                    },
                    Qt::QueuedConnection);
            }
        });
    });
#if QT_CONFIG(permissions)
    // macOS feeds silence, with no error, to a capture it was never asked about.
    // Asking at startup settles the answer before a call opens the microphone.
    const QMicrophonePermission permission;
    if (qApp->checkPermission(permission) == Qt::PermissionStatus::Undetermined) {
        qApp->requestPermission(permission, this, [this](const QPermission& answer) {
            qInfo() << "[audio] microphone permission:" << answer.status();
            m_controls.refresh_devices();
            emit deviceErrorChanged();
        });
    }
#endif
}

AudioEngine::~AudioEngine() {
    stopRinging();
    m_saveSettingsTimer.stop();
    m_pendingSettingsSave.reset();
    audio_settings_store::save(m_controls.settings());
    audio_settings_store::saveVoice(m_controls.voice_preferences());
}

void AudioEngine::retranslate() {
    emit audioDevicesChanged();
    emit deviceErrorChanged();
}

void AudioEngine::flushPendingSettings() {
    if (const auto pending = std::exchange(m_pendingSettingsSave, std::nullopt))
        audio_settings_store::save(*pending);
}

void AudioEngine::onSettingsChanged(driscord::media::AudioSettings settings) {
    if (settings.notification_volume <= 0)
        stopRinging();
    m_pendingSettingsSave = std::move(settings);
    m_saveSettingsTimer.start();
    emit settingsChanged();
    emit deviceChoiceChanged();
}

void AudioEngine::onDevicesListed(driscord::media::AudioDevices) {
    emit audioDevicesChanged();
    emit deviceChoiceChanged();
    emit deviceErrorChanged();
}

void AudioEngine::onDeviceApplied(driscord::media::AudioDirection, std::string, std::optional<std::string>) {
    emit deviceChoiceChanged();
}

void AudioEngine::onRefusedChoiceChanged(std::optional<driscord::media::AudioDirection>, std::string) {
    emit deviceErrorChanged();
}

void AudioEngine::onMicrophoneTestChanged(driscord::media::MicrophoneTestState) {
    const bool meterUpdated = syncMeterPolling();
    emit microphoneTestChanged();
    if (meterUpdated)
        emit meterChanged();
}

void AudioEngine::onOwnVoiceChanged(handlers::VoiceMode, handlers::VoiceMode) {
    if (voice() == VoiceMode::Deafened)
        stopRinging();
    audio_settings_store::saveVoice(m_controls.voice_preferences());
    const bool meterUpdated = syncMeterPolling();
    emit ownVoiceChanged();
    if (meterUpdated)
        emit meterChanged();
}

VoiceMode::Value AudioEngine::voice() const { return VoiceMode::fromCore(m_controls.voice()); }
VoiceMode::Value AudioEngine::announcedVoice() const {
    return VoiceMode::fromCore(m_controls.local_voice_state().announced());
}

void AudioEngine::toggleMute() {
    m_controls.toggle_mute();
    if (syncMeterPolling())
        emit meterChanged();
}
void AudioEngine::toggleDeafen() {
    m_controls.toggle_deafen();
    if (syncMeterPolling())
        emit meterChanged();
}
void AudioEngine::setPushToTalk(bool enabled, bool held) {
    m_controls.set_push_to_talk(enabled, held);
    if (syncMeterPolling())
        emit meterChanged();
}
void AudioEngine::playMessageSound() { m_controls.play_notification(driscord::media::NotificationSound::Message); }

void AudioEngine::startRinging(int durationMs) { startRinging(durationMs, driscord::media::Ringtone::Incoming); }

void AudioEngine::startOutgoingRinging(int durationMs) {
    startRinging(durationMs, driscord::media::Ringtone::Outgoing);
}

void AudioEngine::startRinging(int durationMs, driscord::media::Ringtone tone) {
    if (tone != driscord::media::Ringtone::Outgoing)
        stopRinging();
    if (tone == driscord::media::Ringtone::Incoming) {
        const auto limit =
            std::chrono::duration_cast<std::chrono::milliseconds>(driscord::client_config::kIncomingCallRingTimeout)
                .count();
        durationMs = std::min(durationMs, static_cast<int>(limit));
    }
    if (durationMs <= 0 || notificationVolume() <= 0 || voice() == VoiceMode::Deafened) {
        stopRinging();
        return;
    }
    m_ringing.start(durationMs);
    m_controls.ring(std::chrono::milliseconds(durationMs), tone);
}

void AudioEngine::stopRinging() {
    m_ringing.stop();
    m_controls.stop_ringing();
}

double AudioEngine::masterVolume() const { return m_controls.settings().master_volume; }
void AudioEngine::setMasterVolume(double volume) { m_controls.set_master_volume(static_cast<float>(volume)); }

double AudioEngine::notificationVolume() const { return m_controls.settings().notification_volume; }
void AudioEngine::setNotificationVolume(double volume) {
    m_controls.set_notification_volume(static_cast<float>(volume));
}

double AudioEngine::inputVolume() const { return m_controls.settings().input_volume; }
void AudioEngine::setInputVolume(double volume) { m_controls.set_input_volume(static_cast<float>(volume)); }

bool AudioEngine::echoCancellation() const { return m_controls.settings().processing.echo_cancellation; }
void AudioEngine::setEchoCancellation(bool enabled) {
    m_controls.update_processing(
        [enabled](driscord::media::AudioProcessingSettings& processing) { processing.echo_cancellation = enabled; });
}

QString AudioEngine::noiseSuppression() const {
    return QString::fromUtf8(
        driscord::media::noise_suppression_name(m_controls.settings().processing.noise_suppression));
}
void AudioEngine::setNoiseSuppression(const QString& name) {
    const auto mode = driscord::media::parse_noise_suppression(name.toStdString());
    if (!mode)
        return;
    m_controls.update_processing(
        [mode = *mode](driscord::media::AudioProcessingSettings& processing) { processing.noise_suppression = mode; });
}

bool AudioEngine::autoGainControl() const { return m_controls.settings().processing.auto_gain_control; }
void AudioEngine::setAutoGainControl(bool enabled) {
    m_controls.update_processing(
        [enabled](driscord::media::AudioProcessingSettings& processing) { processing.auto_gain_control = enabled; });
}

double AudioEngine::inputSensitivity() const { return m_controls.settings().input_sensitivity_dbfs; }
void AudioEngine::setInputSensitivity(double dbfs) { m_controls.set_input_sensitivity(static_cast<float>(dbfs)); }

double AudioEngine::rnnoiseThreshold() const { return m_controls.settings().rnnoise_threshold; }
void AudioEngine::setRnnoiseThreshold(double percent) { m_controls.set_rnnoise_threshold(static_cast<float>(percent)); }

bool AudioEngine::inputSensitivityAutomatic() const {
    return !driscord::media::input_gate_threshold(m_controls.settings()).has_value();
}

QVariantList AudioEngine::inputDevices() const { return deviceList(m_controls.devices().inputs); }
QVariantList AudioEngine::outputDevices() const { return deviceList(m_controls.devices().outputs); }

int AudioEngine::inputDeviceIndex() const {
    return deviceIndex(m_controls.devices().inputs, m_controls.settings().input_device);
}
int AudioEngine::outputDeviceIndex() const {
    return deviceIndex(m_controls.devices().outputs, m_controls.settings().output_device);
}

void AudioEngine::refreshAudioDevices() { m_controls.refresh_devices(); }

void AudioEngine::setInputDevice(const QString& id) { m_controls.choose_input_device(id.toStdString()); }
void AudioEngine::setOutputDevice(const QString& id) { m_controls.choose_output_device(id.toStdString()); }

QString AudioEngine::deviceError() const {
#if QT_CONFIG(permissions)
    if (qApp->checkPermission(QMicrophonePermission{}) == Qt::PermissionStatus::Denied)
        return tr("Driscord is not allowed to use the microphone. Allow it in the system settings.");
#endif
    std::string requested;
    const auto refused = m_controls.refused_device_choice(requested);
    if (!refused)
        return {};
    const auto devices = m_controls.devices();
    const std::vector<AudioDeviceInfo>* listed = nullptr;
    switch (*refused) {
        case AudioDirection::Input:
            listed = &devices.inputs;
            break;
        case AudioDirection::Output:
            listed = &devices.outputs;
            break;
    }
    if (!listed) {
        LOG_ERROR() << "[audio] device refused for an unknown direction" << static_cast<int>(*refused);
        return {};
    }
    const auto& id = requested;
    QString name;
    if (const auto found = std::ranges::find(*listed, id, &AudioDeviceInfo::id); found != listed->end())
        name = displayName(*found);
    else if (const auto named = driscord::media::audio_device_name(id); !named.empty())
        name = QString::fromStdString(named);
    else
        name = QString::fromStdString(id);
    return tr("Could not switch to %1").arg(name);
}

QmlMicrophoneTest::Value AudioEngine::microphoneTest() const {
    return QmlMicrophoneTest::fromCore(m_controls.microphone_test());
}

void AudioEngine::startMicrophoneTest() {
    m_controls.request_microphone_test(true);
    if (syncMeterPolling())
        emit meterChanged();
}
void AudioEngine::stopMicrophoneTest() {
    m_controls.request_microphone_test(false);
    if (syncMeterPolling())
        emit meterChanged();
}

void AudioEngine::pollMeter() {
    const double level = m_controls.input_level_dbfs();
    const bool open = m_controls.input_gate_open();
    if (level == m_lastInputLevel && open == m_lastInputGateOpen)
        return;
    m_lastInputLevel = level;
    m_lastInputGateOpen = open;
    emit meterChanged();
}

bool AudioEngine::syncMeterPolling() {
    const auto state = m_controls.local_voice_state();
    const bool polling = m_meterEnabled && (state.microphone_test || state.microphone_on());
    double level = silenceLevel();
    bool open = false;
    if (polling) {
        level = m_controls.input_level_dbfs();
        open = m_controls.input_gate_open();
        if (!m_meter.isActive())
            m_meter.start();
    } else if (m_meter.isActive()) {
        m_meter.stop();
    }
    const bool changed = level != m_lastInputLevel || open != m_lastInputGateOpen;
    m_lastInputLevel = level;
    m_lastInputGateOpen = open;
    return changed;
}

void AudioEngine::setMeterEnabled(bool enabled) {
    if (enabled == m_meterEnabled)
        return;
    m_meterEnabled = enabled;
    (void) syncMeterPolling();
    emit meterEnabledChanged();
    emit meterChanged();
}

double AudioEngine::inputLevel() const { return m_meter.isActive() ? m_controls.input_level_dbfs() : silenceLevel(); }
bool AudioEngine::inputGateOpen() const { return m_meter.isActive() && m_controls.input_gate_open(); }

double AudioEngine::silenceLevel() { return driscord::media::kSilenceDbfs; }

bool AudioEngine::meterEnabled() const { return m_meterEnabled; }
