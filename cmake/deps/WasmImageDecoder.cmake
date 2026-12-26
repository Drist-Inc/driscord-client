include_guard(GLOBAL)

include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/../DriscordHelpers.cmake)

driscord_cache_from_env(DRISCORD_WASM_IMAGE_DECODER_TAG STRING "67363cf6dd90ea6ba50feccceb925deb8b39c5cd" "Git tag or commit of Drist-Inc/wasm-image-decoder")
driscord_cache_from_env(DRISCORD_WASM_IMAGE_DECODER_GIT_REPOSITORY STRING "" "Optional git repository URL override for Drist-Inc/wasm-image-decoder")

set(WASM_IMG_BUILD_TESTS OFF CACHE BOOL "Build decoder validation tests" FORCE)
set(WASM_IMG_BUILD_BENCH OFF CACHE BOOL "Build decoder microbenchmark" FORCE)

driscord_dep_repo(_decoder_git_repo Drist-Inc/wasm-image-decoder "${DRISCORD_WASM_IMAGE_DECODER_GIT_REPOSITORY}")
FetchContent_Declare(wasm_image_decoder
    GIT_REPOSITORY "${_decoder_git_repo}"
    GIT_TAG "${DRISCORD_WASM_IMAGE_DECODER_TAG}"
    GIT_SHALLOW TRUE)
unset(_decoder_git_repo)

FetchContent_MakeAvailable(wasm_image_decoder)
