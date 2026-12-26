#pragma once
#include "activities/Activities.h"
#include "api/calls/calls.hpp"
#include "api/calls/ringing.hpp"
#include "api/gen/operations.hpp"
#include "api/spaces/scene/video_router.hpp"
#include "api/spaces/session/rosters.hpp"
#include "api/spaces/session/service.hpp"
#include "call/policy/session_calls.hpp"
#include "calls/Call.h"
#include "data/Directory.h"
#include "data/Gateway.h"
#include "data/Messages.h"
#include "data/VoiceChannels.h"
#include "data/VoiceRooms.h"
#include "media/Soundboard.h"
#include "session/Profile.h"
#include "spaces/SpacesResourceCache.h"
#include "spaces/SpacesScene.h"
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class ApiClient;
class AuthManager;
class CallBackend;
class Notices;
class UserDirectory;
class EncryptedCache;
class SessionCache;

namespace driscord::call {
    struct DetachedPreviewTarget;
}

class Session : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("A session comes with a login")
    Q_PROPERTY(SpacesScene* spaceScene READ spaceScene CONSTANT)
    Q_PROPERTY(QVariantMap spaceRosters READ spaceRosters NOTIFY spaceRostersChanged)
    Q_PROPERTY(QVariantMap monitorVideos READ monitorVideos NOTIFY monitorVideosChanged)
    Q_PROPERTY(Profile* profile READ profile CONSTANT)
    Q_PROPERTY(Directory* directory READ directory CONSTANT)
    Q_PROPERTY(VoiceChannels* voiceChannels READ voiceChannels CONSTANT)
    Q_PROPERTY(Activities* activities READ activities CONSTANT)
    Q_PROPERTY(Call* call READ call NOTIFY callChanged)
    Q_PROPERTY(Messages* messages READ messages CONSTANT)
    Q_PROPERTY(Soundboard* soundboard READ soundboard CONSTANT)
    Q_PROPERTY(bool pokePending READ pokePending NOTIFY pokeChanged)
    Q_PROPERTY(Content content READ content NOTIFY contentChanged)
    Q_PROPERTY(bool voiceChannelChatOpen READ voiceChannelChatOpen NOTIFY voiceChannelChatOpenChanged)
    Q_PROPERTY(QVariantList privateCalls READ privateCalls NOTIFY privateCallsChanged)
    Q_PROPERTY(bool callPending READ callPending NOTIFY privateCallsChanged)
    Q_PROPERTY(bool conversationCalling READ conversationCalling NOTIFY privateCallsChanged)
    Q_PROPERTY(bool restoring READ restoring NOTIFY restoringChanged)
public:
    enum class Content
    {
        Home,
        Direct,
        Group,
        PrivateCall,
        ServerHome,
        TextChannel,
        VoiceChannel,
        SpaceChannel,
        OpeningChannel,
        VoiceChannelPreview,
    };
    Q_ENUM(Content)

    explicit Session(AuthManager* auth,
                     ApiClient* api,
                     Notices* notices,
                     CallBackend* calls,
                     const QString& apiBaseUrl,
                     QObject* parent = nullptr,
                     driscord::gateway::Socket* gatewaySocket = nullptr,
                     driscord::gateway::Socket* activitySocket = nullptr);
    ~Session() override;

    void retranslate();
    void reconnectGateway();
    void releaseProxyPreviews();
    void routeChanged(bool replaceTransports = false);
    bool restoring() const;
    void promote();
    void attachCache(EncryptedCache* cache);
    void restoreSelection(std::optional<handlers::ServerId> server, std::optional<handlers::ChannelId> channel);
    SpacesScene* spaceScene() const;
    QVariantMap spaceRosters() const;
    QVariantMap monitorVideos() const;
    Q_INVOKABLE QString setMonitorPreview(QObject* owner, int objectId, bool active, int producer = 0);
    Q_INVOKABLE void setMonitorActivity(QObject* owner, int objectId, bool active);
    Q_INVOKABLE void openMonitor(int objectId);
    Profile* profile() const;
    Directory* directory() const;
    VoiceRooms* voiceRooms() const;
    VoiceChannels* voiceChannels() const;
    Activities* activities() const;
    UserDirectory* users() const;
    Gateway* gateway() const;
    Call* call() const;
    Messages* messages() const;
    Soundboard* soundboard() const;
    Content content() const;
    bool voiceChannelChatOpen() const;

    Q_INVOKABLE void joinVoiceChannel(int serverId, int channelId);
    Q_INVOKABLE void openVoiceChannelChat(int serverId, int channelId);
    Q_INVOKABLE void closeVoiceChannelChat();
    Q_INVOKABLE void openDirect(int userId);
    Q_INVOKABLE void openGroup(int conversationId);
    Q_INVOKABLE void showHome();
    Q_INVOKABLE void openServer(int serverId);
    void openTextChannel(int serverId, int channelId);
    Q_INVOKABLE void callConversation();
    Q_INVOKABLE void acceptCall(int callId);
    Q_INVOKABLE void declineCall(int callId);
    Q_INVOKABLE void showCallChat();
    QVariantList privateCalls() const;
    bool callPending() const;
    bool conversationCalling() const;
    Q_INVOKABLE void inviteToCall(int userId);
    Q_INVOKABLE void pokeUser(int serverId, int userId, const QString& message);
    Q_INVOKABLE void showCallChannel();
    Q_INVOKABLE void leaveCall();
    Q_INVOKABLE void leaveSpace();
    Q_INVOKABLE void joinSpaceVoice();
    Q_INVOKABLE void joinSpace(int serverId, int channelId);
    Q_INVOKABLE void joinSpaceRoom(int serverId, int channelId, int roomId, int floor);
    Q_INVOKABLE void setSpaceVoice(int voice);
    Q_INVOKABLE void setRoomStreamPreview(QObject* owner, int channelId, const QString& key);
    Q_INVOKABLE QString
    setRoomActivityPreview(QObject* owner, int serverId, int channelId, const QString& activity, int producer = 0);

    void end();
    bool ended() const;

