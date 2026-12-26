#include "app/UiResponsivenessMonitor.h"

#include "utils/log.hpp"

#include <QEvent>
#include <QJsonArray>
#include <QMetaEnum>
#include <QQuickWindow>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

#if defined(Q_OS_WIN)
#include <QtCore/qt_windows.h>
#elif defined(Q_OS_MACOS) || defined(Q_OS_IOS)
#include <mach/mach.h>
#include <mach/thread_info.h>
#else
#include <ctime>
#endif

namespace {
    constexpr std::size_t kMaxRecentStalls = 32;
    constexpr double kDefaultStallRecordMs = 16.0;
    constexpr double kWarnStall50Ms = 50.0;
    constexpr double kWarnStall100Ms = 100.0;

    thread_local int g_notifyDepth = 0;

    QString eventTypeName(int eventType) {
        const QMetaEnum meta = QMetaEnum::fromType<QEvent::Type>();
        if (const char* key = meta.valueToKey(eventType))
            return QString::fromLatin1(key);
        return QStringLiteral("Event(%1)").arg(eventType);
    }

    QJsonObject timingStatsToJson(const driscord::media::TimingStats& stats) {
        QJsonObject obj;
        obj.insert(QStringLiteral("count"), static_cast<qint64>(stats.count));
        obj.insert(QStringLiteral("avg"), stats.average());
        obj.insert(QStringLiteral("p50"), stats.percentile(50.0));
        obj.insert(QStringLiteral("p95"), stats.percentile(95.0));
        obj.insert(QStringLiteral("p99"), stats.percentile(99.0));
        obj.insert(QStringLiteral("max"), stats.max);
        obj.insert(QStringLiteral("total"), stats.total);
        return obj;
    }

    bool isLatencyTrackedInput(QEvent::Type type) noexcept {
        return type == QEvent::MouseButtonPress || type == QEvent::KeyPress;
    }
} // namespace

UiResponsivenessMonitor::UiResponsivenessMonitor(QObject* parent)
    : QObject(parent) {}

UiResponsivenessMonitor::~UiResponsivenessMonitor() { unwatchWindows(); }

std::optional<double> UiResponsivenessMonitor::parseStallThresholdEnv() {
    if (!qEnvironmentVariableIsSet("DRISCORD_UI_STALL_MS"))
        return std::nullopt;

    const QString raw = qEnvironmentVariable("DRISCORD_UI_STALL_MS").trimmed();
    if (raw.isEmpty())
        return kDefaultStallRecordMs;

    bool ok = false;
    const double parsed = raw.toDouble(&ok);
    if (!ok || !std::isfinite(parsed) || parsed <= 0.0)
        return std::nullopt;
    return parsed;
}

std::uint64_t UiResponsivenessMonitor::currentThreadCpuTimeNs() {
#if defined(Q_OS_WIN)
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    if (!GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user))
        return 0;
    const auto toUint64 = [](const FILETIME& ft) -> std::uint64_t {
        return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | static_cast<std::uint64_t>(ft.dwLowDateTime);
    };
    return (toUint64(kernel) + toUint64(user)) * 100ULL;
#elif defined(Q_OS_MACOS) || defined(Q_OS_IOS)
    thread_basic_info_data_t info{};
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    const mach_port_t self = mach_thread_self();
    const kern_return_t rc = thread_info(self, THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count);
    mach_port_deallocate(mach_task_self(), self);
    if (rc != KERN_SUCCESS)
        return 0;
    const auto us = static_cast<std::uint64_t>(info.user_time.seconds) * 1'000'000ULL +
                    static_cast<std::uint64_t>(info.user_time.microseconds) +
                    static_cast<std::uint64_t>(info.system_time.seconds) * 1'000'000ULL +
                    static_cast<std::uint64_t>(info.system_time.microseconds);
    return us * 1'000ULL;
#else
    struct timespec ts{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0)
        return 0;
    return static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<std::uint64_t>(ts.tv_nsec);
#endif
}

void UiResponsivenessMonitor::setEnabled(bool enabled) noexcept { m_enabled.store(enabled, std::memory_order_relaxed); }

void UiResponsivenessMonitor::setStallLogThresholdMs(double thresholdMs) noexcept {
    if (!std::isfinite(thresholdMs) || thresholdMs <= 0.0) {
        m_stallLogThresholdUs.store(0, std::memory_order_relaxed);
        return;
    }
    const double us = std::min(thresholdMs * 1000.0, static_cast<double>(std::numeric_limits<std::uint32_t>::max()));
    m_stallLogThresholdUs.store(static_cast<std::uint32_t>(std::llround(us)), std::memory_order_relaxed);
}

