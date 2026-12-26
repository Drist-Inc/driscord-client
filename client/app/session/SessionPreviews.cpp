#include "call/room_events.hpp"
#include "calls/CallBackend.h"
#include "session/AuthManager.h"
#include "session/Session.h"
#include "spaces/SpaceEditSession.h"

#include <QMap>
#include <QPointer>
#include <QSet>
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace {
    namespace call = driscord::call;

    QVariantMap activitySummary(const Activities* activities, const QString& key, const QString& activityId) {
        for (const auto& entry : activities->channelActivities().value(key).toList()) {
            const auto summary = entry.toMap();
            if (summary.value(QStringLiteral("activityId")).toString() == activityId)
                return summary;
        }
        return {};
    }
} // namespace

bool Session::PreviewOwners::Entry::empty() const {
    return !roomStream && !videoPreview && localActivity.isEmpty() && monitorActivity.isEmpty();
}

Session::PreviewOwners::SurfaceDemand Session::PreviewOwners::Entry::surfaceDemand() const {
    const QString activity = !localActivity.isEmpty() ? localActivity : monitorActivity;
    return {activity, !activity.isEmpty()};
}

Session::PreviewOwners::Released Session::PreviewOwners::Entry::released() const {
    return {
        .lease = lease,
        .videoPreview = videoPreview,
        .roomStream = roomStream,
        .activitySurface = !localActivity.isEmpty() || !monitorActivity.isEmpty(),
    };
}

bool Session::PreviewOwners::hasRoomStream() const { return m_roomStreamOwner != nullptr; }

bool Session::PreviewOwners::isRoomStreamOwner(const QObject* owner) const {
    return owner != nullptr && m_roomStreamOwner == owner;
}

Session::PreviewOwners::SurfaceDemand Session::PreviewOwners::surfaceDemand(const QObject* owner) const {
    if (!owner)
        return {};
    const auto it = m_entries.constFind(const_cast<QObject*>(owner));
    return it == m_entries.constEnd() ? SurfaceDemand{} : it->surfaceDemand();
}

void Session::PreviewOwners::ensureConnected(Session* session, QObject* owner, Entry& entry) {
    if (entry.destroyed)
        return;
    entry.destroyed = QObject::connect(owner, &QObject::destroyed, session, [session, owner] {
        session->releasePreviewOwner(owner);
    });
}

void Session::PreviewOwners::pruneIfEmpty(QObject* owner) {
    const auto it = m_entries.find(owner);
    if (it == m_entries.end() || !it->empty())
        return;
    QObject::disconnect(it->destroyed);
    m_entries.erase(it);
}

void Session::PreviewOwners::setRoomStream(Session* session, QObject* owner) {
    if (m_roomStreamOwner && m_roomStreamOwner != owner) {
        auto* previous = std::exchange(m_roomStreamOwner, nullptr);
        if (const auto it = m_entries.find(previous); it != m_entries.end()) {
            it->roomStream = false;
            pruneIfEmpty(previous);
        }
    }
    m_roomStreamOwner = owner;
    auto& entry = m_entries[owner];
    entry.roomStream = true;
    ensureConnected(session, owner, entry);
}

bool Session::PreviewOwners::clearRoomStream() {
    if (!m_roomStreamOwner)
        return false;
    auto* previous = std::exchange(m_roomStreamOwner, nullptr);
    if (const auto it = m_entries.find(previous); it != m_entries.end()) {
        it->roomStream = false;
        pruneIfEmpty(previous);
    }
    return true;
}

Session::PreviewOwners::SurfaceDemand Session::PreviewOwners::setVideoPreview(Session* session,
                                                                              QObject* owner,
                                                                              std::uint64_t lease,
                                                                              bool active,
                                                                              const QString& localActivity) {
    auto it = m_entries.find(owner);
    if (!active && it == m_entries.end())
        return {};
    auto& entry = it != m_entries.end() ? it.value() : m_entries[owner];
    entry.videoPreview = active;
    entry.lease = active ? lease : 0;
    entry.localActivity = active ? localActivity : QString{};
    const auto demand = entry.surfaceDemand();
    if (entry.empty()) {
        QObject::disconnect(entry.destroyed);
        m_entries.remove(owner);
    } else {
        ensureConnected(session, owner, entry);
    }
    return demand;
}

