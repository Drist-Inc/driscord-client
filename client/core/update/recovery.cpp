#include "update/recovery.hpp"

#include "update/platform.hpp"
#include "update/staging.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

#if defined(_WIN32)
// clang-format off
#include <windows.h>
// clang-format on
#else
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace {
    namespace fs = std::filesystem;
    using namespace driscord::update;

    constexpr std::size_t kFailedLaunches = 2;

    fs::path pending_path(const fs::path& root_dir) { return root_dir / kUpdateDirName / "pending"; }

    const char* name_of(Pending state) {
        switch (state) {
            case Pending::Swapping:
                return "swapping";
            case Pending::Installed:
                return "installed";
        }
        LOG_ERROR() << "update: unknown pending state " << static_cast<int>(state);
        return "swapping";
    }

    bool failed(const PendingUpdate& pending, bool (*alive)(std::int64_t)) {
        const auto running = std::size_t(std::ranges::count_if(pending.processes, alive));
        const auto died = pending.processes.size() - running;
        switch (pending.state) {
            case Pending::Swapping:
                return running == 0;
            case Pending::Installed:
                return running == 0 && died >= kFailedLaunches;
        }
        LOG_ERROR() << "update: unknown pending state " << static_cast<int>(pending.state);
        return false;
    }
} // namespace

namespace driscord::update {

    std::optional<PendingUpdate> read_pending(const fs::path& root_dir) {
        std::ifstream file(pending_path(root_dir));
        std::string line;
        std::getline(file, line);
        std::istringstream fields(line);
        std::string state;
        if (!(fields >> state)) {
            return std::nullopt;
        }
        std::vector<std::int64_t> processes;
        for (std::int64_t process = 0; fields >> process;) {
            processes.push_back(process);
        }
        if (!fields.eof()) {
            return std::nullopt;
        }
        for (const auto known : {Pending::Swapping, Pending::Installed}) {
            if (state == name_of(known)) {
                return PendingUpdate{.state = known, .processes = std::move(processes)};
            }
        }
        return std::nullopt;
    }

    bool write_pending(const fs::path& root_dir, const PendingUpdate& pending) {
        const auto path = pending_path(root_dir);
        if (!make_directories(path.parent_path())) {
            return false;
        }
        std::ofstream file(path, std::ios::trunc);
        file << name_of(pending.state);
        for (const auto process : pending.processes) {
            file << ' ' << process;
        }
        file << '\n';
        return file.flush().good();
    }

    void clear_pending(const fs::path& root_dir) {
        std::error_code ignored;
        fs::remove(pending_path(root_dir), ignored);
    }

    std::int64_t current_process() {
#if defined(_WIN32)
        return static_cast<std::int64_t>(GetCurrentProcessId());
#else
        return static_cast<std::int64_t>(getpid());
#endif
    }

    bool process_alive(std::int64_t process) {
#if defined(_WIN32)
        const auto handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(process));
        if (!handle) {
            return GetLastError() == ERROR_ACCESS_DENIED;
        }
        DWORD code = 0;
        const bool running = !GetExitCodeProcess(handle, &code) || code == STILL_ACTIVE;
        CloseHandle(handle);
        return running;
#else
        return process > 0 && (::kill(static_cast<pid_t>(process), 0) == 0 || errno == EPERM);
#endif
    }

    SwapResult roll_back(const InstallLayout& layout) {
        // Whatever the update had put in place moves aside in its turn.
        const auto rejected = layout.root_dir / kUpdateDirName / "rejected";
        switch (layout.kind) {
            case InstallLayout::Kind::AppImage:
                return apply_image_file(layout.appimage_path,
                                        backup_dir(layout) / layout.appimage_path.filename(),
                                        rejected);
            case InstallLayout::Kind::WindowsFlat:
            case InstallLayout::Kind::MacBundle:
                return apply_payload(layout.root_dir, backup_dir(layout), rejected);
            case InstallLayout::Kind::None:
                return std::unexpected(SwapError{.message = "nothing to roll back", .rollback = Rollback::Restored});
        }
        LOG_ERROR() << "update: unknown install layout " << static_cast<int>(layout.kind);
        return std::unexpected(SwapError{.message = "unknown install layout", .rollback = Rollback::Restored});
    }

    Launch begin_launch(const InstallLayout& layout, bool (*alive)(std::int64_t)) {
        if (!layout.portable()) {
            return Launch::Settled;
        }
        auto pending = read_pending(layout.root_dir);
        if (!pending) {
            return Launch::Settled;
        }
        if (failed(*pending, alive)) {
            if (const auto restored = roll_back(layout); !restored) {
                // Nothing better is at hand; the next launch tries again.
                LOG_WARNING() << "update: cannot roll back: " << restored.error().message;
                return Launch::Settled;
            }
            LOG_WARNING() << "update: the last update did not start; the previous version is back";
            clear_pending(layout.root_dir);
            return Launch::RolledBack;
        }
        if (pending->state == Pending::Swapping) {
            return Launch::Settled;
        }
        pending->processes.push_back(current_process());
        if (!write_pending(layout.root_dir, *pending)) {
            LOG_WARNING() << "update: cannot count the launch of the installed update";
        }
        return Launch::OnTrial;
    }

    void end_trial(const InstallLayout& layout) {
        // Only a trial this process is part of: an update installed since, or
        // one still swapping, is not this launch's to settle.
        const auto pending = layout.portable() ? read_pending(layout.root_dir) : std::nullopt;
        if (pending && pending->state == Pending::Installed &&
            std::ranges::find(pending->processes, current_process()) != pending->processes.end()) {
            clear_pending(layout.root_dir);
        }
    }

} // namespace driscord::update
