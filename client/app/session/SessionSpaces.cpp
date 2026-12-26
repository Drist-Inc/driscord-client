#include "app/Notices.h"
#include "calls/CoreVoiceMode.h"
#include "data/UserDirectory.h"
#include "session/AuthManager.h"
#include "session/Session.h"
#include "spaces/SpaceAvatars.h"
#include "spaces/SpaceEditSession.h"
#include "utils/log.hpp"

#include <QSet>
#include <QUrl>
#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace {
    QString spaceResourceStatus(const driscord::spaces::Service& service) {
        using Phase = driscord::spaces::Resources::Phase;
        switch (service.resource_phase()) {
            case Phase::Manifest:
                return Session::tr("Fetching Space manifest…");
            case Phase::Cache:
                return Session::tr("Checking cached Space resources…");
            case Phase::Downloading:
                return Session::tr("Fetching Space resources: %1 / %2")
                    .arg(service.resource_completed())
                    .arg(service.resource_total());
            case Phase::Idle:
            case Phase::Ready:
            case Phase::Failed:
                return {};
        }
        LOG_ERROR() << "Unknown Space resource phase" << static_cast<int>(service.resource_phase());
        return {};
    }
} // namespace

bool Session::spaceDraftActive() const {
    const auto* editor = m_spaceScene->editor();
    return editor->editing() && m_directory->spacesEnabled() &&
           spacePermission(editor->roomEditing() ? handlers::Permission::ManageSpaceRooms
                                                 : handlers::Permission::EditSpaces) &&
           m_directory->selectedServerId() == m_spaceScene->serverId() &&
           m_directory->selectedChannelId() == m_spaceScene->channelId();
}

