#include "data/MessageTimeline.h"

#include "api/directory/directory.hpp"
#include "api/gifs/provider.hpp"
#include "api/messages/text.hpp"
#include "config.hpp"
#include "data/AttachmentCache.h"
#include "utils/log.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QPointer>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <optional>
#include <utility>

namespace {
    namespace messages = driscord::messages;
    namespace message_config = driscord::message_config;
    namespace gifs = driscord::gifs;

    constexpr qint64 kGroupSeconds = 7 * 60;
    constexpr auto kProjectionBudget = message_config::kCachedConversations * message_config::kCachedMessages;
    constexpr auto kActiveWindow = 2 * kProjectionBudget;
    constexpr qint64 kMegabyte = 1024 * 1024;

    QString trMsg(const char* source, const char* disambiguation = nullptr, int n = -1) {
        return QCoreApplication::translate("Messages", source, disambiguation, n);
    }

    QString text(const std::string& value) { return QString::fromStdString(value); }

    // Fields in QMap order let a reprojection reuse the model's snapshot in one pass.
    QVariantMap projectRecord(const QVariantMap& previous, std::initializer_list<std::pair<QString, QVariant>> fields) {
        if (previous.size() == static_cast<qsizetype>(fields.size())) {
            auto it = previous.cbegin();
            for (const auto& [key, value] : fields) {
                if (it.key() != key || it.value() != value)
                    break;
                ++it;
            }
            if (it == previous.cend())
                return previous;
        }
        QVariantMap record;
        for (const auto& [key, value] : fields) record.insert(record.cend(), key, value);
        return record;
    }

    QString kindText(gifs::LinkedKind kind) {
        switch (kind) {
            case gifs::LinkedKind::Movie:
                return QStringLiteral("movie");
            case gifs::LinkedKind::Picture:
                return QStringLiteral("picture");
        }
        LOG_ERROR() << "[messages] an unknown linked GIF kind" << static_cast<int>(kind);
        return QStringLiteral("movie");
    }

    QString linkedStill(const std::string& content, std::optional<handlers::MessageKind> kind) {
        if (kind)
            return {};
        const auto linked = gifs::linked(content);
        return linked ? text(linked->still) : QString();
    }

    QVariantMap linkedRecord(const std::optional<gifs::Linked>& linked) {
        if (!linked)
            return {{"url", QString()}, {"kind", QString()}, {"width", 0}, {"height", 0}, {"still", QString()}};
        return {{"url", text(linked->url)},
                {"kind", kindText(linked->kind)},
                {"width", linked->width},
                {"height", linked->height},
                {"still", text(linked->still)}};
    }

    QString attachmentKindText(handlers::AttachmentKind kind) {
        switch (kind) {
            case handlers::AttachmentKind::Image:
                return QStringLiteral("image");
            case handlers::AttachmentKind::Gif:
                return QStringLiteral("gif");
            case handlers::AttachmentKind::Animation:
                return QStringLiteral("animation");
            case handlers::AttachmentKind::Video:
                return QStringLiteral("video");
            case handlers::AttachmentKind::Audio:
                return QStringLiteral("audio");
            case handlers::AttachmentKind::File:
            case handlers::AttachmentKind::Unknown:
                return QStringLiteral("file");
        }
        LOG_ERROR() << "[messages] an unknown attachment kind" << static_cast<int>(kind);
        return QStringLiteral("file");
    }

    QString kindName(std::optional<handlers::MessageKind> kind) {
        if (!kind)
            return {};
        switch (*kind) {
            case handlers::MessageKind::MemberJoin:
                return QStringLiteral("join");
            case handlers::MessageKind::MemberLeave:
                return QStringLiteral("leave");
            case handlers::MessageKind::MemberKick:
                return QStringLiteral("kick");
            case handlers::MessageKind::Call:
                return QStringLiteral("call");
            case handlers::MessageKind::Unknown:
                return {};
        }
        LOG_ERROR() << "[messages] an unknown message kind" << static_cast<int>(*kind);
        return {};
    }

    QString kindName(const handlers::Message& message) {
        if (message.conversation_id && message.kind == handlers::MessageKind::MemberJoin)
            return QStringLiteral("group_join");
        if (message.conversation_id && message.kind == handlers::MessageKind::MemberLeave)
            return QStringLiteral("group_leave");
        return kindName(message.kind);
    }

    QString sendState(const handlers::Message& message, handlers::UserId self) {
        if (message.author_id != self || message.kind || message.id.value < 0)
            return {};
        if (message.id.value == 0)
            return QStringLiteral("sending");
        if (!message.read)
            return QStringLiteral("sent");
        return *message.read ? QStringLiteral("read") : QStringLiteral("unread");
    }

    bool missedCall(const handlers::Message& message, handlers::UserId self) {
        if (message.kind != handlers::MessageKind::Call || !message.call ||
            message.call->state != handlers::PrivateCallState::Ended || message.author_id == self)
            return false;
        const auto& call = *message.call;
        return std::ranges::find(call.invited_user_ids, self) != call.invited_user_ids.end() &&
               std::ranges::find(call.participant_ids, self) == call.participant_ids.end();
    }

    QString callDuration(std::int64_t seconds) {
        if (seconds < 60)
            return trMsg("a few seconds");
        if (seconds < 3600)
            return trMsg("%1 min %2 sec").arg(seconds / 60).arg(seconds % 60);
        return trMsg("%1 hr %2 min").arg(seconds / 3600).arg(seconds % 3600 / 60);
    }

