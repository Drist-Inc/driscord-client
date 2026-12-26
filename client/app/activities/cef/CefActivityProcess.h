#pragma once

#include "include/cef_app.h"

CefRefPtr<CefApp> createCefActivityProcessApp(CefRefPtr<CefBrowserProcessHandler> browserHandler = nullptr,
                                              bool disableGpu = false);
