#pragma once

#include "call/participant_key.hpp"
#include "call/room_events.hpp"
#include "media/livekit_client.hpp"
#include <livekit_rtc.pb.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace driscord {
    class ParticipantRoster {
    public:
        void reset(const livekit::JoinResponse& join);
        void update(const livekit::ParticipantInfo& participant);
        void stream_state(const std::string& participant_sid, const std::string& track_sid, bool paused);
        void quality(const std::string& participant_sid, int quality);
        [[nodiscard]] std::vector<call::ParticipantView> rows(const std::set<std::string>& watched) const;
        [[nodiscard]] std::optional<std::string> key_of(const std::string& participant_sid) const;
        [[nodiscard]] std::optional<std::string> identity_of(const std::string& key) const;
        [[nodiscard]] std::optional<std::string> sid_of(const std::string& identity) const;
        [[nodiscard]] const livekit::ParticipantInfo* participant(const std::string& sid) const;
        [[nodiscard]] bool waiting_for_first_peer(const ParticipantRoster& standby) const;
        [[nodiscard]] bool streaming(const std::string& identity) const;
        [[nodiscard]] std::set<std::string> screen_viewers(const std::string& identity) const;
        [[nodiscard]] std::vector<media::LiveKitTrack> remote_tracks() const;
        void clear();

    private:
        struct Entry {
            livekit::ParticipantInfo info;
            std::set<std::string> paused;
            int quality = -1;
        };
        std::map<std::string, Entry> entries_;
        std::map<std::string, std::string> identities_;
        std::string self_;
    };
} // namespace driscord
