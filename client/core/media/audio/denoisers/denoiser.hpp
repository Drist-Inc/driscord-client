#pragma once

#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace driscord::media::denoisers {
    class Denoiser {
    public:
        static constexpr int kSampleRate = 48000;
        static constexpr size_t kFrame = 480;
        virtual ~Denoiser() = default;
        virtual std::expected<std::optional<float>, std::string> process(std::span<float> samples) = 0;
        virtual void reset() noexcept = 0;
    };
} // namespace driscord::media::denoisers
