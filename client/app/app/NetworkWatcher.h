#pragma once
#include "config.hpp"
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <memory>

class QSocketNotifier;

class NetworkWatcher : public QObject {
    Q_OBJECT
public:
    static constexpr int kNetlinkReconcileMs = 30000;
    static constexpr int kCoalesceMs = 100;

    explicit NetworkWatcher(QObject* parent = nullptr, int intervalMs = driscord::client_config::kNetworkPollMs);
    ~NetworkWatcher() override;

    static QStringList fingerprint();
    [[nodiscard]] bool usingNetlink() const noexcept;

signals:
    void changed();

private:
    void poll();
    void finishPoll(QStringList current);
    void scheduleCoalescedPoll();
    bool setupNetlink();
    void closeNetlink();
    void fallbackToPolling();
    void onNetlinkReadable();

    int m_pollIntervalMs = driscord::client_config::kNetworkPollMs;
    QTimer m_timer;
    QTimer m_coalesce;
    std::unique_ptr<QSocketNotifier> m_netlinkNotifier;
    int m_netlinkFd = -1;
    QStringList m_last;
    bool m_initialized = false;
    bool m_inFlight = false;
    bool m_pendingPoll = false;

    friend struct NetworkWatcherTestPeer;
};
