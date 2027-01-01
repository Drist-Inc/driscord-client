#include "data/Messages.h"

#include "api/ApiClient.h"
#include "api/directory/directory.hpp"
#include "api/gifs/provider.hpp"
#include "api/messages/text.hpp"
#include "app/Notices.h"
#include "app/Timers.h"
#include "data/AttachmentCache.h"
#include "data/GifSearch.h"
#include "data/UserDirectory.h"
#include "storage/DocumentFiles.h"
#include "utils/log.hpp"

#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace {
    namespace messages = driscord::messages;
    namespace message_config = driscord::message_config;
    namespace gifs = driscord::gifs;

    QString mutedKey(handlers::UserId self) { return QStringLiteral("messages/%1/mutedDirects").arg(self.value); }
    QString mutedGroupsKey(handlers::UserId self) { return QStringLiteral("messages/%1/mutedGroups").arg(self.value); }
    QString notificationsKey(handlers::UserId self) {
        return QStringLiteral("messages/%1/notifications").arg(self.value);
    }
    QString clearedGroupsKey(handlers::UserId self) {
        return QStringLiteral("messages/%1/clearedGroups").arg(self.value);
    }

    handlers::MessageLocation messageLocation(const QVariantMap& record) {
        handlers::MessageLocation location;
        if (record.contains(QStringLiteral("serverId")))
            location.server_id = handlers::ServerId{record.value(QStringLiteral("serverId")).toLongLong()};
        if (record.contains(QStringLiteral("channelId")))
            location.channel_id = handlers::ChannelId{record.value(QStringLiteral("channelId")).toLongLong()};
        if (record.contains(QStringLiteral("userId")))
            location.user_id = handlers::UserId{record.value(QStringLiteral("userId")).toLongLong()};
        if (record.contains(QStringLiteral("conversationId")))
            location.conversation_id =
                handlers::ConversationId{record.value(QStringLiteral("conversationId")).toLongLong()};
        return location;
    }

    QVariantMap locationRecord(const handlers::MessageLocation& location) {
        QVariantMap record;
        if (location.server_id)
            record.insert(QStringLiteral("serverId"), qlonglong(location.server_id->value));
        if (location.channel_id)
            record.insert(QStringLiteral("channelId"), qlonglong(location.channel_id->value));
        if (location.user_id)
            record.insert(QStringLiteral("userId"), qlonglong(location.user_id->value));
        if (location.conversation_id)
            record.insert(QStringLiteral("conversationId"), qlonglong(location.conversation_id->value));
        return record;
    }

    std::vector<handlers::UserId> userIds(const QVariantList& values) {
        std::vector<handlers::UserId> ids;
        for (const auto& value : values) {
            const handlers::UserId id{value.toLongLong()};
            if (id.value > 0 && std::ranges::find(ids, id) == ids.end())
                ids.push_back(id);
        }
        return ids;
    }

    QString text(const std::string& value) { return QString::fromStdString(value); }

    bool composerAllowsAttachments(const Messages& messages) {
        const auto state = messages.composer();
        return messages.composing() != Messages::Composing::Edit &&
               (state == Messages::Composer::Ready || state == Messages::Composer::Refused);
    }
} // namespace

Messages::Messages(ApiClient* api,
                   Notices* notices,
                   UserDirectory* users,
                   handlers::UserId self,
                   QObject* parent,
                   qint64 cacheBytes)
    : QObject(parent)
    , m_api(api)
    , m_notices(notices)
    , m_users(users)
    , m_self(self)
    , m_cache(new AttachmentCache(
          QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
              .absoluteFilePath(QStringLiteral("attachments")),
          cacheBytes,
          [this](handlers::AttachmentId attachment, bool preview) { m_core.fetch(attachment, preview); },
          [this](handlers::GifId gif, bool preview) { m_core.fetch_gif(gif, preview); },
          this))
    , m_timeline(
          self,
          m_cache,
          [this](handlers::UserId id) { return user(id); },
          [this] { return currentMentionUsers(); },
          [this] { return currentMentionRoles(); },
          [this] {
              const auto* channel = openChannel();
              return std::pair{channel != nullptr, channel != nullptr && channel->canManage};
          },
          [this] { return m_api->baseUrl().toStdString(); },
          this)
    , m_media(new MessageMedia(api, notices, m_cache, this))
    , m_conversations(new RecordModel({"id",
                                       "groupId",
                                       "savedMessages",
                                       "lastMessageId",
                                       "preview",
                                       "author",
                                       "timestamp",
                                       "displayName",
                                       "username",
                                       "avatarUrl",
                                       "status",
                                       "unread",
                                       "muted",
                                       "selected",
                                       "serverTag",
                                       "serverTagIcon",
                                       "serverTagColor",
                                       "serverTagServerName"},
                                      this))
    , m_textChannels(
          new RecordModel({"id", "name", "unread", "selected", "lastMessageId", "preview", "author", "timestamp"},
                          this))
    , m_blockedUsers(new RecordModel({"id", "displayName", "username", "avatarUrl"}, this))
    , m_gifs(new RecordModel({"id", "kind", "bytes", "width", "height", "preview", "source", "progress"}, this))
    , m_gifSearch(new GifSearch(GifSearch::systemLocale(), api, this))
    , m_emoji(new Emoji(this))
    , m_refresh(new QTimer(this))
    , m_gifRows(new QTimer(this))
    , m_core(self, handlers::RestApi{*api}, ports(), listener()) {
    m_notificationModes = QSettings().value(notificationsKey(m_self)).toMap();
    m_autoPlayMedia = QSettings().value(QStringLiteral("messages/autoPlayMedia"), false).toBool();
    connect(this, &Messages::placeChanged, this, &Messages::notificationModeChanged);
    m_refresh->setSingleShot(true);
    m_refresh->setInterval(0);
    connect(m_refresh, &QTimer::timeout, this, [this] {
        const auto dirty = std::exchange(m_refreshDirty, {});
        if (m_core.ended())
            return;
        if (dirty.messages)
            showMessages();
        if (dirty.conversations)
            showConversations();
        if (dirty.textChannels)
            showTextChannels();
        if (dirty.reads)
            emit readsChanged();
        if (dirty.blocks)
            showBlocks();
        if (dirty.discovery)
            emit discoveryChanged();
        if (dirty.typing)
            emit typingChanged();
        if (dirty.threadRoot && m_core.thread_root())
            emit conversationChanged();
    });
    m_gifRows->setSingleShot(true);
    m_gifRows->setInterval(50);
    connect(m_gifRows, &QTimer::timeout, this, &Messages::updateGifRows);
    for (const auto& id : QSettings().value(mutedKey(m_self)).toList())
        m_core.mute(handlers::UserId{id.toLongLong()}, true);
    for (const auto& id : QSettings().value(mutedGroupsKey(m_self)).toList())
        m_core.mute(handlers::ConversationId{id.toLongLong()}, true);
    std::map<handlers::ConversationId, std::int64_t> cleared;
    const auto savedCleared = QSettings().value(clearedGroupsKey(m_self)).toMap();
    for (auto at = savedCleared.cbegin(); at != savedCleared.cend(); ++at) {
        const auto id = at.key().toLongLong();
        const auto cutoff = at.value().toLongLong();
        if (id > 0 && cutoff > 0)
            cleared.emplace(handlers::ConversationId{id}, cutoff);
    }
    m_core.cleared_groups(std::move(cleared));
    connect(m_api, &ApiClient::languageChanged, this, [this] {
        m_timeline.clearCache();
        m_refreshDirty = {
            .messages = true,
            .conversations = true,
            .textChannels = true,
            .reads = true,
            .blocks = true,
            .discovery = true,
            .typing = true,
            .threadRoot = true,
        };
        if (!m_core.ended())
            m_refresh->start();
    });
    connect(m_users, &UserDirectory::changed, this, [this](qint64 id) {
        const handlers::UserId userId{id};
        const bool inOpenGroup =
            openGroup() && std::ranges::find(openGroup()->user_ids, userId) != openGroup()->user_ids.end();
        const bool inAnyGroup = inOpenGroup || std::ranges::any_of(m_core.groups(), [userId](const auto& group) {
                                    return std::ranges::find(group.user_ids, userId) != group.user_ids.end();
                                });
        const bool inMentionUsers =
            std::ranges::any_of(m_mentionUsers, [userId](const auto& user) { return user.id == userId; });
        const bool inOpenDirect = m_core.open_peer() == userId;
        if (inOpenDirect || inOpenGroup) {
            emit placeChanged();
            emit mentionsChanged();
        }
        const bool timelineAffected = m_timeline.invalidateUser(userId, inAnyGroup || inMentionUsers);
        markUserDirty(userId, timelineAffected);
    });
    m_cache->trim();
    showConversations();
}

