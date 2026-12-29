#include "media/video/screen/playout.hpp"

#include "media/media_config.hpp"
#include "media/stats.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace driscord::media::detail {
    namespace {
        using namespace std::chrono_literals;
        using Milliseconds = std::chrono::milliseconds;

        double milliseconds(double seconds) { return std::isfinite(seconds) && seconds > 0 ? seconds * 1000.0 : 0.0; }

        Milliseconds target(double ms, Milliseconds low, Milliseconds high) {
            return Milliseconds(std::lround(std::clamp(ms, double(low.count()), double(high.count()))));
        }
    } // namespace

    void ScreenPlayout::observe(uint32_t rtp_timestamp, Clock::time_point now, std::chrono::microseconds assembly) {
        std::scoped_lock lock(mutex_);
        const auto previous = std::exchange(last_frame_, now);
        // Unsigned subtraction also covers the normal wrap of the 90 kHz clock.
        const uint32_t ticks = rtp_timestamp - std::exchange(last_timestamp_, rtp_timestamp);
        if (!previous || !ticks || now <= *previous || now - *previous > kScreenStatsStale)
            return;

        if (ticks < 0x80000000u) {
            cadence_.rtp_span_ticks += ticks;
            ++cadence_.rtp_intervals;
        }
        const auto source = std::chrono::duration<double>(double(ticks) / kVideoRtpClockHz);
        // Static screen heartbeats, discontinuities and reordered timestamps do not
        // describe the cadence of moving video.
        if (source >= kCaptureIdleRepeatEvery)
            return;
        cadence_.ticks += ticks;
        ++cadence_.intervals;
        if (assembly > 0ms) {
            ++cadence_.measured;
            cadence_.max_assembly = std::max(cadence_.max_assembly, assembly);
        }
        if (now - *previous > source + std::max(source / 2, std::chrono::duration<double>(kScreenCadenceTolerance)))
            ++cadence_.late;
    }

    std::chrono::milliseconds ScreenPlayout::delay() const { return delay_; }

    bool ScreenPlayout::decode_overloaded() const { return decode_overloaded_; }

    std::chrono::milliseconds
    ScreenPlayout::update(const InboundRtpStream* stream, std::optional<double> rtt_seconds, Clock::time_point now) {
        decode_overloaded_ = false;
        const auto* video = stream ? stream->video() : nullptr;
        const auto has_jitter_stats = [](const InboundRtpStream& value) {
            return value.jitter_buffer_delay_available && value.jitter_buffer_target_delay_available &&
                   value.jitter_buffer_emitted_count_available;
        };
        const auto excess_delay = [](const Baseline& prev,
                                     const std::optional<double>& next_delay,
                                     const std::optional<double>& next_target,
                                     uint64_t next_emitted) -> std::optional<double> {
            if (!prev.jitter_delay_seconds || !prev.jitter_target_seconds || !next_delay || !next_target ||
                next_emitted <= prev.emitted)
                return std::nullopt;
            const double delay_delta = *next_delay - *prev.jitter_delay_seconds;
            const double target_delta = *next_target - *prev.jitter_target_seconds;
            if (!std::isfinite(delay_delta) || !std::isfinite(target_delta) || delay_delta < 0.0 || target_delta < 0.0)
                return std::nullopt;
            return (delay_delta - target_delta) / double(next_emitted - prev.emitted);
        };
        // A missed report or a brief delivery gap is not evidence that the path recovered.
        // Keep the last moving baseline so repeated empty polls cannot extend its lifetime.
        if (previous_ && now - previous_->at <= kScreenStatsStale) {
            const bool same_stream = video && previous_->id == stream->id && previous_->codec == stream->codec;
            if (!stream || (same_stream && !stream->packets_received_available)) {
                previous_->overloaded = false;
                return delay_;
            }
            if (same_stream && stream->packets_received_available && stream->packets_received == previous_->received) {
                const bool draining = stream->jitter_buffer_emitted_count_available &&
                                      stream->jitter_buffer_emitted_count > previous_->emitted;
                if (!draining) {
                    previous_->overloaded = false;
                    return delay_;
                }
                if (now - previous_->at < kScreenPlayoutSampleMin)
                    return delay_;

                Cadence cadence;
                {
                    std::scoped_lock lock(mutex_);
                    cadence = std::exchange(cadence_, {});
                }
                const double seconds = std::chrono::duration<double>(now - previous_->at).count();
                const auto next_decode = video->total_decode_time_seconds;
                const bool jitter_ok = has_jitter_stats(*stream);
                const auto next_delay = jitter_ok ? std::optional(stream->jitter_buffer_delay_seconds) : std::nullopt;
                const auto next_target =
                    jitter_ok ? std::optional(stream->jitter_buffer_target_delay_seconds) : std::nullopt;
                bool overloaded = false;
                if (previous_->decode_seconds && next_decode) {
                    const double busy = *next_decode - *previous_->decode_seconds;
                    const uint64_t emitted_delta = stream->jitter_buffer_emitted_count - previous_->emitted;
                    const auto excess =
                        excess_delay(*previous_, next_delay, next_target, stream->jitter_buffer_emitted_count);
                    // Prefer moving-video cadence, then unclamped RTP span (covers 10 FPS / >=100 ms intervals).
                    // Only if < 2 frames rendered in the window, require >= 500 ms average decode time per frame.
                    bool behind_rtp = false;
                    if (cadence.intervals > 0)
                        behind_rtp = busy > double(cadence.ticks) / kVideoRtpClockHz;
                    else if (cadence.rtp_intervals > 0)
                        behind_rtp = busy > double(cadence.rtp_span_ticks) / kVideoRtpClockHz;
                    else
                        behind_rtp = (busy / double(emitted_delta)) >= 0.5;
                    overloaded = std::isfinite(busy) && excess && std::isfinite(*excess) &&
                                 busy >= seconds * kScreenDecodeBusyFraction && behind_rtp &&
                                 *excess >= std::chrono::duration<double>(kScreenDecodeExcessDelay).count();
                }
                decode_overloaded_ = previous_->overloaded && overloaded;
                previous_ = Baseline{
                    .at = now,
                    .id = stream->id,
                    .codec = stream->codec,
                    .received = stream->packets_received,
                    .dropped = video->frames_dropped,
                    .freezes = video->freeze_count,
                    .lost = stream->packets_lost_available ? std::optional(stream->packets_lost) : std::nullopt,
                    .nacks = stream->nack_count_available ? std::optional(stream->nack_count) : std::nullopt,
                    .decode_seconds = next_decode,
                    .jitter_delay_seconds = next_delay,
                    .jitter_target_seconds = next_target,
                    .emitted = stream->jitter_buffer_emitted_count,
                    .overloaded = overloaded,
                };
                return delay_;
            }
        }
        if (!video || !stream->packets_received_available) {
            previous_.reset();
            std::scoped_lock lock(mutex_);
            last_frame_.reset();
            cadence_ = {};
            return delay_ = 0ms;
        }
        if (previous_ && previous_->id == stream->id && previous_->codec == stream->codec &&
            now - previous_->at < kScreenPlayoutSampleMin)
            return delay_;

        Cadence cadence;
        {
            std::scoped_lock lock(mutex_);
            cadence = std::exchange(cadence_, {});
        }
        const bool jitter_ok = has_jitter_stats(*stream);
        const auto before = std::exchange(
            previous_,
            Baseline{
                .at = now,
                .id = stream->id,
                .codec = stream->codec,
                .received = stream->packets_received,
                .dropped = video->frames_dropped,
                .freezes = video->freeze_count,
                .lost = stream->packets_lost_available ? std::optional(stream->packets_lost) : std::nullopt,
                .nacks = stream->nack_count_available ? std::optional(stream->nack_count) : std::nullopt,
                .decode_seconds = video->total_decode_time_seconds,
                .jitter_delay_seconds = jitter_ok ? std::optional(stream->jitter_buffer_delay_seconds) : std::nullopt,
                .jitter_target_seconds =
                    jitter_ok ? std::optional(stream->jitter_buffer_target_delay_seconds) : std::nullopt,
                .emitted = stream->jitter_buffer_emitted_count,
            });
        if (!before || before->id != stream->id || before->codec != stream->codec ||
            now - before->at > kScreenStatsStale || stream->packets_received <= before->received) {
            hold_until_ = {};
            return delay_ = 0ms;
        }

        const double seconds = std::chrono::duration<double>(now - before->at).count();
        // A network stall can grow the buffer while the decoder is idle. Require two
        // moving intervals where decoding itself falls behind the source RTP clock.
        if (cadence.intervals && before->decode_seconds && previous_->decode_seconds) {
            const double busy = *previous_->decode_seconds - *before->decode_seconds;
            const auto excess = excess_delay(*before,
                                             previous_->jitter_delay_seconds,
                                             previous_->jitter_target_seconds,
                                             previous_->emitted);
            previous_->overloaded = std::isfinite(busy) && excess && std::isfinite(*excess) &&
                                    busy >= seconds * kScreenDecodeBusyFraction &&
                                    busy > double(cadence.ticks) / kVideoRtpClockHz &&
                                    *excess >= std::chrono::duration<double>(kScreenDecodeExcessDelay).count();
            decode_overloaded_ = before->overloaded && previous_->overloaded;
        }
        const double received = double(stream->packets_received - before->received);
        // Late packets may reduce cumulative RTP loss. Never turn that correction into a burst.
        const double lost =
            before->lost && previous_->lost ? std::max(0.0, double(*previous_->lost) - double(*before->lost)) : 0.0;
        const double loss = lost / (received + lost);
        const bool have_nacks = before->nacks && previous_->nacks && *previous_->nacks >= *before->nacks;
        const auto nack_count = have_nacks ? *previous_->nacks - *before->nacks : 0u;
        const double nacks = nack_count / seconds;
        const double jitter = milliseconds(stream->jitter_seconds);
        const double fps =
            cadence.intervals ? double(kVideoRtpClockHz) * cadence.intervals / cadence.ticks : video->frames_per_second;
        const double frame =
            1000.0 / (std::isfinite(fps) && fps > 0 ? std::min(fps, double(kMaxScreenFps)) : kDefaultScreenFps);
        const double rtt = milliseconds(rtt_seconds.value_or(0.0));
        const bool uneven = cadence.late >= 2 && cadence.late >= kScreenLateFrameFraction * cadence.intervals;
        const bool impaired = loss >= kScreenModerateLossFraction || nacks >= kScreenModerateNacksPerSecond ||
                              jitter >= kScreenModerateJitter.count();
        const bool unstable = loss >= kScreenUnstableLossFraction || nacks >= kScreenUnstableNacksPerSecond ||
                              jitter >= kScreenUnstableJitter.count() || (impaired && uneven);

        // A short RTT to the SFU does not bound repair time. Check actual assembly
        // and drops as the sink only observes frames that made it through decoding.
        const bool slow_repair = cadence.max_assembly >= kScreenPlayoutModerateMin ||
                                 video->frames_dropped != before->dropped || video->freeze_count != before->freezes;
        const bool measured =
            cadence.measured >= kScreenFastRepairMinIntervals && before->lost && previous_->lost && have_nacks;
        const bool fast_repair =
            impaired && measured && !slow_repair && !uneven && frame + rtt <= kScreenPlayoutUnstableMin.count() &&
            rtt > 0 && rtt <= kScreenFastRepairMaxRtt.count() && jitter > 0 && jitter < kScreenModerateJitter.count() &&
            loss < kScreenFastRepairMaxLossFraction && nack_count < kScreenFastRepairMaxLossFraction * received;
        const auto unstable_min = fast_repair ? kScreenFastRepairMin : kScreenPlayoutUnstableMin;
        auto desired = target(frame, kScreenPlayoutStableMin, kScreenPlayoutStableMax);
        if (unstable && fast_repair) {
            // Reserve two round trips or another retry after the slowest frame, plus local playout.
            const double assembly = std::chrono::duration<double, std::milli>(cadence.max_assembly).count();
            const auto repair = std::max(2 * rtt + frame + jitter, assembly + rtt);
            desired = target(repair + kScreenPlayoutStableMin.count(), unstable_min, kScreenPlayoutUnstableMin);
        } else if (unstable) {
            desired = target(rtt + frame, kScreenPlayoutUnstableMin, kScreenPlayoutUnstableMax);
        } else if (impaired) {
            desired = target(rtt / 2 + frame, kScreenPlayoutModerateMin, kScreenPlayoutModerateMax);
        }

        // A 3 ms deadband can hide a change in the repair budget or strand the last 2 ms of recovery.
        const auto deadband = fast_repair ? 0ms : kScreenPlayoutDeadband;
        if (desired > delay_ + deadband || (unstable && delay_ < unstable_min))
            delay_ = desired;
        if (desired + deadband >= delay_) {
            hold_until_ = now + kScreenPlayoutHold;
            if (unstable && slow_repair)
                hold_until_ += client_config::kStatsInterval;
        } else if (now >= hold_until_) {
            // Large jumps can make queued frames miss WebRTC's decode deadline during repair.
            const auto next = delay_ - (fast_repair ? kScreenFastRepairStep : kScreenPlayoutRecoveryStep);
            delay_ = next <= desired + deadband ? desired : next;
            hold_until_ = now + client_config::kStatsInterval;
        }
        return delay_;
    }
} // namespace driscord::media::detail
