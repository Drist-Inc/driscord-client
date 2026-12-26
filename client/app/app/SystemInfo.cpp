#include "app/SystemInfo.h"

#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QScreen>
#include <QSysInfo>
#include <QThread>

#if defined(Q_OS_WIN)
#include <QSettings>
#include <windows.h>
#elif defined(Q_OS_DARWIN)
#include <sys/sysctl.h>
#elif defined(Q_OS_LINUX)
#include <sys/sysinfo.h>
#endif

#include <array>

QString processorName() {
#if defined(Q_OS_WIN)
    return QSettings(QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"),
                     QSettings::NativeFormat)
        .value(QStringLiteral("ProcessorNameString"))
        .toString()
        .trimmed();
#elif defined(Q_OS_DARWIN)
    std::array<char, 256> name{};
    size_t size = name.size();
    return sysctlbyname("machdep.cpu.brand_string", name.data(), &size, nullptr, 0) == 0
               ? QString::fromUtf8(name.data(), static_cast<qsizetype>(size)).remove(QChar::Null).trimmed()
               : QString();
#else
    QFile info(QStringLiteral("/proc/cpuinfo"));
    if (!info.open(QIODevice::ReadOnly))
        return {};
    for (const auto& line : QString::fromUtf8(info.readAll()).split(QLatin1Char('\n'))) {
        const auto key = line.section(QLatin1Char(':'), 0, 0).trimmed();
        if (key == QLatin1StringView("model name") || key == QLatin1StringView("Hardware"))
            return line.section(QLatin1Char(':'), 1).trimmed();
    }
    return {};
#endif
}

QJsonObject systemInfo() {
    QJsonObject info{
        {QStringLiteral("os"), QSysInfo::prettyProductName()},
        {QStringLiteral("os_version"), QSysInfo::productVersion()},
        {QStringLiteral("kernel"), QSysInfo::kernelType()},
        {QStringLiteral("kernel_version"), QSysInfo::kernelVersion()},
        {QStringLiteral("cpu_arch"), QSysInfo::currentCpuArchitecture()},
        {QStringLiteral("build_abi"), QSysInfo::buildAbi()},
        {QStringLiteral("cpu_model"), processorName()},
        {QStringLiteral("cpu_threads"), QThread::idealThreadCount()},
        {QStringLiteral("qt_runtime"), QString::fromLatin1(qVersion())},
        {QStringLiteral("qt_build"), QStringLiteral(QT_VERSION_STR)},
        {QStringLiteral("platform"), QGuiApplication::platformName()},
    };

    quint64 memoryBytes = 0;
#if defined(Q_OS_WIN)
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory))
        memoryBytes = memory.ullTotalPhys;

    QJsonArray drivers;
    QSettings display(QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
                                     "{4d36e968-e325-11ce-bfc1-08002be10318}"),
                      QSettings::NativeFormat);
    for (const auto& group : display.childGroups()) {
        display.beginGroup(group);
        const auto version = display.value(QStringLiteral("DriverVersion")).toString();
        if (!version.isEmpty()) {
            drivers.append(QJsonObject{
                {QStringLiteral("device"), display.value(QStringLiteral("DriverDesc")).toString()},
                {QStringLiteral("provider"), display.value(QStringLiteral("ProviderName")).toString()},
                {QStringLiteral("version"), version},
                {QStringLiteral("date"), display.value(QStringLiteral("DriverDate")).toString()},
            });
        }
        display.endGroup();
    }
    info.insert(QStringLiteral("display_drivers"), drivers);
#elif defined(Q_OS_DARWIN)
    size_t size = sizeof(memoryBytes);
    if (sysctlbyname("hw.memsize", &memoryBytes, &size, nullptr, 0) != 0)
        memoryBytes = 0;
#elif defined(Q_OS_LINUX)
    struct sysinfo memory{};
    if (sysinfo(&memory) == 0)
        memoryBytes = quint64(memory.totalram) * memory.mem_unit;