Messages::~Messages() { shutdown(false); }

bool Messages::autoPlayMedia() const { return m_autoPlayMedia; }

void Messages::setAutoPlayMedia(bool enabled) {
    if (m_autoPlayMedia == enabled)
        return;

    m_autoPlayMedia = enabled;
    QSettings().setValue(QStringLiteral("messages/autoPlayMedia"), enabled);
    emit autoPlayMediaChanged();
}

Messages::Core::Ports Messages::ports() {
    return {
        .now = Core::Clock::now,
        .wake = [this](Core::Clock::time_point at,
                       std::function<void()> wake) { scheduleAt<Core::Clock>(this, at, std::move(wake)); },
        .cache_path = [this](handlers::AttachmentId attachment,
                             bool preview) { return m_cache->attachmentPath(attachment, preview).toStdString(); },
        .cached = [](const std::string& path) { return QFile::exists(text(path)); },
        .gif_cache_path = [this](handlers::GifId gif,
                                 bool preview) { return m_cache->gifPath(gif, preview).toStdString(); },
    };
}

Messages::Core::Listener Messages::listener() {
    return {
        .conversation =
            [this] {
                if (m_destroying)
                    return;
                m_media->syncLocation(m_core);
                const auto root = m_core.thread_root().value_or(handlers::MessageId{});
                if (root != m_threadRoot) {
                    m_threadRoot = root;
                    placed();
                }
                showMessages();
                emit conversationChanged();
            },
        .composer =
            [this] {
                if (m_destroying)
                    return;
                showUploads();
                emit composerChanged();
            },
        .sent =
            [this] {
                if (m_destroying)
                    return;
                m_refused = false;
                emit sent();
            },
        .queued =
            [this] {
                if (!m_destroying)
                    emit queued();
            },
        .send_failed =
            [this](Core::Problem problem) {
                if (m_destroying)
                    return;
                if (problem == Core::Problem::Refused) {
                    m_refused = true;
                    emit composerChanged();
                }
                emit sendFailed();
            },
        .directs =
            [this] {
                if (m_destroying)
                    return;
                showConversations();
                showBlocks();
                emit conversationsChanged();
                emit placeChanged();
                emit composerChanged();
                emit mentionsChanged();
            },
        .reads =
            [this] {
                if (m_destroying)
                    return;
                showTextChannels();
                if (m_timeline.needsRefreshForReads(m_core))
                    showMessages();
                emit readsChanged();
            },
        .blocks =
            [this] {
                if (m_destroying)
                    return;
                showBlocks();
                emit blocksChanged();
                emit composerChanged();
            },
        .file =
            [this](handlers::AttachmentId attachment, bool preview) {
                if (!m_destroying)
                    filed(attachment, preview);
            },
        .gifs =
            [this] {
                if (m_destroying)
                    return;
                showGifs();
                emit gifsChanged();
            },
        .gif_file =
            [this](handlers::GifId gif, bool preview) {
                if (m_destroying)
                    return;
                m_pendingGifIds.insert(gif.value);
                if (!m_gifRows->isActive())
                    m_gifRows->start();
                if (!m_core.gif_progress(gif, preview) && !m_core.gif_file(gif, preview).empty())
                    m_cache->trimSoon();
            },
        .gif_upload =
            [this] {
                if (!m_destroying)
                    emit gifUploadChanged();
            },
        .notice =
            [this](Core::Problem problem) {
                if (!m_destroying)
                    notice(problem);
            },
        .incoming =
            [this](const handlers::Message& message) {
                if (!m_destroying)
                    incoming(message);
            },
        .discovery =
            [this] {
                if (!m_destroying)
                    emit discoveryChanged();
            },
        .typing =
            [this] {
                if (!m_destroying)
                    emit typingChanged();
            },
        .jumped =
            [this](handlers::MessageId id) {
                if (!m_destroying)
                    emit jumped(id.value);
            },
        .group_opened =
            [this](handlers::ConversationId id) {
                if (m_destroying)
                    return;
                placed();
                emit groupOpened(static_cast<int>(id.value));
            },
        .group_removed =
            [this](handlers::ConversationId id) {
                if (!m_destroying)
                    emit groupRemoved(static_cast<int>(id.value));
            },
        .group_history =
            [this] {
                if (m_destroying)
                    return;
                QVariantMap cleared;
                for (const auto& [id, cutoff] : m_core.cleared_groups())
                    cleared.insert(QString::number(id.value), QVariant::fromValue(cutoff));
                QSettings().setValue(clearedGroupsKey(m_self), cleared);
                emit groupHistoryChanged();
            },
        .forwarding =
            [this] {
                if (!m_destroying)
                    emit forwardChanged();
            },
        .forwarded =
            [this] {
                if (!m_destroying)
                    emit forwarded();
            },
        .invalidated =
            [this](const handlers::MessageLocation& where) {
                if (!m_destroying)
                    emit historyInvalidated(where);
            },
        .failed =
            [this](Core::Problem problem, const driscord::api::Failure& failure) {
                if (!m_destroying)
                    notice(problem, &failure);
            },
    };
}

void Messages::incoming(const handlers::Message& message) {
    if (m_shown && QGuiApplication::applicationState() == Qt::ApplicationActive &&
        ((!message.channel_id && !message.conversation_id && m_core.open_peer() == message.author_id) ||
         (message.conversation_id && m_core.open_group() == message.conversation_id) ||
         (message.channel_id && m_core.open_channel() == message.channel_id)))
        return;
    const auto key = message.channel_id        ? QStringLiteral("channel:%1").arg(message.channel_id->value)
                     : message.conversation_id ? QStringLiteral("group:%1").arg(message.conversation_id->value)
                                               : QStringLiteral("direct:%1").arg(message.author_id.value);
    const auto mode = notificationMode(key, message.server_id);
    if (mode == messages::NotificationMode::None)
        return;
    const auto* document = message.server_id && m_document ? m_document(*message.server_id) : nullptr;
    std::vector<handlers::User> users;
    std::vector<handlers::RoleId> roles;
    if (const auto* self = m_users->cache().find(m_self))
        users.push_back(*self);
    if (document) {
        for (const auto& member : document->members) {
            users.push_back(m_users->cache().newest(member.user));
            if (member.user.id == m_self)
                roles = member.role_ids.value_or(std::vector<handlers::RoleId>{});
        }
    } else if (message.conversation_id) {
        const auto group =
            std::ranges::find(m_core.groups(), *message.conversation_id, &handlers::PrivateConversation::id);
        if (group != m_core.groups().end())
            for (const auto id : group->user_ids)
                if (const auto* user = m_users->cache().find(id))
                    users.push_back(*user);
    } else if (const auto* author = m_users->cache().find(message.author_id)) {
        users.push_back(*author);
    }
    const auto mentioned =
        messages::mentioned(message.content,
                            m_self,
                            users,
                            document && document->roles ? std::span<const handlers::ServerRole>(*document->roles)
                                                        : std::span<const handlers::ServerRole>{},
                            roles);
    if (!messages::notify(mode, mentioned))
        return;
    const auto author = user(message.author_id);
    const auto name = author.value(QStringLiteral("displayName")).toString();
    auto body =
        text(messages::to_plain(message.content,
                                document && document->roles ? std::span<const handlers::ServerRole>(*document->roles)
                                                            : std::span<const handlers::ServerRole>{}))
            .simplified();
    if (gifs::linked(message.content))
        body = tr("Sent a GIF");
    else if (body.isEmpty())
        body = tr("Sent an attachment");
    else if (body.size() > 200)
        body = body.left(199) + QChar(0x2026);
    if (message.channel_id && message.server_id) {
        QString title = tr("Text channel");
        if (document) {
            const auto channel = std::ranges::find(document->channels, *message.channel_id, &handlers::Channel::id);
            if (channel != document->channels.end())
                title = tr("%1 - #%2").arg(text(document->name), text(channel->name));
        }
        emit channelReceived(static_cast<int>(message.server_id->value),
                             static_cast<int>(message.channel_id->value),
                             title,
                             name.isEmpty() ? body : tr("%1: %2").arg(name, body));
        return;
    }
    if (message.conversation_id) {
        const auto at =
            std::ranges::find(m_core.groups(), *message.conversation_id, &handlers::PrivateConversation::id);
        const auto title = at != m_core.groups().end() ? groupTitle(*at) : tr("Group conversation");
        emit groupReceived(static_cast<int>(message.conversation_id->value),
                           title,
                           name.isEmpty() ? body : tr("%1: %2").arg(name, body),
                           QString());
        return;
    }
    emit directReceived(static_cast<int>(message.author_id.value),
                        name.isEmpty() ? tr("New message") : name,
                        body,
                        author.value(QStringLiteral("avatarUrl")).toString());
}

