#pragma once
#include "api/gen/schemas.hpp"
#include "api/messages/messages.hpp"
#include "api/messages/text.hpp"
#include "config.hpp"
#include "data/Emoji.h"
#include "data/MessageMedia.h"
#include "data/MessageTimeline.h"
#include "data/RecordModel.h"
#include "data/TextChannel.h"
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <functional>
#include <memory>

class ApiClient;
class AttachmentCache;
class GifSearch;
Q_MOC_INCLUDE("data/GifSearch.h")
class AttachmentMediaPlayer;
Q_MOC_INCLUDE("media/AttachmentMediaPlayer.h")
class Notices;
class QTimer;
class UserDirectory;

class Messages : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Messages come with a session")
    Q_CLASSINFO("RegisterEnumClassesUnscoped", "false")
    Q_PROPERTY(bool forwarding READ forwarding NOTIFY forwardChanged)
    Q_PROPERTY(QString forwardError READ forwardError NOTIFY forwardChanged)
    Q_PROPERTY(QVariantMap currentLocation READ currentLocation NOTIFY placeChanged)
    Q_PROPERTY(QVariantList forwardDestinations READ forwardDestinations NOTIFY forwardDestinationsChanged)
    Q_PROPERTY(int maxForwardMessages READ maxForwardMessages CONSTANT)
    Q_PROPERTY(QVariantList searchResults READ searchResults NOTIFY discoveryChanged)
    Q_PROPERTY(QVariantList pinnedMessages READ pinnedMessages NOTIFY discoveryChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY discoveryChanged)
    Q_PROPERTY(bool browseFailed READ browseFailed NOTIFY discoveryChanged)
    Q_PROPERTY(bool loadingPins READ loadingPins NOTIFY discoveryChanged)
    Q_PROPERTY(bool pinsFailed READ pinsFailed NOTIFY discoveryChanged)
    Q_PROPERTY(bool hasMoreResults READ hasMoreResults NOTIFY discoveryChanged)
    Q_PROPERTY(bool hasMorePins READ hasMorePins NOTIFY discoveryChanged)
    Q_PROPERTY(bool inContext READ inContext NOTIFY conversationChanged)
    Q_PROPERTY(bool inThread READ inThread NOTIFY conversationChanged)
    Q_PROPERTY(bool hasUnreadThreads READ hasUnreadThreads NOTIFY readsChanged)
    Q_PROPERTY(QVariantMap threadRoot READ threadRoot NOTIFY conversationChanged)
    Q_PROPERTY(bool canPin READ canPin NOTIFY composerChanged)
    Q_PROPERTY(QString typingText READ typingText NOTIFY typingChanged)
    Q_PROPERTY(RecordModel* messages READ messages CONSTANT)
    Q_PROPERTY(RecordModel* conversations READ conversations CONSTANT)
    Q_PROPERTY(RecordModel* textChannels READ textChannels CONSTANT)
    Q_PROPERTY(QVariantMap serverPreviews READ serverPreviews NOTIFY readsChanged)
    Q_PROPERTY(RecordModel* uploads READ uploads CONSTANT)
    Q_PROPERTY(RecordModel* blockedUsers READ blockedUsers CONSTANT)
    Q_PROPERTY(RecordModel* gifs READ gifs CONSTANT)
    Q_PROPERTY(bool gifsLoaded READ gifsLoaded NOTIFY gifsChanged)
    Q_PROPERTY(bool gifUploading READ gifUploading NOTIFY gifUploadChanged)
    Q_PROPERTY(double gifUploadProgress READ gifUploadProgress NOTIFY gifUploadChanged)
    Q_PROPERTY(QString gifUploadError READ gifUploadError NOTIFY gifUploadChanged)
    Q_PROPERTY(QVariantMap savedGifs READ savedGifs NOTIFY gifsChanged)
    Q_PROPERTY(GifSearch* gifSearch READ gifSearch CONSTANT)
    Q_PROPERTY(Emoji* emoji READ emoji CONSTANT)
    Q_PROPERTY(Place place READ place NOTIFY placeChanged)
    Q_PROPERTY(int peerId READ peerId NOTIFY placeChanged)
    Q_PROPERTY(bool savedMessages READ savedMessages NOTIFY placeChanged)
    Q_PROPERTY(int groupId READ groupId NOTIFY placeChanged)
    Q_PROPERTY(QString groupName READ groupName NOTIFY placeChanged)
    Q_PROPERTY(QVariantList groupMembers READ groupMembers NOTIFY placeChanged)
    Q_PROPERTY(int channelId READ channelId NOTIFY placeChanged)
    Q_PROPERTY(QString title READ title NOTIFY placeChanged)
    Q_PROPERTY(QString subtitle READ subtitle NOTIFY placeChanged)
    Q_PROPERTY(QString peerAvatarUrl READ peerAvatarUrl NOTIFY placeChanged)
    Q_PROPERTY(QString peerStatus READ peerStatus NOTIFY placeChanged)
    Q_PROPERTY(QString peerServerTag READ peerServerTag NOTIFY placeChanged)
    Q_PROPERTY(QString peerServerTagIcon READ peerServerTagIcon NOTIFY placeChanged)
    Q_PROPERTY(QString peerServerTagColor READ peerServerTagColor NOTIFY placeChanged)
    Q_PROPERTY(QString peerServerTagServerName READ peerServerTagServerName NOTIFY placeChanged)
    Q_PROPERTY(History history READ history NOTIFY conversationChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY conversationChanged)
    Q_PROPERTY(bool canFetchAttachments READ canFetchAttachments NOTIFY conversationChanged)
    Q_PROPERTY(Sending sending READ sending NOTIFY composerChanged)
    Q_PROPERTY(Composer composer READ composer NOTIFY composerChanged)
    Q_PROPERTY(Composing composing READ composing NOTIFY composerChanged)
    Q_PROPERTY(QVariantMap aimed READ aimed NOTIFY composerChanged)
    Q_PROPERTY(bool canAttach READ canAttach NOTIFY composerChanged)
    Q_PROPERTY(bool directUnread READ directUnread NOTIFY conversationsChanged)
    Q_PROPERTY(QVariantMap unreadServers READ unreadServers NOTIFY readsChanged)
    Q_PROPERTY(QVariantMap voiceChannelUnread READ voiceChannelUnread NOTIFY readsChanged)
    Q_PROPERTY(bool peerMuted READ peerMuted NOTIFY conversationsChanged)
    Q_PROPERTY(bool groupMuted READ groupMuted NOTIFY placeChanged)
    Q_PROPERTY(bool groupSaving READ groupSaving NOTIFY placeChanged)
    Q_PROPERTY(bool groupHistoryClearing READ groupHistoryClearing NOTIFY groupHistoryChanged)
    Q_PROPERTY(QString groupHistoryError READ groupHistoryError NOTIFY groupHistoryChanged)
    Q_PROPERTY(int maxLength READ maxLength CONSTANT)
    Q_PROPERTY(int maxUploads READ maxUploads CONSTANT)
    Q_PROPERTY(int maxGroupMembers READ maxGroupMembers CONSTANT)
    Q_PROPERTY(int maxGroupNameLength READ maxGroupNameLength CONSTANT)
    Q_PROPERTY(qlonglong autoGifBytes READ autoGifBytes CONSTANT)
    Q_PROPERTY(bool autoPlayMedia READ autoPlayMedia WRITE setAutoPlayMedia NOTIFY autoPlayMediaChanged)
    Q_PROPERTY(QUrl downloadsFolder READ downloadsFolder CONSTANT)
    Q_PROPERTY(QVariantList mentionUsers READ mentionUsers NOTIFY mentionsChanged)
    Q_PROPERTY(NotificationMode notificationMode READ notificationMode WRITE setNotificationMode NOTIFY
                   notificationModeChanged)
