#include "media/stats.hpp"
#include "media/video/screen/playout.hpp"

#include <algorithm>
#include <chrono>
#include <gtest/gtest.h>
#include <limits>

namespace {
    using namespace driscord::media;
    using namespace std::chrono_literals;
    using detail::ScreenPlayout;

    InboundRtpStream screen(double fps = 60) {
        InboundRtpStream stream;
        stream.id = "screen";
        stream.packets_received_available = true;
        stream.packets_lost_available = true;
        stream.nack_count_available = true;
        auto& video = stream.media.emplace<InboundVideo>();
        video.frames_per_second = fps;
        return stream;
    }

    struct DecodeLoad {
        InboundRtpStream stream = screen();
        ScreenPlayout playout;
        ScreenPlayout::Clock::time_point now{};
        uint32_t timestamp = 0;

        DecodeLoad() {
            auto& video = std::get<InboundVideo>(stream.media);
            video.total_decode_time_seconds = 0.0;
            video.frames_received = 0u;
            video.frames_decoded_available = true;
            stream.jitter_buffer_delay_available = true;
            stream.jitter_buffer_target_delay_available = true;
            stream.jitter_buffer_emitted_count_available = true;
            (void) playout.update(&stream, 0.010, now);
            playout.observe(timestamp, now);
        }

        bool sample(double busy = 1.92,
                    double excess = 0.6,
                    int source_fps = 60,
                    uint64_t packets_delta = 2000,
                    uint64_t emitted_delta = 64,
                    bool observe_frames = true,
                    std::optional<uint32_t> received_frames_delta = std::nullopt) {
            if (observe_frames && emitted_delta > 0) {
                for (uint64_t i = 1; i <= emitted_delta; ++i) {
                    timestamp += kVideoRtpClockHz / source_fps;
                    playout.observe(timestamp, now + std::chrono::microseconds(2'000'000 * i / emitted_delta));
                }
            }
            now += 2s;
            stream.packets_received += packets_delta;
            stream.jitter_buffer_emitted_count += emitted_delta;
            stream.jitter_buffer_delay_seconds += double(emitted_delta) * (0.020 + excess);
            stream.jitter_buffer_target_delay_seconds += double(emitted_delta) * 0.020;
            auto& video = std::get<InboundVideo>(stream.media);
            video.frames_decoded += static_cast<uint32_t>(emitted_delta);
            if (video.frames_received) {
                *video.frames_received += received_frames_delta.value_or(static_cast<uint32_t>(emitted_delta));
            }
            if (auto& decode = video.total_decode_time_seconds)
                *decode += busy;
            (void) playout.update(&stream, 0.010, now);
            return playout.decode_overloaded();
        }
    };

    TEST(ScreenPlayout, SustainedDecodeBacklogRequiresConsecutiveSamples) {
        DecodeLoad load;
        EXPECT_FALSE(load.sample());
        EXPECT_FALSE(load.sample(0.2, 0.0));
        EXPECT_FALSE(load.sample());
        EXPECT_TRUE(load.sample());
        EXPECT_FALSE(load.sample(1.92, 0.01));
        EXPECT_FALSE(load.sample());
        load.stream.id = "replacement";
        EXPECT_FALSE(load.sample());
        EXPECT_FALSE(load.sample());
        EXPECT_TRUE(load.sample());
        (void) load.playout.update(nullptr, std::nullopt, load.now + 1s);
        EXPECT_FALSE(load.playout.decode_overloaded());
        EXPECT_FALSE(load.sample());
    }

    TEST(ScreenPlayout, SlowNetworkOrBusyDecoderKeepingPaceDoNotTriggerFallback) {
        DecodeLoad network;
        DecodeLoad realtime;
        DecodeLoad missing;
        missing.stream.jitter_buffer_target_delay_available = false;
        DecodeLoad reset;
        for (int i = 0; i < 3; ++i) {
            network.stream.packets_lost += 80;
            EXPECT_FALSE(network.sample(0.25, 1.0));
            EXPECT_FALSE(realtime.sample(1.92, 0.5, 32));
            EXPECT_FALSE(missing.sample());
            reset.stream.jitter_buffer_emitted_count = 0;
            EXPECT_FALSE(reset.sample());
        }
    }

    TEST(ScreenPlayout, BacklogDrainDuringZeroPacketStallStillTriggersDecodeOverload) {
        // Real 2K@120fps slow-mo backlog drain: packets_received stalls while the decoder
        // keeps churning through queued frames at ~36 fps with multi-second buffer delay.
        DecodeLoad stall;
        EXPECT_FALSE(stall.sample(1.90, 12.0, 120, 2000, 72));
        EXPECT_TRUE(stall.sample(1.90, 15.0, 120, 0, 72));
        // Extreme stall where < 2 frames rendered in the window (avg >= 500ms/frame).
        EXPECT_TRUE(stall.sample(1.90, 18.0, 120, 0, 2, false));

        // Two consecutive zero-packet draining intervals alone must also trigger overload.
        DecodeLoad pure_drain;
        EXPECT_FALSE(pure_drain.sample(1.90, 0.25, 60, 0, 64));
        EXPECT_TRUE(pure_drain.sample(1.90, 0.25, 60, 0, 64));

        // Genuine idle poll (no new packets and no emitted frames) resets the streak.
        EXPECT_FALSE(pure_drain.sample(0.0, 0.0, 60, 0, 0, false));
        // The first active poll after an idle gap spans 4s (2s idle + 2s active), re-anchoring baseline.
        EXPECT_FALSE(pure_drain.sample(1.90, 15.0, 120, 0, 72));
        EXPECT_FALSE(pure_drain.sample(1.90, 15.0, 120, 0, 72));
        EXPECT_TRUE(pure_drain.sample(1.90, 15.0, 120, 2000, 72));

        // Zero-packet drain with a fast/idle decoder does not trigger overload.
        DecodeLoad network_drain;
        EXPECT_FALSE(network_drain.sample(1.90, 15.0, 120, 2000, 72));
        EXPECT_FALSE(network_drain.sample(0.25, 15.0, 120, 0, 72));
    }