void Messages::notice(Core::Problem problem, const driscord::api::Failure* failure) {
    const auto explain = [failure](const QString& fallback) {
        return failure ? Notices::errorText(*failure, fallback) : fallback;
    };
    switch (problem) {
        case Core::Problem::HistoryFailed:
            m_notices->show(explain(tr("Could not load the messages")));
            return;
        case Core::Problem::SendFailed:
            m_notices->show(explain(tr("Could not send the message")));
            return;
        case Core::Problem::TooFast:
            m_notices->show(explain(tr("You are sending messages too fast")));
            return;
        case Core::Problem::Refused:
            if (failure)
                m_notices->show(explain(tr("Could not send the message")));
            return;
        case Core::Problem::EditFailed:
            m_notices->show(explain(tr("Could not edit the message")));
            return;
        case Core::Problem::DeleteFailed:
            m_notices->show(explain(tr("Could not delete the message")));
            return;
        case Core::Problem::UploadFailed:
            m_media->recordUploadFailure(m_core,
                                         explain(tr("Upload failed")),
                                         explain(tr("Could not upload the file")));
            return;
        case Core::Problem::UploadTooLarge:
            m_media->recordUploadFailure(m_core,
                                         tr("Over %1").arg(MessageTimeline::limitText()),
                                         explain(tr("Files can be at most %1").arg(MessageTimeline::limitText())));
            return;
        case Core::Problem::UploadQuota:
            m_media->recordUploadFailure(m_core,
                                         tr("Upload quota exceeded"),
                                         explain(tr("You have used up your upload storage")));
            return;
        case Core::Problem::DownloadFailed:
            m_notices->show(explain(tr("Could not download the file")));
            return;
        case Core::Problem::BlockFailed:
            m_notices->show(explain(tr("Could not change the block")));
            return;
        case Core::Problem::ReactFailed:
            m_notices->show(explain(tr("Could not change the reaction")));
            return;
        case Core::Problem::GifFailed:
            m_notices->show(explain(tr("Could not change your saved GIFs")));
            return;
        case Core::Problem::BrowseFailed:
            m_notices->show(explain(tr("Could not load messages")));
            return;
        case Core::Problem::PinFailed:
            m_notices->show(explain(tr("Could not change the pinned message")));
            return;
        case Core::Problem::GifsFull:
            m_notices->show(explain(tr("You already have 1000 saved GIFs")));
            return;
        case Core::Problem::GroupFailed:
            m_notices->show(explain(tr("Could not change the group conversation")));
            return;
        case Core::Problem::ClearHistoryFailed:
            m_groupHistoryError = explain(tr("Could not clear the history. Try again."));
            return;
    }
    LOG_ERROR() << "[messages] an unknown problem" << static_cast<int>(problem);
}

QVariantMap Messages::user(handlers::UserId id) {
    if (auto shown = m_users->user(id))
        return *shown;
    m_users->cache().want(id);
    return {};
}

void Messages::markUserDirty(handlers::UserId userId, bool timelineAffected) {
    if (m_core.ended())
        return;

    const auto referencesUser = [userId](const handlers::Message& message) {
        return message.author_id == userId || message.actor_id == userId ||
               (message.reply_to && message.reply_to->author_id == userId) ||
               (message.reactions &&
                std::ranges::any_of(*message.reactions, [userId](const handlers::Reaction& reaction) {
                    return std::ranges::find(reaction.user_ids, userId) != reaction.user_ids.end();
                }));
    };

    bool any = false;
    if (timelineAffected || (m_core.pending_message() && referencesUser(*m_core.pending_message())) ||
        std::ranges::any_of(m_core.messages(), referencesUser)) {
        m_refreshDirty.messages = true;
        any = true;
    }

    if (m_core.thread_root()) {
        const auto& root = m_core.thread_message();
        if (root.author_id == userId || root.actor_id == userId) {
            m_refreshDirty.threadRoot = true;
            any = true;
        }
    }

    const bool inConversations =
        std::ranges::any_of(m_core.conversations(),
                            [userId](const auto& conversation) {
                                return conversation.user_id == userId ||
                                       (conversation.last_message && conversation.last_message->author_id == userId);
                            }) ||
        std::ranges::any_of(m_core.groups(), [userId](const auto& group) {
            return (group.last_message && group.last_message->author_id == userId) ||
                   std::ranges::find(group.user_ids, userId) != group.user_ids.end();
        });
    if (inConversations) {
        m_refreshDirty.conversations = true;
        any = true;
    }

    for (const auto& [server, reads] : m_core.channel_reads()) {
        const bool hit = std::ranges::any_of(reads, [userId](const auto& entry) {
            return !entry.thread_root_id && entry.last_message && entry.last_message->author_id == userId;
        });
        if (!hit)
            continue;
        m_refreshDirty.reads = true;
        if (server == m_server)
            m_refreshDirty.textChannels = true;
        any = true;
    }

    if (m_core.blocked(userId)) {
        m_refreshDirty.blocks = true;
        any = true;
    }

    const auto inSummary = [userId](const handlers::Message& message) {
        return message.author_id == userId || message.actor_id == userId;
    };
    if (std::ranges::any_of(m_core.results(), inSummary) || std::ranges::any_of(m_core.pins(), inSummary)) {
        m_refreshDirty.discovery = true;
        any = true;
    }

    const auto typists = m_core.typists();
    if (std::ranges::find(typists, userId) != typists.end()) {
        m_refreshDirty.typing = true;
        any = true;
    }

    if (any && !m_refresh->isActive())
        m_refresh->start();
}

std::optional<int> Messages::selectedConversationId() const {
    if (const auto group = m_core.open_group())
        return -static_cast<int>(group->value);
    if (const auto peer = m_core.open_peer())
        return static_cast<int>(peer->value);
    return std::nullopt;
}

void Messages::syncForwardDestinations() {
    std::vector<ForwardDestinationKey> next;
    next.reserve(static_cast<std::size_t>(m_conversations->count() + m_channels.size()));

    for (int at = 0; at < m_conversations->count(); ++at) {
        const auto conversation = m_conversations->get(at);
        const auto group = conversation.value(QStringLiteral("groupId")).toInt();
        const bool saved = conversation.value(QStringLiteral("savedMessages")).toBool();
        next.push_back(ForwardDestinationKey{
            .serverId = 0,
            .targetId = group > 0 ? group : conversation.value(QStringLiteral("id")).toLongLong(),
            .displayName = conversation.value(QStringLiteral("displayName")).toString(),
            .avatarUrl = conversation.value(QStringLiteral("avatarUrl")).toString(),
            .kind = saved       ? 0
                    : group > 0 ? 1
                                : 2,
        });
    }

    if (m_server.value > 0) {
        for (const auto& channel : m_channels) {
            if (!channel.canSend)
                continue;
            next.push_back(ForwardDestinationKey{
                .serverId = m_server.value,
                .targetId = channel.id.value,
                .displayName = channel.name,
                .avatarUrl = {},
                .kind = 3,
            });
        }
    }

    if (next == m_forwardDestinations)
        return;

    m_forwardDestinations = std::move(next);
    emit forwardDestinationsChanged();
}

const TextChannel* Messages::openChannel() const {
    const auto open = m_core.open_channel();
    if (!open)
        return nullptr;
    const auto held = std::ranges::find(m_channels, *open, &TextChannel::id);
    return held == m_channels.end() ? nullptr : &*held;
}

void Messages::showMessages() { m_timeline.refresh(m_core); }

void Messages::filed(handlers::AttachmentId attachment, bool preview) {
    m_media->onAttachmentFiled(m_core, attachment, preview);
    m_timeline.refreshAttachment(m_core, attachment);
}

QString Messages::handOutGif(handlers::GifId gif, bool preview) {
    return m_cache->handOut(m_core.gif_file(gif, preview));
}

void Messages::updateGifRows() {
    // Model notifications can synchronously queue more downloads or end the session.
    const auto pending = std::exchange(m_pendingGifIds, {});
    const QPointer<Messages> alive(this);
    for (const auto id : pending) {
        const auto index = m_gifs->indexOfId(id);
        if (index < 0)
            continue;
        const handlers::GifId gif{id};
        const auto progress = m_core.gif_progress(gif, false);
        auto row = m_gifs->get(index);
        row.insert(QStringLiteral("preview"), handOutGif(gif, true));
        row.insert(QStringLiteral("source"), handOutGif(gif, false));
        row.insert(QStringLiteral("progress"), progress.value_or(-1.0));
        m_gifs->updateRow(id, row);
        if (!alive || m_destroying)
            return;
    }
}

