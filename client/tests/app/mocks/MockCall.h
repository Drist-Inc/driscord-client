#pragma once
#include "call/peer_sound.hpp"

#include "app/QmlEnums.h"
#include "call/enums.hpp"
#include "call/policy/focus.hpp"
#include "calls/Participants.h"
#include "calls/StreamStatsSource.h"
#include "calls/Tiles.h"
#include "calls/VoiceMode.h"
#include "utils/match.hpp"

#include <QDebug>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

class MockCall final
    : public QObject
    , public StreamStatsSource {
    Q_OBJECT
    Q_INTERFACES(StreamStatsSource)
    Q_PROPERTY(int serverId READ serverId CONSTANT)
    Q_PROPERTY(int channelId READ channelId CONSTANT)
    Q_PROPERTY(int spaceChannelId MEMBER spaceChannelId_ NOTIFY stateChanged)
    Q_PROPERTY(int spaceRoomId MEMBER spaceRoomId_ NOTIFY stateChanged)
    Q_PROPERTY(bool privateCall MEMBER privateCall_ NOTIFY invitationChanged)
    Q_PROPERTY(int conversationId MEMBER conversationId_ NOTIFY invitationChanged)
    Q_PROPERTY(bool ringing MEMBER ringing_ NOTIFY invitationChanged)
    Q_PROPERTY(QString serverName MEMBER serverName_ NOTIFY namesChanged)
    Q_PROPERTY(QString channelName MEMBER channelName_ NOTIFY namesChanged)
    Q_PROPERTY(State state MEMBER state_ NOTIFY stateChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(bool canSpeak MEMBER canSpeak_ NOTIFY permissionsChanged)
    Q_PROPERTY(bool canVideo MEMBER canVideo_ NOTIFY permissionsChanged)
    Q_PROPERTY(bool canStream MEMBER canStream_ NOTIFY permissionsChanged)
    Q_PROPERTY(int streamMaxHeight MEMBER streamMaxHeight_ NOTIFY mediaChanged)
    Q_PROPERTY(int streamMaxFps MEMBER streamMaxFps_ NOTIFY mediaChanged)
    Q_PROPERTY(double roomStartedAtMs MEMBER roomStartedAtMs_ NOTIFY stateChanged)
    Q_PROPERTY(Participants* participants READ participants CONSTANT)
    Q_PROPERTY(Tiles* tiles READ tiles CONSTANT)
    Q_PROPERTY(QVariantMap stats READ stats NOTIFY statsChanged)
    Q_PROPERTY(QString focusKey READ focusKey NOTIFY focusChanged)
    Q_PROPERTY(bool focusEnded READ focusEnded NOTIFY focusChanged)
    Q_PROPERTY(QString pictureInPictureKey READ pictureInPictureKey WRITE setPictureInPictureKey NOTIFY
                   pictureInPictureChanged)
    Q_PROPERTY(int joinStreamCalls MEMBER joinStreamCalls_ NOTIFY callsChanged)
    Q_PROPERTY(int watchAlongsideCalls MEMBER watchAlongsideCalls_ NOTIFY callsChanged)
    Q_PROPERTY(int leaveStreamCalls MEMBER leaveStreamCalls_ NOTIFY callsChanged)

public:
    enum class State
    {
        Connecting,
        Connected,
        Reconnecting,
        Ended,
    };
    Q_ENUM(State)

    MockCall(int serverId, int channelId, QObject* parent);

    int serverId() const;
    int channelId() const;
    bool privateCall() const;
    int conversationId() const;
    bool ringing() const;
    bool connected() const;
    double roomStartedAtMs() const;
    Participants* participants();
    Tiles* tiles();
    QVariantMap stats() const;
    QString focusKey() const;
    bool focusEnded() const;
    QString pictureInPictureKey() const;
    void setPictureInPictureKey(const QString& key);

    Q_INVOKABLE void toggleFocus(QmlTileKind::Value kind, const QString& key);
    Q_INVOKABLE void clearFocus();
    Q_INVOKABLE void setRestoreStreamFocus(bool enabled);
    Q_INVOKABLE QVariantMap tileViewport(QObject* tile) const;
    Q_INVOKABLE void setTileViewport(QObject* tile, QmlTileKind::Value kind, const QString& key, int width, int height);

    Q_INVOKABLE void joinStream(const QString& key);
    Q_INVOKABLE void watchAlongside(const QString& key);
    Q_INVOKABLE void leaveStream(const QString& key);
    Q_INVOKABLE void leaveStreams();
    Q_INVOKABLE void openStream(const QString& key);
    Q_INVOKABLE void setStreamPreview(QObject* owner, const QString& key);
    Q_INVOKABLE void acquireVideoSurface(QObject* owner, const QString& key);
    Q_INVOKABLE void releaseVideoSurface(QObject* owner);
    Q_INVOKABLE QString videoSurface(QObject* owner) const;
    Q_INVOKABLE int videoSurfaceCount() const;
    Q_INVOKABLE QString streamPreview(QObject* owner) const;
    Q_INVOKABLE int streamPreviewCount() const;
    Q_INVOKABLE float peerVolume(const QString& key) const;
    Q_INVOKABLE void setPeerVolume(const QString& key, float volume);
    Q_INVOKABLE bool peerMuted(const QString& key) const;
    Q_INVOKABLE void setPeerMuted(const QString& key, bool muted);
    Q_INVOKABLE bool peerVideoDisabled(const QString& key) const;
    Q_INVOKABLE void setPeerVideoDisabled(const QString& key, bool disabled);
    Q_INVOKABLE float streamVolume(const QString& key) const;
    Q_INVOKABLE void setStreamVolume(const QString& key, float volume);
    Q_INVOKABLE bool streamMuted(const QString& key) const;
    Q_INVOKABLE void setStreamMuted(const QString& key, bool muted);

    driscord::media::ScreenStreamStats screenStats(const QString& key) const override;

    Q_INVOKABLE QVariantMap row(const QString& key) const;

    Q_INVOKABLE void setRow(const QVariantMap& fields);
    Q_INVOKABLE void removeRow(const QString& key);
    Q_INVOKABLE void setSpeaking(const QStringList& keys);
    Q_INVOKABLE void setStats(const QVariantMap& snapshot);

signals:
    void namesChanged();
    void invitationChanged();
    void stateChanged();
    void peerSoundChanged(const QString& key);
    void focusChanged();
    void pictureInPictureChanged();
    void streamSoundChanged();
    void peerVideoChanged(const QString& key);
    void statsChanged();
    void callsChanged();
    void permissionsChanged();
    void mediaChanged();

private:
    int streamMaxHeight_ = 0;
    int streamMaxFps_ = 0;
    bool privateCall_ = false;
    int conversationId_ = -1;
    bool ringing_ = false;
    bool canSpeak_ = true;
    bool canVideo_ = true;
    bool canStream_ = true;
    void applyRow(const QVariantMap& row);
    static handlers::VoiceMode voiceOf(int voice);

    void showFocus(const driscord::call::Focus& focus);
    void applySpeaking(const QSet<QString>& keys);
    void applyStats(const QVariantMap& snapshot);
    static QVariantMap noStats();

    QSet<QString> speakingKeys() const;

    const int serverId_;
    const int channelId_;
    int spaceChannelId_ = 0;
    int spaceRoomId_ = 0;
    QString serverName_;
    QString channelName_;
    State state_ = State::Connecting;
    double roomStartedAtMs_ = -1;
    Participants participants_;
    Tiles tiles_;
    QVariantMap stats_;
    driscord::call::FocusPolicy focus_;
    QString focusKey_;
    QString pictureInPictureKey_;
    bool focusEnded_ = false;
    QHash<QObject*, QVariantMap> viewports_;
    QHash<QObject*, QString> previews_;
    QHash<QObject*, QString> videoSurfaces_;
    QSet<QString> disabledPeerVideos_;
    int joinStreamCalls_ = 0;
    int watchAlongsideCalls_ = 0;
    int leaveStreamCalls_ = 0;
    driscord::call::PeerSound sound_;
};
