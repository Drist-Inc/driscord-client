#pragma once

#include "api/messages/text.hpp"
#include "data/Emoji.h"
#include "data/GifSearch.h"
#include "data/RecordModel.h"
#include "media/AttachmentMediaPlayer.h"
#include "mocks/MockProperty.h"

#include <QByteArray>
#include <QFile>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <functional>
#include <utility>

class MockMessages final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("RegisterEnumClassesUnscoped", "false")
    Q_PROPERTY(bool forwarding READ forwarding WRITE setForwarding NOTIFY forwardChanged)
    Q_PROPERTY(QString forwardError READ forwardError WRITE setForwardError NOTIFY forwardChanged)
    Q_PROPERTY(QVariantMap currentLocation READ currentLocation WRITE setCurrentLocation NOTIFY placeChanged)
    Q_PROPERTY(QVariantList forwardDestinations READ forwardDestinations NOTIFY forwardDestinationsChanged)
    Q_PROPERTY(int maxForwardMessages READ maxForwardMessages CONSTANT)
    Q_PROPERTY(QVariantList searchResults READ searchResults WRITE setSearchResults NOTIFY discoveryChanged)
    Q_PROPERTY(QVariantList pinnedMessages READ pinnedMessages WRITE setPinnedMessages NOTIFY discoveryChanged)
    Q_PROPERTY(bool searching READ searching WRITE setSearching NOTIFY discoveryChanged)
    Q_PROPERTY(bool loadingPins READ loadingPins WRITE setLoadingPins NOTIFY discoveryChanged)
    Q_PROPERTY(bool pinsFailed READ pinsFailed WRITE setPinsFailed NOTIFY discoveryChanged)
    Q_PROPERTY(bool browseFailed READ browseFailed WRITE setBrowseFailed NOTIFY discoveryChanged)
    Q_PROPERTY(bool hasMoreResults READ hasMoreResults WRITE setHasMoreResults NOTIFY discoveryChanged)
    Q_PROPERTY(bool hasMorePins READ hasMorePins WRITE setHasMorePins NOTIFY discoveryChanged)
    Q_PROPERTY(bool inContext READ inContext WRITE setInContext NOTIFY conversationChanged)
    Q_PROPERTY(bool inThread READ inThread WRITE setInThread NOTIFY conversationChanged)
    Q_PROPERTY(QVariantMap threadRoot READ threadRoot WRITE setThreadRoot NOTIFY conversationChanged)
    Q_PROPERTY(bool canPin READ canPin WRITE setCanPin NOTIFY composerChanged)
    Q_PROPERTY(QString typingText READ typingText WRITE setTypingText NOTIFY typingChanged)
    Q_PROPERTY(RecordModel* messages READ messages CONSTANT)
    Q_PROPERTY(RecordModel* conversations READ conversations CONSTANT)
    Q_PROPERTY(RecordModel* textChannels READ textChannels CONSTANT)
    Q_PROPERTY(QVariantMap serverPreviews MEMBER serverPreviews_ NOTIFY readsChanged)
    Q_PROPERTY(QVariantMap voiceChannelUnread READ voiceChannelUnread WRITE setVoiceChannelUnread NOTIFY readsChanged)
    Q_PROPERTY(RecordModel* uploads READ uploads CONSTANT)
    Q_PROPERTY(RecordModel* blockedUsers READ blockedUsers CONSTANT)
    Q_PROPERTY(RecordModel* gifs READ gifs CONSTANT)
    Q_PROPERTY(bool gifsLoaded READ gifsLoaded WRITE setGifsLoaded NOTIFY gifsChanged)
    Q_PROPERTY(bool gifUploading READ gifUploading WRITE setGifUploading NOTIFY gifUploadChanged)
    Q_PROPERTY(double gifUploadProgress READ gifUploadProgress WRITE setGifUploadProgress NOTIFY gifUploadChanged)
    Q_PROPERTY(QString gifUploadError READ gifUploadError WRITE setGifUploadError NOTIFY gifUploadChanged)
    Q_PROPERTY(QVariantMap savedGifs READ savedGifs WRITE setSavedGifs NOTIFY gifsChanged)
    Q_PROPERTY(Emoji* emoji READ emoji CONSTANT)
    Q_PROPERTY(GifSearch* gifSearch READ gifSearch CONSTANT)
    Q_PROPERTY(Place place READ place WRITE setPlace NOTIFY placeChanged)
    Q_PROPERTY(NotificationMode notificationMode READ notificationMode WRITE setNotificationMode NOTIFY
                   notificationModeChanged)
    Q_PROPERTY(int peerId READ peerId WRITE setPeerId NOTIFY placeChanged)
    Q_PROPERTY(bool savedMessages READ savedMessages WRITE setSavedMessages NOTIFY placeChanged)
    Q_PROPERTY(int channelId READ channelId WRITE setChannelId NOTIFY placeChanged)
    Q_PROPERTY(QString title READ title WRITE setTitle NOTIFY placeChanged)
    Q_PROPERTY(QString subtitle READ subtitle WRITE setSubtitle NOTIFY placeChanged)
    Q_PROPERTY(QString peerAvatarUrl READ peerAvatarUrl WRITE setPeerAvatarUrl NOTIFY placeChanged)
    Q_PROPERTY(QString peerStatus READ peerStatus WRITE setPeerStatus NOTIFY placeChanged)
    Q_PROPERTY(QString peerServerTag READ peerServerTag WRITE setPeerServerTag NOTIFY placeChanged)
    Q_PROPERTY(QString peerServerTagIcon READ peerServerTagIcon WRITE setPeerServerTagIcon NOTIFY placeChanged)
    Q_PROPERTY(QString peerServerTagColor READ peerServerTagColor WRITE setPeerServerTagColor NOTIFY placeChanged)
    Q_PROPERTY(QString peerServerTagServerName READ peerServerTagServerName WRITE setPeerServerTagServerName NOTIFY
                   placeChanged)
    Q_PROPERTY(History history READ history WRITE setHistory NOTIFY conversationChanged)
    Q_PROPERTY(bool hasMore READ hasMore WRITE setHasMore NOTIFY conversationChanged)
    Q_PROPERTY(
        bool canFetchAttachments READ canFetchAttachments WRITE setCanFetchAttachments NOTIFY conversationChanged)
    Q_PROPERTY(Sending sending READ sending WRITE setSending NOTIFY composerChanged)
    Q_PROPERTY(Composer composer READ composer WRITE setComposer NOTIFY composerChanged)
    Q_PROPERTY(Composing composing READ composing WRITE setComposing NOTIFY composerChanged)
    Q_PROPERTY(QVariantMap aimed READ aimed WRITE setAimed NOTIFY composerChanged)
    Q_PROPERTY(bool canAttach READ canAttach WRITE setCanAttach NOTIFY composerChanged)
    Q_PROPERTY(bool clipboardFiles READ clipboardFiles WRITE setClipboardFiles NOTIFY composerChanged)
    Q_PROPERTY(bool directUnread READ directUnread WRITE setDirectUnread NOTIFY conversationsChanged)
    Q_PROPERTY(bool hasUnreadThreads READ hasUnreadThreads WRITE setHasUnreadThreads NOTIFY readsChanged)
    Q_PROPERTY(QVariantMap unreadServers READ unreadServers WRITE setUnreadServers NOTIFY readsChanged)
    Q_PROPERTY(bool peerMuted READ peerMuted WRITE setPeerMuted NOTIFY conversationsChanged)
    Q_PROPERTY(bool groupMuted READ groupMuted WRITE setGroupMuted NOTIFY conversationsChanged)
    Q_PROPERTY(bool groupSaving READ groupSaving WRITE setGroupSaving NOTIFY conversationsChanged)
    Q_PROPERTY(
        bool groupHistoryClearing READ groupHistoryClearing WRITE setGroupHistoryClearing NOTIFY groupHistoryChanged)
    Q_PROPERTY(QString groupHistoryError READ groupHistoryError WRITE setGroupHistoryError NOTIFY groupHistoryChanged)
    Q_PROPERTY(int maxLength READ maxLength WRITE setMaxLength NOTIFY limitsChanged)
    Q_PROPERTY(int maxUploads READ maxUploads WRITE setMaxUploads NOTIFY limitsChanged)
    Q_PROPERTY(qlonglong autoGifBytes READ autoGifBytes WRITE setAutoGifBytes NOTIFY limitsChanged)
    Q_PROPERTY(bool autoPlayMedia READ autoPlayMedia WRITE setAutoPlayMedia NOTIFY autoPlayMediaChanged)
    Q_PROPERTY(QUrl downloadsFolder READ downloadsFolder WRITE setDownloadsFolder NOTIFY limitsChanged)
    Q_PROPERTY(QVariantList mentionUsers READ mentionUsers WRITE setMentionUsers NOTIFY mentionsChanged)
    Q_PROPERTY(QVariantList calls READ calls NOTIFY callsChanged)
    Q_PROPERTY(int groupId READ groupId NOTIFY placeChanged)
    Q_PROPERTY(QString groupName READ groupName WRITE setGroupName NOTIFY placeChanged)
    Q_PROPERTY(QVariantList groupMembers READ groupMembers NOTIFY placeChanged)
    Q_PROPERTY(int maxGroupMembers READ maxGroupMembers CONSTANT)
    Q_PROPERTY(int maxGroupNameLength READ maxGroupNameLength CONSTANT)
    Q_PROPERTY(QUrl streamSource MEMBER streamSource)
    Q_PROPERTY(QUrl posterSource MEMBER posterSource)
    Q_PROPERTY(QUrl cachedPosterSource MEMBER cachedPosterSource)

