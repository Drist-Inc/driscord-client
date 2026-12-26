#pragma once

#ifdef DRISCORD_CLIENT_BUILD_CONFIG
#include "driscord/client_build_config.hpp"
#endif

#include <string_view>

namespace driscord::update {

    enum class Artifact
    {
        Archive,
        Image,
        Apk,
        Installer,
    };

    struct ArtifactTarget {
        std::string_view path_target;
        std::string_view manifest_target;
        std::string_view archive_suffix;
        Artifact artifact = Artifact::Archive;
    };

#if defined(__ANDROID__)
    inline constexpr ArtifactTarget kArtifactTarget{"android-arm64", "android/arm64", ".apk", Artifact::Apk};
    inline constexpr std::string_view kClientExecutable = "libdriscord_client_arm64-v8a.so";
#elif defined(_WIN32)
    inline constexpr ArtifactTarget kArtifactTarget{"windows-amd64",
                                                    "windows/amd64",
                                                    "-setup.exe",
                                                    Artifact::Installer};
    inline constexpr std::string_view kClientExecutable = "driscord_client.exe";
#elif defined(__APPLE__)
    inline constexpr ArtifactTarget kArtifactTarget{"macos-arm64", "macos/arm64", ".zip", Artifact::Archive};
#ifdef DRISCORD_CLIENT_BUILD_CONFIG
    inline constexpr std::string_view kClientExecutable = driscord::kMacClientExecutable;
#else
    inline constexpr std::string_view kClientExecutable = "Driscord.app/Contents/MacOS/driscord_client";
#endif
#else
    inline constexpr ArtifactTarget kArtifactTarget{"linux-amd64", "linux/amd64", ".AppImage", Artifact::Image};
    inline constexpr std::string_view kClientExecutable = "bin/driscord_client";
#endif

#ifdef DRISCORD_CLIENT_BUILD_CONFIG
    inline constexpr std::string_view kUpdateDirName =
        std::string_view(driscord::kClientEnvironment) == "testing" ? ".update-testing" : ".update";
#else
    inline constexpr std::string_view kUpdateDirName = ".update";
#endif

} // namespace driscord::update
