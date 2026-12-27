#include "data/DirectoryMembers.h"

#include "api/directory/users.hpp"
#include "data/UserDirectory.h"
#include "utils/log.hpp"

#include <QAnyStringView>
#include <QCoreApplication>
#include <QHash>
#include <QTimer>

#include <algorithm>
#include <optional>
#include <utility>

namespace {
    QString trDir(const char* source) { return QCoreApplication::translate("Directory", source); }

    QString text(const std::string& value) { return QString::fromStdString(value); }
    QString text(std::string_view value) {
        return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    }

    using Activity = driscord::directory::UserCache::Activity;

    Activity serverActivity(const std::optional<driscord::presence::MemberPresence>& presence) {
        if (!presence)
            return {};
        const auto& peer = presence->peer;
        return {.voice_channel = presence->channel_id,
                .streaming =
                    std::ranges::find(peer.publishing, handlers::ConnectionId::Screen) != peer.publishing.end(),
                .watching = peer.watching.value_or(false)};
    }

    QVariantMap activityRecord(const Activity& activity) {
        return {
            {QStringLiteral("voiceChannelId"),
             activity.voice_channel ? static_cast<int>(activity.voice_channel->value) : 0},
            {QStringLiteral("streaming"), activity.streaming},
            {QStringLiteral("watching"), activity.watching},
        };
    }
} // namespace

DirectoryMembers::DirectoryMembers(UserDirectory* userDirectory,
                                   handlers::UserId userId,
                                   const driscord::presence::Rooms* rooms,
                                   QObject* parent)
    : QObject(parent)
    , m_userDirectory(userDirectory)
    , m_userId(userId)
    , m_rooms(rooms)
    , m_model(new RecordModel({"id",
                               "username",
                               "displayName",
                               "avatarUrl",
                               "avatarFrame",
                               "displayNameStyle",
                               "displayNameFont",
                               "displayNameColor",
                               "isYou",
                               "inVoice",
                               "channelId",
                               "channelName",
                               "section",
                               "startsSection",
                               "sectionCount",
                               "status",
                               "activity",
                               "roleId",
                               "roleLabel",
                               "roleColor",
                               "serverTagServerId",
                               "serverTag",
                               "serverTagIcon",
                               "serverTagColor",
                               "serverTagServerName"},
                              this))
    , m_refreshTimer(new QTimer(this)) {
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(0);
    connect(m_refreshTimer, &QTimer::timeout, this, &DirectoryMembers::refreshRequested);
}

DirectoryMembers::~DirectoryMembers() { end(false); }

RecordModel* DirectoryMembers::model() const { return m_model; }
QVariantList DirectoryMembers::members() const { return m_members; }
int DirectoryMembers::memberCount() const { return m_members.size(); }
int DirectoryMembers::voiceMemberCount() const { return m_voiceMemberCount; }
bool DirectoryMembers::containsMember(qint64 userId) const { return m_memberIds.contains(userId); }

bool DirectoryMembers::membersLoading(const Core& core) const {
    return !core.ended() && core.selection().server.has_value() &&
           (core.document() == nullptr ||
            (core.selection().channel && core.roles_supported() && !core.channel_members()));
}

std::vector<const handlers::ServerRole*> DirectoryMembers::orderedRoles(const handlers::Server* document) {
    std::vector<const handlers::ServerRole*> roles;
    if (document && document->roles) {
        for (const auto& role : *document->roles) roles.push_back(&role);
        std::ranges::sort(roles, [](const auto* a, const auto* b) { return a->position > b->position; });
    }
    return roles;
}

bool DirectoryMembers::assigned(const handlers::ServerMember& member, handlers::RoleId role) {
    return member.role_ids && std::ranges::find(*member.role_ids, role) != member.role_ids->end();
}

QString DirectoryMembers::roleColor(const handlers::ServerMember& member,
                                    std::span<const handlers::ServerRole* const> roles) {
    for (const auto* role : roles) {
        if (!role->is_everyone && role->color && assigned(member, role->id))
            return text(*role->color);
    }
    return {};
}

