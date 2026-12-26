include_guard(GLOBAL)
include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/../DriscordHelpers.cmake)

driscord_cache_from_env(DRISCORD_SYSAUDIO_TAG STRING "739eec03cfb447ae09202bac59636ac09f6ae72f" "Git tag or commit of Drist-Inc/sysaudio")
driscord_cache_from_env(DRISCORD_SYSAUDIO_GIT_REPOSITORY STRING "" "Optional git repository URL override for Drist-Inc/sysaudio")
driscord_dep_repo(_sysaudio_git_repo Drist-Inc/sysaudio "${DRISCORD_SYSAUDIO_GIT_REPOSITORY}")
FetchContent_Declare(sysaudio
    GIT_REPOSITORY "${_sysaudio_git_repo}"
    GIT_TAG "${DRISCORD_SYSAUDIO_TAG}"
    GIT_SHALLOW TRUE)
unset(_sysaudio_git_repo)
FetchContent_MakeAvailable(sysaudio)