void Session::initSpaceService(AuthManager* auth, ApiClient* api) {
    m_spaceResourceCache = std::make_unique<SpacesResourceCache>();
    m_spaceService = std::make_unique<driscord::spaces::Service>(
        handlers::UserId{auth->loggedIn() ? auth->userId() : auth->restoringUserId()},
        handlers::RestApi(*api),
        driscord::spaces::Service::Listener{
            .changed =
                [this] {
                    const auto phase = m_spaceService->phase();
                    m_gateway->watchSpace(phase == driscord::spaces::Service::Phase::Closed ||
                                                  phase == driscord::spaces::Service::Phase::Ended
                                              ? std::nullopt
                                              : std::optional{m_spaceService->channel()});
                    showSpace();
                },
            .layout =
                [this](const auto& document, driscord::spaces::Service::LayoutChange) {
                    m_spaceScene->editor()->setLiveLayout(document);
                },
            .movement =
                [this](const driscord::spaces::Motion& motion) {
                    auto value = motion;
                    if (value.user_id == m_auth->userId())
                        value.user_id = 0;
                    m_spaceScene->avatars()->animateMovement(value);
                },
            .failed =
                [this](const auto& error) {
                    m_pendingMonitor = 0;
                    m_callService.cancel_space_join();
                    if (m_spaceService->phase() == driscord::spaces::Service::Phase::Failed) {
                        m_spaceScene->editor()->setEditing(false);
                        m_spaceScene->editor()->setLivePermissions(false, false);
                    }
                    m_spaceScene->editor()->setLiveStatus(SpacesScene::translatedMessage(error), false);
                },
            .resources = [this](auto catalog) { m_spaceScene->editor()->setResourceCatalog(std::move(catalog)); },
            .reconcile =
                [this](const auto& base, const auto& remote, int& room) {
                    if (!spaceDraftActive())
                        return driscord::spaces::DraftState::Inactive;
                    return m_spaceScene->editor()->reconcile(base, remote, room);
                },
            .draft = [this]() -> std::optional<driscord::spaces::SceneDocument> {
                if (!spaceDraftActive())
                    return std::nullopt;
                return m_spaceScene->editor()->document();
            },
            .editing_canvas = [this] { return spaceDraftActive() && m_spaceScene->editor()->canEdit(); },
            .retry_after = [this](auto delay, auto retry) { QTimer::singleShot(delay, this, std::move(retry)); },
            .refresh_deferred = [this] { return m_auth->refreshDeferred(); },
            .restored = [this] { followSpaceVoice(driscord::call::SessionCalls::SpaceJoin::Reselect); },
        },
        *m_spaceResourceCache);
    connect(m_spaceScene->editor(), &SpaceEditSession::downloadPackRequested, this, [this](const QString& pack) {
        m_spaceService->download_catalog(pack.toStdString());
    });
    connect(m_spaceScene->editor(), &SpaceEditSession::rotationRequested, this, [this](int object, quint64 request) {
        const auto draft = m_spaceScene->editor()->document();
        m_spaceService->rotate_draft(draft, object, [this, draft, request](auto result) {
            m_spaceScene->editor()->acceptRotation(request, draft, std::move(result));
        });
    });
    connect(m_spaceScene->editor(), &SpaceEditSession::retryResourcesRequested, this, [this] {
        m_spaceService->reload();
    });
    connect(m_spaceScene, &SpacesScene::moveRequested, this, [this](int x, int y, int floor, int voiceRoom) {
        if (!m_directory->spacesEnabled() || ended())
            return;
        if (voiceRoom)
            m_callService.enter_space(handlers::SpaceRoomTarget{.room_id = voiceRoom, .floor = floor});
        else
            m_callService.cancel_space_join();
        m_spaceService->move({x, y, floor});
    });
    connect(m_spaceScene->editor(), &SpaceEditSession::strokeFinished, this, [this] {
        m_spaceService->stroke_finished();
    });
    connect(m_spaceScene->editor(), &SpaceEditSession::saveRequested, this, [this] {
        if (m_directory->spacesEnabled() &&
            spacePermission(m_spaceScene->editor()->roomEditing() ? handlers::Permission::ManageSpaceRooms
                                                                  : handlers::Permission::EditSpaces))
            m_spaceService->save(m_spaceScene->editor()->document());
    });
    connect(m_spaceScene->editor(), &SpaceEditSession::roomSaveRequested, this, [this](int roomId) {
        if (!m_directory->spacesEnabled() || !spacePermission(handlers::Permission::ManageSpaceRooms) ||
            !m_spaceService->document() || m_spaceScene->editor()->busy())
            return;
        m_spaceService->save(m_spaceScene->editor()->document(), roomId);
    });
    connect(m_spaceScene->editor(), &SpaceEditSession::reloadRequested, this, [this] {
        if (m_directory->spacesEnabled())
            m_spaceService->reload();
    });
    connect(m_spaceScene, &SpacesScene::movementModeChanged, this, [this] {
        if (m_spaceService->moving())
            m_callService.cancel_space_join();
        m_spaceService->set_movement_mode(static_cast<driscord::spaces::MovementMode>(m_spaceScene->movementMode()));
    });
    m_spaceService->set_movement_mode(static_cast<driscord::spaces::MovementMode>(m_spaceScene->movementMode()));
    connect(m_spaceScene, &SpacesScene::movementStopped, this, [this] {
        if (m_spaceService->moving())
            m_callService.cancel_space_join();
        m_spaceService->stop_movement();
    });
    m_spaceMovementTimer.setInterval(25);
    m_spaceMovementTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_spaceMovementTimer, &QTimer::timeout, this, [this] { m_spaceService->advance_movement(); });
    m_spaceHeartbeat.setInterval(10000);
    connect(&m_spaceHeartbeat, &QTimer::timeout, this, [this] { m_spaceService->heartbeat(); });
    if (m_directory->spacesEnabled())
        m_spaceHeartbeat.start();
    connect(m_directory, &Directory::rolesChanged, this, [this] {
        const auto phase = m_spaceService->phase();
        m_spaceScene->editor()->setLivePermissions(
            (phase == driscord::spaces::Service::Phase::Ready || phase == driscord::spaces::Service::Phase::Saving) &&
                spacePermission(handlers::Permission::EditSpaces),
            (phase == driscord::spaces::Service::Phase::Ready || phase == driscord::spaces::Service::Phase::Saving) &&
                spacePermission(handlers::Permission::ManageSpaceRooms));
        followSpace();
        followSpaceVoice();
    });
    connect(m_directory, &Directory::spaceChannelsChanged, this, &Session::followSpace);
    connect(m_spaceScene, &SpacesScene::presenceChanged, this, [this] {
        if (!ended())
            emit spaceRostersChanged();
    });
    connect(m_gateway, &Gateway::spaceRoster, this, [this](const auto& frame) {
        if (ended() || !m_directory->spacesEnabled() || !m_spaceRosters.apply(frame))
            return;
        for (const auto& roster : frame.spaces)
            for (const auto& room : roster.rooms)
                for (const auto id : room.preview_user_ids) m_users->cache().want(id);
        emit spaceRostersChanged();
    });
    connect(m_directory, &Directory::spaceChannelsChanged, this, [this] {
        if (ended())
            return;
        std::vector<handlers::ChannelId> visible;
        for (const auto& item : m_directory->spaceChannels())
            visible.push_back(handlers::ChannelId{item.toMap().value("id").toInt()});
        m_spaceRosters.prune(handlers::ServerId{m_directory->selectedServerId()}, visible);
        emit spaceRostersChanged();
    });
    connect(m_gateway, &Gateway::spaceOccupancy, this, [this](const auto& frame) {
        if (!ended() && m_directory->spacesEnabled())
            m_spaceService->update(frame);
    });
    connect(m_gateway, &Gateway::spaceUpdated, this, [this](const auto& frame) {
        if (!ended() && m_directory->spacesEnabled())
            m_spaceService->invalidate(frame);
    });
    connect(m_gateway, &Gateway::spaceCatalogUpdated, this, [this] {
        if (!ended() && m_directory->spacesEnabled())
            m_spaceService->refresh();
    });
    connect(m_gateway, &Gateway::connected, this, [this](bool connected) {
        if (ended())
            return;
        if (!connected) {
            m_spaceRosters.clear();
            emit spaceRostersChanged();
        }
        if (connected && m_directory->spacesEnabled())
            m_spaceService->refresh();
    });
}

