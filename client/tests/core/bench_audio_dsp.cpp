#include "media/audio/denoisers/rnnoise/denoiser.hpp"
#include "media/audio/devices/sysaudio_adm.hpp"
#include "media/audio/microphone/echo_reference.hpp"
#include "media/audio/microphone/processor.hpp"
#include "media/audio/microphone/voice_processing.hpp"
#include "media/media_config.hpp"
#include "media/runtime_internal.hpp"

#include "environment.hpp"
#include "media_generators.hpp"

#include "api/audio/audio_device_defines.h"
#include "api/audio/builtin_audio_processing_builder.h"
#include "api/audio_codecs/opus/audio_decoder_opus.h"
#include "api/audio_codecs/opus/audio_encoder_opus.h"
#include "api/environment/environment_factory.h"
#include "modules/audio_coding/codecs/opus/audio_encoder_opus.h"
#ifndef WEBRTC_APM_DEBUG_DUMP
#define WEBRTC_APM_DEBUG_DUMP 0
#endif
#include "modules/audio_processing/aec3/echo_canceller3.h"
#include "modules/audio_processing/audio_buffer.h"
#include "rtc_base/buffer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
    using Clock = std::chrono::steady_clock;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    constexpr int kRate = kSampleRateHz;
    constexpr size_t kFrame10ms = kFramesPer10ms;
    constexpr int kRounds = 7;

    struct Stats {
        double median_ns = 0.0;
        double p95_ns = 0.0;
        double p99_ns = 0.0;
        double max_ns = 0.0;
        double min_ns = 0.0;
        double mean_ns = 0.0;
    };

    Stats summarize(std::vector<double> samples_ns) {
        std::ranges::sort(samples_ns);
        const size_t n = samples_ns.size();
        const double median = (n % 2 == 1) ? samples_ns[n / 2] : 0.5 * (samples_ns[n / 2 - 1] + samples_ns[n / 2]);
        const size_t p95_idx = std::min(n - 1, static_cast<size_t>(std::ceil(0.95 * static_cast<double>(n))) - 1);
        const size_t p99_idx = std::min(n - 1, static_cast<size_t>(std::ceil(0.99 * static_cast<double>(n))) - 1);
        double sum = 0.0;
        for (double v : samples_ns) {
            sum += v;
        }
        return Stats{
            .median_ns = median,
            .p95_ns = samples_ns[p95_idx],
            .p99_ns = samples_ns[p99_idx],
            .max_ns = samples_ns.back(),
            .min_ns = samples_ns.front(),
            .mean_ns = sum / static_cast<double>(n),
        };
    }

    template<typename Setup, typename Step>
    void run_bench(std::string_view name,
                   double frame_budget_ms,
                   int warmup_frames,
                   int measure_frames,
                   Setup&& setup,
                   Step&& step,
                   std::string_view extra_note = {}) {
        std::vector<double> round_ns_per_frame;
        round_ns_per_frame.reserve(kRounds);
        std::vector<double> per_frame_ns;
        per_frame_ns.reserve(static_cast<size_t>(kRounds) * static_cast<size_t>(measure_frames));

        volatile uint64_t sink = 0;

        for (int r = 0; r < kRounds; ++r) {
            auto state = setup();
            for (int f = 0; f < warmup_frames; ++f) {
                sink ^= step(state, f);
            }
            // Measure whole-round throughput cleanly without per-frame clock calls inside the loop.
            const auto t0 = Clock::now();
            for (int f = 0; f < measure_frames; ++f) {
                sink ^= step(state, warmup_frames + f);
            }
            const auto t1 = Clock::now();
            const double total_ns =
                static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            round_ns_per_frame.push_back(total_ns / static_cast<double>(measure_frames));

            // Separate per-frame pass for p95/p99/max distribution (for slower kernels; capped to 1000/round).
            const int sample_frames = std::min(measure_frames, 1000);
            for (int f = 0; f < sample_frames; ++f) {
                const auto ft0 = Clock::now();
                sink ^= step(state, warmup_frames + measure_frames + f);
                const auto ft1 = Clock::now();
                per_frame_ns.push_back(
                    static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(ft1 - ft0).count()));
            }
        }

        const auto round_stats = summarize(round_ns_per_frame);
        const auto frame_stats = summarize(per_frame_ns);
        const double pct_budget = (round_stats.median_ns / (frame_budget_ms * 1e6)) * 100.0;
        std::printf("%-44.*s | rmed=%8.2f us/f (%8.0f ns) | fp50=%7.2f fp95=%7.2f us | budget=%5.2f%%",
                    static_cast<int>(name.size()),
                    name.data(),
                    round_stats.median_ns / 1000.0,
                    round_stats.median_ns,
                    frame_stats.median_ns / 1000.0,
                    frame_stats.p95_ns / 1000.0,
                    pct_budget);
        if (!extra_note.empty()) {
            std::printf(" | %.*s", static_cast<int>(extra_note.size()), extra_note.data());
        }
        std::printf("\n");
        (void) sink;
    }

    // Pre-generate deterministic audio corpora so RNG/sine generation is not in the measured loop.
    struct Corpus {
        static constexpr size_t kCount = 256;
        std::vector<std::array<int16_t, kFrame10ms>> speech_s16;
        std::vector<std::array<int16_t, kFrame10ms>> noisy_speech_s16;
        std::vector<std::array<int16_t, kFrame10ms>> room_noise_s16;
        std::vector<std::array<int16_t, kFrame10ms>> silence_s16;
        std::vector<EchoReference::Frame> loopback_stereo_s16;
        std::vector<std::array<int16_t, kFrame10ms>> speech_plus_echo_s16;

        Corpus() {
            speech_s16.resize(kCount);
            noisy_speech_s16.resize(kCount);
            room_noise_s16.resize(kCount);
            silence_s16.resize(kCount);
            loopback_stereo_s16.resize(kCount);
            speech_plus_echo_s16.resize(kCount);

            test_util::VoicedSource voice;
            test_util::NoisySpeech noisy(-35.0, 8000.0);
            test_util::NoiseSource room(42);
            test_util::NoiseSource playback(7);

            for (size_t i = 0; i < kCount; ++i) {
                const auto v = voice.frame(8000.0, kRate);
                const auto ns = noisy();
                const auto rn = room.frame(-40.0, kRate);
                const auto pb = playback.frame(-18.0, kRate);
                std::copy_n(v.begin(), kFrame10ms, speech_s16[i].begin());
                std::copy_n(ns.begin(), kFrame10ms, noisy_speech_s16[i].begin());
                std::copy_n(rn.begin(), kFrame10ms, room_noise_s16[i].begin());
                silence_s16[i].fill(0);
                for (size_t s = 0; s < kFrame10ms; ++s) {
                    loopback_stereo_s16[i][2 * s] = pb[s];
                    loopback_stereo_s16[i][2 * s + 1] = pb[s];
                    const int32_t mixed = static_cast<int32_t>(v[s]) + static_cast<int32_t>(pb[s]) / 5;
                    speech_plus_echo_s16[i][s] = static_cast<int16_t>(std::clamp(mixed, -32768, 32767));
                }
            }
        }
    };

    // -----------------------------------------------------------------------
    // Part A: EchoControl (EchoCanceller3 + EchoReference)
    // -----------------------------------------------------------------------
    void bench_echo_control(const Corpus& corpus) {
        std::printf("\n=== Part A: EchoControl (EchoCanceller3 + EchoReference, 48kHz 10ms) ===\n");

        const webrtc::StreamConfig mono_cfg(kRate, 1);
        const webrtc::StreamConfig stereo_cfg(kRate, 2);

        struct EchoState {
            std::shared_ptr<EchoReference> ref;
            std::shared_ptr<MicrophoneMonitor> monitor;
            webrtc::scoped_refptr<webrtc::AudioProcessing> apm;
            std::array<int16_t, kFrame10ms> out{};
            std::array<int16_t, kFrame10ms * 2> render_buf{};
        };

        auto make_echo_apm =
            [&](bool enabled, bool muted, bool with_mic_processor, NoiseSuppression ns, bool agc = false) {
                EchoState st;
                st.ref = std::make_shared<EchoReference>();
                st.ref->set_enabled(enabled);
                st.ref->set_muted(muted);
                webrtc::AudioProcessing::Config cfg;
                cfg.pipeline.maximum_internal_processing_rate = kRate;
                cfg.echo_canceller.enabled = enabled;
                cfg.high_pass_filter.enabled = true;
                cfg.gain_controller1.enabled = agc;
                cfg.gain_controller1.mode = webrtc::AudioProcessing::Config::GainController1::kAdaptiveAnalog;
                cfg.noise_suppression.enabled = (ns == NoiseSuppression::WebRtc);
                webrtc::BuiltinAudioProcessingBuilder builder(cfg);
                builder.SetEchoControlFactory(make_echo_control_factory(st.ref, true));
                if (with_mic_processor) {
                    st.monitor = std::make_shared<MicrophoneMonitor>();
                    st.monitor->set_noise_suppression(ns);
                    st.monitor->set_threshold(std::nullopt);
                    builder.SetCapturePostProcessing(make_microphone_processor(st.monitor));
                }
                st.apm = builder.Build(webrtc::CreateEnvironment());
                return st;
            };

        // 1. Active speech + stereo loopback + native render call
        run_bench(
            "echo_active_speech_loopback",
            10.0,
            100,
            400,
            [&] { return make_echo_apm(true, false, false, NoiseSuppression::Off); },
            [&](EchoState& st, int f) -> uint64_t {
                const size_t idx = static_cast<size_t>(f) % Corpus::kCount;
                (void) st.ref->submit(corpus.loopback_stereo_s16[idx]);
                st.render_buf = corpus.loopback_stereo_s16[idx];
                (void) st.apm->ProcessReverseStream(st.render_buf.data(), stereo_cfg, stereo_cfg, st.render_buf.data());
                (void) st.apm->set_stream_delay_ms(0);
                (void)
                    st.apm->ProcessStream(corpus.speech_plus_echo_s16[idx].data(), mono_cfg, mono_cfg, st.out.data());
                return static_cast<uint64_t>(static_cast<uint16_t>(st.out[0]));
            });

        // 2. Muted mic + stereo loopback (EchoControl alone, sustained mute >= 1s)
        run_bench(
            "echo_muted_mic_loopback",
            10.0,
            150,
            400,
            [&] { return make_echo_apm(true, true, false, NoiseSuppression::Off); },
            [&](EchoState& st, int f) -> uint64_t {
                const size_t idx = static_cast<size_t>(f) % Corpus::kCount;
                (void) st.ref->submit(corpus.loopback_stereo_s16[idx]);
                st.render_buf = corpus.loopback_stereo_s16[idx];
                (void) st.apm->ProcessReverseStream(st.render_buf.data(), stereo_cfg, stereo_cfg, st.render_buf.data());
                (void) st.apm->set_stream_delay_ms(0);
                (void)
                    st.apm->ProcessStream(corpus.speech_plus_echo_s16[idx].data(), mono_cfg, mono_cfg, st.out.data());
                return static_cast<uint64_t>(static_cast<uint16_t>(st.out[0]));
            });

        // 3. Muted mic + stereo loopback + full MicrophoneProcessor (RNNoise + auto-VAD + AGC1, production settings)
        run_bench(
            "echo_muted_full_apm_rnnoise_agc",
            10.0,
            150,
            400,
            [&] { return make_echo_apm(true, true, true, NoiseSuppression::Rnnoise, true); },
            [&](EchoState& st, int f) -> uint64_t {
                const size_t idx = static_cast<size_t>(f) % Corpus::kCount;
                (void) st.ref->submit(corpus.loopback_stereo_s16[idx]);
                st.render_buf = corpus.loopback_stereo_s16[idx];
                (void) st.apm->ProcessReverseStream(st.render_buf.data(), stereo_cfg, stereo_cfg, st.render_buf.data());
                st.apm->set_stream_analog_level(128);
                (void) st.apm->set_stream_delay_ms(0);
                (void)
                    st.apm->ProcessStream(corpus.speech_plus_echo_s16[idx].data(), mono_cfg, mono_cfg, st.out.data());
                return static_cast<uint64_t>(static_cast<uint16_t>(st.out[0]));
            });

        // 3b. Active speech + stereo loopback + full MicrophoneProcessor (RNNoise + auto-VAD + AGC1, production settings)
        run_bench(
            "echo_active_full_apm_rnnoise_agc",
            10.0,
            150,
            400,
            [&] { return make_echo_apm(true, false, true, NoiseSuppression::Rnnoise, true); },
            [&](EchoState& st, int f) -> uint64_t {
                const size_t idx = static_cast<size_t>(f) % Corpus::kCount;
                (void) st.ref->submit(corpus.loopback_stereo_s16[idx]);
                st.render_buf = corpus.loopback_stereo_s16[idx];
                (void) st.apm->ProcessReverseStream(st.render_buf.data(), stereo_cfg, stereo_cfg, st.render_buf.data());
                st.apm->set_stream_analog_level(128);
                (void) st.apm->set_stream_delay_ms(0);
                (void)
                    st.apm->ProcessStream(corpus.speech_plus_echo_s16[idx].data(), mono_cfg, mono_cfg, st.out.data());
                return static_cast<uint64_t>(static_cast<uint16_t>(st.out[0]));
            });

        // 4. Silent native render + active speech (no loopback -> Source::Native)
        run_bench(
            "echo_silent_native_render_speech",
            10.0,
            100,
            400,
            [&] { return make_echo_apm(true, false, false, NoiseSuppression::Off); },
            [&](EchoState& st, int f) -> uint64_t {
                const size_t idx = static_cast<size_t>(f) % Corpus::kCount;
                st.render_buf.fill(0);
                (void) st.apm->ProcessReverseStream(st.render_buf.data(), stereo_cfg, stereo_cfg, st.render_buf.data());
                (void) st.apm->set_stream_delay_ms(0);
                (void) st.apm->ProcessStream(corpus.speech_s16[idx].data(), mono_cfg, mono_cfg, st.out.data());
                return static_cast<uint64_t>(static_cast<uint16_t>(st.out[0]));
            });

        // 5. Native ProcessReverseStream overhead alone when Loopback is active
        run_bench(
            "echo_native_render_during_loopback",
            10.0,
            50,
            1000,
            [&] {
                auto st = make_echo_apm(true, false, false, NoiseSuppression::Off);
                // Put EchoControl into Source::Loopback state.
                (void) st.ref->submit(corpus.loopback_stereo_s16[0]);
                (void) st.apm->ProcessStream(corpus.speech_s16[0].data(), mono_cfg, mono_cfg, st.out.data());
                return st;
            },
            [&](EchoState& st, int f) -> uint64_t {
                const size_t idx = static_cast<size_t>(f) % Corpus::kCount;
                st.render_buf = corpus.loopback_stereo_s16[idx];
                (void) st.apm->ProcessReverseStream(st.render_buf.data(), stereo_cfg, stereo_cfg, st.render_buf.data());
                return static_cast<uint64_t>(static_cast<uint16_t>(st.render_buf[0]));
            });

        // 5b. Direct EchoControl::AnalyzeRender isolated overhead during Loopback
        run_bench(
            "echo_direct_analyze_render_loopback",
            10.0,
            200,
            10000,
            [&] {
                struct DirectState {
                    std::shared_ptr<EchoReference> ref;
                    std::unique_ptr<webrtc::EchoControl> ctrl;
                    std::unique_ptr<webrtc::AudioBuffer> render;
                    std::unique_ptr<webrtc::AudioBuffer> capture;
                };
                DirectState ds;
                ds.ref = std::make_shared<EchoReference>();
                auto factory = make_echo_control_factory(ds.ref, true);
                ds.ctrl = factory->Create(webrtc::CreateEnvironment(), kRate, 2, 1);
                ds.render = std::make_unique<webrtc::AudioBuffer>(kRate, 2, kRate, 2, kRate, 2);
                ds.capture = std::make_unique<webrtc::AudioBuffer>(kRate, 1, kRate, 1, kRate, 1);
                ds.render->CopyFrom(corpus.loopback_stereo_s16[0].data(), stereo_cfg);
                (void) ds.ref->submit(corpus.loopback_stereo_s16[0]);
                ds.ctrl->AnalyzeCapture(ds.capture.get());
                return ds;
            },
            [&](auto& ds, int) -> uint64_t {
                ds.ctrl->AnalyzeRender(ds.render.get());
                return static_cast<uint64_t>(ds.render->channels_const()[0][0] != 0.0f);
            });

        // 6. Echo cancellation disabled (pass-through baseline)
        run_bench(
            "echo_disabled_speech",
            10.0,
            50,
            400,
            [&] { return make_echo_apm(false, false, false, NoiseSuppression::Off); },
            [&](EchoState& st, int f) -> uint64_t {
                const size_t idx = static_cast<size_t>(f) % Corpus::kCount;
                (void) st.apm->ProcessStream(corpus.speech_s16[idx].data(), mono_cfg, mono_cfg, st.out.data());
                return static_cast<uint64_t>(static_cast<uint16_t>(st.out[0]));
            });
    }

    // -----------------------------------------------------------------------
    // Part B: MicrophoneProcessor + RNNoise + WebRTC VAD
    // -----------------------------------------------------------------------
    void bench_microphone_processor(const Corpus& corpus) {
        std::printf("\n=== Part B: MicrophoneProcessor + RNNoise + WebRTC VAD (48kHz mono 10ms) ===\n");

        struct MicState {
            std::shared_ptr<MicrophoneMonitor> monitor;
            std::unique_ptr<webrtc::CustomProcessing> proc;
            std::unique_ptr<webrtc::AudioBuffer> buf;
        };

        auto make_mic = [](NoiseSuppression mode, std::optional<float> threshold) {
            MicState st;
            st.monitor = std::make_shared<MicrophoneMonitor>();
            st.monitor->set_noise_suppression(mode);
            st.monitor->set_threshold(threshold);
            st.proc = make_microphone_processor(st.monitor);
            st.proc->Initialize(kRate, 1);
            st.buf = std::make_unique<webrtc::AudioBuffer>(kRate, 1, kRate, 1, kRate, 1);
            return st;
        };

        auto feed = [&](MicState& st, const std::array<int16_t, kFrame10ms>& frame) -> uint64_t {
            float* ch = st.buf->channels()[0];
            for (size_t i = 0; i < kFrame10ms; ++i) {
                ch[i] = static_cast<float>(frame[i]);
            }
            st.proc->Process(st.buf.get());
            uint32_t bits = 0;
            std::memcpy(&bits, &ch[0], sizeof(bits));
            return bits;
        };

        run_bench(
            "mic_rnnoise_autovad_noisy_speech",
            10.0,
            100,
            500,
            [&] { return make_mic(NoiseSuppression::Rnnoise, std::nullopt); },
            [&](MicState& st, int f) {
                return feed(st, corpus.noisy_speech_s16[static_cast<size_t>(f) % Corpus::kCount]);
            });

        run_bench(
            "mic_rnnoise_autovad_room_noise",
            10.0,
            100,
            500,
            [&] { return make_mic(NoiseSuppression::Rnnoise, std::nullopt); },
            [&](MicState& st, int f) {
                return feed(st, corpus.room_noise_s16[static_cast<size_t>(f) % Corpus::kCount]);
            });

        run_bench(
            "mic_rnnoise_autovad_digital_zero",
            10.0,
            100,
            500,
            [&] { return make_mic(NoiseSuppression::Rnnoise, std::nullopt); },
            [&](MicState& st, int f) { return feed(st, corpus.silence_s16[static_cast<size_t>(f) % Corpus::kCount]); });

        run_bench(
            "mic_rnnoise_thresh_noisy_speech",
            10.0,
            100,
            500,
            [&] { return make_mic(NoiseSuppression::Rnnoise, -50.0f); },
            [&](MicState& st, int f) {
                return feed(st, corpus.noisy_speech_s16[static_cast<size_t>(f) % Corpus::kCount]);
            });

        run_bench(
            "mic_rnnoise_thresh_digital_zero",
            10.0,
            100,
            500,
            [&] { return make_mic(NoiseSuppression::Rnnoise, -50.0f); },
            [&](MicState& st, int f) { return feed(st, corpus.silence_s16[static_cast<size_t>(f) % Corpus::kCount]); });

        run_bench(
            "mic_off_autovad_room_noise",
            10.0,
            100,
            1000,
            [&] { return make_mic(NoiseSuppression::Off, std::nullopt); },
            [&](MicState& st, int f) {
                return feed(st, corpus.room_noise_s16[static_cast<size_t>(f) % Corpus::kCount]);
            });

        run_bench(
            "mic_off_autovad_digital_zero",
            10.0,
            100,
            1000,
            [&] { return make_mic(NoiseSuppression::Off, std::nullopt); },
            [&](MicState& st, int f) { return feed(st, corpus.silence_s16[static_cast<size_t>(f) % Corpus::kCount]); });

        run_bench(
            "mic_off_thresh_digital_zero",
            10.0,
            100,
            1000,
            [&] { return make_mic(NoiseSuppression::Off, -50.0f); },
            [&](MicState& st, int f) { return feed(st, corpus.silence_s16[static_cast<size_t>(f) % Corpus::kCount]); });
    }

    // -----------------------------------------------------------------------
    // Part C: Opus Voice Encoder (DRED=1 vs 0, complexity, packet loss)
    // -----------------------------------------------------------------------
    void bench_opus_encoder(const Corpus& corpus) {
        std::printf("\n=== Part C: AudioEncoderOpus (48kHz mono 20ms packet = 2x10ms) ===\n");

        struct OpusCase {
            const char* name;
            bool dred;
            int complexity;
            int bitrate_bps;
            float loss_fraction;
            bool silence;
        };

        const OpusCase cases[] = {
            {"opus_64k_dred1_c10_loss0_speech", true, 10, 64'000, 0.00f, false},
            {"opus_64k_dred1_c9_loss0_speech", true, 9, 64'000, 0.00f, false},
            {"opus_64k_dred0_c9_loss0_speech", false, 9, 64'000, 0.00f, false},
            {"opus_64k_dred1_c6_loss0_speech", true, 6, 64'000, 0.00f, false},
            {"opus_64k_dred0_c6_loss0_speech", false, 6, 64'000, 0.00f, false},
            {"opus_64k_dred1_c5_loss0_speech", true, 5, 64'000, 0.00f, false},
            {"opus_64k_dred0_c5_loss0_speech", false, 5, 64'000, 0.00f, false},
            {"opus_64k_dred1_c9_loss5_speech", true, 9, 64'000, 0.05f, false},
            {"opus_64k_dred0_c9_loss5_speech", false, 9, 64'000, 0.05f, false},
            {"opus_64k_dred1_c9_loss10_speech", true, 9, 64'000, 0.10f, false},
            {"opus_64k_dred0_c9_loss10_speech", false, 9, 64'000, 0.10f, false},
            {"opus_64k_dred1_c6_loss10_speech", true, 6, 64'000, 0.10f, false},
            {"opus_64k_dred1_c5_loss10_speech", true, 5, 64'000, 0.10f, false},
            {"opus_64k_dred1_c9_loss0_silence_dtx", true, 9, 64'000, 0.00f, true},
            {"opus_64k_dred0_c9_loss0_silence_dtx", false, 9, 64'000, 0.00f, true},
            {"opus_128k_dred1_c9_loss0_speech", true, 9, 128'000, 0.00f, false},
            {"opus_128k_dred0_c9_loss0_speech", false, 9, 128'000, 0.00f, false},
            {"opus_128k_dred1_c6_loss0_speech", true, 6, 128'000, 0.00f, false},
        };

        struct OpusState {
            std::unique_ptr<webrtc::AudioEncoder> enc;
            webrtc::Buffer out;
            uint64_t total_bytes = 0;
            uint64_t total_packets = 0;
        };

        for (const auto& c : cases) {
            test_util::ScopedEnv dred_env("DRISCORD_OPUS_DRED", c.dred ? "1" : "0");
            const auto env = make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);

            // Capture avg packet bytes on one probe run.
            size_t avg_bytes = 0;
            bool dred_flag = false;
            {
                const webrtc::SdpAudioFormat fmt{"opus", 48000, 2, {{"usedtx", "1"}, {"useinbandfec", "1"}}};
                auto cfg = webrtc::AudioEncoderOpus::SdpToConfig(fmt).value();
                cfg.num_channels = 1;
                cfg.bitrate_bps = c.bitrate_bps;
                cfg.complexity = c.complexity;
                cfg.dtx_enabled = true;
                cfg.fec_enabled = true;
                auto enc =
                    webrtc::AudioEncoderOpus::MakeAudioEncoder(env,
                                                               cfg,
                                                               {.payload_type = 111, .codec_pair_id = std::nullopt});
                auto* impl = static_cast<webrtc::AudioEncoderOpusImpl*>(enc.get());
                dred_flag = impl->dred_enabled();
                enc->OnReceivedUplinkPacketLossFraction(c.loss_fraction);
                enc->OnReceivedTargetAudioBitrate(c.bitrate_bps);
                webrtc::Buffer out;
                size_t bytes = 0;
                size_t pkts = 0;
                for (int p = 0; p < 100; ++p) {
                    const auto& f0 = c.silence ? corpus.silence_s16[static_cast<size_t>(2 * p) % Corpus::kCount]
                                               : corpus.speech_s16[static_cast<size_t>(2 * p) % Corpus::kCount];
                    const auto& f1 = c.silence ? corpus.silence_s16[static_cast<size_t>(2 * p + 1) % Corpus::kCount]
                                               : corpus.speech_s16[static_cast<size_t>(2 * p + 1) % Corpus::kCount];
                    out.Clear();
                    (void) enc->Encode(static_cast<uint32_t>(2 * p * kFrame10ms), f0, &out);
                    out.Clear();
                    const auto info = enc->Encode(static_cast<uint32_t>((2 * p + 1) * kFrame10ms), f1, &out);
                    if (p >= 20 && info.encoded_bytes > 0) {
                        bytes += info.encoded_bytes;
                        ++pkts;
                    }
                }
                avg_bytes = pkts ? bytes / pkts : 0;
            }

            char note[64];
            std::snprintf(note, sizeof(note), "dred=%d avg_pkt=%zuB", dred_flag ? 1 : 0, avg_bytes);

            run_bench(
                c.name,
                20.0,
                50,
                250,
                [&] {
                    OpusState st;
                    const webrtc::SdpAudioFormat fmt{"opus", 48000, 2, {{"usedtx", "1"}, {"useinbandfec", "1"}}};
                    auto cfg = webrtc::AudioEncoderOpus::SdpToConfig(fmt).value();
                    cfg.num_channels = 1;
                    cfg.bitrate_bps = c.bitrate_bps;
                    cfg.complexity = c.complexity;
                    cfg.dtx_enabled = true;
                    cfg.fec_enabled = true;
                    st.enc = webrtc::AudioEncoderOpus::MakeAudioEncoder(
                        env,
                        cfg,
                        {.payload_type = 111, .codec_pair_id = std::nullopt});
                    st.enc->OnReceivedUplinkPacketLossFraction(c.loss_fraction);
                    st.enc->OnReceivedTargetAudioBitrate(c.bitrate_bps);
                    return st;
                },
                [&](OpusState& st, int p) -> uint64_t {
                    const size_t i0 = static_cast<size_t>(2 * p) % Corpus::kCount;
                    const size_t i1 = static_cast<size_t>(2 * p + 1) % Corpus::kCount;
                    const auto& f0 = c.silence ? corpus.silence_s16[i0] : corpus.speech_s16[i0];
                    const auto& f1 = c.silence ? corpus.silence_s16[i1] : corpus.speech_s16[i1];
                    st.out.Clear();
                    (void) st.enc->Encode(static_cast<uint32_t>(2 * p * kFrame10ms), f0, &st.out);
                    st.out.Clear();
                    const auto info = st.enc->Encode(static_cast<uint32_t>((2 * p + 1) * kFrame10ms), f1, &st.out);
                    return info.encoded_bytes;
                },
                note);
        }
    }

    // -----------------------------------------------------------------------
    // Part D: SysaudioDeviceModule 10ms pull/push callback overhead
    // -----------------------------------------------------------------------
    class BenchAudioEngine final : public sysaudio::AudioDeviceEngine {
    public:
        std::vector<sysaudio::AudioDeviceInfo> list_devices(sysaudio::AudioDirection) override { return {}; }
        bool start_input(std::string_view, sysaudio::AudioStreamConfig, CaptureCallback cb) override {
            capture_cb = std::move(cb);
            input_running_ = true;
            return true;
        }
        void stop_input() override {
            input_running_ = false;
            capture_cb = nullptr;
        }
        bool input_running() const override { return input_running_; }
        bool set_input_device(std::string_view) override { return true; }
        bool start_output(std::string_view, sysaudio::AudioStreamConfig, PlayoutCallback cb) override {
            playout_cb = std::move(cb);
            output_running_ = true;
            return true;
        }
        void stop_output() override {
            output_running_ = false;
            playout_cb = nullptr;
        }
        bool output_running() const override { return output_running_; }
        bool set_output_device(std::string_view) override { return true; }
        uint32_t capture_delay_ms() const override { return 10; }
        uint32_t playout_delay_ms() const override { return 20; }
        sysaudio::AudioDeviceStats input_stats() const override { return {}; }
        sysaudio::AudioDeviceStats output_stats() const override { return {}; }
        bool output_on_default_device() const override { return true; }
        std::string backend_name() const override { return "bench"; }

        CaptureCallback capture_cb;
        PlayoutCallback playout_cb;
        bool input_running_ = false;
        bool output_running_ = false;
    };

    class NoopTransport final : public webrtc::AudioTransport {
    public:
        using webrtc::AudioTransport::RecordedDataIsAvailable;
        int32_t RecordedDataIsAvailable(const void* samples,
                                        size_t n_samples,
                                        size_t,
                                        size_t,
                                        uint32_t,
                                        uint32_t total_delay_ms,
                                        int32_t,
                                        uint32_t,
                                        bool,
                                        uint32_t& new_mic_level,
                                        std::optional<int64_t>) override {
            new_mic_level = 0;
            sink ^= static_cast<uint64_t>(static_cast<const int16_t*>(samples)[0]) + n_samples + total_delay_ms;
            return 0;
        }
        int32_t NeedMorePlayData(size_t n_samples,
                                 size_t,
                                 size_t n_channels,
                                 uint32_t,
                                 void* audio_samples,
                                 size_t& n_samples_out,
                                 int64_t* elapsed_time_ms,
                                 int64_t* ntp_time_ms) override {
            if (elapsed_time_ms)
                *elapsed_time_ms = 0;
            if (ntp_time_ms)
                *ntp_time_ms = -1;
            if (zero_fill) {
                std::memset(audio_samples, 0, n_samples * n_channels * sizeof(int16_t));
            }
            n_samples_out = n_samples * n_channels;
            return 0;
        }
        void PullRenderData(int, int, size_t, size_t, void*, int64_t*, int64_t*) override {}

        bool zero_fill = false;
        uint64_t sink = 0;
    };

    void bench_sysaudio_adm() {
        std::printf("\n=== Part D: SysaudioDeviceModule 10ms callback overhead ===\n");

        struct AdmState {
            BenchAudioEngine* raw = nullptr;
            webrtc::scoped_refptr<webrtc::AudioDeviceModule> adm;
            std::unique_ptr<NoopTransport> transport;
            std::array<int16_t, kFrame10ms * 2> play_buf{};
            std::array<int16_t, kFrame10ms> cap_buf{};
        };

        auto make_adm = [](bool active, bool zero_fill) {
            AdmState st;
            auto eng = std::make_unique<BenchAudioEngine>();
            st.raw = eng.get();
            st.adm = make_sysaudio_device(std::move(eng));
            st.transport = std::make_unique<NoopTransport>();
            st.transport->zero_fill = zero_fill;
            (void) st.adm->Init();
            (void) st.adm->RegisterAudioCallback(st.transport.get());
            (void) st.adm->InitPlayout();
            (void) st.adm->StartPlayout();
            (void) st.adm->InitRecording();
            (void) st.adm->StartRecording();
            if (!active) {
                (void) st.adm->RegisterAudioCallback(nullptr);
            }
            return st;
        };

        run_bench(
            "sysaudio_playout_cb_active_noop_transport",
            10.0,
            1000,
            10000,
            [&] { return make_adm(true, false); },
            [&](AdmState& st, int) -> uint64_t {
                return st.raw->playout_cb(sysaudio::AudioPlayoutRequest{
                    .samples = st.play_buf,
                    .sample_rate_hz = kRate,
                    .channels = 2,
                });
            });

        run_bench(
            "sysaudio_playout_cb_active_zero_fill",
            10.0,
            1000,
            10000,
            [&] { return make_adm(true, true); },
            [&](AdmState& st, int) -> uint64_t {
                return st.raw->playout_cb(sysaudio::AudioPlayoutRequest{
                    .samples = st.play_buf,
                    .sample_rate_hz = kRate,
                    .channels = 2,
                });
            });

        run_bench(
            "sysaudio_playout_cb_null_transport",
            10.0,
            1000,
            10000,
            [&] { return make_adm(false, false); },
            [&](AdmState& st, int) -> uint64_t {
                return st.raw->playout_cb(sysaudio::AudioPlayoutRequest{
                    .samples = st.play_buf,
                    .sample_rate_hz = kRate,
                    .channels = 2,
                });
            });

        run_bench(
            "sysaudio_capture_cb_active_noop_transport",
            10.0,
            1000,
            10000,
            [&] { return make_adm(true, false); },
            [&](AdmState& st, int f) -> uint64_t {
                st.raw->capture_cb(sysaudio::AudioCaptureFrame{
                    .samples = st.cap_buf,
                    .sample_rate_hz = kRate,
                    .channels = 1,
                    .delay_ms = 10,
                    .capture_time_ns = static_cast<int64_t>(f) * 10'000'000LL,
                });
                return st.transport->sink;
            });
    }

    void run_probes(const Corpus& corpus) {
        std::printf("\n=== Diagnostic Probes (for Astra Phase 1) ===\n");

        // Probe 1: RNNoise zero-drain convergence (max sample diff & speech prob diff vs 200 continuous zero frames)
        {
            auto ref_dn = denoisers::rnnoise::create().value();
            // Feed 50 frames of noisy speech to warm up internal state.
            for (int f = 0; f < 50; ++f) {
                std::array<float, kFrame10ms> buf{};
                for (size_t i = 0; i < kFrame10ms; ++i)
                    buf[i] = static_cast<float>(corpus.noisy_speech_s16[f % Corpus::kCount][i]);
                (void) ref_dn->process(buf);
            }
            // Feed 200 frames of digital zero.
            for (int f = 0; f < 200; ++f) {
                std::array<float, kFrame10ms> zero{};
                (void) ref_dn->process(zero);
            }
            // Wake up on 5 frames of speech and record reference output & prob.
            std::array<std::array<float, kFrame10ms>, 5> ref_out{};
            std::array<float, 5> ref_prob{};
            for (int f = 0; f < 5; ++f) {
                for (size_t i = 0; i < kFrame10ms; ++i) ref_out[f][i] = static_cast<float>(corpus.speech_s16[f][i]);
                ref_prob[f] = ref_dn->process(ref_out[f]).value().value_or(-1.0f);
            }

            std::printf("-- RNNoise zero-drain wake-up error vs 200 continuous zero frames --\n");
            for (int drain : {0, 1, 2, 4, 6, 8, 12, 16, 30}) {
                auto dn = denoisers::rnnoise::create().value();
                for (int f = 0; f < 50; ++f) {
                    std::array<float, kFrame10ms> buf{};
                    for (size_t i = 0; i < kFrame10ms; ++i)
                        buf[i] = static_cast<float>(corpus.noisy_speech_s16[f % Corpus::kCount][i]);
                    (void) dn->process(buf);
                }
                for (int f = 0; f < drain; ++f) {
                    std::array<float, kFrame10ms> zero{};
                    (void) dn->process(zero);
                }
                // Now pause (skip remaining 200 - drain frames) and immediately wake up on speech.
                float max_sample_err = 0.0f;
                float max_prob_err = 0.0f;
                for (int f = 0; f < 5; ++f) {
                    std::array<float, kFrame10ms> buf{};
                    for (size_t i = 0; i < kFrame10ms; ++i) buf[i] = static_cast<float>(corpus.speech_s16[f][i]);
                    const float p = dn->process(buf).value().value_or(-1.0f);
                    max_prob_err = std::max(max_prob_err, std::abs(p - ref_prob[f]));
                    for (size_t i = 0; i < kFrame10ms; ++i)
                        max_sample_err = std::max(max_sample_err, std::abs(buf[i] - ref_out[f][i]));
                }
                std::printf("  drain=%2d frames: max_sample_err=%8.4f (out of 32768), max_prob_err=%.6f\n",
                            drain,
                            max_sample_err,
                            max_prob_err);
            }
            // Also test reset() after drain.
            {
                auto dn = denoisers::rnnoise::create().value();
                dn->reset();
                float max_sample_err = 0.0f;
                float max_prob_err = 0.0f;
                for (int f = 0; f < 5; ++f) {
                    std::array<float, kFrame10ms> buf{};
                    for (size_t i = 0; i < kFrame10ms; ++i) buf[i] = static_cast<float>(corpus.speech_s16[f][i]);
                    const float p = dn->process(buf).value().value_or(-1.0f);
                    max_prob_err = std::max(max_prob_err, std::abs(p - ref_prob[f]));
                    for (size_t i = 0; i < kFrame10ms; ++i)
                        max_sample_err = std::max(max_sample_err, std::abs(buf[i] - ref_out[f][i]));
                }
                std::printf("  reset() only   : max_sample_err=%8.4f (out of 32768), max_prob_err=%.6f\n",
                            max_sample_err,
                            max_prob_err);
            }
        }

        // Probe 2: AEC3 SetCaptureOutputUsage(false) cost & behavior
        {
            std::printf("-- AEC3 SetCaptureOutputUsage(false) vs true (48kHz 10ms) --\n");
            for (bool used : {true, false}) {
                auto setup = [&] {
                    webrtc::EchoCanceller3Config cfg;
                    cfg.comfort_noise.noise_floor_dbfs = kSilenceDbfs - 20.0f;
                    struct S {
                        std::unique_ptr<webrtc::EchoCanceller3> aec;
                        std::unique_ptr<webrtc::AudioBuffer> render;
                        std::unique_ptr<webrtc::AudioBuffer> capture;
                    };
                    S s;
                    s.aec = std::make_unique<webrtc::EchoCanceller3>(webrtc::CreateEnvironment(),
                                                                     cfg,
                                                                     std::nullopt,
                                                                     nullptr,
                                                                     kRate,
                                                                     2,
                                                                     1);
                    s.aec->SetCaptureOutputUsage(used);
                    s.render = std::make_unique<webrtc::AudioBuffer>(kRate, 2, kRate, 2, kRate, 2);
                    s.capture = std::make_unique<webrtc::AudioBuffer>(kRate, 1, kRate, 1, kRate, 1);
                    return s;
                };
                run_bench(used ? "aec3_capture_output_used_true" : "aec3_capture_output_used_false",
                          10.0,
                          100,
                          400,
                          setup,
                          [&](auto& s, int f) -> uint64_t {
                              const size_t idx = static_cast<size_t>(f) % Corpus::kCount;
                              s.render->CopyFrom(corpus.loopback_stereo_s16[idx].data(),
                                                 webrtc::StreamConfig(kRate, 2));
                              s.render->SplitIntoFrequencyBands();
                              s.aec->AnalyzeRender(s.render.get());
                              std::fill_n(s.capture->channels()[0], kFrame10ms, 0.0f);
                              s.capture->SplitIntoFrequencyBands();
                              s.aec->AnalyzeCapture(s.capture.get());
                              s.aec->ProcessCapture(s.capture.get(), false);
                              return static_cast<uint64_t>(s.capture->channels()[0][0] != 0.0f);
                          });
            }
        }

        // Probe 3: Opus DRED DTX silence packet count + Stereo screen audio complexity + Mono complexity 7/8
        {
            std::printf("-- Opus DTX silence & Stereo complexity probe --\n");
            for (bool dred : {true, false}) {
                test_util::ScopedEnv dred_env("DRISCORD_OPUS_DRED", dred ? "1" : "0");
                const auto env = make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
                const webrtc::SdpAudioFormat fmt{"opus", 48000, 2, {{"usedtx", "1"}, {"useinbandfec", "1"}}};
                auto cfg = webrtc::AudioEncoderOpus::SdpToConfig(fmt).value();
                cfg.num_channels = 1;
                cfg.bitrate_bps = 64'000;
                cfg.dtx_enabled = true;
                cfg.fec_enabled = true;
                auto enc =
                    webrtc::AudioEncoderOpus::MakeAudioEncoder(env,
                                                               cfg,
                                                               {.payload_type = 111, .codec_pair_id = std::nullopt});
                webrtc::Buffer out;
                size_t emitted_after_warm = 0;
                size_t bytes_after_warm = 0;
                // 20 packets of speech then 280 packets of silence (5.6s)
                for (int p = 0; p < 300; ++p) {
                    const auto& f0 = p < 20 ? corpus.speech_s16[(2 * p) % Corpus::kCount] : corpus.silence_s16[0];
                    const auto& f1 = p < 20 ? corpus.speech_s16[(2 * p + 1) % Corpus::kCount] : corpus.silence_s16[0];
                    out.Clear();
                    (void) enc->Encode(static_cast<uint32_t>(2 * p * kFrame10ms), f0, &out);
                    out.Clear();
                    const auto info = enc->Encode(static_cast<uint32_t>((2 * p + 1) * kFrame10ms), f1, &out);
                    if (p >= 60 && info.encoded_bytes > 0) {
                        ++emitted_after_warm;
                        bytes_after_warm += info.encoded_bytes;
                    }
                }
                std::printf("  mono 64k DTX silence (240 pkts = 4.8s) dred=%d: emitted=%zu pkts, total=%zu B\n",
                            dred ? 1 : 0,
                            emitted_after_warm,
                            bytes_after_warm);
            }

            // Stereo 384k (10ms) and Stereo 128k (20ms) complexity sweep
            for (const auto [br, ptime, c] : {std::tuple{384'000, 10, 9},
                                              std::tuple{384'000, 10, 6},
                                              std::tuple{384'000, 10, 5},
                                              std::tuple{128'000, 20, 9},
                                              std::tuple{128'000, 20, 6},
                                              std::tuple{128'000, 20, 5}}) {
                test_util::ScopedEnv dred_env("DRISCORD_OPUS_DRED", "1");
                const auto env = make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
                char name[64];
                std::snprintf(name, sizeof(name), "opus_stereo_%dk_%dms_c%d", br / 1000, ptime, c);
                run_bench(
                    name,
                    static_cast<double>(ptime),
                    50,
                    250,
                    [&] {
                        const webrtc::SdpAudioFormat fmt{"opus",
                                                         48000,
                                                         2,
                                                         {{"stereo", "1"}, {"ptime", ptime == 10 ? "10" : "20"}}};
                        auto cfg = webrtc::AudioEncoderOpus::SdpToConfig(fmt).value();
                        cfg.bitrate_bps = br;
                        cfg.complexity = c;
                        struct S {
                            std::unique_ptr<webrtc::AudioEncoder> enc;
                            webrtc::Buffer out;
                        };
                        S s;
                        s.enc = webrtc::AudioEncoderOpus::MakeAudioEncoder(
                            env,
                            cfg,
                            {.payload_type = 111, .codec_pair_id = std::nullopt});
                        if (ptime == 10)
                            s.enc->SetFrameLengthOverride(10);
                        return s;
                    },
                    [&](auto& s, int p) -> uint64_t {
                        if (ptime == 10) {
                            s.out.Clear();
                            return s.enc
                                ->Encode(static_cast<uint32_t>(p * kFrame10ms),
                                         corpus.loopback_stereo_s16[static_cast<size_t>(p) % Corpus::kCount],
                                         &s.out)
                                .encoded_bytes;
                        }
                        s.out.Clear();
                        (void) s.enc->Encode(static_cast<uint32_t>(2 * p * kFrame10ms),
                                             corpus.loopback_stereo_s16[static_cast<size_t>(2 * p) % Corpus::kCount],
                                             &s.out);
                        s.out.Clear();
                        return s.enc
                            ->Encode(static_cast<uint32_t>((2 * p + 1) * kFrame10ms),
                                     corpus.loopback_stereo_s16[static_cast<size_t>(2 * p + 1) % Corpus::kCount],
                                     &s.out)
                            .encoded_bytes;
                    });
            }
        }
    }

    void run_probes2(const Corpus&) {
        std::printf("\n=== Probe 2: AEC3 Mute->Unmute Transition & Stereo Opus Quality/CPU ===\n");

        // 1. End-to-end first-unmute ProcessStream latency after sustained mute
        {
            std::vector<double> unmute_ns;
            unmute_ns.reserve(30);
            const webrtc::StreamConfig mono_cfg(kRate, 1);
            const webrtc::StreamConfig stereo_cfg(kRate, 2);
            std::array<int16_t, kFrame10ms> out{};
            std::array<int16_t, kFrame10ms * 2> silent_render{};
            for (int trial = 0; trial < 30; ++trial) {
                auto ref = std::make_shared<EchoReference>();
                webrtc::AudioProcessing::Config cfg;
                cfg.pipeline.maximum_internal_processing_rate = kRate;
                cfg.echo_canceller.enabled = true;
                cfg.high_pass_filter.enabled = true;
                auto apm = webrtc::BuiltinAudioProcessingBuilder(cfg)
                               .SetEchoControlFactory(make_echo_control_factory(ref, true))
                               .Build(webrtc::CreateEnvironment());
                EchoReference::Frame loopback{};
                ref->set_muted(true);
                for (int f = 0; f < 120; ++f) {
                    (void) ref->submit(loopback);
                    (void)
                        apm->ProcessReverseStream(silent_render.data(), stereo_cfg, stereo_cfg, silent_render.data());
                    (void) apm->set_stream_delay_ms(0);
                    (void) apm->ProcessStream(out.data(), mono_cfg, mono_cfg, out.data());
                }
                ref->set_muted(false);
                (void) ref->submit(loopback);
                (void) apm->set_stream_delay_ms(0);
                const auto t0 = Clock::now();
                (void) apm->ProcessStream(out.data(), mono_cfg, mono_cfg, out.data());
                const auto t1 = Clock::now();
                unmute_ns.push_back(
                    static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
            }
            const auto st = summarize(unmute_ns);
            std::printf("-- First-unmute ProcessStream latency (30 trials): med=%.2f us, p95=%.2f us, p99=%.2f us, "
                        "max=%.2f us\n",
                        st.median_ns / 1000.0,
                        st.p95_ns / 1000.0,
                        st.p99_ns / 1000.0,
                        st.max_ns / 1000.0);
        }

        // 2. Production-path AEC3 unmute residual echo & peak leakage (run identically on BEFORE and AFTER binaries)
        {
            std::printf("-- Production AEC3 Unmute Residual Echo (ERLE dB + peak residual dBFS) --\n");
            const webrtc::StreamConfig mono_cfg(kRate, 1);
            const webrtc::StreamConfig stereo_cfg(kRate, 2);
            for (int mute_frames : {20, 150, 500}) {
                auto ref = std::make_shared<EchoReference>();
                webrtc::AudioProcessing::Config cfg;
                cfg.pipeline.maximum_internal_processing_rate = kRate;
                cfg.echo_canceller.enabled = true;
                cfg.high_pass_filter.enabled = true;
                auto apm = webrtc::BuiltinAudioProcessingBuilder(cfg)
                               .SetEchoControlFactory(make_echo_control_factory(ref, true))
                               .Build(webrtc::CreateEnvironment());

                test_util::NoiseSource playback(99);
                std::deque<std::vector<int16_t>> mic_delay(2, std::vector<int16_t>(kFrame10ms, 0));
                std::array<int16_t, kFrame10ms> out{};
                std::array<int16_t, kFrame10ms * 2> silent_render{};

                auto step_frame = [&]() -> std::tuple<double, double, double> {
                    const auto sound = playback.frame(-18.0, kRate);
                    const auto stereo = test_util::interleave_stereo(sound, sound);
                    mic_delay.push_back(sound);
                    auto mic = std::move(mic_delay.front());
                    mic_delay.pop_front();
                    for (auto& s : mic) s = static_cast<int16_t>(s / 5);
                    (void) ref->submit(stereo);
                    (void)
                        apm->ProcessReverseStream(silent_render.data(), stereo_cfg, stereo_cfg, silent_render.data());
                    (void) apm->set_stream_delay_ms(0);
                    (void) apm->ProcessStream(mic.data(), mono_cfg, mono_cfg, out.data());
                    double in_e = 0.0;
                    double out_e = 0.0;
                    int peak_abs = 0;
                    for (size_t i = 0; i < kFrame10ms; ++i) {
                        in_e += static_cast<double>(mic[i]) * mic[i];
                        out_e += static_cast<double>(out[i]) * out[i];
                        peak_abs = std::max(peak_abs, std::abs(static_cast<int>(out[i])));
                    }
                    const double peak_dbfs =
                        peak_abs > 0 ? 20.0 * std::log10(static_cast<double>(peak_abs) / 32768.0) : -100.0;
                    return {in_e, out_e, peak_dbfs};
                };

                for (int f = 0; f < 300; ++f) (void) step_frame();
                ref->set_muted(true);
                for (int f = 0; f < mute_frames; ++f) (void) step_frame();
                ref->set_muted(false);

                double in_w[4]{};
                double out_w[4]{};
                double peak_res = -100.0;
                for (int f = 0; f < 200; ++f) {
                    const auto [ie, oe, pk] = step_frame();
                    int w = -1;
                    if (f >= 4 && f < 10)
                        w = 0;
                    else if (f >= 10 && f < 30)
                        w = 1;
                    else if (f >= 30 && f < 100)
                        w = 2;
                    else if (f >= 100 && f < 200)
                        w = 3;
                    if (w >= 0) {
                        in_w[w] += ie;
                        out_w[w] += oe;
                        peak_res = std::max(peak_res, pk);
                    }
                }
                auto erle = [](double ie, double oe) { return oe > 0.0 ? 10.0 * std::log10(ie / oe) : 100.0; };
                std::printf("  mute=%4dms production | ERLE [40-100ms]=%5.1fdB [100-300ms]=%5.1fdB "
                            "[300-1000ms]=%5.1fdB [1-2s]=%5.1fdB | peak=%.1fdBFS\n",
                            mute_frames * 10,
                            erle(in_w[0], out_w[0]),
                            erle(in_w[1], out_w[1]),
                            erle(in_w[2], out_w[2]),
                            erle(in_w[3], out_w[3]),
                            peak_res);
            }
        }

        // 3. Stereo Opus independent L/R music+transient+speech quality & CPU sweep across c=9,8,7,6,5
        {
            std::printf("-- Stereo Opus Independent-L/R Complexity Sweep (CPU + Decoded SNR) --\n");
            // Build 256 frames (2.56s) of independent stereo: L = voice + 440Hz/1320Hz + periodic transients,
            // R = detuned voice + 660Hz/2640Hz + stereo panning + noise floor.
            std::vector<std::array<int16_t, kFrame10ms * 2>> stereo_music(256);
            test_util::VoicedSource voice_l;
            test_util::NoiseSource rng_r(123);
            for (size_t f = 0; f < stereo_music.size(); ++f) {
                const auto vl = voice_l.frame(5000.0, kRate);
                const auto nr = rng_r.frame(-36.0, kRate);
                for (size_t s = 0; s < kFrame10ms; ++s) {
                    const double t = static_cast<double>(f * kFrame10ms + s) / kRate;
                    const double transient =
                        (f % 17 == 0 && s < 64) ? 10000.0 * std::exp(-static_cast<double>(s) / 16.0) : 0.0;
                    const double l = vl[s] + 4000.0 * std::sin(2.0 * std::numbers::pi * 440.0 * t) +
                                     2000.0 * std::sin(2.0 * std::numbers::pi * 1320.0 * t) + transient;
                    const double r = 0.6 * vl[s] + 3500.0 * std::sin(2.0 * std::numbers::pi * 660.0 * t) +
                                     2500.0 * std::sin(2.0 * std::numbers::pi * 2640.0 * t) + nr[s] - 0.5 * transient;
                    stereo_music[f][2 * s] = static_cast<int16_t>(std::clamp(std::lround(l), -32768L, 32767L));
                    stereo_music[f][2 * s + 1] = static_cast<int16_t>(std::clamp(std::lround(r), -32768L, 32767L));
                }
            }

            const auto env = make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
            for (const auto [br, ptime] : {std::pair{128'000, 20}, std::pair{256'000, 20}, std::pair{384'000, 10}}) {
                for (int c : {9, 8, 7, 6, 5}) {
                    const webrtc::SdpAudioFormat fmt{"opus",
                                                     48000,
                                                     2,
                                                     {{"stereo", "1"}, {"ptime", ptime == 10 ? "10" : "20"}}};
                    auto cfg = webrtc::AudioEncoderOpus::SdpToConfig(fmt).value();
                    cfg.bitrate_bps = br;
                    cfg.complexity = c;
                    auto enc = webrtc::AudioEncoderOpus::MakeAudioEncoder(
                        env,
                        cfg,
                        {.payload_type = 111, .codec_pair_id = std::nullopt});
                    if (ptime == 10)
                        enc->SetFrameLengthOverride(10);
                    auto dec_cfg = webrtc::AudioDecoderOpus::SdpToConfig(fmt).value();
                    auto dec = webrtc::AudioDecoderOpus::MakeAudioDecoder(env, dec_cfg, std::nullopt);

                    // Encode + decode to measure average bytes and waveform fidelity (aligning Opus 6.5ms = 312 sample lookahead).
                    std::vector<int16_t> orig_pcm, dec_pcm;
                    size_t total_bytes = 0, total_pkts = 0;
                    const int step_frames = ptime / 10;
                    for (int p = 0; p < 120; ++p) {
                        webrtc::Buffer pkt;
                        for (int k = 0; k < step_frames; ++k) {
                            const auto& fr =
                                stereo_music[static_cast<size_t>(p * step_frames + k) % stereo_music.size()];
                            orig_pcm.insert(orig_pcm.end(), fr.begin(), fr.end());
                            pkt.Clear();
                            const auto info =
                                enc->Encode(static_cast<uint32_t>((p * step_frames + k) * kFrame10ms), fr, &pkt);
                            if (info.encoded_bytes > 0) {
                                total_bytes += info.encoded_bytes;
                                ++total_pkts;
                                std::vector<int16_t> out(static_cast<size_t>(ptime) * 48 * 2);
                                webrtc::AudioDecoder::SpeechType st{};
                                const int n = dec->Decode(pkt.data(),
                                                          pkt.size(),
                                                          kRate,
                                                          out.size() * sizeof(int16_t),
                                                          out.data(),
                                                          &st);
                                if (n <= 0 || static_cast<size_t>(n) > out.size()) {
                                    std::fprintf(stderr, "Opus decode failed in probe2 (n=%d)\n", n);
                                    std::abort();
                                }
                                dec_pcm.insert(dec_pcm.end(), out.begin(), out.begin() + n);
                            }
                        }
                    }
                    // Find best lag around Opus pre-skip (312 samples = 624 stereo int16s) on second half of signal.
                    double best_snr = -100.0;
                    const size_t avail = std::min(orig_pcm.size(), dec_pcm.size());
                    const size_t start = avail / 2;
                    if (avail <= start + 1024) {
                        std::fprintf(stderr, "Insufficient decoded samples for SNR (avail=%zu)\n", avail);
                        std::abort();
                    }
                    const size_t len = avail - start - 1024;
                    for (int lag = 560; lag <= 700; lag += 2) {
                        double sig = 0.0, err = 0.0;
                        for (size_t i = 0; i < len; ++i) {
                            const double o = orig_pcm[start + i];
                            const double d = dec_pcm[start + i + static_cast<size_t>(lag)];
                            sig += o * o;
                            err += (o - d) * (o - d);
                        }
                        const double snr = err > 0.0 ? 10.0 * std::log10(sig / err) : 100.0;
                        best_snr = std::max(best_snr, snr);
                    }

                    char name[64];
                    std::snprintf(name, sizeof(name), "stereo_music_%dk_%dms_c%d", br / 1000, ptime, c);
                    char note[64];
                    std::snprintf(note,
                                  sizeof(note),
                                  "avg=%zuB SNR=%.2fdB",
                                  total_pkts ? total_bytes / total_pkts : 0,
                                  best_snr);
                    run_bench(
                        name,
                        static_cast<double>(ptime),
                        40,
                        200,
                        [&] {
                            struct S {
                                std::unique_ptr<webrtc::AudioEncoder> enc;
                                webrtc::Buffer out;
                            };
                            S s;
                            s.enc = webrtc::AudioEncoderOpus::MakeAudioEncoder(
                                env,
                                cfg,
                                {.payload_type = 111, .codec_pair_id = std::nullopt});
                            if (ptime == 10)
                                s.enc->SetFrameLengthOverride(10);
                            return s;
                        },
                        [&](auto& s, int p) -> uint64_t {
                            uint64_t bytes = 0;
                            for (int k = 0; k < step_frames; ++k) {
                                s.out.Clear();
                                bytes = s.enc
                                            ->Encode(static_cast<uint32_t>((p * step_frames + k) * kFrame10ms),
                                                     stereo_music[static_cast<size_t>(p * step_frames + k) %
                                                                  stereo_music.size()],
                                                     &s.out)
                                            .encoded_bytes;
                            }
                            return bytes;
                        },
                        note);
                }
            }
        }
    }

} // namespace

int main(int argc, char** argv) {
    bool probe_only = false;
    bool probe2_only = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--probe") {
            probe_only = true;
        } else if (std::string_view(argv[i]) == "--probe2") {
            probe2_only = true;
        }
    }
    std::printf("Driscord Audio DSP Microbenchmark (rounds=%d)\n", kRounds);
    Corpus corpus;
    if (probe_only) {
        run_probes(corpus);
        return 0;
    }
    if (probe2_only) {
        run_probes2(corpus);
        return 0;
    }
    bench_echo_control(corpus);
    bench_microphone_processor(corpus);
    bench_opus_encoder(corpus);
    bench_sysaudio_adm();
    return 0;
}
