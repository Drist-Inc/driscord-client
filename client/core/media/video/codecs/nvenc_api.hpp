#pragma once

#include <hwvideo/nvenc_api.hpp>

namespace hwvideo {
    struct D3dDevice;
}

namespace driscord::media::detail {

    using ::hwvideo::D3dDevice;
    using ::hwvideo::find_nvenc_device;
    using ::hwvideo::find_nvenc_devices;
    using ::hwvideo::load_nvenc_api;
    using ::hwvideo::nvenc_device_name;
    using ::hwvideo::NvencApi;
    using ::hwvideo::NvencCodecSupport;
    using ::hwvideo::NvencDevice;
    using ::hwvideo::NvencError;
#if defined(HWVIDEO_HAVE_NVENC) && HWVIDEO_HAVE_NVENC
    using ::hwvideo::NvencSession;
#endif

} // namespace driscord::media::detail