public:
    enum class NotificationMode
    {
        Inherit,
        All,
        Mentions,
        None,
    };
    Q_ENUM(NotificationMode)

    enum class Place
    {
        None,
        Channel,
        Direct,
        Group,
    };
    Q_ENUM(Place)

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

    using TextChannel = ::TextChannel;

    explicit Messages(ApiClient* api,
                      Notices* notices,
                      UserDirectory* users,
                      handlers::UserId self,
                      QObject* parent = nullptr,
                      qint64 cacheBytes = driscord::message_config::kCacheBytes);
    ~Messages() override;

    bool forwarding() const;
    QString forwardError() const;
    QVariantMap currentLocation() const;
    QVariantList forwardDestinations() const;
    static int maxForwardMessages();
    Q_INVOKABLE void forward(const QVariantMap& source, const QVariantMap& destination, const QVariantList& ids);
    Q_INVOKABLE void resetForward();
    QVariantList searchResults();
    QVariantList pinnedMessages();
    bool searching() const;
    bool browseFailed() const;
    bool loadingPins() const;
    bool pinsFailed() const;
    bool hasMoreResults() const;
    bool hasMorePins() const;
    bool inContext() const;
    bool inThread() const;
    bool hasUnreadThreads() const;
    QVariantMap threadRoot();
    bool canPin() const;
    QString typingText();
    Q_INVOKABLE void search(const QString& query);
    Q_INVOKABLE void moreResults();
    Q_INVOKABLE void refreshPins(bool more = false);
    Q_INVOKABLE void pin(qlonglong messageId, bool on);
    Q_INVOKABLE bool isPinned(qlonglong messageId) const;
    Q_INVOKABLE void jump(qlonglong messageId);
    Q_INVOKABLE void latest();
    Q_INVOKABLE void typing(bool active);
    void receivedTyping(const handlers::TypingFrame& frame);
    RecordModel* messages() const;
    RecordModel* conversations() const;
    RecordModel* textChannels() const;
    QVariantMap serverPreviews();
    RecordModel* uploads() const;
    RecordModel* blockedUsers() const;
    RecordModel* gifs() const;
    QVariantMap savedGifs() const;
    GifSearch* gifSearch() const;
    bool gifsLoaded() const;
    bool gifUploading() const;
    double gifUploadProgress() const;
    QString gifUploadError() const;
    Emoji* emoji() const;
    Place place() const;
    int peerId() const;
    bool savedMessages() const;
    int groupId() const;
    QString groupName() const;
    QVariantList groupMembers();
    int channelId() const;
    QString title() const;
    QString subtitle() const;
    QString peerAvatarUrl() const;
    QString peerStatus() const;
    QString peerServerTag() const;
    QString peerServerTagIcon() const;
    QString peerServerTagColor() const;
    QString peerServerTagServerName() const;
    History history() const;
    bool hasMore() const;
    bool canFetchAttachments() const;
    Sending sending() const;
    Composer composer() const;
    Composing composing() const;
    QVariantMap aimed();
    bool canAttach() const;
    bool directUnread() const;
    QVariantMap unreadServers() const;
    QVariantMap voiceChannelUnread() const;
    bool peerMuted() const;
    bool groupMuted() const;
    bool groupSaving() const;
    bool groupHistoryClearing() const;
    QString groupHistoryError() const;
    static int maxLength();
    static int maxUploads();
    static int maxGroupMembers();
    static int maxGroupNameLength();
    static qlonglong autoGifBytes();
    bool autoPlayMedia() const;
    void setAutoPlayMedia(bool enabled);
    static QUrl downloadsFolder();

    Q_INVOKABLE void openDirect(int userId);
    Q_INVOKABLE void openGroup(int conversationId);
    Q_INVOKABLE void createGroup(const QVariantList& userIds, const QString& name = {});
    Q_INVOKABLE void renameGroup(const QString& name);
    Q_INVOKABLE void addGroupMembers(const QVariantList& userIds);
    Q_INVOKABLE void leaveGroup();
    Q_INVOKABLE void clearGroupHistory(int conversationId);
    Q_INVOKABLE void muteGroup(int conversationId, bool on);
    Q_INVOKABLE void openChannel(int serverId, int channelId);
    Q_INVOKABLE void openThread(qlonglong messageId);
    Q_INVOKABLE void openNextUnreadThread();
    Q_INVOKABLE void closeThread();
    Q_INVOKABLE void close();
    Q_INVOKABLE void loadOlder();
    Q_INVOKABLE int remaining(const QString& text) const;
    Q_INVOKABLE bool canSend(const QString& text, bool withFiles = true) const;
    Q_INVOKABLE void send(const QString& text, bool withFiles = true);
    Q_INVOKABLE void edit(qlonglong messageId, const QString& text);
    Q_INVOKABLE void reply(qlonglong messageId, const QString& quote = {});
    Q_INVOKABLE void startEdit(qlonglong messageId);
    Q_INVOKABLE void editLast();
    Q_INVOKABLE void composeNew();
    Q_INVOKABLE int locate(qlonglong messageId);
    Q_INVOKABLE void remove(qlonglong messageId);
    Q_INVOKABLE void react(qlonglong messageId, const QString& emoji, bool on);
    Q_INVOKABLE void seen(qlonglong messageId);
    Q_INVOKABLE void copyText(qlonglong messageId) const;
    Q_INVOKABLE void copyMedia(qlonglong attachmentId);
    Q_INVOKABLE void attach(const QUrl& file);
    Q_INVOKABLE void pickBrowserAttachments();
    Q_INVOKABLE bool attachClipboard();
    Q_INVOKABLE void detach(int uploadId);
    Q_INVOKABLE void fetch(qlonglong attachmentId, bool preview);
    Q_INVOKABLE void stream(qlonglong attachmentId, AttachmentMediaPlayer* player);
    Q_INVOKABLE bool requestVideoPoster(qlonglong attachmentId, AttachmentMediaPlayer* player);
    Q_INVOKABLE bool storeVideoPoster(qlonglong attachmentId, const QString& dataUrl);
    Q_INVOKABLE void cancel(qlonglong attachmentId, bool preview);
    Q_INVOKABLE void refreshGifs();
    Q_INVOKABLE void uploadGif(const QUrl& file);
    Q_INVOKABLE void cancelGifUpload();
    Q_INVOKABLE void saveGif(qlonglong attachmentId);
    Q_INVOKABLE void removeGif(qlonglong gifId);
    Q_INVOKABLE void sendGif(qlonglong gifId);
    Q_INVOKABLE void sendLink(const QString& link);
    Q_INVOKABLE void fetchGif(qlonglong gifId, bool preview);
    Q_INVOKABLE void cancelGif(qlonglong gifId, bool preview);
    Q_INVOKABLE void saveAs(qlonglong attachmentId, const QUrl& target);
    Q_INVOKABLE void downloadBrowserAttachment(qlonglong attachmentId, const QString& name);
    Q_INVOKABLE QString linkHost(const QString& url) const;
    Q_INVOKABLE void openLink(const QString& url) const;
    Q_INVOKABLE bool openInternal(const QString& url);
    Q_INVOKABLE int mentionUser(const QString& url) const;
    Q_INVOKABLE int mentionStart(const QString& beforeCursor) const;
    QVariantList mentionUsers() const;
    void setMentionUsers(const std::vector<handlers::User>& users);
    void setMentionRoles(const std::vector<handlers::ServerRole>& roles);
    NotificationMode notificationMode() const;
    void setNotificationMode(NotificationMode mode);
    Q_INVOKABLE NotificationMode serverNotificationMode(int serverId) const;
    Q_INVOKABLE void setServerNotificationMode(int serverId, NotificationMode mode);
    void setDefaultNotificationMode(driscord::messages::NotificationMode mode);
    void setServerDocuments(std::function<const handlers::Server*(handlers::ServerId)> document);
    Q_INVOKABLE bool blocked(int userId) const;
    Q_INVOKABLE void block(int userId);
    Q_INVOKABLE void unblock(int userId);
    Q_INVOKABLE void mute(int userId, bool on);

    void setChannels(handlers::ServerId server, const QList<TextChannel>& channels, bool closeIfMissing = true);
    void setRoleColors(const QHash<qint64, QString>& colors);
    void setChannelContext(const std::vector<handlers::User>& users,
                           const std::vector<handlers::ServerRole>& roles,
                           const QHash<qint64, QString>& colors,
                           bool refresh = true);

    driscord::messages::Messages& core();
    std::size_t trimInactiveHistory();
    void setShown(bool shown);
    void end();

