#include "media/stats.hpp"

#include <algorithm>

namespace {
    template<typename Value>
    bool reset_counter(Value current, bool current_available, Value previous, bool previous_available) {
        return current_available && previous_available && current < previous;
    }

    template<typename Value>
    std::optional<Value> counter_delta(Value current, bool current_available, Value previous, bool previous_available) {
        return driscord::media::monotonic_counter_delta(current, previous, current_available && previous_available);
    }
} // namespace

namespace driscord::media {

    bool InboundRtpStream::is_video() const noexcept { return std::holds_alternative<InboundVideo>(media); }

    const InboundAudio* InboundRtpStream::audio() const noexcept { return std::get_if<InboundAudio>(&media); }

    const InboundVideo* InboundRtpStream::video() const noexcept { return std::get_if<InboundVideo>(&media); }

    bool OutboundRtpStream::is_video() const noexcept { return std::holds_alternative<OutboundVideo>(media); }

    const OutboundAudio* OutboundRtpStream::audio() const noexcept { return std::get_if<OutboundAudio>(&media); }

    const OutboundVideo* OutboundRtpStream::video() const noexcept { return std::get_if<OutboundVideo>(&media); }

    const InboundRtpStream* SessionStats::find_inbound(std::string_view mid) const noexcept {
        for (const auto& stream : inbound) {
            if (stream.mid == mid) {
                return &stream;
            }
        }
        return nullptr;
    }

    OutgoingStatsInterval
    outgoing_stats_interval(const OutboundRtpStream& current, const OutboundRtpStream* previous, double seconds) {
        OutgoingStatsInterval result;
        if (!previous || previous->id != current.id || previous->mid != current.mid || previous->rid != current.rid ||
            previous->codec != current.codec || previous->is_video() != current.is_video() || seconds <= 0 ||
            !std::isfinite(seconds))
            return result;

        const auto* video = current.video();
        const auto* before = previous->video();
        result.counter_reset = reset_counter(current.bytes_sent,
                                             current.bytes_sent_available,
                                             previous->bytes_sent,
                                             previous->bytes_sent_available) ||
                               reset_counter(current.retransmitted_packets_sent,
                                             current.retransmitted_packets_sent_available,
                                             previous->retransmitted_packets_sent,
                                             previous->retransmitted_packets_sent_available) ||
                               reset_counter(current.nack_count,
                                             current.nack_count_available,
                                             previous->nack_count,
                                             previous->nack_count_available);
        if (video) {
            result.counter_reset = result.counter_reset ||
                                   reset_counter(video->frames_encoded,
                                                 video->frames_encoded_available,
                                                 before->frames_encoded,
                                                 before->frames_encoded_available) ||
                                   reset_counter(video->frames_sent,
                                                 video->frames_sent_available,
                                                 before->frames_sent,
                                                 before->frames_sent_available) ||
                                   reset_counter(video->key_frames_encoded,
                                                 video->key_frames_encoded_available,
                                                 before->key_frames_encoded,
                                                 before->key_frames_encoded_available) ||
                                   reset_counter(video->total_encode_time_seconds,
                                                 video->total_encode_time_available,
                                                 before->total_encode_time_seconds,
                                                 before->total_encode_time_available) ||
                                   reset_counter(video->quality_limitation_cpu_seconds,
                                                 video->quality_limitation_cpu_available,
                                                 before->quality_limitation_cpu_seconds,
                                                 before->quality_limitation_cpu_available) ||
                                   reset_counter(video->quality_limitation_bandwidth_seconds,
                                                 video->quality_limitation_bandwidth_available,
                                                 before->quality_limitation_bandwidth_seconds,
                                                 before->quality_limitation_bandwidth_available) ||
                                   reset_counter(video->pli_count,
                                                 video->pli_count_available,
                                                 before->pli_count,
                                                 before->pli_count_available);
        }
        if (result.counter_reset)
            return result;

        result.measured = true;
        const auto bytes = counter_delta(current.bytes_sent,
                                         current.bytes_sent_available,
                                         previous->bytes_sent,
                                         previous->bytes_sent_available);
        if (bytes)
            result.actual_kbps = static_cast<double>(*bytes) * 0.008 / seconds;
        result.retransmitted_packets = counter_delta(current.retransmitted_packets_sent,
                                                     current.retransmitted_packets_sent_available,
                                                     previous->retransmitted_packets_sent,
                                                     previous->retransmitted_packets_sent_available);
        result.nacks = counter_delta(current.nack_count,
                                     current.nack_count_available,
                                     previous->nack_count,
                                     previous->nack_count_available);
        if (const auto* audio = current.audio()) {
            const auto* earlier = previous->audio();
            const auto duration = counter_delta(audio->source_total_samples_duration_seconds,
                                                audio->source_available,
                                                earlier->source_total_samples_duration_seconds,
                                                earlier->source_available);
            const auto energy = counter_delta(audio->source_total_audio_energy,
                                              audio->source_available,
                                              earlier->source_total_audio_energy,
                                              earlier->source_available);
            if (duration)
                result.source_ms = *duration * 1000.0;
            if (duration && energy && *duration > 0.0)
                result.source_level_dbfs = std::max(10.0 * std::log10(*energy / *duration), kSilentSourceDbfs);
        }
        if (!video)
            return result;

        result.frames_encoded = counter_delta(video->frames_encoded,
                                              video->frames_encoded_available,
                                              before->frames_encoded,
                                              before->frames_encoded_available);
        result.frames_sent = counter_delta(video->frames_sent,
                                           video->frames_sent_available,
                                           before->frames_sent,
                                           before->frames_sent_available);
        result.key_frames_encoded = counter_delta(video->key_frames_encoded,
                                                  video->key_frames_encoded_available,
                                                  before->key_frames_encoded,
                                                  before->key_frames_encoded_available);
        result.plis =
            counter_delta(video->pli_count, video->pli_count_available, before->pli_count, before->pli_count_available);
        if (result.frames_encoded)
            result.encoded_fps = static_cast<double>(*result.frames_encoded) / seconds;
        if (result.frames_sent)
            result.sent_fps = static_cast<double>(*result.frames_sent) / seconds;
        const auto encode_time = counter_delta(video->total_encode_time_seconds,
                                               video->total_encode_time_available,
                                               before->total_encode_time_seconds,
                                               before->total_encode_time_available);
        if (encode_time && result.frames_encoded && *result.frames_encoded > 0)
            result.encode_ms = *encode_time * 1000.0 / static_cast<double>(*result.frames_encoded);
        const auto cpu = counter_delta(video->quality_limitation_cpu_seconds,
                                       video->quality_limitation_cpu_available,
                                       before->quality_limitation_cpu_seconds,
                                       before->quality_limitation_cpu_available);
        const auto bandwidth = counter_delta(video->quality_limitation_bandwidth_seconds,
                                             video->quality_limitation_bandwidth_available,
                                             before->quality_limitation_bandwidth_seconds,
                                             before->quality_limitation_bandwidth_available);
        if (cpu)
            result.cpu_limited_ms = *cpu * 1000.0;
        if (bandwidth)
            result.bandwidth_limited_ms = *bandwidth * 1000.0;
        return result;
    }

