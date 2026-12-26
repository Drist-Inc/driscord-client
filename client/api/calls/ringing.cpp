#include "api/calls/ringing.hpp"

#include "utils/timestamp.hpp"

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace driscord::calls {

    int remaining_ring_ms(const handlers::PrivateCall& call,
                          std::chrono::system_clock::time_point now,
                          std::chrono::milliseconds limit) {
        if (limit <= std::chrono::milliseconds::zero())
            return 0;

        const auto expiry = utils::parse_rfc3339(call.expires_at);
        if (!expiry || *expiry <= now)
            return 0;

        const auto ceiling = std::min(limit, std::chrono::milliseconds(std::numeric_limits<int>::max()));
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(*expiry - now);
        return static_cast<int>(std::min(remaining, ceiling).count());
    }

    bool is_incoming_ringing(const handlers::PrivateCall& call,
                             handlers::UserId self,
                             std::chrono::system_clock::time_point now) {
        return remaining_ring_ms(call, now) > 0 &&
               std::ranges::find(call.ringing_user_ids, self) != call.ringing_user_ids.end();
    }

    RingAnnouncements::RingAnnouncements(Ports ports)
        : ports_(std::move(ports)) {}

    void RingAnnouncements::reconcile(handlers::UserId self,
                                      std::span<const handlers::PrivateCall> available,
                                      const std::optional<handlers::PrivateCall>& active_outgoing,
                                      bool gateway_ready,
                                      std::chrono::system_clock::time_point now) {
        if (stage_ == Stage::Ended)
            return;

        const auto turn = ++generation_;
        std::set<handlers::PrivateCallId> incoming;
        std::vector<std::pair<handlers::PrivateCall, int>> started;
        int next_expiry = 0;

        for (const auto& call : available) {
            const auto remaining = remaining_ring_ms(call, now);
            if (remaining <= 0 || std::ranges::find(call.ringing_user_ids, self) == call.ringing_user_ids.end())
                continue;
            incoming.insert(call.id);
            next_expiry = next_expiry == 0 ? remaining : std::min(next_expiry, remaining);
            if (!announced_.contains(call.id))
                started.emplace_back(call, remaining);
        }

        for (const auto& [call, remaining] : started) {
            if (!announced_.insert(call.id).second)
                continue;
            if (ports_.incoming_started)
                ports_.incoming_started(call, remaining);
            if (stage_ == Stage::Ended || generation_ != turn)
                return;
        }

        std::vector<handlers::PrivateCallId> stopped;
        for (const auto id : announced_) {
            if (!incoming.contains(id))
                stopped.push_back(id);
        }

        for (const auto id : stopped) {
            announced_.erase(id);
            if (ports_.incoming_stopped)
                ports_.incoming_stopped(id);
            if (stage_ == Stage::Ended || generation_ != turn)
                return;
        }

        std::optional<OutgoingRing> outgoing;
        int outgoing_remaining = 0;
        if (gateway_ready && incoming.empty() && active_outgoing && active_outgoing->caller_id == self &&
            active_outgoing->state == handlers::PrivateCallState::Ringing &&
            !active_outgoing->ringing_user_ids.empty()) {
            outgoing_remaining =
                remaining_ring_ms(*active_outgoing, now, std::chrono::milliseconds(std::numeric_limits<int>::max()));
            if (outgoing_remaining > 0) {
                outgoing = OutgoingRing{
                    .call_id = active_outgoing->id,
                    .expires_at = active_outgoing->expires_at,
                };
                next_expiry = next_expiry == 0 ? outgoing_remaining : std::min(next_expiry, outgoing_remaining);
            }
        }

        if (outgoing != outgoing_) {
            const auto previous = outgoing_;
            if (previous && (!outgoing || outgoing->call_id != previous->call_id)) {
                outgoing_.reset();
                if (ports_.outgoing_stopped)
                    ports_.outgoing_stopped(previous->call_id);
                if (stage_ == Stage::Ended || generation_ != turn)
                    return;
            }
            outgoing_ = outgoing;
            if (outgoing) {
                if (ports_.outgoing_started)
                    ports_.outgoing_started(outgoing->call_id, outgoing_remaining);
                if (stage_ == Stage::Ended || generation_ != turn)
                    return;
            }
        }

        if (ports_.schedule_expiry)
            ports_.schedule_expiry(next_expiry > 0 ? std::optional<int>{next_expiry} : std::nullopt);
    }

    void RingAnnouncements::stop_outgoing() {
        if (const auto outgoing = std::exchange(outgoing_, std::nullopt); outgoing && ports_.outgoing_stopped)
            ports_.outgoing_stopped(outgoing->call_id);
    }

    void RingAnnouncements::end() {
        if (stage_ == Stage::Ended)
            return;

        stage_ = Stage::Ended;
        ++generation_;
        if (ports_.schedule_expiry)
            ports_.schedule_expiry(std::nullopt);

        const auto outgoing = std::exchange(outgoing_, std::nullopt);
        const auto announced = std::exchange(announced_, {});

        if (outgoing && ports_.outgoing_stopped)
            ports_.outgoing_stopped(outgoing->call_id);

        if (ports_.incoming_stopped) {
            for (const auto id : announced) ports_.incoming_stopped(id);
        }
    }

    bool RingAnnouncements::ended() const { return stage_ == Stage::Ended; }

} // namespace driscord::calls