QHash<qint64, QString> DirectoryMembers::roleColors(const handlers::Server* document) {
    QHash<qint64, QString> colors;
    if (!document)
        return colors;

    const auto roles = orderedRoles(document);
    for (const auto& member : document->members) {
        if (!member.user.id)
            continue;
        if (auto color = roleColor(member, roles); !color.isEmpty())
            colors.insert(member.user.id->value, std::move(color));
    }
    return colors;
}

QVariantList DirectoryMembers::permissionNames(const std::vector<handlers::Permission>& permissions) {
    QVariantList names;
    for (const auto permission : permissions) names.append(text(handlers::to_string(permission)));
    return names;
}

QVariantMap DirectoryMembers::roleRecord(const handlers::ServerRole& role) {
    return {{"id", static_cast<int>(role.id.value)},
            {"name", text(role.name)},
            {"color", role.color ? text(*role.color) : QString{}},
            {"position", static_cast<int>(role.position)},
            {"hoist", role.hoist},
            {"isEveryone", role.is_everyone},
            {"permissions", permissionNames(role.permissions)}};
}

QString DirectoryMembers::roleAssignmentReason(Core::RoleAssignment assignment) {
    switch (assignment) {
        case Core::RoleAssignment::Allowed:
        case Core::RoleAssignment::Unavailable:
            return {};
        case Core::RoleAssignment::MissingPermission:
            return trDir("You need Manage roles permission to assign roles.");
        case Core::RoleAssignment::RoleHierarchy:
            return trDir("Your highest role must be above this role. Having this role does not let you assign it.");
        case Core::RoleAssignment::OwnerProtected:
            return trDir("Only the server owner can change the owner's roles.");
        case Core::RoleAssignment::MemberHierarchy:
            return trDir("Your highest role must be above this member's highest role.");
        case Core::RoleAssignment::MissingGrantPermission:
            return trDir("You cannot assign a role with permissions you do not have.");
    }
    LOG_ERROR() << "[directory] unknown role assignment result " << static_cast<int>(assignment);
    return {};
}

QVariantList DirectoryMembers::serverMembers(const Core& core) const {
    struct MemberEntry {
        QString displayName;
        int id = 0;
        QVariantMap record;
    };

    const auto* document = core.document();
    if (!document || core.ended())
        return {};

    const auto roles = orderedRoles(document);
    std::vector<MemberEntry> entries;
    entries.reserve(document->members.size());

    for (const auto& member : document->members) {
        if (!member.user.id)
            continue;
        const auto& profile =
            driscord::directory::newest_profile(member.user, m_userDirectory->cache().find(*member.user.id));
        auto record = m_userDirectory->shown(profile);
        record.insert(QStringLiteral("isOwner"), document->owner_id == member.user.id);
        record.insert(QStringLiteral("roleColor"), roleColor(member, roles));
        entries.push_back(MemberEntry{
            .displayName = record.value(QStringLiteral("displayName")).toString(),
            .id = static_cast<int>(member.user.id->value),
            .record = std::move(record),
        });
    }

    std::ranges::sort(entries, [](const MemberEntry& left, const MemberEntry& right) {
        const int name = QString::compare(left.displayName, right.displayName, Qt::CaseInsensitive);
        return name != 0 ? name < 0 : left.id < right.id;
    });

    QVariantList records;
    records.reserve(static_cast<qsizetype>(entries.size()));
    for (auto& entry : entries) records.append(std::move(entry.record));
    return records;
}

