#include "update/staging.hpp"

#include "update/download.hpp"
#include "update/install_layout.hpp"
#include "utils/log.hpp"

#include <fstream>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
    namespace fs = std::filesystem;
    using namespace driscord;
    using namespace driscord::update;

    std::unexpected<std::string> failed(std::string message) { return std::unexpected(std::move(message)); }
} // namespace

namespace driscord::update {

    bool make_directories(const fs::path& dir) {
        std::error_code error;
        fs::create_directories(dir, error);
        return fs::is_directory(dir, error);
    }

    bool can_write_in(const fs::path& dir) {
        std::error_code error;
        if (!fs::is_directory(dir, error)) {
            return false;
        }
        const auto probe = dir / ".driscord-write-probe";
        bool written = false;
        {
            std::ofstream file(probe, std::ios::binary | std::ios::trunc);
            written = file.is_open() && file.put('\0').flush().good();
        }
        fs::remove(probe, error);
        return written;
    }

    std::string display_path(const fs::path& path) {
        const auto utf8 = path.generic_u8string();
        return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
    }

    std::string
    apply_hint(Artifact artifact, InstallLayout::Kind kind, bool in_install_dir, const std::string& staging) {
        const auto unwritable = [&](std::string_view what) {
            return in_install_dir ? std::string()
                                  : "The install directory is not writable; " + std::string(what) + " in " + staging +
                                        " manually.";
        };
        switch (artifact) {
            case Artifact::Apk:
                return {};
            case Artifact::Image:
                switch (kind) {
                    case InstallLayout::Kind::AppImage:
                        return unwritable("replace the AppImage");
                    case InstallLayout::Kind::None:
                    case InstallLayout::Kind::WindowsFlat:
                    case InstallLayout::Kind::MacBundle:
                        return "This build does not run from an AppImage; the update was saved to " + staging + ".";
                }
                LOG_ERROR() << "update: unknown install layout " << static_cast<int>(kind);
                return "This build does not run from an AppImage; the update was saved to " + staging + ".";
            case Artifact::Archive:
                switch (kind) {
                    case InstallLayout::Kind::WindowsFlat:
                    case InstallLayout::Kind::AppImage:
                    case InstallLayout::Kind::MacBundle:
                        return unwritable("apply the archive");
                    case InstallLayout::Kind::None:
                        return "This build does not run from a portable package; the update was saved to " + staging +
                               ".";
                }
                LOG_ERROR() << "update: unknown install layout " << static_cast<int>(kind);
                return "This build does not run from a portable package; the update was saved to " + staging + ".";
            case Artifact::Installer:
                switch (kind) {
                    case InstallLayout::Kind::WindowsFlat:
                        return unwritable("run the installer");
                    case InstallLayout::Kind::None:
                    case InstallLayout::Kind::AppImage:
                    case InstallLayout::Kind::MacBundle:
                        return "This build does not run from a Windows installation; run the installer in " + staging +
                               " manually.";
                }
                LOG_ERROR() << "update: unknown install layout " << static_cast<int>(kind);
                return "This build does not run from a Windows installation; run the installer in " + staging +
                       " manually.";
        }
        LOG_ERROR() << "update: unknown artifact " << static_cast<int>(artifact);
        return "The update was saved to " + staging + ".";
    }

    std::expected<void, std::string> prepare_download(const fs::path& part, std::int64_t size) {
        const auto dir = part.parent_path();
        if (!make_directories(dir)) {
            return failed("cannot create " + display_path(dir));
        }
        if (!has_room_for(dir, size)) {
            return failed("not enough disk space in " + display_path(dir));
        }
        return {};
    }

    std::expected<void, std::string> finalize_download(const fs::path& part, const fs::path& file) {
        std::error_code error;
        fs::remove(file, error);
        error.clear();
        fs::rename(part, file, error);
        if (error) {
            fs::remove(part, error);
            return failed("cannot finalize " + display_path(file));
        }
        return {};
    }

    std::expected<void, std::string> stage_image(const fs::path& image) {
        if (!is_appimage(image)) {
            std::error_code error;
            fs::remove(image, error);
            return failed("downloaded file is not an AppImage");
        }
        make_executable(image);
        return {};
    }

    std::expected<void, std::string> stage_installer(const fs::path& installer) {
        if (!is_windows_installer(installer)) {
            std::error_code error;
            fs::remove(installer, error);
            return failed("downloaded file is not a Windows installer");
        }
        return {};
    }

    std::string windows_installer_arguments(std::int64_t wait_pid, const fs::path& install_dir) {
        std::string target = display_path(install_dir);
        for (char& ch : target) {
            if (ch == '/') {
                ch = '\\';
            }
        }
        while (target.size() > 3 && target.back() == '\\') {
            target.pop_back();
        }
        std::string args = "/S";
        if (wait_pid > 0) {
            args += " /WAITPID=" + std::to_string(wait_pid);
        }
        args += " /RELAUNCH";
        if (!target.empty()) {
            // NSIS requires /D= to be the final, unquoted argument even when the path contains spaces.
            args += " /D=" + target;
        }
        return args;
    }

    std::string
    windows_setup_base_url(std::string_view base_url, std::string_view project, std::string_view setup_project) {
        while (!base_url.empty() && base_url.back() == '/') {
            base_url.remove_suffix(1);
        }
        if (base_url.empty() || project.empty() || setup_project.empty()) {
            return std::string(base_url);
        }
        const std::string suffix = "/" + std::string(project);
        if (base_url.ends_with(suffix)) {
            return std::string(base_url.substr(0, base_url.size() - project.size())) + std::string(setup_project);
        }
        return std::string(base_url);
    }

    std::expected<void, std::string> prepare_payload(const fs::path& payload_dir) {
        std::error_code error;
        fs::remove_all(payload_dir, error);
        if (!make_directories(payload_dir)) {
            return failed("cannot create " + display_path(payload_dir));
        }
        return {};
    }

    std::expected<void, std::string> check_payload(const fs::path& payload_dir) {
        if (!is_client_package(payload_dir)) {
            return failed("extracted archive is not a client package");
        }
        return {};
    }

} // namespace driscord::update
