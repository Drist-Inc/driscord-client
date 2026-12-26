#include "app/Notices.h"
#include "call/room_events.hpp"
#include "calls/CallBackend.h"
#include "data/UserDirectory.h"
#include "session/AuthManager.h"
#include "session/Session.h"
#include "utils/log.hpp"

#include <QDateTime>
#include <QPointer>
#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

namespace {
    namespace call = driscord::call;
    using call::EndReason;
    using call::InviteVoiceTracker;

    QString endNotice(EndReason reason, bool privateCall) {
        switch (reason) {
            case EndReason::Left:
                return {};
            case EndReason::SessionReplaced:
                return privateCall
                           ? Session::tr("You joined this call from somewhere else, so Driscord left it here.")
                           : Session::tr(
                                 "You joined this voice channel from somewhere else, so Driscord left it here.");
            case EndReason::Disconnected:
                return Session::tr("The server ended the call.");
            case EndReason::Afk:
                return Session::tr("You went AFK and were disconnected from the voice channel.");
            case EndReason::NoLongerAllowed:
                return privateCall ? Session::tr("You can no longer join this call.")
                                   : Session::tr("You can no longer join this voice channel.");
            case EndReason::TokenUnavailable:
                return privateCall ? Session::tr("Could not renew the session to join the call.")
                                   : Session::tr("Could not renew the session to join the voice channel.");
        }
        LOG_ERROR() << "[call] ended for an unknown reason" << static_cast<int>(reason);
        return {};
    }
} // namespace

void Session::initCalls() {
    connect(m_directory, &Directory::inviteAccepted, this, &Session::handleInviteAccepted);
    connect(m_directory, &Directory::inviteAcceptanceStarted, this, [this] { m_inviteVoice.reset_operation(); });
    connect(m_directory, &Directory::selectionChanged, this, [this] {
        m_inviteVoice.note_selection_changed();
        followInviteVoice();
    });
    connect(m_directory, &Directory::voiceChannelsChanged, this, &Session::followInviteVoice);
    connect(m_directory, &Directory::rolesChanged, this, &Session::followInviteVoice);

    connect(this, &Session::callChanged, m_soundboard, [this] { m_soundboard->setCall(m_call); });
    connect(m_gateway, &Gateway::soundboardReceived, m_soundboard, &Soundboard::receive);

    m_ringingExpiry.setSingleShot(true);
    m_ringingExpiry.setTimerType(Qt::PreciseTimer);
    connect(&m_ringingExpiry, &QTimer::timeout, this, [this] {
        if (ended())
            return;
        announceCalls();
        if (!ended())
            emit privateCallsChanged();
    });

    connect(m_gateway, &Gateway::transportReady, this, [this](bool ready) {
        m_gatewayReady = ready;
        announceCalls();
    });
    connect(m_gateway, &Gateway::callsSnapshot, this, [this](const auto& calls) {
        m_privateCalls.replace(calls);
        for (const auto& call : calls) {
            for (const auto user : call.participant_ids) m_users->cache().want(user);
            for (const auto user : call.ringing_user_ids) m_users->cache().want(user);
            if (m_call)
                m_call->updatePrivateCall(call);
        }
    });
    connect(m_gateway, &Gateway::callReceived, this, [this](const auto& call) {
        m_privateCalls.update(call);
        for (const auto user : call.participant_ids) m_users->cache().want(user);
        for (const auto user : call.ringing_user_ids) m_users->cache().want(user);
        if (m_call)
            m_call->updatePrivateCall(call);
    });
}

void Session::callConversation() {
    if (restoring() || ended() || callPending())
        return;

    if (conversationCalling()) {
        showCallChannel();
        return;
    }

    if (m_messages->place() == Messages::Place::Group) {
        m_privateCalls.start(handlers::ConversationId{m_messages->groupId()});
        return;
    }

    if (m_messages->place() != Messages::Place::Direct || m_messages->savedMessages() ||
        m_messages->core().blocked(handlers::UserId{m_messages->peerId()}))
        return;

    m_privateCalls.start_direct(handlers::UserId{m_messages->peerId()});
}

void Session::acceptCall(int callId) {
    if (restoring() || ended())
        return;

    const auto request = m_callRequest;
    emit incomingCallStopped(callId);
    if (ended() || m_callRequest != request)
        return;

    m_privateCalls.accept(handlers::PrivateCallId{callId});
}

