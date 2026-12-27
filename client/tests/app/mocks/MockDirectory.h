#pragma once

#include "api/directory/directory.hpp"
#include "api/validation.hpp"
#include "data/RecordModel.h"
#include "data/UserModels.h"
#include "data/VoiceChannels.h"
#include "mocks/MockProperty.h"
#include "session/FormRules.h"

#include <QCoreApplication>
#include <QHash>
#include <QObject>
#include <QRegularExpression>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <algorithm>

class MockDirectory final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariant servers READ servers WRITE setServers NOTIFY serversChanged)
    Q_PROPERTY(QVariantList serverTagOptions READ serverTagOptions NOTIFY serversChanged)
    Q_PROPERTY(bool spacesEnabled MEMBER spacesEnabled_ NOTIFY spaceChannelsChanged)
    Q_PROPERTY(QVariantMap normalServerActivity MEMBER normalServerActivity_ NOTIFY spaceChannelsChanged)
    Q_PROPERTY(QVariantList spaceChannels MEMBER spaceChannels_ NOTIFY spaceChannelsChanged)
    Q_PROPERTY(bool canEditSelectedSpace MEMBER canEditSelectedSpace_ NOTIFY canEditSelectedSpaceChanged)
    Q_PROPERTY(QVariantList voiceChannels MEMBER voiceChannels_ WRITE setVoiceChannels NOTIFY voiceChannelsChanged)
    Q_PROPERTY(QVariantList voiceRegionOptions MEMBER voiceRegionOptions_ NOTIFY voiceRegionsChanged)
    Q_PROPERTY(bool voiceRegionsLoading MEMBER voiceRegionsLoading_ NOTIFY voiceRegionsChanged)
    Q_PROPERTY(bool voiceRegionsAvailable MEMBER voiceRegionsAvailable_ NOTIFY voiceRegionsChanged)
    Q_PROPERTY(QVariantMap channelVoiceRegions MEMBER channelVoiceRegions_ NOTIFY voiceChannelsChanged)
    Q_PROPERTY(QVariantList users READ users WRITE setUsers NOTIFY usersChanged)
    Q_PROPERTY(QVariantList members READ members WRITE setMembers NOTIFY membersChanged)
    Q_PROPERTY(QString selectedServerUsername READ selectedServerUsername WRITE setSelectedServerUsername NOTIFY
                   selectedServerChanged)
    Q_PROPERTY(QString selectedServerTag READ selectedServerTag WRITE setSelectedServerTag NOTIFY selectedServerChanged)
    Q_PROPERTY(QString selectedServerTagIcon READ selectedServerTagIcon WRITE setSelectedServerTagIcon NOTIFY
                   selectedServerChanged)
    Q_PROPERTY(QString selectedServerTagColor READ selectedServerTagColor WRITE setSelectedServerTagColor NOTIFY
                   selectedServerChanged)
    Q_PROPERTY(QString selectedServerAppearanceAccent READ selectedServerAppearanceAccent WRITE
                   setSelectedServerAppearanceAccent NOTIFY selectedServerChanged)
    Q_PROPERTY(QVariantMap selectedServerMediaTemplate READ selectedServerMediaTemplate WRITE
                   setSelectedServerMediaTemplate NOTIFY serverMediaTemplateChanged)
    Q_PROPERTY(bool serverMediaTemplateSaving READ serverMediaTemplateSaving WRITE setServerMediaTemplateSaving NOTIFY
                   serverMediaTemplateChanged)
    Q_PROPERTY(bool canEditSelectedServerMediaTemplate READ canEditSelectedServerMediaTemplate WRITE
                   setCanEditSelectedServerMediaTemplate NOTIFY rolesChanged)
    Q_PROPERTY(bool canApplyServerMediaTemplate READ canApplyServerMediaTemplate WRITE setCanApplyServerMediaTemplate
                   NOTIFY rolesChanged)
    Q_PROPERTY(int serverMediaTemplateCalls MEMBER serverMediaTemplateCalls_ NOTIFY callsChanged)
    Q_PROPERTY(QVariantMap lastServerMediaTemplate MEMBER lastServerMediaTemplate_ NOTIFY callsChanged)
    Q_PROPERTY(
        bool lastServerMediaTemplateApplyToExisting MEMBER lastServerMediaTemplateApplyToExisting_ NOTIFY callsChanged)
    Q_PROPERTY(QVariantList publicServers READ publicServers WRITE setPublicServers NOTIFY discoveryChanged)
    Q_PROPERTY(bool discoveryBusy READ discoveryBusy WRITE setDiscoveryBusy NOTIFY discoveryChanged)
    Q_PROPERTY(QString discoveryError READ discoveryError WRITE setDiscoveryError NOTIFY discoveryChanged)
    Q_PROPERTY(QVariantList serverMembers READ serverMembers WRITE setServerMembers NOTIFY rolesChanged)
    Q_PROPERTY(QVariant memberModel READ memberModel CONSTANT)
    Q_PROPERTY(int memberCount READ memberCount NOTIFY membersChanged)
    Q_PROPERTY(int voiceMemberCount READ voiceMemberCount NOTIFY membersChanged)
    Q_PROPERTY(bool membersLoading READ membersLoading WRITE setMembersLoading NOTIFY membersChanged)
    Q_PROPERTY(QString userSearch MEMBER userSearch_ NOTIFY usersChanged)
    Q_PROPERTY(bool usersSearched READ usersSearched NOTIFY usersChanged)
    Q_PROPERTY(
        QString selectedServerName READ selectedServerName WRITE setSelectedServerName NOTIFY selectedServerChanged)
    Q_PROPERTY(bool canManageSelectedServer READ canManageSelectedServer WRITE setCanManageSelectedServer NOTIFY
                   selectedServerChanged)
    Q_PROPERTY(QString selectedServerAvatarUrl READ selectedServerAvatarUrl WRITE setSelectedServerAvatarUrl NOTIFY
                   selectedServerChanged)
    Q_PROPERTY(bool canEditSelectedServer READ canEditSelectedServer WRITE setCanEditSelectedServer NOTIFY rolesChanged)
    Q_PROPERTY(QString selectedServerDescription READ selectedServerDescription WRITE setSelectedServerDescription
                   NOTIFY selectedServerChanged)
    Q_PROPERTY(int systemChannelId READ systemChannelId WRITE setSystemChannelId NOTIFY selectedServerChanged)
    Q_PROPERTY(int selectedServerAfkTimeoutMinutes READ selectedServerAfkTimeoutMinutes WRITE
                   setSelectedServerAfkTimeoutMinutes NOTIFY selectedServerChanged)
    Q_PROPERTY(QVariantList systemChannelOptions READ systemChannelOptions WRITE setSystemChannelOptions NOTIFY
                   selectedServerChanged)
    Q_PROPERTY(QVariantMap lastServerCall READ lastServerCall NOTIFY callsChanged)
    Q_PROPERTY(int renameServerCalls READ renameServerCalls NOTIFY callsChanged)
    Q_PROPERTY(int uploadServerAvatarCalls READ uploadServerAvatarCalls NOTIFY callsChanged)
    Q_PROPERTY(int selectedServerId READ selectedServerId WRITE setSelectedServerId NOTIFY selectionChanged)
    Q_PROPERTY(int selectedChannelId READ selectedChannelId WRITE setSelectedChannelId NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedChannelName READ selectedChannelName NOTIFY selectionChanged)
    Q_PROPERTY(int previewServerId READ previewServerId NOTIFY previewChanged)
    Q_PROPERTY(bool previewLoading READ previewLoading WRITE setPreviewLoading NOTIFY previewChanged)
    Q_PROPERTY(QVariantList previewVoiceChannels READ previewVoiceChannels NOTIFY previewChanged)
    Q_PROPERTY(QVariantMap serverVoiceChannels MEMBER serverVoiceChannels_ NOTIFY previewChanged)
    Q_PROPERTY(QVariantMap channelCards MEMBER channelCards_ NOTIFY cardsChanged)
    Q_PROPERTY(QVariantList loadedChannelCards MEMBER loadedChannelCards_ NOTIFY callsChanged)
    Q_PROPERTY(QVariantMap inviteCards MEMBER inviteCards_ NOTIFY cardsChanged)
    Q_PROPERTY(QVariantList loadedInviteCards MEMBER loadedInviteCards_ NOTIFY callsChanged)
    Q_PROPERTY(int selectServerCalls READ selectServerCalls NOTIFY callsChanged)
    Q_PROPERTY(int createServerCalls READ createServerCalls NOTIFY callsChanged)
    Q_PROPERTY(int createChannelCalls READ createChannelCalls NOTIFY callsChanged)
    Q_PROPERTY(int deleteChannelCalls READ deleteChannelCalls NOTIFY callsChanged)
    Q_PROPERTY(int lastDeletedChannelId READ lastDeletedChannelId NOTIFY callsChanged)
    Q_PROPERTY(bool channelDeleting READ channelDeleting WRITE setChannelDeleting NOTIFY channelDeleteChanged)
    Q_PROPERTY(
        QString channelDeleteError READ channelDeleteError WRITE setChannelDeleteError NOTIFY channelDeleteChanged)
    Q_PROPERTY(int acceptInviteCalls READ acceptInviteCalls NOTIFY callsChanged)
    Q_PROPERTY(int previewInviteCalls READ previewInviteCalls NOTIFY callsChanged)
    Q_PROPERTY(QVariantMap invitePreview READ invitePreview NOTIFY invitePreviewChanged)
    Q_PROPERTY(QString invitePreviewCode READ invitePreviewCode NOTIFY invitePreviewChanged)
    Q_PROPERTY(bool invitePreviewLoading READ invitePreviewLoading NOTIFY invitePreviewChanged)
    Q_PROPERTY(QString invitePreviewError READ invitePreviewError NOTIFY invitePreviewChanged)
    Q_PROPERTY(int loadInvitesCalls READ loadInvitesCalls NOTIFY callsChanged)
    Q_PROPERTY(int loadOwnInviteCalls READ loadOwnInviteCalls NOTIFY callsChanged)
    Q_PROPERTY(int createInviteCalls READ createInviteCalls NOTIFY callsChanged)
    Q_PROPERTY(int deleteInviteCalls READ deleteInviteCalls NOTIFY callsChanged)
    Q_PROPERTY(QString lastDeletedInviteCode READ lastDeletedInviteCode NOTIFY callsChanged)
    Q_PROPERTY(QString copiedInviteText READ copiedInviteText NOTIFY callsChanged)
    Q_PROPERTY(
        bool canViewSelectedInvites READ canViewSelectedInvites WRITE setCanViewSelectedInvites NOTIFY rolesChanged)
    Q_PROPERTY(QVariantMap ownInvites READ ownInvites WRITE setOwnInvites NOTIFY invitesChanged)
    Q_PROPERTY(QVariantMap allInvites READ allInvites NOTIFY invitesChanged)
    Q_PROPERTY(QVariant ownInviteModel READ ownInviteModel CONSTANT)
    Q_PROPERTY(QVariantList inviteLifetimeOptions READ inviteLifetimeOptions CONSTANT)
    Q_PROPERTY(QVariantList inviteTargetOptions READ inviteTargetOptions WRITE setInviteTargetOptions NOTIFY
                   inviteTargetOptionsChanged)
    Q_PROPERTY(QVariantMap lastInviteOptions MEMBER lastInviteOptions_ NOTIFY callsChanged)
    Q_PROPERTY(int cancelUserInvitesCalls MEMBER cancelUserInvitesCalls_ NOTIFY callsChanged)
    Q_PROPERTY(QVariantList invites READ invites WRITE setInvites NOTIFY invitesChanged)
    Q_PROPERTY(QVariant inviteModel READ inviteModel CONSTANT)
    Q_PROPERTY(bool inviteBusy READ inviteBusy WRITE setInviteBusy NOTIFY invitesChanged)
    Q_PROPERTY(QString inviteError READ inviteError WRITE setInviteError NOTIFY invitesChanged)
    Q_PROPERTY(QString createdInviteCode READ createdInviteCode WRITE setCreatedInviteCode NOTIFY invitesChanged)
    Q_PROPERTY(QString ownInviteCode READ ownInviteCode WRITE setOwnInviteCode NOTIFY invitesChanged)
    Q_PROPERTY(bool ownInviteLoading READ ownInviteLoading WRITE setOwnInviteLoading NOTIFY invitesChanged)
    Q_PROPERTY(bool ownInviteKnown READ ownInviteKnown WRITE setOwnInviteKnown NOTIFY invitesChanged)
    Q_PROPERTY(QString ownInviteError READ ownInviteError WRITE setOwnInviteError NOTIFY invitesChanged)
    Q_PROPERTY(QVariantMap inviteTemplate MEMBER inviteTemplate_ NOTIFY inviteTemplateChanged)
    Q_PROPERTY(bool inviteTemplateLoading MEMBER inviteTemplateLoading_ NOTIFY inviteTemplateChanged)
    Q_PROPERTY(QString inviteTemplateError MEMBER inviteTemplateError_ NOTIFY inviteTemplateChanged)
    Q_PROPERTY(bool autoOwnInviteReply READ autoOwnInviteReply WRITE setAutoOwnInviteReply NOTIFY callsChanged)
    Q_PROPERTY(QVariantMap serverOwnInvites READ serverOwnInvites WRITE setServerOwnInvites NOTIFY callsChanged)
    Q_PROPERTY(QString nextInviteError READ nextInviteError WRITE setNextInviteError NOTIFY callsChanged)
    Q_PROPERTY(QString lastName READ lastName NOTIFY callsChanged)
    Q_PROPERTY(QString lastDescription READ lastDescription NOTIFY callsChanged)
    Q_PROPERTY(QString lastKind READ lastKind NOTIFY callsChanged)
    Q_PROPERTY(QString lastInviteCode READ lastInviteCode NOTIFY callsChanged)
    Q_PROPERTY(int lastInvitedUserId READ lastInvitedUserId NOTIFY callsChanged)
    Q_PROPERTY(int lastRenamedChannelId READ lastRenamedChannelId NOTIFY callsChanged)
    Q_PROPERTY(int lastMediaChannelId READ lastMediaChannelId NOTIFY callsChanged)
    Q_PROPERTY(QVariantMap lastChannelMedia READ lastChannelMedia NOTIFY callsChanged)
    Q_PROPERTY(QString lastChannelVoiceRegion READ lastChannelVoiceRegion NOTIFY callsChanged)
    Q_PROPERTY(int channelSettingsWriteCount READ channelSettingsWriteCount NOTIFY callsChanged)
    Q_PROPERTY(int loadVoiceRegionsCalls READ loadVoiceRegionsCalls NOTIFY callsChanged)
    Q_PROPERTY(int serverTagMaxLength READ serverTagMaxLength CONSTANT)
    Q_PROPERTY(int nameMaxLength READ nameMaxLength CONSTANT)
    Q_PROPERTY(int descriptionMaxLength READ descriptionMaxLength CONSTANT)
    Q_PROPERTY(QVariantList roles READ roles WRITE setRoles NOTIFY rolesChanged)
    Q_PROPERTY(QVariant roleModel READ roleModel CONSTANT)
    Q_PROPERTY(QVariantList permissionOptions READ permissionOptions WRITE setPermissionOptions NOTIFY rolesChanged)
    Q_PROPERTY(bool selectedServerRolesEnabled READ selectedServerRolesEnabled WRITE setSelectedServerRolesEnabled
                   NOTIFY rolesChanged)
    Q_PROPERTY(int selectedServerOwnerId READ selectedServerOwnerId WRITE setSelectedServerOwnerId NOTIFY rolesChanged)
    Q_PROPERTY(bool isSelectedServerOwner READ isSelectedServerOwner WRITE setIsSelectedServerOwner NOTIFY rolesChanged)
    Q_PROPERTY(
        bool canManageSelectedRoles READ canManageSelectedRoles WRITE setCanManageSelectedRoles NOTIFY rolesChanged)
    Q_PROPERTY(bool canEditSelectedChannelOverwrites READ canEditSelectedChannelOverwrites WRITE
                   setCanEditSelectedChannelOverwrites NOTIFY canEditSelectedChannelOverwritesChanged)
    Q_PROPERTY(bool roleSaving READ roleSaving WRITE setRoleSaving NOTIFY rolesChanged)
    Q_PROPERTY(bool roleReordering READ roleReordering WRITE setRoleReordering NOTIFY rolesChanged)
    Q_PROPERTY(QString roleError READ roleError WRITE setRoleError NOTIFY rolesChanged)
    Q_PROPERTY(bool memberKicking READ memberKicking WRITE setMemberKicking NOTIFY rolesChanged)
    Q_PROPERTY(QString kickError READ kickError WRITE setKickError NOTIFY rolesChanged)
    Q_PROPERTY(QVariantList channelOverwrites READ channelOverwrites WRITE setChannelOverwrites NOTIFY rolesChanged)
    Q_PROPERTY(int channelOverwritesChannelId READ channelOverwritesChannelId WRITE setChannelOverwritesChannelId NOTIFY
                   rolesChanged)
    Q_PROPERTY(QVariantMap activationPreview READ activationPreview WRITE setActivationPreview NOTIFY rolesChanged)
    Q_PROPERTY(QVariantMap memberProfiles READ memberProfiles WRITE setMemberProfiles NOTIFY rolesChanged)
    Q_PROPERTY(
        QVariantList overwriteTargetRows READ overwriteTargetRows WRITE setOverwriteTargetRows NOTIFY rolesChanged)
    Q_PROPERTY(QVariantMap lastRoleCall READ lastRoleCall NOTIFY callsChanged)
    Q_PROPERTY(int roleCallCount READ roleCallCount NOTIFY callsChanged)
    Q_PROPERTY(bool canCreateSelectedChannel READ canCreateSelectedChannel WRITE setCanCreateSelectedChannel NOTIFY
                   rolesChanged)
    Q_PROPERTY(
        bool canInviteSelectedUsers READ canInviteSelectedUsers WRITE setCanInviteSelectedUsers NOTIFY rolesChanged)
    Q_PROPERTY(
        bool canCreateSelectedInvite READ canCreateSelectedInvite WRITE setCanCreateSelectedInvite NOTIFY rolesChanged)
    Q_PROPERTY(bool canManageSelectedInvites READ canManageSelectedInvites WRITE setCanManageSelectedInvites NOTIFY
                   rolesChanged)
    Q_PROPERTY(bool canConnectChannels READ canConnectChannels WRITE setCanConnectChannels NOTIFY rolesChanged)

    MOCK_PROPERTY(QString, selectedServerUsername, setSelectedServerUsername, selectedServerChanged, {})
    MOCK_PROPERTY(QString, selectedServerTag, setSelectedServerTag, selectedServerChanged, {})
    MOCK_PROPERTY(QString, selectedServerTagIcon, setSelectedServerTagIcon, selectedServerChanged, {})
    MOCK_PROPERTY(QString, selectedServerTagColor, setSelectedServerTagColor, selectedServerChanged, {})
    MOCK_PROPERTY(QString, selectedServerAppearanceAccent, setSelectedServerAppearanceAccent, selectedServerChanged, {})
    MOCK_PROPERTY(QVariantMap,
                  selectedServerMediaTemplate,
                  setSelectedServerMediaTemplate,
                  serverMediaTemplateChanged,
                  {})
    MOCK_PROPERTY(bool, serverMediaTemplateSaving, setServerMediaTemplateSaving, serverMediaTemplateChanged, false)
    MOCK_PROPERTY(bool, canEditSelectedServerMediaTemplate, setCanEditSelectedServerMediaTemplate, rolesChanged, false)
    MOCK_PROPERTY(bool, canApplyServerMediaTemplate, setCanApplyServerMediaTemplate, rolesChanged, false)
    MOCK_PROPERTY(QVariantList, publicServers, setPublicServers, discoveryChanged, {})
    MOCK_PROPERTY(bool, discoveryBusy, setDiscoveryBusy, discoveryChanged, false)
    MOCK_PROPERTY(QString, discoveryError, setDiscoveryError, discoveryChanged, {})
    MOCK_PROPERTY(QString, selectedServerName, setSelectedServerName, selectedServerChanged, {})
    MOCK_PROPERTY(QString, selectedServerAvatarUrl, setSelectedServerAvatarUrl, selectedServerChanged, {})
    MOCK_PROPERTY(bool, canEditSelectedServer, setCanEditSelectedServer, rolesChanged, false)
    MOCK_PROPERTY(QString, selectedServerDescription, setSelectedServerDescription, selectedServerChanged, {})
    MOCK_PROPERTY(int, systemChannelId, setSystemChannelId, selectedServerChanged, -1)
    MOCK_PROPERTY(int, selectedServerAfkTimeoutMinutes, setSelectedServerAfkTimeoutMinutes, selectedServerChanged, 4320)
    MOCK_PROPERTY(QVariantList, systemChannelOptions, setSystemChannelOptions, selectedServerChanged, {})
    MOCK_PROPERTY(int, selectedServerId, setSelectedServerId, selectionChanged, -1)
    MOCK_PROPERTY(int, selectedChannelId, setSelectedChannelId, selectionChanged, -1)

    QString selectedChannelName() const {
        for (const auto& value : voiceChannels_) {
            const auto channel = value.toMap();
            if (channel.value("id").toInt() == selectedChannelId())
                return channel.value("name").toString();
        }
        return {};
    }
    MOCK_PROPERTY(bool, previewLoading, setPreviewLoading, previewChanged, false)
    MOCK_PROPERTY(bool, membersLoading, setMembersLoading, membersChanged, false)
    MOCK_PROPERTY(QVariantList, roles, setRoles, rolesChanged, {})
    QVariantList permissionOptions_;
    QVariantList permissionOptions() const {
        QVariantList records;
        for (const auto& value : permissionOptions_) {
            auto option = value.toMap();
            const auto context = option.value("translationContext").toString().toUtf8();
            const auto label = option.value("sourceLabel").toString().toUtf8();
            const auto description = option.value("sourceDescription").toString().toUtf8();
            option.insert("label", QCoreApplication::translate(context.constData(), label.constData()));
            option.insert("description", QCoreApplication::translate(context.constData(), description.constData()));
            records.append(option);
        }
        return records;
    }
    void setPermissionOptions(const QVariantList& options) {
        QVariantList records;
        for (const auto& value : options) {
            auto option = value.toMap();
            if (!option.contains("sourceLabel"))
                option.insert("sourceLabel", option.value("label"));
            if (!option.contains("sourceDescription"))
                option.insert("sourceDescription", option.value("description"));
            if (!option.contains("translationContext"))
                option.insert("translationContext", QStringLiteral("Directory"));
            records.append(option);
        }
        permissionOptions_ = records;
        emit rolesChanged();
    }
    MOCK_PROPERTY(bool, selectedServerRolesEnabled, setSelectedServerRolesEnabled, rolesChanged, false)
    MOCK_PROPERTY(int, selectedServerOwnerId, setSelectedServerOwnerId, rolesChanged, 0)
    MOCK_PROPERTY(bool, isSelectedServerOwner, setIsSelectedServerOwner, rolesChanged, false)
    MOCK_PROPERTY(bool, canManageSelectedRoles, setCanManageSelectedRoles, rolesChanged, false)
    bool canEditSelectedChannelOverwrites_ = false;
    bool canEditSelectedChannelOverwrites() const { return canEditSelectedChannelOverwrites_; }
    void setCanEditSelectedChannelOverwrites(bool value) {
        if (canEditSelectedChannelOverwrites_ == value)
            return;
        canEditSelectedChannelOverwrites_ = value;
        emit canEditSelectedChannelOverwritesChanged();
        emit rolesChanged();
    }
    MOCK_PROPERTY(bool, roleSaving, setRoleSaving, rolesChanged, false)
    MOCK_PROPERTY(bool, roleReordering, setRoleReordering, rolesChanged, false)
    MOCK_PROPERTY(QString, roleError, setRoleError, rolesChanged, {})
    MOCK_PROPERTY(bool, memberKicking, setMemberKicking, rolesChanged, false)
    MOCK_PROPERTY(QString, kickError, setKickError, rolesChanged, {})
    MOCK_PROPERTY(QVariantList, channelOverwrites, setChannelOverwrites, rolesChanged, {})
    MOCK_PROPERTY(int, channelOverwritesChannelId, setChannelOverwritesChannelId, rolesChanged, -1)
    MOCK_PROPERTY(QVariantMap, activationPreview, setActivationPreview, rolesChanged, {})
    MOCK_PROPERTY(QVariantMap, memberProfiles, setMemberProfiles, rolesChanged, {})
    MOCK_PROPERTY(QVariantList, overwriteTargetRows, setOverwriteTargetRows, rolesChanged, {})
    MOCK_PROPERTY(bool, canCreateSelectedChannel, setCanCreateSelectedChannel, rolesChanged, false)
    MOCK_PROPERTY(bool, canInviteSelectedUsers, setCanInviteSelectedUsers, rolesChanged, true)
    MOCK_PROPERTY(bool, canCreateSelectedInvite, setCanCreateSelectedInvite, rolesChanged, true)
    MOCK_PROPERTY(bool, canManageSelectedInvites, setCanManageSelectedInvites, rolesChanged, true)
    MOCK_PROPERTY(bool, canViewSelectedInvites, setCanViewSelectedInvites, rolesChanged, true)
    MOCK_PROPERTY(QVariantMap, ownInvites, setOwnInvites, invitesChanged, {})
    MOCK_PROPERTY(QVariantList, inviteTargetOptions, setInviteTargetOptions, inviteTargetOptionsChanged, {})
    MOCK_PROPERTY(QVariantList, invites, setInvites, invitesChanged, {})
    MOCK_PROPERTY(bool, inviteBusy, setInviteBusy, invitesChanged, false)
    MOCK_PROPERTY(QString, inviteError, setInviteError, invitesChanged, {})
    MOCK_PROPERTY(QString, createdInviteCode, setCreatedInviteCode, invitesChanged, {})
    MOCK_PROPERTY(QString, ownInviteCode, setOwnInviteCode, invitesChanged, {})
    MOCK_PROPERTY(bool, ownInviteLoading, setOwnInviteLoading, invitesChanged, false)
    MOCK_PROPERTY(bool, ownInviteKnown, setOwnInviteKnown, invitesChanged, true)
    MOCK_PROPERTY(QString, ownInviteError, setOwnInviteError, invitesChanged, {})
    MOCK_PROPERTY(bool, autoOwnInviteReply, setAutoOwnInviteReply, callsChanged, true)
    MOCK_PROPERTY(QVariantMap, serverOwnInvites, setServerOwnInvites, callsChanged, {})
    MOCK_PROPERTY(QString, nextInviteError, setNextInviteError, callsChanged, {})
    MOCK_PROPERTY(bool, canConnectChannels, setCanConnectChannels, rolesChanged, true)
    MOCK_PROPERTY(bool, channelDeleting, setChannelDeleting, channelDeleteChanged, false)
    MOCK_PROPERTY(QString, channelDeleteError, setChannelDeleteError, channelDeleteChanged, {})
    MOCK_PROPERTY(QVariantList, serverMembers, setServerMembers, rolesChanged, {})

