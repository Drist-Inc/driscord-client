#include "call/policy/reconnect.hpp"
#include "utils/log.hpp"
#include <algorithm>

namespace driscord::call {
    Reconnect::Reconnect(CallDelays delays, CallJitter jitter, Ports ports)
        : ports_(std::move(ports))
        , delays_(std::move(delays))
        , jitter_(std::move(jitter)) {}

    void Reconnect::join(Clock::time_point now) {
        if (stage_ != Stage::Idle)
            return;
        attempts_ = 0;
        refusals_ = 0;
        has_joined_ = false;
        migrating_ = false;
        publish(Connecting{});
        ask_token(api::Freshness::Fresh, now);
    }
    void Reconnect::leave() {
        migrating_ = false;
        if (stage_ != Stage::Idle)
            end(EndReason::Left);
    }
    void
    Reconnect::token(uint64_t request, const std::optional<handlers::LiveKitToken>& access, Clock::time_point now) {
        if (stage_ != Stage::AwaitingToken || request != request_)
            return;
        armed_[static_cast<size_t>(Timer::Token)] = 0;
        if (!access || access->url.empty() || access->token.empty()) {
            token_failed(now);
            return;
        }
        const bool is_migration = migrating_;
        stage_ = Stage::Joining;
        if (is_migration && ports_.migrate) {
            ports_.migrate(*access);
        } else {
            ports_.connect(*access);
        }
    }
    void Reconnect::connected() {
        if (stage_ != Stage::Joining && stage_ != Stage::Resuming)
            return;
        migrating_ = false;
        stage_ = Stage::Up;
        has_joined_ = true;
        attempts_ = 0;
        refusals_ = 0;
        armed_.fill(0);
        publish(Connected{});
    }
    bool Reconnect::primary_connected() const {
        return migrating_ && ports_.primary_connected && ports_.primary_connected();
    }
    void Reconnect::disconnected(std::optional<int> status, Clock::time_point now) {
        if (migrating_ && (stage_ == Stage::WaitingJoin || stage_ == Stage::AwaitingToken)) {
            if (!primary_connected())
                publish(joining_phase(Retry::Lost));
            return;
        }
        if (stage_ == Stage::Up) {
            start_resume(now);
        } else if (stage_ == Stage::Resuming) {
            if (status && *status >= 400 && *status < 500)
                rejoin_requested(now);
            else
                wait(true, Retry::Lost, now);
        } else if (stage_ == Stage::Joining) {
            if (status && (*status == 401 || *status == 403 || *status == 404)) {
                if (++refusals_ > 1) {
                    end(EndReason::NoLongerAllowed);
                    return;
                }
                if (!primary_connected())
                    publish(joining_phase(Retry::Refused));
                ask_token(api::Freshness::Renewed, now);
            } else
                wait(false, Retry::Lost, now);
        }
    }
    void Reconnect::session_replaced() {
        if (stage_ != Stage::Idle)
            end(EndReason::SessionReplaced);
    }
    void Reconnect::afk() {
        if (stage_ != Stage::Idle)
            end(EndReason::Afk);
    }
    void Reconnect::server_disconnect(int reason) {
        if (stage_ != Stage::Idle)
            end(EndReason::Disconnected, reason);
    }
    void Reconnect::resume_requested(Clock::time_point now) {
        if (stage_ == Stage::Idle || stage_ == Stage::AwaitingToken || stage_ == Stage::WaitingJoin)
            return;
        if (!has_joined_) {
            rejoin_requested(now);
            return;
        }
        if (stage_ == Stage::Resuming || stage_ == Stage::WaitingResume)
            wait(true, Retry::Lost, now);
        else
            start_resume(now);
    }
    void Reconnect::rejoin_requested(Clock::time_point now, RejoinReason reason) {
        if (stage_ == Stage::Idle)
            return;

        if (reason == RejoinReason::Migration) {
            // Suppress duplicate migration triggers only when a migration is already in progress.
            if (migrating_)
                return;
            if (stage_ == Stage::Up) {
                // Make-before-break migration: stay visually Connected while fetching a fresh
                // token and dialing the standby LiveKit node in the background.
                migrating_ = true;
                armed_.fill(0);
                attempts_ = 0;
                refusals_ = 0;
                ask_token(api::Freshness::Fresh, now);
                return;
            }
            // Outside Stage::Up (e.g. during initial Joining or Resuming), treat
            // MIGRATION + RECONNECT as a failed join requiring a fresh connection.
        }

        migrating_ = false;
        const bool proxy_changed = reason == RejoinReason::ProxyChanged;
        const bool route_changed = proxy_changed || reason == RejoinReason::RouteChanged;
        if (route_changed) {
            // HTTP routing can change while both LiveKit transports are healthy.
            // A later reconnect resolves the new route through the socket factory.
            if (stage_ == Stage::Up && !proxy_changed)
                return;
            // A proxy switch invalidates even healthy sockets. Close them before
            // requesting access, since the new route might never become available.
            if (proxy_changed)
                (ports_.drop_transport ? ports_.drop_transport : ports_.disconnect)();
            armed_.fill(0);
            attempts_ = 0;
            refusals_ = 0;
        } else if (stage_ == Stage::AwaitingToken || stage_ == Stage::WaitingJoin)
            return;

        publish(joining_phase(route_changed ? Retry::Lost : Retry::ServerRestarting));
        ask_token(api::Freshness::Fresh, now);
    }
    void Reconnect::network_changed(Clock::time_point now) {
        if (stage_ != Stage::Idle && has_joined_)
            arm(Timer::NetworkSettle, now + delays_.network_settle);
    }
    void Reconnect::retry_now(Clock::time_point now) {
        if (stage_ == Stage::WaitingJoin)
            ask_token(api::Freshness::Fresh, now);
        else if (stage_ == Stage::WaitingResume) {
            armed_[static_cast<size_t>(Timer::Retry)] = 0;
            stage_ = Stage::Resuming;
            ports_.resume();
        }
    }
    void Reconnect::timer(Timer timer, uint64_t serial, Clock::time_point now) {
        const auto index = static_cast<size_t>(timer);
        if (index >= armed_.size() || !serial || armed_[index] != serial)
            return;
        armed_[index] = 0;
        switch (timer) {
            case Timer::Retry:
                return retry_now(now);
            case Timer::NetworkSettle:
                if (stage_ == Stage::Up)
                    start_resume(now);
                else
                    retry_now(now);
                return;
            case Timer::Token:
                return token_failed(now);
            case Timer::ResumeBudget:
                if (stage_ == Stage::WaitingResume || stage_ == Stage::Resuming)
                    rejoin_requested(now);
                return;
            case Timer::ResumeNotice:
                if (stage_ == Stage::WaitingResume || stage_ == Stage::Resuming)
                    publish(joining_phase(Retry::Lost));
                return;
        }
        LOG_ERROR() << "Reconnect: unknown timer " << static_cast<int>(timer);
    }
    void Reconnect::ask_token(api::Freshness freshness, Clock::time_point now) {
        stage_ = Stage::AwaitingToken;
        armed_[static_cast<size_t>(Timer::Retry)] = 0;
        armed_[static_cast<size_t>(Timer::ResumeBudget)] = 0;
        armed_[static_cast<size_t>(Timer::ResumeNotice)] = 0;
        ports_.token(++request_, freshness);
        arm(Timer::Token, now + delays_.token_timeout);
    }
    void Reconnect::token_failed(Clock::time_point now) {
        if (stage_ != Stage::AwaitingToken)
            return;
        armed_[static_cast<size_t>(Timer::Token)] = 0;
        if (!has_joined_)
            end(EndReason::TokenUnavailable);
        else
            wait(false, Retry::TokenUnavailable, now);
    }
    void Reconnect::wait(bool resume, Retry why, Clock::time_point now) {
        stage_ = resume ? Stage::WaitingResume : Stage::WaitingJoin;
        const auto delay = next_delay(resume);
        if (!primary_connected() && (!resume || !armed_[static_cast<size_t>(Timer::ResumeNotice)]))
            publish(joining_phase(why));
        arm(Timer::Retry, now + delay);
    }
    void Reconnect::start_resume(Clock::time_point now) {
        attempts_ = 0;
        arm(Timer::ResumeBudget, now + delays_.resume_timeout);
        arm(Timer::ResumeNotice, now + delays_.resume_notice);
        wait(true, Retry::Lost, now);
    }
    void Reconnect::end(EndReason why, std::optional<int> reason) {
        stage_ = Stage::Idle;
        migrating_ = false;
        armed_.fill(0);
        ports_.disconnect();
        phase_ = Ended{why, reason};
        ports_.end(why);
        ports_.changed(phase_);
    }
    void Reconnect::publish(Phase phase) {
        if (phase == phase_)
            return;
        phase_ = phase;
        ports_.changed(phase_);
    }
    void Reconnect::arm(Timer timer, Clock::time_point at) {
        const auto serial = ++serial_;
        armed_[static_cast<size_t>(timer)] = serial;
        ports_.wake(timer, serial, at);
    }
    Reconnect::ms Reconnect::next_delay(bool resume) {
        const auto& delays = resume ? delays_.fast : delays_.normal;
        const auto index = attempts_++;
        auto delay = delays.empty() ? ms{0} : delays[std::min(index, delays.size() - 1)];
        if (jitter_ && delays_.jitter > ms{0})
            delay += jitter_(delays_.jitter);
        return delay;
    }
    Phase Reconnect::joining_phase(Retry why) const {
        if (has_joined_)
            return Reconnecting{why, static_cast<int>(attempts_)};
        return Connecting{why, static_cast<int>(attempts_)};
    }
    const Phase& Reconnect::phase() const noexcept { return phase_; }
} // namespace driscord::call
