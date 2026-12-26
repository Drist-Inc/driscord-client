#include "data/VoiceRooms.h"
#include "calls/CoreVoiceMode.h"
#include "data/UserDirectory.h"
#include "utils/log.hpp"
#include <QDebug>
#include <algorithm>
#include <optional>
#include <utility>

namespace {
    bool publishes(const handlers::Peer& peer, handlers::ConnectionId kind) {
        return std::ranges::find(peer.publishing, kind) != peer.publishing.end();
    }

    QString activityName(driscord::presence::Rooms::Activity activity) {
        using Activity = driscord::presence::Rooms::Activity;
        switch (activity) {
            case Activity::Voice:
                return QStringLiteral("voice");
            case Activity::Stream:
                return QStringLiteral("stream");
        }
        LOG_ERROR() << "[presence] an unknown server activity" << static_cast<int>(activity);
        return {};
    }
} // namespace

VoiceRooms::VoiceRooms(UserDirectory* users, QObject* parent, Clock now)
    : QObject(parent)
    , m_users(users)
    , m_core([this] { rebuild(true); }, std::move(now)) {
    connect(m_users, &UserDirectory::changed, this, [this](qint64 userId) {
        if (hasRoomUser(userId))
            rebuild(false);
    });
}

bool VoiceRooms::hasRoomUser(qint64 userId) const {
    const handlers::UserId id{userId};
    for (const auto& [channel, room] : m_core.rooms()) {
        for (const auto& peer : room.peers) {
            if (peer.user.id == id)
                return true;
        }
    }
    return false;
}

void VoiceRooms::rebuild(bool coreChanged) {
    Snapshot snapshot;
    for (const auto& [channel, room] : m_core.rooms()) {
        RoomSnapshot roomSnapshot{
            .serverId = static_cast<int>(room.server_id.value),
            .startedAtMs = m_core.started_at_ms(channel),
            .members = {},
        };
        for (const auto& peer : room.peers) {
            if (peer.user.id && !m_core.shows_listed_member(room, *peer.user.id))
                continue;
            const auto id = QString::fromStdString(peer.id.value);
            const auto shown = m_users->identity(peer.user, id);
            roomSnapshot.members.push_back({.id = id,
                                            .userId = peer.user.id ? static_cast<int>(peer.user.id->value) : -1,
                                            .username = QString::fromStdString(peer.user.username.value),
                                            .label = shown.label,
                                            .avatarUrl = shown.avatarUrl,
                                            .displayNameStyle = shown.displayNameStyle,
                                            .displayNameFont = shown.displayNameFont,
                                            .displayNameColor = shown.displayNameColor,
                                            .voice = static_cast<int>(VoiceMode::fromCore(peer.voice)),
                                            .streaming = publishes(peer, handlers::ConnectionId::Screen),
                                            .camera = publishes(peer, handlers::ConnectionId::Camera)});
        }
        snapshot.emplace(static_cast<int>(channel.value), std::move(roomSnapshot));
    }
    const bool snapshotChanged = snapshot != m_snapshot;
    if (!snapshotChanged && !coreChanged)
        return;
    if (snapshotChanged)
        m_snapshot = std::move(snapshot);
    emit memberPresenceChanged();
    if (snapshotChanged)
        emit roomsChanged();
}

driscord::presence::Rooms& VoiceRooms::core() { return m_core; }

const VoiceRooms::Snapshot& VoiceRooms::snapshot() const { return m_snapshot; }

QVariantMap VoiceRooms::serverActivity() const {
    QVariantMap result;
    for (const auto& [server, activity] : m_core.server_activity())
        result.insert(QString::number(server.value), activityName(activity));
    return result;
}
