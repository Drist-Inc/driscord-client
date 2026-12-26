#pragma once

#include "signaling/socket.hpp"

#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>

namespace test_util {

    // Pure-C++ RFC 6455 loopback WebSocket implementing SignalingSocket for Qt-free
    // core integration tests against a local ws:// loopback LiveKit server.
    class TestSignalingSocket final : public SignalingSocket {
    public:
        TestSignalingSocket() = default;
        ~TestSignalingSocket() override;

        TestSignalingSocket(const TestSignalingSocket&) = delete;
        TestSignalingSocket& operator=(const TestSignalingSocket&) = delete;

        std::expected<void, std::string>
        open(const std::string& url, const std::string& bearer_token, Handlers handlers) override;
        bool send(const std::string& payload) override;
        void close() override;

    private:
        struct Connection;
        static void retire_connection(std::shared_ptr<Connection> conn);

        std::mutex mutex_;
        std::condition_variable cv_;
        bool destroyed_ = false;
        size_t in_flight_opens_ = 0;
        std::shared_ptr<Connection> active_;
    };

} // namespace test_util
