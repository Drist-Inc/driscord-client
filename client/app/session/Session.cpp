#include "session/Session.h"
#include "app/Notices.h"
#include "calls/CallBackend.h"
#include "data/UserDirectory.h"
#include "session/AuthManager.h"
#include "spaces/SpaceEditSession.h"
#include "storage/SessionCache.h"
#include <optional>
#include <utility>
#include <vector>

Session::Session(AuthManager* auth,
                 ApiClient* api,
                 Notices* notices,
                 CallBackend* calls,
                 const QString& apiBaseUrl,
                 QObject* parent,
                 driscord::gateway::Socket* gatewaySocket,
                 driscord::gateway::Socket* activitySocket)
    : QObject(parent)
    , m_spaceScene(new SpacesScene(this, false))
    , m_auth(auth)
    , m_notices(notices)
    , m_calls(calls)
    , m_users(new UserDirectory(api, apiBaseUrl, this))
    , m_profile(new Profile(auth, api, notices, m_users, this))
    , m_voiceRooms(new VoiceRooms(m_users, this))
    , m_directory(new Directory(api,
                                notices,
                                m_users,
                                handlers::UserId{auth->loggedIn() ? auth->userId() : auth->restoringUserId()},
                                &m_voiceRooms->core(),
                                this))
    , m_voiceChannels(new VoiceChannels(this))
    , m_activities(new Activities(auth, api, m_users, apiBaseUrl, this, activitySocket))
    , m_gateway(
          new Gateway(auth, m_directory, m_users, &m_voiceRooms->core(), apiBaseUrl, this, gatewaySocket, api->route()))
    , m_messages(new Messages(api,
                              notices,
                              m_users,
                              handlers::UserId{auth->loggedIn() ? auth->userId() : auth->restoringUserId()},
                              this))
    , m_soundboard(new Soundboard(api,
                                  calls,
                                  m_directory,
                                  handlers::UserId{auth->loggedIn() ? auth->userId() : auth->restoringUserId()},
                                  this))
    , m_privateCalls(
          handlers::UserId{auth->loggedIn() ? auth->userId() : auth->restoringUserId()},
          handlers::RestApi(*api),
          {
              .changed =
                  [this] {
                      emit privateCallsChanged();
                      announceCalls();
                  },
              .join = [this](const auto& call) { startPrivateCall(call); },
              .leave =
                  [this] {
                      stopCall();
                      emit callChanged();
                  },
              .failed =
                  [this](driscord::calls::Calls::Problem problem) {
                      switch (problem) {
                          case driscord::calls::Calls::Problem::Start:
                              m_notices->show(tr("Could not start the call."));
                              return;
                          case driscord::calls::Calls::Problem::Call:
                              m_notices->show(
                                  tr("Could not update the call. It may have ended or the user may be unavailable."));
                              return;
                          case driscord::calls::Calls::Problem::Invite:
                              m_notices->show(tr("Could not add that user to the call."));
                              return;
                          case driscord::calls::Calls::Problem::Conference:
                              m_notices->show(tr("Could not create a conference."));
                              return;
                      }
                  },
              .conversation_updated = [this](const auto& conversation) { m_messages->core().group(conversation); },
              .conference_created =
                  [this](const auto& conversation) {
                      m_messages->core().group(conversation);
                      openGroup(static_cast<int>(conversation.id.value));
                  },
              .show_existing_call = [this] { showCallChannel(); },
          })
    , m_callService({
          .leave = [this] { stopCall(); },
          .join = [this](handlers::ServerId server, handlers::ChannelId channel) { startCall(server, channel); },
          .join_space = [this](driscord::call::SessionCalls::Room room) { return startSpaceCall(room); },
          .close_space = [this] { closeSpace(); },
          .retry =
              [this] {
                  if (m_call)
                      m_call->retryNow();
              },
          .channel_gone = [this] { m_notices->show(tr("The selected voice channel is no longer available.")); },
          .changed = [this] { emit callChanged(); },
      })
    , m_ringing({
          .incoming_started =
              [this](const handlers::PrivateCall& call, int remainingMs) {
                  emit incomingCall(static_cast<int>(call.id.value), privateCallTitle(call), remainingMs);
              },
          .incoming_stopped =
              [this](handlers::PrivateCallId id) { emit incomingCallStopped(static_cast<int>(id.value)); },
          .outgoing_started = [this](handlers::PrivateCallId id,
                                     int remainingMs) { emit outgoingCall(static_cast<int>(id.value), remainingMs); },
          .outgoing_stopped =
              [this](handlers::PrivateCallId id) { emit outgoingCallStopped(static_cast<int>(id.value)); },
          .schedule_expiry =
              [this](std::optional<int> delayMs) {
                  if (delayMs && !ended())
                      m_ringingExpiry.start(*delayMs);
                  else
                      m_ringingExpiry.stop();
              },
      })
    , m_api(*api) {
    m_spaceScene->restoreMovementPreference();
    initCalls();
    initSpaceService(auth, api);
    m_usersRefresh.setSingleShot(true);
    m_usersRefresh.setInterval(0);
    connect(m_users, &UserDirectory::changed, this, [this](qint64 id) {
        if (ended())
            return;

        const handlers::UserId userId{id};
        const bool spaceActive = m_spaceService &&
                                 m_spaceService->phase() != driscord::spaces::Service::Phase::Closed &&
                                 m_spaceService->phase() != driscord::spaces::Service::Phase::Ended;
        const bool inSpace =
            spaceActive && std::ranges::any_of(m_spaceService->occupants(),
                                               [userId](const auto& occupant) { return occupant.user_id == userId; });

        bool inRosters = false;
        for (const auto& [place, roster] : m_spaceRosters.entries()) {
            for (const auto& room : roster.rooms) {
                if (std::ranges::find(room.preview_user_ids, userId) != room.preview_user_ids.end()) {
                    inRosters = true;
                    break;
                }
            }
            if (inRosters)
                break;
        }

        const auto callHasUser = [userId](const handlers::PrivateCall& call) {
            return std::ranges::find(call.participant_ids, userId) != call.participant_ids.end() ||
                   std::ranges::find(call.ringing_user_ids, userId) != call.ringing_user_ids.end();
        };
        bool inPrivateCalls = false;
        if (const auto active = m_privateCalls.active(); active && callHasUser(*active))
            inPrivateCalls = true;
        if (!inPrivateCalls) {
            for (const auto& call : m_privateCalls.available()) {
                if (callHasUser(call)) {
                    inPrivateCalls = true;
                    break;
                }
            }
        }

        if (inSpace)
            m_usersRefreshSpace = true;
        if (inRosters)
            m_usersRefreshRosters = true;
        if (inPrivateCalls)
            m_usersRefreshPrivateCalls = true;
        if ((inSpace || inRosters || inPrivateCalls) && !m_usersRefresh.isActive())
            m_usersRefresh.start();
    });
    connect(&m_usersRefresh, &QTimer::timeout, this, [this] {
        const bool refreshSpace = std::exchange(m_usersRefreshSpace, false);
        const bool refreshRosters = std::exchange(m_usersRefreshRosters, false);
        const bool refreshPrivateCalls = std::exchange(m_usersRefreshPrivateCalls, false);
        if (ended())
            return;
        if (refreshSpace)
            showSpace();
        if (refreshRosters)
            emit spaceRostersChanged();
        if (refreshPrivateCalls) {
            if (const auto active = m_privateCalls.active(); active && m_call && m_call->privateCall())
                m_call->setPrivateName(privateCallTitle(*active));
            emit privateCallsChanged();
        }
    });
    connect(m_directory, &Directory::serversChanged, this, &Session::onServersChanged);
    connect(m_gateway, &Gateway::revoked, this, &Session::revoked);
    connect(m_gateway, &Gateway::connected, m_profile, &Profile::setConnected);
    connect(m_gateway, &Gateway::activitiesSnapshot, m_activities, &Activities::replaceAvailability);
    connect(m_gateway, &Gateway::activityUpdated, m_activities, &Activities::updateAvailability);
    connect(m_activities, &Activities::failed, m_notices, QOverload<const QString&>::of(&Notices::show));
    connect(m_voiceRooms, &VoiceRooms::memberPresenceChanged, m_directory, &Directory::scheduleMembersRefresh);
    connect(m_voiceRooms, &VoiceRooms::roomsChanged, m_directory, &Directory::cardsChanged);
    connect(m_calls, &CallBackend::roomPreviewTokenNeeded, this, &Session::onRoomPreviewTokenNeeded);
    connect(m_spaceScene, &SpacesScene::changed, this, &Session::updateMonitorVideos);
    connect(m_spaceScene, &SpacesScene::presenceChanged, this, &Session::updateMonitorVideos);
    connect(m_voiceRooms, &VoiceRooms::roomsChanged, this, &Session::updateMonitorVideos);
    connect(m_activities, &Activities::availabilityChanged, this, &Session::updateMonitorVideos);
    connect(this, &Session::callChanged, this, &Session::updateMonitorVideos);
    followVoiceChannels();
    followMessages();
    if (auth->loggedIn()) {
        m_directory->core().load_servers();
        m_gateway->start();
    } else {
        m_connectionStage = ConnectionStage::Restoring;
        m_users->cache().pause();
        m_directory->core().pause();
        m_messages->core().pause();
    }
}

