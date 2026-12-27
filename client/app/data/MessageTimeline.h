#pragma once

#include "api/gen/schemas.hpp"
#include "api/messages/messages.hpp"
#include "data/RecordModel.h"

#include <QDateTime>
#include <QHash>
#include <QLocale>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

class AttachmentCache;

class MessageTimeline {
public:
    using Core = driscord::messages::Messages;
    using UserLookup = std::function<QVariantMap(handlers::UserId)>;
    using MentionUsersLookup = std::function<std::vector<handlers::User>()>;
    using MentionRolesLookup = std::function<std::span<const handlers::ServerRole>()>;
    using ChannelStateLookup = std::function<std::pair<bool, bool>()>;
    using OriginLookup = std::function<std::string()>;

    MessageTimeline(handlers::UserId self,
                    AttachmentCache* cache,
                    UserLookup lookupUser,
                    MentionUsersLookup mentionUsers,
                    MentionRolesLookup mentionRoles,
                    ChannelStateLookup channelState,
                    OriginLookup origin,
                    QObject* parent);

    RecordModel* model() const;
    int indexOfId(qlonglong messageId) const;

    void setRoleColors(const QHash<qint64, QString>& colors);
    const QHash<qint64, QString>& roleColors() const;

    void clearCache();
    void trimCache(const Core& core);
    bool invalidateUser(handlers::UserId userId, bool checkMentions = false);
    bool needsRefreshForReads(const Core& core) const;
    void clear();
    void resetWithoutNotify();

    void refresh(const Core& core);
    void refreshAttachment(const Core& core, handlers::AttachmentId attachment);

    QVariantList
    attachments(const Core& core, const handlers::Message& message, const QVariantList& previous = {}) const;
    QVariantList reactions(const handlers::Message& message) const;
    QVariantMap previewFields(const std::optional<handlers::MessagePreview>& preview) const;
    QVariantList summaries(const std::vector<handlers::Message>& messages) const;
    QVariantMap threadRoot(const Core& core) const;
    QVariantMap aimed(const Core& core) const;
    QString systemText(const handlers::Message& message, const QString& name, bool rich = false) const;

    static QString sizeText(qint64 bytes);
    static QString limitText();
    static QString kindText(handlers::SavedGifKind kind);
    static QString systemPhrase(handlers::MessageKind kind, handlers::MessageId message, bool group = false);

private:
    struct Reply;
    Reply replyRecord(const handlers::Message& message, bool channel) const;

    struct Projection {
        handlers::Message source;
        QVariantMap row;
        QDateTime time;
        bool manage = false;
        bool writable = false;
    };

    QString handOut(const Core& core, handlers::AttachmentId attachment, bool preview) const;
    QString plainText(const std::string& content) const;
    QVariantList buildRows(const Core& core);

    const handlers::UserId m_self;
    AttachmentCache* m_cache;
    UserLookup m_lookupUser;
    MentionUsersLookup m_mentionUsers;
    MentionRolesLookup m_mentionRoles;
    ChannelStateLookup m_channelState;
    OriginLookup m_origin;
    RecordModel* m_model;
    QHash<qint64, QString> m_roleColors;
    QVariantList m_rows;
    QMultiHash<qint64, int> m_attachmentRows;
    QHash<qint64, Projection> m_projections;
    std::int64_t m_lastReadBeforeOpen = 0;
    QSet<qint64> m_lastUnreadThreads;
    QDate m_projectionDay;
    QByteArray m_projectionZone;
    QLocale m_projectionLocale;
    bool m_uncachedMentions = false;
    bool m_projecting = false;
    bool m_dirty = false;
    bool m_clearPending = false;
};
