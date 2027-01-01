#include "media/video/screen/stats.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST(CallStatsTracker, MapsOnlyScreenSourcesAndExpiresObservedFrameSizes) {
    using namespace driscord::media;
    using namespace std::chrono_literals;
    CallStatsTracker tracker([](const std::string& identity) { return "peer:" + identity; });
    const auto now = ScreenStatsTracker::TimePoint{100s};
    LiveKitPort::Stats stats;
    const auto add = [&](const std::string& mid, livekit::TrackSource source) {
        LiveKitTrack track;
        track.identity = "42";
        track.info.set_source(source);
        stats.received.emplace(mid, track);
        InboundRtpStream stream;
        stream.mid = mid;
        stream.id = mid;
        stream.media = source == livekit::MICROPHONE
                           ? decltype(stream.media){InboundAudio{}}
                           : decltype(stream.media){InboundVideo{.frame_width = 1920, .frame_height = 1080}};
        stats.subscriber.inbound.push_back(stream);
    };
    add("screen", livekit::SCREEN_SHARE);
    add("camera", livekit::CAMERA);
    add("voice", livekit::MICROPHONE);
    stats.frames["screen"] = {3840, 2160, 1920, 1080, now};
    stats.frames["camera"] = {1280, 720, 1280, 720, now};
    stats.voice_server_region = "test-region";
    auto snapshot = tracker.consume(stats, "self", now);
    ASSERT_EQ(snapshot.screens.size(), 2U);
    EXPECT_EQ(snapshot.voice.remote_tracks, 1U);
    EXPECT_EQ(snapshot.voice.voice_server_region, "test-region");
    const auto& screen = snapshot.screens.at("peer:42").video;
    EXPECT_EQ(screen.width, 3840U);
    EXPECT_EQ(screen.height, 2160U);
    EXPECT_EQ(screen.decoded_width, 1920U);
    EXPECT_EQ(screen.decoded_height, 1080U);

    snapshot = tracker.consume(stats, "self", now + ScreenStatsTracker::kStaleAfter + 1s);
    EXPECT_EQ(snapshot.screens.at("peer:42").video.width, 1920U);
    EXPECT_EQ(snapshot.screens.at("peer:42").video.decoded_width, 0U);
    tracker.reset_session();
    stats.received.clear();
    stats.subscriber.inbound.clear();
    snapshot = tracker.consume(stats, "self", now + 10s);
    EXPECT_EQ(snapshot.screens.size(), 1U);
    EXPECT_EQ(snapshot.screens.at("self"), ScreenStreamStats{});
}

TEST(CallStatsTracker, MeasuresOnlyIncomingMicrophonesWithContinuousCounters) {
    using namespace driscord::media;
    using namespace std::chrono_literals;
    CallStatsTracker tracker([](const std::string& id) { return id; });
    const auto now = ScreenStatsTracker::TimePoint{100s};
    LiveKitPort::Stats stats;
    auto& streams = stats.subscriber.inbound;
    for (const auto* mid : {"first", "second", "screen", "camera"}) {
        auto& stream = streams.emplace_back();
        stream.mid = stream.id = mid;
        stream.bytes_received_available = stream.packets_received_available = stream.packets_lost_available = true;
        stream.jitter_available = true;
        stream.media = InboundAudio{.concealed_samples_available = true};
        stats.received[mid].info.set_source(livekit::MICROPHONE);
    }
    stats.received["screen"].info.set_source(livekit::SCREEN_SHARE_AUDIO);
    stats.received["camera"].info.set_source(livekit::CAMERA);
    streams[3].media = InboundVideo{};
    const auto first = tracker.consume(stats, "self", now).voice;
    EXPECT_EQ(first.remote_tracks, 2U);
    EXPECT_FALSE(first.audio_kbps);
    EXPECT_FALSE(first.concealed_ps);

    streams[0].bytes_received = 8'000;
    streams[1].bytes_received = 16'000;
    streams[0].jitter_seconds = 0.004;
    streams[1].jitter_seconds = 0.008;
    streams[0].packets_received = 100;
    streams[1].packets_received = 98;
    streams[1].packets_lost = 2;
    std::get<InboundAudio>(streams[1].media).concealed_samples = 960;
    streams[2].bytes_received = streams[3].bytes_received = 1'000'000;
    streams[2].jitter_seconds = 0.3;
    std::get<InboundAudio>(streams[2].media).concealed_samples = 48'000;
    const auto voice = tracker.consume(stats, "self", now + 2s).voice;
    EXPECT_EQ(voice.audio_interval_ms, 2000.0);
    EXPECT_EQ(voice.audio_kbps, 96.0);
    EXPECT_EQ(voice.audio_jitter_ms, 6.0);
    EXPECT_EQ(voice.concealed_ps, 480.0);
    EXPECT_EQ(voice.audio_packets_ps, 99.0);
    EXPECT_EQ(voice.audio_lost_ps, 1.0);

    streams[1].id = "replacement";
    streams[1].bytes_received = 500'000;
    EXPECT_FALSE(tracker.consume(stats, "self", now + 4s).voice.audio_interval_ms);
    streams[0].bytes_received_available = false;
    streams[0].jitter_available = streams[1].jitter_available = false;
    std::get<InboundAudio>(streams[1].media).concealed_samples_available = false;
    const auto missing = tracker.consume(stats, "self", now + 6s).voice;
    EXPECT_FALSE(missing.audio_kbps);
    EXPECT_FALSE(missing.audio_jitter_ms);
    EXPECT_FALSE(missing.concealed_ps);
    EXPECT_EQ(missing.audio_lost_ps, 0.0);

    streams[1].bytes_received = 0;
    EXPECT_FALSE(tracker.consume(stats, "self", now + 8s).voice.audio_interval_ms);
    stats.received.erase("first");
    EXPECT_FALSE(tracker.consume(stats, "self", now + 10s).voice.audio_interval_ms);
    EXPECT_EQ(tracker.consume(stats, "self", now + 12s).voice.audio_kbps, 0.0);
    EXPECT_FALSE(tracker.consume(stats, "self", now + 20s).voice.audio_interval_ms);
    tracker.reset_session();
    EXPECT_FALSE(tracker.consume(stats, "self", now + 22s).voice.audio_interval_ms);
}