bool Session::restoring() const { return m_connectionStage == ConnectionStage::Restoring; }

void Session::promote() {
    if (!restoring() || !m_auth->loggedIn() || ended())
        return;
    m_connectionStage = ConnectionStage::Live;
    if (const auto* identity = m_auth->identity())
        m_users->cache().offer(*identity);
    m_directory->core().resume();
    m_users->cache().resume();
    m_messages->core().resume();
    m_directory->core().load_servers();
    m_gateway->start();
    emit restoringChanged();
}

void Session::attachCache(EncryptedCache* cache) {
    if (m_cache) {
        m_cache->start();
        return;
    }
    m_cache = new SessionCache(this, cache, this);
    m_cache->start();
}

void Session::restoreSelection(std::optional<handlers::ServerId> server, std::optional<handlers::ChannelId> channel) {
    if (content() != Content::Home)
        return;
    if (server && channel)
        m_lastChannels.insert(server->value, channel->value);
    if (server)
        m_directory->core().select_server(server);
}

Session::~Session() { shutdown(false); }

void Session::retranslate() {
    m_directory->retranslate();
    m_spaceScene->retranslate();
    m_spaceService->refresh();
    if (m_spaceScene->live())
        showSpace();
    if (!m_call)
        return;
    m_call->retranslate();
    if (m_call->privateCall()) {
        if (const auto active = m_privateCalls.active())
            m_call->setPrivateName(privateCallTitle(*active));
    }
}

