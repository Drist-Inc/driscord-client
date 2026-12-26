#include "window/DesktopNotifications.h"

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include "utils/log.hpp"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QGuiApplication>
#include <QHash>
#include <QList>
#include <QPointer>
#include <utility>
#endif

namespace desktop_notifications {

    namespace {
        constexpr auto kFallbackDesktopEntry = "driscord";

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        constexpr auto kFallbackAppName = "Driscord";
        const auto kService = QStringLiteral("org.freedesktop.Notifications");
        const auto kPath = QStringLiteral("/org/freedesktop/Notifications");
        const auto kInterface = QStringLiteral("org.freedesktop.Notifications");
        const auto kBusService = QStringLiteral("org.freedesktop.DBus");
        const auto kBusPath = QStringLiteral("/org/freedesktop/DBus");
        const auto kBusInterface = QStringLiteral("org.freedesktop.DBus");
        constexpr int kCapabilitiesTimeoutMs = 1500;
        constexpr qsizetype kMaxQueuedNotifications = 32;

        void sendCloseNotification(quint32 id, const QString& serviceOwner) {
            if (id == 0 || serviceOwner.isEmpty())
                return;
            auto bus = QDBusConnection::sessionBus();
            if (!bus.isConnected())
                return;
            auto call =
                QDBusMessage::createMethodCall(serviceOwner, kPath, kInterface, QStringLiteral("CloseNotification"));
            call << id;
            bus.send(call);
        }

