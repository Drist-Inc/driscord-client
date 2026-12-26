#pragma once

#include "api/gen/call_state.hpp"
#include "api/gen/schemas.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace driscord::call {

    class CallPermissions {
    public:
        struct Publishing {
            bool speak = true;
            bool video = true;
            bool stream = true;
            bool operator==(const Publishing&) const = default;
        };
        struct Ports {
            std::function<void()> refresh;
            std::function<void()> leave;
            std::function<void(Publishing, bool reconnect)> publish;
            std::function<void()> changed;
        };
        explicit CallPermissions(Ports ports);
        void update(bool server_listed, const std::optional<std::vector<handlers::Permission>>& permissions);
        [[nodiscard]] Publishing publishing() const;

    private:
        Ports ports_;
        std::optional<Publishing> publishing_;
    };

    class SessionCalls {
    public:
        struct Room {
            int id = 0;
            handlers::ChannelId channel{};
            bool operator==(const Room&) const = default;
        };
        struct SpaceVoice {
            Room location;
            Room global;
            int floor = 0;
            bool can_connect = false;
            bool auto_join = false;
        };
        enum class SpaceJoin
        {
            Automatic,
            Explicit,
            Reselect,
        };
        struct Ports {
            std::function<void()> leave;
            std::function<void(handlers::ServerId, handlers::ChannelId)> join;
            std::function<bool(Room)> join_space;
            std::function<void()> close_space;
            std::function<void()> retry;
            std::function<void()> channel_gone;
            std::function<void()> changed;
        };

        explicit SessionCalls(Ports ports);
        void join_voice_channel(handlers::ServerId server, handlers::ChannelId channel, bool listed);
        void enter_space(std::optional<handlers::SpaceRoomTarget> target);
        void cancel_space_join();
        void follow_space_voice(const SpaceVoice& voice, SpaceJoin join = SpaceJoin::Automatic);
        void leave_space();
        void leave();
        void servers_listed(std::span<const handlers::ServerId> servers);
        void end();
        void call_ended(EndReason reason);
        [[nodiscard]] bool ended() const;
        [[nodiscard]] std::optional<handlers::ServerId> server() const;
        [[nodiscard]] std::optional<handlers::ChannelId> channel() const;

    private:
        enum class Stage
        {
            Open,
            Calling,
            InSpace,
            Following,
            OptedOut,
            Failed,
            Ended
        };
        [[nodiscard]] bool in_space() const;
        [[nodiscard]] bool has_call() const;
        void notify_changed();

        Ports ports_;
        Stage stage_ = Stage::Open;
        std::uint64_t generation_ = 0;
        std::uint64_t notifications_ = 0;
        handlers::ServerId server_;
        handlers::ChannelId channel_;
        std::optional<handlers::SpaceRoomTarget> pending_;
        bool global_ = false;
        Room room_;
    };

    class InviteVoiceTracker {
    public:
        enum class EndOutcome
        {
            SuppressNotice,
            AfkNotice,
            InviteUnavailable,
            NormalNotice,
        };

        void reset_operation();
        void note_selection_changed();
        void begin_acceptance(std::uint64_t operation);
        [[nodiscard]] std::uint64_t expected_selection(bool will_change_channel) const;
        [[nodiscard]] bool matches_acceptance(std::uint64_t operation, std::uint64_t expected_selection) const;
        void track(std::uint64_t operation, std::uint64_t expected_selection, CallId call);
        [[nodiscard]] bool is_active(CallId call) const;
        void on_connected(CallId call);
        void clear_active();
        void mark_presented();
        [[nodiscard]] EndOutcome on_call_ended(CallId call, bool current, EndReason reason);
        void end();

    private:
        struct Entry {
            std::uint64_t operation = 0;
            CallId call = 0;
        };

        std::optional<Entry> active_;
        std::optional<Entry> presented_;
        std::uint64_t operation_ = 0;
        std::uint64_t selection_ = 0;
    };

} // namespace driscord::call
