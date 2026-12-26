#include "window/SystemTray.h"

#include "media/AudioEngine.h"
#include "update/UpdateManager.h"
#include "utils/log.hpp"
#include "window/DesktopNotifications.h"

#include <QApplication>
#include <QIcon>
#include <QMenu>
#include <QMetaEnum>
#include <QPointer>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <optional>
#include <utility>
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_WASM)
#include <QPalette>
#include <QStyleHints>
#include <QSystemTrayIcon>
#if defined(Q_OS_LINUX)
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#endif
#endif

namespace {
    constexpr auto kNotificationsModeKey = "notifications/mode";
    constexpr auto kNotificationsEnabledKey = "notifications/enabled";
    constexpr auto kCornerKey = "notifications/corner";
    constexpr qsizetype kMaxTrackedNotifications = 64;

    std::optional<QString> notificationModeSetting(SystemTray::NotificationMode mode) {
        switch (mode) {
            case SystemTray::NotificationMode::All:
                return QStringLiteral("all");
            case SystemTray::NotificationMode::Mentions:
                return QStringLiteral("mentions");
            case SystemTray::NotificationMode::None:
                return QStringLiteral("none");
        }
        LOG_ERROR() << "[tray] unknown notification mode " << static_cast<int>(mode);
        return std::nullopt;
    }

    SystemTray::NotificationMode loadNotificationMode() {
        const QSettings settings;
        if (settings.contains(kNotificationsModeKey)) {
            const auto value = settings.value(kNotificationsModeKey).toString();
            if (value == QLatin1String("all"))
                return SystemTray::NotificationMode::All;
            if (value == QLatin1String("mentions"))
                return SystemTray::NotificationMode::Mentions;
            if (value == QLatin1String("none"))
                return SystemTray::NotificationMode::None;
            return SystemTray::NotificationMode::None;
        }
        return settings.value(kNotificationsEnabledKey, true).toBool() ? SystemTray::NotificationMode::All
                                                                       : SystemTray::NotificationMode::None;
    }

    SystemTray::Corner loadCorner() {
        bool known = false;
        const auto value = QMetaEnum::fromType<SystemTray::Corner>().keyToValue(
            QSettings().value(kCornerKey).toByteArray().constData(),
            &known);
        return known ? static_cast<SystemTray::Corner>(value) : SystemTray::Corner::BottomRight;
    }

#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_WASM)
#if defined(Q_OS_LINUX)
    constexpr int kStatusNotifierProbeTimeoutMs = 1500;
    const auto kStatusNotifierWatcherService = QStringLiteral("org.kde.StatusNotifierWatcher");
    const auto kDBusService = QStringLiteral("org.freedesktop.DBus");
    const auto kDBusPath = QStringLiteral("/org/freedesktop/DBus");
    const auto kDBusInterface = QStringLiteral("org.freedesktop.DBus");
#endif

    driscord::tray::MenuSurfaceMode detectMenuSurfaceMode(bool prefersInlineNotifications,
                                                          bool statusNotifierRegistered) {
#if defined(Q_OS_MACOS)
        Q_UNUSED(prefersInlineNotifications);
        Q_UNUSED(statusNotifierRegistered);
        return driscord::tray::MenuSurfaceMode::MacOsMenu;
#elif defined(Q_OS_LINUX)
        if (prefersInlineNotifications || statusNotifierRegistered)
            return driscord::tray::MenuSurfaceMode::NativeMenu;
        return driscord::tray::MenuSurfaceMode::StyledQtMenu;
#else
        Q_UNUSED(prefersInlineNotifications);
        Q_UNUSED(statusNotifierRegistered);
        return driscord::tray::MenuSurfaceMode::StyledQtMenu;
#endif
    }