    IncomingAudioStatsInterval incoming_audio_stats_interval(const InboundRtpStream& current,
                                                             const InboundRtpStream* previous) {
        IncomingAudioStatsInterval result;
        if (!previous || !current.audio() || !previous->audio() || previous->mid != current.mid ||
            previous->id != current.id || current.bytes_received < previous->bytes_received)
            return result;
        const auto& audio = *current.audio();
        const auto& before = *previous->audio();
        result.concealed_samples = counter_delta(audio.concealed_samples,
                                                 audio.concealed_samples_available,
                                                 before.concealed_samples,
                                                 before.concealed_samples_available);
        result.concealment_events = counter_delta(audio.concealment_events,
                                                  audio.concealment_events_available,
                                                  before.concealment_events,
                                                  before.concealment_events_available);
        const auto emitted = counter_delta(current.jitter_buffer_emitted_count,
                                           current.jitter_buffer_emitted_count_available,
                                           previous->jitter_buffer_emitted_count,
                                           previous->jitter_buffer_emitted_count_available);
        if (!emitted || *emitted == 0)
            return result;
        const auto delay = counter_delta(current.jitter_buffer_delay_seconds,
                                         current.jitter_buffer_delay_available,
                                         previous->jitter_buffer_delay_seconds,
                                         previous->jitter_buffer_delay_available);
        const auto target = counter_delta(current.jitter_buffer_target_delay_seconds,
                                          current.jitter_buffer_target_delay_available,
                                          previous->jitter_buffer_target_delay_seconds,
                                          previous->jitter_buffer_target_delay_available);
        if (delay)
            result.jitter_buffer_ms = *delay * 1000.0 / static_cast<double>(*emitted);
        if (target)
            result.jitter_target_ms = *target * 1000.0 / static_cast<double>(*emitted);
        return result;
    }

    VoiceCallStats summarize_voice_stats(bool connected, const std::optional<SessionStats>& stats) {
        VoiceCallStats result;
        result.connected = connected;
        if (!stats) {
            return result;
        }
        result.measured = true;
        if (const auto rtt = stats->candidate_pair.current_round_trip_time_seconds) {
            result.rtt_ms = static_cast<int>(std::lround(*rtt * 1000.0));
        }
        const auto sent = stats->sent<OutboundAudio>();
        result.packets_sent = sent.packets_sent;
        result.bytes_sent = sent.bytes_sent;
        for (const auto& inbound : stats->inbound) {
            const auto* audio = inbound.audio();
            if (audio == nullptr) {
                continue;
            }
            result.packets_received += inbound.packets_received;
            result.bytes_received += inbound.bytes_received;
            result.packets_lost += inbound.packets_lost;
            result.concealed_samples += audio->concealed_samples;
            ++result.remote_tracks;
        }
        return result;
    }

    void summarize_screen_encoder(VoiceCallStats& result,
                                  const SessionStats& publisher,
                                  const std::set<std::string>& screen_mids) {
        bool hardware = true;
        for (const auto& stream : publisher.outbound) {
            const auto* video = stream.video();
            if (video == nullptr || video->encoder_implementation.empty() || !screen_mids.contains(stream.mid)) {
                continue;
            }
            if (result.screen_encoder.empty()) {
                result.screen_encoder = video->encoder_implementation;
            }
            hardware = hardware && video->power_efficient_encoder;
        }
        result.screen_encoder_hardware = !result.screen_encoder.empty() && hardware;
    }
} // namespace driscord::media
