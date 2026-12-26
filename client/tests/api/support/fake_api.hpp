#pragma once

#include "api/client.hpp"
#include "api/gen/operations.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace test_support {

    class FakeApi : public driscord::api::Client {
    public:
        void send(const driscord::api::Request& request, Done done, driscord::api::SendOptions options) override {
            if (options.transfer)
                options.transfer->abort = [this, request] { aborted_.push_back(request); };
            pending_.push_back({.request = request, .done = std::move(done), .options = std::move(options)});
        }

        void send(const driscord::api::Request& request, Done done) override { send(request, std::move(done), {}); }

        template<class Op>
        [[nodiscard]] std::optional<driscord::api::SendOptions> options(const Op& op) const {
            const auto it =
                std::ranges::find(pending_, encode(op), [](const Pending& pending) { return pending.request; });
            if (it == pending_.end())
                return std::nullopt;
            return it->options;
        }

        [[nodiscard]] std::vector<driscord::api::Request> asked() const {
            std::vector<driscord::api::Request> requests;
            for (const auto& pending : pending_) {
                requests.push_back(pending.request);
            }
            return requests;
        }

        template<class Op>
        [[nodiscard]] std::vector<Op> asked() const {
            std::vector<Op> calls;
            for (const auto& pending : pending_) {
                if (auto op = handlers::decode(pending.request, std::type_identity<Op>{}))
                    calls.push_back(std::move(*op));
            }
            return calls;
        }

        template<class Op>
        [[nodiscard]] std::size_t count(const Op& op) const {
            return count(encode(op));
        }

        [[nodiscard]] std::size_t count(const driscord::api::Request& request) const {
            return static_cast<std::size_t>(
                std::ranges::count(pending_, request, [](const Pending& pending) { return pending.request; }));
        }

        template<class Op>
        void answer(const Op& op, const typename Op::Reply& value) {
            reply(encode(op), driscord::api::success<Op>(value));
        }

        template<class Op>
        void done(const Op& op) {
            answer(op, driscord::api::NoContent{});
        }

        template<class Op>
        void
        fail(const Op& op, std::optional<int> status = std::nullopt, std::optional<int> retry_after = std::nullopt) {
            reply(encode(op), {.status = status, .body = {}, .retry_after = retry_after});
        }

        void reply(const driscord::api::Request& request, const driscord::api::Reply& reply) {
            const auto it =
                std::ranges::find(pending_, request, [](const Pending& pending) { return pending.request; });
            if (it == pending_.end()) {
                ADD_FAILURE() << "nothing asked " << request.path;
                return;
            }
            auto done = std::move(it->done);
            pending_.erase(it);
            done(reply);
        }

        template<class Op>
        void progress(const Op& op, std::int64_t done, std::int64_t total) {
            const auto it =
                std::ranges::find(pending_, encode(op), [](const Pending& pending) { return pending.request; });
            if (it == pending_.end() || !it->options.progress) {
                ADD_FAILURE() << "nothing reports progress for " << encode(op).path;
                return;
            }
            const auto progress = it->options.progress;
            progress(done, total);
        }

        template<class Op>
        [[nodiscard]] std::size_t aborted(const Op& op) const {
            return static_cast<std::size_t>(std::ranges::count(aborted_, encode(op)));
        }

        void forget() { pending_.clear(); }

    private:
        struct Pending {
            driscord::api::Request request;
            Done done;
            driscord::api::SendOptions options;
        };

        std::vector<Pending> pending_;
        std::vector<driscord::api::Request> aborted_;
    };

} // namespace test_support
