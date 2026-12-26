#include "update/install_layout.hpp"

#include "update/platform.hpp"
#include "utils/log.hpp"

#include <array>
#include <fstream>
#include <system_error>

namespace {
    namespace fs = std::filesystem;
}

namespace driscord::update {

    bool InstallLayout::portable() const {
        switch (kind) {
            case Kind::None:
                return false;
            case Kind::WindowsFlat:
            case Kind::AppImage:
            case Kind::MacBundle:
                return true;
        }
        LOG_ERROR() << "update: unknown install layout " << static_cast<int>(kind);
        return false;
    }

    InstallLayout detect_install_layout(const fs::path& exe_path, const fs::path& appimage_path) {
#if defined(__ANDROID__)
        (void) exe_path;
        (void) appimage_path;
        return {};
#else
        std::error_code error;
        if (!appimage_path.empty()) {
            if (appimage_path.is_absolute() && fs::is_regular_file(appimage_path, error)) {
                return {
                    .kind = InstallLayout::Kind::AppImage,
                    .root_dir = appimage_path.parent_path(),
                    .relaunch_path = appimage_path,
                    .appimage_path = appimage_path,
                };
            }
            return {};
        }

#if defined(_WIN32)
        auto exe = fs::absolute(exe_path, error);
        if (error) {
            exe = exe_path;
        }
        const auto dir = exe.parent_path();
        if (exe.filename() == fs::path(kClientExecutable) && fs::exists(dir / "qt.conf", error) &&
            fs::is_directory(dir / "plugins", error)) {
            return {
                .kind = InstallLayout::Kind::WindowsFlat,
                .root_dir = dir,
                .relaunch_path = exe,
                .appimage_path = {},
            };
        }
#elif defined(__APPLE__)
        auto exe = fs::absolute(exe_path, error);
        if (error) {
            exe = exe_path;
        }
        const auto macos = exe.parent_path();
        const auto contents = macos.parent_path();
        const auto bundle = contents.parent_path();
        const auto root = bundle.parent_path();
        if (macos.filename() == "MacOS" && contents.filename() == "Contents" &&
            bundle.filename().native().ends_with(".app") && bundle != root && fs::is_directory(root, error)) {
            return {
                .kind = InstallLayout::Kind::MacBundle,
                .root_dir = root,
                .relaunch_path = exe,
                .appimage_path = {},
            };
        }
#else
        (void) exe_path;
#endif
        return {};
#endif
    }

    bool make_executable(const fs::path& path) {
        std::error_code error;
        fs::permissions(path, kExecutablePermissions, fs::perm_options::replace, error);
        return !error;
    }

    bool is_appimage(const fs::path& path) {
        std::ifstream image(path, std::ios::binary);
        std::array<char, 11> header{};
        if (!image.read(header.data(), header.size())) {
            return false;
        }
        return header[0] == '\x7f' && header[1] == 'E' && header[2] == 'L' && header[3] == 'F' && header[8] == 'A' &&
               header[9] == 'I' && header[10] == '\x02';
    }

    bool is_windows_installer(const fs::path& path) {
        std::ifstream installer(path, std::ios::binary);
        std::array<char, 2> header{};
        if (!installer.read(header.data(), header.size())) {
            return false;
        }
        return header[0] == 'M' && header[1] == 'Z';
    }

    bool is_client_package(const fs::path& payload_dir) {
        std::error_code error;
        return fs::is_regular_file(payload_dir / fs::path(kClientExecutable), error);
    }

} // namespace driscord::update