    QColor nativeMenuForeground() {
        const auto scheme = QGuiApplication::styleHints()->colorScheme();
        if (scheme == Qt::ColorScheme::Dark)
            return QColor(QStringLiteral("#eef0f5"));
        if (scheme == Qt::ColorScheme::Light)
            return QColor(QStringLiteral("#141525"));
        return QGuiApplication::palette().color(QPalette::WindowText);
    }
#endif
} // namespace

SystemTray::SystemTray(AudioEngine* audio, UpdateManager* updates, QObject* parent)
    : SystemTray(audio,
                 updates,
                 desktop_notifications::createWaylandBackend(nullptr),
                 desktop_notifications::isWaylandPlatform(),
                 parent) {}

SystemTray::SystemTray(AudioEngine* audio,
                       UpdateManager* updates,
                       std::unique_ptr<DesktopNotificationsBackend> desktopNotifications,
                       bool prefersInlineNotifications,
                       QObject* parent)
    : QObject(parent)
    , m_audio(audio)
    , m_desktopNotifications(std::move(desktopNotifications))
    , m_notificationMode(loadNotificationMode())
    , m_corner(loadCorner())
    , m_prefersInlineNotifications(prefersInlineNotifications) {
    setupDesktopNotifications();

#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_WASM)
    Q_UNUSED(updates);
#else
    if (!qobject_cast<QApplication*>(QCoreApplication::instance()) || !QSystemTrayIcon::isSystemTrayAvailable())
        return;

    m_menu = std::make_unique<QMenu>();
    m_header = m_menu->addAction(QGuiApplication::applicationDisplayName());
    m_header->setEnabled(false);
    m_menu->addSeparator();
    m_open = m_menu->addAction(QString{});
    connect(m_open, &QAction::triggered, this, &SystemTray::showRequested);
    m_mute = m_menu->addAction(tr("Mute"));
    connect(m_mute, &QAction::triggered, this, [this] {
        if (m_audio)
            m_audio->toggleMute();
    });
    m_deafen = m_menu->addAction(tr("Deafen"));
    connect(m_deafen, &QAction::triggered, this, [this] {
        if (m_audio)
            m_audio->toggleDeafen();
    });
    m_updates = m_menu->addAction(QString{});
    connect(m_updates, &QAction::triggered, this, [this, updates = QPointer<UpdateManager>(updates)] {
        if (updates)
            updates->checkForUpdates();
        emit updatesRequested();
    });
    m_menu->addSeparator();
    m_quit = m_menu->addAction(QString{});
    connect(m_quit, &QAction::triggered, qApp, &QCoreApplication::quit, Qt::QueuedConnection);

    m_icon = new QSystemTrayIcon(this);
    m_icon->setToolTip(QGuiApplication::applicationDisplayName());
    m_icon->setContextMenu(m_menu.get());
    connect(m_icon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            emit showRequested();
    });
    if (audio)
        connect(audio, &AudioEngine::ownVoiceChanged, this, [this] { syncVoiceActions(true); });
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] { refreshVisuals(false); });
#if defined(Q_OS_LINUX)
    probeStatusNotifierWatcher();
#endif
    retranslate();
    refreshVisuals(true);
    m_icon->show();