    constexpr std::array kJoins{
        QT_TRANSLATE_NOOP("Messages", "%1 just joined the server."),
        QT_TRANSLATE_NOOP("Messages", "Everyone welcome %1!"),
        QT_TRANSLATE_NOOP("Messages", "A wild %1 appeared."),
        QT_TRANSLATE_NOOP("Messages", "%1 hopped into the server."),
        QT_TRANSLATE_NOOP("Messages", "%1 just slid into the server."),
        QT_TRANSLATE_NOOP("Messages", "Glad you're here, %1."),
        QT_TRANSLATE_NOOP("Messages", "%1 just showed up!"),
        QT_TRANSLATE_NOOP("Messages", "Say hi to %1!"),
    };

    QString userLink(handlers::UserId id, const QString& name) {
        return QStringLiteral("<a href=\"user:%1\"><b>%2</b></a>").arg(id.value).arg(name.toHtmlEscaped());
    }

    QString systemDescription(const handlers::Message& message,
                              handlers::UserId self,
                              const QString& name,
                              const QString& actor) {
        if (message.conversation_id && message.kind == handlers::MessageKind::MemberJoin && message.actor_id)
            return trMsg("%2 added %1 to the group.").arg(name, actor);
        if (message.kind == handlers::MessageKind::Call && message.call &&
            message.call->state == handlers::PrivateCallState::Ended) {
            const auto phrase = missedCall(message, self) ? trMsg("You missed a call from %1 that lasted %2.")
                                                          : trMsg("%1 started a call that lasted %2.");
            return phrase.arg(name, callDuration(message.call->duration_seconds));
        }
        return MessageTimeline::systemPhrase(*message.kind, message.id, message.conversation_id.has_value()).arg(name);
    }

    QString attachmentLabel(handlers::AttachmentKind kind) {
        switch (kind) {
            case handlers::AttachmentKind::Image:
                return trMsg("Photo");
            case handlers::AttachmentKind::Gif:
            case handlers::AttachmentKind::Animation:
                return trMsg("GIF");
            case handlers::AttachmentKind::Video:
                return trMsg("Video");
            case handlers::AttachmentKind::Audio:
                return trMsg("Audio");
            case handlers::AttachmentKind::File:
            case handlers::AttachmentKind::Unknown:
                return trMsg("File");
        }
        LOG_ERROR() << "[messages] an unknown attachment kind" << static_cast<int>(kind);
        return trMsg("File");
    }

    QString excerpt(const QString& content,
                    std::optional<handlers::AttachmentKind> attachment,
                    std::optional<handlers::MessageKind> kind,
                    handlers::MessageId message,
                    const QString& name,
                    bool group = false) {
        constexpr qsizetype kExcerpt = 200;
        if (kind)
            return MessageTimeline::systemPhrase(*kind, message, group).arg(name);
        if (gifs::linked(content.toStdString()))
            return trMsg("GIF");
        const auto line = content.simplified();
        if (line.isEmpty() && attachment)
            return attachmentLabel(*attachment);
        return line.size() > kExcerpt ? line.left(kExcerpt - 1) + QChar(0x2026) : line;
    }

    QDateTime localTime(const std::string& stamp) {
        return QDateTime::fromString(text(stamp), Qt::ISODateWithMs).toLocalTime();
    }

    QString timeText(const QDateTime& time, QDate today, const QLocale& locale, const QString& clock) {
        if (!time.isValid())
            return {};
        if (time.date() == today)
            return trMsg("Today at %1").arg(clock);
        if (time.date() == today.addDays(-1))
            return trMsg("Yesterday at %1").arg(clock);
        return locale.toString(time, QLocale::ShortFormat);
    }

    QString dayText(QDate day, const QLocale& locale) {
        return day.isValid() ? locale.toString(day, trMsg("MMMM d, yyyy")) : QString();
    }

} // namespace

MessageTimeline::MessageTimeline(handlers::UserId self,
                                 AttachmentCache* cache,
                                 UserLookup lookupUser,
                                 MentionUsersLookup mentionUsers,
                                 MentionRolesLookup mentionRoles,
                                 ChannelStateLookup channelState,
                                 OriginLookup origin,
                                 QObject* parent)
    : m_self(self)
    , m_cache(cache)
    , m_lookupUser(std::move(lookupUser))
    , m_mentionUsers(std::move(mentionUsers))
    , m_mentionRoles(std::move(mentionRoles))
    , m_channelState(std::move(channelState))
    , m_origin(std::move(origin))
    , m_model(new RecordModel({"id",
                               "authorId",
                               "displayName",
                               "forwardedAuthor",
                               "avatarUrl",
                               "avatarFrame",
                               "displayNameStyle",
                               "displayNameFont",
                               "displayNameColor",
                               "roleColor",
                               "serverTag",
                               "serverTagIcon",
                               "serverTagColor",
                               "serverTagServerName",
                               "html",
                               "text",
                               "time",
                               "clockTime",
                               "day",
                               "firstUnread",
                               "grouped",
                               "edited",
                               "mine",
                               "pending",
                               "sendState",
                               "canEdit",
                               "canDelete",
                               "attachments",
                               "kind",
                               "missedCall",
                               "reactions",
                               "replyId",
                               "replyAuthorId",
                               "replyAuthorName",
                               "replyAvatar",
                               "replyColor",
                               "replyExcerpt",
                               "replyAttachment",
                               "replyDeleted",
                               "replyKind",
                               "replyGif",
                               "threadRootId",
                               "threadReplyCount",
                               "threadUnread",
                               "linked",
                               "channelLink",
                               "inviteCode"},
                              parent)) {}

