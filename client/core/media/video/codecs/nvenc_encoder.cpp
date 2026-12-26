#include "media/video/codecs/nvenc_encoder.hpp"
#include "media/video/codecs/hardware_encoder.hpp"
#include "media/video/codecs/hwvideo_bridge.hpp"
#include "media/video/codecs/nvenc_api.hpp"

#include <hwvideo/backends.hpp>

#include <utility>

namespace driscord::media::detail {

    std::unique_ptr<webrtc::VideoEncoder> create_nvenc_encoder(std::shared_ptr<NvencApi> api,
                                                               int device,
                                                               const webrtc::SdpVideoFormat& format,
                                                               std::shared_ptr<HardwareEncoding> hardware,
                                                               std::shared_ptr<D3dDevice> d3d) {
        return create_hardware_encoder(
            format,
            std::move(hardware),
            [api = std::move(api), device, d3d = std::move(d3d)] {
                return wrap_hwvideo_encoder(::hwvideo::create_nvenc_backend(api, device, d3d), d3d);
            },
            RateControlFps::Configured);
    }

} // namespace driscord::media::detail
