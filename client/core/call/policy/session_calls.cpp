#include "call/policy/session_calls.hpp"

#include <algorithm>
#include <utility>

namespace driscord::call {

    CallPermissions::CallPermissions(Ports ports)
        : ports_(std::move(ports)) {}

    void CallPermissions::update(bool server_listed,
                                 const std::optional<std::vector<handlers::Permission>>& permissions) {
        if (!server_listed)
            return ports_.leave();
        if (!permissions)
            return ports_.refresh();

        const auto has = [&permissions](handlers::Permission permission) {
            return std::ranges::find(*permissions, permission) != permissions->end();
        };
        if (!has(handlers::Permission::ViewChannel) || !has(handlers::Permission::Connect)) {
            const Publishing denied{
                .speak = false,
                .video = false,
                .stream = false,
            };
            const bool changed = publishing() != denied;
            publishing_ = denied;
            ports_.publish(denied, false);
            if (changed)
                ports_.changed();
            return ports_.leave();
        }

        const Publishing next{
            .speak = has(handlers::Permission::Speak),
            .video = has(handlers::Permission::Video),
            .stream = has(handlers::Permission::Stream),
        };
        if (publishing_ == next)
            return;

        const bool reconnect = publishing_.has_value();
        publishing_ = next;
        ports_.publish(next, reconnect);
        ports_.changed();
    }

    CallPermissions::Publishing CallPermissions::publishing() const { return publishing_.value_or(Publishing{}); }

    SessionCalls::SessionCalls(Ports ports)
        : ports_(std::move(ports)) {}

    void SessionCalls::join_voice_channel(handlers::ServerId server, handlers::ChannelId channel, bool listed) {
        if (stage_ == Stage::Ended) {
            return;
        }
        if (!listed) {
            ports_.channel_gone();
            return;
        }
        if (stage_ == Stage::Calling && server_ == server && channel_ == channel) {
            ports_.retry();
            return;
        }
        const auto transition = ++generation_;
        if (in_space()) {
            const bool following = stage_ == Stage::Following;
            const auto notified = notifications_;
            stage_ = Stage::Open;
            pending_.reset();
            global_ = false;
            room_ = {};
            if (following)
                ports_.leave();
            if (!in_space())
                ports_.close_space();
            if (generation_ != transition || stage_ != Stage::Open) {
                if (following && notifications_ == notified && !has_call())
                    notify_changed();
                return;
            }
            if (following) {
                notify_changed();
                if (generation_ != transition || stage_ != Stage::Open)
                    return;
            }
        }
        if (stage_ == Stage::Calling) {
            const auto notified = notifications_;
            stage_ = Stage::Open;
            ports_.leave();
            if (generation_ != transition || stage_ != Stage::Open) {
                if (notifications_ == notified && !has_call())
                    notify_changed();
                return;
            }
        }
        server_ = server;
        channel_ = channel;
        stage_ = Stage::Calling;
        ports_.join(server, channel);
        if (generation_ != transition || stage_ != Stage::Calling)
            return;
        notify_changed();
    }

    bool SessionCalls::in_space() const {
        return stage_ == Stage::InSpace || stage_ == Stage::Following || stage_ == Stage::OptedOut ||
               stage_ == Stage::Failed;
    }

    bool SessionCalls::has_call() const { return stage_ == Stage::Calling || stage_ == Stage::Following; }

    void SessionCalls::notify_changed() {
        ++notifications_;
        if (ports_.changed)
            ports_.changed();
    }

    void SessionCalls::enter_space(std::optional<handlers::SpaceRoomTarget> target) {
        if (stage_ == Stage::Ended)
            return;
        if (in_space()) {
            pending_ = target;
            return;
        }
        const auto transition = ++generation_;
        if (stage_ == Stage::Calling) {
            const auto notified = notifications_;
            stage_ = Stage::Open;
            ports_.leave();
            if (generation_ != transition || stage_ != Stage::Open) {
                if (notifications_ == notified && !has_call())
                    notify_changed();
                return;
            }
            notify_changed();
            if (generation_ != transition || stage_ != Stage::Open)
                return;
        }
        if (stage_ == Stage::Open)
            stage_ = Stage::InSpace;
        pending_ = target;
    }

    void SessionCalls::cancel_space_join() { pending_.reset(); }

    void SessionCalls::follow_space_voice(const SpaceVoice& voice, SpaceJoin join) {
        if (!in_space())
            return;
        if (join == SpaceJoin::Reselect && (stage_ != Stage::Failed || pending_))
            return;

        bool explicit_join = join != SpaceJoin::Automatic;
        if (pending_) {
            const bool global = voice.global.id > 0 && pending_->room_id == voice.global.id;
            if (global ||
                (voice.location.id > 0 && pending_->room_id == voice.location.id && pending_->floor == voice.floor)) {
                global_ = global;
                pending_.reset();
                explicit_join = true;
            }
        }

        auto target = global_ ? voice.global : voice.location;
        if (!voice.can_connect || target.channel.value <= 0 || target.id <= 0)
            target = {};

        const bool following = stage_ == Stage::Following;
        if (following && room_ == target)
            return;
        if (!explicit_join && (stage_ == Stage::OptedOut || stage_ == Stage::Failed) && (global_ || room_ == target)) {
            room_ = target;
            return;
        }

        const auto transition = ++generation_;
        const auto notified = notifications_;
        room_ = target;
        if (!target.id || (!explicit_join && !voice.auto_join)) {
            stage_ = target.id ? Stage::OptedOut : global_ ? Stage::Failed : Stage::InSpace;
            if (following) {
                ports_.leave();
                if (notifications_ == notified && !has_call())
                    notify_changed();
            }
            return;
        }

        stage_ = Stage::Following;
        if (following) {
            ports_.leave();
            if (generation_ != transition || stage_ != Stage::Following || room_ != target) {
                if (notifications_ == notified && !has_call())
                    notify_changed();
                return;
            }
        }
        const bool joined = !ports_.join_space || ports_.join_space(target);
        if (generation_ != transition || stage_ != Stage::Following || room_ != target) {
            if (following && notifications_ == notified && !has_call())
                notify_changed();
            return;
        }
        if (!joined) {
            stage_ = Stage::Failed;
            if (following && notifications_ == notified)
                notify_changed();
            return;
        }
        notify_changed();
    }