RecordModel* MessageTimeline::model() const { return m_model; }

int MessageTimeline::indexOfId(qlonglong messageId) const {
    return messageId > 0 ? m_model->indexOfId(QVariant::fromValue(messageId)) : -1;
}

void MessageTimeline::setRoleColors(const QHash<qint64, QString>& colors) { m_roleColors = colors; }

const QHash<qint64, QString>& MessageTimeline::roleColors() const { return m_roleColors; }

void MessageTimeline::clearCache() { m_projections.clear(); }

void MessageTimeline::trimCache(const Core& core) {
    if (m_projections.isEmpty())
        return;

    QSet<qint64> activeIds;
    const auto& committed = core.messages();
    const auto keep = std::min(kActiveWindow, committed.size());
    activeIds.reserve(static_cast<qsizetype>(keep));
    for (std::size_t i = 0; i < keep; ++i) activeIds.insert(committed[i].id.value);

    for (auto it = m_projections.begin(); it != m_projections.end();) {
        if (!activeIds.contains(it.key()))
            it = m_projections.erase(it);
        else
            ++it;
    }
    if (m_projections.capacity() > 2 * m_projections.size())
        m_projections.squeeze();
}

bool MessageTimeline::needsRefreshForReads(const Core& core) const {
    if (m_projecting || m_dirty)
        return true;
    if (core.read_before_open() != m_lastReadBeforeOpen)
        return true;

    qsizetype unreadCount = 0;
    for (const auto& message : core.messages()) {
        const bool unread = core.thread_unread(message.id);
        if (unread != m_lastUnreadThreads.contains(message.id.value))
            return true;
        if (unread)
            ++unreadCount;
    }
    return unreadCount != m_lastUnreadThreads.size();
}

bool MessageTimeline::invalidateUser(handlers::UserId userId, bool checkMentions) {
    bool invalidated = checkMentions && m_uncachedMentions;
    for (auto it = m_projections.begin(); it != m_projections.end();) {
        const auto& message = it->source;
        const bool referenced =
            message.author_id == userId || message.actor_id == userId ||
            (message.reply_to && message.reply_to->author_id == userId) ||
            (message.reactions && std::ranges::any_of(*message.reactions,
                                                      [userId](const handlers::Reaction& reaction) {
                                                          return std::ranges::find(reaction.user_ids, userId) !=
                                                                 reaction.user_ids.end();
                                                      })) ||
            (checkMentions && message.content.find('@') != std::string::npos);
        if (referenced) {
            it = m_projections.erase(it);
            invalidated = true;
        } else {
            ++it;
        }
    }
    return invalidated;
}

void MessageTimeline::resetWithoutNotify() {
    m_projections.clear();
    m_rows.clear();
    m_attachmentRows.clear();
    m_uncachedMentions = false;
    m_lastReadBeforeOpen = 0;
    m_lastUnreadThreads.clear();
    m_dirty = false;
    m_clearPending = false;
}

void MessageTimeline::clear() {
    m_projections.clear();
    m_rows.clear();
    m_attachmentRows.clear();
    m_uncachedMentions = false;
    m_lastReadBeforeOpen = 0;
    m_lastUnreadThreads.clear();
    if (m_projecting) {
        m_dirty = true;
        m_clearPending = true;
        m_model->setRecords({});
        return;
    }
    m_dirty = false;
    m_clearPending = false;
    m_projecting = true;
    const QPointer<RecordModel> alive(m_model);
    m_model->setRecords({});
    if (alive)
        m_projecting = false;
}

QString MessageTimeline::sizeText(qint64 bytes) {
    const QLocale locale;
    if (bytes < 1024)
        return trMsg("%1 B").arg(locale.toString(bytes));
    if (bytes < kMegabyte)
        return trMsg("%1 KB").arg(locale.toString(qRound64(static_cast<double>(bytes) / 1024)));
    return trMsg("%1 MB").arg(locale.toString(static_cast<double>(bytes) / kMegabyte, 'f', 1));
}

QString MessageTimeline::limitText() {
    return trMsg("%1 MB").arg(QLocale().toString(message_config::kFileBytes / kMegabyte));
}

QString MessageTimeline::kindText(handlers::SavedGifKind kind) {
    switch (kind) {
        case handlers::SavedGifKind::Gif:
            return QStringLiteral("gif");
        case handlers::SavedGifKind::Animation:
        case handlers::SavedGifKind::Unknown:
            return QStringLiteral("animation");
    }
    LOG_ERROR() << "[messages] an unknown saved gif kind" << static_cast<int>(kind);
    return QStringLiteral("animation");
}

QString MessageTimeline::systemPhrase(handlers::MessageKind kind, handlers::MessageId message, bool group) {
    switch (kind) {
        case handlers::MessageKind::MemberJoin:
            return group ? trMsg("%1 joined the group.")
                         : trMsg(kJoins[static_cast<std::size_t>(message.value) % kJoins.size()]);
        case handlers::MessageKind::MemberLeave:
            return group ? trMsg("%1 left the group.") : trMsg("%1 left the server.");
        case handlers::MessageKind::MemberKick:
            return group ? trMsg("%1 was removed from the group.") : trMsg("%1 was kicked from the server.");
        case handlers::MessageKind::Call:
            return trMsg("%1 started a call.");
        case handlers::MessageKind::Unknown:
            return QStringLiteral("%1");
    }
    LOG_ERROR() << "[messages] an unknown message kind" << static_cast<int>(kind);
    return QStringLiteral("%1");
}