void Messages::showGifs() {
    m_gifRows->stop();
    m_pendingGifIds.clear();
    QVariantList rows;
    rows.reserve(static_cast<qsizetype>(m_core.gifs().size()));
    for (const auto& gif : m_core.gifs()) {
        const auto progress = m_core.gif_progress(gif.id, false);
        rows.append(QVariantMap{
            {"id", static_cast<qlonglong>(gif.id.value)},
            {"kind", MessageTimeline::kindText(gif.kind)},
            {"bytes", static_cast<qlonglong>(gif.size)},
            {"width", static_cast<int>(gif.width.value_or(0))},
            {"height", static_cast<int>(gif.height.value_or(0))},
            {"preview", handOutGif(gif.id, true)},
            {"source", handOutGif(gif.id, false)},
            {"progress", progress ? *progress : -1.0},
        });
    }
    m_gifs->setRecords(rows);
}

GifSearch* Messages::gifSearch() const { return m_gifSearch; }
bool Messages::gifUploading() const { return m_core.gif_upload() == Core::GifUpload::Uploading; }
double Messages::gifUploadProgress() const { return m_core.gif_upload_progress(); }

QString Messages::gifUploadError() const {
    switch (m_core.gif_upload()) {
        case Core::GifUpload::Idle:
        case Core::GifUpload::Uploading:
            return {};
        case Core::GifUpload::Failed:
            return tr("Could not upload the GIF. Try again.");
        case Core::GifUpload::TooLarge:
            return tr("Files can be at most %1").arg(MessageTimeline::limitText());
        case Core::GifUpload::Quota:
            return tr("You have used up today's upload quota");
        case Core::GifUpload::Full:
            return tr("You already have 1000 saved GIFs");
        case Core::GifUpload::Unsupported:
            return tr("Choose a GIF or MP4 file");
    }
    LOG_ERROR() << "[messages] an unknown GIF upload state " << static_cast<int>(m_core.gif_upload());
    return {};
}

QVariantMap Messages::savedGifs() const {
    QVariantMap saved;
    for (const auto& gif : m_core.gifs())
        if (gif.attachment_id)
            saved.insert(QString::number(gif.attachment_id->value), static_cast<qlonglong>(gif.id.value));
    return saved;
}

QVariantMap Messages::serverPreviews() {
    QVariantMap result;
    for (const auto& [server, reads] : m_core.channel_reads()) {
        const handlers::ChannelRead* newest = nullptr;
        for (const auto& read : reads) {
            if (!read.thread_root_id && (!newest || read.last_message_id > newest->last_message_id))
                newest = &read;
        }
        if (!newest)
            continue;
        auto preview = m_timeline.previewFields(newest->last_message);
        preview.insert(QStringLiteral("lastMessageId"), qlonglong(newest->last_message_id));
        result.insert(QString::number(server.value), preview);
    }
    return result;
}

void Messages::showConversations() {
    struct ConversationEntry {
        qint64 lastMessageId = 0;
        QVariantMap record;
    };

    const auto open = m_core.open_peer();
    std::vector<ConversationEntry> entries;
    entries.reserve(m_core.conversations().size() + m_core.groups().size());

    for (const auto& conversation : m_core.conversations()) {
        if (conversation.user_id == m_self)
            continue;
        const auto shown = user(conversation.user_id);
        auto record = m_timeline.previewFields(conversation.last_message);
        record.insert(QVariantMap{
            {"id", static_cast<int>(conversation.user_id.value)},
            {"groupId", -1},
            {"savedMessages", false},
            {"lastMessageId", qlonglong(conversation.last_message_id)},
            {"displayName", shown.value(QStringLiteral("displayName"), tr("Unknown user"))},
            {"username", shown.value(QStringLiteral("username"), QString())},
            {"avatarUrl", shown.value(QStringLiteral("avatarUrl"), QString())},
            {"status", shown.value(QStringLiteral("status"), QStringLiteral("unknown"))},
            {"unread", m_core.unread(conversation.user_id)},
            {"muted", m_core.muted(conversation.user_id)},
            {"selected", open == conversation.user_id},
            {"serverTag", shown.value(QStringLiteral("serverTag"), QString())},
            {"serverTagIcon", shown.value(QStringLiteral("serverTagIcon"), QString())},
            {"serverTagColor", shown.value(QStringLiteral("serverTagColor"), QString())},
            {"serverTagServerName", shown.value(QStringLiteral("serverTagServerName"), QString())},
        });
        entries.push_back(ConversationEntry{
            .lastMessageId = conversation.last_message_id,
            .record = std::move(record),
        });
    }

    for (const auto& conversation : m_core.groups()) {
        for (const auto id : conversation.user_ids) user(id);
        auto record = m_timeline.previewFields(conversation.last_message);
        record.insert(QVariantMap{
            {"id", -static_cast<int>(conversation.id.value)},
            {"groupId", static_cast<int>(conversation.id.value)},
            {"savedMessages", false},
            {"lastMessageId", qlonglong(conversation.last_message_id)},
            {"displayName", groupTitle(conversation)},
            {"username", QString()},
            {"avatarUrl", QString()},
            {"status", QString()},
            {"unread", conversation.last_message_id > conversation.last_read_id},
            {"muted", m_core.muted(conversation.id)},
            {"selected", m_core.open_group() == conversation.id},
            {"serverTag", QString()},
            {"serverTagIcon", QString()},
            {"serverTagColor", QString()},
            {"serverTagServerName", QString()},
        });
        entries.push_back(ConversationEntry{
            .lastMessageId = conversation.last_message_id,
            .record = std::move(record),
        });
    }

    std::ranges::stable_sort(entries, [](const ConversationEntry& left, const ConversationEntry& right) {
        return left.lastMessageId > right.lastMessageId;
    });

    const auto saved = std::ranges::find(m_core.conversations(), m_self, &handlers::DirectConversation::user_id);
    auto savedRecord =
        m_timeline.previewFields(saved == m_core.conversations().end() ? std::nullopt : saved->last_message);
    savedRecord.insert(QVariantMap{
        {"id", static_cast<int>(m_self.value)},
        {"groupId", -1},
        {"savedMessages", true},
        {"lastMessageId", saved == m_core.conversations().end() ? 0 : qlonglong(saved->last_message_id)},
        {"displayName", tr("Saved Messages")},
        {"username", QString()},
        {"avatarUrl", QString()},
        {"status", QString()},
        {"unread", false},
        {"muted", true},
        {"selected", open == m_self},
        {"serverTag", QString()},
        {"serverTagIcon", QString()},
        {"serverTagColor", QString()},
        {"serverTagServerName", QString()},
    });

    QVariantList records;
    records.reserve(static_cast<qsizetype>(entries.size()) + 1);
    records.append(std::move(savedRecord));
    for (auto& entry : entries) records.append(std::move(entry.record));

    m_selectedConversationId = selectedConversationId();
    if (m_conversations->setRecords(records))
        syncForwardDestinations();
}

void Messages::showTextChannels() {
    const auto open = m_core.open_channel();
    QHash<qint64, const handlers::ChannelRead*> channelReads;
    if (const auto reads = m_core.channel_reads().find(m_server); reads != m_core.channel_reads().end()) {
        channelReads.reserve(static_cast<qsizetype>(reads->second.size()));
        for (const auto& entry : reads->second) {
            if (!entry.thread_root_id && !channelReads.contains(entry.channel_id.value))
                channelReads.insert(entry.channel_id.value, &entry);
        }
    }

    QVariantList records;
    records.reserve(m_channels.size());
    for (const auto& channel : m_channels) {
        if (channel.voice)
            continue;
        const handlers::ChannelRead* mark = channelReads.value(channel.id.value, nullptr);
        auto record = m_timeline.previewFields(mark ? mark->last_message : std::nullopt);
        record.insert(QVariantMap{
            {"lastMessageId", mark ? qlonglong(mark->last_message_id) : 0},
            {"id", static_cast<int>(channel.id.value)},
            {"name", channel.name},
            {"unread", m_core.unread(channel.id)},
            {"selected", open == channel.id},
        });
        records.append(std::move(record));
    }
    m_textChannels->setRecords(records);
}