Session::PreviewOwners::SurfaceDemand
Session::PreviewOwners::setMonitorActivity(Session* session, QObject* owner, const QString& activity) {
    auto it = m_entries.find(owner);
    if (activity.isEmpty() && it == m_entries.end())
        return {};
    auto& entry = it != m_entries.end() ? it.value() : m_entries[owner];
    entry.monitorActivity = activity;
    const auto demand = entry.surfaceDemand();
    if (entry.empty()) {
        QObject::disconnect(entry.destroyed);
        m_entries.remove(owner);
    } else {
        ensureConnected(session, owner, entry);
    }
    return demand;
}

std::optional<Session::PreviewOwners::Released> Session::PreviewOwners::take(QObject* owner) {
    const auto it = m_entries.find(owner);
    if (it == m_entries.end())
        return std::nullopt;
    const auto released = it->released();
    QObject::disconnect(it->destroyed);
    if (m_roomStreamOwner == owner)
        m_roomStreamOwner = nullptr;
    m_entries.erase(it);
    return released;
}

std::vector<std::pair<QObject*, Session::PreviewOwners::Released>> Session::PreviewOwners::takeAll() {
    auto entries = std::exchange(m_entries, {});
    m_roomStreamOwner = nullptr;
    std::vector<std::pair<QObject*, Released>> released;
    released.reserve(static_cast<std::size_t>(entries.size()));
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        QObject::disconnect(it->destroyed);
        released.emplace_back(it.key(), it->released());
    }
    return released;
}

void Session::releasePreviewOwner(QObject* owner) {
    const auto released = m_previewOwners.take(owner);
    if (!released)
        return;
    if (released->videoPreview && m_calls)
        m_calls->setVideoPreview(released->lease, std::nullopt);
    if (released->roomStream && m_calls && !m_previewOwners.hasRoomStream())
        m_calls->setRoomStreamPreview(std::nullopt);
    if (released->activitySurface)
        m_activities->setVideoSurface(owner, {}, false);
}

void Session::clearPreviewOwners(bool clearRoomStream) {
    const auto released = m_previewOwners.takeAll();
    bool clearedRoomStream = clearRoomStream;
    for (const auto& [owner, entry] : released) {
        if (entry.videoPreview && m_calls)
            m_calls->setVideoPreview(entry.lease, std::nullopt);
        clearedRoomStream = clearedRoomStream || entry.roomStream;
    }
    if (clearedRoomStream && m_calls)
        m_calls->setRoomStreamPreview(std::nullopt);
    for (const auto& [owner, entry] : released) {
        if (entry.activitySurface)
            m_activities->setVideoSurface(owner, {}, false);
    }
}

void Session::setRoomStreamPreview(QObject* owner, int channelId, const QString& key) {
    if (restoring())
        return;
    if (!owner || ended())
        return;
    if (key.isEmpty()) {
        if (m_previewOwners.isRoomStreamOwner(owner))
            stopRoomStreamPreview();
        return;
    }
    const handlers::ChannelId channel{channelId};
    const auto* room = m_voiceRooms->core().room(channel);
    if (!room || !m_directory->core().is_voice_channel(channel)) {
        if (m_previewOwners.isRoomStreamOwner(owner))
            stopRoomStreamPreview();
        return;
    }
    const auto source = std::ranges::find_if(room->peers, [&key](const handlers::Peer& peer) {
        return peer.id.value == key.toStdString();
    });
    if (source == room->peers.end() || !source->user.id ||
        std::ranges::find(source->publishing, handlers::ConnectionId::Screen) == source->publishing.end()) {
        if (m_previewOwners.isRoomStreamOwner(owner))
            stopRoomStreamPreview();
        return;
    }
    setRoomPreviewTarget(owner,
                         call::DetachedPreviewTarget{
                             .server = handlers::ServerId{m_directory->selectedServerId()},
                             .channel = channel,
                             .user = *source->user.id,
                             .peer = source->id,
                         });
}

