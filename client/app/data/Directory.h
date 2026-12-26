#pragma once
#include "api/directory/directory.hpp"
#include "api/presence/rooms.hpp"
#include "data/DirectoryInvites.h"
#include "data/DirectoryMembers.h"
#include "data/RecordModel.h"
#include "data/TextChannel.h"
#include "data/VoiceChannels.h"
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

class ApiClient;
class Notices;
class QTimer;
class UserDirectory;

class Directory : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("A directory belongs to a session")
    Q_PROPERTY(RecordModel* servers READ servers CONSTANT)
    Q_PROPERTY(QVariantList serverTagOptions READ serverTagOptions NOTIFY serversChanged)
    Q_PROPERTY(bool spacesEnabled READ spacesEnabled CONSTANT)
    Q_PROPERTY(QVariantMap normalServerActivity READ normalServerActivity NOTIFY serverActivityChanged)
    Q_PROPERTY(QVariantList spaceChannels READ spaceChannels NOTIFY spaceChannelsChanged)
    Q_PROPERTY(bool canEditSelectedSpace READ canEditSelectedSpace NOTIFY canEditSelectedSpaceChanged)
    Q_PROPERTY(QVariantList users READ users NOTIFY usersChanged)
    Q_PROPERTY(QVariantList members READ members NOTIFY membersChanged)
    Q_PROPERTY(QVariantList serverMembers READ serverMembers NOTIFY serverMembersChanged)
    Q_PROPERTY(RecordModel* memberModel READ memberModel CONSTANT)
    Q_PROPERTY(int memberCount READ memberCount NOTIFY membersChanged)
    Q_PROPERTY(int voiceMemberCount READ voiceMemberCount NOTIFY membersChanged)
    Q_PROPERTY(bool membersLoading READ membersLoading NOTIFY membersChanged)
    Q_PROPERTY(QString userSearch READ userSearch WRITE setUserSearch NOTIFY usersChanged)
    Q_PROPERTY(bool usersSearched READ usersSearched NOTIFY usersChanged)
    Q_PROPERTY(QString selectedServerName READ selectedServerName NOTIFY selectedServerChanged)
    Q_PROPERTY(QString selectedServerUsername READ selectedServerUsername NOTIFY selectedServerChanged)
    Q_PROPERTY(QString selectedServerTag READ selectedServerTag NOTIFY selectedServerChanged)
    Q_PROPERTY(QString selectedServerTagIcon READ selectedServerTagIcon NOTIFY selectedServerChanged)
    Q_PROPERTY(QString selectedServerTagColor READ selectedServerTagColor NOTIFY selectedServerChanged)
    Q_PROPERTY(QString selectedServerAppearanceAccent READ selectedServerAppearanceAccent NOTIFY selectedServerChanged)
    Q_PROPERTY(
        QVariantMap selectedServerMediaTemplate READ selectedServerMediaTemplate NOTIFY serverMediaTemplateChanged)
    Q_PROPERTY(bool serverMediaTemplateSaving READ serverMediaTemplateSaving NOTIFY serverMediaTemplateChanged)
    Q_PROPERTY(bool canEditSelectedServerMediaTemplate READ canEditSelectedServerMediaTemplate NOTIFY rolesChanged)
    Q_PROPERTY(bool canApplyServerMediaTemplate READ canApplyServerMediaTemplate NOTIFY rolesChanged)
    Q_PROPERTY(QVariantList publicServers READ publicServers NOTIFY discoveryChanged)
    Q_PROPERTY(bool discoveryBusy READ discoveryBusy NOTIFY discoveryChanged)
    Q_PROPERTY(QString discoveryError READ discoveryError NOTIFY discoveryChanged)
    Q_PROPERTY(QString selectedServerAvatarUrl READ selectedServerAvatarUrl NOTIFY selectedServerChanged)
    Q_PROPERTY(QString selectedServerDescription READ selectedServerDescription NOTIFY selectedServerChanged)
    Q_PROPERTY(int systemChannelId READ systemChannelId NOTIFY selectedServerChanged)
    Q_PROPERTY(int selectedServerAfkTimeoutMinutes READ selectedServerAfkTimeoutMinutes NOTIFY selectedServerChanged)
    Q_PROPERTY(QVariantList systemChannelOptions READ systemChannelOptions NOTIFY systemChannelOptionsChanged)
    Q_PROPERTY(bool canEditSelectedServer READ canEditSelectedServer NOTIFY rolesChanged)
    Q_PROPERTY(bool canManageSelectedServer READ canManageSelectedServer NOTIFY selectedServerChanged)
    Q_PROPERTY(bool canCreateSelectedChannel READ canCreateSelectedChannel NOTIFY rolesChanged)
    Q_PROPERTY(bool canInviteSelectedUsers READ canInviteSelectedUsers NOTIFY rolesChanged)
    Q_PROPERTY(bool canCreateSelectedInvite READ canCreateSelectedInvite NOTIFY rolesChanged)
    Q_PROPERTY(bool canManageSelectedInvites READ canManageSelectedInvites NOTIFY rolesChanged)
    Q_PROPERTY(QVariantList invites READ invites NOTIFY invitesChanged)
    Q_PROPERTY(bool canViewSelectedInvites READ canViewSelectedInvites NOTIFY rolesChanged)
    Q_PROPERTY(QVariantMap ownInvites READ ownInvites NOTIFY invitesChanged)
    Q_PROPERTY(QVariantMap allInvites READ allInvites NOTIFY invitesChanged)
    Q_PROPERTY(RecordModel* ownInviteModel READ ownInviteModel CONSTANT)
    Q_PROPERTY(QVariantList inviteLifetimeOptions READ inviteLifetimeOptions NOTIFY translationsChanged)
    Q_PROPERTY(QVariantList inviteTargetOptions READ inviteTargetOptions NOTIFY inviteTargetOptionsChanged)
    Q_PROPERTY(RecordModel* inviteModel READ inviteModel CONSTANT)
    Q_PROPERTY(bool inviteBusy READ inviteBusy NOTIFY invitesChanged)
    Q_PROPERTY(QString inviteError READ inviteError NOTIFY invitesChanged)
    Q_PROPERTY(QString createdInviteCode READ createdInviteCode NOTIFY invitesChanged)
    Q_PROPERTY(QString ownInviteCode READ ownInviteCode NOTIFY invitesChanged)
    Q_PROPERTY(bool ownInviteLoading READ ownInviteLoading NOTIFY invitesChanged)
    Q_PROPERTY(bool ownInviteKnown READ ownInviteKnown NOTIFY invitesChanged)
    Q_PROPERTY(QString ownInviteError READ ownInviteError NOTIFY invitesChanged)
    Q_PROPERTY(QVariantMap invitePreview READ invitePreview NOTIFY invitePreviewChanged)
    Q_PROPERTY(QString invitePreviewCode READ invitePreviewCode NOTIFY invitePreviewChanged)
    Q_PROPERTY(bool invitePreviewLoading READ invitePreviewLoading NOTIFY invitePreviewChanged)
    Q_PROPERTY(QString invitePreviewError READ invitePreviewError NOTIFY invitePreviewChanged)
    Q_PROPERTY(QVariantMap inviteTemplate READ inviteTemplate NOTIFY inviteTemplateChanged)
    Q_PROPERTY(bool inviteTemplateLoading READ inviteTemplateLoading NOTIFY inviteTemplateChanged)
    Q_PROPERTY(QString inviteTemplateError READ inviteTemplateError NOTIFY inviteTemplateChanged)
    Q_PROPERTY(QVariantList voiceRegionOptions READ voiceRegionOptions NOTIFY voiceRegionsChanged)
    Q_PROPERTY(bool voiceRegionsLoading READ voiceRegionsLoading NOTIFY voiceRegionsChanged)
    Q_PROPERTY(bool voiceRegionsAvailable READ voiceRegionsAvailable NOTIFY voiceRegionsChanged)
    Q_PROPERTY(QVariantList roles READ roles NOTIFY rolesChanged)
    Q_PROPERTY(RecordModel* roleModel READ roleModel CONSTANT)
    Q_PROPERTY(QVariantList permissionOptions READ permissionOptions NOTIFY permissionOptionsChanged)
    Q_PROPERTY(bool selectedServerRolesEnabled READ selectedServerRolesEnabled NOTIFY rolesChanged)
    Q_PROPERTY(int selectedServerOwnerId READ selectedServerOwnerId NOTIFY rolesChanged)
    Q_PROPERTY(bool isSelectedServerOwner READ isSelectedServerOwner NOTIFY rolesChanged)
    Q_PROPERTY(bool canManageSelectedRoles READ canManageSelectedRoles NOTIFY rolesChanged)
    Q_PROPERTY(bool canEditSelectedChannelOverwrites READ canEditSelectedChannelOverwrites NOTIFY
                   canEditSelectedChannelOverwritesChanged)
    Q_PROPERTY(bool roleSaving READ roleSaving NOTIFY rolesChanged)
    Q_PROPERTY(bool roleReordering READ roleReordering NOTIFY rolesChanged)
    Q_PROPERTY(QString roleError READ roleError NOTIFY rolesChanged)
    Q_PROPERTY(bool channelDeleting READ channelDeleting NOTIFY channelDeleteChanged)
    Q_PROPERTY(QString channelDeleteError READ channelDeleteError NOTIFY channelDeleteChanged)
    Q_PROPERTY(bool memberKicking READ memberKicking NOTIFY rolesChanged)
    Q_PROPERTY(QString kickError READ kickError NOTIFY rolesChanged)
    Q_PROPERTY(QVariantList channelOverwrites READ channelOverwrites NOTIFY rolesChanged)
    Q_PROPERTY(int channelOverwritesChannelId READ channelOverwritesChannelId NOTIFY rolesChanged)
    Q_PROPERTY(QVariantMap activationPreview READ activationPreview NOTIFY rolesChanged)
    Q_PROPERTY(int selectedServerId READ selectedServerId NOTIFY selectionChanged)
    Q_PROPERTY(int selectedChannelId READ selectedChannelId NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedChannelName READ selectedChannelName NOTIFY selectedChannelNameChanged)
    Q_PROPERTY(int previewServerId READ previewServerId NOTIFY previewChanged)
    Q_PROPERTY(bool previewLoading READ previewLoading NOTIFY previewChanged)
    Q_PROPERTY(QVariantList previewVoiceChannels READ previewVoiceChannels NOTIFY previewChanged)
    Q_PROPERTY(int serverTagMaxLength READ serverTagMaxLength CONSTANT)
    Q_PROPERTY(int nameMaxLength READ nameMaxLength CONSTANT)
    Q_PROPERTY(int descriptionMaxLength READ descriptionMaxLength CONSTANT)
