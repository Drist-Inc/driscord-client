#include "media/livekit_client_internal.hpp"

#include "media/media_config.hpp"
#include "media/video/screen/stats.hpp"
#include "utils/log.hpp"
#include "utils/metrics.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <string>

namespace driscord::media::detail {
    namespace {
        template<typename Value>
        std::string optional_value(std::optional<Value> number) {
            return number && std::isfinite(static_cast<double>(*number)) ? std::to_string(*number) : "n/a";
        }

        template<typename Value>
        std::string available_value(Value value, bool available) {
            return optional_value(available ? std::optional<Value>(value) : std::nullopt);
        }

        std::string limitation(const OutboundVideo& video) {
            if (!video.quality_limitation_reason_available)
                return "n/a";
            switch (video.quality_limitation_reason) {
                case QualityLimitation::None:
                    return "none";
                case QualityLimitation::Cpu:
                    return "cpu";
                case QualityLimitation::Bandwidth:
                    return "bandwidth";
                case QualityLimitation::Other:
                    return "other";
            }
            LOG_ERROR() << "Unknown quality limitation=" << static_cast<int>(video.quality_limitation_reason);
            return "n/a";
        }

        std::optional<double> milliseconds(std::optional<double> seconds) {
            return seconds ? std::optional<double>(*seconds * 1000.0) : std::nullopt;
        }
    } // namespace

    bool StatsLog::due(utils::MetricsClock::time_point now) const {
        return previous_at_ == utils::MetricsClock::time_point{} ||
               now - previous_at_ >= livekit_config::kStatsInterval;
    }

