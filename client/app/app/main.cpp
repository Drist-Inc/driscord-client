#include <QApplication>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QNetworkProxyFactory>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QStyleHints>
#include <QThread>
#include <QTimer>
#include <QUrl>
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
#include <QSessionManager>
#endif

#include <chrono>
#include <expected>
#include <iostream>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "app/AppConfig.h"
#include "app/Application.h"
#include "app/CrashSentinel.h"
#include "app/InviteActivation.h"
#include "app/InviteProtocol.h"
#include "app/InviteUrlEvents.h"
#include "app/LinuxInviteProtocol.h"
#include "app/LocalProfile.h"
#include "app/Logging.h"
#include "app/ProcessMemory.h"
#include "app/SystemInfo.h"
#include "app/UiResponsivenessMonitor.h"
#if defined(DRISCORD_CEF_ACTIVITIES)
#include "activities/cef/CefActivityRuntime.h"
#if !defined(Q_OS_WIN)
#include <dlfcn.h>
#endif
#endif
#include "app/MacInviteProtocol.h"
#include "bench/BenchRunner.h"
#include "driscord/client_build_config.hpp"
#include "driscord/version.hpp"
#include "log.hpp"
#include "media/VideoSinks.h"
#include "media/runtime_internal.hpp"
#include "spaces/SpacesScene.h"
#include "testing/TestControlServer.h"
#include "update/FilesystemPath.h"
#include "update/UpdateManager.h"
#include "update/install_layout.hpp"
#include "update/recovery.hpp"

#ifdef Q_OS_ANDROID
#include "media/audio/devices/android.hpp"
#include <QGuiApplication>
#include <QJniEnvironment>
#include <QJniObject>
#endif

#ifdef Q_OS_WIN
#include "window/NativeResizePump.h"
#include <QSettings>
#include <QtCore/qt_windows.h>
#include <shlobj.h>
#if defined(DRISCORD_CEF_ACTIVITIES)
#include "include/cef_sandbox_win.h"
#include <shellapi.h>
#include <vector>
#endif
#endif

#ifdef Q_OS_MACOS
#include <QSettings>
#endif

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#endif

namespace {
    class DriscordApplication final : public QApplication {
    public:
        using QApplication::QApplication;

        void setUiMonitor(UiResponsivenessMonitor* monitor) noexcept { m_uiMonitor = monitor; }

        bool notify(QObject* receiver, QEvent* event) override {
            if (QThread::currentThread() != thread())
                return QApplication::notify(receiver, event);
            auto* monitor = m_uiMonitor;
            if (!monitor || !monitor->enabled())
                return QApplication::notify(receiver, event);
            struct EventScope {
                DriscordApplication& app;
                UiResponsivenessMonitor* monitor;
                UiResponsivenessMonitor::EventToken token;
                ~EventScope() {
                    if (app.m_uiMonitor == monitor)
                        monitor->endEvent(token);
                    else
                        UiResponsivenessMonitor::releaseEventDepth(token);
                }
            } scope{*this, monitor, monitor->beginEvent(receiver, event)};
            return QApplication::notify(receiver, event);
        }

    private:
        UiResponsivenessMonitor* m_uiMonitor = nullptr;
    };

#if defined(DRISCORD_CEF_ACTIVITIES)
    bool cefLibraryLoaded() {
#if defined(Q_OS_WIN)
        return GetModuleHandleW(L"libcef.dll") != nullptr;
#else
#if defined(Q_OS_MACOS)
        const auto library = QDir(QCoreApplication::applicationDirPath())
                                 .absoluteFilePath(QStringLiteral(
                                     "../Frameworks/Chromium Embedded Framework.framework/Chromium Embedded Framework"))
                                 .toUtf8();
#else
        constexpr std::string_view library = "libcef.so";
#endif
        auto* handle = dlopen(library.data(), RTLD_NOLOAD | RTLD_LAZY);
        if (handle)
            dlclose(handle);
        return handle != nullptr;
#endif
    }
#endif