void Messages::showUploads() { m_media->showUploads(m_core); }

void Messages::showBlocks() {
    QList<QVariantMap> blocked;
    for (const auto user : m_core.blocked_users()) {
        const auto shown = this->user(user);
        blocked.append({
            {"id", static_cast<int>(user.value)},
            {"displayName", shown.value(QStringLiteral("displayName"), tr("Unknown user"))},
            {"username", shown.value(QStringLiteral("username"), QString())},
            {"avatarUrl", shown.value(QStringLiteral("avatarUrl"), QString())},
        });
    }
    std::ranges::sort(blocked, [](const QVariantMap& a, const QVariantMap& b) {
        const int names = QString::compare(a.value(QStringLiteral("displayName")).toString(),
                                           b.value(QStringLiteral("displayName")).toString(),
                                           Qt::CaseInsensitive);
        return names != 0 ? names < 0 : a.value(QStringLiteral("id")).toInt() < b.value(QStringLiteral("id")).toInt();
    });
    QVariantList records;
    for (auto& record : blocked) records.append(std::move(record));
    m_blockedUsers->setRecords(records);
}

void Messages::placed() {
    m_media->syncLocation(m_core);
    m_refused = false;
    m_cache->forgetShown();
    showTextChannels();
    if (selectedConversationId() != m_selectedConversationId)
        showConversations();
    emit placeChanged();
    emit composerChanged();
    emit mentionsChanged();
    emit readsChanged();
}

RecordModel* Messages::messages() const { return m_timeline.model(); }
RecordModel* Messages::conversations() const { return m_conversations; }
RecordModel* Messages::textChannels() const { return m_textChannels; }
RecordModel* Messages::uploads() const { return m_media->uploads(); }
RecordModel* Messages::blockedUsers() const { return m_blockedUsers; }
RecordModel* Messages::gifs() const { return m_gifs; }
bool Messages::gifsLoaded() const { return m_core.gifs_loaded(); }
Emoji* Messages::emoji() const { return m_emoji; }

Messages::Place Messages::place() const {
    if (m_core.open_channel())
        return Place::Channel;
    if (m_core.open_group())
        return Place::Group;
    return m_core.open_peer() ? Place::Direct : Place::None;
}

const handlers::PrivateConversation* Messages::openGroup() const {
    const auto id = m_core.open_group();
    const auto at =
        id ? std::ranges::find(m_core.groups(), *id, &handlers::PrivateConversation::id) : m_core.groups().end();
    return at == m_core.groups().end() ? nullptr : &*at;
}

QString Messages::groupTitle(const handlers::PrivateConversation& conversation) const {
    if (conversation.name && !conversation.name->empty())
        return text(*conversation.name);
    QStringList names;
    for (const auto id : conversation.user_ids) {
        if (id != m_self)
            names.append(m_users->user(id)
                             .value_or(QVariantMap{})
                             .value(QStringLiteral("displayName"), tr("Unknown user"))
                             .toString());
    }
    return names.isEmpty() ? tr("Group conversation") : names.join(QStringLiteral(", "));
}

int Messages::groupId() const {
    const auto id = m_core.open_group();
    return id ? static_cast<int>(id->value) : -1;
}

QString Messages::groupName() const {
    const auto* group = openGroup();
    return group && group->name ? text(*group->name) : QString();
}

QVariantList Messages::groupMembers() {
    QVariantList members;
    if (const auto* group = openGroup()) {
        for (const auto id : group->user_ids) {
            auto row = user(id);
            row.insert(QStringLiteral("id"), static_cast<int>(id.value));
            if (!row.contains(QStringLiteral("displayName")))
                row.insert(QStringLiteral("displayName"), tr("Unknown user"));
            row.insert(QStringLiteral("mine"), id == m_self);
            members.append(row);
        }
    }
    return members;
}

int Messages::peerId() const {
    const auto peer = m_core.open_peer();
    return peer ? static_cast<int>(peer->value) : -1;
}

int Messages::channelId() const {
    const auto channel = m_core.open_channel();
    return channel ? static_cast<int>(channel->value) : -1;
}

bool Messages::savedMessages() const { return m_core.open_peer() == m_self; }

QString Messages::title() const {
    if (savedMessages())
        return tr("Saved Messages");
    if (const auto* channel = openChannel())
        return channel->name;
    if (const auto* group = openGroup())
        return groupTitle(*group);
    const auto peer = m_core.open_peer();
    if (!peer)
        return {};
    return m_users->user(*peer)
        .value_or(QVariantMap{})
        .value(QStringLiteral("displayName"), tr("Unknown user"))
        .toString();
}

QString Messages::subtitle() const {
    if (savedMessages())
        return tr("Notes and files for yourself");
    if (const auto* group = openGroup())
        return tr("%n members", nullptr, static_cast<int>(group->user_ids.size()));
    const auto peer = m_core.open_peer();
    if (!peer)
        return {};
    const auto username = m_users->user(*peer).value_or(QVariantMap{}).value(QStringLiteral("username")).toString();
    return username.isEmpty() ? QString() : QStringLiteral("@") + username;
}

QString Messages::peerAvatarUrl() const {
    const auto peer = m_core.open_peer();
    return peer ? m_users->user(*peer).value_or(QVariantMap{}).value(QStringLiteral("avatarUrl")).toString()
                : QString();
}

QString Messages::peerStatus() const {
    const auto peer = m_core.open_peer();
    return peer ? m_users->user(*peer).value_or(QVariantMap{}).value(QStringLiteral("status")).toString() : QString();
}

QString Messages::peerServerTag() const {
    const auto peer = m_core.open_peer();
    return peer ? m_users->user(*peer).value_or(QVariantMap{}).value(QStringLiteral("serverTag")).toString()
                : QString();
}

QString Messages::peerServerTagIcon() const {
    const auto peer = m_core.open_peer();
    return peer ? m_users->user(*peer).value_or(QVariantMap{}).value(QStringLiteral("serverTagIcon")).toString()
                : QString();
}

QString Messages::peerServerTagColor() const {
    const auto peer = m_core.open_peer();
    return peer ? m_users->user(*peer).value_or(QVariantMap{}).value(QStringLiteral("serverTagColor")).toString()
                : QString();
}

QString Messages::peerServerTagServerName() const {
    const auto peer = m_core.open_peer();
    return peer ? m_users->user(*peer).value_or(QVariantMap{}).value(QStringLiteral("serverTagServerName")).toString()
                : QString();
}

Messages::History Messages::history() const {
    switch (m_core.history()) {
        case Core::History::Idle:
            return History::Idle;
        case Core::History::Loading:
            return History::Loading;
        case Core::History::Failed:
            return History::Failed;
    }
    LOG_ERROR() << "[messages] an unknown history state" << static_cast<int>(m_core.history());
    return History::Idle;
}

bool Messages::hasMore() const { return m_core.has_more(); }

bool Messages::canFetchAttachments() const { return m_core.live() && !m_core.restored(); }

Messages::Sending Messages::sending() const {
    switch (m_core.sending()) {
        case Core::Sending::Idle:
            return Sending::Idle;
        case Core::Sending::Sending:
            return Sending::Sending;
        case Core::Sending::Cooling:
            return Sending::Cooling;
    }
    LOG_ERROR() << "[messages] an unknown sending state" << static_cast<int>(m_core.sending());
    return Sending::Idle;
}

Messages::Composer Messages::composer() const {
    if (!m_core.live())
        return Composer::Pending;
    if (m_core.denied())
        return Composer::ReadOnly;
    if (m_core.open_channel()) {
        const auto* channel = openChannel();
        if (!channel || !channel->permissionsKnown)
            return Composer::Pending;
        if (!channel->canSend)
            return Composer::ReadOnly;
    }
    if (m_core.restored())
        return Composer::Pending;
    if (const auto peer = m_core.open_peer(); peer && m_core.blocked(*peer))
        return Composer::Blocked;
    return m_refused ? Composer::Refused : Composer::Ready;
}

Messages::Composing Messages::composing() const {
    switch (m_core.composing()) {
        case Core::Composing::New:
            return Composing::New;
        case Core::Composing::Reply:
            return Composing::Reply;
        case Core::Composing::Edit:
            return Composing::Edit;
    }
    LOG_ERROR() << "[messages] an unknown composing state" << static_cast<int>(m_core.composing());
    return Composing::New;
}

QVariantMap Messages::aimed() { return m_timeline.aimed(m_core); }

bool Messages::canAttach() const {
    if (m_core.open_channel()) {
        const auto* channel = openChannel();
        return channel && channel->canAttach;
    }
    return m_core.open_peer().has_value() || m_core.open_group().has_value();
}

