#pragma once

#include "api/gateway/socket.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace test_support {

    class FakeGatewaySocket : public driscord::gateway::Socket {
    public:
        void open(const std::string& url, const std::string& bearer_token, Handlers handlers) override {
            if (record)
                record("open");
            attempts.push_back(handlers);
            opened.push_back({url, bearer_token});
            handlers_ = std::move(handlers);
            open_ = true;
        }

        void send(const std::string& text) override {
            if (record)
                record("send " + text);
            sent.push_back(text);
        }

        void close() override {
            if (open_) {
                if (record)
                    record("close");
                ++closes;
            }
            open_ = false;
            handlers_ = {};
        }

        void frame(const std::string& text) {
            ASSERT_TRUE(open_);
            auto handlers = handlers_;
            handlers.on_message(text);
        }

        void closed_by_server(driscord::gateway::Closed closed) {
            ASSERT_TRUE(open_);
            auto handlers = std::exchange(handlers_, {});
            open_ = false;
            handlers.on_closed(closed);
        }

        [[nodiscard]] bool is_open() const noexcept { return open_; }

        std::vector<std::pair<std::string, std::string>> opened;
        std::vector<std::string> sent;
        int closes = 0;
        std::function<void(const std::string&)> record;
        std::vector<Handlers> attempts;

    private:
        Handlers handlers_;
        bool open_ = false;
    };

} // namespace test_support
