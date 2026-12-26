#include "activities/cef/CefActivityRuntime_p.h"

#include <QFile>
#include <algorithm>
#include <dlfcn.h>
#include <fcntl.h>

#include "cef_linux_api.inc"

namespace {
    struct CefApi {
#define CEF_ENTRY(result, name, parameters, arguments) decltype(&::name) name = nullptr;
#include "cef_linux_api.inc"
#undef CEF_ENTRY
    };

    constinit CefApi cefApi;
} // namespace

std::expected<void, QString> loadCefLibrary(const QString& path) {
    // Warm the file cache on first use before CefInitialize touches scattered code pages on the UI thread.
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        constexpr qint64 chunk = 1024 * 1024;
        // Bound read-ahead even for SDKs with gigabytes of trailing debug information.
        const auto limit = std::min(file.size(), 256 * chunk);
        for (qint64 offset = 0; offset < limit; offset += chunk) {
            if (posix_fadvise(file.handle(), offset, chunk, POSIX_FADV_WILLNEED) != 0)
                break;
        }
    }
    auto* library = dlopen(QFile::encodeName(path).constData(), RTLD_NOW | RTLD_LOCAL);
    if (!library)
        return std::unexpected(
            QStringLiteral("Cannot load CEF from %1: %2").arg(path, QString::fromLocal8Bit(dlerror())));

    CefApi loaded;
#define CEF_ENTRY(result, name, parameters, arguments)                                                                 \
    loaded.name = reinterpret_cast<decltype(loaded.name)>(dlsym(library, #name));                                      \
    if (!loaded.name) {                                                                                                \
        dlclose(library);                                                                                              \
        return std::unexpected(QStringLiteral("Missing CEF entry point %1 in %2").arg(QStringLiteral(#name), path));   \
    }
#include "cef_linux_api.inc"
#undef CEF_ENTRY

    // Keep the module resident until process exit, including cleanup of CEF callbacks.
    cefApi = loaded;
    return {};
}

// Hidden ELF names satisfy the SDK wrapper without interposing libcef's own calls.
#define CEF_ENTRY(result, name, parameters, arguments)                                                                 \
    extern "C" [[gnu::visibility("hidden")]] result driscord_##name parameters asm(#name);                             \
    extern "C" result driscord_##name parameters { return cefApi.name arguments; }
#include "cef_linux_api.inc"
#undef CEF_ENTRY
