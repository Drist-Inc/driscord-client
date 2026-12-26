#include "media/stats.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <optional>

namespace {

    using driscord::media::InboundAudio;
    using driscord::media::InboundRtpStream;
    using driscord::media::InboundVideo;
    using driscord::media::OutboundAudio;
    using driscord::media::OutboundRtpStream;
    using driscord::media::OutboundVideo;
    using driscord::media::SessionStats;
    using driscord::media::summarize_screen_encoder;
    using driscord::media::summarize_voice_stats;
    using driscord::media::VoiceCallStats;

    InboundRtpStream inbound(uint64_t packets, uint64_t bytes, int64_t lost, uint64_t concealed) {
        InboundRtpStream stream;
        stream.packets_received = packets;
        stream.bytes_received = bytes;
        stream.packets_lost = lost;
        stream.media = InboundAudio{.concealed_samples = concealed};
        return stream;
    }

    OutboundRtpStream microphone(uint64_t packets, uint64_t bytes) {
        OutboundRtpStream stream;
        stream.packets_sent = packets;
        stream.bytes_sent = bytes;
        stream.media = OutboundAudio{};
        return stream;
    }

    TEST(VoiceCallStats, NothingMeasuredYet) {
        const auto stats = summarize_voice_stats(true, std::nullopt);
        EXPECT_TRUE(stats.connected);
        EXPECT_FALSE(stats.measured);
        EXPECT_FALSE(stats.rtt_ms.has_value());
        EXPECT_EQ(stats.packets_sent, 0U);
        EXPECT_EQ(stats.remote_tracks, 0U);
    }