#endif
    info.insert(QStringLiteral("ram_bytes"), memoryBytes ? QJsonValue(qint64(memoryBytes)) : QJsonValue());

    QJsonObject environment;
    for (const auto* name : {"XDG_SESSION_TYPE",
                             "XDG_CURRENT_DESKTOP",
                             "QSG_RHI_BACKEND",
                             "QT_QUICK_BACKEND",
                             "QSG_RENDER_LOOP",
                             "QSG_USE_SIMPLE_ANIMATION_DRIVER",
                             "QT_MEDIA_BACKEND"}) {
        const auto value = qEnvironmentVariable(name);
        if (!value.isEmpty())
            environment.insert(QString::fromLatin1(name), value);
    }
    info.insert(QStringLiteral("environment"), environment);

    QJsonArray screens;
    for (const auto* screen : QGuiApplication::screens()) {
        screens.append(QJsonObject{
            {QStringLiteral("width"), screen->size().width()},
            {QStringLiteral("height"), screen->size().height()},
            {QStringLiteral("scale"), screen->devicePixelRatio()},
            {QStringLiteral("refresh_hz"), screen->refreshRate()},
            {QStringLiteral("logical_dpi"), screen->logicalDotsPerInch()},
        });
    }
    info.insert(QStringLiteral("screens"), screens);
    return info;
}

bool isSoftwareRendererName(QStringView name) {
    const auto trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return false;
    if (trimmed.compare(QLatin1StringView("software"), Qt::CaseInsensitive) == 0 ||
        trimmed.compare(QLatin1StringView("softwarecontext"), Qt::CaseInsensitive) == 0)
        return true;
    constexpr std::array markers{
        QLatin1StringView("llvmpipe"),
        QLatin1StringView("softpipe"),
        QLatin1StringView("swrast"),
        QLatin1StringView("swiftshader"),
        QLatin1StringView("microsoft basic render driver"),
        QLatin1StringView("microsoft basic display adapter"),
        QLatin1StringView("gdi generic"),
    };
    for (const auto marker : markers) {
        if (trimmed.contains(marker, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

bool softwareQuickBackendRequested() {
    const auto backend = qEnvironmentVariable("QT_QUICK_BACKEND");
    const auto device = qEnvironmentVariable("QMLSCENE_DEVICE");
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    // Skip creation of the shared GL context when Mesa software rendering is forced.
    if (backend.isEmpty() && device.isEmpty() && qEnvironmentVariableIsEmpty("QSG_RHI_BACKEND") &&
        qgetenv("LIBGL_ALWAYS_SOFTWARE") == "1")
        return true;
#endif
    return backend.compare(QLatin1StringView("software"), Qt::CaseInsensitive) == 0 ||
           device.compare(QLatin1StringView("softwarecontext"), Qt::CaseInsensitive) == 0;
}

bool hasOnlySoftwareDisplayAdapters() {
#if defined(Q_OS_WIN)
    bool foundActive = false;
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD index = 0; EnumDisplayDevicesW(nullptr, index, &device, 0); ++index) {
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) == 0)
            continue;
        const auto name = QString::fromWCharArray(device.DeviceString).trimmed();
        if (name.isEmpty())
            continue;
        foundActive = true;
        if (!isSoftwareRendererName(name))
            return false;
    }
    if (foundActive)
        return true;

    bool foundRegistry = false;
    QSettings display(QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
                                     "{4d36e968-e325-11ce-bfc1-08002be10318}"),
                      QSettings::NativeFormat);
    for (const auto& group : display.childGroups()) {
        display.beginGroup(group);
        const auto driver = display.value(QStringLiteral("DriverDesc")).toString().trimmed();
        const auto version = display.value(QStringLiteral("DriverVersion")).toString();
        display.endGroup();
        if (version.isEmpty() || driver.isEmpty())
            continue;
        foundRegistry = true;
        if (!isSoftwareRendererName(driver))
            return false;
    }
    return foundRegistry;
#else
    return false;
#endif
}