public:
    QUrl streamSource;
    QUrl posterSource;
    QUrl cachedPosterSource;
    enum class Place
    {
        None,
        Channel,
        Direct,
        Group,
    };
    Q_ENUM(Place)

    enum class NotificationMode
    {
        Inherit,
        All,
        Mentions,
        None,
    };
    Q_ENUM(NotificationMode)

    enum class History
    {
        Idle,
        Loading,
        Failed,
    };
    Q_ENUM(History)

    enum class Sending
    {
        Idle,
        Sending,
        Cooling,
    };
    Q_ENUM(Sending)

    enum class Composer
    {
        Ready,
        Pending,
        ReadOnly,
        Blocked,
        Refused,
    };
    Q_ENUM(Composer)

    enum class Composing
    {
        New,
        Reply,
        Edit,
    };
    Q_ENUM(Composing)

    enum class UploadState
    {
        Uploading,
        Ready,
        Failed,
    };
    Q_ENUM(UploadState)

    bool forwarding() const;
    void setForwarding(const bool& value);
    QString forwardError() const;
    void setForwardError(const QString& value);
    QVariantMap currentLocation() const;
    void setCurrentLocation(const QVariantMap& value);
    MOCK_PROPERTY(QVariantList, searchResults, setSearchResults, discoveryChanged, {})
    MOCK_PROPERTY(QVariantList, pinnedMessages, setPinnedMessages, discoveryChanged, {})
    MOCK_PROPERTY(bool, loadingPins, setLoadingPins, discoveryChanged, false)
    MOCK_PROPERTY(bool, pinsFailed, setPinsFailed, discoveryChanged, false)
    MOCK_PROPERTY(bool, searching, setSearching, discoveryChanged, false)
    MOCK_PROPERTY(bool, browseFailed, setBrowseFailed, discoveryChanged, false)
    MOCK_PROPERTY(bool, hasMoreResults, setHasMoreResults, discoveryChanged, false)
    MOCK_PROPERTY(bool, hasMorePins, setHasMorePins, discoveryChanged, false)
    MOCK_PROPERTY(bool, inContext, setInContext, conversationChanged, false)
    MOCK_PROPERTY(bool, inThread, setInThread, conversationChanged, false)
    MOCK_PROPERTY(QVariantMap, threadRoot, setThreadRoot, conversationChanged, {})
    MOCK_PROPERTY(QVariantMap, voiceChannelUnread, setVoiceChannelUnread, readsChanged, {})
    MOCK_PROPERTY(bool, canPin, setCanPin, composerChanged, false)
    MOCK_PROPERTY(QString, typingText, setTypingText, typingChanged, {})
    MOCK_PROPERTY(QVariantList, mentionUsers, setMentionUsers, mentionsChanged, {})
    MOCK_PROPERTY(bool, gifsLoaded, setGifsLoaded, gifsChanged, false)
    MOCK_PROPERTY(bool, gifUploading, setGifUploading, gifUploadChanged, false)
    MOCK_PROPERTY(double, gifUploadProgress, setGifUploadProgress, gifUploadChanged, 0.0)
    MOCK_PROPERTY(QString, gifUploadError, setGifUploadError, gifUploadChanged, {})
    MOCK_PROPERTY(QVariantMap, savedGifs, setSavedGifs, gifsChanged, {})
    MOCK_PROPERTY(Place, place, setPlace, placeChanged, Place::None)
    MOCK_PROPERTY(NotificationMode,
                  notificationMode,
                  setNotificationMode,
                  notificationModeChanged,
                  NotificationMode::Inherit)
    MOCK_PROPERTY(int, peerId, setPeerId, placeChanged, -1)
    MOCK_PROPERTY(bool, savedMessages, setSavedMessages, placeChanged, false)
    MOCK_PROPERTY(int, channelId, setChannelId, placeChanged, -1)
    MOCK_PROPERTY(QString, title, setTitle, placeChanged, {})
    MOCK_PROPERTY(QString, subtitle, setSubtitle, placeChanged, {})
    MOCK_PROPERTY(QString, peerAvatarUrl, setPeerAvatarUrl, placeChanged, {})
    MOCK_PROPERTY(QString, peerStatus, setPeerStatus, placeChanged, {})
    MOCK_PROPERTY(QString, peerServerTag, setPeerServerTag, placeChanged, {})
    MOCK_PROPERTY(QString, peerServerTagIcon, setPeerServerTagIcon, placeChanged, {})
    MOCK_PROPERTY(QString, peerServerTagColor, setPeerServerTagColor, placeChanged, {})
    MOCK_PROPERTY(QString, peerServerTagServerName, setPeerServerTagServerName, placeChanged, {})
    MOCK_PROPERTY(History, history, setHistory, conversationChanged, History::Idle)
    MOCK_PROPERTY(bool, hasMore, setHasMore, conversationChanged, false)
    MOCK_PROPERTY(bool, canFetchAttachments, setCanFetchAttachments, conversationChanged, true)
    MOCK_PROPERTY(Sending, sending, setSending, composerChanged, Sending::Idle)
    MOCK_PROPERTY(Composer, composer, setComposer, composerChanged, Composer::Ready)
    MOCK_PROPERTY(Composing, composing, setComposing, composerChanged, Composing::New)
    MOCK_PROPERTY(QVariantMap, aimed, setAimed, composerChanged, unaimed())
    MOCK_PROPERTY(bool, canAttach, setCanAttach, composerChanged, true)
    MOCK_PROPERTY(bool, clipboardFiles, setClipboardFiles, composerChanged, false)
    MOCK_PROPERTY(bool, directUnread, setDirectUnread, conversationsChanged, false)
    MOCK_PROPERTY(bool, hasUnreadThreads, setHasUnreadThreads, readsChanged, false)
    MOCK_PROPERTY(QVariantMap, unreadServers, setUnreadServers, readsChanged, {})
    MOCK_PROPERTY(bool, peerMuted, setPeerMuted, conversationsChanged, false)
    MOCK_PROPERTY(QString, groupName, setGroupName, placeChanged, {})
    MOCK_PROPERTY(bool, groupMuted, setGroupMuted, conversationsChanged, false)
    MOCK_PROPERTY(bool, groupSaving, setGroupSaving, conversationsChanged, false)
    MOCK_PROPERTY(bool, groupHistoryClearing, setGroupHistoryClearing, groupHistoryChanged, false)
    MOCK_PROPERTY(QString, groupHistoryError, setGroupHistoryError, groupHistoryChanged, {})
    MOCK_PROPERTY(int, maxLength, setMaxLength, limitsChanged, kMaxLength)
    MOCK_PROPERTY(int, maxUploads, setMaxUploads, limitsChanged, kMaxUploads)
    MOCK_PROPERTY(qlonglong, autoGifBytes, setAutoGifBytes, limitsChanged, kAutoGifBytes)
    MOCK_PROPERTY(bool, autoPlayMedia, setAutoPlayMedia, autoPlayMediaChanged, false)
    MOCK_PROPERTY(QUrl, downloadsFolder, setDownloadsFolder, limitsChanged, QUrl("file:///tmp/downloads"))

