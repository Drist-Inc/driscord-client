#pragma once

#include "api/gen/schemas.hpp"

#include <functional>
#include <optional>
#include <string>

namespace driscord::gateway {

    struct Closed {
        std::optional<int> code;
        std::optional<int> http_status;

        bool operator==(const Closed&) const = default;
    };

    class Socket {
    public:
        struct Handlers {
            std::function<void()> on_open;
            std::function<void(const std::string&)> on_message;
            std::function<void(Closed)> on_closed;
            std::function<void(const handlers::ServerFrame&)> on_frame{};
        };

        virtual ~Socket() = default;

        virtual void open(const std::string& url, const std::string& bearer_token, Handlers handlers) = 0;
        virtual void send(const std::string& text) = 0;
        virtual void close() = 0;
    };

} // namespace driscord::gateway
