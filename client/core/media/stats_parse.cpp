#include "media/stats_parse.hpp"

#include "api/stats/rtcstats_objects.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace {
    using namespace driscord;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    template<typename Stream>
    void lift_rtp_stream(const webrtc::RTCStatsReport& report, const Stream& from, RtpStream& to) {
        to.mid = from.mid.value_or(std::string{});
        to.id = from.id();
        if (!from.codec_id) {
            return;
        }
        if (const auto* codec = report.GetAs<webrtc::RTCCodecStats>(*from.codec_id); codec && codec->mime_type) {
            to.codec = *codec->mime_type;
        }
    }

    void lift_received_rtp_stream(const webrtc::RTCInboundRtpStreamStats& from, ReceivedRtpStream& to) {
        to.packets_received = from.packets_received.value_or(0);
        to.packets_lost = from.packets_lost.value_or(0);
        to.jitter_seconds = from.jitter.value_or(0.0);
        to.jitter_available = from.jitter.has_value();
        to.packets_received_available = from.packets_received.has_value();
        to.packets_lost_available = from.packets_lost.has_value();
    }

    InboundAudio lift_inbound_audio(const webrtc::RTCInboundRtpStreamStats& from) {
        return {
            .total_samples_received = from.total_samples_received.value_or(0),
            .concealed_samples = from.concealed_samples.value_or(0),
            .concealment_events = from.concealment_events.value_or(0),
            .total_audio_energy = from.total_audio_energy.value_or(0.0),
            .total_samples_duration_seconds = from.total_samples_duration.value_or(0.0),
            .concealed_samples_available = from.concealed_samples.has_value(),
            .concealment_events_available = from.concealment_events.has_value(),
        };
    }

    InboundVideo lift_inbound_video(const webrtc::RTCInboundRtpStreamStats& from) {
        return {
            .frames_received = from.frames_received,
            .frames_decoded = from.frames_decoded.value_or(0),
            .frames_decoded_available = from.frames_decoded.has_value(),
            .key_frames_decoded = from.key_frames_decoded.value_or(0),
            .key_frames_decoded_available = from.key_frames_decoded.has_value(),
            .frames_dropped = from.frames_dropped.value_or(0),
            .total_decode_time_seconds = from.total_decode_time,
            .frame_width = from.frame_width.value_or(0),
            .frame_height = from.frame_height.value_or(0),
            .frames_per_second = from.frames_per_second.value_or(0.0),
            .freeze_count = from.freeze_count.value_or(0),
            .total_freezes_duration_seconds = from.total_freezes_duration.value_or(0.0),
            .total_inter_frame_delay_seconds = from.total_inter_frame_delay.value_or(0.0),
            .total_squared_inter_frame_delay_seconds = from.total_squared_inter_frame_delay.value_or(0.0),
            .freeze_stats_available = from.freeze_count.has_value() && from.total_freezes_duration.has_value(),
            .inter_frame_delay_available =
                from.total_inter_frame_delay.has_value() && from.total_squared_inter_frame_delay.has_value(),
            .pli_count = from.pli_count.value_or(0),
            .pli_count_available = from.pli_count.has_value(),
            .decoder_implementation = from.decoder_implementation.value_or(std::string{}),
            .power_efficient_decoder = from.power_efficient_decoder.value_or(false),
        };
    }

    std::optional<InboundRtpStream> lift_inbound_rtp_stream(const webrtc::RTCStatsReport& report,
                                                            const webrtc::RTCInboundRtpStreamStats& from) {
        InboundRtpStream to;
        if (from.kind == "audio") {
            to.media = lift_inbound_audio(from);
        } else if (from.kind == "video") {
            to.media = lift_inbound_video(from);
        } else {
            return std::nullopt;
        }
        lift_rtp_stream(report, from, to);
        lift_received_rtp_stream(from, to);
        to.bytes_received = from.bytes_received.value_or(0);
        to.bytes_received_available = from.bytes_received.has_value();
        to.retransmitted_packets_received = from.retransmitted_packets_received.value_or(0);
        to.nack_count = from.nack_count.value_or(0);
        to.nack_count_available = from.nack_count.has_value();
        to.jitter_buffer_delay_seconds = from.jitter_buffer_delay.value_or(0.0);
        to.jitter_buffer_target_delay_seconds = from.jitter_buffer_target_delay.value_or(0.0);
        to.jitter_buffer_emitted_count = from.jitter_buffer_emitted_count.value_or(0);
        to.estimated_playout_timestamp_ms = from.estimated_playout_timestamp;
        to.jitter_buffer_delay_available = from.jitter_buffer_delay.has_value();
        to.jitter_buffer_target_delay_available = from.jitter_buffer_target_delay.has_value();
        to.jitter_buffer_emitted_count_available = from.jitter_buffer_emitted_count.has_value();
        return to;
    }

    QualityLimitation lift_quality_limitation_reason(const std::optional<std::string>& reason) {
        if (!reason || *reason == "none") {
            return QualityLimitation::None;
        }
        if (*reason == "cpu") {
            return QualityLimitation::Cpu;
        }
        if (*reason == "bandwidth") {
            return QualityLimitation::Bandwidth;
        }
        return QualityLimitation::Other;
    }

    OutboundVideo lift_outbound_video(const webrtc::RTCStatsReport& report,
                                      const webrtc::RTCOutboundRtpStreamStats& from) {
        const auto* source =
            from.media_source_id ? report.GetAs<webrtc::RTCVideoSourceStats>(*from.media_source_id) : nullptr;
        OutboundVideo to{
            .frames_encoded = from.frames_encoded.value_or(0),
            .key_frames_encoded = from.key_frames_encoded.value_or(0),
            .frames_sent = from.frames_sent.value_or(0),
            .total_encode_time_seconds = from.total_encode_time.value_or(0.0),
            .frame_width = from.frame_width.value_or(0),
            .frame_height = from.frame_height.value_or(0),
            .frames_per_second = from.frames_per_second.value_or(0.0),
            .source_frames_per_second = source ? source->frames_per_second.value_or(0.0) : 0.0,
            .source_width = source ? source->width.value_or(0) : 0,
            .source_height = source ? source->height.value_or(0) : 0,
            .quality_limitation_reason = lift_quality_limitation_reason(from.quality_limitation_reason),
            .quality_limitation_bandwidth_seconds = 0.0,
            .quality_limitation_cpu_seconds = 0.0,
            .pli_count = from.pli_count.value_or(0),
            .encoder_implementation = from.encoder_implementation.value_or(std::string{}),
            .power_efficient_encoder = from.power_efficient_encoder.value_or(false),
            .power_efficient_encoder_available = from.power_efficient_encoder.has_value(),
            .frames_encoded_available = from.frames_encoded.has_value(),
            .key_frames_encoded_available = from.key_frames_encoded.has_value(),
            .frames_sent_available = from.frames_sent.has_value(),
            .total_encode_time_available = from.total_encode_time.has_value(),
            .frame_width_available = from.frame_width.has_value(),
            .frame_height_available = from.frame_height.has_value(),
            .frames_per_second_available = from.frames_per_second.has_value(),
            .source_frames_per_second_available = source && source->frames_per_second.has_value(),
            .source_width_available = source && source->width.has_value(),
            .source_height_available = source && source->height.has_value(),
            .quality_limitation_reason_available = from.quality_limitation_reason.has_value(),
            .pli_count_available = from.pli_count.has_value(),
        };
        if (from.quality_limitation_durations) {
            const auto& durations = *from.quality_limitation_durations;
            if (const auto it = durations.find("bandwidth"); it != durations.end()) {
                to.quality_limitation_bandwidth_seconds = it->second;
                to.quality_limitation_bandwidth_available = true;
            }
            if (const auto it = durations.find("cpu"); it != durations.end()) {
                to.quality_limitation_cpu_seconds = it->second;
                to.quality_limitation_cpu_available = true;
            }
        }
        return to;
    }

    std::optional<OutboundRtpStream> lift_outbound_rtp_stream(const webrtc::RTCStatsReport& report,
                                                              const webrtc::RTCOutboundRtpStreamStats& from) {
        OutboundRtpStream to;
        if (from.kind == "audio") {
            const auto* source =
                from.media_source_id ? report.GetAs<webrtc::RTCAudioSourceStats>(*from.media_source_id) : nullptr;
            to.media = OutboundAudio{
                .source_total_audio_energy = source ? source->total_audio_energy.value_or(0.0) : 0.0,
                .source_total_samples_duration_seconds = source ? source->total_samples_duration.value_or(0.0) : 0.0,
                .source_available = source && source->total_audio_energy && source->total_samples_duration,
            };
        } else if (from.kind == "video") {
            to.media = lift_outbound_video(report, from);
        } else {
            return std::nullopt;
        }
        lift_rtp_stream(report, from, to);
        to.packets_sent = from.packets_sent.value_or(0);
        to.rid = from.rid.value_or(std::string{});
        to.bytes_sent = from.bytes_sent.value_or(0);
        to.retransmitted_packets_sent = from.retransmitted_packets_sent.value_or(0);
        to.nack_count = from.nack_count.value_or(0);
        to.total_packet_send_delay_seconds = from.total_packet_send_delay.value_or(0.0);
        to.target_bitrate_bps = from.target_bitrate;
        to.bytes_sent_available = from.bytes_sent.has_value();
        to.retransmitted_packets_sent_available = from.retransmitted_packets_sent.has_value();
        to.nack_count_available = from.nack_count.has_value();
        if (const auto* remote =
                from.remote_id ? report.GetAs<webrtc::RTCRemoteInboundRtpStreamStats>(*from.remote_id) : nullptr) {
            to.remote_packets_lost = remote->packets_lost;
            to.remote_fraction_lost = remote->fraction_lost;
            if (remote->timestamp().IsFinite())
                to.remote_report_time = std::chrono::microseconds(remote->timestamp().us());
        }
        return to;
    }

    CandidatePair lift_nominated_pair(const webrtc::RTCStatsReport& report) {
        for (const auto* pair : report.GetStatsOfType<webrtc::RTCIceCandidatePairStats>()) {
            if (pair->nominated.value_or(false)) {
                return {
                    .current_round_trip_time_seconds = pair->current_round_trip_time,
                    .available_outgoing_bitrate_bps = pair->available_outgoing_bitrate,
                };
            }
        }
        return {};
    }
} // namespace

namespace driscord::media::detail {

    SessionStats parse_session_stats(const webrtc::RTCStatsReport& report) {
        SessionStats result;
        result.candidate_pair = lift_nominated_pair(report);
        for (const auto* outbound : report.GetStatsOfType<webrtc::RTCOutboundRtpStreamStats>()) {
            if (auto stream = lift_outbound_rtp_stream(report, *outbound)) {
                result.outbound.push_back(std::move(*stream));
            }
        }
        for (const auto* inbound : report.GetStatsOfType<webrtc::RTCInboundRtpStreamStats>()) {
            if (auto stream = lift_inbound_rtp_stream(report, *inbound)) {
                result.inbound.push_back(std::move(*stream));
            }
        }
        for (const auto* source : report.GetStatsOfType<webrtc::RTCAudioSourceStats>()) {
            result.audio_source.total_audio_energy += source->total_audio_energy.value_or(0.0);
            result.audio_source.total_samples_duration_seconds += source->total_samples_duration.value_or(0.0);
        }
        std::ranges::sort(result.outbound, {}, &RtpStream::mid);
        std::ranges::sort(result.inbound, {}, &RtpStream::mid);
        return result;
    }

} // namespace driscord::media::detail