SpacesScene* Session::spaceScene() const { return m_spaceScene; }

bool Session::spacePermission(handlers::Permission permission) const {
    const auto& directory = m_directory->core();
    const auto* summary = directory.server(m_spaceService->server());
    if (!summary)
        return false;
    if (permission == handlers::Permission::EditSpaces || permission == handlers::Permission::ManageSpaceRooms) {
        return summary->permissions
                   ? std::ranges::find(*summary->permissions, permission) != summary->permissions->end()
                   : summary->role == handlers::Role::Owner;
    }
    if (const auto permissions = directory.channel_permissions(m_spaceService->server(), m_spaceService->channel()))
        return std::ranges::find(*permissions, permission) != permissions->end();
    if (summary->permissions)
        return false; // Wait for the current channel permission snapshot.
    return directory.server_channel(m_spaceService->server(), m_spaceService->channel()) != nullptr;
}

QVariantMap Session::spaceRosters() const {
    QVariantMap result;
    if (!m_directory->spacesEnabled() || ended())
        return result;
    for (const auto& [place, roster] : m_spaceRosters.entries()) {
        const auto* channel = m_directory->core().server_channel(place.first, place.second);
        if (!channel || channel->kind != handlers::ChannelKind::Space)
            continue;
        QVariantList rooms;
        QVariantList people;
        QSet<qlonglong> previewIds;
        int count = static_cast<int>(roster.other_count);
        for (const auto& room : roster.rooms) {
            count += static_cast<int>(room.count);
            QVariantList previews;
            for (const auto id : room.preview_user_ids) {
                auto person = m_users->user(id).value_or(QVariantMap{{"displayName", tr("User %1").arg(id.value)}});
                person.insert("userId", QVariant::fromValue<qlonglong>(id.value));
                previews.push_back(person);
                if (people.size() < 3 && !previewIds.contains(id.value)) {
                    previewIds.insert(id.value);
                    people.push_back(person);
                }
            }
            rooms.push_back(
                QVariantMap{{"roomId", static_cast<int>(room.room_id)},
                            {"floor", static_cast<int>(room.floor)},
                            {"global", room.global.value_or(false)},
                            {"name", room.room_id ? QString::fromStdString(room.name) : tr("Outside rooms")},
                            {"count", static_cast<int>(room.count)},
                            {"previews", previews}});
        }
        result.insert(QString::number(place.second.value),
                      QVariantMap{{"rooms", rooms},
                                  {"otherCount", static_cast<int>(roster.other_count)},
                                  {"serverId", static_cast<int>(place.first.value)},
                                  {"channelId", static_cast<int>(place.second.value)},
                                  {"name", QString::fromStdString(channel->name)},
                                  {"count", count},
                                  {"previews", people}});
    }
    return result;
}

