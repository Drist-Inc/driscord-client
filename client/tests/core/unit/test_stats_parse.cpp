#include "media/stats_parse.hpp"

#include "api/stats/rtcstats_objects.h"
#include "api/units/timestamp.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <utility>

namespace {

    using driscord::media::QualityLimitation;
    using driscord::media::SessionStats;
    using driscord::media::detail::parse_session_stats;

    const webrtc::Timestamp kNow = webrtc::Timestamp::Millis(1'000);

    class ReportBuilder {
    public:
        template<typename Stats>
        Stats& add(std::string id) {
            auto stats = std::make_unique<Stats>(std::move(id), kNow);
            auto& added = *stats;
            report_->AddStats(std::move(stats));
            return added;
        }

        webrtc::RTCInboundRtpStreamStats& inbound(std::string id, std::string kind, std::string mid) {
            auto& stats = add<webrtc::RTCInboundRtpStreamStats>(std::move(id));
            stats.kind = std::move(kind);
            stats.mid = std::move(mid);
            return stats;
        }

        webrtc::RTCOutboundRtpStreamStats& outbound(std::string id, std::string kind, std::string mid) {
            auto& stats = add<webrtc::RTCOutboundRtpStreamStats>(std::move(id));
            stats.kind = std::move(kind);
            stats.mid = std::move(mid);
            return stats;
        }

        [[nodiscard]] SessionStats parse() const { return parse_session_stats(*report_); }

    private:
        webrtc::scoped_refptr<webrtc::RTCStatsReport> report_ = webrtc::RTCStatsReport::Create(kNow);
    };

    TEST(StatsParse, AnEmptyReportHasNoStreamsAndNoTransport) {
        const auto stats = ReportBuilder{}.parse();
        EXPECT_TRUE(stats.inbound.empty());
        EXPECT_TRUE(stats.outbound.empty());
        EXPECT_FALSE(stats.candidate_pair.current_round_trip_time_seconds.has_value());
        EXPECT_FALSE(stats.candidate_pair.available_outgoing_bitrate_bps.has_value());
    }

    TEST(StatsParse, InboundStreamsGoByKind) {
        ReportBuilder report;
        auto& codec = report.add<webrtc::RTCCodecStats>("codec-av1");
        codec.mime_type = "video/AV1";

        auto& video = report.inbound("in-video", "video", "2");
        video.codec_id = "codec-av1";
        video.packets_received = 300;
        video.bytes_received = 300'000;
        video.packets_lost = -2;
        video.jitter = 0.004;
        video.nack_count = 7;
        video.retransmitted_packets_received = 5;
        video.jitter_buffer_delay = 6.0;
        video.jitter_buffer_emitted_count = 200;
        video.frames_received = 220;
        video.frames_decoded = 200;
        video.key_frames_decoded = 2;
        video.frames_dropped = 3;
        video.total_decode_time = 0.625;
        video.freeze_count = 1;
        video.total_freezes_duration = 0.25;
        video.total_inter_frame_delay = 3.5;
        video.total_squared_inter_frame_delay = 0.0625;
        video.pli_count = 4;
        video.estimated_playout_timestamp = 12'345.0;
        video.concealed_samples = 99;
        video.decoder_implementation = "libdav1d";
        video.power_efficient_decoder = false;

        auto& audio = report.inbound("in-audio", "audio", "1");
        audio.packets_received = 500;
        audio.concealed_samples = 960;
        audio.total_samples_received = 48'000;
        audio.total_audio_energy = 0.5;
        audio.frames_decoded = 99;

        report.inbound("in-data", "data", "0");

        const auto stats = report.parse();
        ASSERT_EQ(stats.inbound.size(), 2U);
        EXPECT_EQ(stats.inbound[0].mid, "1");
        EXPECT_EQ(stats.inbound[1].mid, "2");

        const auto& parsed_audio = stats.inbound[0];
        ASSERT_NE(parsed_audio.audio(), nullptr);
        EXPECT_FALSE(parsed_audio.is_video());
        EXPECT_EQ(parsed_audio.id, "in-audio");
        EXPECT_EQ(parsed_audio.packets_received, 500U);
        EXPECT_EQ(parsed_audio.audio()->concealed_samples, 960U);
        EXPECT_EQ(parsed_audio.audio()->total_samples_received, 48'000U);
        EXPECT_DOUBLE_EQ(parsed_audio.audio()->total_audio_energy, 0.5);
        EXPECT_FALSE(parsed_audio.estimated_playout_timestamp_ms.has_value());
        EXPECT_TRUE(parsed_audio.codec.empty());

        const auto& parsed_video = stats.inbound[1];
        ASSERT_NE(parsed_video.video(), nullptr);
        EXPECT_TRUE(parsed_video.is_video());
        EXPECT_EQ(parsed_video.id, "in-video");
        EXPECT_EQ(parsed_video.codec, "video/AV1");
        EXPECT_EQ(parsed_video.packets_received, 300U);
        EXPECT_EQ(parsed_video.bytes_received, 300'000U);
        EXPECT_EQ(parsed_video.packets_lost, -2);
        EXPECT_TRUE(parsed_video.packets_received_available);
        EXPECT_TRUE(parsed_video.packets_lost_available);
        EXPECT_DOUBLE_EQ(parsed_video.jitter_seconds, 0.004);
        EXPECT_EQ(parsed_video.nack_count, 7U);
        EXPECT_TRUE(parsed_video.nack_count_available);
        EXPECT_EQ(parsed_video.retransmitted_packets_received, 5U);
        EXPECT_DOUBLE_EQ(parsed_video.jitter_buffer_delay_seconds, 6.0);
        EXPECT_EQ(parsed_video.jitter_buffer_emitted_count, 200U);
        EXPECT_EQ(parsed_video.estimated_playout_timestamp_ms, 12'345.0);
        EXPECT_EQ(parsed_video.video()->decoder_implementation, "libdav1d");
        EXPECT_FALSE(parsed_video.video()->power_efficient_decoder);
        ASSERT_TRUE(parsed_video.video()->frames_received.has_value());
        EXPECT_EQ(*parsed_video.video()->frames_received, 220U);
        EXPECT_EQ(parsed_video.video()->frames_decoded, 200U);
        EXPECT_TRUE(parsed_video.video()->frames_decoded_available);
        EXPECT_EQ(parsed_video.video()->key_frames_decoded, 2U);
        EXPECT_EQ(parsed_video.video()->frames_dropped, 3U);
        ASSERT_TRUE(parsed_video.video()->total_decode_time_seconds.has_value());
        EXPECT_DOUBLE_EQ(*parsed_video.video()->total_decode_time_seconds, 0.625);
        EXPECT_EQ(parsed_video.video()->freeze_count, 1U);
        EXPECT_DOUBLE_EQ(parsed_video.video()->total_freezes_duration_seconds, 0.25);
        EXPECT_TRUE(parsed_video.video()->freeze_stats_available);
        EXPECT_DOUBLE_EQ(parsed_video.video()->total_inter_frame_delay_seconds, 3.5);
        EXPECT_DOUBLE_EQ(parsed_video.video()->total_squared_inter_frame_delay_seconds, 0.0625);
        EXPECT_TRUE(parsed_video.video()->inter_frame_delay_available);
        EXPECT_EQ(parsed_video.video()->pli_count, 4U);
        EXPECT_TRUE(parsed_video.video()->pli_count_available);
    }

    TEST(StatsParse, MissingVideoCountersDifferFromKnownZero) {
        ReportBuilder report;
        report.inbound("in-missing", "video", "0");
        auto& video = report.inbound("in-zero", "video", "1");
        video.packets_received = 0;
        video.packets_lost = 0;
        video.bytes_received = 0;
        video.jitter = 0.0;
        video.key_frames_decoded = 0;
        video.frames_received = 0;
        video.frames_decoded = 0;
        video.nack_count = 0;
        video.pli_count = 0;
        video.total_decode_time = 0.0;
        video.freeze_count = 0;
        video.total_freezes_duration = 0.0;
        video.total_inter_frame_delay = 0.0;
        video.total_squared_inter_frame_delay = 0.0;
        const auto stats = report.parse();
        ASSERT_EQ(stats.inbound.size(), 2U);

        const auto* missing = stats.find_inbound("0");
        ASSERT_NE(missing, nullptr);
        ASSERT_NE(missing->video(), nullptr);
        EXPECT_FALSE(missing->packets_received_available);
        EXPECT_FALSE(missing->bytes_received_available);
        EXPECT_FALSE(missing->jitter_available);
        EXPECT_FALSE(missing->video()->key_frames_decoded_available);
        EXPECT_FALSE(missing->packets_lost_available);
        EXPECT_FALSE(missing->video()->frames_received.has_value());
        EXPECT_EQ(missing->video()->frames_decoded, 0U);
        EXPECT_FALSE(missing->video()->frames_decoded_available);
        EXPECT_EQ(missing->nack_count, 0U);
        EXPECT_FALSE(missing->nack_count_available);
        EXPECT_EQ(missing->video()->pli_count, 0U);
        EXPECT_FALSE(missing->video()->pli_count_available);
        EXPECT_FALSE(missing->video()->total_decode_time_seconds.has_value());
        EXPECT_FALSE(missing->video()->freeze_stats_available);
        EXPECT_FALSE(missing->video()->inter_frame_delay_available);

        const auto* zero = stats.find_inbound("1");
        ASSERT_NE(zero, nullptr);
        ASSERT_NE(zero->video(), nullptr);
        EXPECT_TRUE(zero->packets_received_available);
        EXPECT_TRUE(zero->bytes_received_available);
        EXPECT_TRUE(zero->jitter_available);
        EXPECT_TRUE(zero->video()->key_frames_decoded_available);
        EXPECT_TRUE(zero->packets_lost_available);
        ASSERT_TRUE(zero->video()->frames_received.has_value());
        EXPECT_EQ(*zero->video()->frames_received, 0U);
        EXPECT_EQ(zero->video()->frames_decoded, 0U);
        EXPECT_TRUE(zero->video()->frames_decoded_available);
        EXPECT_EQ(zero->nack_count, 0U);
        EXPECT_TRUE(zero->nack_count_available);
        EXPECT_EQ(zero->video()->pli_count, 0U);
        EXPECT_TRUE(zero->video()->pli_count_available);
        ASSERT_TRUE(zero->video()->total_decode_time_seconds.has_value());
        EXPECT_DOUBLE_EQ(*zero->video()->total_decode_time_seconds, 0.0);
        EXPECT_TRUE(zero->video()->freeze_stats_available);
        EXPECT_EQ(zero->video()->freeze_count, 0U);
        EXPECT_DOUBLE_EQ(zero->video()->total_freezes_duration_seconds, 0.0);
        EXPECT_TRUE(zero->video()->inter_frame_delay_available);
        EXPECT_DOUBLE_EQ(zero->video()->total_inter_frame_delay_seconds, 0.0);
        EXPECT_DOUBLE_EQ(zero->video()->total_squared_inter_frame_delay_seconds, 0.0);
    }

    TEST(StatsParse, IncompleteVideoCadencePairsRemainUnavailable) {
        ReportBuilder report;
        auto& first = report.inbound("first", "video", "0");
        first.freeze_count = 1;
        first.total_inter_frame_delay = 1.0;
        auto& second = report.inbound("second", "video", "1");
        second.total_freezes_duration = 0.25;
        second.total_squared_inter_frame_delay = 0.0625;

        const auto stats = report.parse();
        ASSERT_EQ(stats.inbound.size(), 2U);
        for (const auto& stream : stats.inbound) {
            ASSERT_NE(stream.video(), nullptr);
            EXPECT_FALSE(stream.video()->freeze_stats_available);
            EXPECT_FALSE(stream.video()->inter_frame_delay_available);
        }
    }

    TEST(StatsParse, MissingDecodeTimeIsUnknown) {
        ReportBuilder report;
        report.inbound("in-video", "video", "0").frames_decoded = 100;
        const auto stats = report.parse();
        ASSERT_EQ(stats.inbound.size(), 1U);
        ASSERT_NE(stats.inbound[0].video(), nullptr);
        EXPECT_FALSE(stats.inbound[0].video()->total_decode_time_seconds.has_value());
    }

    TEST(StatsParse, OutboundStreamsGoByKind) {
        ReportBuilder report;
        auto& codec = report.add<webrtc::RTCCodecStats>("codec-vp9");
        codec.mime_type = "video/VP9";
        auto& source = report.add<webrtc::RTCVideoSourceStats>("source-video");
        source.frames_per_second = 60.0;
        source.width = 3840;
        source.height = 2160;

        auto& video = report.outbound("out-video", "video", "0");
        video.codec_id = "codec-vp9";
        video.media_source_id = "source-video";
        video.rid = "f";
        video.packets_sent = 1'000;
        video.bytes_sent = 900'000;
        video.retransmitted_packets_sent = 12;
        video.nack_count = 3;
        video.total_packet_send_delay = 1.5;
        video.target_bitrate = 2'500'000.0;
        video.frames_encoded = 300;
        video.key_frames_encoded = 2;
        video.frames_sent = 299;
        video.total_encode_time = 4.5;
        video.frame_width = 1280;
        video.frame_height = 720;
        video.frames_per_second = 30.0;
        video.pli_count = 1;
        video.encoder_implementation = "NVENC";
        video.power_efficient_encoder = true;
        video.quality_limitation_reason = "bandwidth";
        video.quality_limitation_durations =
            std::map<std::string, double>{{"none", 1.0}, {"cpu", 0.25}, {"bandwidth", 2.0}};

        auto& audio = report.outbound("out-audio", "audio", "1");
        audio.packets_sent = 500;
        audio.bytes_sent = 40'000;
        audio.remote_id = "remote-audio";
        auto& remote = report.add<webrtc::RTCRemoteInboundRtpStreamStats>("remote-audio");
        remote.fraction_lost = 0.125;

        const auto stats = report.parse();
        ASSERT_EQ(stats.outbound.size(), 2U);
        ASSERT_NE(stats.find_outbound<driscord::media::OutboundVideo>(), nullptr);
        EXPECT_EQ(stats.find_outbound<driscord::media::OutboundVideo>()->video()->encoder_implementation, "NVENC");
        EXPECT_TRUE(stats.find_outbound<driscord::media::OutboundVideo>()->video()->power_efficient_encoder);
        const auto* sender = stats.find_outbound<driscord::media::OutboundVideo>();
        ASSERT_NE(sender, nullptr);
        ASSERT_NE(sender->video(), nullptr);
        EXPECT_EQ(sender->mid, "0");
        EXPECT_EQ(sender->id, "out-video");
        EXPECT_EQ(sender->codec, "video/VP9");
        EXPECT_EQ(sender->rid, "f");
        EXPECT_EQ(sender->packets_sent, 1'000U);
        EXPECT_EQ(sender->retransmitted_packets_sent, 12U);
        EXPECT_EQ(sender->nack_count, 3U);
        EXPECT_DOUBLE_EQ(sender->total_packet_send_delay_seconds, 1.5);
        EXPECT_EQ(sender->target_bitrate_bps, 2'500'000.0);
        EXPECT_EQ(sender->video()->frames_encoded, 300U);
        EXPECT_EQ(sender->video()->key_frames_encoded, 2U);
        EXPECT_EQ(sender->video()->frames_sent, 299U);
        EXPECT_DOUBLE_EQ(sender->video()->total_encode_time_seconds, 4.5);
        EXPECT_EQ(sender->video()->frame_width, 1280U);
        EXPECT_EQ(sender->video()->frame_height, 720U);
        EXPECT_DOUBLE_EQ(sender->video()->source_frames_per_second, 60.0);
        EXPECT_EQ(sender->video()->source_width, 3840U);
        EXPECT_EQ(sender->video()->source_height, 2160U);
        EXPECT_EQ(sender->video()->pli_count, 1U);
        EXPECT_EQ(sender->video()->quality_limitation_reason, QualityLimitation::Bandwidth);
        EXPECT_DOUBLE_EQ(sender->video()->quality_limitation_bandwidth_seconds, 2.0);
        EXPECT_DOUBLE_EQ(sender->video()->quality_limitation_cpu_seconds, 0.25);

        const auto* microphone = stats.find_outbound<driscord::media::OutboundAudio>();
        ASSERT_NE(microphone, nullptr);
        EXPECT_FALSE(microphone->is_video());
        EXPECT_EQ(microphone->id, "out-audio");
        EXPECT_EQ(microphone->remote_report_time, std::chrono::seconds(1));
        EXPECT_EQ(microphone->remote_fraction_lost, 0.125);
        EXPECT_FALSE(sender->remote_report_time);
        EXPECT_FALSE(microphone->target_bitrate_bps.has_value());

        EXPECT_EQ(stats.sent().packets_sent, 1'500U);
        EXPECT_EQ(stats.sent<driscord::media::OutboundAudio>().bytes_sent, 40'000U);
        EXPECT_EQ(stats.sent<driscord::media::OutboundVideo>().bytes_sent, 900'000U);
    }

    TEST(StatsParse, MissingOutboundCountersAndSnapshotsDifferFromKnownZero) {
        ReportBuilder report;
        report.outbound("missing", "video", "0");
        auto& source = report.add<webrtc::RTCVideoSourceStats>("zero-source");
        source.frames_per_second = 0.0;
        source.width = 0;
        source.height = 0;
        auto& zero = report.outbound("zero", "video", "1");
        zero.media_source_id = "zero-source";
        zero.bytes_sent = 0;
        zero.retransmitted_packets_sent = 0;
        zero.nack_count = 0;
        zero.frames_encoded = 0;
        zero.frames_sent = 0;
        zero.key_frames_encoded = 0;
        zero.total_encode_time = 0.0;
        zero.frame_width = 0;
        zero.frame_height = 0;
        zero.frames_per_second = 0.0;
        zero.quality_limitation_reason = "none";
        zero.quality_limitation_durations = std::map<std::string, double>{{"cpu", 0.0}};
        zero.pli_count = 0;
        const auto stats = report.parse();
        ASSERT_EQ(stats.outbound.size(), 2U);
        const auto& absent = stats.outbound[0];
        const auto& known = stats.outbound[1];
        EXPECT_FALSE(absent.bytes_sent_available);
        EXPECT_FALSE(absent.retransmitted_packets_sent_available);
        EXPECT_FALSE(absent.nack_count_available);
        ASSERT_NE(absent.video(), nullptr);
        EXPECT_FALSE(absent.video()->frames_encoded_available);
        EXPECT_FALSE(absent.video()->frames_sent_available);
        EXPECT_FALSE(absent.video()->key_frames_encoded_available);
        EXPECT_FALSE(absent.video()->total_encode_time_available);
        EXPECT_FALSE(absent.video()->frame_width_available);
        EXPECT_FALSE(absent.video()->frame_height_available);
        EXPECT_FALSE(absent.video()->frames_per_second_available);
        EXPECT_FALSE(absent.video()->source_frames_per_second_available);
        EXPECT_FALSE(absent.video()->source_width_available);
        EXPECT_FALSE(absent.video()->source_height_available);
        EXPECT_FALSE(absent.video()->quality_limitation_reason_available);
        EXPECT_FALSE(absent.video()->quality_limitation_cpu_available);
        EXPECT_FALSE(absent.video()->quality_limitation_bandwidth_available);
        EXPECT_FALSE(absent.video()->pli_count_available);
        EXPECT_TRUE(known.bytes_sent_available);
        EXPECT_TRUE(known.retransmitted_packets_sent_available);
        EXPECT_TRUE(known.nack_count_available);
        ASSERT_NE(known.video(), nullptr);
        EXPECT_TRUE(known.video()->frames_encoded_available);
        EXPECT_TRUE(known.video()->frames_sent_available);
        EXPECT_TRUE(known.video()->key_frames_encoded_available);
        EXPECT_TRUE(known.video()->total_encode_time_available);
        EXPECT_TRUE(known.video()->frame_width_available);
        EXPECT_TRUE(known.video()->frame_height_available);
        EXPECT_TRUE(known.video()->frames_per_second_available);
        EXPECT_TRUE(known.video()->source_frames_per_second_available);
        EXPECT_TRUE(known.video()->source_width_available);
        EXPECT_TRUE(known.video()->source_height_available);
        EXPECT_TRUE(known.video()->quality_limitation_reason_available);
        EXPECT_TRUE(known.video()->quality_limitation_cpu_available);
        EXPECT_FALSE(known.video()->quality_limitation_bandwidth_available);
        EXPECT_TRUE(known.video()->pli_count_available);
    }

    TEST(StatsParse, MissingAudioConcealmentAndJitterRemainUnavailable) {
        ReportBuilder report;
        report.inbound("missing", "audio", "0");
        auto& zero = report.inbound("zero", "audio", "1");
        zero.concealed_samples = 0;
        zero.concealment_events = 0;
        zero.jitter_buffer_delay = 0.0;
        zero.jitter_buffer_target_delay = 0.0;
        zero.jitter_buffer_emitted_count = 0;
        const auto stats = report.parse();
        ASSERT_EQ(stats.inbound.size(), 2U);
        ASSERT_NE(stats.inbound[0].audio(), nullptr);
        EXPECT_FALSE(stats.inbound[0].audio()->concealed_samples_available);
        EXPECT_FALSE(stats.inbound[0].audio()->concealment_events_available);
        EXPECT_FALSE(stats.inbound[0].jitter_buffer_delay_available);
        EXPECT_FALSE(stats.inbound[0].jitter_buffer_target_delay_available);
        EXPECT_FALSE(stats.inbound[0].jitter_buffer_emitted_count_available);
        ASSERT_NE(stats.inbound[1].audio(), nullptr);
        EXPECT_TRUE(stats.inbound[1].audio()->concealed_samples_available);
        EXPECT_TRUE(stats.inbound[1].audio()->concealment_events_available);
        EXPECT_TRUE(stats.inbound[1].jitter_buffer_delay_available);
        EXPECT_TRUE(stats.inbound[1].jitter_buffer_target_delay_available);
        EXPECT_TRUE(stats.inbound[1].jitter_buffer_emitted_count_available);
    }

    TEST(StatsParse, OutboundAudioCarriesItsOwnMediaSource) {
        ReportBuilder report;
        report.outbound("out-microphone", "audio", "1").media_source_id = "source-microphone";
        report.outbound("out-system", "audio", "2");
        auto& microphone = report.add<webrtc::RTCAudioSourceStats>("source-microphone");
        microphone.total_audio_energy = 0.5;
        microphone.total_samples_duration = 12.0;
        auto& system = report.add<webrtc::RTCAudioSourceStats>("source-system");
        system.total_audio_energy = 2.0;
        system.total_samples_duration = 30.0;

        const auto stats = report.parse();
        ASSERT_EQ(stats.outbound.size(), 2U);
        const auto* linked = stats.outbound[0].audio();
        ASSERT_NE(linked, nullptr);
        EXPECT_TRUE(linked->source_available);
        EXPECT_DOUBLE_EQ(linked->source_total_audio_energy, 0.5);
        EXPECT_DOUBLE_EQ(linked->source_total_samples_duration_seconds, 12.0);
        const auto* unlinked = stats.outbound[1].audio();
        ASSERT_NE(unlinked, nullptr);
        EXPECT_FALSE(unlinked->source_available);
    }

    TEST(StatsParse, AnUnknownLimitationIsOther) {
        ReportBuilder report;
        report.outbound("out-video", "video", "0").quality_limitation_reason = "thermal";
        const auto stats = report.parse();
        ASSERT_EQ(stats.outbound.size(), 1U);
        ASSERT_NE(stats.outbound[0].video(), nullptr);
        EXPECT_EQ(stats.outbound[0].video()->quality_limitation_reason, QualityLimitation::Other);
    }

    TEST(StatsParse, TheNominatedPairIsTheTransport) {
        ReportBuilder report;
        auto& spare = report.add<webrtc::RTCIceCandidatePairStats>("pair-spare");
        spare.nominated = false;
        spare.current_round_trip_time = 0.5;
        auto& nominated = report.add<webrtc::RTCIceCandidatePairStats>("pair-nominated");
        nominated.nominated = true;
        nominated.current_round_trip_time = 0.042;
        nominated.available_outgoing_bitrate = 3'000'000.0;
        auto& source = report.add<webrtc::RTCAudioSourceStats>("source-microphone");
        source.total_audio_energy = 0.25;
        source.total_samples_duration = 10.0;

        const auto stats = report.parse();
        EXPECT_EQ(stats.candidate_pair.current_round_trip_time_seconds, 0.042);
        EXPECT_EQ(stats.candidate_pair.available_outgoing_bitrate_bps, 3'000'000.0);
        EXPECT_DOUBLE_EQ(stats.audio_source.total_audio_energy, 0.25);
        EXPECT_DOUBLE_EQ(stats.audio_source.total_samples_duration_seconds, 10.0);
    }

} // namespace
