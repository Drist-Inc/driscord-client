#include "api/gateway/keepalive.hpp"

namespace driscord::gateway {

    Keepalive::Keepalive(Timing timing)
        : timing_(timing) {}

    const Keepalive::Timing& Keepalive::timing() const { return timing_; }

    void Keepalive::opened() { unanswered_ = 0; }

    Keepalive::Tick Keepalive::tick() {
        if (unanswered_ >= kPingsPerSilence) {
            return Tick::Fail;
        }
        ++unanswered_;
        return Tick::Ping;
    }

    void Keepalive::pong() { unanswered_ = 0; }

    std::chrono::milliseconds Keepalive::Timing::ping_interval() const { return silence_timeout / kPingsPerSilence; }

} // namespace driscord::gateway
