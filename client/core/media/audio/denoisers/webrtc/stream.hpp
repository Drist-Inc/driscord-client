#pragma once

#include "media/audio/denoisers/mode.hpp"

#include <memory>
#include <optional>

namespace webrtc {
    class AudioBuffer;
}

namespace driscord::media::denoisers {
    class Stream {
    public:
        Stream();
        ~Stream();
        void initialize(int sample_rate);
        void reset();
        std::optional<float> process(NoiseSuppression mode, webrtc::AudioBuffer& audio);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace driscord::media::denoisers
