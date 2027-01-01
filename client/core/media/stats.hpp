#pragma once

#include "media/media_config.hpp"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace driscord::media {

    enum class QualityLimitation
    {
        None,
        Cpu,
        Bandwidth,
        Other,
    };

    struct RtpStream {
        std::string mid;
        std::string codec;
        std::string id;
    };

    struct ReceivedRtpStream : RtpStream {
        uint64_t packets_received = 0;
        int64_t packets_lost = 0;
        double jitter_seconds = 0.0;
        bool jitter_available = false;
        bool packets_received_available = false;
        bool packets_lost_available = false;
    };

    struct InboundAudio {
        uint64_t total_samples_received = 0;
        uint64_t concealed_samples = 0;
        uint64_t concealment_events = 0;
        double total_audio_energy = 0.0;
        double total_samples_duration_seconds = 0.0;
        bool concealed_samples_available = false;
        bool concealment_events_available = false;
    };

    struct InboundVideo {
        std::optional<uint32_t> frames_received;
        uint32_t frames_decoded = 0;
        bool frames_decoded_available = false;
        uint32_t key_frames_decoded = 0;
        bool key_frames_decoded_available = false;
        uint32_t frames_dropped = 0;
        std::optional<double> total_decode_time_seconds;
        uint32_t frame_width = 0;
        uint32_t frame_height = 0;
        double frames_per_second = 0.0;
        uint32_t freeze_count = 0;
        double total_freezes_duration_seconds = 0.0;
        double total_inter_frame_delay_seconds = 0.0;
        double total_squared_inter_frame_delay_seconds = 0.0;
        bool freeze_stats_available = false;
        bool inter_frame_delay_available = false;
        uint32_t pli_count = 0;
        bool pli_count_available = false;
        std::string decoder_implementation;
        bool power_efficient_decoder = false;
        // Local receiver request, separate from WebRTC's measured jitter buffer target.
        std::chrono::milliseconds screen_playout_minimum{};
    };

    struct InboundRtpStream : ReceivedRtpStream {
        uint64_t bytes_received = 0;
        bool bytes_received_available = false;
        uint64_t retransmitted_packets_received = 0;
        uint32_t nack_count = 0;
        bool nack_count_available = false;
        double jitter_buffer_delay_seconds = 0.0;
        double jitter_buffer_target_delay_seconds = 0.0;
        uint64_t jitter_buffer_emitted_count = 0;
        std::optional<double> estimated_playout_timestamp_ms;
        bool jitter_buffer_delay_available = false;
        bool jitter_buffer_target_delay_available = false;
        bool jitter_buffer_emitted_count_available = false;
        std::variant<InboundAudio, InboundVideo> media;

        [[nodiscard]] bool is_video() const noexcept;
        [[nodiscard]] const InboundAudio* audio() const noexcept;
        [[nodiscard]] const InboundVideo* video() const noexcept;
    };

    struct SentRtpStream : RtpStream {
        uint64_t packets_sent = 0;
        uint64_t bytes_sent = 0;
    };

    struct OutboundAudio {
        double source_total_audio_energy = 0.0;
        double source_total_samples_duration_seconds = 0.0;
        bool source_available = false;
    };

    struct OutboundVideo {
        uint32_t frames_encoded = 0;
        uint32_t key_frames_encoded = 0;
        uint32_t frames_sent = 0;
        double total_encode_time_seconds = 0.0;
        uint32_t frame_width = 0;
        uint32_t frame_height = 0;
        double frames_per_second = 0.0;
        double source_frames_per_second = 0.0;
        uint32_t source_width = 0;
        uint32_t source_height = 0;
        QualityLimitation quality_limitation_reason = QualityLimitation::None;
        double quality_limitation_bandwidth_seconds = 0.0;
        double quality_limitation_cpu_seconds = 0.0;
        uint32_t pli_count = 0;
        std::string encoder_implementation;
        bool power_efficient_encoder = false;
        bool power_efficient_encoder_available = false;
        bool frames_encoded_available = false;
        bool key_frames_encoded_available = false;
        bool frames_sent_available = false;
        bool total_encode_time_available = false;
        bool frame_width_available = false;
        bool frame_height_available = false;
        bool frames_per_second_available = false;
        bool source_frames_per_second_available = false;
        bool source_width_available = false;
        bool source_height_available = false;
        bool quality_limitation_reason_available = false;
        bool quality_limitation_bandwidth_available = false;
        bool quality_limitation_cpu_available = false;
        bool pli_count_available = false;
    };

    struct OutboundRtpStream : SentRtpStream {
        std::string rid;
        std::optional<int> min_bitrate_bps;
        std::optional<int> max_bitrate_bps;
        uint64_t retransmitted_packets_sent = 0;
        uint32_t nack_count = 0;
        double total_packet_send_delay_seconds = 0.0;
        std::optional<double> target_bitrate_bps;
        std::optional<int32_t> remote_packets_lost;
        std::optional<double> remote_fraction_lost;
        std::optional<std::chrono::microseconds> remote_report_time;
        bool bytes_sent_available = false;
        bool retransmitted_packets_sent_available = false;
        bool nack_count_available = false;
        std::variant<OutboundAudio, OutboundVideo> media;

        [[nodiscard]] bool is_video() const noexcept;
        [[nodiscard]] const OutboundAudio* audio() const noexcept;
        [[nodiscard]] const OutboundVideo* video() const noexcept;
    };

    struct OutgoingStatsInterval {
        bool measured = false;
        bool counter_reset = false;
        std::optional<uint64_t> frames_encoded;
        std::optional<uint64_t> frames_sent;
        std::optional<uint64_t> key_frames_encoded;
        std::optional<uint64_t> retransmitted_packets;
        std::optional<uint64_t> nacks;
        std::optional<uint64_t> plis;
        std::optional<double> actual_kbps;
        std::optional<double> encoded_fps;
        std::optional<double> sent_fps;
        std::optional<double> encode_ms;
        std::optional<double> cpu_limited_ms;
        std::optional<double> bandwidth_limited_ms;
        std::optional<double> source_ms;
        std::optional<double> source_level_dbfs;
    };

    [[nodiscard]] OutgoingStatsInterval
    outgoing_stats_interval(const OutboundRtpStream& current, const OutboundRtpStream* previous, double seconds);

    struct IncomingAudioStatsInterval {
        std::optional<uint64_t> concealed_samples;
        std::optional<uint64_t> concealment_events;
        std::optional<double> jitter_buffer_ms;
        std::optional<double> jitter_target_ms;
    };

    [[nodiscard]] IncomingAudioStatsInterval incoming_audio_stats_interval(const InboundRtpStream& current,
                                                                           const InboundRtpStream* previous);

    struct CandidatePair {
        std::optional<double> current_round_trip_time_seconds;
        std::optional<double> available_outgoing_bitrate_bps;
    };

    struct AudioSource {
        double total_audio_energy = 0.0;
        double total_samples_duration_seconds = 0.0;
    };

    struct SessionStats {
        CandidatePair candidate_pair;
        std::vector<OutboundRtpStream> outbound;
        std::vector<InboundRtpStream> inbound;
        AudioSource audio_source;

        [[nodiscard]] const InboundRtpStream* find_inbound(std::string_view mid) const noexcept;

        template<typename Media>
        [[nodiscard]] const OutboundRtpStream* find_outbound() const noexcept {
            for (const auto& stream : outbound) {
                if (std::holds_alternative<Media>(stream.media)) {
                    return &stream;
                }
            }
            return nullptr;
        }

        template<typename... Media>
        [[nodiscard]] SentRtpStream sent() const noexcept {
            SentRtpStream total;
            for (const auto& stream : outbound) {
                if (sizeof...(Media) == 0 || (std::holds_alternative<Media>(stream.media) || ...)) {
                    total.packets_sent += stream.packets_sent;
                    total.bytes_sent += stream.bytes_sent;
                }
            }
            return total;
        }
    };

    struct VoiceCallStats {
        bool connected = false;
        bool measured = false;
        std::optional<int> rtt_ms;
        uint64_t packets_sent = 0;
        uint64_t bytes_sent = 0;
        uint64_t packets_received = 0;
        uint64_t bytes_received = 0;
        int64_t packets_lost = 0;
        uint64_t concealed_samples = 0;
        size_t remote_tracks = 0;
        std::string screen_encoder;
        bool screen_encoder_hardware = false;
        std::string voice_server_region;
        std::string connection_server_name;
        std::string connection_region;
        int connection_server_index = 0;
        std::optional<double> audio_interval_ms;
        std::optional<double> audio_kbps;
        std::optional<double> audio_jitter_ms;
        std::optional<double> audio_packets_ps;
        std::optional<double> audio_lost_ps;
        std::optional<double> concealed_ps;
    };

    template<typename Value>
    [[nodiscard]] std::optional<Value> monotonic_counter_delta(Value current, Value previous, bool available = true) {
        if (!available || !std::isfinite(static_cast<double>(current)) ||
            !std::isfinite(static_cast<double>(previous)) || previous < Value{} || current < previous) {
            return std::nullopt;
        }
        return current - previous;
    }

    [[nodiscard]] VoiceCallStats summarize_voice_stats(bool connected, const std::optional<SessionStats>& stats);

    void summarize_screen_encoder(VoiceCallStats& result,
                                  const SessionStats& publisher,
                                  const std::set<std::string>& screen_mids);

    struct ScreenStreamStats {
        struct Delays {
            std::optional<double> actual_ms;
            std::optional<double> target_ms;

            bool operator==(const Delays&) const = default;
        };
        struct Video {
            double packets_per_second = 0.0;
            double packets_lost_per_second = 0.0;
            std::optional<double> frames_decoded_per_second;
            std::optional<double> frames_received_per_second;
            std::optional<double> buffer_output_fps;
            std::optional<double> nacks_per_second;
            std::optional<double> plis_per_second;
            double frames_dropped_per_second = 0.0;
            double key_frames_per_second = 0.0;
            std::string decoder;
            bool decoder_hardware = false;
            Delays delays;

            std::string codec;
            std::string encoder;
            bool encoder_hardware = false;
            uint32_t width = 0;
            uint32_t height = 0;
            uint32_t decoded_width = 0;
            uint32_t decoded_height = 0;
            double fps = 0.0;
            double frames_encoded_per_second = 0.0;
            double frames_sent_per_second = 0.0;
            double encode_ms = 0.0;
            std::optional<double> decode_ms;
            double target_kbps = 0.0;
            bool transmitting = false;
            uint32_t source_width = 0;
            uint32_t source_height = 0;
            double source_fps = 0.0;
            std::string layer;
            QualityLimitation limitation = QualityLimitation::None;

            bool operator==(const Video&) const = default;
        };
        struct Audio {
            double packets_per_second = 0.0;
            double packets_lost_per_second = 0.0;
            double concealed_samples_per_second = 0.0;
            Delays delays;

            bool operator==(const Audio&) const = default;
        };
        struct Sample {
            Delays video;
            Delays audio;

            bool operator==(const Sample&) const = default;
        };

        // Rates and event deltas refer to the same pair of WebRTC reports.
        struct Interval {
            double seconds = 0.0;
            std::optional<double> video_kbps;
            std::optional<double> audio_kbps;
            std::optional<double> video_jitter_ms;
            std::optional<double> audio_jitter_ms;
            std::optional<double> concealed_per_second;
            std::optional<uint64_t> nacks;
            std::optional<uint64_t> plis;
            std::optional<uint64_t> keyframes;
            std::optional<uint64_t> freezes;
            std::optional<double> freeze_ms;

            bool operator==(const Interval&) const = default;
        };

        static constexpr size_t kHistory = kScreenStatsHistory;

        bool outgoing = false;
        int measured_kbps = 0;
        Video video;
        Audio audio;
        std::vector<Sample> history;
        Interval interval;

        bool operator==(const ScreenStreamStats&) const = default;
    };

} // namespace driscord::media
