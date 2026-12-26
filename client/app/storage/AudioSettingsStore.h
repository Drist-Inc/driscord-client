#pragma once

#include "call/peer_sound.hpp"
#include "media/audio/settings.hpp"
#include "media/audio/voice_mode.hpp"
#include <QString>

namespace audio_settings_store {

    [[nodiscard]] driscord::media::AudioSettings load();
    void save(const driscord::media::AudioSettings& settings);
    [[nodiscard]] driscord::media::VoicePreferences loadVoice();
    void saveVoice(driscord::media::VoicePreferences preferences);
    void loadPeers(driscord::call::PeerSound& sound);
    void savePeer(const driscord::ParticipantKey& key, const driscord::call::PeerSound::Preferences& preferences);
    [[nodiscard]] bool activityAutoListen();
    void saveActivityAutoListen(bool enabled);
    [[nodiscard]] bool activityMuted(handlers::ServerId server, handlers::ChannelId channel, const QString& appId = {});
    void
    saveActivityMuted(handlers::ServerId server, handlers::ChannelId channel, bool muted, const QString& appId = {});

} // namespace audio_settings_store
