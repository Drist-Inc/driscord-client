#pragma once

#include "api/gen_support.hpp"
#include "api/request.hpp"
#include "api/retry.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <utility>

namespace driscord::api {

    struct Transfer {
        std::function<void()> abort;
    };

    struct ByteRange {
        std::int64_t offset;
        std::int64_t length;
        std::int64_t total;
    };

    struct Diagnostic {
        std::string_view operation_id;
        std::string trace_id;
        std::string span_id{};
        std::string request_id{};
        std::optional<int> status{};
        std::optional<Fault> fault{};
        std::chrono::milliseconds duration{};
        int attempts = 0;
        bool cancelled = false;
    };

    using Observer = std::function<void(const Diagnostic&)>;
    [[nodiscard]] bool diagnostics_enabled();
    std::string new_trace_id();
    std::string new_span_id();

    class OperationTrace {
    public:
        OperationTrace(std::string_view operation, Observer observer);
        const Diagnostic& begin_attempt();
        void end_attempt(std::optional<int> status, std::string_view request_id);
        void cancel() { event_.cancelled = true; }
        void finish(std::optional<Fault> fault, bool cancelled);

    private:
        using Clock = std::chrono::steady_clock;
        Clock::time_point started_ = Clock::now();
        Clock::time_point sent_;
        Diagnostic event_;
        Observer observer_;
    };

    struct SendOptions {
        std::optional<std::string> bearer_token;
        std::function<void(std::int64_t done, std::int64_t total)> progress{};
        std::string save_to{};
        std::shared_ptr<Transfer> transfer{};
        std::optional<ByteRange> byte_range{};
        std::shared_ptr<OperationTrace> trace{};
        bool allow_session_refresh = true;
    };

    class Client {
    public:
        using Done = std::function<void(Reply)>;
        using Delivery = std::function<void()>;
        using Decode = std::function<Delivery(Reply)>;

        Client();
        virtual ~Client() = default;
        void observe(Observer observer);
        void export_diagnostics(Observer exporter) { exporter_ = std::move(exporter); }
        [[nodiscard]] std::shared_ptr<OperationTrace> trace(std::string_view operation) const;

        virtual void send(const Request& request, Done done) = 0;
        virtual void send(const Request& request, Done done, SendOptions options) = 0;

        virtual void decode(Reply reply, Decode decode);

    private:
        Observer observer_;
        Observer exporter_;
    };

    template<class Op>
    using Answer = std::expected<typename Op::Reply, Failure>;

    template<class Op>
    using Done = std::function<void(Answer<Op>)>;

    template<class Op>
    void call(Client& client, const Op& op, Done<Op> done, SendOptions options = {}) {
        const auto trace = client.trace(Op::kOperationId);
        options.trace = trace;
        const auto transfer = options.transfer;
        client.send(
            encode(op),
            [&client, trace, transfer, done = std::move(done)](Reply reply) mutable {
                const auto cancelled = std::make_shared<std::atomic_bool>(false);
                if (transfer)
                    transfer->abort = [cancelled] { cancelled->store(true); };
                client.decode(
                    std::move(reply),
                    [trace, transfer, cancelled, done = std::move(done)](Reply owned) mutable {
                        auto answer =
                            cancelled->load() ? read<typename Op::Reply>(Reply{}) : read<typename Op::Reply>(owned);
                        if (!answer && unreadable(answer.error().fault))
                            LOG_WARNING()
                                << "API: unreadable reply for " << Op::kPath << ": " << to_string(answer.error().fault)
                                << " (HTTP " << answer.error().status.value_or(0) << ")";
                        return
                            [trace, transfer, cancelled, done = std::move(done), answer = std::move(answer)]() mutable {
                                if (transfer)
                                    transfer->abort = nullptr;
                                const bool aborted = cancelled->load();
                                if (trace)
                                    trace->finish(answer ? std::nullopt : std::optional(answer.error().fault), aborted);
                                if (aborted)
                                    done(std::unexpected(Failure{}));
                                else
                                    done(std::move(answer));
                            };
                    });
            },
            std::move(options));
    }

} // namespace driscord::api