        void closeFromReply(const QDBusMessage& reply, const QString& serviceOwner) {
            if (serviceOwner.isEmpty() || reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
                return;
            bool ok = false;
            const auto id = reply.arguments().constFirst().toUInt(&ok);
            if (ok && id != 0)
                sendCloseNotification(id, serviceOwner);
        }

        class FreedesktopNotificationsBackend final : public DesktopNotificationsBackend {
        public:
            explicit FreedesktopNotificationsBackend(QObject* parent = nullptr)
                : DesktopNotificationsBackend(parent) {
                auto bus = QDBusConnection::sessionBus();
                if (!bus.isConnected())
                    return;

                connectSignals(bus);
                m_watcher =
                    std::make_unique<QDBusServiceWatcher>(kService, bus, QDBusServiceWatcher::WatchForOwnerChange);
                connect(m_watcher.get(),
                        &QDBusServiceWatcher::serviceOwnerChanged,
                        this,
                        [this](const QString&, const QString& oldOwner, const QString& newOwner) {
                            ++m_capabilitiesGeneration;
                            m_capabilitiesPending = false;
                            m_supportsBodyMarkup = false;
                            m_supportsActions = false;
                            m_serviceOwner = newOwner;
                            if (oldOwner != newOwner) {
                                m_idOwners.clear();
                                emitServiceReset();
                                failQueued();
                            }
                            if (newOwner.isEmpty())
                                return;
                            refreshCapabilities();
                        });
                refreshCapabilities();
            }

            ~FreedesktopNotificationsBackend() override {
                m_queued.clear();
                m_idOwners.clear();
                for (const auto& entry : m_inFlightTransient) {
                    if (!entry.watcher)
                        continue;
                    entry.watcher->disconnect(this);
                    if (entry.watcher->isFinished()) {
                        closeFromReply(entry.watcher->reply(), entry.owner);
                        continue;
                    }
                    if (auto* app = QCoreApplication::instance(); app && !entry.owner.isEmpty()) {
                        entry.watcher->setParent(app);
                        connect(entry.watcher,
                                &QDBusPendingCallWatcher::finished,
                                app,
                                [watcher = entry.watcher, owner = entry.owner] {
                                    watcher->deleteLater();
                                    closeFromReply(watcher->reply(), owner);
                                });
                    }
                }
                m_inFlightTransient.clear();

                auto bus = QDBusConnection::sessionBus();
                if (!bus.isConnected())
                    return;
                bus.disconnect(kService,
                               kPath,
                               kInterface,
                               QStringLiteral("ActionInvoked"),
                               QStringLiteral("us"),
                               this,
                               SLOT(emitActionInvoked(quint32, QString)));
                bus.disconnect(kService,
                               kPath,
                               kInterface,
                               QStringLiteral("ActivationToken"),
                               QStringLiteral("us"),
                               this,
                               SLOT(emitActivationTokenReceived(quint32, QString)));
                bus.disconnect(kService,
                               kPath,
                               kInterface,
                               QStringLiteral("NotificationClosed"),
                               QStringLiteral("uu"),
                               this,
                               SLOT(emitClosed(quint32, quint32)));
            }

            void notify(quint64 token, const DesktopNotification& notification, NotifyCallback callback) override {
                auto bus = QDBusConnection::sessionBus();
                if (!bus.isConnected()) {
                    if (callback)
                        callback(std::nullopt);
                    return;
                }
                if (m_capabilitiesPending) {
                    if (m_queued.size() >= kMaxQueuedNotifications) {
                        auto dropped = m_queued.takeFirst();
                        if (dropped.callback)
                            dropped.callback(std::nullopt);
                    }
                    m_queued.append(QueuedNotify{token, notification, std::move(callback)});
                    return;
                }
                sendNotify(bus, notification, std::move(callback));
            }

            bool cancelPending(quint64 token) override {
                bool removed = false;
                for (qsizetype i = m_queued.size() - 1; i >= 0; --i) {
                    if (m_queued.at(i).token == token) {
                        m_queued.removeAt(i);
                        removed = true;
                    }
                }
                return removed;
            }

            void close(quint32 id) override {
                if (id == 0)
                    return;
                const auto owner = m_idOwners.take(id);
                sendCloseNotification(id, owner.isEmpty() ? m_serviceOwner : owner);
            }

        private:
            struct QueuedNotify {
                quint64 token = 0;
                DesktopNotification notification;
                NotifyCallback callback;
            };

            struct InFlightTransient {
                QPointer<QDBusPendingCallWatcher> watcher;
                QString owner;
            };

            void removeInFlightTransient(QDBusPendingCallWatcher* watcher) {
                for (qsizetype i = m_inFlightTransient.size() - 1; i >= 0; --i) {
                    if (m_inFlightTransient.at(i).watcher == watcher || !m_inFlightTransient.at(i).watcher)
                        m_inFlightTransient.removeAt(i);
                }
            }

            void sendNotify(QDBusConnection& bus, const DesktopNotification& notification, NotifyCallback callback) {
                const auto displayName = QGuiApplication::applicationDisplayName();
                const auto appName = displayName.isEmpty() ? QString::fromLatin1(kFallbackAppName) : displayName;
                const auto desktopEntry = normalizedDesktopEntry(QGuiApplication::desktopFileName());
                const auto targetOwner = m_serviceOwner;
                const auto& destination = targetOwner.isEmpty() ? kService : targetOwner;

                auto call = QDBusMessage::createMethodCall(destination, kPath, kInterface, QStringLiteral("Notify"));
                call << appName << notification.replacesId << desktopEntry << notification.summary
                     << formatBody(notification.body, m_supportsBodyMarkup)
                     << buildActions(notification, m_supportsActions) << buildHints(notification, desktopEntry)
                     << static_cast<qint32>(notification.timeoutMs);

                auto* pending = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
                if (notification.transient)
                    m_inFlightTransient.append(InFlightTransient{pending, targetOwner});
                connect(pending,
                        &QDBusPendingCallWatcher::finished,
                        this,
                        [this,
                         pending,
                         targetOwner,
                         isTransient = notification.transient,
                         callback = std::move(callback)]() mutable {
                            if (isTransient)
                                removeInFlightTransient(pending);
                            pending->deleteLater();
                            const auto reply = pending->reply();
                            if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
                                LOG_WARNING() << "[notifications] Notify failed: " << reply.errorName().toStdString()
                                              << " " << reply.errorMessage().toStdString();
                                if (callback)
                                    callback(std::nullopt);
                                return;
                            }
                            bool ok = false;
                            const auto id = reply.arguments().constFirst().toUInt(&ok);
                            if (!ok || id == 0) {
                                LOG_WARNING() << "[notifications] Notify returned invalid notification id";
                                if (callback)
                                    callback(std::nullopt);
                                return;
                            }
                            if (!targetOwner.isEmpty() && targetOwner == m_serviceOwner)
                                m_idOwners.insert(id, targetOwner);
                            if (callback)
                                callback(id);
                        });
            }

            void flushQueued() {
                if (m_queued.isEmpty())
                    return;
                auto pending = std::exchange(m_queued, {});
                auto bus = QDBusConnection::sessionBus();
                for (auto& item : pending) {
                    if (!bus.isConnected()) {
                        if (item.callback)
                            item.callback(std::nullopt);
                        continue;
                    }
                    sendNotify(bus, item.notification, std::move(item.callback));
                }
            }

            void failQueued() {
                if (m_queued.isEmpty())
                    return;
                auto pending = std::exchange(m_queued, {});
                for (auto& item : pending) {
                    if (item.callback)
                        item.callback(std::nullopt);
                }
            }

            void connectSignals(QDBusConnection& bus) {
                bus.connect(kService,
                            kPath,
                            kInterface,
                            QStringLiteral("ActionInvoked"),
                            QStringLiteral("us"),
                            this,
                            SLOT(emitActionInvoked(quint32, QString)));
                bus.connect(kService,
                            kPath,
                            kInterface,
                            QStringLiteral("ActivationToken"),
                            QStringLiteral("us"),
                            this,
                            SLOT(emitActivationTokenReceived(quint32, QString)));
                bus.connect(kService,
                            kPath,
                            kInterface,
                            QStringLiteral("NotificationClosed"),
                            QStringLiteral("uu"),
                            this,
                            SLOT(emitClosed(quint32, quint32)));
                connect(this, &DesktopNotificationsBackend::closed, this, [this](quint32 id, quint32) {
                    m_idOwners.remove(id);
                });
            }

            void finishCapabilitiesRefresh(quint64 generation) {
                if (generation != m_capabilitiesGeneration)
                    return;
                m_capabilitiesPending = false;
                flushQueued();
            }

            void resolveServiceOwnerThenFinish(quint64 generation) {
                auto bus = QDBusConnection::sessionBus();
                if (!bus.isConnected() || !m_serviceOwner.isEmpty()) {
                    finishCapabilitiesRefresh(generation);
                    return;
                }
                auto call = QDBusMessage::createMethodCall(kBusService,
                                                           kBusPath,
                                                           kBusInterface,
                                                           QStringLiteral("GetNameOwner"));
                call << kService;
                auto* pending = new QDBusPendingCallWatcher(bus.asyncCall(call, kCapabilitiesTimeoutMs), this);
                connect(pending, &QDBusPendingCallWatcher::finished, this, [this, pending, generation] {
                    pending->deleteLater();
                    if (generation != m_capabilitiesGeneration)
                        return;
                    const auto reply = pending->reply();
                    if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty())
                        m_serviceOwner = reply.arguments().constFirst().toString();
                    finishCapabilitiesRefresh(generation);
                });
            }

