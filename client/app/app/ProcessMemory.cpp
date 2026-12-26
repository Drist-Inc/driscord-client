#include "app/ProcessMemory.h"

#include "utils/metrics.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QStringList>
#include <QThreadPool>
#include <QtGlobal>

#include <cerrno>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>

#if defined(Q_OS_WIN)
#include <windows.h>

#include <psapi.h>
#elif defined(Q_OS_DARWIN)
#include <mach/mach.h>
#elif defined(Q_OS_LINUX)
#include <dirent.h>
#include <sys/resource.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#endif

namespace {
#if defined(Q_OS_LINUX) && defined(__GLIBC__)
    const char* heapProfile = "system";
#endif

    QString memoryReport() {
        QStringList fields{QStringLiteral("pid=%1 scope=main_process includes_children=false")
                               .arg(QCoreApplication::applicationPid())};
#if defined(Q_OS_WIN)
        PROCESS_MEMORY_COUNTERS_EX memory{};
        memory.cb = sizeof(memory);
        DWORD handles = 0;
        MEMORYSTATUSEX system{};
        system.dwLength = sizeof(system);
        if (!K32GetProcessMemoryInfo(GetCurrentProcess(),
                                     reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                     sizeof(memory)) ||
            !GetProcessHandleCount(GetCurrentProcess(), &handles) || !GlobalMemoryStatusEx(&system))
            return fields.join(' ') + QStringLiteral(" source=psapi error=%1").arg(GetLastError());
        fields << QStringLiteral("source=psapi resident_bytes=%1 peak_resident_bytes=%2 private_bytes=%3 handles=%4 "
                                 "system_available_bytes=%5 system_load_pct=%6")
                      .arg(memory.WorkingSetSize)
                      .arg(memory.PeakWorkingSetSize)
                      .arg(memory.PrivateUsage)
                      .arg(handles)
                      .arg(system.ullAvailPhys)
                      .arg(system.dwMemoryLoad);
#elif defined(Q_OS_DARWIN)
        task_vm_info_data_t memory{};
        mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
        const auto status = task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&memory), &count);
        if (status != KERN_SUCCESS || count < TASK_VM_INFO_REV1_COUNT)
            return fields.join(' ') + QStringLiteral(" source=mach error=%1 count=%2").arg(status).arg(count);
        fields << QStringLiteral(
                      "source=mach resident_bytes=%1 peak_resident_bytes=%2 footprint_bytes=%3 virtual_bytes=%4")
                      .arg(memory.resident_size)
                      .arg(memory.resident_size_peak)
                      .arg(memory.phys_footprint)
                      .arg(memory.virtual_size);
#elif defined(Q_OS_LINUX) || defined(Q_OS_ANDROID)
        QFile status(QStringLiteral("/proc/self/status"));
        if (!status.open(QIODevice::ReadOnly))
            return fields.join(' ') + QStringLiteral(" source=proc_status error=%1").arg(status.error());
        fields << QStringLiteral("source=proc_status");
        bool resident = false;
        for (const auto& line : status.readAll().split('\n')) {
            const auto values = line.simplified().split(' ');
            if (values.size() < 2)
                continue;
            const char* name = nullptr;
            if (values[0] == "VmRSS:")
                name = "resident_bytes";
            else if (values[0] == "VmHWM:")
                name = "peak_resident_bytes";
            else if (values[0] == "RssAnon:")
                name = "anonymous_resident_bytes";
            else if (values[0] == "RssFile:")
                name = "file_resident_bytes";
            else if (values[0] == "RssShmem:")
                name = "shared_memory_resident_bytes";
            else if (values[0] == "VmSwap:")
                name = "swap_bytes";
            else if (values[0] == "VmSize:")
                name = "virtual_bytes";
            else if (values[0] == "Threads:")
                name = "threads";
            if (!name)
                continue;
            bool valid = false;
            const auto value = values[1].toULongLong(&valid);
            const bool threads = values[0] == "Threads:";
            if (!valid || (!threads && (values.size() != 3 || values[2] != "kB" ||
                                        value > std::numeric_limits<qulonglong>::max() / 1024)))
                continue;
            fields << QStringLiteral("%1=%2").arg(QLatin1String(name)).arg(threads ? value : value * 1024);
            resident = resident || values[0] == "VmRSS:";
        }
        if (!resident)
            fields << QStringLiteral("error=missing_rss");