QString
Session::setRoomActivityPreview(QObject* owner, int serverId, int channelId, const QString& activity, int producer) {
    if (restoring())
        return {};
    if (!owner || !m_calls)
        return {};
    if (activity.isEmpty() || ended()) {
        setVideoPreviewTarget(owner, std::nullopt);
        return {};
    }
    const handlers::ChannelId channel{channelId};
    const auto* channelInfo = m_directory->core().server_channel(handlers::ServerId{serverId}, channel);
    const bool spaceCall = m_call && m_call->connected() && m_call->serverId().value == serverId &&
                           m_call->channelId() == channel && m_call->spaceChannelId().value && m_call->spaceRoomId();
    const auto key = QString::number(serverId) + QLatin1Char(':') + QString::number(channelId);
    const auto summary = activitySummary(m_activities, key, activity);
    const auto* local = m_activities->sessionForActivity(activity);
    const bool localEligible = local && local->connected() && m_call && m_call->connected() &&
                               m_call->serverId().value == serverId && m_call->channelId() == channel &&
                               summary.value(QStringLiteral("activityId")).toString() == activity &&
                               summary.value(QStringLiteral("previewVideo")).toBool();
    if (localEligible && producer == 0) {
        setVideoPreviewTarget(owner,
                              call::DetachedPreviewTarget{
                                  .server = handlers::ServerId{serverId},
                                  .channel = channel,
                                  .user = handlers::UserId{m_profile->id()},
                                  .peer = {},
                                  .activity = activity.toStdString(),
                              });
        return QStringLiteral("local");
    }
    if (localEligible && producer > 0)
        --producer;
    const auto participants = summary.value(QStringLiteral("mediaUserIds")).toList();
    if ((spaceCall || (channelInfo && channelInfo->kind == handlers::ChannelKind::Voice)) &&
        summary.value(QStringLiteral("activityId")).toString() == activity &&
        summary.value(QStringLiteral("previewVideo")).toBool()) {
        bool candidateAvailable = false;
        for (const auto& participant : participants) {
            const handlers::UserId user{participant.toLongLong()};
            if (localEligible && user.value == m_profile->id())
                continue;
            const auto source = m_voiceRooms->core().member_in_server(user, handlers::ServerId{serverId});
            if (!source || source->channel_id != channel)
                continue;
            candidateAvailable = true;
            if (producer-- != 0)
                continue;
            setVideoPreviewTarget(owner,
                                  call::DetachedPreviewTarget{
                                      .server = handlers::ServerId{serverId},
                                      .channel = channel,
                                      .user = user,
                                      .peer = source->peer.id,
                                      .activity = activity.toStdString(),
                                      .space_channel_id = spaceCall ? m_call->spaceChannelId().value : 0,
                                      .space_room_id = spaceCall ? m_call->spaceRoomId() : 0,
                                  });
            return QString::fromStdString(source->peer.id.value);
        }
        // Exhausting alternatives must not tear down an existing healthy lease.
        // The consumer releases its lease explicitly when it stops watching.
        if (candidateAvailable)
            return {};
    }
    setVideoPreviewTarget(owner, std::nullopt);
    return {};
}

void Session::setRoomPreviewTarget(QObject* owner, const call::DetachedPreviewTarget& target) {
    if (!owner || !m_calls)
        return;
    m_previewOwners.setRoomStream(this, owner);
    m_calls->setRoomStreamPreview(target);
}

