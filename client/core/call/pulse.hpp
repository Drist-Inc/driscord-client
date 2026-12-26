#pragma once

#include "call/state.hpp"
#include "config.hpp"
#include "media/stats.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace driscord::call {

    class RttHistory {
    public:
        static constexpr size_t kSamples = client_config::kRttHistory;

        void add(int64_t at_ms, const media::VoiceCallStats& stats);
        [[nodiscard]] CallStatsSnapshot snapshot() const;
        void reset();

    private:
        std::deque<RttSample> samples_;
        media::VoiceCallStats latest_;
    };

    class CallPulse {
    public:
        struct Callbacks {
            std::function<void(CallStatsSnapshot)> on_stats_changed;
        };
        explicit CallPulse(Callbacks callbacks = {});
        static constexpr auto kTick = client_config::kStatsInterval;
        [[nodiscard]] std::optional<uint64_t> start();
        void stop();
        void tick(int64_t now_ms, const media::VoiceCallStats& stats);
        [[nodiscard]] bool current(uint64_t serial) const;

    private:
        const Callbacks callbacks_;
        uint64_t serial_ = 0;
        std::optional<uint64_t> ticking_;
        RttHistory stats_;
    };
} // namespace driscord::call