QString MessageTimeline::handOut(const Core& core, handlers::AttachmentId attachment, bool preview) const {
    return m_cache->handOut(core.file(attachment, preview));
}

QString MessageTimeline::plainText(const std::string& content) const {
    return text(messages::to_plain(content, m_mentionRoles()));
}

QString MessageTimeline::systemText(const handlers::Message& message, const QString& name, bool rich) const {
    const auto actorName =
        message.actor_id
            ? m_lookupUser(*message.actor_id).value(QStringLiteral("displayName"), trMsg("Unknown user")).toString()
            : QString();
    return systemDescription(message,
                             m_self,
                             rich ? userLink(message.author_id, name) : name,
                             rich && message.actor_id ? userLink(*message.actor_id, actorName) : actorName);
}

QVariantList
MessageTimeline::attachments(const Core& core, const handlers::Message& message, const QVariantList& previous) const {
    QVariantList records;
    records.reserve(static_cast<qsizetype>(message.attachments.size()));
    for (const auto& attachment : message.attachments) {
        const auto progress = core.progress(attachment.id, false);
        // The UI displays whole percentages. Keep terminal states synchronous.
        records.append(
            projectRecord(previous.value(records.size()).toMap(),
                          {
                              {QStringLiteral("artist"), attachment.artist ? text(*attachment.artist) : QString()},
                              {QStringLiteral("bytes"), static_cast<qlonglong>(attachment.size)},
                              {QStringLiteral("height"), static_cast<int>(attachment.height.value_or(0))},
                              {QStringLiteral("id"), static_cast<qlonglong>(attachment.id.value)},
                              {QStringLiteral("kind"), attachmentKindText(attachment.kind)},
                              {QStringLiteral("name"), text(attachment.filename)},
                              {QStringLiteral("preview"), handOut(core, attachment.id, true)},
                              {QStringLiteral("progress"), progress ? qRound(*progress * 100) / 100.0 : -1.0},
                              {QStringLiteral("sizeText"), sizeText(attachment.size)},
                              {QStringLiteral("source"), handOut(core, attachment.id, false)},
                              {QStringLiteral("title"), attachment.title ? text(*attachment.title) : QString()},
                              {QStringLiteral("width"), static_cast<int>(attachment.width.value_or(0))},
                          }));
    }
    return records;
}

QVariantList MessageTimeline::reactions(const handlers::Message& message) const {
    if (!message.reactions)
        return {};
    constexpr std::size_t kNamed = 3;
    QVariantList records;
    records.reserve(static_cast<qsizetype>(message.reactions->size()));
    for (const auto& reaction : *message.reactions) {
        QVariantList ids;
        ids.reserve(static_cast<qsizetype>(reaction.user_ids.size()));
        bool mine = false;
        for (const auto id : reaction.user_ids) {
            ids.append(static_cast<int>(id.value));
            mine = mine || id == m_self;
        }

        QStringList names;
        for (std::size_t at = 0; at < std::min(kNamed, reaction.user_ids.size()); ++at)
            names.append(m_lookupUser(reaction.user_ids[at])
                             .value(QStringLiteral("displayName"), trMsg("Unknown user"))
                             .toString());
        const auto others = static_cast<int>(reaction.user_ids.size() - static_cast<std::size_t>(names.size()));
        const auto graphic = text(std::string(messages::emoji_graphic(reaction.emoji)));
        records.append(QVariantMap{
            {"emoji", text(reaction.emoji)},
            {"graphic", graphic.isEmpty() ? QString() : QStringLiteral("qrc:/emoji/svg/%1.svg").arg(graphic)},
            {"count", static_cast<int>(reaction.user_ids.size())},
            {"mine", mine},
            {"userIds", ids},
            {"who",
             others > 0 ? trMsg("%1 and %n more", nullptr, others).arg(names.join(QStringLiteral(", ")))
                        : QLocale().createSeparatedList(names)},
        });
    }
    return records;
}

struct MessageTimeline::Reply {
    qlonglong id = -1;
    int authorId = -1;
    QString authorName;
    QString avatar;
    QString color;
    QString excerpt;
    QString attachment;
    bool deleted = false;
    QString kind;
    QString gif;
};

MessageTimeline::Reply MessageTimeline::replyRecord(const handlers::Message& message, bool channel) const {
    if (!message.reply_to)
        return {};
    const auto& reply = *message.reply_to;
    const bool quoted = reply.quoted.value_or(false);
    const auto author = reply.author_id ? m_lookupUser(*reply.author_id) : QVariantMap{};
    const auto name =
        reply.author_id ? author.value(QStringLiteral("displayName"), trMsg("Unknown user")).toString() : QString();
    return {
        .id = static_cast<qlonglong>(reply.id.value),
        .authorId = reply.author_id ? static_cast<int>(reply.author_id->value) : -1,
        .authorName = name,
        .avatar = author.value(QStringLiteral("avatarUrl")).toString(),
        .color = channel && reply.author_id ? m_roleColors.value(reply.author_id->value) : QString(),
        .excerpt = reply.author_id ? quoted ? text(reply.excerpt.value_or(std::string()))
                                            : excerpt(plainText(reply.excerpt.value_or(std::string())),
                                                      reply.attachment,
                                                      reply.kind,
                                                      reply.id,
                                                      name,
                                                      message.conversation_id.has_value())
                                   : QString(),
        .attachment = !quoted && reply.attachment ? attachmentKindText(*reply.attachment) : QString(),
        .deleted = !reply.author_id.has_value(),
        .kind = kindName(reply.kind),
        .gif = reply.author_id && !quoted ? linkedStill(reply.excerpt.value_or(std::string()), reply.kind) : QString(),
    };
}