signals:
    void restoringChanged();
    void callChanged();
    void spaceRostersChanged();
    void monitorVideosChanged();
    void monitorViewerRequested(int userId, const QString& activityId, const QString& appId);
    void privateCallsChanged();
    void incomingCall(int callId, const QString& title, int durationMs);
    void incomingCallStopped(int callId);
    void outgoingCall(int callId, int durationMs);
    void outgoingCallStopped(int callId);
    void contentChanged();
    void voiceChannelChatOpenChanged();
    void revoked();
    void pokeChanged();
    void pokeSent(int serverId, int userId);
    void pokeFailed(int serverId, int userId, const QString& reason);
    void inviteVoiceUnavailable(QString message);

private:
    class PreviewOwners {
    public:
        struct SurfaceDemand {
            QString activity;
            bool active = false;
        };
        struct Released {
            std::uint64_t lease = 0;
            bool videoPreview = false;
            bool roomStream = false;
            bool activitySurface = false;
        };

        [[nodiscard]] bool hasRoomStream() const;
        [[nodiscard]] bool isRoomStreamOwner(const QObject* owner) const;
        [[nodiscard]] SurfaceDemand surfaceDemand(const QObject* owner) const;
        void setRoomStream(Session* session, QObject* owner);
        bool clearRoomStream();
        SurfaceDemand setVideoPreview(Session* session,
                                      QObject* owner,
                                      std::uint64_t lease,
                                      bool active,
                                      const QString& localActivity);
        SurfaceDemand setMonitorActivity(Session* session, QObject* owner, const QString& activity);
        std::optional<Released> take(QObject* owner);
        std::vector<std::pair<QObject*, Released>> takeAll();

    private:
        struct Entry {
            QMetaObject::Connection destroyed;
            std::uint64_t lease = 0;
            bool roomStream = false;
            bool videoPreview = false;
            QString localActivity;
            QString monitorActivity;

            [[nodiscard]] bool empty() const;
            [[nodiscard]] SurfaceDemand surfaceDemand() const;
            [[nodiscard]] Released released() const;
        };

        void ensureConnected(Session* session, QObject* owner, Entry& entry);
        void pruneIfEmpty(QObject* owner);

        QHash<QObject*, Entry> m_entries;
        QObject* m_roomStreamOwner = nullptr;
    };

    driscord::spaces::Rosters m_spaceRosters;
    void initCalls();
    void initSpaceService(AuthManager* auth, ApiClient* api);
    void updateMonitorVideos();
    void openPendingMonitor();
    driscord::spaces::VideoRouter m_videoRouter;
    QVariantMap m_monitorVideos;
    PreviewOwners m_previewOwners;
    int m_pendingMonitor = 0;
    void
    enterSpace(int serverId, int channelId, std::optional<handlers::SpaceRoomTarget> target, bool joinVoice = false);
    void followSpace();
    void showSpace();
    void closeSpace();
    void exitCurrentSpace();
    void
    followSpaceVoice(driscord::call::SessionCalls::SpaceJoin join = driscord::call::SessionCalls::SpaceJoin::Automatic);
    bool spacePermission(handlers::Permission permission) const;
    bool spaceDraftActive() const;
    void startCall(handlers::ServerId server, handlers::ChannelId channel);
    bool startSpaceCall(driscord::call::SessionCalls::Room room);
    void startPrivateCall(const handlers::PrivateCall& call);
    void followCall(Call* call);
    void stopCall();
    QString privateCallTitle(const handlers::PrivateCall& call) const;
    void announceCalls();
    void onCallEnded(Call* call, driscord::call::EndReason reason);
    void handleInviteAccepted(qint64 serverId, qint64 targetChannelId, quint64 operationId);
    void followInviteVoice();
    void failInviteVoice();
    void onServersChanged();
    void followVoiceChannels();
    void followMessages();
    void followSelection();
    bool canOpenVoiceChat(handlers::ServerId server, handlers::ChannelId channel) const;
    void showChannelChat(handlers::ServerId server, handlers::ChannelId channel);
    void channelsArrived();
    void chooseChannel(handlers::ServerId server);
    void openChannelLink(handlers::ServerId server,
                         handlers::ChannelId channel,
                         std::optional<handlers::SpaceRoomTarget> room = std::nullopt,
                         bool openVoiceChat = false);
    void joinLinkedChannel();
    void showRoleColors();
    void syncChannelContext(bool forChannel, bool refresh);
    void showContent();
    void showCall();
    void shutdown(bool notify);
    void stopRoomStreamPreview();
    void clearPreviewOwners(bool clearRoomStream);
    void releasePreviewOwner(QObject* owner);
    void setRoomPreviewTarget(QObject* owner, const driscord::call::DetachedPreviewTarget& target);
    void setVideoPreviewTarget(QObject* owner, std::optional<driscord::call::DetachedPreviewTarget> target);
    void onRoomPreviewTokenNeeded(uint64_t request, const driscord::call::DetachedPreviewTarget& target);
    bool pokePending() const;
    void failPoke(int serverId, int userId, const QString& reason);

    SpacesScene* m_spaceScene;
    std::unique_ptr<SpacesResourceCache> m_spaceResourceCache;
    std::unique_ptr<driscord::spaces::Service> m_spaceService;
    QTimer m_spaceHeartbeat{this};
    QTimer m_spaceMovementTimer{this};
    int m_spaceOwnVoice = 0;
    AuthManager* m_auth;
    Notices* m_notices;
    QPointer<CallBackend> m_calls;
    UserDirectory* m_users;
    Profile* m_profile;
    VoiceRooms* m_voiceRooms;
    Directory* m_directory;
    VoiceChannels* m_voiceChannels;
    Activities* m_activities;
    Gateway* m_gateway;
    Messages* m_messages;
    Soundboard* m_soundboard;
    Call* m_call = nullptr;
    driscord::call::InviteVoiceTracker m_inviteVoice;
    std::optional<handlers::UserId> m_lastDirect;
    std::optional<handlers::ConversationId> m_lastGroup;
    bool m_showPrivateCall = false;
    QHash<qint64, qint64> m_lastChannels;
    Directory::Core::Selection m_followedSelection;
    bool m_channelPending = false;
    struct VoiceChat {
        handlers::ServerId server;
        handlers::ChannelId channel;
    };
    std::optional<VoiceChat> m_voiceChat;
    struct ChannelLink {
        handlers::ChannelId channel;
        std::optional<handlers::SpaceRoomTarget> room;
        bool openVoiceChat;
    };
    std::optional<ChannelLink> m_linkedChannel;
    Content m_content = Content::Home;
    driscord::calls::Calls m_privateCalls;
    driscord::call::SessionCalls m_callService;
    driscord::calls::RingAnnouncements m_ringing;
    handlers::RestApi m_api;
    std::shared_ptr<driscord::api::Transfer> m_pokeTransfer;
    std::uint64_t m_pokeRequest = 0;
    bool m_pokePending = false;
    std::uint64_t m_callRequest = 0;
    std::uint64_t m_spaceRequest = 0;
    std::uint64_t m_spaceVisit = 0;
    bool m_gatewayReady = false;
    QTimer m_ringingExpiry{this};
    QTimer m_usersRefresh{this};
    bool m_usersRefreshSpace = false;
    bool m_usersRefreshRosters = false;
    bool m_usersRefreshPrivateCalls = false;
    bool m_spaceWasClosed = true;
    enum class ConnectionStage
    {
        Restoring,
        Live,
        Ended
    };
    ConnectionStage m_connectionStage = ConnectionStage::Live;
    SessionCache* m_cache = nullptr;
};
