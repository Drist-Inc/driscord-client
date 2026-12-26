# Qt pieces the client never loads. client/CMakeLists.txt deletes them from
# the staged tree (driscord_qt_prune) and the VerifyPackage*.cmake gates fail a
# package that still carries them (driscord_qt_forbidden_paths); both read the
# lists below so the prune and the gate cannot drift apart.
#
# Usable at configure time, from install(CODE) and from CPack scripts.

# QuickControls styles other than Basic and the platform's native one. The
# deploy steps copy QtQuick/Controls whole, so these arrive with it.
set(DRISCORD_QT_PRUNED_STYLES Fusion FluentWinUI3 Imagine Material Universal)

# Qt module libraries, named without the Qt6/Qt prefix.
set(DRISCORD_QT_PRUNED_MODULES Test QuickTest)
foreach(_driscord_style IN LISTS DRISCORD_QT_PRUNED_STYLES)
    list(APPEND DRISCORD_QT_PRUNED_MODULES
        QuickControls2${_driscord_style}
        QuickControls2${_driscord_style}StyleImpl)
endforeach()
unset(_driscord_style)
# Only the Linux deploy (qt_generate_deploy_qml_app_script) drags these in.
set(DRISCORD_QT_PRUNED_LINUX_MODULES
    EglFSDeviceIntegration EglFsKmsSupport EglFsKmsGbmSupport)
set(DRISCORD_QT_PRUNED_LINUX_DIRS
    plugins/qmltooling
    plugins/egldeviceintegrations
    plugins/position
    qml/QtTest)

set(DRISCORD_QT_PRUNED_LINUX_PLUGINS
    plugins/multimedia/libgstreamermediaplugin.so
    plugins/platformthemes/libqgtk3.so)

# Never deployed by any platform today; the gates still reject them.
set(DRISCORD_QT_UNWANTED_MODULES Core5Compat ShaderTools WebEngineCore WebEngineQuick WebEngineWidgets)
set(DRISCORD_QT_UNWANTED_QML Qt5Compat QtTest QtWebEngine)

# driscord_qt_prune(<LINUX|WINDOWS|MACOS> <root>): <root> is the install
# prefix on Linux and Windows and Driscord.app/Contents on macOS.
function(driscord_qt_prune platform root)
    set(styles ${DRISCORD_QT_PRUNED_STYLES})
    if(platform STREQUAL "LINUX")
        foreach(dir IN LISTS DRISCORD_QT_PRUNED_LINUX_DIRS)
            file(REMOVE_RECURSE "${root}/${dir}")
        endforeach()
        foreach(module IN LISTS DRISCORD_QT_PRUNED_MODULES
                DRISCORD_QT_PRUNED_LINUX_MODULES)
            file(GLOB files "${root}/lib/libQt6${module}.so*")
            if(files)
                file(REMOVE ${files})
            endif()
        endforeach()
        foreach(plugin IN LISTS DRISCORD_QT_PRUNED_LINUX_PLUGINS)
            file(REMOVE "${root}/${plugin}")
        endforeach()
        set(qml "${root}/qml")
    elseif(platform STREQUAL "WINDOWS")
        set(qml "${root}/qml")
    elseif(platform STREQUAL "MACOS")
        list(APPEND styles iOS macOS)
        set(qml "${root}/Resources/qml")
    elseif(platform STREQUAL "ANDROID")
        foreach(style IN LISTS styles)
            file(GLOB style_libs
                "${root}/libs/*/libQt6QuickControls2${style}*.so"
                "${root}/libs/*/libqml_QtQuick_Controls_${style}*.so")
            if(style_libs)
                file(REMOVE ${style_libs})
            endif()
        endforeach()
        set(qml "${root}/assets/android_rcc_bundle/qml")
    else()
        message(FATAL_ERROR "driscord_qt_prune: unknown platform ${platform}")
    endif()
    foreach(style IN LISTS styles)
        file(REMOVE_RECURSE "${qml}/QtQuick/Controls/${style}")
    endforeach()
endfunction()

# driscord_qt_forbidden_paths(<LINUX|WINDOWS|MACOS> <out>): paths relative to
# the same root driscord_qt_prune takes that must not exist in a package.
function(driscord_qt_forbidden_paths platform out)
    set(modules ${DRISCORD_QT_UNWANTED_MODULES} ${DRISCORD_QT_PRUNED_MODULES})
    set(styles ${DRISCORD_QT_PRUNED_STYLES})
    set(paths)
    if(platform STREQUAL "LINUX")
        list(APPEND modules ${DRISCORD_QT_PRUNED_LINUX_MODULES})
        list(APPEND paths config.json include lib/cmake
            ${DRISCORD_QT_PRUNED_LINUX_DIRS}
            ${DRISCORD_QT_PRUNED_LINUX_PLUGINS})
        set(qml qml)
        set(library_pattern "lib/libQt6<M>.so.6")
    elseif(platform STREQUAL "WINDOWS")
        list(APPEND paths config.json include lib/cmake plugins/qmltooling)
        set(qml qml)
        set(library_pattern "Qt6<M>.dll")
    elseif(platform STREQUAL "MACOS")
        list(APPEND styles iOS macOS)
        list(APPEND modules QuickControls2IOSStyleImpl QuickControls2MacOSStyleImpl)
        list(APPEND paths PlugIns/qmltooling)
        set(qml Resources/qml)
        set(library_pattern "Frameworks/Qt<M>.framework")
    else()
        message(FATAL_ERROR
            "driscord_qt_forbidden_paths: unknown platform ${platform}")
    endif()
    foreach(module IN LISTS DRISCORD_QT_UNWANTED_QML)
        list(APPEND paths "${qml}/${module}")
    endforeach()
    foreach(style IN LISTS styles)
        list(APPEND paths "${qml}/QtQuick/Controls/${style}")
    endforeach()
    foreach(module IN LISTS modules)
        string(REPLACE "<M>" "${module}" library "${library_pattern}")
        list(APPEND paths "${library}")
    endforeach()
    list(REMOVE_DUPLICATES paths)
    set(${out} "${paths}" PARENT_SCOPE)
endfunction()