#else
        fields << QStringLiteral("error=unsupported_platform");
#endif
        return fields.join(' ');
    }
} // namespace

void configureProcessMemory() {
#if defined(Q_OS_LINUX) && defined(__GLIBC__)
    if (qgetenv("DRISCORD_GLIBC_TUNING") == "0" || qEnvironmentVariableIsSet("MALLOC_ARENA_MAX") ||
        qEnvironmentVariableIsSet("MALLOC_MMAP_THRESHOLD_") || qEnvironmentVariableIsSet("MALLOC_TRIM_THRESHOLD_") ||
        qgetenv("GLIBC_TUNABLES").contains("glibc.malloc."))
        return;

    // Apply before Qt and WebRTC create threads and their allocator arenas.
    constexpr int threshold = 128 * 1024;
    const bool arenas = mallopt(M_ARENA_MAX, 2);
    const bool mapping = mallopt(M_MMAP_THRESHOLD, threshold);
    const bool trim = mallopt(M_TRIM_THRESHOLD, threshold);
    heapProfile = arenas && mapping && trim ? "compact" : "incomplete";
#endif
}

void trimProcessMemory() {
#if defined(Q_OS_LINUX) && defined(__GLIBC__)
    malloc_trim(0);
#elif defined(Q_OS_WIN)
    HeapCompact(GetProcessHeap(), 0);
#endif
}

ProcessMemorySnapshot sampleProcessMemory() {
    ProcessMemorySnapshot snapshot;
#if defined(Q_OS_WIN)
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                                sizeof(memory))) {
        snapshot.residentBytes = static_cast<quint64>(memory.WorkingSetSize);
        snapshot.peakResidentBytes = static_cast<quint64>(memory.PeakWorkingSetSize);
        snapshot.virtualBytes = static_cast<quint64>(memory.PrivateUsage);
    }
#elif defined(Q_OS_DARWIN)
    task_vm_info_data_t memory{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&memory), &count) == KERN_SUCCESS &&
        count >= TASK_VM_INFO_REV1_COUNT) {
        snapshot.residentBytes = static_cast<quint64>(memory.resident_size);
        snapshot.peakResidentBytes = static_cast<quint64>(memory.resident_size_peak);
        snapshot.virtualBytes = static_cast<quint64>(memory.virtual_size);
    }
#elif defined(Q_OS_LINUX) || defined(Q_OS_ANDROID)
    QFile status(QStringLiteral("/proc/self/status"));
    if (status.open(QIODevice::ReadOnly)) {
        for (const auto& line : status.readAll().split('\n')) {
            const auto values = line.simplified().split(' ');
            if (values.size() < 2)
                continue;
            bool valid = false;
            const auto value = values[1].toULongLong(&valid);
            const bool isThreads = values[0] == "Threads:";
            if (!valid || (!isThreads && (values.size() != 3 || values[2] != "kB" ||
                                          value > std::numeric_limits<qulonglong>::max() / 1024)))
                continue;
            if (values[0] == "VmRSS:")
                snapshot.residentBytes = value * 1024;
            else if (values[0] == "VmHWM:")
                snapshot.peakResidentBytes = value * 1024;
            else if (values[0] == "VmSize:")
                snapshot.virtualBytes = value * 1024;
            else if (isThreads)
                snapshot.threads = value;
        }
    }
#endif
    return snapshot;
}

struct ProcessMemorySampler::State {
    explicit State(utils::MetricsClock::time_point startedAt)
        : started_at_(startedAt) {}

    mutable std::mutex mutex_;
    const utils::MetricsClock::time_point started_at_;
    utils::MetricsClock::time_point previous_at_{};
    std::optional<quint64> previous_cpu_us_;
    std::optional<quint64> previous_major_faults_;
};

ProcessMemorySampler::ProcessMemorySampler()
    : m_state(std::make_shared<State>(utils::MetricsClock::now())) {}

ProcessMemorySampler::~ProcessMemorySampler() = default;

QString ProcessMemorySampler::sample() { return sampleState(*m_state); }