QVariantMap MessageTimeline::previewFields(const std::optional<handlers::MessagePreview>& preview) const {
    if (!preview)
        return {{"preview", QString()}, {"author", QString()}, {"timestamp", QString()}};
    const auto author =
        preview->author_id == m_self
            ? trMsg("You")
            : m_lookupUser(preview->author_id).value(QStringLiteral("displayName"), trMsg("Unknown user")).toString();
    auto body = text(messages::to_plain(preview->content)).simplified();
    if (preview->kind)
        body = *preview->kind == handlers::MessageKind::Call ? trMsg("Voice call")
                                                             : systemPhrase(*preview->kind, {}, true).arg(author);
    else if (gifs::linked(preview->content))
        body = trMsg("Sent a GIF");
    else if (body.isEmpty() && preview->has_attachments)
        body = trMsg("Sent an attachment");
    return {{"preview", body}, {"author", author}, {"timestamp", text(preview->created_at)}};
}

QVariantList MessageTimeline::summaries(const std::vector<handlers::Message>& messages) const {
    QVariantList rows;
    const QLocale locale;
    const auto today = QDate::currentDate();
    for (const auto& message : messages) {
        const auto name =
            m_lookupUser(message.author_id)
                .value(QStringLiteral("displayName"), message.kind ? text(message.content) : trMsg("Unknown user"))
                .toString();
        const auto attachment =
            message.attachments.empty() ? std::nullopt : std::optional(message.attachments.front().kind);
        const auto time = localTime(message.created_at);
        rows.append(QVariantMap{
            {"id", qlonglong(message.id.value)},
            {"author", name},
            {"text",
             message.kind ? systemText(message, name)
                          : excerpt(plainText(message.content), attachment, message.kind, message.id, name)},
            {"gif", linkedStill(message.content, message.kind)},
            {"time", timeText(time, today, locale, locale.toString(time.time(), QLocale::ShortFormat))}});
    }
    return rows;
}

QVariantMap MessageTimeline::threadRoot(const Core& core) const {
    if (!core.thread_root())
        return {};
    const auto& message = core.thread_message();
    const auto author = m_lookupUser(message.author_id);
    const auto name =
        author.value(QStringLiteral("displayName"), message.kind ? text(message.content) : trMsg("Unknown user"))
            .toString();
    const auto first = message.attachments.empty() ? std::nullopt : std::optional(message.attachments.front().kind);
    return {{"id", static_cast<qlonglong>(message.id.value)},
            {"displayName", name},
            {"avatarUrl", author.value(QStringLiteral("avatarUrl"), QString())},
            {"roleColor", m_roleColors.value(message.author_id.value)},
            {"text",
             message.kind ? systemText(message, name)
                          : excerpt(plainText(message.content), first, message.kind, message.id, name)},
            {"threadReplyCount", static_cast<qlonglong>(message.thread_reply_count.value_or(0))}};
}

QVariantMap MessageTimeline::aimed(const Core& core) const {
    if (core.composing() == Core::Composing::New)
        return {{"id", -1LL},
                {"authorId", -1},
                {"displayName", QString()},
                {"text", QString()},
                {"excerpt", QString()}};
    const auto& message = core.aimed();
    const auto& quote = core.aimed_quote();
    const auto name =
        m_lookupUser(message.author_id)
            .value(QStringLiteral("displayName"), message.kind ? text(message.content) : trMsg("Unknown user"))
            .toString();
    const auto first = message.attachments.empty() ? std::nullopt : std::optional(message.attachments.front().kind);
    return {
        {"id", static_cast<qlonglong>(message.id.value)},
        {"authorId", static_cast<int>(message.author_id.value)},
        {"displayName", name},
        {"text", text(message.content)},
        {"excerpt",
         quote          ? text(*quote)
         : message.kind ? systemText(message, name)
                        : excerpt(plainText(message.content), first, message.kind, message.id, name)},
    };
}