    bool prepareGraphics() {
        if (softwareQuickBackendRequested() || QQuickWindow::graphicsApi() == QSGRendererInterface::Software) {
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
            return true;
        }
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        if (!qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND") || !qEnvironmentVariableIsEmpty("QMLSCENE_DEVICE") ||
            QQuickWindow::graphicsApi() != QSGRendererInterface::OpenGL)
            return false;

        QOpenGLContext context;
        context.setFormat(QSurfaceFormat::defaultFormat());
        context.setShareContext(QOpenGLContext::globalShareContext());
        if (context.create()) {
            QOffscreenSurface surface(context.screen());
            surface.setFormat(context.format());
            surface.create();
            if (surface.isValid() && context.makeCurrent(&surface)) {
                const auto* renderer = reinterpret_cast<const char*>(context.functions()->glGetString(GL_RENDERER));
                const QString rendererName = renderer ? QString::fromUtf8(renderer) : QString{};
                const bool softwareGl = isSoftwareRendererName(rendererName);
                context.doneCurrent();
                if (softwareGl) {
                    qInfo() << "[graphics] Software OpenGL renderer detected:" << rendererName;
                    if (qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND")) {
                        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
                        qInfo() << "[graphics] Using Qt Quick software instead of software OpenGL";
                        return true;
                    }
                    // On X11 without hardware vsync, Qt's threaded render loop can spin
                    // unthrottled on llvmpipe/softpipe; throttle to the basic timer loop.
                    if (!qEnvironmentVariableIsSet("QSG_RENDER_LOOP") &&
                        QGuiApplication::platformName() == QLatin1StringView("xcb")) {
                        qputenv("QSG_RENDER_LOOP", "basic");
                        qInfo() << "[graphics] Using basic Qt Quick render loop on X11 with software OpenGL";
                    }
                    return true;
                }
                return false;
            }
        }

        // Qt cannot change the scene graph backend after the first Quick window.
        qWarning() << "[graphics] OpenGL unavailable; using software Qt Quick rendering";
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        return true;
#elif defined(Q_OS_WIN)
        if (hasOnlySoftwareDisplayAdapters()) {
            qInfo() << "[graphics] Software display adapter detected; disabling GPU-heavy ambient effects and CEF GPU "
                       "compositing";
            return true;
        }
        return false;
#else
        return false;
#endif
    }

#ifdef Q_OS_MACOS
    void dropStalePrivacyGrants() {
        QSettings installed(QString::fromLatin1(driscord::kOrganizationName),
                            QString::fromLatin1(driscord::kApplicationName));
        const auto key = QStringLiteral("macos/privacyGrantsVersion");
        const auto version = QCoreApplication::applicationVersion();
        if (installed.value(key).toString() == version)
            return;
        // Recorded first: a reset that ends this process must not repeat on every start.
        installed.setValue(key, version);
        installed.sync();
        const int result = QProcess::execute(
            QStringLiteral("/usr/bin/tccutil"),
            {QStringLiteral("reset"), QStringLiteral("All"), QString::fromLatin1(driscord::kApplicationId)});
        if (result == 0)
            qInfo() << "[privacy] dropped the privacy grants of the previous build";
        else
            qWarning() << "[privacy] tccutil reset failed:" << result;
    }
#endif

    int runBenchmark(QApplication& app) {
        installLogging();
        prepareGraphics();
        driscord::media::WebRtcLogSink webrtcLogs;
        VideoSinks sinks;
        BenchRunner runner(sinks);
        QQmlApplicationEngine engine;
        engine.setInitialProperties({{QStringLiteral("runner"), QVariant::fromValue(&runner)},
                                     {QStringLiteral("videoSinks"), QVariant::fromValue(&sinks)}});
        QObject::connect(
            &engine,
            &QQmlApplicationEngine::objectCreationFailed,
            &app,
            [] { QCoreApplication::exit(-1); },
            Qt::QueuedConnection);
        engine.loadFromModule("driscord", "BenchWindow");
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
        if (!window || !runner.watch(*window))
            return 1;
        return app.exec();
    }

    int runSpacesDemo(QApplication& app) {
        prepareGraphics();
        SpacesScene scene;
        scene.restoreMovementPreference();
        QQmlApplicationEngine engine;
        engine.setInitialProperties({{QStringLiteral("scene"), QVariant::fromValue(&scene)}});
        QObject::connect(
            &engine,
            &QQmlApplicationEngine::objectCreationFailed,
            &app,
            [] { QCoreApplication::exit(1); },
            Qt::QueuedConnection);
        engine.loadFromModule("driscord", "SpacesWindow");
        if (engine.rootObjects().isEmpty())
            return 1;
        if (app.arguments().contains(QStringLiteral("--smoke-test")))
            QTimer::singleShot(350, &app, &QCoreApplication::quit);
        return app.exec();
    }

