#include "api/client.hpp"
#include "api/gen/operations.hpp"
#include "api/telemetry/uploader.hpp"
#include "calls/Call.h"
#include "calls/MediaDiagnostics.h"
#include "calls/Participants.h"
#include "data/Directory.h"
#include "session/Session.h"
#include "support/session_harness.h"

#include <QCoreApplication>
#include <QStandardPaths>
#include <QTest>

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace {

    using namespace std::chrono_literals;
    using driscord::telemetry::Uploader;

    class TelemetrySinkApi final : public driscord::api::Client {
    public:
        std::vector<handlers::TelemetryMediaSample> recorded;

        void send(const driscord::api::Request& request, Done done, driscord::api::SendOptions) override {
            if (handlers::decode(request, std::type_identity<handlers::TelemetryTokenCreate>{})) {
                const handlers::TelemetryGrant grant{
                    .write_token = "write-only",
                    .expires_in = 900,
                    .path = "/v1/batches",
                    .max_events = 64,
                };
                done(driscord::api::success<handlers::TelemetryTokenCreate>(grant));
                return;
            }
            if (const auto batch = handlers::decode(request, std::type_identity<handlers::TelemetryBatchesCreate>{})) {
                if (batch->body.media) {
                    for (const auto& entry : *batch->body.media) recorded.push_back(entry.sample);
                }
                done(driscord::api::success<handlers::TelemetryBatchesCreate>({.batch_id = batch->body.batch_id}));
                return;
            }
            done({.status = 404});
        }

        void send(const driscord::api::Request& request, Done done) override { send(request, std::move(done), {}); }
    };

    struct DiagnosticsHarness : test_support::SessionHarness {
        Call* call() const { return session->call(); }

        bool joinConnected(int channelId = 10) {
            session->joinVoiceChannel(session->directory()->selectedServerId(), channelId);
            if (!call())
                return false;
            calls.simulateConnected(call()->id());
            return QTest::qWaitFor([this] { return call() && call()->state() == Call::State::Connected; },
                                   test_support::kHarnessWaitMs);
        }
    };

    driscord::media::ScreenStreamStats outgoingScreenStats(double encodedFps, double sentFps) {
        driscord::media::ScreenStreamStats stats;
        stats.outgoing = true;
        stats.measured_kbps = 4500;
        stats.video.codec = "video/H264";
        stats.video.encoder = "NVENC H264";
        stats.video.encoder_hardware = true;
        stats.video.width = 1920;
        stats.video.height = 1080;
        stats.video.frames_encoded_per_second = encodedFps;
        stats.video.frames_sent_per_second = sentFps;
        stats.video.encode_ms = 2.0;
        stats.video.source_fps = encodedFps;
        return stats;
    }

} // namespace

