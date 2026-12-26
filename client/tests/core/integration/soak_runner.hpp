#pragma once

#include "livekit_server.hpp"
#include "signaling/socket.hpp"

#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace test_util {

    struct SoakTransport {
        std::function<std::unique_ptr<SignalingSocket>()> make_socket;
        std::function<std::expected<void, std::string>(const std::string& url,
                                                       const LiveKitCredentials& credentials,
                                                       const std::string& room)>
            delete_room;
        bool supports_tls = false;
        std::string default_report_dir;
    };

    enum class SoakStatus
    {
        Passed,
        Skipped,
        Failed,
    };

    struct SoakOutcome {
        SoakStatus status = SoakStatus::Passed;
        std::string message;
        std::vector<std::string> failures;
    };

    SoakOutcome run_livekit_soak(const SoakTransport& transport);

} // namespace test_util