public:
    using Core = driscord::directory::Directory;

    using Subscriber = std::function<void(std::optional<handlers::ServerId> server)>;

    explicit Directory(ApiClient* api,
                       Notices* notices,
                       UserDirectory* users,
                       handlers::UserId userId,
                       const driscord::presence::Rooms* rooms,
                       QObject* parent = nullptr);
    ~Directory() override;

    void retranslate();
    RecordModel* servers() const;
    QVariantList serverTagOptions() const;
    const QList<VoiceChannels::Channel>& voiceChannels() const;
    const QList<TextChannel>& textChannels() const;
    const QList<TextChannel>& messageChannels() const;
    bool spacesEnabled() const;
    QVariantMap normalServerActivity() const;
    QVariantList spaceChannels() const;
    bool canEditSelectedSpace() const;
    QVariantList users() const;
    QVariantList members() const;
    QVariantList serverMembers() const;
    RecordModel* memberModel() const;
    int memberCount() const;
    int voiceMemberCount() const;
    void refreshMembers();
    void scheduleMembersRefresh();
    bool membersLoading() const;
    QString userSearch() const;
    void setUserSearch(const QString& search);
    bool usersSearched() const;
    QString selectedServerName() const;
    QString selectedServerUsername() const;
    QString selectedServerTag() const;
    QString selectedServerTagIcon() const;
    QString selectedServerTagColor() const;
    QVariantList publicServers() const;
    bool discoveryBusy() const;
    QString discoveryError() const;
    Q_INVOKABLE void searchServers(const QString& query);
    Q_INVOKABLE void joinServer(int serverId);
    Q_INVOKABLE bool canSetServerUsername(const QString& username) const;
    Q_INVOKABLE void setServerUsername(const QString& username);
    Q_INVOKABLE void setServerAppearanceAccent(const QString& accent);
    QString selectedServerAppearanceAccent() const;
    QVariantMap selectedServerMediaTemplate() const;
    bool serverMediaTemplateSaving() const;
    bool canEditSelectedServerMediaTemplate() const;
    bool canApplyServerMediaTemplate() const;
    Q_INVOKABLE bool canSetServerTag(const QString& text, const QString& icon, const QString& color) const;
    Q_INVOKABLE void setServerTag(const QString& text, const QString& icon, const QString& color);
    Q_INVOKABLE void clearServerTag();
    QString selectedServerAvatarUrl() const;
    QString selectedServerDescription() const;
    int systemChannelId() const;
    int selectedServerAfkTimeoutMinutes() const;
    QVariantList systemChannelOptions() const;
    bool canEditSelectedServer() const;
    bool canManageSelectedServer() const;
    bool canCreateSelectedChannel() const;
    bool canInviteSelectedUsers() const;
    bool canCreateSelectedInvite() const;
    bool canManageSelectedInvites() const;
    QVariantList invites() const;
    bool canViewSelectedInvites() const;
    QVariantMap ownInvites() const;
    QVariantMap allInvites() const;
    RecordModel* ownInviteModel() const;
    QVariantList inviteLifetimeOptions() const;
    QVariantList inviteTargetOptions() const;
    Q_INVOKABLE bool canCreateInvite(const QString& lifetime, const QString& maxUses, int targetChannelId) const;
    Q_INVOKABLE void createConfiguredInvite(const QString& lifetime,
                                            const QString& maxUses,
                                            int targetChannelId,
                                            const QString& greeting = {},
                                            const QString& appearanceAccent = {},
                                            const QVariantMap& decorations = {});
    Q_INVOKABLE void cancelUserInvites();
    RecordModel* inviteModel() const;
    bool inviteBusy() const;
    QString inviteError() const;
    QString createdInviteCode() const;
    QString ownInviteCode() const;
    bool ownInviteLoading() const;
    bool ownInviteKnown() const;
    QString ownInviteError() const;
    QVariantMap invitePreview() const;
    QString invitePreviewCode() const;
    bool invitePreviewLoading() const;
    QString invitePreviewError() const;
    Q_INVOKABLE void previewInvite(const QString& input);
    Q_INVOKABLE void loadInvites();
    Q_INVOKABLE void loadOwnInvite();
    Q_INVOKABLE void createInvite();
    Q_INVOKABLE void deleteInvite(const QString& code);
    Q_INVOKABLE QString inviteLink(const QString& code) const;
    QString channelLink(handlers::ServerId server, handlers::ChannelId channel) const;
    Q_INVOKABLE void copyInviteCode(const QString& code) const;
    Q_INVOKABLE void copyInviteLink(const QString& code) const;
    QVariantList roles() const;
    RecordModel* roleModel() const;
    QVariantList permissionOptions() const;
    bool selectedServerRolesEnabled() const;
    int selectedServerOwnerId() const;
    bool isSelectedServerOwner() const;
    bool canManageSelectedRoles() const;
    bool canEditSelectedChannelOverwrites() const;
    bool roleSaving() const;
    bool roleReordering() const;
    QString roleError() const;
    bool channelDeleting() const;
    QString channelDeleteError() const;
    bool memberKicking() const;
    QString kickError() const;
    QVariantList channelOverwrites() const;
    int channelOverwritesChannelId() const;
    QVariantMap activationPreview() const;
    Q_INVOKABLE void createRole(const QString& name, const QString& color, bool hoist, const QVariantList& permissions);
    Q_INVOKABLE void
    updateRole(int roleId, const QString& name, const QString& color, bool hoist, const QVariantList& permissions);
    Q_INVOKABLE void deleteRole(int roleId);
    Q_INVOKABLE void moveRole(int roleId, int direction);
    Q_INVOKABLE bool canMoveRoleTo(int roleId, int targetRoleId, bool before) const;
    Q_INVOKABLE void moveRoleTo(int roleId, int targetRoleId, bool before);
    Q_INVOKABLE QVariantMap memberProfile(int userId) const;
    Q_INVOKABLE void setMemberRole(int userId, int roleId, bool assigned);
    Q_INVOKABLE void kickMember(int userId);
    Q_INVOKABLE QVariantList overwriteTargets(int channelId) const;
    Q_INVOKABLE void loadChannelOverwrites(int channelId);
    Q_INVOKABLE uint setChannelOverwrite(int channelId,
                                         const QString& targetType,
                                         int targetId,
                                         const QVariantList& allow,
                                         const QVariantList& deny);
    Q_INVOKABLE uint deleteChannelOverwrite(int channelId, const QString& targetType, int targetId);
    Q_INVOKABLE void previewRoleActivation();
    Q_INVOKABLE void activateRoles();
    Q_INVOKABLE void transferOwnership(int userId);

    int selectedServerId() const;
    int selectedChannelId() const;
    QString selectedChannelName() const;
    Q_INVOKABLE void selectServer(int serverId);
    Q_INVOKABLE void selectAdjacentServer(int step);
    Q_INVOKABLE void selectChannel(int channelId);
    Q_INVOKABLE void previewServer(int serverId);
    int previewServerId() const;
    bool previewLoading() const;
    QVariantList previewVoiceChannels() const;

    Q_INVOKABLE QVariantMap channelCard(int serverId, int channelId) const;
    Q_INVOKABLE void loadChannelCard(int serverId);
    Q_INVOKABLE QVariantMap inviteCard(const QString& code) const;
    Q_INVOKABLE void loadInviteCard(const QString& code);

    std::vector<handlers::ServerId> serverIds() const;
    QString serverName(handlers::ServerId serverId) const;
    QString channelName(handlers::ChannelId channelId) const;

    static int serverTagMaxLength();
    static int nameMaxLength();
    static int descriptionMaxLength();
    Q_INVOKABLE bool
    canCreateServer(const QString& name, const QString& description, const QString& username = {}) const;
    Q_INVOKABLE bool canRenameServer(const QString& name) const;
    Q_INVOKABLE bool canDescribeServer(const QString& description) const;
    Q_INVOKABLE bool canCreateChannel(const QString& name) const;
    Q_INVOKABLE bool canRenameChannel(int channelId, const QString& name) const;
    Q_INVOKABLE bool canManageChannel(int channelId) const;
    Q_INVOKABLE bool canDeleteChannel(int channelId) const;
    Q_INVOKABLE bool canConnectChannel(int channelId) const;
    Q_INVOKABLE bool canEditChannelOverwrites(int channelId) const;
    Q_INVOKABLE bool canAcceptInvite(const QString& code) const;

    Q_INVOKABLE void createServer(const QString& name, const QString& description, const QString& username = {});
    Q_INVOKABLE void renameServer(const QString& name);
    Q_INVOKABLE void describeServer(const QString& description);
    Q_INVOKABLE void setSystemChannel(int channelId);
    Q_INVOKABLE void setServerAfkTimeoutMinutes(int minutes);
    Q_INVOKABLE void leaveServer(int serverId);
    Q_INVOKABLE void deleteServer(int serverId);
    Q_INVOKABLE void uploadServerAvatarCropped(const QUrl& image, qreal scale, qreal offsetX, qreal offsetY);
    Q_INVOKABLE void uploadInviteCover(const QString& code, const QUrl& image);
    Q_INVOKABLE void removeInviteCover(const QString& code);
    Q_INVOKABLE void updateInviteAppearance(const QString& code,
                                            const QString& greeting,
                                            const QString& appearanceAccent,
                                            const QVariantMap& decorations = {});
    [[nodiscard]] QVariantMap inviteTemplate() const;
    [[nodiscard]] bool inviteTemplateLoading() const;
    [[nodiscard]] QString inviteTemplateError() const;
    Q_INVOKABLE void loadInviteTemplate();
    Q_INVOKABLE void
    updateInviteTemplate(const QString& greeting, const QString& appearanceAccent, const QVariantMap& decorations = {});
    Q_INVOKABLE void uploadInviteTemplateCover(const QUrl& image);
    Q_INVOKABLE void removeInviteTemplateCover();
    Q_INVOKABLE void createChannel(const QString& name, const QString& kind);
    Q_INVOKABLE void renameChannel(int channelId, const QString& name);
    Q_INVOKABLE QVariantMap channelMedia(int channelId) const;
    Q_INVOKABLE void setChannelMedia(int channelId, const QVariantMap& media);
    QVariantList voiceRegionOptions() const;
    bool voiceRegionsLoading() const;
    bool voiceRegionsAvailable() const;
    Q_INVOKABLE void loadVoiceRegions();
    Q_INVOKABLE QString channelVoiceRegion(int channelId) const;
    Q_INVOKABLE bool isOrdinaryVoiceChannel(int channelId) const;
    Q_INVOKABLE void setChannelMediaAndVoiceRegion(int channelId, const QVariantMap& media, const QString& voiceRegion);
    Q_INVOKABLE void setServerMediaTemplate(const QVariantMap& media, bool applyToExisting);
    Q_INVOKABLE QString channelAppearanceAccent(int channelId) const;
    Q_INVOKABLE void setChannelAppearanceAccent(int channelId, const QString& accent);
    Q_INVOKABLE void deleteChannel(int channelId);
    Q_INVOKABLE void acceptInvite(const QString& code);
    Q_INVOKABLE void loadUsers();
    Q_INVOKABLE void inviteUser(int userId);

    Core& core();
    void selectServerWithoutChannel(int serverId);
    bool selectingCachedServer() const;
    void setSubscriber(Subscriber subscriber);

    void end();

