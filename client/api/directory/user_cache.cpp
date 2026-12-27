#include "api/directory/user_cache.hpp"

#include "api/gen/operations.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <utility>

namespace driscord::directory {

    UserCache::UserCache(handlers::RestApi api, Changed changed)
        : api_(api)
        , changed_(std::move(changed)) {}

    bool UserCache::offer(const handlers::User& user) {
        if (state_ == State::Ended || !user.id) {
            return false;
        }
        const auto id = *user.id;
        wanted_.erase(id);
        const auto [it, added] = users_.try_emplace(id, user);
        if (!added) {
            auto& held = it->second;
            if (restored_.erase(id)) {
                // Cached versions and private fields are presentation hints.
                // The first live profile replaces them in full.
                held = user;
            } else if (user.version > held.version) {
                auto email = held.email;
                const auto visibility = held.visibility;
                held = user;
                if (!held.email) {
                    held.email = std::move(email);
                }
                if (!held.visibility) {
                    held.visibility = visibility;
                }
            } else if (user.version == held.version) {
                bool changed = false;
                if (!held.email && user.email) {
                    held.email = user.email;
                    changed = true;
                }
                if (user.visibility && held.visibility != user.visibility) {
                    held.visibility = user.visibility;
                    changed = true;
                }
                if (!changed) {
                    return false;
                }
            } else {
                return false;
            }
        }
        if (changed_) {
            changed_(id);
        }
        return true;
    }

    void UserCache::offer(const std::vector<handlers::User>& users) {
        for (const auto& user : users) {
            offer(user);
        }
    }

    bool UserCache::restore(const handlers::User& user) {
        if (state_ == State::Ended || !user.id || user.id->value <= 0 || users_.contains(*user.id))
            return false;
        const auto id = *user.id;
        users_.emplace(id, user);
        restored_.insert(id);
        if (changed_)
            changed_(id);
        return true;
    }

    void UserCache::pause() {
        if (state_ == State::Live)
            state_ = State::Paused;
    }

    void UserCache::resume() {
        if (state_ != State::Paused)
            return;
        state_ = State::Live;
        ask();
    }

    void UserCache::want(handlers::UserId user_id) {
        if (state_ == State::Ended || user_id.value <= 0 ||
            (users_.contains(user_id) && !restored_.contains(user_id)) || asking_.contains(user_id)) {
            return;
        }
        wanted_.insert(user_id);
        if (asking_.empty()) {
            ask();
        }
    }

    void UserCache::ask() {
        if (state_ != State::Live || !asking_.empty())
            return;
        std::vector<handlers::UserId> ids;
        while (!wanted_.empty() && ids.size() < kBatch) {
            ids.push_back(wanted_.extract(wanted_.begin()).value());
        }
        if (ids.empty()) {
            return;
        }
        asking_.insert(ids.begin(), ids.end());
        api_.users_list(
            handlers::UsersList{.body = {.ids = std::move(ids), .query = std::nullopt, .limit = std::nullopt}},
            [this, alive = std::weak_ptr(alive_)](const api::Answer<handlers::UsersList>& users) {
                if (alive.expired() || state_ == State::Ended) {
                    return;
                }
                asking_.clear();
                if (users) {
                    offer(*users);
                } else if (api::unreadable(users.error().fault)) {
                    LOG_WARNING() << "Users: unreadable list: " << api::to_string(users.error().fault);
                }
                ask();
            });
    }

    const handlers::User* UserCache::find(handlers::UserId user_id) const {
        const auto it = users_.find(user_id);
        return it != users_.end() ? &it->second : nullptr;
    }

    handlers::User UserCache::newest(const handlers::User& user) const {
        const auto* held = user.id ? find(*user.id) : nullptr;
        return held != nullptr && held->version >= user.version ? *held : user;
    }

    handlers::UserStatus UserCache::status(handlers::UserId user_id) const {
        const auto it = statuses_.find(user_id);
        return it == statuses_.end()
                   ? (presence_available_ ? handlers::UserStatus::Offline : handlers::UserStatus::Unknown)
                   : it->second;
    }

