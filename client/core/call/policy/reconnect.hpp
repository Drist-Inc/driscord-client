#pragma once

#include "call/state.hpp"
#include <array>

namespace driscord::call {
    class Reconnect {
    public:
        using Clock = std::chrono::steady_clock;
        using ms = std::chrono::milliseconds;
        enum class Timer
        {
            Retry,
            NetworkSettle,
            Token,
            ResumeBudget,
            ResumeNotice
        };
        enum class RejoinReason
        {
            Server,
            RouteChanged,
            ProxyChanged,
            Migration
        };
        struct Ports {
            std::function<void(uint64_t, api::Freshness)> token;
            std::function<void(const handlers::LiveKitToken&)> connect;
            std::function<void(const handlers::LiveKitToken&)> migrate;
            std::function<bool()> primary_connected;
            std::function<void()> resume;
            std::function<void()> disconnect;
            std::function<void()> drop_transport{};
            std::function<void(Timer, uint64_t, Clock::time_point)> wake;
            std::function<void(EndReason)> end;
            std::function<void(const Phase&)> changed;
        };
        Reconnect(CallDelays delays, CallJitter jitter, Ports ports);
        void join(Clock::time_point now);
        void leave();
        void token(uint64_t request, const std::optional<handlers::LiveKitToken>& access, Clock::time_point now);
        void connected();
        void disconnected(std::optional<int> http_status, Clock::time_point now);
        void session_replaced();
        void afk();
        void server_disconnect(int reason);
        void resume_requested(Clock::time_point now);
        void rejoin_requested(Clock::time_point now, RejoinReason reason = RejoinReason::Server);
        void network_changed(Clock::time_point now);
        void retry_now(Clock::time_point now);
        void timer(Timer timer, uint64_t serial, Clock::time_point now);
        [[nodiscard]] const Phase& phase() const noexcept;

    private:
        enum class Stage
        {
            Idle,
            AwaitingToken,
            Joining,
            Up,
            WaitingJoin,
            WaitingResume,
            Resuming
        };
        void ask_token(api::Freshness freshness, Clock::time_point now);
        void token_failed(Clock::time_point now);
        [[nodiscard]] bool primary_connected() const;
        void wait(bool resume, Retry why, Clock::time_point now);
        void start_resume(Clock::time_point now);
        void end(EndReason why, std::optional<int> reason = {});
        void publish(Phase phase);
        void arm(Timer timer, Clock::time_point at);
        ms next_delay(bool resume);
        [[nodiscard]] Phase joining_phase(Retry why) const;

        const Ports ports_;
        const CallDelays delays_;
        const CallJitter jitter_;
        Stage stage_ = Stage::Idle;
        bool has_joined_ = false;
        bool migrating_ = false;
        std::array<uint64_t, 5> armed_{};
        Phase phase_{Ended{EndReason::Left}};
        size_t attempts_ = 0;
        int refusals_ = 0;
        uint64_t serial_ = 0;
        uint64_t request_ = 0;
    };
} // namespace driscord::call
