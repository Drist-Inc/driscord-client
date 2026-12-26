#include "media/audio/denoisers/mode.hpp"
#include "utils/log.hpp"

namespace driscord::media {
    std::string_view noise_suppression_name(NoiseSuppression mode) {
        switch (mode) {
            case NoiseSuppression::Off:
                return "off";
            case NoiseSuppression::WebRtc:
                return "webrtc";
            case NoiseSuppression::Rnnoise:
                return "rnnoise";
        }
        LOG_ERROR() << "Noise suppression: unknown mode " << static_cast<int>(mode);
        return "off";
    }
    std::optional<NoiseSuppression> parse_noise_suppression(std::string_view name) {
        for (const auto mode : {NoiseSuppression::Off, NoiseSuppression::WebRtc, NoiseSuppression::Rnnoise}) {
            if (name == noise_suppression_name(mode)) {
                return mode;
            }
        }
        return std::nullopt;
    }

} // namespace driscord::media
