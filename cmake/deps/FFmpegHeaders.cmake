include(FetchContent)

# Qt Multimedia ships FFmpeg 7.x. Only its public ABI is used here; encoding
# calls resolve from the deployed shared libraries, independently of WebRTC's
# private Chromium FFmpeg decoder.
driscord_fetch(ffmpeg_headers f0bf043299db9e3caacb435a712fc541fbb07df613c4b893e8b77e67baf3adbe
    https://ffmpeg.org/releases/ffmpeg-7.1.3.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(ffmpeg_headers)
set(_driscord_ffmpeg_config "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg-headers")
file(MAKE_DIRECTORY "${_driscord_ffmpeg_config}")
# Keep FFmpeg's text file named "version" out of the C++ <version> lookup.
file(COPY "${ffmpeg_headers_SOURCE_DIR}/libavcodec" "${ffmpeg_headers_SOURCE_DIR}/libavutil"
    DESTINATION "${_driscord_ffmpeg_config}" FILES_MATCHING PATTERN "*.h")
file(WRITE "${_driscord_ffmpeg_config}/libavutil/avconfig.h"
    "#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 1\n")
add_library(driscord_ffmpeg_headers INTERFACE)
target_include_directories(driscord_ffmpeg_headers SYSTEM INTERFACE
    "${_driscord_ffmpeg_config}")
unset(_driscord_ffmpeg_config)
