# Standalone WebAssembly SIMD128 camera segmentation + compositor module.
# Runs in a dedicated browser Worker without ONNX Runtime Web.
get_directory_property(compile_options COMPILE_OPTIONS)
list(REMOVE_ITEM compile_options -pthread "$<$<COMPILE_LANGUAGE:CXX>:-fexceptions>")
set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "${compile_options}")
get_directory_property(link_options LINK_OPTIONS)
list(REMOVE_ITEM link_options -pthread -fexceptions)
set_property(DIRECTORY PROPERTY LINK_OPTIONS "${link_options}")

set(_cam_root "${CMAKE_CURRENT_LIST_DIR}/../../../..")
include("${_cam_root}/cmake/deps/Dseg.cmake")
target_compile_options(dseg PRIVATE -O3 -fno-exceptions -fno-rtti)

add_executable(driscord_camera_effects_wasm camera_effects_wasm.cpp)
target_link_libraries(driscord_camera_effects_wasm PRIVATE dseg::dseg)
target_compile_options(driscord_camera_effects_wasm PRIVATE -O3 -msimd128 -fno-exceptions -fno-rtti)
target_link_options(driscord_camera_effects_wasm PRIVATE
    --no-entry
    -sSTANDALONE_WASM=1
    -sSTACK_SIZE=262144
    -sINITIAL_MEMORY=16777216
    -sALLOW_MEMORY_GROWTH=1
    -sMAXIMUM_MEMORY=67108864
    -sABORTING_MALLOC=0)
set_target_properties(driscord_camera_effects_wasm PROPERTIES
    OUTPUT_NAME driscord_camera_effects
    SUFFIX .wasm
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF)

set(_cam_runtime "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
if(NOT _cam_runtime)
    set(_cam_runtime "${CMAKE_CURRENT_BINARY_DIR}/../../..")
endif()
set_target_properties(driscord_camera_effects_wasm PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_cam_runtime}")

configure_file("${_cam_root}/client/web-preview/camera-effects-worker.mjs"
    "${_cam_runtime}/camera-effects-worker.mjs" COPYONLY)
configure_file("${DRISCORD_DSEG_MODEL_PATH}"
    "${_cam_runtime}/portrait_pp_humansegv2_lite.dseg" COPYONLY)
configure_file("${dseg_SOURCE_DIR}/LICENSE"
    "${_cam_runtime}/camera-model.LICENSE" COPYONLY)
configure_file("${dseg_SOURCE_DIR}/README.md"
    "${_cam_runtime}/camera-model.README.md" COPYONLY)

unset(_cam_runtime)
unset(_cam_root)