void Session::joinSpace(int serverId, int channelId) { enterSpace(serverId, channelId, std::nullopt); }

void Session::joinSpaceVoice() {
    if (restoring())
        return;
    if (!m_directory->spacesEnabled() || ended() || !m_spaceService->channel().value)
        return;
    if (const auto room = m_spaceService->self_room_id(); room && *room > 0 && m_spaceService->document())
        m_callService.enter_space(
            handlers::SpaceRoomTarget{.room_id = *room, .floor = m_spaceService->document()->avatar.floor});
    followSpaceVoice(driscord::call::SessionCalls::SpaceJoin::Explicit);
}

void Session::joinSpaceRoom(int serverId, int channelId, int roomId, int floor) {
    if (!m_directory->spacesEnabled() || ended() || roomId < 0 || floor < -driscord::spaces::kMaxFloor ||
        floor > driscord::spaces::kMaxFloor)
        return;
    if (m_spaceService->server().value == serverId && m_spaceService->channel().value == channelId &&
        m_spaceService->document() &&
        (m_spaceService->phase() == driscord::spaces::Service::Phase::Ready ||
         m_spaceService->phase() == driscord::spaces::Service::Phase::Saving)) {
        const auto& rooms = m_spaceService->document()->rooms;
        const auto room = std::ranges::find(rooms, roomId, &driscord::spaces::Room::id);
        if (room != rooms.end() && room->global) {
            const auto request = ++m_callRequest;
            const auto spaceRequest = ++m_spaceRequest;
            m_directory->selectServerWithoutChannel(serverId);
            if (ended() || !m_directory->spacesEnabled() || m_callRequest != request || m_spaceRequest != spaceRequest)
                return;
            m_directory->selectChannel(channelId);
            if (ended() || !m_directory->spacesEnabled() || m_callRequest != request ||
                m_spaceRequest != spaceRequest || m_spaceService->server().value != serverId ||
                m_spaceService->channel().value != channelId)
                return;
            ++m_spaceVisit;
            m_callService.enter_space(handlers::SpaceRoomTarget{.room_id = roomId, .floor = floor});
            if (ended() || !m_directory->spacesEnabled() || m_callRequest != request ||
                m_spaceRequest != spaceRequest || m_spaceService->server().value != serverId ||
                m_spaceService->channel().value != channelId)
                return;
            followSpaceVoice(driscord::call::SessionCalls::SpaceJoin::Explicit);
            showContent();
            return;
        }
    }
    enterSpace(serverId, channelId, handlers::SpaceRoomTarget{.room_id = roomId, .floor = floor}, true);
}

