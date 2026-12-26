#include "api/client.hpp"

#include <cstdlib>
#include <random>

namespace driscord::api {
    namespace {
        std::string diagnostic_id(int size) {
            thread_local std::random_device random;
            std::string id(size, '0');
            do {
                unsigned bits = 0;
                for (int i = 0; i < size; ++i) {
                    if (i % 8 == 0)
                        bits = random();
                    id[i] = "0123456789abcdef"[bits & 15];
                    bits >>= 4;
                }
            } while (id.find_first_not_of('0') == std::string::npos);
            return id;
        }

        void log_diagnostic(const Diagnostic& event) {
            LOG_INFO() << (event.span_id.empty() ? "api.operation" : "api.attempt")
                       << " operation_id=" << event.operation_id << " trace_id=" << event.trace_id
                       << " span_id=" << event.span_id << " request_id=" << event.request_id
                       << " attempts=" << event.attempts << " duration_ms=" << event.duration.count()
                       << " status=" << event.status.value_or(0) << " outcome="
                       << (event.cancelled ? "cancelled"
                           : event.fault   ? to_string(*event.fault)
                                           : "ok");
        }
    } // namespace

    bool diagnostics_enabled() {
        const auto* enabled = std::getenv("DRISCORD_API_DIAGNOSTICS");
        return !enabled || std::string_view(enabled) != "0";
    }

    std::string new_trace_id() { return diagnostic_id(32); }

    std::string new_span_id() { return diagnostic_id(16); }

    OperationTrace::OperationTrace(std::string_view operation, Observer observer)
        : event_{.operation_id = operation, .trace_id = new_trace_id()}
        , observer_(std::move(observer)) {}

    const Diagnostic& OperationTrace::begin_attempt() {
        event_.span_id = new_span_id();
        sent_ = Clock::now();
        return event_;
    }

    void OperationTrace::end_attempt(std::optional<int> status, std::string_view request_id) {
        ++event_.attempts;
        event_.duration = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - sent_);
        event_.status = status;
        event_.fault = status ? status_fault(*status) : std::optional(Fault::Offline);
        event_.request_id.clear();
        if (request_id.size() == 26 &&
            request_id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567") == std::string_view::npos)
            event_.request_id = request_id;
        observer_(event_);
    }

    void OperationTrace::finish(std::optional<Fault> fault, bool cancelled) {
        event_.span_id.clear();
        event_.request_id.clear();
        event_.fault = fault;
        event_.cancelled |= cancelled;
        event_.duration = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started_);
        observer_(event_);
    }

    Client::Client() {
        if (diagnostics_enabled())
            observe(log_diagnostic);
    }

    void Client::observe(Observer observer) { observer_ = std::move(observer); }

    std::shared_ptr<OperationTrace> Client::trace(std::string_view operation) const {
        if (!observer_ || operation == "telemetry_token_create" || operation == "telemetry_batches_create")
            return nullptr;
        return std::make_shared<OperationTrace>(operation,
                                                [local = observer_, exporter = exporter_](const Diagnostic& event) {
                                                    local(event);
                                                    if (exporter)
                                                        exporter(event);
                                                });
    }

    void Client::decode(Reply reply, Decode decode) {
        auto delivery = decode(std::move(reply));
        if (delivery)
            delivery();
    }
} // namespace driscord::api
