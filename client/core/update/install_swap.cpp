#include "update/install_swap.hpp"

#include "update/install_layout.hpp"
#include "update/platform.hpp"
#include "update/recovery.hpp"
#include "update/staging.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <chrono>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    constexpr auto kRetryDelay = std::chrono::milliseconds(100);
    namespace fs = std::filesystem;
    using namespace driscord;
    using namespace driscord::update;

    bool entry_exists(const fs::path& path) {
        std::error_code error;
        return fs::exists(fs::symlink_status(path, error));
    }

    bool is_real_directory(const fs::path& path) {
        std::error_code error;
        return fs::is_directory(fs::symlink_status(path, error));
    }

    std::vector<fs::path> entry_names(const fs::path& dir) {
        std::vector<fs::path> names;
        std::error_code error;
        for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
            names.push_back(it->path().filename());
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    bool rename_with_retry(const fs::path& from, const fs::path& to, const FileOps& ops) {
        for (int attempt = 0;; ++attempt) {
            if (ops.rename ? ops.rename(from, to) : rename_file(from, to)) {
                return true;
            }
            if (attempt >= ops.retries) {
                return false;
            }
            std::this_thread::sleep_for(kRetryDelay);
        }
    }

    std::unexpected<SwapError> failure(std::string message) {
        return std::unexpected(SwapError{.message = std::move(message), .rollback = Rollback::Restored});
    }

    SwapResult move_entry(const fs::path& from, const fs::path& to, const FileOps& ops) {
        if (is_real_directory(from)) {
            if (!make_directories(to)) {
                return failure("cannot create " + display_path(to));
            }
            for (const auto& name : entry_names(from)) {
                if (auto moved = move_entry(from / name, to / name, ops); !moved) {
                    return moved;
                }
            }
            std::error_code error;
            fs::remove(from, error);
            return {};
        }
        if (entry_exists(to)) {
            return failure(display_path(to) + " already exists");
        }
        if (!rename_with_retry(from, to, ops)) {
            return failure("cannot move " + display_path(from) + " to " + display_path(to));
        }
        return {};
    }

    bool copy_across_volumes(const fs::path& from, const fs::path& to) {
        std::error_code error;
        const auto status = fs::symlink_status(from, error);
        if (fs::is_symlink(status)) {
            fs::copy_symlink(from, to, error);
        } else if (fs::is_regular_file(status)) {
            fs::copy_file(from, to, fs::copy_options::none, error);
        } else {
            return false;
        }
        std::error_code ignored;
        if (error) {
            fs::remove(to, ignored);
            return false;
        }
        if (!fs::remove(from, error)) {
            fs::remove(to, ignored);
            return false;
        }
        return true;
    }
} // namespace

namespace driscord::update {

    bool rename_file(const fs::path& from, const fs::path& to) {
        if (entry_exists(to) || !entry_exists(from)) {
            return false;
        }
        std::error_code error;
        fs::rename(from, to, error);
        if (!error) {
            return true;
        }
        if (error != std::errc::cross_device_link) {
            return false;
        }
        return copy_across_volumes(from, to);
    }

    SwapResult move_tree_per_file(const fs::path& from_dir, const fs::path& to_dir, const FileOps& ops) {
        if (!is_real_directory(from_dir)) {
            return failure(display_path(from_dir) + " is not a directory");
        }
        return move_entry(from_dir, to_dir, ops);
    }

    SwapResult apply_payload(const fs::path& root_dir,
                             const fs::path& payload_dir,
                             const fs::path& backup_dir,
                             const FileOps& ops) {
        std::error_code error;
        if (!fs::is_directory(payload_dir, error)) {
            return failure("payload " + display_path(payload_dir) + " is missing");
        }
        const auto names = entry_names(payload_dir);
        if (std::ranges::find(names, fs::path(kUpdateDirName)) != names.end()) {
            return failure("payload contains " + std::string(kUpdateDirName));
        }
        // A backup still here is an earlier update's, which the start-up
        // cleanup could not remove while the process that left it was still
        // exiting. Its files collide with this backup's; nothing is moved yet.
        fs::remove_all(backup_dir, error);
        if (entry_exists(backup_dir)) {
            return failure("cannot remove the earlier backup " + display_path(backup_dir));
        }
        if (!make_directories(backup_dir)) {
            return failure("cannot create " + display_path(backup_dir));
        }

        std::vector<fs::path> backed_up;
        std::vector<fs::path> installed;

        const auto fail = [&](std::string message) -> SwapResult {
            std::string rollback_errors;
            const auto restore = [&](const fs::path& from, const fs::path& to) {
                if (!entry_exists(from)) {
                    return;
                }
                if (auto restored = move_entry(from, to, ops); !restored) {
                    rollback_errors += rollback_errors.empty() ? "" : "; ";
                    rollback_errors += restored.error().message;
                }
            };
            for (auto it = installed.crbegin(); it != installed.crend(); ++it) {
                restore(root_dir / *it, payload_dir / *it);
            }
            for (auto it = backed_up.crbegin(); it != backed_up.crend(); ++it) {
                restore(backup_dir / *it, root_dir / *it);
            }
            SwapError swap_error{.message = std::move(message), .rollback = Rollback::Restored};
            if (!rollback_errors.empty()) {
                swap_error.rollback = Rollback::Incomplete;
                swap_error.message += "; restoring failed: " + rollback_errors;
            }
            return std::unexpected(std::move(swap_error));
        };

        for (const auto& name : names) {
            if (entry_exists(root_dir / name)) {
                backed_up.push_back(name);
                if (auto moved = move_entry(root_dir / name, backup_dir / name, ops); !moved) {
                    return fail("backup of " + display_path(name) + " failed: " + moved.error().message);
                }
            }
            installed.push_back(name);
            if (auto moved = move_entry(payload_dir / name, root_dir / name, ops); !moved) {
                return fail("install of " + display_path(name) + " failed: " + moved.error().message);
            }
        }
        return {};
    }