void Session::followVoiceChannels() {
    const auto showChannels = [this] {
        if (!m_directory->selectingCachedServer())
            m_voiceChannels->setChannels(m_directory->voiceChannels());
    };
    const auto showSelection = [this] {
        if (m_previewOwners.hasRoomStream())
            stopRoomStreamPreview();
        if (!m_directory->selectingCachedServer())
            m_voiceChannels->setSelection(m_directory->selectedServerId(), m_directory->selectedChannelId());
    };
    connect(m_directory, &Directory::voiceChannelsChanged, this, showChannels);
    connect(m_voiceRooms, &VoiceRooms::roomsChanged, this, [this] {
        m_voiceChannels->setRoomSnapshot(m_voiceRooms->snapshot());
        showSpace();
    });
    connect(m_voiceRooms, &VoiceRooms::memberPresenceChanged, this, [this] {
        m_voiceChannels->setServerActivity(m_voiceRooms->serverActivity());
        showSpace();
    });
    connect(m_directory, &Directory::selectionChanged, this, showSelection);
    const auto showActivities = [this] { m_voiceChannels->setActivities(m_activities->channelActivities()); };
    connect(m_activities, &Activities::availabilityChanged, this, showActivities);
    connect(this, &Session::callChanged, this, &Session::showCall);
    showChannels();
    showSelection();
    showActivities();
}

