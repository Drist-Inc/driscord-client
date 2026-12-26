#pragma once

#include "api/spaces/scene/movement.hpp"
#include "api/spaces/scene/scene.hpp"
#include "data/RecordModel.h"
#include <QColor>
#include <QObject>
#include <QPointF>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <memory>
#include <optional>

class SpaceAvatars;
Q_MOC_INCLUDE("spaces/SpaceAvatars.h")
class SpaceCanvas;
Q_MOC_INCLUDE("spaces/SpaceCanvas.h")
class SpaceEditSession;
Q_MOC_INCLUDE("spaces/SpaceEditSession.h")

class SpacesScene : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SpaceScene)
    QML_UNCREATABLE("Owned by a Spaces session")
    Q_PROPERTY(SpaceCanvas* canvas READ canvas CONSTANT)
    Q_PROPERTY(SpaceEditSession* editor READ editor CONSTANT)
    Q_PROPERTY(SpaceAvatars* avatars READ avatars CONSTANT)
    Q_PROPERTY(int movementMode READ movementMode WRITE setMovementMode NOTIFY movementModeChanged)
    Q_PROPERTY(QStringList movementModes READ movementModes NOTIFY translationsChanged)
    Q_PROPERTY(bool autoJoinVoice READ autoJoinVoice WRITE setAutoJoinVoice NOTIFY autoJoinVoiceChanged)
    Q_PROPERTY(bool monitorPlaybackEnabled READ monitorPlaybackEnabled WRITE setMonitorPlaybackEnabled NOTIFY
                   monitorPlaybackEnabledChanged)
    Q_PROPERTY(bool moving READ moving NOTIFY movementChanged)
    Q_PROPERTY(bool live READ live NOTIFY changed)
    Q_PROPERTY(int serverId READ serverId NOTIFY changed)
    Q_PROPERTY(int channelId READ channelId NOTIFY changed)
    Q_PROPERTY(QVariantList members READ members NOTIFY presenceChanged)
    Q_PROPERTY(QVariantList voiceRooms READ voiceRooms NOTIFY presenceChanged)
    Q_PROPERTY(int selfVoice READ selfVoice NOTIFY presenceChanged)
    Q_PROPERTY(bool selfSpeaking READ selfSpeaking NOTIFY speakingChanged)
    Q_PROPERTY(QVariantMap speakingUsers READ speakingUsers NOTIFY speakingChanged)
    Q_PROPERTY(bool selfStreaming READ selfStreaming NOTIFY presenceChanged)
    Q_PROPERTY(int selfUserId READ selfUserId NOTIFY presenceChanged)
public:
    SpaceCanvas* canvas() const { return m_canvas.get(); }
    SpaceEditSession* editor() const { return m_edits.get(); }
    SpaceAvatars* avatars() const { return m_avatars.get(); }

    static QString translatedMessage(std::string_view message);
    int movementMode() const;
    void setMovementMode(int mode);
    QStringList movementModes() const;
    bool autoJoinVoice() const;
    void setAutoJoinVoice(bool enabled);
    bool monitorPlaybackEnabled() const;
    void setMonitorPlaybackEnabled(bool enabled);
    bool moving() const;
    void setLiveMovementTarget(std::optional<driscord::spaces::Cell> target);
    Q_INVOKABLE void stopMovement();
    bool live() const;
    int serverId() const;
    int channelId() const;
    QVariantList members() const;
    QVariantList voiceRooms() const;
    QString currentRoom() const;
    QString voiceTarget() const;
    Q_INVOKABLE void moveToRoom(int room, bool joinVoice = false);
    int selfVoice() const;
    bool selfSpeaking() const;
    QVariantMap speakingUsers() const;
    bool selfStreaming() const;
    int selfUserId() const;
    void setLivePlace(int server, int channel);
    void setLiveMembers(QVariantList members, int selfVoice);
    void configureLive(const QString& name, bool canEdit, bool canManageRooms = false);
    void setLiveOccupants(QVariantList occupants, driscord::spaces::Cell self, std::optional<int> room = std::nullopt);
    void clearLive();
    explicit SpacesScene(QObject* parent = nullptr, bool restore = true);
    ~SpacesScene() override;
    void restoreMovementPreference();
    void retranslate();
    Q_INVOKABLE void returnToSpawn();

signals:
    void translationsChanged();
    void movementModeChanged();
    void autoJoinVoiceChanged();
    void monitorPlaybackEnabledChanged();
    void movementChanged();
    void movementStopped();
    void changed();
    void presenceChanged();
    void speakingChanged();
    void moveRequested(int x, int y, int floor, int voiceRoom);

private:
    std::unique_ptr<SpaceAvatars> m_avatars;
    std::unique_ptr<SpaceCanvas> m_canvas;
    std::unique_ptr<SpaceEditSession> m_edits;
    void notifyGeometryChanged();
    void notifyLayoutChanged(bool presence, bool resources);
    void notifyCanvasViewChanged();
    void clearMovement();
    void advanceLocalMovement();
    bool m_persistMovement = false;
    bool m_autoJoinVoice = true;
    bool m_monitorPlaybackEnabled = true;
    driscord::spaces::Navigator m_navigator;
    bool m_liveMoving = false;
    int m_serverId = 0, m_channelId = 0, m_selfVoice = 0;
    QVariantList m_members;
    QVariantMap m_speakingUsers;
    std::optional<int> m_selfRoom;
    driscord::spaces::Scene& scene();
    const driscord::spaces::Scene& scene() const;
};
