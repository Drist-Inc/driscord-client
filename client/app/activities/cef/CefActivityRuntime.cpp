#include "activities/cef/CefActivityRuntime.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>
#endif
#if defined(Q_OS_WIN)
#include <QProcess>
#include <QtCore/qt_windows.h>
#endif

#if defined(DRISCORD_CEF_ACTIVITIES)
#include "activities/cef/CefActivityProcess.h"
#include "activities/cef/CefActivityPump.h"
#include "activities/cef/CefActivityRuntime_p.h"
#include "include/cef_api_hash.h"
#include "include/cef_app.h"
#include "include/cef_task_manager.h"
#if defined(Q_OS_MACOS)
#include "include/wrapper/cef_library_loader.h"
#endif
#include "log.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace {
    const char* taskType(cef_task_type_t type) {
        switch (type) {
            case CEF_TASK_TYPE_UNKNOWN:
                return "unknown";
            case CEF_TASK_TYPE_BROWSER:
                return "browser";
            case CEF_TASK_TYPE_GPU:
                return "gpu";
            case CEF_TASK_TYPE_ZYGOTE:
                return "zygote";
            case CEF_TASK_TYPE_UTILITY:
                return "utility";
            case CEF_TASK_TYPE_RENDERER:
                return "renderer";
            case CEF_TASK_TYPE_EXTENSION:
                return "extension";
            case CEF_TASK_TYPE_GUEST:
                return "guest";
            case CEF_TASK_TYPE_PLUGIN_DEPRECATED:
                return "plugin";
            case CEF_TASK_TYPE_SANDBOX_HELPER:
                return "sandbox_helper";
            case CEF_TASK_TYPE_DEDICATED_WORKER:
                return "dedicated_worker";
            case CEF_TASK_TYPE_SHARED_WORKER:
                return "shared_worker";
            case CEF_TASK_TYPE_SERVICE_WORKER:
                return "service_worker";
            case CEF_TASK_TYPE_NUM_VALUES:
                break;
        }
        LOG_ERROR() << "[cef-activities] unknown task type " << static_cast<int>(type);
        return "unknown";
    }

    struct Runtime {
        Runtime() {
            gpuTrim.setSingleShot(true);
            gpuTrim.setInterval(std::chrono::seconds(1));
            QObject::connect(&gpuTrim, &QTimer::timeout, &gpuTrim, [this] {
                if (gpuFrames && gpuFrames->trim())
                    gpuTrim.start();
            });
        }
        std::unique_ptr<CefActivityGpuFrames> gpuFrames;
        QTimer gpuTrim;
        CefActivityPump pump{CefDoMessageLoopWork};
        CefRefPtr<CefApp> app;
        CefRefPtr<CefTaskManager> taskManager;
        std::vector<CefRefPtr<CefBrowser>> browsers;
        bool osr = false;
        bool gpuDisabled = false;
        bool closing = false;
        int pendingBrowsers = 0;
        QEventLoop* closingLoop = nullptr;
        void updatePumpActivity() { pump.setQuiescent(browsers.empty() && pendingBrowsers == 0 && !closing); }
        void finishClosing() {
            if (closingLoop && browsers.empty() && pendingBrowsers == 0)
                closingLoop->quit();
        }
    };
    std::unique_ptr<Runtime> runtime;

    struct Startup {
        int argc;
        char** argv;
        void* sandboxInfo;
        QString subprocessPath;
        std::function<void(int)> exitProcess;
        bool disableGpu = false;
    };
    std::optional<Startup> startup;
    QString startupError;

    class BrowserProcess final : public CefBrowserProcessHandler {
    public:
        void OnScheduleMessagePumpWork(int64_t delay) override {
            if (auto* application = QCoreApplication::instance())
                QMetaObject::invokeMethod(
                    application,
                    [due = CefActivityPump::deadline(delay)] {
                        if (runtime)
                            runtime->pump.schedule(due);
                    },
                    Qt::QueuedConnection);
        }

    private:
        IMPLEMENT_REFCOUNTING(BrowserProcess);
    };

    CefMainArgs mainArguments(int argc, char* argv[]) {
#if defined(Q_OS_WIN)
        Q_UNUSED(argc);
        Q_UNUSED(argv);
        return CefMainArgs(GetModuleHandleW(nullptr));
#else
        return CefMainArgs(argc, argv);
#endif
    }
} // namespace