void Session::enterSpace(int serverId, int channelId, std::optional<handlers::SpaceRoomTarget> target, bool joinVoice) {
    if (restoring())
        return;
    if (!m_directory->spacesEnabled() || ended())
        return;
    const auto request = ++m_callRequest;
    const auto spaceRequest = ++m_spaceRequest;
    const auto selectionValid = [&] {
        if (ended() || !m_directory->spacesEnabled() || m_callRequest != request || m_spaceRequest != spaceRequest)
            return false;
        auto& directory = m_directory->core();
        const auto selected = directory.selection();
        const auto* channel = selected.channel ? directory.channel(*selected.channel) : nullptr;
        return selected.server == handlers::ServerId{serverId} && selected.channel == handlers::ChannelId{channelId} &&
               channel && channel->kind == handlers::ChannelKind::Space &&
               directory.has_permission(handlers::Permission::ViewChannel, channel->id);
    };
    if (m_spaceService->server().value == serverId && m_spaceService->channel().value == channelId &&
        m_spaceService->phase() == driscord::spaces::Service::Phase::Failed) {
        exitCurrentSpace();
        if (ended() || !m_directory->spacesEnabled() || m_callRequest != request || m_spaceRequest != spaceRequest)
            return;
    }
    if (m_directory->selectedServerId() != serverId) {
        m_directory->selectServerWithoutChannel(serverId);
        if (ended() || !m_directory->spacesEnabled() || m_callRequest != request || m_spaceRequest != spaceRequest)
            return;
    }
    m_directory->selectChannel(channelId);
    if (!selectionValid())
        return;
    if (m_spaceService->server().value == serverId && m_spaceService->channel().value == channelId) {
        ++m_spaceVisit;
        m_callService.enter_space(joinVoice ? target : std::nullopt);
        if (!selectionValid())
            return;
        m_spaceService->open(handlers::ServerId{serverId}, handlers::ChannelId{channelId}, std::move(target));
        if (!selectionValid())
            return;
        followSpaceVoice(driscord::call::SessionCalls::SpaceJoin::Reselect);
        return;
    }
    const auto name = QString::fromStdString(m_directory->core().channel(handlers::ChannelId{channelId})->name);
    exitCurrentSpace();
    if (!selectionValid())
        return;
    m_inviteVoice.clear_active();
    m_pendingMonitor = 0;
    m_privateCalls.leave();
    if (!selectionValid())
        return;
    m_callService.leave();
    if (!selectionValid())
        return;
    showCall();
    showContent();
    if (!selectionValid())
        return;
    const auto visitBeforeScene = m_spaceVisit;
    const auto rollbackScene = [&] {
        if (m_spaceVisit == visitBeforeScene && !m_spaceService->channel().value)
            m_spaceScene->clearLive();
    };
    m_spaceScene->configureLive(name, false);
    if (!selectionValid()) {
        rollbackScene();
        return;
    }
    m_spaceScene->setLivePlace(serverId, channelId);
    if (!selectionValid()) {
        rollbackScene();
        return;
    }
    if (const auto* identity = m_auth->identity()) {
        const auto shown = m_users->shown(*identity);
        m_spaceScene->avatars()->setLiveIdentity(shown.value("displayName").toString(),
                                                 QUrl(shown.value("avatarUrl").toString()));
        if (!selectionValid()) {
            rollbackScene();
            return;
        }
    }
    m_callService.enter_space(joinVoice ? target : std::nullopt);
    if (!selectionValid()) {
        if (m_spaceVisit == visitBeforeScene && !m_spaceService->channel().value) {
            m_callService.leave_space();
            m_spaceScene->clearLive();
        }
        return;
    }
    ++m_spaceVisit;
    m_spaceService->open(handlers::ServerId{serverId}, handlers::ChannelId{channelId}, std::move(target));
    if (!selectionValid())
        return;
    showContent();
}

void Session::closeSpace() {
    m_pendingMonitor = 0;
    if (!m_spaceService || !m_spaceService->channel().value)
        return;
    const auto visit = ++m_spaceVisit;
    const auto server = m_spaceService->server();
    const auto channel = m_spaceService->channel();
    m_spaceService->leave();
    if (m_spaceVisit != visit)
        return;
    m_spaceScene->clearLive();
    if (m_spaceVisit != visit)
        return;
    if (m_directory->core().selection().server == server && m_directory->core().selection().channel == channel)
        m_directory->core().select_channel(std::nullopt);
}

void Session::exitCurrentSpace() {
    const auto visit = m_spaceVisit;
    const auto channel = m_spaceService ? m_spaceService->channel() : handlers::ChannelId{};
    m_callService.leave_space();
    if (channel.value && m_spaceVisit == visit && m_spaceService && m_spaceService->channel() == channel)
        closeSpace();
}

void Session::leaveSpace() {
    ++m_spaceRequest;
    exitCurrentSpace();
}