    TEST(ScreenPlayout, DetectsTwoKFortyAndTwentyFpsOverloadAndSuppressesFastDrain) {
        // 40 FPS @ 21ms/frame on 60 FPS source: 80 frames in 2s -> busy = 1.68s (84%), RTP = 1.333s.
        DecodeLoad slow_40fps;
        EXPECT_FALSE(slow_40fps.sample(1.68, 0.4, 60, 2000, 80));
        EXPECT_TRUE(slow_40fps.sample(1.68, 0.4, 60, 2000, 80));

        // 20 FPS @ 40ms/frame on 60 FPS source: 40 frames in 2s -> busy = 1.60s (80%), RTP = 0.667s.
        DecodeLoad slow_20fps;
        EXPECT_FALSE(slow_20fps.sample(1.60, 0.4, 60, 2000, 40));
        EXPECT_TRUE(slow_20fps.sample(1.60, 0.4, 60, 2000, 40));

        // 60 FPS @ 16ms/frame keeping pace while draining a 600ms zero-packet network backlog must NOT trigger.
        DecodeLoad fast_drain;
        EXPECT_FALSE(fast_drain.sample(1.92, 0.6, 60, 2000, 120));
        EXPECT_FALSE(fast_drain.sample(1.92, 0.6, 60, 0, 120));
        EXPECT_FALSE(fast_drain.sample(1.92, 0.6, 60, 0, 120));

        // Continuous 10 FPS (100ms intervals, >= kCaptureIdleRepeatEvery) keeping pace during zero-packet drain
        // uses unclamped RTP span (2.0s) and must NOT false-positive.
        DecodeLoad low_fps_10;
        EXPECT_FALSE(low_fps_10.sample(1.90, 0.6, 10, 2000, 20));
        EXPECT_FALSE(low_fps_10.sample(1.90, 0.6, 10, 0, 20));
        EXPECT_FALSE(low_fps_10.sample(1.90, 0.6, 10, 0, 20));

        // Continuous 2 FPS (500ms intervals) keeping pace during zero-packet drain must also NOT false-positive.
        DecodeLoad low_fps_2;
        EXPECT_FALSE(low_fps_2.sample(1.90, 0.6, 2, 2000, 4));
        EXPECT_FALSE(low_fps_2.sample(1.90, 0.6, 2, 0, 4));
        EXPECT_FALSE(low_fps_2.sample(1.90, 0.6, 2, 0, 4));
    }

    TEST(ScreenPlayout, CodecChangeAndTargetCounterResetDoNotTriggerOverload) {
        // Same-ID codec change must reset baseline and clear any prior overload streak.
        DecodeLoad switched;
        switched.stream.codec = "video/HYBRIDTILE1";
        EXPECT_FALSE(switched.sample());
        switched.stream.codec = "video/H264";
        EXPECT_FALSE(switched.sample());
        EXPECT_FALSE(switched.sample());
        EXPECT_TRUE(switched.sample());

        // An independently reset target delay counter (strictly negative target delta) must not fabricate
        // fake excess delay even when (delay_delta - target_delta) / emitted would exceed 150ms.
        DecodeLoad target_reset;
        target_reset.stream.jitter_buffer_delay_seconds = 100.0;
        target_reset.stream.jitter_buffer_target_delay_seconds = 100.0;
        EXPECT_FALSE(target_reset.sample(1.92, 0.6, 60)); // target becomes 101.28
        target_reset.stream.jitter_buffer_target_delay_seconds = 0.0;
        // Next sample adds +1.28 to target (1.28 < 101.28 -> target_delta = -100.0) and +1.28 to delay (0 excess).
        EXPECT_FALSE(target_reset.sample(1.92, 0.0, 60));
    }

    TEST(ScreenPlayout, VariableTenFpsAlternatingAroundClampDoesNotTriggerOverload) {
        auto run_case = [](uint64_t packets_delta) {
            DecodeLoad load;
            // First moving interval establishes baseline.
            EXPECT_FALSE(load.sample(0.2, 0.0, 10, 2000, 20));
            for (int cycle = 0; cycle < 3; ++cycle) {
                // 20 frames alternating 99ms and 101ms -> exact 2.00s RTP span, with half clamped from cadence.ticks.
                auto t = load.now;
                for (int i = 0; i < 20; ++i) {
                    const int step_ms = (i % 2 == 0) ? 99 : 101;
                    load.timestamp += static_cast<uint32_t>(kVideoRtpClockHz * step_ms / 1000);
                    t += std::chrono::milliseconds(step_ms);
                    load.playout.observe(load.timestamp, t);
                }
                load.now += 2s;
                load.stream.packets_received += packets_delta;
                load.stream.jitter_buffer_emitted_count += 20;
                load.stream.jitter_buffer_delay_seconds += 20.0 * (0.020 + 0.6);
                load.stream.jitter_buffer_target_delay_seconds += 20.0 * 0.020;
                auto& video = std::get<InboundVideo>(load.stream.media);
                video.frames_decoded += 20;
                *video.total_decode_time_seconds += 1.90;
                (void) load.playout.update(&load.stream, 0.010, load.now);
                EXPECT_FALSE(load.playout.decode_overloaded());
            }
        };
        run_case(2000); // Normal packet reception path
        run_case(0);    // Zero-packet backlog drain path
    }