QVariantList MessageTimeline::buildRows(const Core& core) {
    const auto* pendingMessage = core.pending_message();
    const auto& committed = core.messages();
    const std::size_t pendingCount = pendingMessage ? 1 : 0;
    const std::size_t totalCount = pendingCount + committed.size();
    const auto messageAt = [pendingMessage, &committed, pendingCount](std::size_t at) -> const handlers::Message& {
        return pendingMessage && at == 0 ? *pendingMessage : committed[at - pendingCount];
    };

    const auto [inChannel, manage] = m_channelState();
    const bool writable = core.live() && !core.restored();
    const QDate today = QDate::currentDate();
    const QLocale locale;
    const auto zone = QTimeZone::systemTimeZoneId();
    static const QVariantMap kEmptyChannelLink{
        {"serverId", -1},
        {"channelId", -1},
        {"roomId", 0},
        {"floor", 0},
    };
    static const QVariantMap kEmptyLinked = linkedRecord(std::nullopt);
    if (m_projectionDay != today || m_projectionZone != zone || m_projectionLocale != locale) {
        m_projectionLocale = locale;
        m_projectionDay = today;
        m_projectionZone = zone;
        m_projections.clear();
    }
    const auto origin = m_origin();
    const auto mentionRoles = m_mentionRoles();
    std::optional<std::vector<handlers::User>> mentionUsers;
    std::optional<messages::HtmlMentions> mentions;
    const auto html = [&](const std::string& content) {
        if (content.find('@') == std::string::npos)
            return text(messages::to_html(content));
        // An incremental refresh usually formats just one message.
        if (!mentionUsers) {
            mentionUsers = m_mentionUsers();
            return text(messages::to_html(content, *mentionUsers, mentionRoles));
        }
        if (!mentions)
            mentions.emplace(*mentionUsers, mentionRoles);
        return text(mentions->to_html(content));
    };

    std::vector<QDateTime> times;
    times.reserve(totalCount);
    for (std::size_t at = 0; at < totalCount; ++at) {
        const auto& message = messageAt(at);
        if (message.id.value == 0) {
            times.push_back(QDateTime::currentDateTime());
            continue;
        }
        if (at > pendingCount && messageAt(at - 1).created_at == message.created_at) {
            times.push_back(times.back());
            continue;
        }
        const auto cached = m_projections.constFind(message.id.value);
        if (cached != m_projections.cend() && cached->source.created_at == message.created_at)
            times.push_back(cached->time);
        else
            times.push_back(localTime(message.created_at));
    }

    std::optional<std::size_t> unread;
    const auto mark = core.read_before_open();
    m_lastReadBeforeOpen = mark;
    m_lastUnreadThreads.clear();
    if (mark > 0) {
        std::optional<std::size_t> above;
        for (std::size_t pos = totalCount; pos > 0; --pos) {
            if (messageAt(pos - 1).id.value > mark) {
                above = pos - 1;
                break;
            }
        }
        if (above && (*above + 1 != totalCount || !core.has_more())) {
            for (std::size_t pos = *above + 1; pos > 0; --pos) {
                if (messageAt(pos - 1).author_id != m_self) {
                    unread = pos - 1;
                    break;
                }
            }
        }
    }

    QDateTime formattedTime;
    QString clock;
    QString timestamp;
    QVariantList rows;
    rows.reserve(static_cast<qsizetype>(totalCount));
    m_attachmentRows.clear();
    m_uncachedMentions = false;
    if (m_projections.isEmpty())
        m_projections.reserve(static_cast<qsizetype>(std::min(committed.size(), kActiveWindow)));
    for (std::size_t at = 0; at < totalCount; ++at) {
        const auto& message = messageAt(at);
        for (const auto& file : message.attachments) m_attachmentRows.insert(file.id.value, static_cast<int>(at));
        const bool pending = message.id.value == 0;
        // invalidateUser only visits projections. A rename may also affect an older visible row.
        const bool cacheable = !pending && at - pendingCount < kActiveWindow;
        if (!cacheable && message.content.find('@') != std::string::npos)
            m_uncachedMentions = true;
        const auto& time = times[at];
        const bool oldest = at + 1 == totalCount;
        const bool newDay = oldest ? !core.has_more() : times[at + 1].date() != time.date();
        const bool firstUnread = unread == at;
        const bool threadUnread = core.thread_unread(message.id);
        if (!pending && threadUnread)
            m_lastUnreadThreads.insert(message.id.value);
        const auto kind = kindName(message);
        // A system message stands alone: nothing groups into it, nor it into another.
        const bool grouped = !oldest && !newDay && !firstUnread && kind.isEmpty() && !message.reply_to &&
                             kindName(messageAt(at + 1)).isEmpty() &&
                             messageAt(at + 1).author_id == message.author_id && time.isValid() &&
                             times[at + 1].isValid() && qAbs(times[at + 1].secsTo(time)) <= kGroupSeconds;
        const bool mine = message.author_id == m_self;
        const auto projected = m_projections.find(message.id.value);
        if (!pending && projected != m_projections.end() && projected->manage == manage &&
            projected->writable == writable && projected->source == message) {
            auto row = projected->row;
            const auto day = newDay ? dayText(time.date(), locale) : QString();
            const auto roleColor = inChannel ? m_roleColors.value(message.author_id.value) : QString();
            const auto replyColor = inChannel && message.reply_to && message.reply_to->author_id
                                        ? m_roleColors.value(message.reply_to->author_id->value)
                                        : QString();
            if (row.value(QStringLiteral("day")).toString() != day ||
                row.value(QStringLiteral("firstUnread")).toBool() != firstUnread ||
                row.value(QStringLiteral("grouped")).toBool() != grouped ||
                row.value(QStringLiteral("threadUnread")).toBool() != threadUnread ||
                row.value(QStringLiteral("roleColor")).toString() != roleColor ||
                row.value(QStringLiteral("replyColor")).toString() != replyColor) {
                row.insert(QStringLiteral("day"), day);
                row.insert(QStringLiteral("firstUnread"), firstUnread);
                row.insert(QStringLiteral("grouped"), grouped);
                row.insert(QStringLiteral("threadUnread"), threadUnread);
                row.insert(QStringLiteral("roleColor"), roleColor);
                row.insert(QStringLiteral("replyColor"), replyColor);
            }
            if (!message.attachments.empty()) {
                const auto existingAttachments = row.value(QStringLiteral("attachments")).toList();
                bool attachmentsDirty =
                    static_cast<std::size_t>(existingAttachments.size()) != message.attachments.size();
                if (!attachmentsDirty) {
                    for (std::size_t idx = 0; idx < message.attachments.size(); ++idx) {
                        const auto& att = message.attachments[idx];
                        const auto existingMap = existingAttachments[static_cast<qsizetype>(idx)].toMap();
                        const auto p = core.progress(att.id, false);
                        const double progress = p ? qRound(*p * 100) / 100.0 : -1.0;
                        const QString preview = handOut(core, att.id, true);
                        const QString source = handOut(core, att.id, false);
                        if (existingMap.value(QStringLiteral("progress")).toDouble() != progress ||
                            existingMap.value(QStringLiteral("preview")).toString() != preview ||
                            existingMap.value(QStringLiteral("source")).toString() != source) {
                            attachmentsDirty = true;
                            break;
                        }
                    }
                }
                if (attachmentsDirty) {
                    auto refreshedAttachments = attachments(core, message);
                    if (existingAttachments != refreshedAttachments)
                        row.insert(QStringLiteral("attachments"), std::move(refreshedAttachments));
                }
            }
            projected->row = row;
            rows.append(std::move(row));
            continue;
        }
        const auto author = m_lookupUser(message.author_id);
        const auto previous = m_rows.value(static_cast<qsizetype>(at)).toMap();
        if (time != formattedTime) {
            formattedTime = time;
            clock = time.isValid() ? locale.toString(time.time(), QLocale::ShortFormat) : QString();
            timestamp = timeText(time, today, locale, clock);
        }
        // A member who left is often gone from the cache: their name at the time stands in.
        const auto displayName = author.constFind(QStringLiteral("displayName"));
        const auto name = displayName != author.cend() ? displayName->toString()
                          : message.kind               ? text(message.content)
                                                       : trMsg("Unknown user");
        const bool maybeUrl = !message.kind && message.content.find("://") != std::string::npos;
        // A message that is only a GIF link shows the GIF in place of its text.
        const auto linked = maybeUrl ? gifs::linked(message.content) : std::nullopt;
        // A message that is only a link to a channel of ours shows as its card.
        const auto spaceLink = maybeUrl && !linked
                                   ? driscord::directory::Directory::space_room_link(message.content, origin)
                                   : std::nullopt;
        const auto channelLink = spaceLink ? std::optional(std::pair{spaceLink->server, spaceLink->channel})
                                 : maybeUrl && !linked
                                     ? driscord::directory::Directory::channel_link(message.content, origin)
                                     : std::nullopt;
        // Likewise an invite link; a bare code stays text.
        const auto invite = !maybeUrl || linked || channelLink || message.content.find("/invites/") == std::string::npos
                                ? std::nullopt
                                : driscord::directory::Directory::invite_code(message.content, origin);
        const auto reply = replyRecord(message, inChannel);
        auto row = projectRecord(
            previous,
            {
                {QStringLiteral("attachments"),
                 message.attachments.empty()
                     ? QVariantList{}
                     : attachments(core, message, previous.value(QStringLiteral("attachments")).toList())},
                {QStringLiteral("authorId"), static_cast<int>(message.author_id.value)},
                {QStringLiteral("avatarFrame"), author.value(QStringLiteral("avatarFrame"), QString())},
                {QStringLiteral("avatarUrl"), author.value(QStringLiteral("avatarUrl"), QString())},
                {QStringLiteral("canDelete"), writable && !pending && (message.kind ? manage : mine || manage)},
                {QStringLiteral("canEdit"), core.can_edit(message)},
                {QStringLiteral("channelLink"),
                 channelLink || spaceLink
                     ? QVariantMap{{"serverId", channelLink ? static_cast<int>(channelLink->first.value) : -1},
                                   {"channelId", channelLink ? static_cast<int>(channelLink->second.value) : -1},
                                   {"roomId", spaceLink ? spaceLink->room : 0},
                                   {"floor", spaceLink ? spaceLink->floor : 0}}
                     : kEmptyChannelLink},
                {QStringLiteral("clockTime"), clock},
                {QStringLiteral("day"), newDay ? dayText(time.date(), locale) : QString()},
                {QStringLiteral("displayName"), name},
                {QStringLiteral("displayNameColor"), author.value(QStringLiteral("displayNameColor"), QString())},
                {QStringLiteral("displayNameFont"), author.value(QStringLiteral("displayNameFont"), QString())},
                {QStringLiteral("displayNameStyle"), author.value(QStringLiteral("displayNameStyle"), QString())},
                {QStringLiteral("edited"), message.edited_at.has_value()},
                {QStringLiteral("firstUnread"), firstUnread},
                {QStringLiteral("forwardedAuthor"),
                 message.forwarded ? text(message.forwarded->author_name) : QString()},
                {QStringLiteral("grouped"), grouped},
                {QStringLiteral("html"),
                 message.kind                      ? systemText(message, name, true)
                 : linked || channelLink || invite ? QString()
                                                   : html(message.content)},
                {QStringLiteral("id"), static_cast<qlonglong>(message.id.value)},
                {QStringLiteral("inviteCode"),
                 invite ? QString::fromUtf8(invite->data(), static_cast<qsizetype>(invite->size())) : QString()},
                {QStringLiteral("kind"), kind},
                {QStringLiteral("linked"), linked ? linkedRecord(linked) : kEmptyLinked},
                {QStringLiteral("mine"), mine},
                {QStringLiteral("missedCall"), missedCall(message, m_self)},
                {QStringLiteral("pending"), pending},
                {QStringLiteral("reactions"), reactions(message)},
                {QStringLiteral("replyAttachment"), reply.attachment},
                {QStringLiteral("replyAuthorId"), reply.authorId},
                {QStringLiteral("replyAuthorName"), reply.authorName},
                {QStringLiteral("replyAvatar"), reply.avatar},
                {QStringLiteral("replyColor"), reply.color},
                {QStringLiteral("replyDeleted"), reply.deleted},
                {QStringLiteral("replyExcerpt"), reply.excerpt},
                {QStringLiteral("replyGif"), reply.gif},
                {QStringLiteral("replyId"), reply.id},
                {QStringLiteral("replyKind"), reply.kind},
                {QStringLiteral("roleColor"), inChannel ? m_roleColors.value(message.author_id.value) : QString()},
                {QStringLiteral("sendState"), sendState(message, m_self)},
                {QStringLiteral("serverTag"), author.value(QStringLiteral("serverTag"), QString())},
                {QStringLiteral("serverTagColor"), author.value(QStringLiteral("serverTagColor"), QString())},
                {QStringLiteral("serverTagIcon"), author.value(QStringLiteral("serverTagIcon"), QString())},
                {QStringLiteral("serverTagServerName"), author.value(QStringLiteral("serverTagServerName"), QString())},
                {QStringLiteral("text"),
                 message.kind && (message.conversation_id || message.kind == handlers::MessageKind::Call)
                     ? systemText(message, name)
                     : text(message.content)},
                {QStringLiteral("threadReplyCount"), static_cast<qlonglong>(message.thread_reply_count.value_or(0))},
                {QStringLiteral("threadRootId"),
                 static_cast<qlonglong>(message.thread_root_id ? message.thread_root_id->value : -1)},
                {QStringLiteral("threadUnread"), threadUnread},
                {QStringLiteral("time"), timestamp},
            });
        if (cacheable) {
            m_projections.insert(message.id.value,
                                 Projection{
                                     .source = message,
                                     .row = row,
                                     .time = time,
                                     .manage = manage,
                                     .writable = writable,
                                 });
        }
        rows.append(std::move(row));
    }
    // Never evict active rows mid-pass. An older page would otherwise evict
    // the very next rows to be visited, invalidating the entire projection.
    const auto capacity = std::clamp(committed.size(), kProjectionBudget, kActiveWindow);
    if (static_cast<std::size_t>(m_projections.size()) > capacity)
        trimCache(core);
    return rows;
}

