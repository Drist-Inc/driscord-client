#pragma once

#include "utils/metrics.hpp"

#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

namespace driscord::media {
    struct InboundRtpStream;

    namespace detail {
        // The native sink records timestamps only. The LiveKit worker samples them
        // alongside the subscriber's RTP counters and controls WebRTC's playout.
        class ScreenPlayout final {
        public:
            using Clock = utils::MetricsClock;
            void observe(uint32_t rtp_timestamp, Clock::time_point now, std::chrono::microseconds assembly = {});
            [[nodiscard]] std::chrono::milliseconds
            update(const InboundRtpStream* stream, std::optional<double> rtt_seconds, Clock::time_point now);
            [[nodiscard]] std::chrono::milliseconds delay() const;
            [[nodiscard]] bool decode_overloaded() const;

        private:
            struct Cadence {
                uint64_t ticks = 0;
                uint32_t shortest_ticks = 0;
                unsigned intervals = 0;
                unsigned late = 0;
                unsigned measured = 0;
                std::chrono::microseconds max_assembly{};
                std::chrono::microseconds second_longest_assembly{};
                uint64_t rtp_span_ticks = 0;
                unsigned rtp_intervals = 0;
            };
            struct Baseline {
                Clock::time_point at;
                std::string id;
                std::string codec;
                uint64_t received;
                uint32_t dropped;
                uint32_t freezes;
                std::optional<int64_t> lost;
                std::optional<uint32_t> nacks;
                std::optional<double> decode_seconds;
                std::optional<double> jitter_delay_seconds;
                std::optional<double> jitter_target_seconds;
                std::optional<double> last_excess_seconds;
                std::optional<uint32_t> frames_received;
                std::optional<uint32_t> frames_decoded;
                uint64_t emitted = 0;
                bool overloaded = false;
            };
            std::mutex mutex_;
            std::optional<Clock::time_point> last_frame_;
            uint32_t last_timestamp_ = 0;
            Cadence cadence_;

            std::optional<Baseline> previous_;
            bool decode_overloaded_ = false;
            Clock::time_point hold_until_{};
            std::chrono::milliseconds delay_{};
        };
    } // namespace detail
} // namespace driscord::media
