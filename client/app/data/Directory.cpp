#include "data/Directory.h"

#include "api/ApiClient.h"
#include "api/directory/users.hpp"
#include "api/validation.hpp"
#include "app/Notices.h"
#include "config.hpp"
#include "data/CountryRegion.h"
#include "data/UserDirectory.h"
#include "data/UserModels.h"
#include "storage/BrowserAvatarPicker.h"
#include "storage/DocumentFiles.h"
#include "utils/log.hpp"

#include <QPointer>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <utility>

namespace {
    using driscord::client_config::kSearchPauseMs;
    namespace api = driscord::api;

    template<class Id>
    int idOf(const std::optional<Id>& id) {
        return id ? static_cast<int>(id->value) : -1;
    }

    template<class Id>
    std::optional<Id> selectionOf(int id) {
        return id >= 0 ? std::optional(Id{id}) : std::nullopt;
    }

    QString text(const std::string& value) { return QString::fromStdString(value); }
    QString text(std::string_view value) {
        return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    }

    QString optionalText(const std::optional<api::Nullable<std::string>>& value) {
        return value && *value ? text(**value) : QString{};
    }

    QVariantMap channelMediaMap(const handlers::ChannelMedia& media) {
        return {
            {"voiceBitrate", media.voice_bitrate > 0 ? static_cast<int>(media.voice_bitrate) : 64},
            {"streamAudioBitrate", media.stream_audio_bitrate > 0 ? static_cast<int>(media.stream_audio_bitrate) : 128},
            {"streamMaxBitrate", static_cast<int>(media.stream_max_bitrate.value_or(0))},
            {"streamMaxHeight", static_cast<int>(media.stream_max_height.value_or(0))},
            {"streamMaxFps", static_cast<int>(media.stream_max_fps.value_or(0))},
        };
    }

    handlers::ChannelMedia channelMediaFromMap(const QVariantMap& media) {
        const auto optional = [&media](const char* key) -> std::optional<std::int64_t> {
            const auto value = media.value(QLatin1String(key)).toLongLong();
            return value > 0 ? std::optional<std::int64_t>(value) : std::nullopt;
        };
        return {
            .voice_bitrate = media.value("voiceBitrate").toLongLong(),
            .stream_audio_bitrate = media.value("streamAudioBitrate").toLongLong(),
            .stream_max_bitrate = optional("streamMaxBitrate"),
            .stream_max_height = optional("streamMaxHeight"),
            .stream_max_fps = optional("streamMaxFps"),
        };
    }

    bool validAppearanceAccent(const QString& accent) {
        static const QRegularExpression hex(QStringLiteral(R"(\A#[0-9a-fA-F]{6}\z)"));
        return accent.isEmpty() || hex.match(accent).hasMatch();
    }

    std::optional<std::vector<handlers::Permission>> permissionValues(const QVariantList& names) {
        std::vector<handlers::Permission> values;
        for (const auto& name : names) {
            const auto permission = api::from_string<handlers::Permission>(name.toString().toStdString());
            if (!permission || *permission == handlers::Permission::Unknown)
                return std::nullopt;
            if (std::ranges::find(values, *permission) == values.end())
                values.push_back(*permission);
        }
        return values;
    }

    driscord::api::Nullable<std::string> roleColor(const QString& color) {
        return color.trimmed().isEmpty() ? api::Nullable<std::string>{}
                                         : api::Nullable<std::string>{color.trimmed().toStdString()};
    }

    bool validRoleColor(const QString& color) {
        static const QRegularExpression rgb(QStringLiteral("^#[0-9A-Fa-f]{6}$"));
        return color.trimmed().isEmpty() || rgb.match(color.trimmed()).hasMatch();
    }
} // namespace