    TEST(ScreenPlayout, DetectsGrowingDecodeBacklogAndSaturatedDropsDespiteFullRtpSpan) {
        // Reproduce CPU-starved viewer telemetry where surviving frames skip ahead across drops
        // (full 2.0 s RTP span) while decode time is 67..144 ms/frame and excess climbs 0 -> 1.306 -> 3.847 s.
        DecodeLoad vm;
        // Initial healthy interval establishes last_excess_seconds near 0.
        EXPECT_FALSE(vm.sample(0.10, 0.01, 11, 1200, 22, true, 22u));

        // Window 1: received_fps~11 (22 frames), decoded_fps~7.3 (15 frames), decode_ms=67.3ms (busy=49%),
        // excess=1.306s (growing from 0.01s), dropped_total=0, full 2.0s RTP span.
        auto observe_full_span = [&](uint64_t frames) {
            for (uint64_t i = 1; i <= frames; ++i) {
                vm.timestamp += static_cast<uint32_t>(kVideoRtpClockHz * 2 / frames);
                vm.playout.observe(vm.timestamp, vm.now + std::chrono::microseconds(2'000'000 * i / frames));
            }
        };
        observe_full_span(15);
        EXPECT_FALSE(vm.sample(0.98, 1.306, 11, 1200, 15, false, 22u));

        // Window 2: received_fps~10 (20 frames), decoded_fps~4.9 (10 frames), decode_ms=144.3ms (busy=70.3%),
        // excess=3.847s, frames_dropped += 37, full 2.0s RTP span -> MUST trigger decode_overloaded().
        std::get<InboundVideo>(vm.stream.media).frames_dropped += 37;
        observe_full_span(10);
        EXPECT_TRUE(vm.sample(1.406, 3.847, 10, 1000, 10, false, 20u));
    }

    TEST(ScreenPlayout, DetectsIsolatedSaturatedDropsOnNormalAndZeroPacketPaths) {
        // Flat excess=250ms (< 500ms severe threshold so growth branch cannot trigger),
        // decode_ms=45.5ms/frame (22 frames, busy=50%), frames_dropped > 0, full 2.0s RTP span.
        auto run_drop_only = [](uint64_t packets_delta) {
            DecodeLoad drops;
            EXPECT_FALSE(drops.sample(0.10, 0.01, 11, 1200, 22, true, 22u));
            auto& video = std::get<InboundVideo>(drops.stream.media);
            video.frames_dropped += 4;
            EXPECT_FALSE(drops.sample(1.00, 0.25, 11, packets_delta, 22, true, 22u));
            video.frames_dropped += 4;
            EXPECT_TRUE(drops.sample(1.00, 0.25, 11, packets_delta, 22, true, 22u));
        };
        run_drop_only(1200); // Normal reception path
        run_drop_only(0);    // Zero-packet backlog drain path
    }

    TEST(ScreenPlayout, SuppressesRecoveringDropsNetworkBurstKeepingPaceAndIdleDrops) {
        // 1) Recovering stream with a stray drop/window: excess shrinking 600 -> 300 ms, 50% busy -> false.
        DecodeLoad recovering;
        EXPECT_FALSE(recovering.sample(0.10, 0.01, 12, 1000, 24, true, 24u));
        auto& rec_video = std::get<InboundVideo>(recovering.stream.media);
        rec_video.frames_dropped += 1;
        EXPECT_FALSE(recovering.sample(1.00, 0.60, 12, 1000, 24, true, 24u));
        rec_video.frames_dropped += 1;
        EXPECT_FALSE(recovering.sample(1.00, 0.30, 12, 1000, 24, true, 24u));
        rec_video.frames_dropped += 1;
        EXPECT_FALSE(recovering.sample(1.00, 0.20, 12, 1000, 24, true, 24u));

        // 2) Queued network burst at 10 FPS (50 ms/frame = 50% busy, received_delta == decoded_delta == 20,
        // excess growing 1.0 -> 3.0 s) where decoder keeps pace with intake -> false.
        DecodeLoad burst;
        EXPECT_FALSE(burst.sample(0.10, 0.01, 10, 1000, 20, true, 20u));
        EXPECT_FALSE(burst.sample(1.00, 1.00, 10, 1000, 20, true, 20u));
        EXPECT_FALSE(burst.sample(1.00, 2.00, 10, 1000, 20, true, 20u));
        EXPECT_FALSE(burst.sample(1.00, 3.00, 10, 1000, 20, true, 20u));

        // 3) High-excess flat backlog with 40 ms/frame decode, 50% busy, and 0 drops (NOT growing) -> false.
        DecodeLoad flat;
        EXPECT_FALSE(flat.sample(0.10, 0.01, 25, 1000, 50, true, 50u));
        EXPECT_FALSE(flat.sample(1.00, 0.80, 12, 1000, 25, true, 30u));
        EXPECT_FALSE(flat.sample(1.00, 0.80, 12, 1000, 25, true, 30u));
        EXPECT_FALSE(flat.sample(1.00, 0.80, 12, 1000, 25, true, 30u));

        // 4) Network stall with frames_dropped increasing while decoder is idle (10% busy) -> false.
        DecodeLoad idle_drops;
        EXPECT_FALSE(idle_drops.sample(0.10, 0.01, 30, 1000, 60, true, 60u));
        for (int i = 0; i < 3; ++i) {
            std::get<InboundVideo>(idle_drops.stream.media).frames_dropped += 20;
            EXPECT_FALSE(idle_drops.sample(0.20, 2.0, 30, 1000, 20, true, 40u));
        }
    }