#endif
}

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
void SystemTray::probeStatusNotifierWatcher() {
    if (m_prefersInlineNotifications)
        return;

    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;

    m_statusNotifierWatcher = std::make_unique<QDBusServiceWatcher>(kStatusNotifierWatcherService,
                                                                    bus,
                                                                    QDBusServiceWatcher::WatchForRegistration |
                                                                        QDBusServiceWatcher::WatchForUnregistration);
    connect(m_statusNotifierWatcher.get(), &QDBusServiceWatcher::serviceRegistered, this, [this] {
        m_statusNotifierWatcherEventSeen = true;
        if (!m_statusNotifierWatcherRegistered) {
            m_statusNotifierWatcherRegistered = true;
            refreshVisuals(false);
        }
    });
    connect(m_statusNotifierWatcher.get(), &QDBusServiceWatcher::serviceUnregistered, this, [this] {
        m_statusNotifierWatcherEventSeen = true;
        if (m_statusNotifierWatcherRegistered) {
            m_statusNotifierWatcherRegistered = false;
            refreshVisuals(false);
        }
    });

    auto call = QDBusMessage::createMethodCall(kDBusService, kDBusPath, kDBusInterface, QStringLiteral("NameHasOwner"));
    call << kStatusNotifierWatcherService;
    auto* pending = new QDBusPendingCallWatcher(bus.asyncCall(call, kStatusNotifierProbeTimeoutMs), this);
    connect(pending, &QDBusPendingCallWatcher::finished, this, [this, pending] {
        pending->deleteLater();
        if (m_statusNotifierWatcherEventSeen)
            return;
        const auto reply = pending->reply();
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
            return;
        const bool registered = reply.arguments().constFirst().toBool();
        if (m_statusNotifierWatcherRegistered != registered) {
            m_statusNotifierWatcherRegistered = registered;
            refreshVisuals(false);
        }
    });
}
#endif

void SystemTray::retranslate() {
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_WASM)
    if (!m_menu)
        return;
    m_open->setText(tr("Open %1").arg(QGuiApplication::applicationDisplayName()));
    m_updates->setText(tr("Check for Updates…"));
    m_quit->setText(tr("Quit %1").arg(QGuiApplication::applicationDisplayName()));
    syncVoiceActions(false);
#endif
}

SystemTray::~SystemTray() {
    closeActive([](const ActiveNotification& entry) { return entry.kind == NotificationKind::Call; });
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_WASM)
    if (m_icon)
        m_icon->setContextMenu(nullptr);
#endif
}

void SystemTray::applyTheme(const QString& paletteId,
                            const QString& paletteBase,
                            const QVariantMap& appearanceValues,
                            const QVariantMap& catalog) {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_WASM)
    Q_UNUSED(paletteId);
    Q_UNUSED(paletteBase);
    Q_UNUSED(appearanceValues);
    Q_UNUSED(catalog);
#else
    if (!m_icon || !m_menu)
        return;
    const auto resolved = driscord::tray::resolveTrayPalette(paletteId, paletteBase, appearanceValues, catalog);
    if (m_visualsInitialized && resolved == m_palette)
        return;
    m_palette = resolved;
    refreshVisuals(true);
#endif
}

void SystemTray::refreshVisuals(bool paletteChanged) {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_WASM)
    Q_UNUSED(paletteChanged);
#else
    if (!m_icon || !m_menu)
        return;

    const auto voice = m_audio ? m_audio->voice() : VoiceMode::Active;
    auto badge = driscord::tray::TrayBadge::Online;
    if (voice == VoiceMode::Deafened)
        badge = driscord::tray::TrayBadge::Deafened;
    else if (voice != VoiceMode::Active)
        badge = driscord::tray::TrayBadge::Muted;
    else if (m_doNotDisturb)
        badge = driscord::tray::TrayBadge::DoNotDisturb;

#if defined(Q_OS_LINUX)
    const bool statusNotifierRegistered = m_statusNotifierWatcherRegistered;
#else
    const bool statusNotifierRegistered = false;
