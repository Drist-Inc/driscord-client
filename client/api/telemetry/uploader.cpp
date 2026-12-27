#include "api/telemetry/uploader.hpp"

#include <algorithm>
#include <utility>

namespace driscord::telemetry {
    using namespace std::chrono_literals;
    namespace {
        constexpr std::size_t maxBatches = 8, maxEvents = 32, maxMedia = 16;
        constexpr std::int64_t apiVersion = 1, mediaVersion = 2;

        bool restorable(const handlers::TelemetryBatch& batch, std::int64_t cutoff) {
            if (batch.schema_version == apiVersion)
                return !batch.media && !batch.events.empty() && batch.events.size() <= maxEvents &&
                       batch.events.front().utc_ms > cutoff;
            return batch.schema_version == mediaVersion && batch.events.empty() && batch.media &&
                   !batch.media->empty() && batch.media->size() <= maxMedia && batch.media->front().utc_ms > cutoff;
        }

        std::int64_t utc_ms() {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        }
    } // namespace

    Uploader::Uploader(api::Client& api, api::Client& receiver, std::string platform, std::string version, Save save)
        : rest_(api)
        , receiver_(receiver)
        , platform_(std::move(platform))
        , version_(std::move(version))
        , run_(api::new_trace_id())
        , save_(std::move(save)) {}

    std::shared_ptr<Uploader> Uploader::start(api::Client& api,
                                              api::Client& receiver,
                                              std::string platform,
                                              std::string version,
                                              const std::string& stored,
                                              Save save,
                                              Scope scope) {
        auto self = std::shared_ptr<Uploader>(
            new Uploader(api, receiver, std::move(platform), std::move(version), std::move(save)));
        self->scope_ = scope;
        if (!stored.empty() && stored.size() <= 256 * 1024) {
            auto parsed = api::parse<std::vector<handlers::TelemetryBatch>>(stored);
            if (parsed && parsed->size() <= maxBatches) {
                const auto cutoff = utc_ms() - 86400000;
                for (auto& batch : *parsed)
                    if (restorable(batch, cutoff) && (scope != Scope::Api || batch.schema_version == apiVersion) &&
                        (scope != Scope::Media || batch.schema_version == mediaVersion))
                        self->batches_.push_back(std::move(batch));
            }
        }
        self->dirty_ = !stored.empty();
        self->persist();
        if (scope == Scope::Media)
            return self;
        api.export_diagnostics([weak = self->weak_from_this()](const api::Diagnostic& event) {
            if (auto current = weak.lock())
                current->record(event);
        });
        return self;
    }

    Uploader::~Uploader() {
        if (active_ && active_->abort)
            active_->abort();
        persist();
    }

    void Uploader::clear() {
        stopped_ = true;
        batches_.clear();
        token_.clear();
        dirty_ = true;
        persist();
        if (auto transfer = std::exchange(active_, {}); transfer && transfer->abort)
            transfer->abort();
    }

    handlers::TelemetryBatch* Uploader::writable_batch(std::int64_t version) {
        if (stopped_)
            return nullptr;

        // A receiver rejecting media must not discard API traces in the same request.
        for (auto& batch : batches_) {
            if ((sealed_ && &batch == &batches_.front()) || batch.run_id != run_ || batch.schema_version != version)
                continue;
            if (batch.media ? batch.media->size() < maxMedia : batch.events.size() < maxEvents)
                return &batch;
        }
        return new_batch(version);
    }

    handlers::TelemetryBatch* Uploader::new_batch(std::int64_t version, const std::optional<PreviousRun>& previous) {
        if (stopped_ || batches_.size() >= maxBatches)
            return nullptr;

        batches_.push_back({
            .schema_version = version,
            .batch_id = api::new_trace_id(),
            .run_id = previous ? api::new_trace_id() : run_,
            .client_version = previous && !previous->version.empty() ? previous->version : version_,
            .platform = platform_,
        });
        if (version == mediaVersion)
            batches_.back().media.emplace();
        return &batches_.back();
    }

