#pragma once
#include "api/retry.hpp"
#include "app/QmlEnums.h"
#include "call/enums.hpp"
#include "call/policy/focus.hpp"
#include "call/policy/session_calls.hpp"
#include "call/state.hpp"
#include "calls/Participants.h"
#include "calls/StreamStatsSource.h"
#include "calls/Tiles.h"
#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <chrono>

class AuthManager;
class CallBackend;
class Directory;
class Notices;
class Profile;
class UserDirectory;

namespace driscord::media {
    struct BgraVideoFrameView;
}

namespace driscord::call {
    struct ParticipantView;
} // namespace driscord::call

class Call
    : public QObject
    , public StreamStatsSource {
    Q_OBJECT
    Q_INTERFACES(StreamStatsSource)
    QML_ELEMENT
    QML_UNCREATABLE("A call comes with a join")
    Q_PROPERTY(int serverId READ qmlServerId CONSTANT)
    Q_PROPERTY(int channelId READ qmlChannelId CONSTANT)
    Q_PROPERTY(bool privateCall READ privateCall CONSTANT)
    Q_PROPERTY(int spaceRoomId READ spaceRoomId CONSTANT)
    Q_PROPERTY(int spaceChannelId READ qmlSpaceChannelId CONSTANT)
    Q_PROPERTY(int conversationId READ conversationId CONSTANT)
    Q_PROPERTY(bool ringing READ ringing NOTIFY invitationChanged)
    Q_PROPERTY(QString serverName READ serverName NOTIFY namesChanged)
    Q_PROPERTY(QString channelName READ channelName NOTIFY namesChanged)
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(bool canSpeak READ canSpeak NOTIFY permissionsChanged)
    Q_PROPERTY(bool canVideo READ canVideo NOTIFY permissionsChanged)
    Q_PROPERTY(bool canStream READ canStream NOTIFY permissionsChanged)
    Q_PROPERTY(int streamMaxHeight READ streamMaxHeight NOTIFY mediaChanged)
    Q_PROPERTY(int streamMaxFps READ streamMaxFps NOTIFY mediaChanged)
    Q_PROPERTY(double roomStartedAtMs READ roomStartedAtMs NOTIFY stateChanged)
    Q_PROPERTY(Participants* participants READ participants CONSTANT)
    Q_PROPERTY(Tiles* tiles READ tiles CONSTANT)
    Q_PROPERTY(QVariantMap stats READ stats NOTIFY statsChanged)
    Q_PROPERTY(QString focusKey READ focusKey NOTIFY focusChanged)
    Q_PROPERTY(bool focusEnded READ focusEnded NOTIFY focusChanged)
    Q_PROPERTY(QString pictureInPictureKey READ pictureInPictureKey WRITE setPictureInPictureKey NOTIFY
                   pictureInPictureChanged)
public:
    enum class State
    {
        Connecting,
        Connected,
        Reconnecting,
        Ended,
    };
    Q_ENUM(State)

    Call(CallBackend* backend,
         AuthManager* auth,
         Directory* directory,
         UserDirectory* users,
         Profile* profile,
         Notices* notices,
         driscord::call::CallId id,
         handlers::ServerId serverId,
         handlers::ChannelId channelId,
         QObject* parent = nullptr,
         std::optional<handlers::PrivateCall> privateCall = std::nullopt,
         int spaceRoomId = 0,
         handlers::ChannelId spaceChannelId = {});

    driscord::call::CallId id() const;
    void retranslate();
    handlers::ServerId serverId() const;
    handlers::ChannelId channelId() const;
    int qmlServerId() const;
    int qmlChannelId() const;
    bool privateCall() const;
    int spaceRoomId() const;
    handlers::ChannelId spaceChannelId() const;
    int qmlSpaceChannelId() const;
    int conversationId() const;
    handlers::PrivateCallId privateCallId() const;
    void setPrivateName(const QString& name);
    void updatePrivateCall(const handlers::PrivateCall& call);
    bool ringing() const;
    QString serverName() const;
    QString channelName() const;
    State state() const;
    bool connected() const;
    bool canSpeak() const;
    bool canVideo() const;
    bool canStream() const;
    int streamMaxHeight() const;
    int streamMaxFps() const;
    double roomStartedAtMs() const;
    Participants* participants() const;
    Tiles* tiles() const;
    QVariantMap stats() const;
    [[nodiscard]] const driscord::call::CallStatsSnapshot& statsSnapshot() const;
    QString focusKey() const;
    bool focusEnded() const;
    QString pictureInPictureKey() const;
    void setPictureInPictureKey(const QString& key);

    bool ended() const;
    driscord::media::ScreenStreamStats screenStats(const QString& key) const override;

    void leave();
    void retryNow();
    Q_INVOKABLE void joinStream(const QString& key);
    Q_INVOKABLE void watchAlongside(const QString& key);
    Q_INVOKABLE void leaveStream(const QString& key);
    Q_INVOKABLE void leaveStreams();
    Q_INVOKABLE void setStreamPreview(QObject* owner, const QString& key);
    Q_INVOKABLE void acquireVideoSurface(QObject* owner, const QString& key);
    Q_INVOKABLE void releaseVideoSurface(QObject* owner);
    void setActivityPreviewSource(QObject* owner, const QString& activity);
    void submitActivityPreview(const QString& activity, const QByteArray& jpeg);
    void submitActivityVideo(const QString& activity, const driscord::media::BgraVideoFrameView& frame);
    void forgetActivityVideo(const QString& activity);
    Q_INVOKABLE void openStream(const QString& key);
    Q_INVOKABLE void toggleFocus(QmlTileKind::Value kind, const QString& key);
    Q_INVOKABLE void clearFocus();
    Q_INVOKABLE void setRestoreStreamFocus(bool enabled);
    Q_INVOKABLE void setTileViewport(QObject* tile, QmlTileKind::Value kind, const QString& key, int width, int height);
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

signals:
    void peerSoundChanged(const QString& key);
    void peerVideoChanged(const QString& key);
    void namesChanged();
    void spaceTargetChanged();
    void invitationChanged();
    void stateChanged();
    void permissionsChanged();
    void mediaChanged();
    void focusChanged();
    void pictureInPictureChanged();
    void streamSoundChanged();
    void statsChanged();
    void activityPreviewDemandChanged(const QString& activity, bool requested);
    void ended(driscord::call::EndReason reason);

private:
    void onState(driscord::call::CallId call,
                 const driscord::call::Phase& phase,
                 handlers::ServerId server,
                 handlers::ChannelId channel,
                 std::optional<int64_t> startedAt);
    void onStats(driscord::call::CallId call, driscord::call::CallStatsSnapshot stats);
    void onRow(driscord::call::CallId call, driscord::call::ParticipantView participant);
    void onLeft(driscord::call::CallId call, std::string key);
    void onFocus(driscord::call::CallId call, const driscord::call::Focus& focus);
    void onTokenNeeded(driscord::call::CallId call, uint64_t request, driscord::api::Freshness freshness);
    void onWatchRejected(driscord::call::CallId call, std::string key, driscord::call::WatchRejectReason reason);
    void onSpeakingChanged(driscord::call::CallId call, std::vector<std::string> keys);
    void setState(State state, double roomStartedAtMs);
    void showIdentity(const QString& key);
    void onUserChanged(qint64 userId);
    void showOwnIdentity();
    void onServersChanged();
    void onVoiceChannelsChanged();
    void updatePermissions();
    void updateMedia();

    CallBackend* m_backend;
    AuthManager* m_auth;
    Directory* m_directory;
    UserDirectory* m_users;
    Profile* m_profile;
    Notices* m_notices;
    const driscord::call::CallId m_id;
    const handlers::ServerId m_serverId;
    const handlers::ChannelId m_channelId;
    const std::optional<handlers::PrivateCall> m_privateCall;
    const int m_spaceRoomId;
    const handlers::ChannelId m_spaceChannelId;
    std::int64_t m_privateVersion = 0;
    bool m_ringing = false;
    std::chrono::steady_clock::time_point m_joinStartedAt = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point m_reconnectStartedAt{};
    bool m_everConnected = false;
    std::optional<handlers::ChannelMedia> m_media;
    QString m_serverName;
    QString m_channelName;
    State m_state = State::Connecting;
    double m_roomStartedAtMs = -1;
    uint64_t m_tokenRequest = 0;
    Participants* m_participants;
    Tiles* m_tiles;
    driscord::call::CallStatsSnapshot m_statsSnapshot;
    mutable QVariantMap m_stats;
    QString m_focusKey;
    QString m_pictureInPictureKey;
    bool m_focusEnded = false;
    driscord::call::CallPermissions m_permissions;
    bool m_leaving = false;
    QString m_ownKey;
    QHash<QString, qint64> m_accounts;
    QSet<QString> m_disabledPeerVideos;
    QHash<QObject*, QMetaObject::Connection> m_previewOwners;
    QHash<QObject*, QMetaObject::Connection> m_videoOwners;
    QHash<QObject*, QMetaObject::Connection> m_viewportOwners;
    QHash<QObject*, QString> m_activityPreviewSources;
    QHash<QObject*, QMetaObject::Connection> m_activityPreviewOwners;
};
