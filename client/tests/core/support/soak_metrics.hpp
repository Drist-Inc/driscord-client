#pragma once

#include "decoded_probes.hpp"
#include "media/stats.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace test_util {

    inline constexpr double kSoakMaxConcealedPct = 1.0;
    inline constexpr double kSoakMaxFreezePct = 1.0;
    inline constexpr double kToneToleranceRatio = 0.08;
    inline constexpr double kToneMinFrameRatio = 0.5;

    struct VideoInterval {
        std::string codec;
        uint32_t width = 0;
        uint32_t height = 0;
        double decoded_fps = 0.0;
        uint32_t frames_decoded = 0;
        uint32_t frames_dropped = 0;
        uint32_t freeze_count = 0;
        double freeze_seconds = 0.0;
        uint64_t packets_received = 0;
        uint64_t packets_lost = 0;
        double loss_pct = 0.0;
        uint32_t nack_count = 0;
        uint32_t pli_count = 0;
        double kbps = 0.0;
        double jitter_ms = 0.0;
        double jitter_buffer_ms = 0.0;
    };

    struct AudioInterval {
        std::string codec;
        uint64_t total_samples = 0;
        uint64_t concealed_samples = 0;
        uint64_t concealment_events = 0;
        double concealed_pct = 0.0;
        uint64_t packets_received = 0;
        uint64_t packets_lost = 0;
        double loss_pct = 0.0;
        double kbps = 0.0;
        double jitter_ms = 0.0;
        double jitter_buffer_ms = 0.0;
    };

    struct ToneInterval {
        double expected_hz = 0.0;
        double hz = 0.0;
        size_t frames = 0;
        bool ok = false;
    };

    struct OutboundInterval {
        std::string codec;
        std::string rid;
        uint32_t width = 0;
        uint32_t height = 0;
        double fps = 0.0;
        double kbps = 0.0;
        double encode_ms = 0.0;
        driscord::media::QualityLimitation limitation = driscord::media::QualityLimitation::None;
        double limited_cpu_seconds = 0.0;
        double limited_bandwidth_seconds = 0.0;
        uint32_t nack_count = 0;
        uint32_t pli_count = 0;
        uint64_t retransmitted_packets = 0;
        uint64_t packets_sent = 0;
    };

    [[nodiscard]] std::string fixed(double value, int digits);

    [[nodiscard]] VideoInterval video_interval(const driscord::media::InboundRtpStream* before,
                                               const driscord::media::InboundRtpStream& after,
                                               double seconds);

    [[nodiscard]] AudioInterval audio_interval(const driscord::media::InboundRtpStream* before,
                                               const driscord::media::InboundRtpStream& after,
                                               double seconds);

    [[nodiscard]] ToneInterval
    tone_interval(const ToneObservation* before, const ToneObservation& after, double expected_hz, double seconds);

    [[nodiscard]] OutboundInterval outbound_interval(const driscord::media::OutboundRtpStream* before,
                                                     const driscord::media::OutboundRtpStream& after,
                                                     double seconds);

    struct TrackTotals {
        size_t intervals = 0;
        double seconds = 0.0;
        uint64_t total_samples = 0;
        uint64_t concealed_samples = 0;
        uint64_t concealment_events = 0;
        uint32_t frames_decoded = 0;
        uint32_t frames_dropped = 0;
        uint32_t freeze_count = 0;
        double freeze_seconds = 0.0;
        uint64_t packets_received = 0;
        uint64_t packets_lost = 0;
        size_t paused = 0;
        size_t missing = 0;
        size_t tone_failures = 0;
        double worst_concealed_pct = 0.0;
        size_t worst_concealed_interval = 0;
        double worst_freeze_pct = 0.0;
        size_t worst_freeze_interval = 0;

        void add(const VideoInterval& value, double seconds, size_t interval);
        void add(const AudioInterval& value, const ToneInterval& tone, double seconds, size_t interval);
        [[nodiscard]] double concealed_pct() const;
        [[nodiscard]] double freeze_pct() const;
        [[nodiscard]] double loss_pct() const;
    };

    struct SoakFindings {
        std::map<std::string, TrackTotals> tracks;
        size_t disconnects = 0;
        size_t rejoins = 0;
        size_t resumes = 0;
        size_t stats_failures = 0;
    };

    [[nodiscard]] std::vector<std::string> soak_failures(const SoakFindings& findings);

} // namespace test_util