void Session::declineCall(int callId) {
    if (restoring() || ended())
        return;

    emit incomingCallStopped(callId);
    if (ended())
        return;

    m_privateCalls.decline(handlers::PrivateCallId{callId});
}

QString Session::privateCallTitle(const handlers::PrivateCall& call) const {
    for (const auto& group : m_messages->core().groups())
        if (group.id == call.conversation_id && group.name && !group.name->empty())
            return QString::fromStdString(*group.name);

    QStringList names;
    std::vector<handlers::UserId> others = call.participant_ids;
    others.insert(others.end(), call.ringing_user_ids.begin(), call.ringing_user_ids.end());
    for (const auto user : others) {
        if (user.value == m_auth->userId())
            continue;
        if (const auto shown = m_users->user(user))
            names.append(shown->value(QStringLiteral("displayName")).toString());
    }
    names.removeDuplicates();
    return names.isEmpty() ? tr("Private call") : names.join(QStringLiteral(", "));
}

QVariantList Session::privateCalls() const {
    QVariantList result;
    const handlers::UserId self{m_auth->userId()};
    const auto now = std::chrono::system_clock::now();
    for (const auto& call : m_privateCalls.available()) {
        const bool incoming = driscord::calls::is_incoming_ringing(call, self, now);
        result.append(QVariantMap{
            {QStringLiteral("id"), static_cast<int>(call.id.value)},
            {QStringLiteral("conversationId"), static_cast<int>(call.conversation_id.value)},
            {QStringLiteral("title"), privateCallTitle(call)},
            {QStringLiteral("incoming"), incoming},
            {QStringLiteral("ringing"), call.state == handlers::PrivateCallState::Ringing},
            {QStringLiteral("current"), m_call && m_call->privateCall() && m_call->privateCallId() == call.id},
        });
    }
    return result;
}

bool Session::callPending() const { return m_privateCalls.pending(); }

bool Session::conversationCalling() const {
    const auto active = m_privateCalls.active();
    if (!active || !m_call || !m_call->privateCall())
        return false;

    if (m_messages->place() == Messages::Place::Group)
        return active->conversation_id.value == m_messages->groupId();

    if (m_messages->place() != Messages::Place::Direct || m_messages->savedMessages() ||
        std::ranges::any_of(m_messages->core().groups(),
                            [&active](const auto& group) { return group.id == active->conversation_id; }))
        return false;

    const handlers::UserId peer{m_messages->peerId()};
    return std::ranges::find(active->participant_ids, peer) != active->participant_ids.end() ||
           std::ranges::find(active->ringing_user_ids, peer) != active->ringing_user_ids.end();
}

void Session::announceCalls() {
    if (ended())
        return;

    std::optional<handlers::PrivateCall> activeOutgoing;
    if (const auto active = m_privateCalls.active();
        m_call && !m_call->ended() && m_call->state() != Call::State::Reconnecting && m_call->privateCall() && active &&
        active->id == m_call->privateCallId()) {
        activeOutgoing = *active;
    }

    const auto available = m_privateCalls.available();
    m_ringing.reconcile(handlers::UserId{m_auth->userId()},
                        available,
                        activeOutgoing,
                        m_gatewayReady,
                        std::chrono::system_clock::now());
}

void Session::startPrivateCall(const handlers::PrivateCall& info) {
    const auto request = ++m_callRequest;
    const auto callId = info.id;

    exitCurrentSpace();
    if (ended() || m_callRequest != request)
        return;

    m_callService.leave();
    if (ended() || m_callRequest != request)
        return;

    stopCall();
    if (ended() || m_callRequest != request || !m_calls)
        return;

    const auto active = m_privateCalls.active();
    if (!active || active->id != callId)
        return;

    const auto id = m_calls->joinPrivate(m_auth->identity() ? *m_auth->identity() : handlers::User{});
    auto* call = new Call(m_calls, m_auth, m_directory, m_users, m_profile, m_notices, id, {}, {}, this, *active);
    call->setPrivateName(privateCallTitle(*active));
    followCall(call);
    m_showPrivateCall = true;
    m_directory->selectServer(-1);
    emit callChanged();
    showContent();
}