    void Uploader::record_client_event(std::string kind,
                                       std::string operation_id,
                                       std::string outcome,
                                       std::int64_t duration_ms,
                                       std::int64_t status,
                                       std::optional<PreviousRun> previous) {
        if (scope_ == Scope::Media || (previous && (previous->utc_ms <= 0 || previous->version.size() > 64)))
            return;
        // A previous run needs its own batch even when both builds have the same version.
        auto* batch = previous ? new_batch(apiVersion, previous) : writable_batch(apiVersion);
        if (batch) {
            batch->events.push_back({.seq = ++seq_,
                                     .utc_ms = previous ? previous->utc_ms : utc_ms(),
                                     .kind = std::move(kind),
                                     .operation_id = std::move(operation_id),
                                     .trace_id = api::new_trace_id(),
                                     .span_id = {},
                                     .request_id = {},
                                     .attempts = 1,
                                     .duration_ms = std::clamp<std::int64_t>(duration_ms, 0, 86400000),
                                     .status = std::clamp<std::int64_t>(status, 0, 599),
                                     .outcome = std::move(outcome)});
            dirty_ = true;
            if (previous)
                persist();
        }
    }

    void Uploader::record_media(handlers::TelemetryMediaSample sample) {
        if (scope_ == Scope::Api)
            return;
        if (auto* batch = writable_batch(mediaVersion)) {
            batch->media->push_back({.seq = ++seq_, .utc_ms = utc_ms(), .sample = std::move(sample)});
            dirty_ = true;
        }
    }

    void Uploader::record(const api::Diagnostic& event) {
        auto* batch = writable_batch(apiVersion);
        if (!batch)
            return;

        batch->events.push_back({.seq = ++seq_,
                                 .utc_ms = utc_ms(),
                                 .kind = event.span_id.empty() ? "api.operation" : "api.attempt",
                                 .operation_id = std::string(event.operation_id),
                                 .trace_id = event.trace_id,
                                 .span_id = event.span_id,
                                 .request_id = event.request_id,
                                 .attempts = event.attempts,
                                 .duration_ms = event.duration.count(),
                                 .status = event.status.value_or(0),
                                 .outcome = event.cancelled ? "cancelled"
                                            : event.fault   ? std::string(api::to_string(*event.fault))
                                                            : "ok"});
        dirty_ = true;
    }

    void Uploader::persist() {
        if (!dirty_)
            return;
        save_(batches_.empty() ? std::string{} : api::write(batches_));
        dirty_ = false;
    }

    void Uploader::failed(const api::Failure& error, bool grant) {
        if (grant && (error.status == 404 || error.status == 403)) {
            clear();
            return;
        }
        if (!grant && (error.status == 401 || error.status == 403))
            token_.clear();
        if (!grant && (error.status == 413 || error.status == 422)) {
            batches_.erase(batches_.begin());
            sealed_ = false;
            dirty_ = true;
            persist();
            return;
        }
        retry_ = Clock::now() + std::chrono::seconds(std::clamp(error.retry_after.value_or(delay_), 1, 3600));
        delay_ = std::min(delay_ * 2, 300);
    }

    void Uploader::pump(Clock::time_point now) {
        persist();
        if (stopped_ || active_ || batches_.empty() || now < retry_)
            return;
        api::SendOptions options;
        options.allow_session_refresh = false;
        options.transfer = active_ = std::make_shared<api::Transfer>();
        if (token_.empty() || now >= expires_) {
            rest_.telemetry_token_create(
                {},
                [weak = weak_from_this()](auto result) {
                    auto self = weak.lock();
                    if (!self || self->stopped_)
                        return;
                    self->active_.reset();
                    if (!result)
                        return self->failed(result.error(), true);
                    if (result->path != handlers::TelemetryBatchesCreate::kPath || result->expires_in <= 30 ||
                        result->expires_in > 900 || result->write_token.empty() ||
                        result->max_events < static_cast<std::int64_t>(maxEvents))
                        return self->clear();
                    self->token_ = std::move(result->write_token);
                    self->expires_ = Clock::now() + std::chrono::seconds(result->expires_in - 30);
                    self->retry_ = {};
                    self->pump();
                },
                std::move(options));
            return;
        }
        // Once sent, the batch and its id must survive retries unchanged.
        sealed_ = true;
        options.bearer_token = token_;
        receiver_.telemetry_batches_create(
            {.body = batches_.front()},
            [weak = weak_from_this()](auto result) {
                auto self = weak.lock();
                if (!self || self->stopped_)
                    return;
                self->active_.reset();
                if (!result)
                    return self->failed(result.error(), false);
                if (result->batch_id != self->batches_.front().batch_id)
                    return self->failed({}, false);
                self->batches_.erase(self->batches_.begin());
                self->sealed_ = false;
                self->delay_ = 5;
                self->dirty_ = true;
                self->persist();
            },
            std::move(options));
    }
} // namespace driscord::telemetry