signals:
    void forwardChanged();
    void forwardDestinationsChanged();
    void forwarded();
    void discoveryChanged();
    void typingChanged();
    void jumped(qlonglong messageId);
    void mentionsChanged();
    void notificationModeChanged();
    void placeChanged();
    void conversationChanged();
    void historyInvalidated(const handlers::MessageLocation& location);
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
    void groupOpened(int conversationId);
    void groupRemoved(int conversationId);
    void groupHistoryChanged();
    void directReceived(int userId, const QString& title, const QString& text, const QString& avatarUrl);
    void groupReceived(int conversationId, const QString& title, const QString& text, const QString& avatarUrl);
    void channelReceived(int serverId, int channelId, const QString& title, const QString& text);
    void inviteLinkOpened(const QString& code);
    void channelLinkOpened(int serverId, int channelId);
    void spaceRoomLinkOpened(int serverId, int channelId, int roomId, int floor);

private:
    using Core = driscord::messages::Messages;

    struct ForwardDestinationKey {
        qint64 serverId = 0;
        qint64 targetId = 0;
        QString displayName;
        QString avatarUrl;
        int kind = 0;

        bool operator==(const ForwardDestinationKey&) const = default;
    };

    struct RefreshDirty {
        bool messages = false;
        bool conversations = false;
        bool textChannels = false;
        bool reads = false;
        bool blocks = false;
        bool discovery = false;
        bool typing = false;
        bool threadRoot = false;
    };

    Core::Ports ports();
    Core::Listener listener();
    void shutdown(bool notify);
    void notice(Core::Problem problem, const driscord::api::Failure* failure = nullptr);
    void incoming(const handlers::Message& message);
    void placed();
    void showMessages();
    void filed(handlers::AttachmentId attachment, bool preview);
    void showConversations();
    void showTextChannels();
    void showUploads();
    void showBlocks();
    void showGifs();
    void updateGifRows();
    void syncForwardDestinations();
    void markUserDirty(handlers::UserId userId, bool timelineAffected);
    std::optional<int> selectedConversationId() const;
    QString handOutGif(handlers::GifId gif, bool preview);
    QVariantMap user(handlers::UserId id);
    const TextChannel* openChannel() const;
    const handlers::PrivateConversation* openGroup() const;
    QString groupTitle(const handlers::PrivateConversation& conversation) const;
    std::vector<handlers::User> currentMentionUsers() const;
    std::span<const handlers::ServerRole> currentMentionRoles() const;
    QString notificationKey() const;
    NotificationMode notificationSetting(const QString& key) const;
    void setNotificationSetting(const QString& key, NotificationMode mode);
    driscord::messages::NotificationMode notificationMode(const QString& key,
                                                          std::optional<handlers::ServerId> server = {}) const;

    ApiClient* m_api;
    Notices* m_notices;
    UserDirectory* m_users;
    const handlers::UserId m_self;
    AttachmentCache* m_cache;
    MessageTimeline m_timeline;
    MessageMedia* m_media;
    RecordModel* m_conversations;
    RecordModel* m_textChannels;
    RecordModel* m_blockedUsers;
    RecordModel* m_gifs;
    GifSearch* m_gifSearch;
    Emoji* m_emoji;
    QTimer* m_refresh;
    QTimer* m_gifRows;
    QSet<qlonglong> m_pendingGifIds;
    handlers::ServerId m_server;
    handlers::MessageId m_threadRoot;
    QList<TextChannel> m_channels;
    std::vector<ForwardDestinationKey> m_forwardDestinations;
    std::optional<int> m_selectedConversationId;
    RefreshDirty m_refreshDirty;
    std::vector<handlers::User> m_mentionUsers;
    std::vector<handlers::ServerRole> m_mentionRoles;
    QVariantMap m_notificationModes;
    driscord::messages::NotificationMode m_defaultNotificationMode = driscord::messages::NotificationMode::All;
    std::function<const handlers::Server*(handlers::ServerId)> m_document;
    bool m_ended = false;
    bool m_destroying = false;
    bool m_refused = false;
    bool m_shown = false;
    bool m_autoPlayMedia = false;
    QString m_groupHistoryError;
    Core m_core;
};