    TEST(ScreenPlayout, DetectsSevereLowLossDecoderDropsWithCappedJitterBuffer) {
        // Reproduce Windows viewer overload where WebRTC's frame dropper throws away ~76% of frames
        // and caps jitter buffer excess below 150 ms (283 ms -> 138 ms) with 0 packet loss and 0 NACKs.
        DecodeLoad win;
        EXPECT_FALSE(win.sample(0.10, 0.01, 20, 2000, 40, true, 40u));
        auto observe_full_span = [&](uint64_t frames) {
            for (uint64_t i = 1; i <= frames; ++i) {
                win.timestamp += static_cast<uint32_t>(kVideoRtpClockHz * 2 / frames);
                win.playout.observe(win.timestamp, win.now + std::chrono::microseconds(2'000'000 * i / frames));
            }
        };
        auto& video = std::get<InboundVideo>(win.stream.media);
        // Window 1: received~19.6 fps (39 frames), decoded~9.5 fps (19 frames), decode~48 ms (busy=46%),
        // dropped+=20 (51% drop ratio), excess=283 ms, lost=0, nacks=0.
        video.frames_dropped += 20;
        observe_full_span(19);
        EXPECT_FALSE(win.sample(0.92, 0.283, 20, 2000, 19, false, 39u));

        // Window 2: received~19.2 fps (38 frames), decoded~4.7 fps (9 frames), decode~149 ms (busy=69.7%),
        // dropped+=29 (76% drop ratio), excess drops to 138 ms (< 150 ms), lost=0, nacks=0 -> MUST trigger!
        video.frames_dropped += 29;
        observe_full_span(9);
        EXPECT_TRUE(win.sample(1.394, 0.138, 19, 2000, 9, false, 38u));

        // Suppress Path 3 when packet loss > 1% (5% loss causing frame drops at 50% busy).
        DecodeLoad high_loss;
        EXPECT_FALSE(high_loss.sample(0.10, 0.01, 20, 2000, 40, true, 40u));
        for (int i = 0; i < 3; ++i) {
            high_loss.stream.packets_lost += 105; // 105 / 2105 = 5% loss
            std::get<InboundVideo>(high_loss.stream.media).frames_dropped += 20;
            EXPECT_FALSE(high_loss.sample(1.00, 0.10, 20, 2000, 10, true, 30u));
        }

        // Suppress Path 3 during NACK storm (>= 8 NACKs/s, 0% loss, frame drops at 50% busy).
        DecodeLoad nack_storm;
        EXPECT_FALSE(nack_storm.sample(0.10, 0.01, 20, 2000, 40, true, 40u));
        for (int i = 0; i < 3; ++i) {
            nack_storm.stream.nack_count += 20; // 10 NACKs/s >= 8/s
            std::get<InboundVideo>(nack_storm.stream.media).frames_dropped += 20;
            EXPECT_FALSE(nack_storm.sample(1.00, 0.10, 20, 2000, 10, true, 30u));
        }

        // Suppress Path 3 on a single stray drop (dropped_delta == 1 < 2, even at 25% ratio).
        DecodeLoad stray_drop;
        EXPECT_FALSE(stray_drop.sample(0.10, 0.01, 2, 2000, 4, true, 4u));
        for (int i = 0; i < 3; ++i) {
            std::get<InboundVideo>(stray_drop.stream.media).frames_dropped += 1;
            EXPECT_FALSE(stray_drop.sample(1.00, 0.10, 2, 2000, 3, true, 4u));
        }

        // Suppress Path 3 when drop ratio is below 25% (2 / (2 + 18) = 10%) with excess < 150 ms.
        DecodeLoad low_drop_ratio;
        EXPECT_FALSE(low_drop_ratio.sample(0.10, 0.01, 10, 2000, 20, true, 20u));
        for (int i = 0; i < 3; ++i) {
            std::get<InboundVideo>(low_drop_ratio.stream.media).frames_dropped += 2;
            EXPECT_FALSE(low_drop_ratio.sample(1.00, 0.10, 10, 2000, 18, true, 20u));
        }

        // Suppress Path 3 when packets_lost_available is false (unknown packet loss) with excess < 150 ms.
        DecodeLoad unknown_loss;
        unknown_loss.stream.packets_lost_available = false;
        EXPECT_FALSE(unknown_loss.sample(0.10, 0.01, 20, 2000, 40, true, 40u));
        for (int i = 0; i < 3; ++i) {
            std::get<InboundVideo>(unknown_loss.stream.media).frames_dropped += 20;
            EXPECT_FALSE(unknown_loss.sample(1.00, 0.10, 20, 2000, 10, true, 30u));
        }

        // Suppress Path 3 when the NACK counter rolls over / decreases (4294967290 -> 14).
        DecodeLoad nack_rollback;
        nack_rollback.stream.nack_count = 4294967290u;
        EXPECT_FALSE(nack_rollback.sample(0.10, 0.01, 20, 2000, 40, true, 40u));
        std::get<InboundVideo>(nack_rollback.stream.media).frames_dropped += 20;
        EXPECT_FALSE(nack_rollback.sample(1.00, 0.10, 20, 2000, 10, true, 30u));
        nack_rollback.stream.nack_count = 14u;
        std::get<InboundVideo>(nack_rollback.stream.media).frames_dropped += 20;
        EXPECT_FALSE(nack_rollback.sample(1.00, 0.10, 20, 2000, 10, true, 30u));

        // Path 3 still triggers when NACK counts are genuinely unavailable (nack_count_available = false, 0% loss).
        DecodeLoad no_nack_stats;
        no_nack_stats.stream.nack_count_available = false;
        EXPECT_FALSE(no_nack_stats.sample(0.10, 0.01, 20, 2000, 40, true, 40u));
        std::get<InboundVideo>(no_nack_stats.stream.media).frames_dropped += 20;
        EXPECT_FALSE(no_nack_stats.sample(1.00, 0.10, 20, 2000, 10, true, 30u));
        std::get<InboundVideo>(no_nack_stats.stream.media).frames_dropped += 20;
        EXPECT_TRUE(no_nack_stats.sample(1.00, 0.10, 20, 2000, 10, true, 30u));
    }

