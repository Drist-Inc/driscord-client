#include "api/telemetry/uploader.hpp"
#include "fake_api.hpp"
#include <gtest/gtest.h>

namespace {
    using namespace handlers;
    using driscord::telemetry::Uploader;
    using test_support::FakeApi;
    using namespace std::chrono_literals;

    void sample(FakeApi& api) {
        auto event = api.trace("servers_list");
        ASSERT_TRUE(event);
        event->begin_attempt();
        event->end_attempt(200, "bad header");
        event->finish({}, false);
    }

    const TelemetryGrant grant{.write_token = "write-only", .expires_in = 900, .path = "/v1/batches", .max_events = 32};

    bool valid_hex(const std::string& id, std::size_t size) {
        return id.size() == size && id.find_first_not_of("0123456789abcdef") == std::string::npos &&
               id.find_first_not_of('0') != std::string::npos;
    }

    TEST(Telemetry, ClientEventsPersistAndUploadAsBoundedApiEvents) {
        FakeApi api, receiver;
        std::string stored;
        auto save = [&](const std::string& value) { stored = value; };
        auto uploader = Uploader::start(api, receiver, "linux", "1.2.3", "", save, Uploader::Scope::Both);
        uploader->record_client_event("client.crash", "signal_sigsegv", "crash", 86400001, 600);
        uploader->record_client_event("client.crash", "unclean_exit", "unclean_exit", -1, -1);
        uploader->record_client_event("client.anomaly", "timeout", "failed", 123, 408);
        sample(api);
        uploader.reset();
        ASSERT_FALSE(stored.empty());

        uploader = Uploader::start(api, receiver, "linux", "1.2.3", stored, save);
        uploader->pump();
        api.answer(TelemetryTokenCreate{}, grant);
        const auto sent = receiver.asked<TelemetryBatchesCreate>();
        ASSERT_EQ(sent.size(), 1u);
        const auto& batch = sent.front().body;
        EXPECT_EQ(batch.schema_version, 1);
        EXPECT_FALSE(batch.media);
        ASSERT_EQ(batch.events.size(), 5u);
        const auto& crash = batch.events.front();
        EXPECT_EQ(crash.seq, 1);
        EXPECT_GT(crash.utc_ms, 0);
        EXPECT_EQ(crash.kind, "client.crash");
        EXPECT_EQ(crash.operation_id, "signal_sigsegv");
        EXPECT_EQ(crash.outcome, "crash");
        EXPECT_TRUE(valid_hex(crash.trace_id, 32));
        EXPECT_TRUE(crash.span_id.empty());
        EXPECT_TRUE(crash.request_id.empty());
        EXPECT_EQ(crash.attempts, 1);
        EXPECT_EQ(crash.duration_ms, 86400000);
        EXPECT_EQ(crash.status, 599);
        EXPECT_NE(batch.events[1].trace_id, crash.trace_id);
        EXPECT_EQ(batch.events[1].duration_ms, 0);
        EXPECT_EQ(batch.events[1].status, 0);
        EXPECT_EQ(batch.events[2].duration_ms, 123);
        EXPECT_EQ(batch.events[2].status, 408);
        EXPECT_EQ(batch.events.back().seq, 5);
        receiver.answer(sent.front(), {.batch_id = batch.batch_id});
        EXPECT_TRUE(stored.empty());
    }

