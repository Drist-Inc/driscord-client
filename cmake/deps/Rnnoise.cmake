include_guard(GLOBAL)

include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/../DriscordHelpers.cmake)

driscord_cache_from_env(DRISCORD_RNNOISE_TAG STRING "c50df15ade3a60528c7e134c1a64085caebe8f7d"
    "Git tag or commit of Drist-Inc/rnnoise")
driscord_cache_from_env(DRISCORD_RNNOISE_GIT_REPOSITORY STRING ""
    "Optional git repository URL override for Drist-Inc/rnnoise")

driscord_fetch(rnnoise_model 0a8755f8e2d834eff6a54714ecc7d75f9932e845df35f8b59bc52a7cfe6e8b37
    https://media.xiph.org/rnnoise/models/rnnoise_data-0a8755f8e2d834eff6a54714ecc7d75f9932e845df35f8b59bc52a7cfe6e8b37.tar.gz
    TIMEOUT 300
    INACTIVITY_TIMEOUT 30)
FetchContent_MakeAvailable(rnnoise_model)

set(RNNOISE_BUILD_TESTS OFF CACHE BOOL "Build RNNoise SIMD validation tests" FORCE)
set(RNNOISE_BUILD_BENCH OFF CACHE BOOL "Build RNNoise SIMD micro-benchmark" FORCE)
set(RNNOISE_MODEL_DIR "${rnnoise_model_SOURCE_DIR}/src" CACHE PATH
    "Pre-extracted RNNoise 0.2 model directory" FORCE)

driscord_dep_repo(_rnnoise_git_repo Drist-Inc/rnnoise "${DRISCORD_RNNOISE_GIT_REPOSITORY}")
FetchContent_Declare(rnnoise
    GIT_REPOSITORY "${_rnnoise_git_repo}"
    GIT_TAG "${DRISCORD_RNNOISE_TAG}"
    GIT_SHALLOW TRUE)
unset(_rnnoise_git_repo)

FetchContent_MakeAvailable(rnnoise)