public:
    QVariantList serverTagOptions() const {
        QVariantList options;
        for (int at = 0; at < serversModel_->count(); ++at) {
            const auto server = serversModel_->get(at);
            if (!server.value(QStringLiteral("serverTag")).toString().isEmpty())
                options.append(server);
        }
        return options;
    }

    bool canManageSelectedServer() const { return canManageSelectedServer_; }
    void setCanManageSelectedServer(bool value) {
        canManageSelectedServer_ = value;
        if (!selectedServerRolesEnabled_)
            canCreateSelectedChannel_ = value;
        emit selectedServerChanged();
        emit rolesChanged();
    }
    explicit MockDirectory(QObject* parent = nullptr)
        : QObject(parent)
        , serversModel_(
              new RecordModel({"id", "name", "avatarUrl", "serverTag", "serverTagIcon", "serverTagColor"}, this))
        , membersModel_(new RecordModel({"id",
                                         "displayName",
                                         "username",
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
        , invitesModel_(new RecordModel({"code",
                                         "creatorId",
                                         "creatorName",
                                         "creatorUsername",
                                         "createdAt",
                                         "link",
                                         "expiresAt",
                                         "maxUses",
                                         "usesCount",
                                         "targetName",
                                         "usageCountSince",
                                         "status",
                                         "canRevoke"},
                                        this))
        , rolesModel_(new RecordModel({"id",
                                       "name",
                                       "color",
                                       "position",
                                       "hoist",
                                       "isEveryone",
                                       "permissions",
                                       "canEdit",
                                       "canDelete",
                                       "canMoveUp",
                                       "canMoveDown"},
                                      this)) {
        ownInvitesModel_ = new RecordModel({"code",
                                            "creatorId",
                                            "creatorName",
                                            "creatorUsername",
                                            "createdAt",
                                            "link",
                                            "expiresAt",
                                            "maxUses",
                                            "usesCount",
                                            "targetName",
                                            "usageCountSince",
                                            "status",
                                            "canRevoke"},
                                           this);
        inviteTargetOptions_ = {QVariantMap{{"id", 0}, {"label", "On server"}}};
        connect(this, &MockDirectory::rolesChanged, this, [this] { rolesModel_->setRecords(roles_); });
        connect(this, &MockDirectory::invitesChanged, this, [this] {
            invitesModel_->setRecords(detailedRows(invites_));
            ownInvitesModel_->setRecords(detailedRows(ownInvites_.value("items").toList()));
        });
    }

    QVariantMap allInvites() const {
        return {{"items", detailedRows(invites_)}, {"serverTime", "2026-10-14T12:00:00Z"}};
    }
    QVariant ownInviteModel() const { return QVariant::fromValue(static_cast<QObject*>(ownInvitesModel_)); }
    QVariantList inviteLifetimeOptions() const {
        QVariantList rows;
        const QStringList values{"30m", "1h", "6h", "12h", "1d", "7d", "14d", "30d", "never"};
        const QStringList
            labels{"30 minutes", "1 hour", "6 hours", "12 hours", "1 day", "7 days", "14 days", "30 days", "Never"};
        for (int at = 0; at < values.size(); ++at)
            rows.append(
                QVariantMap{{"value", values[at]},
                            {"label", QCoreApplication::translate("Directory", labels[at].toUtf8().constData())}});
        return rows;
    }
    Q_INVOKABLE bool canCreateInvite(const QString& lifetime, const QString& maxUses, int target) const {
        static const QRegularExpression decimal(QStringLiteral("^[0-9]*$"));
        if (!canCreateSelectedInvite_ || !decimal.match(maxUses).hasMatch() ||
            (!maxUses.isEmpty() && maxUses.count('0') == maxUses.size()))
            return false;
        const auto lifetimes = inviteLifetimeOptions();
        return std::ranges::any_of(lifetimes,
                                   [&](const auto& value) { return value.toMap().value("value") == lifetime; }) &&
               std::ranges::any_of(inviteTargetOptions_,
                                   [&](const auto& value) { return value.toMap().value("id").toInt() == target; });
    }
    Q_INVOKABLE void createConfiguredInvite(const QString& lifetime,
                                            const QString& maxUses,
                                            int target,
                                            const QString& greeting = {},
                                            const QString& appearanceAccent = {},
                                            const QVariantMap& decorations = {}) {
        if (!canCreateInvite(lifetime, maxUses, target))
            return;
        lastInviteOptions_ = {{"lifetime", lifetime},
                              {"maxUses", maxUses},
                              {"targetChannelId", target},
                              {"greeting", greeting},
                              {"appearanceAccent", appearanceAccent}};
        applyInviteDecorations(lastInviteOptions_, decorations);
        createInvite();
    }
    Q_INVOKABLE void cancelUserInvites() {
        ++cancelUserInvitesCalls_;
        emit callsChanged();
    }
    static QVariantList detailedRows(QVariantList rows) {
        for (auto& value : rows) {
            auto row = value.toMap();
            const QVariantMap defaults{{"creatorName", "Unknown user"},
                                       {"creatorUsername", ""},
                                       {"createdAt", ""},
                                       {"expiresAt", ""},
                                       {"maxUses", ""},
                                       {"usesCount", "0"},
                                       {"status", "active"},
                                       {"targetName", "On server"},
                                       {"usageCountSince", ""},
                                       {"canRevoke", true}};
            for (auto it = defaults.begin(); it != defaults.end(); ++it)
                if (!row.contains(it.key()))
                    row.insert(it.key(), it.value());
            row.insert("id", row.value("code"));
            value = row;
        }
        return rows;
    }
    QVariantList users() const {
        QVariantList found;
        for (const auto& value : invitable_) {
            const auto user = value.toMap();
            if (user_models::matches(userSearch_,
                                     user.value("username").toString(),
                                     user.value("displayName").toString()))
                found.append(value);
        }
        return found;
    }
    void setUsers(const QVariantList& users) {
        invitable_ = users;
        emit usersChanged();
    }
    bool usersSearched() const { return !userSearch_.trimmed().isEmpty(); }

    QVariantList members() const { return members_; }
    QVariant memberModel() const { return QVariant::fromValue<QObject*>(membersModel_); }
    QVariant inviteModel() const { return QVariant::fromValue<QObject*>(invitesModel_); }
    QVariant roleModel() const { return QVariant::fromValue<QObject*>(rolesModel_); }
    int memberCount() const { return membersModel_->count(); }
    int voiceMemberCount() const { return voiceMemberCount_; }
    void setMembers(const QVariantList& members) {
        QVariantList records;
        QHash<QString, int> sectionCounts;
        QString previousSection;
        voiceMemberCount_ = 0;
        for (const auto& value : members) {
            auto record = value.toMap();
            const QString section = record.value("section").toString();
            ++sectionCounts[section];
            record.insert(QStringLiteral("startsSection"), records.isEmpty() || previousSection != section);
            for (const auto& key : {QStringLiteral("avatarFrame"),
                                    QStringLiteral("displayNameStyle"),
                                    QStringLiteral("displayNameFont"),
                                    QStringLiteral("displayNameColor")})
                if (!record.contains(key))
                    record.insert(key, QString{});
            if (!record.contains(QStringLiteral("status")))
                record.insert(QStringLiteral("status"), QStringLiteral("offline"));
            if (!record.contains(QStringLiteral("activity")))
                record.insert(QStringLiteral("activity"), QVariantMap{});
            if (!record.contains(QStringLiteral("roleId")))
                record.insert(QStringLiteral("roleId"), 0);
            if (!record.contains(QStringLiteral("roleLabel")))
                record.insert(QStringLiteral("roleLabel"), QString{});
            if (!record.contains(QStringLiteral("roleColor")))
                record.insert(QStringLiteral("roleColor"), QString{});
            if (record.value(QStringLiteral("inVoice")).toBool())
                ++voiceMemberCount_;
            records.append(record);
            previousSection = section;
        }
        for (auto& value : records) {
            auto record = value.toMap();
            const bool starts = record.value(QStringLiteral("startsSection")).toBool();
            record.insert(QStringLiteral("sectionCount"),
                          starts ? sectionCounts.value(record.value("section").toString()) : 0);
            value = record;
        }
        members_ = records;
        membersModel_->setRecords(records);
        emit membersChanged();
    }

    QVariant servers() const { return QVariant::fromValue<QObject*>(serversModel_); }
    void setServers(const QVariant& value) {
        QVariantList records = value.toList();
        for (auto& record : records) {
            auto server = record.toMap();
            if (!server.contains(QStringLiteral("avatarUrl")))
                server.insert(QStringLiteral("avatarUrl"), QString());
            record = server;
        }
        serversModel_->setRecords(records);
        emit serversChanged();
    }
    QList<VoiceChannels::Channel> voiceChannelList() const {
        QList<VoiceChannels::Channel> channels;
        for (const auto& value : voiceChannels_) {
            const auto channel = value.toMap();
            channels.append({
                .id = channel.value("id").toInt(),
                .name = channel.value("name").toString(),
                .appearanceAccent = channel.value("appearanceAccent").toString(),
            });
        }
        return channels;
    }
    void setVoiceChannels(const QVariantList& channels) {
        voiceChannels_ = channels;
        emit voiceChannelsChanged();
    }

    int selectServerCalls() const { return selectServerCalls_; }
    int createServerCalls() const { return createServerCalls_; }
    int renameServerCalls() const { return renameServerCalls_; }
    int uploadServerAvatarCalls() const { return uploadServerAvatarCalls_; }
    int createChannelCalls() const { return createChannelCalls_; }
    int deleteChannelCalls() const { return deleteChannelCalls_; }
    int lastDeletedChannelId() const { return lastDeletedChannelId_; }
    int acceptInviteCalls() const { return acceptInviteCalls_; }
    int previewInviteCalls() const { return previewInviteCalls_; }
    QVariantMap invitePreview() const { return invitePreview_; }
    QString invitePreviewCode() const { return invitePreviewCode_; }
    bool invitePreviewLoading() const { return invitePreviewLoading_; }
    QString invitePreviewError() const { return invitePreviewError_; }
    int loadInvitesCalls() const { return loadInvitesCalls_; }
    int createInviteCalls() const { return createInviteCalls_; }
    int deleteInviteCalls() const { return deleteInviteCalls_; }
    QString lastDeletedInviteCode() const { return lastDeletedInviteCode_; }
    QString copiedInviteText() const { return copiedInviteText_; }
    QString lastName() const { return lastName_; }
    QString lastDescription() const { return lastDescription_; }
    QString lastKind() const { return lastKind_; }
    QString lastInviteCode() const { return lastInviteCode_; }
    int lastInvitedUserId() const { return lastInvitedUserId_; }
    int lastRenamedChannelId() const { return lastRenamedChannelId_; }
    int lastMediaChannelId() const { return lastMediaChannelId_; }
    QVariantMap lastChannelMedia() const { return lastChannelMedia_; }
    QString lastChannelVoiceRegion() const { return lastChannelVoiceRegion_; }
    int channelSettingsWriteCount() const { return channelSettingsWriteCount_; }
    int loadVoiceRegionsCalls() const { return loadVoiceRegionsCalls_; }

    static int serverTagMaxLength() { return static_cast<int>(handlers::limits::kServerTagText.max_length); }
    static int nameMaxLength() { return static_cast<int>(driscord::api::kNameMaxLength); }
    static int descriptionMaxLength() { return static_cast<int>(driscord::api::kDescriptionMaxLength); }
    Q_INVOKABLE bool
    canCreateServer(const QString& name, const QString& description, const QString& username = {}) const {
        return driscord::directory::Directory::can_create_server(name.toStdString(),
                                                                 description.toStdString(),
                                                                 username.toStdString());
    }
    Q_INVOKABLE bool canRenameServer(const QString& name) const {
        return canEditSelectedServer_ && form_rules::validName(name) &&
               form_rules::trimmed(name) != selectedServerName_;
    }
    Q_INVOKABLE void renameServer(const QString& name) {
        if (!canRenameServer(name))
            return;
        ++renameServerCalls_;
        lastName_ = name;
        emit callsChanged();
    }
    Q_INVOKABLE bool canDescribeServer(const QString& description) const {
        return canEditSelectedServer_ && driscord::api::valid_description(description.toStdString()) &&
               form_rules::trimmed(description) != selectedServerDescription_;
    }
    Q_INVOKABLE bool canSetServerUsername(const QString& username) const {
        return canEditSelectedServer_ &&
               driscord::directory::Directory::valid_server_username(username.toStdString()) &&
               driscord::directory::Directory::server_username(username.toStdString()) !=
                   selectedServerUsername_.toStdString();
    }
    Q_INVOKABLE void setServerUsername(const QString& username) {
        recordServerCall({{"action", "username"}, {"username", username}});
    }
    Q_INVOKABLE void setServerAppearanceAccent(const QString& accent) {
        if (canEditSelectedServer_)
            recordServerCall({{"action", "appearanceAccent"}, {"accent", accent.toUpper()}});
    }
    Q_INVOKABLE void searchServers(const QString& query) { recordServerCall({{"action", "search"}, {"query", query}}); }
    Q_INVOKABLE void joinServer(int serverId) { recordServerCall({{"action", "join"}, {"serverId", serverId}}); }
    Q_INVOKABLE void describeServer(const QString& description) {
        recordServerCall({{"action", "describe"}, {"description", description}});
    }
    Q_INVOKABLE void setSystemChannel(int channelId) {
        recordServerCall({{"action", "systemChannel"}, {"channelId", channelId}});
    }
    Q_INVOKABLE void setServerAfkTimeoutMinutes(int minutes) {
        recordServerCall({{"action", "afkTimeout"}, {"minutes", minutes}});
    }
    Q_INVOKABLE void leaveServer(int serverId) { recordServerCall({{"action", "leave"}, {"serverId", serverId}}); }
    Q_INVOKABLE void deleteServer(int serverId) { recordServerCall({{"action", "delete"}, {"serverId", serverId}}); }
    QVariantMap lastServerCall() const { return lastServerCall_; }
    Q_INVOKABLE void uploadServerAvatarCropped(const QUrl&, qreal, qreal, qreal) {
        ++uploadServerAvatarCalls_;
        emit callsChanged();
    }
    Q_INVOKABLE void uploadInviteCover(const QString&, const QUrl&) {}
    Q_INVOKABLE void removeInviteCover(const QString&) {}
    Q_INVOKABLE void updateInviteAppearance(const QString& code,
                                            const QString& greeting,
                                            const QString& accent,
                                            const QVariantMap& decorations = {}) {
        if (!canManageSelectedInvites_ || inviteBusy_)
            return;
        const auto update = [&](QVariantList& rows) {
            for (auto& value : rows) {
                auto row = value.toMap();
                if (row.value(QStringLiteral("code")).toString() != code)
                    continue;
                row.insert(QStringLiteral("greeting"), greeting);
                row.insert(QStringLiteral("appearanceAccent"), accent);
                applyInviteDecorations(row, decorations);
                value = std::move(row);
                break;
            }
        };
        update(invites_);
        auto ownRows = ownInvites_.value(QStringLiteral("items")).toList();
        update(ownRows);
        ownInvites_.insert(QStringLiteral("items"), std::move(ownRows));
        emit invitesChanged();
    }
    Q_INVOKABLE void loadInviteTemplate() {}
    Q_INVOKABLE void
    updateInviteTemplate(const QString& greeting, const QString& accent, const QVariantMap& decorations = {}) {
        if (!canManageSelectedInvites_ || inviteTemplateLoading_)
            return;
        inviteTemplate_.insert(QStringLiteral("greeting"), greeting);
        inviteTemplate_.insert(QStringLiteral("appearanceAccent"), accent);
        applyInviteDecorations(inviteTemplate_, decorations);
        emit inviteTemplateChanged();
    }
    Q_INVOKABLE void uploadInviteTemplateCover(const QUrl& image) {
        if (!canManageSelectedInvites_ || inviteTemplateLoading_)
            return;
        inviteTemplate_.insert(QStringLiteral("coverUrl"), image.toString());
        inviteTemplate_.insert(QStringLiteral("hasCover"), true);
        emit inviteTemplateChanged();
    }
    Q_INVOKABLE void removeInviteTemplateCover() {
        if (!canManageSelectedInvites_ || inviteTemplateLoading_)
            return;
        inviteTemplate_.remove(QStringLiteral("coverUrl"));
        inviteTemplate_.insert(QStringLiteral("hasCover"), false);
        emit inviteTemplateChanged();
    }
    static void applyInviteDecorations(QVariantMap& record, const QVariantMap& decorations) {
        for (const auto& key :
             {QStringLiteral("appearanceEffect"), QStringLiteral("appearanceFrame"), QStringLiteral("appearanceFont")})
            if (const auto value = decorations.constFind(key); value != decorations.cend())
                record.insert(key, *value);
    }
    Q_INVOKABLE bool canCreateChannel(const QString& name) const { return form_rules::validName(name); }
    Q_INVOKABLE bool canRenameChannel(int channelId, const QString& name) const {
        QString current;
        for (const auto& channel : voiceChannelList()) {
            if (channel.id == channelId)
                current = channel.name;
        }
        return canManageChannel(channelId) && form_rules::validName(name) && form_rules::trimmed(name) != current;
    }
    Q_INVOKABLE bool canManageChannel(int) const { return canManageSelectedServer_; }
    Q_INVOKABLE bool canDeleteChannel(int channelId) const { return canManageChannel(channelId); }
    Q_INVOKABLE bool canConnectChannel(int) const { return canConnectChannels_; }
    Q_INVOKABLE bool canEditChannelOverwrites(int) const { return canEditSelectedChannelOverwrites_; }
    Q_INVOKABLE bool canAcceptInvite(const QString& code) const {
        return driscord::directory::Directory::can_accept_invite(code.toStdString(), "https://api.driscord.test");
    }

    Q_INVOKABLE void selectServer(int serverId) {
        ++selectServerCalls_;
        emit callsChanged();
        if (serverId == selectedServerId_)
            return;
        selectedServerId_ = serverId;
        selectedChannelId_ = -1;
        emit selectionChanged();
    }
    Q_INVOKABLE void selectAdjacentServer(int step) {
        const int count = serversModel_->count();
        if (count == 0)
            return;
        const int at = serversModel_->indexOfId(selectedServerId_);
        const int next = at < 0 ? (step > 0 ? 0 : count - 1) : ((at + step) % count + count) % count;
        selectServer(serversModel_->get(next).value(QStringLiteral("id")).toInt());
    }
    Q_INVOKABLE void selectChannel(int channelId) { setSelectedChannelId(channelId); }

    int previewServerId() const { return previewServerId_; }
    QVariantList previewVoiceChannels() const {
        if (previewServerId_ < 0)
            return {};
        return serverVoiceChannels_.value(QString::number(previewServerId_)).toList();
    }
    Q_INVOKABLE void previewServer(int serverId) {
        if (serverId == previewServerId_)
            return;
        previewServerId_ = serverId;
        emit previewChanged();
    }

    Q_INVOKABLE void createServer(const QString& name, const QString& description, const QString& username = {}) {
        if (!canCreateServer(name, description, username))
            return;
        recordServerCall({{"action", "create"}, {"username", username}});
        ++createServerCalls_;
        lastName_ = name;
        lastDescription_ = description;
        emit callsChanged();
    }
    Q_INVOKABLE void createChannel(const QString& name, const QString& kind) {
        if (!canCreateChannel(name))
            return;
        ++createChannelCalls_;
        lastName_ = name;
        lastKind_ = kind;
        emit callsChanged();
    }
    Q_INVOKABLE void renameChannel(int channelId, const QString& name) {
        if (!canRenameChannel(channelId, name))
            return;
        lastRenamedChannelId_ = channelId;
        lastName_ = name;
        emit callsChanged();
    }
    Q_INVOKABLE QVariantMap channelMedia(int channelId) const {
        for (const auto& value : voiceChannels_) {
            const auto channel = value.toMap();
            if (channel.value("id").toInt() != channelId)
                continue;
            QVariantMap media{{"voiceBitrate", 64},
                              {"streamAudioBitrate", 128},
                              {"streamMaxBitrate", 0},
                              {"streamMaxHeight", 0},
                              {"streamMaxFps", 0}};
            media.insert(channel.value("media").toMap());
            return media;
        }
        return {};
    }
    Q_INVOKABLE QString channelVoiceRegion(int channelId) const {
        const auto key = QString::number(channelId);
        if (channelVoiceRegions_.contains(key))
            return channelVoiceRegions_.value(key).toString();
        for (const auto& value : voiceChannels_) {
            const auto channel = value.toMap();
            if (channel.value("id").toInt() == channelId)
                return channel.value("voiceRegion").toString();
        }
        return {};
    }
    Q_INVOKABLE bool isOrdinaryVoiceChannel(int channelId) const {
        for (const auto& value : voiceChannels_)
            if (value.toMap().value("id").toInt() == channelId)
                return true;
        return false;
    }
    Q_INVOKABLE void loadVoiceRegions() {
        ++loadVoiceRegionsCalls_;
        emit callsChanged();
    }
    Q_INVOKABLE void
    setChannelMediaAndVoiceRegion(int channelId, const QVariantMap& media, const QString& voiceRegion) {
        if (!canManageChannel(channelId) || !isOrdinaryVoiceChannel(channelId))
            return;
        lastMediaChannelId_ = channelId;
        lastChannelMedia_ = media;
        lastChannelVoiceRegion_ = voiceRegion;
        ++channelSettingsWriteCount_;
        channelVoiceRegions_.insert(QString::number(channelId), voiceRegion);
        emit voiceChannelsChanged();
        emit callsChanged();
    }
    Q_INVOKABLE void setChannelMedia(int channelId, const QVariantMap& media) {
        if (!canManageChannel(channelId))
            return;
        lastMediaChannelId_ = channelId;
        lastChannelMedia_ = media;
        emit callsChanged();
    }
    Q_INVOKABLE void setServerMediaTemplate(const QVariantMap& media, bool applyToExisting) {
        if (!canEditSelectedServerMediaTemplate_ || serverMediaTemplateSaving_ ||
            (applyToExisting && !canApplyServerMediaTemplate_))
            return;
        lastServerMediaTemplate_ = media;
        lastServerMediaTemplateApplyToExisting_ = applyToExisting;
        ++serverMediaTemplateCalls_;
        setServerMediaTemplateSaving(true);
        emit callsChanged();
    }
    Q_INVOKABLE void finishServerMediaTemplateSave() {
        if (!serverMediaTemplateSaving_)
            return;
        setSelectedServerMediaTemplate(lastServerMediaTemplate_);
        setServerMediaTemplateSaving(false);
        emit serverMediaTemplateSaved();
    }
    Q_INVOKABLE QString channelAppearanceAccent(int channelId) const {
        for (const auto& channel : voiceChannelList())
            if (channel.id == channelId)
                return channel.appearanceAccent;
        return {};
    }
    Q_INVOKABLE void setChannelAppearanceAccent(int channelId, const QString& accent) {
        if (canManageChannel(channelId))
            recordServerCall({
                {"action", "channelAppearanceAccent"},
                {"channelId", channelId},
                {"accent", accent.toUpper()},
            });
    }
    Q_INVOKABLE void deleteChannel(int channelId) {
        if (channelDeleting_ || !canDeleteChannel(channelId))
            return;
        ++deleteChannelCalls_;
        lastDeletedChannelId_ = channelId;
        channelDeleting_ = true;
        channelDeleteError_.clear();
        emit callsChanged();
        emit channelDeleteChanged();
    }
    Q_INVOKABLE void finishChannelDeletion(const QString& error = {}) {
        if (!channelDeleting_)
            return;
        channelDeleting_ = false;
        channelDeleteError_ = error;
        emit channelDeleteChanged();
        if (error.isEmpty())
            emit channelDeleted(lastDeletedChannelId_);
    }
    Q_INVOKABLE void acceptInvite(const QString& code) {
        if (!canAcceptInvite(code))
            return;
        ++acceptInviteCalls_;
        lastInviteCode_ = QString::fromStdString(
            std::string(*driscord::directory::Directory::invite_code(code.toStdString(), "https://api.driscord.test")));
        emit callsChanged();
    }
    Q_INVOKABLE void previewInvite(const QString& input) {
        const auto value = input.toStdString();
        const auto parsed = driscord::directory::Directory::invite_code(value, "https://api.driscord.test");
        const auto code = parsed ? QString::fromStdString(std::string(*parsed)) : QString{};
        if (!code.isEmpty() && code == invitePreviewCode_ && (invitePreviewLoading_ || !invitePreview_.isEmpty()))
            return;
        invitePreview_.clear();
        invitePreviewError_.clear();
        invitePreviewCode_ = code;
        invitePreviewLoading_ = !code.isEmpty();
        if (invitePreviewLoading_)
            ++previewInviteCalls_;
        else if (!input.trimmed().isEmpty())
            invitePreviewError_ = QStringLiteral("This invite is invalid or has expired.");
        emit invitePreviewChanged();
        emit callsChanged();
    }
    Q_INVOKABLE void finishInvitePreview(const QVariantMap& preview, const QString& error = {}) {
        if (!invitePreviewLoading_)
            return;
        invitePreviewLoading_ = false;
        invitePreview_ = preview;
        invitePreviewError_ = error;
        emit invitePreviewChanged();
    }
    Q_INVOKABLE QString inviteLink(const QString& code) const {
        if (!driscord::api::valid_invite_code(code.toStdString()))
            return {};
        return QStringLiteral("https://api.driscord.test/invites/") + code.trimmed();
    }
    Q_INVOKABLE void copyInviteCode(const QString& code) {
        if (!driscord::api::valid_invite_code(code.toStdString()))
            return;
        copiedInviteText_ = code.trimmed();
        emit callsChanged();
    }
    Q_INVOKABLE void copyInviteLink(const QString& code) {
        copiedInviteText_ = inviteLink(code);
        emit callsChanged();
    }
    Q_INVOKABLE void loadInvites() {
        if (!canManageSelectedInvites_ || inviteBusy_)
            return;
        ++loadInvitesCalls_;
        inviteError_ = nextInviteError_;
        nextInviteError_.clear();
        emit invitesChanged();
        emit callsChanged();
    }
    int loadOwnInviteCalls() const { return loadOwnInviteCalls_; }
    Q_INVOKABLE void loadOwnInvite() {
        if (!canViewSelectedInvites_ || ownInviteLoading_)
            return;
        ++loadOwnInviteCalls_;
        ownInviteLoading_ = true;
        ownInviteKnown_ = false;
        ownInviteError_.clear();
        emit invitesChanged();
        emit callsChanged();
        if (autoOwnInviteReply_)
            finishOwnInvite(serverOwnInvites_.value(QString::number(selectedServerId_)).toString(), {});
    }
    Q_INVOKABLE void finishOwnInvite(const QString& code, const QString& error) {
        ownInviteLoading_ = false;
        ownInviteKnown_ = error.isEmpty();
        ownInviteError_ = error;
        if (error.isEmpty()) {
            ownInviteCode_ = code;
            serverOwnInvites_.insert(QString::number(selectedServerId_), code);
        }
        emit invitesChanged();
    }
    Q_INVOKABLE void createInvite() {
        if (!canCreateSelectedInvite_ || inviteBusy_ || ownInviteLoading_)
            return;
        ++createInviteCalls_;
        if (!nextInviteError_.isEmpty()) {
            inviteError_ = nextInviteError_;
            nextInviteError_.clear();
            emit invitesChanged();
            emit callsChanged();
            return;
        }
        createdInviteCode_ = QStringLiteral("Fresh123");
        ownInviteCode_ = createdInviteCode_;
        ownInviteKnown_ = true;
        serverOwnInvites_.insert(QString::number(selectedServerId_), ownInviteCode_);
        inviteError_.clear();
        QVariantMap invite{{"code", createdInviteCode_},
                           {"creatorId", 1},
                           {"createdAt", QStringLiteral("2026-10-12T12:00:00Z")},
                           {"link", inviteLink(createdInviteCode_)}};
        invites_.prepend(invite);
        auto own = ownInvites_.value("items").toList();
        own.prepend(invite);
        ownInvites_.insert("items", own);
        emit invitesChanged();
        emit callsChanged();
    }
    Q_INVOKABLE void deleteInvite(const QString& code) {
        if (!canViewSelectedInvites_ || inviteBusy_)
            return;
        ++deleteInviteCalls_;
        lastDeletedInviteCode_ = code;
        auto own = ownInvites_.value("items").toList();
        own.removeIf([&code](const auto& value) { return value.toMap().value("code").toString() == code; });
        ownInvites_.insert("items", own);
        for (qsizetype index = invites_.size(); index > 0; --index) {
            if (invites_[index - 1].toMap().value("code").toString() == code)
                invites_.removeAt(index - 1);
        }
        if (createdInviteCode_ == code)
            createdInviteCode_.clear();
        if (ownInviteCode_ == code) {
            ownInviteCode_.clear();
            ownInviteKnown_ = true;
            serverOwnInvites_.remove(QString::number(selectedServerId_));
        }
        inviteError_.clear();
        emit invitesChanged();
        emit callsChanged();
    }
    Q_INVOKABLE void loadUsers() {}
    Q_INVOKABLE void inviteUser(int userId) {
        if (!canInviteSelectedUsers_)
            return;
        lastInvitedUserId_ = userId;
        emit callsChanged();
    }

    int roleCallCount() const { return roleCallCount_; }
    QVariantMap lastRoleCall() const { return lastRoleCall_; }
    Q_INVOKABLE void
    createRole(const QString& name, const QString& color, bool hoist, const QVariantList& permissions) {
        recordRoleCall(
            {{"action", "create"}, {"name", name}, {"color", color}, {"hoist", hoist}, {"permissions", permissions}});
    }
    Q_INVOKABLE void
    updateRole(int roleId, const QString& name, const QString& color, bool hoist, const QVariantList& permissions) {
        recordRoleCall({{"action", "update"},
                        {"roleId", roleId},
                        {"name", name},
                        {"color", color},
                        {"hoist", hoist},
                        {"permissions", permissions}});
    }
    Q_INVOKABLE void deleteRole(int roleId) { recordRoleCall({{"action", "delete"}, {"roleId", roleId}}); }
    Q_INVOKABLE void moveRole(int roleId, int direction) {
        recordRoleCall({{"action", "move"}, {"roleId", roleId}, {"direction", direction}});
    }
    Q_INVOKABLE bool canMoveRoleTo(int roleId, int targetRoleId, bool before) const {
        if (!canManageSelectedRoles_ || roleSaving_ || roleId == targetRoleId)
            return false;
        int from = -1;
        int target = -1;
        for (int at = 0; at < roles_.size(); ++at) {
            const auto row = roles_[at].toMap();
            if (row.value("id").toInt() == roleId)
                from = at;
            if (row.value("id").toInt() == targetRoleId)
                target = at;
        }
        if (from < 0 || target < 0 || roles_[from].toMap().value("isEveryone").toBool())
            return false;
        int to = target + (before ? 0 : 1);
        if (from < to)
            --to;
        if (from == to || to < 0 || to >= roles_.size() - 1)
            return false;
        for (int at = qMin(from, to); at <= qMax(from, to); ++at)
            if (!roles_[at].toMap().value("canEdit").toBool())
                return false;
        return true;
    }
    Q_INVOKABLE void moveRoleTo(int roleId, int targetRoleId, bool before) {
        if (canMoveRoleTo(roleId, targetRoleId, before))
            recordRoleCall(
                {{"action", "moveTo"}, {"roleId", roleId}, {"targetRoleId", targetRoleId}, {"before", before}});
    }
    Q_INVOKABLE QVariantMap channelCard(int serverId, int channelId) const {
        const auto card =
            channelCards_.value(QString::number(serverId) + QLatin1Char(':') + QString::number(channelId));
        if (card.isValid())
            return card.toMap();
        return {{"member", false},
                {"serverName", QString()},
                {"serverAvatarUrl", QString()},
                {"channelName", QString()},
                {"channelKind", QString()},
                {"members", QVariantList()}};
    }
    Q_INVOKABLE QVariantMap inviteCard(const QString& code) const {
        const auto card = inviteCards_.value(code);
        if (card.isValid())
            return card.toMap();
        return {{"state", "loading"},
                {"serverName", QString()},
                {"serverDescription", QString()},
                {"avatarUrl", QString()},
                {"memberCount", 0},
                {"onlineCount", 0}};
    }
    Q_INVOKABLE void loadInviteCard(const QString& code) {
        loadedInviteCards_.append(code);
        emit callsChanged();
    }
    Q_INVOKABLE void loadChannelCard(int serverId) {
        loadedChannelCards_.append(serverId);
        emit callsChanged();
    }
    Q_INVOKABLE QVariantMap memberProfile(int userId) const {
        return memberProfiles_.value(QString::number(userId)).toMap();
    }
    Q_INVOKABLE void kickMember(int userId) {
        if (!memberKicking_ && memberProfile(userId).value("canKick").toBool())
            recordRoleCall({{"action", "kick"}, {"userId", userId}});
    }
    Q_INVOKABLE void setMemberRole(int userId, int roleId, bool assigned) {
        recordRoleCall({{"action", "assign"}, {"userId", userId}, {"roleId", roleId}, {"assigned", assigned}});
    }
    Q_INVOKABLE QVariantList overwriteTargets(int) const { return overwriteTargetRows_; }
    Q_INVOKABLE void loadChannelOverwrites(int channelId) {
        recordRoleCall({{"action", "loadOverwrites"}, {"channelId", channelId}});
    }
    Q_INVOKABLE uint setChannelOverwrite(int channelId,
                                         const QString& targetType,
                                         int targetId,
                                         const QVariantList& allow,
                                         const QVariantList& deny) {
        if (!canWriteChannelOverwrite(channelId, targetType, targetId))
            return 0;
        recordRoleCall({{"action", "overwrite"},
                        {"channelId", channelId},
                        {"targetType", targetType},
                        {"targetId", targetId},
                        {"allow", allow},
                        {"deny", deny}});
        setRoleSaving(true);
        return ++overwriteRequest_;
    }
    Q_INVOKABLE uint deleteChannelOverwrite(int channelId, const QString& targetType, int targetId) {
        if (!canWriteChannelOverwrite(channelId, targetType, targetId))
            return 0;
        recordRoleCall({{"action", "deleteOverwrite"},
                        {"channelId", channelId},
                        {"targetType", targetType},
                        {"targetId", targetId}});
        setRoleSaving(true);
        return ++overwriteRequest_;
    }
    Q_INVOKABLE void finishChannelOverwrite(bool applied) {
        setRoleSaving(false);
        emit channelOverwriteFinished(overwriteRequest_, applied);
    }
    Q_INVOKABLE void previewRoleActivation() { recordRoleCall({{"action", "previewActivation"}}); }
    Q_INVOKABLE void activateRoles() { recordRoleCall({{"action", "activate"}}); }
    Q_INVOKABLE void transferOwnership(int userId) { recordRoleCall({{"action", "transfer"}, {"userId", userId}}); }

    Q_INVOKABLE bool canSetServerTag(const QString& text, const QString& icon, const QString& color) const {
        return canEditSelectedServer_ &&
               driscord::directory::Directory::valid_server_tag(text.toStdString(),
                                                                icon.toStdString(),
                                                                color.toStdString()) &&
               (text != selectedServerTag_ || icon != selectedServerTagIcon_ ||
                color.toUpper() != selectedServerTagColor_);
    }
    Q_INVOKABLE void setServerTag(const QString& text, const QString& icon, const QString& color) {
        if (!canSetServerTag(text, icon, color))
            return;
        recordServerCall({{"action", "tag"}, {"text", text}, {"icon", icon}, {"color", color.toUpper()}});
    }
    Q_INVOKABLE void clearServerTag() {
        if (canEditSelectedServer_ && !selectedServerTag_.isEmpty())
            recordServerCall({{"action", "clearTag"}});
    }

    void reset() {
        setSelectedServerUsername({});
        selectedServerTag_.clear();
        selectedServerTagIcon_.clear();
        selectedServerTagColor_.clear();
        selectedServerAppearanceAccent_.clear();
        selectedServerMediaTemplate_.clear();
        serverMediaTemplateSaving_ = false;
        canEditSelectedServerMediaTemplate_ = false;
        canApplyServerMediaTemplate_ = false;
        serverMediaTemplateCalls_ = 0;
        lastServerMediaTemplate_.clear();
        lastServerMediaTemplateApplyToExisting_ = false;
        setPublicServers({});
        setDiscoveryBusy(false);
        setDiscoveryError({});
        serversModel_->setRecords({});
        voiceChannels_.clear();
        spacesEnabled_ = true;
        normalServerActivity_.clear();
        spaceChannels_.clear();
        canEditSelectedSpace_ = false;
        invitable_.clear();
        membersModel_->setRecords({});
        members_.clear();
        voiceMemberCount_ = 0;
        membersLoading_ = false;
        userSearch_.clear();
        selectedServerName_.clear();
        selectedServerAvatarUrl_.clear();
        canEditSelectedServer_ = false;
        selectedServerDescription_.clear();
        systemChannelId_ = -1;
        systemChannelOptions_.clear();
        lastServerCall_.clear();
        renameServerCalls_ = 0;
        uploadServerAvatarCalls_ = 0;
        canManageSelectedServer_ = false;
        canCreateSelectedChannel_ = false;
        canInviteSelectedUsers_ = true;
        canCreateSelectedInvite_ = true;
        canManageSelectedInvites_ = true;
        canViewSelectedInvites_ = true;
        ownInvites_.clear();
        inviteTargetOptions_ = {QVariantMap{{"id", 0}, {"label", "On server"}}};
        lastInviteOptions_.clear();
        cancelUserInvitesCalls_ = 0;
        invites_.clear();
        inviteBusy_ = false;
        inviteError_.clear();
        createdInviteCode_.clear();
        ownInviteCode_.clear();
        ownInviteLoading_ = false;
        ownInviteKnown_ = true;
        ownInviteError_.clear();
        autoOwnInviteReply_ = true;
        serverOwnInvites_.clear();
        nextInviteError_.clear();
        canConnectChannels_ = true;
        serverMembers_.clear();
        selectedServerId_ = -1;
        selectedChannelId_ = -1;
        previewServerId_ = -1;
        previewLoading_ = false;
        serverVoiceChannels_.clear();
        selectServerCalls_ = 0;
        createServerCalls_ = 0;
        createChannelCalls_ = 0;
        deleteChannelCalls_ = 0;
        lastDeletedChannelId_ = -1;
        channelDeleting_ = false;
        channelDeleteError_.clear();
        acceptInviteCalls_ = 0;
        previewInviteCalls_ = 0;
        invitePreview_.clear();
        invitePreviewCode_.clear();
        invitePreviewLoading_ = false;
        invitePreviewError_.clear();
        loadInvitesCalls_ = 0;
        loadOwnInviteCalls_ = 0;
        createInviteCalls_ = 0;
        deleteInviteCalls_ = 0;
        lastDeletedInviteCode_.clear();
        copiedInviteText_.clear();
        lastName_.clear();
        lastDescription_.clear();
        lastKind_.clear();
        lastInviteCode_.clear();
        lastInvitedUserId_ = -1;
        lastRenamedChannelId_ = -1;
        lastMediaChannelId_ = -1;
        lastChannelMedia_.clear();
        lastChannelVoiceRegion_.clear();
        channelSettingsWriteCount_ = 0;
        loadVoiceRegionsCalls_ = 0;
        voiceRegionOptions_.clear();
        voiceRegionsLoading_ = false;
        voiceRegionsAvailable_ = false;
        channelVoiceRegions_.clear();
        roles_.clear();
        permissionOptions_.clear();
        selectedServerRolesEnabled_ = false;
        selectedServerOwnerId_ = 0;
        isSelectedServerOwner_ = false;
        canManageSelectedRoles_ = false;
        canEditSelectedChannelOverwrites_ = false;
        roleSaving_ = false;
        roleReordering_ = false;
        roleError_.clear();
        memberKicking_ = false;
        kickError_.clear();
        channelOverwrites_.clear();
        channelOverwritesChannelId_ = -1;
        overwriteRequest_ = 0;
        activationPreview_.clear();
        memberProfiles_.clear();
        channelCards_.clear();
        loadedChannelCards_.clear();
        inviteCards_.clear();
        inviteTemplate_.clear();
        inviteTemplateLoading_ = false;
        inviteTemplateError_.clear();
        loadedInviteCards_.clear();
        overwriteTargetRows_.clear();
        lastRoleCall_.clear();
        roleCallCount_ = 0;
        emit serversChanged();
        emit voiceChannelsChanged();
        emit usersChanged();
        emit membersChanged();
        emit selectedServerChanged();
        emit selectionChanged();
        emit previewChanged();
        emit cardsChanged();
        emit callsChanged();
        emit rolesChanged();
        emit canEditSelectedSpaceChanged();
        emit canEditSelectedChannelOverwritesChanged();
        emit invitesChanged();
        emit invitePreviewChanged();
        emit inviteTemplateChanged();
        emit channelDeleteChanged();
        emit serverMediaTemplateChanged();
    }

signals:
    void inviteTargetOptionsChanged();
    void discoveryChanged();
    void publicServerJoined();
    void serversChanged();
    void spaceChannelsChanged();
    void canEditSelectedSpaceChanged();
    void canEditSelectedChannelOverwritesChanged();
    void voiceChannelsChanged();
    void voiceRegionsChanged();
    void usersChanged();
    void membersChanged();
    void selectedServerChanged();
    void serverMediaTemplateChanged();
    void serverMediaTemplateSaved();
    void selectionChanged();
    void previewChanged();
    void callsChanged();
    void rolesChanged();
    void channelOverwriteFinished(uint request, bool applied);
    void invitesChanged();
    void invitePreviewChanged();
    void inviteTemplateChanged();
    void serverMembersChanged();
    void channelDeleteChanged();
    void channelDeleted(int channelId);
    void cardsChanged();

private:
    bool canManageSelectedServer_ = false;
    uint overwriteRequest_ = 0;
    bool canWriteChannelOverwrite(int channelId, const QString& targetType, int targetId) const {
        if (!canEditSelectedChannelOverwrites_ || roleSaving_)
            return false;
        return std::ranges::any_of(overwriteTargetRows_,
                                   [&](const auto& value) {
                                       const auto target = value.toMap();
                                       return target.value("targetType").toString() == targetType &&
                                              target.value("targetId").toInt() == targetId &&
                                              target.value("canEdit").toBool();
                                   }) &&
               channelId >= 0;
    }
    void recordRoleCall(const QVariantMap& call) {
        ++roleCallCount_;
        lastRoleCall_ = call;
        emit callsChanged();
    }
    void recordServerCall(const QVariantMap& call) {
        lastServerCall_ = call;
        emit callsChanged();
    }
    QVariantMap lastServerCall_;
    int serverMediaTemplateCalls_ = 0;
    QVariantMap lastServerMediaTemplate_;
    bool lastServerMediaTemplateApplyToExisting_ = false;
    QVariantMap lastRoleCall_;
    int roleCallCount_ = 0;
    RecordModel* serversModel_;
    RecordModel* membersModel_;
    RecordModel* invitesModel_;
    RecordModel* ownInvitesModel_;
    QVariantMap lastInviteOptions_;
    int cancelUserInvitesCalls_ = 0;
    RecordModel* rolesModel_;
    QVariantList members_;
    int voiceMemberCount_ = 0;
    bool spacesEnabled_ = true;
    QVariantMap normalServerActivity_;
    QVariantList spaceChannels_;
    bool canEditSelectedSpace_ = false;
    QVariantList voiceChannels_;
    QVariantMap serverVoiceChannels_;
    QVariantMap channelCards_;
    QVariantList loadedChannelCards_;
    QVariantMap inviteCards_;
    QVariantMap inviteTemplate_;
    bool inviteTemplateLoading_ = false;
    QString inviteTemplateError_;
    QVariantList loadedInviteCards_;
    int previewServerId_ = -1;
    QVariantList invitable_;
    QString userSearch_;
    int selectServerCalls_ = 0;
    int createServerCalls_ = 0;
    int renameServerCalls_ = 0;
    int uploadServerAvatarCalls_ = 0;
    int createChannelCalls_ = 0;
    int deleteChannelCalls_ = 0;
    int lastDeletedChannelId_ = -1;
    int acceptInviteCalls_ = 0;
    int previewInviteCalls_ = 0;
    QVariantMap invitePreview_;
    QString invitePreviewCode_;
    bool invitePreviewLoading_ = false;
    QString invitePreviewError_;
    int loadInvitesCalls_ = 0;
    int loadOwnInviteCalls_ = 0;
    int createInviteCalls_ = 0;
    int deleteInviteCalls_ = 0;
    QString lastDeletedInviteCode_;
    QString copiedInviteText_;
    QString lastName_;
    QString lastDescription_;
    QString lastKind_;
    QString lastInviteCode_;
    int lastInvitedUserId_ = -1;
    int lastRenamedChannelId_ = -1;
    int lastMediaChannelId_ = -1;
    QVariantMap lastChannelMedia_;
    QVariantList voiceRegionOptions_;
    bool voiceRegionsLoading_ = false;
    bool voiceRegionsAvailable_ = false;
    QVariantMap channelVoiceRegions_;
    QString lastChannelVoiceRegion_;
    int channelSettingsWriteCount_ = 0;
    int loadVoiceRegionsCalls_ = 0;
};
