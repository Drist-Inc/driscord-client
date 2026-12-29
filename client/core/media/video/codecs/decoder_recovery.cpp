#include "media/video/codecs/decoder_recovery.hpp"

#include "utils/log.hpp"

namespace driscord::media::detail {

    void DecoderRecovery::frame_delivered(uint32_t timestamp) {
        if (timestamp == input_timestamp_)
            delivered_input_ = true;
        // A delta can drain the previous keyframe. Only output newer than that keyframe
        // confirms delta recovery, including when the RTP timestamp wraps around.
        if (state_ == State::AwaitingOutput ||
            (state_ == State::AwaitingDelta && static_cast<int32_t>(timestamp - recovery_key_) > 0))
            state_ = State::Ready;
    }

    hwvideo::DecodeStatus DecoderRecovery::decode(hwvideo::VideoDecoder& decoder, const hwvideo::EncodedInput& input) {
        using hwvideo::DecodeStatus;
        if (state_ == State::Failed)
            return DecodeStatus::FallbackSoftware;

        if (state_ == State::AwaitingDelta && input.keyframe)
            recovery_key_ = input.timestamp;
        input_timestamp_ = input.timestamp;
        delivered_input_ = false;
        const bool can_retry = state_ == State::Ready;
        auto status = decoder.decode(input);
        if (status == DecodeStatus::FallbackSoftware && can_retry) {
            // A resize without RTP dimensions can invalidate the FFmpeg surface pool.
            // WebRTC's software fallback is sticky. Try a fresh context before giving up.
            const auto fault = decoder.last_fault();
            if (fault && fault->effective_kind() == hwvideo::FaultKind::Config) {
                LOG_INFO() << "Hardware decoder reopening backend=" << decoder.name() << " key=" << input.keyframe
                           << " width=" << input.encoded_width << " height=" << input.encoded_height
                           << " reason=" << fault->message;
                if (decoder.configure()) {
                    state_ = input.keyframe ? State::AwaitingOutput : State::AwaitingDelta;
                    if (delivered_input_)
                        return DecodeStatus::Ok;
                    if (!input.keyframe)
                        return DecodeStatus::NeedKeyframe;
                    status = decoder.decode(input);
                }
            }
        }

        if (status == DecodeStatus::FallbackSoftware) {
            state_ = State::Failed;
            // The WebRTC wrapper replays the input on CPU immediately. Avoid a duplicate callback
            // if the GPU produced output and then failed while draining the packet.
            if (delivered_input_)
                return DecodeStatus::Ok;
        }
        return status;
    }

} // namespace driscord::media::detail
