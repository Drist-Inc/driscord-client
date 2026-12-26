#pragma once

#include "api/gen/schemas.hpp"
#include "config.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>

namespace driscord::calls {

    [[nodiscard]] int
    remaining_ring_ms(const handlers::PrivateCall& call,
                      std::chrono::system_clock::time_point now,
                      std::chrono::milliseconds limit = std::chrono::duration_cast<std::chrono::milliseconds>(
                          driscord::client_config::kIncomingCallRingTimeout));

    [[nodiscard]] bool is_incoming_ringing(const handlers::PrivateCall& call,
                                           handlers::UserId self,
                                           std::chrono::system_clock::time_point now);

    class RingAnnouncements {
    public:
        struct Ports {
            std::function<void(const handlers::PrivateCall&, int remaining_ms)> incoming_started;
            std::function<void(handlers::PrivateCallId)> incoming_stopped;
            std::function<void(handlers::PrivateCallId, int remaining_ms)> outgoing_started;
            std::function<void(handlers::PrivateCallId)> outgoing_stopped;
            std::function<void(std::optional<int> delay_ms)> schedule_expiry;
        };

        explicit RingAnnouncements(Ports ports);

        void reconcile(handlers::UserId self,
                       std::span<const handlers::PrivateCall> available,
                       const std::optional<handlers::PrivateCall>& active_outgoing,
                       bool gateway_ready,
                       std::chrono::system_clock::time_point now);
        void stop_outgoing();
        void end();
        [[nodiscard]] bool ended() const;

    private:
        enum class Stage
        {
            Open,
            Ended,
        };

        struct OutgoingRing {
            handlers::PrivateCallId call_id;
            std::string expires_at;
            bool operator==(const OutgoingRing&) const = default;
        };

        Ports ports_;
        Stage stage_ = Stage::Open;
        std::uint64_t generation_ = 0;
        std::set<handlers::PrivateCallId> announced_;
        std::optional<OutgoingRing> outgoing_;
    };

} // namespace driscord::calls
