#pragma once

#include <hwvideo/platform/windows_mf.hpp>

namespace driscord::media::detail {

    using ::hwvideo::detail::enumerate_hardware_adapters;
    using ::hwvideo::detail::hardware_h264_activate;
    using ::hwvideo::detail::hardware_h264_activates;
    using ::hwvideo::detail::HardwareAdapter;
    using ::hwvideo::detail::probe_hardware_h264;
    using ::hwvideo::detail::select_hardware_adapter;

} // namespace driscord::media::detail