#endif
    const auto surfaceMode = detectMenuSurfaceMode(m_prefersInlineNotifications, statusNotifierRegistered);
    const QColor nativeFg =
        surfaceMode == driscord::tray::MenuSurfaceMode::StyledQtMenu ? QColor() : nativeMenuForeground();
    const bool firstRun = !m_visualsInitialized;
    const bool badgeChanged = firstRun || badge != m_lastBadge;
    const bool voiceChanged = firstRun || voice != m_lastVoice;
    const bool surfaceModeChanged = firstRun || surfaceMode != m_lastSurfaceMode;
    const bool nativeFgChanged = firstRun || nativeFg != m_lastNativeForeground;
    const bool actionColorsChanged = paletteChanged || nativeFgChanged || surfaceModeChanged;

    if (paletteChanged || badgeChanged) {
        const QIcon trayIcon = driscord::tray::renderTrayIcon(m_palette, badge);
        m_icon->setIcon(trayIcon);
        if (m_header)
            m_header->setIcon(trayIcon);
    }

    if (paletteChanged) {
        QPalette menuPalette = m_menu->palette();
        menuPalette.setColor(QPalette::Window, m_palette.menuBg);
        menuPalette.setColor(QPalette::Base, m_palette.menuBg);
        menuPalette.setColor(QPalette::WindowText, m_palette.menuText);
        menuPalette.setColor(QPalette::Text, m_palette.menuText);
        menuPalette.setColor(QPalette::ButtonText, m_palette.menuText);
        menuPalette.setColor(QPalette::Highlight, m_palette.menuHoverBg);
        menuPalette.setColor(QPalette::HighlightedText, m_palette.menuHoverText);
        menuPalette.setColor(QPalette::Disabled, QPalette::Text, m_palette.menuHeaderText);
        menuPalette.setColor(QPalette::Disabled, QPalette::WindowText, m_palette.menuHeaderText);
        m_menu->setPalette(menuPalette);
        m_menu->setStyleSheet(driscord::tray::buildMenuStyleSheet(m_palette));
    }

    if (actionColorsChanged) {
        if (m_open)
            m_open->setIcon(
                driscord::tray::renderActionIcon(driscord::tray::ActionGlyph::Open, m_palette, surfaceMode, nativeFg));
        if (m_updates)
            m_updates->setIcon(driscord::tray::renderActionIcon(driscord::tray::ActionGlyph::Updates,
                                                                m_palette,
                                                                surfaceMode,
                                                                nativeFg));
        if (m_quit)
            m_quit->setIcon(
                driscord::tray::renderActionIcon(driscord::tray::ActionGlyph::Quit, m_palette, surfaceMode, nativeFg));
    }
    if (actionColorsChanged || voiceChanged) {
        if (m_mute) {
            const auto micGlyph =
                voice != VoiceMode::Active ? driscord::tray::ActionGlyph::MicMuted : driscord::tray::ActionGlyph::MicOn;
            m_mute->setIcon(driscord::tray::renderActionIcon(micGlyph, m_palette, surfaceMode, nativeFg));
        }
        if (m_deafen) {
            const auto soundGlyph = voice == VoiceMode::Deafened ? driscord::tray::ActionGlyph::SoundDeafened
                                                                 : driscord::tray::ActionGlyph::SoundOn;
            m_deafen->setIcon(driscord::tray::renderActionIcon(soundGlyph, m_palette, surfaceMode, nativeFg));
        }
    }

    m_lastBadge = badge;
    m_lastSurfaceMode = surfaceMode;
    m_lastVoice = voice;
    m_lastNativeForeground = nativeFg;
    m_visualsInitialized = true;
#endif
}

void SystemTray::syncVoiceActions(bool updateVisuals) {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_WASM)
    Q_UNUSED(updateVisuals);
#else
    if (!m_mute || !m_deafen || !m_audio)
        return;
    const auto voice = m_audio->voice();
    m_mute->setText(voice != VoiceMode::Active ? tr("Unmute") : tr("Mute"));
    m_deafen->setText(voice == VoiceMode::Deafened ? tr("Undeafen") : tr("Deafen"));
    if (updateVisuals)
        refreshVisuals(false);
#endif
}

bool SystemTray::available() const { return m_icon != nullptr; }

bool SystemTray::prefersInlineNotifications() const { return m_prefersInlineNotifications; }

bool SystemTray::notifications() const { return m_notificationMode != NotificationMode::None; }

void SystemTray::setNotifications(bool notifications) {
    setNotificationMode(notifications ? NotificationMode::All : NotificationMode::None);
}