void Session::showCallChat() {
    if (!m_call || !m_call->privateCall())
        return;

    const auto active = m_privateCalls.active();
    if (!active)
        return;

    for (const auto& group : m_messages->core().groups()) {
        if (group.id == active->conversation_id) {
            openGroup(static_cast<int>(group.id.value));
            return;
        }
    }

    const handlers::UserId self{m_auth->userId()};
    for (const auto user : active->participant_ids) {
        if (user != self) {
            openDirect(static_cast<int>(user.value));
            return;
        }
    }

    for (const auto user : active->ringing_user_ids) {
        if (user != self) {
            openDirect(static_cast<int>(user.value));
            return;
        }
    }
}

void Session::inviteToCall(int userId) {
    if (restoring() || ended() || userId <= 0 || userId == m_auth->userId())
        return;

    if (m_call && m_call->privateCall()) {
        const auto active = m_privateCalls.active();
        if (!active)
            return;
        const auto group = std::ranges::find_if(m_messages->core().groups(), [&active](const auto& value) {
            return value.id == active->conversation_id;
        });
        m_privateCalls.invite(handlers::UserId{userId}, group != m_messages->core().groups().end());
        return;
    }

    if (m_call && m_call->spaceRoomId() > 0) {
        if (!m_directory->spacesEnabled() || !m_spaceService->document())
            return;
        const auto& rooms = m_spaceService->document()->rooms;
        const auto room = std::ranges::find(rooms, m_call->spaceRoomId(), &driscord::spaces::Room::id);
        if (room == rooms.end())
            return;
        const auto link = m_directory->channelLink(m_call->serverId(), m_call->spaceChannelId()) +
                          QStringLiteral("/floors/%1/rooms/%2").arg(room->floor).arg(m_call->spaceRoomId());
        m_messages->core().send_direct(handlers::UserId{userId}, link.toStdString());
    } else if (m_call) {
        m_messages->core().send_direct(handlers::UserId{userId},
                                       m_directory->channelLink(m_call->serverId(), m_call->channelId()).toStdString());
    }
}

void Session::pokeUser(int serverId, int userId, const QString& message) {
    if (restoring() || ended() || m_pokePending)
        return;

    if (userId <= 0 || userId == m_auth->userId())
        return failPoke(serverId, userId, tr("You cannot poke yourself."));

    const auto& directory = m_directory->core();
    const handlers::ServerId server{serverId};
    const handlers::UserId user{userId};
    const auto* document = directory.document();
    if (!document || document->id != server || directory.selection().server != server)
        return failPoke(serverId, userId, tr("Select the server where this user is in voice."));

    std::vector<handlers::ChannelId> voiceChannels;
    for (const auto& channel : document->channels) {
        if (directory.is_voice_channel(channel.id) &&
            directory.has_permission(handlers::Permission::ViewChannel, channel.id))
            voiceChannels.push_back(channel.id);
    }

    const auto presence = m_voiceRooms->core().member_in_server(user, server, voiceChannels);
    if (!presence || presence->peer.user.id != std::optional(user))
        return failPoke(serverId, userId, tr("That user is no longer in a voice channel on this server."));

    const auto* channel = directory.server_channel(server, presence->channel_id);
    if (channel && (!directory.is_voice_channel(channel->id) ||
                    !directory.has_permission(handlers::Permission::ViewChannel, channel->id)))
        return failPoke(serverId, userId, tr("That voice channel is no longer available."));

    if (message.toUcs4().size() > 256)
        return failPoke(serverId, userId, tr("Poke messages can be up to 256 characters."));

    const auto bodyMessage =
        message.trimmed().isEmpty() ? std::optional<std::string>{} : std::optional(message.toStdString());
    m_pokePending = true;
    const auto request = ++m_pokeRequest;
    m_pokeTransfer = std::make_shared<driscord::api::Transfer>();
    emit pokeChanged();

    QPointer<Session> self(this);
    driscord::api::SendOptions options{};
    options.transfer = m_pokeTransfer;
    m_api.poke_user(
        handlers::PokeUser{
            .server_id = server,
            .channel_id = presence->channel_id,
            .body =
                handlers::PokeUserRequest{
                    .user_id = user,
                    .message = bodyMessage,
                },
        },
        [self, request, serverId, userId](const driscord::api::Answer<handlers::PokeUser>& reply) {
            if (!self || request != self->m_pokeRequest)
                return;
            self->m_pokeTransfer.reset();
            self->m_pokePending = false;
            emit self->pokeChanged();
            if (reply) {
                emit self->pokeSent(serverId, userId);
                return;
            }
            const auto status = reply.error().status.value_or(0);
            QString reason = tr("Could not send the poke.");
            if (status == 429)
                reason = tr("Please wait before sending another poke.");
            emit self->pokeFailed(serverId, userId, reason);
        },
        std::move(options));
}

