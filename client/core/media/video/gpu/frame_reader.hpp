#pragma once

#include <hwvideo/frame_reader.hpp>

namespace driscord::media {

    using ::hwvideo::GpuFrameRead;
    using ::hwvideo::GpuFrameReader;
    using ::hwvideo::PlaneTextures;

#if !defined(_WIN32) && !defined(__APPLE__)
    using ::hwvideo::gl_render_adapter;
#endif

} // namespace driscord::media
