# AudioWorklet instantiates this module independently of the threaded Qt runtime.
get_directory_property(compile_options COMPILE_OPTIONS)
list(REMOVE_ITEM compile_options -pthread "$<$<COMPILE_LANGUAGE:CXX>:-fexceptions>")
set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "${compile_options}")
get_directory_property(link_options LINK_OPTIONS)
list(REMOVE_ITEM link_options -pthread -fexceptions)
set_property(DIRECTORY PROPERTY LINK_OPTIONS "${link_options}")

include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/deps/Rnnoise.cmake")

add_executable(driscord_rnnoise rnnoise_wasm.cpp)
target_include_directories(driscord_rnnoise PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../../../core"
    "${CMAKE_CURRENT_LIST_DIR}/../../../../shared")
target_link_libraries(driscord_rnnoise PRIVATE rnnoise::rnnoise)
# The nested FFT and recurrent-network buffers exceed Emscripten's 64 KiB default stack.
target_link_options(driscord_rnnoise PRIVATE
    --no-entry -sSTANDALONE_WASM=1 -sSTACK_SIZE=262144 -sINITIAL_HEAP=1048576 -sABORTING_MALLOC=0)
set_target_properties(driscord_rnnoise PROPERTIES
    SUFFIX .wasm
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF)
set(rnnoise_runtime "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
if(NOT rnnoise_runtime)
    set(rnnoise_runtime "${CMAKE_CURRENT_BINARY_DIR}/../../..")
endif()
set_target_properties(driscord_rnnoise PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${rnnoise_runtime}")
configure_file("${CMAKE_CURRENT_LIST_DIR}/../../../web-preview/rnnoise-worklet.js"
    "${rnnoise_runtime}/rnnoise-worklet.js" COPYONLY)
configure_file("${rnnoise_SOURCE_DIR}/COPYING" "${rnnoise_runtime}/rnnoise.LICENSE" COPYONLY)
