include_guard(GLOBAL)
include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/../DriscordHelpers.cmake)

driscord_cache_from_env(DRISCORD_NATIVE_KEYCHAIN_TAG STRING "v0.1.3" "Git tag of Drist-Inc/native-keychain")
driscord_cache_from_env(DRISCORD_NATIVE_KEYCHAIN_GIT_REPOSITORY STRING "" "Optional git repository URL override for Drist-Inc/native-keychain")
driscord_dep_repo(_keychain_git_repo Drist-Inc/native-keychain "${DRISCORD_NATIVE_KEYCHAIN_GIT_REPOSITORY}")
FetchContent_Declare(native_keychain
    GIT_REPOSITORY "${_keychain_git_repo}"
    GIT_TAG "${DRISCORD_NATIVE_KEYCHAIN_TAG}"
    GIT_SHALLOW TRUE)
unset(_keychain_git_repo)
FetchContent_MakeAvailable(native_keychain)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    if(DRISCORD_ENABLE_PACKAGING)
        find_library(_driscord_keychain_libsecret NAMES secret-1
            HINTS ${LIBSECRET_LIBRARY_DIRS} REQUIRED)
        install(CODE
            "set(DRISCORD_KEYCHAIN_LIBSECRET \"${_driscord_keychain_libsecret}\")\nset(DRISCORD_KEYCHAIN_INSTALL_LIBDIR \"${CMAKE_INSTALL_LIBDIR}\")"
            COMPONENT Runtime)
        install(SCRIPT "${CMAKE_SOURCE_DIR}/cmake/packaging/DeployLinuxKeychain.cmake"
            COMPONENT Runtime)
    endif()
endif()