TEST(ScreenStatsPublished, MeasuresAllSimulcastLayersAndReportsTheActualEncoderFallback) {
    using namespace driscord::media;
    using namespace std::chrono_literals;
    ScreenStatsTracker tracker;
    const auto start = ScreenStatsTracker::TimePoint{100s};
    SessionStats stats;
    OutboundRtpStream high;
    high.mid = "screen";
    high.rid = "h";
    high.codec = "video/AV1";
    high.bytes_sent = 1000;
    high.bytes_sent_available = true;
    high.nack_count_available = true;
    high.packets_sent = 10;
    high.target_bitrate_bps = 4000000;
    high.media = OutboundVideo{.frames_encoded = 100,
                               .frames_sent = 100,
                               .total_encode_time_seconds = 0.1,
                               .frame_width = 1920,
                               .frame_height = 1080,
                               .frames_per_second = 60,
                               .encoder_implementation = "NVENC AV1",
                               .power_efficient_encoder = true,
                               .key_frames_encoded_available = true,
                               .pli_count_available = true};
    auto low = high;
    low.rid = "q";
    low.target_bitrate_bps = 1000000;
    auto low_video = *low.video();
    low_video.frame_width = 960;
    low_video.frame_height = 540;
    low_video.frames_per_second = 30;
    low.media = low_video;
    OutboundRtpStream audio;
    audio.mid = "screen-audio";
    audio.bytes_sent_available = true;
    audio.media = OutboundAudio{};
    OutboundRtpStream microphone = audio;
    microphone.mid = "microphone";
    microphone.bytes_sent = 100000000;
    stats.outbound = {high, low, audio, microphone};
    const ScreenStatsTracker::Bindings published{{"screen", "u:1"}, {"screen-audio", "u:1"}};
    tracker.consume_published(stats, "u:1", published, start);
    auto& sent_high = stats.outbound[0];
    EXPECT_FALSE(tracker.poll("u:1", start).interval.video_kbps);
    sent_high.bytes_sent += 1000000;
    sent_high.nack_count += 5;
    sent_high.packets_sent += 200;
    auto video = *sent_high.video();
    video.frames_encoded += 120;
    video.key_frames_encoded += 2;
    video.frames_sent += 120;
    video.total_encode_time_seconds += 0.06;
    sent_high.media = video;
    auto& sent_low = stats.outbound[1];
    sent_low.bytes_sent += 250000;
    sent_low.nack_count += 2;
    sent_low.packets_sent += 100;
    video = *sent_low.video();
    video.pli_count += 3;
    video.frames_encoded += 60;
    video.frames_sent += 60;
    video.total_encode_time_seconds += 0.03;
    sent_low.media = video;
    stats.outbound[2].bytes_sent += 32000;
    stats.outbound[2].packets_sent += 100;
    tracker.consume_published(stats, "u:1", published, start + 2s);
    auto measured = tracker.poll("u:1", start + 2s);
    EXPECT_TRUE(measured.outgoing);
    EXPECT_EQ(measured.measured_kbps, 5128);
    EXPECT_EQ(measured.interval.seconds, 2.0);
    EXPECT_EQ(measured.interval.video_kbps, 5000.0);
    EXPECT_EQ(measured.interval.audio_kbps, 128.0);
    EXPECT_EQ(measured.interval.nacks, 7U);
    EXPECT_EQ(measured.interval.plis, 3U);
    EXPECT_EQ(measured.interval.keyframes, 2U);
    EXPECT_FALSE(measured.interval.freezes);
    EXPECT_EQ(measured.video.width, 1920U);
    EXPECT_EQ(measured.video.height, 1080U);
    EXPECT_EQ(measured.video.codec, "video/AV1");
    EXPECT_EQ(measured.video.encoder, "NVENC AV1");
    EXPECT_TRUE(measured.video.encoder_hardware);
    EXPECT_DOUBLE_EQ(measured.video.frames_encoded_per_second, 60);
    EXPECT_DOUBLE_EQ(measured.video.frames_sent_per_second, 60);
    EXPECT_DOUBLE_EQ(measured.video.target_kbps, 5000);
    EXPECT_NEAR(measured.video.encode_ms, 0.5, 1e-9);
    video = *sent_high.video();
    sent_low.bytes_sent = 0;
    video.encoder_implementation = "libaom";
    video.power_efficient_encoder = false;
    sent_high.media = video;
    tracker.consume_published(stats, "u:1", published, start + 3s);
    measured = tracker.poll("u:1", start + 3s);
    EXPECT_FALSE(measured.video.encoder_hardware);
    EXPECT_FALSE(measured.interval.video_kbps);
    EXPECT_EQ(measured.interval.audio_kbps, 0.0);
    EXPECT_NE(measured.video.encoder.find("libaom"), std::string::npos);
    tracker.consume_published(stats, "u:1", {}, start + 4s);
    EXPECT_EQ(tracker.poll("u:1", start + 4s), ScreenStreamStats{});
}

TEST(ScreenStatsPublished, DistinguishesCaptureFromTheActiveLayerAndReportsIdleVideo) {
    using namespace driscord::media;
    using namespace std::chrono_literals;
    ScreenStatsTracker tracker;
    const auto start = ScreenStatsTracker::TimePoint{100s};
    SessionStats stats;
    OutboundRtpStream low;
    low.mid = "screen";
    low.rid = "q";
    low.codec = "video/AV1";
    low.media = OutboundVideo{.frames_encoded = 100,
                              .frames_sent = 100,
                              .frame_width = 1920,
                              .frame_height = 1080,
                              .frames_per_second = 164,
                              .source_frames_per_second = 171,
                              .source_width = 3840,
                              .source_height = 2160,
                              .quality_limitation_reason = QualityLimitation::Bandwidth,
                              .encoder_implementation = "NVENC",
                              .power_efficient_encoder = true};
    auto high = low;
    high.rid = "f";
    auto inactive = *high.video();
    inactive.frame_width = 3840;
    inactive.frame_height = 2160;
    inactive.frames_per_second = 0;
    high.media = inactive;
    stats.outbound = {low, high};
    const ScreenStatsTracker::Bindings published{{"screen", "u:1"}};
    tracker.consume_published(stats, "u:1", published, start);
    tracker.consume_published(stats, "u:1", published, start + 1s);
    auto measured = tracker.poll("u:1", start + 1s);
    EXPECT_TRUE(measured.video.transmitting);
    EXPECT_EQ(measured.video.width, 1920U);
    EXPECT_EQ(measured.video.height, 1080U);
    EXPECT_EQ(measured.video.layer, "q");
    EXPECT_EQ(measured.video.limitation, QualityLimitation::Bandwidth);
    EXPECT_EQ(measured.video.source_width, 3840U);
    EXPECT_EQ(measured.video.source_height, 2160U);
    EXPECT_DOUBLE_EQ(measured.video.source_fps, 171);
    auto idle = *stats.outbound[0].video();
    idle.frames_per_second = 0;
    stats.outbound[0].media = idle;
    tracker.consume_published(stats, "u:1", published, start + 2s);
    measured = tracker.poll("u:1", start + 2s);
    EXPECT_TRUE(measured.outgoing);
    EXPECT_FALSE(measured.video.transmitting);
    EXPECT_TRUE(measured.video.encoder.empty());
    EXPECT_EQ(measured.video.width, 0U);
    EXPECT_EQ(measured.video.source_width, 3840U);
}