Directory::Directory(ApiClient* api,
                     Notices* notices,
                     UserDirectory* users,
                     handlers::UserId userId,
                     const driscord::presence::Rooms* rooms,
                     QObject* parent)
    : QObject(parent)
    , m_api(api)
    , m_notices(notices)
    , m_userDirectory(users)
    , m_userId(userId)
    , m_rooms(rooms)
    , m_serversModel(new RecordModel(
          {"id", "name", "username", "avatarUrl", "serverTag", "serverTagIcon", "serverTagColor", "appearanceAccent"},
          this))
    , m_members(new DirectoryMembers(users, userId, rooms, this))
    , m_invites(new DirectoryInvites(
          api,
          notices,
          users,
          userId,
          [this](int channelId) { return canConnectChannel(channelId); },
          [this](int serverId, const QString& code, std::string bytes, std::string mime) {
              if (m_core.ended() || selectedServerId() != serverId || !canManageSelectedInvites())
                  return false;
              if (code.isEmpty())
                  m_core.server_invites().upload_template_cover(std::move(bytes), std::move(mime));
              else
                  m_core.server_invites().upload_cover(code.toStdString(), std::move(bytes), std::move(mime));
              return true;
          },
          this))
    , m_rolesModel(new RecordModel({"id",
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
                                   this))
    , m_search(new QTimer(this))
    , m_serverMembersNotify(new QTimer(this))
    , m_spacesEnabled(qEnvironmentVariable("DRISCORD_ENABLE_SPACES") == QStringLiteral("1"))
    , m_core(userId, handlers::RestApi{*api}, users->cache(), listener()) {
    connect(m_members, &DirectoryMembers::changed, this, &Directory::membersChanged);
    connect(m_members, &DirectoryMembers::refreshRequested, this, &Directory::refreshMembers);
    connect(m_invites, &DirectoryInvites::changed, this, &Directory::invitesChanged);
    connect(this, &Directory::rolesChanged, this, &Directory::permissionOptionsChanged);
    connect(this, &Directory::translationsChanged, this, &Directory::permissionOptionsChanged);
    connect(this, &Directory::rolesChanged, this, &Directory::inviteTargetOptionsChanged);
    connect(this, &Directory::voiceChannelsChanged, this, &Directory::inviteTargetOptionsChanged);
    connect(this, &Directory::selectionChanged, this, &Directory::selectedChannelNameChanged);
    connect(this, &Directory::messageChannelsChanged, this, &Directory::selectedChannelNameChanged);
    connect(this, &Directory::inviteTargetOptionsChanged, this, &Directory::showInvites);
    connect(this, &Directory::cardsChanged, this, &Directory::serverActivityChanged);
    connect(this, &Directory::serversChanged, this, &Directory::serverActivityChanged);
    m_search->setSingleShot(true);
    m_search->setInterval(kSearchPauseMs);
    connect(m_search, &QTimer::timeout, this, &Directory::search);
    m_serverMembersNotify->setSingleShot(true);
    m_serverMembersNotify->setInterval(0);
    connect(m_serverMembersNotify, &QTimer::timeout, this, [this] {
        if (!m_ended && !m_destroying)
            emit serverMembersChanged();
    });
    connect(m_userDirectory, &UserDirectory::changed, this, [this](qint64 userId) {
        if (m_members->containsMember(userId))
            scheduleMembersRefresh();
        const auto* document = m_core.document();
        const bool inSelectedServer = document && std::ranges::any_of(document->members, [userId](const auto& member) {
                                          return member.user.id && member.user.id->value == userId;
                                      });
        // Open profile cards can also show cached users from private conversations.
        if (!m_ended && !m_destroying && (inSelectedServer || m_watchedProfiles.contains(userId)) &&
            !m_serverMembersNotify->isActive())
            m_serverMembersNotify->start();
        if (m_invites->hasCreator(m_core, userId))
            showInvites();
    });
}

Directory::~Directory() { shutdown(false); }

Directory::Core::Listener Directory::listener() {
    return {
        .servers =
            [this] {
                if (!m_destroying)
                    showServers();
            },
        .channels =
            [this] {
                if (!m_destroying)
                    showChannels();
            },
        .selection =
            [this](bool serverChanged) {
                if (m_destroying)
                    return;
                emit selectionChanged();
                if (serverChanged) {
                    ++m_selectionSerial;
                    m_invites->onServerChanged();
                    m_roleInputError.clear();
                    m_serverMembersNotify->stop();
                    // When switching to a cached server, Core::select() fires selection(true)
                    // before restoring the cached document via show()+notify_roles(). Skip the
                    // transient empty server-scoped emissions; show()+notify_roles() publish the
                    // populated server immediately after.
                    if (!selectingCachedServer() || m_core.document() != nullptr) {
                        emit systemChannelOptionsChanged();
                        showRoles();
                        emit rolesChanged();
                        syncSpaceChannels();
                        syncCanEditSelectedSpace();
                        syncCanEditSelectedChannelOverwrites();
                        emit serverMembersChanged();
                        emit selectedServerChanged();
                        emit serverMediaTemplateChanged();
                        showUsers();
                    }
                } else {
                    if (!m_roleInputError.isEmpty()) {
                        m_roleInputError.clear();
                        emit rolesChanged();
                    }
                    syncSpaceChannels();
                    syncCanEditSelectedSpace();
                    syncCanEditSelectedChannelOverwrites();
                }
                refreshMembers();
            },
        .users =
            [this] {
                if (!m_destroying)
                    showUsers();
            },
        .notice =
            [this](Core::Problem problem) {
                if (!m_destroying)
                    notice(problem);
            },
        .subscribe =
            [this](std::optional<handlers::ServerId> server) {
                if (!m_destroying && m_subscriber)
                    m_subscriber(server);
            },
        .preview =
            [this] {
                if (!m_destroying)
                    emit previewChanged();
            },
        .roles =
            [this] {
                if (m_destroying)
                    return;
                showTextChannels();
                showRoles();
                refreshMembers();
                emit selectedServerChanged();
                emit serverMediaTemplateChanged();
                emit rolesChanged();
                syncSpaceChannels();
                syncCanEditSelectedSpace();
                syncCanEditSelectedChannelOverwrites();
                m_serverMembersNotify->stop();
                emit serverMembersChanged();
            },
        .invites =
            [this] {
                if (!m_destroying)
                    showInvites();
            },
        .channel_deletion =
            [this] {
                if (!m_destroying)
                    emit channelDeleteChanged();
            },
        .channel_deleted =
            [this](handlers::ChannelId channel) {
                if (!m_destroying)
                    emit channelDeleted(static_cast<int>(channel.value));
            },
        .invite_preview =
            [this] {
                if (!m_destroying)
                    emit invitePreviewChanged();
            },
        .removed =
            [this](const std::string& name) {
                if (!m_destroying)
                    m_notices->inform(tr("You were removed from %1").arg(text(name)));
            },
        .discovery =
            [this] {
                if (!m_destroying)
                    emit discoveryChanged();
            },
        .public_joined =
            [this] {
                if (!m_destroying)
                    emit publicServerJoined();
            },
        .server_loaded =
            [this] {
                if (!m_destroying)
                    emit cardsChanged();
            },
        .invite_cards =
            [this] {
                if (!m_destroying)
                    emit cardsChanged();
            },
        .invalidated =
            [this](handlers::ServerId server) {
                if (!m_destroying)
                    emit serverInvalidated(server.value);
            },
        .invite_accepted =
            [this](handlers::ServerId server, std::optional<handlers::ChannelId> target, std::uint64_t operation) {
                if (!m_destroying)
                    emit inviteAccepted(server.value, target ? target->value : 0, operation);
            },
        .failed =
            [this](Core::Problem problem, const api::Failure& failure) {
                if (!m_destroying)
                    notice(problem, &failure);
            },
        .invite_template =
            [this] {
                if (!m_destroying)
                    emit inviteTemplateChanged();
            },
        .server_media_template =
            [this](bool saved) {
                if (m_destroying)
                    return;
                emit serverMediaTemplateChanged();
                if (saved)
                    emit serverMediaTemplateSaved();
            },
        .voice_regions =
            [this] {
                if (!m_destroying)
                    emit voiceRegionsChanged();
            },
        .channel_members =
            [this] {
                if (!m_destroying)
                    refreshMembers();
            },
        .channel_overwrite_finished =
            [this](std::uint64_t request, bool applied) {
                if (!m_destroying)
                    emit channelOverwriteFinished(static_cast<uint>(request), applied);
            },
    };
}

void Directory::shutdown(bool notify) {
    if (m_ended)
        return;
    m_ended = true;
    m_destroying = !notify;
    ++m_selectionSerial;
    m_subscriber = {};
    m_search->stop();
    m_serverMembersNotify->stop();
    m_watchedProfiles.clear();
    m_watchedProfileOrder.clear();
    const bool hadSpaces = !m_spaceChannels.isEmpty();
    const bool couldEditSpace = m_canEditSelectedSpace;
    const bool couldEditOverwrites = m_canEditSelectedChannelOverwrites;
    m_spaceChannels.clear();
    m_canEditSelectedSpace = false;
    m_canEditSelectedChannelOverwrites = false;
    m_invites->end(false);
    if (!notify)
        m_members->end(false);
    m_core.end();
    if (notify) {
        m_members->end(true);
        emit membersChanged();
        if (hadSpaces)
            emit spaceChannelsChanged();
        if (couldEditSpace)
            emit canEditSelectedSpaceChanged();
        if (couldEditOverwrites)
            emit canEditSelectedChannelOverwritesChanged();
    }
}

void Directory::end() { shutdown(true); }

void Directory::showServers() {
    QVariantList records;
    for (const auto& server : m_core.servers()) {
        const auto tag = server.tag.value_or(api::Nullable<handlers::ServerTag>{}).as_optional();
        records.append(QVariantMap{
            {"id", static_cast<int>(server.id.value)},
            {"name", text(server.name)},
            {"username", text(server.username.value_or(api::Nullable<std::string>{}).as_optional().value_or(""))},
            {"avatarUrl", m_userDirectory->avatarUrl(text(server.avatar_url.as_optional().value_or(std::string())))},
            {"serverTag", tag ? text(tag->text) : QString{}},
            {"serverTagIcon", tag ? text(tag->icon) : QString{}},
            {"serverTagColor", tag ? text(tag->color) : QString{}},
            {"appearanceAccent", optionalText(server.appearance_accent)},
        });
    }
    if (!m_serversModel->setRecords(records))
        return;
    emit serversChanged();
    emit cardsChanged();
    emit selectedServerChanged();
}

void Directory::showChannels() {
    emit inviteTargetOptionsChanged();
    emit systemChannelOptionsChanged();
    syncSpaceChannels();
    syncCanEditSelectedSpace();
    syncCanEditSelectedChannelOverwrites();
    refreshMembers();
    showTextChannels();
    QList<VoiceChannels::Channel> voice;
    std::vector<std::optional<handlers::ChannelMedia>> media;
    std::vector<std::optional<std::string>> regions;
    for (const auto& channel : m_core.channels()) {
        if (!m_core.is_voice_channel(channel.id))
            continue;
        voice.append({
            .id = static_cast<int>(channel.id.value),
            .name = text(channel.name),
            .appearanceAccent = optionalText(channel.appearance_accent),
        });
        media.push_back(channel.media);
        regions.push_back(channel.voice_region);
    }
    if (voice == m_voiceChannels && media == m_voiceMedia && regions == m_voiceRegions)
        return;
    m_voiceChannels = std::move(voice);
    m_voiceMedia = std::move(media);
    m_voiceRegions = std::move(regions);
    emit voiceChannelsChanged();
}

void Directory::showTextChannels() {
    QList<TextChannel> channels;
    QList<TextChannel> messageChannels;
    for (const auto& channel : m_core.channels()) {
        if ((channel.kind != handlers::ChannelKind::Text && channel.kind != handlers::ChannelKind::Voice) ||
            !m_core.has_permission(handlers::Permission::ViewChannel, channel.id))
            continue;
        TextChannel messageChannel{
            .id = channel.id,
            .name = text(channel.name),
            .voice = channel.kind == handlers::ChannelKind::Voice,
            .canSend = m_core.has_permission(handlers::Permission::SendMessages, channel.id),
            .canAttach = m_core.has_permission(handlers::Permission::AttachFiles, channel.id),
            .canManage = m_core.has_permission(handlers::Permission::ManageMessages, channel.id),
            .permissionsKnown = !m_core.restored(),
        };
        messageChannels.append(messageChannel);
        if (!messageChannel.voice)
            channels.append(messageChannel);
    }
    if (channels != m_textChannels) {
        m_textChannels = std::move(channels);
        emit textChannelsChanged();
    }
    if (messageChannels != m_messageChannels) {
        m_messageChannels = std::move(messageChannels);
        emit messageChannelsChanged();
    }
}

void Directory::showUsers() {
    m_users.clear();
    for (const auto& user : m_core.invitable()) {
        auto record = m_userDirectory->shown(user);
        record.insert("invitePending", user.id && m_core.user_invite_pending(*user.id));
        record.insert("inviteSent", user.id && m_core.user_invite_sent(*user.id));
        m_users.append(record);
    }
    emit usersChanged();
}

void Directory::notice(Core::Problem problem, const api::Failure* failure) {
    const auto explain = [failure](const QString& fallback) {
        return failure ? Notices::errorText(*failure, fallback) : fallback;
    };
    switch (problem) {
        case Core::Problem::UsernameTaken:
            m_notices->show(explain(tr("This server username is already taken")));
            return;
        case Core::Problem::SearchServersFailed:
        case Core::Problem::JoinServerFailed:
        case Core::Problem::PublicServerUnavailable:
        case Core::Problem::MembershipLimit:
            m_notices->show(explain(discoveryError()));
            return;
        case Core::Problem::CreateServerFailed:
            m_notices->show(explain(tr("Failed to create server")));
            return;
        case Core::Problem::CreateChannelFailed:
            m_notices->show(explain(tr("Failed to create channel")));
            return;
        case Core::Problem::RenameChannelFailed:
            m_notices->show(explain(tr("Failed to rename the channel")));
            return;
        case Core::Problem::ChannelMediaFailed:
            m_notices->show(explain(tr("Failed to save the channel media settings")));
            return;
        case Core::Problem::UpdateChannelAppearanceFailed:
            m_notices->show(explain(tr("Failed to update the channel appearance")));
            return;
        case Core::Problem::RenameServerFailed:
            m_notices->show(explain(tr("Failed to rename the server")));
            return;
        case Core::Problem::ServerAvatarFailed:
            m_notices->show(explain(tr("Could not upload the server avatar")));
            return;
        case Core::Problem::UpdateServerFailed:
            m_notices->show(explain(tr("Failed to update the server")));
            return;
        case Core::Problem::DeleteChannelFailed:
        case Core::Problem::ChannelDeleteDenied:
        case Core::Problem::ChannelDeleteRefreshFailed:
            m_notices->show(explain(channelDeleteError()));
            return;
        case Core::Problem::InvalidInvite:
            m_notices->show(explain(tr("This invite is invalid or has been revoked")));
            return;
        case Core::Problem::ExpiredInvite:
            m_notices->show(explain(tr("This invite has expired")));
            return;
        case Core::Problem::ExhaustedInvite:
            m_notices->show(explain(tr("This invite has reached its use limit")));
            return;
        case Core::Problem::AcceptInviteFailed:
            m_notices->show(explain(tr("Failed to join the server. Try again.")));
            return;
        case Core::Problem::InvitesFailed:
        case Core::Problem::CreateInviteFailed:
        case Core::Problem::DeleteInviteFailed:
        case Core::Problem::InvitesDenied:
            m_notices->show(explain(inviteError()));
            return;
        case Core::Problem::InviteLimitReached:
            m_notices->show(
                explain(tr("This server has reached its invite limit. Revoke an invite before creating another.")));
            return;
        case Core::Problem::InviteAppearanceFailed:
            m_notices->show(explain(tr("Failed to update the invitation appearance")));
            return;
        case Core::Problem::UsersFailed:
            m_notices->show(explain(tr("Failed to load users")));
            return;
        case Core::Problem::NotOwner:
            m_notices->show(explain(tr("Only the server owner can delete it")));
            return;
        case Core::Problem::SendInviteFailed:
            m_notices->show(explain(tr("Failed to send the server invitation. Try again.")));
            return;
        case Core::Problem::LeaveServerFailed:
            m_notices->show(explain(tr("Failed to leave the server")));
            return;
        case Core::Problem::DeleteServerFailed:
            m_notices->show(explain(tr("Failed to delete the server")));
            return;
        case Core::Problem::KickMemberFailed:
            m_notices->show(explain(tr("Failed to kick the member from the server")));
            return;
        case Core::Problem::KickDenied:
            m_notices->show(explain(tr("Your permissions or role hierarchy no longer allow kicking this member")));
            return;
        case Core::Problem::RoleChangeFailed:
            m_notices->show(explain(tr("Failed to change server roles")));
            return;
        case Core::Problem::RolesDenied:
            m_notices->show(explain(tr("Your permissions or role hierarchy no longer allow this change")));
            return;
        case Core::Problem::OverwritesFailed:
            m_notices->show(explain(tr("Failed to load channel permissions")));
            return;
    }
    LOG_ERROR() << "[directory] an unknown problem" << static_cast<int>(problem);
}

void Directory::setUserSearch(const QString& search) {
    if (search == m_userSearch)
        return;
    m_userSearch = search;
    m_users.clear();
    if (!m_core.cancel_user_search())
        emit usersChanged();
    if (m_userSearch.trimmed().isEmpty()) {
        m_search->stop();
        return;
    }
    m_search->start();
}

void Directory::loadUsers() {
    m_search->stop();
    search();
}

void Directory::search() { m_core.search_users(m_userSearch.toStdString()); }

QString Directory::selectedServerUsername() const {
    const auto* server = m_core.selected_server();
    return server ? text(server->username.value_or(api::Nullable<std::string>{}).as_optional().value_or(""))
                  : QString();
}

QString Directory::selectedServerTag() const {
    const auto* server = m_core.selected_server();
    const auto tag = server ? server->tag.value_or(api::Nullable<handlers::ServerTag>{}).as_optional() : std::nullopt;
    return tag ? text(tag->text) : QString{};
}

QString Directory::selectedServerTagIcon() const {
    const auto* server = m_core.selected_server();
    const auto tag = server ? server->tag.value_or(api::Nullable<handlers::ServerTag>{}).as_optional() : std::nullopt;
    return tag ? text(tag->icon) : QString{};
}

QString Directory::selectedServerTagColor() const {
    const auto* server = m_core.selected_server();
    const auto tag = server ? server->tag.value_or(api::Nullable<handlers::ServerTag>{}).as_optional() : std::nullopt;
    return tag ? text(tag->color) : QString{};
}

QVariantList Directory::publicServers() const {
    QVariantList rows;
    for (const auto& server : m_core.public_servers())
        rows.append(
            QVariantMap{{"id", static_cast<int>(server.id.value)},
                        {"name", text(server.name)},
                        {"username", text(server.username)},
                        {"description", text(server.description.as_optional().value_or(""))},
                        {"avatarUrl", m_userDirectory->avatarUrl(text(server.avatar_url.as_optional().value_or("")))},
                        {"memberCount", static_cast<int>(server.member_count)}});
    return rows;
}

bool Directory::discoveryBusy() const { return m_core.discovery_busy(); }

QString Directory::discoveryError() const {
    const auto problem = m_core.discovery_problem();
    if (!problem)
        return {};
    if (*problem == Core::Problem::PublicServerUnavailable)
        return tr("This server is now private or no longer exists.");
    if (*problem == Core::Problem::MembershipLimit)
        return tr("The server is full or you have reached your server limit.");
    if (*problem == Core::Problem::SearchServersFailed)
        return tr("Couldn't search servers. Please try again.");
    return tr("Couldn't join this server. Please try again.");
}

void Directory::searchServers(const QString& query) { m_core.search_servers(query.toStdString()); }
void Directory::joinServer(int serverId) { m_core.join_server(handlers::ServerId{serverId}); }

bool Directory::canSetServerUsername(const QString& username) const {
    return m_core.can_set_server_username(username.toStdString());
}

void Directory::setServerUsername(const QString& username) { m_core.set_server_username(username.toStdString()); }

void Directory::setServerAppearanceAccent(const QString& accent) {
    if (!validAppearanceAccent(accent))
        return;
    m_core.set_server_appearance_accent(accent.isEmpty() ? std::nullopt
                                                         : std::optional(accent.toUpper().toStdString()));
}

QString Directory::selectedServerAppearanceAccent() const {
    const auto* server = m_core.selected_server();
    return server ? optionalText(server->appearance_accent) : QString{};
}

bool Directory::canSetServerTag(const QString& text, const QString& icon, const QString& color) const {
    return m_core.can_set_server_tag(text.toStdString(), icon.toStdString(), color.toStdString());
}

void Directory::setServerTag(const QString& text, const QString& icon, const QString& color) {
    m_core.set_server_tag(text.toStdString(), icon.toStdString(), color.toStdString());
}

void Directory::clearServerTag() { m_core.clear_server_tag(); }

QString Directory::selectedServerName() const {
    const auto* server = m_core.selected_server();
    return server ? text(server->name) : QString();
}

QString Directory::selectedServerAvatarUrl() const {
    const auto* server = m_core.selected_server();
    return server ? m_userDirectory->avatarUrl(text(server->avatar_url.as_optional().value_or(std::string())))
                  : QString();
}

QString Directory::selectedServerDescription() const {
    const auto* document = m_core.document();
    return document ? text(document->description.as_optional().value_or(std::string())) : QString();
}

int Directory::systemChannelId() const {
    const auto* document = m_core.document();
    return document ? idOf(document->system_channel_id.value_or(api::Nullable<handlers::ChannelId>{}).as_optional())
                    : -1;
}

int Directory::selectedServerAfkTimeoutMinutes() const {
    const auto* document = m_core.document();
    return document ? document->afk_timeout_minutes.value_or(4320) : 4320;
}

QVariantList Directory::systemChannelOptions() const {
    QVariantList options{QVariantMap{{"id", -1}, {"name", tr("No system messages")}}};
    for (const auto& channel : m_core.channels()) {
        if (channel.kind == handlers::ChannelKind::Text)
            options.append(QVariantMap{{"id", static_cast<int>(channel.id.value)}, {"name", text(channel.name)}});
    }
    return options;
}

int Directory::selectedServerId() const { return idOf(m_core.selection().server); }
int Directory::selectedChannelId() const { return idOf(m_core.selection().channel); }

QString Directory::selectedChannelName() const {
    const auto channel = m_core.selection().channel;
    return channel ? channelName(*channel) : QString{};
}

void Directory::selectServer(int serverId) { selectServer(selectionOf<handlers::ServerId>(serverId)); }

void Directory::selectServerWithoutChannel(int serverId) {
    m_core.select_server(selectionOf<handlers::ServerId>(serverId));
}

void Directory::selectServer(std::optional<handlers::ServerId> server) {
    if (!server || m_core.ended() || server == m_core.selection().server || !m_core.document(*server))
        return m_core.select_server(server);

    // Cached channels are projected synchronously. Publish the member list
    // once the session has also restored its channel selection.
    {
        const QScopedValueRollback selecting(m_selectingCachedServer, server);
        m_core.select_server(server);
        if (m_core.selection().server == server && m_core.document())
            emit cachedServerSelected();
    }
    refreshMembers();
}

bool Directory::selectingCachedServer() const {
    return m_selectingCachedServer.has_value() && m_selectingCachedServer == m_core.selection().server;
}

void Directory::selectAdjacentServer(int step) {
    const std::vector<handlers::ServerId> ids = serverIds();
    if (ids.empty())
        return;
    const auto count = std::ssize(ids);
    const auto selected = m_core.selection().server;
    const auto at = selected ? std::ranges::find(ids, *selected) - ids.begin() : count;
    // Without a selection the first step lands on the first or the last server.
    const auto next = at == count ? (step > 0 ? 0 : count - 1) : ((at + step) % count + count) % count;
    selectServer(ids[static_cast<std::size_t>(next)]);
}

void Directory::selectChannel(int channelId) {
    if (channelEnabled(channelId))
        m_core.select_channel(selectionOf<handlers::ChannelId>(channelId));
}

void Directory::previewServer(int serverId) { m_core.preview_server(selectionOf<handlers::ServerId>(serverId)); }
int Directory::previewServerId() const { return idOf(m_core.preview_server()); }
bool Directory::previewLoading() const { return m_core.preview_loading(); }

QVariantList Directory::previewVoiceChannels() const {
    QVariantList channels;
    for (const auto& channel : m_core.preview_channels()) {
        switch (channel.kind) {
            case handlers::ChannelKind::Voice:
                channels.append(QVariantMap{{"id", static_cast<int>(channel.id.value)}, {"name", text(channel.name)}});
                break;
            case handlers::ChannelKind::Text:
            case handlers::ChannelKind::Space:
            case handlers::ChannelKind::Unknown:
                break;
        }
    }
    return channels;
}

QVariantMap Directory::channelCard(int serverId, int channelId) const {
    const auto* server = m_core.server(handlers::ServerId{serverId});
    if (server == nullptr)
        return {{"member", false},
                {"serverName", QString()},
                {"serverAvatarUrl", QString()},
                {"channelName", QString()},
                {"channelKind", QString()},
                {"members", QVariantList()}};
    auto* channel = m_core.server_channel(server->id, handlers::ChannelId{channelId});
    if (channel && channel->kind == handlers::ChannelKind::Space && !m_spacesEnabled)
        return {{"member", true},
                {"serverName", text(server->name)},
                {"channelName", QString()},
                {"channelKind", QString()},
                {"members", QVariantList()}};
    QString kind;
    if (channel) {
        switch (channel->kind) {
            case handlers::ChannelKind::Voice:
                kind = QStringLiteral("voice");
                break;
            case handlers::ChannelKind::Text:
                kind = QStringLiteral("text");
                break;
            case handlers::ChannelKind::Space:
                kind = QStringLiteral("space");
                break;
            case handlers::ChannelKind::Unknown:
                break;
        }
    }
    // One entry per account: a member may be in the room from several devices.
    QVariantList members;
    QSet<int> listed;
    if (const auto* room = m_rooms->room(handlers::ChannelId{channelId}); room && room->server_id == server->id) {
        for (const auto& peer : room->peers) {
            const int userId = peer.user.id ? static_cast<int>(peer.user.id->value) : -1;
            if (userId >= 0 && listed.contains(userId))
                continue;
            listed.insert(userId);
            const auto shown = m_userDirectory->identity(peer.user, text(peer.id.value));
            members.append(QVariantMap{{"userId", userId}, {"label", shown.label}, {"avatarUrl", shown.avatarUrl}});
        }
    }
    return {
        {"member", true},
        {"serverName", text(server->name)},
        {"serverAvatarUrl", m_userDirectory->avatarUrl(text(server->avatar_url.as_optional().value_or(std::string())))},
        {"channelName", channel ? text(channel->name) : QString()},
        {"channelKind", kind},
        {"members", members},
    };
}

void Directory::loadChannelCard(int serverId) { m_core.load_server(handlers::ServerId{serverId}); }
QVariantMap Directory::inviteCard(const QString& code) const { return m_invites->inviteCard(m_core, code); }
void Directory::loadInviteCard(const QString& code) { m_core.load_invite_card(code.toStdString()); }

std::vector<handlers::ServerId> Directory::serverIds() const {
    std::vector<handlers::ServerId> ids;
    for (const auto& server : m_core.servers()) ids.push_back(server.id);
    return ids;
}

QString Directory::serverName(handlers::ServerId serverId) const {
    const auto* server = m_core.server(serverId);
    return server ? text(server->name) : QString();
}

QString Directory::channelName(handlers::ChannelId channelId) const {
    const auto* channel = m_core.channel(channelId);
    return channel ? text(channel->name) : QString();
}

int Directory::serverTagMaxLength() { return static_cast<int>(handlers::limits::kServerTagText.max_length); }
int Directory::nameMaxLength() { return static_cast<int>(api::kNameMaxLength); }
int Directory::descriptionMaxLength() { return static_cast<int>(api::kDescriptionMaxLength); }

bool Directory::canCreateServer(const QString& name, const QString& description, const QString& username) const {
    return Core::can_create_server(name.toStdString(), description.toStdString(), username.toStdString());
}

bool Directory::canRenameServer(const QString& name) const { return m_core.can_rename_server(name.toStdString()); }

bool Directory::canDescribeServer(const QString& description) const {
    return m_core.can_describe_server(description.toStdString());
}

bool Directory::canCreateChannel(const QString& name) const {
    return canCreateSelectedChannel() && Core::can_create_channel(name.toStdString());
}

bool Directory::canRenameChannel(int channelId, const QString& name) const {
    return canManageChannel(channelId) && m_core.can_rename_channel(handlers::ChannelId{channelId}, name.toStdString());
}

bool Directory::canManageChannel(int channelId) const {
    return channelEnabled(channelId) &&
           m_core.has_permission(handlers::Permission::ManageChannels, handlers::ChannelId{channelId});
}

bool Directory::canDeleteChannel(int channelId) const {
    return channelEnabled(channelId) && m_core.can_delete_channel(handlers::ChannelId{channelId});
}

bool Directory::channelDeleting() const { return m_core.channel_deleting(); }

QString Directory::channelDeleteError() const {
    const auto problem = m_core.channel_delete_problem();
    if (!problem)
        return {};
    switch (*problem) {
        case Core::Problem::DeleteChannelFailed:
            return tr("Failed to delete the channel. Try again.");
        case Core::Problem::ChannelDeleteDenied:
            return tr("You no longer have permission to delete this channel.");
        case Core::Problem::ChannelDeleteRefreshFailed:
            return tr("The channel list could not be refreshed. Reopen the server to reload it.");
        case Core::Problem::UsernameTaken:
        case Core::Problem::SearchServersFailed:
        case Core::Problem::JoinServerFailed:
        case Core::Problem::PublicServerUnavailable:
        case Core::Problem::MembershipLimit:
        case Core::Problem::CreateServerFailed:
        case Core::Problem::CreateChannelFailed:
        case Core::Problem::RenameChannelFailed:
        case Core::Problem::ChannelMediaFailed:
        case Core::Problem::UpdateChannelAppearanceFailed:
        case Core::Problem::InvalidInvite:
        case Core::Problem::ExpiredInvite:
        case Core::Problem::ExhaustedInvite:
        case Core::Problem::UsersFailed:
        case Core::Problem::NotOwner:
        case Core::Problem::SendInviteFailed:
        case Core::Problem::LeaveServerFailed:
        case Core::Problem::DeleteServerFailed:
        case Core::Problem::KickMemberFailed:
        case Core::Problem::KickDenied:
        case Core::Problem::RoleChangeFailed:
        case Core::Problem::RolesDenied:
        case Core::Problem::OverwritesFailed:
        case Core::Problem::InvitesFailed:
        case Core::Problem::CreateInviteFailed:
        case Core::Problem::DeleteInviteFailed:
        case Core::Problem::InviteAppearanceFailed:
        case Core::Problem::InviteLimitReached:
        case Core::Problem::InvitesDenied:
        case Core::Problem::AcceptInviteFailed:
        case Core::Problem::RenameServerFailed:
        case Core::Problem::ServerAvatarFailed:
        case Core::Problem::UpdateServerFailed:
            return {};
    }
    LOG_ERROR() << "[directory] an unknown channel deletion problem" << static_cast<int>(*problem);
    return {};
}

bool Directory::canConnectChannel(int channelId) const {
    if (!channelEnabled(channelId))
        return false;
    return m_core.has_permission(handlers::Permission::Connect, handlers::ChannelId{channelId}) ||
           (!m_core.roles_supported() && m_core.is_voice_channel(handlers::ChannelId{channelId}));
}

bool Directory::canEditChannelOverwrites(int channelId) const {
    return canManageSelectedRoles() && canManageChannel(channelId);
}

bool Directory::canAcceptInvite(const QString& code) const {
    return Core::can_accept_invite(code.toStdString(), m_api->baseUrl().toStdString());
}

void Directory::previewInvite(const QString& input) {
    m_core.preview_invite(input.toStdString(), m_api->baseUrl().toStdString());
}

QVariantMap Directory::invitePreview() const { return m_invites->invitePreview(m_core); }
QString Directory::invitePreviewCode() const { return text(m_core.invite_preview_code()); }
bool Directory::invitePreviewLoading() const { return m_core.invite_preview_loading(); }
QString Directory::invitePreviewError() const { return m_invites->invitePreviewError(m_core); }

void Directory::createServer(const QString& name, const QString& description, const QString& username) {
    m_core.create_server(name.toStdString(), description.toStdString(), username.toStdString());
}

void Directory::renameServer(const QString& name) { m_core.rename_server(name.toStdString()); }
void Directory::describeServer(const QString& description) { m_core.describe_server(description.toStdString()); }

void Directory::setSystemChannel(int channelId) {
    m_core.set_system_channel(selectionOf<handlers::ChannelId>(channelId));
}

void Directory::setServerAfkTimeoutMinutes(int minutes) { m_core.set_afk_timeout_minutes(minutes); }
void Directory::leaveServer(int serverId) { m_core.leave_server(handlers::ServerId{serverId}); }
void Directory::deleteServer(int serverId) { m_core.delete_server(handlers::ServerId{serverId}); }

void Directory::uploadServerAvatarCropped(const QUrl& image, qreal scale, qreal offsetX, qreal offsetY) {
    if (!canEditSelectedServer())
        return;
    const auto selection = m_selectionSerial;
    const auto serial = ++m_avatarUploadSerial;
    const QString name = document_files::path(image).value_or(selectedServerAvatarUrl());
    user_models::cropAvatar(
        image,
        scale,
        offsetX,
        offsetY,
        [this](user_models::AvatarBytes taken) {
            m_core.read_server_avatar(
                [taken = std::move(taken)](const std::string& png) { taken(QByteArray::fromStdString(png)); });
        },
        [self = QPointer<Directory>(this),
         name,
         server = selectedServerId(),
         selection,
         serial,
         file = BrowserAvatarPicker::retain(image)](const user_models::AvatarPng& png) mutable {
            file.reset();
            if (!self || self->m_core.ended() || self->m_selectionSerial != selection ||
                self->m_avatarUploadSerial != serial || self->selectedServerId() != server ||
                !self->canEditSelectedServer())
                return;
            if (!png) {
                self->m_notices->show(user_models::avatarImageErrorText(png.error(), name));
                return;
            }
            self->m_core.set_server_avatar(png->toStdString());
        });
}

void Directory::uploadInviteCover(const QString& code, const QUrl& image) {
    m_invites->uploadCover(m_core, code, image);
}

void Directory::uploadInviteTemplateCover(const QUrl& image) { m_invites->uploadTemplateCover(m_core, image); }

void Directory::removeInviteCover(const QString& code) { m_invites->removeCover(m_core, code); }

void Directory::updateInviteAppearance(const QString& code,
                                       const QString& greeting,
                                       const QString& appearanceAccent,
                                       const QVariantMap& decorations) {
    m_invites->updateAppearance(m_core, code, greeting, appearanceAccent, decorations);
}

QVariantMap Directory::inviteTemplate() const { return m_invites->inviteTemplate(m_core); }
bool Directory::inviteTemplateLoading() const { return m_core.server_invites().template_loading(); }
QString Directory::inviteTemplateError() const { return m_invites->inviteTemplateError(m_core); }
void Directory::loadInviteTemplate() { m_core.server_invites().load_template(); }

void Directory::updateInviteTemplate(const QString& greeting,
                                     const QString& appearanceAccent,
                                     const QVariantMap& decorations) {
    m_invites->updateTemplate(m_core, greeting, appearanceAccent, decorations);
}

void Directory::removeInviteTemplateCover() { m_invites->removeTemplateCover(m_core); }

void Directory::createChannel(const QString& name, const QString& kind) {
    if (!m_spacesEnabled && kind == QStringLiteral("space"))
        return;
    if (const auto channelKind = driscord::api::from_string<handlers::ChannelKind>(kind.toStdString()))
        m_core.create_channel(name.toStdString(), *channelKind);
}

void Directory::renameChannel(int channelId, const QString& name) {
    if (channelEnabled(channelId) && canRenameChannel(channelId, name))
        m_core.rename_channel(handlers::ChannelId{channelId}, name.toStdString());
}

QVariantMap Directory::channelMedia(int channelId) const {
    if (!channelEnabled(channelId))
        return {};
    const auto id = handlers::ChannelId{channelId};
    const auto* channel = m_core.channel(id);
    if (!channel || (channel->kind != handlers::ChannelKind::Voice && channel->kind != handlers::ChannelKind::Space))
        return {};
    const auto media = channel->media ? *channel->media : handlers::ChannelMedia{};
    return channelMediaMap(media);
}

void Directory::setChannelMedia(int channelId, const QVariantMap& media) {
    if (!channelEnabled(channelId) || !canManageChannel(channelId))
        return;
    m_core.set_channel_media(handlers::ChannelId{channelId}, channelMediaFromMap(media));
}

QVariantList Directory::voiceRegionOptions() const {
    QVariantList options;
    const auto& regions = m_core.voice_regions();
    options.reserve(static_cast<qsizetype>(regions.size()));
    for (const auto& value : regions) {
        const auto code = text(value);
        const auto name = country_region::name(code.toUpper());
        options.append(QVariantMap{{QStringLiteral("value"), code},
                                   {QStringLiteral("label"), name.isEmpty() ? code.toUpper() : name}});
    }
    return options;
}

bool Directory::voiceRegionsLoading() const { return m_core.voice_regions_loading(); }
bool Directory::voiceRegionsAvailable() const { return m_core.voice_regions_available(); }
void Directory::loadVoiceRegions() { m_core.load_voice_regions(); }

QString Directory::channelVoiceRegion(int channelId) const {
    return isOrdinaryVoiceChannel(channelId) ? text(m_core.channel_voice_region(handlers::ChannelId{channelId}))
                                             : QString{};
}

bool Directory::isOrdinaryVoiceChannel(int channelId) const {
    return channelEnabled(channelId) && m_core.is_ordinary_voice_channel(handlers::ChannelId{channelId});
}

void Directory::setChannelMediaAndVoiceRegion(int channelId, const QVariantMap& media, const QString& voiceRegion) {
    if (!isOrdinaryVoiceChannel(channelId) || !canManageChannel(channelId))
        return;

    m_core.set_channel_media_and_voice_region(handlers::ChannelId{channelId},
                                              media.isEmpty() ? std::nullopt
                                                              : std::optional(channelMediaFromMap(media)),
                                              voiceRegion.toStdString());
}

void Directory::setServerMediaTemplate(const QVariantMap& media, bool applyToExisting) {
    if (!canEditSelectedServerMediaTemplate() || serverMediaTemplateSaving() ||
        (applyToExisting && !canApplyServerMediaTemplate()))
        return;

    m_core.set_server_media_template(channelMediaFromMap(media), applyToExisting);
}

QString Directory::channelAppearanceAccent(int channelId) const {
    const auto* channel = m_core.channel(handlers::ChannelId{channelId});
    return channel && channelEnabled(channelId) ? optionalText(channel->appearance_accent) : QString{};
}

void Directory::setChannelAppearanceAccent(int channelId, const QString& accent) {
    if (!validAppearanceAccent(accent) || !channelEnabled(channelId))
        return;
    m_core.set_channel_appearance_accent(handlers::ChannelId{channelId},
                                         accent.isEmpty() ? std::nullopt
                                                          : std::optional(accent.toUpper().toStdString()));
}

void Directory::deleteChannel(int channelId) {
    if (channelEnabled(channelId))
        m_core.delete_channel(handlers::ChannelId{channelId});
}

void Directory::acceptInvite(const QString& code) {
    emit inviteAcceptanceStarted();
    m_core.accept_invite(code.toStdString(), m_api->baseUrl().toStdString());
}

void Directory::loadInvites() { m_core.server_invites().load(); }
void Directory::loadOwnInvite() { m_core.server_invites().load_own(); }
void Directory::createInvite() { m_core.server_invites().create(); }
void Directory::deleteInvite(const QString& code) { m_core.server_invites().remove(code.toStdString()); }
bool Directory::canViewSelectedInvites() const { return m_invites->canView(m_core); }
QVariantList Directory::inviteLifetimeOptions() const { return m_invites->lifetimeOptions(); }
QVariantList Directory::inviteTargetOptions() const { return m_invites->targetOptions(m_core); }

bool Directory::canCreateInvite(const QString& lifetime, const QString& maxUses, int targetChannelId) const {
    return m_invites->canCreate(m_core, lifetime, maxUses, targetChannelId);
}

void Directory::createConfiguredInvite(const QString& lifetime,
                                       const QString& maxUses,
                                       int targetChannelId,
                                       const QString& greeting,
                                       const QString& appearanceAccent,
                                       const QVariantMap& decorations) {
    m_invites->createConfigured(m_core, lifetime, maxUses, targetChannelId, greeting, appearanceAccent, decorations);
}

void Directory::cancelUserInvites() { m_core.cancel_user_invites(); }
QVariantMap Directory::ownInvites() const { return m_invites->ownInvites(); }
QVariantMap Directory::allInvites() const { return m_invites->allInvites(); }
QVariantList Directory::invites() const { return m_invites->invites(); }
RecordModel* Directory::inviteModel() const { return m_invites->inviteModel(); }
RecordModel* Directory::ownInviteModel() const { return m_invites->ownInviteModel(); }
void Directory::showInvites() { m_invites->refresh(m_core); }
bool Directory::inviteBusy() const { return m_core.server_invites().pending(); }
QString Directory::createdInviteCode() const { return text(m_core.server_invites().created_code()); }

QString Directory::ownInviteCode() const {
    const auto& invite = m_core.server_invites().own();
    return invite ? text(invite->code) : QString();
}

bool Directory::ownInviteLoading() const { return m_core.server_invites().own_loading(); }
bool Directory::ownInviteKnown() const { return m_core.server_invites().own_known(); }
QString Directory::ownInviteError() const { return m_invites->ownInviteError(m_core); }
QString Directory::inviteError() const { return m_invites->inviteError(m_core); }
QString Directory::inviteLink(const QString& code) const { return m_invites->inviteLink(m_core, code); }

QString Directory::channelLink(handlers::ServerId server, handlers::ChannelId channel) const {
    auto origin = m_api->baseUrl();
    while (origin.endsWith(QLatin1Char('/'))) origin.chop(1);
    return origin + QStringLiteral("/servers/%1/channels/%2").arg(server.value).arg(channel.value);
}

void Directory::copyInviteCode(const QString& code) const { m_invites->copyInviteCode(code); }
void Directory::copyInviteLink(const QString& code) const { m_invites->copyInviteLink(m_core, code); }

void Directory::retranslate() {
    emit translationsChanged();
    emit systemChannelOptionsChanged();
    emit inviteTargetOptionsChanged();
    showInvites();
}

RecordModel* Directory::servers() const { return m_serversModel; }

QVariantList Directory::serverTagOptions() const {
    QVariantList options;
    for (int at = 0; at < m_serversModel->count(); ++at) {
        const auto server = m_serversModel->get(at);
        if (!server.value(QStringLiteral("serverTag")).toString().isEmpty())
            options.append(server);
    }
    return options;
}

const QList<VoiceChannels::Channel>& Directory::voiceChannels() const { return m_voiceChannels; }
const QList<TextChannel>& Directory::textChannels() const { return m_textChannels; }
const QList<TextChannel>& Directory::messageChannels() const { return m_messageChannels; }
QVariantList Directory::users() const { return m_users; }
QVariantList Directory::members() const { return m_members->members(); }
QVariantList Directory::serverMembers() const { return m_members->serverMembers(m_core); }
RecordModel* Directory::memberModel() const { return m_members->model(); }
int Directory::memberCount() const { return m_members->memberCount(); }
int Directory::voiceMemberCount() const { return m_members->voiceMemberCount(); }
void Directory::refreshMembers() { m_members->refresh(m_core, selectingCachedServer()); }
void Directory::scheduleMembersRefresh() { m_members->scheduleRefresh(m_core.ended()); }
bool Directory::membersLoading() const { return m_members->membersLoading(m_core); }
QString Directory::userSearch() const { return m_userSearch; }
bool Directory::usersSearched() const { return m_core.searched(); }
bool Directory::canManageSelectedServer() const { return m_core.can_manage_selected_server(); }
bool Directory::canEditSelectedServer() const { return m_core.has_permission(handlers::Permission::ManageServer); }

QVariantMap Directory::selectedServerMediaTemplate() const {
    const auto media = m_core.selected_server_media_template();
    return media ? channelMediaMap(*media) : QVariantMap{};
}

bool Directory::serverMediaTemplateSaving() const { return m_core.server_media_template_saving(); }
bool Directory::canEditSelectedServerMediaTemplate() const { return m_core.can_edit_server_media_template(); }
bool Directory::canApplyServerMediaTemplate() const { return m_core.can_apply_server_media_template(); }
bool Directory::canCreateSelectedChannel() const { return m_core.has_permission(handlers::Permission::ManageChannels); }
bool Directory::canInviteSelectedUsers() const { return canCreateSelectedInvite(); }
bool Directory::canCreateSelectedInvite() const { return m_core.has_permission(handlers::Permission::CreateInvite); }
bool Directory::canManageSelectedInvites() const { return m_core.has_permission(handlers::Permission::ManageInvites); }
bool Directory::selectedServerRolesEnabled() const { return m_core.roles_enabled(); }

int Directory::selectedServerOwnerId() const {
    const auto* document = m_core.document();
    return document && document->owner_id ? static_cast<int>(document->owner_id->value) : 0;
}

bool Directory::isSelectedServerOwner() const { return m_core.is_owner(); }
bool Directory::canManageSelectedRoles() const { return m_core.can_manage_roles(); }

bool Directory::canEditSelectedChannelOverwrites() const {
    const auto channel = m_core.selection().channel;
    return channel && canEditChannelOverwrites(static_cast<int>(channel->value));
}

bool Directory::roleSaving() const { return m_core.role_pending(); }
bool Directory::roleReordering() const { return m_core.role_reordering(); }

QString Directory::roleError() const {
    if (!m_roleInputError.isEmpty())
        return m_roleInputError;
    const auto problem = m_core.role_problem();
    if (!problem)
        return {};
    switch (*problem) {
        case Core::Problem::RolesDenied:
            return tr("Your permissions or role hierarchy no longer allow this change.");
        case Core::Problem::OverwritesFailed:
            return tr("Failed to load channel permissions.");
        case Core::Problem::RoleChangeFailed:
            return tr("Failed to change server roles.");
        case Core::Problem::UsernameTaken:
        case Core::Problem::SearchServersFailed:
        case Core::Problem::JoinServerFailed:
        case Core::Problem::PublicServerUnavailable:
        case Core::Problem::MembershipLimit:
        case Core::Problem::CreateServerFailed:
        case Core::Problem::CreateChannelFailed:
        case Core::Problem::RenameChannelFailed:
        case Core::Problem::ChannelMediaFailed:
        case Core::Problem::UpdateChannelAppearanceFailed:
        case Core::Problem::RenameServerFailed:
        case Core::Problem::ServerAvatarFailed:
        case Core::Problem::UpdateServerFailed:
        case Core::Problem::DeleteChannelFailed:
        case Core::Problem::ChannelDeleteDenied:
        case Core::Problem::ChannelDeleteRefreshFailed:
        case Core::Problem::InvalidInvite:
        case Core::Problem::ExpiredInvite:
        case Core::Problem::ExhaustedInvite:
        case Core::Problem::AcceptInviteFailed:
        case Core::Problem::InvitesFailed:
        case Core::Problem::CreateInviteFailed:
        case Core::Problem::DeleteInviteFailed:
        case Core::Problem::InviteAppearanceFailed:
        case Core::Problem::InviteLimitReached:
        case Core::Problem::InvitesDenied:
        case Core::Problem::UsersFailed:
        case Core::Problem::NotOwner:
        case Core::Problem::SendInviteFailed:
        case Core::Problem::LeaveServerFailed:
        case Core::Problem::DeleteServerFailed:
        case Core::Problem::KickMemberFailed:
        case Core::Problem::KickDenied:
            return {};
    }
    LOG_ERROR() << "[directory] an unknown role problem" << static_cast<int>(*problem);
    return {};
}

bool Directory::memberKicking() const { return m_core.member_kicking(); }

QString Directory::kickError() const {
    const auto problem = m_core.kick_problem();
    if (!problem)
        return {};
    switch (*problem) {
        case Core::Problem::KickDenied:
            return tr("Your permissions or role hierarchy no longer allow kicking this member.");
        case Core::Problem::KickMemberFailed:
            return tr("Failed to kick the member. Please try again.");
        case Core::Problem::UsernameTaken:
        case Core::Problem::SearchServersFailed:
        case Core::Problem::JoinServerFailed:
        case Core::Problem::PublicServerUnavailable:
        case Core::Problem::MembershipLimit:
        case Core::Problem::CreateServerFailed:
        case Core::Problem::CreateChannelFailed:
        case Core::Problem::RenameChannelFailed:
        case Core::Problem::ChannelMediaFailed:
        case Core::Problem::UpdateChannelAppearanceFailed:
        case Core::Problem::RenameServerFailed:
        case Core::Problem::ServerAvatarFailed:
        case Core::Problem::UpdateServerFailed:
        case Core::Problem::DeleteChannelFailed:
        case Core::Problem::ChannelDeleteDenied:
        case Core::Problem::ChannelDeleteRefreshFailed:
        case Core::Problem::InvalidInvite:
        case Core::Problem::ExpiredInvite:
        case Core::Problem::ExhaustedInvite:
        case Core::Problem::AcceptInviteFailed:
        case Core::Problem::InvitesFailed:
        case Core::Problem::CreateInviteFailed:
        case Core::Problem::DeleteInviteFailed:
        case Core::Problem::InviteAppearanceFailed:
        case Core::Problem::InviteLimitReached:
        case Core::Problem::InvitesDenied:
        case Core::Problem::UsersFailed:
        case Core::Problem::NotOwner:
        case Core::Problem::SendInviteFailed:
        case Core::Problem::LeaveServerFailed:
        case Core::Problem::DeleteServerFailed:
        case Core::Problem::RoleChangeFailed:
        case Core::Problem::RolesDenied:
        case Core::Problem::OverwritesFailed:
            return {};
    }
    LOG_ERROR() << "[directory] an unknown kick problem" << static_cast<int>(*problem);
    return {};
}

void Directory::kickMember(int userId) { m_core.kick_member(handlers::UserId{userId}); }

QVariantList Directory::roles() const {
    QVariantList records;
    const auto roles = DirectoryMembers::orderedRoles(m_core.document());
    for (const auto* role : roles) {
        auto record = DirectoryMembers::roleRecord(*role);
        const bool editable = canManageSelectedRoles() && m_core.can_edit_role(role->id);
        record.insert(QStringLiteral("canEdit"), editable);
        record.insert(QStringLiteral("canDelete"), editable && !role->is_everyone);
        record.insert(QStringLiteral("canMoveUp"), m_core.can_move_role(role->id, 1));
        record.insert(QStringLiteral("canMoveDown"), m_core.can_move_role(role->id, -1));
        records.append(record);
    }
    return records;
}

RecordModel* Directory::roleModel() const { return m_rolesModel; }
void Directory::showRoles() { m_rolesModel->setRecords(roles()); }
bool Directory::spacesEnabled() const { return m_spacesEnabled; }

QVariantMap Directory::normalServerActivity() const {
    QVariantMap result;
    if (!m_rooms)
        return result;
    std::vector<handlers::ChannelId> channels;
    for (const auto& server : m_core.servers()) {
        const auto* document = m_core.document(server.id);
        if (!document)
            continue;
        for (const auto& channel : document->channels) {
            if (channel.kind == handlers::ChannelKind::Voice)
                channels.push_back(channel.id);
        }
    }
    for (const auto& [server, activity] : m_rooms->server_activity(std::span<const handlers::ChannelId>{channels}))
        result.insert(QString::number(server.value),
                      activity == driscord::presence::Rooms::Activity::Stream ? QStringLiteral("stream")
                                                                              : QStringLiteral("voice"));
    return result;
}

bool Directory::channelEnabled(int channelId) const {
    const auto* channel = m_core.channel(handlers::ChannelId{channelId});
    return m_spacesEnabled || !channel || channel->kind != handlers::ChannelKind::Space;
}

QVariantList Directory::buildSpaceChannels() const {
    QVariantList records;
    if (!m_spacesEnabled)
        return records;
    for (const auto& channel : m_core.channels())
        if (channel.kind == handlers::ChannelKind::Space &&
            m_core.has_permission(handlers::Permission::ViewChannel, channel.id))
            records.append(QVariantMap{{"id", static_cast<int>(channel.id.value)},
                                       {"name", text(channel.name)},
                                       {"selected", selectedChannelId() == channel.id.value}});
    return records;
}

QVariantList Directory::spaceChannels() const { return m_spaceChannels; }

void Directory::syncSpaceChannels() {
    QVariantList next = buildSpaceChannels();
    if (next == m_spaceChannels)
        return;
    m_spaceChannels = std::move(next);
    emit spaceChannelsChanged();
}

void Directory::syncCanEditSelectedSpace() {
    const bool next = canEditSelectedSpace();
    if (next == m_canEditSelectedSpace)
        return;
    m_canEditSelectedSpace = next;
    emit canEditSelectedSpaceChanged();
}

void Directory::syncCanEditSelectedChannelOverwrites() {
    const bool next = canEditSelectedChannelOverwrites();
    if (next == m_canEditSelectedChannelOverwrites)
        return;
    m_canEditSelectedChannelOverwrites = next;
    emit canEditSelectedChannelOverwritesChanged();
}

bool Directory::canEditSelectedSpace() const {
    const auto channel = m_core.selection().channel;
    const auto* selected = channel ? m_core.channel(*channel) : nullptr;
    return m_spacesEnabled && selected && selected->kind == handlers::ChannelKind::Space &&
           m_core.has_permission(handlers::Permission::EditSpaces, *channel);
}

QVariantList Directory::permissionOptions() const {
    struct Option {
        handlers::Permission permission;
        const char* label;
        const char* description;
        bool channel;
    };
    static constexpr std::array options{
        Option{handlers::Permission::ViewChannel,
               QT_TR_NOOP("View channels"),
               QT_TR_NOOP("See channels and their members."),
               true},
        Option{handlers::Permission::Connect,
               QT_TR_NOOP("Connect"),
               QT_TR_NOOP("Join and listen to voice channels."),
               true},
        Option{handlers::Permission::Speak,
               QT_TR_NOOP("Speak"),
               QT_TR_NOOP("Publish microphone audio in voice channels."),
               true},
        Option{handlers::Permission::Video,
               QT_TR_NOOP("Video"),
               QT_TR_NOOP("Publish a camera in voice channels."),
               true},
        Option{handlers::Permission::Stream,
               QT_TR_NOOP("Stream"),
               QT_TR_NOOP("Share a screen and its system audio."),
               true},
        Option{handlers::Permission::ManageSpaceRooms,
               QT_TR_NOOP("Manage Space rooms"),
               QT_TR_NOOP("Create, customize and remove rooms and their voice conversations."),
               false},
        Option{handlers::Permission::EditSpaces,
               QT_TR_NOOP("Edit Spaces"),
               QT_TR_NOOP("Change Space terrain, furniture and layout."),
               false},
        Option{handlers::Permission::SendMessages,
               QT_TR_NOOP("Send Messages"),
               QT_TR_NOOP("Write messages in text channels."),
               true},
        Option{handlers::Permission::AttachFiles,
               QT_TR_NOOP("Attach Files"),
               QT_TR_NOOP("Add files to messages. Needs Send Messages."),
               true},
        Option{handlers::Permission::ManageMessages,
               QT_TR_NOOP("Manage Messages"),
               QT_TR_NOOP("Delete other members' messages in text channels."),
               true},
        Option{handlers::Permission::CreateInvite,
               QT_TR_NOOP("Create invites"),
               QT_TR_NOOP("Create server invitations."),
               false},
        Option{handlers::Permission::ManageInvites,
               QT_TR_NOOP("Manage invites"),
               QT_TR_NOOP("View and revoke server invitations."),
               false},
        Option{handlers::Permission::ManageChannels,
               QT_TR_NOOP("Manage channels"),
               QT_TR_NOOP("Create, edit, reorder and delete channels."),
               true},
        Option{handlers::Permission::ManageServer,
               QT_TR_NOOP("Manage server"),
               QT_TR_NOOP("Change the server name, description and avatar."),
               false},
        Option{handlers::Permission::ManageRoles,
               QT_TR_NOOP("Manage roles"),
               QT_TR_NOOP("Edit and assign roles below your highest role."),
               false},
        Option{handlers::Permission::AddMembers,
               QT_TR_NOOP("Add members"),
               QT_TR_NOOP("Add registered users directly to the server."),
               false},
        Option{handlers::Permission::KickMembers,
               QT_TR_NOOP("Kick members"),
               QT_TR_NOOP("Remove members below your highest role from the server."),
               false},
        Option{handlers::Permission::Administrator,
               QT_TR_NOOP("Administrator"),
               QT_TR_NOOP("Bypass channel overrides. Role hierarchy still applies."),
               false},
    };
    QVariantList records;
    for (const auto& option : options) {
        if (!m_spacesEnabled && (option.permission == handlers::Permission::EditSpaces ||
                                 option.permission == handlers::Permission::ManageSpaceRooms))
            continue;
        records.append(QVariantMap{{"id", text(handlers::to_string(option.permission))},
                                   {"label", tr(option.label)},
                                   {"description", tr(option.description)},
                                   {"sourceLabel", QString::fromUtf8(option.label)},
                                   {"sourceDescription", QString::fromUtf8(option.description)},
                                   {"translationContext", QStringLiteral("Directory")},
                                   {"channel", option.channel},
                                   {"grantable", m_core.has_permission(option.permission)}});
    }
    return records;
}

QVariantMap Directory::memberProfile(int userId) const {
    if (userId > 0 && !m_watchedProfiles.contains(userId)) {
        constexpr qsizetype kMaxWatchedProfiles = 64;
        while (m_watchedProfiles.size() >= kMaxWatchedProfiles && !m_watchedProfileOrder.empty()) {
            m_watchedProfiles.remove(m_watchedProfileOrder.front());
            m_watchedProfileOrder.pop_front();
        }
        m_watchedProfiles.insert(userId);
        m_watchedProfileOrder.push_back(userId);
    }
    return m_members->memberProfile(m_core, userId);
}

QVariantList Directory::overwriteTargets(int channelId) const {
    QVariantList records;
    const auto* document = m_core.document();
    if (!document || !m_core.roles_supported() || !m_core.channel(handlers::ChannelId{channelId}))
        return records;

    const handlers::ChannelId channel{channelId};
    const bool canEditChannel = canEditChannelOverwrites(channelId);
    const auto roles = DirectoryMembers::orderedRoles(document);
    records.reserve(static_cast<qsizetype>(roles.size() + document->members.size()));

    for (const auto* role : roles) {
        records.append(QVariantMap{{"targetType", QStringLiteral("role")},
                                   {"targetId", static_cast<int>(role->id.value)},
                                   {"label", text(role->name)},
                                   {"color", role->color ? text(*role->color) : QString{}},
                                   {"canEdit", canEditChannel && m_core.can_edit_overwrite(channel, role->id, {})}});
    }

    for (const auto& member : document->members) {
        if (!member.user.id)
            continue;
        const auto& profile =
            driscord::directory::newest_profile(member.user, m_userDirectory->cache().find(*member.user.id));
        const auto shown = m_userDirectory->shown(profile);
        records.append(
            QVariantMap{{"targetType", QStringLiteral("member")},
                        {"targetId", static_cast<int>(member.user.id->value)},
                        {"label", shown.value(QStringLiteral("displayName"))},
                        {"color", QString{}},
                        {"canEdit", canEditChannel && m_core.can_edit_overwrite(channel, {}, *member.user.id)}});
    }
    return records;
}

int Directory::channelOverwritesChannelId() const {
    if (!m_core.channel_overwrites() || !m_core.overwrite_channel())
        return -1;
    return static_cast<int>(m_core.overwrite_channel()->value);
}

QVariantList Directory::channelOverwrites() const {
    QVariantList records;
    if (!m_core.channel_overwrites() || !m_core.overwrite_channel())
        return records;

    const auto& overwrites = *m_core.channel_overwrites();
    const auto targets = overwriteTargets(static_cast<int>(m_core.overwrite_channel()->value));
    QHash<int, QVariantMap> roleTargets;
    QHash<int, QVariantMap> memberTargets;
    for (const auto& value : targets) {
        auto target = value.toMap();
        const auto type = target.value(QStringLiteral("targetType")).toString();
        const int id = target.value(QStringLiteral("targetId")).toInt();
        if (type == QStringLiteral("role"))
            roleTargets.insert(id, std::move(target));
        else if (type == QStringLiteral("member"))
            memberTargets.insert(id, std::move(target));
    }

    const auto add = [&records](const QHash<int, QVariantMap>& lookup, int id, const auto& overwrite) {
        const auto found = lookup.constFind(id);
        if (found == lookup.cend())
            return;
        auto record = found.value();
        record.insert(QStringLiteral("allow"), DirectoryMembers::permissionNames(overwrite.allow));
        record.insert(QStringLiteral("deny"), DirectoryMembers::permissionNames(overwrite.deny));
        records.append(std::move(record));
    };

    records.reserve(static_cast<qsizetype>(overwrites.roles.size() + overwrites.members.size()));
    for (const auto& overwrite : overwrites.roles)
        add(roleTargets, static_cast<int>(overwrite.role_id.value), overwrite);
    for (const auto& overwrite : overwrites.members)
        add(memberTargets, static_cast<int>(overwrite.user_id.value), overwrite);
    return records;
}

void Directory::createRole(const QString& name, const QString& color, bool hoist, const QVariantList& permissions) {
    const auto values = permissionValues(permissions);
    if (!values || !validRoleColor(color)) {
        m_roleInputError = tr("Use supported permissions and a colour in #RRGGBB format.");
        emit rolesChanged();
        return;
    }
    m_roleInputError.clear();
    m_core.create_role(
        {.name = name.trimmed().toStdString(), .color = roleColor(color), .hoist = hoist, .permissions = *values});
}

void Directory::updateRole(int roleId,
                           const QString& name,
                           const QString& color,
                           bool hoist,
                           const QVariantList& permissions) {
    const auto values = permissionValues(permissions);
    if (!values || !validRoleColor(color)) {
        m_roleInputError = tr("Use supported permissions and a colour in #RRGGBB format.");
        emit rolesChanged();
        return;
    }
    m_roleInputError.clear();
    m_core.update_role(
        handlers::RoleId{roleId},
        {.name = name.trimmed().toStdString(), .color = roleColor(color), .hoist = hoist, .permissions = *values});
}

void Directory::deleteRole(int roleId) {
    m_roleInputError.clear();
    m_core.delete_role(handlers::RoleId{roleId});
}

void Directory::moveRole(int roleId, int direction) {
    m_roleInputError.clear();
    m_core.move_role(handlers::RoleId{roleId}, direction);
}

bool Directory::canMoveRoleTo(int roleId, int targetRoleId, bool before) const {
    return m_core.can_move_role_to(handlers::RoleId{roleId}, handlers::RoleId{targetRoleId}, before);
}

void Directory::moveRoleTo(int roleId, int targetRoleId, bool before) {
    m_roleInputError.clear();
    m_core.move_role_to(handlers::RoleId{roleId}, handlers::RoleId{targetRoleId}, before);
}

void Directory::setMemberRole(int userId, int roleId, bool assigned) {
    m_roleInputError.clear();
    m_core.set_member_role(handlers::UserId{userId}, handlers::RoleId{roleId}, assigned);
}

void Directory::loadChannelOverwrites(int channelId) {
    if (!channelEnabled(channelId))
        return;
    m_roleInputError.clear();
    m_core.load_channel_overwrites(handlers::ChannelId{channelId});
}

uint Directory::setChannelOverwrite(int channelId,
                                    const QString& targetType,
                                    int targetId,
                                    const QVariantList& allow,
                                    const QVariantList& deny) {
    if (roleSaving() || !channelEnabled(channelId) || m_core.overwrite_channel() != handlers::ChannelId{channelId})
        return 0;
    const auto allowed = permissionValues(allow);
    const auto denied = permissionValues(deny);
    if (!allowed || !denied) {
        m_roleInputError = tr("Use supported channel permissions.");
        emit rolesChanged();
        return 0;
    }
    m_roleInputError.clear();
    const handlers::ChannelOverwriteUpdate body{.allow = *allowed, .deny = *denied};
    if (targetType == QStringLiteral("role"))
        return static_cast<uint>(
            m_core.set_channel_overwrite(handlers::ChannelId{channelId}, handlers::RoleId{targetId}, body));
    if (targetType == QStringLiteral("member"))
        return static_cast<uint>(
            m_core.set_channel_overwrite(handlers::ChannelId{channelId}, handlers::UserId{targetId}, body));
    return 0;
}

uint Directory::deleteChannelOverwrite(int channelId, const QString& targetType, int targetId) {
    if (roleSaving() || !channelEnabled(channelId) || m_core.overwrite_channel() != handlers::ChannelId{channelId})
        return 0;
    m_roleInputError.clear();
    if (targetType == QStringLiteral("role"))
        return static_cast<uint>(
            m_core.delete_channel_overwrite(handlers::ChannelId{channelId}, handlers::RoleId{targetId}));
    if (targetType == QStringLiteral("member"))
        return static_cast<uint>(
            m_core.delete_channel_overwrite(handlers::ChannelId{channelId}, handlers::UserId{targetId}));
    return 0;
}

QVariantMap Directory::activationPreview() const {
    const auto* document = m_core.document();
    return document && document->id == m_activationServer && document->version == m_activationVersion &&
                   m_core.is_owner() && !m_core.roles_enabled()
               ? m_activationPreview
               : QVariantMap{};
}

void Directory::previewRoleActivation() {
    const auto* document = m_core.document();
    if (!document || !m_core.roles_supported() || !m_core.is_owner() || m_core.roles_enabled())
        return;
    QVariantList permissions;
    for (const auto* role : DirectoryMembers::orderedRoles(document)) {
        if (role->is_everyone)
            permissions = DirectoryMembers::permissionNames(role->permissions);
    }
    const int affected = static_cast<int>(document->members.size()) - 1;
    m_activationServer = document->id;
    m_activationVersion = document->version;
    m_activationPreview = {
        {"everyonePermissions", permissions},
        {"affectedMembers", std::max(affected, 0)},
        {"summary",
         tr("Role permissions and channel overrides will apply to %1 members. The owner keeps full control.")
             .arg(std::max(affected, 0))},
    };
    emit rolesChanged();
}

void Directory::activateRoles() {
    if (!activationPreview().isEmpty()) {
        m_roleInputError.clear();
        m_core.activate_roles();
    }
}

void Directory::transferOwnership(int userId) {
    m_roleInputError.clear();
    m_core.transfer_ownership(handlers::UserId{userId});
}

void Directory::inviteUser(int userId) { m_core.invite_user(handlers::UserId{userId}, m_api->baseUrl().toStdString()); }

Directory::Core& Directory::core() { return m_core; }

void Directory::setSubscriber(Subscriber subscriber) { m_subscriber = std::move(subscriber); }
