#include "app/Logging.h"
#include "activities/cef/CefActivityRuntime.h"
#include "app/ProcessMemory.h"
#include "app/SystemInfo.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QtGlobal>

#include "config.hpp"
#include "driscord/version.hpp"
#include "log.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>

#ifdef Q_OS_ANDROID
#include <android/log.h>
#endif

#ifdef Q_OS_WIN
#include <windows.h>

#include <dbghelp.h>
#endif

namespace {
    std::filesystem::path toPath(const QString& path) {
#ifdef Q_OS_WIN
        return std::filesystem::path(QDir::toNativeSeparators(path).toStdWString());
#else
        return std::filesystem::path(path.toStdString());
#endif
    }

    void forwardQtMessage(QtMsgType type, const QMessageLogContext& context, const QString& message) {
#ifdef Q_OS_ANDROID
        // These categories contain fixed export stages and numeric errors only.
        if (context.category && (qstrcmp(context.category, "driscord.log_export") == 0 ||
                                 qstrcmp(context.category, "driscord.document") == 0)) {
            int priority = ANDROID_LOG_INFO;
            switch (type) {
                case QtDebugMsg:
                    priority = ANDROID_LOG_DEBUG;
                    break;
                case QtInfoMsg:
                    break;
                case QtWarningMsg:
                    priority = ANDROID_LOG_WARN;
                    break;
                case QtCriticalMsg:
                case QtFatalMsg:
                    priority = ANDROID_LOG_ERROR;
                    break;
            }
            const QByteArray utf8 = message.toUtf8();
            __android_log_write(priority, "DriscordExport", utf8.constData());
        }
#endif
        QString text = message;
        if (context.category && qstrcmp(context.category, "default") != 0) {
            text.prepend(QStringLiteral("[%1] ").arg(QLatin1String(context.category)));
        }
        if (type != QtDebugMsg && type != QtInfoMsg && context.file) {
            text += QStringLiteral(" (%1:%2)").arg(QString::fromUtf8(context.file)).arg(context.line);
        }
        const std::string utf8 = text.toStdString();
        switch (type) {
            case QtDebugMsg:
            case QtInfoMsg:
                LOG_INFO() << utf8;
                break;
            case QtWarningMsg:
                LOG_WARNING() << utf8;
                break;
            case QtCriticalMsg:
            case QtFatalMsg:
                LOG_ERROR() << utf8;
                break;
        }
    }

    void logTermination() {
        try {
            if (const auto current = std::current_exception()) {
                std::rethrow_exception(current);
            }
            LOG_ERROR() << "std::terminate without an active exception";
        } catch (const std::exception& error) {
            LOG_ERROR() << "uncaught exception: " << error.what();
        } catch (...) {
            LOG_ERROR() << "uncaught exception of unknown type";
        }
        std::abort();
    }

    void logMemory() {
        static ProcessMemorySampler sampler;
        sampler.sampleAsync([](const QString& report) { LOG_INFO() << "Process memory " << report.toStdString(); });
        for (const auto& report : cefActivityMemoryReports()) LOG_INFO() << "CEF memory " << report.toStdString();
    }

    void startMemoryLogging() {
        static QPointer<QTimer> timer;
        if (timer || !QCoreApplication::instance())
            return;
        timer = new QTimer(QCoreApplication::instance());
        QObject::connect(timer, &QTimer::timeout, timer, logMemory);
        timer->start(driscord::client_config::kMemoryLogInterval);
        logMemory();
    }

#ifdef Q_OS_WIN

    std::wstring g_crashDir;

    void writeMinidump(EXCEPTION_POINTERS* exception) {
        using WriteDump = BOOL(WINAPI*)(HANDLE,
                                        DWORD,
                                        HANDLE,
                                        MINIDUMP_TYPE,
                                        PMINIDUMP_EXCEPTION_INFORMATION,
                                        PMINIDUMP_USER_STREAM_INFORMATION,
                                        PMINIDUMP_CALLBACK_INFORMATION);
        HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
        auto write = dbghelp ? reinterpret_cast<WriteDump>(GetProcAddress(dbghelp, "MiniDumpWriteDump")) : nullptr;
        if (!write) {
            return;
        }
        SYSTEMTIME now;
        GetLocalTime(&now);
        wchar_t name[64];
        swprintf(name,
                 64,
                 L"\\driscord-crash-%04u%02u%02u-%02u%02u%02u.dmp",
                 now.wYear,
                 now.wMonth,
                 now.wDay,
                 now.wHour,
                 now.wMinute,
                 now.wSecond);
        const std::wstring path = g_crashDir + name;
        HANDLE file =
            CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return;
        }
        MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), exception, FALSE};
        write(GetCurrentProcess(),
              GetCurrentProcessId(),
              file,
              static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory),
              exception ? &info : nullptr,
              nullptr,
              nullptr);
        CloseHandle(file);
        LOG_ERROR() << "minidump written to " << std::filesystem::path(path).string();
    }

    LONG WINAPI logCrash(EXCEPTION_POINTERS* exception) {
        const auto* record = exception->ExceptionRecord;
        HMODULE module = nullptr;
        wchar_t moduleName[MAX_PATH] = L"?";
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(record->ExceptionAddress),
                           &module);
        if (module) {
            GetModuleFileNameW(module, moduleName, MAX_PATH);
        }
        const auto offset =
            reinterpret_cast<const char*>(record->ExceptionAddress) - reinterpret_cast<const char*>(module);
        char line[160];
        std::snprintf(line,
                      sizeof(line),
                      "crash: exception 0x%08lX at %s+0x%llX",
                      static_cast<unsigned long>(record->ExceptionCode),
                      std::filesystem::path(moduleName).filename().string().c_str(),
                      static_cast<unsigned long long>(offset));
        LOG_ERROR() << line;
        writeMinidump(exception);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void installCrashHandler(const QString& logDir) {
        g_crashDir = QDir::toNativeSeparators(logDir).toStdWString();
        SetUnhandledExceptionFilter(logCrash);
        if (GetConsoleWindow() == nullptr) {
            const std::wstring stderrPath = g_crashDir + L"\\driscord.stderr.log";
            if (_wfreopen(stderrPath.c_str(), L"w", stderr)) {
                std::setvbuf(stderr, nullptr, _IONBF, 0);
            }
        }
    }

#endif
} // namespace

QString installLogging() {
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/logs");
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/driscord.log");
    const QString previous = dir + QStringLiteral("/driscord.previous.log");
    if (QFile::exists(path)) {
        QFile::remove(previous);
        QFile::rename(path, previous);
    }

    const bool opened = driscord::set_log_file(toPath(path));
    qInstallMessageHandler(forwardQtMessage);
    std::set_terminate(logTermination);
#ifdef Q_OS_WIN
    installCrashHandler(dir);
#endif
    LOG_INFO() << "Driscord " << driscord::kVersion << ", log " << QDir::toNativeSeparators(path).toStdString();
    auto context = systemInfo();
    context.insert(QStringLiteral("app_version"), QString::fromLatin1(driscord::kVersion));
    context.insert(QStringLiteral("app_commit"), QString::fromLatin1(driscord::kCommit));
    const auto json = QJsonDocument(context).toJson(QJsonDocument::Compact);
    LOG_INFO() << "System " << json.toStdString();
    QSaveFile startup(dir + QStringLiteral("/startup.json"));
    if (!startup.open(QIODevice::WriteOnly) || startup.write(json) != json.size() || !startup.commit())
        LOG_WARNING() << "Startup diagnostics snapshot could not be saved";
    startMemoryLogging();
    return opened ? path : QString();
}
