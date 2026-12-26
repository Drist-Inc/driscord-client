#pragma once

#include "config.hpp"
#include <chrono>

namespace driscord::gateway {

    class Keepalive final {
    public:
        static constexpr int kPingsPerSilence = client_config::kPingsPerSilence;

        struct Timing {
            std::chrono::milliseconds connect_timeout{client_config::kGatewayTimeout};
            std::chrono::milliseconds silence_timeout{client_config::kGatewayTimeout};

            [[nodiscard]] std::chrono::milliseconds ping_interval() const;
        };

        enum class Tick
        {
            Ping,
            Fail,
        };

        Keepalive() = default;
        explicit Keepalive(Timing timing);

        [[nodiscard]] const Timing& timing() const;

        void opened();

        [[nodiscard]] Tick tick();

        void pong();

    private:
        Timing timing_;
        int unanswered_ = 0;
    };

} // namespace driscord::gateway
