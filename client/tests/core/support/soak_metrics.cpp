#include "soak_metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace test_util {
    using namespace driscord::media;

    namespace {
        template<typename Value>
        Value gain(Value after, Value before) {
            return after >= before ? after - before : Value{};
        }

        double percent(double part, double whole) { return whole > 0.0 ? 100.0 * part / whole : 0.0; }

        double per_second(double amount, double seconds) { return seconds > 0.0 ? amount / seconds : 0.0; }

        const InboundRtpStream* usable(const InboundRtpStream* before, const InboundRtpStream& after) {
            return before && after.packets_received >= before->packets_received ? before : nullptr;
        }

        struct Received {
            uint64_t packets = 0;
            uint64_t lost = 0;
            double kbps = 0.0;
            double jitter_ms = 0.0;
            double jitter_buffer_ms = 0.0;
        };

        Received received(const InboundRtpStream* before, const InboundRtpStream& after, double seconds) {
            const uint64_t packets_before = before ? before->packets_received : 0;
            const int64_t lost_before = before ? before->packets_lost : 0;
            const uint64_t emitted =
                gain(after.jitter_buffer_emitted_count, before ? before->jitter_buffer_emitted_count : uint64_t{0});
            const double delay =
                std::max(0.0, after.jitter_buffer_delay_seconds - (before ? before->jitter_buffer_delay_seconds : 0.0));
            return {
                .packets = gain(after.packets_received, packets_before),
                .lost = static_cast<uint64_t>(std::max<int64_t>(0, after.packets_lost - lost_before)),
                .kbps = per_second(8.0 * static_cast<double>(
                                             gain(after.bytes_received, before ? before->bytes_received : uint64_t{0})),
                                   seconds) /
                        1000.0,
                .jitter_ms = after.jitter_seconds * 1000.0,
                .jitter_buffer_ms = emitted ? 1000.0 * delay / static_cast<double>(emitted) : 0.0,
            };
        }
    } // namespace

    std::string fixed(double value, int digits) {
        char text[32];
        std::snprintf(text, sizeof(text), "%.*f", digits, value);
        return text;
    }

    VideoInterval video_interval(const InboundRtpStream* before, const InboundRtpStream& after, double seconds) {
        before = usable(before, after);
        const auto* now = after.video();
        const auto* then = before ? before->video() : nullptr;
        VideoInterval result;
        if (!now) {
            return result;
        }
        const auto flow = received(before, after, seconds);
        result.codec = after.codec;
        result.width = now->frame_width;
        result.height = now->frame_height;
        result.frames_decoded = gain(now->frames_decoded, then ? then->frames_decoded : 0u);
        result.decoded_fps = per_second(result.frames_decoded, seconds);
        result.frames_dropped = gain(now->frames_dropped, then ? then->frames_dropped : 0u);
        result.freeze_count = gain(now->freeze_count, then ? then->freeze_count : 0u);
        result.freeze_seconds =
            std::max(0.0, now->total_freezes_duration_seconds - (then ? then->total_freezes_duration_seconds : 0.0));
        result.packets_received = flow.packets;
        result.packets_lost = flow.lost;
        result.loss_pct = percent(static_cast<double>(flow.lost), static_cast<double>(flow.packets + flow.lost));
        result.nack_count = gain(after.nack_count, before ? before->nack_count : 0u);
        result.pli_count = gain(now->pli_count, then ? then->pli_count : 0u);
        result.kbps = flow.kbps;
        result.jitter_ms = flow.jitter_ms;
        result.jitter_buffer_ms = flow.jitter_buffer_ms;
        return result;
    }

    AudioInterval audio_interval(const InboundRtpStream* before, const InboundRtpStream& after, double seconds) {
        before = usable(before, after);
        const auto* now = after.audio();
        const auto* then = before ? before->audio() : nullptr;
        AudioInterval result;
        if (!now) {
            return result;
        }
        const auto flow = received(before, after, seconds);
        result.codec = after.codec;
        result.total_samples = gain(now->total_samples_received, then ? then->total_samples_received : uint64_t{0});
        result.concealed_samples = gain(now->concealed_samples, then ? then->concealed_samples : uint64_t{0});
        result.concealment_events = gain(now->concealment_events, then ? then->concealment_events : uint64_t{0});
        result.concealed_pct =
            percent(static_cast<double>(result.concealed_samples), static_cast<double>(result.total_samples));
        result.packets_received = flow.packets;
        result.packets_lost = flow.lost;
        result.loss_pct = percent(static_cast<double>(flow.lost), static_cast<double>(flow.packets + flow.lost));
        result.kbps = flow.kbps;
        result.jitter_ms = flow.jitter_ms;
        result.jitter_buffer_ms = flow.jitter_buffer_ms;
        return result;
    }

    ToneInterval
    tone_interval(const ToneObservation* before, const ToneObservation& after, double expected_hz, double seconds) {
        ToneInterval result{.expected_hz = expected_hz};
        const size_t frames_before = before ? before->frames : 0;
        const size_t crossings_before = before ? before->positive_crossings : 0;
        const size_t analyzed_before = before ? before->analyzed_samples : 0;
        result.frames = gain(after.frames, frames_before);
        const size_t analyzed = gain(after.analyzed_samples, analyzed_before);
        if (analyzed > 0) {
            result.hz = static_cast<double>(gain(after.positive_crossings, crossings_before)) * after.sample_rate_hz /
                        static_cast<double>(analyzed);
        }
        result.ok = static_cast<double>(result.frames) >= kToneMinFrameRatio * 100.0 * seconds &&
                    std::abs(result.hz - expected_hz) <= kToneToleranceRatio * expected_hz;
        return result;
    }

    OutboundInterval
    outbound_interval(const OutboundRtpStream* before, const OutboundRtpStream& after, double seconds) {
        if (before && after.packets_sent < before->packets_sent) {
            before = nullptr;
        }
        OutboundInterval result;
        result.codec = after.codec;
        result.rid = after.rid;
        result.nack_count = gain(after.nack_count, before ? before->nack_count : 0u);
        result.retransmitted_packets =
            gain(after.retransmitted_packets_sent, before ? before->retransmitted_packets_sent : uint64_t{0});
        result.packets_sent = gain(after.packets_sent, before ? before->packets_sent : uint64_t{0});
        result.kbps =
            per_second(8.0 * static_cast<double>(gain(after.bytes_sent, before ? before->bytes_sent : uint64_t{0})),
                       seconds) /
            1000.0;
        const auto* now = after.video();
        if (!now) {
            return result;
        }
        const auto* then = before ? before->video() : nullptr;
        const uint32_t sent = gain(now->frames_sent, then ? then->frames_sent : 0u);
        const uint32_t encoded = gain(now->frames_encoded, then ? then->frames_encoded : 0u);
        result.width = now->frame_width;
        result.height = now->frame_height;
        result.fps = per_second(sent, seconds);
        result.encode_ms =
            encoded
                ? 1000.0 *
                      std::max(0.0, now->total_encode_time_seconds - (then ? then->total_encode_time_seconds : 0.0)) /
                      encoded
                : 0.0;
        result.limitation = now->quality_limitation_reason;
        result.limited_cpu_seconds =
            std::max(0.0, now->quality_limitation_cpu_seconds - (then ? then->quality_limitation_cpu_seconds : 0.0));
        result.limited_bandwidth_seconds = std::max(0.0,
                                                    now->quality_limitation_bandwidth_seconds -
                                                        (then ? then->quality_limitation_bandwidth_seconds : 0.0));
        result.pli_count = gain(now->pli_count, then ? then->pli_count : 0u);
        return result;
    }

    void TrackTotals::add(const VideoInterval& value, double interval_seconds, size_t interval) {
        ++intervals;
        seconds += interval_seconds;
        frames_decoded += value.frames_decoded;
        frames_dropped += value.frames_dropped;
        freeze_count += value.freeze_count;
        freeze_seconds += value.freeze_seconds;
        packets_received += value.packets_received;
        packets_lost += value.packets_lost;
        const double freeze = percent(value.freeze_seconds, interval_seconds);
        if (freeze > worst_freeze_pct) {
            worst_freeze_pct = freeze;
            worst_freeze_interval = interval;
        }
    }

    void
    TrackTotals::add(const AudioInterval& value, const ToneInterval& tone, double interval_seconds, size_t interval) {
        ++intervals;
        seconds += interval_seconds;
        total_samples += value.total_samples;
        concealed_samples += value.concealed_samples;
        concealment_events += value.concealment_events;
        packets_received += value.packets_received;
        packets_lost += value.packets_lost;
        tone_failures += !tone.ok;
        if (value.concealed_pct > worst_concealed_pct) {
            worst_concealed_pct = value.concealed_pct;
            worst_concealed_interval = interval;
        }
    }

    double TrackTotals::concealed_pct() const {
        return percent(static_cast<double>(concealed_samples), static_cast<double>(total_samples));
    }

    double TrackTotals::freeze_pct() const { return percent(freeze_seconds, seconds); }

    double TrackTotals::loss_pct() const {
        return percent(static_cast<double>(packets_lost), static_cast<double>(packets_received + packets_lost));
    }

    std::vector<std::string> soak_failures(const SoakFindings& findings) {
        std::vector<std::string> result;
        if (findings.disconnects > 0) {
            result.push_back(std::to_string(findings.disconnects) + " disconnects");
        }
        if (findings.rejoins > 0) {
            result.push_back(std::to_string(findings.rejoins) + " rejoins");
        }
        if (findings.stats_failures > 0) {
            result.push_back(std::to_string(findings.stats_failures) + " stats collections failed");
        }
        for (const auto& [name, totals] : findings.tracks) {
            if (totals.concealed_pct() > kSoakMaxConcealedPct) {
                result.push_back(name + ": audio concealment " + fixed(totals.concealed_pct(), 2) + "% > " +
                                 fixed(kSoakMaxConcealedPct, 1) + "%");
            }
            if (totals.freeze_pct() > kSoakMaxFreezePct) {
                result.push_back(name + ": video freeze " + fixed(totals.freeze_pct(), 2) + "% > " +
                                 fixed(kSoakMaxFreezePct, 1) + "%");
            }
            if (totals.missing > 0) {
                result.push_back(name + ": absent in " + std::to_string(totals.missing) + " intervals");
            }
            if (totals.tone_failures > 0) {
                result.push_back(name + ": tone not detected in " + std::to_string(totals.tone_failures) +
                                 " intervals");
            }
        }
        return result;
    }

} // namespace test_util
