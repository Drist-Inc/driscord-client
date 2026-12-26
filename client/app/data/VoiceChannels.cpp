#include "data/VoiceChannels.h"
#include "api/presence/rooms.hpp"
#include "config.hpp"
#include <QAbstractItemModel>
#include <QPointer>
#include <QTimer>
#include <QVariantList>
#include <algorithm>
#include <chrono>
#include <utility>

namespace {
    constexpr int kTickMs = driscord::client_config::kRoomTickMs;

    QList<QByteArray> channelRoles() {
        return {"id",
                "name",
                "appearanceAccent",
                "joined",
                "selected",
                "elapsed",
                "members",
                "activities",
                "activityAppId",
                "activityId",
                "activityName",
                "activityCount",
                "activityParticipantUserIds",
                "activityPreviewTitle",
                "activityPreviewVideo",
                "activityPreviewSubtitle"};
    }

    QList<QByteArray> memberRoles() {
        return {"key",
                "userId",
                "label",
                "avatarUrl",
                "displayNameStyle",
                "displayNameFont",
                "displayNameColor",
                "voice",
                "streaming",
                "camera",
                "speaking",
                "isYou"};
    }
} // namespace

VoiceChannels::VoiceChannels(QObject* parent, Clock now)
    : RecordModel(channelRoles(), parent)
    , m_now(now ? std::move(now) : Clock([] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }))
    , m_ticker(new QTimer(this)) {
    m_ticker->setInterval(kTickMs);
    connect(m_ticker, &QTimer::timeout, this, &VoiceChannels::updateElapsed);
}

void VoiceChannels::setChannels(const QList<Channel>& channels) {
    setChannels(channels, m_serverId, m_selectedChannelId);
}

void VoiceChannels::setChannels(const QList<Channel>& channels, int serverId, int channelId) {
    m_serverId = serverId;
    m_selectedChannelId = channelId;
    m_channels = channels;
    showRooms();
    show();
}

void VoiceChannels::setRoomSnapshot(const VoiceRooms::Snapshot& snapshot) {
    QHash<int, Room> rooms;
    for (const auto& [channel, room] : snapshot) {
        Room view{room.serverId, room.startedAtMs, {}};
        view.members.reserve(static_cast<qsizetype>(room.members.size()));
        for (const auto& member : room.members) view.members.append(memberRecord(member));
        rooms.insert(channel, std::move(view));
    }
    if (rooms == m_rooms)
        return;
    m_rooms = std::move(rooms);
    showRooms();
    show();
    emit roomsChanged();
}

QVariantMap VoiceChannels::rooms() const {
    QVariantMap result;
    for (const auto& [channel, room] : m_rooms.asKeyValueRange()) {
        result.insert(
            QString::number(channel),
            QVariantMap{{"serverId", room.serverId},
                        {"startedAtMs", room.startedAtMs ? QVariant::fromValue(*room.startedAtMs) : QVariant()},
                        {"members", room.members}});
    }
    return result;
}

QVariantMap VoiceChannels::memberRecord(const VoiceRooms::MemberSnapshot& member) {
    return {{"id", member.id},
            {"key", member.id},
            {"userId", member.userId},
            {"username", member.username},
            {"label", member.label},
            {"avatarUrl", member.avatarUrl},
            {"displayNameStyle", member.displayNameStyle},
            {"displayNameFont", member.displayNameFont},
            {"displayNameColor", member.displayNameColor},
            {"voice", member.voice},
            {"streaming", member.streaming},
            {"camera", member.camera},
            {"speaking", false},
            {"isYou", false}};
}

void VoiceChannels::setServerActivity(const QVariantMap& activity) {
    if (m_serverActivity == activity)
        return;
    m_serverActivity = activity;
    emit serverActivityChanged();
}

QVariantMap VoiceChannels::serverActivity() const { return m_serverActivity; }

void VoiceChannels::setActivities(const QVariantMap& activities) {
    if (m_activities == activities)
        return;
    m_activities = activities;
    show();
}

void VoiceChannels::setSelection(int serverId, int channelId) {
    if (serverId == m_serverId && channelId == m_selectedChannelId)
        return;
    m_serverId = serverId;
    m_selectedChannelId = channelId;
    show();
}

void VoiceChannels::setCall(const std::optional<CallPlace>& call) {
    QAbstractItemModel* participants = call ? call->participants : nullptr;
    const bool sameCall = call && m_call && call->serverId == m_call->serverId &&
                          call->channelId == m_call->channelId && participants == m_participants;
    if (!sameCall)
        m_callStartedAtMs.reset();
    if (call && call->roomElapsedMs && !m_callStartedAtMs)
        m_callStartedAtMs = m_now() - std::max<qint64>(0, *call->roomElapsedMs);
    if (participants != m_participants) {
        for (const auto& connection : std::as_const(m_participantsConnections)) disconnect(connection);
        m_participantsConnections.clear();
        m_participants = participants;
        if (participants) {
            m_participantsConnections = {
                connect(participants, &QAbstractItemModel::rowsInserted, this, &VoiceChannels::show),
                connect(participants, &QAbstractItemModel::rowsRemoved, this, &VoiceChannels::show),
                connect(participants, &QAbstractItemModel::modelReset, this, &VoiceChannels::show),
                connect(participants,
                        &QObject::destroyed,
                        this,
                        [this] {
                            m_participants = nullptr;
                            m_participantsConnections.clear();
                            show();
                        }),
            };
        }
    }
    m_call = call;
    show();
}

