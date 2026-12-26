#include "soak_runner.hpp"

#include "livekit_heard.hpp"
#include "livekit_server.hpp"
#include "media/livekit_client.hpp"
#include "media/video/camera/capture.hpp"
#include "media/video/screen/capture.hpp"
#include "media_generators.hpp"
#include "paced_feed.hpp"
#include "screen_content.hpp"
#include "soak_metrics.hpp"
#include "test_signaling_socket.hpp"
#include "wait_helpers.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace test_util {
    namespace {
        using namespace driscord::media;
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;

        constexpr int kShareWidth = 1920;
        constexpr int kShareHeight = 1080;
        constexpr int kShareFps = 60;
        constexpr int kCameraWidth = 1280;
        constexpr int kCameraHeight = 720;
        constexpr int kCameraFps = 30;
        constexpr double kVoiceHz = 440.0;
        constexpr double kScreenAudioHz = 880.0;
        constexpr auto kStatsTimeout = 10s;
        constexpr auto kSetupTimeout = 120s;
        constexpr auto kRecoveryDelay = 1s;

        struct Config {
            std::chrono::seconds duration{1800};
            std::chrono::seconds interval{60};
            int subscribers = 3;
            bool enforce = false;
            std::string report;
            std::string url;
            std::string key;
            std::string secret;
            std::string binary;
        };

        std::string env_var(const char* name) {
            const char* value = std::getenv(name);
            return value ? std::string(value) : std::string();
        }

        std::expected<std::optional<long>, std::string> number(const char* name) {
            const char* raw = std::getenv(name);
            if (!raw) {
                return std::nullopt;
            }
            const std::string_view text(raw);
            long value = 0;
            const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (ec != std::errc{} || ptr != text.data() + text.size() || value <= 0) {
                return std::unexpected(std::string(name) + " must be a positive integer");
            }
            return value;
        }

        std::expected<Config, std::string> read_config(bool supports_tls) {
            Config config;
            const auto seconds = number("DRISCORD_SOAK_SECONDS");
            const auto subscribers = number("DRISCORD_SOAK_SUBSCRIBERS");
            const auto interval = number("DRISCORD_SOAK_INTERVAL_SECONDS");
            for (const auto* value : {&seconds, &subscribers, &interval}) {
                if (!*value) {
                    return std::unexpected(value->error());
                }
            }
            constexpr long kMaxSoakSeconds = 30L * 24L * 3600L;
            constexpr long kMaxIntervalSeconds = 24L * 3600L;
            const long duration_sec = seconds->value_or(1800);
            if (duration_sec < 1 || duration_sec > kMaxSoakSeconds) {
                return std::unexpected("DRISCORD_SOAK_SECONDS must be between 1 and 2592000");
            }
            const long interval_sec = interval->value_or(60);
            if (interval_sec < 1 || interval_sec > kMaxIntervalSeconds) {
                return std::unexpected("DRISCORD_SOAK_INTERVAL_SECONDS must be between 1 and 86400");
            }
            config.duration = std::chrono::seconds(duration_sec);
            config.interval = std::chrono::seconds(interval_sec);
            const long sub_count = subscribers->value_or(3);
            if (sub_count < 1 || sub_count > 16) {
                return std::unexpected("DRISCORD_SOAK_SUBSCRIBERS must be between 1 and 16");
            }
            config.subscribers = static_cast<int>(sub_count);
            const std::string enforce_raw = env_var("DRISCORD_SOAK_ENFORCE");
            long enforce_val = 0;
            if (!enforce_raw.empty()) {
                (void) std::from_chars(enforce_raw.data(), enforce_raw.data() + enforce_raw.size(), enforce_val);
            }
            config.enforce = enforce_val != 0;
            config.report = env_var("DRISCORD_SOAK_REPORT");
            config.url = env_var("DRISCORD_SOAK_URL");
            config.key = env_var("DRISCORD_SOAK_API_KEY");
            config.secret = env_var("DRISCORD_SOAK_API_SECRET");
            config.binary = env_var("DRISCORD_LIVEKIT_SERVER");
            if (!config.url.empty()) {
                if (config.url.starts_with("wss://")) {
                    if (!supports_tls) {
                        return std::unexpected(
                            "DRISCORD_SOAK_URL with wss:// requires Qt TLS transport; run livekit_soak_tls from "
                            "client-tests instead");
                    }
                } else if (!config.url.starts_with("ws://")) {
                    return std::unexpected("DRISCORD_SOAK_URL must be a ws:// or wss:// URL");
                }
                if (config.key.empty() || config.secret.empty()) {
                    return std::unexpected(
                        "DRISCORD_SOAK_URL needs DRISCORD_SOAK_API_KEY and DRISCORD_SOAK_API_SECRET");
                }
            }
            return config;
        }

        class Peer {
        public:
            Peer(std::string identity, std::unique_ptr<SignalingSocket> raw_socket)
                : name(std::move(identity))
                , socket(std::make_shared<ObservedSocket>(std::move(raw_socket)))
                , runtime(livekit_runtime_config())
                , client(std::make_unique<LiveKitClient>(runtime, socket, callbacks())) {}

            ~Peer() {
                if (client) {
                    client->disconnect();
                }
                (void) wait_until([&] { return !runtime.sessions_open(); }, 15s);
            }

            void connect(std::string url_value, std::string token_value) {
                url = std::move(url_value);
                token = std::move(token_value);
                client->connect(url, token);
            }

            void submit_system_audio(std::span<const int16_t> samples) { runtime.submit_system_audio_10ms(samples); }

            Peer(const Peer&) = delete;
            Peer& operator=(const Peer&) = delete;

            void recover() {
                const auto at = lost_at.load();
                if (at == 0 || Clock::now().time_since_epoch() < Clock::duration(at) + kRecoveryDelay) {
                    return;
                }
                lost_at = 0;
                if (attempts++ % 2 == 0) {
                    client->resume();
                    return;
                }
                // Destroy the old LiveKitClient before opening on the shared
                // ObservedSocket so its SignalClient destructor does not close
                // the replacement connection.
                {
                    std::scoped_lock lock(client_mutex);
                    client.reset();
                }
                auto next = std::make_unique<LiveKitClient>(runtime, socket, callbacks());
                next->connect(url, token);
                if (republish) {
                    republish(*next);
                }
                std::scoped_lock lock(client_mutex);
                client = std::move(next);
            }

            std::string name;
            Heard heard;
            std::shared_ptr<ObservedSocket> socket;
            WebRtcRuntime runtime;
            std::atomic<Clock::rep> lost_at{0};
            std::atomic<int> attempts{0};
            std::function<void(LiveKitClient&)> republish;
            std::mutex client_mutex;
            std::unique_ptr<LiveKitClient> client;

        private:
            void lost() { lost_at = Clock::now().time_since_epoch().count(); }

            LiveKitClient::Callbacks callbacks() {
                auto result = heard.callbacks();
                result.on_closed = [this, record = result.on_closed](std::optional<int> http_status) {
                    record(http_status);
                    lost();
                };
                result.on_connection_state = [this, record = result.on_connection_state](MediaConnectionState state) {
                    record(state);
                    if (state == MediaConnectionState::Failed) {
                        lost();
                    }
                };
                result.on_leave = [this, record = result.on_leave](const livekit::LeaveRequest& leave) {
                    record(leave);
                    lost();
                };
                result.on_resumed = [this, record = result.on_resumed] {
                    record();
                    attempts = 0;
                };
                result.on_joined = [this, record = result.on_joined](const livekit::JoinResponse& join) {
                    record(join);
                    attempts = 0;
                };
                return result;
            }

            std::string url;
            std::string token;
        };

        struct Feed {
            size_t ticks = 0;
            size_t late = 0;
            size_t rejected = 0;
        };

        struct Feeds {
            std::atomic<size_t> screen_rejected{0};
            std::atomic<size_t> camera_rejected{0};
            std::unique_ptr<PacedFeed> audio;
            std::unique_ptr<PacedFeed> screen;
            std::unique_ptr<PacedFeed> camera;

            Feed audio_now() const { return {audio ? audio->ticks() : 0, audio ? audio->late() : 0, 0}; }
            Feed screen_now() const {
                return {screen ? screen->ticks() : 0, screen ? screen->late() : 0, screen_rejected};
            }
            Feed camera_now() const {
                return {camera ? camera->ticks() : 0, camera ? camera->late() : 0, camera_rejected};
            }
            void stop() {
                audio.reset();
                screen.reset();
                camera.reset();
            }
        };

        struct Snapshot {
            Clock::time_point at;
            std::optional<LiveKitClient::Stats> stats;
            Heard::Counts counts;
            std::map<livekit::TrackSource, size_t> frames;
            std::map<std::string, ToneObservation> tones;
            int joins = 0;
            int resumes = 0;
            Feed audio;
            Feed screen;
            Feed camera;
        };

        Snapshot take(Peer& peer, const Feeds& feeds) {
            Snapshot result;
            result.stats = try_stats(*peer.client, kStatsTimeout);
            result.at = Clock::now();
            result.counts = peer.heard.counts();
            result.frames = peer.heard.frame_counts();
            result.tones = peer.heard.audio.by_mid();
            result.joins = peer.socket->joins;
            result.resumes = peer.socket->resumes;
            result.audio = feeds.audio_now();
            result.screen = feeds.screen_now();
            result.camera = feeds.camera_now();
            return result;
        }

        std::string track_name(livekit::TrackSource source) {
            switch (source) {
                case livekit::MICROPHONE:
                    return "voice";
                case livekit::CAMERA:
                    return "camera";
                case livekit::SCREEN_SHARE:
                    return "screen";
                case livekit::SCREEN_SHARE_AUDIO:
                    return "screen_audio";
                default:
                    return "source" + std::to_string(static_cast<int>(source));
            }
        }

        double expected_tone(livekit::TrackSource source) {
            return source == livekit::MICROPHONE ? kVoiceHz : kScreenAudioHz;
        }

        std::map<std::string, const InboundRtpStream*> inbound_by_track(const LiveKitClient::Stats& stats) {
            std::map<std::string, const InboundRtpStream*> result;
            for (const auto& stream : stats.subscriber.inbound) {
                const auto it = stats.received.find(stream.mid);
                result[it == stats.received.end() ? "mid" + stream.mid : track_name(it->second.info.source())] =
                    &stream;
            }
            return result;
        }

        std::map<std::string, const OutboundRtpStream*> outbound_by_layer(const LiveKitClient::Stats& stats) {
            std::map<std::string, const OutboundRtpStream*> result;
            for (const auto& stream : stats.publisher.outbound) {
                const auto it = stats.published.find(stream.mid);
                auto name = it == stats.published.end() ? "mid" + stream.mid : track_name(it->second);
                result[stream.rid.empty() ? name : name + "/" + stream.rid] = &stream;
            }
            return result;
        }

        std::string json_escape(std::string_view input) {
            std::string out;
            out.reserve(input.size() + 4);
            for (unsigned char c : input) {
                switch (c) {
                    case '"':
                        out += "\\\"";
                        break;
                    case '\\':
                        out += "\\\\";
                        break;
                    case '\b':
                        out += "\\b";
                        break;
                    case '\f':
                        out += "\\f";
                        break;
                    case '\n':
                        out += "\\n";
                        break;
                    case '\r':
                        out += "\\r";
                        break;
                    case '\t':
                        out += "\\t";
                        break;
                    default:
                        if (c < 0x20u) {
                            char buf[8];
                            std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                            out += buf;
                        } else {
                            out.push_back(static_cast<char>(c));
                        }
                        break;
                }
            }
            return out;
        }

        struct JsonValue;
        struct JsonArray {
            std::vector<JsonValue> items;
            void append(JsonValue value);
        };
        struct JsonObject {
            std::map<std::string, JsonValue> fields;
            JsonObject() = default;
            JsonObject(std::initializer_list<std::pair<std::string, JsonValue>> init);
            JsonValue& operator[](const std::string& key);
        };
        struct JsonValue {
            std::variant<std::nullptr_t, bool, int64_t, double, std::string, JsonArray, JsonObject> data{nullptr};

            JsonValue() = default;
            JsonValue(std::nullptr_t)
                : data(nullptr) {}
            JsonValue(bool v)
                : data(v) {}
            JsonValue(int64_t v)
                : data(v) {}
            JsonValue(double v)
                : data(v) {}
            JsonValue(const char* v)
                : data(std::string(v)) {}
            JsonValue(std::string v)
                : data(std::move(v)) {}
            JsonValue(JsonArray v)
                : data(std::move(v)) {}
            JsonValue(JsonObject v)
                : data(std::move(v)) {}
        };

        void JsonArray::append(JsonValue value) { items.push_back(std::move(value)); }

        JsonObject::JsonObject(std::initializer_list<std::pair<std::string, JsonValue>> init) {
            for (const auto& [k, v] : init) {
                fields.insert_or_assign(k, v);
            }
        }

        JsonValue& JsonObject::operator[](const std::string& key) { return fields[key]; }

        void dump_json(const JsonValue& value, std::string& out) {
            if (std::holds_alternative<std::nullptr_t>(value.data)) {
                out += "null";
            } else if (const auto* b = std::get_if<bool>(&value.data)) {
                out += *b ? "true" : "false";
            } else if (const auto* i = std::get_if<int64_t>(&value.data)) {
                out += std::to_string(*i);
            } else if (const auto* d = std::get_if<double>(&value.data)) {
                if (!std::isfinite(*d)) {
                    out += "null";
                } else {
                    char buf[64];
                    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), *d, std::chars_format::general, 15);
                    if (ec == std::errc{}) {
                        out.append(buf, ptr);
                    } else {
                        out += "null";
                    }
                }
            } else if (const auto* s = std::get_if<std::string>(&value.data)) {
                out.push_back('"');
                out += json_escape(*s);
                out.push_back('"');
            } else if (const auto* arr = std::get_if<JsonArray>(&value.data)) {
                out.push_back('[');
                for (size_t idx = 0; idx < arr->items.size(); ++idx) {
                    if (idx > 0) {
                        out.push_back(',');
                    }
                    dump_json(arr->items[idx], out);
                }
                out.push_back(']');
            } else if (const auto* obj = std::get_if<JsonObject>(&value.data)) {
                out.push_back('{');
                bool first = true;
                for (const auto& [k, v] : obj->fields) {
                    if (!first) {
                        out.push_back(',');
                    }
                    first = false;
                    out.push_back('"');
                    out += json_escape(k);
                    out += "\":";
                    dump_json(v, out);
                }
                out.push_back('}');
            }
        }

        template<class Value>
        JsonValue num(Value value) {
            if constexpr (std::is_integral_v<Value>) {
                return JsonValue(static_cast<int64_t>(value));
            } else {
                return JsonValue(std::round(static_cast<double>(value) * 100.0) / 100.0);
            }
        }

        std::string qs(const std::string& value) { return value; }

        size_t gain(size_t after, size_t before) { return after >= before ? after - before : 0; }

        JsonValue seconds_json(const std::optional<double>& value, double scale) {
            return value ? num(*value * scale) : JsonValue(nullptr);
        }

        JsonObject pair_json(const CandidatePair& pair) {
            return {{"rtt_ms", seconds_json(pair.current_round_trip_time_seconds, 1000.0)},
                    {"available_kbps", seconds_json(pair.available_outgoing_bitrate_bps, 0.001)}};
        }

        const char* limitation_name(QualityLimitation reason) {
            switch (reason) {
                case QualityLimitation::None:
                    return "none";
                case QualityLimitation::Cpu:
                    return "cpu";
                case QualityLimitation::Bandwidth:
                    return "bandwidth";
                case QualityLimitation::Other:
                    return "other";
            }
            return "unknown";
        }

        class Soak {
        public:
            Soak(const Config& config, std::string room)
                : config_(config)
                , room_(std::move(room)) {}

            bool open(const std::string& path) {
                file_.open(path, std::ios::binary | std::ios::trunc);
                return file_.is_open();
            }

            void write(const JsonObject& value) {
                std::string serialized;
                dump_json(JsonValue(value), serialized);
                serialized.push_back('\n');
                file_.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
                file_.flush();
            }

            void begin(const std::string& url, Clock::time_point at) {
                started_ = at;
                write({{"type", "config"},
                       {"room", qs(room_)},
                       {"url", qs(url)},
                       {"seconds", num(config_.duration.count())},
                       {"interval_seconds", num(config_.interval.count())},
                       {"subscribers", num(config_.subscribers)},
                       {"enforce", config_.enforce},
                       {"screen",
                        qs(std::to_string(kShareWidth) + "x" + std::to_string(kShareHeight) + "@" +
                           std::to_string(kShareFps))},
                       {"camera",
                        qs(std::to_string(kCameraWidth) + "x" + std::to_string(kCameraHeight) + "@" +
                           std::to_string(kCameraFps))}});
            }

            void tick(Peer& peer, const Snapshot& before, const Snapshot& after, size_t index, bool publisher) {
                if (!after.stats || !before.stats) {
                    ++findings.stats_failures;
                    write({{"type", "interval"},
                           {"interval", num(index)},
                           {"client", qs(peer.name)},
                           {"error", "stats timed out"}});
                    return;
                }
                const double seconds = std::chrono::duration<double>(after.at - before.at).count();
                JsonObject record{{"type", "interval"},
                                  {"interval", num(index)},
                                  {"t", num(std::chrono::duration<double>(after.at - started_).count())},
                                  {"seconds", num(seconds)},
                                  {"client", qs(peer.name)},
                                  {"role", publisher ? "publisher" : "subscriber"},
                                  {"events", events(before, after)}};
                std::string line = label(after) + " " + peer.name;
                if (publisher) {
                    outbound(record, line, before, after, seconds);
                } else {
                    inbound(peer.name, record, line, before, after, seconds, index);
                }
                write(record);
                std::printf("%s\n", line.c_str());
                std::fflush(stdout);
            }

            std::vector<std::string> finish(Clock::time_point at) {
                const auto failures = soak_failures(findings);
                JsonObject tracks;
                size_t paused = 0;
                std::printf(
                    "=== soak summary: room %s, %lld s, %d subscribers ===\n",
                    room_.c_str(),
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(at - started_).count()),
                    config_.subscribers);
                for (const auto& [name, totals] : findings.tracks) {
                    paused += totals.paused;
                    tracks[qs(name)] = JsonObject{{"intervals", num(totals.intervals)},
                                                  {"concealed_pct", num(totals.concealed_pct())},
                                                  {"worst_concealed_pct", num(totals.worst_concealed_pct)},
                                                  {"worst_concealed_interval", num(totals.worst_concealed_interval)},
                                                  {"concealment_events", num(totals.concealment_events)},
                                                  {"freeze_pct", num(totals.freeze_pct())},
                                                  {"worst_freeze_pct", num(totals.worst_freeze_pct)},
                                                  {"worst_freeze_interval", num(totals.worst_freeze_interval)},
                                                  {"freeze_count", num(totals.freeze_count)},
                                                  {"frames_decoded", num(totals.frames_decoded)},
                                                  {"frames_dropped", num(totals.frames_dropped)},
                                                  {"loss_pct", num(totals.loss_pct())},
                                                  {"paused", num(totals.paused)},
                                                  {"missing", num(totals.missing)},
                                                  {"tone_failures", num(totals.tone_failures)}};
                    std::printf("%-26s conceal %6s%% (worst %6s%% @%zu)  freeze %6s%% (worst %6s%% @%zu)  loss %6s%%  "
                                "paused %zu  tone-fail %zu  missing %zu\n",
                                name.c_str(),
                                fixed(totals.concealed_pct(), 2).c_str(),
                                fixed(totals.worst_concealed_pct, 2).c_str(),
                                totals.worst_concealed_interval,
                                fixed(totals.freeze_pct(), 2).c_str(),
                                fixed(totals.worst_freeze_pct, 2).c_str(),
                                totals.worst_freeze_interval,
                                fixed(totals.loss_pct(), 3).c_str(),
                                totals.paused,
                                totals.tone_failures,
                                totals.missing);
                }
                std::printf("PAUSED %zu, disconnects %zu, rejoins %zu, resumes %zu, stats failures %zu\n",
                            paused,
                            findings.disconnects,
                            findings.rejoins,
                            findings.resumes,
                            findings.stats_failures);
                JsonArray failed;
                for (const auto& failure : failures) {
                    failed.append(qs(failure));
                    std::printf("%s: %s\n", config_.enforce ? "FAIL" : "note", failure.c_str());
                }
                std::fflush(stdout);
                write({{"type", "summary"},
                       {"room", qs(room_)},
                       {"seconds", num(std::chrono::duration<double>(at - started_).count())},
                       {"subscribers", num(config_.subscribers)},
                       {"paused", num(paused)},
                       {"disconnects", num(findings.disconnects)},
                       {"rejoins", num(findings.rejoins)},
                       {"resumes", num(findings.resumes)},
                       {"stats_failures", num(findings.stats_failures)},
                       {"enforce", config_.enforce},
                       {"failures", failed},
                       {"tracks", tracks}});
                return config_.enforce ? failures : std::vector<std::string>{};
            }

            SoakFindings findings;

        private:
            std::string label(const Snapshot& at) const {
                char text[24];
                std::snprintf(text, sizeof(text), "[%5.0fs]", std::chrono::duration<double>(at.at - started_).count());
                return text;
            }

            JsonObject events(const Snapshot& before, const Snapshot& after) {
                const auto& a = after.counts;
                const auto& b = before.counts;
                const size_t closed = gain(a.closed, b.closed);
                const size_t leaves = gain(a.leaves, b.leaves);
                const size_t ice_failed = gain(a.ice_failed, b.ice_failed);
                const size_t ice_disconnected = gain(a.ice_disconnected, b.ice_disconnected);
                const size_t rejoins = gain(after.joins, before.joins);
                const size_t resumes = gain(after.resumes, before.resumes);
                findings.disconnects += closed + leaves + ice_failed + ice_disconnected;
                findings.rejoins += rejoins;
                findings.resumes += resumes;
                return {{"paused", num(gain(a.paused, b.paused))},
                        {"active", num(gain(a.active, b.active))},
                        {"closed", num(closed)},
                        {"leaves", num(leaves)},
                        {"ice_disconnected", num(ice_disconnected)},
                        {"ice_failed", num(ice_failed)},
                        {"errors", num(gain(a.errors, b.errors))},
                        {"resumes", num(resumes)},
                        {"rejoins", num(rejoins)}};
            }

            void inbound(const std::string& client,
                         JsonObject& record,
                         std::string& line,
                         const Snapshot& before,
                         const Snapshot& after,
                         double seconds,
                         size_t index) {
                const auto old = inbound_by_track(*before.stats);
                const auto now = inbound_by_track(*after.stats);
                JsonObject tracks;
                for (const auto source :
                     {livekit::SCREEN_SHARE, livekit::CAMERA, livekit::MICROPHONE, livekit::SCREEN_SHARE_AUDIO}) {
                    const auto name = track_name(source);
                    auto& totals = findings.tracks[client + "/" + name];
                    const auto found = now.find(name);
                    if (found == now.end()) {
                        ++totals.missing;
                        tracks[qs(name)] = JsonObject{{"missing", true}};
                        line += " | " + name + " MISSING";
                        continue;
                    }
                    const auto previous = old.find(name);
                    const auto* prior = previous == old.end() ? nullptr : previous->second;
                    const auto key = std::to_string(static_cast<int>(source));
                    if (found->second->is_video()) {
                        const auto video = video_interval(prior, *found->second, seconds);
                        const auto paused_before = before.counts.paused_by_source.find(source);
                        const auto paused_after = after.counts.paused_by_source.find(source);
                        const size_t paused =
                            gain(paused_after == after.counts.paused_by_source.end() ? 0 : paused_after->second,
                                 paused_before == before.counts.paused_by_source.end() ? 0 : paused_before->second);
                        const auto frames_after = after.frames.find(source);
                        const auto frames_before = before.frames.find(source);
                        totals.add(video, seconds, index);
                        totals.paused += paused;
                        tracks[qs(name)] =
                            JsonObject{{"kind", "video"},
                                       {"codec", qs(video.codec)},
                                       {"fps", num(video.decoded_fps)},
                                       {"width", num(video.width)},
                                       {"height", num(video.height)},
                                       {"frames_decoded", num(video.frames_decoded)},
                                       {"frames_dropped", num(video.frames_dropped)},
                                       {"freeze_count", num(video.freeze_count)},
                                       {"freeze_seconds", num(video.freeze_seconds)},
                                       {"freeze_pct", num(100.0 * video.freeze_seconds / seconds)},
                                       {"packets", num(video.packets_received)},
                                       {"packets_lost", num(video.packets_lost)},
                                       {"loss_pct", num(video.loss_pct)},
                                       {"nack", num(video.nack_count)},
                                       {"pli", num(video.pli_count)},
                                       {"kbps", num(video.kbps)},
                                       {"jitter_ms", num(video.jitter_ms)},
                                       {"jitter_buffer_ms", num(video.jitter_buffer_ms)},
                                       {"callback_frames",
                                        num(gain(frames_after == after.frames.end() ? 0 : frames_after->second,
                                                 frames_before == before.frames.end() ? 0 : frames_before->second))},
                                       {"paused", num(paused)}};
                        line += " | " + name + " " + fixed(video.decoded_fps, 1) + "fps " +
                                std::to_string(video.width) + "x" + std::to_string(video.height) + " loss " +
                                fixed(video.loss_pct, 2) + "% frz " + fixed(video.freeze_seconds, 2) + "s" +
                                (paused ? " PAUSED" : "");
                    } else {
                        const auto audio = audio_interval(prior, *found->second, seconds);
                        const auto tone_after = after.tones.find(key);
                        const auto tone_before = before.tones.find(key);
                        const auto tone =
                            tone_interval(tone_before == before.tones.end() ? nullptr : &tone_before->second,
                                          tone_after == after.tones.end() ? ToneObservation{} : tone_after->second,
                                          expected_tone(source),
                                          seconds);
                        totals.add(audio, tone, seconds, index);
                        tracks[qs(name)] = JsonObject{{"kind", "audio"},
                                                      {"codec", qs(audio.codec)},
                                                      {"samples", num(audio.total_samples)},
                                                      {"concealed_samples", num(audio.concealed_samples)},
                                                      {"concealed_pct", num(audio.concealed_pct)},
                                                      {"concealment_events", num(audio.concealment_events)},
                                                      {"packets", num(audio.packets_received)},
                                                      {"packets_lost", num(audio.packets_lost)},
                                                      {"loss_pct", num(audio.loss_pct)},
                                                      {"kbps", num(audio.kbps)},
                                                      {"jitter_ms", num(audio.jitter_ms)},
                                                      {"jitter_buffer_ms", num(audio.jitter_buffer_ms)},
                                                      {"tone_expected_hz", num(tone.expected_hz)},
                                                      {"tone_hz", num(tone.hz)},
                                                      {"tone_frames", num(tone.frames)},
                                                      {"tone_ok", tone.ok}};
                        line += " | " + name + " conc " + fixed(audio.concealed_pct, 2) + "% " + fixed(tone.hz, 0) +
                                "Hz" + (tone.ok ? "" : " TONE?");
                    }
                }
                record["tracks"] = tracks;
                record["pair"] = pair_json(after.stats->subscriber.candidate_pair);
                line +=
                    " | rtt " +
                    (after.stats->subscriber.candidate_pair.current_round_trip_time_seconds
                         ? fixed(*after.stats->subscriber.candidate_pair.current_round_trip_time_seconds * 1000.0, 0) +
                               "ms"
                         : std::string("-"));
            }

            void outbound(JsonObject& record,
                          std::string& line,
                          const Snapshot& before,
                          const Snapshot& after,
                          double seconds) {
                const auto old = outbound_by_layer(*before.stats);
                const auto now = outbound_by_layer(*after.stats);
                JsonArray layers;
                for (const auto& [name, stream] : now) {
                    const auto previous = old.find(name);
                    const auto layer =
                        outbound_interval(previous == old.end() ? nullptr : previous->second, *stream, seconds);
                    JsonObject value{{"layer", qs(name)},
                                     {"codec", qs(layer.codec)},
                                     {"kbps", num(layer.kbps)},
                                     {"packets_sent", num(layer.packets_sent)},
                                     {"retransmitted", num(layer.retransmitted_packets)},
                                     {"nack", num(layer.nack_count)}};
                    if (stream->is_video()) {
                        value["width"] = num(layer.width);
                        value["height"] = num(layer.height);
                        value["fps"] = num(layer.fps);
                        value["encode_ms"] = num(layer.encode_ms);
                        value["limitation"] = limitation_name(layer.limitation);
                        value["limited_cpu_seconds"] = num(layer.limited_cpu_seconds);
                        value["limited_bandwidth_seconds"] = num(layer.limited_bandwidth_seconds);
                        value["pli"] = num(layer.pli_count);
                        if (layer.kbps > 0 || layer.fps > 0) {
                            line += " | " + name + " " + std::to_string(layer.height) + "p " + fixed(layer.fps, 1) +
                                    "fps " + fixed(layer.kbps, 0) + "kbps " + limitation_name(layer.limitation);
                        }
                    }
                    layers.append(value);
                }
                record["outbound"] = layers;
                record["pair"] = pair_json(after.stats->publisher.candidate_pair);
                const auto feed = [&](const Feed& was, const Feed& is) {
                    return JsonObject{{"frames", num(gain(is.ticks, was.ticks))},
                                      {"late", num(gain(is.late, was.late))},
                                      {"rejected", num(gain(is.rejected, was.rejected))}};
                };
                record["feed"] = JsonObject{{"audio", feed(before.audio, after.audio)},
                                            {"screen", feed(before.screen, after.screen)},
                                            {"camera", feed(before.camera, after.camera)}};
                line += " | feed late a/s/c " + std::to_string(gain(after.audio.late, before.audio.late)) + "/" +
                        std::to_string(gain(after.screen.late, before.screen.late)) + "/" +
                        std::to_string(gain(after.camera.late, before.camera.late));
            }

            const Config& config_;
            std::string room_;
            std::ofstream file_;
            Clock::time_point started_;
        };

        struct Scope {
            std::function<void()> exit;
            ~Scope() {
                if (exit) {
                    exit();
                }
            }
        };

        std::string diagnostics(std::vector<std::unique_ptr<Peer>>& peers, LiveKitServer& server) {
            std::string result;
            for (auto& peer : peers) {
                result += peer->name + ": voice/screen/camera frames " +
                          std::to_string(peer->heard.audio.total().frames) + "/" +
                          std::to_string(peer->heard.frame_count(livekit::SCREEN_SHARE)) + "/" +
                          std::to_string(peer->heard.frame_count(livekit::CAMERA)) + "\n" + peer->heard.errors();
            }
            return result + server.log();
        }

        bool flowing(Peer& peer) {
            const auto audio = peer.heard.audio.by_mid();
            const auto active = [&](livekit::TrackSource source) {
                const auto it = audio.find(std::to_string(static_cast<int>(source)));
                return it != audio.end() && it->second.frames >= 50;
            };
            return peer.heard.frame_count(livekit::SCREEN_SHARE) >= 30 &&
                   peer.heard.frame_count(livekit::CAMERA) >= 30 && active(livekit::MICROPHONE) &&
                   active(livekit::SCREEN_SHARE_AUDIO);
        }
    } // namespace

    SoakOutcome run_livekit_soak(const SoakTransport& transport) {
        if (env_var("DRISCORD_RUN_SOAK_TESTS") != "1") {
            return {SoakStatus::Skipped, "Set DRISCORD_RUN_SOAK_TESTS=1 to opt in to the 30-minute LiveKit soak", {}};
        }

        const auto config = read_config(transport.supports_tls);
        if (!config) {
            return {SoakStatus::Failed, config.error(), {}};
        }
        if (config->url.empty() && config->binary.empty()) {
            return {SoakStatus::Skipped, "Set DRISCORD_SOAK_URL or DRISCORD_LIVEKIT_SERVER", {}};
        }

        auto make_socket = transport.make_socket ? transport.make_socket
                                                 : std::function<std::unique_ptr<SignalingSocket>()>(
                                                       [] { return std::make_unique<TestSignalingSocket>(); });
        auto delete_room =
            transport.delete_room
                ? transport.delete_room
                : std::function<std::expected<void, std::string>(const std::string&,
                                                                 const LiveKitCredentials&,
                                                                 const std::string&)>(delete_livekit_room);

        LiveKitServer local;
        std::string url = config->url;
        LiveKitCredentials credentials{config->key, config->secret};
        if (config->url.empty()) {
            if (!local.start(config->binary)) {
                return {SoakStatus::Failed, "Failed to start local livekit-server:\n" + local.log(), {}};
            }
            url = local.url();
            credentials = local.credentials();
        }
        const auto epoch_sec =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        const std::string room = "soak-" + std::to_string(epoch_sec);
        const auto ttl = config->duration + 15min;
        const auto token = [&](const std::string& identity) {
            return livekit_token(credentials, room, identity, LiveKitRole::Participant, ttl);
        };

        Soak soak(*config, room);
        const std::string report =
            config->report.empty() ? (transport.default_report_dir + "/" + room + ".jsonl") : config->report;
        if (!soak.open(report)) {
            return {SoakStatus::Failed, "cannot write " + report, {}};
        }
        std::printf("soak %s: %lld s, %d subscribers, report %s\n",
                    room.c_str(),
                    static_cast<long long>(config->duration.count()),
                    config->subscribers,
                    report.c_str());
        std::fflush(stdout);

        std::vector<std::unique_ptr<Peer>> peers;
        peers.push_back(std::make_unique<Peer>("soak-pub", make_socket()));
        for (int i = 1; i <= config->subscribers; ++i) {
            peers.push_back(std::make_unique<Peer>("soak-sub-" + std::to_string(i), make_socket()));
        }
        auto& publisher = *peers.front();
        ScreenCapture screen(publisher.runtime, {});
        CameraCapture::Callbacks camera_callbacks;
        camera_callbacks.ready = [] { return true; };
        CameraCapture camera(std::move(camera_callbacks));
        MovingNoise screen_content(kShareWidth, kShareHeight, 1, 4, 2);
        MovingNoise camera_content(kCameraWidth, kCameraHeight, 2, 2, 1);
        std::vector<std::vector<int16_t>> voice, screen_audio;
        voice.reserve(100);
        screen_audio.reserve(100);
        for (size_t i = 0; i < 100; ++i) {
            voice.push_back(make_tone_frame(kVoiceHz, i));
            screen_audio.push_back(interleave_stereo(make_tone_frame(kScreenAudioHz, i), make_tone_frame(1320, i)));
        }
        Feeds feeds;
        bool room_used = false;
        Scope scope;
        scope.exit = [&] {
            feeds.stop();
            for (auto& peer : peers) {
                if (peer->client) {
                    peer->client->disconnect();
                }
            }
            for (auto& peer : peers) {
                (void) wait_until([&] { return !peer->runtime.sessions_open(); }, 15s);
            }
            if (room_used) {
                if (const auto deleted = delete_room(url, credentials, room); !deleted) {
                    std::printf("room %s left to expire: %s\n", room.c_str(), deleted.error().c_str());
                }
                room_used = false;
            }
        };

        room_used = true;
        for (auto& peer : peers) {
            peer->connect(url, token(peer->name));
        }
        if (!wait_until(
                [&] {
                    return std::ranges::all_of(peers, [](const std::unique_ptr<Peer>& peer) {
                        return peer->heard.counts().joins > 0;
                    });
                },
                kSetupTimeout)) {
            return {SoakStatus::Failed, "Timed out waiting for peers to join:\n" + diagnostics(peers, local), {}};
        }

        camera.request_start();
        if (!wait_until([&] { return camera.active(); })) {
            return {SoakStatus::Failed, "Timed out waiting for camera activation", {}};
        }
        publisher.republish = [&](LiveKitClient& client) {
            client.set_audio_processing({false, NoiseSuppression::Off, false});
            client.publish_microphone();
            client.publish_screen_audio();
            client.publish_screen(screen, VideoCodec::Av1);
            client.publish_camera(camera);
        };
        publisher.republish(*publisher.client);
        for (size_t i = 1; i < peers.size(); ++i) {
            peers[i]->republish = [&publisher](LiveKitClient& client) { client.watch(publisher.name, true); };
            peers[i]->republish(*peers[i]->client);
        }

        feeds.audio = std::make_unique<PacedFeed>(10ms, [&](size_t i) {
            (void) publisher.runtime.submit_recorded_audio_10ms(voice[i % voice.size()]);
            publisher.submit_system_audio(screen_audio[i % screen_audio.size()]);
        });
        feeds.screen = std::make_unique<PacedFeed>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(1s) / kShareFps,
            [&](size_t i) {
                const auto us =
                    std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
                if (!screen
                         .submit_bgra_frame(screen_content.render(i), kShareWidth, kShareHeight, kShareWidth * 4, us)) {
                    ++feeds.screen_rejected;
                }
            });
        feeds.camera =
            std::make_unique<PacedFeed>(std::chrono::duration_cast<std::chrono::nanoseconds>(1s) / kCameraFps,
                                        [&](size_t i) {
                                            const auto pixels = camera_content.render(i);
                                            CameraFrameView view;
                                            view.format = CameraPixelFormat::Bgra;
                                            view.width = kCameraWidth;
                                            view.height = kCameraHeight;
                                            view.planes[0] = pixels.data();
                                            view.strides[0] = kCameraWidth * 4;
                                            view.plane_sizes[0] = pixels.size();
                                            if (!camera.submit_frame(view)) {
                                                ++feeds.camera_rejected;
                                            }
                                        });

        if (!wait_until(
                [&] {
                    return std::ranges::all_of(std::span(peers).subspan(1),
                                               [](const std::unique_ptr<Peer>& peer) { return flowing(*peer); });
                },
                kSetupTimeout)) {
            return {SoakStatus::Failed, "Timed out waiting for media flow:\n" + diagnostics(peers, local), {}};
        }

        std::vector<Snapshot> previous;
        for (auto& peer : peers) {
            previous.push_back(take(*peer, feeds));
        }
        const auto start = Clock::now();
        const auto end = start + config->duration;
        soak.begin(url, start);
        size_t index = 0;
        for (auto next = start; next < end;) {
            next = std::min(next + config->interval, end);
            while (Clock::now() < next) {
                std::this_thread::sleep_for(
                    std::min<Clock::duration>(1s, std::max<Clock::duration>(next - Clock::now(), 1ms)));
                for (auto& peer : peers) {
                    peer->recover();
                }
            }
            ++index;
            for (size_t i = 0; i < peers.size(); ++i) {
                auto current = take(*peers[i], feeds);
                soak.tick(*peers[i], previous[i], current, index, i == 0);
                if (current.stats) {
                    previous[i] = std::move(current);
                }
            }
        }
        auto failures = soak.finish(Clock::now());
        scope.exit();
        scope.exit = nullptr;
        if (!failures.empty()) {
            return {SoakStatus::Failed, {}, std::move(failures)};
        }
        return {SoakStatus::Passed, {}, {}};
    }

} // namespace test_util
