#include "app/NetworkWatcher.h"
#include "utils/log.hpp"

#include <QCoreApplication>
#include <QMetaObject>
#include <QNetworkInterface>
#include <QPointer>
#include <QSocketNotifier>
#include <QThreadPool>
#include <utility>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <cerrno>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

NetworkWatcher::NetworkWatcher(QObject* parent, int intervalMs)
    : QObject(parent)
    , m_pollIntervalMs(intervalMs) {
    m_coalesce.setSingleShot(true);
    m_coalesce.setInterval(kCoalesceMs);
    connect(&m_coalesce, &QTimer::timeout, this, &NetworkWatcher::poll);
    connect(&m_timer, &QTimer::timeout, this, &NetworkWatcher::poll);

    const bool netlinkReady = intervalMs == driscord::client_config::kNetworkPollMs && setupNetlink();
    // Subscribe before queuing the initial fingerprint so changes during setup are not missed.
    poll();

    if (netlinkReady) {
        m_timer.setTimerType(Qt::CoarseTimer);
        m_timer.start(kNetlinkReconcileMs);
    } else {
        m_timer.start(m_pollIntervalMs);
    }
}

NetworkWatcher::~NetworkWatcher() { closeNetlink(); }

bool NetworkWatcher::usingNetlink() const noexcept { return m_netlinkFd >= 0; }

bool NetworkWatcher::setupNetlink() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    const int fd = ::socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (fd < 0)
        return false;

    sockaddr_nl addr{};
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = RTMGRP_IPV4_IFADDR | RTMGRP_LINK;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return false;
    }

    m_netlinkFd = fd;
    m_netlinkNotifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read, this);
    connect(m_netlinkNotifier.get(), &QSocketNotifier::activated, this, &NetworkWatcher::onNetlinkReadable);
    return true;
#else
    return false;
#endif
}

void NetworkWatcher::closeNetlink() {
    if (m_netlinkNotifier) {
        m_netlinkNotifier->setEnabled(false);
        m_netlinkNotifier.reset();
    }
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (m_netlinkFd >= 0) {
        ::close(m_netlinkFd);
        m_netlinkFd = -1;
    }
#endif
}

void NetworkWatcher::fallbackToPolling() {
    closeNetlink();
    m_timer.setTimerType(Qt::CoarseTimer);
    m_timer.start(m_pollIntervalMs);
}

void NetworkWatcher::scheduleCoalescedPoll() {
    // Keep a bounded delay: do not restart an already armed coalesce timer on burst events.
    if (!m_coalesce.isActive())
        m_coalesce.start();
}

void NetworkWatcher::onNetlinkReadable() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (m_netlinkFd < 0)
        return;

    constexpr int kMaxDrainReads = 128;
    char buffer[4096];
    bool sawEvent = false;
    for (int i = 0; i < kMaxDrainReads; ++i) {
        const ssize_t bytes = ::recv(m_netlinkFd, buffer, sizeof(buffer), MSG_DONTWAIT | MSG_TRUNC);
        if (bytes > 0) {
            sawEvent = true;
            continue;
        }
        if (bytes == 0) {
            fallbackToPolling();
            scheduleCoalescedPoll();
            return;
        }
        const int err = errno;
        if (err == EINTR)
            continue;
        if (err == EAGAIN || err == EWOULDBLOCK)
            break;
        if (err == ENOBUFS) {
            sawEvent = true;
            continue;
        }
        LOG_WARNING() << "[network] netlink read failed errno=" << err << "; falling back to polling";
        fallbackToPolling();
        scheduleCoalescedPoll();
        return;
    }

    if (sawEvent)
        scheduleCoalescedPoll();
#endif
}

QStringList NetworkWatcher::fingerprint() {
    QStringList addresses;
    for (const auto& interface : QNetworkInterface::allInterfaces()) {
        const auto flags = interface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack))
            continue;
        for (const auto& entry : interface.addressEntries()) {
            const auto ip = entry.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip.isLinkLocal() || ip.isLoopback())
                continue;
            addresses << interface.name() + QLatin1Char('/') + ip.toString();
        }
    }
    addresses.sort();
    return addresses;
}

void NetworkWatcher::poll() {
    if (m_inFlight) {
        m_pendingPoll = true;
        return;
    }
    m_inFlight = true;
    QThreadPool::globalInstance()->start([self = QPointer<NetworkWatcher>(this)] {
        auto current = fingerprint();
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                app,
                [self, current = std::move(current)]() mutable {
                    if (self)
                        self->finishPoll(std::move(current));
                },
                Qt::QueuedConnection);
    });
}

void NetworkWatcher::finishPoll(QStringList current) {
    m_inFlight = false;
    const bool repoll = std::exchange(m_pendingPoll, false);
    if (!m_initialized) {
        m_last = std::move(current);
        m_initialized = true;
        if (repoll)
            poll();
        return;
    }
    if (current != m_last) {
        QStringList added;
        QStringList removed;
        for (const auto& address : current)
            if (!m_last.contains(address))
                added << address.section(QLatin1Char('/'), 0, 0);
        for (const auto& address : m_last)
            if (!current.contains(address))
                removed << address.section(QLatin1Char('/'), 0, 0);
        LOG_INFO() << "[network] event=changed added=" << added.join(QLatin1Char(',')).toStdString()
                   << " removed=" << removed.join(QLatin1Char(',')).toStdString();
        m_last = std::move(current);
        QPointer<NetworkWatcher> self(this);
        emit changed();
        if (!self)
            return;
    }
    if (repoll)
        poll();
}