static std::expected<void, QString> initializeCefActivities(const Startup& args) {
    if (runtime)
        return {};
    const QFileInfo helper(args.subprocessPath);
    if (!helper.isFile() || !helper.isExecutable())
        return std::unexpected(QStringLiteral("CEF helper unavailable"));
#if defined(Q_OS_LINUX)
    const QDir resources(helper.absolutePath());
#elif defined(Q_OS_MACOS)
    static CefScopedLibraryLoader loader;
    if (!loader.LoadInMain())
        return std::unexpected(QStringLiteral("The CEF framework could not be loaded"));
#endif
    auto state = std::make_unique<Runtime>();
    state->osr = true;
    state->gpuDisabled = args.disableGpu || QQuickWindow::graphicsApi() == QSGRendererInterface::Software;
    state->app = createCefActivityProcessApp(new BrowserProcess, state->gpuDisabled);
    CefSettings settings;
    settings.external_message_pump = true;
    settings.windowless_rendering_enabled = state->osr;
    // CI containers deny user namespaces; only the smoke test may bypass the browser sandbox.
    settings.no_sandbox = qEnvironmentVariableIsSet("DRISCORD_CEF_TEST_NO_SANDBOX") &&
                          QCoreApplication::arguments().contains(QStringLiteral("--smoke-test"));
    CefString(&settings.browser_subprocess_path) = args.subprocessPath.toStdString();
#if defined(Q_OS_LINUX)
    CefString(&settings.resources_dir_path) = resources.absolutePath().toStdString();
    CefString(&settings.locales_dir_path) = resources.filePath(QStringLiteral("locales")).toStdString();
#endif
    const auto profile =
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("cef"));
    if (!QFileInfo(profile).isAbsolute() || !QDir().mkpath(profile))
        return std::unexpected(QStringLiteral("Cannot create the CEF profile directory: %1").arg(profile));
    CefString(&settings.root_cache_path) = profile.toStdString();
    CefString(&settings.log_file) = QDir(profile).filePath(QStringLiteral("cef-activities.log")).toStdString();
    QElapsedTimer initialization;
    initialization.start();
    if (!CefInitialize(mainArguments(args.argc, args.argv), settings, state->app, args.sandboxInfo)) {
        // CEF requires immediate exit after a failed initialization, even on singleton relaunch.
        const int code = CefGetExitCode();
        args.exitProcess(code);
        return std::unexpected(QStringLiteral("CEF initialization failed (%1)").arg(code));
    }
    qInfo() << "[cef-activities] CefInitialize ms" << initialization.elapsed();
    runtime = std::move(state);
    runtime->taskManager = CefTaskManager::GetTaskManager();
    runtime->pump.start();
    qInfo() << "[cef-activities] Qt Quick scene composition;"
#if defined(Q_OS_WIN)
            << "D3D11 GPU frames with software fallback";
#elif defined(Q_OS_MACOS)
            << "Metal GPU frames with software fallback";
#else
            << "EGL DMA-BUF GPU frames with software fallback";
#endif
    return {};
}

void configureCefActivities(int argc,
                            char* argv[],
                            void* sandboxInfo,
                            QString subprocessPath,
                            std::function<void(int)> exitProcess,
                            bool disableGpu) {
    startup.emplace(argc, argv, sandboxInfo, std::move(subprocessPath), std::move(exitProcess), disableGpu);
}

