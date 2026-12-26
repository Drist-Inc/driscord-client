include_guard(GLOBAL)

include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/../DriscordHelpers.cmake)

driscord_cache_from_env(DRISCORD_HWVIDEO_TAG STRING "v0.3.10" "Git tag or commit of Drist-Inc/hwvideo")
driscord_cache_from_env(DRISCORD_HWVIDEO_GIT_REPOSITORY STRING "" "Optional git repository URL override for Drist-Inc/hwvideo")

set(HWVIDEO_BUILD_TESTS OFF CACHE BOOL "Build hwvideo unit tests" FORCE)
set(HWVIDEO_INSTALL OFF CACHE BOOL "Generate hwvideo install rules" FORCE)
set(HWVIDEO_ENABLE_RTTI OFF CACHE BOOL "Match driscord_webrtc_backend -fno-rtti / /GR-" FORCE)

if(TARGET driscord_ffmpeg_headers)
    get_target_property(_hwvideo_ffmpeg_inc driscord_ffmpeg_headers INTERFACE_INCLUDE_DIRECTORIES)
    if(_hwvideo_ffmpeg_inc)
        set(HWVIDEO_FFMPEG_HEADERS_DIR "${_hwvideo_ffmpeg_inc}" CACHE PATH "FFmpeg headers for hwvideo" FORCE)
    endif()
    unset(_hwvideo_ffmpeg_inc)
endif()

if(TARGET driscord_nv_codec_headers)
    get_target_property(_hwvideo_nv_inc driscord_nv_codec_headers INTERFACE_INCLUDE_DIRECTORIES)
    if(_hwvideo_nv_inc)
        set(HWVIDEO_NV_CODEC_HEADERS_DIR "${_hwvideo_nv_inc}" CACHE PATH "nv-codec-headers for hwvideo" FORCE)
    endif()
    unset(_hwvideo_nv_inc)
endif()

driscord_dep_repo(_hwvideo_git_repo Drist-Inc/hwvideo "${DRISCORD_HWVIDEO_GIT_REPOSITORY}")
FetchContent_Declare(hwvideo
    GIT_REPOSITORY "${_hwvideo_git_repo}"
    GIT_TAG "${DRISCORD_HWVIDEO_TAG}"
    GIT_SHALLOW TRUE)
unset(_hwvideo_git_repo)

FetchContent_MakeAvailable(hwvideo)
