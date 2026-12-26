#pragma once

#include <hwvideo/platform/windows_d3d11.hpp>

namespace driscord::media::detail {

    using ::hwvideo::D3dDevice;
    using ::hwvideo::detail::create_d3d_device;
    using ::hwvideo::detail::create_nv12_texture;
    using ::hwvideo::detail::device_luid;
    using ::hwvideo::detail::ensure_com_mta;
    using ::hwvideo::detail::enumerate_d3d_devices;
    using ::hwvideo::detail::luid_value;
    using ::hwvideo::detail::raise_gpu_priority;
    using ::hwvideo::detail::restore_gpu_priority;
    using ::hwvideo::detail::wide_to_utf8;

} // namespace driscord::media::detail
