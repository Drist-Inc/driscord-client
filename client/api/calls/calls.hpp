#pragma once

#include "api/gen/operations.hpp"
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace driscord::calls {

    class Calls {
    public:
        enum class Problem
        {
            Start,
            Call,
            Invite,
            Conference,
        };

        struct Listener {
            std::function<void()> changed;
            std::function<void(const handlers::PrivateCall&)> join;
            std::function<void()> leave;
            std::function<void(Problem)> failed;
            std::function<void(const handlers::PrivateConversation&)> conversation_updated;
            std::function<void(const handlers::PrivateConversation&)> conference_created;
            std::function<void()> show_existing_call;
        };

        Calls(handlers::UserId self, handlers::RestApi api, Listener listener);
        ~Calls();
        void start(handlers::ConversationId conversation);
        void start_direct(handlers::UserId peer);
        void invite(handlers::UserId user, bool group_conversation);
        void accept(handlers::PrivateCallId call);
        void decline(handlers::PrivateCallId call);
        void leave();
        void update(const handlers::PrivateCall& call);
        void replace(const std::vector<handlers::PrivateCall>& calls);
        void forget(handlers::ConversationId conversation);
        void allow(handlers::ConversationId conversation);
        void end();
        [[nodiscard]] std::vector<handlers::PrivateCall> available() const;
        [[nodiscard]] std::optional<handlers::PrivateCall> active() const;
        [[nodiscard]] bool pending() const;

    private:
        enum class Stage
        {
            Open,
            Resolving,
            Requesting,
            Calling,
            Ended
        };
        template<class Op>
        void request(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                     const Op& op,
                     Problem problem);
        void depart(const handlers::PrivateCall& call);
        void fail(Problem problem);
        void changed();
        const handlers::UserId self_;
        handlers::RestApi api_;
        const Listener listener_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        Stage stage_ = Stage::Open;
        std::uint64_t request_ = 0;
        std::map<handlers::PrivateCallId, handlers::PrivateCall> calls_;
        std::optional<handlers::PrivateCallId> active_;
        std::optional<handlers::ConversationId> requested_conversation_;
        std::optional<handlers::PrivateCall> abandoned_;
        std::uint64_t conference_request_ = 0;
        std::set<handlers::ConversationId> forbidden_;
    };
} // namespace driscord::calls
