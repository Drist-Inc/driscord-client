#include "storage/AudioSettingsStore.h"
#include <QSettings>
#include <QString>
#include <cmath>
#include <string>
#include <utility>

namespace {
    constexpr auto kInputDevice = "audio/inputDevice";
    constexpr auto kOutputDevice = "audio/outputDevice";
    constexpr auto kEchoCancellation = "audio/echoCancellation";
    constexpr auto kNoiseSuppression = "audio/noiseSuppression";
    constexpr auto kAutoGainControl = "audio/autoGainControl";
    constexpr auto kInputSensitivity = "audio/inputSensitivity";
    constexpr auto kRnnoiseThreshold = "audio/rnnoiseThreshold";
    constexpr auto kLegacyDrispGroup = "audio/drisp";
    constexpr auto kInputVolume = "audio/inputVolume";
    constexpr auto kOutputVolume = "audio/outputVolume";
    constexpr auto kNotificationVolume = "audio/notificationVolume";
    constexpr auto kAttenuation = "audio/attenuation";
    constexpr auto kPeers = "audio/peers";
    constexpr auto kOwnMuted = "audio/ownVoice/muted";
    constexpr auto kOwnDeafened = "audio/ownVoice/deafened";

    bool persistentPeer(const driscord::ParticipantKey& key) {
        const auto* user = std::get_if<handlers::UserId>(&key);
        return user && user->value > 0;
    }

    std::optional<float> storedPeerVolume(const QSettings& stored, const QString& key) {
        const auto value = stored.value(key);
        bool valid = false;
        const auto volume = value.toDouble(&valid);
        if (!valid || value.metaType().id() == QMetaType::Bool || !std::isfinite(volume))
            return std::nullopt;
        return static_cast<float>(volume);
    }

    std::optional<bool> storedPeerMuted(const QSettings& stored, const QString& key) {
        const auto value = stored.value(key).toString().trimmed().toLower();
        if (value == QStringLiteral("true") || value == QStringLiteral("1"))
            return true;
        if (value == QStringLiteral("false") || value == QStringLiteral("0"))
            return false;
        return std::nullopt;
    }

    void saveSound(QSettings& stored, const QString& prefix, const driscord::call::PeerSound::Sound& sound) {
        const auto volumeKey = prefix + QStringLiteral("/volume");
        if (sound.volume)
            stored.setValue(volumeKey, static_cast<double>(*sound.volume));
        else
            stored.remove(volumeKey);
        const auto mutedKey = prefix + QStringLiteral("/muted");
        if (sound.muted)
            stored.setValue(mutedKey, *sound.muted);
        else
            stored.remove(mutedKey);
    }

    std::string storedString(const QSettings& stored, const char* key, const std::string& fallback) {
        return stored.value(key, QString::fromStdString(fallback)).toString().toStdString();
    }

    float storedFloat(const QSettings& stored, const char* key, float fallback) {
        return static_cast<float>(stored.value(key, static_cast<double>(fallback)).toDouble());
    }

    driscord::media::NoiseSuppression storedNoiseSuppression(const QSettings& stored,
                                                             driscord::media::NoiseSuppression fallback) {
        const auto name = stored.value(kNoiseSuppression).toString();
        if (const auto mode = driscord::media::parse_noise_suppression(name.toStdString()))
            return *mode;
        if (name == QStringLiteral("false"))
            return driscord::media::NoiseSuppression::Off;
        if (name == QStringLiteral("true"))
            return driscord::media::NoiseSuppression::Rnnoise;
        return fallback;
    }
} // namespace

namespace audio_settings_store {

    bool activityAutoListen() {
        return storedPeerMuted(QSettings{}, QStringLiteral("audio/activities/autoListen")).value_or(false);
    }

    void saveActivityAutoListen(bool enabled) {
        QSettings stored;
        stored.setValue(QStringLiteral("audio/activities/autoListen"), enabled);
    }

    bool activityMuted(handlers::ServerId server, handlers::ChannelId channel, const QString& appId) {
        const QSettings stored;
        const auto key =
            QStringLiteral("audio/activities/%1:%2/").arg(server.value).arg(channel.value) +
            (appId.isEmpty() ? QString{} : QString::fromLatin1(appId.toUtf8().toHex()) + QLatin1Char('/')) +
            QStringLiteral("muted");
        if (!appId.isEmpty() && !stored.contains(key)) {
            const auto legacyKey = QStringLiteral("audio/activities/%1:%2/muted").arg(server.value).arg(channel.value);
            return storedPeerMuted(stored, legacyKey).value_or(false);
        }
        return storedPeerMuted(stored, key).value_or(false);
    }