    TEST(Telemetry, PreviousCrashKeepsItsTimeAndVersionSeparateFromCurrentRun) {
        FakeApi api, receiver;
        std::string stored;
        const auto save = [&](const std::string& value) { stored = value; };
        const auto crashTime = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::system_clock::now().time_since_epoch() - 1h)
                                   .count();
        auto uploader = Uploader::start(api, receiver, "linux", "1.2.3", "", save);
        uploader->record_client_event("client.crash",
                                      "signal_sigsegv",
                                      "crash",
                                      1234,
                                      0,
                                      Uploader::PreviousRun{"1.2.2-beta.1", crashTime});
        ASSERT_FALSE(stored.empty());
        sample(api);
        uploader.reset();
        uploader = Uploader::start(api, receiver, "linux", "1.2.3", stored, save);
        uploader->pump();
        api.answer(TelemetryTokenCreate{}, grant);
        const auto previous = receiver.asked<TelemetryBatchesCreate>();
        ASSERT_EQ(previous.size(), 1u);
        const auto& batch = previous.front().body;
        EXPECT_EQ(batch.schema_version, 1);
        EXPECT_EQ(batch.client_version, "1.2.2-beta.1");
        EXPECT_TRUE(valid_hex(batch.run_id, 32));
        ASSERT_EQ(batch.events.size(), 1u);
        EXPECT_EQ(batch.events.front().utc_ms, crashTime);
        EXPECT_EQ(batch.events.front().duration_ms, 1234);
        receiver.answer(previous.front(), {.batch_id = batch.batch_id});
        uploader->pump();
        const auto current = receiver.asked<TelemetryBatchesCreate>();
        ASSERT_EQ(current.size(), 1u);
        EXPECT_EQ(current.front().body.client_version, "1.2.3");
        EXPECT_NE(current.front().body.run_id, batch.run_id);
        EXPECT_EQ(current.front().body.events.size(), 2u);
    }

    TEST(Telemetry, MissingPreviousVersionUsesCurrentVersionAndRejectsInvalidMetadata) {
        FakeApi api, receiver;
        std::string stored;
        auto uploader = Uploader::start(api, receiver, "linux", "1.2.3", "", [&](const auto& data) { stored = data; });
        const auto record = [&](Uploader::PreviousRun previous) {
            uploader->record_client_event("client.crash", "unclean_exit", "unclean_exit", 0, 0, previous);
        };
        record({"1.2.2", 0});
        record({std::string(65, '1'), 123});
        EXPECT_TRUE(stored.empty());
        record({"", 123});
        uploader->pump();
        api.answer(TelemetryTokenCreate{}, grant);
        const auto sent = receiver.asked<TelemetryBatchesCreate>();
        ASSERT_EQ(sent.size(), 1u);
        EXPECT_EQ(sent.front().body.client_version, "1.2.3");
        ASSERT_EQ(sent.front().body.events.size(), 1u);
        EXPECT_EQ(sent.front().body.events.front().utc_ms, 123);
    }

    TEST(Telemetry, RetryIsImmutableAndQueueSurvivesRestartWithoutToken) {
        FakeApi api, receiver;
        std::string stored;
        auto save = [&](auto value) { stored = value; };
        auto uploader = Uploader::start(api, receiver, "linux", "1.2.3", stored, save);
        EXPECT_FALSE(api.trace("telemetry_token_create"));
        EXPECT_FALSE(receiver.trace("telemetry_batches_create"));
        sample(api);
        uploader->pump();
        EXPECT_TRUE(receiver.asked().empty());
        EXPECT_FALSE(api.options(TelemetryTokenCreate{})->allow_session_refresh);
        api.answer(TelemetryTokenCreate{}, grant);
        auto requests = receiver.asked<TelemetryBatchesCreate>();
        ASSERT_EQ(requests.size(), 1u);
        auto first = requests[0];
        ASSERT_EQ(first.body.events.size(), 2u);
        EXPECT_EQ(receiver.options(first)->bearer_token, "write-only");
        EXPECT_FALSE(receiver.options(first)->allow_session_refresh);
        EXPECT_TRUE(first.body.events.front().request_id.empty());
        EXPECT_EQ(first.body.events.front().trace_id, first.body.events.back().trace_id);
        sample(api);
        receiver.reply(encode(first), {.status = 429, .retry_after = 60});
        uploader->pump(Uploader::Clock::now() + 30s);
        EXPECT_TRUE(receiver.asked().empty());
        uploader->pump(Uploader::Clock::now() + 61s);
        ASSERT_EQ(receiver.count(first), 1u);
        receiver.fail(first, 503);
        uploader.reset();
        EXPECT_EQ(stored.find("write-only"), std::string::npos);
        EXPECT_EQ(stored.find("bad header"), std::string::npos);
        uploader = Uploader::start(api, receiver, "linux", "1.2.3", stored, save);
        uploader->pump();
        api.answer(TelemetryTokenCreate{}, grant);
        ASSERT_EQ(receiver.count(first), 1u);
        receiver.answer(first, {.batch_id = first.body.batch_id});
        uploader->pump();
        auto second = receiver.asked<TelemetryBatchesCreate>();
        ASSERT_EQ(second.size(), 1u);
        EXPECT_NE(second.front().body.batch_id, first.body.batch_id);
        receiver.answer(second.front(), {.batch_id = second.front().body.batch_id});
        EXPECT_TRUE(stored.empty());
    }

    TEST(Telemetry, MediaSurvivesRestartWithoutMixingWithApiOrChangingAnInflightBatch) {
        FakeApi api, receiver;
        std::string stored;
        auto save = [&](const std::string& value) { stored = value; };
        auto uploader = Uploader::start(api, receiver, "windows", "1.2.3", "", save, Uploader::Scope::Both);
        const TelemetryMediaSample screen{
            .call = 1,
            .stream = 2,
            .event = "sample",
            .source = "screen",
            .direction = "in",
            .decoded_fps = 0,
            .video_buffer_ms = 113,
            .audio_buffer_ms = 13,
            .av_buffer_gap_ms = 100,
        };
        uploader->record_media(screen);
        sample(api);
        uploader->pump();
        api.answer(TelemetryTokenCreate{}, grant);
        const auto sent = receiver.asked<TelemetryBatchesCreate>();
        ASSERT_EQ(sent.size(), 1u);
        const auto& first = sent.front();
        EXPECT_EQ(first.body.schema_version, 2);
        EXPECT_TRUE(first.body.events.empty());
        ASSERT_TRUE(first.body.media);
        ASSERT_EQ(first.body.media->size(), 1u);
        EXPECT_EQ(first.body.media->front().sample, screen);
        uploader->record_media(screen);
        receiver.fail(first, 503);
        uploader.reset();

        uploader = Uploader::start(api, receiver, "windows", "1.2.3", stored, save, Uploader::Scope::Both);
        uploader->pump();
        api.answer(TelemetryTokenCreate{}, grant);
        ASSERT_EQ(receiver.count(first), 1u);
        receiver.fail(first, 422);
        uploader->pump();
        const auto next = receiver.asked<TelemetryBatchesCreate>();
        ASSERT_EQ(next.size(), 1u);
        EXPECT_EQ(next.front().body.schema_version, 1);
        EXPECT_FALSE(next.front().body.media);
        EXPECT_EQ(next.front().body.events.size(), 2u);
        uploader->clear();
        uploader->record_media(screen);
        uploader->pump();
        EXPECT_TRUE(stored.empty());
    }

    TEST(Telemetry, MediaRequiresSeparateConsentAndNeverRestoresAfterOptOut) {
        FakeApi api, receiver;
        std::string stored;
        auto save = [&](const std::string& value) { stored = value; };
        const TelemetryMediaSample event{.call = 1,
                                         .stream = 0,
                                         .event = "join",
                                         .source = "room",
                                         .direction = "both"};
        auto uploader = Uploader::start(api, receiver, "web", "1.2.3", "", save, Uploader::Scope::Media);
        sample(api);
        uploader->record_client_event("client.crash", "unclean_exit", "unclean_exit");
        uploader->record_client_event("client.crash",
                                      "unclean_exit",
                                      "unclean_exit",
                                      0,
                                      0,
                                      Uploader::PreviousRun{"1.2.2", 1});
        uploader->pump();
        EXPECT_TRUE(stored.empty());
        EXPECT_TRUE(api.asked().empty());
        uploader->record_media(event);
        uploader.reset();
        ASSERT_FALSE(stored.empty());
        uploader = Uploader::start(api, receiver, "web", "1.2.3", stored, save);
        uploader->record_media(event);
        uploader->pump();
        EXPECT_TRUE(stored.empty());
        EXPECT_TRUE(api.asked().empty());
    }

    TEST(Telemetry, ChangingConsentKeepsOnlyAllowedRetries) {
        FakeApi api, receiver;
        std::string stored;
        auto save = [&](const std::string& value) { stored = value; };
        auto uploader = Uploader::start(api, receiver, "windows", "1.2.3", "", save, Uploader::Scope::Both);
        sample(api);
        uploader->record_media({.call = 1, .stream = 1, .event = "watch", .source = "screen", .direction = "in"});
        uploader.reset();
        const auto mixed = stored;
        uploader = Uploader::start(api, receiver, "windows", "1.2.3", mixed, save, Uploader::Scope::Api);
        EXPECT_NE(stored.find("api.operation"), std::string::npos);
        EXPECT_EQ(stored.find("watch"), std::string::npos);
        uploader.reset();
        uploader = Uploader::start(api, receiver, "windows", "1.2.3", mixed, save, Uploader::Scope::Media);
        EXPECT_NE(stored.find("watch"), std::string::npos);
        EXPECT_EQ(stored.find("api.operation"), std::string::npos);
    }

    TEST(Telemetry, LogoutAndUntrustedRouteStopUpload) {
        FakeApi api, receiver;
        std::string stored;
        auto save = [&](auto value) { stored = value; };
        auto uploader = Uploader::start(api, receiver, "web", "1.2.3", "", save);
        auto stale = api.trace("servers_list");
        sample(api);
        uploader->pump();
        uploader->clear();
        api.answer(TelemetryTokenCreate{}, grant);
        EXPECT_TRUE(receiver.asked().empty());
        EXPECT_TRUE(stored.empty());
        uploader = Uploader::start(api, receiver, "web", "1.2.3", "", save);
        stale->finish({}, false);
        uploader->pump();
        EXPECT_TRUE(api.asked().empty());
        sample(api);
        uploader->pump();
        auto bad = grant;
        bad.path = "https://invalid.example/v1/batches";
        api.answer(TelemetryTokenCreate{}, bad);
        EXPECT_TRUE(receiver.asked().empty());
        EXPECT_TRUE(stored.empty());
    }

    TEST(Telemetry, TraceAndSpanIdsMatchW3CHexFormat) {
        const auto first_trace = driscord::api::new_trace_id();
        const auto second_trace = driscord::api::new_trace_id();
        const auto first_span = driscord::api::new_span_id();
        const auto second_span = driscord::api::new_span_id();
        EXPECT_TRUE(valid_hex(first_trace, 32));
        EXPECT_TRUE(valid_hex(second_trace, 32));
        EXPECT_NE(first_trace, second_trace);
        EXPECT_TRUE(valid_hex(first_span, 16));
        EXPECT_TRUE(valid_hex(second_span, 16));
        EXPECT_NE(first_span, second_span);
    }
} // namespace