bool Messages::directUnread() const { return m_core.direct_unread(); }

QVariantMap Messages::unreadServers() const {
    QVariantMap result;
    for (const auto server : m_core.unread_servers()) result.insert(QString::number(server.value), true);
    return result;
}

QVariantMap Messages::voiceChannelUnread() const {
    QVariantMap unread;
    for (const auto& channel : m_channels)
        if (channel.voice)
            unread.insert(QString::number(channel.id.value), m_core.unread(channel.id));
    return unread;
}

bool Messages::peerMuted() const {
    const auto peer = m_core.open_peer();
    return peer && m_core.muted(*peer);
}

bool Messages::groupMuted() const {
    const auto group = m_core.open_group();
    return group && m_core.muted(*group);
}

bool Messages::groupSaving() const { return m_core.group_saving(); }
bool Messages::groupHistoryClearing() const { return m_core.group_history_clearing(); }
QString Messages::groupHistoryError() const { return m_groupHistoryError; }

void Messages::mute(int userId, bool on) {
    const handlers::UserId mutedUser{userId};
    m_core.mute(mutedUser, on);
    QVariantList ids;
    for (const auto& user : m_core.muted_users()) ids.append(QVariant::fromValue(user.value));
    QSettings().setValue(mutedKey(m_self), ids);
    if (m_core.open_peer() == mutedUser)
        emit notificationModeChanged();
}

void Messages::muteGroup(int conversationId, bool on) {
    const handlers::ConversationId mutedGroup{conversationId};
    m_core.mute(mutedGroup, on);
    QVariantList ids;
    for (const auto& group : m_core.muted_groups()) ids.append(QVariant::fromValue(group.value));
    QSettings().setValue(mutedGroupsKey(m_self), ids);
    if (m_core.open_group() == mutedGroup)
        emit notificationModeChanged();
}

int Messages::maxLength() { return static_cast<int>(handlers::limits::kMessageCreateContent.max_length); }
int Messages::maxUploads() { return static_cast<int>(Core::kMaxUploads); }
int Messages::maxGroupMembers() { return static_cast<int>(handlers::limits::kConversationCreateUserIds.max_items + 1); }
int Messages::maxGroupNameLength() { return static_cast<int>(handlers::limits::kConversationRenameName.max_length); }
qlonglong Messages::autoGifBytes() { return message_config::kAutoGifBytes; }

