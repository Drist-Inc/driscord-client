#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>

#ifdef _WIN32
using LiveKitProcessHandle = void*;
#else
#include <sys/types.h>
using LiveKitProcessHandle = pid_t;
#endif

namespace test_util {

    struct LiveKitCredentials {
        std::string key;
        std::string secret;
    };

    enum class LiveKitRole
    {
        Participant,
        Preview,
        Admin,
    };

    [[nodiscard]] std::string livekit_token(const LiveKitCredentials& credentials,
                                            const std::string& room,
                                            const std::string& identity,
                                            LiveKitRole role,
                                            std::chrono::seconds ttl);

    [[nodiscard]] std::expected<void, std::string>
    delete_livekit_room(const std::string& url, const LiveKitCredentials& credentials, const std::string& room);

    class LiveKitServer {
    public:
        LiveKitServer();
        ~LiveKitServer();

        LiveKitServer(const LiveKitServer&) = delete;
        LiveKitServer& operator=(const LiveKitServer&) = delete;

        bool start(const std::string& binary);
        [[nodiscard]] std::string url() const;
        [[nodiscard]] std::string token(const std::string& identity, const std::string& room = "p2b") const;
        [[nodiscard]] const LiveKitCredentials& credentials() const;
        [[nodiscard]] std::string log() const;

    private:
        bool launch(const std::string& binary);
        void stop_process();
        [[nodiscard]] bool process_running();

        std::filesystem::path directory_;
        LiveKitProcessHandle process_{};
        uint16_t port_ = 0;
    };

} // namespace test_util
