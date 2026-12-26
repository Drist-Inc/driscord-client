#include "media/video/codecs/windows/mf_encoder.hpp"
#include "media/video/codecs/hardware_encoder.hpp"
#include "media/video/codecs/hwvideo_bridge.hpp"

#include <hwvideo/backends.hpp>

#include <utility>

namespace driscord::media::detail {

    std::unique_ptr<webrtc::VideoEncoder> create_mf_encoder(std::shared_ptr<D3dDevice> d3d,
                                                            std::string name,
                                                            const webrtc::SdpVideoFormat& format,
                                                            std::shared_ptr<HardwareEncoding> hardware) {
        return create_hardware_encoder(format, std::move(hardware), [d3d = std::move(d3d), name = std::move(name)] {
            return wrap_hwvideo_encoder(::hwvideo::create_mf_backend(d3d, name), d3d);
        });
    }

} // namespace driscord::media::detail