    TEST(ScreenPlayout, DetectsHighFps1440pOverloadUnder35MsWhileKeeping1080p60OnHybrid) {
        auto observe_full_span = [](DecodeLoad& load, uint64_t frames) {
            for (uint64_t i = 1; i <= frames; ++i) {
                load.timestamp += static_cast<uint32_t>(kVideoRtpClockHz * 2 / frames);
                load.playout.observe(load.timestamp, load.now + std::chrono::microseconds(2'000'000 * i / frames));
            }
        };

        // 1) Real Windows 1440p60 capture: received=59.5 fps (119/2s), decoded=32..35 fps (64..70/2s),
        // decode=29 ms/frame (< 35 ms floor, but 174% of 16.7 ms 60 fps budget!), busy=96..98%,
        // buffer shrinks 6.0 s -> 3.66 s, 0% packet loss, 0 NACKs, full 2.0 s RTP span -> MUST trigger!
        DecodeLoad qhd_with_drops;
        EXPECT_FALSE(qhd_with_drops.sample(0.10, 0.01, 60, 4000, 120, true, 120u));
        std::get<InboundVideo>(qhd_with_drops.stream.media).frames_dropped += 56;
        observe_full_span(qhd_with_drops, 64);
        EXPECT_FALSE(qhd_with_drops.sample(1.92, 6.00, 60, 4000, 64, false, 120u));
        std::get<InboundVideo>(qhd_with_drops.stream.media).frames_dropped += 48;
        observe_full_span(qhd_with_drops, 70);
        EXPECT_TRUE(qhd_with_drops.sample(1.96, 3.66, 59, 4000, 70, false, 118u));

        // 2) Same 1440p60 capture even with frames_dropped == 0 (buffer holds backlog) -> MUST trigger via Path 1!
        DecodeLoad qhd_no_drops;
        EXPECT_FALSE(qhd_no_drops.sample(0.10, 0.01, 60, 4000, 120, true, 120u));
        observe_full_span(qhd_no_drops, 64);
        EXPECT_FALSE(qhd_no_drops.sample(1.92, 6.00, 60, 4000, 64, false, 120u));
        observe_full_span(qhd_no_drops, 70);
        EXPECT_TRUE(qhd_no_drops.sample(1.96, 3.66, 59, 4000, 70, false, 118u));

        // 3) Same 1440p60 capture with WebRTC frame dropper capping excess < 150 ms -> MUST trigger via Path 3!
        DecodeLoad qhd_capped;
        EXPECT_FALSE(qhd_capped.sample(0.10, 0.01, 60, 4000, 120, true, 120u));
        std::get<InboundVideo>(qhd_capped.stream.media).frames_dropped += 56;
        observe_full_span(qhd_capped, 64);
        EXPECT_FALSE(qhd_capped.sample(1.92, 0.12, 60, 4000, 64, false, 120u));
        std::get<InboundVideo>(qhd_capped.stream.media).frames_dropped += 48;
        observe_full_span(qhd_capped, 70);
        EXPECT_TRUE(qhd_capped.sample(1.96, 0.10, 59, 4000, 70, false, 118u));

        // 4) Real Windows 1080p60 capture: received=60 fps (120/2s), decoded=59.5 fps (119/2s),
        // decode=17 ms/frame (102% of budget < 125%), excess=272 ms, 1 stray drop -> MUST stay on Hybrid!
        DecodeLoad fhd60;
        EXPECT_FALSE(fhd60.sample(0.10, 0.01, 60, 4000, 120, true, 120u));
        for (int i = 0; i < 3; ++i) {
            std::get<InboundVideo>(fhd60.stream.media).frames_dropped += 1;
            observe_full_span(fhd60, 119);
            EXPECT_FALSE(fhd60.sample(2.023, 0.272, 60, 4000, 119, false, 120u));
        }

        // 5) High-FPS 29 ms/frame under 5% packet loss or 10 NACKs/s -> MUST NOT trigger rate_exceeded!
        DecodeLoad qhd_loss;
        EXPECT_FALSE(qhd_loss.sample(0.10, 0.01, 60, 4000, 120, true, 120u));
        for (int i = 0; i < 3; ++i) {
            qhd_loss.stream.packets_lost += 210; // ~5% loss
            std::get<InboundVideo>(qhd_loss.stream.media).frames_dropped += 50;
            observe_full_span(qhd_loss, 68);
            EXPECT_FALSE(qhd_loss.sample(1.95, 3.50, 60, 4000, 68, false, 120u));
        }

        DecodeLoad qhd_nacks;
        EXPECT_FALSE(qhd_nacks.sample(0.10, 0.01, 60, 4000, 120, true, 120u));
        for (int i = 0; i < 3; ++i) {
            qhd_nacks.stream.nack_count += 20; // 10 NACKs/s >= 8/s
            std::get<InboundVideo>(qhd_nacks.stream.media).frames_dropped += 50;
            observe_full_span(qhd_nacks, 68);
            EXPECT_FALSE(qhd_nacks.sample(1.95, 3.50, 60, 4000, 68, false, 120u));
        }
    }

    struct ScreenRepair {
        InboundRtpStream stream = screen(120);
        ScreenPlayout playout;
        ScreenPlayout::Clock::time_point now{};
        uint32_t timestamp = 0;
        int received = 3480;
        int lost = 22;
        int nacks = 22;

        ScreenRepair() {
            stream.jitter_seconds = 0.002;
            std::get<InboundVideo>(stream.media).freeze_stats_available = true;
            (void) playout.update(&stream, 0.008, now);
            playout.observe(timestamp, now);
        }