    void SessionCalls::leave_space() {
        if (!in_space())
            return;
        const bool following = stage_ == Stage::Following;
        const auto notified = notifications_;
        ++generation_;
        stage_ = Stage::Open;
        pending_.reset();
        global_ = false;
        room_ = {};
        if (following)
            ports_.leave();
        if (!in_space())
            ports_.close_space();
        if (following && notifications_ == notified && !has_call())
            notify_changed();
    }

    void SessionCalls::leave() {
        if (stage_ == Stage::Ended)
            return;
        ++generation_;
        if (in_space()) {
            pending_.reset();
            if (!room_.id)
                return leave_space();
            if (std::exchange(stage_, Stage::OptedOut) == Stage::Following) {
                const auto notified = notifications_;
                ports_.leave();
                if (notifications_ == notified && !has_call())
                    notify_changed();
            }
            return;
        }
        if (stage_ != Stage::Calling) {
            return;
        }
        const auto notified = notifications_;
        stage_ = Stage::Open;
        ports_.leave();
        if (notifications_ == notified && !has_call())
            notify_changed();
    }

    void SessionCalls::servers_listed(std::span<const handlers::ServerId> servers) {
        if (stage_ == Stage::Calling && std::ranges::find(servers, server_) == servers.end()) {
            leave();
        }
    }

    void SessionCalls::end() {
        if (stage_ == Stage::Ended)
            return;
        ++generation_;
        const bool calling = has_call();
        const auto notified = notifications_;
        stage_ = Stage::Ended;
        pending_.reset();
        if (calling) {
            ports_.leave();
            if (notifications_ == notified)
                notify_changed();
        }
    }

    void SessionCalls::call_ended(EndReason reason) {
        if (stage_ == Stage::Calling) {
            ++generation_;
            stage_ = Stage::Open;
        } else if (stage_ == Stage::Following) {
            ++generation_;
            stage_ = reason == EndReason::Afk ? Stage::OptedOut : Stage::Failed;
            if (reason == EndReason::SessionReplaced || reason == EndReason::NoLongerAllowed)
                leave_space();
        }
    }

    bool SessionCalls::ended() const { return stage_ == Stage::Ended; }
    std::optional<handlers::ServerId> SessionCalls::server() const {
        return stage_ == Stage::Calling ? std::optional(server_) : std::nullopt;
    }
    std::optional<handlers::ChannelId> SessionCalls::channel() const {
        return stage_ == Stage::Calling ? std::optional(channel_) : std::nullopt;
    }

    void InviteVoiceTracker::reset_operation() {
        operation_ = 0;
        active_.reset();
    }

    void InviteVoiceTracker::note_selection_changed() { ++selection_; }

    void InviteVoiceTracker::begin_acceptance(std::uint64_t operation) {
        active_.reset();
        operation_ = operation;
    }

    std::uint64_t InviteVoiceTracker::expected_selection(bool will_change_channel) const {
        return selection_ + (will_change_channel ? 1 : 0);
    }

    bool InviteVoiceTracker::matches_acceptance(std::uint64_t operation, std::uint64_t expected_selection) const {
        return operation_ == operation && selection_ == expected_selection;
    }

    void InviteVoiceTracker::track(std::uint64_t operation, std::uint64_t expected_selection, CallId call) {
        if (!matches_acceptance(operation, expected_selection))
            return;
        active_ = Entry{
            .operation = operation,
            .call = call,
        };
    }

    bool InviteVoiceTracker::is_active(CallId call) const {
        return active_.has_value() && active_->operation == operation_ && active_->call == call;
    }

    void InviteVoiceTracker::on_connected(CallId call) {
        if (is_active(call))
            active_.reset();
    }

    void InviteVoiceTracker::clear_active() { active_.reset(); }

    void InviteVoiceTracker::mark_presented() {
        if (active_)
            presented_ = std::exchange(active_, std::nullopt);
    }

    InviteVoiceTracker::EndOutcome InviteVoiceTracker::on_call_ended(CallId call, bool current, EndReason reason) {
        const bool presented = presented_.has_value() && presented_->call == call;
        if (presented)
            presented_.reset();
        if (!current)
            return EndOutcome::SuppressNotice;

        const bool active_failed = is_active(call);
        active_.reset();

        if (reason == EndReason::Afk)
            return EndOutcome::AfkNotice;
        if (active_failed && reason != EndReason::Left)
            return EndOutcome::InviteUnavailable;
        return presented ? EndOutcome::SuppressNotice : EndOutcome::NormalNotice;
    }

    void InviteVoiceTracker::end() {
        active_.reset();
        presented_.reset();
        operation_ = 0;
    }

} // namespace driscord::call
