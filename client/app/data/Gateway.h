#pragma once
#include "api/gateway/client.hpp"
#include <QObject>
#include <QString>
#include <memory>

class AuthManager;
class Directory;
class UserDirectory;
class ServerRoute;

class Gateway : public QObject {
    Q_OBJECT
public:
    explicit Gateway(AuthManager* auth,
                     Directory* directory,
                     UserDirectory* users,
                     driscord::presence::Rooms* rooms,
                     const QString& apiBaseUrl,
                     QObject* parent = nullptr,
                     driscord::gateway::Socket* socket = nullptr,
                     std::shared_ptr<ServerRoute> route = {});
    ~Gateway() override;

    void watchSpace(std::optional<handlers::ChannelId> channel);
    void start();
    void reconnect();
    void end();
    bool ended() const;

signals:
    void spaceOccupancy(const handlers::SpaceOccupancyFrame& frame);
    void spaceUpdated(const handlers::SpaceUpdatedFrame& frame);
    void spaceCatalogUpdated();
    void spaceRoster(const handlers::SpaceRosterFrame& frame);
    void revoked();
    void connected(bool connected);
    void transportReady(bool ready);
    void activitiesSnapshot(const std::vector<handlers::ActivityUpdateFrame>& activities);
    void activityUpdated(const handlers::ActivityUpdateFrame& activity);
    void directsSnapshot(const std::vector<handlers::DirectConversation>& conversations);
    void channelReads(handlers::ServerId server, const std::vector<handlers::ChannelRead>& reads);
    void unreadServersSnapshot(const std::vector<handlers::ServerId>& servers);
    void messageReceived(const handlers::Message& message);
    void messageDeleted(handlers::MessageId message);
    void messageRead(const handlers::MessageReadFrame& receipt);
    void typingReceived(const handlers::TypingFrame& frame);
    void messagesInvalidated();
    void pokeReceived(const handlers::UserPokedFrame& frame);
    void soundboardReceived(const handlers::SoundboardPlayedFrame& frame);
    void conversationsSnapshot(const std::vector<handlers::PrivateConversation>& conversations);
    void conversationReceived(const handlers::PrivateConversation& conversation);
    void conversationRemoved(handlers::ConversationId conversation, std::int64_t version);
    void callsSnapshot(const std::vector<handlers::PrivateCall>& calls);
    void callReceived(const handlers::PrivateCall& call);

private:
    driscord::gateway::GatewayClient::Ports ports();

    AuthManager* m_auth;
    driscord::gateway::Socket* m_socket;
    std::unique_ptr<driscord::gateway::GatewayClient> m_client;
    bool m_ended = false;
};