TEST(ScreenStatsPublished, ReportsEveryActiveCodecAndExcludesPausedBackups) {
    using namespace driscord::media;
    using namespace std::chrono_literals;
    ScreenStatsTracker tracker;
    const auto start = ScreenStatsTracker::TimePoint{100s};
    SessionStats stats;
    OutboundRtpStream av1;
    av1.mid = "screen-av1";
    av1.rid = "f";
    av1.id = "av1-ssrc";
    av1.codec = "video/AV1";
    av1.target_bitrate_bps = 4000000;
    av1.media = OutboundVideo{.frames_encoded = 100,
                              .frames_sent = 100,
                              .frame_width = 1920,
                              .frame_height = 1080,
                              .frames_per_second = 60,
                              .encoder_implementation = "NVENC AV1",
                              .power_efficient_encoder = true};
    auto h264 = av1;
    h264.mid = "screen-h264";
    h264.id = "h264-ssrc";
    h264.codec = "video/H264";
    auto backup_video = *h264.video();
    backup_video.encoder_implementation = "OpenH264";
    backup_video.power_efficient_encoder = false;
    h264.media = backup_video;
    stats.outbound = {h264, av1};
    const ScreenStatsTracker::Bindings published{{"screen-av1", "u:1"}, {"screen-h264", "u:1"}};
    tracker.consume_published(stats, "u:1", published, start);
    tracker.consume_published(stats, "u:1", published, start + 1s);
    auto measured = tracker.poll("u:1", start + 1s);
    EXPECT_EQ(measured.video.codec, "video/AV1; video/H264");
    EXPECT_EQ(measured.video.encoder, "NVENC AV1; OpenH264");
    EXPECT_FALSE(measured.video.encoder_hardware);
    EXPECT_DOUBLE_EQ(measured.video.target_kbps, 8000);
    backup_video.frames_per_second = 0;
    stats.outbound[0].media = backup_video;
    tracker.consume_published(stats, "u:1", published, start + 2s);
    measured = tracker.poll("u:1", start + 2s);
    EXPECT_EQ(measured.video.codec, "video/AV1");
    EXPECT_EQ(measured.video.encoder, "NVENC AV1");
    EXPECT_TRUE(measured.video.encoder_hardware);
    EXPECT_DOUBLE_EQ(measured.video.target_kbps, 4000);
}

TEST(ScreenStatsPublished, ReusedMidAndRidStartANewRtpCounterBaseline) {
    using namespace driscord::media;
    using namespace std::chrono_literals;
    ScreenStatsTracker tracker;
    const auto start = ScreenStatsTracker::TimePoint{100s};
    SessionStats stats;
    OutboundRtpStream stream;
    stream.mid = "screen";
    stream.rid = "f";
    stream.id = "old-ssrc";
    stream.bytes_sent_available = true;
    stream.codec = "video/AV1";
    stream.bytes_sent = 1000;
    stream.packets_sent = 10;
    stream.media = OutboundVideo{.frames_encoded = 10,
                                 .frames_sent = 10,
                                 .total_encode_time_seconds = 0.01,
                                 .frames_per_second = 30,
                                 .encoder_implementation = "libaom"};
    stats.outbound = {stream};
    const ScreenStatsTracker::Bindings published{{"screen", "u:1"}};
    tracker.consume_published(stats, "u:1", published, start);
    auto& replacement = stats.outbound[0];
    replacement.id = "new-ssrc";
    replacement.bytes_sent = 100000;
    replacement.packets_sent = 1000;
    auto video = *replacement.video();
    video.frames_encoded = 1000;
    video.frames_sent = 1000;
    video.total_encode_time_seconds = 1;
    replacement.media = video;
    tracker.consume_published(stats, "u:1", published, start + 1s);
    auto measured = tracker.poll("u:1", start + 1s);
    EXPECT_EQ(measured.measured_kbps, 0);
    EXPECT_FALSE(measured.interval.video_kbps);
    EXPECT_DOUBLE_EQ(measured.video.frames_encoded_per_second, 0);
    EXPECT_DOUBLE_EQ(measured.video.frames_sent_per_second, 0);
    EXPECT_DOUBLE_EQ(measured.video.packets_per_second, 0);
    EXPECT_DOUBLE_EQ(measured.video.encode_ms, 0);
    replacement.bytes_sent += 1000;
    replacement.packets_sent += 10;
    video.frames_encoded += 30;
    video.frames_sent += 30;
    video.total_encode_time_seconds += 0.03;
    replacement.media = video;
    tracker.consume_published(stats, "u:1", published, start + 2s);
    measured = tracker.poll("u:1", start + 2s);
    EXPECT_EQ(measured.measured_kbps, 8);
    EXPECT_EQ(measured.interval.video_kbps, 8.0);
    EXPECT_FALSE(measured.interval.audio_kbps);
    EXPECT_FALSE(measured.interval.nacks);
    EXPECT_DOUBLE_EQ(measured.video.frames_encoded_per_second, 30);
    EXPECT_DOUBLE_EQ(measured.video.frames_sent_per_second, 30);
    EXPECT_DOUBLE_EQ(measured.video.packets_per_second, 10);
    EXPECT_NEAR(measured.video.encode_ms, 1, 1e-9);
}

namespace {

    using namespace std::chrono_literals;
    using driscord::media::InboundAudio;
    using driscord::media::InboundRtpStream;
    using driscord::media::InboundVideo;
    using driscord::media::ScreenStatsTracker;
    using driscord::media::ScreenStreamStats;
    using driscord::media::SessionStats;
    using TimePoint = ScreenStatsTracker::TimePoint;

    const TimePoint kStart{100s};

    InboundRtpStream received(std::string mid, uint64_t packets, uint64_t bytes) {
        InboundRtpStream stream;
        stream.mid = std::move(mid);
        stream.packets_received = packets;
        stream.packets_lost = static_cast<int64_t>(packets / 10);
        stream.bytes_received = bytes;
        stream.jitter_buffer_emitted_count = packets;
        stream.jitter_buffer_delay_seconds = static_cast<double>(packets) * 0.02;
        stream.jitter_buffer_target_delay_seconds = static_cast<double>(packets) * 0.03;
        return stream;
    }

    InboundRtpStream video_stats(std::string mid, uint64_t packets, uint64_t bytes) {
        auto stream = received(std::move(mid), packets, bytes);
        stream.media = InboundVideo{
            .frames_decoded = static_cast<uint32_t>(packets / 2),
            .frames_decoded_available = true,
            .key_frames_decoded = static_cast<uint32_t>(packets / 50),
            .frames_dropped = static_cast<uint32_t>(packets / 20),
        };
        return stream;
    }

    InboundRtpStream audio_stats(std::string mid, uint64_t packets, uint64_t bytes) {
        auto stream = received(std::move(mid), packets, bytes);
        stream.media = InboundAudio{.concealed_samples = packets * 10};
        return stream;
    }

    InboundRtpStream
    with_buffer(InboundRtpStream stream, uint64_t emitted, double delay_seconds, double target_seconds) {
        stream.jitter_buffer_emitted_count = emitted;
        stream.jitter_buffer_delay_seconds = delay_seconds;
        stream.jitter_buffer_target_delay_seconds = target_seconds;
        return stream;
    }

    SessionStats session(std::vector<InboundRtpStream> inbound) {
        SessionStats stats;
        stats.inbound = std::move(inbound);
        return stats;
    }

    struct Watching {
        ScreenStatsTracker tracker;
        ScreenStatsTracker::Bindings bindings;
        ScreenStatsTracker::Peers watched;

        ScreenStreamStats poll(std::string_view peer, TimePoint at) { return tracker.poll(peer, at); }
    };

    void sample(Watching& watching, std::vector<InboundRtpStream> inbound, TimePoint at) {
        watching.tracker.consume(session(std::move(inbound)), watching.bindings, watching.watched, at);
    }

    Watching watching(const std::string& peer, std::vector<std::string> mids) {
        Watching result;
        result.watched.insert(peer);
        for (auto& mid : mids) {
            result.bindings.emplace(std::move(mid), peer);
        }
        return result;
    }

} // namespace