void Session::followMessages() {
    m_messages->setServerDocuments([this](handlers::ServerId server) { return m_directory->core().document(server); });
    connect(m_gateway, &Gateway::connected, this, [this](bool online) { m_messages->core().connected(online); });
    connect(m_gateway, &Gateway::messagesInvalidated, this, [this] { m_messages->core().resync(); });
    connect(m_gateway, &Gateway::directsSnapshot, this, [this](const auto& conversations) {
        m_messages->core().directs(conversations);
    });
    connect(m_gateway, &Gateway::conversationsSnapshot, this, [this](const auto& conversations) {
        m_messages->core().groups(conversations);
    });
    connect(m_gateway, &Gateway::conversationReceived, this, [this](const auto& conversation) {
        m_messages->core().group(conversation);
    });
    connect(m_messages, &Messages::conversationsChanged, this, [this] {
        for (const auto& group : m_messages->core().groups()) m_privateCalls.allow(group.id);
        if (const auto active = m_privateCalls.active(); active && m_call && m_call->privateCall())
            m_call->setPrivateName(privateCallTitle(*active));
        emit privateCallsChanged();
    });
    connect(m_gateway, &Gateway::conversationRemoved, this, [this](auto id, auto version) {
        m_messages->core().forget_group(id, version);
    });
    connect(m_messages, &Messages::groupRemoved, this, [this](int conversationId) {
        const handlers::ConversationId id{conversationId};
        if (m_lastGroup == id)
            m_lastGroup.reset();
        m_privateCalls.forget(id);
    });
    connect(m_messages, &Messages::groupOpened, this, &Session::openGroup);
    connect(m_gateway, &Gateway::channelReads, this, [this](handlers::ServerId server, const auto& reads) {
        m_messages->core().reads(server, reads);
    });
    connect(m_gateway, &Gateway::unreadServersSnapshot, this, [this](const auto& servers) {
        m_messages->core().unread_servers(servers);
    });
    connect(m_gateway, &Gateway::messageRead, this, [this](const auto& frame) { m_messages->core().read(frame); });
    connect(m_gateway, &Gateway::messageReceived, this, [this](const handlers::Message& message) {
        m_messages->core().received(message);
    });
    connect(m_gateway, &Gateway::typingReceived, m_messages, &Messages::receivedTyping);
    connect(m_gateway, &Gateway::messageDeleted, this, [this](handlers::MessageId message) {
        m_messages->core().deleted(message);
    });
    connect(m_directory, &Directory::selectionChanged, this, &Session::followSelection);
    connect(m_directory, &Directory::selectedServerChanged, this, &Session::channelsArrived);
    connect(m_directory, &Directory::cachedServerSelected, this, [this] {
        if (const auto server = m_directory->core().selection().server;
            server && std::exchange(m_channelPending, false))
            chooseChannel(*server);
        if (!m_directory->core().selection().channel) {
            m_messages->close();
            showContent();
        }
        m_voiceChannels->setChannels(m_directory->voiceChannels(),
                                     m_directory->selectedServerId(),
                                     m_directory->selectedChannelId());
    });
    connect(m_directory, &Directory::messageChannelsChanged, this, [this] {
        m_messages->setChannels(m_directory->core().selection().server.value_or(handlers::ServerId{}),
                                m_directory->messageChannels(),
                                !m_directory->selectingCachedServer());
        followSelection();
    });
    connect(m_directory, &Directory::voiceChannelsChanged, this, &Session::joinLinkedChannel);
    connect(m_messages, &Messages::channelLinkOpened, this, [this](int server, int channel) {
        openChannelLink(handlers::ServerId{server}, handlers::ChannelId{channel});
    });
    connect(m_messages, &Messages::spaceRoomLinkOpened, this, [this](int server, int channel, int room, int floor) {
        if (!m_directory->spacesEnabled()) {
            m_notices->show(tr("Spaces are not enabled in this client."));
            return;
        }
        if (room <= 0 || floor < -driscord::spaces::kMaxFloor || floor > driscord::spaces::kMaxFloor)
            return;
        openChannelLink(handlers::ServerId{server},
                        handlers::ChannelId{channel},
                        handlers::SpaceRoomTarget{.room_id = room, .floor = floor});
    });
    connect(m_directory, &Directory::serverMembersChanged, this, &Session::showRoleColors);
    const auto showMentions = [this] {
        if (m_directory->selectingCachedServer())
            return;
        syncChannelContext(m_messages->place() == Messages::Place::Channel, true);
    };
    connect(m_directory, &Directory::membersChanged, this, showMentions);
    connect(m_directory, &Directory::rolesChanged, this, showMentions);
    connect(m_messages, &Messages::placeChanged, this, [this] {
        if (const auto peer = m_messages->core().open_peer()) {
            m_lastDirect = *peer;
            m_lastGroup.reset();
        }
        if (m_messages->place() == Messages::Place::Group) {
            m_lastGroup = handlers::ConversationId{m_messages->groupId()};
            m_lastDirect.reset();
        }
        syncChannelContext(m_messages->place() == Messages::Place::Channel, true);
        showContent();
        emit privateCallsChanged();
    });
    connect(this, &Session::callChanged, this, &Session::showContent);
    connect(this, &Session::callChanged, this, &Session::showSpace);
}

