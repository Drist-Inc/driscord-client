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

        constexpr uint32_t kSevereDropMinCount = 2;
        constexpr uint64_t kSevereDropRatioDenom = 4; // >= 25% of (dropped + decoded)
        constexpr double kIntakeOverrunFactor = 1.25; // decode_time * received_fps >= 125% of wall time
        constexpr double kRtpBehindMargin = 1.15; // require >= 15% overrun over RTP span (avoids 1080p60 17 ms blip)

        double milliseconds(double seconds) { return std::isfinite(seconds) && seconds > 0 ? seconds * 1000.0 : 0.0; }

        Milliseconds target(double ms, Milliseconds low, Milliseconds high) {
            return Milliseconds(std::lround(std::clamp(ms, double(low.count()), double(high.count()))));
        }

        double shortest_frame_ms(uint32_t shortest_ticks, double reported_fps) {
            // Gaps stretch the average. Keep room between adjacent render deadlines even at the fastest observed rate.
            double fps = std::isfinite(reported_fps) && reported_fps > 0 ? reported_fps : 0.0;
            if (shortest_ticks)
                fps = std::max(fps, double(kVideoRtpClockHz) / shortest_ticks);
            if (fps == 0.0)
                fps = kMaxScreenFps;
            return 1000.0 / fps;
        }

        Milliseconds recovery_step(uint32_t shortest_ticks, double reported_fps, bool fast_repair) {
            const auto limit = fast_repair ? kScreenFastRepairStep : kScreenPlayoutRecoveryStep;
            return target(std::floor(shortest_frame_ms(shortest_ticks, reported_fps) * kScreenPlayoutMaxStepFraction),
                          1ms,
                          limit);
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
        if (!cadence_.intervals || ticks < cadence_.shortest_ticks)
            cadence_.shortest_ticks = ticks;
        cadence_.ticks += ticks;
        ++cadence_.intervals;
        if (assembly > 0ms) {
            ++cadence_.measured;
            if (assembly >= cadence_.max_assembly) {
                cadence_.second_longest_assembly = cadence_.max_assembly;
                cadence_.max_assembly = assembly;
            } else {
                cadence_.second_longest_assembly = std::max(cadence_.second_longest_assembly, assembly);
            }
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
        const auto eval_decode_overload = [](const Baseline& prev,
                                             const InboundVideo& current_video,
                                             const Cadence& cadence,
                                             double seconds,
                                             const std::optional<double>& next_decode,
                                             const std::optional<double>& excess,
                                             uint64_t emitted_delta,
                                             bool allow_zero_rtp_fallback,
                                             std::optional<double> loss_fraction,
                                             bool nacks_clean) {
            if (!prev.decode_seconds || !next_decode || !std::isfinite(seconds) || seconds <= 0.0)
                return false;
            const double busy = *next_decode - *prev.decode_seconds;
            if (!std::isfinite(busy) || busy < 0.0)
                return false;

            const double slow_frame_min = std::chrono::duration<double>(kScreenDecodeSlowFrameTime).count();
            const uint32_t dropped_delta =
                current_video.frames_dropped >= prev.dropped ? current_video.frames_dropped - prev.dropped : 0u;
            const bool have_decoded_delta = prev.frames_decoded && current_video.frames_decoded_available &&
                                            current_video.frames_decoded >= *prev.frames_decoded;
            const uint32_t decoded_delta =
                have_decoded_delta ? current_video.frames_decoded - *prev.frames_decoded : 0u;
            const bool have_received_delta = prev.frames_received && current_video.frames_received &&
                                             *current_video.frames_received >= *prev.frames_received;
            const uint32_t received_frames_delta =
                have_received_delta ? *current_video.frames_received - *prev.frames_received : 0u;
            const bool intake_behind =
                have_decoded_delta && have_received_delta && received_frames_delta > decoded_delta;
            const bool clean_network = loss_fraction && std::isfinite(*loss_fraction) &&
                                       *loss_fraction <= kScreenFastRepairMaxLossFraction && nacks_clean;
            // Decoder cannot sustain the incoming frame rate even when per-frame decode time is under
            // 35 ms (e.g. 1440p60 at 29 ms/frame vs 16.7 ms budget = 174%, while 1080p60 at 17 ms = 102%).
            const bool rate_exceeded =
                intake_behind && decoded_delta > 0 &&
                busy * double(received_frames_delta) >= seconds * kIntakeOverrunFactor * double(decoded_delta);
            const bool clean_rate_exceeded = clean_network && rate_exceeded;

            // Path 3: severe low-loss decoder-driven frame dropping even when WebRTC's frame
            // dropper caps jitter buffer excess below 150 ms.
            if (clean_network && intake_behind && decoded_delta > 0 &&
                busy >= seconds * kScreenDecodeDropBusyFraction &&
                ((busy / double(decoded_delta)) >= slow_frame_min || rate_exceeded) &&
                dropped_delta >= kSevereDropMinCount &&
                uint64_t(dropped_delta) * kSevereDropRatioDenom >= uint64_t(dropped_delta) + decoded_delta) {
                return true;
            }

            const double excess_min = std::chrono::duration<double>(kScreenDecodeExcessDelay).count();
            if (!excess || !std::isfinite(*excess) || *excess < excess_min)
                return false;

            // Path 1: slow-mo without frame drops (decoder busy >= 70% and falling behind RTP clock or intake rate).
            const bool behind_rtp =
                cadence.rtp_intervals > 0
                    ? (busy >= (double(cadence.rtp_span_ticks) / kVideoRtpClockHz) * kRtpBehindMargin)
                    : (allow_zero_rtp_fallback && emitted_delta > 0 && (busy / double(emitted_delta)) >= 0.5);
            if (busy >= seconds * kScreenDecodeBusyFraction && (behind_rtp || clean_rate_exceeded))
                return true;

            // Path 2: decoder-saturated frame drops OR actively growing severe decode backlog.
            if (busy < seconds * kScreenDecodeDropBusyFraction || emitted_delta == 0 ||
                ((busy / double(emitted_delta)) < slow_frame_min && !clean_rate_exceeded))
                return false;

            const bool not_shrinking = !prev.last_excess_seconds || *excess >= *prev.last_excess_seconds;
            if (dropped_delta > 0 && not_shrinking)
                return true;

            const double growth_min = std::chrono::duration<double>(kScreenDecodeBacklogGrowth).count();
            const double severe_min = std::chrono::duration<double>(kScreenDecodeSevereExcessDelay).count();
            return intake_behind && prev.last_excess_seconds && *excess >= *prev.last_excess_seconds + growth_min &&
                   *excess >= severe_min;
        };
        // A missed report or a brief delivery gap is not evidence that the path recovered.
        // Keep the last moving baseline so repeated empty polls cannot extend its lifetime.
        if (previous_ && now - previous_->at <= kScreenStatsStale) {
            const bool same_stream = video && previous_->id == stream->id && previous_->codec == stream->codec;
            if (!stream || (same_stream && !stream->packets_received_available)) {
                previous_->overloaded = false;
                previous_->last_excess_seconds.reset();
                return delay_;
            }
            if (same_stream && stream->packets_received_available && stream->packets_received == previous_->received) {
                const bool draining = stream->jitter_buffer_emitted_count_available &&
                                      stream->jitter_buffer_emitted_count > previous_->emitted;
                if (!draining) {
                    previous_->overloaded = false;
                    previous_->last_excess_seconds.reset();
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
                const uint64_t emitted_delta = stream->jitter_buffer_emitted_count - previous_->emitted;
                const auto excess =
                    excess_delay(*previous_, next_delay, next_target, stream->jitter_buffer_emitted_count);
                const bool overloaded = eval_decode_overload(*previous_,
                                                             *video,
                                                             cadence,
                                                             seconds,
                                                             next_decode,
                                                             excess,
                                                             emitted_delta,
                                                             true,
                                                             std::nullopt,
                                                             false);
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
                    .last_excess_seconds = excess,
                    .frames_received = video->frames_received,
                    .frames_decoded =
                        video->frames_decoded_available ? std::optional(video->frames_decoded) : std::nullopt,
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
                .last_excess_seconds = std::nullopt,
                .frames_received = video->frames_received,
                .frames_decoded = video->frames_decoded_available ? std::optional(video->frames_decoded) : std::nullopt,
                .emitted = stream->jitter_buffer_emitted_count,
            });
        if (!before || before->id != stream->id || before->codec != stream->codec ||
            now - before->at > kScreenStatsStale || stream->packets_received <= before->received) {
            hold_until_ = {};
            return delay_ = 0ms;
        }

        const double seconds = std::chrono::duration<double>(now - before->at).count();
        const double received = double(stream->packets_received - before->received);
        // Late packets may reduce cumulative RTP loss. Never turn that correction into a burst.
        const bool have_loss = before->lost && previous_->lost;
        const double lost = have_loss ? std::max(0.0, double(*previous_->lost) - double(*before->lost)) : 0.0;
        const double loss = lost / (received + lost);
        const bool nacks_available = before->nacks && previous_->nacks;
        const bool have_nacks = nacks_available && *previous_->nacks >= *before->nacks;
        const auto nack_count = have_nacks ? *previous_->nacks - *before->nacks : 0u;
        const double nacks = nack_count / seconds;
        const bool nacks_clean =
            !nacks_available || (have_nacks && std::isfinite(nacks) && nacks < kScreenUnstableNacksPerSecond);
        // A network stall can grow the buffer while the decoder is idle. Require two
        // moving intervals where decoding itself saturates (falling behind RTP, dropping
        // frames under decode load, or actively growing a severe decode backlog).
        const uint64_t emitted_delta = previous_->emitted > before->emitted ? previous_->emitted - before->emitted : 0;
        const auto excess = excess_delay(*before,
                                         previous_->jitter_delay_seconds,
                                         previous_->jitter_target_seconds,
                                         previous_->emitted);
        previous_->last_excess_seconds = excess;
        previous_->overloaded = eval_decode_overload(*before,
                                                     *video,
                                                     cadence,
                                                     seconds,
                                                     previous_->decode_seconds,
                                                     excess,
                                                     emitted_delta,
                                                     false,
                                                     have_loss ? std::optional(loss) : std::nullopt,
                                                     nacks_clean);
        decode_overloaded_ = before->overloaded && previous_->overloaded;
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

        // A lost packet can cost a whole retry interval even on a short path. Ignore a single outlier
        // and grow the extra reserve by at most one frame per report to avoid a visible pause.
        if (impaired && nack_count >= 2 && cadence.measured >= kScreenFastRepairMinIntervals &&
            cadence.second_longest_assembly >= kScreenPlayoutModerateMin) {
            const auto repair = std::chrono::ceil<Milliseconds>(cadence.second_longest_assembly);
            const auto reserve = std::min(repair + kScreenPlayoutStableMin, kScreenSlowRepairMax);
            const auto interval = shortest_frame_ms(cadence.shortest_ticks, video->frames_per_second);
            const auto growth = target(std::floor(interval), kScreenPlayoutDeadband + 1ms, kScreenPlayoutStableMin);
            desired = std::max(desired, std::min(reserve, delay_ + growth));
        }

        // The deadband filters small increases. Applying it on recovery could skip the final bounded step.
        const auto deadband = fast_repair ? 0ms : kScreenPlayoutDeadband;
        if (desired > delay_ + deadband || (unstable && delay_ < unstable_min))
            delay_ = desired;
        // A counter reset or a decoder drop on a clean path must not keep the network reserve indefinitely.
        const bool interrupted = video->frames_dropped > before->dropped || video->freeze_count > before->freezes;
        if (desired >= delay_ || (impaired && interrupted)) {
            hold_until_ = now + kScreenPlayoutHold;
            if (unstable && slow_repair)
                hold_until_ += client_config::kStatsInterval;
        } else if (now >= hold_until_) {
            const auto step = recovery_step(cadence.shortest_ticks, video->frames_per_second, fast_repair);
            delay_ = std::max(desired, delay_ - step);
            hold_until_ = now + client_config::kStatsInterval;
        }
        return delay_;
    }
} // namespace driscord::media::detail
