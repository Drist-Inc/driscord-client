#pragma once

#include "media/timing_stats.hpp"
#include "utils/metrics.hpp"

#include <QJsonObject>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>

class QEvent;
class QQuickWindow;

class UiResponsivenessMonitor final : public QObject {
    Q_OBJECT

public:
    struct EventToken {
        bool active = false;
        bool depthEntered = false;
        int eventType = 0;
        utils::MetricsClock::time_point startWall{};
        std::uint64_t startCpuNs = 0;
        std::array<char, 96> receiverClass{};
        QString receiverName;
    };

    explicit UiResponsivenessMonitor(QObject* parent = nullptr);
    ~UiResponsivenessMonitor() override;

    [[nodiscard]] static std::optional<double> parseStallThresholdEnv();
    [[nodiscard]] static std::uint64_t currentThreadCpuTimeNs();

    void setEnabled(bool enabled) noexcept;
    [[nodiscard]] bool enabled() const noexcept { return m_enabled.load(std::memory_order_relaxed); }

    void setStallLogThresholdMs(double thresholdMs) noexcept;
    [[nodiscard]] double stallLogThresholdMs() const noexcept {
        return static_cast<double>(m_stallLogThresholdUs.load(std::memory_order_relaxed)) / 1000.0;
    }

    void watchWindow(QQuickWindow* window);
    void unwatchWindows();

    [[nodiscard]] EventToken beginEvent(QObject* receiver, const QEvent* event);
    void endEvent(const EventToken& token);
    static void releaseEventDepth(const EventToken& token) noexcept;

    [[nodiscard]] QJsonObject snapshot() const;
    void reset();

private:
    struct StallRecord {
        int eventType = 0;
        QByteArray receiverClass;
        QString receiverName;
        double wallMs = 0.0;
        double cpuMs = 0.0;
    };

    void recordSyncBegin();
    void recordSyncEnd();
    void recordFrameSwapped();

    std::atomic<bool> m_enabled{false};
    std::atomic<std::uint32_t> m_stallLogThresholdUs{0};

    mutable std::mutex m_mutex;
    driscord::media::TimingStats m_eventWall;
    driscord::media::TimingStats m_eventCpu;
    driscord::media::TimingStats m_syncDuration;
    driscord::media::TimingStats m_frameInterval;
    driscord::media::TimingStats m_inputToFrame;
    std::uint64_t m_stallsOver16 = 0;
    std::uint64_t m_stallsOver50 = 0;
    std::uint64_t m_stallsOver100 = 0;
    std::uint64_t m_frameSwaps = 0;
    std::optional<utils::MetricsClock::time_point> m_syncStartedAt;
    std::optional<utils::MetricsClock::time_point> m_lastFrameSwappedAt;
    std::optional<utils::MetricsClock::time_point> m_pendingInputAt;
    std::deque<StallRecord> m_recentStalls;

    QList<QPointer<QQuickWindow>> m_watchedWindows;
    QList<QMetaObject::Connection> m_windowConnections;
};
