#pragma once

#include <hwvideo/decoder.hpp>

#include <cstdint>

namespace driscord::media::detail {

    // FFmpeg calls the output callback synchronously, including while draining delayed frames.
    class DecoderRecovery {
    public:
        [[nodiscard]] hwvideo::DecodeStatus decode(hwvideo::VideoDecoder& decoder, const hwvideo::EncodedInput& input);
        void frame_delivered(uint32_t timestamp);

    private:
        enum class State
        {
            Ready,
            AwaitingOutput,
            AwaitingDelta,
            Failed,
        };
        State state_ = State::Ready;
        uint32_t recovery_key_ = 0;
        uint32_t input_timestamp_ = 0;
        bool delivered_input_ = false;
    };

} // namespace driscord::media::detail