        auto sample(std::chrono::milliseconds slowest = 14ms,
                    std::optional<double> rtt = 0.008,
                    int fps = 120,
                    std::chrono::milliseconds another = 0ms) {
            for (int i = 1; i <= 2 * fps; ++i) {
                timestamp += kVideoRtpClockHz / fps;
                auto assembly = std::min(slowest, 4ms);
                if (i == 30)
                    assembly = slowest;
                if (i == 90 && another > 0ms)
                    assembly = another;
                playout.observe(timestamp, now + std::chrono::microseconds(1'000'000 * i / fps), assembly);
            }
            now += 2s;
            stream.packets_received += received;
            stream.packets_lost += lost;
            stream.nack_count += nacks;
            return playout.update(&stream, rtt, now);
        }
    };

    TEST(ScreenPlayout, FastRepairsKeepRoomForAnotherRetry) {
        ScreenRepair fast;
        EXPECT_EQ(fast.sample(), 54ms);
        EXPECT_EQ(fast.sample(34ms), 57ms);
        EXPECT_EQ(fast.sample(40ms), 60ms);
        EXPECT_EQ(fast.sample(), 60ms);
        EXPECT_EQ(fast.sample(), 60ms);
        EXPECT_EQ(fast.sample(), 56ms);
        EXPECT_EQ(fast.sample(), 54ms);
    }

    TEST(ScreenPlayout, RepeatedSlowRepairsWithShortRttProtectTheNextFrames) {
        ScreenRepair repair;
        std::get<InboundVideo>(repair.stream.media).frames_per_second = 60;
        // The ICE RTT is 7 ms, but the second retransmission can take a full NACK retry interval.
        EXPECT_EQ(repair.sample(110ms, 0.007, 60), 60ms);
        for (int i = 0; i < 6; ++i) {
            const auto before = repair.playout.delay();
            const auto delay = repair.sample(205ms, 0.007, 60, 100ms);
            EXPECT_GE(delay, before);
            EXPECT_LE(delay - before, 17ms);
        }
        EXPECT_EQ(repair.playout.delay(), 115ms);
        EXPECT_EQ(repair.sample(100ms, 0.007, 60, 205ms), 115ms);
        EXPECT_EQ(repair.sample(14ms, 0.007, 60), 115ms);
        for (int i = 0; i < 20; ++i) (void) repair.sample(14ms, 0.007, 60);
        EXPECT_EQ(repair.playout.delay(), 54ms);
    }

    TEST(ScreenPlayout, SlowRepairsDoNotStackWithTheInitialIncreaseAndCleanDeliveryRecovers) {
        for (const int fps : {60, 240}) {
            ScreenRepair repair;
            std::get<InboundVideo>(repair.stream.media).frames_per_second = fps;
            repair.received = 2128;
            repair.lost = repair.nacks = 0;
            const auto stable = fps == 60 ? 17ms : 15ms;
            EXPECT_EQ(repair.sample(4ms, 0.007, fps), stable);
            repair.lost = 6;
            repair.nacks = 15;
            EXPECT_EQ(repair.sample(205ms, 0.007, fps, 105ms), 35ms);
            for (int i = 0; i < 24; ++i) {
                const auto before = repair.playout.delay();
                const auto after = repair.sample(205ms, 0.007, fps, 105ms);
                EXPECT_GE(after, before);
                EXPECT_LE(after - before, 1000ms / fps);
            }
            EXPECT_GE(repair.playout.delay(), 117ms);
            EXPECT_LE(repair.playout.delay(), 120ms);
            repair.lost = repair.nacks = 0;
            const auto high = repair.playout.delay();
            EXPECT_EQ(repair.sample(4ms, 0.007, fps), high);
            for (int i = 0; i < (fps == 60 ? 11 : 53); ++i) {
                const auto before = repair.playout.delay();
                const auto after = repair.sample(4ms, 0.007, fps);
                EXPECT_LE(after, before);
                EXPECT_LE(before - after, fps == 60 ? 10ms : 2ms);
            }
            EXPECT_EQ(repair.playout.delay(), stable);
        }
    }

    TEST(ScreenPlayout, RepairReserveIsBoundedAndNeedsRetransmissions) {
        ScreenRepair repair;
        for (int i = 0; i < 20; ++i) (void) repair.sample(250ms, 0.007, 144, 250ms);
        EXPECT_EQ(repair.playout.delay(), 120ms);
        repair.stream.id = "new";
        EXPECT_EQ(repair.sample(14ms, 0.007, 144), 0ms);
        EXPECT_EQ(repair.sample(14ms, 0.007, 144), 54ms);

        ScreenRepair missing;
        missing.stream.nack_count_available = false;
        for (int i = 0; i < 5; ++i) EXPECT_EQ(missing.sample(200ms, 0.007, 60, 100ms), 60ms);
    }

    TEST(ScreenPlayout, FastRepairRespectsShortRtpIntervalsEvenWhenTheReportedFpsIsLower) {
        ScreenRepair fast;
        EXPECT_EQ(fast.sample(40ms, 0.008, 240), 60ms);
        EXPECT_EQ(fast.sample(14ms, 0.008, 240), 60ms);
        EXPECT_EQ(fast.sample(14ms, 0.008, 240), 60ms);
        EXPECT_EQ(fast.sample(14ms, 0.008, 240), 58ms);
        EXPECT_EQ(fast.sample(14ms, 0.008, 240), 56ms);
        EXPECT_EQ(fast.sample(14ms, 0.008, 240), 54ms);
    }

