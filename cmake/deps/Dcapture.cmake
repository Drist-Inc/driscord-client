include_guard(GLOBAL)

include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/../DriscordHelpers.cmake)

driscord_cache_from_env(DRISCORD_DCAPTURE_TAG STRING "v0.3.4" "Git tag or commit of Drist-Inc/dcapture")
driscord_cache_from_env(DRISCORD_DCAPTURE_GIT_REPOSITORY STRING "" "Optional git repository URL override for Drist-Inc/dcapture")

set(DCAPTURE_BUILD_TESTS OFF CACHE BOOL "Build dcapture unit tests" FORCE)
set(DCAPTURE_INSTALL OFF CACHE BOOL "Generate dcapture install rules" FORCE)
set(DCAPTURE_ENABLE_RTTI OFF CACHE BOOL "Match driscord_webrtc_backend -fno-rtti / /GR-" FORCE)

driscord_dep_repo(_dcapture_git_repo Drist-Inc/dcapture "${DRISCORD_DCAPTURE_GIT_REPOSITORY}")
FetchContent_Declare(dcapture
    GIT_REPOSITORY "${_dcapture_git_repo}"
    GIT_TAG "${DRISCORD_DCAPTURE_TAG}"
    GIT_SHALLOW TRUE)
unset(_dcapture_git_repo)

FetchContent_MakeAvailable(dcapture)
