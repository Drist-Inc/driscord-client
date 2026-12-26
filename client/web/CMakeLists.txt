# This client links the same REST services and retry policy as the desktop
# client. The DOM and all media devices are owned by the browser.
find_program(WEB_NODE NAMES node REQUIRED)
set(WEB_TSC "${PROJECT_SOURCE_DIR}/.cache/web-typescript/node_modules/typescript/bin/tsc"
    CACHE FILEPATH "Path to TypeScript's bin/tsc")
if(NOT EXISTS "${WEB_TSC}")
    message(FATAL_ERROR "Install TypeScript as described in client/web/README.md or set WEB_TSC")
endif()
set(WEB_ESBUILD "${PROJECT_SOURCE_DIR}/.cache/web-typescript/node_modules/esbuild/lib/main.js"
    CACHE FILEPATH "Path to esbuild's JavaScript API")
if(NOT EXISTS "${WEB_ESBUILD}")
    message(FATAL_ERROR "Install esbuild as described in client/web/README.md or set WEB_ESBUILD")
endif()

add_executable(web_core
    account_settings.cpp admin.cpp bridge.cpp chat.cpp rooms.cpp space_render.cpp session.cpp socket.cpp voice.cpp
    ../core/call/policy/reconnect.cpp
)
target_link_libraries(web_core PRIVATE driscord_api)
target_include_directories(web_core PRIVATE ../core)
target_compile_options(web_core PRIVATE -Wall -Wextra -Wpedantic)
target_link_options(web_core PRIVATE
    --no-entry -lembind -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web
    -sALLOW_MEMORY_GROWTH=1 -sFILESYSTEM=0
)
set_target_properties(web_core PROPERTIES OUTPUT_NAME driscord_web SUFFIX .js)

# Keep the served directory free of CMake files, source maps and build inputs.
set(runtime "${CMAKE_BINARY_DIR}/runtime")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${runtime}")
add_subdirectory(../packaging/web/rnnoise rnnoise)
add_subdirectory(../packaging/web/camera camera)
set(web_modules "${CMAKE_CURRENT_BINARY_DIR}/modules")
add_custom_target(driscord_web ALL
    COMMAND "${WEB_NODE}" "${WEB_TSC}" --project "${CMAKE_CURRENT_SOURCE_DIR}/tsconfig.json" --outDir "${web_modules}"
    COMMAND "${WEB_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/stage.mjs" "$<TARGET_FILE_DIR:web_core>" "${runtime}" "${WEB_TSC}" "${WEB_ESBUILD}" "${web_modules}"
    DEPENDS web_core driscord_rnnoise driscord_camera_effects_wasm
    VERBATIM
)