    void UserCache::presence(const handlers::UserPresence& presence) {
        if (state_ == State::Ended || presence.user_id.value <= 0) {
            return;
        }
        if (!presence_available_) {
            replace_presence({presence});
            return;
        }
        if (status(presence.user_id) == presence.status) {
            return;
        }
        if (presence.status == handlers::UserStatus::Offline) {
            statuses_.erase(presence.user_id);
        } else {
            statuses_.insert_or_assign(presence.user_id, presence.status);
        }
        if (changed_) {
            changed_(presence.user_id);
        }
    }

    void UserCache::replace_presence(const std::vector<handlers::UserPresence>& presence, bool available) {
        if (state_ == State::Ended) {
            return;
        }
        std::map<handlers::UserId, handlers::UserStatus> next;
        for (const auto& entry : presence) {
            if (entry.user_id.value > 0 && entry.status != handlers::UserStatus::Offline) {
                next.insert_or_assign(entry.user_id, entry.status);
            }
        }
        std::set<handlers::UserId> changed;
        if (available != presence_available_) {
            for (const auto& [id, user] : users_) {
                changed.insert(id);
            }
        }
        for (const auto& [id, previous] : statuses_) {
            const auto it = next.find(id);
            if (it == next.end() || it->second != previous) {
                changed.insert(id);
            }
        }
        for (const auto& [id, current] : next) {
            if (status(id) != current) {
                changed.insert(id);
            }
        }
        statuses_ = std::move(next);
        presence_available_ = available;
        if (changed_) {
            for (const auto id : changed) {
                changed_(id);
            }
        }
    }

    void UserCache::clear_presence() {
        replace_presence({}, presence_available_);
        replace_activity({});
    }

    UserCache::Activity UserCache::activity(handlers::UserId user_id) const {
        const auto it = activities_.find(user_id);
        Activity result;
        if (it == activities_.end())
            return result;
        // A move can temporarily leave peers in both rooms. Match the ordered snapshot.
        for (const auto& peer : it->second) {
            if (!result.voice_channel || peer.voice_channel < result.voice_channel)
                result.voice_channel = peer.voice_channel;
            result.streaming |= peer.streaming;
            result.watching |= peer.watching;
        }
        return result;
    }

    void UserCache::add_room(handlers::ChannelId channel, const handlers::PresenceRoom& room, Activities& before) {
        auto& users = room_users_[channel];
        users.reserve(room.peers.size());
        for (const auto& peer : room.peers) {
            if (!peer.user.id)
                continue;
            const auto id = *peer.user.id;
            if (const auto [it, added] = before.try_emplace(id); added)
                it->second = activity(id);
            users.push_back(id);
            activities_[id].push_back({
                .voice_channel = channel,
                .streaming =
                    std::ranges::find(peer.publishing, handlers::ConnectionId::Screen) != peer.publishing.end(),
                .watching = peer.watching.value_or(false),
            });
        }
        if (users.empty())
            room_users_.erase(channel);
    }

    void UserCache::notify_activity(Activities& before) {
        std::erase_if(before, [this](const auto& entry) { return entry.second == activity(entry.first); });
        if (changed_) {
            for (const auto& [id, previous] : before) changed_(id);
        }
    }

    void UserCache::update_room_activity(const handlers::PresenceRoom& room) {
        if (state_ == State::Ended)
            return;
        Activities before;
        const auto channel = room.channel_id;
        if (auto held = room_users_.find(channel); held != room_users_.end()) {
            for (const auto id : held->second) {
                if (!before.try_emplace(id, activity(id)).second)
                    continue;
                std::erase_if(activities_.at(id),
                              [channel](const Activity& entry) { return entry.voice_channel == channel; });
            }
            held->second.clear();
        }
        add_room(channel, room, before);
        for (const auto& [id, previous] : before) {
            if (activities_.at(id).empty())
                activities_.erase(id);
        }
        notify_activity(before);
    }

    void UserCache::replace_activity(const std::map<handlers::ChannelId, handlers::PresenceRoom>& rooms) {
        if (state_ == State::Ended)
            return;
        Activities before;
        for (const auto& [id, peers] : activities_) before.emplace(id, activity(id));
        activities_.clear();
        room_users_.clear();
        for (const auto& [channel, room] : rooms) add_room(channel, room, before);
        notify_activity(before);
    }

    void UserCache::end() {
        state_ = State::Ended;
        wanted_.clear();
        asking_.clear();
        activities_.clear();
        room_users_.clear();
    }

    bool UserCache::ended() const noexcept { return state_ == State::Ended; }

} // namespace driscord::directory