void UiResponsivenessMonitor::watchWindow(QQuickWindow* window) {
    if (!window)
        return;

    m_watchedWindows.removeIf([](const QPointer<QQuickWindow>& entry) { return entry.isNull(); });
    for (const auto& watched : m_watchedWindows) {
        if (watched.data() == window)
            return;
    }

    m_watchedWindows.append(window);
    m_windowConnections.append(
        connect(window, &QQuickWindow::beforeSynchronizing, this, [this] { recordSyncBegin(); }, Qt::DirectConnection));
    m_windowConnections.append(
        connect(window, &QQuickWindow::afterSynchronizing, this, [this] { recordSyncEnd(); }, Qt::DirectConnection));
    m_windowConnections.append(
        connect(window, &QQuickWindow::frameSwapped, this, [this] { recordFrameSwapped(); }, Qt::DirectConnection));
}

void UiResponsivenessMonitor::unwatchWindows() {
    for (const auto& conn : m_windowConnections) QObject::disconnect(conn);
    m_windowConnections.clear();
    m_watchedWindows.clear();
}

UiResponsivenessMonitor::EventToken UiResponsivenessMonitor::beginEvent(QObject* receiver, const QEvent* event) {
    EventToken token;
    if (!enabled() || !event)
        return token;

    if (isLatencyTrackedInput(event->type())) {
        const auto now = utils::MetricsClock::now();
        std::scoped_lock lock(m_mutex);
        if (!m_pendingInputAt.has_value())
            m_pendingInputAt = now;
    }

    const int depth = g_notifyDepth++;
    token.depthEntered = true;
    if (depth > 0)
        return token;

    token.active = true;
    token.eventType = static_cast<int>(event->type());
    token.startWall = utils::MetricsClock::now();
    token.startCpuNs = currentThreadCpuTimeNs();
    if (receiver) {
        if (const char* cls = receiver->metaObject()->className()) {
            const std::size_t len = std::min(std::strlen(cls), token.receiverClass.size() - 1);
            std::memcpy(token.receiverClass.data(), cls, len);
            token.receiverClass[len] = '\0';
        }
        token.receiverName = receiver->objectName();
    }
    return token;
}

void UiResponsivenessMonitor::releaseEventDepth(const EventToken& token) noexcept {
    if (token.depthEntered && g_notifyDepth > 0)
        --g_notifyDepth;
}

void UiResponsivenessMonitor::endEvent(const EventToken& token) {
    releaseEventDepth(token);
    if (!token.active)
        return;

    const auto wallDuration = utils::MetricsClock::now() - token.startWall;
    const std::uint64_t endCpuNs = currentThreadCpuTimeNs();
    const std::uint64_t cpuDeltaNs = endCpuNs >= token.startCpuNs ? (endCpuNs - token.startCpuNs) : 0;
    const auto cpuDuration = std::chrono::nanoseconds(cpuDeltaNs);

    const double wallMs = std::max(0.0, std::chrono::duration<double, std::milli>(wallDuration).count());
    const double cpuMs = static_cast<double>(cpuDeltaNs) / 1'000'000.0;
    const double logThreshold = stallLogThresholdMs();
    const double recordThreshold =
        logThreshold > 0.0 ? std::min(kDefaultStallRecordMs, logThreshold) : kDefaultStallRecordMs;
    const bool shouldRecordStall = wallMs >= recordThreshold;
    const bool shouldLogStall = logThreshold > 0.0 && wallMs >= logThreshold;

    {
        std::scoped_lock lock(m_mutex);
        m_eventWall.add(wallDuration);
        m_eventCpu.add(std::chrono::duration_cast<utils::MetricsClock::duration>(cpuDuration));
        if (wallMs > kDefaultStallRecordMs)
            ++m_stallsOver16;
        if (wallMs > kWarnStall50Ms)
            ++m_stallsOver50;
        if (wallMs > kWarnStall100Ms)
            ++m_stallsOver100;

        if (shouldRecordStall) {
            if (m_recentStalls.size() >= kMaxRecentStalls)
                m_recentStalls.pop_front();
            m_recentStalls.push_back(StallRecord{
                .eventType = token.eventType,
                .receiverClass = QByteArray(token.receiverClass.data()),
                .receiverName = token.receiverName,
                .wallMs = wallMs,
                .cpuMs = cpuMs,
            });
        }
    }

    if (shouldLogStall) {
        LOG_WARNING() << "[ui-stall] event=" << eventTypeName(token.eventType).toStdString()
                      << " receiver=" << token.receiverClass.data()
                      << " objectName=" << token.receiverName.toStdString() << " wallMs=" << wallMs
                      << " cpuMs=" << cpuMs;
    }
}

