#include "activities/cef/CefActivityProcess.h"

#if defined(OS_LINUX)
#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>
#include <gbm.h>
#include <string>
#include <string_view>
#endif

namespace {
#if defined(OS_LINUX)
    void preloadGbmDrivers() {
        const auto* x11 = std::getenv("DISPLAY");
        const auto* wayland = std::getenv("WAYLAND_DISPLAY");
        if (!(x11 && *x11) && !(wayland && *wayland))
            return;
        Dl_info library{};
        if (!dladdr(reinterpret_cast<void*>(&gbm_create_device), &library) || !library.dli_fname)
            return;
        std::error_code error;
        const auto directory = std::filesystem::weakly_canonical(library.dli_fname, error).parent_path() / "gbm";
        if (error)
            return;
        const auto* override = std::getenv("GBM_BACKENDS_PATH");
        const std::string paths = override ? override : directory.string();
        std::string_view remaining(paths);
        while (!remaining.empty()) {
            const auto separator = remaining.find(':');
            const auto path = remaining.substr(0, separator);
            remaining = separator == std::string_view::npos ? std::string_view{} : remaining.substr(separator + 1);
            if (path.empty())
                continue;
            error.clear();
            for (auto entry = std::filesystem::directory_iterator(path, error);
                 !error && entry != std::filesystem::directory_iterator();
                 entry.increment(error)) {
                if (!entry->path().filename().string().ends_with("_gbm.so"))
                    continue;
                // Preload driver code before sandbox/fork without creating GBM devices.
                if (auto* module = dlopen(entry->path().c_str(), RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE))
                    dlclose(module);
            }
        }
    }
#endif
} // namespace

int main(int argc, char* argv[]) {
#if defined(OS_LINUX)
    bool gpuProcess = false, disabled = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        gpuProcess |= argument == "--type=gpu-process" || argument == "--type=zygote";
        disabled |= argument == "--disable-gpu";
    }
    // Sandboxed GPU children can be forked from the zygote instead of execing this helper.
    if (gpuProcess && !disabled)
        preloadGbmDrivers();
#endif
    return CefExecuteProcess(CefMainArgs(argc, argv), createCefActivityProcessApp(), nullptr);
}