    TEST(ScreenPlayout, FastRepairRequiresMeasuredDeliveryAndBoundedLoss) {
        EXPECT_EQ(ScreenRepair{}.sample(0ms), 60ms);
        EXPECT_EQ(ScreenRepair{}.sample(14ms, std::nullopt), 60ms);
        ScreenRepair missing;
        missing.stream.nack_count_available = false;
        EXPECT_EQ(missing.sample(), 60ms);
        ScreenRepair loss;
        loss.stream.packets_lost += 20;
        EXPECT_EQ(loss.sample(), 60ms);
        ScreenRepair nacks;
        nacks.stream.nack_count += 20;
        EXPECT_EQ(nacks.sample(), 60ms);
    }

    TEST(ScreenPlayout, DroppedOrFrozenFramesRestoreTheReserveEvenWithFastAssembly) {
        ScreenRepair dropped;
        EXPECT_EQ(dropped.sample(), 54ms);
        ++std::get<InboundVideo>(dropped.stream.media).frames_dropped;
        EXPECT_EQ(dropped.sample(), 60ms);
        ScreenRepair frozen;
        EXPECT_EQ(frozen.sample(), 54ms);
        ++std::get<InboundVideo>(frozen.stream.media).freeze_count;
        EXPECT_EQ(frozen.sample(), 60ms);
    }

    TEST(ScreenPlayout, FollowsSourceRtpAcrossWrapAtEverySupportedRate) {
        for (const int fps : stream_defaults::kScreenFrameRates) {
            SCOPED_TRACE(fps);
            auto stream = screen(30);
            ScreenPlayout playout;
            const ScreenPlayout::Clock::time_point start{};
            EXPECT_EQ(playout.update(&stream, 0.055, start), 0ms);
            for (int i = 0; i <= 2 * fps; ++i) {
                const auto ticks = static_cast<uint32_t>(i * kVideoRtpClockHz / fps);
                playout.observe(UINT32_MAX - 900 + ticks, start + std::chrono::microseconds(1'000'000 * i / fps));
            }
            stream.packets_received = 1300;
            stream.packets_lost = 8;
            const auto delay = playout.update(&stream, 0.055, start + 2s);
            EXPECT_GE(delay, 60ms);
            EXPECT_LE(delay, 80ms);
            if (fps == 60)
                EXPECT_EQ(delay, 72ms);
            if (fps == 120)
                EXPECT_EQ(delay, 63ms);
            if (fps == 240)
                EXPECT_EQ(delay, 60ms);
        }
    }

    TEST(ScreenPlayout, RespondsToLossImmediatelyAndRecoversGradually) {
        auto stream = screen();
        ScreenPlayout playout;
        ScreenPlayout::Clock::time_point now{};
        EXPECT_EQ(playout.update(&stream, 0.055, now), 0ms);
        const auto sample = [&](int lost, double rtt = 0.055) {
            stream.packets_received += 1200;
            stream.packets_lost += lost;
            now += 2s;
            return playout.update(&stream, rtt, now);
        };
        EXPECT_EQ(sample(0), 17ms);
        EXPECT_EQ(sample(3), 44ms);
        EXPECT_EQ(sample(10, 0.250), 80ms);
        EXPECT_EQ(sample(-3), 80ms);
        EXPECT_EQ(sample(0), 70ms);
        EXPECT_EQ(sample(0), 60ms);
        for (int i = 0; i < 6; ++i) (void) sample(0);
        EXPECT_EQ(playout.delay(), 17ms);
    }

    TEST(ScreenPlayout, RecoveryPreservesRenderOrderThroughTheLastStepAtEverySupportedRate) {
        for (const int fps : stream_defaults::kScreenFrameRates) {
            SCOPED_TRACE(fps);
            auto stream = screen(fps);
            ScreenPlayout playout;
            ScreenPlayout::Clock::time_point now{};
            (void) playout.update(&stream, 0.008, now);
            stream.packets_received = 1000;
            stream.packets_lost = 10;
            now += 2s;
            auto delay = playout.update(&stream, 0.008, now);
            ASSERT_GE(delay, 60ms);
            const auto stable = fps < 60 ? 25ms : fps == 60 ? 17ms : 15ms;
            const auto frame = std::chrono::microseconds(1'000'000 / fps);
            for (int i = 0; i < 30 && delay > stable; ++i) {
                const auto previous = delay;
                stream.packets_received += 1000;
                now += 2s;
                delay = playout.update(&stream, 0.008, now);
                // A new render deadline must still follow the preceding frame after rounding to ms.
                EXPECT_GT(frame + delay, previous + 1ms);
                EXPECT_LE(previous - delay, 10ms);
                ASSERT_GE(delay, stable);
            }
            EXPECT_EQ(delay, stable);
        }
    }

    TEST(ScreenPlayout, SparseFramesDoNotHideFastRtpCadenceDuringRecovery) {
        auto stream = screen(60);
        ScreenPlayout playout;
        const ScreenPlayout::Clock::time_point start{};
        (void) playout.update(&stream, 0.008, start);
        stream.packets_received = 1000;
        stream.packets_lost = 10;
        ASSERT_EQ(playout.update(&stream, 0.008, start + 2s), 60ms);
        // One 144 FPS interval followed by a gap. Neither the average nor the snapshot captures the short interval.
        playout.observe(0, start + 3s);
        playout.observe(625, start + 3s + 7ms);
        playout.observe(6250, start + 3s + 70ms);
        stream.packets_received += 1000;
        EXPECT_EQ(playout.update(&stream, 0.008, start + 6s), 56ms);

        std::get<InboundVideo>(stream.media).frames_per_second = std::numeric_limits<double>::quiet_NaN();
        stream.packets_received += 1000;
        EXPECT_EQ(playout.update(&stream, 0.008, start + 8s), 54ms);
    }

