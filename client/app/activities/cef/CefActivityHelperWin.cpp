#include "activities/cef/CefActivityProcess.h"
#include "include/cef_sandbox_win.h"

namespace {
    int runHelper(HINSTANCE instance, void* sandboxInfo) {
        const auto code = CefExecuteProcess(CefMainArgs(instance), createCefActivityProcessApp(), sandboxInfo);
        return code >= 0 ? code : 1;
    }
} // namespace

CEF_BOOTSTRAP_EXPORT int RunWinMain(HINSTANCE instance, LPWSTR, int, void* sandboxInfo, cef_version_info_t*) {
    return runHelper(instance, sandboxInfo);
}

CEF_BOOTSTRAP_EXPORT int RunConsoleMain(int, char*[], void* sandboxInfo, cef_version_info_t*) {
    return runHelper(GetModuleHandleW(nullptr), sandboxInfo);
}