    int handleEarlyArguments(int argc, char* argv[]) {
        for (int index = 1; index < argc; ++index) {
            const std::string_view argument(argv[index]);

            if (argument == "--version" || argument == "-V") {
                std::cout << "Driscord " << driscord::kVersion << '\n';
                return 0;
            }

            if (argument == "--help" || argument == "-h") {
                std::cout
                    << "Usage: driscord [options]\n\n"
                       "Options:\n"
                       "  -h, --help       Show this help and exit\n"
                       "  -V, --version    Show the application version and exit\n"
                       "      --profile NAME Use a separate local account and settings profile\n"
                       "                     NAME: 1-64 lowercase letters, digits, _ or -; start with a letter "
                       "or digit\n"
                       "      --api-url URL  Use another API server: http(s)://host[:port], or a bare host "
                       "for https\n"
                       "      --invite INVITE Open an invite code or a link for the configured API server\n"
                       "      --activity-runtime-dir DIR Use installed activity runtime bundles from DIR\n"
                       "      --allow-unsigned-activity-runtimes Allow local development bundles with a loopback API\n"
                       "      --disable-activities Start without the embedded activity browser\n"
                       "      --smoke-test Load the UI and CEF renderer, then exit\n"
                       "      --test-control-port PORT Start loopback-only test control HTTP server on 127.0.0.1:PORT\n"
                       "      --spaces-demo Open the local diagonal Spaces editor and atlas\n"
                       "      --bench      Measure screen sharing and viewing on this machine, CPU path "
                       "first, then the GPU path\n";
                return 0;
            }
        }

        return -1;
    }
} // namespace

