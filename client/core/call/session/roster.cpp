#include "call/session/roster.hpp"
#include "call/participant_key.hpp"
#include "media/livekit_tracks.hpp"
#include <algorithm>
#include <rfl/json.hpp>

namespace driscord {
    void ParticipantRoster::reset(const livekit::JoinResponse& join) {
        clear();
        self_ = join.participant().sid();
        update(join.participant());
        for (const auto& peer : join.other_participants()) update(peer);
    }

    void ParticipantRoster::update(const livekit::ParticipantInfo& participant) {
        if (participant.sid().empty() || participant.identity().empty())
            return;
        const auto old = entries_.find(participant.sid());
        if (old != entries_.end() && (old->second.info.identity() != participant.identity() ||
                                      old->second.info.version() > participant.version() ||
                                      (old->second.info.state() == livekit::ParticipantInfo::DISCONNECTED &&
                                       participant.state() != livekit::ParticipantInfo::DISCONNECTED)))
            return;
        const auto identity = identities_.find(participant.identity());
        if (participant.state() != livekit::ParticipantInfo::DISCONNECTED && identity != identities_.end() &&
            identity->second != participant.sid()) {
            auto& previous = entries_.at(identity->second);
            if (media::detail::participant_is_older_connection(participant, previous.info))
                return;
            previous.info.set_state(livekit::ParticipantInfo::DISCONNECTED);
        }
        auto& entry = entries_[participant.sid()];
        entry.info = participant;
        std::erase_if(entry.paused, [&](const auto& sid) {
            return std::ranges::none_of(participant.tracks(), [&](const auto& track) { return track.sid() == sid; });
        });
        if (participant.state() == livekit::ParticipantInfo::DISCONNECTED) {
            if (identity != identities_.end() && identity->second == participant.sid())
                identities_.erase(identity);
        } else {
            identities_[participant.identity()] = participant.sid();
        }
    }

    void
    ParticipantRoster::stream_state(const std::string& participant_sid, const std::string& track_sid, bool paused) {
        const auto it = entries_.find(participant_sid);
        if (!participant(participant_sid) || it == entries_.end())
            return;
        if (std::ranges::none_of(it->second.info.tracks(), [&](const auto& track) { return track.sid() == track_sid; }))
            return;
        if (paused)
            it->second.paused.insert(track_sid);
        else
            it->second.paused.erase(track_sid);
    }

    void ParticipantRoster::quality(const std::string& participant_sid, int quality) {
        if (participant(participant_sid))
            entries_.at(participant_sid).quality = quality;
    }

    std::vector<call::ParticipantView> ParticipantRoster::rows(const std::set<std::string>& watched) const {
        std::vector<call::ParticipantView> rows;
        for (const auto& [identity, sid] : identities_) {
            const auto& entry = entries_.at(sid);
            call::ParticipantView row;
            row.key = participant_key_from_identity(identity);
            row.peer_id = sid;
            row.user.id = identity_user_id(identity);
            row.self = sid == self_;
            row.connection_quality = entry.quality;
            const auto voice = entry.info.attributes().find("voice");
            if (voice != entry.info.attributes().end()) {
                if (voice->second == "deafened")
                    row.voice = handlers::VoiceMode::Deafened;
                else if (voice->second == "muted")
                    row.voice = handlers::VoiceMode::Muted;
            }
            for (const auto& track : entry.info.tracks()) {
                if (track.source() == livekit::MICROPHONE && track.muted() &&
                    row.voice != handlers::VoiceMode::Deafened)
                    row.voice = handlers::VoiceMode::Muted;
                if (track.source() == livekit::SCREEN_SHARE) {
                    row.stream = call::stream_of(true, watched.contains(identity));
                    row.screen_paused = entry.paused.contains(track.sid());
                }
                if (track.source() == livekit::CAMERA && !track.muted()) {
                    row.camera = true;
                    row.camera_paused = entry.paused.contains(track.sid());
                }
            }
            if (call::streaming(row.stream)) {
                auto viewers = screen_viewers(identity);
                const auto own = entries_.find(self_);
                if (own != entries_.end() && sid != self_) {
                    const auto key = participant_key_from_identity(own->second.info.identity());
                    viewers.erase(key);
                    if (watched.contains(identity))
                        viewers.insert(key);
                }
                row.viewers.assign(viewers.begin(), viewers.end());
            }
            rows.push_back(std::move(row));
        }
        return rows;
    }

    const livekit::ParticipantInfo* ParticipantRoster::participant(const std::string& sid) const {
        const auto it = entries_.find(sid);
        if (it == entries_.end())
            return nullptr;
        const auto identity = identities_.find(it->second.info.identity());
        return identity != identities_.end() && identity->second == sid ? &it->second.info : nullptr;
    }

    bool ParticipantRoster::waiting_for_first_peer(const ParticipantRoster& standby) const {
        bool waiting = false;
        for (const auto& [identity, sid] : identities_) {
            if (sid == self_ || entries_.at(sid).info.state() != livekit::ParticipantInfo::ACTIVE)
                continue;
            const auto next = standby.identities_.find(identity);
            if (next != standby.identities_.end() &&
                standby.entries_.at(next->second).info.state() == livekit::ParticipantInfo::ACTIVE)
                return false;
            waiting = true;
        }
        return waiting;
    }

    std::optional<std::string> ParticipantRoster::key_of(const std::string& sid) const {
        const auto* peer = participant(sid);
        return peer ? std::optional(participant_key_from_identity(peer->identity())) : std::nullopt;
    }

    std::optional<std::string> ParticipantRoster::identity_of(const std::string& key) const {
        auto identity = identity_from_key(key);
        return identity && identities_.contains(*identity) ? identity : std::nullopt;
    }

    std::optional<std::string> ParticipantRoster::sid_of(const std::string& identity) const {
        const auto found = identities_.find(identity);
        return found == identities_.end() ? std::nullopt : std::optional<std::string>(found->second);
    }

    std::vector<media::LiveKitTrack> ParticipantRoster::remote_tracks() const {
        std::vector<media::LiveKitTrack> tracks;
        for (const auto& [identity, sid] : identities_) {
            if (sid == self_)
                continue;
            for (const auto& track : entries_.at(sid).info.tracks()) {
                if (!track.sid().empty() && track.source() != livekit::UNKNOWN)
                    tracks.push_back({sid, identity, track});
            }
        }
        return tracks;
    }

    bool ParticipantRoster::streaming(const std::string& identity) const {
        const auto sid = identities_.find(identity);
        return sid != identities_.end() &&
               std::ranges::any_of(entries_.at(sid->second).info.tracks(),
                                   [](const auto& track) { return track.source() == livekit::SCREEN_SHARE; });
    }

    std::set<std::string> ParticipantRoster::screen_viewers(const std::string& target) const {
        std::set<std::string> viewers;
        for (const auto& [identity, sid] : identities_) {
            if (identity == target)
                continue;
            const auto& attributes = entries_.at(sid).info.attributes();
            const auto watching = attributes.find("watching");
            if (watching == attributes.end())
                continue;
            const auto targets = rfl::json::read<std::vector<std::string>>(watching->second);
            if (targets && std::ranges::find(*targets, target) != targets->end())
                viewers.insert(participant_key_from_identity(identity));
        }
        return viewers;
    }

    void ParticipantRoster::clear() {
        entries_.clear();
        identities_.clear();
        self_.clear();
    }
} // namespace driscord