#if defined(Q_OS_WIN)
static QString prepareCefRuntime(const QString& directory) {
    if (!QFileInfo(QDir(directory).filePath(QStringLiteral("libcef.dll"))).isFile())
        return QStringLiteral("CEF library unavailable");
    wchar_t systemDirectory[MAX_PATH];
    const auto length = GetSystemDirectoryW(systemDirectory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return QStringLiteral("Cannot locate Windows sandbox permission tools");
    QProcess permissions;
    permissions.start(QDir(QString::fromWCharArray(systemDirectory, length)).filePath(QStringLiteral("icacls.exe")),
                      {directory,
                       QStringLiteral("/grant"),
                       QStringLiteral("*S-1-15-2-2:(OI)(CI)(RX)"),
                       QStringLiteral("/T"),
                       QStringLiteral("/Q")});
    if (!permissions.waitForFinished(30000)) {
        permissions.kill();
        permissions.waitForFinished(1000);
        return QStringLiteral("Cannot set CEF sandbox permissions: %1").arg(permissions.errorString());
    }
    if (permissions.exitStatus() != QProcess::NormalExit || permissions.exitCode() != 0)
        return QStringLiteral("Cannot set CEF sandbox permissions: %1")
            .arg(QString::fromLocal8Bit(permissions.readAllStandardError()));
    // Resolve the SDK's delay-loaded libcef.dll here, before the first CefString on the UI thread.
    QElapsedTimer load;
    load.start();
    if (!cef_api_hash(CEF_API_VERSION, 0))
        return QStringLiteral("The CEF API version is unavailable");
    qInfo() << "[cef-activities] library load ms" << load.elapsed();
    return {};
}
#elif defined(Q_OS_LINUX)
static QString prepareCefRuntime(const QString& directory) {
    const auto loaded = loadCefLibrary(QDir(directory).filePath(QStringLiteral("libcef.so")));
    return loaded ? QString{} : loaded.error();
}
#endif

#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
static const QFuture<QString>& cefRuntimePreparation() {
    static const auto preparation = [] {
        QPromise<QString> promise;
        promise.start();
        auto future = promise.future();
        const auto directory = QFileInfo(startup->subprocessPath).absolutePath();
        QThreadPool::globalInstance()->start([directory, promise = std::move(promise)]() mutable {
            QElapsedTimer timer;
            timer.start();
            promise.addResult(prepareCefRuntime(directory));
            qInfo() << "[cef-activities] runtime preparation ms" << timer.elapsed();
            promise.finish();
        });
        return future;
    }();
    return preparation;
}
#endif

void prepareCefActivities() {
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    // Share preparation across picker and join. Only a still-open browser view may initialize CEF.
    if (startup && !QCoreApplication::closingDown())
        (void) cefRuntimePreparation();
#endif
}

void ensureCefActivities(QObject* context, std::function<void(QString)> completed, std::function<bool()> requested) {
    if (requested && !requested())
        return;
    if (cefActivitiesReady())
        return completed({});
    if (!startup)
        return completed(startupError.isEmpty() ? QStringLiteral("The CEF activity runtime is unavailable")
                                                : startupError);
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    const auto& preparation = cefRuntimePreparation();
    if (!preparation.isFinished()) {
        auto* watcher = new QFutureWatcher<QString>(context);
        QObject::connect(
            watcher,
            &QFutureWatcher<QString>::finished,
            context,
            [watcher, context, completed = std::move(completed), requested = std::move(requested)]() mutable {
                watcher->deleteLater();
                ensureCefActivities(context, std::move(completed), std::move(requested));
            });
        watcher->setFuture(preparation);
        return;
    }
    if (const auto error = preparation.result(); !error.isEmpty())
        return completed(error);
#else
    Q_UNUSED(context);
#endif
    auto arguments = std::exchange(startup, std::nullopt);
    const auto initialized = initializeCefActivities(*arguments);
    if (!initialized)
        startupError = initialized.error();
    completed(startupError);
}

bool cefActivitiesReady() { return runtime && !runtime->closing; }

QStringList cefActivityMemoryReports() {
    if (!cefActivitiesReady())
        return {};
    const auto& manager = runtime->taskManager;
    CefTaskManager::TaskIdList ids;
    if (!manager || !manager->GetTaskIdsList(ids))
        return {QStringLiteral("source=cef_task_manager status=unavailable")};
    if (ids.empty())
        return {QStringLiteral("source=cef_task_manager status=pending task_count=0")};
    QStringList reports;
    for (const auto id : ids) {
        CefTaskInfo info;
        if (!manager->GetTaskInfo(id, info)) {
            reports << QStringLiteral("source=cef_task_manager task_id=%1 status=unavailable").arg(id);
            continue;
        }
        // Tasks can share a process; their footprints must not be summed. Zero also means not sampled yet in CEF.
        reports << QStringLiteral("source=cef_task_manager scope=task task_id=%1 type=%2 memory_footprint_bytes=%3 "
                                  "gpu_memory_bytes=%4 gpu_memory_inflated=%5 cpu_pct=%6")
                       .arg(id)
                       .arg(QLatin1String(taskType(info.type)))
                       .arg(info.memory <= 0 ? QStringLiteral("n/a") : QString::number(info.memory))
                       .arg(info.gpu_memory <= 0 ? QStringLiteral("n/a") : QString::number(info.gpu_memory))
                       .arg(info.is_gpu_memory_inflated ? QStringLiteral("true") : QStringLiteral("false"))
                       .arg(std::isfinite(info.cpu_usage) && info.cpu_usage >= 0
                                ? QString::number(info.cpu_usage, 'f', 2)
                                : QStringLiteral("n/a"));
    }
    return reports;
}

#if defined(Q_OS_LINUX)
std::expected<void, QString> prepareCefActivityGpuFrames() {
    if (!runtime || runtime->closing)
        return std::unexpected(QStringLiteral("The CEF GPU runtime is not available"));
    if (qEnvironmentVariableIsEmpty("DISPLAY") && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
        return std::unexpected(QStringLiteral("CEF DMA-BUF export requires an X11 or Wayland display"));
    if (!runtime->gpuFrames)
        runtime->gpuFrames = std::make_unique<CefActivityGpuFrames>();
    return runtime->gpuFrames->initialize();
}
#endif

std::expected<std::shared_ptr<const CefActivityGpuFrame>, QString> copyCefActivityGpuFrame(void* source,
                                                                                           const QRect& visibleRect) {
    if (!runtime || runtime->closing)
        return std::shared_ptr<const CefActivityGpuFrame>{};
    if (QThread::currentThread() != QCoreApplication::instance()->thread())
        return std::unexpected(QStringLiteral("CEF GPU copies must run on the application thread"));
    const auto browsers = std::max(std::size_t{1}, runtime->browsers.size());
    if (!runtime->gpuFrames)
        runtime->gpuFrames = std::make_unique<CefActivityGpuFrames>();
    runtime->gpuTrim.start();
    return runtime->gpuFrames->copy(source, visibleRect, kCefGpuFrameSlotsPerBrowser * browsers);
}

bool cefActivityUsesOsr() { return runtime && runtime->osr; }
bool cefActivityGpuDisabled() { return runtime && runtime->gpuDisabled; }

bool beginCefActivityBrowserCreation() {
    if (!cefActivitiesReady())
        return false;
    ++runtime->pendingBrowsers;
    runtime->updatePumpActivity();
    return true;
}

void cancelCefActivityBrowserCreation() {
    if (runtime) {
        --runtime->pendingBrowsers;
        if (runtime->browsers.empty() && runtime->pendingBrowsers == 0)
            runtime->gpuFrames.reset();
        runtime->updatePumpActivity();
        runtime->finishClosing();
    }
}

void registerCefActivityBrowser(CefRefPtr<CefBrowser> browser) {
    if (runtime) {
        --runtime->pendingBrowsers;
        runtime->browsers.push_back(browser);
        runtime->updatePumpActivity();
        if (runtime->closing)
            browser->GetHost()->CloseBrowser(true);
    }
}

void unregisterCefActivityBrowser(CefRefPtr<CefBrowser> browser) {
    if (runtime) {
        std::erase_if(runtime->browsers, [&](const auto& value) { return value->IsSame(browser); });
        if (runtime->browsers.empty() && runtime->pendingBrowsers == 0)
            runtime->gpuFrames.reset();
        runtime->updatePumpActivity();
        runtime->finishClosing();
    }
}

void shutdownCefActivities() {
    startup.reset();
    if (!runtime)
        return;
    runtime->closing = true;
    runtime->updatePumpActivity();
    {
        const auto browsers = runtime->browsers;
        for (const auto& browser : browsers) browser->GetHost()->CloseBrowser(true);
    }
    if (!runtime->browsers.empty() || runtime->pendingBrowsers != 0) {
        // The outer application event loop has finished. Keep the owned CEF
        // pump alive until every asynchronous creation/close has completed.
        QEventLoop closingLoop;
        runtime->closingLoop = &closingLoop;
        QTimer warning;
        warning.setSingleShot(true);
        QObject::connect(&warning, &QTimer::timeout, &closingLoop, [] {
            qWarning() << "[cef-activities] waiting for browser processes to close";
        });
        warning.start(10000);
        closingLoop.exec(QEventLoop::ExcludeUserInputEvents);
        runtime->closingLoop = nullptr;
    }
    runtime->pump.stop();
    runtime->taskManager = nullptr;
    runtime->app = nullptr;
    CefShutdown();
    runtime.reset();
}

#if defined(DRISCORD_CEF_LIFECYCLE_TEST)
namespace cef_lifecycle_test {
    void installTestRuntime(bool osr, bool gpuDisabled) {
        runtime = std::make_unique<Runtime>();
        runtime->osr = osr;
        runtime->gpuDisabled = gpuDisabled;
    }
    void setTestRuntimeClosing(bool closing) {
        if (runtime)
            runtime->closing = closing;
    }
    void resetTestRuntime() { runtime.reset(); }
    int pendingBrowserCount() { return runtime ? runtime->pendingBrowsers : 0; }
    std::size_t registeredBrowserCount() { return runtime ? runtime->browsers.size() : 0; }
} // namespace cef_lifecycle_test
#endif

#else
void configureCefActivities(int, char*[], void*, QString, std::function<void(int)>, bool) {}
void prepareCefActivities() {}
bool cefActivitiesReady() { return false; }
QStringList cefActivityMemoryReports() { return {}; }
void shutdownCefActivities() {}
#endif

#if !defined(Q_OS_MACOS) || !defined(DRISCORD_CEF_ACTIVITIES)
void prepareCefActivitiesMacApplication() {}
#endif
