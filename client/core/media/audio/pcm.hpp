#pragma once

#include "media/audio/format.hpp"
#include "media/media_config.hpp"

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <span>

namespace driscord::media {

    namespace detail {

        template<typename Sample>
        float samples_rms_dbfs(std::span<const Sample> samples) {
            if (samples.empty()) {
                return kSilenceDbfs;
            }
            const Sample* data = samples.data();
            const std::size_t n = samples.size();
            double sum0 = 0.0;
            double sum1 = 0.0;
            double sum2 = 0.0;
            double sum3 = 0.0;
            std::size_t i = 0;
            for (; i + 4 <= n; i += 4) {
                const double s0 = static_cast<double>(data[i]);
                const double s1 = static_cast<double>(data[i + 1]);
                const double s2 = static_cast<double>(data[i + 2]);
                const double s3 = static_cast<double>(data[i + 3]);
                sum0 += s0 * s0;
                sum1 += s1 * s1;
                sum2 += s2 * s2;
                sum3 += s3 * s3;
            }
            for (; i < n; ++i) {
                const double s = static_cast<double>(data[i]);
                sum0 += s * s;
            }
            const double sum = (sum0 + sum1) + (sum2 + sum3);
            const double rms = std::sqrt(sum / static_cast<double>(n)) / static_cast<double>(kInt16FullScale);
            return rms > 0.0 ? std::max(kSilenceDbfs, static_cast<float>(20.0 * std::log10(rms))) : kSilenceDbfs;
        }

    } // namespace detail

    float rms_dbfs(std::span<const float> samples);

    template<typename Samples>
        requires std::convertible_to<const Samples&, std::span<const int16_t>>
    float rms_dbfs(const Samples& samples) {
        return detail::samples_rms_dbfs(std::span<const int16_t>(samples));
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
