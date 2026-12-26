#include "media/audio/voice_mode.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

    using driscord::media::OwnVoice;
    using handlers::VoiceMode;

    OwnVoice own_voice(VoiceMode mode, VoiceMode restore = VoiceMode::Active) {
        OwnVoice voice;
        if (mode == VoiceMode::Muted || (mode == VoiceMode::Deafened && restore == VoiceMode::Muted))
            (void) voice.toggle_mute();
        if (mode == VoiceMode::Deafened)
            (void) voice.toggle_deafen();
        EXPECT_EQ(voice.voice(), mode);
        return voice;
    }

    TEST(OwnVoice, StartsActive) {
        const OwnVoice own;
        EXPECT_EQ(own.voice(), VoiceMode::Active);
    }

    TEST(OwnVoice, PermissionMutePreservesTheUsersPreferenceAndPlayback) {
        driscord::media::LocalVoiceState state{.voice = VoiceMode::Active, .publishing_allowed = false};
        EXPECT_EQ(state.announced(), VoiceMode::Muted);
        EXPECT_FALSE(state.microphone_on());
        EXPECT_FALSE(state.playout_muted());
        EXPECT_EQ(state.voice, VoiceMode::Active);
        state.publishing_allowed = true;
        EXPECT_TRUE(state.microphone_on());
        state.voice = VoiceMode::Muted;
        EXPECT_FALSE(state.microphone_on());
        state.voice = VoiceMode::Deafened;
        state.publishing_allowed = false;
        EXPECT_EQ(state.announced(), VoiceMode::Deafened);
        EXPECT_TRUE(state.playout_muted());
    }

    TEST(OwnVoice, EveryTransition) {
        struct Row {
            OwnVoice from;
            VoiceMode muted;
            VoiceMode deafened;
        };
        const Row rows[] = {
            {own_voice(VoiceMode::Active), VoiceMode::Muted, VoiceMode::Deafened},
            {own_voice(VoiceMode::Muted), VoiceMode::Active, VoiceMode::Deafened},
            {own_voice(VoiceMode::Deafened, VoiceMode::Active), VoiceMode::Active, VoiceMode::Active},
            {own_voice(VoiceMode::Deafened, VoiceMode::Muted), VoiceMode::Active, VoiceMode::Muted},
        };
        for (const auto& row : rows) {
            SCOPED_TRACE(std::string(handlers::to_string(row.from.voice())));
            auto mute = row.from;
            EXPECT_EQ(mute.toggle_mute(), row.muted);
            auto deafen = row.from;
            EXPECT_EQ(deafen.toggle_deafen(), row.deafened);
        }
    }

} // namespace
