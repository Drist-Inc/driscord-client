#pragma once
#include "call/participant_key.hpp"
#include "media/types.hpp"
#include <functional>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace driscord::call {
    class PeerSound {
    public:
        using Key = ParticipantKey;
        using Listener = std::function<void(const Key&)>;
        explicit PeerSound(Listener changed = {});
        struct Sound {
            std::optional<float> volume;
            std::optional<bool> muted;
        };

        struct Preferences {
            Sound voice;
            Sound stream;
        };

        void set_volume(const Key& key, driscord::media::Kind kind, float value);
        [[nodiscard]] float volume(const Key& key, driscord::media::Kind kind) const;
        void set_muted(const Key& key, driscord::media::Kind kind, bool value);
        [[nodiscard]] bool muted(const Key& key, driscord::media::Kind kind) const;
        void set_volume(const std::string& key, driscord::media::Kind kind, float value);
        [[nodiscard]] float volume(const std::string& key, driscord::media::Kind kind) const;
        void set_muted(const std::string& key, driscord::media::Kind kind, bool value);
        [[nodiscard]] bool muted(const std::string& key, driscord::media::Kind kind) const;
        [[nodiscard]] std::optional<Preferences> preferences_of(const Key& key) const;

    private:
        template<typename T>
        void set_preference(const Key& key, driscord::media::Kind kind, std::optional<T> Sound::* field, T value);
        template<typename T>
        T preference(const Key& key, driscord::media::Kind kind, std::optional<T> Sound::* field, T fallback) const;
        static Sound Preferences::* sound_of(driscord::media::Kind kind);
        const Listener changed_;
        mutable std::mutex preferences_mtx_;
        std::unordered_map<Key, Preferences> preferences_;
    };
} // namespace driscord::call