    TEST(VoiceCallStats, SumsWhatArrivesFromEveryone) {
        SessionStats session;
        session.outbound = {microphone(50, 4'000)};
        session.candidate_pair.current_round_trip_time_seconds = 0.042;
        session.inbound = {inbound(100, 8'000, 3, 480), inbound(20, 1'000, -1, 0)};
        const auto stats = summarize_voice_stats(true, session);
        EXPECT_TRUE(stats.measured);
        EXPECT_EQ(stats.rtt_ms, 42);
        EXPECT_EQ(stats.packets_sent, 50U);
        EXPECT_EQ(stats.bytes_sent, 4'000U);
        EXPECT_EQ(stats.packets_received, 120U);
        EXPECT_EQ(stats.bytes_received, 9'000U);
        EXPECT_EQ(stats.packets_lost, 2);
        EXPECT_EQ(stats.concealed_samples, 480U);
        EXPECT_EQ(stats.remote_tracks, 2U);
    }

    TEST(VoiceCallStats, VideoIsNoVoice) {
        SessionStats session;
        OutboundRtpStream camera;
        camera.packets_sent = 900;
        camera.bytes_sent = 900'000;
        camera.media = OutboundVideo{};
        session.outbound = {microphone(50, 4'000), camera};
        InboundRtpStream video;
        video.packets_received = 1'000;
        video.media = InboundVideo{};
        session.inbound = {inbound(100, 8'000, 0, 0), video};
        const auto stats = summarize_voice_stats(true, session);
        EXPECT_EQ(stats.packets_sent, 50U);
        EXPECT_EQ(stats.bytes_sent, 4'000U);
        EXPECT_EQ(stats.packets_received, 100U);
        EXPECT_EQ(stats.remote_tracks, 1U);
    }

    TEST(VoiceCallStats, TheScreenEncoderIsWhatWebRtcReportsForTheScreenOnly) {
        const auto encoded = [](std::string mid, std::string implementation, bool hardware) {
            OutboundRtpStream stream;
            stream.mid = std::move(mid);
            stream.media =
                OutboundVideo{.encoder_implementation = std::move(implementation), .power_efficient_encoder = hardware};
            return stream;
        };
        SessionStats session;
        session.outbound = {encoded("1", "libvpx", false), encoded("2", "NVENC", true), encoded("2", "NVENC", true)};

        VoiceCallStats stats;
        summarize_screen_encoder(stats, session, {"2"});
        EXPECT_EQ(stats.screen_encoder, "NVENC");
        EXPECT_TRUE(stats.screen_encoder_hardware);

        session.outbound.push_back(encoded("2", "NVENC", false));
        VoiceCallStats mixed;
        summarize_screen_encoder(mixed, session, {"2"});
        EXPECT_FALSE(mixed.screen_encoder_hardware);

        VoiceCallStats idle;
        summarize_screen_encoder(idle, session, {});
        EXPECT_TRUE(idle.screen_encoder.empty());
        EXPECT_FALSE(idle.screen_encoder_hardware);
    }

    TEST(VoiceCallStats, AnUnmeasuredRoundTripStaysAbsent) {
        const auto stats = summarize_voice_stats(false, SessionStats{});
        EXPECT_FALSE(stats.connected);
        EXPECT_TRUE(stats.measured);
        EXPECT_FALSE(stats.rtt_ms.has_value());
    }

    OutboundRtpStream outgoing(uint32_t encoded, uint32_t sent, uint64_t bytes) {
        OutboundRtpStream stream;
        stream.id = "out-video";
        stream.mid = "1";
        stream.bytes_sent = bytes;
        stream.bytes_sent_available = true;
        stream.retransmitted_packets_sent_available = true;
        stream.nack_count_available = true;
        stream.media = OutboundVideo{
            .frames_encoded = encoded,
            .key_frames_encoded = 2,
            .frames_sent = sent,
            .total_encode_time_seconds = encoded * 0.002,
            .quality_limitation_bandwidth_seconds = encoded * 0.003,
            .quality_limitation_cpu_seconds = encoded * 0.001,
            .encoder_implementation = {},
            .frames_encoded_available = true,
            .key_frames_encoded_available = true,
            .frames_sent_available = true,
            .total_encode_time_available = true,
            .quality_limitation_bandwidth_available = true,
            .quality_limitation_cpu_available = true,
            .pli_count_available = true,
        };
        return stream;
    }

    TEST(OutgoingStats, ComputesIntervalDeltasAndEncodeAverage) {
        auto previous = outgoing(100, 90, 100'000);
        auto current = outgoing(400, 380, 1'100'000);
        current.retransmitted_packets_sent = 7;
        current.nack_count = 4;
        std::get<OutboundVideo>(current.media).pli_count = 2;
        std::get<OutboundVideo>(current.media).key_frames_encoded = 3;
        const auto measured = driscord::media::outgoing_stats_interval(current, &previous, 10.0);
        EXPECT_TRUE(measured.measured);
        EXPECT_FALSE(measured.counter_reset);
        EXPECT_EQ(measured.frames_encoded, 300U);
        EXPECT_EQ(measured.frames_sent, 290U);
        EXPECT_EQ(measured.key_frames_encoded, 1U);
        EXPECT_EQ(measured.retransmitted_packets, 7U);
        EXPECT_EQ(measured.nacks, 4U);
        EXPECT_EQ(measured.plis, 2U);
        ASSERT_TRUE(measured.encode_ms);
        EXPECT_NEAR(*measured.encode_ms, 2.0, 1e-9);
        EXPECT_EQ(measured.actual_kbps, 800.0);
        EXPECT_EQ(measured.encoded_fps, 30.0);
        EXPECT_EQ(measured.sent_fps, 29.0);
        ASSERT_TRUE(measured.cpu_limited_ms);
        ASSERT_TRUE(measured.bandwidth_limited_ms);
        EXPECT_NEAR(*measured.cpu_limited_ms, 300.0, 1e-9);
        EXPECT_NEAR(*measured.bandwidth_limited_ms, 900.0, 1e-9);
    }

    TEST(OutgoingStats, MissingDataAndAnIdleEncoderAreUnknownRatherThanZero) {
        OutboundRtpStream missing;
        missing.media = OutboundVideo{};
        const auto absent = driscord::media::outgoing_stats_interval(missing, &missing, 10.0);
        EXPECT_TRUE(absent.measured);
        EXPECT_FALSE(absent.frames_encoded);
        EXPECT_FALSE(absent.frames_sent);
        EXPECT_FALSE(absent.key_frames_encoded);
        EXPECT_FALSE(absent.actual_kbps);
        EXPECT_FALSE(absent.encode_ms);
        EXPECT_FALSE(absent.cpu_limited_ms);
        EXPECT_FALSE(absent.bandwidth_limited_ms);
        EXPECT_FALSE(absent.nacks);
        EXPECT_FALSE(absent.plis);
        EXPECT_FALSE(absent.retransmitted_packets);

        const auto known = outgoing(100, 90, 100'000);
        const auto idle = driscord::media::outgoing_stats_interval(known, &known, 10.0);
        EXPECT_EQ(idle.frames_encoded, 0U);
        EXPECT_EQ(idle.frames_sent, 0U);
        EXPECT_EQ(idle.actual_kbps, 0.0);
        EXPECT_FALSE(idle.encode_ms);
        EXPECT_FALSE(driscord::media::outgoing_stats_interval(known, &missing, 10.0).frames_encoded);
    }

    OutboundRtpStream microphone_source(double energy, double seconds) {
        auto stream = microphone(0, 0);
        stream.bytes_sent_available = true;
        stream.media = OutboundAudio{
            .source_total_audio_energy = energy,
            .source_total_samples_duration_seconds = seconds,
            .source_available = true,
        };
        return stream;
    }

    TEST(OutgoingStats, AudioReportsHowMuchPcmReachedTheSendStreamAndItsLevel) {
        const auto previous = microphone_source(1.0, 100.0);
        const auto speaking = microphone_source(1.1, 110.0);
        const auto measured = driscord::media::outgoing_stats_interval(speaking, &previous, 10.0);
        ASSERT_TRUE(measured.source_ms);
        EXPECT_NEAR(*measured.source_ms, 10'000.0, 1e-6);
        ASSERT_TRUE(measured.source_level_dbfs);
        EXPECT_NEAR(*measured.source_level_dbfs, -20.0, 1e-6);

        const auto starved = microphone_source(1.0, 100.02);
        const auto stalled = driscord::media::outgoing_stats_interval(starved, &previous, 10.0);
        ASSERT_TRUE(stalled.source_ms);
        EXPECT_NEAR(*stalled.source_ms, 20.0, 1e-6) << "a starved capture must show how little PCM arrived";
        EXPECT_EQ(stalled.source_level_dbfs, driscord::media::kSilentSourceDbfs);

        const auto none = driscord::media::outgoing_stats_interval(previous, &previous, 10.0);
        EXPECT_EQ(none.source_ms, 0.0);
        EXPECT_FALSE(none.source_level_dbfs);

        const auto unknown = driscord::media::outgoing_stats_interval(microphone(0, 0), &previous, 10.0);
        EXPECT_FALSE(unknown.source_ms);
        EXPECT_FALSE(unknown.source_level_dbfs);
    }

    TEST(OutgoingStats, AResetRestartsTheWholeWindowThenResumesAtTheNewBaseline) {
        const auto previous = outgoing(100, 90, 100'000);
        const auto reset = outgoing(5, 4, 110'000);
        const auto measured = driscord::media::outgoing_stats_interval(reset, &previous, 10.0);
        EXPECT_TRUE(measured.counter_reset);
        EXPECT_FALSE(measured.measured);
        EXPECT_FALSE(measured.frames_encoded);
        EXPECT_FALSE(measured.actual_kbps);
        const auto next = outgoing(15, 14, 120'000);
        EXPECT_EQ(driscord::media::outgoing_stats_interval(next, &reset, 10.0).frames_encoded, 10U);

        auto duration_reset = outgoing(200, 190, 200'000);
        std::get<OutboundVideo>(duration_reset.media).quality_limitation_cpu_seconds = 0;
        EXPECT_TRUE(driscord::media::outgoing_stats_interval(duration_reset, &previous, 10.0).counter_reset);
    }

    TEST(OutgoingStats, StreamChangesAndInvalidIntervalsNeedANewBaseline) {
        const auto previous = outgoing(100, 90, 100'000);
        auto current = outgoing(200, 190, 200'000);
        current.id = "replacement";
        EXPECT_FALSE(driscord::media::outgoing_stats_interval(current, &previous, 10.0).measured);
        current = previous;
        current.rid = "replacement";
        EXPECT_FALSE(driscord::media::outgoing_stats_interval(current, &previous, 10.0).measured);
        current = previous;
        current.codec = "video/H264";
        EXPECT_FALSE(driscord::media::outgoing_stats_interval(current, &previous, 10.0).measured);
        EXPECT_FALSE(driscord::media::outgoing_stats_interval(previous, nullptr, 10.0).measured);
        EXPECT_FALSE(driscord::media::outgoing_stats_interval(previous, &previous, 0.0).measured);
        EXPECT_FALSE(
            driscord::media::outgoing_stats_interval(previous, &previous, std::numeric_limits<double>::infinity())
                .measured);
    }

    TEST(IncomingAudioStats, ConcealmentAndJitterUseDeltasAndPreserveAbsence) {
        InboundRtpStream previous;
        previous.media = InboundAudio{
            .concealed_samples = 100,
            .concealment_events = 2,
            .concealed_samples_available = true,
            .concealment_events_available = true,
        };
        previous.jitter_buffer_emitted_count_available = true;
        previous.jitter_buffer_delay_available = true;
        previous.jitter_buffer_emitted_count = 100;
        previous.jitter_buffer_delay_seconds = 2.0;
        auto current = previous;
        std::get<InboundAudio>(current.media).concealed_samples = 580;
        std::get<InboundAudio>(current.media).concealment_events = 3;
        current.jitter_buffer_emitted_count = 200;
        current.jitter_buffer_delay_seconds = 5.0;
        const auto measured = driscord::media::incoming_audio_stats_interval(current, &previous);
        EXPECT_EQ(measured.concealed_samples, 480U);
        EXPECT_EQ(measured.concealment_events, 1U);
        EXPECT_EQ(measured.jitter_buffer_ms, 30.0);
        EXPECT_FALSE(measured.jitter_target_ms);
        EXPECT_FALSE(driscord::media::incoming_audio_stats_interval(current, nullptr).concealed_samples);
        EXPECT_FALSE(driscord::media::incoming_audio_stats_interval(previous, &current).concealed_samples);
        EXPECT_FALSE(driscord::media::incoming_audio_stats_interval(previous, &current).jitter_buffer_ms);
    }

} // namespace
