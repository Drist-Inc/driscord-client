#pragma once
#include "calls/VoiceMode.h"
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_WASM)
#include "window/TrayStyle.h"
#endif
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QVariantMap>
#include <QWindow>
#include <QtQml/qqmlregistration.h>
#include <functional>
#include <memory>

class AudioEngine;
class DesktopNotificationsBackend;
class QAction;
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
class QDBusServiceWatcher;
#endif
class QMenu;
class QSystemTrayIcon;
class UpdateManager;
struct DesktopNotification;

class SystemTray : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Tray)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool prefersInlineNotifications READ prefersInlineNotifications CONSTANT)
    Q_PROPERTY(bool notifications READ notifications WRITE setNotifications NOTIFY notificationsChanged)
    Q_PROPERTY(NotificationMode notificationMode READ notificationMode WRITE setNotificationMode NOTIFY
                   notificationModeChanged)
    Q_PROPERTY(Corner corner READ corner WRITE setCorner NOTIFY cornerChanged)
    Q_PROPERTY(bool doNotDisturb READ doNotDisturb WRITE setDoNotDisturb NOTIFY doNotDisturbChanged)
public:
    enum class NotificationMode
    {
        All,
        Mentions,
        None,
    };
    Q_ENUM(NotificationMode)

    enum class Corner
    {
        TopLeft,
        TopRight,
        BottomLeft,
        BottomRight,
    };
    Q_ENUM(Corner)

    SystemTray(AudioEngine* audio, UpdateManager* updates, QObject* parent = nullptr);
    SystemTray(AudioEngine* audio,
               UpdateManager* updates,
               std::unique_ptr<DesktopNotificationsBackend> desktopNotifications,
               bool prefersInlineNotifications,
               QObject* parent = nullptr);
    ~SystemTray() override;

    void retranslate();
    void applyTheme(const QString& paletteId,
                    const QString& paletteBase,
                    const QVariantMap& appearanceValues,
                    const QVariantMap& catalog);
    bool available() const;
    bool prefersInlineNotifications() const;
    bool notifications() const;
    void setNotifications(bool notifications);
    NotificationMode notificationMode() const;
    void setNotificationMode(NotificationMode mode);
    bool doNotDisturb() const;
    void setDoNotDisturb(bool enabled);
    Corner corner() const;
    void setCorner(Corner corner);
    void showDirect(int userId, const QString& title, const QString& text, const QString& avatarUrl);
    void showGroup(int conversationId, const QString& title, const QString& text, const QString& avatarUrl);
    void showChannel(int serverId, int channelId, const QString& title, const QString& text);
    void showPoke(int userId, const QString& sender, const QString& text, const QString& avatarUrl);
    void showCall(int callId, const QString& title, int durationMs);
    void showOutgoingCall(int callId, int durationMs);
    void stopCall(int callId);
    void clearNotifications();
    Q_INVOKABLE void openDirect(int userId);
    Q_INVOKABLE void openGroup(int conversationId);
    Q_INVOKABLE void openChannel(int serverId, int channelId);
    Q_INVOKABLE void openCall();
    Q_INVOKABLE static QRect workArea(QWindow* window);

signals:
    void showRequested();
    void updatesRequested();
    void directRequested(int userId);
    void groupRequested(int conversationId);
    void channelRequested(int serverId, int channelId);
    void directShown(int userId, const QString& title, const QString& text, const QString& avatarUrl);
    void groupShown(int conversationId, const QString& title, const QString& text, const QString& avatarUrl);
    void channelShown(int serverId, int channelId, const QString& title, const QString& text);
    void pokeShown(int userId, const QString& title, const QString& text, const QString& avatarUrl);
    void callShown(int callId, const QString& title, int durationMs);
    void callStopped(int callId);
    void notificationsCleared();
    void notificationsChanged();
    void notificationModeChanged();
    void doNotDisturbChanged();
    void cornerChanged();

private:
    enum class Ring
    {
        Off,
        Incoming,
        Outgoing,
    };

    enum class NotificationKind
    {
        Direct,
        Group,
        Channel,
        Poke,
        Call,
    };

    struct ActiveNotification {
        NotificationKind kind = NotificationKind::Direct;
        int userId = 0;
        int conversationId = 0;
        int serverId = 0;
        int channelId = 0;
        int callId = 0;
    };

    enum class CancelReason
    {
        None,
        Superseded,
        Dismissed,
    };

    struct PendingNotification {
        ActiveNotification entry;
        quint64 serviceGeneration = 0;
        quint32 replacesId = 0;
        CancelReason cancelReason = CancelReason::None;
    };

    void syncVoiceActions(bool updateVisuals = true);
    void refreshVisuals(bool paletteChanged);
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    void probeStatusNotifierWatcher();
#endif
    bool messageNotification();
    void setupDesktopNotifications();
    void dispatchDesktopNotification(const DesktopNotification& notification,
                                     const ActiveNotification& entry,
                                     std::function<void()> fallback);
    void cancelPending(const std::function<bool(const ActiveNotification&)>& predicate, CancelReason reason);
    void closeActive(const std::function<bool(const ActiveNotification&)>& predicate);
    void trackActiveNotification(quint32 id, const ActiveNotification& entry);
    void removeActiveNotification(quint32 id);
    void handleActionInvoked(quint32 id, const QString& actionKey);
    void handleActivationToken(quint32 id, const QString& token);
    void handleNotificationClosed(quint32 id, quint32 reason);
    void handleServiceReset();

    QPointer<AudioEngine> m_audio;
    std::unique_ptr<QMenu> m_menu;
    std::unique_ptr<DesktopNotificationsBackend> m_desktopNotifications;
    QSystemTrayIcon* m_icon = nullptr;
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(Q_OS_WASM)
    QAction* m_header = nullptr;
    QAction* m_open = nullptr;
    QAction* m_mute = nullptr;
    QAction* m_deafen = nullptr;
    QAction* m_updates = nullptr;
    QAction* m_quit = nullptr;
    driscord::tray::TrayPalette m_palette = driscord::tray::resolveTrayPalette({}, {}, {}, {});
    driscord::tray::TrayBadge m_lastBadge = driscord::tray::TrayBadge::Online;
    driscord::tray::MenuSurfaceMode m_lastSurfaceMode = driscord::tray::MenuSurfaceMode::StyledQtMenu;
    VoiceMode::Value m_lastVoice = VoiceMode::Active;
    QColor m_lastNativeForeground;
    bool m_visualsInitialized = false;
#if defined(Q_OS_LINUX)
    std::unique_ptr<QDBusServiceWatcher> m_statusNotifierWatcher;
    bool m_statusNotifierWatcherRegistered = false;
    bool m_statusNotifierWatcherEventSeen = false;
#endif
#endif
    NotificationMode m_notificationMode;
    Corner m_corner;
    QHash<quint32, ActiveNotification> m_activeNotifications;
    QList<quint32> m_activeOrder;
    QHash<quint32, QString> m_activationTokens;
    QList<quint32> m_activationTokenOrder;
    QHash<int, quint32> m_callNotificationIds;
    QHash<quint64, PendingNotification> m_pendingNotifications;
    quint64 m_nextPendingToken = 0;
    quint64 m_serviceGeneration = 0;
    int m_ringingCall = 0;
    Ring m_ring = Ring::Off;
    bool m_doNotDisturb = false;
    bool m_prefersInlineNotifications = false;
};
