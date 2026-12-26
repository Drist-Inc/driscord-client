#pragma once

#include "api/gen/schemas.hpp"
#include "media/types.hpp"
#include "utils/log.hpp"

namespace driscord::media {

    struct VoicePreferences {
        bool microphone_muted = false;
        bool deafened = false;

        bool operator==(const VoicePreferences&) const = default;
    };

    class OwnVoice {
    public:
        [[nodiscard]] handlers::VoiceMode voice() const;
        [[nodiscard]] VoicePreferences preferences() const;
        void load(VoicePreferences preferences);

        handlers::VoiceMode toggle_mute();

        handlers::VoiceMode toggle_deafen();

    private:
        enum class State
        {
            Active,
            Muted,
            DeafenedActive,
            DeafenedMuted
        };
        State state_ = State::Active;
    };

    struct LocalVoiceState {
        handlers::VoiceMode voice = handlers::VoiceMode::Active;
        bool microphone_test = false;
        bool publishing_allowed = true;
        bool push_to_talk_enabled = false;
        bool push_to_talk_held = false;

        [[nodiscard]] constexpr handlers::VoiceMode announced() const noexcept {
            if (microphone_test)
                return handlers::VoiceMode::Deafened;
            if (voice == handlers::VoiceMode::Deafened)
                return voice;
            if (!publishing_allowed || (push_to_talk_enabled && !push_to_talk_held))
                return handlers::VoiceMode::Muted;
            return push_to_talk_enabled ? handlers::VoiceMode::Active : voice;
        }
        [[nodiscard]] constexpr bool microphone_on() const noexcept {
            return announced() == handlers::VoiceMode::Active;
        }
        [[nodiscard]] constexpr bool playout_muted() const noexcept {
            return announced() == handlers::VoiceMode::Deafened;
        }
    };

} // namespace driscord::media