QVariantMap DirectoryMembers::memberProfile(const Core& core, int userId) const {
    if (core.ended())
        return {};
    const handlers::UserId id{userId};
    const auto publicProfile = [this, id] {
        auto profile = m_userDirectory->user(id);
        if (!profile) {
            m_userDirectory->cache().want(id);
            return QVariantMap{};
        }
        auto record = *profile;
        record.insert(QStringLiteral("isOwner"), false);
        record.insert(QStringLiteral("isYou"), id == m_userId);
        record.insert(QStringLiteral("rolesSupported"), false);
        record.insert(QStringLiteral("canKick"), false);
        return record;
    };
    const auto* document = core.document();
    if (!document)
        return publicProfile();
    const auto found =
        std::ranges::find_if(document->members, [id](const auto& member) { return member.user.id == id; });
    if (found == document->members.end())
        return publicProfile();
    const auto& profile = driscord::directory::newest_profile(found->user, m_userDirectory->cache().find(id));
    auto record = m_userDirectory->shown(profile);
    record.insert(QStringLiteral("isOwner"), document->owner_id == id);
    record.insert(QStringLiteral("isYou"), id == m_userId);
    record.insert(QStringLiteral("rolesSupported"), core.roles_supported());
    record.insert(QStringLiteral("canKick"), core.can_kick_member(id));
    const auto status = record.value(QStringLiteral("status")).toString();
    const bool available =
        status == QStringLiteral("online") || status == QStringLiteral("dnd") || status == QStringLiteral("unknown");
    int channelId = -1;
    QString channelName;
    QString peerKey;
    bool inCurrentCall = false;
    bool inVoice = false;
    if (available) {
        std::vector<handlers::ChannelId> voiceChannels;
        for (const auto& channel : document->channels) {
            if (core.is_voice_channel(channel.id))
                voiceChannels.push_back(channel.id);
        }
        const auto presence = m_rooms->member_in_server(id, document->id, voiceChannels);
        if (presence) {
            const auto* channel = core.channel(presence->channel_id);
            inVoice = true;
            channelId = channel ? static_cast<int>(channel->id.value) : -1;
            channelName = channel ? text(channel->name) : trDir("Space voice chat");
            peerKey = text(presence->peer.id.value);
            inCurrentCall = presence->local;
        }
        record.insert(QStringLiteral("activity"), activityRecord(serverActivity(presence)));
    }
    record.insert(QStringLiteral("inVoice"), inVoice);
    record.insert(QStringLiteral("channelId"), channelId);
    record.insert(QStringLiteral("channelName"), channelName);
    record.insert(QStringLiteral("peerKey"), peerKey);
    record.insert(QStringLiteral("inCurrentCall"), inCurrentCall);
    QVariantList assignedRoles;
    QVariantList assignableRoles;
    QString color;
    for (const auto* role : orderedRoles(document)) {
        if (role->is_everyone)
            continue;
        auto roleMap = roleRecord(*role);
        const bool hasRole = assigned(*found, role->id);
        roleMap.insert(QStringLiteral("assigned"), hasRole);
        const auto assignment = core.role_assignment(id, role->id, !hasRole);
        roleMap.insert(QStringLiteral("canAssign"), assignment == Core::RoleAssignment::Allowed);
        roleMap.insert(QStringLiteral("assignmentReason"), roleAssignmentReason(assignment));
        if (hasRole)
            assignedRoles.append(roleMap);
        if (hasRole && color.isEmpty() && role->color)
            color = text(*role->color);
        assignableRoles.append(roleMap);
    }
    record.insert(QStringLiteral("roles"), assignedRoles);
    record.insert(QStringLiteral("assignableRoles"), assignableRoles);
    record.insert(QStringLiteral("roleColor"), color);
    return record;
}