void MessageTimeline::refresh(const Core& core) {
    if (m_projecting) {
        m_dirty = true;
        return;
    }

    m_projecting = true;
    const QPointer<RecordModel> alive(m_model);
    for (;;) {
        m_dirty = false;
        if (m_clearPending || core.ended()) {
            m_clearPending = false;
            m_projections.clear();
            m_rows.clear();
            m_attachmentRows.clear();
            m_uncachedMentions = false;
            m_model->setRecords({});
            if (!alive)
                return;
            if (!m_dirty)
                break;
            continue;
        }
        auto previous = std::exchange(m_rows, buildRows(core));
        m_model->setRecords(m_rows, &previous);
        if (!alive)
            return;
        if (!m_dirty)
            break;
    }
    m_projecting = false;
}

void MessageTimeline::refreshAttachment(const Core& core, handlers::AttachmentId attachment) {
    if (m_projecting) {
        m_dirty = true;
        return;
    }

    const auto* pending = core.pending_message();
    const auto& committed = core.messages();
    const std::size_t pendingCount = pending ? 1 : 0;
    if (static_cast<std::size_t>(m_rows.size()) != pendingCount + committed.size() ||
        m_model->count() != m_rows.size()) {
        refresh(core);
        return;
    }

    QList<std::pair<int, QVariantList>> updates;
    const auto [first, last] = std::as_const(m_attachmentRows).equal_range(attachment.value);
    for (auto it = first; it != last; ++it) {
        const auto index = it.value();
        const auto& message =
            pending && index == 0 ? *pending : committed[static_cast<std::size_t>(index) - pendingCount];
        const auto row = m_rows.at(index).toMap();
        if (row.value(QStringLiteral("id")).toLongLong() != message.id.value) {
            refresh(core);
            return;
        }

        auto files = attachments(core, message);
        if (row.value(QStringLiteral("attachments")).toList() != files)
            updates.append({index, std::move(files)});
    }
    if (updates.isEmpty())
        return;

    m_projecting = true;
    const QPointer<RecordModel> alive(m_model);
    for (const auto& [index, files] : std::as_const(updates)) {
        // Keep the snapshot aligned with the model even when a signal
        // interrupts this batch and schedules a full refresh.
        auto row = m_rows.at(index).toMap();
        const auto id = row.value(QStringLiteral("id"));
        row.insert(QStringLiteral("attachments"), files);
        m_rows[index] = row;
        auto cached = m_projections.find(id.toLongLong());
        if (cached != m_projections.end())
            cached->row = row;
        m_model->updateField(id, QStringLiteral("attachments"), files);
        if (!alive)
            return;
        if (m_dirty || m_clearPending)
            break;
    }
    const bool needsDrain = m_dirty || m_clearPending;
    m_projecting = false;
    if (needsDrain)
        refresh(core);
}
