#include "media/audio/format.hpp"
#include "media/audio/pcm.hpp"
#include "media/audio/system/capture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace {

    namespace media = driscord::media;

    using media::kSilenceDbfs;
    using media::LevelMeter;
    using media::rms_dbfs;

    constexpr float kInf = std::numeric_limits<float>::infinity();
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

    static_assert(media::frames_per_10ms(48'000) == 480);
    static_assert(media::frames_per_10ms(44'100) == 441);
    static_assert(media::kFramesPer10ms == 480);
    static_assert(media::clamp_gain(3.0f) == media::kMaxGain);
    static_assert(SystemAudioFramer::kChannels == media::kSystemAudioChannels);
    static_assert(SystemAudioFramer::kSamplesPerFrame == media::kFramesPer10ms * media::kSystemAudioChannels);

    std::vector<float> alternating(size_t size, float amplitude) {
        std::vector<float> samples(size);
        for (size_t i = 0; i < size; ++i) {
            samples[i] = i % 2 == 0 ? amplitude : -amplitude;
        }
        return samples;
    }

    TEST(AudioFormat, GainIsClampedAndNanIsUnity) {
        EXPECT_EQ(media::clamp_gain(0.0f), 0.0f);
        EXPECT_EQ(media::clamp_gain(1.0f), 1.0f);
        EXPECT_EQ(media::clamp_gain(1.25f), 1.25f);
        EXPECT_EQ(media::clamp_gain(media::kMaxGain), media::kMaxGain);
        EXPECT_EQ(media::clamp_gain(2.5f), media::kMaxGain);
        EXPECT_EQ(media::clamp_gain(-0.5f), 0.0f);
        EXPECT_EQ(media::clamp_gain(kInf), media::kMaxGain);
        EXPECT_EQ(media::clamp_gain(-kInf), 0.0f);
        EXPECT_EQ(media::clamp_gain(std::numeric_limits<float>::quiet_NaN()), 1.0f);
    }

    TEST(AudioFormat, FloatS16ToS16SaturatesAndMakesSilenceOfNan) {
        EXPECT_EQ(media::float_s16_to_s16(0.0f), 0);
        EXPECT_EQ(media::float_s16_to_s16(1000.0f), 1000);
        EXPECT_EQ(media::float_s16_to_s16(32767.0f), 32767);
        EXPECT_EQ(media::float_s16_to_s16(32768.0f), 32767);
        EXPECT_EQ(media::float_s16_to_s16(-32768.0f), -32768);
        EXPECT_EQ(media::float_s16_to_s16(-32769.0f), -32768);
        EXPECT_EQ(media::float_s16_to_s16(kNan), 0);
        EXPECT_EQ(media::float_s16_to_s16(-kNan), 0);
    }

    TEST(AudioFormat, ScaleSaturatesAtTheInt16Range) {
        std::vector<float> samples{1000.0f, -1000.0f, 20000.0f, -20000.0f, 32767.0f, 0.25f};
        media::scale_float_s16(samples, 2.0f);
        EXPECT_EQ(samples, (std::vector<float>{2000.0f, -2000.0f, 32767.0f, -32768.0f, 32767.0f, 0.5f}));
        media::scale_float_s16(samples, 0.5f);
        EXPECT_EQ(samples, (std::vector<float>{1000.0f, -1000.0f, 16383.5f, -16384.0f, 16383.5f, 0.25f}));
        media::scale_float_s16(samples, 0.0f);
        for (const float sample : samples) {
            EXPECT_EQ(sample, 0.0f);
        }
    }

    TEST(AudioLevel, RmsIsAgainstInt16FullScale) {
        constexpr size_t kFrame = media::kFramesPer10ms;
        EXPECT_NEAR(rms_dbfs(alternating(kFrame, 32768.0f)), 0.0f, 0.01f);
        EXPECT_NEAR(rms_dbfs(alternating(kFrame, 3276.8f)), -20.0f, 0.01f);
        EXPECT_EQ(rms_dbfs(std::vector<float>(kFrame, 0.0f)), kSilenceDbfs);
        EXPECT_EQ(rms_dbfs({}), kSilenceDbfs);
        EXPECT_EQ(rms_dbfs(std::vector<float>(kFrame, 0.1f)), kSilenceDbfs);

        std::vector<int16_t> square(kFrame);
        for (size_t i = 0; i < kFrame; ++i) {
            square[i] = i % 2 == 0 ? 32767 : -32768;
        }
        EXPECT_NEAR(rms_dbfs(square), 0.0f, 0.01f);
        EXPECT_NEAR(rms_dbfs(std::vector<int16_t>(kFrame, 3277)), -20.0f, 0.01f);
        EXPECT_EQ(rms_dbfs(std::vector<int16_t>(kFrame, 0)), kSilenceDbfs);
        EXPECT_EQ(rms_dbfs(std::span<const int16_t>()), kSilenceDbfs);
    }

    TEST(AudioLevel, Int16AndFloatSamplesReadTheSame) {
        std::vector<int16_t> pcm;
        for (int i = 0; i < 480; ++i) {
            pcm.push_back(static_cast<int16_t>((i * 7919) % 65536 - 32768));
        }
        const std::vector<float> floats(pcm.begin(), pcm.end());
        EXPECT_EQ(rms_dbfs(pcm), rms_dbfs(floats));
        EXPECT_EQ(rms_dbfs(std::span<const int16_t>(pcm).first(10)),
                  rms_dbfs(std::span<const float>(floats).first(10)));
    }

    TEST(AudioLevel, MeterRisesAtOnceAndFallsAtItsRate) {
        LevelMeter meter;
        EXPECT_EQ(meter.update(-10.0f), -10.0f);
        for (int frame = 1; frame <= 20; ++frame) {
            EXPECT_FLOAT_EQ(meter.update(kSilenceDbfs),
                            -10.0f - static_cast<float>(frame) * LevelMeter::kFallDbPerFrame)
                << frame;
        }
        EXPECT_EQ(meter.update(-5.0f), -5.0f);
        for (int frame = 0; frame < 1'000; ++frame) {
            meter.update(kSilenceDbfs);
        }
        EXPECT_EQ(meter.update(kSilenceDbfs), kSilenceDbfs);
        meter.update(-3.0f);
        meter.reset();
        EXPECT_EQ(meter.update(kSilenceDbfs), kSilenceDbfs);
    }

} // namespace