signals:
    void inviteTargetOptionsChanged();
    void serverActivityChanged();
    void translationsChanged();
    void systemChannelOptionsChanged();
    void discoveryChanged();
    void publicServerJoined();
    void serversChanged();
    void spaceChannelsChanged();
    void canEditSelectedSpaceChanged();
    void canEditSelectedChannelOverwritesChanged();
    void permissionOptionsChanged();
    void voiceChannelsChanged();
    void textChannelsChanged();
    void messageChannelsChanged();
    void usersChanged();
    void membersChanged();
    void selectedServerChanged();
    void cachedServerSelected();
    void serverMediaTemplateChanged();
    void serverMediaTemplateSaved();
    void selectionChanged();
    void selectedChannelNameChanged();
    void previewChanged();
    void rolesChanged();
    void channelOverwriteFinished(uint request, bool applied);
    void serverMembersChanged();
    void invitesChanged();
    void invitePreviewChanged();
    void inviteTemplateChanged();
    void inviteAcceptanceStarted();
    void inviteAccepted(qint64 serverId, qint64 targetChannelId, quint64 operationId);
    void channelDeleteChanged();
    void voiceRegionsChanged();
    void channelDeleted(int channelId);
    void cardsChanged();
    void serverInvalidated(qint64 serverId);