    TEST(ScreenPlayout, OnlyNewInterruptionsOnAnImpairedPathExtendTheHold) {
        auto stream = screen();
        auto& video = std::get<InboundVideo>(stream.media);
        video.freeze_stats_available = true;
        ScreenPlayout playout;
        ScreenPlayout::Clock::time_point now{};
        (void) playout.update(&stream, 0.008, now);
        const auto sample = [&](int lost) {
            stream.packets_received += 1000;
            stream.packets_lost += lost;
            now += 2s;
            return playout.update(&stream, 0.008, now);
        };
        EXPECT_EQ(sample(10), 60ms);
        EXPECT_EQ(sample(3), 60ms);
        ++video.freeze_count;
        EXPECT_EQ(sample(3), 60ms);
        EXPECT_EQ(sample(3), 60ms);
        EXPECT_EQ(sample(3), 50ms);
        video.freeze_count = 0;
        EXPECT_EQ(sample(3), 40ms);
        ++video.frames_dropped;
        EXPECT_EQ(sample(0), 30ms);
    }

    TEST(ScreenPlayout, ANewBurstRestoresTheUnstableFloorEvenInsideTheDeadband) {
        auto stream = screen(120);
        ScreenPlayout playout;
        const ScreenPlayout::Clock::time_point start{};
        (void) playout.update(&stream, 0.055, start);
        stream.packets_received = 1000;
        stream.packets_lost = 10;
        EXPECT_EQ(playout.update(&stream, 0.055, start + 2s), 63ms);
        stream.packets_received += 1000;
        EXPECT_EQ(playout.update(&stream, 0.055, start + 6s), 58ms);
        stream.packets_received += 1000;
        stream.packets_lost += 10;
        EXPECT_EQ(playout.update(&stream, 0.025, start + 8s), 60ms);
    }

    TEST(ScreenPlayout, DistinguishesUnsteadyDeliveryFromSourcePauses) {
        const auto measure = [](bool delayed, bool loss) {
            ScreenPlayout playout;
            auto stream = screen(120);
            ScreenPlayout::Clock::time_point now{};
            (void) playout.update(&stream, 0.055, now);
            for (int i = 0; i < 100; ++i) {
                const auto timestamp = 1500u * i;
                playout.observe(timestamp,
                                now + std::chrono::microseconds(i * 1'000'000 / 60) + (delayed && i % 2 ? 12ms : 0ms));
            }
            // A static-screen heartbeat, duplicate or restart isn't a missed video deadline.
            playout.observe(99 * 1500 + 9000, now + 1750ms);
            playout.observe(99 * 1500 + 9000, now + 1800ms);
            playout.observe(0, now + 1850ms);
            stream.packets_received = 1200;
            stream.packets_lost = loss ? 3 : 0;
            return playout.update(&stream, 0.055, now + 2s);
        };
        EXPECT_EQ(measure(false, true), 44ms);
        EXPECT_EQ(measure(true, true), 72ms);
        EXPECT_EQ(measure(true, false), 17ms);
    }

    TEST(ScreenPlayout, UsesJitterOrRetransmissionsWhenLossIsUnavailable) {
        auto stream = screen(240);
        stream.packets_lost_available = false;
        ScreenPlayout playout;
        const ScreenPlayout::Clock::time_point start{};
        (void) playout.update(&stream, std::nullopt, start);
        stream.jitter_seconds = 0.021;
        stream.packets_received = 100;
        EXPECT_EQ(playout.update(&stream, std::nullopt, start + 2s), 60ms);
        stream.jitter_seconds = 0;
        stream.packets_received += 100;
        stream.nack_count += 20;
        EXPECT_EQ(playout.update(&stream, 0.095, start + 4s), 80ms);
    }

    TEST(ScreenPlayout, ShortGapsKeepTheFloorButCannotRefreshTheBaseline) {
        auto stream = screen();
        ScreenPlayout playout;
        const ScreenPlayout::Clock::time_point start{};
        (void) playout.update(&stream, 0.055, start);
        stream.packets_received = 100;
        stream.packets_lost = 5;
        EXPECT_EQ(playout.update(&stream, 0.055, start + 2s), 72ms);
        EXPECT_EQ(playout.update(nullptr, std::nullopt, start + 4s), 72ms);
        EXPECT_EQ(playout.update(&stream, 0.055, start + 6s), 72ms);
        EXPECT_EQ(playout.update(&stream, 0.055, start + 8s), 0ms);
    }

    TEST(ScreenPlayout, ClearsOnNewStreamCounterResetAndStaleReports) {
        auto stream = screen();
        ScreenPlayout playout;
        const ScreenPlayout::Clock::time_point start{};
        (void) playout.update(&stream, 0.055, start);
        stream.packets_received = 100;
        stream.packets_lost = 5;
        EXPECT_EQ(playout.update(&stream, 0.055, start + 2s), 72ms);
        EXPECT_EQ(playout.update(&stream, 0.055, start + 2100ms), 72ms);
        EXPECT_EQ(playout.update(&stream, 0.055, start + 4s), 72ms);
        stream.packets_received = 10;
        EXPECT_EQ(playout.update(&stream, 0.055, start + 6s), 0ms);
        stream.packets_received = 30;
        stream.packets_lost += 5;
        stream.id = "new";
        EXPECT_EQ(playout.update(&stream, 0.055, start + 8s), 0ms);
        stream.packets_received = 60;
        EXPECT_EQ(playout.update(&stream, 0.055, start + 16s), 0ms);
        stream.packets_received = 90;
        stream.jitter_seconds = std::numeric_limits<double>::quiet_NaN();
        EXPECT_EQ(playout.update(&stream, 0.055, start + 18s), 17ms);
        EXPECT_EQ(playout.update(nullptr, std::nullopt, start + 20s), 17ms);
        stream.media = InboundAudio{};
        EXPECT_EQ(playout.update(&stream, 0.055, start + 22s), 0ms);
    }
} // namespace