            void refreshCapabilities() {
                auto bus = QDBusConnection::sessionBus();
                if (!bus.isConnected()) {
                    m_capabilitiesPending = false;
                    m_supportsBodyMarkup = false;
                    m_supportsActions = false;
                    failQueued();
                    return;
                }
                const quint64 generation = ++m_capabilitiesGeneration;
                m_capabilitiesPending = true;
                const auto& destination = m_serviceOwner.isEmpty() ? kService : m_serviceOwner;
                const auto call =
                    QDBusMessage::createMethodCall(destination, kPath, kInterface, QStringLiteral("GetCapabilities"));
                auto* pending = new QDBusPendingCallWatcher(bus.asyncCall(call, kCapabilitiesTimeoutMs), this);
                connect(pending, &QDBusPendingCallWatcher::finished, this, [this, pending, generation] {
                    pending->deleteLater();
                    if (generation != m_capabilitiesGeneration)
                        return;
                    const auto reply = pending->reply();
                    if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
                        const auto capabilities = reply.arguments().constFirst().toStringList();
                        m_supportsBodyMarkup = capabilities.contains(QLatin1String("body-markup"));
                        m_supportsActions = capabilities.contains(QLatin1String("actions"));
                    } else {
                        m_supportsBodyMarkup = false;
                        m_supportsActions = false;
                    }
                    resolveServiceOwnerThenFinish(generation);
                });
            }

            std::unique_ptr<QDBusServiceWatcher> m_watcher;
            QList<QueuedNotify> m_queued;
            QList<InFlightTransient> m_inFlightTransient;
            QHash<quint32, QString> m_idOwners;
            QString m_serviceOwner;
            quint64 m_capabilitiesGeneration = 0;
            bool m_capabilitiesPending = false;
            bool m_supportsBodyMarkup = false;
            bool m_supportsActions = false;
        };
#endif
    } // namespace

    bool isWaylandPlatform() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        return QGuiApplication::platformName().startsWith(QLatin1String("wayland"), Qt::CaseInsensitive);
#else
        return false;
#endif
    }

    QString normalizedDesktopEntry(const QString& desktopFileName) {
        auto trimmed = desktopFileName.trimmed();
        constexpr auto kSuffix = QLatin1String(".desktop");
        if (trimmed.endsWith(kSuffix, Qt::CaseInsensitive))
            trimmed.chop(kSuffix.size());
        return trimmed.isEmpty() ? QString::fromLatin1(kFallbackDesktopEntry) : trimmed;
    }

    QString formatBody(const QString& text, bool supportsBodyMarkup) {
        return supportsBodyMarkup ? text.toHtmlEscaped() : text;
    }

    QStringList buildActions(const DesktopNotification& notification, bool supportsActions) {
        if (!supportsActions || notification.actionLabel.isEmpty())
            return {};
        return {QStringLiteral("default"), notification.actionLabel};
    }

    QVariantMap buildHints(const DesktopNotification& notification, const QString& desktopEntry) {
        QVariantMap hints;
        hints.insert(QStringLiteral("desktop-entry"), normalizedDesktopEntry(desktopEntry));
        hints.insert(QStringLiteral("suppress-sound"), notification.suppressSound);
        if (!notification.category.isEmpty())
            hints.insert(QStringLiteral("category"), notification.category);
        hints.insert(QStringLiteral("urgency"), QVariant::fromValue<quint8>(static_cast<quint8>(notification.urgency)));
        if (notification.transient)
            hints.insert(QStringLiteral("transient"), true);
        return hints;
    }

    std::unique_ptr<DesktopNotificationsBackend> createWaylandBackend(QObject* parent) {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        if (!isWaylandPlatform())
            return nullptr;
        return std::make_unique<FreedesktopNotificationsBackend>(parent);
#else
        Q_UNUSED(parent);
        return nullptr;
#endif
    }

} // namespace desktop_notifications
