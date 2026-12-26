#include "calls/MediaDiagnostics.h"

#include "api/telemetry/uploader.hpp"
#include "calls/Call.h"
#include "calls/Participants.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <string>

namespace {

    using Sample = handlers::TelemetryMediaSample;
    constexpr auto kSampleInterval = std::chrono::seconds(15);
    constexpr std::int64_t kMaxMetric = 1'000'000;
    constexpr std::int64_t kMaxId = std::numeric_limits<std::int32_t>::max();

    std::optional<std::int64_t> metric(double value, std::int64_t maximum = 60'000) {
        if (!std::isfinite(value) || value < 0.0)
            return std::nullopt;
        return static_cast<std::int64_t>(std::llround(std::clamp(value, 0.0, static_cast<double>(maximum))));
    }

    std::optional<std::int64_t> metric(const QVariantMap& stats, const QString& name, std::int64_t maximum = 60'000) {
        bool valid = false;
        const auto value = static_cast<std::int64_t>(stats.value(name).toLongLong(&valid));
        if (!valid || value < 0)
            return std::nullopt;
        return std::min<std::int64_t>(value, maximum);
    }

    std::optional<std::string> codec_name(std::string codec) {
        std::ranges::transform(codec, codec.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        if (codec.starts_with("video/"))
            codec.erase(0, 6);
        if (codec == "av1" || codec == "h264" || codec == "vp8" || codec == "vp9" || codec == "h265")
            return codec;
        if (codec.empty())
            return std::nullopt;
        return "other";
    }

    const char* limitation_name(driscord::media::QualityLimitation limitation) {
        using driscord::media::QualityLimitation;
        switch (limitation) {
            case QualityLimitation::None:
                return "none";
            case QualityLimitation::Cpu:
                return "cpu";
            case QualityLimitation::Bandwidth:
                return "bandwidth";
            case QualityLimitation::Other:
                return "other";
        }
        return nullptr;
    }

} // namespace

void MediaDiagnostics::record(driscord::telemetry::Uploader& uploader,
                              const char* event,
                              const char* source,
                              const char* direction,
                              std::int64_t stream) {
    if (call_id_ < 1 || call_id_ > kMaxId || stream < 0 || stream > kMaxId)
        return;
    uploader.record_media(
        Sample{.call = call_id_, .stream = stream, .event = event, .source = source, .direction = direction});
}

void MediaDiagnostics::sample(Call* call,
                              driscord::telemetry::Uploader& uploader,
                              std::chrono::steady_clock::time_point now) {
    if (call && call->ended())
        call = nullptr;
    if (call_ != call || (active_ && !call_)) {
        if (active_)
            record(uploader, "leave", "room", "both");
        streams_.clear();
        call_ = call;
        active_ = call != nullptr;
        reconnecting_ = false;
        last_packets_lost_.reset();
        last_sample_ = {};
        if (call) {
            if (call_id_ == kMaxId)
                return;
            ++call_id_;
            record(uploader, "join", "room", "both");
        }
    }
    if (!call_)
        return;

    const auto guarded = call_;
    if (guarded->state() == Call::State::Reconnecting) {
        if (!reconnecting_)
            record(uploader, "reconnecting", "room", "both");
        reconnecting_ = true;
    } else if (reconnecting_ && guarded->state() == Call::State::Connected) {
        record(uploader, "reconnected", "room", "both");
        reconnecting_ = false;
    }

    const bool connected = guarded->connected();
    bool due = false;
    std::chrono::milliseconds elapsed{};
    if (connected) {
        due = last_sample_ == std::chrono::steady_clock::time_point{} || now - last_sample_ >= kSampleInterval;
        elapsed = last_sample_ == std::chrono::steady_clock::time_point{}
                      ? std::chrono::milliseconds{}
                      : std::chrono::duration_cast<std::chrono::milliseconds>(now - last_sample_);
        if (due)
            last_sample_ = now;
    } else {
        last_packets_lost_.reset();
        last_sample_ = {};
    }

    if (due && connected) {
        const auto voice = guarded->stats();
        Sample sample{.call = call_id_, .stream = 0, .event = "sample", .source = "voice", .direction = "in"};
        sample.interval_ms = metric(static_cast<double>(elapsed.count()), 86'400'000);
        sample.rtt_ms = metric(voice, QStringLiteral("lastRttMs"));
        const auto remote = metric(voice, QStringLiteral("remoteVoiceTracks"), 1000);
        if (remote)
            sample.audio_present = *remote > 0;
        const auto packets_lost =
            metric(voice, QStringLiteral("packetsLost"), std::numeric_limits<std::int64_t>::max());
        if (packets_lost && last_packets_lost_ && elapsed.count() > 0 && *packets_lost >= *last_packets_lost_)
            sample.audio_lost_ps = metric(1000.0 * static_cast<double>(*packets_lost - *last_packets_lost_) /
                                              static_cast<double>(elapsed.count()),
                                          kMaxMetric);
        last_packets_lost_ = packets_lost;
        uploader.record_media(std::move(sample));
    }

    auto* participants = guarded->participants();
    if (!participants)
        return;
    ++scan_generation_;
    for (int row = 0; guarded && row < participants->rowCount(); ++row) {
        const auto index = participants->index(row, 0);
        const auto key = participants->data(index, Participants::KeyRole).toString();
        if (key.isEmpty())
            continue;
        const bool self = participants->data(index, Participants::IsYouRole).toBool();
        const bool watching = !self && participants->data(index, Participants::WatchingRole).toBool();
        const bool streaming = participants->data(index, Participants::StreamingRole).toBool();
        if (!(self ? streaming : watching))
            continue;
        auto found = streams_.find(key);
        if (found == streams_.end()) {
            if (next_stream_id_ >= kMaxId)
                continue;
            found = streams_.insert(key, StreamState{.id = ++next_stream_id_});
        }
        auto& state = found.value();
        state.self = self;
        state.seen_generation = scan_generation_;
        if (watching != state.watching && !self)
            record(uploader, watching ? "watch" : "unwatch", "screen", "in", state.id);
        if (self && !state.streaming)
            record(uploader, "publish", "screen", "out", state.id);
        state.watching = watching;
        state.streaming = streaming;

        const bool paused = streaming && participants->data(index, Participants::ScreenPausedRole).toBool();
        if (paused != state.paused && (watching || self))
            record(uploader, paused ? "paused" : "resumed", "screen", self ? "out" : "in", state.id);
        state.paused = paused;

        if (!due || paused || !connected)
            continue;
        if (!guarded)
            return;
        const auto stats = guarded->screenStats(key);
        if (!self && (!streaming || stats.history.empty()) && !state.waiting) {
            record(uploader, "waiting", "screen", "in", state.id);
            state.waiting = true;
        }
        if (!guarded || !streaming || stats.outgoing != self || (!self && stats.history.empty()))
            continue;
        if (self && stats.video.encoder.empty() && stats.measured_kbps <= 0 && stats.video.source_fps <= 0.0)
            continue;

        if (!self && stats.video.frames_decoded_per_second && *stats.video.frames_decoded_per_second > 0.0) {
            if (!state.first_frame) {
                record(uploader, "first_frame", "screen", "in", state.id);
                state.first_frame = true;
            }
            state.waiting = false;
        } else if (!self && stats.video.frames_decoded_per_second && *stats.video.frames_decoded_per_second == 0.0 &&
                   !state.first_frame && !state.waiting) {
            record(uploader, "waiting", "screen", "in", state.id);
            state.waiting = true;
        }

        Sample sample{.call = call_id_,
                      .stream = state.id,
                      .event = "sample",
                      .source = "screen",
                      .direction = self ? "out" : "in"};
        sample.interval_ms = metric(static_cast<double>(elapsed.count()), 86'400'000);
        sample.codec = codec_name(stats.video.codec);
        sample.state = state.waiting ? "waiting" : "active";
        if (!self) {
            if (stats.video.frames_received_per_second)
                sample.received_fps = metric(*stats.video.frames_received_per_second, 1000);
            if (stats.video.frames_decoded_per_second)
                sample.decoded_fps = metric(*stats.video.frames_decoded_per_second, 1000);
            sample.dropped_fps = metric(stats.video.frames_dropped_per_second, 1000);
            sample.decode_ms = stats.video.decode_ms ? metric(*stats.video.decode_ms) : std::nullopt;
            if (!stats.video.decoder.empty())
                sample.acceleration = stats.video.decoder_hardware ? "hardware" : "software";
        } else {
            sample.encoded_fps = metric(stats.video.frames_encoded_per_second, 1000);
            sample.sent_fps = metric(stats.video.frames_sent_per_second, 1000);
            sample.encode_ms = metric(stats.video.encode_ms);
            if (!stats.video.encoder.empty())
                sample.acceleration = stats.video.encoder_hardware ? "hardware" : "software";
        }
        if (stats.video.width > 0)
            sample.width = metric(stats.video.width, 65535);
        if (stats.video.height > 0)
            sample.height = metric(stats.video.height, 65535);
        sample.video_buffer_ms = stats.video.delays.actual_ms ? metric(*stats.video.delays.actual_ms) : std::nullopt;
        sample.video_target_ms = stats.video.delays.target_ms ? metric(*stats.video.delays.target_ms) : std::nullopt;
        sample.audio_buffer_ms = stats.audio.delays.actual_ms ? metric(*stats.audio.delays.actual_ms) : std::nullopt;
        sample.audio_target_ms = stats.audio.delays.target_ms ? metric(*stats.audio.delays.target_ms) : std::nullopt;
        sample.video_lost_ps = metric(stats.video.packets_lost_per_second, kMaxMetric);
        sample.audio_lost_ps = metric(stats.audio.packets_lost_per_second, kMaxMetric);
        sample.video_packets_ps = metric(stats.video.packets_per_second, kMaxMetric);
        sample.audio_packets_ps = metric(stats.audio.packets_per_second, kMaxMetric);
        if (self)
            sample.limitation = limitation_name(stats.video.limitation);
        sample.video_present = streaming;
        if (sample.video_buffer_ms && sample.audio_buffer_ms)
            sample.av_buffer_gap_ms =
                std::clamp<std::int64_t>(*sample.video_buffer_ms - *sample.audio_buffer_ms, -60'000, 60'000);
        uploader.record_media(std::move(sample));
    }
    for (auto it = streams_.begin(); it != streams_.end();) {
        if (it->seen_generation == scan_generation_) {
            ++it;
            continue;
        }
        if (it->watching)
            record(uploader, "unwatch", "screen", "in", it->id);
        if (it->self)
            record(uploader, "unpublish", "screen", "out", it->id);
        it = streams_.erase(it);
    }
}
