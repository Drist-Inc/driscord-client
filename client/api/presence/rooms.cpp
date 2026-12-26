#include "api/presence/rooms.hpp"
#include "config.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace driscord::presence {

    namespace {
        const handlers::Peer* member_peer(const handlers::PresenceRoom& room,
                                          handlers::UserId user,
                                          const std::set<handlers::PeerId>* hidden = nullptr) {
            const handlers::Peer* result = nullptr;
            for (const auto& peer : room.peers) {
                if (peer.user.id != user || (hidden && hidden->contains(peer.id)))
                    continue;
                if (!result)
                    result = &peer;
                if (std::ranges::find(peer.publishing, handlers::ConnectionId::Screen) != peer.publishing.end())
                    return &peer;
            }
            return result;
        }
    } // namespace

    int64_t smooth_room_start(std::optional<int64_t> previous_start_ms, int64_t now_ms, int64_t elapsed_ms) {
        const int64_t start = now_ms - std::max<int64_t>(0, elapsed_ms);
        return previous_start_ms &&
                       std::abs(start - *previous_start_ms) <
                           std::chrono::duration_cast<std::chrono::milliseconds>(client_config::kRoomClockTolerance)
                               .count()
                   ? *previous_start_ms
                   : start;
    }

    std::string format_elapsed(std::chrono::milliseconds elapsed) {
        const int64_t total = elapsed.count() > 0 ? elapsed.count() / 1000 : 0;
        const auto two = [](int64_t n) { return n < 10 ? "0" + std::to_string(n) : std::to_string(n); };
        return two(total / 3600) + ":" + two(total / 60 % 60) + ":" + two(total % 60);
    }

    Rooms::Rooms(Changed changed, Clock now)
        : changed_(std::move(changed))
        , now_(now ? std::move(now) : Clock([] {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
        })) {}

    void Rooms::replace(const std::vector<handlers::PresenceRoom>& rooms) {
        if (ended_) {
            return;
        }
        std::map<handlers::ChannelId, handlers::PresenceRoom> held;
        for (const auto& room : rooms) {
            if (!room.peers.empty()) {
                held.insert_or_assign(room.channel_id, room);
            }
        }
        std::erase_if(suppressed_, [&held](const auto& entry) { return !held.contains(entry.first); });
        for (const auto& [channel, room] : held) {
            reconcile_suppressed(room);
            suppress_elsewhere(room);
        }
        if (held == rooms_) {
            return;
        }
        const auto now = now_();
        std::map<handlers::ChannelId, int64_t> started;
        for (const auto& [channel, room] : held) {
            started.emplace(channel, room_start(room, now));
            prefer_arriving_members(room);
        }
        rooms_ = std::move(held);
        started_ = std::move(started);
        keep_listed_members();
        changed();
    }

    void Rooms::update(const handlers::PresenceRoom& room) {
        if (ended_) {
            return;
        }
        reconcile_suppressed(room);
        suppress_elsewhere(room);
        const auto it = rooms_.find(room.channel_id);
        if (room.peers.empty()) {
            if (it == rooms_.end()) {
                return;
            }
            rooms_.erase(it);
            started_.erase(room.channel_id);
        } else if (it != rooms_.end() && it->second == room) {
            return;
        } else {
            const auto start = room_start(room, now_());
            prefer_arriving_members(room);
            rooms_.insert_or_assign(room.channel_id, room);
            started_.insert_or_assign(room.channel_id, start);
        }
        keep_listed_members();
        changed();
    }

    void Rooms::prefer_arriving_members(const handlers::PresenceRoom& next) {
        const auto* previous = room(next.channel_id);
        for (const auto& peer : next.peers) {
            if (!peer.user.id)
                continue;
            // Refreshing an old room can still report the departing participant's original SID.
            if (previous && std::ranges::any_of(previous->peers, [&peer](const handlers::Peer& held) {
                    return held.id == peer.id && held.user.id == peer.user.id;
                }))
                continue;
            listed_channels_.insert_or_assign(std::pair{next.server_id, *peer.user.id}, next.channel_id);
        }
    }

    void Rooms::keep_listed_members() {
        decltype(listed_channels_) present;
        for (const auto& [channel, room] : rooms_) {
            for (const auto& peer : room.peers) {
                if (!peer.user.id)
                    continue;
                const auto key = std::pair{room.server_id, *peer.user.id};
                const auto preferred = listed_channels_.find(key);
                if (preferred != listed_channels_.end() && preferred->second == channel)
                    present.insert_or_assign(key, channel);
                else
                    present.try_emplace(key, channel);
            }
        }
        listed_channels_ = std::move(present);
    }

    bool Rooms::listed_in_channel(const handlers::PresenceRoom& room, handlers::UserId user) const {
        const auto listed = listed_channels_.find({room.server_id, user});
        return listed == listed_channels_.end() || listed->second == room.channel_id;
    }

    bool Rooms::shows_listed_member(const handlers::PresenceRoom& room, handlers::UserId user) const {
        if (local_room_ && member_peer(*local_room_, user))
            return local_room_->channel_id == room.channel_id;
        if (!listed_in_channel(room, user))
            return false;
        const auto* hidden = suppressed_peers(room.channel_id, user);
        return !hidden || (!hidden->empty() && member_peer(room, user, hidden));
    }

    void Rooms::set_local_room(handlers::UserId self, std::optional<handlers::PresenceRoom> room) {
        if (ended_ || (local_self_ == self && local_room_ == room))
            return;
        if (local_room_) {
            const bool same_channel = room && room->channel_id == local_room_->channel_id;
            if (!same_channel)
                suppress(local_room_->channel_id, local_self_.value_or(self));
            for (const auto& peer : local_room_->peers) {
                if (!peer.user.id)
                    continue;
                const auto user = *peer.user.id;
                if (same_channel && !member_peer(*room, user))
                    suppress(local_room_->channel_id, user);
            }
        }
        local_self_ = self;
        local_room_ = std::move(room);
        if (local_room_) {
            if (auto held = suppressed_.find(local_room_->channel_id); held != suppressed_.end()) {
                std::erase_if(held->second,
                              [this](const auto& entry) { return member_peer(*local_room_, entry.first) != nullptr; });
                if (held->second.empty())
                    suppressed_.erase(held);
            }
            for (const auto& [channel, held] : rooms_) suppress_elsewhere(held);
        }
        changed();
    }

    void Rooms::member_replaced(handlers::UserId user, handlers::ChannelId channel) {
        const auto held = suppressed_.find(channel);
        if (ended_ || held == suppressed_.end() || !held->second.erase(user))
            return;
        if (held->second.empty())
            suppressed_.erase(held);
        changed();
    }

    void Rooms::suppress(handlers::ChannelId channel, handlers::UserId user) {
        auto& hidden = suppressed_[channel][user];
        if (const auto* held = room(channel)) {
            for (const auto& peer : held->peers) {
                if (peer.user.id == user)
                    hidden.insert(peer.id);
            }
        }
    }

    const std::set<handlers::PeerId>* Rooms::suppressed_peers(handlers::ChannelId channel,
                                                              handlers::UserId user) const {
        const auto held = suppressed_.find(channel);
        if (held == suppressed_.end())
            return nullptr;
        const auto found = held->second.find(user);
        return found == held->second.end() ? nullptr : &found->second;
    }

    void Rooms::reconcile_suppressed(const handlers::PresenceRoom& room) {
        const auto held = suppressed_.find(room.channel_id);
        if (held == suppressed_.end())
            return;
        for (auto& [user, hidden] : held->second) {
            if (hidden.empty()) {
                for (const auto& peer : room.peers) {
                    if (peer.user.id == user)
                        hidden.insert(peer.id);
                }
            }
        }
        std::erase_if(held->second, [&room](const auto& entry) {
            return std::ranges::none_of(room.peers, [&entry](const auto& peer) {
                return peer.user.id == entry.first && entry.second.contains(peer.id);
            });
        });
        if (held->second.empty())
            suppressed_.erase(held);
    }

    void Rooms::suppress_elsewhere(const handlers::PresenceRoom& room) {
        if (!local_room_ || room.channel_id == local_room_->channel_id)
            return;
        for (const auto& peer : room.peers) {
            if (peer.user.id && peer.user.id != local_self_ && member_peer(*local_room_, *peer.user.id))
                suppressed_[room.channel_id][*peer.user.id].insert(peer.id);
        }
    }

    std::optional<MemberPresence> Rooms::member(handlers::UserId user,
                                                std::span<const handlers::ChannelId> channels) const {
        if (ended_)
            return std::nullopt;
        if (local_room_) {
            if (const auto* peer = member_peer(*local_room_, user)) {
                if (std::ranges::find(channels, local_room_->channel_id) != channels.end())
                    return MemberPresence{.channel_id = local_room_->channel_id, .peer = *peer, .local = true};
                return std::nullopt;
            }
        }
        for (const auto channel : channels) {
            if (local_room_ && channel == local_room_->channel_id)
                continue;
            const auto* held = room(channel);
            if (!held || !listed_in_channel(*held, user))
                continue;
            const auto* hidden = suppressed_peers(channel, user);
            if (hidden && hidden->empty())
                continue;
            if (const auto* peer = member_peer(*held, user, hidden))
                return MemberPresence{.channel_id = channel, .peer = *peer};
        }
        return std::nullopt;
    }

    std::optional<MemberPresence> Rooms::member_in_server(handlers::UserId user,
                                                          handlers::ServerId server,
                                                          std::span<const handlers::ChannelId> known_channels) const {
        std::vector<handlers::ChannelId> channels(known_channels.begin(), known_channels.end());
        for (const auto& [channel, presence] : rooms_) {
            if (presence.server_id == server)
                channels.push_back(channel);
        }
        if (local_room_ && local_room_->server_id == server)
            channels.push_back(local_room_->channel_id);
        return member(user, channels);
    }

    int64_t Rooms::room_start(const handlers::PresenceRoom& next, int64_t now_ms) const {
        const auto previous_start = started_at_ms(next.channel_id);
        const int64_t start = smooth_room_start(previous_start, now_ms, next.elapsed_ms);
        const auto* previous = room(next.channel_id);
        if (!previous_start || !previous) {
            return start;
        }
        const bool occupied = std::ranges::any_of(previous->peers, [&next](const handlers::Peer& held) {
            return std::ranges::any_of(next.peers, [&held](const handlers::Peer& peer) { return peer.id == held.id; });
        });
        return occupied ? std::min(*previous_start, start) : start;
    }

    void Rooms::changed() {
        if (changed_) {
            changed_();
        }
    }

    std::optional<int64_t> Rooms::started_at_ms(handlers::ChannelId channel_id) const {
        const auto it = started_.find(channel_id);
        return it != started_.end() ? std::optional(it->second) : std::nullopt;
    }

    const handlers::PresenceRoom* Rooms::room(handlers::ChannelId channel_id) const {
        const auto it = rooms_.find(channel_id);
        return it != rooms_.end() ? &it->second : nullptr;
    }

    const std::map<handlers::ChannelId, handlers::PresenceRoom>& Rooms::rooms() const noexcept { return rooms_; }

    std::map<handlers::ServerId, Rooms::Activity> Rooms::server_activity() const {
        return server_activity(std::nullopt);
    }

    std::map<handlers::ServerId, Rooms::Activity>
    Rooms::server_activity(std::span<const handlers::ChannelId> channels) const {
        return server_activity(std::optional{channels});
    }

    std::map<handlers::ServerId, Rooms::Activity>
    Rooms::server_activity(std::optional<std::span<const handlers::ChannelId>> channels) const {
        std::map<handlers::ServerId, Activity> result;
        if (ended_)
            return result;
        const auto include = [&result, channels](const handlers::PresenceRoom& room, const handlers::Peer& peer) {
            if (room.server_id.value <= 0 ||
                (channels && std::ranges::find(*channels, room.channel_id) == channels->end()))
                return;
            const auto held = result.try_emplace(room.server_id, Activity::Voice).first;
            if (std::ranges::find(peer.publishing, handlers::ConnectionId::Screen) != peer.publishing.end())
                held->second = Activity::Stream;
        };
        for (const auto& [channel, room] : rooms_) {
            if (local_room_ && channel == local_room_->channel_id)
                continue;
            const auto hidden = suppressed_.find(channel);
            for (const auto& peer : room.peers) {
                if (peer.user.id) {
                    const auto user = *peer.user.id;
                    if (local_room_ && member_peer(*local_room_, user))
                        continue;
                    if (hidden != suppressed_.end()) {
                        const auto found = hidden->second.find(user);
                        if (found != hidden->second.end() && (found->second.empty() || found->second.contains(peer.id)))
                            continue;
                    }
                }
                include(room, peer);
            }
        }
        if (local_room_)
            for (const auto& peer : local_room_->peers) include(*local_room_, peer);
        return result;
    }

    void Rooms::end() { ended_ = true; }

    bool Rooms::ended() const noexcept { return ended_; }

} // namespace driscord::presence