QString ProcessMemorySampler::sampleState(State& state) {
    std::scoped_lock lock(state.mutex_);
    const auto now = utils::MetricsClock::now();
    const bool baseline = state.previous_at_ == utils::MetricsClock::time_point{};
    const auto interval = now - state.previous_at_;
    QStringList fields{
        memoryReport(),
        QStringLiteral("uptime_ms=%1 uptime_origin=diagnostics_start sample_interval_ms=%2")
            .arg(std::chrono::duration_cast<std::chrono::milliseconds>(now - state.started_at_).count())
            .arg(baseline ? QStringLiteral("n/a")
                          : QString::number(std::chrono::duration_cast<std::chrono::milliseconds>(interval).count()))};
#if defined(Q_OS_LINUX)
#if defined(__GLIBC__)
    fields << QStringLiteral("glibc_profile=%1").arg(QLatin1String(heapProfile));
#if __GLIBC_PREREQ(2, 33)
    const auto heap = mallinfo2();
    fields << QStringLiteral("heap_used_bytes=%1 heap_free_bytes=%2 heap_mapped_bytes=%3")
                  .arg(heap.uordblks)
                  .arg(heap.fordblks)
                  .arg(heap.hblkhd);
#endif
#endif
    rusage usage{};
    std::optional<quint64> cpuUs;
    std::optional<quint64> majorFaults;
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
        cpuUs = (quint64(usage.ru_utime.tv_sec) + quint64(usage.ru_stime.tv_sec)) * 1000000 + usage.ru_utime.tv_usec +
                usage.ru_stime.tv_usec;
        if (usage.ru_majflt >= 0)
            majorFaults = usage.ru_majflt;
    }
    const auto seconds = std::chrono::duration<double>(interval).count();
    fields << QStringLiteral("cpu_pct=%1 major_faults_delta=%2")
                  .arg(!baseline && seconds > 0 && cpuUs && state.previous_cpu_us_ && *cpuUs >= *state.previous_cpu_us_
                           ? QString::number((*cpuUs - *state.previous_cpu_us_) / (seconds * 10000.0), 'f', 2)
                           : QStringLiteral("n/a"))
                  .arg(!baseline && majorFaults && state.previous_major_faults_ &&
                               *majorFaults >= *state.previous_major_faults_
                           ? QString::number(*majorFaults - *state.previous_major_faults_)
                           : QStringLiteral("n/a"));
    state.previous_cpu_us_ = cpuUs;
    state.previous_major_faults_ = majorFaults;

    QString descriptors = QStringLiteral("n/a");
    if (const std::unique_ptr<DIR, decltype(&closedir)> directory(opendir("/proc/self/fd"), closedir); directory) {
        quint64 count = 0;
        errno = 0;
        while (const auto* entry = readdir(directory.get())) {
            // Exclude the descriptor opened by this measurement itself.
            if (entry->d_name[0] != '.' && std::atoi(entry->d_name) != dirfd(directory.get()))
                ++count;
        }
        if (!errno)
            descriptors = QString::number(count);
    }
    fields << QStringLiteral("open_fds=%1").arg(descriptors);

    QString available = QStringLiteral("n/a");
    QString swapFree = QStringLiteral("n/a");
    QFile meminfo(QStringLiteral("/proc/meminfo"));
    if (meminfo.open(QIODevice::ReadOnly)) {
        for (const auto& line : meminfo.readAll().split('\n')) {
            const auto values = line.simplified().split(' ');
            if (values.size() != 3 || values[2] != "kB")
                continue;
            bool valid = false;
            const auto value = values[1].toULongLong(&valid);
            if (!valid || value > std::numeric_limits<qulonglong>::max() / 1024)
                continue;
            if (values[0] == "MemAvailable:")
                available = QString::number(value * 1024);
            else if (values[0] == "SwapFree:")
                swapFree = QString::number(value * 1024);
        }
    }
    fields << QStringLiteral("system_available_bytes=%1 system_swap_free_bytes=%2").arg(available, swapFree);
#endif
    state.previous_at_ = now;
    return fields.join(' ');
}

void ProcessMemorySampler::sampleAsync(std::function<void(QString)> done) {
    if (!done)
        return;
    auto state = m_state;
    if (auto* pool = QThreadPool::globalInstance()) {
        pool->start([state = std::move(state), done = std::move(done)]() mutable { done(sampleState(*state)); });
        return;
    }
    done(sampleState(*state));
}
