#pragma once

#include "media/audio/format.hpp"
#include "media/media_config.hpp"

#include <concepts>
#include <cstdint>
#include <span>

namespace driscord::media {

    namespace detail {

        float rms_dbfs_s16(std::span<const int16_t> samples);

    } // namespace detail

    float rms_dbfs(std::span<const float> samples);

    template<typename Samples>
        requires std::convertible_to<const Samples&, std::span<const int16_t>>
    float rms_dbfs(const Samples& samples) {
        return detail::rms_dbfs_s16(std::span<const int16_t>(samples));
    }

    class LevelMeter {
    public:
        static constexpr float kFallDbPerFrame = kMeterFallDbPerFrame;

        float update(float level_dbfs) noexcept;

        void reset() noexcept;

    private:
        float level_ = kSilenceDbfs;
    };

    int16_t float_s16_to_s16(float sample);
    void float_s16_to_s16(std::span<const float> src, std::span<int16_t> dst);
    void scale_float_s16(std::span<float> samples, float gain);

} // namespace driscord::media
