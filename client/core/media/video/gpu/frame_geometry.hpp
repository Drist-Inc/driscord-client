#pragma once

#include <hwvideo/frame_geometry.hpp>

namespace driscord::media::detail {

    using ::hwvideo::crop_and_scale;
    using ::hwvideo::fit_nv12_within;
    using ::hwvideo::fit_within;
    using ::hwvideo::FrameSize;
    using ::hwvideo::next_free_slot;
    using ::hwvideo::PixelRect;
    using ::hwvideo::TextureView;

} // namespace driscord::media::detail