SystemTray::NotificationMode SystemTray::notificationMode() const { return m_notificationMode; }

void SystemTray::setNotificationMode(NotificationMode mode) {
    const auto setting = notificationModeSetting(mode);
    if (!setting)
        return;
    if (mode == m_notificationMode)
        return;
    m_notificationMode = mode;
    QSettings().setValue(kNotificationsModeKey, *setting);
    if (mode == NotificationMode::None) {
        const auto isMessage = [](const ActiveNotification& entry) {
            return entry.kind == NotificationKind::Direct || entry.kind == NotificationKind::Group ||
                   entry.kind == NotificationKind::Channel;
        };
        cancelPending(isMessage, CancelReason::Dismissed);
        closeActive(isMessage);
    }
    emit notificationModeChanged();
    emit notificationsChanged();
}

bool SystemTray::doNotDisturb() const { return m_doNotDisturb; }

void SystemTray::setDoNotDisturb(bool enabled) {
    if (enabled == m_doNotDisturb)
        return;
    m_doNotDisturb = enabled;
    if (enabled) {
        if (m_ring != Ring::Off) {
            m_ringingCall = 0;
            m_ring = Ring::Off;
            if (m_audio)
                m_audio->stopRinging();
        }
        const auto matchAll = [](const ActiveNotification&) { return true; };
        cancelPending(matchAll, CancelReason::Dismissed);
        closeActive(matchAll);
    }
    refreshVisuals(false);
    emit doNotDisturbChanged();
}

SystemTray::Corner SystemTray::corner() const { return m_corner; }

void SystemTray::setCorner(Corner corner) {
    if (corner == m_corner)
        return;
    m_corner = corner;
    QSettings().setValue(kCornerKey,
                         QString::fromLatin1(QMetaEnum::fromType<Corner>().valueToKey(static_cast<int>(corner))));
    emit cornerChanged();
}

bool SystemTray::messageNotification() {
    if (m_doNotDisturb)
        return false;
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#else
    if (m_audio)
        m_audio->playMessageSound();
    return true;
#endif
}

void SystemTray::setupDesktopNotifications() {
    if (!m_desktopNotifications)
        return;
    connect(m_desktopNotifications.get(),
            &DesktopNotificationsBackend::actionInvoked,
            this,
            &SystemTray::handleActionInvoked);
    connect(m_desktopNotifications.get(),
            &DesktopNotificationsBackend::activationTokenReceived,
            this,
            &SystemTray::handleActivationToken);
    connect(m_desktopNotifications.get(),
            &DesktopNotificationsBackend::closed,
            this,
            &SystemTray::handleNotificationClosed);
    connect(m_desktopNotifications.get(),
            &DesktopNotificationsBackend::serviceReset,
            this,
            &SystemTray::handleServiceReset);
}

void SystemTray::dispatchDesktopNotification(const DesktopNotification& notification,
                                             const ActiveNotification& entry,
                                             std::function<void()> fallback) {
    if (!m_desktopNotifications) {
        if (fallback)
            fallback();
        return;
    }

    const quint64 token = ++m_nextPendingToken;
    m_pendingNotifications.insert(
        token,
        PendingNotification{entry, m_serviceGeneration, notification.replacesId, CancelReason::None});

    QPointer<SystemTray> self(this);
    m_desktopNotifications->notify(
        token,
        notification,
        [self, token, fallback = std::move(fallback)](std::optional<quint32> id) mutable {
            if (!self)
                return;
            const auto it = self->m_pendingNotifications.find(token);
            if (it == self->m_pendingNotifications.end())
                return;
            const auto pending = it.value();
            self->m_pendingNotifications.erase(it);

            const bool sameServiceGeneration = pending.serviceGeneration == self->m_serviceGeneration;
            switch (pending.cancelReason) {
                case CancelReason::Dismissed:
                    if (sameServiceGeneration && id && *id != 0 && self->m_desktopNotifications)
                        self->m_desktopNotifications->close(*id);
                    return;
                case CancelReason::Superseded: {
                    if (!sameServiceGeneration || !id || *id == 0 || !self->m_desktopNotifications)
                        return;
                    const bool sharedCallId = pending.entry.kind == NotificationKind::Call &&
                                              (*id == pending.replacesId ||
                                               *id == self->m_callNotificationIds.value(pending.entry.callId, 0));
                    if (!sharedCallId)
                        self->m_desktopNotifications->close(*id);
                    return;
                }
                case CancelReason::None:
                    break;
            }
            if (id && *id != 0) {
                if (sameServiceGeneration)
                    self->trackActiveNotification(*id, pending.entry);
                return;
            }
            if (fallback)
                fallback();
        });
}

