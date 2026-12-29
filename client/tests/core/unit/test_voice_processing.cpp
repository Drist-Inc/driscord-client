#include "media/audio/microphone/echo_reference.hpp"
#include "media/audio/microphone/processor.hpp"
#include "media/audio/microphone/test.hpp"
#include "media/audio/microphone/voice_processing.hpp"
#include "media/audio/pcm.hpp"
#include "media/audio/system/capture.hpp"
#include "media/audio/voice_mode.hpp"

#include "media_generators.hpp"

#include "api/audio/builtin_audio_processing_builder.h"
#include "api/environment/environment_factory.h"
#include "common_audio/resampler/include/push_resampler.h"
#include "modules/audio_processing/audio_buffer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace {

    using driscord::media::AudioProcessingSettings;
    using driscord::media::InputGate;
    using driscord::media::kSilenceDbfs;
    using driscord::media::LevelMeter;
    using driscord::media::LocalVoiceState;
    using driscord::media::MicrophoneMonitor;
    using driscord::media::MonitorDelayLine;
    using driscord::media::NoiseSuppression;
    using driscord::media::rms_dbfs;
    using handlers::VoiceMode;
    using namespace std::chrono_literals;

    constexpr int kRate = 48'000;
    constexpr size_t kFrame = kRate / 100;

    struct EchoCaptureProbe {
        std::mutex mutex;
        std::condition_variable changed;
        std::vector<std::string> outputs;
        SystemAudioCapture::AudioCallback callback;
        size_t stops = 0;

        bool wait_for(size_t starts, size_t stopped) {
            std::unique_lock lock(mutex);
            return changed.wait_for(lock, 5s, [&] { return outputs.size() == starts && stops == stopped; });
        }
    };

    class FakeEchoCapture final : public SystemAudioCapture {
    public:
        explicit FakeEchoCapture(std::shared_ptr<EchoCaptureProbe> probe)
            : probe_(std::move(probe)) {}
        ~FakeEchoCapture() override { stop(); }

        bool start(AudioCaptureScope scope, const std::string& output, AudioCallback callback) override {
            EXPECT_EQ(scope, AudioCaptureScope::EchoReference);
            running_ = true;
            {
                std::scoped_lock lock(probe_->mutex);
                probe_->outputs.push_back(output);
                probe_->callback = std::move(callback);
            }
            probe_->changed.notify_all();
            return true;
        }
        bool own_audio_excluded() const override { return false; }
        void stop() override {
            if (!running_)
                return;
            running_ = false;
            {
                std::scoped_lock lock(probe_->mutex);
                ++probe_->stops;
            }
            probe_->changed.notify_all();
        }

    private:
        const std::shared_ptr<EchoCaptureProbe> probe_;
        bool running_ = false;
    };

    TEST(EchoReference, CaptureRefreshKeepsNativeFollowingAndExplicitLifecycleChanges) {
        using driscord::media::detail::EchoReference;
        using driscord::media::detail::EchoReferenceCapture;
        for (const bool follows_output_changes : {false, true}) {
            SCOPED_TRACE(::testing::Message() << "native output following " << follows_output_changes);
            auto reference = std::make_shared<EchoReference>();
            auto probe = std::make_shared<EchoCaptureProbe>();
            EchoReferenceCapture capture(reference, follows_output_changes, [probe] {
                return std::make_unique<FakeEchoCapture>(probe);
            });
            size_t starts = 1, stops = 0;
            capture.update("default");
            ASSERT_TRUE(probe->wait_for(starts, stops));
            EchoReference::Snapshot snapshot;
            reference->read(snapshot);
            auto epoch = snapshot.epoch;
            for (int notification = 0; notification < 3; ++notification) {
                capture.refresh("default");
                reference->read(snapshot);
                const auto refreshed = snapshot.epoch;
                if (follows_output_changes) {
                    EXPECT_EQ(refreshed, epoch) << "a tap's own device notifications must not reset its reference";
                } else {
                    EXPECT_GT(refreshed, epoch) << "WASAPI and PulseAudio retain forced device refresh";
                    ++starts;
                    ++stops;
                }
                ASSERT_TRUE(probe->wait_for(starts, stops));
                epoch = refreshed;
            }

            capture.update("default", true);
            ASSERT_TRUE(probe->wait_for(++starts, ++stops));
            reference->read(snapshot);
            EXPECT_GT(snapshot.epoch, epoch) << "explicit reopen must always work";
            capture.update("headphones");
            ASSERT_TRUE(probe->wait_for(++starts, ++stops));
            {
                std::scoped_lock lock(probe->mutex);
                EXPECT_EQ(probe->outputs.back(), "headphones");
            }

            reference->set_enabled(false);
            capture.update(std::nullopt);
            ASSERT_TRUE(probe->wait_for(starts, ++stops));
            capture.refresh(std::nullopt);
            ASSERT_TRUE(probe->wait_for(starts, stops));
            reference->set_enabled(true);
            capture.update("headphones");
            ASSERT_TRUE(probe->wait_for(++starts, stops));
            capture.update(std::nullopt);
            ASSERT_TRUE(probe->wait_for(starts, ++stops));
        }
    }

    TEST(EchoReference, SilentTapKeepsVoiceFallbackUntilFirstSignalAndAfterOutputChange) {
        using driscord::media::detail::EchoReference;
        using driscord::media::detail::EchoReferenceCapture;
        auto reference = std::make_shared<EchoReference>();
        auto probe = std::make_shared<EchoCaptureProbe>();
        EchoReferenceCapture capture(reference, true, [probe] { return std::make_unique<FakeEchoCapture>(probe); });
        capture.update("name:Speakers#1");
        ASSERT_TRUE(probe->wait_for(1, 0));
        auto first = probe->callback;
        EchoReference::Snapshot snapshot;
        const EchoReference::Frame silence{};
        EchoReference::Frame sound{};
        sound.back() = 1234;
        for (size_t i = 0; i < driscord::media::kEchoReferenceFrames; ++i) first(silence);
        reference->read(snapshot);
        EXPECT_FALSE(snapshot.available);
        first(sound);
        first(silence);
        reference->read(snapshot);
        ASSERT_EQ(snapshot.frames.size(), 2u);
        EXPECT_EQ(snapshot.frames[0], sound);
        EXPECT_EQ(snapshot.frames[1], silence);

        first({});
        first(silence);
        reference->read(snapshot);
        EXPECT_FALSE(snapshot.available);
        first(sound);
        capture.refresh("name:Speakers#0");
        ASSERT_TRUE(probe->wait_for(2, 1));
        first(sound);
        probe->callback(silence);
        reference->read(snapshot);
        EXPECT_FALSE(snapshot.available);
        probe->callback(sound);
        reference->read(snapshot);
        ASSERT_EQ(snapshot.frames.size(), 1u);
        EXPECT_EQ(snapshot.frames[0], sound);
    }

    TEST(EchoReference, ReadersAreIndependentAndOldOrResetFramesAreNotReplayed) {
        using driscord::media::detail::EchoReference;
        EchoReference reference;
        EchoReference::Frame frame{};
        frame.front() = 1234;
        const auto now = EchoReference::Clock::now();
        EXPECT_FALSE(reference.submit(std::span<const int16_t>(frame).first(12), now));
        ASSERT_TRUE(reference.submit(frame, now));
        EchoReference::Snapshot voice, test;
        reference.read(voice, now);
        ASSERT_EQ(voice.frames.size(), 1U);
        EXPECT_EQ(voice.frames.front(), frame);
        reference.read(test, now);
        EXPECT_EQ(test.frames, voice.frames);
        reference.read(voice, now);
        EXPECT_TRUE(voice.frames.empty());
        EXPECT_TRUE(voice.available);
        reference.read(test, now + 1s);
        EXPECT_FALSE(test.available);
        EXPECT_TRUE(test.frames.empty());
        const auto epoch = voice.epoch;
        reference.reset();
        reference.read(voice, now);
        EXPECT_GT(voice.epoch, epoch);
        EXPECT_FALSE(voice.available);
        EXPECT_TRUE(voice.frames.empty());
        reference.set_enabled(false);
        EXPECT_FALSE(reference.submit(frame, now));
        reference.set_enabled(true);
        for (size_t i = 0; i < driscord::media::kEchoReferenceFrames + 10; ++i) {
            frame.front() = static_cast<int16_t>(i);
            ASSERT_TRUE(reference.submit(frame, now));
        }
        reference.read(voice, now);
        ASSERT_EQ(voice.frames.size(), driscord::media::kEchoReferenceFrames);
        for (size_t i = 0; i < voice.frames.size(); ++i)
            EXPECT_EQ(voice.frames[i].front(), static_cast<int16_t>(i + 10));

        reference.reset();
        ASSERT_TRUE(reference.submit(frame, now - 1s));
        frame.front() = 5678;
        ASSERT_TRUE(reference.submit(frame, now));
        reference.read(test, now);
        ASSERT_EQ(test.frames.size(), 1U);
        EXPECT_EQ(test.frames.front(), frame);
    }

    TEST(EchoReference, DisabledEchoCancellationDoesNotDelayOrModifyTheMicrophone) {
        auto reference = std::make_shared<driscord::media::detail::EchoReference>();
        reference->set_enabled(false);
        webrtc::AudioProcessing::Config config;
        config.echo_canceller.enforce_high_pass_filtering = false;
        auto apm = webrtc::BuiltinAudioProcessingBuilder(config)
                       .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, true))
                       .Build(webrtc::CreateEnvironment());
        const webrtc::StreamConfig format(kRate, 1);
        std::array<int16_t, kFrame> output{};
        for (size_t frame = 0; frame < 10; ++frame) {
            const auto input = test_util::make_tone_frame(440, frame);
            ASSERT_EQ(apm->ProcessStream(input.data(), format, format, output.data()),
                      webrtc::AudioProcessing::kNoError);
            EXPECT_TRUE(std::equal(input.begin(), input.end(), output.begin()));
        }
    }

    TEST(EchoReference, CancelsLateSystemPlaybackAndPreservesTheUsersSpeech) {
        for (const auto [rate, late, echo_delay] :
             {std::tuple{16'000, 0, 2}, {32'000, 1, 2}, {48'000, 0, 2}, {48'000, 3, 0}, {48'000, 4, 0}}) {
            SCOPED_TRACE(::testing::Message() << rate << " Hz, loopback " << late * 10 << " ms late");
            auto reference = std::make_shared<driscord::media::detail::EchoReference>();
            webrtc::AudioProcessing::Config config;
            config.pipeline.maximum_internal_processing_rate = kRate;
            config.echo_canceller.enabled = true;
            auto apm = webrtc::BuiltinAudioProcessingBuilder(config)
                           .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, true))
                           .Build(webrtc::CreateEnvironment());
            const webrtc::StreamConfig format(rate, 1);
            test_util::NoiseSource playback;
            test_util::VoicedSource voice;
            webrtc::PushResampler<int16_t> resampler;
            std::deque<std::vector<int16_t>> speakers;
            std::deque<std::vector<int16_t>> microphones(echo_delay, std::vector<int16_t>(rate / 100));
            double echo_before = 0, echo_after = 0, speech_before = 0, speech_after = 0;
            std::vector<int16_t> input(rate / 100), output(rate / 100), silent_render(rate / 100);
            for (int frame = 0; frame < 1000; ++frame) {
                auto sound = playback.frame(-18.0);
                resampler.Resample(webrtc::MonoView<const int16_t>(sound.data(), sound.size()),
                                   webrtc::MonoView<int16_t>(input.data(), input.size()));
                speakers.push_back(test_util::interleave_stereo(sound, sound));
                microphones.push_back(input);
                input = std::move(microphones.front());
                microphones.pop_front();
                for (auto& sample : input) sample /= 5;
                if (speakers.size() > static_cast<size_t>(late)) {
                    ASSERT_TRUE(reference->submit(speakers.front()));
                    speakers.pop_front();
                }
                const auto speech = voice.frame(frame >= 600 ? 8'000.0 : 0.0, rate);
                for (size_t i = 0; i < input.size(); ++i) {
                    if (frame >= 400 && frame < 550)
                        echo_before += static_cast<double>(input[i]) * input[i];
                    input[i] += speech[i];
                }
                ASSERT_EQ(apm->ProcessReverseStream(silent_render.data(), format, format, silent_render.data()), 0);
                ASSERT_EQ(apm->set_stream_delay_ms(0), 0);
                ASSERT_EQ(apm->ProcessStream(input.data(), format, format, output.data()), 0);
                for (size_t i = 0; i < input.size(); ++i) {
                    if (frame >= 400 && frame < 550)
                        echo_after += static_cast<double>(output[i]) * output[i];
                    if (frame >= 700) {
                        speech_before += static_cast<double>(speech[i]) * speech[i];
                        speech_after += static_cast<double>(output[i]) * output[i];
                    }
                }
            }
            EXPECT_GT(echo_before, 0);
            EXPECT_LT(echo_after, echo_before / 32) << "system echo must be reduced by at least 15 dB";
            ASSERT_GT(speech_before, 0);
            EXPECT_NEAR(10.0 * std::log10(speech_after / speech_before), 0.0, 3.0)
                << "near-end speech must survive simultaneous system playback";
        }
    }

    TEST(EchoReference, TemporaryLoopbackFailureDoesNotInterruptNearEndSpeech) {
        using driscord::media::detail::EchoReference;
        auto reference = std::make_shared<EchoReference>();
        webrtc::AudioProcessing::Config config;
        config.pipeline.maximum_internal_processing_rate = kRate;
        config.echo_canceller.enforce_high_pass_filtering = false;
        auto apm = webrtc::BuiltinAudioProcessingBuilder(config)
                       .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, true))
                       .Build(webrtc::CreateEnvironment());
        const webrtc::StreamConfig format(kRate, 1);
        EchoReference::Frame quiet_output{};
        std::array<int16_t, kFrame> output{}, render{};
        for (int frame = 0; frame < 100; ++frame) {
            const auto now = EchoReference::Clock::now();
            ASSERT_TRUE(reference->submit(quiet_output, frame >= 40 && frame < 70 ? now - 1s : now));
            const auto input = test_util::make_tone_frame(440, frame);
            ASSERT_EQ(apm->ProcessReverseStream(render.data(), format, format, render.data()), 0);
            ASSERT_EQ(apm->ProcessStream(input.data(), format, format, output.data()), 0);
            if (frame >= 10)
                EXPECT_GT(rms_dbfs(output), -25.0f) << frame;
        }
        reference->set_enabled(false);
        const std::array<int16_t, kFrame> silence{};
        for (int frame = 0; frame < 2; ++frame)
            ASSERT_EQ(apm->ProcessStream(silence.data(), format, format, output.data()), 0);
        EXPECT_LT(rms_dbfs(output), -80.0f) << "disabling AEC must remove its 40 ms capture delay";
    }

    TEST(EchoReference, SilentCaptureStaysOffTheMicrophoneMeterDuringPlayback) {
        using driscord::media::detail::EchoReference;
        auto reference = std::make_shared<EchoReference>();
        auto monitor = std::make_shared<MicrophoneMonitor>();
        monitor->set_threshold(driscord::media::kDefaultInputSensitivityDbfs);
        monitor->set_noise_suppression(NoiseSuppression::Off);
        const AudioProcessingSettings settings{
            .echo_cancellation = true,
            .noise_suppression = NoiseSuppression::Off,
            .auto_gain_control = true,
        };
        auto apm = webrtc::BuiltinAudioProcessingBuilder(driscord::media::detail::to_audio_processing_config(settings))
                       .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, false))
                       .SetCapturePostProcessing(driscord::media::detail::make_microphone_processor(monitor))
                       .Build(webrtc::CreateEnvironment());
        ASSERT_NE(apm, nullptr);
        const webrtc::StreamConfig format(kRate, 1);
        const std::array<int16_t, kFrame> silence{};
        std::array<int16_t, kFrame> output{};
        float peak = kSilenceDbfs;
        for (int frame = 0; frame < 400; ++frame) {
            EchoReference::Frame render{};
            if (frame >= 200) {
                const auto tone = test_util::make_tone_frame(880.0, frame);
                for (size_t i = 0; i < tone.size(); ++i) {
                    render[i * 2] = render[i * 2 + 1] = tone[i];
                }
            }
            ASSERT_TRUE(reference->submit(render));
            apm->set_stream_analog_level(128);
            ASSERT_EQ(apm->set_stream_delay_ms(0), webrtc::AudioProcessing::kNoError);
            ASSERT_EQ(apm->ProcessStream(silence.data(), format, format, output.data()),
                      webrtc::AudioProcessing::kNoError);
            peak = std::max(peak, monitor->level_dbfs());
        }
        EXPECT_EQ(peak, kSilenceDbfs);
    }

    TEST(EchoReference, MutedSpeechCannotBeQueuedForSendingButTheMicrophoneTestRemainsAudible) {
        using driscord::media::detail::EchoReference;
        for (const bool echo_cancellation : {false, true}) {
            SCOPED_TRACE(::testing::Message() << "echo cancellation " << echo_cancellation);
            auto reference = std::make_shared<EchoReference>();
            reference->set_enabled(echo_cancellation);
            webrtc::AudioProcessing::Config config;
            config.pipeline.maximum_internal_processing_rate = kRate;
            config.echo_canceller.enabled = echo_cancellation;
            config.echo_canceller.enforce_high_pass_filtering = false;
            auto apm = webrtc::BuiltinAudioProcessingBuilder(config)
                           .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, true))
                           .Build(webrtc::CreateEnvironment());
            auto microphone_test =
                webrtc::BuiltinAudioProcessingBuilder(config)
                    .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, false))
                    .Build(webrtc::CreateEnvironment());
            const webrtc::StreamConfig format(kRate, 1);
            std::array<int16_t, kFrame> output{}, test_output{}, silence{};
            reference->set_muted(true);
            for (int frame = 0; frame < 20; ++frame) {
                const auto input = test_util::make_tone_frame(440, frame);
                ASSERT_EQ(apm->ProcessStream(input.data(), format, format, output.data()), 0);
                ASSERT_EQ(microphone_test->ProcessStream(input.data(), format, format, test_output.data()), 0);
                EXPECT_LT(rms_dbfs(output), -80.0f) << frame;
                if (frame >= 5)
                    EXPECT_GT(rms_dbfs(test_output), -25.0f) << frame;
            }
            reference->set_muted(false);
            for (int frame = 0; frame < 10; ++frame) {
                ASSERT_EQ(apm->ProcessStream(silence.data(), format, format, output.data()), 0);
                ASSERT_EQ(microphone_test->ProcessStream(silence.data(), format, format, test_output.data()), 0);
                EXPECT_LT(rms_dbfs(output), -80.0f) << frame;
                if (echo_cancellation && frame < 3)
                    EXPECT_GT(rms_dbfs(test_output), -25.0f) << "muting the call must not clear the microphone test";
            }
        }
    }

    TEST(VoiceProcessing, StockMicrophoneTestRemainsAudibleWithoutASystemEchoReference) {
        auto monitor = std::make_shared<MicrophoneMonitor>();
        monitor->set_threshold(kSilenceDbfs);
        constexpr auto delay_frames = driscord::media::kMicrophoneTestDelay / driscord::media::kFrameDuration;
        auto transport = driscord::media::detail::make_microphone_test_transport(
            webrtc::CreateEnvironment(),
            monitor,
            {.echo_cancellation = true, .noise_suppression = NoiseSuppression::WebRtc, .auto_gain_control = false},
            delay_frames,
            nullptr);
        ASSERT_NE(transport, nullptr);
        const auto config = transport->audio_processing_config();
        EXPECT_TRUE(config.echo_canceller.enabled);
        EXPECT_TRUE(config.noise_suppression.enabled);

        test_util::VoicedSource voice;
        std::array<int16_t, kFrame> output{};
        std::vector<int16_t> played;
        for (int frame = 0; frame < 200; ++frame) {
            const auto input = voice.frame();
            uint32_t microphone_level = 0;
            ASSERT_EQ(transport->RecordedDataIsAvailable(input.data(),
                                                         kFrame,
                                                         sizeof(int16_t),
                                                         1,
                                                         kRate,
                                                         0,
                                                         0,
                                                         0,
                                                         false,
                                                         microphone_level),
                      0);
            size_t samples_out = 0;
            ASSERT_EQ(
                transport
                    ->NeedMorePlayData(kFrame, sizeof(int16_t), 1, kRate, output.data(), samples_out, nullptr, nullptr),
                0);
            ASSERT_EQ(samples_out, kFrame);
            if (frame >= 100)
                played.insert(played.end(), output.begin(), output.end());
        }
        EXPECT_GT(rms_dbfs(played), -50.0f) << "stock AEC/NS must preserve microphone speech in the test monitor";
    }

    TEST(VoiceProcessing, OptionsSetEverySwitchAndKeepTheHighPassFilter) {
        const auto on = driscord::media::detail::to_audio_options({});
        EXPECT_EQ(on.echo_cancellation, true);
        EXPECT_EQ(on.noise_suppression, true);
        EXPECT_EQ(on.auto_gain_control, true);
        EXPECT_EQ(on.highpass_filter, true);

        const auto off = driscord::media::detail::to_audio_options(AudioProcessingSettings{
            .echo_cancellation = false,
            .noise_suppression = NoiseSuppression::Off,
            .auto_gain_control = false,
        });
        EXPECT_EQ(off.echo_cancellation, false);
        EXPECT_EQ(off.noise_suppression, false);
        EXPECT_EQ(off.auto_gain_control, false);
        EXPECT_EQ(off.highpass_filter, true);

        const auto neural = driscord::media::detail::to_audio_options(
            AudioProcessingSettings{.noise_suppression = NoiseSuppression::Rnnoise});
        EXPECT_EQ(neural.noise_suppression, false);
        EXPECT_EQ(neural.echo_cancellation, true);
    }

    TEST(VoiceProcessing, AudioProcessingConfigIsTheVoiceEnginesOnTheDesktop) {
        using Config = webrtc::AudioProcessing::Config;
        const auto on = driscord::media::detail::to_audio_processing_config({});
        EXPECT_TRUE(on.echo_canceller.enabled);
        EXPECT_TRUE(on.gain_controller1.enabled);
        EXPECT_EQ(on.gain_controller1.mode, Config::GainController1::kAdaptiveAnalog);
        EXPECT_TRUE(on.high_pass_filter.enabled);
        EXPECT_TRUE(on.noise_suppression.enabled);
        EXPECT_EQ(on.noise_suppression.level, Config::NoiseSuppression::Level::kHigh);

        const auto off = driscord::media::detail::to_audio_processing_config({
            .echo_cancellation = false,
            .noise_suppression = NoiseSuppression::Off,
            .auto_gain_control = false,
        });
        EXPECT_FALSE(off.echo_canceller.enabled);
        EXPECT_FALSE(off.gain_controller1.enabled);
        EXPECT_FALSE(off.noise_suppression.enabled);
        EXPECT_TRUE(off.high_pass_filter.enabled);

        EXPECT_FALSE(
            driscord::media::detail::to_audio_processing_config({.noise_suppression = NoiseSuppression::Rnnoise})
                .noise_suppression.enabled);
    }

    TEST(VoiceProcessing, LocalVoiceStateAnnouncesTheVoiceOrDeafenedWhileTesting) {
        struct Row {
            VoiceMode voice;
            bool microphone_test;
            VoiceMode announced;
            bool microphone_on;
            bool playout_muted;
        };
        const Row rows[] = {
            {VoiceMode::Active, false, VoiceMode::Active, true, false},
            {VoiceMode::Muted, false, VoiceMode::Muted, false, false},
            {VoiceMode::Deafened, false, VoiceMode::Deafened, false, true},
            {VoiceMode::Active, true, VoiceMode::Deafened, false, true},
            {VoiceMode::Muted, true, VoiceMode::Deafened, false, true},
            {VoiceMode::Deafened, true, VoiceMode::Deafened, false, true},
        };
        for (const auto& row : rows) {
            const LocalVoiceState state{.voice = row.voice, .microphone_test = row.microphone_test};
            SCOPED_TRACE(std::string(handlers::to_string(row.voice)) + (row.microphone_test ? " testing" : ""));
            EXPECT_EQ(state.announced(), row.announced);
            EXPECT_EQ(state.microphone_on(), row.microphone_on);
            EXPECT_EQ(state.playout_muted(), row.playout_muted);
        }
        EXPECT_EQ(LocalVoiceState{}.announced(), VoiceMode::Active);
    }

    std::vector<int16_t> numbered_frame(int16_t number, size_t samples = kFrame) {
        std::vector<int16_t> frame(samples, 0);
        frame.front() = number;
        return frame;
    }

    int16_t pop_number(MonitorDelayLine& line) {
        int16_t first = -1;
        line.pop([&first](std::span<const int16_t> frame) { first = frame.front(); });
        return first;
    }

    TEST(MonitorDelayLine, PrimesThenReturnsFramesInOrder) {
        MonitorDelayLine line(3, 2);
        for (int16_t number = 1; number <= 3; ++number) {
            EXPECT_TRUE(line.push(numbered_frame(number)));
            EXPECT_EQ(pop_number(line), -1);
        }
        for (int16_t number = 4; number <= 10; ++number) {
            EXPECT_TRUE(line.push(numbered_frame(number)));
            EXPECT_EQ(pop_number(line), number - 3);
        }
        EXPECT_EQ(line.queued(), 3U);
    }

    TEST(MonitorDelayLine, KeepsShorterFramesAndRefusesLongerOnes) {
        MonitorDelayLine line(0, 1);
        EXPECT_TRUE(line.push(numbered_frame(7, 160)));
        size_t size = 0;
        int16_t first = 0;
        EXPECT_EQ(line.pop([&](std::span<const int16_t> frame) {
            size = frame.size();
            first = frame.front();
        }),
                  160U);
        EXPECT_EQ(size, 160U);
        EXPECT_EQ(first, 7);
        EXPECT_FALSE(line.push(std::vector<int16_t>(MonitorDelayLine::kMaxFrameSamples + 1)));
        EXPECT_EQ(line.queued(), 0U);
    }

    TEST(VoiceProcessing, NoiseSuppressionNamesRoundTrip) {
        for (const auto mode : {NoiseSuppression::Off, NoiseSuppression::WebRtc, NoiseSuppression::Rnnoise}) {
            EXPECT_EQ(driscord::media::parse_noise_suppression(driscord::media::noise_suppression_name(mode)), mode);
        }
        EXPECT_EQ(driscord::media::parse_noise_suppression("true"), std::nullopt);
    }

    TEST(VoiceProcessing, LevelIsTheRmsAgainstFullScale) {
        const std::vector<float> full(kFrame, 32768.0f);
        EXPECT_NEAR(rms_dbfs(full), 0.0f, 0.01f);
        const std::vector<float> tenth(kFrame, 3276.8f);
        EXPECT_NEAR(rms_dbfs(tenth), -20.0f, 0.01f);
        EXPECT_EQ(rms_dbfs(std::vector<float>(kFrame, 0.0f)), kSilenceDbfs);
        EXPECT_EQ(rms_dbfs({}), kSilenceDbfs);
    }

    TEST(VoiceProcessing, BulkFloatS16ToS16MatchesScalarAcrossEdgeCases) {
        std::vector<float> input = {
            std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity(),
            -40000.0f,
            -32768.5f,
            -32768.0f,
            -32767.4f,
            -1.5f,
            -0.5f,
            -0.499f,
            -0.0f,
            0.0f,
            0.499f,
            0.5f,
            1.5f,
            32766.6f,
            32767.0f,
            32767.6f,
            40000.0f,
        };
        for (int i = -200; i <= 200; ++i) {
            input.push_back(static_cast<float>(i) * 163.25f);
        }
        std::vector<int16_t> bulk(input.size(), 0);
        driscord::media::float_s16_to_s16(input, bulk);
        for (size_t i = 0; i < input.size(); ++i) {
            EXPECT_EQ(bulk[i], driscord::media::float_s16_to_s16(input[i])) << "index=" << i << " value=" << input[i];
        }
    }

    TEST(VoiceProcessing, GateHoldsThroughPausesThenCloses) {
        InputGate gate;
        EXPECT_FALSE(gate.process(-60.0f, -40.0f, true));
        EXPECT_TRUE(gate.process(-30.0f, -40.0f, false));
        for (int frame = 1; frame < InputGate::kHoldFrames; ++frame) {
            EXPECT_TRUE(gate.process(-60.0f, -40.0f, false)) << frame;
        }
        EXPECT_FALSE(gate.process(-60.0f, -40.0f, false));
    }

    TEST(VoiceProcessing, AutomaticGateFollowsTheVoiceDetector) {
        InputGate gate;
        EXPECT_FALSE(gate.process(-20.0f, std::nullopt, false));
        EXPECT_TRUE(gate.process(-60.0f, std::nullopt, true));
        gate.reset();
        EXPECT_FALSE(gate.process(-60.0f, std::nullopt, false));
    }

    TEST(VoiceProcessing, MeterRisesAtOnceAndFallsSlowly) {
        LevelMeter meter;
        EXPECT_EQ(meter.update(-20.0f), -20.0f);
        EXPECT_EQ(meter.update(-80.0f), -20.0f - LevelMeter::kFallDbPerFrame);
        EXPECT_EQ(meter.update(-10.0f), -10.0f);
        for (int frame = 0; frame < 1'000; ++frame) {
            meter.update(kSilenceDbfs);
        }
        EXPECT_EQ(meter.update(kSilenceDbfs), kSilenceDbfs);
    }

    TEST(VoiceProcessing, MonitorReadsAsSilenceOnceFramesStop) {
        MicrophoneMonitor monitor;
        const auto now = MicrophoneMonitor::Clock::now();
        EXPECT_EQ(monitor.level_dbfs(now), kSilenceDbfs);
        EXPECT_FALSE(monitor.open(now));
        monitor.publish(-25.0f, true, now);
        EXPECT_EQ(monitor.level_dbfs(now + 100ms), -25.0f);
        EXPECT_TRUE(monitor.open(now + 100ms));
        EXPECT_EQ(monitor.level_dbfs(now + MicrophoneMonitor::kStale + 1ms), kSilenceDbfs);
        EXPECT_FALSE(monitor.open(now + MicrophoneMonitor::kStale + 1ms));

        EXPECT_EQ(monitor.threshold(), kSilenceDbfs);
        monitor.set_threshold(std::nullopt);
        EXPECT_EQ(monitor.threshold(), std::nullopt);
        monitor.set_threshold(-42.0f);
        EXPECT_EQ(monitor.threshold(), -42.0f);
    }

    class Processor {
    public:
        Processor()
            : processor_(driscord::media::detail::make_microphone_processor(monitor)) {
            processor_->Initialize(kRate, 1);
        }

        std::vector<float> process(const std::vector<int16_t>& pcm) {
            webrtc::AudioBuffer buffer(kRate, 1, kRate, 1, kRate, 1);
            std::copy(pcm.begin(), pcm.end(), buffer.channels()[0]);
            processor_->Process(&buffer);
            return {buffer.channels()[0], buffer.channels()[0] + kFrame};
        }

        template<typename Next>
        double output_level(int frames, Next&& next) {
            double energy = 0.0;
            for (int frame = 0; frame < frames; ++frame) {
                for (const float sample : process(next())) {
                    energy += static_cast<double>(sample) * sample;
                }
            }
            return level_of(energy, frames);
        }

        static double level_of(double energy, int frames) {
            const double mean = energy / (frames * static_cast<double>(kFrame));
            return mean > 0.0 ? 10.0 * std::log10(mean / (32768.0 * 32768.0)) : -200.0;
        }

        template<typename Next>
        int open_frames(int frames, Next&& next) {
            int open = 0;
            for (int frame = 0; frame < frames; ++frame) {
                process(next());
                open += monitor->open() ? 1 : 0;
            }
            return open;
        }

        const std::shared_ptr<MicrophoneMonitor> monitor = std::make_shared<MicrophoneMonitor>();

    private:
        std::unique_ptr<webrtc::CustomProcessing> processor_;
    };

    bool silent(std::span<const float> samples) {
        return std::ranges::all_of(samples, [](float sample) { return sample == 0.0f; });
    }

    TEST(MicrophoneProcessor, SilencesWhatIsBelowTheThreshold) {
        Processor processor;
        processor.monitor->set_threshold(-30.0f);
        test_util::NoiseSource noise;
        for (int frame = 0; frame < 20; ++frame) {
            EXPECT_TRUE(silent(processor.process(noise.frame(-45.0))));
        }
        EXPECT_FALSE(processor.monitor->open());
        EXPECT_NEAR(processor.monitor->level_dbfs(), -45.0f, 1.0f);

        const auto onset = test_util::make_tone_frame(440.0, 0);
        const auto first = processor.process(onset);
        EXPECT_TRUE(processor.monitor->open());
        EXPECT_LT(rms_dbfs(first), rms_dbfs(std::vector<float>(onset.begin(), onset.end())) - 3.0f);
        const auto tone = test_util::make_tone_frame(440.0, 1);
        const auto passed = processor.process(tone);
        EXPECT_TRUE(std::equal(passed.begin(), passed.end(), tone.begin()));
    }

    TEST(MicrophoneProcessor, RnnoiseDenoisesTheWindowsAec16KhzFormat) {
        auto monitor = std::make_shared<MicrophoneMonitor>();
        monitor->set_threshold(-100.0f);
        monitor->set_noise_suppression(NoiseSuppression::Rnnoise);
        auto processor = driscord::media::detail::make_microphone_processor(monitor);
        processor->Initialize(16'000, 1);
        test_util::NoiseSource noise;
        double before = 0;
        double after = 0;
        for (int frame = 0; frame < 200; ++frame) {
            const auto samples = noise.frame(-35.0);
            webrtc::AudioBuffer buffer(16'000, 1, 16'000, 1, 16'000, 1);
            std::copy_n(samples.begin(), 160, buffer.channels()[0]);
            processor->Process(&buffer);
            if (frame >= 100) {
                for (size_t i = 0; i < 160; ++i) {
                    before += static_cast<double>(samples[i]) * samples[i];
                    const auto value = buffer.channels()[0][i];
                    EXPECT_TRUE(std::isfinite(value));
                    after += static_cast<double>(value) * value;
                }
            }
        }
        EXPECT_GT(before, 0);
        EXPECT_LT(after, before / 4) << "16 kHz RNNoise must reduce noise rather than bypass it";
        EXPECT_TRUE(monitor->open());
    }

    TEST(MicrophoneProcessor, RnnoiseDenoisesThroughApmAtEachDeviceRate) {
        for (const int rate : {16'000, 32'000, 44'100, 48'000}) {
            for (const bool aec : {false, true}) {
                SCOPED_TRACE(::testing::Message() << rate << " Hz, AEC=" << aec);
                auto monitor = std::make_shared<MicrophoneMonitor>();
                monitor->set_threshold(-100.0f);
                monitor->set_noise_suppression(NoiseSuppression::Rnnoise);
                auto apm = webrtc::BuiltinAudioProcessingBuilder(driscord::media::detail::to_audio_processing_config({
                                                                     .echo_cancellation = aec,
                                                                     .noise_suppression = NoiseSuppression::Rnnoise,
                                                                     .auto_gain_control = false,
                                                                 }))
                               .SetCapturePostProcessing(driscord::media::detail::make_microphone_processor(monitor))
                               .Build(webrtc::CreateEnvironment());
                ASSERT_NE(apm, nullptr);
                const webrtc::StreamConfig format(rate, 1);
                std::vector<float> input(static_cast<size_t>(rate / 100));
                std::vector<float> output(input.size());
                const float* source[] = {input.data()};
                float* destination[] = {output.data()};
                test_util::NoiseSource noise;
                double before = 0;
                double after = 0;
                for (int frame = 0; frame < 200; ++frame) {
                    const auto samples = noise.frame(-35.0, rate);
                    std::transform(samples.begin(), samples.end(), input.begin(), [](int16_t sample) {
                        return static_cast<float>(sample) / 32768.0f;
                    });
                    ASSERT_EQ(apm->set_stream_delay_ms(0), webrtc::AudioProcessing::kNoError);
                    ASSERT_EQ(apm->ProcessStream(source, format, format, destination),
                              webrtc::AudioProcessing::kNoError);
                    if (frame >= 100) {
                        for (size_t i = 0; i < input.size(); ++i) {
                            before += static_cast<double>(input[i]) * input[i];
                            ASSERT_TRUE(std::isfinite(output[i]));
                            after += static_cast<double>(output[i]) * output[i];
                        }
                    }
                }
                EXPECT_GT(before, 0);
                EXPECT_LT(after, before / 4) << "RNNoise must reduce noise through the real APM";
            }
        }
    }

    TEST(MicrophoneProcessor, RenderAudioDoesNotBecomeMicrophoneAudioWhenCaptureIsSilent) {
        for (const auto mode : {NoiseSuppression::Off, NoiseSuppression::WebRtc, NoiseSuppression::Rnnoise}) {
            SCOPED_TRACE(static_cast<int>(mode));
            auto monitor = std::make_shared<MicrophoneMonitor>();
            monitor->set_threshold(-100.0f);
            monitor->set_noise_suppression(mode);
            auto apm = webrtc::BuiltinAudioProcessingBuilder(
                           driscord::media::detail::to_audio_processing_config({.noise_suppression = mode}))
                           .SetCapturePostProcessing(driscord::media::detail::make_microphone_processor(monitor))
                           .Build(webrtc::CreateEnvironment());
            ASSERT_NE(apm, nullptr);
            const webrtc::StreamConfig format(kRate, 1);
            std::array<int16_t, kFrame> output{};
            const std::array<int16_t, kFrame> silence{};
            double sine = 0;
            double cosine = 0;
            for (int frame = 0; frame < 200; ++frame) {
                auto render = test_util::make_tone_frame(880.0, frame);
                ASSERT_EQ(apm->ProcessReverseStream(render.data(), format, format, render.data()),
                          webrtc::AudioProcessing::kNoError);
                apm->set_stream_analog_level(128);
                ASSERT_EQ(apm->set_stream_delay_ms(0), webrtc::AudioProcessing::kNoError);
                ASSERT_EQ(apm->ProcessStream(silence.data(), format, format, output.data()),
                          webrtc::AudioProcessing::kNoError);
                for (size_t i = 0; i < output.size(); ++i) {
                    const double phase = 2.0 * std::numbers::pi * 880.0 * (frame * kFrame + i) / kRate;
                    sine += output[i] * std::sin(phase);
                    cosine += output[i] * std::cos(phase);
                }
            }
            // Measure the render tone, allowing AEC/AGC to generate unrelated comfort noise.
            const double leaked_amplitude = 2.0 * std::hypot(sine, cosine) / (200 * kFrame);
            EXPECT_LT(leaked_amplitude, 12.0) << "render tone must be at least 60 dB below its 12000 input amplitude";
        }
    }

    TEST(MicrophoneProcessor, OpenGatePassesSoundUntouched) {
        Processor processor;
        test_util::NoiseSource noise;
        processor.process(noise.frame(-60.0));
        const auto frame = noise.frame(-60.0);
        const auto passed = processor.process(frame);
        EXPECT_TRUE(processor.monitor->open());
        EXPECT_TRUE(std::equal(passed.begin(), passed.end(), frame.begin()));
    }

    TEST(MicrophoneProcessor, InputGainScalesTheLevelAndTheOutput) {
        Processor processor;
        const auto tone = test_util::make_tone_frame(440.0, 0, 4'000);
        const float level = rms_dbfs(std::vector<float>(tone.begin(), tone.end()));
        processor.process(tone);

        processor.monitor->set_input_gain(2.0f);
        const auto louder = processor.process(tone);
        EXPECT_NEAR(rms_dbfs(louder), level + 6.02f, 0.1f);
        EXPECT_NEAR(processor.monitor->level_dbfs(), level + 6.02f, 0.1f);

        processor.monitor->set_input_gain(8.0f);
        EXPECT_EQ(processor.monitor->input_gain(), driscord::media::kMaxGain);
        const auto loud = test_util::make_tone_frame(440.0, 1, 30'000);
        for (const float sample : processor.process(loud)) {
            EXPECT_LE(std::abs(sample), 32768.0f);
        }

        processor.monitor->set_input_gain(0.0f);
        processor.monitor->set_threshold(-60.0f);
        for (int frame = 0; frame < 40; ++frame) {
            EXPECT_TRUE(silent(processor.process(tone)));
        }
        EXPECT_FALSE(processor.monitor->open());
    }

    TEST(MicrophoneProcessor, RnnoiseRemovesTheRoomAndKeepsTheVoice) {
        Processor processor;
        processor.monitor->set_noise_suppression(NoiseSuppression::Rnnoise);
        test_util::NoiseSource room;
        auto noise = [&] { return room.frame(-30.0); };
        processor.output_level(100, noise);

        EXPECT_LT(processor.output_level(200, noise), -60.0);

        test_util::VoicedSource reference;
        double voice_energy = 0.0;
        for (int frame = 0; frame < 200; ++frame) {
            for (const int16_t sample : reference.frame(8'000.0)) {
                voice_energy += static_cast<double>(sample) * sample;
            }
        }
        test_util::NoisySpeech speech(-30.0);
        EXPECT_NEAR(processor.output_level(200, speech), Processor::level_of(voice_energy, 200), 3.0);
    }

    TEST(MicrophoneProcessor, AutomaticGateTakesRnnoiseSpeechDetection) {
        Processor processor;
        processor.monitor->set_noise_suppression(NoiseSuppression::Rnnoise);
        processor.monitor->set_threshold(std::nullopt);
        test_util::NoiseSource room;
        auto noise = [&] { return room.frame(-30.0); };

        processor.open_frames(100, noise);
        EXPECT_LE(processor.open_frames(200, noise), 10);
        EXPECT_GE(processor.open_frames(200, test_util::NoisySpeech(-30.0)), 180);
    }

    TEST(MicrophoneProcessor, AutomaticGateOpensOnSpeechNotOnNoise) {
        Processor processor;
        processor.monitor->set_threshold(std::nullopt);
        test_util::NoiseSource noise;

        processor.open_frames(100, [&] { return noise.frame(-45.0); });
        EXPECT_LE(processor.open_frames(200, [&] { return noise.frame(-45.0); }), 20);

        EXPECT_GE(processor.open_frames(200, test_util::NoisySpeech(-45.0, 6'000.0)), 140);
    }

    TEST(EchoReference, ShortMuteAndRepeatedPttPreserveConvergedEchoSuppression) {
        using driscord::media::detail::EchoReference;
        auto reference = std::make_shared<EchoReference>();
        webrtc::AudioProcessing::Config config;
        config.pipeline.maximum_internal_processing_rate = kRate;
        config.echo_canceller.enabled = true;
        config.high_pass_filter.enabled = true;
        auto apm = webrtc::BuiltinAudioProcessingBuilder(config)
                       .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, true))
                       .Build(webrtc::CreateEnvironment());
        ASSERT_NE(apm, nullptr);

        const webrtc::StreamConfig mono(kRate, 1);
        const webrtc::StreamConfig stereo(kRate, 2);
        test_util::NoiseSource playback(77);
        std::deque<std::vector<int16_t>> mic_delay(2, std::vector<int16_t>(kFrame, 0));
        std::array<int16_t, kFrame> output{};
        std::array<int16_t, kFrame * 2> silent_render{};

        auto step = [&](std::span<const int16_t> extra_speech = {}) {
            const auto sound = playback.frame(-18.0, kRate);
            const auto loopback = test_util::interleave_stereo(sound, sound);
            mic_delay.push_back(sound);
            auto mic = std::move(mic_delay.front());
            mic_delay.pop_front();
            for (size_t i = 0; i < kFrame; ++i) {
                int32_t sample = static_cast<int32_t>(mic[i]) / 5;
                if (!extra_speech.empty()) {
                    sample += extra_speech[i];
                }
                mic[i] = static_cast<int16_t>(std::clamp(sample, -32768, 32767));
            }
            EXPECT_TRUE(reference->submit(loopback));
            EXPECT_EQ(apm->ProcessReverseStream(silent_render.data(), stereo, stereo, silent_render.data()), 0);
            EXPECT_EQ(apm->set_stream_delay_ms(0), 0);
            EXPECT_EQ(apm->ProcessStream(mic.data(), mono, mono, output.data()), 0);
            double in_e = 0.0;
            double out_e = 0.0;
            for (size_t i = 0; i < kFrame; ++i) {
                in_e += static_cast<double>(mic[i]) * mic[i];
                out_e += static_cast<double>(output[i]) * output[i];
            }
            return std::pair{in_e, out_e};
        };

        // Converge AEC3 for 3 seconds.
        for (int f = 0; f < 300; ++f) {
            (void) step();
        }

        // Exercise rapid PTT mute/unmute intervals and verify converged echo suppression survives.
        for (const int mute_frames : {1, 3, 5, 10, 30}) {
            SCOPED_TRACE(::testing::Message() << "PTT mute " << mute_frames * 10 << " ms");
            reference->set_muted(true);
            for (int f = 0; f < mute_frames; ++f) {
                (void) step();
                EXPECT_LT(rms_dbfs(output), -80.0f);
            }
            reference->set_muted(false);
            double in_e = 0.0;
            double out_e = 0.0;
            for (int f = 0; f < 40; ++f) {
                const auto [ie, oe] = step();
                if (f >= 4) {
                    in_e += ie;
                    out_e += oe;
                }
            }
            ASSERT_GT(in_e, 0.0);
            const double erle_db = out_e > 0.0 ? 10.0 * std::log10(in_e / out_e) : 100.0;
            EXPECT_GT(erle_db, 25.0) << "short PTT mute must retain converged echo cancellation";
        }
    }

    TEST(EchoReference, SustainedMuteAndImmediateDoubleTalkOnUnmutePreserveSuppressionAndSpeech) {
        using driscord::media::detail::EchoReference;
        for (const auto ns : {NoiseSuppression::Off, NoiseSuppression::WebRtc, NoiseSuppression::Rnnoise}) {
            SCOPED_TRACE(::testing::Message() << "NS=" << static_cast<int>(ns));
            auto reference = std::make_shared<EchoReference>();
            auto monitor = std::make_shared<MicrophoneMonitor>();
            monitor->set_noise_suppression(ns);
            monitor->set_threshold(kSilenceDbfs);
            const AudioProcessingSettings settings{
                .echo_cancellation = true,
                .noise_suppression = ns,
                .auto_gain_control = true,
            };
            auto apm =
                webrtc::BuiltinAudioProcessingBuilder(driscord::media::detail::to_audio_processing_config(settings))
                    .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, true))
                    .SetCapturePostProcessing(driscord::media::detail::make_microphone_processor(monitor))
                    .Build(webrtc::CreateEnvironment());
            ASSERT_NE(apm, nullptr);

            auto mic_test =
                webrtc::BuiltinAudioProcessingBuilder(driscord::media::detail::to_audio_processing_config(settings))
                    .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, false))
                    .Build(webrtc::CreateEnvironment());
            ASSERT_NE(mic_test, nullptr);

            const webrtc::StreamConfig mono(kRate, 1);
            const webrtc::StreamConfig stereo(kRate, 2);
            test_util::NoiseSource playback(55);
            test_util::VoicedSource voice;
            std::deque<std::vector<int16_t>> mic_delay(2, std::vector<int16_t>(kFrame, 0));
            std::array<int16_t, kFrame> output{};
            std::array<int16_t, kFrame> test_output{};
            std::array<int16_t, kFrame * 2> silent_render{};

            auto run_frame = [&](bool with_speech) {
                const auto sound = playback.frame(-18.0, kRate);
                const auto loopback = test_util::interleave_stereo(sound, sound);
                mic_delay.push_back(sound);
                auto mic = std::move(mic_delay.front());
                mic_delay.pop_front();
                const auto speech = voice.frame(with_speech ? 8'000.0 : 0.0, kRate);
                for (size_t i = 0; i < kFrame; ++i) {
                    const int32_t mixed = static_cast<int32_t>(mic[i]) / 5 + speech[i];
                    mic[i] = static_cast<int16_t>(std::clamp(mixed, -32768, 32767));
                }
                EXPECT_TRUE(reference->submit(loopback));
                EXPECT_EQ(apm->ProcessReverseStream(silent_render.data(), stereo, stereo, silent_render.data()), 0);
                apm->set_stream_analog_level(128);
                EXPECT_EQ(apm->set_stream_delay_ms(0), 0);
                EXPECT_EQ(apm->ProcessStream(mic.data(), mono, mono, output.data()), 0);
                return std::tuple{mic, speech};
            };

            // Converge before mute.
            for (int f = 0; f < 250; ++f) {
                (void) run_frame(false);
            }

            // Sustained mute for 1.5s while playback continues loudly.
            reference->set_muted(true);
            for (int f = 0; f < 150; ++f) {
                (void) run_frame(true);
                EXPECT_LT(rms_dbfs(output), -80.0f) << "muted frame " << f;
                // Concurrent microphone test (respect_mute=false) remains audible during call mute.
                const auto tone = test_util::make_tone_frame(440.0, static_cast<size_t>(f));
                mic_test->set_stream_analog_level(128);
                EXPECT_EQ(mic_test->set_stream_delay_ms(0), 0);
                EXPECT_EQ(mic_test->ProcessStream(tone.data(), mono, mono, test_output.data()), 0);
                if (f >= 10) {
                    EXPECT_GT(rms_dbfs(test_output), -30.0f) << "mic test must remain audible at frame " << f;
                }
            }
            EXPECT_EQ(monitor->level_dbfs(), kSilenceDbfs);

            // Unmute into active echo and verify clean recovery.
            reference->set_muted(false);
            double echo_in = 0.0;
            double echo_out = 0.0;
            for (int f = 0; f < 150; ++f) {
                const auto [mic, speech] = run_frame(false);
                if (f >= 4) {
                    for (size_t i = 0; i < kFrame; ++i) {
                        echo_in += static_cast<double>(mic[i]) * mic[i];
                        echo_out += static_cast<double>(output[i]) * output[i];
                    }
                }
            }
            ASSERT_GT(echo_in, 0.0);
            EXPECT_GT(echo_out > 0.0 ? 10.0 * std::log10(echo_in / echo_out) : 100.0, 15.0);

            // Double-talk immediately on the first unmuted frame with production automatic gating.
            for (const bool immediate_speech : {true, false}) {
                SCOPED_TRACE(::testing::Message() << "immediate_speech=" << immediate_speech);
                auto dt_ref = std::make_shared<EchoReference>();
                auto dt_monitor = std::make_shared<MicrophoneMonitor>();
                dt_monitor->set_noise_suppression(ns);
                dt_monitor->set_threshold(ns == NoiseSuppression::Off ? std::optional<float>(kSilenceDbfs)
                                                                      : std::nullopt);
                auto dt_apm =
                    webrtc::BuiltinAudioProcessingBuilder(driscord::media::detail::to_audio_processing_config(settings))
                        .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(dt_ref, true))
                        .SetCapturePostProcessing(driscord::media::detail::make_microphone_processor(dt_monitor))
                        .Build(webrtc::CreateEnvironment());
                ASSERT_NE(dt_apm, nullptr);

                test_util::NoiseSource dt_playback(88);
                test_util::VoicedSource dt_voice;
                std::deque<std::vector<int16_t>> dt_delay(2, std::vector<int16_t>(kFrame, 0));
                std::array<int16_t, kFrame> dt_out{};
                auto dt_step = [&](bool with_speech) {
                    const auto sound = dt_playback.frame(-18.0, kRate);
                    const auto loopback = test_util::interleave_stereo(sound, sound);
                    dt_delay.push_back(sound);
                    auto mic = std::move(dt_delay.front());
                    dt_delay.pop_front();
                    const auto speech = dt_voice.frame(with_speech ? 8'000.0 : 0.0, kRate);
                    for (size_t i = 0; i < kFrame; ++i) {
                        const int32_t mixed = static_cast<int32_t>(mic[i]) / 5 + speech[i];
                        mic[i] = static_cast<int16_t>(std::clamp(mixed, -32768, 32767));
                    }
                    EXPECT_TRUE(dt_ref->submit(loopback));
                    EXPECT_EQ(dt_apm->ProcessReverseStream(silent_render.data(), stereo, stereo, silent_render.data()),
                              0);
                    dt_apm->set_stream_analog_level(128);
                    EXPECT_EQ(dt_apm->set_stream_delay_ms(0), 0);
                    EXPECT_EQ(dt_apm->ProcessStream(mic.data(), mono, mono, dt_out.data()), 0);
                    return speech;
                };

                for (int f = 0; f < 250; ++f) {
                    (void) dt_step(!immediate_speech && f >= 200);
                }
                dt_ref->set_muted(true);
                for (int f = 0; f < 150; ++f) {
                    (void) dt_step(false);
                }
                dt_ref->set_muted(false);

                if (immediate_speech) {
                    // Speech starts on frame 0 of unmute while playback continues.
                    // Account for the existing 4-frame (40 ms) capture_delay_ pipeline.
                    double attack_in = 0.0;
                    double attack_out = 0.0;
                    double sustained_in = 0.0;
                    double sustained_out = 0.0;
                    int attack_open = 0;
                    for (int f = 0; f < 104; ++f) {
                        const auto speech = dt_step(true);
                        if (f >= 4 && f < 34) {
                            if (dt_monitor->open()) {
                                ++attack_open;
                            }
                            for (size_t i = 0; i < kFrame; ++i) {
                                attack_in += static_cast<double>(speech[i]) * speech[i];
                                attack_out += static_cast<double>(dt_out[i]) * dt_out[i];
                            }
                        } else if (f >= 34) {
                            for (size_t i = 0; i < kFrame; ++i) {
                                sustained_in += static_cast<double>(speech[i]) * speech[i];
                                sustained_out += static_cast<double>(dt_out[i]) * dt_out[i];
                            }
                        }
                    }
                    EXPECT_GT(attack_open, 10) << "gate must open during immediate unmute speech attack";
                    ASSERT_GT(attack_in, 0.0);
                    EXPECT_GT(attack_out, attack_in / 10.0) << "immediate unmute speech attack must survive";
                    ASSERT_GT(sustained_in, 0.0);
                    const double sustained_min =
                        ns == NoiseSuppression::Rnnoise ? sustained_in / 200.0 : sustained_in / 8.0;
                    EXPECT_GT(sustained_out, sustained_min) << "sustained double-talk must survive";
                } else {
                    // After loud pre-mute near-end speech and sustained mute, all 4 delay-refill frames
                    // immediately following unmute must remain silent (no pre-mute suppression-filter glitch).
                    const std::array<int16_t, kFrame> silence{};
                    for (int f = 0; f < 4; ++f) {
                        EXPECT_TRUE(dt_ref->submit(EchoReference::Frame{}));
                        EXPECT_EQ(
                            dt_apm->ProcessReverseStream(silent_render.data(), stereo, stereo, silent_render.data()),
                            0);
                        dt_apm->set_stream_analog_level(128);
                        EXPECT_EQ(dt_apm->set_stream_delay_ms(0), 0);
                        EXPECT_EQ(dt_apm->ProcessStream(silence.data(), mono, mono, dt_out.data()), 0);
                        EXPECT_LT(rms_dbfs(dt_out), -80.0f)
                            << "pre-mute speech transient leaked on unmute refill frame " << f;
                    }
                }
            }
        }
    }

    TEST(EchoReference, MuteUnmuteBetweenCallbacksAndAecToggleWhileMutedRemainSafe) {
        using driscord::media::detail::EchoReference;
        auto reference = std::make_shared<EchoReference>();
        webrtc::AudioProcessing::Config config;
        config.pipeline.maximum_internal_processing_rate = kRate;
        config.echo_canceller.enabled = true;
        config.echo_canceller.enforce_high_pass_filtering = false;
        auto apm = webrtc::BuiltinAudioProcessingBuilder(config)
                       .SetEchoControlFactory(driscord::media::detail::make_echo_control_factory(reference, true))
                       .Build(webrtc::CreateEnvironment());
        ASSERT_NE(apm, nullptr);

        const webrtc::StreamConfig mono(kRate, 1);
        std::array<int16_t, kFrame> output{};
        const std::array<int16_t, kFrame> silence{};

        // Fill the 4-frame capture delay with loud tone.
        for (int f = 0; f < 10; ++f) {
            const auto tone = test_util::make_tone_frame(440.0, static_cast<size_t>(f));
            ASSERT_EQ(apm->ProcessStream(tone.data(), mono, mono, output.data()), 0);
        }
        // Mute AND unmute between two callbacks: capture_epoch must still clear the 4-frame capture_delay_.
        // Frame 0 may flush AEC3's 64-sample BlockFramer tail; frames 1..5 must be silent instead of 40 ms of tone.
        reference->set_muted(true);
        reference->set_muted(false);
        for (int f = 0; f < 6; ++f) {
            ASSERT_EQ(apm->ProcessStream(silence.data(), mono, mono, output.data()), 0);
            if (f >= 1) {
                EXPECT_LT(rms_dbfs(output), -80.0f) << "stale pre-mute audio leaked on frame " << f;
            }
        }

        // Enter sustained mute, then disable AEC while muted: must never leak live microphone input.
        reference->set_muted(true);
        for (int f = 0; f < 120; ++f) {
            const auto tone = test_util::make_tone_frame(440.0, static_cast<size_t>(f));
            ASSERT_EQ(apm->ProcessStream(tone.data(), mono, mono, output.data()), 0);
            EXPECT_LT(rms_dbfs(output), -80.0f);
        }
        reference->set_enabled(false);
        for (int f = 0; f < 20; ++f) {
            const auto tone = test_util::make_tone_frame(440.0, static_cast<size_t>(f));
            ASSERT_EQ(apm->ProcessStream(tone.data(), mono, mono, output.data()), 0);
            EXPECT_LT(rms_dbfs(output), -80.0f) << "AEC-off while muted leaked at frame " << f;
        }
        // Unmuting with AEC still disabled must pass through immediately without capture delay.
        reference->set_muted(false);
        const auto tone = test_util::make_tone_frame(440.0, 0);
        ASSERT_EQ(apm->ProcessStream(tone.data(), mono, mono, output.data()), 0);
        EXPECT_GT(rms_dbfs(output), -20.0f);
    }

    TEST(EchoReference, ConcurrentRenderDuringSustainedMuteAndStaleLoopbackTransitionsIsRaceFree) {
        using driscord::media::detail::EchoReference;
        auto reference = std::make_shared<EchoReference>();
        auto factory = driscord::media::detail::make_echo_control_factory(reference, true);
        auto control = factory->Create(webrtc::CreateEnvironment(), kRate, 2, 1);
        ASSERT_NE(control, nullptr);

        std::atomic<bool> stop{false};
        std::atomic<uint64_t> render_calls{0};
        std::thread render_thread([&] {
            webrtc::AudioBuffer render(kRate, 2, kRate, 2, kRate, 2);
            const auto tone = test_util::make_tone_frame(440.0, 0);
            const auto stereo = test_util::interleave_stereo(tone, tone);
            render.CopyFrom(stereo.data(), webrtc::StreamConfig(kRate, 2));
            while (!stop.load(std::memory_order_relaxed)) {
                control->AnalyzeRender(&render);
                render_calls.fetch_add(1, std::memory_order_relaxed);
            }
        });

        webrtc::AudioBuffer capture(kRate, 1, kRate, 1, kRate, 1);
        EchoReference::Frame loopback{};
        auto wait_render = [&] {
            const uint64_t start = render_calls.load(std::memory_order_relaxed);
            while (render_calls.load(std::memory_order_relaxed) == start) {
                std::this_thread::yield();
            }
        };
        auto process_live = [&](int frame_index) {
            const auto tone = test_util::make_tone_frame(770.0, static_cast<size_t>(frame_index));
            for (size_t i = 0; i < kFrame; ++i) {
                capture.channels()[0][i] = static_cast<float>(tone[i]);
            }
            control->AnalyzeCapture(&capture);
            capture.SplitIntoFrequencyBands();
            control->ProcessCapture(&capture, false);
            capture.MergeFrequencyBands();
        };

        // 1. Native -> Loopback -> naturally stale Loopback -> Native (with live capture).
        for (int f = 0; f < 10; ++f) {
            wait_render();
            process_live(f);
        }
        for (int f = 10; f < 25; ++f) {
            EXPECT_TRUE(reference->submit(loopback, EchoReference::Clock::now()));
            wait_render();
            process_live(f);
        }
        // Submit stale timestamp so loopback ages out without calling reset().
        EXPECT_TRUE(reference->submit(loopback, EchoReference::Clock::now() - 1s));
        for (int f = 25; f < 40; ++f) {
            wait_render();
            process_live(f);
        }

        // 2. Sustained mute (1.3 s) while concurrent render thread runs, then unmute.
        reference->set_muted(true);
        for (int f = 40; f < 170; ++f) {
            if (f == 40 || f == 145) {
                wait_render();
            }
            process_live(f);
            if (f >= 41) {
                EXPECT_LT(rms_dbfs(std::span<const float>(capture.channels_const()[0], kFrame)), -80.0f)
                    << "muted capture leaked at frame " << f;
            }
        }
        reference->set_muted(false);
        wait_render();
        for (int f = 170; f < 190; ++f) {
            process_live(f);
        }
        EXPECT_GT(rms_dbfs(std::span<const float>(capture.channels_const()[0], kFrame)), -30.0f)
            << "live capture must resume cleanly after sustained mute";

        stop.store(true, std::memory_order_relaxed);
        render_thread.join();
    }

    TEST(MicrophoneProcessor, DigitalZeroBypassPreservesGateMeterAndImmediateWakeUp) {
        for (const auto mode : {NoiseSuppression::Off, NoiseSuppression::WebRtc, NoiseSuppression::Rnnoise}) {
            SCOPED_TRACE(::testing::Message() << "mode=" << static_cast<int>(mode));
            Processor processor;
            processor.monitor->set_noise_suppression(mode);
            processor.monitor->set_threshold(std::nullopt);

            // Speak loudly so gate opens and meter rises high.
            test_util::VoicedSource voice;
            for (int f = 0; f < 40; ++f) {
                (void) processor.process(voice.frame(10'000.0));
            }
            ASSERT_TRUE(processor.monitor->open());
            const float peak_before_silence = processor.monitor->level_dbfs();
            ASSERT_GT(peak_before_silence, -30.0f);

            // Feed 200 frames of exact digital zero across drain boundary (0, 1, 4, 16, 29, 30, 31, 100, 200).
            const std::vector<int16_t> zero(kFrame, 0);
            float prev_meter = peak_before_silence;
            for (int f = 0; f < 200; ++f) {
                const auto out = processor.process(zero);
                if (f >= 40) {
                    EXPECT_TRUE(silent(out)) << "frame " << f;
                    EXPECT_FALSE(processor.monitor->open()) << "frame " << f;
                }
                const float cur_meter = processor.monitor->level_dbfs();
                EXPECT_LE(cur_meter, prev_meter + 0.01f) << "meter must decay monotonically at frame " << f;
                if (prev_meter > kSilenceDbfs + 1.0f) {
                    EXPECT_NEAR(cur_meter, std::max(kSilenceDbfs, prev_meter - LevelMeter::kFallDbPerFrame), 0.05f)
                        << "meter decay rate must continue during bypass at frame " << f;
                }
                prev_meter = cur_meter;
            }
            EXPECT_EQ(processor.monitor->level_dbfs(), kSilenceDbfs);

            // Wake immediately on speech without clipping the attack.
            int opened = 0;
            for (int f = 0; f < 30; ++f) {
                (void) processor.process(voice.frame(10'000.0));
                if (processor.monitor->open()) {
                    ++opened;
                }
            }
            EXPECT_GT(opened, 20) << "wake-up from digital-zero bypass must open promptly";
        }
    }

    TEST(MicrophoneProcessor, DigitalZeroBypassRespectsEdgeCases) {
        // 1. RNNoise threshold = 0% (including live change during bypass) must still open the gate.
        {
            Processor processor;
            processor.monitor->set_noise_suppression(NoiseSuppression::Rnnoise);
            processor.monitor->set_threshold(std::nullopt);
            processor.monitor->set_rnnoise_threshold(80.0f);
            const std::vector<int16_t> zero(kFrame, 0);
            for (int f = 0; f < 80; ++f) {
                (void) processor.process(zero);
            }
            EXPECT_FALSE(processor.monitor->open());
            processor.monitor->set_rnnoise_threshold(0.0f);
            (void) processor.process(zero);
            EXPECT_TRUE(processor.monitor->open()) << "RNNoise threshold 0% must open even during silent bypass";
        }

        // 2. +/-1 PCM dither and single nonzero sample must never be treated as digital zero.
        {
            Processor processor;
            processor.monitor->set_noise_suppression(NoiseSuppression::Off);
            processor.monitor->set_threshold(kSilenceDbfs);
            const std::vector<int16_t> zero(kFrame, 0);
            for (int f = 0; f < 50; ++f) {
                (void) processor.process(zero);
            }
            EXPECT_FALSE(processor.monitor->open());
            std::vector<int16_t> dither(kFrame, 1);
            const auto dither_out = processor.process(dither);
            EXPECT_TRUE(processor.monitor->open()) << "+/-1 PCM dither must wake bypass immediately";
            EXPECT_NE(dither_out[kFrame - 1], 0.0f);

            for (int f = 0; f < 80; ++f) {
                (void) processor.process(zero);
            }
            EXPECT_FALSE(processor.monitor->open());
            std::vector<int16_t> impulse(kFrame, 0);
            impulse[kFrame - 1] = 100;
            const auto out = processor.process(impulse);
            EXPECT_TRUE(processor.monitor->open()) << "single nonzero sample must wake bypass immediately";
            EXPECT_NE(out[kFrame - 1], 0.0f);
        }

        // 3. Input gain 1 -> 0 -> 1 transitions cleanly through zero bypass and wakes immediately.
        {
            Processor processor;
            processor.monitor->set_noise_suppression(NoiseSuppression::Rnnoise);
            processor.monitor->set_threshold(-50.0f);
            test_util::VoicedSource voice;
            for (int f = 0; f < 10; ++f) {
                (void) processor.process(voice.frame(8'000.0));
            }
            EXPECT_TRUE(processor.monitor->open());
            processor.monitor->set_input_gain(0.0f);
            for (int f = 0; f < 80; ++f) {
                const auto out = processor.process(voice.frame(8'000.0));
                if (f >= 35) {
                    EXPECT_TRUE(silent(out)) << "frame " << f;
                }
            }
            EXPECT_FALSE(processor.monitor->open());
            processor.monitor->set_input_gain(1.0f);
            double woke_energy = 0.0;
            for (int f = 0; f < 10; ++f) {
                for (float s : processor.process(voice.frame(8'000.0))) {
                    woke_energy += static_cast<double>(s) * s;
                }
            }
            EXPECT_TRUE(processor.monitor->open());
            EXPECT_GT(Processor::level_of(woke_energy, 10), -35.0);
        }

        // 4. Right-channel-only non-zero audio in a stereo buffer must never trigger bypass.
        {
            auto monitor = std::make_shared<MicrophoneMonitor>();
            monitor->set_noise_suppression(NoiseSuppression::Rnnoise);
            monitor->set_threshold(kSilenceDbfs);
            auto proc = driscord::media::detail::make_microphone_processor(monitor);
            proc->Initialize(kRate, 2);
            webrtc::AudioBuffer stereo(kRate, 2, kRate, 2, kRate, 2);
            const auto tone = test_util::make_tone_frame(440.0, 0, 8'000);
            for (int f = 0; f < 60; ++f) {
                std::fill_n(stereo.channels()[0], kFrame, 0.0f);
                for (size_t i = 0; i < kFrame; ++i) {
                    stereo.channels()[1][i] = static_cast<float>(tone[i]);
                }
                proc->Process(&stereo);
            }
            EXPECT_GT(monitor->level_dbfs(), -35.0f) << "right-channel audio must not be bypassed";
        }
    }

} // namespace
