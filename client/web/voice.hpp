#pragma once

#include "api/account/session.hpp"
#include "call/policy/reconnect.hpp"
#include <emscripten/val.h>
#include <memory>
#include <string>

namespace driscord::web {
    class Voice {
    public:
        Voice(handlers::RestApi& api, account::TokenSession& session);
        ~Voice();
        Voice(const Voice&) = delete;
        Voice& operator=(const Voice&) = delete;
        void join(std::string server, std::string channel, std::string space = {}, int room = 0);
        void join_private(const handlers::PrivateCall& call);
        void leave_private();
        [[nodiscard]] const std::optional<handlers::SpaceRoomToken>& space_room() const { return space_room_; }
        void leave();
        std::function<void(std::uint64_t, handlers::ServerId, handlers::ChannelId, bool)> room_changed;

    private:
        enum class Transport
        {
            Off,
            Joining,
            Connected,
            Reconnecting,
        };
        void token(std::uint64_t request, api::Freshness freshness);
        void begin();
        void connect(const handlers::LiveKitToken& access);
        void disconnect();
        void send(emscripten::val request);
        void receive(unsigned generation, emscripten::val update);
        void changed(const call::Phase& phase);
        void ended(call::EndReason reason);
        void wake(call::Reconnect::Timer timer, std::uint64_t serial, call::Reconnect::Clock::time_point at);

        handlers::RestApi& api_;
        account::TokenSession& session_;
        std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        std::unique_ptr<call::Reconnect> reconnect_;
        handlers::ServerId server_;
        handlers::ChannelId channel_;
        std::optional<handlers::ConversationCallToken> private_call_;
        std::optional<handlers::SpaceRoomToken> space_room_;
        Transport transport_ = Transport::Off;
        unsigned handle_ = 0;
        unsigned generation_ = 0;
        std::uint64_t call_ = 0;
        std::string last_error_;
    };
} // namespace driscord::web