void Session::openTextChannel(int serverId, int channelId) {
    const handlers::ServerId server{serverId};
    const handlers::ChannelId channel{channelId};
    const auto& directory = m_directory->core();
    if (directory.selection().server == server && directory.is_voice_channel(channel))
        return openVoiceChannelChat(serverId, channelId);
    openChannelLink(server, channel, std::nullopt, true);
}

void Session::followSelection() {
    if (m_spaceScene->channelId() != m_directory->selectedChannelId() ||
        m_spaceScene->serverId() != m_directory->selectedServerId())
        m_spaceScene->editor()->setEditing(false);
    followSpace();
    auto& directory = m_directory->core();
    const auto selection = directory.selection();
    const auto previous = std::exchange(m_followedSelection, selection);

    if (m_voiceChat &&
        (selection.channel != m_voiceChat->channel || !canOpenVoiceChat(m_voiceChat->server, m_voiceChat->channel))) {
        m_voiceChat.reset();
        emit voiceChannelChatOpenChanged();
    }

    if (!selection.server) {
        m_channelPending = false;
        if (m_lastGroup)
            m_messages->openGroup(static_cast<int>(m_lastGroup->value));
        else if (m_lastDirect)
            m_messages->openDirect(static_cast<int>(m_lastDirect->value));
        else
            m_messages->close();
    } else if (!selection.channel) {
        const bool lostChannel = previous.server == selection.server && previous.channel &&
                                 (!directory.channel(*previous.channel) ||
                                  !directory.has_permission(handlers::Permission::ViewChannel, previous.channel));
        m_channelPending = m_channelPending || directory.document() == nullptr || lostChannel;
        if (m_directory->selectingCachedServer())
            return;
        m_messages->close();
    } else {
        m_channelPending = false;
        m_lastChannels.insert(selection.server->value, selection.channel->value);
        const auto* channel = directory.channel(*selection.channel);
        if (m_voiceChat || (channel && channel->kind == handlers::ChannelKind::Text))
            showChannelChat(*selection.server, *selection.channel);
        else
            m_messages->close();
    }
    showContent();
}