void SystemTray::cancelPending(const std::function<bool(const ActiveNotification&)>& predicate, CancelReason reason) {
    for (auto it = m_pendingNotifications.begin(); it != m_pendingNotifications.end();) {
        if (!predicate(it.value().entry)) {
            ++it;
            continue;
        }
        if (reason == CancelReason::Dismissed || it.value().cancelReason == CancelReason::None) {
            it.value().cancelReason = reason;
            if (m_desktopNotifications && m_desktopNotifications->cancelPending(it.key())) {
                it = m_pendingNotifications.erase(it);
                continue;
            }
        }
        ++it;
    }
}

void SystemTray::closeActive(const std::function<bool(const ActiveNotification&)>& predicate) {
    QList<quint32> idsToClose;
    for (auto it = m_activeNotifications.constBegin(); it != m_activeNotifications.constEnd(); ++it) {
        if (predicate(it.value()))
            idsToClose.append(it.key());
    }
    for (const quint32 id : idsToClose) {
        removeActiveNotification(id);
        if (m_desktopNotifications)
            m_desktopNotifications->close(id);
    }
}

void SystemTray::trackActiveNotification(quint32 id, const ActiveNotification& entry) {
    if (entry.kind == NotificationKind::Call) {
        const auto existing = m_callNotificationIds.find(entry.callId);
        if (existing != m_callNotificationIds.end() && existing.value() != id) {
            const quint32 oldId = existing.value();
            m_callNotificationIds.erase(existing);
            removeActiveNotification(oldId);
            if (m_desktopNotifications)
                m_desktopNotifications->close(oldId);
        }
        m_callNotificationIds.insert(entry.callId, id);
    }

    m_activeNotifications.insert(id, entry);
    m_activeOrder.removeAll(id);
    m_activeOrder.append(id);
    while (m_activeOrder.size() > kMaxTrackedNotifications) {
        qsizetype evictIndex = -1;
        for (qsizetype i = 0; i < m_activeOrder.size(); ++i) {
            const auto tracked = m_activeNotifications.constFind(m_activeOrder.at(i));
            if (tracked == m_activeNotifications.constEnd() || tracked.value().kind != NotificationKind::Call) {
                evictIndex = i;
                break;
            }
        }
        if (evictIndex < 0)
            break;
        const quint32 oldestId = m_activeOrder.takeAt(evictIndex);
        removeActiveNotification(oldestId);
        if (m_desktopNotifications)
            m_desktopNotifications->close(oldestId);
    }
}

void SystemTray::removeActiveNotification(quint32 id) {
    const auto it = m_activeNotifications.find(id);
    if (it != m_activeNotifications.end()) {
        if (it.value().kind == NotificationKind::Call && m_callNotificationIds.value(it.value().callId, 0) == id)
            m_callNotificationIds.remove(it.value().callId);
        m_activeNotifications.erase(it);
    }
    m_activeOrder.removeAll(id);
    m_activationTokens.remove(id);
    m_activationTokenOrder.removeAll(id);
}