public:
    MockMessages()
        : messages_(new RecordModel({"id",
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
                                    this))
        , conversations_(new RecordModel({"id",
                                          "lastMessageId",
                                          "preview",
                                          "author",
                                          "timestamp",
                                          "savedMessages",
                                          "displayName",
                                          "username",
                                          "avatarUrl",
                                          "status",
                                          "groupId",
                                          "unread",
                                          "muted",
                                          "selected",
                                          "serverTag",
                                          "serverTagIcon",
                                          "serverTagColor",
                                          "serverTagServerName"},
                                         this))
        , textChannels_(
              new RecordModel({"id", "name", "unread", "selected", "lastMessageId", "preview", "author", "timestamp"},
                              this))
        , uploads_(new RecordModel({"id", "name", "sizeText", "state", "progress", "problem", "thumbnail"}, this))
        , blockedUsers_(new RecordModel({"id", "displayName", "username", "avatarUrl"}, this))
        , gifs_(new RecordModel({"id", "kind", "bytes", "width", "height", "preview", "source", "progress"}, this)) {}

    RecordModel* messages() const { return messages_; }
    QVariantMap serverPreviews_;
    RecordModel* conversations() const { return conversations_; }
    RecordModel* textChannels() const { return textChannels_; }
    RecordModel* uploads() const { return uploads_; }
    RecordModel* blockedUsers() const { return blockedUsers_; }
    RecordModel* gifs() const { return gifs_; }
    Emoji* emoji() const { return emoji_; }
    GifSearch* gifSearch() const { return gifSearch_; }
    QVariantList calls() const { return calls_; }
    int groupId() const { return groupId_; }
    QVariantList groupMembers() const { return groupMembers_; }
    Q_INVOKABLE void setGroupMembers(const QVariantList& members) {
        groupMembers_ = members;
        emit placeChanged();
    }
    static int maxGroupMembers() { return 100; }
    static int maxGroupNameLength() { return 100; }

    static int maxForwardMessages();
    QVariantList forwardDestinations() const;
    Q_INVOKABLE void forward(const QVariantMap& source, const QVariantMap& destination, const QVariantList& ids);
    Q_INVOKABLE void resetForward();
    Q_INVOKABLE void finishForward(const QString& error = {});

    Q_INVOKABLE void openDirect(int userId) { record(QStringLiteral("openDirect"), {userId}); }
    Q_INVOKABLE void openGroup(int conversationId) {
        record(QStringLiteral("openGroup"), {conversationId});
        if (groupId_ != conversationId || place_ != Place::Group) {
            groupId_ = conversationId;
            setPlace(Place::Group);
        }
    }
    Q_INVOKABLE void createGroup(const QVariantList& userIds, const QString& name = {}) {
        record(QStringLiteral("createGroup"), {userIds, name});
    }
    Q_INVOKABLE void renameGroup(const QString& name) { record(QStringLiteral("renameGroup"), {name}); }
    Q_INVOKABLE void addGroupMembers(const QVariantList& userIds) {
        record(QStringLiteral("addGroupMembers"), {userIds});
    }
    Q_INVOKABLE void leaveGroup() { record(QStringLiteral("leaveGroup"), {}); }
    Q_INVOKABLE void muteGroup(int conversationId, bool on) {
        record(QStringLiteral("muteGroup"), {conversationId, on});
        setGroupMuted(on);
    }
    Q_INVOKABLE void openChannel(int serverId, int channelId) {
        record(QStringLiteral("openChannel"), {serverId, channelId});
    }
    Q_INVOKABLE NotificationMode serverNotificationMode(int serverId) const {
        return static_cast<NotificationMode>(
            serverNotificationModes_.value(QString::number(serverId), static_cast<int>(NotificationMode::Inherit))
                .toInt());
    }
    Q_INVOKABLE void setServerNotificationMode(int serverId, NotificationMode mode) {
        if (serverNotificationMode(serverId) == mode)
            return;
        if (mode == NotificationMode::Inherit)
            serverNotificationModes_.remove(QString::number(serverId));
        else
            serverNotificationModes_.insert(QString::number(serverId), static_cast<int>(mode));
        emit notificationModeChanged();
    }
    Q_INVOKABLE void openThread(qlonglong messageId) { record(QStringLiteral("openThread"), {messageId}); }
    Q_INVOKABLE void openNextUnreadThread() { record(QStringLiteral("openNextUnreadThread"), {}); }
    Q_INVOKABLE void closeThread() { record(QStringLiteral("closeThread"), {}); }
    Q_INVOKABLE void close() { record(QStringLiteral("close"), {}); }
    Q_INVOKABLE void search(const QString& query) { record(QStringLiteral("search"), {query}); }
    Q_INVOKABLE void moreResults() { record(QStringLiteral("moreResults"), {}); }
    Q_INVOKABLE void refreshPins(bool more = false) { record(QStringLiteral("refreshPins"), {more}); }
    Q_INVOKABLE void pin(qlonglong id, bool on) { record(QStringLiteral("pin"), {id, on}); }
    Q_INVOKABLE bool isPinned(qlonglong id) const {
        for (const auto& row : pinnedMessages())
            if (row.toMap().value("id").toLongLong() == id)
                return true;
        return false;
    }
    Q_INVOKABLE void jump(qlonglong id) { record(QStringLiteral("jump"), {id}); }
    Q_INVOKABLE void latest() { record(QStringLiteral("latest"), {}); }
    Q_INVOKABLE void typing(bool active) { record(QStringLiteral("typing"), {active}); }
    Q_INVOKABLE void loadOlder() { record(QStringLiteral("loadOlder"), {}); }
    Q_INVOKABLE int remaining(const QString& text) const {
        record(QStringLiteral("remaining"), {text});
        return left(text);
    }
    Q_INVOKABLE bool canSend(const QString& text, bool withFiles = true) const {
        record(QStringLiteral("canSend"), {text});
        const bool writable = composer_ == Composer::Ready || composer_ == Composer::Refused;
        bool ready = false;
        for (int row = 0; withFiles && row < uploads_->count(); ++row) {
            const auto state = uploads_->get(row).value(QStringLiteral("state")).toInt();
            if (state == static_cast<int>(UploadState::Uploading))
                return false;
            ready |= state == static_cast<int>(UploadState::Ready);
        }
        return writable && sending_ == Sending::Idle && left(text) >= 0 && (!text.trimmed().isEmpty() || ready);
    }
    Q_INVOKABLE void send(const QString& text, bool withFiles = true) {
        record(QStringLiteral("send"), withFiles ? QVariantList{text} : QVariantList{text, false});
    }
    Q_INVOKABLE void edit(qlonglong messageId, const QString& text) {
        record(QStringLiteral("edit"), {messageId, text});
        if (composing_ == Composing::Edit && aimed_.value(QStringLiteral("id")).toLongLong() == messageId)
            aim(Composing::New, -1);
    }
    Q_INVOKABLE void reply(qlonglong messageId, const QString& quote = {}) {
        record(QStringLiteral("reply"), quote.isEmpty() ? QVariantList{messageId} : QVariantList{messageId, quote});
        aim(Composing::Reply, messageId, quote);
    }
    Q_INVOKABLE void startEdit(qlonglong messageId) {
        record(QStringLiteral("startEdit"), {messageId});
        aim(Composing::Edit, messageId);
    }
    Q_INVOKABLE void editLast() {
        record(QStringLiteral("editLast"), {});
        for (int row = 0; row < messages_->count(); ++row) {
            const auto message = messages_->get(row);
            if (message.value(QStringLiteral("canEdit")).toBool())
                return aim(Composing::Edit, message.value(QStringLiteral("id")).toLongLong());
        }
    }
    Q_INVOKABLE void composeNew() {
        record(QStringLiteral("composeNew"), {});
        aim(Composing::New, -1);
    }
    Q_INVOKABLE int locate(qlonglong messageId) {
        record(QStringLiteral("locate"), {messageId});
        return messages_->indexOfId(messageId);
    }
    Q_INVOKABLE void remove(qlonglong messageId) { record(QStringLiteral("remove"), {messageId}); }
    Q_INVOKABLE void react(qlonglong messageId, const QString& emoji, bool on) {
        record(QStringLiteral("react"), {messageId, emoji, on});
    }
    Q_INVOKABLE void seen(qlonglong messageId) { record(QStringLiteral("seen"), {messageId}); }
    Q_INVOKABLE void copyText(qlonglong messageId) const { record(QStringLiteral("copyText"), {messageId}); }
    Q_INVOKABLE void copyMedia(qlonglong attachmentId) { record(QStringLiteral("copyMedia"), {attachmentId}); }
    Q_INVOKABLE void attach(const QUrl& file) { record(QStringLiteral("attach"), {file.toString()}); }
    Q_INVOKABLE bool attachClipboard() {
        record(QStringLiteral("attachClipboard"), {});
        return clipboardFiles_;
    }
    Q_INVOKABLE void detach(int uploadId) { record(QStringLiteral("detach"), {uploadId}); }
    Q_INVOKABLE void fetch(qlonglong attachmentId, bool preview) {
        record(QStringLiteral("fetch"), {attachmentId, preview});
    }
    Q_INVOKABLE void stream(qlonglong attachmentId, AttachmentMediaPlayer* player) {
        record(QStringLiteral("stream"), {attachmentId});
        if (player && !streamSource.isEmpty()) {
            player->setSource(streamSource);
            player->play();
        }
    }
    Q_INVOKABLE bool requestVideoPoster(qlonglong attachmentId, AttachmentMediaPlayer* player) {
        const bool cached = !cachedPosterSource.isEmpty();
        if (!player || (!cached && posterSource.isEmpty()))
            return false;
        if (!cached)
            record(QStringLiteral("poster"), {attachmentId});
        QMetaObject::invokeMethod(
            player->beginPosterLookup(),
            [player, source = cached ? cachedPosterSource : posterSource, cached] {
                emit player->posterReady(source, cached);
            },
            Qt::QueuedConnection);
        return true;
    }
    Q_INVOKABLE bool storeVideoPoster(qlonglong attachmentId, const QString& source) {
        if (source.isEmpty())
            return false;
        cachedPosterSource = QUrl(source);
        record(QStringLiteral("posterStore"), {attachmentId});
        return true;
    }
    Q_INVOKABLE void cancel(qlonglong attachmentId, bool preview) {
        record(QStringLiteral("cancel"), {attachmentId, preview});
    }
    Q_INVOKABLE void refreshGifs() { record(QStringLiteral("refreshGifs"), {}); }
    Q_INVOKABLE void uploadGif(const QUrl& file) { record(QStringLiteral("uploadGif"), {file.toString()}); }
    Q_INVOKABLE void cancelGifUpload() { record(QStringLiteral("cancelGifUpload"), {}); }
    Q_INVOKABLE void saveGif(qlonglong attachmentId) { record(QStringLiteral("saveGif"), {attachmentId}); }
    Q_INVOKABLE void removeGif(qlonglong gifId) { record(QStringLiteral("removeGif"), {gifId}); }
    Q_INVOKABLE void sendGif(qlonglong gifId) { record(QStringLiteral("sendGif"), {gifId}); }
    Q_INVOKABLE void sendLink(const QString& link) { record(QStringLiteral("sendLink"), {link}); }
    Q_INVOKABLE QStringList gifFetches() const { return gifFetches_; }
    Q_INVOKABLE void answerGifs(const QString& body) {
        if (auto done = std::exchange(gifDone_, {}))
            done(body.toUtf8());
    }
    Q_INVOKABLE void failGifs(int status, const QString& reply = {}) {
        if (auto done = std::exchange(gifDone_, {}))
            done(std::unexpected(GifSearch::Failed{status, reply}));
    }
    Q_INVOKABLE void fetchGif(qlonglong gifId, bool preview) { record(QStringLiteral("fetchGif"), {gifId, preview}); }
    Q_INVOKABLE void cancelGif(qlonglong gifId, bool preview) { record(QStringLiteral("cancelGif"), {gifId, preview}); }
    Q_INVOKABLE void saveAs(qlonglong attachmentId, const QUrl& target) {
        record(QStringLiteral("saveAs"), {attachmentId, target.toString()});
    }
    Q_INVOKABLE QString linkHost(const QString& url) const {
        record(QStringLiteral("linkHost"), {url});
        const QUrl parsed(url);
        const bool web = parsed.scheme() == QStringLiteral("http") || parsed.scheme() == QStringLiteral("https");
        return web ? parsed.host() : QString();
    }
    Q_INVOKABLE void openLink(const QString& url) const { record(QStringLiteral("openLink"), {url}); }
    Q_INVOKABLE bool openInternal(const QString& url) {
        record(QStringLiteral("openInternal"), {url});
        return url.startsWith(QStringLiteral("https://api.test/"));
    }
    Q_INVOKABLE int mentionStart(const QString& beforeCursor) const {
        const auto bytes = beforeCursor.toUtf8();
        const auto start = driscord::messages::mention_start(std::string_view(bytes.constData(), bytes.size()));
        return start ? int(QString::fromUtf8(bytes.constData(), qsizetype(*start)).size()) : -1;
    }
    Q_INVOKABLE int mentionUser(const QString& url) const {
        for (const auto& row : mentionUsers_) {
            const int id = row.toMap().value("id").toInt();
            if (url == QStringLiteral("user:%1").arg(id))
                return id;
        }
        return -1;
    }
    Q_INVOKABLE bool blocked(int userId) const {
        record(QStringLiteral("blocked"), {userId});
        return blockedUsers_->indexOfId(userId) >= 0;
    }
    Q_INVOKABLE void block(int userId) { record(QStringLiteral("block"), {userId}); }
    Q_INVOKABLE void unblock(int userId) { record(QStringLiteral("unblock"), {userId}); }
    Q_INVOKABLE void mute(int userId, bool on) { record(QStringLiteral("mute"), {userId, on}); }

    Q_INVOKABLE QVariantList callsTo(const QString& name) const {
        QVariantList found;
        for (const auto& call : calls_) {
            const auto entry = call.toMap();
            if (entry.value(QStringLiteral("name")).toString() == name)
                found.append(QVariant(entry.value(QStringLiteral("args")).toList()));
        }
        return found;
    }
    Q_INVOKABLE void clearCalls() {
        calls_.clear();
        emit callsChanged();
    }

    Q_INVOKABLE void clearGroupHistory(int conversationId) {
        groupHistoryError_.clear();
        groupHistoryClearing_ = true;
        record(QStringLiteral("clearGroupHistory"), {conversationId});
        emit groupHistoryChanged();
    }
    Q_INVOKABLE void finishClearGroupHistory(const QString& error = {}) {
        groupHistoryError_ = error;
        groupHistoryClearing_ = false;
        emit groupHistoryChanged();
    }

    Q_INVOKABLE void fillMessages(const QVariantList& rows) {
        QVariantList records;
        for (const auto& row : rows) {
            auto message = filled(
                {
                    {QStringLiteral("authorId"), 0},
                    {QStringLiteral("displayName"), QString()},
                    {QStringLiteral("forwardedAuthor"), QString()},
                    {QStringLiteral("avatarUrl"), QString()},
                    {QStringLiteral("avatarFrame"), QString()},
                    {QStringLiteral("displayNameStyle"), QString()},
                    {QStringLiteral("displayNameFont"), QString()},
                    {QStringLiteral("displayNameColor"), QString()},
                    {QStringLiteral("roleColor"), QString()},
                    {QStringLiteral("serverTag"), QString()},
                    {QStringLiteral("serverTagIcon"), QString()},
                    {QStringLiteral("serverTagColor"), QString()},
                    {QStringLiteral("serverTagServerName"), QString()},
                    {QStringLiteral("html"), QString()},
                    {QStringLiteral("text"), QString()},
                    {QStringLiteral("time"), QString()},
                    {QStringLiteral("clockTime"), QString()},
                    {QStringLiteral("day"), QString()},
                    {QStringLiteral("firstUnread"), false},
                    {QStringLiteral("grouped"), false},
                    {QStringLiteral("edited"), false},
                    {QStringLiteral("mine"), false},
                    {QStringLiteral("pending"), false},
                    {QStringLiteral("sendState"), QString()},
                    {QStringLiteral("canEdit"), false},
                    {QStringLiteral("canDelete"), false},
                    {QStringLiteral("kind"), QString()},
                    {QStringLiteral("missedCall"), false},
                    {QStringLiteral("replyId"), -1LL},
                    {QStringLiteral("replyAuthorId"), -1},
                    {QStringLiteral("replyAuthorName"), QString()},
                    {QStringLiteral("replyAvatar"), QString()},
                    {QStringLiteral("replyColor"), QString()},
                    {QStringLiteral("replyExcerpt"), QString()},
                    {QStringLiteral("replyAttachment"), QString()},
                    {QStringLiteral("replyDeleted"), false},
                    {QStringLiteral("replyKind"), QString()},
                    {QStringLiteral("replyGif"), QString()},
                    {QStringLiteral("threadRootId"), -1LL},
                    {QStringLiteral("threadReplyCount"), 0},
                    {QStringLiteral("threadUnread"), false},
                    {QStringLiteral("linked"), unlinked()},
                    {QStringLiteral("channelLink"),
                     QVariantMap{{QStringLiteral("serverId"), -1}, {QStringLiteral("channelId"), -1}}},
                    {QStringLiteral("inviteCode"), QString()},
                },
                row,
                true);
            if (!row.toMap().contains(QStringLiteral("clockTime")))
                message.insert(QStringLiteral("clockTime"), message.value(QStringLiteral("time")));
            if (!row.toMap().contains(QStringLiteral("sendState")))
                message.insert(QStringLiteral("sendState"), projectedSendState(message));
            QVariantList attachments;
            for (const auto& attachment : message.value(QStringLiteral("attachments")).toList())
                attachments.append(filled(
                    {
                        {QStringLiteral("kind"), QStringLiteral("file")},
                        {QStringLiteral("name"), QString()},
                        {QStringLiteral("sizeText"), QString()},
                        {QStringLiteral("bytes"), 0},
                        {QStringLiteral("width"), 0},
                        {QStringLiteral("height"), 0},
                        {QStringLiteral("preview"), QString()},
                        {QStringLiteral("source"), QString()},
                        {QStringLiteral("progress"), -1.0},
                        {QStringLiteral("title"), QString()},
                        {QStringLiteral("artist"), QString()},
                    },
                    attachment,
                    true));
            message.insert(QStringLiteral("attachments"), attachments);
            QVariantList reactions;
            for (const auto& reaction : message.value(QStringLiteral("reactions")).toList())
                reactions.append(filled(
                    {
                        {QStringLiteral("emoji"), QString()},
                        {QStringLiteral("graphic"), QString()},
                        {QStringLiteral("count"), 1},
                        {QStringLiteral("mine"), false},
                        {QStringLiteral("who"), QString()},
                    },
                    reaction,
                    false,
                    false));
            message.insert(QStringLiteral("reactions"), reactions);
            records.append(message);
        }
        messages_->setRecords(records);
    }
    Q_INVOKABLE void fillConversations(const QVariantList& rows) {
        QVariantList records;
        for (const auto& row : rows)
            records.append(filled(
                {
                    {QStringLiteral("displayName"), QString()},
                    {QStringLiteral("username"), QString()},
                    {QStringLiteral("avatarUrl"), QString()},
                    {QStringLiteral("status"), QStringLiteral("offline")},
                    {QStringLiteral("groupId"), -1},
                    {QStringLiteral("savedMessages"), false},
                    {QStringLiteral("unread"), false},
                    {QStringLiteral("muted"), false},
                    {QStringLiteral("selected"), false},
                    {QStringLiteral("serverTag"), QString()},
                    {QStringLiteral("serverTagIcon"), QString()},
                    {QStringLiteral("serverTagColor"), QString()},
                    {QStringLiteral("serverTagServerName"), QString()},
                },
                row,
                false));
        for (auto& item : records) {
            auto row = item.toMap();
            for (const auto* field : {"preview", "author", "timestamp"})
                if (!row.contains(QLatin1StringView(field)))
                    row.insert(QLatin1StringView(field), QString());
            if (!row.contains(QStringLiteral("lastMessageId")))
                row.insert(QStringLiteral("lastMessageId"), 0);
            item = row;
        }
        conversations_->setRecords(records);
        emit conversationsChanged();
        emit forwardDestinationsChanged();
    }
    Q_INVOKABLE void fillTextChannels(const QVariantList& rows) {
        QVariantList records;
        for (const auto& row : rows)
            records.append(filled(
                {
                    {QStringLiteral("name"), QString()},
                    {QStringLiteral("unread"), false},
                    {QStringLiteral("selected"), false},
                },
                row,
                false));
        for (auto& item : records) {
            auto row = item.toMap();
            for (const auto* field : {"preview", "author", "timestamp"})
                if (!row.contains(QLatin1StringView(field)))
                    row.insert(QLatin1StringView(field), QString());
            if (!row.contains(QStringLiteral("lastMessageId")))
                row.insert(QStringLiteral("lastMessageId"), 0);
            item = row;
        }
        textChannels_->setRecords(records);
        emit forwardDestinationsChanged();
    }
    Q_INVOKABLE void fillUploads(const QVariantList& rows) {
        QVariantList records;
        for (const auto& row : rows)
            records.append(filled(
                {
                    {QStringLiteral("name"), QString()},
                    {QStringLiteral("sizeText"), QString()},
                    {QStringLiteral("state"), int(UploadState::Ready)},
                    {QStringLiteral("progress"), 0.0},
                    {QStringLiteral("problem"), QString()},
                    {QStringLiteral("thumbnail"), QString()},
                },
                row,
                false));
        uploads_->setRecords(records);
    }
    Q_INVOKABLE void fillBlockedUsers(const QVariantList& rows) {
        QVariantList records;
        for (const auto& row : rows)
            records.append(filled(
                {
                    {QStringLiteral("displayName"), QString()},
                    {QStringLiteral("username"), QString()},
                    {QStringLiteral("avatarUrl"), QString()},
                },
                row,
                false));
        blockedUsers_->setRecords(records);
        emit blocksChanged();
    }

    Q_INVOKABLE void fillGifs(const QVariantList& rows) {
        QVariantList records;
        for (const auto& row : rows)
            records.append(filled(
                {
                    {QStringLiteral("kind"), QStringLiteral("gif")},
                    {QStringLiteral("bytes"), 0},
                    {QStringLiteral("width"), 0},
                    {QStringLiteral("height"), 0},
                    {QStringLiteral("preview"), QString()},
                    {QStringLiteral("source"), QString()},
                    {QStringLiteral("progress"), -1.0},
                },
                row,
                true));
        gifs_->setRecords(records);
        emit gifsChanged();
    }

    Q_INVOKABLE QUrl writeFile(const QString& name, const QString& hex) {
        QFile file(files_.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(QByteArray::fromHex(hex.toLatin1())) < 0)
            return {};
        return QUrl::fromLocalFile(file.fileName());
    }

    void reset() {
        setSearchResults({});
        setPinnedMessages({});
        setSearching(false);
        setLoadingPins(false);
        setPinsFailed(false);
        setBrowseFailed(false);
        setHasMoreResults(false);
        setHasMorePins(false);
        setInContext(false);
        setCanPin(false);
        setTypingText({});
        forwarding_ = false;
        forwardError_.clear();
        currentLocation_.clear();
        streamSource = QUrl{};
        posterSource = QUrl{};
        cachedPosterSource = QUrl{};
        setMentionUsers({});
        setNotificationMode(NotificationMode::Inherit);
        serverNotificationModes_.clear();
        place_ = Place::None;
        peerId_ = -1;
        savedMessages_ = false;
        channelId_ = -1;
        title_.clear();
        subtitle_.clear();
        peerAvatarUrl_.clear();
        peerStatus_.clear();
        peerServerTag_.clear();
        peerServerTagIcon_.clear();
        peerServerTagColor_.clear();
        peerServerTagServerName_.clear();
        history_ = History::Idle;
        hasMore_ = false;
        canFetchAttachments_ = true;
        sending_ = Sending::Idle;
        composer_ = Composer::Ready;
        composing_ = Composing::New;
        aimed_ = unaimed();
        canAttach_ = true;
        clipboardFiles_ = false;
        directUnread_ = false;
        hasUnreadThreads_ = false;
        unreadServers_.clear();
        serverPreviews_.clear();
        peerMuted_ = false;
        groupMuted_ = false;
        groupSaving_ = false;
        groupHistoryClearing_ = false;
        groupHistoryError_.clear();
        inThread_ = false;
        threadRoot_.clear();
        maxLength_ = kMaxLength;
        maxUploads_ = kMaxUploads;
        autoGifBytes_ = kAutoGifBytes;
        autoPlayMedia_ = false;
        messages_->setRecords({});
        conversations_->setRecords({});
        textChannels_->setRecords({});
        uploads_->setRecords({});
        blockedUsers_->setRecords({});
        gifs_->setRecords({});
        gifSearch_->find(QString());
        gifFetches_.clear();
        gifDone_ = {};
        groupId_ = -1;
        groupName_.clear();
        groupMembers_.clear();
        gifsLoaded_ = false;
        gifUploading_ = false;
        gifUploadProgress_ = 0.0;
        gifUploadError_.clear();
        savedGifs_.clear();
        QSettings().remove(QStringLiteral("emoji/recent"));
        emit emoji_->recentChanged();
        calls_.clear();
        emit placeChanged();
        emit conversationChanged();
        emit composerChanged();
        emit conversationsChanged();
        emit readsChanged();
        emit blocksChanged();
        emit gifsChanged();
        emit gifUploadChanged();
        emit limitsChanged();
        emit autoPlayMediaChanged();
        emit callsChanged();
        emit groupHistoryChanged();
        emit forwardChanged();
        emit forwardDestinationsChanged();
    }

signals:
    void forwardChanged();
    void forwardDestinationsChanged();
    void forwarded();
    void discoveryChanged();
    void notificationModeChanged();
    void typingChanged();
    void jumped(qlonglong messageId);
    void mentionsChanged();
    void placeChanged();
    void conversationChanged();
    void composerChanged();
    void conversationsChanged();
    void readsChanged();
    void blocksChanged();
    void gifsChanged();
    void gifUploadChanged();
    void autoPlayMediaChanged();
    void sent();
    void queued();
    void sendFailed();
    void inviteLinkOpened(const QString& code);
    void channelLinkOpened(int serverId, int channelId);
    void limitsChanged();
    void callsChanged();
    void groupOpened(int conversationId);
    void groupHistoryChanged();

private:
    static constexpr int kMaxLength = 4000;
    static constexpr int kMaxUploads = 10;
    static constexpr qlonglong kAutoGifBytes = 8 * 1024 * 1024;

    static QString projectedSendState(const QVariantMap& message);

    static QVariantMap filled(QVariantMap record, const QVariant& row, bool wideId, bool identified = true) {
        record.insert(row.toMap());
        if (!identified)
            return record;
        const QVariant id = record.value(QStringLiteral("id"));
        record.insert(QStringLiteral("id"), wideId ? QVariant(id.toLongLong()) : QVariant(id.toInt()));
        return record;
    }

    int left(const QString& text) const { return maxLength_ - static_cast<int>(text.toUcs4().size()); }

    static QVariantMap unlinked() {
        return {{QStringLiteral("url"), QString()},
                {QStringLiteral("kind"), QString()},
                {QStringLiteral("width"), 0},
                {QStringLiteral("height"), 0},
                {QStringLiteral("still"), QString()}};
    }

    static QVariantMap unaimed() {
        return {{QStringLiteral("id"), -1LL},
                {QStringLiteral("authorId"), -1},
                {QStringLiteral("displayName"), QString()},
                {QStringLiteral("text"), QString()},
                {QStringLiteral("excerpt"), QString()}};
    }

    void aim(Composing composing, qlonglong messageId, const QString& quote = {}) {
        const auto message = messages_->get(messages_->indexOfId(messageId));
        composing_ = composing;
        aimed_ = composing == Composing::New
                     ? unaimed()
                     : QVariantMap{{QStringLiteral("id"), messageId},
                                   {QStringLiteral("authorId"), message.value(QStringLiteral("authorId"))},
                                   {QStringLiteral("displayName"), message.value(QStringLiteral("displayName"))},
                                   {QStringLiteral("text"), message.value(QStringLiteral("text"))},
                                   {QStringLiteral("excerpt"),
                                    quote.isEmpty() ? message.value(QStringLiteral("text")) : QVariant(quote)}};
        emit composerChanged();
    }

    void record(const QString& name, const QVariantList& args) const {
        calls_.append(QVariantMap{{QStringLiteral("name"), name}, {QStringLiteral("args"), args}});
        emit const_cast<MockMessages*>(this)->callsChanged();
    }

    RecordModel* messages_;
    RecordModel* conversations_;
    RecordModel* textChannels_;
    RecordModel* uploads_;
    RecordModel* blockedUsers_;
    RecordModel* gifs_;
    Emoji* emoji_ = new Emoji(this);
    QStringList gifFetches_;
    std::function<void(GifSearch::Body)> gifDone_;
    GifSearch* gifSearch_ = new GifSearch(
        QString(),
        [this](const QUrl& url, std::function<void(GifSearch::Body)> done) {
            gifFetches_.append(url.toString());
            gifDone_ = std::move(done);
        },
        this);
    mutable QVariantList calls_;
    QVariantMap serverNotificationModes_;
    bool forwarding_ = false;
    QString forwardError_;
    QVariantMap currentLocation_;
    int groupId_ = -1;
    QVariantList groupMembers_;
    QTemporaryDir files_;
};
