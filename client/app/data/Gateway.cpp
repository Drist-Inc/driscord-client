#include "data/Gateway.h"
#include "api/QtGatewaySocket.h"
#include "app/Guarded.h"
#include "app/Timers.h"
#include "data/Directory.h"
#include "data/UserDirectory.h"
#include "session/AuthManager.h"
#include <QDebug>
#include <QTimer>
#include <chrono>
#include <utility>

namespace {
    namespace gateway = driscord::gateway;
}

Gateway::Gateway(AuthManager* auth,
                 Directory* directory,
                 UserDirectory* users,
                 driscord::presence::Rooms* rooms,
                 const QString& apiBaseUrl,
                 QObject* parent,
                 driscord::gateway::Socket* socket,
                 std::shared_ptr<ServerRoute> route)
    : QObject(parent)
    , m_auth(auth)
    , m_socket(socket ? socket : new QtGatewaySocket(this, {}, 0, std::move(route))) {
    m_client = std::make_unique<gateway::GatewayClient>(
        gateway::gateway_url(apiBaseUrl.toStdString()),
        *m_socket,
        directory->core(),
        users->cache(),
        *rooms,
        ports(),
        gateway::GatewayClient::Listener{
            .self = {},
            .signed_out = [this] { emit revoked(); },
            .connected = [this](bool ready) { emit connected(ready); },
            .activities = [this](const auto& entries) { emit activitiesSnapshot(entries); },
            .activity = [this](const auto& entry) { emit activityUpdated(entry); },
            .directs = [this](const auto& conversations) { emit directsSnapshot(conversations); },
            .reads = [this](handlers::ServerId server, const auto& reads) { emit channelReads(server, reads); },
            .unread_servers = [this](const auto& servers) { emit unreadServersSnapshot(servers); },
            .message = [this](const auto& message) { emit messageReceived(message); },
            .message_deleted = [this](handlers::MessageId message) { emit messageDeleted(message); },
            .typing = [this](const auto& frame) { emit typingReceived(frame); },
            .resync_messages = [this] { emit messagesInvalidated(); },
            .poked = [this](const auto& frame) { emit pokeReceived(frame); },
            .soundboard = [this](const auto& frame) { emit soundboardReceived(frame); },
            .conversations = [this](const auto& entries) { emit conversationsSnapshot(entries); },
            .conversation = [this](const auto& entry) { emit conversationReceived(entry); },
            .conversation_removed = [this](auto id, auto version) { emit conversationRemoved(id, version); },
            .calls = [this](const auto& entries) { emit callsSnapshot(entries); },
            .call = [this](const auto& entry) { emit callReceived(entry); },
            .space_occupancy = [this](const auto& frame) { emit spaceOccupancy(frame); },
            .space_updated = [this](const auto& frame) { emit spaceUpdated(frame); },
            .space_catalog_updated = [this] { emit spaceCatalogUpdated(); },
            .space_roster = [this](const auto& frame) { emit spaceRoster(frame); },
            .transport_ready = [this](bool ready) { emit transportReady(ready); },
            .message_read = [this](const auto& frame) { emit messageRead(frame); },
        });
    directory->setSubscriber(guarded(this, [this](std::optional<handlers::ServerId> server) {
        if (m_client)
            m_client->subscribe(server);
    }));
    connect(m_auth, &AuthManager::accessTokenChanged, this, [this](const QString& token) {
        if (!m_ended)
            m_client->renewed(token.toStdString());
    });
}

void Gateway::watchSpace(std::optional<handlers::ChannelId> channel) {
    if (!m_ended)
        m_client->watch_space(channel);
}

Gateway::~Gateway() { m_client.reset(); }

gateway::GatewayClient::Ports Gateway::ports() {
    return {
        .token =
            [this](driscord::api::Freshness freshness, gateway::GatewayClient::TokenDone done) {
                auto answer = guarded(this, [this, done = std::move(done)](bool ok) {
                    auto token = ok ? std::optional(m_auth->accessToken().toStdString()) : std::nullopt;
                    QTimer::singleShot(0, this, [done, token = std::move(token)] { done(token); });
                });
                m_auth->withAccessToken(freshness, std::move(answer));
            },
        .wake =
            [this](gateway::GatewayClient::Clock::time_point at, std::function<void()> wake) {
                scheduleAt<gateway::GatewayClient::Clock>(this, at, std::move(wake));
            },
    };
}

void Gateway::start() {
    if (!m_ended)
        m_client->start();
}

void Gateway::reconnect() {
    if (m_ended)
        return;
    m_client->stop();
    m_client->start();
}

void Gateway::end() {
    if (m_ended)
        return;
    m_ended = true;
    m_client->stop();
}

bool Gateway::ended() const { return m_ended; }
