#pragma once

#include "config.hpp"
#include "signaling/socket.hpp"
#include "utils/delayed_worker.hpp"

#include <livekit_rtc.pb.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace signaling {

    inline constexpr int kLiveKitProtocol = driscord::client_config::kLiveKitProtocol;

    std::expected<std::string, std::string> encode_signal(const livekit::SignalRequest& request);
    std::expected<livekit::SignalResponse, std::string> decode_signal(std::string_view payload);

    class SignalClient final {
    public:
        struct Closed {
            enum class Reason
            {
                Local,
                Transport,
                Timeout,
                Protocol,
                ServerLeave,
            };
            Reason reason;
            std::optional<int> http_status;
        };

        struct Callbacks {
            std::function<void(std::uint64_t attempt, livekit::SignalResponse response)> on_response;
            std::function<void(std::uint64_t attempt, Closed closed)> on_closed;
            std::function<void(std::uint64_t attempt, std::string token)> on_token_refreshed;
        };

        SignalClient(std::shared_ptr<SignalingSocket> socket, Callbacks callbacks);
        ~SignalClient();
        SignalClient(const SignalClient&) = delete;
        SignalClient& operator=(const SignalClient&) = delete;

        void join(std::string url, std::string bearer_token, std::uint64_t attempt);
        void resume(std::string participant_sid,
                    std::uint64_t attempt,
                    livekit::ReconnectReason reason = livekit::RR_UNKNOWN);
        void send(livekit::SignalRequest request);
        void disconnect();
        [[nodiscard]] SignalingSocket::Route connected_route() const;

    private:
        enum class State
        {
            Closed,
            Joining,
            Resuming,
            Connected,
        };

        void connect(State next, std::string participant_sid, std::uint64_t attempt);
        void forward(livekit::SignalResponse response);
        void receive(std::string payload);
        bool write(const livekit::SignalRequest& request);
        void finish(Closed::Reason reason);
        void leave();
        void start_heartbeat();
        void tick(std::uint64_t generation);
        const char* state_name() const;

        const std::shared_ptr<SignalingSocket> socket_;
        const Callbacks callbacks_;
        std::string url_;
        std::string token_;
        utils::DelayedWorker worker_;
        utils::DelayedWorker events_;
        const std::shared_ptr<utils::WorkerInbox> inbox_;
        State state_ = State::Closed;
        std::uint64_t generation_ = 0;
        std::uint64_t connection_id_ = 0;
        std::uint64_t attempt_ = 0;
        utils::DelayedWorker::Clock::time_point connect_started_{};
        livekit::ReconnectReason reconnect_reason_ = livekit::RR_UNKNOWN;
        std::uint64_t pings_sent_ = 0;
        std::uint64_t pongs_received_ = 0;
        int last_response_type_ = 0;
        std::optional<int> http_status_;
        std::chrono::seconds ping_interval_{};
        std::optional<std::chrono::seconds> ping_timeout_;
        utils::DelayedWorker::Clock::time_point last_received_{};
        utils::DelayedWorker::Clock::time_point next_ping_{};
        utils::DelayedWorker::Clock::time_point ping_sent_{};
        std::int64_t ping_timestamp_ = 0;
        std::int64_t rtt_ = 0;
    };

} // namespace signaling
