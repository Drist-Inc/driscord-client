#include "media/audio/pcm.hpp"

#include "common_audio/include/audio_util.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace driscord::media {

    int16_t float_s16_to_s16(float sample) { return std::isnan(sample) ? int16_t{0} : webrtc::FloatS16ToS16(sample); }

    void float_s16_to_s16(std::span<const float> src, std::span<int16_t> dst) {
        const std::size_t n = std::min(src.size(), dst.size());
        const float* in = src.data();
        int16_t* out = dst.data();
        for (std::size_t i = 0; i < n; ++i) {
            const float sample = in[i];
            const float clamped = (sample == sample) ? std::clamp(sample, -32768.0f, 32767.0f) : 0.0f;
            out[i] = static_cast<int16_t>(clamped + std::copysign(0.5f, clamped));
        }
    }

    void scale_float_s16(std::span<float> samples, float gain) {
        constexpr float kMin = std::numeric_limits<int16_t>::min();
        constexpr float kMax = std::numeric_limits<int16_t>::max();
        for (float& sample : samples) {
            sample = std::clamp(sample * gain, kMin, kMax);
        }
    }

    float rms_dbfs(std::span<const float> samples) { return detail::samples_rms_dbfs(samples); }

    float LevelMeter::update(float level_dbfs) noexcept {
        level_ = std::max({level_dbfs, level_ - kFallDbPerFrame, kSilenceDbfs});
        return level_;
    }

    void LevelMeter::reset() noexcept { level_ = kSilenceDbfs; }

} // namespace driscord::media