void SystemTray::handleActivationToken(quint32 id, const QString& token) {
    if (id == 0 || token.isEmpty())
        return;
    m_activationTokens.insert(id, token);
    m_activationTokenOrder.removeAll(id);
    m_activationTokenOrder.append(id);
    while (m_activationTokenOrder.size() > kMaxTrackedNotifications) {
        const quint32 oldestId = m_activationTokenOrder.takeFirst();
        m_activationTokens.remove(oldestId);
    }
}

void SystemTray::handleActionInvoked(quint32 id, const QString& actionKey) {
    if (actionKey != QLatin1String("default"))
        return;
    const auto it = m_activeNotifications.constFind(id);
    if (it == m_activeNotifications.constEnd())
        return;

    const auto entry = it.value();
    const auto token = m_activationTokens.take(id);
    m_activationTokenOrder.removeAll(id);

    std::optional<QByteArray> previousToken;
    if (!token.isEmpty()) {
        if (qEnvironmentVariableIsSet("XDG_ACTIVATION_TOKEN"))
            previousToken = qgetenv("XDG_ACTIVATION_TOKEN");
        qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
    }
    const auto restoreToken = qScopeGuard([&token, &previousToken] {
        if (token.isEmpty())
            return;
        if (previousToken)
            qputenv("XDG_ACTIVATION_TOKEN", *previousToken);
        else
            qunsetenv("XDG_ACTIVATION_TOKEN");
    });

    switch (entry.kind) {
        case NotificationKind::Direct:
        case NotificationKind::Poke:
            openDirect(entry.userId);
            return;
        case NotificationKind::Group:
            openGroup(entry.conversationId);
            return;
        case NotificationKind::Channel:
            openChannel(entry.serverId, entry.channelId);
            return;
        case NotificationKind::Call:
            openCall();
            return;
    }
    LOG_ERROR() << "[tray] unknown notification kind " << static_cast<int>(entry.kind);
}

void SystemTray::handleNotificationClosed(quint32 id, quint32 reason) {
    Q_UNUSED(reason);
    removeActiveNotification(id);
}

void SystemTray::handleServiceReset() {
    ++m_serviceGeneration;
    m_activeNotifications.clear();
    m_activeOrder.clear();
    m_activationTokens.clear();
    m_activationTokenOrder.clear();
    m_callNotificationIds.clear();
}

void SystemTray::clearNotifications() {
    if (m_ring != Ring::Off) {
        m_ringingCall = 0;
        m_ring = Ring::Off;
        if (m_audio)
            m_audio->stopRinging();
    }
    const auto matchAll = [](const ActiveNotification&) { return true; };
    cancelPending(matchAll, CancelReason::Dismissed);
    closeActive(matchAll);
    emit notificationsCleared();
}

void SystemTray::showDirect(int userId, const QString& title, const QString& text, const QString& avatarUrl) {
    if (!messageNotification())
        return;
    DesktopNotification notification;
    notification.summary = title;
    notification.body = text;
    notification.category = QStringLiteral("im.received");
    notification.actionLabel = tr("Open");

    ActiveNotification entry;
    entry.kind = NotificationKind::Direct;
    entry.userId = userId;

    dispatchDesktopNotification(notification, entry, [this, userId, title, text, avatarUrl] {
        emit directShown(userId, title, text, avatarUrl);
    });
}

void SystemTray::showGroup(int conversationId, const QString& title, const QString& text, const QString& avatarUrl) {
    if (!messageNotification())
        return;
    DesktopNotification notification;
    notification.summary = title;
    notification.body = text;
    notification.category = QStringLiteral("im.received");
    notification.actionLabel = tr("Open");

    ActiveNotification entry;
    entry.kind = NotificationKind::Group;
    entry.conversationId = conversationId;

    dispatchDesktopNotification(notification, entry, [this, conversationId, title, text, avatarUrl] {
        emit groupShown(conversationId, title, text, avatarUrl);
    });
}