class TestMediaDiagnostics : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("media-diagnostics-test");
    }

    void init() { session_storage::clear(); }

    void sendsIncomingVoiceRatesWithoutTrackIdentifiers() {
        DiagnosticsHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joinConnected(10));
        TelemetrySinkApi api;
        TelemetrySinkApi receiver;
        auto uploader =
            Uploader::start(api, receiver, "windows", "0.1.51", {}, [](const std::string&) {}, Uploader::Scope::Media);
        MediaDiagnostics diagnostics;
        const auto start = std::chrono::steady_clock::now();
        diagnostics.sample(h.call(), *uploader, start);
        uploader->pump();
        receiver.recorded.clear();

        h.calls.simulateStats(h.call()->id(),
                              {.remote_tracks = 2,
                               .audio_interval_ms = 2000.0,
                               .audio_kbps = 96.0,
                               .audio_jitter_ms = 6.0,
                               .audio_packets_ps = 99.0,
                               .audio_lost_ps = 1.0,
                               .concealed_ps = 480.0});
        QTRY_COMPARE(h.call()->statsSnapshot().remote_tracks, std::size_t{2});
        diagnostics.sample(h.call(), *uploader, start + 15s);
        uploader->pump();
        QCOMPARE(receiver.recorded.size(), std::size_t{1});
        const auto& sample = receiver.recorded.front();
        QCOMPARE(sample.source, std::string("voice"));
        QCOMPARE(sample.direction, std::string("in"));
        QCOMPARE(sample.stream, std::int64_t{0});
        QCOMPARE(sample.interval_ms, std::optional<std::int64_t>{2000});
        QCOMPARE(sample.audio_kbps, std::optional<std::int64_t>{96});
        QCOMPARE(sample.audio_jitter_ms, std::optional<std::int64_t>{6});
        QCOMPARE(sample.audio_packets_ps, std::optional<std::int64_t>{99});
        QCOMPARE(sample.audio_lost_ps, std::optional<std::int64_t>{1});
        QCOMPARE(sample.concealed_ps, std::optional<std::int64_t>{480});
    }

    void suppressesStaleScreenAndVoiceSamplesWhileReconnecting() {
        DiagnosticsHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joinConnected(10));

        h.calls.simulateSelf(h.call()->id(), "u:42", handlers::VoiceMode::Active, driscord::call::Stream::Live);
        QTRY_COMPARE(h.call()->participants()->rowCount(), 1);
        h.calls.screenStatsValue = outgoingScreenStats(100.0, 100.0);

        TelemetrySinkApi api;
        TelemetrySinkApi receiver;
        auto uploader =
            Uploader::start(api, receiver, "windows", "0.1.51", {}, [](const std::string&) {}, Uploader::Scope::Media);

        MediaDiagnostics diagnostics;
        const auto t0 = std::chrono::steady_clock::now();

        diagnostics.sample(h.call(), *uploader, t0);
        uploader->pump();
        QVERIFY(!receiver.recorded.empty());

        const auto hasEvent = [&](const std::string& event, const std::string& source) {
            return std::ranges::any_of(receiver.recorded,
                                       [&](const auto& item) { return item.event == event && item.source == source; });
        };
        QVERIFY(hasEvent("join", "room"));
        QVERIFY(hasEvent("publish", "screen"));
        for (const auto& item : receiver.recorded) {
            if (item.event == "sample" && item.source == "screen") {
                QVERIFY(!item.video_kbps);
                QVERIFY(!item.audio_kbps);
                QVERIFY(!item.keyframes);
            }
        }
        QVERIFY(hasEvent("sample", "voice"));
        QVERIFY(hasEvent("sample", "screen"));
        receiver.recorded.clear();
        h.calls.screenStatsAsked.clear();

        // Enter Reconnecting while stale screenStats still report 100 fps.
        h.calls.simulateState(h.call()->id(), driscord::call::Reconnecting{driscord::call::Retry::Lost, 1});
        QTRY_COMPARE(h.call()->state(), Call::State::Reconnecting);

        for (int tick = 1; tick <= 4; ++tick) {
            diagnostics.sample(h.call(), *uploader, t0 + std::chrono::seconds(tick * 20));
        }
        uploader->pump();

        QCOMPARE(receiver.recorded.size(), std::size_t{1});
        QCOMPARE(receiver.recorded.front().event, std::string("reconnecting"));
        QCOMPARE(receiver.recorded.front().source, std::string("room"));
        QVERIFY(h.calls.screenStatsAsked.isEmpty());
        receiver.recorded.clear();

        // Reconnect with empty stats on the first tick (before fresh WebRTC stats arrive):
        // outgoing screen sample is skipped instead of emitting stale pre-disconnect numbers.
        h.calls.simulateConnected(h.call()->id());
        QTRY_COMPARE(h.call()->state(), Call::State::Connected);
        h.calls.screenStatsValue = {};

        diagnostics.sample(h.call(), *uploader, t0 + 100s);
        uploader->pump();

        QVERIFY(hasEvent("reconnected", "room"));
        QVERIFY(hasEvent("sample", "voice"));
        QVERIFY(!hasEvent("sample", "screen"));
        for (const auto& item : receiver.recorded) {
            if (item.event == "sample" && item.source == "voice") {
                QCOMPARE(item.interval_ms, std::optional<std::int64_t>{0});
                QVERIFY(!item.audio_lost_ps.has_value());
            }
        }
        receiver.recorded.clear();

        // Next 15s tick with fresh stats resumes outgoing screen samples cleanly.
        h.calls.screenStatsValue = outgoingScreenStats(60.0, 60.0);
        h.calls.screenStatsValue.interval = {
            .seconds = 0.5,
            .video_kbps = 4372.4,
            .audio_kbps = 127.6,
            .nacks = 3,
            .plis = 0,
            .keyframes = 1,
        };
        diagnostics.sample(h.call(), *uploader, t0 + 115s);
        uploader->pump();

        QVERIFY(hasEvent("sample", "screen"));
        for (const auto& item : receiver.recorded) {
            if (item.event == "sample" && item.source == "screen") {
                QCOMPARE(item.encoded_fps, std::optional<std::int64_t>{60});
                QCOMPARE(item.sent_fps, std::optional<std::int64_t>{60});
                QCOMPARE(item.interval_ms, std::optional<std::int64_t>{500});
                QCOMPARE(item.video_kbps, std::optional<std::int64_t>{4372});
                QCOMPARE(item.audio_kbps, std::optional<std::int64_t>{128});
                QCOMPARE(item.nack, std::optional<std::int64_t>{3});
                QCOMPARE(item.pli, std::optional<std::int64_t>{0});
                QCOMPARE(item.keyframes, std::optional<std::int64_t>{1});
                QVERIFY(!item.freezes);
            }
        }
    }

    void incomingScreenWaitsForVideoWhenOnlyAudioHasStats() {
        DiagnosticsHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joinConnected());
        h.calls.simulatePeer(h.call()->id(),
                             "u:99",
                             "bob",
                             99,
                             handlers::VoiceMode::Active,
                             driscord::call::Stream::Watched);
        QTRY_COMPARE(h.call()->participants()->rowCount(), 1);

        auto& stats = h.calls.screenStatsValue;
        stats.history = {{.video = {}, .audio = {.actual_ms = 50.0}}};
        stats.audio.packets_per_second = 50;
        TelemetrySinkApi api;
        TelemetrySinkApi receiver;
        auto uploader =
            Uploader::start(api, receiver, "windows", "0.1.51", {}, [](const std::string&) {}, Uploader::Scope::Media);
        MediaDiagnostics diagnostics;
        const auto start = std::chrono::steady_clock::now();
        const auto screenSample = [](const auto& item) { return item.source == "screen" && item.event == "sample"; };
        const auto eventCount = [&](const char* event) {
            return std::ranges::count_if(receiver.recorded, [&](const auto& item) { return item.event == event; });
        };

        diagnostics.sample(h.call(), *uploader, start);
        diagnostics.sample(h.call(), *uploader, start + 15s);
        uploader->pump();
        QCOMPARE(eventCount("waiting"), 1);
        QCOMPARE(eventCount("first_frame"), 0);
        QCOMPARE(std::ranges::count_if(receiver.recorded, screenSample), 2);
        for (const auto& item : receiver.recorded) {
            if (!screenSample(item))
                continue;
            QCOMPARE(item.state, std::optional<std::string>{"waiting"});
            QCOMPARE(item.audio_packets_ps, std::optional<std::int64_t>{50});
            QVERIFY(!item.received_fps);
            QVERIFY(!item.decoded_fps);
        }
        receiver.recorded.clear();

        stats.video.decoded_width = 1920;
        stats.video.decoded_height = 1080;
        diagnostics.sample(h.call(), *uploader, start + 30s);
        uploader->pump();
        QCOMPARE(eventCount("waiting"), 0);
        QCOMPARE(eventCount("first_frame"), 1);
        const auto sample = std::ranges::find_if(receiver.recorded, screenSample);
        QVERIFY(sample != receiver.recorded.end());
        QCOMPARE(sample->state, std::optional<std::string>{"active"});
        QVERIFY(!sample->decoded_fps);
        receiver.recorded.clear();

        stats.video.frames_decoded_per_second = 30.0;
        diagnostics.sample(h.call(), *uploader, start + 45s);
        uploader->pump();
        QCOMPARE(eventCount("first_frame"), 0);
        const auto next = std::ranges::find_if(receiver.recorded, screenSample);
        QVERIFY(next != receiver.recorded.end());
        QCOMPARE(next->state, std::optional<std::string>{"active"});
        QCOMPARE(next->decoded_fps, std::optional<std::int64_t>{30});
    }

    void incomingScreenClearsWaitingAfterReconnectOnceDecodedFramesResume() {
        DiagnosticsHarness h;
        QVERIFY(h.ready());
        QVERIFY(h.joinConnected(10));

        h.calls.simulateRow(
            h.call()->id(),
            driscord::call::ParticipantView{
                .key = "u:99",
                .user = handlers::User{.id = handlers::UserId{99}, .username = handlers::Username{"bob"}},
                .stream = driscord::call::Stream::Watched,
                .self = false,
            });
        QTRY_COMPARE(h.call()->participants()->rowCount(), 1);

        auto incomingStats = [](double decodedFps) {
            driscord::media::ScreenStreamStats stats;
            stats.outgoing = false;
            stats.measured_kbps = 2500;
            stats.video.codec = "video/H264";
            stats.video.decoder = "NVDEC H264";
            stats.video.decoder_hardware = true;
            stats.video.width = 1920;
            stats.video.height = 1080;
            stats.video.frames_received_per_second = decodedFps;
            stats.video.frames_decoded_per_second = decodedFps;
            stats.history = {{.video = {.actual_ms = 40.0, .target_ms = 30.0}, .audio = {}}};
            return stats;
        };

        TelemetrySinkApi api;
        TelemetrySinkApi receiver;
        auto uploader =
            Uploader::start(api, receiver, "windows", "0.1.51", {}, [](const std::string&) {}, Uploader::Scope::Media);

        MediaDiagnostics diagnostics;
        const auto t0 = std::chrono::steady_clock::now();

        h.calls.screenStatsValue = incomingStats(30.0);
        diagnostics.sample(h.call(), *uploader, t0);
        uploader->pump();
        int firstFrames = 0;
        for (const auto& item : receiver.recorded) {
            if (item.event == "first_frame" && item.source == "screen")
                ++firstFrames;
        }
        QCOMPARE(firstFrames, 1);
        receiver.recorded.clear();

        // Drop to Reconnecting: zero screen samples or waiting events while offline.
        h.calls.simulateState(h.call()->id(), driscord::call::Reconnecting{driscord::call::Retry::Lost, 1});
        QTRY_COMPARE(h.call()->state(), Call::State::Reconnecting);
        h.calls.screenStatsAsked.clear();
        diagnostics.sample(h.call(), *uploader, t0 + 20s);
        uploader->pump();
        QCOMPARE(receiver.recorded.size(), std::size_t{1});
        QCOMPARE(receiver.recorded.front().event, std::string("reconnecting"));
        QVERIFY(h.calls.screenStatsAsked.isEmpty());
        receiver.recorded.clear();

        // Reconnect with cleared/empty screen stats -> emits "waiting".
        h.calls.simulateConnected(h.call()->id());
        QTRY_COMPARE(h.call()->state(), Call::State::Connected);
        h.calls.screenStatsValue = {};
        diagnostics.sample(h.call(), *uploader, t0 + 40s);
        uploader->pump();
        QVERIFY(std::ranges::any_of(receiver.recorded, [](const auto& item) {
            return item.event == "waiting" && item.source == "screen";
        }));
        receiver.recorded.clear();

        // Fresh decoded frames arrive -> state must become "active" (not stuck in "waiting")
        // without emitting a duplicate first_frame event.
        h.calls.screenStatsValue = incomingStats(60.0);
        h.calls.screenStatsValue.interval = {
            .seconds = 1.0,
            .video_kbps = 2400.0,
            .audio_kbps = 100.0,
            .video_jitter_ms = 25.0,
            .audio_jitter_ms = 9.0,
            .concealed_per_second = 48.0,
            .freezes = 2,
            .freeze_ms = 174.5,
        };
        diagnostics.sample(h.call(), *uploader, t0 + 55s);
        uploader->pump();
        bool sawActiveSample = false;
        for (const auto& item : receiver.recorded) {
            QVERIFY(item.event != "first_frame");
            if (item.event == "sample" && item.source == "screen") {
                QCOMPARE(item.state, std::optional<std::string>{"active"});
                QCOMPARE(item.decoded_fps, std::optional<std::int64_t>{60});
                QCOMPARE(item.video_kbps, std::optional<std::int64_t>{2400});
                QCOMPARE(item.audio_kbps, std::optional<std::int64_t>{100});
                QCOMPARE(item.video_jitter_ms, std::optional<std::int64_t>{25});
                QCOMPARE(item.audio_jitter_ms, std::optional<std::int64_t>{9});
                QCOMPARE(item.concealed_ps, std::optional<std::int64_t>{48});
                QCOMPARE(item.freezes, std::optional<std::int64_t>{2});
                QCOMPARE(item.freeze_ms, std::optional<std::int64_t>{175});
                sawActiveSample = true;
            }
        }
        QVERIFY(sawActiveSample);
    }
};

QTEST_MAIN(TestMediaDiagnostics)
#include "test_media_diagnostics.moc"