void Session::setSpaceVoice(int voice) {
    if (restoring())
        return;
    if (!m_directory->spacesEnabled())
        return;
    if (voice < VoiceMode::Active || voice > VoiceMode::Deafened)
        return;
    m_spaceOwnVoice = voice;
    const auto wire = voice == VoiceMode::Deafened ? handlers::VoiceMode::Deafened
                      : voice == VoiceMode::Muted  ? handlers::VoiceMode::Muted
                                                   : handlers::VoiceMode::Active;
    m_spaceService->set_voice(wire);
    showSpace();
}

void Session::followSpace() {
    if (restoring())
        return;
    if (!m_spaceService || ended())
        return;
    auto& directory = m_directory->core();
    if (m_spaceService->channel().value) {
        const auto server = m_spaceService->server();
        const auto permissions = directory.channel_permissions(server, m_spaceService->channel());
        if (!directory.server(server) ||
            (permissions && std::ranges::find(*permissions, handlers::Permission::ViewChannel) == permissions->end())) {
            leaveSpace();
            return;
        }
        directory.refresh_permissions(server);
    }
}

void Session::showSpace() {
    if (!m_spaceService)
        return;
    const auto phase = m_spaceService->phase();
    const bool closed =
        phase == driscord::spaces::Service::Phase::Closed || phase == driscord::spaces::Service::Phase::Ended;
    if (closed && m_spaceWasClosed)
        return;
    m_spaceWasClosed = closed;

    m_spaceScene->editor()->setResourceState(m_spaceService->resources_busy(),
                                             m_spaceService->resources_busy()
                                                 ? spaceResourceStatus(*m_spaceService)
                                                 : SpacesScene::translatedMessage(m_spaceService->error()),
                                             m_spaceService->resources_failed());
    m_spaceScene->setLiveMovementTarget(m_spaceService->movement_target());
    if (m_spaceService->moving()) {
        if (!m_spaceMovementTimer.isActive())
            m_spaceMovementTimer.start();
    } else
        m_spaceMovementTimer.stop();
    if (!m_spaceService || !m_spaceService->document())
        return;
    using namespace driscord::spaces;
    struct SpaceMemberEntry {
        QString name;
        int userId = 0;
        bool sameRoom = false;
        QVariantMap record;
    };
    const auto visit = m_spaceVisit;
    const auto& document = *m_spaceService->document();
    const auto avatar = document.avatar;
    QVariantList occupants;
    std::vector<SpaceMemberEntry> memberEntries;
    memberEntries.reserve(m_spaceService->occupants().size());
    const int selfRoom = m_spaceService->self_room_id().value_or(0);
    const auto globalRoom = std::ranges::find(document.rooms, true, &Room::global);
    for (const auto& occupant : m_spaceService->occupants()) {
        const bool self = occupant.user_id.value == m_auth->userId();
        m_users->cache().want(occupant.user_id);
        const auto user = m_users->user(occupant.user_id).value_or(QVariantMap{});
        const auto room = std::ranges::find(document.rooms, occupant.room_id, &Room::id);
        auto roomName = room != document.rooms.end() ? QString::fromStdString(room->name) : tr("Outside rooms");
        if (!document.floors.empty() && (room == document.rooms.end() || !room->global))
            roomName = tr("%1 - floor %2").arg(roomName).arg(occupant.cell.floor);
        const int voice = self ? m_spaceOwnVoice : static_cast<int>(VoiceMode::fromCore(occupant.voice));
        bool inVoice = false;
        bool speaking = false, streaming = false, watching = false, camera = false;
        int voiceRoom = 0;
        std::vector<handlers::ChannelId> eligible;
        if (room != document.rooms.end() && room->voice_channel_id > 0)
            eligible.push_back(handlers::ChannelId{room->voice_channel_id});
        if (globalRoom != document.rooms.end() && globalRoom->voice_channel_id > 0 &&
            (room == document.rooms.end() || room->id != globalRoom->id))
            eligible.push_back(handlers::ChannelId{globalRoom->voice_channel_id});
        if (!self) {
            if (const auto presence = m_voiceRooms->core().member(occupant.user_id, eligible)) {
                inVoice = true;
                streaming = std::ranges::find(presence->peer.publishing, handlers::ConnectionId::Screen) !=
                            presence->peer.publishing.end();
                camera = std::ranges::find(presence->peer.publishing, handlers::ConnectionId::Camera) !=
                         presence->peer.publishing.end();
                voiceRoom =
                    globalRoom != document.rooms.end() && presence->channel_id.value == globalRoom->voice_channel_id
                        ? globalRoom->id
                        : occupant.room_id;
            }
        }
        const bool sameRoom =
            occupant.room_id == selfRoom && selfRoom > 0 &&
            (occupant.cell.floor == document.avatar.floor || (room != document.rooms.end() && room->global));
        if (m_call && m_call->serverId() == m_spaceService->server() &&
            m_call->spaceChannelId() == m_spaceService->channel() && !m_call->ended() &&
            (sameRoom || (globalRoom != document.rooms.end() && m_call->spaceRoomId() == globalRoom->id))) {
            if (self && m_call->connected()) {
                inVoice = true;
                voiceRoom = m_call->spaceRoomId();
            }
            const auto* participants = m_call->participants();
            const auto row = participants->indexOf(QStringLiteral("u:%1").arg(occupant.user_id.value));
            if (row >= 0) {
                inVoice = true;
                voiceRoom = m_call->spaceRoomId();
                speaking = voice == VoiceMode::Active &&
                           participants->data(participants->index(row), Participants::SpeakingRole).toBool();
                streaming = participants->data(participants->index(row), Participants::StreamingRole).toBool();
                camera = participants->data(participants->index(row), Participants::CameraRole).toBool();
                watching = participants->data(participants->index(row), Participants::WatchingRole).toBool();
            }
        }
        const auto memberName =
            user.value("displayName", self ? m_spaceScene->avatars()->selfName() : tr("Member")).toString();
        const int memberUserId = static_cast<int>(occupant.user_id.value);
        memberEntries.push_back(SpaceMemberEntry{
            .name = memberName,
            .userId = memberUserId,
            .sameRoom = sameRoom,
            .record = QVariantMap{{"userId", memberUserId},
                                  {"name", memberName},
                                  {"avatarUrl", user.value("avatarUrl")},
                                  {"isYou", self},
                                  {"roomId", occupant.room_id},
                                  {"floor", occupant.cell.floor},
                                  {"cellX", occupant.cell.x},
                                  {"cellY", occupant.cell.y},
                                  {"roomName", roomName},
                                  {"sameRoom", sameRoom},
                                  {"inVoice", inVoice},
                                  {"voiceRoomId", voiceRoom},
                                  {"voice", voice},
                                  {"speaking", speaking},
                                  {"streaming", streaming},
                                  {"camera", camera},
                                  {"watching", watching},
                                  {"dividerBefore", false}},
        });
        if (self)
            continue;
        occupants.append(QVariantMap{{"cellX", occupant.cell.x},
                                     {"cellY", occupant.cell.y},
                                     {"floor", occupant.cell.floor},
                                     {"userId", memberUserId},
                                     {"name", user.value("displayName", tr("Member"))},
                                     {"avatarUrl", user.value("avatarUrl")},
                                     {"voice", voice},
                                     {"speaking", speaking},
                                     {"streaming", streaming},
                                     {"watching", watching}});
    }
    std::ranges::sort(memberEntries, [](const SpaceMemberEntry& x, const SpaceMemberEntry& y) {
        if (x.sameRoom != y.sameRoom)
            return x.sameRoom;
        const auto compare = QString::compare(x.name, y.name, Qt::CaseInsensitive);
        return compare ? compare < 0 : x.userId < y.userId;
    });
    QVariantList members;
    members.reserve(static_cast<qsizetype>(memberEntries.size()));
    for (std::size_t i = 0; i < memberEntries.size(); ++i) {
        if (i > 0 && memberEntries[i - 1].sameRoom && !memberEntries[i].sameRoom)
            memberEntries[i].record.insert(QStringLiteral("dividerBefore"), true);
        members.append(std::move(memberEntries[i].record));
    }
    m_spaceScene->setLiveMembers(std::move(members), m_spaceOwnVoice);
    if (ended() || m_spaceVisit != visit || !m_spaceService || !m_spaceService->document())
        return;
    m_spaceScene->setLiveOccupants(std::move(occupants), avatar, selfRoom);
    if (ended() || m_spaceVisit != visit || !m_spaceService || !m_spaceService->document())
        return;
    const auto currentPhase = m_spaceService->phase();
    if (currentPhase == Service::Phase::Failed) {
        m_spaceScene->editor()->setEditing(false);
        m_spaceScene->editor()->setLivePermissions(false, false);
        m_spaceScene->editor()->setLiveStatus(m_spaceScene->editor()->status(), false);
        if (!ended() && m_spaceVisit == visit && m_spaceService && m_spaceService->document())
            followSpaceVoice();
        return;
    }
    m_spaceScene->editor()->setLivePermissions(spacePermission(handlers::Permission::EditSpaces),
                                               spacePermission(handlers::Permission::ManageSpaceRooms));
    if (ended() || m_spaceVisit != visit || !m_spaceService || !m_spaceService->document())
        return;
    const bool busy =
        m_spaceService->resources_busy() ||
        (phase != Service::Phase::Ready && phase != Service::Phase::Failed && !m_spaceService->editing_during_save());
    if (!m_spaceService->error().empty()) {
        m_callService.cancel_space_join();
        m_spaceScene->editor()->setLiveStatus(SpacesScene::translatedMessage(m_spaceService->error()), busy);
        if (!ended() && m_spaceVisit == visit && m_spaceService && m_spaceService->document())
            followSpaceVoice();
        return;
    }
    m_spaceScene->editor()->setLiveStatus(m_spaceService->resources_busy()  ? spaceResourceStatus(*m_spaceService)
                                          : phase == Service::Phase::Saving ? tr("Saving Space…")
                                          : phase == Service::Phase::Ready  ? QString{}
                                                                            : tr("Connecting to Space…"),
                                          busy,
                                          phase == Service::Phase::Saving);
    if (!ended() && m_spaceVisit == visit && m_spaceService && m_spaceService->document())
        followSpaceVoice();
}

