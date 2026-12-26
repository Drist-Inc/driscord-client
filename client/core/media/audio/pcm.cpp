#include "media/audio/pcm.hpp"

#include <sysaudio/pcm.hpp>

#include <algorithm>

namespace driscord::media {

    namespace detail {

        float rms_dbfs_s16(std::span<const int16_t> samples) { return sysaudio::rms_dbfs(samples, kSilenceDbfs); }

    } // namespace detail

    int16_t float_s16_to_s16(float sample) { return sysaudio::float_s16_to_s16(sample); }

    void float_s16_to_s16(std::span<const float> src, std::span<int16_t> dst) { sysaudio::float_s16_to_s16(src, dst); }

    void scale_float_s16(std::span<float> samples, float gain) { sysaudio::scale_float_s16(samples, gain); }

    float rms_dbfs(std::span<const float> samples) {
        return sysaudio::rms_dbfs(samples, kInt16FullScale, kSilenceDbfs);
    }

    float LevelMeter::update(float level_dbfs) noexcept {
        level_ = std::max({level_dbfs, level_ - kFallDbPerFrame, kSilenceDbfs});
        return level_;
    }

    void LevelMeter::reset() noexcept { level_ = kSilenceDbfs; }

} // namespace driscord::media
