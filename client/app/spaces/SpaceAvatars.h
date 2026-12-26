#pragma once

#include "api/spaces/render/walls.hpp"
#include "api/spaces/scene/movement.hpp"
#include <QHash>
#include <QPointF>
#include <QSizeF>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <functional>
#include <map>

class SpaceAvatars : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SpaceAvatars)
    QML_UNCREATABLE("Owned by SpaceScene")
    Q_PROPERTY(double animationTime READ animationTime NOTIFY changed)
    Q_PROPERTY(bool avatarMoving READ avatarMoving NOTIFY changed)
    Q_PROPERTY(double avatarVisualFloor READ avatarVisualFloor NOTIFY changed)
    Q_PROPERTY(int avatarFloor READ avatarFloor NOTIFY presenceChanged)
    Q_PROPERTY(QVariantList occupants READ occupants NOTIFY presenceChanged)
    Q_PROPERTY(QString selfName READ selfName NOTIFY textChanged)
    Q_PROPERTY(QUrl selfAvatar READ selfAvatar NOTIFY presenceChanged)
    Q_PROPERTY(QPointF avatarPosition READ avatarPosition NOTIFY changed)
    Q_PROPERTY(double avatarDepth READ avatarDepth NOTIFY changed)
    Q_PROPERTY(QSizeF avatarSize READ avatarSize CONSTANT)
public:
    using ProjectionSource = std::function<driscord::spaces::render::SpaceProjection()>;
    SpaceAvatars(std::function<bool()> advancePreview, ProjectionSource view);

    QPointF avatarPosition() const;
    double avatarDepth() const;
    int avatarFloor() const;
    double avatarVisualFloor() const;
    QVariantList occupants() const;
    Q_INVOKABLE QVariantMap memberFrame(int userId) const;
    QString selfName() const;
    QUrl selfAvatar() const;
    void setLiveIdentity(const QString& name, const QUrl& avatar);
    static QSizeF avatarSize();
    double animationTime() const;
    void startClock();
    void stopClockIfIdle(bool navigating = false);
    bool hasMotions() const { return !m_motions.empty(); }
    void invalidateOccupantsCache();
    void clearMotion();
    void clearOccupants();
    void reset();
    void animateMovement(const driscord::spaces::Motion& motion);
    bool avatarMoving() const;
    bool updateOccupants(QVariantList values, driscord::spaces::Cell self, bool positionOrRoomChanged);
    QVariantList occupants(const driscord::spaces::render::SpaceProjection& view) const;
    QVariantMap memberFrame(int userId, const driscord::spaces::render::SpaceProjection& view) const;
    driscord::spaces::AvatarFrame
    frame(driscord::spaces::Cell cell, std::int64_t user, const driscord::spaces::render::SpaceProjection& view) const;

    void setWallTarget(std::optional<driscord::spaces::Cell> target);
    std::vector<driscord::spaces::Cell> wallObservers(const driscord::spaces::Scene& scene) const;
    std::vector<driscord::spaces::Cell> occupiedCells() const;

signals:
    void changed();
    void wallObserversChanged();
    void presenceChanged();
    void textChanged();
    void identityChanged();

private:
    driscord::spaces::AvatarFrame selfFrame() const;
    std::optional<driscord::spaces::Cell> motionDestination(std::int64_t user) const;

    ProjectionSource m_view;
    QString m_selfName;
    QUrl m_selfAvatar;
    QTimer m_clock;
    // Sample all delegates, including popups created between ticks, at the same instant.
    driscord::spaces::MovementClock::time_point m_frameTime = driscord::spaces::MovementClock::now();
    std::optional<driscord::spaces::Cell> m_wallTarget;
    std::map<std::int64_t, driscord::spaces::MotionAnimation> m_motions;
    QHash<int, QVariantMap> m_people;
    QVariantList m_occupants;
    mutable bool m_occupantsDirty = true;
    mutable driscord::spaces::Facing m_cachedCamera = driscord::spaces::Facing::NorthEast;
    mutable int m_cachedViewedFloor = 0;
    mutable double m_cachedViewedFloorOffset = 0;
    mutable QVariantList m_cachedOccupants;
};