void Session::followSpaceVoice(driscord::call::SessionCalls::SpaceJoin join) {
    if (!m_spaceService || !m_spaceService->document())
        return;
    const auto& document = *m_spaceService->document();
    const bool connected = m_spaceService->phase() == driscord::spaces::Service::Phase::Ready ||
                           m_spaceService->phase() == driscord::spaces::Service::Phase::Saving;
    if (connected) {
        if (!m_spaceService->self_room_id())
            return;
        const auto& directory = m_directory->core();
        const auto* summary = directory.server(m_spaceService->server());
        if (summary && summary->permissions &&
            !directory.channel_permissions(m_spaceService->server(), m_spaceService->channel()))
            return;
    }
    const auto toRoom = [](const driscord::spaces::Room* room) {
        if (!room)
            return driscord::call::SessionCalls::Room{};
        return driscord::call::SessionCalls::Room{
            .id = room->id,
            .channel = room->voice ? handlers::ChannelId{room->voice_channel_id} : handlers::ChannelId{},
        };
    };
    driscord::call::SessionCalls::SpaceVoice voice{
        .location = {},
        .global = {},
        .floor = document.avatar.floor,
        .can_connect = connected && spacePermission(handlers::Permission::Connect),
        .auto_join = m_spaceScene->autoJoinVoice(),
    };
    if (connected) {
        const auto location =
            std::ranges::find(document.rooms, m_spaceService->self_room_id().value_or(0), &driscord::spaces::Room::id);
        const auto global = std::ranges::find(document.rooms, true, &driscord::spaces::Room::global);
        voice.location = toRoom(location == document.rooms.end() ? nullptr : &*location);
        voice.global = toRoom(global == document.rooms.end() ? nullptr : &*global);
    }
    m_callService.follow_space_voice(voice, join);
}