void UiResponsivenessMonitor::recordSyncBegin() {
    if (!enabled())
        return;

    const auto now = utils::MetricsClock::now();
    std::scoped_lock lock(m_mutex);
    m_syncStartedAt = now;
}

void UiResponsivenessMonitor::recordSyncEnd() {
    if (!enabled())
        return;

    const auto now = utils::MetricsClock::now();
    std::scoped_lock lock(m_mutex);
    if (m_syncStartedAt.has_value()) {
        m_syncDuration.add(now - *m_syncStartedAt);
        m_syncStartedAt.reset();
    }
}

void UiResponsivenessMonitor::recordFrameSwapped() {
    if (!enabled())
        return;

    const auto now = utils::MetricsClock::now();
    std::scoped_lock lock(m_mutex);
    ++m_frameSwaps;
    if (m_lastFrameSwappedAt.has_value())
        m_frameInterval.add(now - *m_lastFrameSwappedAt);
    m_lastFrameSwappedAt = now;

    if (m_pendingInputAt.has_value()) {
        m_inputToFrame.add(now - *m_pendingInputAt);
        m_pendingInputAt.reset();
    }
}

QJsonObject UiResponsivenessMonitor::snapshot() const {
    driscord::media::TimingStats eventWall;
    driscord::media::TimingStats eventCpu;
    driscord::media::TimingStats syncDuration;
    driscord::media::TimingStats frameInterval;
    driscord::media::TimingStats inputToFrame;
    std::uint64_t stallsOver16 = 0;
    std::uint64_t stallsOver50 = 0;
    std::uint64_t stallsOver100 = 0;
    std::uint64_t frameSwaps = 0;
    std::deque<StallRecord> recentStalls;

    {
        std::scoped_lock lock(m_mutex);
        eventWall = m_eventWall;
        eventCpu = m_eventCpu;
        syncDuration = m_syncDuration;
        frameInterval = m_frameInterval;
        inputToFrame = m_inputToFrame;
        stallsOver16 = m_stallsOver16;
        stallsOver50 = m_stallsOver50;
        stallsOver100 = m_stallsOver100;
        frameSwaps = m_frameSwaps;
        recentStalls = m_recentStalls;
    }

    QJsonObject eventDispatch;
    eventDispatch.insert(QStringLiteral("count"), static_cast<qint64>(eventWall.count));
    eventDispatch.insert(QStringLiteral("wallMs"), timingStatsToJson(eventWall));
    eventDispatch.insert(QStringLiteral("cpuMs"), timingStatsToJson(eventCpu));
    eventDispatch.insert(QStringLiteral("stallsOver16ms"), static_cast<qint64>(stallsOver16));
    eventDispatch.insert(QStringLiteral("stallsOver50ms"), static_cast<qint64>(stallsOver50));
    eventDispatch.insert(QStringLiteral("stallsOver100ms"), static_cast<qint64>(stallsOver100));

    QJsonArray stallsArray;
    for (const auto& record : recentStalls) {
        QJsonObject entry;
        entry.insert(QStringLiteral("eventType"), record.eventType);
        entry.insert(QStringLiteral("eventTypeName"), eventTypeName(record.eventType));
        entry.insert(QStringLiteral("receiverClass"), QString::fromLatin1(record.receiverClass));
        entry.insert(QStringLiteral("receiverName"), record.receiverName);
        entry.insert(QStringLiteral("wallMs"), record.wallMs);
        entry.insert(QStringLiteral("cpuMs"), record.cpuMs);
        stallsArray.append(entry);
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("enabled"), enabled());
    payload.insert(QStringLiteral("stallLogThresholdMs"), stallLogThresholdMs());
    payload.insert(QStringLiteral("eventDispatch"), eventDispatch);
    payload.insert(QStringLiteral("sceneGraphSyncMs"), timingStatsToJson(syncDuration));
    payload.insert(QStringLiteral("frameIntervalMs"), timingStatsToJson(frameInterval));
    payload.insert(QStringLiteral("inputToFrameMs"), timingStatsToJson(inputToFrame));
    payload.insert(QStringLiteral("frameSwaps"), static_cast<qint64>(frameSwaps));
    payload.insert(QStringLiteral("recentStalls"), stallsArray);
    return payload;
}

void UiResponsivenessMonitor::reset() {
    std::scoped_lock lock(m_mutex);
    m_eventWall = {};
    m_eventCpu = {};
    m_syncDuration = {};
    m_frameInterval = {};
    m_inputToFrame = {};
    m_stallsOver16 = 0;
    m_stallsOver50 = 0;
    m_stallsOver100 = 0;
    m_frameSwaps = 0;
    m_syncStartedAt.reset();
    m_lastFrameSwappedAt.reset();
    m_pendingInputAt.reset();
    m_recentStalls.clear();
}
