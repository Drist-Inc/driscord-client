#pragma once

#if defined(DRISCORD_CEF_ACTIVITIES)
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include <QtGlobal>
#include <functional>
#include <memory>

#include "activities/cef/CefActivityGpuFrames.h"
class QObject;
class QTcpServer;

void ensureCefActivities(QObject* context,
                         std::function<void(QString)> completed,
                         std::function<bool()> requested = {});
#if defined(Q_OS_LINUX)
std::expected<void, QString> loadCefLibrary(const QString& path);
std::expected<void, QString> prepareCefActivityGpuFrames();
#endif
std::expected<std::shared_ptr<const CefActivityGpuFrame>, QString> copyCefActivityGpuFrame(void* source,
                                                                                           const QRect& visibleRect);

void registerCefActivityBrowser(CefRefPtr<CefBrowser> browser);
void unregisterCefActivityBrowser(CefRefPtr<CefBrowser> browser);
bool beginCefActivityBrowserCreation();
void cancelCefActivityBrowserCreation();
bool cefActivityUsesOsr();
bool cefActivityGpuDisabled();
CefRefPtr<CefClient> createCefActivitySmokeBrowser(std::function<void(bool)> completed,
                                                   std::shared_ptr<QTcpServer> fixture);
#endif
