#include "media/audio/voice_mode.hpp"

namespace driscord::media {

    VoicePreferences OwnVoice::preferences() const {
        switch (state_) {
            case State::Active:
                return {};
            case State::Muted:
                return {.microphone_muted = true};
            case State::DeafenedActive:
                return {.deafened = true};
            case State::DeafenedMuted:
                return {.microphone_muted = true, .deafened = true};
        }
        LOG_ERROR() << "Own voice: unknown state " << static_cast<int>(state_);
        return {};
    }

    void OwnVoice::load(VoicePreferences preferences) {
        if (preferences.deafened)
            state_ = preferences.microphone_muted ? State::DeafenedMuted : State::DeafenedActive;
        else
            state_ = preferences.microphone_muted ? State::Muted : State::Active;
    }

    handlers::VoiceMode OwnVoice::voice() const {
        switch (state_) {
            case State::Active:
                return handlers::VoiceMode::Active;
            case State::Muted:
                return handlers::VoiceMode::Muted;
            case State::DeafenedActive:
            case State::DeafenedMuted:
                return handlers::VoiceMode::Deafened;
        }
        LOG_ERROR() << "Own voice: unknown state " << static_cast<int>(state_);
        return handlers::VoiceMode::Active;
    }

    handlers::VoiceMode OwnVoice::toggle_mute() {
        state_ = state_ == State::Active ? State::Muted : State::Active;
        return voice();
    }

    handlers::VoiceMode OwnVoice::toggle_deafen() {
        switch (state_) {
            case State::Active:
                state_ = State::DeafenedActive;
                return voice();
            case State::Muted:
                state_ = State::DeafenedMuted;
                return voice();
            case State::DeafenedActive:
                state_ = State::Active;
                return voice();
            case State::DeafenedMuted:
                state_ = State::Muted;
                return voice();
        }
        LOG_ERROR() << "Own voice: unknown state " << static_cast<int>(state_);
        return voice();
    }

} // namespace driscord::media
