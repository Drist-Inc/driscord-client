#include "media/audio/microphone/test.hpp"
#include "media/audio/format.hpp"
#include "media/audio/microphone/voice_processing.hpp"
#include "media/audio/pcm.hpp"

#include "media_generators.hpp"

#include "api/environment/environment_factory.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace {

    using driscord::media::AudioProcessingSettings;
    using driscord::media::kSampleRateHz;
    using driscord::media::kSilenceDbfs;
    using driscord::media::MicrophoneMonitor;
    using driscord::media::NoiseSuppression;
    using driscord::media::detail::MicrophoneTestTransport;

    constexpr AudioProcessingSettings kUnprocessed{
        .echo_cancellation = false,
        .noise_suppression = NoiseSuppression::Off,
        .auto_gain_control = false,
    };
    constexpr size_t kDelayFrames = 40;
    const double kToneDbfs = 20.0 * std::log10(12'000.0 / std::sqrt(2.0) / 32'768.0);

    double level_of(const std::vector<int16_t>& samples) { return driscord::media::rms_dbfs(samples); }

    class TestDevice {
    public:
        explicit TestDevice(AudioProcessingSettings settings = kUnprocessed)
            : transport(driscord::media::detail::make_microphone_test_transport(environment,
                                                                                monitor,
                                                                                settings,
                                                                                kDelayFrames)) {}

        int32_t record(int rate_hz = kSampleRateHz, size_t channels = 1) {
            const auto mono = test_util::make_tone_frame(440.0, recorded_++, 12'000, rate_hz);
            std::vector<int16_t> interleaved;
            for (const int16_t sample : mono) {
                interleaved.insert(interleaved.end(), channels, sample);
            }
            uint32_t new_level = 0;
            return transport->RecordedDataIsAvailable(interleaved.data(),
                                                      mono.size(),
                                                      channels * sizeof(int16_t),
                                                      channels,
                                                      static_cast<uint32_t>(rate_hz),
                                                      0,
                                                      0,
                                                      0,
                                                      false,
                                                      new_level);
        }

        std::vector<int16_t> play(int rate_hz = kSampleRateHz, size_t channels = 1) {
            const size_t frames = driscord::media::frames_per_10ms(rate_hz);
            std::vector<int16_t> out(frames * channels, 1'234);
            size_t samples_out = 0;
            int64_t elapsed_ms = 0;
            int64_t ntp_ms = 0;
            EXPECT_EQ(transport->NeedMorePlayData(frames,
                                                  channels * sizeof(int16_t),
                                                  channels,
                                                  static_cast<uint32_t>(rate_hz),
                                                  out.data(),
                                                  samples_out,
                                                  &elapsed_ms,
                                                  &ntp_ms),
                      0);
            EXPECT_EQ(samples_out, out.size());
            return out;
        }

        const webrtc::Environment environment = webrtc::CreateEnvironment();
        const std::shared_ptr<MicrophoneMonitor> monitor = std::make_shared<MicrophoneMonitor>();
        const std::shared_ptr<MicrophoneTestTransport> transport;

    private:
        size_t recorded_ = 0;
    };

    TEST(MicrophoneTest, PlaysTheMicrophoneBackAfterTheDelay) {
        TestDevice device;
        ASSERT_NE(device.transport, nullptr);
        for (size_t frame = 0; frame < kDelayFrames; ++frame) {
            ASSERT_EQ(device.record(), 0);
            EXPECT_EQ(level_of(device.play()), kSilenceDbfs) << frame;
        }
        std::vector<int16_t> played;
        for (size_t frame = 0; frame < 60; ++frame) {
            ASSERT_EQ(device.record(), 0);
            const auto out = device.play();
            EXPECT_GT(level_of(out), -40.0) << frame;
            if (frame >= 20) {
                played.insert(played.end(), out.begin(), out.end());
            }
        }
        EXPECT_NEAR(level_of(played), kToneDbfs, 1.0);
    }

    TEST(MicrophoneTest, TheEchoFollowsTheVolume) {
        TestDevice device;
        const auto steady_level = [&device] {
            std::vector<int16_t> played;
            for (int frame = 0; frame < 20; ++frame) {
                device.record();
                const auto out = device.play();
                played.insert(played.end(), out.begin(), out.end());
            }
            return level_of(played);
        };
        for (size_t frame = 0; frame < kDelayFrames + 20; ++frame) {
            device.record();
            device.play();
        }
        const double full = steady_level();
        device.transport->set_volume(0.5f);
        EXPECT_NEAR(steady_level(), full - 6.02, 0.3);
        device.transport->set_volume(4.0f);
        EXPECT_NEAR(steady_level(), full + 6.02, 0.3);
        device.transport->set_volume(0.0f);
        EXPECT_EQ(steady_level(), kSilenceDbfs);
    }

    TEST(MicrophoneTest, TakesAndGivesAnyDeviceFormat) {
        TestDevice device;
        for (size_t frame = 0; frame < kDelayFrames + 20; ++frame) {
            ASSERT_EQ(device.record(44'100, 2), 0);
            device.play(48'000, 2);
        }
        std::vector<int16_t> played;
        for (int frame = 0; frame < 20; ++frame) {
            device.record(44'100, 2);
            const auto out = device.play(48'000, 2);
            ASSERT_EQ(out.size(), 960U);
            for (size_t i = 0; i < out.size(); i += 2) {
                EXPECT_EQ(out[i], out[i + 1]);
            }
            played.insert(played.end(), out.begin(), out.end());
        }
        EXPECT_NEAR(level_of(played), kToneDbfs, 1.0);
    }

    TEST(MicrophoneTest, RefusesWhatIsNotTenMilliseconds) {
        TestDevice device;
        std::vector<int16_t> samples(500, 0);
        uint32_t new_level = 0;
        EXPECT_EQ(
            device.transport
                ->RecordedDataIsAvailable(samples.data(), 500, sizeof(int16_t), 1, 48'000, 0, 0, 0, false, new_level),
            -1);
        size_t samples_out = 1;
        int64_t elapsed_ms = 0;
        int64_t ntp_ms = 0;
        EXPECT_EQ(
            device.transport
                ->NeedMorePlayData(480, sizeof(int16_t), 3, 48'000, samples.data(), samples_out, &elapsed_ms, &ntp_ms),
            -1);
        EXPECT_EQ(samples_out, 0U);
    }

    TEST(MicrophoneTest, MeterAndGateFollowTheTestMicrophone) {
        TestDevice device;
        device.monitor->set_threshold(-30.0f);
        for (int frame = 0; frame < 10; ++frame) {
            device.record();
        }
        EXPECT_NEAR(device.monitor->level_dbfs(), kToneDbfs, 1.0);
        EXPECT_TRUE(device.monitor->open());

        device.monitor->set_threshold(-3.0f);
        for (int frame = 0; frame < 40; ++frame) {
            device.record();
        }
        EXPECT_FALSE(device.monitor->open());
    }

    TEST(MicrophoneTest, SettingsReachItsAudioProcessing) {
        TestDevice device({});
        auto config = device.transport->audio_processing_config();
        EXPECT_TRUE(config.echo_canceller.enabled);
        EXPECT_TRUE(config.noise_suppression.enabled);
        EXPECT_TRUE(config.gain_controller1.enabled);

        device.transport->set_audio_processing(kUnprocessed);
        config = device.transport->audio_processing_config();
        EXPECT_FALSE(config.echo_canceller.enabled);
        EXPECT_FALSE(config.noise_suppression.enabled);
        EXPECT_FALSE(config.gain_controller1.enabled);
        EXPECT_TRUE(config.high_pass_filter.enabled);
    }

} // namespace