TEST(ScreenStats, RatesAreOverTheIntervalBetweenSamples) {
    auto watched = watching("alice", {"video-0", "audio-0"});

    sample(watched, {audio_stats("audio-0", 50, 5'000), video_stats("video-0", 100, 10'000)}, kStart);
    EXPECT_EQ(watched.poll("alice", kStart), ScreenStreamStats{});

    sample(watched, {audio_stats("audio-0", 100, 10'000), video_stats("video-0", 200, 25'000)}, kStart + 500ms);
    const auto half = watched.poll("alice", kStart + 700ms);
    EXPECT_DOUBLE_EQ(half.video.packets_per_second, 200.0);
    EXPECT_DOUBLE_EQ(half.video.packets_lost_per_second, 20.0);
    ASSERT_TRUE(half.video.frames_decoded_per_second.has_value());
    EXPECT_DOUBLE_EQ(*half.video.frames_decoded_per_second, 100.0);
    EXPECT_DOUBLE_EQ(half.video.frames_dropped_per_second, 10.0);
    EXPECT_DOUBLE_EQ(half.video.key_frames_per_second, 4.0);
    EXPECT_DOUBLE_EQ(half.audio.packets_per_second, 100.0);
    EXPECT_DOUBLE_EQ(half.audio.packets_lost_per_second, 10.0);
    EXPECT_DOUBLE_EQ(half.audio.concealed_samples_per_second, 1'000.0);
    EXPECT_EQ(half.measured_kbps, 320);
    EXPECT_EQ(watched.poll("alice", kStart + 900ms), half);

    sample(watched, {audio_stats("audio-0", 150, 15'000), video_stats("video-0", 300, 40'000)}, kStart + 1500ms);
    const auto second = watched.poll("alice", kStart + 1500ms);
    EXPECT_DOUBLE_EQ(second.video.packets_per_second, 100.0);
    EXPECT_DOUBLE_EQ(second.audio.packets_per_second, 50.0);
    EXPECT_EQ(second.measured_kbps, 160);
}

TEST(ScreenStats, ScreenDiagnosticsSeparateIncomingMediaAndOmitMissingOrResetCounters) {
    auto watched = watching("alice", {"video", "audio"});
    auto video = video_stats("video", 100, 8'000);
    auto audio = audio_stats("audio", 50, 1'000);
    video.bytes_received_available = audio.bytes_received_available = true;
    video.jitter_available = audio.jitter_available = true;
    video.jitter_seconds = 0.022;
    audio.jitter_seconds = 0.006;
    video.nack_count_available = true;
    auto& picture = std::get<InboundVideo>(video.media);
    picture.key_frames_decoded_available = picture.pli_count_available = picture.freeze_stats_available = true;
    auto& sound = std::get<InboundAudio>(audio.media);
    sound.concealed_samples_available = true;
    sample(watched, {video, audio}, kStart);
    EXPECT_FALSE(watched.poll("alice", kStart).interval.video_kbps);

    video.bytes_received += 125'000;
    audio.bytes_received += 4'000;
    video.nack_count += 3;
    picture.pli_count += 1;
    picture.key_frames_decoded += 2;
    picture.freeze_count += 1;
    picture.total_freezes_duration_seconds += 0.25;
    sound.concealed_samples += 240;
    sample(watched, {video, audio}, kStart + 500ms);
    const auto report = watched.poll("alice", kStart + 500ms).interval;
    EXPECT_EQ(report.seconds, 0.5);
    EXPECT_EQ(report.video_kbps, 2000.0);
    EXPECT_EQ(report.audio_kbps, 64.0);
    EXPECT_EQ(report.video_jitter_ms, 22.0);
    EXPECT_EQ(report.audio_jitter_ms, 6.0);
    EXPECT_EQ(report.concealed_per_second, 480.0);
    EXPECT_EQ(report.nacks, 3U);
    EXPECT_EQ(report.plis, 1U);
    EXPECT_EQ(report.keyframes, 2U);
    EXPECT_EQ(report.freezes, 1U);
    EXPECT_EQ(report.freeze_ms, 250.0);

    video.bytes_received = 0;
    video.jitter_available = false;
    audio.bytes_received_available = false;
    sound.concealed_samples_available = false;
    picture.key_frames_decoded = 0;
    picture.freeze_count = 0;
    sample(watched, {video, audio}, kStart + 1s);
    const auto reset = watched.poll("alice", kStart + 1s).interval;
    EXPECT_FALSE(reset.video_kbps);
    EXPECT_FALSE(reset.audio_kbps);
    EXPECT_FALSE(reset.video_jitter_ms);
    EXPECT_FALSE(reset.concealed_per_second);
    EXPECT_FALSE(reset.keyframes);
    EXPECT_FALSE(reset.freezes);
    EXPECT_FALSE(reset.freeze_ms);
    EXPECT_FALSE(reset.nacks);
    EXPECT_FALSE(reset.plis);
}

TEST(ScreenStats, NewIncomingLayerDoesNotReportPartialVideoTotalsOrInvalidateAudio) {
    auto watched = watching("alice", {"video", "audio"});
    auto first = video_stats("video", 100, 8'000);
    first.id = "first";
    first.bytes_received_available = true;
    first.nack_count_available = true;
    auto& picture = std::get<InboundVideo>(first.media);
    picture.key_frames_decoded_available = picture.pli_count_available = picture.freeze_stats_available = true;
    auto audio = audio_stats("audio", 50, 1'000);
    audio.bytes_received_available = true;
    std::get<InboundAudio>(audio.media).concealed_samples_available = true;
    sample(watched, {first, audio}, kStart);

    auto second = first;
    second.id = "second";
    second.bytes_received += 50'000;
    second.nack_count = 2;
    audio.bytes_received += 8'000;
    sample(watched, {first, second, audio}, kStart + 1s);
    const auto pending = watched.poll("alice", kStart + 1s).interval;
    EXPECT_EQ(pending.audio_kbps, 64.0);
    EXPECT_FALSE(pending.video_kbps);
    EXPECT_FALSE(pending.nacks);
    EXPECT_FALSE(pending.plis);
    EXPECT_FALSE(pending.keyframes);
    EXPECT_FALSE(pending.freezes);

    second.bytes_received += 125'000;
    second.nack_count = 0;
    std::get<InboundVideo>(second.media).pli_count_available = false;
    sample(watched, {second, first, audio}, kStart + 2s);
    const auto fresh = watched.poll("alice", kStart + 2s).interval;
    EXPECT_EQ(fresh.video_kbps, 1000.0);
    EXPECT_FALSE(fresh.nacks);
    EXPECT_FALSE(fresh.plis);
    EXPECT_EQ(fresh.freezes, 0U);

    first.bytes_received = 0;
    audio.bytes_received = 0;
    sample(watched, {first, second, audio}, kStart + 3s);
    const auto reset = watched.poll("alice", kStart + 3s).interval;
    EXPECT_FALSE(reset.video_kbps);
    EXPECT_FALSE(reset.keyframes);
    EXPECT_FALSE(reset.freezes);
    EXPECT_FALSE(reset.audio_kbps);
    EXPECT_FALSE(reset.concealed_per_second);
}

TEST(ScreenStats, BufferOutputDistinguishesDrainingIdleMissingAndResetCounters) {
    using driscord::media::screen_receive_video_stats;
    auto before = video_stats("video", 500, 48'000);
    before.id = "stream";
    before.codec = "video/AV1";
    before.packets_received_available = true;
    before.jitter_buffer_emitted_count_available = true;
    before.jitter_buffer_emitted_count = 1ULL << 33;
    auto current = before;
    EXPECT_FALSE(screen_receive_video_stats(current, nullptr, 1.0).buffer_output_fps);
    EXPECT_EQ(screen_receive_video_stats(current, &before, 1.0).buffer_output_fps, 0.0);

    current.jitter_buffer_emitted_count += 5;
    const auto draining = screen_receive_video_stats(current, &before, 0.25);
    EXPECT_EQ(draining.buffer_output_fps, 20.0);
    EXPECT_FALSE(draining.frames_received_per_second);
    EXPECT_EQ(draining.frames_decoded_per_second, 0.0);
    EXPECT_FALSE(screen_receive_video_stats(current, &before, 0.0).buffer_output_fps);
    EXPECT_FALSE(
        screen_receive_video_stats(current, &before, std::numeric_limits<double>::quiet_NaN()).buffer_output_fps);

    const auto unavailable = [&](const InboundRtpStream& changed) {
        return !screen_receive_video_stats(changed, &before, 1.0).buffer_output_fps;
    };
    auto changed = current;
    changed.jitter_buffer_emitted_count = 1;
    EXPECT_TRUE(unavailable(changed));
    changed = current;
    changed.bytes_received = 0;
    EXPECT_TRUE(unavailable(changed));
    changed = current;
    changed.packets_received = 0;
    EXPECT_TRUE(unavailable(changed));
    changed = current;
    changed.id = "replacement";
    EXPECT_TRUE(unavailable(changed));
    changed = current;
    changed.codec = "video/H264";
    EXPECT_TRUE(unavailable(changed));
    changed = current;
    changed.jitter_buffer_emitted_count_available = false;
    EXPECT_TRUE(unavailable(changed));
    before.jitter_buffer_emitted_count_available = false;
    EXPECT_TRUE(unavailable(current));
}

TEST(ScreenStats, BufferOutputRequiresEveryVideoLayerAndExcludesAudio) {
    auto watched = watching("alice", {"video", "audio"});
    auto first = video_stats("video", 100, 8'000);
    first.id = "first";
    first.jitter_buffer_emitted_count_available = true;
    auto second = first;
    second.id = "second";
    auto audio = audio_stats("audio", 50, 1'000);
    audio.jitter_buffer_emitted_count_available = true;
    sample(watched, {first, audio}, kStart);

    first.jitter_buffer_emitted_count += 20;
    sample(watched, {first, second, audio}, kStart + 1s);
    EXPECT_FALSE(watched.poll("alice", kStart + 1s).video.buffer_output_fps);

    audio.jitter_buffer_emitted_count += 48'000;
    first.jitter_buffer_emitted_count += 20;
    second.jitter_buffer_emitted_count += 40;
    sample(watched, {second, audio, first}, kStart + 2s);
    EXPECT_EQ(watched.poll("alice", kStart + 2s).video.buffer_output_fps, 60.0);

    second.jitter_buffer_emitted_count = 0;
    first.jitter_buffer_emitted_count += 10;
    sample(watched, {first, second}, kStart + 3s);
    EXPECT_FALSE(watched.poll("alice", kStart + 3s).video.buffer_output_fps);
    first.jitter_buffer_emitted_count += 20;
    sample(watched, {first}, kStart + 4s);
    EXPECT_FALSE(watched.poll("alice", kStart + 4s).video.buffer_output_fps);
    first.jitter_buffer_emitted_count += 30;
    sample(watched, {first}, kStart + 5s);
    EXPECT_EQ(watched.poll("alice", kStart + 5s).video.buffer_output_fps, 30.0);
    const auto stale = kStart + 6s + ScreenStatsTracker::kStaleAfter;
    sample(watched, {first}, stale);
    EXPECT_FALSE(watched.poll("alice", stale).video.buffer_output_fps);
}

TEST(ScreenStats, ReceivedAndDecodedFrameRatesUseTheirOwnCounters) {
    auto watched = watching("alice", {"video-0"});
    auto stream = video_stats("video-0", 100, 10'000);
    stream.id = "in-video";
    stream.codec = "video/AV1";
    auto& video = std::get<InboundVideo>(stream.media);
    video.frames_received = 120;
    video.frames_decoded = 38;
    video.total_decode_time_seconds = 0.190;
    video.frame_width = 1920;
    video.frame_height = 1080;
    video.frames_per_second = 19;

    sample(watched, {stream}, kStart);
    const auto baseline = watched.poll("alice", kStart);
    EXPECT_FALSE(baseline.video.frames_received_per_second.has_value());
    EXPECT_FALSE(baseline.video.frames_decoded_per_second.has_value());
    EXPECT_FALSE(baseline.video.decode_ms.has_value());
    EXPECT_EQ(baseline.video.width, 1920U);
    EXPECT_EQ(baseline.video.height, 1080U);
    EXPECT_EQ(baseline.video.codec, "video/AV1");

    stream.packets_received += 60;
    stream.bytes_received += 6'000;
    stream.codec = "video/VP9";
    *video.frames_received += 60;
    video.frames_decoded += 19;
    video.total_decode_time_seconds = 0.285;
    video.frame_width = 2560;
    video.frame_height = 1440;
    sample(watched, {stream}, kStart + 1s);
    const auto stats = watched.poll("alice", kStart + 1s);
    ASSERT_TRUE(stats.video.frames_received_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.video.frames_received_per_second, 60.0);
    ASSERT_TRUE(stats.video.frames_decoded_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.video.frames_decoded_per_second, 19.0);
    ASSERT_TRUE(stats.video.decode_ms.has_value());
    EXPECT_NEAR(*stats.video.decode_ms, 5.0, 1e-9);
    EXPECT_EQ(stats.video.width, 2560U);
    EXPECT_EQ(stats.video.height, 1440U);
    EXPECT_EQ(stats.video.codec, "video/VP9");
    EXPECT_DOUBLE_EQ(stats.video.fps, 19.0);
}

TEST(ScreenStats, ReceivedFramesDoNotInventDecoderMeasurements) {
    auto watched = watching("alice", {"video-0"});
    auto stream = video_stats("video-0", 100, 10'000);
    stream.id = "in-video";
    auto& video = std::get<InboundVideo>(stream.media);
    video.frames_received = 100;
    video.frames_decoded = 0;
    video.frames_decoded_available = false;
    sample(watched, {stream}, kStart);

    stream.packets_received += 60;
    stream.bytes_received += 6'000;
    *video.frames_received += 60;
    sample(watched, {stream}, kStart + 1s);
    const auto stats = watched.poll("alice", kStart + 1s);
    ASSERT_TRUE(stats.video.frames_received_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.video.frames_received_per_second, 60.0);
    EXPECT_FALSE(stats.video.frames_decoded_per_second.has_value());
    EXPECT_FALSE(stats.video.decode_ms.has_value());
    EXPECT_TRUE(stats.video.decoder.empty());
}

TEST(ScreenStats, MissingReceivedFramesPreservesDecodedRateAndDecodeTime) {
    auto watched = watching("alice", {"video-0"});
    auto stream = video_stats("video-0", 100, 10'000);
    stream.id = "in-video";
    auto& video = std::get<InboundVideo>(stream.media);
    video.frames_decoded = 38;
    video.total_decode_time_seconds = 0.190;
    sample(watched, {stream}, kStart);

    stream.bytes_received += 6'000;
    video.frames_decoded += 19;
    video.total_decode_time_seconds = 0.285;
    sample(watched, {stream}, kStart + 1s);
    const auto stats = watched.poll("alice", kStart + 1s);
    EXPECT_FALSE(stats.video.frames_received_per_second.has_value());
    ASSERT_TRUE(stats.video.frames_decoded_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.video.frames_decoded_per_second, 19.0);
    ASSERT_TRUE(stats.video.decode_ms.has_value());
    EXPECT_NEAR(*stats.video.decode_ms, 5.0, 1e-9);
}

TEST(ScreenStats, FeedbackRatesDistinguishMissingCountersFromZeroAndReset) {
    auto previous = video_stats("video-0", 100, 10'000);
    previous.id = "in-video";
    auto& video = std::get<InboundVideo>(previous.media);
    video.frames_received = 0;
    video.frames_decoded = 0;
    auto current = previous;
    auto stats = driscord::media::screen_receive_video_stats(current, &previous, 2.0);
    EXPECT_FALSE(stats.nacks_per_second.has_value());
    EXPECT_FALSE(stats.plis_per_second.has_value());
    ASSERT_TRUE(stats.frames_received_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.frames_received_per_second, 0.0);

    previous.nack_count_available = true;
    std::get<InboundVideo>(previous.media).pli_count_available = true;
    current = previous;
    stats = driscord::media::screen_receive_video_stats(current, &previous, 2.0);
    ASSERT_TRUE(stats.nacks_per_second.has_value());
    ASSERT_TRUE(stats.plis_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.nacks_per_second, 0.0);
    EXPECT_DOUBLE_EQ(*stats.plis_per_second, 0.0);
    ASSERT_TRUE(stats.frames_decoded_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.frames_decoded_per_second, 0.0);

    current.nack_count = 6;
    std::get<InboundVideo>(current.media).pli_count = 2;
    stats = driscord::media::screen_receive_video_stats(current, &previous, 2.0);
    ASSERT_TRUE(stats.nacks_per_second.has_value());
    ASSERT_TRUE(stats.plis_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.nacks_per_second, 3.0);
    EXPECT_DOUBLE_EQ(*stats.plis_per_second, 1.0);

    previous = current;
    current.nack_count = 1;
    std::get<InboundVideo>(current.media).pli_count = 0;
    stats = driscord::media::screen_receive_video_stats(current, &previous, 1.0);
    EXPECT_FALSE(stats.nacks_per_second.has_value());
    EXPECT_FALSE(stats.plis_per_second.has_value());

    previous = current;
    current.nack_count += 4;
    std::get<InboundVideo>(current.media).pli_count += 2;
    stats = driscord::media::screen_receive_video_stats(current, &previous, 2.0);
    ASSERT_TRUE(stats.nacks_per_second.has_value());
    ASSERT_TRUE(stats.plis_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.nacks_per_second, 2.0);
    EXPECT_DOUBLE_EQ(*stats.plis_per_second, 1.0);

    current.nack_count_available = false;
    std::get<InboundVideo>(current.media).pli_count_available = false;
    stats = driscord::media::screen_receive_video_stats(current, &previous, 2.0);
    EXPECT_FALSE(stats.nacks_per_second.has_value());
    EXPECT_FALSE(stats.plis_per_second.has_value());

    previous.nack_count_available = false;
    std::get<InboundVideo>(previous.media).pli_count_available = false;
    current.nack_count_available = true;
    std::get<InboundVideo>(current.media).pli_count_available = true;
    stats = driscord::media::screen_receive_video_stats(current, &previous, 2.0);
    EXPECT_FALSE(stats.nacks_per_second.has_value());
    EXPECT_FALSE(stats.plis_per_second.has_value());
}

TEST(ScreenStats, SharedReceiveStatsMatchesTheTrackerInterval) {
    auto watched = watching("alice", {"video-0"});
    auto previous = video_stats("video-0", 100, 10'000);
    previous.id = "in-video";
    previous.codec = "video/AV1";
    previous.jitter_buffer_emitted_count_available = true;
    previous.nack_count = 4;
    previous.nack_count_available = true;
    auto& before = std::get<InboundVideo>(previous.media);
    before.frames_received = 120;
    before.frames_decoded = 38;
    before.total_decode_time_seconds = 0.190;
    before.frame_width = 1920;
    before.frame_height = 1080;
    before.frames_per_second = 19;
    before.pli_count = 1;
    before.pli_count_available = true;
    before.decoder_implementation = "dav1d";
    sample(watched, {previous}, kStart);
    EXPECT_EQ(watched.poll("alice", kStart).video, driscord::media::screen_receive_video_stats(previous, nullptr, 0.0));

    auto current = previous;
    current.packets_received += 240;
    current.packets_lost += 6;
    current.bytes_received += 12'000;
    current.nack_count += 8;
    current.jitter_buffer_emitted_count += 200;
    current.jitter_buffer_delay_seconds += 12.0;
    current.jitter_buffer_target_delay_seconds += 18.0;
    auto& video = std::get<InboundVideo>(current.media);
    *video.frames_received += 120;
    video.frames_decoded += 38;
    video.total_decode_time_seconds = 0.380;
    video.frames_dropped += 4;
    video.key_frames_decoded += 2;
    video.pli_count += 2;
    sample(watched, {current}, kStart + 2s);
    const auto stats = driscord::media::screen_receive_video_stats(current, &previous, 2.0);
    EXPECT_EQ(watched.poll("alice", kStart + 2s).video, stats);
    EXPECT_EQ(stats.buffer_output_fps, 100.0);
    ASSERT_TRUE(stats.frames_received_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.frames_received_per_second, 60.0);
    ASSERT_TRUE(stats.frames_decoded_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.frames_decoded_per_second, 19.0);
    ASSERT_TRUE(stats.decode_ms.has_value());
    EXPECT_NEAR(*stats.decode_ms, 5.0, 1e-9);
    ASSERT_TRUE(stats.nacks_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.nacks_per_second, 4.0);
    ASSERT_TRUE(stats.plis_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.plis_per_second, 1.0);
    ASSERT_TRUE(stats.delays.actual_ms.has_value());
    EXPECT_DOUBLE_EQ(*stats.delays.actual_ms, 60.0);
}

TEST(ScreenStats, InvalidDecodeTimeTotalsRemainUnknown) {
    auto previous = video_stats("video-0", 100, 10'000);
    previous.id = "in-video";
    std::get<InboundVideo>(previous.media).total_decode_time_seconds = 0.190;
    auto current = previous;
    auto& video = std::get<InboundVideo>(current.media);
    video.frames_decoded += 19;
    for (const auto invalid :
         {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -0.001}) {
        video.total_decode_time_seconds = invalid;
        EXPECT_FALSE(driscord::media::screen_receive_video_stats(current, &previous, 1.0).decode_ms.has_value());
        video.total_decode_time_seconds = 0.285;
        std::get<InboundVideo>(previous.media).total_decode_time_seconds = invalid;
        EXPECT_FALSE(driscord::media::screen_receive_video_stats(current, &previous, 1.0).decode_ms.has_value());
        std::get<InboundVideo>(previous.media).total_decode_time_seconds = 0.190;
    }
}

TEST(ScreenStats, ActivePictureMetadataKeepsItsCodecDecoderAndHardwareStatus) {
    auto watched = watching("alice", {"video-active", "video-inactive"});
    auto inactive = video_stats("video-inactive", 100, 10'000);
    inactive.id = "in-inactive";
    inactive.codec = "video/H264";
    auto& idle = std::get<InboundVideo>(inactive.media);
    idle.frame_width = 3840;
    idle.frame_height = 2160;
    idle.frames_per_second = 0;
    idle.decoder_implementation = "NVDEC";
    idle.power_efficient_decoder = true;

    auto active = video_stats("video-active", 100, 10'000);
    active.id = "in-active";
    active.codec = "video/AV1";
    auto& video = std::get<InboundVideo>(active.media);
    video.frame_width = 1920;
    video.frame_height = 1080;
    video.frames_per_second = 19;
    video.decoder_implementation = "dav1d";
    sample(watched, {active, inactive}, kStart);
    auto stats = watched.poll("alice", kStart);
    EXPECT_EQ(stats.video.width, 1920U);
    EXPECT_EQ(stats.video.height, 1080U);
    EXPECT_EQ(stats.video.codec, "video/AV1");
    EXPECT_DOUBLE_EQ(stats.video.fps, 19.0);
    EXPECT_EQ(stats.video.decoder, "dav1d");
    EXPECT_FALSE(stats.video.decoder_hardware);

    video.frames_per_second = 0;
    idle.frames_per_second = 60;
    sample(watched, {inactive, active}, kStart + 1s);
    stats = watched.poll("alice", kStart + 1s);
    EXPECT_EQ(stats.video.width, 3840U);
    EXPECT_EQ(stats.video.height, 2160U);
    EXPECT_EQ(stats.video.codec, "video/H264");
    EXPECT_DOUBLE_EQ(stats.video.fps, 60.0);
    EXPECT_EQ(stats.video.decoder, "NVDEC");
    EXPECT_TRUE(stats.video.decoder_hardware);
}

TEST(ScreenStats, DecodeTimeRequiresMonotonicTimingAndDecodedFrameGain) {
    auto watched = watching("alice", {"video-0"});
    auto stream = video_stats("video-0", 100, 10'000);
    stream.id = "in-video";
    auto& video = std::get<InboundVideo>(stream.media);
    video.frames_received = 100;
    video.frames_decoded = 100;
    sample(watched, {stream}, kStart);

    *video.frames_received += 60;
    video.frames_decoded += 19;
    video.total_decode_time_seconds = 0.500;
    sample(watched, {stream}, kStart + 1s);
    EXPECT_FALSE(watched.poll("alice", kStart + 1s).video.decode_ms.has_value());

    *video.frames_received += 60;
    sample(watched, {stream}, kStart + 2s);
    EXPECT_FALSE(watched.poll("alice", kStart + 2s).video.decode_ms.has_value());

    *video.frames_received += 60;
    video.frames_decoded += 19;
    video.total_decode_time_seconds = 0.400;
    sample(watched, {stream}, kStart + 3s);
    EXPECT_FALSE(watched.poll("alice", kStart + 3s).video.decode_ms.has_value());

    *video.frames_received += 60;
    video.frames_decoded += 19;
    video.total_decode_time_seconds = 0.495;
    sample(watched, {stream}, kStart + 4s);
    auto stats = watched.poll("alice", kStart + 4s);
    ASSERT_TRUE(stats.video.decode_ms.has_value());
    EXPECT_NEAR(*stats.video.decode_ms, 5.0, 1e-9);

    *video.frames_received += 60;
    video.frames_decoded = 10;
    video.total_decode_time_seconds = 0.600;
    sample(watched, {stream}, kStart + 5s);
    EXPECT_FALSE(watched.poll("alice", kStart + 5s).video.decode_ms.has_value());

    *video.frames_received += 60;
    video.frames_decoded += 19;
    video.total_decode_time_seconds = 0.695;
    sample(watched, {stream}, kStart + 6s);
    stats = watched.poll("alice", kStart + 6s);
    ASSERT_TRUE(stats.video.decode_ms.has_value());
    EXPECT_NEAR(*stats.video.decode_ms, 5.0, 1e-9);

    *video.frames_received += 60;
    video.frames_decoded += 19;
    video.total_decode_time_seconds.reset();
    sample(watched, {stream}, kStart + 7s);
    EXPECT_FALSE(watched.poll("alice", kStart + 7s).video.decode_ms.has_value());
}

TEST(ScreenStats, ANewStatsIdOnTheSameMidStartsANewInterval) {
    auto watched = watching("alice", {"video-0"});
    auto stream = video_stats("video-0", 100, 10'000);
    stream.id = "in-video-old";
    auto& video = std::get<InboundVideo>(stream.media);
    video.frames_received = 100;
    video.frames_decoded = 50;
    video.total_decode_time_seconds = 0.250;
    sample(watched, {stream}, kStart);

    stream.packets_received += 60;
    stream.bytes_received += 6'000;
    *video.frames_received += 60;
    video.frames_decoded += 19;
    video.total_decode_time_seconds = 0.345;
    sample(watched, {stream}, kStart + 1s);
    EXPECT_EQ(watched.poll("alice", kStart + 1s).measured_kbps, 48);

    stream.id = "in-video-new";
    stream.packets_received = 1'000;
    stream.bytes_received = 100'000;
    video.frames_received = 1'000;
    video.frames_decoded = 500;
    video.total_decode_time_seconds = 2.500;
    sample(watched, {stream}, kStart + 2s);
    auto stats = watched.poll("alice", kStart + 2s);
    EXPECT_DOUBLE_EQ(stats.video.packets_per_second, 0.0);
    EXPECT_FALSE(stats.video.frames_decoded_per_second.has_value());
    EXPECT_FALSE(stats.video.frames_received_per_second.has_value());
    EXPECT_FALSE(stats.video.decode_ms.has_value());
    EXPECT_EQ(stats.measured_kbps, 0);

    stream.packets_received += 60;
    stream.bytes_received += 6'000;
    *video.frames_received += 60;
    video.frames_decoded += 19;
    video.total_decode_time_seconds = 2.595;
    sample(watched, {stream}, kStart + 3s);
    stats = watched.poll("alice", kStart + 3s);
    EXPECT_DOUBLE_EQ(stats.video.packets_per_second, 60.0);
    ASSERT_TRUE(stats.video.frames_received_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.video.frames_received_per_second, 60.0);
    ASSERT_TRUE(stats.video.frames_decoded_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.video.frames_decoded_per_second, 19.0);
    ASSERT_TRUE(stats.video.decode_ms.has_value());
    EXPECT_NEAR(*stats.video.decode_ms, 5.0, 1e-9);
    EXPECT_EQ(stats.measured_kbps, 48);
}

TEST(ScreenStats, TheDecoderIsWhatWebRtcReports) {
    auto watched = watching("alice", {"video-0", "audio-0"});
    const auto decoded = [](uint64_t packets) {
        auto stream = video_stats("video-0", packets, packets * 100);
        auto& video = std::get<InboundVideo>(stream.media);
        video.decoder_implementation = "VideoToolbox";
        video.power_efficient_decoder = true;
        return stream;
    };

    sample(watched, {decoded(100)}, kStart);
    EXPECT_EQ(watched.poll("alice", kStart).video.decoder, "VideoToolbox");
    sample(watched, {decoded(200)}, kStart + 500ms);
    const auto stats = watched.poll("alice", kStart + 600ms);
    EXPECT_EQ(stats.video.decoder, "VideoToolbox");
    EXPECT_TRUE(stats.video.decoder_hardware);
}

TEST(ScreenStats, DelaysAreThoseOfTheInterval) {
    auto watched = watching("alice", {"video-0", "audio-0"});
    const auto video = [](uint64_t emitted, double delay, double target) {
        return with_buffer(video_stats("video-0", emitted, 0), emitted, delay, target);
    };

    sample(watched, {video(1'000, 20.0, 30.0)}, kStart);
    sample(watched, {video(1'100, 22.0, 33.0)}, kStart + 1s);
    auto stats = watched.poll("alice", kStart + 1s);
    EXPECT_NEAR(stats.video.delays.actual_ms.value(), 20.0, 1e-9);
    EXPECT_NEAR(stats.video.delays.target_ms.value(), 30.0, 1e-9);

    sample(watched, {video(1'200, 32.0, 37.0)}, kStart + 2s);
    stats = watched.poll("alice", kStart + 2s);
    EXPECT_NEAR(stats.video.delays.actual_ms.value(), 100.0, 1e-9);
    EXPECT_NEAR(stats.video.delays.target_ms.value(), 40.0, 1e-9);
    EXPECT_FALSE(stats.audio.delays.actual_ms.has_value());

    sample(watched, {video(1'200, 32.0, 37.0)}, kStart + 3s);
    stats = watched.poll("alice", kStart + 3s);
    EXPECT_FALSE(stats.video.delays.actual_ms.has_value());
    EXPECT_FALSE(stats.video.delays.target_ms.has_value());
    EXPECT_DOUBLE_EQ(stats.video.packets_per_second, 0.0);

    ASSERT_EQ(stats.history.size(), 3U);
    EXPECT_NEAR(stats.history[0].video.actual_ms.value(), 20.0, 1e-9);
    EXPECT_NEAR(stats.history[1].video.actual_ms.value(), 100.0, 1e-9);
    EXPECT_EQ(stats.history[2], ScreenStreamStats::Sample{});
}

TEST(ScreenStats, KeepsTheLastSamplesInTheHistory) {
    auto watched = watching("alice", {"audio-0"});
    const int intervals = static_cast<int>(ScreenStreamStats::kHistory) + 12;
    for (int i = 0; i <= intervals; ++i) {
        const auto emitted = static_cast<uint64_t>(100 * i);
        const double delay = 0.1 * i * (i + 1) / 2.0;
        sample(watched,
               {with_buffer(audio_stats("audio-0", emitted, emitted * 100), emitted, delay, delay)},
               kStart + i * 500ms);
    }

    const auto stats = watched.poll("alice", kStart + intervals * 500ms);
    ASSERT_EQ(stats.history.size(), ScreenStreamStats::kHistory);
    EXPECT_NEAR(stats.history.front().audio.actual_ms.value(), 13.0, 1e-9);
    EXPECT_NEAR(stats.history.back().audio.actual_ms.value(), static_cast<double>(intervals), 1e-9);
    EXPECT_EQ(stats.history.back().audio, stats.audio.delays);
    EXPECT_FALSE(stats.history.back().video.actual_ms.has_value());
}

TEST(ScreenStats, StartsOverWhenTheBindingChanges) {
    auto watched = watching("alice", {"video-0"});
    watched.watched.insert("bob");

    sample(watched, {video_stats("video-0", 100, 10'000)}, kStart);
    sample(watched, {video_stats("video-0", 130, 16'000)}, kStart + 1s);
    const auto alice = watched.poll("alice", kStart + 1s);
    EXPECT_DOUBLE_EQ(alice.video.packets_per_second, 30.0);
    EXPECT_EQ(alice.measured_kbps, 48);
    EXPECT_EQ(alice.history.size(), 1U);
    EXPECT_EQ(watched.poll("bob", kStart + 1s), ScreenStreamStats{});

    watched.bindings["video-0"] = "bob";
    watched.tracker.reset_session();
    EXPECT_EQ(watched.poll("alice", kStart + 1s), ScreenStreamStats{});
    sample(watched, {video_stats("video-0", 150, 20'000)}, kStart + 2s);
    EXPECT_EQ(watched.poll("bob", kStart + 2s), ScreenStreamStats{});

    sample(watched, {video_stats("video-0", 160, 22'000)}, kStart + 3s);
    const auto bob = watched.poll("bob", kStart + 3s);
    EXPECT_DOUBLE_EQ(bob.video.packets_per_second, 10.0);
    EXPECT_EQ(bob.measured_kbps, 16);
    EXPECT_EQ(bob.history.size(), 1U);
    EXPECT_EQ(watched.poll("alice", kStart + 3s), ScreenStreamStats{});
}

TEST(ScreenStats, StartsOverAfterAPause) {
    auto watched = watching("alice", {"video-0"});
    sample(watched, {video_stats("video-0", 100, 10'000)}, kStart);
    sample(watched, {video_stats("video-0", 200, 20'000)}, kStart + 1s);
    const auto before = watched.poll("alice", kStart + 1s + ScreenStatsTracker::kStaleAfter);
    EXPECT_DOUBLE_EQ(before.video.packets_per_second, 100.0);

    const auto later = kStart + 2s + ScreenStatsTracker::kStaleAfter;
    EXPECT_EQ(watched.poll("alice", later), ScreenStreamStats{});
    sample(watched, {video_stats("video-0", 1'200, 120'000)}, later);
    EXPECT_EQ(watched.poll("alice", later), ScreenStreamStats{});

    sample(watched, {video_stats("video-0", 1'250, 125'000)}, later + 500ms);
    const auto after = watched.poll("alice", later + 500ms);
    EXPECT_DOUBLE_EQ(after.video.packets_per_second, 100.0);
    EXPECT_EQ(after.history.size(), 1U);
}

TEST(ScreenStats, AStreamThatStartsOverGainsNothing) {
    auto watched = watching("alice", {"video-0"});
    sample(watched, {video_stats("video-0", 500, 50'000)}, kStart);
    sample(watched, {video_stats("video-0", 20, 2'000)}, kStart + 1s);
    auto stats = watched.poll("alice", kStart + 1s);
    EXPECT_DOUBLE_EQ(stats.video.packets_per_second, 0.0);
    EXPECT_FALSE(stats.video.frames_decoded_per_second.has_value());
    EXPECT_EQ(stats.measured_kbps, 0);
    EXPECT_FALSE(stats.video.delays.actual_ms.has_value());

    sample(watched, {video_stats("video-0", 60, 6'000)}, kStart + 2s);
    stats = watched.poll("alice", kStart + 2s);
    EXPECT_DOUBLE_EQ(stats.video.packets_per_second, 40.0);
    ASSERT_TRUE(stats.video.frames_decoded_per_second.has_value());
    EXPECT_DOUBLE_EQ(*stats.video.frames_decoded_per_second, 20.0);
    EXPECT_NEAR(stats.video.delays.actual_ms.value(), 20.0, 1e-9);
}
