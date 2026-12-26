#pragma once

#include "api/gateway/socket.hpp"

namespace driscord::web {

    class BrowserSocket final : public gateway::Socket {
    public:
        BrowserSocket();
        ~BrowserSocket() override;

        void open(const std::string& url, const std::string& bearer_token, Handlers handlers) override;
        void send(const std::string& text) override;
        void close() override;

    private:
        unsigned handle_ = 0;
    };

} // namespace driscord::web