void Session::stopRoomStreamPreview() {
    m_previewOwners.clearRoomStream();
    if (m_calls)
        m_calls->setRoomStreamPreview(std::nullopt);
}

QVariantMap Session::monitorVideos() const { return m_monitorVideos; }

void Session::updateMonitorVideos() {
    using namespace driscord::spaces;
    std::vector<VideoRoute> routes;
    std::vector<VideoSource> sources;
    QMap<QString, QVariantMap> details;
    QVariantMap blank;
    QSet<int> seenRooms;
    const int server = m_spaceScene->serverId();
    const int space = m_spaceScene->channelId();
    for (const auto& item : m_spaceScene->editor()->monitorConnections()) {
        const auto binding = item.toMap();
        const int roomId = binding.value("roomId").toInt();
        const auto channelId = binding.value("voiceChannelId").toLongLong();
        const bool connectedHere = m_call && m_call->spaceRoomId() == roomId &&
                                   m_call->spaceChannelId().value == space && m_call->serverId().value == server &&
                                   m_call->channelId().value == channelId && m_call->connected();
        blank.insert(QString::number(binding.value("objectId").toInt()),
                     QVariantMap{{"roomId", roomId},
                                 {"floor", binding.value("floor")},
                                 {"global", binding.value("global")},
                                 {"channelId", channelId},
                                 {"joined", connectedHere},
                                 {"available", false},
                                 {"sinkId", ""}});
        const int connection = binding.value("connectionId").toInt();
        const auto filter = binding.value("source").toString();
        auto route = std::ranges::find_if(routes, [&](const auto& value) {
            return value.room == roomId && value.connection == connection;
        });
        if (route == routes.end()) {
            routes.push_back({roomId,
                              connection,
                              filter == "activity" ? VideoFilter::Activity
                              : filter == "user"   ? VideoFilter::User
                                                   : VideoFilter::Any,
                              binding.value("userId").toLongLong(),
                              {}});
            route = std::prev(routes.end());
        }
        route->monitors.push_back(binding.value("objectId").toInt());
        if (seenRooms.contains(roomId))
            continue;
        seenRooms.insert(roomId);
        const auto channel = binding.value("voiceChannelId").toLongLong();
        if (!channel)
            continue;
        const auto* room = m_voiceRooms->core().room(handlers::ChannelId{channel});
        if (!room)
            continue;
        const bool joined = m_call && m_call->spaceRoomId() == roomId && m_call->spaceChannelId().value == space &&
                            m_call->serverId().value == server && m_call->channelId().value == channel &&
                            m_call->connected();
        const auto base = QVariantMap{{"roomId", roomId},
                                      {"floor", binding.value("floor")},
                                      {"global", binding.value("global")},
                                      {"channelId", channel},
                                      {"joined", joined},
                                      {"available", true}};
        for (const auto& peer : room->peers) {
            if (!peer.user.id ||
                std::ranges::find(peer.publishing, handlers::ConnectionId::Screen) == peer.publishing.end())
                continue;
            const auto key = QStringLiteral("r:%1/u:%2").arg(roomId).arg(peer.user.id->value);
            if (details.contains(key))
                continue;
            auto info = base;
            info.insert("userId", static_cast<qint64>(peer.user.id->value));
            info.insert("peerId", QString::fromStdString(peer.id.value));
            info.insert("previewSinkId", QStringLiteral("preview:") + QString::fromStdString(peer.id.value));
            info.insert("sinkId",
                        joined ? QStringLiteral("u:%1").arg(peer.user.id->value)
                               : QStringLiteral("preview:") + QString::fromStdString(peer.id.value));
            details.insert(key, info);
            sources.push_back({roomId, key.toStdString(), peer.user.id->value, false});
        }
        for (const auto& entry :
             m_activities->channelActivities().value(QStringLiteral("%1:%2").arg(server).arg(channel)).toList()) {
            const auto summary = entry.toMap();
            const auto activity = summary.value("activityId").toString();
            if (activity.isEmpty() || !summary.value("previewVideo").toBool())
                continue;
            for (const auto& user : summary.value("mediaUserIds").toList()) {
                const auto peer = std::ranges::find_if(room->peers, [&](const auto& value) {
                    return value.user.id && value.user.id->value == user.toLongLong();
                });
                if (peer == room->peers.end())
                    continue;
                auto info = base;
                info.insert("userId", static_cast<qint64>(peer->user.id->value));
                info.insert("peerId", QString::fromStdString(peer->id.value));
                info.insert("activityId", activity);
                info.insert("appId", summary.value("appId"));
                info.insert("sinkId", QStringLiteral("preview:activity:") + activity);
                info.insert("previewSinkId", QStringLiteral("preview:activity:") + activity);
                const auto key = QStringLiteral("r:%1/a:%2").arg(roomId).arg(activity);
                details.insert(key, info);
                sources.push_back({roomId, key.toStdString(), 0, true});
                break;
            }
        }
    }
    QVariantMap next = std::move(blank);
    for (const auto& [object, key] : m_videoRouter.update(routes, sources)) {
        const auto info = details.value(QString::fromStdString(key));
        next.insert(QString::number(object), info);
    }
    if (m_monitorVideos != next) {
        m_monitorVideos = std::move(next);
        emit monitorVideosChanged();
    }
    openPendingMonitor();
}