bool Session::pokePending() const { return m_pokePending; }

void Session::failPoke(int serverId, int userId, const QString& reason) { emit pokeFailed(serverId, userId, reason); }

void Session::showCallChannel() {
    if (!m_call)
        return;

    if (m_call->privateCall()) {
        m_showPrivateCall = true;
        m_directory->selectServer(-1);
        showContent();
        return;
    }

    auto& directory = m_directory->core();
    directory.select_server(m_call->serverId());
    directory.select_channel(m_call->spaceChannelId().value > 0 ? m_call->spaceChannelId() : m_call->channelId());
}

void Session::showCall() {
    std::optional<handlers::PresenceRoom> localRoom;
    if (m_call && !m_call->privateCall() && !m_call->ended() &&
        (m_call->connected() || m_call->participants()->rowCount() > 0)) {
        localRoom = handlers::PresenceRoom{
            .server_id = m_call->serverId(),
            .channel_id = m_call->channelId(),
            .elapsed_ms = 0,
            .peers = {},
        };
        const auto* participants = m_call->participants();
        for (int row = 0; row < participants->rowCount(); ++row) {
            const auto key = participants->index(row).data(Participants::KeyRole).toString();
            const auto participant = participants->participant(key);
            if (!participant)
                continue;
            handlers::Peer peer{
                .id = handlers::PeerId{participant->peer_id},
                .user = participant->user,
                .voice = participant->voice,
                .publishing = {},
                .watching = std::nullopt,
            };
            if (driscord::call::streaming(participant->stream))
                peer.publishing.push_back(handlers::ConnectionId::Screen);
            if (participant->camera)
                peer.publishing.push_back(handlers::ConnectionId::Camera);
            localRoom->peers.push_back(std::move(peer));
        }
    }

    m_voiceRooms->core().set_local_room(handlers::UserId{m_auth->userId()}, std::move(localRoom));
    if (!m_call || m_call->privateCall()) {
        m_voiceChannels->setCall(std::nullopt);
        return;
    }

    m_voiceChannels->setCall(VoiceChannels::CallPlace{
        .serverId = static_cast<int>(m_call->serverId().value),
        .channelId = static_cast<int>(m_call->channelId().value),
        .participants = m_call->participants(),
        .roomElapsedMs = m_call->roomStartedAtMs() >= 0
                             ? std::optional<qint64>(QDateTime::currentMSecsSinceEpoch() -
                                                     static_cast<qint64>(m_call->roomStartedAtMs()))
                             : std::nullopt,
    });
}

void Session::joinVoiceChannel(int serverId, int channelId) {
    m_inviteVoice.clear_active();
    if (restoring() || ended())
        return;

    const auto request = ++m_callRequest;
    m_privateCalls.leave();
    if (ended() || m_callRequest != request)
        return;

    const handlers::ServerId server{serverId};
    const handlers::ChannelId channel{channelId};
    auto& directory = m_directory->core();
    if (directory.selection().server == server && directory.is_voice_channel(channel))
        directory.select_channel(channel);
    if (ended() || m_callRequest != request)
        return;

    m_callService.join_voice_channel(server,
                                     channel,
                                     directory.is_voice_channel(channel) &&
                                         directory.has_permission(handlers::Permission::Connect, channel));
}

