#include "call/peer_sound.hpp"
#include "media/audio/format.hpp"
#include "utils/log.hpp"
namespace driscord::call {
    using ConnectionId = driscord::media::Kind;
    PeerSound::Sound PeerSound::Preferences::* PeerSound::sound_of(ConnectionId kind) {
        switch (kind) {
            case ConnectionId::Unknown:
                return nullptr;
            case ConnectionId::Voice:
                return &Preferences::voice;
            case ConnectionId::Screen:
                return &Preferences::stream;
            case ConnectionId::Camera:
                return nullptr;
        }
        LOG_ERROR() << "PeerSound: no sound for media of kind " << static_cast<int>(kind);
        return nullptr;
    }

    template<typename T>
    void PeerSound::set_preference(const Key& key, ConnectionId kind, std::optional<T> Sound::* field, T value) {
        const auto sound = sound_of(kind);
        if (sound == nullptr) {
            return;
        }
        {
            std::scoped_lock lock(preferences_mtx_);
            preferences_[key].*sound.*field = value;
        }
        if (changed_) {
            changed_(key);
        }
    }

    template<typename T>
    T PeerSound::preference(const Key& key, ConnectionId kind, std::optional<T> Sound::* field, T fallback) const {
        const auto sound = sound_of(kind);
        if (sound == nullptr) {
            return fallback;
        }
        std::scoped_lock lock(preferences_mtx_);
        const auto found = preferences_.find(key);
        return found != preferences_.end() ? (found->second.*sound.*field).value_or(fallback) : fallback;
    }

    std::optional<PeerSound::Preferences> PeerSound::preferences_of(const Key& key) const {
        std::scoped_lock lock(preferences_mtx_);
        const auto found = preferences_.find(key);
        return found != preferences_.end() ? std::optional(found->second) : std::nullopt;
    }

    void PeerSound::set_volume(const Key& key, ConnectionId kind, float volume) {
        set_preference(key, kind, &Sound::volume, driscord::media::clamp_gain(volume));
    }

    float PeerSound::volume(const Key& key, ConnectionId kind) const {
        return preference(key, kind, &Sound::volume, 1.0f);
    }

    void PeerSound::set_muted(const Key& key, ConnectionId kind, bool muted) {
        set_preference(key, kind, &Sound::muted, muted);
    }

    bool PeerSound::muted(const Key& key, ConnectionId kind) const {
        return preference(key, kind, &Sound::muted, false);
    }

    float PeerSound::volume(const std::string& key, ConnectionId kind) const {
        const auto participant = parse_participant_key(key);
        return participant ? volume(*participant, kind) : 1.0f;
    }
    void PeerSound::set_volume(const std::string& key, ConnectionId kind, float value) {
        if (const auto participant = parse_participant_key(key)) {
            set_volume(*participant, kind, value);
        }
    }

    bool PeerSound::muted(const std::string& key, ConnectionId kind) const {
        const auto participant = parse_participant_key(key);
        return participant ? muted(*participant, kind) : false;
    }
    void PeerSound::set_muted(const std::string& key, ConnectionId kind, bool value) {
        if (const auto participant = parse_participant_key(key)) {
            set_muted(*participant, kind, value);
        }
    }

    PeerSound::PeerSound(Listener changed)
        : changed_(std::move(changed)) {}

} // namespace driscord::call
