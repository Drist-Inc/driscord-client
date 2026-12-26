#include "api/soundboard/service.hpp"
#include "soundboard.hpp"
#include "utils/timestamp.hpp"
#include <algorithm>
#include <utility>

namespace driscord::soundboard {
    Service::Service(handlers::RestApi rest, Listener listener)
        : rest_(std::move(rest))
        , listener_(std::move(listener)) {}
    Service::~Service() { stop(); }

    void Service::changed() {
        if (listener_.changed)
            listener_.changed();
    }
    void Service::failed(const api::Failure& failure) {
        if (listener_.failed)
            listener_.failed(failure);
    }
    bool Service::busy() const { return phase_ != Phase::Idle; }
    const std::vector<handlers::SoundboardSound>& Service::sounds() const { return sounds_; }

    void Service::set_call(handlers::ServerId server, handlers::ChannelId channel) {
        if (server == server_ && channel == channel_)
            return;
        const auto before = generation_;
        leave();
        if (generation_ != before + 1)
            return;
        server_ = server;
        channel_ = channel;
    }

    void Service::leave() {
        ++generation_;
        stop();
        server_ = {};
        channel_ = {};
        sounds_.clear();
        received_.clear();
        phase_ = Phase::Idle;
        changed();
    }

    void Service::stop() {
        ++clip_request_;
        pending_user_ = {};
        if (listener_.stop)
            listener_.stop();
    }

    bool Service::user_muted(handlers::UserId user) const { return muted_users_.contains(user); }

    void Service::set_user_muted(handlers::UserId user, bool muted) {
        if (user.value <= 0 || user_muted(user) == muted)
            return;
        if (!muted) {
            muted_users_.erase(user);
            return;
        }
        muted_users_.insert(user);
        if (pending_user_ == user) {
            ++clip_request_;
            pending_user_ = {};
        }
    }

    void Service::refresh() {
        if (!server_.value || busy())
            return;
        const auto generation = generation_;
        phase_ = Phase::Loading;
        changed();
        if (generation != generation_)
            return;
        rest_.soundboard_list({server_.value}, [this, alive = std::weak_ptr(alive_), generation](const auto& result) {
            if (alive.expired() || generation != generation_)
                return;
            phase_ = Phase::Idle;
            if (result && result->size() <= kMaxSounds)
                sounds_ = *result;
            else
                failed(result ? api::Failure{.fault = api::Fault::Malformed} : result.error());
            if (alive.expired() || generation != generation_)
                return;
            changed();
        });
    }

    void Service::upload(std::string name, std::string pcm) {
        if (!server_.value || busy() || pcm.size() > kMaxSamples * 2 * 4 / 3)
            return;
        const auto generation = generation_;
        phase_ = Phase::Mutating;
        changed();
        if (generation != generation_)
            return;
        rest_.soundboard_create({server_.value, {.name = std::move(name), .pcm = std::move(pcm)}},
                                [this, alive = std::weak_ptr(alive_), generation](const auto& result) {
                                    if (alive.expired() || generation != generation_)
                                        return;
                                    phase_ = Phase::Idle;
                                    if (!result)
                                        failed(result ? api::Failure{.fault = api::Fault::Malformed} : result.error());
                                    if (alive.expired() || generation != generation_)
                                        return;
                                    changed();
                                    if (alive.expired() || generation != generation_)
                                        return;
                                    refresh();
                                });
    }

    void Service::remove(std::int64_t id) {
        if (!server_.value || busy())
            return;
        const auto generation = generation_;
        phase_ = Phase::Mutating;
        changed();
        if (generation != generation_)
            return;
        rest_.soundboard_delete({server_.value, id},
                                [this, alive = std::weak_ptr(alive_), generation](const auto& result) {
                                    if (alive.expired() || generation != generation_)
                                        return;
                                    phase_ = Phase::Idle;
                                    if (!result)
                                        failed(result ? api::Failure{.fault = api::Fault::Malformed} : result.error());
                                    if (alive.expired() || generation != generation_)
                                        return;
                                    changed();
                                    if (alive.expired() || generation != generation_)
                                        return;
                                    refresh();
                                });
    }

    void Service::play(std::int64_t id) {
        if (!server_.value || !channel_.value)
            return;
        rest_.soundboard_play({server_.value, channel_.value, id},
                              [this, alive = std::weak_ptr(alive_), generation = generation_](const auto& result) {
                                  if (alive.expired() || generation != generation_)
                                      return;
                                  if (!result)
                                      failed(result ? api::Failure{.fault = api::Fault::Malformed} : result.error());
                              });
    }

    void Service::preview(std::int64_t id) {
        fetch(id, {}, std::chrono::system_clock::now() + std::chrono::seconds(5));
    }

    void Service::receive(const handlers::SoundboardPlayedFrame& frame) {
        if (user_muted(frame.user_id))
            return;
        const auto now = std::chrono::system_clock::now();
        const auto expiry = utils::parse_rfc3339(frame.expires_at);
        if (frame.server_id != server_ || frame.channel_id != channel_ || !server_.value || !expiry || *expiry <= now ||
            *expiry > now + std::chrono::seconds(6))
            return;
        std::erase_if(received_, [now](const auto& entry) { return entry.second <= now; });
        if (received_.contains(frame.id) || received_.size() >= 64)
            return;
        received_[frame.id] = *expiry;
        fetch(frame.sound_id, frame.user_id, *expiry);
    }

    void Service::fetch(std::int64_t id, handlers::UserId user, std::chrono::system_clock::time_point expiry) {
        if (!server_.value || !channel_.value || id <= 0)
            return;
        const auto request = ++clip_request_;
        pending_user_ = user;
        rest_.soundboard_get(
            {server_.value, id},
            [this, alive = std::weak_ptr(alive_), generation = generation_, request, user, expiry](const auto& result) {
                if (alive.expired() || generation != generation_ || request != clip_request_ ||
                    std::chrono::system_clock::now() >= expiry)
                    return;
                pending_user_ = {};
                if (!result || result->pcm.size() > kMaxSamples * 2 * 4 / 3) {
                    failed(result ? api::Failure{.fault = api::Fault::Malformed} : result.error());
                    return;
                }
                if (listener_.play)
                    listener_.play(result->pcm, user);
            });
    }
} // namespace driscord::soundboard