void SystemTray::openDirect(int userId) {
    emit showRequested();
    emit directRequested(userId);
}

void SystemTray::showCall(int callId, const QString& title, int durationMs) {
    if (m_doNotDisturb)
        return;
    m_ringingCall = callId;
    m_ring = Ring::Incoming;
    if (m_audio)
        m_audio->startRinging(durationMs);

    cancelPending(
        [callId](const ActiveNotification& entry) {
            return entry.kind == NotificationKind::Call && entry.callId == callId;
        },
        CancelReason::Superseded);

    DesktopNotification notification;
    notification.summary = title;
    notification.body = tr("Incoming call");
    notification.category = QStringLiteral("call.incoming");
    notification.actionLabel = tr("Open");
    notification.replacesId = m_callNotificationIds.value(callId, 0);
    notification.timeoutMs = durationMs > 0 ? durationMs : 0;
    notification.urgency = DesktopNotification::Urgency::Critical;
    notification.transient = true;

    ActiveNotification entry;
    entry.kind = NotificationKind::Call;
    entry.callId = callId;

    dispatchDesktopNotification(notification, entry, [this, callId, title, durationMs] {
        emit callShown(callId, title, durationMs);
    });
}

void SystemTray::showOutgoingCall(int callId, int durationMs) {
    if (m_doNotDisturb || m_ring == Ring::Incoming)
        return;
    m_ringingCall = callId;
    m_ring = Ring::Outgoing;
    if (m_audio)
        m_audio->startOutgoingRinging(durationMs);
}

void SystemTray::stopCall(int callId) {
    emit callStopped(callId);
    cancelPending(
        [callId](const ActiveNotification& entry) {
            return entry.kind == NotificationKind::Call && entry.callId == callId;
        },
        CancelReason::Dismissed);
    closeActive([callId](const ActiveNotification& entry) {
        return entry.kind == NotificationKind::Call && entry.callId == callId;
    });

    if (m_ringingCall != callId)
        return;
    m_ringingCall = 0;
    m_ring = Ring::Off;
    if (m_audio)
        m_audio->stopRinging();
}

void SystemTray::openGroup(int conversationId) {
    emit showRequested();
    emit groupRequested(conversationId);
}

void SystemTray::openCall() { emit showRequested(); }

void SystemTray::showChannel(int serverId, int channelId, const QString& title, const QString& text) {
    if (!messageNotification())
        return;
    DesktopNotification notification;
    notification.summary = title;
    notification.body = text;
    notification.category = QStringLiteral("im.received");
    notification.actionLabel = tr("Open");

    ActiveNotification entry;
    entry.kind = NotificationKind::Channel;
    entry.serverId = serverId;
    entry.channelId = channelId;

    dispatchDesktopNotification(notification, entry, [this, serverId, channelId, title, text] {
        emit channelShown(serverId, channelId, title, text);
    });
}

void SystemTray::openChannel(int serverId, int channelId) {
    emit showRequested();
    emit channelRequested(serverId, channelId);
}

void SystemTray::showPoke(int userId, const QString& sender, const QString& text, const QString& avatarUrl) {
    if (m_doNotDisturb)
        return;
    const auto title = tr("%1 poked you").arg(sender);
    const auto body = text.isEmpty() ? tr("Poke!") : text;
    if (m_audio)
        m_audio->playMessageSound();

    DesktopNotification notification;
    notification.summary = title;
    notification.body = body;
    notification.category = QStringLiteral("im.received");
    notification.actionLabel = tr("Open");

    ActiveNotification entry;
    entry.kind = NotificationKind::Poke;
    entry.userId = userId;

    dispatchDesktopNotification(notification, entry, [this, userId, title, body, avatarUrl] {
        emit pokeShown(userId, title, body, avatarUrl);
    });
}

QRect SystemTray::workArea(QWindow* window) {
    const auto* screen = window && window->screen() ? window->screen() : QGuiApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect();
}
