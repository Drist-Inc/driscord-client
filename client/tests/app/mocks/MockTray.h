#pragma once

#include <QGuiApplication>
#include <QObject>
#include <QRect>
#include <QScreen>
#include <QWindow>

class MockTray final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool prefersInlineNotifications READ prefersInlineNotifications WRITE setPrefersInlineNotifications
                   NOTIFY prefersInlineNotificationsChanged)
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

    bool available() const { return false; }
    bool prefersInlineNotifications() const { return m_prefersInlineNotifications; }
    void setPrefersInlineNotifications(bool enabled) {
        if (m_prefersInlineNotifications == enabled)
            return;
        m_prefersInlineNotifications = enabled;
        emit prefersInlineNotificationsChanged();
    }
    bool doNotDisturb() const { return m_doNotDisturb; }
    void setDoNotDisturb(bool enabled) {
        if (m_doNotDisturb == enabled)
            return;
        m_doNotDisturb = enabled;
        emit doNotDisturbChanged();
    }
    bool notifications() const { return m_notificationMode != NotificationMode::None; }
    void setNotifications(bool notifications) {
        setNotificationMode(notifications ? NotificationMode::All : NotificationMode::None);
    }
    NotificationMode notificationMode() const { return m_notificationMode; }
    void setNotificationMode(NotificationMode mode) {
        if (m_notificationMode == mode)
            return;
        m_notificationMode = mode;
        emit notificationModeChanged();
        emit notificationsChanged();
    }
    Corner corner() const { return m_corner; }
    void setCorner(Corner corner) {
        m_corner = corner;
        emit cornerChanged();
    }
    Q_INVOKABLE void openDirect(int userId) { emit directRequested(userId); }
    Q_INVOKABLE void openGroup(int conversationId) { emit groupRequested(conversationId); }
    Q_INVOKABLE void openCall() { emit showRequested(); }
    Q_INVOKABLE void openChannel(int serverId, int channelId) {
        emit showRequested();
        emit channelRequested(serverId, channelId);
    }
    Q_INVOKABLE static QRect workArea(QWindow* window) {
        const auto* screen = window && window->screen() ? window->screen() : QGuiApplication::primaryScreen();
        return screen ? screen->availableGeometry() : QRect();
    }
    void reset() {
        setPrefersInlineNotifications(false);
        setNotificationMode(NotificationMode::All);
        setCorner(Corner::BottomRight);
        setDoNotDisturb(false);
    }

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
    void cornerChanged();
    void doNotDisturbChanged();
    void prefersInlineNotificationsChanged();

private:
    NotificationMode m_notificationMode = NotificationMode::All;
    Corner m_corner = Corner::BottomRight;
    bool m_doNotDisturb = false;
    bool m_prefersInlineNotifications = false;
};