QString Session::setMonitorPreview(QObject* owner, int objectId, bool active, int producer) {
    if (restoring())
        return {};
    if (!owner || !m_calls)
        return {};
    auto info = m_monitorVideos.value(QString::number(objectId)).toMap();
    if (!active || ended() || !info.value("available").toBool()) {
        setVideoPreviewTarget(owner, std::nullopt);
        return {};
    }
    const auto* local = m_activities->sessionForActivity(info.value("activityId").toString());
    if (producer == 0 && local && local->connected() && info.value("joined").toBool())
        info.insert("userId", m_profile->id());
    if (!info.value("activityId").toString().isEmpty() && producer > 0) {
        const auto channel = info.value("channelId").toLongLong();
        const auto* room = m_voiceRooms->core().room(handlers::ChannelId{channel});
        const auto summary = activitySummary(m_activities,
                                             QStringLiteral("%1:%2").arg(m_spaceScene->serverId()).arg(channel),
                                             info.value("activityId").toString());
        std::vector<const handlers::Peer*> candidates;
        if (room)
            for (const auto& user : summary.value("mediaUserIds").toList()) {
                const auto peer = std::ranges::find_if(room->peers, [&](const auto& value) {
                    return value.user.id && value.user.id->value == user.toLongLong();
                });
                if (peer != room->peers.end())
                    candidates.push_back(&*peer);
            }
        if (!candidates.empty()) {
            const auto* chosen = candidates[static_cast<std::size_t>(producer) % candidates.size()];
            info.insert("userId", static_cast<qint64>(chosen->user.id->value));
            info.insert("peerId", QString::fromStdString(chosen->id.value));
        }
    }
    setVideoPreviewTarget(owner,
                          call::DetachedPreviewTarget{
                              .server = handlers::ServerId{m_spaceScene->serverId()},
                              .channel = handlers::ChannelId{info.value("channelId").toLongLong()},
                              .user = handlers::UserId{info.value("userId").toLongLong()},
                              .peer = handlers::PeerId{info.value("peerId").toString().toStdString()},
                              .activity = info.value("activityId").toString().toStdString(),
                              .space_channel_id = m_spaceScene->channelId(),
                              .space_room_id = info.value("roomId").toInt(),
                              .space_floor = info.value("floor").toInt(),
                          });
    return info.value("previewSinkId").toString();
}

