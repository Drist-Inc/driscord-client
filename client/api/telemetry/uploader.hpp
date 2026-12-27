#pragma once

#include "api/gen/operations.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace driscord::telemetry {
    class Uploader : public std::enable_shared_from_this<Uploader> {
    public:
        using Clock = std::chrono::steady_clock;
        using Save = std::function<void(const std::string&)>;
        enum class Scope
        {
            Api,
            Media,
            Both
        };
        struct PreviousRun {
            std::string version;
            std::int64_t utc_ms;
        };
        static std::shared_ptr<Uploader> start(api::Client& api,
                                               api::Client& receiver,
                                               std::string platform,
                                               std::string version,
                                               const std::string& stored,
                                               Save save,
                                               Scope scope = Scope::Api);
        ~Uploader();
        void record_client_event(std::string kind,
                                 std::string operation_id,
                                 std::string outcome,
                                 std::int64_t duration_ms = 0,
                                 std::int64_t status = 0,
                                 std::optional<PreviousRun> previous = std::nullopt);
        void record_media(handlers::TelemetryMediaSample sample);
        void pump(Clock::time_point now = Clock::now());
        void clear();

    private:
        Uploader(api::Client& api, api::Client& receiver, std::string platform, std::string version, Save save);
        void record(const api::Diagnostic& event);
        handlers::TelemetryBatch* writable_batch(std::int64_t version);
        handlers::TelemetryBatch* new_batch(std::int64_t version,
                                            const std::optional<PreviousRun>& previous = std::nullopt);
        void persist();
        void failed(const api::Failure& error, bool grant);
        handlers::RestApi rest_;
        handlers::TelemetryApi receiver_;
        std::string platform_, version_, run_, token_;
        Save save_;
        Scope scope_ = Scope::Api;
        std::vector<handlers::TelemetryBatch> batches_;
        std::shared_ptr<api::Transfer> active_;
        Clock::time_point expires_{}, retry_{};
        std::int64_t seq_ = 0;
        int delay_ = 5;
        bool sealed_ = false, dirty_ = false, stopped_ = false;
    };
} // namespace driscord::telemetry