void DirectoryMembers::refresh(const Core& core, bool selectingCachedServer) {
    if (selectingCachedServer)
        return;
    m_refreshTimer->stop();
    m_memberIds.clear();
    const auto* document = core.document();
    if (!document || core.ended() || m_ended) {
        m_members.clear();
        m_memberCache.clear();
        m_cachedServerId.reset();
        m_cachedServerRoles.clear();
        m_voiceMemberCount = 0;
        m_model->setRecords({});
        emit changed();
        return;
    }

    std::vector<handlers::ChannelId> voiceChannels;
    for (const auto& channel : document->channels) {
        if (core.is_voice_channel(channel.id))
            voiceChannels.push_back(channel.id);
    }

    if (core.selection().channel && core.roles_supported() && !core.channel_members()) {
        m_members.clear();
        m_memberCache.clear();
        m_cachedServerId.reset();
        m_cachedServerRoles.clear();
        m_voiceMemberCount = 0;
        m_model->setRecords({});
        emit changed();
        return;
    }

    const std::vector<handlers::ServerRole> noRoles;
    const auto& docRoles = document->roles ? *document->roles : noRoles;
    if (m_cachedServerId != document->id || m_cachedServerRoles != docRoles) {
        m_memberCache.clear();
        m_cachedServerId = document->id;
        m_cachedServerRoles = docRoles;
    }

    struct RosterEntry {
        QString displayNameFolded;
        QString sectionKey;
        int sectionOrder = 0;
        qint64 id = 0;
        bool inVoice = false;
        QVariantMap record;
    };

    const auto& roster =
        core.selection().channel && core.channel_members() ? *core.channel_members() : document->members;
    const auto serverRoles = orderedRoles(document);
    std::vector<RosterEntry> entries;
    entries.reserve(roster.size());

    const QString labelOnline = trDir("Online");
    const QString labelMembers = trDir("Members");
    const QString labelOffline = trDir("Offline");
    const QString labelSpaceVoice = trDir("Space voice chat");
    if (m_cachedLabelOnline != labelOnline || m_cachedLabelMembers != labelMembers ||
        m_cachedLabelOffline != labelOffline) {
        m_memberCache.clear();
        m_cachedLabelOnline = labelOnline;
        m_cachedLabelMembers = labelMembers;
        m_cachedLabelOffline = labelOffline;
    }

    const auto& userCache = std::as_const(*m_userDirectory).cache();
    const std::vector<handlers::RoleId> noRoleIds;
    for (const auto& member : roster) {
        if (!member.user.id)
            continue;
        const auto id = *member.user.id;
        m_memberIds.insert(id.value);
        const auto* cachedUser = userCache.find(id);
        const auto& profile = cachedUser && cachedUser->id == member.user.id ? *cachedUser : member.user;
        const auto userStatus = userCache.status(id);
        const bool online = userStatus == handlers::UserStatus::Online || userStatus == handlers::UserStatus::Dnd;
        const bool unknown = userStatus == handlers::UserStatus::Unknown;

        Activity activity;
        if (online || unknown)
            activity = serverActivity(m_rooms->member_in_server(id, document->id, voiceChannels));
        const bool inVoice = activity.voice_channel.has_value();
        const auto* channel = inVoice ? core.channel(*activity.voice_channel) : nullptr;
        const int channelId = channel ? static_cast<int>(channel->id.value) : -1;
        QAnyStringView name;
        if (inVoice)
            name = channel ? QAnyStringView(channel->name) : QAnyStringView(labelSpaceVoice);

        const auto& memberRoleIds = member.role_ids ? *member.role_ids : noRoleIds;
        const auto cachedIt = m_memberCache.constFind(id.value);
        if (cachedIt != m_memberCache.cend() && cachedIt->status == userStatus && cachedIt->activity == activity &&
            cachedIt->channelId == channelId && name == cachedIt->channelName && cachedIt->roleIds == memberRoleIds &&
            cachedIt->profile == profile) {
            entries.push_back(RosterEntry{
                .displayNameFolded = cachedIt->displayNameFolded,
                .sectionKey = cachedIt->sectionKey,
                .sectionOrder = cachedIt->sectionOrder,
                .id = id.value,
                .inVoice = inVoice,
                .record = cachedIt->record,
            });
            continue;
        }

        const QString channelName = name.toString();
        auto record = m_userDirectory->shown(profile);
        if (online || unknown)
            record.insert(QStringLiteral("activity"), activityRecord(activity));
        record.insert(QStringLiteral("isYou"), id == m_userId);
        record.insert(QStringLiteral("inVoice"), inVoice);
        record.insert(QStringLiteral("channelId"), channelId);
        record.insert(QStringLiteral("channelName"), channelName);
        const handlers::ServerRole* topRole = nullptr;
        const handlers::ServerRole* hoistedRole = nullptr;
        QString color;
        for (const auto* role : serverRoles) {
            if (role->is_everyone || !assigned(member, role->id))
                continue;
            if (!topRole)
                topRole = role;
            if (!hoistedRole && role->hoist)
                hoistedRole = role;
            if (color.isEmpty() && role->color)
                color = text(*role->color);
        }
        const auto* displayedRole = hoistedRole ? hoistedRole : topRole;
        record.insert(QStringLiteral("roleId"), displayedRole ? static_cast<int>(displayedRole->id.value) : 0);
        record.insert(QStringLiteral("roleLabel"), displayedRole ? text(displayedRole->name) : QString{});
        record.insert(QStringLiteral("roleColor"), color);
        QString section = online ? labelOnline : unknown ? labelMembers : labelOffline;
        QString sectionKey = online    ? QStringLiteral("online")
                             : unknown ? QStringLiteral("unknown")
                                       : QStringLiteral("offline");
        int sectionOrder = online || unknown ? 1 : 0;
        if (online && hoistedRole) {
            section = text(hoistedRole->name);
            sectionKey = QStringLiteral("role:%1").arg(hoistedRole->id.value);
            sectionOrder = 2 + static_cast<int>(hoistedRole->position);
        }
        record.insert(QStringLiteral("section"), section);
        record.insert(QStringLiteral("sectionKey"), sectionKey);
        record.insert(QStringLiteral("sectionOrder"), sectionOrder);
        auto displayNameFolded = record.value(QStringLiteral("displayName")).toString().toCaseFolded();

        m_memberCache.insert(id.value,
                             MemberCacheEntry{
                                 .profile = profile,
                                 .status = userStatus,
                                 .channelId = channelId,
                                 .channelName = channelName,
                                 .activity = activity,
                                 .roleIds = memberRoleIds,
                                 .displayNameFolded = displayNameFolded,
                                 .sectionKey = sectionKey,
                                 .sectionOrder = sectionOrder,
                                 .record = record,
                             });

        entries.push_back(RosterEntry{
            .displayNameFolded = std::move(displayNameFolded),
            .sectionKey = std::move(sectionKey),
            .sectionOrder = sectionOrder,
            .id = id.value,
            .inVoice = inVoice,
            .record = std::move(record),
        });
    }

    std::ranges::sort(entries, [](const RosterEntry& a, const RosterEntry& b) {
        if (a.sectionOrder != b.sectionOrder)
            return a.sectionOrder > b.sectionOrder;
        if (a.displayNameFolded != b.displayNameFolded)
            return a.displayNameFolded < b.displayNameFolded;
        return a.id < b.id;
    });

    QHash<QString, int> sectionCounts;
    int voiceMemberCount = 0;
    for (const auto& entry : entries) {
        ++sectionCounts[entry.sectionKey];
        if (entry.inVoice)
            ++voiceMemberCount;
    }

    QVariantList records;
    records.reserve(static_cast<qsizetype>(entries.size()));
    QString previousSection;
    for (auto& entry : entries) {
        const bool starts = entry.sectionKey != previousSection;
        // Only section headers (startsSection == true) display sectionCount; keeping non-header rows
        // at 0 avoids detaching all 1000 cached QVariantMaps and emitting spurious dataChanged on presence updates.
        const int count = starts ? sectionCounts.value(entry.sectionKey) : 0;
        if (entry.record.value(QStringLiteral("startsSection")).toBool() != starts ||
            !entry.record.contains(QStringLiteral("startsSection"))) {
            entry.record.insert(QStringLiteral("startsSection"), starts);
        }
        if (entry.record.value(QStringLiteral("sectionCount")).toInt() != count ||
            !entry.record.contains(QStringLiteral("sectionCount"))) {
            entry.record.insert(QStringLiteral("sectionCount"), count);
        }
        if (auto it = m_memberCache.find(entry.id); it != m_memberCache.end())
            it->record = entry.record;
        previousSection = entry.sectionKey;
        records.append(std::move(entry.record));
    }

    if (!m_memberCache.isEmpty()) {
        for (auto it = m_memberCache.begin(); it != m_memberCache.end();) {
            if (!m_memberIds.contains(it.key()))
                it = m_memberCache.erase(it);
            else
                ++it;
        }
    }

    auto previous = std::exchange(m_members, std::move(records));
    m_voiceMemberCount = voiceMemberCount;
    m_model->setRecords(m_members, &previous);
    emit changed();
}

void DirectoryMembers::scheduleRefresh(bool coreEnded) {
    if (!m_ended && !coreEnded && !m_refreshTimer->isActive())
        m_refreshTimer->start();
}

void DirectoryMembers::end(bool clearModel) {
    m_ended = true;
    m_refreshTimer->stop();
    m_memberIds.clear();
    m_members.clear();
    m_memberCache.clear();
    m_cachedServerId.reset();
    m_cachedServerRoles.clear();
    m_voiceMemberCount = 0;
    if (clearModel)
        m_model->setRecords({});
}