private:
    void selectServer(std::optional<handlers::ServerId> server);
    Core::Listener listener();
    void shutdown(bool notify);
    bool channelEnabled(int channelId) const;
    void search();
    void showServers();
    void showChannels();
    void showTextChannels();
    QVariantList buildSpaceChannels() const;
    void syncSpaceChannels();
    void syncCanEditSelectedSpace();
    void syncCanEditSelectedChannelOverwrites();
    void showUsers();
    void showInvites();
    void showRoles();
    void notice(Core::Problem problem, const driscord::api::Failure* failure = nullptr);

    ApiClient* m_api;
    Notices* m_notices;
    UserDirectory* m_userDirectory;
    const handlers::UserId m_userId;
    const driscord::presence::Rooms* m_rooms;
    RecordModel* m_serversModel;
    DirectoryMembers* m_members;
    DirectoryInvites* m_invites;
    RecordModel* m_rolesModel;
    QTimer* m_search;
    QTimer* m_serverMembersNotify;
    std::optional<handlers::ServerId> m_selectingCachedServer;
    bool m_ended = false;
    bool m_destroying = false;
    Subscriber m_subscriber;
    QList<VoiceChannels::Channel> m_voiceChannels;
    std::vector<std::optional<handlers::ChannelMedia>> m_voiceMedia;
    std::vector<std::optional<std::string>> m_voiceRegions;
    QList<TextChannel> m_textChannels;
    QList<TextChannel> m_messageChannels;
    QVariantList m_spaceChannels;
    bool m_canEditSelectedSpace = false;
    bool m_canEditSelectedChannelOverwrites = false;
    mutable QSet<qint64> m_watchedProfiles;
    mutable std::deque<qint64> m_watchedProfileOrder;
    QString m_userSearch;
    QVariantList m_users;
    QVariantMap m_activationPreview;
    std::optional<handlers::ServerId> m_activationServer;
    std::int64_t m_activationVersion = 0;
    QString m_roleInputError;
    std::uint64_t m_selectionSerial = 0;
    std::uint64_t m_avatarUploadSerial = 0;
    const bool m_spacesEnabled;
    Core m_core;
};