    void StatsLog::write(const LiveKitPort::Stats& value,
                         std::string_view connection,
                         const std::map<std::string, std::string>& publications) {
        const auto now = utils::MetricsClock::now();
        const double seconds =
            previous_at_ == utils::MetricsClock::time_point{} ? 0.0 : utils::seconds(now - previous_at_);
        std::set<std::string> implementations;
        for (const auto& stream : value.publisher.outbound) {
            const auto before = std::ranges::find_if(previous_.publisher.outbound, [&](const auto& old) {
                return old.mid == stream.mid && old.rid == stream.rid && old.id == stream.id;
            });
            const auto measured =
                outgoing_stats_interval(stream,
                                        before != previous_.publisher.outbound.end() ? &*before : nullptr,
                                        seconds);
            const auto publication = publications.find(stream.mid);
            const auto context = "call=" + std::string(connection) +
                                 " publication=" + (publication != publications.end() ? publication->second : "n/a") +
                                 " stats_id=" + stream.id + " mid=" + stream.mid + " rid=" + stream.rid;
            const auto window = measured.counter_reset ? "counter_reset"
                                : measured.measured    ? "measured"
                                                       : "new_stream";
            if (const auto* video = stream.video()) {
                const auto key = "encoder " + context;
                implementations.insert(key);
                implementation(key,
                               video->encoder_implementation,
                               video->power_efficient_encoder_available ? std::optional(video->power_efficient_encoder)
                                                                        : std::nullopt);
                LOG_INFO() << "LiveKit outgoing " << context << " min_bps=" << optional_value(stream.min_bitrate_bps)
                           << " max_bps=" << optional_value(stream.max_bitrate_bps) << " codec=" << stream.codec
                           << " encoder="
                           << (video->encoder_implementation.empty() ? "n/a" : video->encoder_implementation)
                           << " width=" << available_value(video->frame_width, video->frame_width_available)
                           << " height=" << available_value(video->frame_height, video->frame_height_available)
                           << " fps=" << available_value(video->frames_per_second, video->frames_per_second_available)
                           << " source_fps="
                           << available_value(video->source_frames_per_second,
                                              video->source_frames_per_second_available)
                           << " source_width=" << available_value(video->source_width, video->source_width_available)
                           << " source_height=" << available_value(video->source_height, video->source_height_available)
                           << " quality_limitation=" << limitation(*video) << " interval_ms=" << seconds * 1000.0
                           << " window=" << window
                           << " frames_encoded_delta=" << optional_value(measured.frames_encoded)
                           << " frames_sent_delta=" << optional_value(measured.frames_sent)
                           << " key_frames_encoded_delta=" << optional_value(measured.key_frames_encoded)
                           << " encoded_fps=" << optional_value(measured.encoded_fps)
                           << " sent_fps=" << optional_value(measured.sent_fps)
                           << " encode_ms=" << optional_value(measured.encode_ms)
                           << " cpu_limited_ms=" << optional_value(measured.cpu_limited_ms)
                           << " bandwidth_limited_ms=" << optional_value(measured.bandwidth_limited_ms)
                           << " actual_kbps=" << optional_value(measured.actual_kbps)
                           << " target_bitrate_bps=" << optional_value(stream.target_bitrate_bps)
                           << " retransmitted_packets_delta=" << optional_value(measured.retransmitted_packets)
                           << " nack_delta=" << optional_value(measured.nacks)
                           << " pli_delta=" << optional_value(measured.plis)
                           << " remote_lost_total=" << optional_value(stream.remote_packets_lost)
                           << " remote_fraction_lost=" << optional_value(stream.remote_fraction_lost);
            } else {
                LOG_INFO() << "LiveKit outgoing " << context << " codec=" << stream.codec
                           << " interval_ms=" << seconds * 1000.0 << " window=" << window
                           << " source_ms=" << optional_value(measured.source_ms)
                           << " source_level_dbfs=" << optional_value(measured.source_level_dbfs)
                           << " actual_kbps=" << optional_value(measured.actual_kbps)
                           << " target_bitrate_bps=" << optional_value(stream.target_bitrate_bps)
                           << " retransmitted_packets_delta=" << optional_value(measured.retransmitted_packets)
                           << " nack_delta=" << optional_value(measured.nacks)
                           << " remote_lost_total=" << optional_value(stream.remote_packets_lost)
                           << " remote_fraction_lost=" << optional_value(stream.remote_fraction_lost);
            }
        }
        for (const auto& stream : value.subscriber.inbound) {
            const auto before = std::ranges::find_if(previous_.subscriber.inbound, [&](const auto& old) {
                return old.mid == stream.mid && old.id == stream.id;
            });
            const auto* previous = before != previous_.subscriber.inbound.end() ? &*before : nullptr;
            if (const auto* video = stream.video()) {
                const auto* old_video = previous ? previous->video() : nullptr;
                const bool comparable =
                    old_video && previous->codec == stream.codec && seconds > 0 && std::isfinite(seconds);
                const bool counter_reset =
                    comparable && (stream.bytes_received < previous->bytes_received ||
                                   (stream.packets_received_available && previous->packets_received_available &&
                                    stream.packets_received < previous->packets_received) ||
                                   (video->frames_decoded_available && old_video->frames_decoded_available &&
                                    video->frames_decoded < old_video->frames_decoded) ||
                                   (video->frames_received && old_video->frames_received &&
                                    *video->frames_received < *old_video->frames_received));
                const bool measured_interval = comparable && !counter_reset;
                const auto measured =
                    screen_receive_video_stats(stream, measured_interval ? previous : nullptr, seconds);
                const auto window = counter_reset ? "counter_reset" : measured_interval ? "measured" : "new_stream";
                std::optional<uint64_t> packets;
                std::optional<double> lost;
                std::optional<double> loss_percent;
                std::optional<uint32_t> freezes;
                std::optional<double> freeze_seconds;
                std::optional<double> inter_frame_seconds;
                std::optional<double> squared_inter_frame_seconds;
                std::optional<double> weighted_inter_frame_ms;
                if (measured_interval) {
                    packets = monotonic_counter_delta(stream.packets_received,
                                                      previous->packets_received,
                                                      stream.packets_received_available &&
                                                          previous->packets_received_available);
                    // RTP loss can decrease when late packets arrive; retain that signed correction.
                    if (stream.packets_lost_available && previous->packets_lost_available)
                        lost = static_cast<double>(stream.packets_lost) - static_cast<double>(previous->packets_lost);
                    if (packets && lost && *lost >= 0) {
                        const double expected = static_cast<double>(*packets) + *lost;
                        if (expected > 0)
                            loss_percent = *lost * 100.0 / expected;
                    }
                    const bool freeze_available = video->freeze_stats_available && old_video->freeze_stats_available;
                    freezes = monotonic_counter_delta(video->freeze_count, old_video->freeze_count, freeze_available);
                    freeze_seconds = monotonic_counter_delta(video->total_freezes_duration_seconds,
                                                             old_video->total_freezes_duration_seconds,
                                                             freeze_available && freezes.has_value());
                    const bool cadence_available =
                        video->inter_frame_delay_available && old_video->inter_frame_delay_available;
                    inter_frame_seconds = monotonic_counter_delta(video->total_inter_frame_delay_seconds,
                                                                  old_video->total_inter_frame_delay_seconds,
                                                                  cadence_available);
                    squared_inter_frame_seconds =
                        monotonic_counter_delta(video->total_squared_inter_frame_delay_seconds,
                                                old_video->total_squared_inter_frame_delay_seconds,
                                                cadence_available);
                    // Weight each sink-delivery gap by its duration; no displayed-frame count is inferred.
                    if (inter_frame_seconds && squared_inter_frame_seconds && *inter_frame_seconds > 0 &&
                        *squared_inter_frame_seconds > 0)
                        weighted_inter_frame_ms = *squared_inter_frame_seconds * 1000.0 / *inter_frame_seconds;
                }
                const auto key =
                    "decoder call=" + std::string(connection) + " stats_id=" + stream.id + " mid=" + stream.mid;
                implementations.insert(key);
                implementation(key, video->decoder_implementation, video->power_efficient_decoder);
                LOG_INFO() << "LiveKit incoming call=" << connection << " stats_id=" << stream.id
                           << " mid=" << stream.mid << " " << video->frame_width << "x" << video->frame_height
                           << " interval_s=" << seconds << " decoded_fps_snapshot=" << video->frames_per_second
                           << " window=" << window
                           << " received_fps=" << optional_value(measured.frames_received_per_second)
                           << " buffer_output_fps=" << optional_value(measured.buffer_output_fps)
                           << " decoded_fps=" << optional_value(measured.frames_decoded_per_second)
                           << " decode_ms=" << optional_value(measured.decode_ms)
                           << " received_packets_delta=" << optional_value(packets)
                           << " lost_packets_delta=" << optional_value(lost)
                           << " loss_percent=" << optional_value(loss_percent)
                           << " nack_per_s=" << optional_value(measured.nacks_per_second)
                           << " pli_per_s=" << optional_value(measured.plis_per_second)
                           << " lost_total=" << stream.packets_lost << " dropped_total=" << video->frames_dropped
                           << " freeze_count_delta=" << optional_value(freezes)
                           << " freeze_ms_delta=" << optional_value(milliseconds(freeze_seconds))
                           << " inter_frame_delay_ms_delta=" << optional_value(milliseconds(inter_frame_seconds))
                           << " inter_frame_delay_squared_s2_delta=" << optional_value(squared_inter_frame_seconds)
                           << " inter_frame_delay_weighted_ms=" << optional_value(weighted_inter_frame_ms)
                           << " screen_playout_min_ms=" << video->screen_playout_minimum.count()
                           << " jitter_buffer_ms=" << optional_value(measured.delays.actual_ms)
                           << " jitter_target_ms=" << optional_value(measured.delays.target_ms);
            } else if (stream.audio()) {
                const auto measured = incoming_audio_stats_interval(stream, seconds > 0 ? previous : nullptr);
                LOG_INFO() << "LiveKit incoming audio call=" << connection << " stats_id=" << stream.id
                           << " mid=" << stream.mid << " codec=" << stream.codec << " interval_ms=" << seconds * 1000.0
                           << " concealed_samples_delta=" << optional_value(measured.concealed_samples)
                           << " concealment_events_delta=" << optional_value(measured.concealment_events)
                           << " jitter_buffer_ms=" << optional_value(measured.jitter_buffer_ms)
                           << " jitter_target_ms=" << optional_value(measured.jitter_target_ms);
            }
        }
        LOG_INFO() << "LiveKit transport call=" << connection << " available_outgoing_bitrate_bps="
                   << optional_value(value.publisher.candidate_pair.available_outgoing_bitrate_bps)
                   << " publisher_rtt_ms="
                   << optional_value(milliseconds(value.publisher.candidate_pair.current_round_trip_time_seconds))
                   << " subscriber_rtt_ms="
                   << optional_value(milliseconds(value.subscriber.candidate_pair.current_round_trip_time_seconds));
        std::erase_if(logged_, [&](const auto& item) { return !implementations.contains(item.first); });
        previous_ = value;
        previous_at_ = now;
    }

    void StatsLog::implementation(const std::string& stream,
                                  const std::string& implementation,
                                  std::optional<bool> hardware) {
        if (implementation.empty()) {
            return;
        }
        auto& logged = logged_[stream];
        const auto value = implementation + " observed_path=" +
                           (!hardware   ? "unknown"
                            : *hardware ? "hardware"
                                        : "software");
        if (logged != value) {
            LOG_INFO() << "LiveKit " << stream << " implementation=" << value;
            logged = value;
        }
    }
} // namespace driscord::media::detail
