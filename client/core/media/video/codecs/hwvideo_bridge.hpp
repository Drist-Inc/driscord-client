#pragma once

#include "media/video/codecs/encoder_backend.hpp"

#include <hwvideo/encoder.hpp>

#include <memory>

namespace hwvideo {
    struct D3dDevice;
}

namespace driscord::media::detail {
    using ::hwvideo::D3dDevice;

    [[nodiscard]] inline ::hwvideo::VideoCodec to_hwvideo_codec(VideoCodec codec) noexcept {
        return codec == VideoCodec::Av1 ? ::hwvideo::VideoCodec::Av1 : ::hwvideo::VideoCodec::H264;
    }

    [[nodiscard]] inline VideoCodec from_hwvideo_codec(::hwvideo::VideoCodec codec) noexcept {
        return codec == ::hwvideo::VideoCodec::Av1 ? VideoCodec::Av1 : VideoCodec::H264;
    }

    // Wraps a pure C++23 hwvideo::EncoderBackend as a driscord WebRTC EncoderBackend,
    // handling native zero-copy WebRTC frame buffers (D3D11 / CUDA / CVPixelBuffer) and I420 fallback.
    [[nodiscard]] std::shared_ptr<EncoderBackend>
    wrap_hwvideo_encoder(std::shared_ptr<::hwvideo::EncoderBackend> backend, std::shared_ptr<D3dDevice> d3d = nullptr);

} // namespace driscord::media::detail