void Session::channelsArrived() {
    const auto* document = m_directory->core().document();
    if (!document)
        return;
    if (!m_channelPending)
        return showContent();
    if (m_directory->selectingCachedServer())
        return;
    QMetaObject::invokeMethod(
        this,
        [this, server = document->id] {
            if (m_directory->selectedServerId() == server.value && std::exchange(m_channelPending, false))
                chooseChannel(server);
        },
        Qt::QueuedConnection);
}

void Session::chooseChannel(handlers::ServerId server) {
    auto& directory = m_directory->core();
    if (ended() || directory.selection().server != server || directory.selection().channel)
        return;
    const auto remembered = m_lastChannels.constFind(server.value);
    if (remembered != m_lastChannels.cend()) {
        const handlers::ChannelId channel{*remembered};
        if (const auto* selected = directory.channel(channel);
            selected && (m_directory->spacesEnabled() || selected->kind != handlers::ChannelKind::Space) &&
            directory.has_permission(handlers::Permission::ViewChannel, channel))
            return directory.select_channel(channel);
    }
    if (const auto& texts = m_directory->textChannels(); !texts.isEmpty())
        directory.select_channel(texts.first().id);
    else
        showContent();
}

void Session::showRoleColors() {
    if (m_directory->selectingCachedServer())
        return;
    QHash<qint64, QString> colors;
    if (m_messages->place() == Messages::Place::Channel) {
        const auto& directory = m_directory->core();
        if (const auto* document = directory.document(); document && !directory.ended())
            colors = DirectoryMembers::roleColors(document);
    }
    m_messages->setRoleColors(colors);
}

void Session::syncChannelContext(bool forChannel, bool refresh) {
    std::vector<handlers::User> users;
    std::vector<handlers::ServerRole> mentionRoles;
    QHash<qint64, QString> colors;
    if (forChannel) {
        const auto& directory = m_directory->core();
        if (const auto& members = directory.channel_members())
            for (const auto& member : *members) users.push_back(m_users->cache().newest(member.user));
        else if (!directory.roles_supported()) {
            if (const auto* document = directory.document())
                for (const auto& member : document->members) users.push_back(m_users->cache().newest(member.user));
        }
        if (const auto* document = directory.document(); document && !directory.ended()) {
            mentionRoles = document->roles.value_or(std::vector<handlers::ServerRole>{});
            colors = DirectoryMembers::roleColors(document);
        }
    }
    m_messages->setChannelContext(users, mentionRoles, colors, refresh);
}

Session::Content Session::content() const {
    const auto& directory = m_directory->core();
    const auto& selection = directory.selection();
    if (!selection.server) {
        if (m_showPrivateCall && m_call && m_call->privateCall())
            return Content::PrivateCall;
        switch (m_messages->place()) {
            case Messages::Place::Direct:
                return Content::Direct;
            case Messages::Place::Group:
                return Content::Group;
            case Messages::Place::None:
            case Messages::Place::Channel:
                return Content::Home;
        }
    }
    if (!selection.channel) {
        if (m_directory->selectingCachedServer() && (m_channelPending || !directory.document()))
            return m_content;
        return m_channelPending ? Content::OpeningChannel : Content::ServerHome;
    }
    const auto* channel = directory.channel(*selection.channel);
    if (channel && channel->kind == handlers::ChannelKind::Text)
        return Content::TextChannel;
    if (channel && channel->kind == handlers::ChannelKind::Space && m_spaceScene->live() &&
        m_spaceScene->serverId() == selection.server->value && m_spaceScene->channelId() == selection.channel->value)
        return Content::SpaceChannel;
    if (m_call && m_call->serverId() == *selection.server && m_call->channelId() == *selection.channel)
        return Content::VoiceChannel;
    if (channel && channel->kind == handlers::ChannelKind::Voice &&
        directory.has_permission(handlers::Permission::ViewChannel, *selection.channel))
        return Content::VoiceChannelPreview;
    return directory.document() ? Content::ServerHome : Content::OpeningChannel;
}

