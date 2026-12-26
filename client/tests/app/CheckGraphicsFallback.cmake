# The offscreen plugin without GLX cannot create an OpenGL context, even on a GPU host.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env --unset=QT_QUICK_BACKEND --unset=QMLSCENE_DEVICE
        QT_QPA_PLATFORM=offscreen QT_QPA_OFFSCREEN_NO_GLX=1 QSG_RHI_BACKEND=opengl
        "${CLIENT}" --smoke-test --api-url http://127.0.0.1:9003 --profile graphics-fallback-test
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
    TIMEOUT 55)
string(APPEND output "${error}")
message("${output}")
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Graphics fallback smoke failed: ${result}")
endif()
foreach(marker IN ITEMS
        "System {"
        "[qt.scenegraph.general]"
        "[graphics] OpenGL unavailable; using software Qt Quick rendering"
        "[smoke] Qt Quick frame rendered")
    string(FIND "${output}" "${marker}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "Missing graphics fallback evidence: ${marker}")
    endif()
endforeach()