void Session::handleInviteAccepted(qint64 serverId, qint64 targetChannelId, quint64 operationId) {
    m_inviteVoice.begin_acceptance(operationId);
    if (ended() || restoring() || !targetChannelId)
        return;

    auto& directory = m_directory->core();
    const handlers::ServerId server{serverId};
    const handlers::ChannelId channel{targetChannelId};
    if (directory.selection().server != server)
        return;

    if (!directory.is_voice_channel(channel) || !directory.has_permission(handlers::Permission::ViewChannel, channel) ||
        !directory.has_permission(handlers::Permission::Connect, channel)) {
        failInviteVoice();
        return;
    }

    if (m_call && !m_call->privateCall() && !m_call->spaceRoomId() && m_call->serverId() == server &&
        m_call->channelId() == channel && m_call->connected()) {
        directory.select_channel(channel);
        return;
    }

    const auto expectedSelection = m_inviteVoice.expected_selection(directory.selection().channel != channel);
    const auto expectedCallRequest = m_callRequest + 1;
    joinVoiceChannel(static_cast<int>(serverId), static_cast<int>(targetChannelId));
    if (ended() || !m_inviteVoice.matches_acceptance(operationId, expectedSelection) ||
        m_callRequest != expectedCallRequest || directory.selection().server != server ||
        directory.selection().channel != channel)
        return;

    if (m_call && !m_call->privateCall() && !m_call->spaceRoomId() && m_call->serverId() == server &&
        m_call->channelId() == channel && !m_call->ended() && !m_call->connected())
        m_inviteVoice.track(operationId, expectedSelection, m_call->id());
}

void Session::followInviteVoice() {
    if (!m_call || !m_inviteVoice.is_active(m_call->id()))
        return;

    auto& directory = m_directory->core();
    const auto server = m_call->serverId();
    const auto channel = m_call->channelId();
    const auto* target = directory.server_channel(server, channel);
    const auto permissions = directory.channel_permissions(server, channel);
    if (!target || target->kind != handlers::ChannelKind::Voice ||
        (permissions && (std::ranges::find(*permissions, handlers::Permission::ViewChannel) == permissions->end() ||
                         std::ranges::find(*permissions, handlers::Permission::Connect) == permissions->end()))) {
        failInviteVoice();
        return;
    }

    if (directory.selection().server != server || directory.selection().channel != channel)
        m_inviteVoice.clear_active();
}

void Session::failInviteVoice() {
    m_inviteVoice.mark_presented();
    emit inviteVoiceUnavailable(
        tr("Could not connect to the voice channel. You joined the server and can choose another available channel."));
}

void Session::startCall(handlers::ServerId server, handlers::ChannelId channel) {
    if (ended() || !m_calls)
        return;

    const auto id = m_calls->join(server, channel, m_auth->identity() ? *m_auth->identity() : handlers::User{});
    auto* call = new Call(m_calls, m_auth, m_directory, m_users, m_profile, m_notices, id, server, channel, this);
    followCall(call);
}

bool Session::startSpaceCall(driscord::call::SessionCalls::Room room) {
    const auto request = ++m_callRequest;
    const auto server = m_spaceService ? m_spaceService->server() : handlers::ServerId{};
    const auto parentChannel = m_spaceService ? m_spaceService->channel() : handlers::ChannelId{};

    m_privateCalls.leave();
    if (ended() || m_callRequest != request || !m_spaceService || m_spaceService->server() != server ||
        m_spaceService->channel() != parentChannel || !server.value || !parentChannel.value)
        return false;

    stopCall();
    if (ended() || m_callRequest != request || !m_spaceService || m_spaceService->server() != server ||
        m_spaceService->channel() != parentChannel || !m_calls)
        return false;

    const auto id = m_calls->join(server, room.channel, m_auth->identity() ? *m_auth->identity() : handlers::User{});
    auto* call = new Call(m_calls,
                          m_auth,
                          m_directory,
                          m_users,
                          m_profile,
                          m_notices,
                          id,
                          server,
                          room.channel,
                          this,
                          std::nullopt,
                          room.id,
                          parentChannel);
    connect(call, &Call::spaceTargetChanged, this, [this] { m_spaceService->refresh(); });
    followCall(call);
    return true;
}

