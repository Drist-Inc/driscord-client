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

    template<typename T>
    std::optional<std::int64_t> metric(const std::optional<T>& value, driscord::api::IntegerLimits limits) {
        return value ? metric(static_cast<double>(*value), limits.maximum) : std::nullopt;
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
    if (!connected)
        last_sample_ = {};
    const bool first = last_sample_ == std::chrono::steady_clock::time_point{};
    const bool due = connected && (first || now - last_sample_ >= kSampleInterval);
    if (due) {
        last_sample_ = now;
        const auto& voice = guarded->statsSnapshot();
        Sample sample{.call = call_id_, .stream = 0, .event = "sample", .source = "voice", .direction = "in"};
        sample.rtt_ms = metric(voice.last_rtt_ms, handlers::limits::kTelemetryMediaSampleRttMs);
        sample.audio_present = voice.remote_tracks > 0;
        if (first) {
            sample.interval_ms = 0;
        } else {
            sample.interval_ms = metric(voice.audio_interval_ms, handlers::limits::kTelemetryMediaSampleIntervalMs);
            sample.audio_kbps = metric(voice.audio_kbps, handlers::limits::kTelemetryMediaSampleAudioKbps);
            sample.audio_jitter_ms =
                metric(voice.audio_jitter_ms, handlers::limits::kTelemetryMediaSampleAudioJitterMs);
            sample.audio_packets_ps =
                metric(voice.audio_packets_ps, handlers::limits::kTelemetryMediaSampleAudioPacketsPs);
            sample.audio_lost_ps = metric(voice.audio_lost_ps, handlers::limits::kTelemetryMediaSampleAudioLostPs);
            sample.concealed_ps = metric(voice.concealed_ps, handlers::limits::kTelemetryMediaSampleConcealedPs);
        }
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

        if (!due || paused)
            continue;
        if (!guarded)
            return;
        const auto stats = guarded->screenStats(key);
        if (!guarded || stats.outgoing != self)
            continue;

        if (!self) {
            // Audio alone can populate history. A decoded frame can also precede the first FPS interval.
            const auto& fps = stats.video.frames_decoded_per_second;
            const bool decoded = (fps && *fps > 0.0) || (stats.video.decoded_width && stats.video.decoded_height);
            if (streaming && decoded) {
                if (!state.first_frame) {
                    record(uploader, "first_frame", "screen", "in", state.id);
                    state.first_frame = true;
                }
                state.waiting = false;
            } else if (!state.waiting && (!state.first_frame || !streaming || stats.history.empty())) {
                record(uploader, "waiting", "screen", "in", state.id);
                state.waiting = true;
            }
            if (!streaming || stats.history.empty())
                continue;
        } else if (stats.video.encoder.empty() && stats.measured_kbps <= 0 && stats.video.source_fps <= 0.0) {
            continue;
        }

        Sample sample{.call = call_id_,
                      .stream = state.id,
                      .event = "sample",
                      .source = "screen",
                      .direction = self ? "out" : "in"};
        // The WebRTC sampling interval is independent of the upload cadence.
        const auto& interval = stats.interval;
        if (interval.seconds > 0)
            sample.interval_ms =
                metric(interval.seconds * 1000.0, handlers::limits::kTelemetryMediaSampleIntervalMs.maximum);
        sample.video_kbps = metric(interval.video_kbps, handlers::limits::kTelemetryMediaSampleVideoKbps);
        sample.audio_kbps = metric(interval.audio_kbps, handlers::limits::kTelemetryMediaSampleAudioKbps);
        sample.video_jitter_ms = metric(interval.video_jitter_ms, handlers::limits::kTelemetryMediaSampleVideoJitterMs);
        sample.audio_jitter_ms = metric(interval.audio_jitter_ms, handlers::limits::kTelemetryMediaSampleAudioJitterMs);
        sample.concealed_ps = metric(interval.concealed_per_second, handlers::limits::kTelemetryMediaSampleConcealedPs);
        sample.nack = metric(interval.nacks, handlers::limits::kTelemetryMediaSampleNack);
        sample.pli = metric(interval.plis, handlers::limits::kTelemetryMediaSamplePli);
        sample.keyframes = metric(interval.keyframes, handlers::limits::kTelemetryMediaSampleKeyframes);
        sample.freezes = metric(interval.freezes, handlers::limits::kTelemetryMediaSampleFreezes);
        sample.freeze_ms = metric(interval.freeze_ms, handlers::limits::kTelemetryMediaSampleFreezeMs);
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
