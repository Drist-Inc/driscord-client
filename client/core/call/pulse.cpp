#include "call/pulse.hpp"

namespace driscord::call {

    void RttHistory::add(int64_t at_ms, const media::VoiceCallStats& stats) {
        std::optional<int> rtt = stats.rtt_ms;
        if (rtt && *rtt < 0) {
            rtt.reset();
        }
        samples_.push_back({.at_ms = at_ms, .rtt_ms = rtt});
        while (samples_.size() > kSamples) {
            samples_.pop_front();
        }
        latest_ = stats;
    }

    CallStatsSnapshot RttHistory::snapshot() const {
        CallStatsSnapshot snapshot{
            .avg_rtt_ms = std::nullopt,
            .last_rtt_ms = samples_.empty() ? std::nullopt : samples_.back().rtt_ms,
            .history = {samples_.begin(), samples_.end()},
            .packets_lost = latest_.packets_lost,
            .remote_tracks = latest_.remote_tracks,
            .screen_encoder = latest_.screen_encoder,
            .screen_encoder_hardware = latest_.screen_encoder_hardware,
            .voice_server_region = latest_.voice_server_region,
            .connection_server_name = latest_.connection_server_name,
            .connection_region = latest_.connection_region,
            .connection_server_index = latest_.connection_server_index,
            .audio_interval_ms = latest_.audio_interval_ms,
            .audio_kbps = latest_.audio_kbps,
            .audio_jitter_ms = latest_.audio_jitter_ms,
            .audio_packets_ps = latest_.audio_packets_ps,
            .audio_lost_ps = latest_.audio_lost_ps,
            .concealed_ps = latest_.concealed_ps,
        };
        int64_t sum = 0;
        int64_t measured = 0;
        for (const auto& sample : samples_) {
            if (sample.rtt_ms) {
                sum += *sample.rtt_ms;
                ++measured;
            }
        }
        if (measured > 0) {
            snapshot.avg_rtt_ms = static_cast<int>(sum / measured);
        }
        return snapshot;
    }

    void RttHistory::reset() {
        samples_.clear();
        latest_ = {};
    }

    CallPulse::CallPulse(Callbacks callbacks)
        : callbacks_(std::move(callbacks)) {}
    std::optional<uint64_t> CallPulse::start() {
        if (ticking_)
            return std::nullopt;
        ticking_ = ++serial_;
        return ticking_;
    }
    void CallPulse::stop() {
        if (!ticking_)
            return;
        ticking_.reset();
        stats_.reset();
        if (callbacks_.on_stats_changed)
            callbacks_.on_stats_changed({});
    }
    void CallPulse::tick(int64_t now_ms, const media::VoiceCallStats& stats) {
        if (!ticking_)
            return;
        stats_.add(now_ms, stats);
        if (callbacks_.on_stats_changed)
            callbacks_.on_stats_changed(stats_.snapshot());
    }
    bool CallPulse::current(uint64_t serial) const { return ticking_ == serial; }
} // namespace driscord::call
