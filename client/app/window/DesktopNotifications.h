#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <functional>
#include <memory>
#include <optional>

struct DesktopNotification {
    enum class Urgency : quint8
    {
        Low = 0,
        Normal = 1,
        Critical = 2,
    };

    QString summary;
    QString body;
    QString category;
    QString actionLabel;
    quint32 replacesId = 0;
    int timeoutMs = -1;
    Urgency urgency = Urgency::Normal;
    bool transient = false;
    bool suppressSound = true;
};

class DesktopNotificationsBackend : public QObject {
    Q_OBJECT
public:
    using NotifyCallback = std::function<void(std::optional<quint32>)>;

    explicit DesktopNotificationsBackend(QObject* parent = nullptr)
        : QObject(parent) {}
    ~DesktopNotificationsBackend() override = default;

    virtual void notify(quint64 token, const DesktopNotification& notification, NotifyCallback callback) = 0;
    virtual bool cancelPending(quint64 token) {
        Q_UNUSED(token);
        return false;
    }
    virtual void close(quint32 id) = 0;

signals:
    void actionInvoked(quint32 id, const QString& actionKey);
    void activationTokenReceived(quint32 id, const QString& token);
    void closed(quint32 id, quint32 reason);
    void serviceReset();

protected slots:
    void emitActionInvoked(quint32 id, const QString& actionKey) { emit actionInvoked(id, actionKey); }
    void emitActivationTokenReceived(quint32 id, const QString& token) { emit activationTokenReceived(id, token); }
    void emitClosed(quint32 id, quint32 reason) { emit closed(id, reason); }
    void emitServiceReset() { emit serviceReset(); }
};

namespace desktop_notifications {
    [[nodiscard]] bool isWaylandPlatform();
    [[nodiscard]] QString normalizedDesktopEntry(const QString& desktopFileName);
    [[nodiscard]] QString formatBody(const QString& text, bool supportsBodyMarkup);
    [[nodiscard]] QStringList buildActions(const DesktopNotification& notification, bool supportsActions);
    [[nodiscard]] QVariantMap buildHints(const DesktopNotification& notification, const QString& desktopEntry);
    [[nodiscard]] std::unique_ptr<DesktopNotificationsBackend> createWaylandBackend(QObject* parent = nullptr);
} // namespace desktop_notifications