#if defined(DRISCORD_CEF_ACTIVITIES) && defined(Q_OS_WIN)
int runDriscord(int argc, char* argv[], void* cefSandboxInfo) {
#else
#if defined(Q_OS_ANDROID)
Q_DECL_EXPORT
#endif
int main(int argc, char* argv[]) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    void* cefSandboxInfo = nullptr;
#endif
#endif
    configureProcessMemory();
    if (const int earlyExitCode = handleEarlyArguments(argc, argv); earlyExitCode >= 0)
        return earlyExitCode;

#if defined(DRISCORD_CEF_ACTIVITIES)
    prepareCefActivitiesMacApplication();
#if defined(Q_OS_LINUX)
    // Keep Qt's dispatcher separate from CEF's GLib pump to avoid an idle busy loop.
    qputenv("QT_NO_GLIB", "1");
    // DMA-BUF presentation needs EGL; Qt retains GLX fallback if EGL is unavailable.
    if (!qEnvironmentVariableIsSet("QT_XCB_GL_INTEGRATION"))
        qputenv("QT_XCB_GL_INTEGRATION", "xcb_egl");
#endif
#endif

    const auto benchStartupT0 = std::chrono::steady_clock::now();
    const bool benchStartup = qEnvironmentVariableIntValue("DRISCORD_BENCH_STARTUP") != 0;

    // Qt reports the active graphics backend, GPU and driver when the scene graph starts.
    qputenv("QSG_INFO", "1");
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    if (!softwareQuickBackendRequested())
        QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
#ifdef Q_OS_ANDROID
    qputenv("ANDROID_OPENSSL_SUFFIX", "_3");
    // The basic loop uses a 16 ms animation timer. Keep it for 60 Hz devices
    // and use display vsync for flicks on high refresh rate phones.
    const auto refreshRate =
        QJniObject::getStaticField<jfloat>("org/driscord/client/CallActivity", "preferredRefreshRate");
    if (!qEnvironmentVariableIsSet("QSG_RENDER_LOOP"))
        qputenv("QSG_RENDER_LOOP", refreshRate > 0 ? "threaded" : "basic");
    // Let SurfaceFlinger present the high-refresh Quick scene directly, without
    // a second TextureView composition in the Android UI thread.
    if (refreshRate > 0 && !qEnvironmentVariableIsSet("QT_ANDROID_SURFACE_CONTAINER_TYPE"))
        qputenv("QT_ANDROID_SURFACE_CONTAINER_TYPE", "0"); // Qt Android SurfaceView
#else
    if (!qEnvironmentVariableIsSet("QSG_USE_SIMPLE_ANIMATION_DRIVER"))
        qputenv("QSG_USE_SIMPLE_ANIMATION_DRIVER", "1");
#endif

    int rc = 0;
    {
        DriscordApplication app(argc, argv);
        UiResponsivenessMonitor uiMonitor;
        struct UiMonitorDetach {
            DriscordApplication& app;
            UiResponsivenessMonitor& monitor;
            ~UiMonitorDetach() {
                app.setUiMonitor(nullptr);
                monitor.unwatchWindows();
            }
        } uiMonitorDetach{app, uiMonitor};
        QGuiApplication::styleHints()->setWheelScrollLines(9);
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
#endif
        InviteUrlEvents urlEvents(app);
        QQuickStyle::setStyle("Basic");
        app.setApplicationName(driscord::kApplicationName);
        app.setApplicationVersion(QString::fromLatin1(driscord::kVersion));
        app.setOrganizationName(driscord::kOrganizationName);
        QCommandLineParser arguments;
        const QCommandLineOption profileOption(QStringLiteral("profile"),
                                               QStringLiteral("Use a separate local profile"),
                                               QStringLiteral("name"));
        arguments.addOption(profileOption);
        const QCommandLineOption apiUrlOption(QStringLiteral("api-url"),
                                              QStringLiteral("Use another API server"),
                                              QStringLiteral("url"));
        arguments.addOption(apiUrlOption);
        const QCommandLineOption runtimeDirectoryOption(QStringLiteral("activity-runtime-dir"),
                                                        QStringLiteral("Use installed activity runtime bundles"),
                                                        QStringLiteral("directory"));
        arguments.addOption(runtimeDirectoryOption);
        const QCommandLineOption unsignedRuntimeOption(
            QStringLiteral("allow-unsigned-activity-runtimes"),
            QStringLiteral("Allow unsigned development bundles with a loopback API"));
        arguments.addOption(unsignedRuntimeOption);
        const QCommandLineOption inviteOption(QStringLiteral("invite"),
                                              QStringLiteral("Open an invite for the configured API server"),
                                              QStringLiteral("invite"));
        arguments.addOption(inviteOption);
        arguments.addOption({QStringLiteral("disable-activities"), QStringLiteral("Skip the embedded browser")});
        arguments.addOption({QStringLiteral("smoke-test"), QStringLiteral("Load the UI and CEF renderer, then exit")});
        const QCommandLineOption testControlPortOption(
            QStringLiteral("test-control-port"),
            QStringLiteral("Start loopback-only test control HTTP server on 127.0.0.1:port"),
            QStringLiteral("port"));
        arguments.addOption(testControlPortOption);
        arguments.addOption({QStringLiteral("bench"), QStringLiteral("Measure screen sharing and viewing")});
        arguments.addOption({QStringLiteral("spaces-demo"), QStringLiteral("Open the local Spaces foundation")});
        if (!arguments.parse(app.arguments())) {
            std::cerr << arguments.errorText().toStdString() << '\n';
            return 2;
        }
        const auto commandArguments = app.arguments();
        for (qsizetype index = 1; index < commandArguments.size(); ++index) {
            const auto& argument = commandArguments[index];
            const bool separate = argument == QLatin1StringView("--invite");
            if ((separate || argument.startsWith(QLatin1StringView("--invite="))) &&
                commandArguments.size() != index + (separate ? 2 : 1)) {
                std::cerr << "The --invite option and its value must be the last arguments\n";
                return 2;
            }
        }
        if (!arguments.positionalArguments().isEmpty()) {
            std::cerr << "Unexpected positional arguments\n";
            return 2;
        }
        const QString profileName = arguments.value(profileOption);
        if ((arguments.isSet(profileOption) && profileName.isEmpty()) || !selectLocalProfile(profileName)) {
            std::cerr << "Invalid profile name: use 1-64 lowercase letters, digits, _ or -, "
                         "starting with a letter or digit\n";
            return 2;
        }
        if (arguments.isSet(QStringLiteral("bench")))
            return runBenchmark(app);
        if (arguments.isSet(QStringLiteral("spaces-demo"))) {
            if (qEnvironmentVariable("DRISCORD_ENABLE_SPACES") != QStringLiteral("1")) {
                std::cerr << "Spaces are disabled. Set DRISCORD_ENABLE_SPACES=1 to enable them.\n";
                return 2;
            }
            return runSpacesDemo(app);
        }
        QString apiBaseUrl = QString::fromUtf8(driscord::kApiBaseUrl);
        if (arguments.isSet(apiUrlOption)) {
            const auto parsed = Application::parseApiBaseUrl(arguments.value(apiUrlOption));
            if (!parsed) {
                std::cerr << "Invalid API URL: use http(s)://host[:port] or a bare host\n";
                return 2;
            }
            apiBaseUrl = *parsed;
        }
        QString inviteCode;
        const auto runtimeDirectory = arguments.value(runtimeDirectoryOption);
        if (arguments.isSet(runtimeDirectoryOption) && runtimeDirectory.isEmpty()) {
            std::cerr << "The activity runtime directory must not be empty\n";
            return 2;
        }
        const auto apiHost = QUrl(apiBaseUrl).host();
        const bool loopbackApi = apiHost == QLatin1StringView("localhost") ||
                                 apiHost == QLatin1StringView("127.0.0.1") || apiHost == QLatin1StringView("::1");
        if (arguments.isSet(unsignedRuntimeOption) && (!arguments.isSet(runtimeDirectoryOption) || !loopbackApi)) {
            std::cerr << "Unsigned activity runtimes require an explicit runtime directory and a loopback API\n";
            return 2;
        }
        if (arguments.isSet(inviteOption)) {
            const auto parsed = InviteActivation::parseInvite(arguments.value(inviteOption), apiBaseUrl);
            if (!parsed) {
                std::cerr << "Invalid invite: use an eight-character code or a link for the configured API server\n";
                return 2;
            }
            inviteCode = *parsed;
        }
        const auto appName = QString::fromLatin1(driscord::kApplicationName);
        app.setApplicationDisplayName(profileName.isEmpty() ? appName
                                                            : QStringLiteral("%1 [%2]").arg(appName, profileName));
        app.setWindowIcon(QIcon(QStringLiteral(":/driscord.svg")));
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        app.setDesktopFileName(QStringLiteral("driscord"));
#endif
        const bool smokeTest = arguments.isSet(QStringLiteral("smoke-test"));
        std::optional<quint16> testControlPort;
        if (arguments.isSet(testControlPortOption)) {
            testControlPort = TestControlServer::parsePort(arguments.value(testControlPortOption));
            if (!testControlPort) {
                std::cerr << "Invalid --test-control-port: expected an integer in 1..65535\n";
                return 2;
            }
        } else if (const QString envPort = qEnvironmentVariable("DRISCORD_TEST_CONTROL_PORT"); !envPort.isEmpty()) {
            testControlPort = TestControlServer::parsePort(envPort);
            if (!testControlPort) {
                std::cerr << "Invalid DRISCORD_TEST_CONTROL_PORT: expected an integer in 1..65535\n";
                return 2;
            }
        }
        const QString testControlToken = qEnvironmentVariable("DRISCORD_TEST_CONTROL_TOKEN");
        const auto stallLogThresholdMs = UiResponsivenessMonitor::parseStallThresholdEnv();
        if (testControlPort.has_value() || stallLogThresholdMs.has_value()) {
            uiMonitor.setEnabled(true);
            if (stallLogThresholdMs.has_value())
                uiMonitor.setStallLogThresholdMs(*stallLogThresholdMs);
            app.setUiMonitor(&uiMonitor);
        }
        QNetworkProxyFactory::setUseSystemConfiguration(true);

#ifdef Q_OS_WIN
        if (!qEnvironmentVariableIntValue("DRISCORD_TEST_NO_INVITE_REGISTRATION") &&
            isInviteProtocolRegistrationLaunch(commandArguments)) {
            const auto protocolKey =
                QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\") + QString::fromLatin1(driscord::kInviteScheme);
            const auto effectiveKey =
                QStringLiteral("HKEY_CLASSES_ROOT\\") + QString::fromLatin1(driscord::kInviteScheme);
            QSettings userRegistration(protocolKey, QSettings::NativeFormat);
            QSettings effectiveRegistration(effectiveKey, QSettings::NativeFormat);
            userRegistration.setFallbacksEnabled(false);
            effectiveRegistration.setFallbacksEnabled(false);
            InviteProtocol protocol(userRegistration, effectiveRegistration);
            if (const auto registered =
                    protocol.registerClient(QCoreApplication::applicationFilePath(), apiBaseUrl, profileName);
                !registered) {
                qWarning().noquote() << "[invite]" << registered.error();
            } else {
                SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
            }
        }
#elif defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        if (isInviteProtocolRegistrationLaunch(commandArguments)) {
            if (const auto registered = registerLinuxInviteProtocol(apiBaseUrl, profileName); !registered)
                qWarning().noquote() << "[invite]" << registered.error();
        }
#elif defined(Q_OS_MACOS)
    if (isInviteProtocolRegistrationLaunch(commandArguments)) {
        if (const auto registered = registerMacInviteProtocol(); !registered)
            qWarning().noquote() << "[invite]" << registered.error();
    }
#endif

        QString activationIdentity = QCoreApplication::applicationDirPath();
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        const QFileInfo appImage(qEnvironmentVariable("APPIMAGE"));
        if (appImage.isAbsolute() && appImage.isFile())
            activationIdentity = appImage.absoluteFilePath();
#endif
        InviteActivation activation(activationIdentity, profileName, apiBaseUrl);
        std::optional<CrashSentinel> crashSentinel;
        std::unique_ptr<driscord::media::WebRtcLogSink> webrtcLogs;
        std::unique_ptr<Application> application;
        std::unique_ptr<QQmlApplicationEngine> engine;
        std::unique_ptr<TestControlServer> testControl;
        const auto layout =
            driscord::update::detect_install_layout(toFilesystemPath(QCoreApplication::applicationFilePath()),
                                                    toFilesystemPath(qEnvironmentVariable("APPIMAGE")));
#if defined(DRISCORD_CEF_ACTIVITIES)
        bool restartWithoutActivities = false;
#endif
        bool onTrial = false;
        const auto launch = [&] {
            installLogging();
            // Only the activation owner may replace this profile and API's marker.
            const auto directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            if (!smokeTest && !directory.isEmpty()) {
                const auto name = QFileInfo(activation.lockFilePath()).completeBaseName() + QStringLiteral(".run");
                crashSentinel.emplace(QDir(directory).filePath(name));
            }
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
            // Before anything a broken update could crash in.
            switch (driscord::update::begin_launch(layout)) {
                case driscord::update::Launch::Settled:
                    break;
                case driscord::update::Launch::OnTrial: {
                    // Logging off or shutting down may kill the process
                    // before it exits cleanly; it had not failed by then.
                    onTrial = true;
                    const auto passed = [layout] { driscord::update::end_trial(layout); };
                    QTimer::singleShot(driscord::update::kUpdateTrial, &app, passed);
                    QObject::connect(&app, &QGuiApplication::commitDataRequest, &app, passed);
                    break;
                }
                case driscord::update::Launch::RolledBack:
                    if (!UpdateManager::returnToPrevious(layout,
                                                         driscord::kTaggedVersion ? driscord::kVersion
                                                                                  : driscord::kVersionCore))
                        LOG_WARNING() << "update: start the restored version by hand";
                    app.quit();
                    return;
            }
#elif defined(Q_OS_ANDROID)
            QJniEnvironment environment;
            const QJniObject activityContext = QNativeInterface::QAndroidApplication::context();
            const auto context =
                activityContext.callObjectMethod("getApplicationContext", "()Landroid/content/Context;");
            if (const auto initialized = driscord::media::initialize_android_audio(QJniEnvironment::javaVM(),
                                                                                   environment.jniEnv(),
                                                                                   context.object());
                !initialized) {
                LOG_ERROR() << "[audio] Android initialization failed: " << initialized.error();
                QTimer::singleShot(0, &app, [] { QCoreApplication::exit(1); });
                return;
            }
#endif
#ifdef Q_OS_MACOS
            dropStalePrivacyGrants();
#endif
            const auto benchPrepareStart = std::chrono::steady_clock::now();
            const bool softwareRendering = prepareGraphics();
            const auto benchPrepareEnd = std::chrono::steady_clock::now();
            LOG_INFO() << "API " << apiBaseUrl.toStdString();
            webrtcLogs = std::make_unique<driscord::media::WebRtcLogSink>();
            auto config = AppConfig::load(profileName);
            config.prepareUpdatesBeforeAuth = !smokeTest;
            config.activityRuntimeDirectory =
                runtimeDirectory.isEmpty() ? QString{} : QDir(runtimeDirectory).absolutePath();
            config.allowUnsignedActivityRuntimes = arguments.isSet(unsignedRuntimeOption);
#if defined(DRISCORD_CEF_ACTIVITIES)
            if (smokeTest || !arguments.isSet(QStringLiteral("disable-activities"))) {
                QString subprocess;
#if defined(Q_OS_WIN)
                subprocess =
                    QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("driscord_cef_helper.exe"));
#elif defined(Q_OS_LINUX)
                subprocess =
                    QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("cef/driscord_cef_helper"));
#elif defined(Q_OS_MACOS)
                const auto helper = QString::fromLatin1(driscord::kApplicationName) + QStringLiteral(" Helper");
                subprocess = QDir::cleanPath(
                    QDir(QCoreApplication::applicationDirPath())
                        .filePath(QStringLiteral("../Frameworks/%1.app/Contents/MacOS/%1").arg(helper)));
#endif
                configureCefActivities(
                    argc,
                    argv,
                    cefSandboxInfo,
                    std::move(subprocess),
                    [smokeTest, &restartWithoutActivities](int code) {
                        restartWithoutActivities = !smokeTest && code != 0;
                        QCoreApplication::exit(smokeTest ? 1 : code);
                    },
                    softwareRendering);
            }