QUrl Messages::downloadsFolder() {
    return QUrl::fromLocalFile(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
}

void Messages::openDirect(int userId) {
    const handlers::UserId peer{userId};
    if (m_core.ended() || m_core.open_peer() == peer)
        return;
    user(peer);
    m_core.open_direct(peer);
    placed();
}

void Messages::openGroup(int conversationId) {
    if (m_core.ended() || m_core.open_group() == handlers::ConversationId{conversationId})
        return;
    m_core.open_group(handlers::ConversationId{conversationId});
    placed();
}

void Messages::createGroup(const QVariantList& ids, const QString& name) {
    m_core.create_group(userIds(ids), name.toStdString());
}

void Messages::renameGroup(const QString& name) { m_core.rename_group(name.toStdString()); }

void Messages::addGroupMembers(const QVariantList& ids) { m_core.add_group_members(userIds(ids)); }

void Messages::leaveGroup() { m_core.leave_group(); }

void Messages::clearGroupHistory(int conversationId) {
    if (m_core.ended() || conversationId <= 0 || groupHistoryClearing())
        return;
    m_groupHistoryError.clear();
    m_core.clear_group_history(handlers::ConversationId{conversationId});
}

void Messages::openChannel(int serverId, int channelId) {
    const handlers::ChannelId channel{channelId};
    if (m_core.ended() || handlers::ServerId{serverId} != m_server ||
        (m_core.open_channel() == channel && !m_core.thread_root()) ||
        std::ranges::find(m_channels, channel, &TextChannel::id) == m_channels.end())
        return;
    m_core.open_channel(m_server, channel);
    placed();
}

void Messages::openThread(qlonglong messageId) {
    if (!m_core.ended())
        m_core.open_thread(handlers::MessageId{messageId});
}

bool Messages::hasUnreadThreads() const { return m_core.next_unread_thread().has_value(); }
void Messages::openNextUnreadThread() { m_core.open_next_unread_thread(); }

void Messages::closeThread() {
    if (!m_core.ended())
        m_core.close_thread();
}

void Messages::close() {
    if (m_core.ended() || place() == Place::None)
        return;
    m_core.close();
    placed();
}

void Messages::loadOlder() { m_core.older(); }
int Messages::remaining(const QString& text) const { return static_cast<int>(messages::remaining(text.toStdString())); }

bool Messages::canSend(const QString& text, bool withFiles) const {
    return (!withFiles || !m_media->pendingPastes()) && m_core.can_send(text.toStdString(), withFiles);
}

bool Messages::forwarding() const { return m_core.forwarding() == Core::Forwarding::Sending; }

QString Messages::forwardError() const {
    return m_core.forwarding() == Core::Forwarding::Failed ? tr("Could not forward messages. Check that the messages "
                                                                "and destination are still available, then try again.")
                                                           : QString();
}

QVariantMap Messages::currentLocation() const { return locationRecord(m_core.location()); }

QVariantList Messages::forwardDestinations() const {
    QVariantList records;
    for (int at = 0; at < m_conversations->count(); ++at) {
        const auto conversation = m_conversations->get(at);
        const auto group = conversation.value(QStringLiteral("groupId")).toInt();
        const bool saved = conversation.value(QStringLiteral("savedMessages")).toBool();
        const QVariantMap destination = group > 0 ? QVariantMap{{"conversationId", group}}
                                                  : QVariantMap{{"userId", conversation.value(QStringLiteral("id"))}};
        records.append(QVariantMap{
            {"displayName", conversation.value(QStringLiteral("displayName"))},
            {"avatarUrl", conversation.value(QStringLiteral("avatarUrl"))},
            {"kind",
             saved       ? QStringLiteral("saved")
             : group > 0 ? QStringLiteral("group")
                         : QStringLiteral("direct")},
            {"destination", destination},
        });
    }
    if (m_server.value > 0) {
        for (const auto& channel : m_channels) {
            if (!channel.canSend)
                continue;
            records.append(QVariantMap{
                {"displayName", channel.name},
                {"avatarUrl", QString()},
                {"kind", QStringLiteral("channel")},
                {"destination",
                 QVariantMap{{"serverId", qlonglong(m_server.value)}, {"channelId", qlonglong(channel.id.value)}}},
            });
        }
    }
    return records;
}

int Messages::maxForwardMessages() { return static_cast<int>(handlers::limits::kMessageForwardMessageIds.max_items); }

void Messages::forward(const QVariantMap& source, const QVariantMap& destination, const QVariantList& ids) {
    std::vector<handlers::MessageId> messages;
    messages.reserve(static_cast<std::size_t>(ids.size()));
    for (const auto& id : ids) messages.emplace_back(id.toLongLong());
    m_core.forward(messageLocation(source), messageLocation(destination), std::move(messages));
}

void Messages::resetForward() { m_core.reset_forward(); }
void Messages::send(const QString& text, bool withFiles) {
    if (!withFiles || !m_media->pendingPastes())
        m_core.send(text.toStdString(), withFiles);
}

void Messages::edit(qlonglong messageId, const QString& text) {
    m_core.edit(handlers::MessageId{messageId}, text.toStdString());
}

void Messages::reply(qlonglong messageId, const QString& quote) {
    m_core.reply(handlers::MessageId{messageId}, quote.simplified().toStdString());
}

void Messages::startEdit(qlonglong messageId) { m_core.begin_edit(handlers::MessageId{messageId}); }
void Messages::editLast() { m_core.edit_last(); }
void Messages::composeNew() { m_core.compose_new(); }

int Messages::locate(qlonglong messageId) {
    if (messageId > 0) {
        const int row = m_timeline.indexOfId(messageId);
        if (row >= 0)
            return row;
    }
    m_core.jump(handlers::MessageId{messageId});
    return -1;
}

void Messages::remove(qlonglong messageId) { m_core.remove(handlers::MessageId{messageId}); }

void Messages::react(qlonglong messageId, const QString& emoji, bool on) {
    m_core.react(handlers::MessageId{messageId}, emoji.toStdString(), on);
}

void Messages::seen(qlonglong messageId) { m_core.seen(handlers::MessageId{messageId}); }

void Messages::copyText(qlonglong messageId) const {
    const auto& messages = m_core.messages();
    const auto held = std::ranges::find(messages, handlers::MessageId{messageId}, &handlers::Message::id);
    if (held == messages.end())
        return;
    if (auto* clipboard = QGuiApplication::clipboard())
        clipboard->setText(text(held->content));
}

void Messages::attach(const QUrl& file) { m_media->attach(m_core, file); }

void Messages::pickBrowserAttachments() {
    m_media->pickBrowserAttachments(m_core, [this] { return canAttach() && composing() != Composing::Edit; });
}

bool Messages::attachClipboard() {
    return m_media->attachClipboard(m_core,
                                    canAttach(),
                                    composerAllowsAttachments(*this),
                                    [self = QPointer<Messages>(this)](const QUrl& url) {
                                        if (!self || self->m_ended || self->m_core.ended())
                                            return;
                                        if (!url.isEmpty() && self->canAttach() && composerAllowsAttachments(*self))
                                            self->attach(url);
                                        self->showUploads();
                                    });
}

void Messages::detach(int uploadId) { m_media->detach(m_core, uploadId); }

void Messages::stream(qlonglong attachmentId, AttachmentMediaPlayer* player) {
    m_media->stream(m_core, attachmentId, player);
}

bool Messages::requestVideoPoster(qlonglong attachmentId, AttachmentMediaPlayer* player) {
    return m_media->requestVideoPoster(m_core, attachmentId, player);
}

bool Messages::storeVideoPoster(qlonglong attachmentId, const QString& dataUrl) {
    return m_media->storeVideoPoster(m_core, attachmentId, dataUrl);
}

void Messages::fetch(qlonglong attachmentId, bool preview) { m_media->fetch(m_core, attachmentId, preview); }
void Messages::copyMedia(qlonglong attachmentId) { m_media->copyMedia(m_core, attachmentId); }
void Messages::cancel(qlonglong attachmentId, bool preview) {
    m_media->cancelAttachment(m_core, attachmentId, preview);
}

void Messages::refreshGifs() { m_core.refresh_gifs(); }

void Messages::uploadGif(const QUrl& file) {
    const auto info = document_files::info(file);
    if (!info)
        return m_core.upload_gif({}, file.fileName().toStdString(), 0);
    m_core.upload_gif(info->path.toStdString(), info->name.toStdString(), info->size);
}

void Messages::cancelGifUpload() { m_core.cancel_gif_upload(); }
void Messages::saveGif(qlonglong attachmentId) { m_core.save_gif(handlers::AttachmentId{attachmentId}); }
void Messages::removeGif(qlonglong gifId) { m_core.remove_gif(handlers::GifId{gifId}); }
void Messages::sendGif(qlonglong gifId) { m_core.send_gif(handlers::GifId{gifId}); }
void Messages::sendLink(const QString& link) { m_core.send_link(link.toStdString()); }
void Messages::fetchGif(qlonglong gifId, bool preview) { m_core.fetch_gif(handlers::GifId{gifId}, preview); }
void Messages::cancelGif(qlonglong gifId, bool preview) { m_core.cancel_gif(handlers::GifId{gifId}, preview); }

void Messages::saveAs(qlonglong attachmentId, const QUrl& target) { m_media->saveAs(m_core, attachmentId, target); }

void Messages::downloadBrowserAttachment(qlonglong attachmentId, const QString& name) {
    m_media->downloadBrowserAttachment(m_core, attachmentId, name);
}

QString Messages::linkHost(const QString& url) const {
    const auto host = messages::link_host(url.toStdString());
    return host ? text(*host) : QString();
}

void Messages::openLink(const QString& url) const {
    if (!linkHost(url).isEmpty())
        QDesktopServices::openUrl(QUrl(url));
}

bool Messages::openInternal(const QString& url) {
    const auto link = url.toStdString();
    const auto origin = m_api->baseUrl().toStdString();
    if (const auto room = driscord::directory::Directory::space_room_link(link, origin)) {
        emit spaceRoomLinkOpened(static_cast<int>(room->server.value),
                                 static_cast<int>(room->channel.value),
                                 room->room,
                                 room->floor);
        return true;
    }
    if (const auto code = driscord::directory::Directory::invite_code(link, origin)) {
        emit inviteLinkOpened(QString::fromUtf8(code->data(), static_cast<qsizetype>(code->size())));
        return true;
    }
    if (const auto channel = driscord::directory::Directory::channel_link(link, origin)) {
        emit channelLinkOpened(static_cast<int>(channel->first.value), static_cast<int>(channel->second.value));
        return true;
    }
    return false;
}

void Messages::setMentionUsers(const std::vector<handlers::User>& users) {
    if (users == m_mentionUsers)
        return;
    m_timeline.clearCache();
    m_mentionUsers = users;
    emit mentionsChanged();
    showMessages();
}

void Messages::setMentionRoles(const std::vector<handlers::ServerRole>& roles) {
    if (roles == m_mentionRoles)
        return;
    m_timeline.clearCache();
    m_mentionRoles = roles;
    emit mentionsChanged();
    showMessages();
}

QVariantList Messages::mentionUsers() const {
    QVariantList rows;
    for (const auto& user : currentMentionUsers())
        if (user.id)
            rows.append(m_users->shown(user));
    if (place() == Place::Channel)
        for (const auto& role : m_mentionRoles)
            rows.append(QVariantMap{{"id", QVariant::fromValue(role.id.value)},
                                    {"username", text(role.name.starts_with('@') ? role.name.substr(1) : role.name)},
                                    {"displayName", tr("Role")},
                                    {"insertion", QStringLiteral("<@&%1>").arg(role.id.value)}});
    return rows;
}

QString Messages::notificationKey() const {
    switch (place()) {
        case Place::Channel:
            return QStringLiteral("channel:%1").arg(channelId());
        case Place::Direct:
            return QStringLiteral("direct:%1").arg(peerId());
        case Place::Group:
            return QStringLiteral("group:%1").arg(groupId());
        case Place::None:
            return {};
    }
    LOG_ERROR() << "[messages] an unknown place" << static_cast<int>(place());
    return {};
}

Messages::NotificationMode Messages::notificationMode() const { return notificationSetting(notificationKey()); }

Messages::NotificationMode Messages::serverNotificationMode(int serverId) const {
    return serverId > 0 ? notificationSetting(QStringLiteral("server:%1").arg(serverId)) : NotificationMode::Inherit;
}

Messages::NotificationMode Messages::notificationSetting(const QString& key) const {
    const auto value = m_notificationModes.value(key).toString();
    if (value == QStringLiteral("all"))
        return NotificationMode::All;
    if (value == QStringLiteral("mentions"))
        return NotificationMode::Mentions;
    if (value == QStringLiteral("none"))
        return NotificationMode::None;
    if (key.startsWith(QStringLiteral("direct:")) && m_core.muted(handlers::UserId{key.mid(7).toLongLong()}))
        return NotificationMode::None;
    if (key.startsWith(QStringLiteral("group:")) && m_core.muted(handlers::ConversationId{key.mid(6).toLongLong()}))
        return NotificationMode::None;
    return NotificationMode::Inherit;
}

driscord::messages::NotificationMode Messages::notificationMode(const QString& key,
                                                                std::optional<handlers::ServerId> server) const {
    switch (notificationSetting(key)) {
        case NotificationMode::All:
            return messages::NotificationMode::All;
        case NotificationMode::Mentions:
            return messages::NotificationMode::Mentions;
        case NotificationMode::None:
            return messages::NotificationMode::None;
        case NotificationMode::Inherit:
            return server ? notificationMode(QStringLiteral("server:%1").arg(server->value))
                          : m_defaultNotificationMode;
    }
    LOG_ERROR() << "[messages] an unknown notification mode";
    return messages::NotificationMode::None;
}

void Messages::setNotificationMode(NotificationMode mode) { setNotificationSetting(notificationKey(), mode); }

void Messages::setServerNotificationMode(int serverId, NotificationMode mode) {
    if (serverId > 0)
        setNotificationSetting(QStringLiteral("server:%1").arg(serverId), mode);
}

void Messages::setNotificationSetting(const QString& key, NotificationMode mode) {
    if (key.isEmpty() || mode == notificationSetting(key))
        return;
    if (mode != NotificationMode::None && key.startsWith(QStringLiteral("direct:")))
        mute(static_cast<int>(key.mid(7).toLongLong()), false);
    if (mode != NotificationMode::None && key.startsWith(QStringLiteral("group:")))
        muteGroup(static_cast<int>(key.mid(6).toLongLong()), false);
    QString value;
    switch (mode) {
        case NotificationMode::Inherit:
            break;
        case NotificationMode::All:
            value = QStringLiteral("all");
            break;
        case NotificationMode::Mentions:
            value = QStringLiteral("mentions");
            break;
        case NotificationMode::None:
            value = QStringLiteral("none");
            break;
    }
    if (mode != NotificationMode::Inherit && value.isEmpty()) {
        LOG_ERROR() << "[messages] an unknown notification mode" << static_cast<int>(mode);
        return;
    }
    if (value.isEmpty())
        m_notificationModes.remove(key);
    else
        m_notificationModes.insert(key, value);
    QSettings().setValue(notificationsKey(m_self), m_notificationModes);
    emit notificationModeChanged();
}

void Messages::setDefaultNotificationMode(messages::NotificationMode mode) { m_defaultNotificationMode = mode; }

void Messages::setServerDocuments(std::function<const handlers::Server*(handlers::ServerId)> document) {
    m_document = std::move(document);
}

std::vector<handlers::User> Messages::currentMentionUsers() const {
    const auto* group = openGroup();
    if (!group)
        return m_mentionUsers;
    std::vector<handlers::User> users;
    for (const auto id : group->user_ids) {
        if (const auto* user = m_users->cache().find(id))
            users.push_back(*user);
    }
    return users;
}

std::span<const handlers::ServerRole> Messages::currentMentionRoles() const {
    return place() == Place::Channel ? std::span<const handlers::ServerRole>(m_mentionRoles)
                                     : std::span<const handlers::ServerRole>{};
}

int Messages::mentionStart(const QString& beforeCursor) const {
    const auto bytes = beforeCursor.toUtf8();
    const auto start = messages::mention_start(std::string_view(bytes.constData(), bytes.size()));
    return start ? static_cast<int>(QString::fromUtf8(bytes.constData(), static_cast<qsizetype>(*start)).size()) : -1;
}

int Messages::mentionUser(const QString& url) const {
    for (const auto& user : currentMentionUsers())
        if (user.id && url == QStringLiteral("user:%1").arg(user.id->value))
            return static_cast<int>(user.id->value);
    return -1;
}

bool Messages::blocked(int userId) const { return m_core.blocked(handlers::UserId{userId}); }
void Messages::block(int userId) { m_core.block(handlers::UserId{userId}); }
void Messages::unblock(int userId) { m_core.unblock(handlers::UserId{userId}); }

void Messages::setChannels(handlers::ServerId server, const QList<TextChannel>& channels, bool closeIfMissing) {
    if (server == m_server && channels == m_channels)
        return;
    if (server == m_server) {
        for (const auto& channel : m_channels)
            if (std::ranges::find(channels, channel.id, &TextChannel::id) == channels.end())
                m_core.forget_channel(channel.id);
    }
    m_server = server;
    m_channels = channels;
    emit readsChanged();
    if (m_core.open_channel() && !openChannel()) {
        if (closeIfMissing) {
            close();
            syncForwardDestinations();
            return;
        }
        showTextChannels();
        syncForwardDestinations();
        return;
    }
    showTextChannels();
    syncForwardDestinations();
    if (!m_core.open_channel())
        return;
    showMessages();
    emit placeChanged();
    emit composerChanged();
}

void Messages::setRoleColors(const QHash<qint64, QString>& colors) {
    if (colors == m_timeline.roleColors())
        return;
    m_timeline.setRoleColors(colors);
    showMessages();
    if (m_core.thread_root())
        emit conversationChanged();
}

void Messages::setChannelContext(const std::vector<handlers::User>& users,
                                 const std::vector<handlers::ServerRole>& roles,
                                 const QHash<qint64, QString>& colors,
                                 bool refresh) {
    const bool usersChanged = users != m_mentionUsers;
    const bool rolesChanged = roles != m_mentionRoles;
    const bool colorsChanged = colors != m_timeline.roleColors();
    if (!usersChanged && !rolesChanged && !colorsChanged)
        return;
    if (usersChanged || rolesChanged) {
        m_timeline.clearCache();
        if (usersChanged)
            m_mentionUsers = users;
        if (rolesChanged)
            m_mentionRoles = roles;
        emit mentionsChanged();
    }
    if (colorsChanged)
        m_timeline.setRoleColors(colors);
    if (refresh) {
        showMessages();
        if (colorsChanged && m_core.thread_root())
            emit conversationChanged();
    }
}

driscord::messages::Messages& Messages::core() { return m_core; }

std::size_t Messages::trimInactiveHistory() {
    const auto evicted = m_core.trim_inactive_history();
    m_timeline.trimCache(m_core);
    return evicted;
}

void Messages::setShown(bool shown) { m_shown = shown; }

void Messages::shutdown(bool notify) {
    if (m_ended)
        return;
    m_ended = true;
    m_destroying = !notify;
    m_media->end(notify);
    m_document = {};
    m_refresh->stop();
    m_refreshDirty = {};
    m_gifRows->stop();
    m_cache->stop();
    if (notify)
        m_gifSearch->end();
    m_core.end();
    m_channels.clear();
    if (!notify) {
        m_timeline.resetWithoutNotify();
        return;
    }
    m_timeline.clear();
    showConversations();
    syncForwardDestinations();
    showTextChannels();
    showBlocks();
    showGifs();
    emit gifsChanged();
    emit gifUploadChanged();
    emit placeChanged();
    emit conversationChanged();
    emit composerChanged();
    emit conversationsChanged();
    emit readsChanged();
}

void Messages::end() { shutdown(true); }

QVariantList Messages::searchResults() { return m_timeline.summaries(m_core.results()); }
QVariantList Messages::pinnedMessages() { return m_timeline.summaries(m_core.pins()); }
bool Messages::searching() const { return m_core.searching() == Core::History::Loading; }
bool Messages::browseFailed() const { return m_core.searching() == Core::History::Failed; }
bool Messages::loadingPins() const { return m_core.loading_pins() == Core::History::Loading; }
bool Messages::pinsFailed() const { return m_core.loading_pins() == Core::History::Failed; }
bool Messages::hasMoreResults() const { return m_core.more_results_available(); }
bool Messages::hasMorePins() const { return m_core.more_pins_available(); }
bool Messages::inContext() const { return m_core.in_context(); }
bool Messages::inThread() const { return m_core.thread_root().has_value(); }
QVariantMap Messages::threadRoot() { return m_timeline.threadRoot(m_core); }

bool Messages::canPin() const {
    if (const auto* channel = openChannel())
        return channel->canManage;
    return (m_core.open_peer().has_value() || m_core.open_group().has_value()) && composer() == Composer::Ready;
}

QString Messages::typingText() {
    const auto users = m_core.typists();
    if (users.empty())
        return {};
    QStringList names;
    const auto shown = users.size() <= 3 ? users.size() : 2;
    for (std::size_t i = 0; i < shown; ++i)
        names.append(user(users[i]).value(QStringLiteral("displayName"), tr("Unknown user")).toString());
    if (users.size() == 1)
        return tr("%1 is typing…").arg(names.front());
    if (users.size() <= 3)
        return tr("%1 are typing…").arg(names.join(QStringLiteral(", ")));
    return tr("%1 and %2 more are typing…").arg(names.join(QStringLiteral(", "))).arg(users.size() - 2);
}

void Messages::search(const QString& query) { m_core.search(query.toStdString()); }
void Messages::moreResults() { m_core.more_results(); }
void Messages::refreshPins(bool more) { m_core.refresh_pins(more); }

void Messages::pin(qlonglong messageId, bool on) {
    if (canPin())
        m_core.pin(handlers::MessageId{messageId}, on);
}

bool Messages::isPinned(qlonglong messageId) const {
    const auto id = handlers::MessageId{messageId};
    const auto& messages = m_core.messages();
    const auto at = std::ranges::find(messages, id, &handlers::Message::id);
    if (at != messages.end())
        return at->pinned.value_or(false);
    return std::ranges::find(m_core.pins(), id, &handlers::Message::id) != m_core.pins().end();
}

void Messages::jump(qlonglong messageId) { m_core.jump(handlers::MessageId{messageId}); }
void Messages::latest() { m_core.latest(); }
void Messages::typing(bool active) { m_core.typing(active && composer() == Composer::Ready); }

void Messages::receivedTyping(const handlers::TypingFrame& frame) {
    const auto expires = QDateTime::fromString(QString::fromStdString(frame.expires_at), Qt::ISODateWithMs);
    m_core.typing(frame,
                  std::chrono::milliseconds(expires.isValid() ? QDateTime::currentDateTimeUtc().msecsTo(expires) : 0));
}