Soundboard* Session::soundboard() const { return m_soundboard; }

void Session::showContent() {
    const auto content = this->content();
    m_messages->setShown(content == Content::Direct || content == Content::Group || content == Content::TextChannel ||
                         voiceChannelChatOpen());
    if (std::exchange(m_content, content) != content)
        emit contentChanged();
}

bool Session::voiceChannelChatOpen() const { return m_voiceChat.has_value(); }

bool Session::canOpenVoiceChat(handlers::ServerId server, handlers::ChannelId channel) const {
    const auto& directory = m_directory->core();
    return directory.selection().server == server && directory.is_voice_channel(channel) &&
           directory.has_permission(handlers::Permission::ViewChannel, channel);
}

void Session::showChannelChat(handlers::ServerId server, handlers::ChannelId channel) {
    // Reopening the parent channel would exit the current thread.
    const auto& messages = m_messages->core();
    if (messages.open_server() != server || messages.open_channel() != channel) {
        // Apply the target server's mentions and role colors before opening so
        // openChannel builds and publishes the timeline once instead of four times.
        syncChannelContext(true, false);
        m_messages->openChannel(static_cast<int>(server.value), static_cast<int>(channel.value));
    }
}

void Session::openVoiceChannelChat(int serverId, int channelId) {
    const handlers::ServerId server{serverId};
    const handlers::ChannelId channel{channelId};
    if (!canOpenVoiceChat(server, channel))
        return;

    const bool wasOpen = voiceChannelChatOpen();
    m_voiceChat = VoiceChat{server, channel};
    auto& directory = m_directory->core();
    if (directory.selection().channel == channel)
        showChannelChat(server, channel);
    else
        directory.select_channel(channel);

    if (!wasOpen && m_voiceChat)
        emit voiceChannelChatOpenChanged();
    showContent();
}

void Session::closeVoiceChannelChat() {
    if (!m_voiceChat)
        return;

    m_voiceChat.reset();
    m_messages->close();
    emit voiceChannelChatOpenChanged();
    showContent();
}

void Session::openDirect(int userId) {
    m_showPrivateCall = false;
    m_messages->openDirect(userId);
    m_directory->selectServer(-1);
    showContent();
}

void Session::openGroup(int conversationId) {
    m_showPrivateCall = false;
    m_messages->openGroup(conversationId);
    m_directory->selectServer(-1);
    showContent();
}

void Session::showHome() {
    m_lastDirect.reset();
    m_lastGroup.reset();
    m_showPrivateCall = false;
    m_messages->close();
    m_directory->selectServer(-1);
    showContent();
}

void Session::openServer(int serverId) {
    m_directory->selectServerWithoutChannel(serverId);
    m_directory->selectChannel(-1);
    // Opening the mobile topic list must not restore and mark a chat as read.
    m_channelPending = false;
    showContent();
}

void Session::openChannelLink(handlers::ServerId server,
                              handlers::ChannelId channel,
                              std::optional<handlers::SpaceRoomTarget> room,
                              bool openVoiceChat) {
    auto& directory = m_directory->core();
    if (!directory.server(server))
        return m_notices->show(tr("You are not a member of that server."));
    directory.select_server(server);
    directory.select_channel(channel);
    m_linkedChannel = ChannelLink{channel, room, openVoiceChat};
    joinLinkedChannel();
}

