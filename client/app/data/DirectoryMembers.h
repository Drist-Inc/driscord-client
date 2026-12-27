#pragma once

#include "api/directory/directory.hpp"
#include "api/presence/rooms.hpp"
#include "data/RecordModel.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <span>
#include <vector>

class QTimer;
class UserDirectory;

class DirectoryMembers : public QObject {
    Q_OBJECT
public:
    using Core = driscord::directory::Directory;

    DirectoryMembers(UserDirectory* userDirectory,
                     handlers::UserId userId,
                     const driscord::presence::Rooms* rooms,
                     QObject* parent = nullptr);
    ~DirectoryMembers() override;

    RecordModel* model() const;
    QVariantList members() const;
    QVariantList serverMembers(const Core& core) const;
    QVariantMap memberProfile(const Core& core, int userId) const;
    int memberCount() const;
    int voiceMemberCount() const;
    bool membersLoading(const Core& core) const;
    bool containsMember(qint64 userId) const;

    void refresh(const Core& core, bool selectingCachedServer);
    void scheduleRefresh(bool coreEnded);
    void end(bool clearModel);

    static std::vector<const handlers::ServerRole*> orderedRoles(const handlers::Server* document);
    static bool assigned(const handlers::ServerMember& member, handlers::RoleId role);
    static QString roleColor(const handlers::ServerMember& member, std::span<const handlers::ServerRole* const> roles);
    static QHash<qint64, QString> roleColors(const handlers::Server* document);
    static QVariantList permissionNames(const std::vector<handlers::Permission>& permissions);
    static QVariantMap roleRecord(const handlers::ServerRole& role);
    static QString roleAssignmentReason(Core::RoleAssignment assignment);

signals:
    void changed();
    void refreshRequested();

private:
    UserDirectory* m_userDirectory;
    const handlers::UserId m_userId;
    const driscord::presence::Rooms* m_rooms;
    RecordModel* m_model;
    QTimer* m_refreshTimer;
    QSet<qint64> m_memberIds;
    QVariantList m_members;
    struct MemberCacheEntry {
        handlers::User profile;
        handlers::UserStatus status = handlers::UserStatus::Unknown;
        int channelId = -1;
        QString channelName;
        driscord::directory::UserCache::Activity activity;
        std::vector<handlers::RoleId> roleIds;
        QString displayNameFolded;
        QString sectionKey;
        int sectionOrder = 0;
        QVariantMap record;
    };
    std::optional<handlers::ServerId> m_cachedServerId;
    std::vector<handlers::ServerRole> m_cachedServerRoles;
    QString m_cachedLabelOnline;
    QString m_cachedLabelMembers;
    QString m_cachedLabelOffline;
    QHash<qint64, MemberCacheEntry> m_memberCache;
    int m_voiceMemberCount = 0;
    bool m_ended = false;
};
