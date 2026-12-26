include(FetchContent)

driscord_fetch(nv_codec_headers dbeaec433d93b850714760282f1d0992b1254fc3b5a6cb7d76fc1340a1e47563
    https://codeload.github.com/FFmpeg/nv-codec-headers/tar.gz/refs/tags/n12.2.72.0
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(nv_codec_headers)
add_library(driscord_nv_codec_headers INTERFACE)
target_include_directories(driscord_nv_codec_headers SYSTEM INTERFACE ${nv_codec_headers_SOURCE_DIR}/include)
