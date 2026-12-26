include_guard(GLOBAL)

if(UNIX AND NOT APPLE AND NOT ANDROID)
    option(DRISCORD_USE_SYSTEM_LAYER_SHELL_QT "Use a matching installed LayerShellQt 6.7.3" OFF)
    if(DRISCORD_USE_SYSTEM_LAYER_SHELL_QT)
        find_package(LayerShellQt 6.7.3 EXACT REQUIRED)
    else()
        # Build the public interface and its per-window shell implementation.
        # Its global shell plugin, QML module and KDE build tooling are unused.
        # Compiling against this checkout's Qt also matches its private Wayland ABI.
        include(FetchContent)
        include(GenerateExportHeader)
        find_package(Qt6 REQUIRED COMPONENTS WaylandClient WaylandClientPrivate)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(DRISCORD_LAYER_WAYLAND REQUIRED IMPORTED_TARGET wayland-client xkbcommon)
        pkg_check_modules(DRISCORD_LAYER_PROTOCOLS REQUIRED wayland-protocols)
        pkg_get_variable(_driscord_wayland_protocols wayland-protocols pkgdatadir)
        if(NOT TARGET Wayland::Scanner)
            find_program(_driscord_wayland_scanner wayland-scanner REQUIRED)
            add_executable(Wayland::Scanner IMPORTED GLOBAL)
            set_target_properties(Wayland::Scanner PROPERTIES IMPORTED_LOCATION "${_driscord_wayland_scanner}")
        endif()

        driscord_fetch(driscord_layer_shell_qt
            51924fa14d05320eacef8defea51895c96117bc89dd709e74536dd8ecdfb4581
            https://download.kde.org/stable/plasma/6.7.3/layer-shell-qt-6.7.3.tar.xz
            SOURCE_SUBDIR driscord-interface-only)
        FetchContent_MakeAvailable(driscord_layer_shell_qt)
        set(_driscord_layer_source "${driscord_layer_shell_qt_SOURCE_DIR}/src")
        set(_driscord_layer_generated "${CMAKE_CURRENT_BINARY_DIR}/layer-shell-qt")
        file(MAKE_DIRECTORY "${_driscord_layer_generated}/LayerShellQt")
        foreach(_driscord_header IN ITEMS Window Shell)
            string(TOLOWER "${_driscord_header}" _driscord_header_lower)
            configure_file("${_driscord_layer_source}/interfaces/${_driscord_header_lower}.h"
                "${_driscord_layer_generated}/LayerShellQt/${_driscord_header_lower}.h" COPYONLY)
            file(WRITE "${_driscord_layer_generated}/LayerShellQt/${_driscord_header}"
                "#include \"${_driscord_header_lower}.h\"\n")
        endforeach()
        file(WRITE "${_driscord_layer_generated}/layershellqt_logging.h"
            "#include <QLoggingCategory>\nQ_DECLARE_LOGGING_CATEGORY(LAYERSHELLQT)\n")
        file(WRITE "${_driscord_layer_generated}/layershellqt_logging.cpp"
            "#include \"layershellqt_logging.h\"\nQ_LOGGING_CATEGORY(LAYERSHELLQT, \"layershellqt\")\n")

        add_library(driscord_layer_shell_qt SHARED
            "${_driscord_layer_source}/qwaylandxdgactivationv1.cpp"
            "${_driscord_layer_source}/qwaylandlayersurface.cpp"
            "${_driscord_layer_source}/qwaylandlayershellintegration.cpp"
            "${_driscord_layer_source}/interfaces/window.cpp"
            "${_driscord_layer_source}/interfaces/window.h"
            "${_driscord_layer_source}/interfaces/shell.cpp"
            "${_driscord_layer_source}/interfaces/shell.h"
            "${_driscord_layer_generated}/layershellqt_logging.cpp")
        add_library(LayerShellQt::Interface ALIAS driscord_layer_shell_qt)
        set(_driscord_layer_deprecations
            "#define LAYERSHELLQTINTERFACE_ENABLE_DEPRECATED_SINCE(major, minor) 0\n#define LAYERSHELLQTINTERFACE_BUILD_DEPRECATED_SINCE(major, minor) 0\n")
        generate_export_header(driscord_layer_shell_qt
            BASE_NAME LayerShellQtInterface
            EXPORT_MACRO_NAME LAYERSHELLQT_EXPORT
            EXPORT_FILE_NAME "${_driscord_layer_generated}/LayerShellQt/layershellqt_export.h"
            CUSTOM_CONTENT_FROM_VARIABLE _driscord_layer_deprecations)
        qt6_generate_wayland_protocol_client_sources(driscord_layer_shell_qt
            PRIVATE_CODE
            FILES
                "${_driscord_wayland_protocols}/stable/xdg-shell/xdg-shell.xml"
                "${_driscord_wayland_protocols}/staging/xdg-activation/xdg-activation-v1.xml"
                "${_driscord_layer_source}/wlr-layer-shell-unstable-v1.xml")
        target_include_directories(driscord_layer_shell_qt
            PUBLIC "${_driscord_layer_generated}" "${_driscord_layer_generated}/LayerShellQt"
            PRIVATE "${_driscord_layer_source}")
        target_link_libraries(driscord_layer_shell_qt
            PUBLIC Qt6::Gui
            PRIVATE Qt6::WaylandClientPrivate PkgConfig::DRISCORD_LAYER_WAYLAND)
        # Both protocol headers share a guard; load Qt's before the system copy.
        target_compile_options(driscord_layer_shell_qt PRIVATE
            -include QtWaylandClient/private/wayland-wayland-client-protocol.h)
        if(TARGET Qt6::XkbCommonSupportPrivate)
            target_link_libraries(driscord_layer_shell_qt PRIVATE Qt6::XkbCommonSupportPrivate)
        endif()
        set_target_properties(driscord_layer_shell_qt PROPERTIES
            OUTPUT_NAME LayerShellQtInterface VERSION 6.7.3 SOVERSION 6
            INSTALL_RPATH "$ORIGIN")
    endif()

    if(DRISCORD_ENABLE_PACKAGING)
        if(DRISCORD_USE_SYSTEM_LAYER_SHELL_QT)
            install(IMPORTED_RUNTIME_ARTIFACTS LayerShellQt::Interface
                LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Runtime)
        else()
            install(TARGETS driscord_layer_shell_qt
                LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Runtime)
            install(FILES "${driscord_layer_shell_qt_SOURCE_DIR}/LICENSES/LGPL-2.1-only.txt"
                "${driscord_layer_shell_qt_SOURCE_DIR}/LICENSES/LGPL-3.0-only.txt"
                DESTINATION share/licenses/driscord/layer-shell-qt COMPONENT Runtime)
        endif()
    endif()
endif()

function(driscord_configure_overlay target)
    target_link_libraries(${target} PRIVATE Qt6::Quick)
    if(APPLE AND NOT IOS)
        target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/client/app/window/OverlayWindow_mac.mm")
        target_link_libraries(${target} PRIVATE "-framework AppKit")
    elseif(UNIX AND NOT ANDROID)
        set_property(SOURCE "${CMAKE_SOURCE_DIR}/client/app/window/OverlayWindow.cpp"
            TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_DEFINITIONS DRISCORD_LAYER_SHELL=1)
        target_link_libraries(${target} PRIVATE LayerShellQt::Interface)
    endif()
endfunction()