void Session::setVideoPreviewTarget(QObject* owner, std::optional<call::DetachedPreviewTarget> target) {
    if (!owner || !m_calls)
        return;
    const auto lease = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(owner));
    const auto activity = target ? QString::fromStdString(target->activity) : QString{};
    const auto* local = m_activities->sessionForActivity(activity);
    const bool own = target && !activity.isEmpty() && local && local->joined() && m_call && m_call->connected() &&
                     target->user.value == m_profile->id() && m_call->serverId() == target->server &&
                     m_call->channelId() == target->channel;
    const auto demand =
        m_previewOwners.setVideoPreview(this, owner, lease, target.has_value(), own ? activity : QString{});
    m_calls->setVideoPreview(lease, own ? std::nullopt : std::move(target));
    m_activities->setVideoSurface(owner, ended() ? QString{} : demand.activity, !ended() && demand.active);
}

void Session::setMonitorActivity(QObject* owner, int objectId, bool active) {
    if (restoring())
        return;
    if (!owner)
        return;
    const auto info = m_monitorVideos.value(QString::number(objectId)).toMap();
    const auto activityId = info.value("activityId").toString();
    const bool keep = active && !ended() && info.value("available").toBool() && info.value("joined").toBool() &&
                      !activityId.isEmpty();
    m_previewOwners.setMonitorActivity(this, owner, keep ? activityId : QString{});
    if (keep) {
        const QPointer<QObject> guard(owner);
        m_activities->joinForVideoSurface(info.value("appId").toString());
        if (!guard)
            return;
    }
    const auto demand = m_previewOwners.surfaceDemand(owner);
    m_activities->setVideoSurface(owner, ended() ? QString{} : demand.activity, !ended() && demand.active);
}

void Session::openMonitor(int objectId) {
    if (restoring())
        return;
    const auto info = m_monitorVideos.value(QString::number(objectId)).toMap();
    if (info.isEmpty() || info.value("channelId").toLongLong() <= 0)
        return;
    m_pendingMonitor = objectId;
    if (info.value("joined").toBool())
        openPendingMonitor();
    else {
        joinSpaceRoom(m_spaceScene->serverId(),
                      m_spaceScene->channelId(),
                      info.value("roomId").toInt(),
                      info.value("floor").toInt());
    }
}

void Session::openPendingMonitor() {
    if (!m_pendingMonitor || !m_call || !m_call->connected())
        return;
    const auto info = m_monitorVideos.value(QString::number(m_pendingMonitor)).toMap();
    if (info.isEmpty() || !info.value("joined").toBool())
        return;
    if (info.value("available").toBool() && info.value("activityId").toString().isEmpty()) {
        const auto* participants = m_call->participants();
        const auto row = participants->indexOf(QStringLiteral("u:%1").arg(info.value("userId").toInt()));
        if (row < 0 || !participants->data(participants->index(row), Participants::StreamingRole).toBool())
            return;
    }
    m_pendingMonitor = 0;
    emit monitorViewerRequested(info.value("available").toBool() ? info.value("userId").toInt() : 0,
                                info.value("activityId").toString(),
                                info.value("appId").toString());
}

void Session::onRoomPreviewTokenNeeded(uint64_t request, const call::DetachedPreviewTarget& target) {
    if (ended())
        return;
    handlers::LiveKitPreviewRequest body{.target_user_id = target.user,
                                         .target_peer_id = target.peer,
                                         .activity_id =
                                             target.activity.empty() ? std::nullopt : std::optional(target.activity)};
    auto ready = [self = QPointer<Session>(this), request](std::optional<handlers::LiveKitToken> token) {
        if (self && !self->ended() && self->m_calls)
            self->m_calls->provideRoomPreviewToken(request, token);
    };
    if (target.space_channel_id && target.space_room_id)
        m_auth->spaceLiveKitPreviewToken(target.server,
                                         handlers::ChannelId{target.space_channel_id},
                                         target.space_room_id,
                                         std::move(body),
                                         std::move(ready));
    else
        m_auth->liveKitPreviewToken(target.server, target.channel, std::move(body), std::move(ready));
}