void Session::joinLinkedChannel() {
    const auto& directory = m_directory->core();
    const auto selection = directory.selection();
    const auto* document = directory.document();
    if (!m_linkedChannel || !selection.server || !document || document->id != *selection.server)
        return;
    const auto [channel, room, openVoiceChat] = *std::exchange(m_linkedChannel, std::nullopt);
    const auto* target = directory.channel(channel);
    if (target && target->kind == handlers::ChannelKind::Space && !m_directory->spacesEnabled()) {
        m_directory->selectChannel(-1);
        return;
    }
    if (selection.channel == channel && target && target->kind == handlers::ChannelKind::Space)
        enterSpace(static_cast<int>(selection.server->value), static_cast<int>(channel.value), room, room.has_value());
    else if (selection.channel == channel && !room && directory.is_voice_channel(channel)) {
        if (openVoiceChat)
            openVoiceChannelChat(static_cast<int>(selection.server->value), static_cast<int>(channel.value));
        else
            joinVoiceChannel(static_cast<int>(selection.server->value), static_cast<int>(channel.value));
    }
}

void Session::onServersChanged() {
    followSpace();
    m_messages->core().servers(m_directory->core().servers());
    if (m_previewOwners.hasRoomStream() &&
        !m_directory->core().server(handlers::ServerId{m_directory->selectedServerId()}))
        stopRoomStreamPreview();
    m_callService.servers_listed(m_directory->serverIds());
}

void Session::shutdown(bool notify) {
    if (ended())
        return;

    m_connectionStage = ConnectionStage::Ended;
    m_usersRefresh.stop();
    m_usersRefreshSpace = false;
    m_usersRefreshRosters = false;
    m_usersRefreshPrivateCalls = false;
    m_ringingExpiry.stop();
    m_spaceHeartbeat.stop();
    m_spaceMovementTimer.stop();
    m_spaceWasClosed = true;
    m_inviteVoice.end();
    m_soundboard->end();
    m_pendingMonitor = 0;
    clearPreviewOwners(true);
    ++m_callRequest;
    ++m_spaceRequest;
    ++m_spaceVisit;
    m_linkedChannel.reset();
    m_spaceRosters.clear();
    if (notify)
        emit spaceRostersChanged();
    if (m_spaceService)
        m_spaceService->end();
    if (notify)
        m_spaceScene->clearLive();
    m_privateCalls.end();
    m_ringing.end();
    ++m_pokeRequest;
    if (m_pokeTransfer && m_pokeTransfer->abort)
        m_pokeTransfer->abort();
    m_pokeTransfer.reset();
    if (m_pokePending) {
        m_pokePending = false;
        if (notify)
            emit pokeChanged();
    }
    m_activities->end();
    m_callService.end();
    if (m_call) {
        stopCall();
        if (notify)
            emit callChanged();
    }
    if (m_calls)
        m_calls->stopRoomStreamPreview();
    m_gateway->end();
    m_voiceRooms->core().end();
    if (notify) {
        m_voiceChannels->setServerActivity({});
        m_directory->end();
        m_messages->end();
        m_profile->end();
    } else {
        m_directory->core().end();
        m_messages->core().end();
    }
    m_users->cache().end();
}

void Session::end() { shutdown(true); }

Profile* Session::profile() const { return m_profile; }
Directory* Session::directory() const { return m_directory; }
VoiceRooms* Session::voiceRooms() const { return m_voiceRooms; }
VoiceChannels* Session::voiceChannels() const { return m_voiceChannels; }
Activities* Session::activities() const { return m_activities; }
UserDirectory* Session::users() const { return m_users; }
void Session::reconnectGateway() {
    if (!ended())
        m_gateway->reconnect();
}

void Session::releaseProxyPreviews() {
    if (!ended())
        clearPreviewOwners(true);
}

void Session::routeChanged(bool replaceTransports) {
    if (ended())
        return;

    if (replaceTransports)
        releaseProxyPreviews();
    if (m_call && m_call->id() && !m_call->ended())
        m_calls->routeChanged(m_call->id(), replaceTransports);
    m_gateway->reconnect();
}

Gateway* Session::gateway() const { return m_gateway; }
Call* Session::call() const { return m_call; }
Messages* Session::messages() const { return m_messages; }
bool Session::ended() const { return m_connectionStage == ConnectionStage::Ended || m_callService.ended(); }