#endif
            const auto benchAppStart = std::chrono::steady_clock::now();
            application = std::make_unique<Application>(config, apiBaseUrl);
            const auto benchAppEnd = std::chrono::steady_clock::now();
            application->setSoftwareRendering(softwareRendering);
            if (onTrial && !smokeTest)
                QTimer::singleShot(driscord::update::kUpdateTrial,
                                   application.get(),
                                   &Application::acknowledgeStartupUpdate);
            QObject::connect(&activation,
                             &InviteActivation::showRequested,
                             application.get(),
                             &Application::showRequested);
            if (!inviteCode.isEmpty())
                application->receiveInvite(inviteCode);
            engine = std::make_unique<QQmlApplicationEngine>();
            application->exposeToQml(*engine);

            QObject::connect(
                engine.get(),
                &QQmlApplicationEngine::objectCreationFailed,
                &app,
                []() { QCoreApplication::exit(-1); },
                Qt::QueuedConnection);
            const auto benchQmlStart = std::chrono::steady_clock::now();
            engine->loadFromModule("driscord", "Main");
            const auto benchQmlEnd = std::chrono::steady_clock::now();
            auto* window = qobject_cast<QQuickWindow*>(engine->rootObjects().value(0));
            if (benchStartup && !smokeTest && window) {
                auto printed = std::make_shared<bool>(false);
                auto emitStartup = [printed,
                                    benchStartupT0,
                                    benchPrepareStart,
                                    benchPrepareEnd,
                                    benchAppStart,
                                    benchAppEnd,
                                    benchQmlStart,
                                    benchQmlEnd,
                                    &app](const char* stage, int exitCode) {
                    if (*printed)
                        return;
                    *printed = true;
                    const auto now = std::chrono::steady_clock::now();
                    auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
                    const auto rss = sampleProcessMemory().residentBytes.value_or(0);
                    std::printf("STARTUP_BENCH|stage=%s|prepare_graphics_ms=%.2f|app_ctor_ms=%.2f|qml_load_ms=%.2f|"
                                "first_frame_ms=%.2f|total_ms=%.2f|rss_kb=%lld\n",
                                stage,
                                ms(benchPrepareStart, benchPrepareEnd),
                                ms(benchAppStart, benchAppEnd),
                                ms(benchQmlStart, benchQmlEnd),
                                ms(benchQmlEnd, now),
                                ms(benchStartupT0, now),
                                static_cast<long long>(rss / 1024));
                    std::fflush(stdout);
                    app.exit(exitCode);
                };
                QObject::connect(
                    window,
                    &QQuickWindow::frameSwapped,
                    &app,
                    [emitStartup] { emitStartup("frame_swapped", 0); },
                    Qt::QueuedConnection);
                QTimer::singleShot(15000, &app, [emitStartup] { emitStartup("timeout", 1); });
            }
            if (window) {
#ifdef Q_OS_WIN
                NativeResizePump::installMainWindowHandler(*window);
#endif
                // Discard hidden scene nodes while keeping the graphics device shared with video.
                window->setPersistentSceneGraph(false);
                if (uiMonitor.enabled())
                    uiMonitor.watchWindow(window);
                application->watchRenderAdapter(*window);
                if (!smokeTest)
                    application->watchMainWindow(*window);
            }

            if (testControlPort) {
                testControl = std::make_unique<TestControlServer>(application.get(), window);
                testControl->setUiMonitor(&uiMonitor);
                if (const auto bound = testControl->start(*testControlPort, testControlToken); !bound) {
                    LOG_ERROR() << "[test-control] failed to start: " << bound.error().toStdString();
                    std::cerr << "Failed to start test control server: " << bound.error().toStdString() << '\n';
                    app.exit(2);
                    return;
                }
            }

            if (smokeTest && window) {
                auto* timeout = new QTimer(&app);
                timeout->setSingleShot(true);
                QObject::connect(&app, &QCoreApplication::aboutToQuit, timeout, &QTimer::stop);
                QObject::connect(timeout, &QTimer::timeout, &app, [&app] {
                    qCritical() << "[smoke] Qt Quick/CEF rendering timed out";
                    app.exit(1);
                });
                // Cold browser startup and GPU fallback can outlast 15 seconds.
                // Leave time for the three timed raw-video checks and final visual checks.
                timeout->start(45000);
                QObject::connect(
                    window,
                    &QQuickWindow::frameSwapped,
                    &app,
                    [&app] {
                        qInfo() << "[smoke] Qt Quick frame rendered";
#if defined(DRISCORD_CEF_ACTIVITIES)
                        if (cefActivitiesReady() || cefLibraryLoaded()) {
                            qCritical() << "[smoke] CEF started before the first activity";
                            app.exit(1);
                            return;
                        }
                        startCefActivitySmokeTest([&app](bool ready) {
                            if (ready)
                                qInfo() << "[cef-activities] renderer JavaScript verified";
                            QTimer::singleShot(0, &app, [&app, ready] {
#if defined(Q_OS_MACOS)
                                if (ready) {
                                    // Exercise the same Cocoa entry point as the application Quit action.
                                    terminateCefActivitiesMacApplication();
                                    return;
                                }
#endif
                                app.exit(ready ? 0 : 1);
                            });
                        });
#else
                        app.quit();
#endif
                    },
                    Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
            }
            if (!smokeTest)
                application->startBackgroundTasks();
        };
        QObject::connect(&activation, &InviteActivation::inviteReceived, &app, [&](const QString& code) {
            if (application)
                application->receiveInvite(code);
            else
                inviteCode = code;
        });
        QObject::connect(&urlEvents, &InviteUrlEvents::inviteReceived, &app, [&](const QString& url) {
            const auto code = InviteActivation::parseInvite(url, apiBaseUrl);
            if (!code)
                return;
            if (application)
                application->receiveInvite(*code);
            else
                inviteCode = *code;
        });
        QObject::connect(&activation, &InviteActivation::finished, &app, [&](InviteActivation::Result result) {
            switch (result) {
                case InviteActivation::Result::Launch:
                    launch();
                    return;
                case InviteActivation::Result::Delivered:
                    app.quit();
                    return;
                case InviteActivation::Result::Unavailable:
                    std::cerr << "Cannot activate Driscord: the client for this profile and API is unavailable\n";
                    app.exit(3);
                    return;
            }
        });
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
        launch();
