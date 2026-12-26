include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/../DriscordHelpers.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Rnnoise.cmake")

get_filename_component(_denoisers_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
add_library(driscord_denoisers STATIC
    "${_denoisers_root}/client/core/media/audio/denoisers/rnnoise/denoiser.cpp")
target_include_directories(driscord_denoisers PUBLIC "${_denoisers_root}/client/core")
target_link_libraries(driscord_denoisers PRIVATE rnnoise::rnnoise)
set_target_properties(driscord_denoisers PROPERTIES POSITION_INDEPENDENT_CODE ON)
unset(_denoisers_root)
