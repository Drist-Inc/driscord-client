#pragma once

#include <filesystem>

namespace driscord::update {

    struct InstallLayout {
        enum class Kind
        {
            None,
            WindowsFlat,
            AppImage,
            MacBundle,
        };

        Kind kind = Kind::None;
        std::filesystem::path root_dir;
        std::filesystem::path relaunch_path;
        std::filesystem::path appimage_path;

        [[nodiscard]] bool portable() const;

        bool operator==(const InstallLayout&) const = default;
    };

    [[nodiscard]] InstallLayout detect_install_layout(const std::filesystem::path& exe_path,
                                                      const std::filesystem::path& appimage_path = {});

    inline constexpr std::filesystem::perms kExecutablePermissions =
        std::filesystem::perms::owner_all | std::filesystem::perms::group_read | std::filesystem::perms::group_exec |
        std::filesystem::perms::others_read | std::filesystem::perms::others_exec;

    bool make_executable(const std::filesystem::path& path);
    [[nodiscard]] bool is_appimage(const std::filesystem::path& path);
    [[nodiscard]] bool is_windows_installer(const std::filesystem::path& path);
    [[nodiscard]] bool is_client_package(const std::filesystem::path& payload_dir);

} // namespace driscord::update