void VoiceChannels::showRooms() {
    QHash<int, RecordModel*> kept;
    for (const auto& channel : std::as_const(m_channels)) {
        RecordModel* members = m_roomMembers.take(channel.id);
        if (!members)
            members = new RecordModel(memberRoles(), this);
        const auto room = m_rooms.constFind(channel.id);
        members->setRecords(room == m_rooms.cend() ? QVariantList{} : room->members);
        kept.insert(channel.id, members);
    }
    for (auto* gone : std::as_const(m_roomMembers)) gone->deleteLater();
    m_roomMembers = std::move(kept);
}

void VoiceChannels::show() {
    const qint64 now = m_now();
    std::vector<TickingRow> tickingRows;
    QVariantList records;
    records.reserve(m_channels.size());
    for (const auto& channel : std::as_const(m_channels)) {
        const bool joined =
            m_call && m_participants && m_call->serverId == m_serverId && m_call->channelId == channel.id;
        const auto activityKey = QString::number(m_serverId) + QLatin1Char(':') + QString::number(channel.id);
        const auto summaries = m_activities.value(activityKey);
        const auto activities = summaries.metaType().id() == QMetaType::QVariantList ? summaries.toList()
                                : summaries.toMap().isEmpty()                        ? QVariantList{}
                                                                                     : QVariantList{summaries};
        const auto activity = activities.isEmpty() ? QVariantMap{} : activities.front().toMap();
        QVariantList activityParticipants;
        for (const auto& entry : activities)
            for (const auto& user : entry.toMap().value(QStringLiteral("participantUserIds")).toList())
                if (!activityParticipants.contains(user))
                    activityParticipants.append(user);
        QAbstractItemModel* members =
            joined && m_participants->rowCount() > 0 ? m_participants.data() : m_roomMembers.value(channel.id);
        const int memberCount = members ? members->rowCount() : 0;
        const auto room = m_rooms.constFind(channel.id);
        const auto listed = room == m_rooms.cend() ? std::nullopt : room->startedAtMs;
        const auto startedAt = listed ? listed : joined ? m_callStartedAtMs : std::nullopt;
        QString elapsed;
        if (startedAt && (memberCount > 0 || (joined && m_callStartedAtMs))) {
            elapsed =
                QString::fromStdString(driscord::presence::format_elapsed(std::chrono::milliseconds(now - *startedAt)));
            tickingRows.push_back(TickingRow{
                .id = channel.id,
                .startedAtMs = *startedAt,
                .elapsed = elapsed,
            });
        }
        records.append(QVariantMap{
            {QStringLiteral("id"), channel.id},
            {QStringLiteral("name"), channel.name},
            {QStringLiteral("appearanceAccent"), channel.appearanceAccent},
            {QStringLiteral("joined"), joined},
            {QStringLiteral("selected"), channel.id == m_selectedChannelId},
            {QStringLiteral("elapsed"), elapsed},
            {QStringLiteral("members"), QVariant::fromValue<QObject*>(members)},
            {QStringLiteral("activities"), activities},
            {QStringLiteral("activityAppId"), activity.value(QStringLiteral("appId")).toString()},
            {QStringLiteral("activityId"), activity.value(QStringLiteral("activityId")).toString()},
            {QStringLiteral("activityName"), activity.value(QStringLiteral("appName")).toString()},
            {QStringLiteral("activityCount"), activity.value(QStringLiteral("participantCount")).toInt()},
            {QStringLiteral("activityParticipantUserIds"), activityParticipants},
            {QStringLiteral("activityPreviewTitle"), activity.value(QStringLiteral("previewTitle")).toString()},
            {QStringLiteral("activityPreviewVideo"), activity.value(QStringLiteral("previewVideo")).toBool()},
            {QStringLiteral("activityPreviewSubtitle"), activity.value(QStringLiteral("previewSubtitle")).toString()},
        });
    }
    m_tickingRows = std::move(tickingRows);
    setRecords(records);
    if (m_tickingRows.empty())
        m_ticker->stop();
    else if (!m_ticker->isActive())
        m_ticker->start();
}

void VoiceChannels::updateElapsed() {
    if (m_tickingRows.empty()) {
        m_ticker->stop();
        return;
    }

    const qint64 now = m_now();
    std::vector<std::pair<int, QString>> updates;
    for (auto& entry : m_tickingRows) {
        const auto elapsed = QString::fromStdString(
            driscord::presence::format_elapsed(std::chrono::milliseconds(now - entry.startedAtMs)));
        if (entry.elapsed != elapsed) {
            entry.elapsed = elapsed;
            updates.emplace_back(entry.id, elapsed);
        }
    }
    const QPointer<VoiceChannels> self(this);
    for (const auto& [id, elapsed] : updates) {
        if (!self)
            return;
        updateField(id, QStringLiteral("elapsed"), elapsed);
    }
}