void Session::followCall(Call* call) {
    connect(call, qOverload<EndReason>(&Call::ended), this, [this, call](EndReason reason) {
        onCallEnded(call, reason);
    });
    connect(call, &Call::stateChanged, this, [this, call] {
        if (call == m_call) {
#ifdef Q_OS_WASM
            if (call->connected()) {
                const auto notice = m_notices->text();
                if (notice == endNotice(EndReason::SessionReplaced, false) ||
                    notice == endNotice(EndReason::SessionReplaced, true))
                    m_notices->dismiss();
            }
#endif
            if (call->connected())
                m_inviteVoice.on_connected(call->id());
            showCall();
            announceCalls();
            updateMonitorVideos();
            openPendingMonitor();
        }
    });

    const auto rosterChanged = [this, call] {
        if (call == m_call) {
            showCall();
            showSpace();
            openPendingMonitor();
        }
    };
    auto* participants = call->participants();
    connect(participants, &QAbstractItemModel::rowsInserted, this, rosterChanged);
    connect(participants, &QAbstractItemModel::rowsRemoved, this, rosterChanged);
    connect(participants, &QAbstractItemModel::modelReset, this, rosterChanged);
    connect(participants,
            &QAbstractItemModel::dataChanged,
            this,
            [this, call](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
                if (call != m_call)
                    return;
                const auto affects = [&roles](std::initializer_list<int> relevant) {
                    return roles.isEmpty() ||
                           std::ranges::any_of(relevant, [&roles](int role) { return roles.contains(role); });
                };
                const bool callAffected = affects({Participants::KeyRole,
                                                   Participants::PeerIdRole,
                                                   Participants::UserIdRole,
                                                   Participants::VoiceRole,
                                                   Participants::StreamingRole,
                                                   Participants::CameraRole});
                const bool spaceOpen = m_spaceService && m_spaceService->document().has_value();
                const bool inSpaceCall = spaceOpen && call->spaceChannelId() == m_spaceService->channel() &&
                                         call->serverId() == m_spaceService->server();
                const bool spaceAffected =
                    (spaceOpen && callAffected) ||
                    (inSpaceCall && affects({Participants::SpeakingRole, Participants::WatchingRole}));
                const bool monitorAffected =
                    m_pendingMonitor != 0 && affects({Participants::KeyRole, Participants::StreamingRole});
                if (!callAffected && !spaceAffected && !monitorAffected)
                    return;
                if (callAffected)
                    showCall();
                if (spaceAffected)
                    showSpace();
                if (monitorAffected)
                    openPendingMonitor();
            });

    m_call = call;
    if (!call->privateCall())
        m_activities->setCall(call);
}

void Session::stopCall() {
    auto* call = std::exchange(m_call, nullptr);
    m_showPrivateCall = false;
    m_activities->setCall(nullptr);
    if (call)
        call->leave();
}

void Session::leaveCall() {
    m_inviteVoice.clear_active();
    m_pendingMonitor = 0;
    const auto request = ++m_callRequest;
    const auto* const previousCall = m_call;

    m_privateCalls.leave();
    if (ended() || (m_callRequest != request && (!previousCall || m_call != previousCall)))
        return;

    m_callService.leave();
    if (ended() || m_callRequest != request)
        return;

    showCall();
    showContent();
}

void Session::onCallEnded(Call* call, EndReason reason) {
    const bool current = call == m_call;
    const auto outcome = m_inviteVoice.on_call_ended(call->id(), current, reason);
    if (current) {
        m_call = nullptr;
        m_showPrivateCall = false;
        if (!call->privateCall())
            m_callService.call_ended(reason);
        if (!m_call || m_call->privateCall())
            m_activities->setCall(nullptr);
        if (call->privateCall()) {
            m_privateCalls.leave();
        } else if (reason == EndReason::SessionReplaced && !ended()) {
            m_voiceRooms->core().member_replaced(handlers::UserId{m_auth->userId()}, call->channelId());
        }
        const auto presentNotice = [this, call, reason](InviteVoiceTracker::EndOutcome result) {
            switch (result) {
                case InviteVoiceTracker::EndOutcome::SuppressNotice:
                    return;
                case InviteVoiceTracker::EndOutcome::AfkNotice:
                    m_notices->inform(endNotice(reason, false));
                    return;
                case InviteVoiceTracker::EndOutcome::InviteUnavailable:
                    failInviteVoice();
                    return;
                case InviteVoiceTracker::EndOutcome::NormalNotice:
                    if (const QString notice = endNotice(reason, call->privateCall()); !notice.isEmpty())
                        m_notices->show(notice);
                    return;
            }
            LOG_ERROR() << "[call] unknown invite end outcome" << static_cast<int>(result);
        };
        presentNotice(outcome);
    }

    if (current)
        emit callChanged();
    call->deleteLater();
}