#else
        if (smokeTest)
            launch();
        else
            activation.start(inviteCode);
#endif
        rc = app.exec();
        // A client restarted after an update is already starting, and ending
        // the call and media below can outlast its wait for the endpoint.
        app.setUiMonitor(nullptr);
        uiMonitor.unwatchWindows();
        crashSentinel.reset();
        activation.release();
        testControl.reset();
        engine.reset();
        if (application) {
            application->shutdown();
            application.reset();
        }
#if defined(DRISCORD_CEF_ACTIVITIES)
        if (restartWithoutActivities) {
            auto retry = commandArguments.mid(1);
            retry.prepend(QStringLiteral("--disable-activities"));
            const auto program = layout.appimage_path.empty() ? QCoreApplication::applicationFilePath()
                                                              : fromFilesystemPath(layout.appimage_path);
            if (QProcess::startDetached(program, retry))
                return 0;
            LOG_ERROR() << "[cef-activities] cannot restart without the embedded browser";
        }
        shutdownCefActivities();
#endif
        if (onTrial && rc == 0)
            driscord::update::end_trial(layout);
    }

    return rc;
}

#if defined(DRISCORD_CEF_ACTIVITIES) && defined(Q_OS_WIN)
namespace {
    int runCefBootstrap(void* sandboxInfo) {
        int argc = 0;
        auto** nativeArguments = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (!nativeArguments)
            return 2;
        std::vector<QByteArray> storage;
        storage.reserve(static_cast<std::size_t>(argc));
        for (int index = 0; index < argc; ++index)
            storage.push_back(QString::fromWCharArray(nativeArguments[index]).toUtf8());
        LocalFree(nativeArguments);
        std::vector<char*> arguments;
        arguments.reserve(storage.size() + 1);
        for (auto& argument : storage) arguments.push_back(argument.data());
        arguments.push_back(nullptr);
        return runDriscord(argc, arguments.data(), sandboxInfo);
    }
} // namespace

CEF_BOOTSTRAP_EXPORT int RunWinMain(HINSTANCE, LPWSTR, int, void* sandboxInfo, cef_version_info_t*) {
    return runCefBootstrap(sandboxInfo);
}

CEF_BOOTSTRAP_EXPORT int RunConsoleMain(int, char*[], void* sandboxInfo, cef_version_info_t*) {
    return runCefBootstrap(sandboxInfo);
}
#endif