    SwapResult apply_image_file(const fs::path& image_path,
                                const fs::path& downloaded_path,
                                const fs::path& backup_dir,
                                const FileOps& ops) {
        std::error_code error;
        if (!fs::is_regular_file(image_path, error)) {
            return failure(display_path(image_path) + " is not a file");
        }
        if (!fs::is_regular_file(downloaded_path, error)) {
            return failure(display_path(downloaded_path) + " is not a file");
        }
        if (!make_directories(backup_dir)) {
            return failure("cannot create " + display_path(backup_dir));
        }
        const auto backup_path = backup_dir / image_path.filename();
        fs::remove(backup_path, error);
        if (!rename_with_retry(image_path, backup_path, ops)) {
            return failure("cannot move " + display_path(image_path) + " aside");
        }
        if (!rename_with_retry(downloaded_path, image_path, ops)) {
            if (rename_with_retry(backup_path, image_path, ops)) {
                return failure("cannot move " + display_path(downloaded_path) + " into place");
            }
            return std::unexpected(SwapError{
                .message = "cannot move " + display_path(downloaded_path) + " into place, nor " +
                           display_path(backup_path) + " back",
                .rollback = Rollback::Incomplete,
            });
        }
        make_executable(image_path);
        return {};
    }

    fs::path backup_dir(const InstallLayout& layout) { return layout.root_dir / kUpdateDirName / "old"; }

    std::string swap_error_text(const SwapError& error, const InstallLayout& layout) {
        switch (error.rollback) {
            case Rollback::Restored:
                return "applying the update failed: " + error.message + " - the previous files were restored";
            case Rollback::Incomplete:
                return "applying the update failed and the previous files could not all be restored: " + error.message +
                       " - reinstall Driscord; the old files are in " + display_path(backup_dir(layout));
            case Rollback::Untouched:
                return "applying the update failed: " + error.message;
        }
        LOG_ERROR() << "update: unknown rollback " << static_cast<int>(error.rollback);
        return "applying the update failed: " + error.message;
    }

    static SwapResult swap_in(const InstallLayout& layout, const fs::path& staged, const FileOps& ops) {
        switch (layout.kind) {
            case InstallLayout::Kind::AppImage:
                return apply_image_file(layout.appimage_path, staged, backup_dir(layout), ops);
            case InstallLayout::Kind::WindowsFlat:
            case InstallLayout::Kind::MacBundle:
                return apply_payload(layout.root_dir, staged, backup_dir(layout), ops);
            case InstallLayout::Kind::None:
                return failure("this build does not run from an install it can update");
        }
        LOG_ERROR() << "update: unknown install layout " << static_cast<int>(layout.kind);
        return failure("unknown install layout");
    }

    SwapResult apply_update(const InstallLayout& layout, const fs::path& staged, const FileOps& ops) {
        if (!layout.portable()) {
            return swap_in(layout, staged, ops);
        }
        if (read_pending(layout.root_dir)) {
            return std::unexpected(SwapError{.message = "an earlier update is still being installed or tested",
                                             .rollback = Rollback::Untouched});
        }
        // Recorded first, so that a swap cut short is undone at the next start.
        if (!write_pending(layout.root_dir, {.state = Pending::Swapping, .processes = {current_process()}})) {
            return failure("cannot record the update in " + display_path(layout.root_dir / kUpdateDirName));
        }
        auto result = swap_in(layout, staged, ops);
        if (result) {
            // Left as Swapping, the next start would undo a finished update.
            if (!write_pending(layout.root_dir, {.state = Pending::Installed, .processes = {}})) {
                LOG_WARNING() << "update: cannot record the finished update; it is kept without a trial";
                clear_pending(layout.root_dir);
            }
        } else if (result.error().rollback == Rollback::Restored) {
            clear_pending(layout.root_dir);
        }
        return result;
    }

    void cleanup_update_dir(const fs::path& root_dir) {
        const auto update_dir = root_dir / kUpdateDirName;
        // An update on trial keeps the files it replaced.
        if (!is_real_directory(update_dir) || read_pending(root_dir)) {
            return;
        }
        std::vector<fs::path> files;
        std::vector<fs::path> dirs;
        std::error_code error;
        for (fs::recursive_directory_iterator it(update_dir, error), end; !error && it != end; it.increment(error)) {
            std::error_code status_error;
            if (it->is_directory(status_error) && !it->is_symlink(status_error)) {
                dirs.push_back(it->path());
            } else {
                files.push_back(it->path());
            }
        }
        std::error_code ignored;
        for (const auto& file : files) {
            fs::remove(file, ignored);
        }
        for (auto it = dirs.crbegin(); it != dirs.crend(); ++it) {
            fs::remove(*it, ignored);
        }
        fs::remove(update_dir, ignored);
    }

} // namespace driscord::update