    void saveActivityMuted(handlers::ServerId server, handlers::ChannelId channel, bool muted, const QString& appId) {
        if (server.value <= 0 || channel.value <= 0)
            return;
        QSettings stored;
        const auto key =
            QStringLiteral("audio/activities/%1:%2/").arg(server.value).arg(channel.value) +
            (appId.isEmpty() ? QString{} : QString::fromLatin1(appId.toUtf8().toHex()) + QLatin1Char('/')) +
            QStringLiteral("muted");
        stored.setValue(key, muted);
    }

    driscord::media::VoicePreferences loadVoice() {
        const QSettings stored;
        return {.microphone_muted = storedPeerMuted(stored, QString::fromLatin1(kOwnMuted)).value_or(false),
                .deafened = storedPeerMuted(stored, QString::fromLatin1(kOwnDeafened)).value_or(false)};
    }

    void saveVoice(driscord::media::VoicePreferences preferences) {
        QSettings stored;
        stored.setValue(kOwnMuted, preferences.microphone_muted);
        stored.setValue(kOwnDeafened, preferences.deafened);
    }

    driscord::media::AudioSettings load() {
        const QSettings stored;
        const driscord::media::AudioSettings defaults;
        driscord::media::AudioSettings settings;
        settings.input_device = storedString(stored, kInputDevice, defaults.input_device);
        settings.output_device = storedString(stored, kOutputDevice, defaults.output_device);
        settings.master_volume = storedFloat(stored, kOutputVolume, defaults.master_volume);
        settings.notification_volume = storedFloat(stored, kNotificationVolume, defaults.notification_volume);
        settings.input_volume = storedFloat(stored, kInputVolume, defaults.input_volume);
        settings.processing.echo_cancellation =
            stored.value(kEchoCancellation, defaults.processing.echo_cancellation).toBool();
#ifdef Q_OS_WASM
        const auto defaultNoiseSuppression = driscord::media::NoiseSuppression::WebRtc;
#else
        const auto defaultNoiseSuppression = defaults.processing.noise_suppression;
#endif
        settings.processing.noise_suppression = storedNoiseSuppression(stored, defaultNoiseSuppression);
        settings.processing.auto_gain_control =
            stored.value(kAutoGainControl, defaults.processing.auto_gain_control).toBool();
        settings.input_sensitivity_dbfs = storedFloat(stored, kInputSensitivity, defaults.input_sensitivity_dbfs);
        settings.rnnoise_threshold = storedFloat(stored, kRnnoiseThreshold, defaults.rnnoise_threshold);
        return settings.normalized();
    }

    void save(const driscord::media::AudioSettings& settings) {
        QSettings stored;
        stored.setValue(kInputDevice, QString::fromStdString(settings.input_device));
        stored.setValue(kOutputDevice, QString::fromStdString(settings.output_device));
        stored.setValue(kOutputVolume, static_cast<double>(settings.master_volume));
        stored.setValue(kNotificationVolume, static_cast<double>(settings.notification_volume));
        stored.setValue(kInputVolume, static_cast<double>(settings.input_volume));
        stored.setValue(kEchoCancellation, settings.processing.echo_cancellation);
        stored.setValue(
            kNoiseSuppression,
            QString::fromUtf8(driscord::media::noise_suppression_name(settings.processing.noise_suppression)));
        stored.setValue(kAutoGainControl, settings.processing.auto_gain_control);
        stored.setValue(kInputSensitivity, static_cast<double>(settings.input_sensitivity_dbfs));
        stored.setValue(kRnnoiseThreshold, static_cast<double>(settings.rnnoise_threshold));
        stored.remove(kLegacyDrispGroup);
        stored.remove(kAttenuation);
    }

    void loadPeers(driscord::call::PeerSound& sound) {
        QSettings stored;
        stored.beginGroup(kPeers);
        for (const auto& group : stored.childGroups()) {
            const auto key = driscord::parse_participant_key(group.toStdString());
            if (!key || !persistentPeer(*key))
                continue;
            stored.beginGroup(group);
            for (const auto& [kind, prefix] : {std::pair{driscord::media::Kind::Voice, QStringLiteral("voice/")},
                                               std::pair{driscord::media::Kind::Screen, QStringLiteral("stream/")}}) {
                if (const auto volume = storedPeerVolume(stored, prefix + QStringLiteral("volume")))
                    sound.set_volume(*key, kind, *volume);
                if (const auto muted = storedPeerMuted(stored, prefix + QStringLiteral("muted")))
                    sound.set_muted(*key, kind, *muted);
            }
            stored.endGroup();
        }
    }

    void savePeer(const driscord::ParticipantKey& key, const driscord::call::PeerSound::Preferences& preferences) {
        if (!persistentPeer(key))
            return;
        QSettings stored;
        stored.beginGroup(QString::fromLatin1(kPeers) + QStringLiteral("/") +
                          QString::fromStdString(driscord::to_string(key)));
        saveSound(stored, QStringLiteral("voice"), preferences.voice);
        saveSound(stored, QStringLiteral("stream"), preferences.stream);
    }

} // namespace audio_settings_store
