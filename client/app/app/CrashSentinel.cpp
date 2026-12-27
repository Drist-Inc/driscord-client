#include "app/CrashSentinel.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

#include <atomic>
#include <utility>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#include <io.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

namespace {
    std::optional<PendingCrashReport> pendingReport;

    std::optional<PendingCrashReport> readReport(QFile& file) {
        const QFileInfo info(file);
        if (!info.isFile() || info.isSymLink() || !file.open(QIODevice::ReadOnly))
            return {};
        const auto data = file.read(513);
        file.close();
        if (data.size() > 512)
            return {};

        // Only a build version, a known signal or a numeric exception may reach telemetry.
        const QRegularExpression format(QStringLiteral(
            R"(\Aversion=([0-9]+\.[0-9]+\.[0-9]+[a-zA-Z0-9.+-]*)?\nstart_utc_ms=([0-9]+)\npid=[1-9][0-9]*\n)"
            R"((?:signal=(SIGSEGV|SIGABRT|SIGFPE|SIGBUS)\n|exception=([0-9a-f]{8})\n)?\z)"));
        const auto match = format.match(QString::fromLatin1(data));
        if (!match.hasMatch())
            return {};
        const auto start = match.captured(2).toLongLong();
        const auto now = QDateTime::currentMSecsSinceEpoch();
        if (start <= 0 || start > now || match.capturedLength(1) > 64)
            return {};

        PendingCrashReport report{match.captured(1), start, 0, "unclean_exit", "unclean_exit"};
        if (match.hasCaptured(3) || match.hasCaptured(4)) {
            report.operationId = match.hasCaptured(3) ? "signal_" + match.captured(3).toLower().toStdString()
                                                      : "exception_" + match.captured(4).toStdString();
            report.outcome = "crash";
            // The fatal write timestamps the crash. A missing write gives no reliable exit time.
            const auto crash = info.lastModified().toMSecsSinceEpoch();
            if (crash >= start && crash <= now)
                report.uptimeMs = crash - start;
        }
        return report;
    }

#ifdef Q_OS_WIN
    std::atomic<HANDLE> crashHandle{INVALID_HANDLE_VALUE};
    static_assert(std::atomic<HANDLE>::is_always_lock_free);
    PVOID vectoredHandle = nullptr;

    bool isFatalException(DWORD code) noexcept {
        switch (code) {
            case EXCEPTION_ACCESS_VIOLATION:
            case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
            case EXCEPTION_DATATYPE_MISALIGNMENT:
            case EXCEPTION_FLT_DIVIDE_BY_ZERO:
            case EXCEPTION_ILLEGAL_INSTRUCTION:
            case EXCEPTION_IN_PAGE_ERROR:
            case EXCEPTION_INT_DIVIDE_BY_ZERO:
            case EXCEPTION_PRIV_INSTRUCTION:
            case EXCEPTION_STACK_OVERFLOW:
            case STATUS_FATAL_APP_EXIT:
                return true;
            default:
                return false;
        }
    }

    LONG WINAPI recordException(EXCEPTION_POINTERS* exception) {
        if (!exception || !exception->ExceptionRecord)
            return EXCEPTION_CONTINUE_SEARCH;
        const DWORD code = exception->ExceptionRecord->ExceptionCode;
        if (!isFatalException(code))
            return EXCEPTION_CONTINUE_SEARCH;
        const HANDLE handle = crashHandle.exchange(INVALID_HANDLE_VALUE, std::memory_order_acq_rel);
        if (handle == INVALID_HANDLE_VALUE)
            return EXCEPTION_CONTINUE_SEARCH;
        char line[] = "exception=00000000\n";
        for (int i = 0; i < 8; ++i) line[10 + i] = "0123456789abcdef"[(code >> (28 - i * 4)) & 15];
        DWORD written = 0;
        WriteFile(handle, line, sizeof(line) - 1, &written, nullptr);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void installHandlers(int fd) {
        crashHandle.store(reinterpret_cast<HANDLE>(_get_osfhandle(fd)), std::memory_order_release);
        // Use a vectored handler so Logging.cpp's SetUnhandledExceptionFilter (.dmp) remains active.
        vectoredHandle = AddVectoredExceptionHandler(1, recordException);
    }

    void restoreHandlers() {
        if (vectoredHandle) {
            RemoveVectoredExceptionHandler(vectoredHandle);
            vectoredHandle = nullptr;
        }
        crashHandle.store(INVALID_HANDLE_VALUE, std::memory_order_release);
    }
#else
    std::atomic<int> crashFd{-1};
    static_assert(std::atomic<int>::is_always_lock_free);

    struct SignalHandler {
        int number;
        struct sigaction previous{};
        bool installed = false;
    };
    SignalHandler fatalSignals[] = {{SIGSEGV}, {SIGABRT}, {SIGFPE}, {SIGBUS}};

    void recordSignal(int number) {
        const int fd = crashFd.load(std::memory_order_relaxed);
        const auto writeLine = [fd](const auto& line) {
            const auto written = ::write(fd, line, sizeof(line) - 1);
            (void) written;
        };
        switch (number) {
            case SIGSEGV:
                writeLine("signal=SIGSEGV\n");
                break;
            case SIGABRT:
                writeLine("signal=SIGABRT\n");
                break;
            case SIGFPE:
                writeLine("signal=SIGFPE\n");
                break;
            case SIGBUS:
                writeLine("signal=SIGBUS\n");
                break;
        }
        // SA_RESETHAND has restored the default action before entering this handler.
        ::raise(number);
        ::_exit(128 + number);
    }

    void installHandlers(int fd) {
        crashFd.store(fd);
        struct sigaction action{};
        action.sa_handler = recordSignal;
        action.sa_flags = SA_RESETHAND | SA_NODEFER;
        sigemptyset(&action.sa_mask);
        for (auto& handler : fatalSignals)
            handler.installed = sigaction(handler.number, &action, &handler.previous) == 0;
    }

    void restoreHandlers() {
        for (const auto& handler : fatalSignals) {
            if (handler.installed)
                sigaction(handler.number, &handler.previous, nullptr);
        }
        crashFd.store(-1);
    }
#endif
} // namespace

CrashSentinel::CrashSentinel(const QString& path)
    : m_file(path) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return;
    if (m_file.exists()) {
        auto report = readReport(m_file);
        if (!m_file.remove())
            return;
        pendingReport = std::move(report);
    }

    if (!m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Unbuffered))
        return;
    const auto header = "version=" + QCoreApplication::applicationVersion().toLatin1() +
                        "\nstart_utc_ms=" + QByteArray::number(QDateTime::currentMSecsSinceEpoch()) +
                        "\npid=" + QByteArray::number(QCoreApplication::applicationPid()) + '\n';
    if (m_file.write(header) != header.size() || !m_file.flush()) {
        m_file.remove();
        return;
    }
    installHandlers(m_file.handle());
}

CrashSentinel::~CrashSentinel() {
    pendingReport.reset();
    if (m_file.isOpen()) {
        restoreHandlers();
        m_file.remove();
    }
}

std::optional<PendingCrashReport> CrashSentinel::takePendingReport(bool apiEnabled) {
    if (!apiEnabled)
        pendingReport.reset();
    return std::exchange(pendingReport, std::nullopt);
}
