#pragma once

#include <expected>
#include <functional>
#include <memory>
#include <string>

class SignalingSocket {
public:
    struct Route {
        std::string label;
        std::string region;
        int region_index = 0;
    };

    struct Handlers {
        std::function<void()> on_open;
        std::function<void(std::string)> on_error;
        std::function<void(int http_status)> on_rejected;
        std::function<void()> on_closed;
        std::function<void(std::string)> on_binary{};
    };

    virtual ~SignalingSocket() = default;

    virtual std::expected<void, std::string>
    open(const std::string& url, const std::string& bearer_token, Handlers handlers) = 0;
    virtual bool send(const std::string& payload) = 0;
    virtual void close() = 0;
    [[nodiscard]] virtual Route connected_route() const { return {}; }
};
