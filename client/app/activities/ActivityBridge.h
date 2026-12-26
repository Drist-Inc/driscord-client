#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include <cstdint>

class ActivitySession;

class ActivityBridge final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The activity host owns its scoped bridge")
public:
    ActivityBridge(ActivitySession* owner, std::uint64_t generation, QObject* parent = nullptr);

    void setNavigation(const QString& navigation, const QString& origin);
    void disarm();
    void publish(const QString& message);
    Q_INVOKABLE void relay(const QString& navigation, const QString& origin, const QString& message);

signals:
    void message(const QString& message);

private:
    QPointer<ActivitySession> m_owner;
    const std::uint64_t m_generation;
    QString m_navigation;
    QString m_origin;
};
