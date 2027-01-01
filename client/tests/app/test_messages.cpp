#include "api/messages/text.hpp"
#include "app/Notices.h"
#include "data/AttachmentCache.h"
#include "data/Directory.h"
#include "data/Emoji.h"
#include "data/GifSearch.h"
#include "data/MessageMedia.h"
#include "data/MessageTimeline.h"
#include "data/Messages.h"
#include "data/RecordModel.h"
#include "data/UserDirectory.h"
#include "media/AttachmentMediaPlayer.h"
#include "session/Session.h"
#include "support/session_harness.h"

#include <QAbstractItemModelTester>
#include <QBuffer>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMimeData>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QUrl>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using test_support::HttpRequest;
using test_support::HttpResponse;
using test_support::SessionHarness;
using test_support::user;

namespace {

    constexpr std::int64_t kGeneral = 12;
    constexpr std::int64_t kNews = 13;
    constexpr auto kHistory = "/servers/1/channels/12/messages/history";

    std::string stamp(int daysAgo, int hour, int minute) {
        return QDateTime(QDate::currentDate().addDays(-daysAgo), QTime(hour, minute))
            .toUTC()
            .toString(Qt::ISODate)
            .toStdString();
    }

    handlers::Message message(std::int64_t id,
                              std::int64_t author,
                              std::string content,
                              std::string created,
                              std::int64_t channel = kGeneral) {
        return {.id = handlers::MessageId{id},
                .author_id = handlers::UserId{author},
                .content = std::move(content),
                .created_at = std::move(created),
                .edited_at = std::nullopt,
                .attachments = {},
                .server_id = handlers::ServerId{1},
                .channel_id = handlers::ChannelId{channel},
                .recipient_id = std::nullopt};
    }

    handlers::Message direct(std::int64_t id, std::int64_t author, std::int64_t recipient, std::string content) {
        return {.id = handlers::MessageId{id},
                .author_id = handlers::UserId{author},
                .content = std::move(content),
                .created_at = stamp(0, 8, 0),
                .edited_at = std::nullopt,
                .attachments = {},
                .server_id = std::nullopt,
                .channel_id = std::nullopt,
                .recipient_id = handlers::UserId{recipient}};
    }

    handlers::Attachment
    attachment(std::int64_t id, handlers::AttachmentKind kind, std::string name, std::int64_t size) {
        return {.id = handlers::AttachmentId{id}, .kind = kind, .filename = std::move(name), .size = size};
    }

    handlers::Channel textChannel(std::int64_t id, std::string name, std::vector<handlers::Permission> permissions) {
        auto channel = test_support::channel(id, std::move(name), handlers::ChannelKind::Text);
        channel.permissions = std::move(permissions);
        return channel;
    }

    std::vector<handlers::Permission> writable(bool manage) {
        std::vector<handlers::Permission> permissions{handlers::Permission::ViewChannel,
                                                      handlers::Permission::SendMessages,
                                                      handlers::Permission::AttachFiles};
        if (manage)
            permissions.push_back(handlers::Permission::ManageMessages);
        return permissions;
    }

    template<class Value>
    QByteArray json(const Value& value) {
        return QByteArray::fromStdString(driscord::api::write(value));
    }

    QVariantMap rowOf(const RecordModel* model, const QVariant& id) { return model->get(model->indexOfId(id)); }

    QVariantMap attachmentOf(const RecordModel* model, qlonglong messageId, qlonglong attachmentId) {
        for (const auto& value : rowOf(model, messageId).value("attachments").toList()) {
            const auto record = value.toMap();
            if (record.value("id").toLongLong() == attachmentId)
                return record;
        }
        return {};
    }

    QString clock(int hour, int minute) { return QLocale().toString(QTime(hour, minute), QLocale::ShortFormat); }

    QString dayLabel(int daysAgo) { return QLocale().toString(QDate::currentDate().addDays(-daysAgo), "MMMM d, yyyy"); }

    qint64 directorySize(const QString& path) {
        qint64 total = 0;
        for (const auto& file : QDir(path).entryInfoList(QDir::Files)) total += file.size();
        return total;
    }

    void writeFile(const QString& path, qint64 bytes, int minutesAgo) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QByteArray(bytes, 'x')) == bytes);
        QVERIFY(file.flush());
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(-60LL * minutesAgo),
                                 QFileDevice::FileModificationTime));
    }

    // Serve real history responses without network or UI timing in the projection measurements.
    struct TimelineApi final : driscord::api::Client {
        Done history;
        std::vector<driscord::api::SendOptions> downloads;

        void send(const driscord::api::Request& request, Done done) override { send(request, std::move(done), {}); }
        void send(const driscord::api::Request& request, Done done, driscord::api::SendOptions options) override {
            if (request.path.ends_with("/messages/history"))
                history = std::move(done);
            else if (options.progress)
                downloads.push_back(std::move(options));
        }
    };

    struct Timeline {
        TimelineApi api;
        QObject owner;
        QTemporaryDir directory;
        AttachmentCache cache{directory.path(), 1024, {}, {}};
        int lookups = 0;
        std::vector<handlers::User> mentions;
        MessageTimeline view{handlers::UserId{42},
                             &cache,
                             [this](handlers::UserId) {
                                 ++lookups;
                                 return QVariantMap{{"displayName", QStringLiteral("Ada")}};
                             },
                             [this] { return mentions; },
                             [] { return std::span<const handlers::ServerRole>{}; },
                             [] { return std::pair{true, false}; },
                             [] { return std::string{}; },
                             &owner};
        using Core = MessageTimeline::Core;
        Core::Ports ports() {
            Core::Ports result{};
            result.cache_path = [](handlers::AttachmentId id, bool) { return std::to_string(id.value); };
            result.cached = [](const std::string&) { return false; };
            return result;
        }
        Core::Listener listener() {
            Core::Listener result{};
            result.file = [this](handlers::AttachmentId id, bool) { view.refreshAttachment(core, id); };
            return result;
        }
        Core core{handlers::UserId{42}, handlers::RestApi{api}, ports(), listener()};

        Timeline() { core.open_channel(handlers::ServerId{1}, handlers::ChannelId{kGeneral}); }

        void load(int count, int attachments = 0) {
            if (!core.messages().empty())
                core.older();
            QVERIFY(api.history);
            handlers::MessagePage page{.messages = {}, .has_more = true};
            const auto time = stamp(0, 10, 0);
            const auto first = core.messages().empty() ? 20000 : core.messages().back().id.value - 1;
            for (int i = 0; i < count; ++i) {
                auto row = message(first - i, 7, "hello", time);
                if (i < attachments)
                    row.attachments.push_back(attachment(i + 1, handlers::AttachmentKind::File, "note.txt", 1000));
                page.messages.push_back(std::move(row));
            }
            std::exchange(api.history, {})({.status = 200, .body = driscord::api::write(page)});
        }
    };

    struct Chat : SessionHarness {
        Chat() {
            auto document = documents.value(1);
            document.channels.push_back(textChannel(kGeneral, "general", writable(true)));
            document.channels.push_back(textChannel(kNews, "news", {handlers::Permission::ViewChannel}));
            document.roles = std::vector<handlers::ServerRole>{{.id = handlers::RoleId{102},
                                                                .server_id = handlers::ServerId{1},
                                                                .name = "Players",
                                                                .color = "#7db7ff",
                                                                .position = 2,
                                                                .permissions = {handlers::Permission::ViewChannel}}};
            document.members[1].role_ids = std::vector{handlers::RoleId{102}};
            documents.insert(1, document);
            http.setHandler([this](const HttpRequest& request) { return chat(request); });
        }

        HttpResponse chat(const HttpRequest& request) {
            const auto path = QString::fromUtf8(request.path);
            if (request.method == "POST" && path == "/users/me/messages/forward") {
                forwards.append(request);
                return forwardReplies.isEmpty() ? HttpResponse{.status = 403} : forwardReplies.takeFirst();
            }
            if (request.method == "GET" && path == "/users/me/conversations/9" && privateConversation)
                return {.body = json(*privateConversation)};
            if (request.method == "POST" && path.endsWith("/messages/browse") &&
                QJsonDocument::fromJson(request.body).object().contains("around"))
                return {.status = 404};
            if (request.method == "POST" && path.endsWith("/messages/history")) {
                histories.append(request);
                const auto before = QJsonDocument::fromJson(request.body).object().value("before");
                const auto key = before.isDouble() ? path + "?" + QString::number(before.toInteger()) : path;
                return {.body = pages.value(key, R"({"messages":[],"has_more":false})")};
            }
            if (request.method == "POST" && path.endsWith("/messages")) {
                sends.append(request);
                if (!sendReplies.isEmpty())
                    return sendReplies.takeFirst();
                const auto content = QJsonDocument::fromJson(request.body).object().value("content").toString();
                return {.status = 201,
                        .body = json(message(nextMessage++, 42, content.toStdString(), stamp(0, 10, 0)))};
            }
            if (request.method == "POST" && path == "/users/me/attachments") {
                uploads.append(request);
                if (!uploadReplies.isEmpty())
                    return uploadReplies.takeFirst();
                return {.status = 201,
                        .body = json(attachment(nextAttachment++, handlers::AttachmentKind::Image, "photo.png", 6))};
            }
            if (request.method == "GET" && path.contains("/attachments/")) {
                downloads.append(request);
                return files.value(path, HttpResponse{.status = 404});
            }
            if ((request.method == "PUT" || request.method == "DELETE") && path.endsWith("/block"))
                return {.status = 204};
            if ((request.method == "PUT" || request.method == "DELETE") && path.contains("/reactions/")) {
                reactions.append(request);
                return {.status = reactionStatus};
            }
            return respond(request);
        }

        bool openChat(const std::vector<handlers::ChannelRead>& reads = {}) {
            if (!login())
                return false;
            startSession();
            if (!QTest::qWaitFor([this] { return gateway.isOpen(); }, test_support::kHarnessWaitMs))
                return false;
            sendReady();
            session->directory()->selectServer(1);
            gateway.frame(
                handlers::ServerFrame{handlers::ServerDocumentFrame{.server = documents.value(1), .reads = reads}});
            return QTest::qWaitFor(
                [this] {
                    return messages()->channelId() == kGeneral && messages()->history() == Messages::History::Idle;
                },
                test_support::kHarnessWaitMs);
        }

        void page(const QString& key, const std::vector<handlers::Message>& messages, bool hasMore) {
            pages.insert(key, json(handlers::MessagePage{.messages = messages, .has_more = hasMore}));
        }

        Messages* messages() const { return session->messages(); }
        RecordModel* rows() const { return session->messages()->messages(); }

        QMap<QString, QByteArray> pages;
        QList<HttpRequest> forwards;
        QList<HttpResponse> forwardReplies;
        QList<HttpRequest> histories;
        QList<HttpRequest> sends;
        QList<HttpRequest> uploads;
        QList<HttpRequest> downloads;
        QList<HttpRequest> reactions;
        int reactionStatus = 204;
        QList<HttpResponse> sendReplies;
        QList<HttpResponse> uploadReplies;
        QMap<QString, HttpResponse> files;
        std::int64_t nextMessage = 100;
        std::int64_t nextAttachment = 500;
        std::optional<handlers::PrivateConversation> privateConversation;
    };

    std::vector<handlers::Message> newestPage() {
        auto edited = message(7, 7, "seen?", stamp(0, 9, 5));
        edited.edited_at = stamp(0, 9, 6);
        return {message(8, 7, "yes", stamp(0, 9, 6)),
                edited,
                message(6, 42, "and again", stamp(0, 9, 3)),
                message(5, 42, "morning", stamp(0, 9, 0))};
    }

    std::vector<handlers::Message> olderPage() {
        auto attached = message(2, 7, "files", stamp(1, 21, 14));
        attached.attachments = {
            attachment(21, handlers::AttachmentKind::Image, "photo.jpg", 188416),
            attachment(22, handlers::AttachmentKind::Gif, "dance.gif", 8808038),
            attachment(23, handlers::AttachmentKind::Video, "clip.mp4", 1000),
            attachment(24, handlers::AttachmentKind::Audio, "song.mp3", 2048),
            attachment(25, handlers::AttachmentKind::File, "notes.txt", 12),
            attachment(26, handlers::AttachmentKind::File, "odd.bin", 3),
        };
        attached.attachments[0].width = 640;
        attached.attachments[0].height = 480;
        attached.attachments[3].title = "Song";
        attached.attachments[3].artist = "Band";
        return {message(4, 7, "later", stamp(1, 21, 30)),
                message(3, 7, "soon", stamp(1, 21, 18)),
                attached,
                message(1, 7, "<b>old</b> & co", stamp(3, 10, 0))};
    }

} // namespace

class Opened : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl& url) { urls.append(url); }
};

class TestMessages : public QObject {
    Q_OBJECT

private slots:
    void olderPagesPreserveTheAnchorAndOnlyProjectNewAuthors() {
        Timeline t;
        auto* model = t.view.model();
        const int rows = qEnvironmentVariableIntValue("DRISCORD_TIMELINE_ROWS");
        const int target = rows ? rows : 6500;
        const int initial = rows ? target - 50 : 50;
        t.load(initial);
        t.view.refresh(t.core);
        QPersistentModelIndex anchor(model->index(12));
        for (int count = initial + 50; count <= target; count += 50) {
            t.load(50);
            t.lookups = 0;
            QElapsedTimer timer;
            timer.start();
            t.view.refresh(t.core);
            const auto elapsed = timer.nsecsElapsed();
            const auto authors = t.lookups;
            QCOMPARE(model->count(), count);
            QVERIFY(model->get(count - 51).value("grouped").toBool());
            QVERIFY(!model->get(count - 1).value("grouped").toBool());
            QCOMPARE(model->get(anchor.row()).value("id").toLongLong(), 19988LL);
            if (count == target) {
                auto changed = t.core.messages()[10];
                changed.reactions = std::vector{handlers::Reaction{.emoji = "👍", .user_ids = {handlers::UserId{42}}}};
                t.core.received(changed);
                timer.restart();
                t.view.refresh(t.core);
                const auto reaction = timer.nsecsElapsed();
                QCOMPARE(rowOf(model, 19990LL).value("reactions").toList().size(), 1);
                t.core.received(message(20001, 7, "new", stamp(0, 10, 1)));
                timer.restart();
                t.view.refresh(t.core);
                const auto incoming = timer.nsecsElapsed();
                QCOMPARE(model->get(0).value("id").toLongLong(), 20001LL);
                QCOMPARE(model->get(anchor.row()).value("id").toLongLong(), 19988LL);
                qInfo() << "TIMELINE_NS" << count << authors << elapsed << reaction << incoming;
            }
            QCOMPARE(authors, 50);
        }
    }

    void longHistoryKeepsRecentProjectionsWhenTheWindowShifts() {
        Timeline t;
        t.load(13000);
        t.view.refresh(t.core);
        auto* model = t.view.model();
        QPersistentModelIndex anchor(model->index(12));
        t.core.received(message(20001, 7, "new", stamp(0, 10, 1)));
        t.view.refresh(t.core);
        t.lookups = 0;
        t.view.refresh(t.core);
        // Keep 12,800 projections. Rebuild only the older, uncached tail.
        QCOMPARE(t.lookups, 201);
        QCOMPARE(model->get(anchor.row()).value("id").toLongLong(), 19988LL);
        auto older = t.core.messages().back();
        older.content = "edited";
        t.core.received(older);
        t.view.refresh(t.core);
        QCOMPARE(model->get(13000).value("text").toString(), QStringLiteral("edited"));
    }

    void coldProjectionRechecksAuthorsMentionsAndAttachments() {
        Timeline t;
        t.load(3, 1);
        auto first = t.core.messages().front();
        first.content = "hello @ada";
        auto second = t.core.messages()[1];
        second.content = "again @ada";
        t.core.received(first);
        t.core.received(second);
        t.view.refresh(t.core);
        auto* model = t.view.model();
        const auto before = model->get(0);
        const auto roles = model->roleNames();
        QCOMPARE(before.size(), roles.size());
        for (auto it = roles.cbegin(); it != roles.cend(); ++it)
            QCOMPARE(model->data(model->index(0), it.key()), before.value(QString::fromUtf8(it.value())));

        QSignalSpy changes(model, &QAbstractItemModel::dataChanged);
        t.lookups = 0;
        t.view.clearCache();
        t.view.refresh(t.core);
        QCOMPARE(t.lookups, 3);
        QCOMPARE(model->get(0), before);
        QCOMPARE(changes.size(), 0);

        t.mentions.push_back(user(8, "ada"));
        first.attachments.front().filename = "updated.txt";
        t.core.received(first);
        t.view.clearCache();
        t.view.refresh(t.core);
        for (int row = 0; row < 2; ++row)
            QVERIFY(model->get(row).value("html").toString().contains(QStringLiteral("href=\"user:8\"")));
        QCOMPARE(attachmentOf(model, first.id.value, 1).value("name").toString(), QStringLiteral("updated.txt"));
    }

    void repeatedAuthorLookupsFollowProfileAndPresenceUpdates() {
        Chat h;
        UserDirectory directory(&h.api, QString());
        auto& cache = directory.cache();
        const handlers::UserId id{7};
        cache.offer(user(7, "ada"));
        const auto first = directory.user(id);
        QVERIFY(first);
        QVERIFY(first->isSharedWith(directory.user(id).value()));
        cache.offer(user(7, "ada", 2, "Ada"));
        QCOMPARE(directory.user(id)->value("displayName").toString(), QStringLiteral("Ada"));
        cache.replace_presence({{.user_id = id, .status = handlers::UserStatus::Dnd}});
        QCOMPARE(directory.user(id)->value("status").toString(), QStringLiteral("dnd"));
        cache.end();
        const auto ended = directory.user(id);
        QVERIFY(ended);
        QVERIFY(!ended->isSharedWith(directory.user(id).value()));
    }

    void indexedMentionsMatchSingleMessageFormatting() {
        const std::vector users{user(7, "anna"), user(8, "anna smith"), user(9, "кот"), user(10, "anna")};
        const std::vector roles{
            handlers::ServerRole{.id = handlers::RoleId{1}, .name = "anna smith"},
            handlers::ServerRole{.id = handlers::RoleId{2}, .name = "anna smith support"},
            handlers::ServerRole{.id = handlers::RoleId{3}, .name = "duplicate"},
            handlers::ServerRole{.id = handlers::RoleId{4}, .name = "duplicate"},
            handlers::ServerRole{.id = handlers::RoleId{5}, .name = "@everyone", .is_everyone = true},
        };
        const driscord::messages::HtmlMentions index(users, roles);
        for (const auto* body : {"@anna smith, @anna smith support. (@кот)! @anna",
                                 "@duplicate <@&3> <@&04> @everyone",
                                 "@annabelle mail@anna https://example.test/@anna <b>& @unknown"})
            QCOMPARE(index.to_html(body), driscord::messages::to_html(body, users, roles));
    }

    void mentionOutsideProjectionWindowRefreshesOnRename() {
        Timeline t;
        t.load(12801);
        auto older = t.core.messages().back();
        older.content = "hello @robert";
        t.core.received(older);
        t.view.refresh(t.core);
        auto* model = t.view.model();
        const auto link = QStringLiteral("href=\"user:8\"");
        const auto linked = [&] { return model->get(12800).value("html").toString().contains(link); };
        QVERIFY(!linked());
        QVERIFY(!t.view.invalidateUser(handlers::UserId{8}, false));
        t.mentions.push_back(user(8, "robert", 2, "Robert"));
        QVERIFY(t.view.invalidateUser(handlers::UserId{8}, true));
        t.view.refresh(t.core);
        QVERIFY(linked());
        older.content = "no mentions";
        t.core.received(older);
        t.view.refresh(t.core);
        QVERIFY(!t.view.invalidateUser(handlers::UserId{8}, true));
    }

    void downloadProgressOnlyUpdatesVisibleAttachments() {
        Timeline t;
        const int count = qEnvironmentVariableIntValue("DRISCORD_TIMELINE_ROWS");
        t.load(count ? count : 5, count ? 1000 : 2);
        auto shared = t.core.messages().back();
        shared.attachments = t.core.messages().front().attachments;
        t.core.received(shared);
        t.view.refresh(t.core);
        auto* model = t.view.model();
        const auto repeatedId = shared.id.value;
        const handlers::AttachmentId first{1};
        const handlers::AttachmentId second{2};
        t.core.fetch(first, false);
        t.core.fetch(second, false);
        QCOMPARE(t.api.downloads.size(), 2U);
        int changes = 0;
        connect(model, &RecordModel::dataChanged, model, [&](const QModelIndex&, const QModelIndex&) { ++changes; });
        QElapsedTimer timer;
        timer.start();
        for (int step = 1; step <= 500; ++step) t.api.downloads.front().progress(step, 1000);
        const auto elapsed = timer.nsecsElapsed();
        const auto notifications = changes;
        if (count)
            qInfo() << "TIMELINE_PROGRESS_NS" << count << notifications << elapsed;
        const auto progress = [&](qlonglong id, qlonglong file) {
            return attachmentOf(model, id, file).value("progress").toDouble();
        };
        QCOMPARE(qRound(progress(20000, 1) * 100), 50);
        QCOMPARE(qRound(progress(repeatedId, 1) * 100), 50);
        QCOMPARE(progress(19999, 2), 0.0);

        // A second download can trigger a full refresh in the middle of
        // notifying both rows that refer to the first file.
        connect(
            model,
            &RecordModel::dataChanged,
            model,
            [&] { t.api.downloads.back().progress(250, 1000); },
            Qt::SingleShotConnection);
        t.api.downloads.front().progress(600, 1000);
        QCOMPARE(progress(20000, 1), 0.60);
        QCOMPARE(progress(repeatedId, 1), 0.60);
        QCOMPARE(progress(19999, 2), 0.25);
        t.core.deleted(shared.id);
        t.view.refresh(t.core);
        t.api.downloads.back().progress(750, 1000);
        QCOMPARE(progress(19999, 2), 0.75);
        t.core.cancel(first, false);
        QCOMPARE(progress(20000, 1), -1.0);
        t.core.close();
        t.view.refresh(t.core);
        t.core.cancel(second, false);
        QCOMPARE(model->count(), 0);
        // Intermediate progress is displayed as a rounded percentage in QML.
        QVERIFY(notifications <= 100);
    }

    void posterLookupFollowsThePlayerAndConversation() {
        Timeline t;
        t.load(1, 1);
        MessageMedia media(nullptr, nullptr, &t.cache);
        AttachmentMediaPlayer player;
        QSignalSpy posters(&player, &AttachmentMediaPlayer::posterReady);
        const auto path = t.cache.videoPosterPath(handlers::AttachmentId{1});
        QImage image(32, 18, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(path, "JPEG"));
        QVERIFY(media.requestVideoPoster(t.core, 1, &player));
        player.clearSource();
        QVERIFY(media.requestVideoPoster(t.core, 1, &player));
        QTRY_COMPARE(posters.size(), 1);
        QCOMPARE(posters.front().front().toUrl().toLocalFile(), path);
        QVERIFY(posters.front().at(1).toBool());
        QVERIFY(!player.sourceDevice());

        QVERIFY(media.requestVideoPoster(t.core, 1, &player));
        t.cache.forgetShown();
        QCOMPARE(posters.size(), 2);
        QVERIFY(posters.last().front().toUrl().isEmpty());
        {
            MessageMedia temporary(nullptr, nullptr, &t.cache);
            QVERIFY(temporary.requestVideoPoster(t.core, 1, &player));
        }
        QTRY_COMPARE(posters.size(), 3);
        QVERIFY(posters.last().front().toUrl().isEmpty());

        QVERIFY(media.requestVideoPoster(t.core, 1, &player));
        t.core.deleted(t.core.messages().front().id);
        QTRY_COMPARE(posters.size(), 4);
        QVERIFY(posters.last().front().toUrl().isEmpty());
        QVERIFY(!media.requestVideoPoster(t.core, 1, &player));
        QVERIFY(!player.sourceDevice());
    }

    void videoPostersSurviveReopeningTheCache() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const handlers::AttachmentId attachment{81};
        QImage image(80, 45, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QBuffer encoded;
        QVERIFY(encoded.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&encoded, "JPEG"));
        {
            AttachmentCache cache(directory.path(), 1024 * 1024, {}, {});
            QStringList missing;
            cache.checkVideoPoster(attachment, this, [&](const auto& url) { missing.append(url.value()); });
            QTRY_COMPARE(missing, QStringList{QString{}});
            QVERIFY(!cache.storeVideoPoster(attachment, "invalid jpeg"));
            QVERIFY(cache.storeVideoPoster(attachment, encoded.data()));
        }
        AttachmentCache reopened(directory.path(), 1024 * 1024, {}, {});
        QUrl poster;
        reopened.checkVideoPoster(attachment, this, [&](const auto& url) { poster = QUrl(url.value()); });
        QTRY_VERIFY(!poster.isEmpty());
        QVERIFY(poster.isLocalFile());
        QCOMPARE(QImage(poster.toLocalFile()).size(), image.size());
        QThreadPool::globalInstance()->waitForDone();
    }

    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("messages-test");
        QLocale::setDefault(QLocale::c());
    }

    void init() {
        session_storage::clear();
        QSettings().remove(QStringLiteral("messages/autoPlayMedia"));
        QSettings().remove(QStringLiteral("messages/42/mutedGroups"));
        QSettings().remove(QStringLiteral("messages/42/clearedGroups"));
        QSettings().remove(QStringLiteral("messages/42/notifications"));
        QSettings().remove(QStringLiteral("messages/43/clearedGroups"));
        QSettings().remove(QStringLiteral("messages/43/notifications"));
        QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).removeRecursively();
    }

    void compactClockIsSeparateFromTheFullMessageTimestamp() {
        Chat h;
        h.page(kHistory,
               {message(2, 7, "yesterday", stamp(1, 14, 32)), message(1, 7, "invalid timestamp", "invalid")},
               false);
        QVERIFY(h.openChat());
        const auto yesterday = rowOf(h.rows(), 2LL);
        QCOMPARE(yesterday.value("clockTime").toString(), clock(14, 32));
        QVERIFY(yesterday.value("time").toString().contains(QStringLiteral("Yesterday")));
        QVERIFY(yesterday.value("clockTime") != yesterday.value("time"));
        QCOMPARE(rowOf(h.rows(), 1LL).value("clockTime").toString(), QString());
    }

    void sendStateTracksConfirmationAndLiveAuthorReceipts() {
        Chat h;
        auto service = message(9, 42, "joined", stamp(0, 9, 0));
        service.kind = handlers::MessageKind::MemberJoin;
        auto unread = message(6, 42, "not read", stamp(0, 8, 57));
        unread.read = false;
        auto read = message(5, 42, "read", stamp(0, 8, 56));
        read.read = true;
        h.page(kHistory,
               {service,
                message(8, 42, "already sent", stamp(0, 8, 59)),
                message(7, 7, "incoming", stamp(0, 8, 58)),
                unread,
                read},
               false);
        QVERIFY(h.openChat());
        QCOMPARE(rowOf(h.rows(), 9LL).value("sendState").toString(), QString());
        QCOMPARE(rowOf(h.rows(), 8LL).value("sendState").toString(), QStringLiteral("sent"));
        QCOMPARE(rowOf(h.rows(), 7LL).value("sendState").toString(), QString());
        QCOMPARE(rowOf(h.rows(), 6LL).value("sendState").toString(), QStringLiteral("unread"));
        QCOMPARE(rowOf(h.rows(), 5LL).value("sendState").toString(), QStringLiteral("read"));

        h.messages()->send(QStringLiteral("new message"));
        const auto pending = rowOf(h.rows(), 0LL);
        QVERIFY(pending.value("pending").toBool());
        QCOMPARE(pending.value("sendState").toString(), QStringLiteral("sending"));
        QTRY_VERIFY(h.rows()->indexOfId(100LL) >= 0);
        const auto confirmed = rowOf(h.rows(), 100LL);
        QVERIFY(!confirmed.value("pending").toBool());
        QCOMPARE(confirmed.value("sendState").toString(), QStringLiteral("sent"));
        QVERIFY(h.rows()->indexOfId(0LL) < 0);
        handlers::MessageReadFrame receipt;
        receipt.message_id = handlers::MessageId{100};
        receipt.server_id = handlers::ServerId{1};
        receipt.channel_id = handlers::ChannelId{kGeneral};
        h.gateway.frame(handlers::ServerFrame{receipt});
        QTRY_COMPARE(rowOf(h.rows(), 100LL).value("sendState").toString(), QStringLiteral("read"));
        QCOMPARE(rowOf(h.rows(), 8LL).value("sendState").toString(), QStringLiteral("read"));
        QCOMPARE(rowOf(h.rows(), 7LL).value("sendState").toString(), QString());
        QCOMPARE(rowOf(h.rows(), 9LL).value("sendState").toString(), QString());
    }

    void forwardingProjectsOriginsDestinationsAndPreservesComposeState() {
        Chat h;
        auto original = message(7, 7, "keep this", stamp(0, 9, 0));
        auto forwarded = message(8, 42, "forwarded body", stamp(0, 9, 1));
        forwarded.forwarded = handlers::MessageForwardOrigin{.message_id = handlers::MessageId{1},
                                                             .author_id = handlers::UserId{7},
                                                             .author_name = "<img src=external> Original author"};
        h.page(kHistory, {forwarded, original}, false);
        QVERIFY(h.openChat());
        QCOMPARE(rowOf(h.rows(), 8LL).value("forwardedAuthor").toString(),
                 QStringLiteral("<img src=external> Original author"));
        QVERIFY(!rowOf(h.rows(), 8LL).value("canEdit").toBool());
        QVERIFY(rowOf(h.rows(), 8LL).value("canDelete").toBool());
        QCOMPARE(rowOf(h.rows(), 7LL).value("forwardedAuthor").toString(), QString());

        const auto targets = h.messages()->forwardDestinations();
        QVERIFY(std::ranges::any_of(targets, [](const QVariant& row) {
            return row.toMap().value("kind") == QStringLiteral("saved");
        }));
        QVERIFY(std::ranges::any_of(targets, [](const QVariant& row) {
            const auto target = row.toMap();
            return target.value("kind") == QStringLiteral("channel") &&
                   target.value("destination").toMap().value("channelId").toInt() == kGeneral;
        }));
        QVERIFY(std::ranges::none_of(targets, [](const QVariant& row) {
            const auto target = row.toMap();
            return target.value("kind") == QStringLiteral("channel") &&
                   target.value("destination").toMap().value("channelId").toInt() == kNews;
        }));

        h.messages()->reply(7);
        const auto aimed = h.messages()->aimed();
        QSignalSpy completed(h.messages(), &Messages::forwarded);
        QSignalSpy sent(h.messages(), &Messages::sent);
        h.forwardReplies.append({.status = 403});
        h.messages()->forward(h.messages()->currentLocation(), {{"userId", 42}}, {8LL, 7LL});
        QVERIFY(h.messages()->forwarding());
        QTRY_VERIFY(!h.messages()->forwarding());
        QVERIFY(!h.messages()->forwardError().isEmpty());
        QCOMPARE(completed.count(), 0);
        QCOMPARE(h.messages()->composing(), Messages::Composing::Reply);
        QCOMPARE(h.messages()->aimed(), aimed);
        QCOMPARE(h.messages()->channelId(), kGeneral);
        QCOMPARE(h.forwards.size(), 1);
        const auto body = QJsonDocument::fromJson(h.forwards.front().body).object();
        QCOMPARE(body.value("source").toObject().value("channel_id").toInteger(), kGeneral);
        QCOMPARE(body.value("destination").toObject().value("user_id").toInteger(), 42);
        QCOMPARE(body.value("message_ids").toArray(), (QJsonArray{7, 8}));

        auto saved = direct(100, 42, 42, "forwarded body");
        saved.forwarded = forwarded.forwarded;
        h.forwardReplies.append({.status = 201, .body = json(handlers::MessageForwardResult{.messages = {saved}})});
        h.messages()->resetForward();
        QVERIFY(h.messages()->forwardError().isEmpty());
        h.messages()->forward(h.messages()->currentLocation(), {{"userId", 42}}, {8LL});
        QTRY_COMPARE(completed.count(), 1);
        QCOMPARE(sent.count(), 0);
        QCOMPARE(h.messages()->channelId(), kGeneral);
        QCOMPARE(h.messages()->composing(), Messages::Composing::Reply);
        QCOMPARE(h.messages()->aimed(), aimed);
    }

    void automaticMediaPlaybackIsOffByDefaultAndPersistsAcrossSessions() {
        {
            Chat h;
            QVERIFY(h.openChat());
            QVERIFY(!h.messages()->autoPlayMedia());
            QSignalSpy changed(h.messages(), &Messages::autoPlayMediaChanged);

            h.messages()->setAutoPlayMedia(true);
            QVERIFY(h.messages()->autoPlayMedia());
            QCOMPARE(changed.count(), 1);
            QVERIFY(QSettings().value(QStringLiteral("messages/autoPlayMedia")).toBool());

            h.messages()->setAutoPlayMedia(true);
            QCOMPARE(changed.count(), 1);
        }
        {
            Chat h;
            QVERIFY(h.openChat());
            QVERIFY(h.messages()->autoPlayMedia());
            QSignalSpy changed(h.messages(), &Messages::autoPlayMediaChanged);

            h.messages()->setAutoPlayMedia(false);
            QVERIFY(!h.messages()->autoPlayMedia());
            QCOMPARE(changed.count(), 1);
            QVERIFY(!QSettings().value(QStringLiteral("messages/autoPlayMedia")).toBool());
        }
    }

    void serverUnreadArrivesBeforeOpeningAnyServerAndClearsFromGatewayUpdates() {
        Chat h;
        QVERIFY(h.login());
        h.startSession();
        QVERIFY(QTest::qWaitFor([&h] { return h.gateway.isOpen(); }, test_support::kHarnessWaitMs));
        auto ready = h.readyFrame();
        ready.unread_servers = std::vector{handlers::ServerId{2}};
        h.gateway.frame(handlers::ServerFrame{ready});
        const QVariantMap work{{"2", true}};
        QTRY_COMPARE(h.messages()->unreadServers(), work);
        QCOMPARE(h.directory()->selectedServerId(), -1);
        QVERIFY(h.directory()->voiceChannels().isEmpty());
        QSignalSpy readsChanged(h.messages(), &Messages::readsChanged);
        h.gateway.frame(handlers::ServerFrame{handlers::UnreadServersFrame{.server_ids = {}}});
        QTRY_VERIFY(h.messages()->unreadServers().isEmpty());
        QCOMPARE(readsChanged.count(), 1);
    }

    void serverUnreadSummaryRemainsAuthoritativeOverCachedReadMarkersAndClearsOnShutdown() {
        Chat h;
        h.page(kHistory, {message(8, 7, "unread", stamp(0, 9, 0))}, false);
        QVERIFY(h.openChat({{.channel_id = handlers::ChannelId{kGeneral}, .last_message_id = 8, .last_read_id = 4}}));
        auto& core = h.messages()->core();
        core.unread_servers({handlers::ServerId{1}});
        const QVariantMap first{{"1", true}};
        QCOMPARE(h.messages()->unreadServers(), first);
        QSignalSpy readsChanged(h.messages(), &Messages::readsChanged);
        core.reads(handlers::ServerId{2},
                   {{.channel_id = handlers::ChannelId{20}, .last_message_id = 9, .last_read_id = 9}});
        auto incoming = message(10, 7, "another server", stamp(0, 9, 1), 20);
        incoming.server_id = handlers::ServerId{2};
        core.received(incoming);
        QCOMPARE(h.messages()->unreadServers(), first);
        QVERIFY(readsChanged.count() >= 2);
        QCOMPARE(h.messages()->channelId(), static_cast<int>(kGeneral));
        h.messages()->seen(8);
        QCOMPARE(h.messages()->unreadServers(), first);
        core.unread_servers({handlers::ServerId{2}});
        const QVariantMap second{{"2", true}};
        QCOMPARE(h.messages()->unreadServers(), second);

        const int beforeEnd = readsChanged.count();
        h.messages()->end();
        QVERIFY(h.messages()->unreadServers().isEmpty());
        QCOMPARE(readsChanged.count(), beforeEnd + 1);
    }

    void typingShowsThreeNamesThenTwoAndTheRemainingCount() {
        Chat h;
        h.usersBody =
            json(std::vector{user(8, "carol", 1, "Carol"), user(9, "dan", 1, "Dan"), user(10, "eve", 1, "Eve")});
        QVERIFY(h.openChat());
        auto frame = handlers::TypingFrame{
            .user_id = handlers::UserId{7},
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{kGeneral},
            .expires_at = QDateTime::currentDateTimeUtc().addSecs(6).toString(Qt::ISODateWithMs).toStdString(),
            .active = true};
        h.gateway.frame(handlers::ServerFrame{frame});
        QTRY_COMPARE(h.messages()->typingText(), QStringLiteral("Bob B is typing…"));
        for (const auto id : {8, 9}) {
            frame.user_id = handlers::UserId{id};
            h.gateway.frame(handlers::ServerFrame{frame});
        }
        QTRY_COMPARE(h.messages()->typingText(), QStringLiteral("Bob B, Carol, Dan are typing…"));
        frame.user_id = handlers::UserId{10};
        h.gateway.frame(handlers::ServerFrame{frame});
        QTRY_COMPARE(h.messages()->typingText(), QStringLiteral("Bob B, Carol and 2 more are typing…"));
        frame.active = false;
        h.gateway.frame(handlers::ServerFrame{frame});
        QCOMPARE(h.messages()->typingText(), QStringLiteral("Bob B, Carol, Dan are typing…"));
        h.messages()->openDirect(7);
        QVERIFY(h.messages()->typingText().isEmpty());
    }

    void serverTagsUseAccountMetadataAndRefreshAfterTheChoiceIsCleared() {
        Chat h;
        auto document = h.documents.value(1);
        auto& bob = document.members[1].user;
        bob.server_tag = driscord::api::Nullable<handlers::UserServerTag>{
            handlers::UserServerTag{.server_id = handlers::ServerId{99},
                                    .server_name = "A private server",
                                    .text = "AbC12",
                                    .icon = "shield",
                                    .color = "#123ABC"}};
        h.documents.insert(1, document);
        h.page(kHistory, {message(8, 7, "hello", stamp(0, 9, 6))}, false);
        QVERIFY(h.openChat());
        QTRY_COMPARE(rowOf(h.rows(), 8LL).value("serverTag").toString(), QStringLiteral("AbC12"));
        QCOMPARE(rowOf(h.rows(), 8LL).value("serverTagIcon").toString(), QStringLiteral("shield"));
        QCOMPARE(rowOf(h.rows(), 8LL).value("serverTagColor").toString(), QStringLiteral("#123ABC"));
        QCOMPARE(rowOf(h.rows(), 8LL).value("serverTagServerName").toString(), QStringLiteral("A private server"));
        QCOMPARE(h.directory()->memberProfile(7).value("serverTag").toString(), QStringLiteral("AbC12"));

        ++*bob.version;
        bob.server_tag = driscord::api::Nullable<handlers::UserServerTag>{};
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(rowOf(h.rows(), 8LL).value("serverTag").toString().isEmpty());
        QVERIFY(rowOf(h.rows(), 8LL).value("serverTagIcon").toString().isEmpty());
        QVERIFY(rowOf(h.rows(), 8LL).value("serverTagColor").toString().isEmpty());
        QVERIFY(rowOf(h.rows(), 8LL).value("serverTagServerName").toString().isEmpty());
        QVERIFY(h.directory()->memberProfile(7).value("serverTag").toString().isEmpty());
    }

    void loadingOlderMessagesRegroupsAnUnchangedCachedRow() {
        Chat h;
        h.page(kHistory, {message(3, 7, "newest", stamp(0, 10, 3)), message(2, 7, "existing", stamp(0, 10, 2))}, true);
        h.page(QString(kHistory) + "?2", {message(1, 7, "older", stamp(0, 10, 1))}, true);
        QVERIFY(h.openChat());
        const auto existing = rowOf(h.rows(), 2LL);
        QVERIFY(!existing.value("grouped").toBool());
        QVERIFY(existing.value("day").toString().isEmpty());
        QVERIFY(!existing.value("firstUnread").toBool());
        QVERIFY(!existing.value("threadUnread").toBool());

        h.messages()->loadOlder();
        QTRY_COMPARE(h.rows()->count(), 3);
        auto regrouped = existing;
        regrouped.insert(QStringLiteral("grouped"), true);
        QCOMPARE(rowOf(h.rows(), 2LL), regrouped);
    }

    void aChannelPageIsShownNewestFirstWithDividersAndGroups() {
        Chat h;
        h.page(kHistory, newestPage(), true);
        auto older = json(handlers::MessagePage{.messages = olderPage(), .has_more = false});
        older.replace(R"("id":26,"kind":"file")", R"("id":26,"kind":"hologram")");
        h.pages.insert(QString(kHistory) + "?5", older);
        QVERIFY(h.openChat({{.channel_id = handlers::ChannelId{kGeneral}, .last_message_id = 8, .last_read_id = 4}}));
        QAbstractItemModelTester tester(h.rows(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto* rows = h.rows();

        QCOMPARE(rows->count(), 4);
        QCOMPARE(rows->get(0).value("id").toLongLong(), 8);
        QCOMPARE(rows->get(3).value("id").toLongLong(), 5);
        QCOMPARE(rows->get(0).value("threadReplyCount").toLongLong(), 0);
        QCOMPARE(rows->get(0).value("threadRootId").toLongLong(), -1);
        QVERIFY(h.messages()->hasMore());
        QVERIFY(rows->get(3).value("day").toString().isEmpty());
        for (int at = 0; at < rows->count(); ++at) QVERIFY(!rows->get(at).value("firstUnread").toBool());

        h.messages()->loadOlder();
        QTRY_COMPARE(rows->count(), 8);
        QVERIFY(!h.messages()->hasMore());
        QCOMPARE(h.histories.size(), 2);
        QCOMPARE(QJsonDocument::fromJson(h.histories.last().body).object().value("before").toInteger(), 5);
        for (int at = 0; at < rows->count(); ++at) QCOMPARE(rows->get(at).value("id").toLongLong(), 8 - at);

        const auto one = rowOf(rows, 1LL);
        QCOMPARE(one.value("day").toString(), dayLabel(3));
        QCOMPARE(one.value("time").toString(),
                 QLocale().toString(QDateTime(QDate::currentDate().addDays(-3), QTime(10, 0)), QLocale::ShortFormat));
        QCOMPARE(one.value("text").toString(), QStringLiteral("<b>old</b> & co"));
        QCOMPARE(one.value("html").toString(), QString::fromStdString(driscord::messages::to_html("<b>old</b> & co")));
        QVERIFY(one.value("html").toString().contains("&lt;b&gt;old&lt;/b&gt; &amp; co"));
        QVERIFY(!one.value("grouped").toBool());
        QCOMPARE(one.value("displayName").toString(), QStringLiteral("Bob B"));
        QCOMPARE(one.value("authorId").toInt(), 7);
        QCOMPARE(one.value("roleColor").toString(), QStringLiteral("#7db7ff"));

        const auto two = rowOf(rows, 2LL);
        QCOMPARE(two.value("day").toString(), dayLabel(1));
        QCOMPARE(two.value("time").toString(), QStringLiteral("Yesterday at ") + clock(21, 14));
        QVERIFY(!two.value("grouped").toBool());
        QVERIFY(rowOf(rows, 3LL).value("grouped").toBool());
        QVERIFY(rowOf(rows, 3LL).value("day").toString().isEmpty());
        QVERIFY(!rowOf(rows, 4LL).value("grouped").toBool());

        const auto five = rowOf(rows, 5LL);
        QCOMPARE(five.value("day").toString(), dayLabel(0));
        QCOMPARE(five.value("time").toString(), QStringLiteral("Today at ") + clock(9, 0));
        QVERIFY(!five.value("grouped").toBool());
        QVERIFY(five.value("mine").toBool());
        QVERIFY(five.value("canEdit").toBool());
        QVERIFY(five.value("canDelete").toBool());
        QVERIFY(five.value("roleColor").toString().isEmpty());
        QVERIFY(!five.value("firstUnread").toBool());
        QVERIFY(rowOf(rows, 6LL).value("grouped").toBool());
        QVERIFY(!rowOf(rows, 6LL).value("firstUnread").toBool());

        const auto seven = rowOf(rows, 7LL);
        QVERIFY(seven.value("firstUnread").toBool());
        QVERIFY(!seven.value("grouped").toBool());
        QVERIFY(seven.value("edited").toBool());
        QVERIFY(!seven.value("mine").toBool());
        QVERIFY(!seven.value("canEdit").toBool());
        QVERIFY(seven.value("canDelete").toBool());
        QVERIFY(rowOf(rows, 8LL).value("grouped").toBool());
        QVERIFY(!rowOf(rows, 8LL).value("firstUnread").toBool());

        const auto attachments = two.value("attachments").toList();
        QCOMPARE(attachments.size(), 6);
        const auto image = attachments[0].toMap();
        QCOMPARE(image.value("id").toLongLong(), 21);
        QCOMPARE(image.value("kind").toString(), QStringLiteral("image"));
        QCOMPARE(image.value("name").toString(), QStringLiteral("photo.jpg"));
        QCOMPARE(image.value("sizeText").toString(), QStringLiteral("184 KB"));
        QCOMPARE(image.value("bytes").toLongLong(), 188416);
        QCOMPARE(image.value("width").toInt(), 640);
        QCOMPARE(image.value("height").toInt(), 480);
        QVERIFY(image.value("preview").toString().isEmpty());
        QVERIFY(image.value("source").toString().isEmpty());
        QCOMPARE(image.value("progress").toDouble(), -1.0);
        QCOMPARE(attachments[1].toMap().value("kind").toString(), QStringLiteral("gif"));
        QCOMPARE(attachments[1].toMap().value("sizeText").toString(), QStringLiteral("8.4 MB"));
        QCOMPARE(attachments[2].toMap().value("kind").toString(), QStringLiteral("video"));
        QCOMPARE(attachments[2].toMap().value("width").toInt(), 0);
        const auto song = attachments[3].toMap();
        QCOMPARE(song.value("kind").toString(), QStringLiteral("audio"));
        QCOMPARE(song.value("title").toString(), QStringLiteral("Song"));
        QCOMPARE(song.value("artist").toString(), QStringLiteral("Band"));
        QCOMPARE(attachments[4].toMap().value("kind").toString(), QStringLiteral("file"));
        QVERIFY(attachments[4].toMap().value("title").toString().isEmpty());
        QCOMPARE(attachments[5].toMap().value("kind").toString(), QStringLiteral("file"));
    }

    void aMessageThatIsOnlyAGifLinkShowsTheGifInsteadOfText() {
        Chat h;
        const std::string link = "https://static.klipy.com/a/md.mp4#498x280&still=sm.jpg";
        auto answer = message(3, 42, "nice", stamp(0, 9, 2));
        answer.reply_to = handlers::MessageReply{.id = handlers::MessageId{1},
                                                 .author_id = handlers::UserId{7},
                                                 .excerpt = link,
                                                 .attachment = std::nullopt,
                                                 .kind = std::nullopt};
        h.page(kHistory,
               {answer, message(2, 7, "see " + link, stamp(0, 9, 1)), message(1, 7, " " + link + "\n", stamp(0, 9, 0))},
               false);
        QVERIFY(h.openChat());
        auto* rows = h.rows();
        QTRY_COMPARE(rows->count(), 3);
        QCOMPARE(rowOf(rows, 3LL).value("replyExcerpt").toString(), QStringLiteral("GIF"));
        QCOMPARE(rowOf(rows, 3LL).value("replyGif").toString(), QStringLiteral("https://static.klipy.com/a/sm.jpg"));
        QVERIFY(rowOf(rows, 2LL).value("replyGif").toString().isEmpty());

        const auto gif = rowOf(rows, 1LL);
        QVERIFY(gif.value("html").toString().isEmpty());
        const auto linked = gif.value("linked").toMap();
        QCOMPARE(linked.value("url").toString(), QStringLiteral("https://static.klipy.com/a/md.mp4"));
        QCOMPARE(linked.value("kind").toString(), QStringLiteral("movie"));
        QCOMPARE(linked.value("width").toInt(), 498);
        QCOMPARE(linked.value("height").toInt(), 280);
        QCOMPARE(linked.value("still").toString(), QStringLiteral("https://static.klipy.com/a/sm.jpg"));

        const auto text = rowOf(rows, 2LL);
        QVERIFY(!text.value("html").toString().isEmpty());
        QVERIFY(text.value("linked").toMap().value("url").toString().isEmpty());
    }

    void gifSearchIsAvailableOnlyWithAFetchAndSendsNothingWithout() {
        GifSearch ready(QStringLiteral("us"), [](const QUrl&, auto) {});
        QVERIFY(ready.available());
        GifSearch bare(QString(), GifSearch::Fetch{});
        QVERIFY(!bare.available());
        bare.find(QStringLiteral("cats"));
        QCOMPARE(bare.state(), GifSearch::State::Empty);
    }

    void withoutManageMessagesOnlyOurOwnCanBeDeleted() {
        Chat h;
        h.page(kHistory, {message(2, 7, "theirs", stamp(0, 9, 1)), message(1, 42, "ours", stamp(0, 9, 0))}, false);
        QVERIFY(h.openChat());
        auto* rows = h.rows();
        QTRY_COMPARE(rows->count(), 2);
        QVERIFY(rowOf(rows, 2LL).value("canDelete").toBool());
        QSignalSpy changed(rows, &QAbstractItemModel::dataChanged);

        auto document = h.documents.value(1);
        document.channels[2].permissions = writable(false);
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(!rowOf(rows, 2LL).value("canDelete").toBool());
        QVERIFY(rowOf(rows, 1LL).value("canDelete").toBool());
        QVERIFY(rowOf(rows, 1LL).value("canEdit").toBool());
        QVERIFY(!changed.isEmpty());
        QCOMPARE(rows->count(), 2);
    }

    void gatewayMessagesAddChangeAndRemoveRows() {
        Chat h;
        h.page(kHistory, {message(1, 7, "first", stamp(0, 9, 0))}, false);
        QVERIFY(h.openChat({{.channel_id = handlers::ChannelId{kGeneral}, .last_message_id = 1, .last_read_id = 1},
                            {.channel_id = handlers::ChannelId{kNews}, .last_message_id = 3, .last_read_id = 3}}));
        QAbstractItemModelTester tester(h.rows(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto* rows = h.rows();
        auto* channels = h.messages()->textChannels();
        QTRY_COMPARE(rows->count(), 1);
        QVERIFY(!rowOf(channels, int(kNews)).value("unread").toBool());

        h.gateway.frame(
            handlers::ServerFrame{handlers::MessageFrame{.message = message(2, 7, "second", stamp(0, 9, 1))}});
        QCOMPARE(rows->count(), 2);
        QCOMPARE(rows->get(0).value("id").toLongLong(), 2);
        QVERIFY(rows->get(0).value("grouped").toBool());
        QVERIFY(!rows->get(0).value("firstUnread").toBool());

        auto edited = message(2, 7, "second, edited", stamp(0, 9, 1));
        edited.edited_at = stamp(0, 9, 2);
        QSignalSpy changed(rows, &QAbstractItemModel::dataChanged);
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = edited}});
        QCOMPARE(rows->count(), 2);
        QCOMPARE(rows->get(0).value("text").toString(), QStringLiteral("second, edited"));
        QVERIFY(rows->get(0).value("edited").toBool());
        QCOMPARE(changed.size(), 1);

        h.gateway.frame(handlers::ServerFrame{
            handlers::MessageFrame{.message = message(4, 7, "elsewhere", stamp(0, 9, 3), kNews)}});
        QCOMPARE(rows->count(), 2);
        QVERIFY(rowOf(channels, int(kNews)).value("unread").toBool());

        h.gateway.frame(handlers::ServerFrame{handlers::MessageDeletedFrame{.message_id = handlers::MessageId{2}}});
        QCOMPARE(rows->count(), 1);
        QCOMPARE(rows->get(0).value("id").toLongLong(), 1);
    }

    void threadRootPreviewRefreshesWithTheAuthorAndRoleColor() {
        Chat h;
        const auto root = message(1, 7, "discuss this", stamp(0, 9, 0));
        h.page(kHistory, {root}, false);
        h.http.setHandler([&h](const HttpRequest& request) {
            const auto body = QJsonDocument::fromJson(request.body).object();
            if (request.path.endsWith("/messages/browse") && body.contains("around"))
                return HttpResponse{.hold = true};
            if (request.path.endsWith("/messages/history") && body.value("thread_root_id").toInteger() > 0)
                return HttpResponse{.body = R"({"messages":[],"has_more":false})"};
            return h.chat(request);
        });
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        messages->openThread(1);
        QTRY_COMPARE(messages->history(), Messages::History::Idle);
        QVERIFY(messages->inThread());
        auto preview = messages->threadRoot();
        QCOMPARE(preview.value("displayName").toString(), QStringLiteral("Bob B"));
        QObject observer;
        connect(messages, &Messages::conversationChanged, &observer, [&preview, messages] {
            preview = messages->threadRoot();
        });

        h.session->users()->cache().offer(user(7, "bob", 2, "Updated Bob"));
        QTRY_COMPARE(preview.value("displayName").toString(), QStringLiteral("Updated Bob"));
        QVERIFY(preview.value("avatarUrl").toString().endsWith("/users/7/avatar?v=2"));
        messages->setRoleColors({{7, QStringLiteral("#ff2233")}});
        QCOMPARE(preview.value("roleColor").toString(), QStringLiteral("#ff2233"));
        QCOMPARE(preview.value("id").toLongLong(), 1);
        QVERIFY(messages->inThread());
    }

    void savedMessagesAreAlwaysFirstAndNeverNotifyOrStartACall() {
        Chat h;
        QVERIFY(h.login());
        h.startSession();
        QVERIFY(QTest::qWaitFor([&h] { return h.gateway.isOpen(); }, test_support::kHarnessWaitMs));
        h.sendReady();
        QCOMPARE(h.session->content(), Session::Content::Home);
        auto* conversations = h.messages()->conversations();
        QTRY_COMPARE(conversations->count(), 1);
        QCOMPARE(conversations->get(0).value("id").toInt(), 42);
        QVERIFY(conversations->get(0).value("savedMessages").toBool());
        QCOMPARE(conversations->get(0).value("displayName").toString(), QStringLiteral("Saved Messages"));
        QSignalSpy notified(h.messages(), &Messages::directReceived);
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = direct(25, 42, 42, "note")}});
        QCOMPARE(conversations->count(), 1);
        QVERIFY(!h.messages()->directUnread());
        QCOMPARE(notified.count(), 0);
        h.page("/users/42/dm/messages/history", {direct(25, 42, 42, "note")}, false);
        h.session->openDirect(42);
        QVERIFY(h.messages()->savedMessages());
        QCOMPARE(h.messages()->title(), QStringLiteral("Saved Messages"));
        QVERIFY(conversations->get(0).value("selected").toBool());
        QTRY_COMPARE(h.rows()->count(), 1);
        h.session->callConversation();
        QVERIFY(!h.session->callPending());
    }

    void listPreviewsFollowLiveEditsWithoutLoadingUnopenedHistory() {
        Chat h;
        QVERIFY(h.openChat({{.channel_id = handlers::ChannelId{kGeneral}}}));
        h.session->showHome();
        const auto histories = h.histories.size();
        auto incoming = direct(50, 7, 42, QString(300, QChar(0x044f)).toStdString());
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = incoming}});
        auto* conversations = h.messages()->conversations();
        QTRY_COMPARE(rowOf(conversations, 7).value("preview").toString(), QString(256, QChar(0x044f)));
        QCOMPARE(rowOf(conversations, 7).value("author").toString(), QStringLiteral("Bob B"));
        QCOMPARE(rowOf(conversations, 7).value("timestamp").toString(), QString::fromStdString(incoming.created_at));
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = direct(49, 7, 42, "older")}});
        QCOMPARE(rowOf(conversations, 7).value("lastMessageId").toLongLong(), 50);
        QCOMPARE(rowOf(conversations, 7).value("preview").toString(), QString(256, QChar(0x044f)));
        incoming.content = "edited";
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = incoming}});
        QCOMPARE(rowOf(conversations, 7).value("preview").toString(), QStringLiteral("edited"));
        h.gateway.frame(handlers::ServerFrame{handlers::MessageDeletedFrame{.message_id = incoming.id}});
        QVERIFY(rowOf(conversations, 7).value("preview").toString().isEmpty());
        QCOMPARE(h.histories.size(), histories);

        auto channelMessage = message(60, 7, "server preview", stamp(0, 9, 0));
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = channelMessage}});
        QCOMPARE(h.messages()->serverPreviews().value("1").toMap().value("preview").toString(),
                 QStringLiteral("server preview"));
        channelMessage.id = handlers::MessageId{61};
        channelMessage.content = "thread reply";
        channelMessage.thread_root_id = handlers::MessageId{60};
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = channelMessage}});
        QCOMPARE(h.messages()->serverPreviews().value("1").toMap().value("preview").toString(),
                 QStringLiteral("server preview"));
        QCOMPARE(h.histories.size(), histories);
    }

    void conversationsAndTextChannelsShowUnreadAndSelection() {
        Chat h;
        h.usersBody = json(std::vector{user(8, "carol", 1, "Carol")});
        QVERIFY(h.openChat({{.channel_id = handlers::ChannelId{kGeneral}, .last_message_id = 8, .last_read_id = 4},
                            {.channel_id = handlers::ChannelId{kNews}, .last_message_id = 3, .last_read_id = 3}}));
        auto* channels = h.messages()->textChannels();
        QAbstractItemModelTester channelTester(channels, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(channels->count(), 2);
        QCOMPARE(channels->get(0).value("name").toString(), QStringLiteral("general"));
        QVERIFY(channels->get(0).value("selected").toBool());
        QVERIFY(channels->get(0).value("unread").toBool());
        QVERIFY(!channels->get(1).value("selected").toBool());
        QVERIFY(!channels->get(1).value("unread").toBool());
        QCOMPARE(h.messages()->title(), QStringLiteral("general"));
        QVERIFY(h.messages()->subtitle().isEmpty());
        QCOMPARE(h.messages()->place(), Messages::Place::Channel);

        auto ready = h.readyFrame();
        ready.dms = std::vector<handlers::DirectConversation>{
            {.user_id = handlers::UserId{7}, .last_message_id = 20, .last_read_id = 10},
            {.user_id = handlers::UserId{8}, .last_message_id = 15, .last_read_id = 15}};
        QSignalSpy conversationsChanged(h.messages(), &Messages::conversationsChanged);
        h.gateway.frame(handlers::ServerFrame{ready});
        auto* conversations = h.messages()->conversations();
        QAbstractItemModelTester conversationTester(conversations,
                                                    QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(conversations->count(), 3);
        QVERIFY(!conversationsChanged.isEmpty());
        QVERIFY(h.messages()->directUnread());
        QCOMPARE(conversations->get(1).value("id").toInt(), 7);
        QCOMPARE(conversations->get(1).value("displayName").toString(), QStringLiteral("Bob B"));
        QCOMPARE(conversations->get(1).value("username").toString(), QStringLiteral("bob"));
        QCOMPARE(conversations->get(1).value("status").toString(), QStringLiteral("online"));
        QVERIFY(conversations->get(1).value("unread").toBool());
        QVERIFY(!conversations->get(2).value("unread").toBool());
        QTRY_COMPARE(conversations->get(2).value("displayName").toString(), QStringLiteral("Carol"));

        h.directory()->selectChannel(int(kNews));
        QTRY_COMPARE(h.messages()->channelId(), int(kNews));
        QVERIFY(!channels->get(0).value("selected").toBool());
        QVERIFY(channels->get(1).value("selected").toBool());

        QSignalSpy notified(h.messages(), &Messages::directReceived);
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = direct(25, 7, 42, "ping")}});
        QCOMPARE(notified.count(), 1);
        QCOMPARE(notified.at(0).at(0).toInt(), 7);
        QCOMPARE(notified.at(0).at(1).toString(), QStringLiteral("Bob B"));
        QCOMPARE(notified.at(0).at(2).toString(), QStringLiteral("ping"));
        QVERIFY(notified.at(0).at(3).toString().endsWith("/users/7/avatar?v=1"));

        h.session->openDirect(7);
        QCOMPARE(h.messages()->place(), Messages::Place::Direct);
        QCOMPARE(h.messages()->peerId(), 7);
        QCOMPARE(h.messages()->channelId(), -1);
        QCOMPARE(h.messages()->title(), QStringLiteral("Bob B"));
        QCOMPARE(h.messages()->subtitle(), QStringLiteral("@bob"));
        QCOMPARE(h.messages()->peerStatus(), QStringLiteral("online"));
        QVERIFY(h.messages()->peerAvatarUrl().endsWith("/users/7/avatar?v=1"));
        QVERIFY(h.messages()->canAttach());
        QVERIFY(conversations->get(1).value("selected").toBool());
        QVERIFY(!conversations->get(2).value("selected").toBool());
        QCOMPARE(channels->count(), 0);
        QTRY_VERIFY(std::any_of(h.histories.cbegin(), h.histories.cend(), [](const HttpRequest& request) {
            return request.path == "/users/7/dm/messages/history";
        }));

        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = direct(30, 7, 42, "hey")}});
        QCOMPARE(h.rows()->count(), 1);
        QCOMPARE(h.rows()->get(0).value("text").toString(), QStringLiteral("hey"));
        QVERIFY(h.rows()->get(0).value("roleColor").toString().isEmpty());
        QVERIFY(!h.rows()->get(0).value("canDelete").toBool());
    }

    void groupConversationSharesModelsAndRefreshesMemberProfiles() {
        Chat h;
        h.usersBody = json(std::vector{user(8, "carol", 1, "Carol")});
        QVERIFY(h.openChat());
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{9};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.last_message_id = 10;
        group.last_read_id = 5;
        group.version = 1;
        h.privateConversation = group;
        auto latest = direct(10, 7, 42, "group message");
        latest.recipient_id.reset();
        latest.conversation_id = group.id;
        h.page("/users/me/conversations/9/messages/history", {latest}, false);
        h.messages()->core().groups({group});
        auto* conversations = h.messages()->conversations();
        QAbstractItemModelTester modelTester(conversations, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(conversations->count(), 2);
        QCOMPARE(conversations->get(1).value("groupId").toInt(), 9);
        QVERIFY(conversations->get(1).value("unread").toBool());
        QVERIFY(h.messages()->directUnread());
        h.session->openGroup(9);
        QCOMPARE(h.messages()->place(), Messages::Place::Group);
        QCOMPARE(h.messages()->groupId(), 9);
        QCOMPARE(h.messages()->peerId(), -1);
        QCOMPARE(h.messages()->groupMembers().size(), 3);
        QVERIFY(h.messages()->canAttach());
        QVERIFY(h.messages()->canPin());
        QVERIFY(conversations->get(1).value("selected").toBool());
        QTRY_COMPARE(h.rows()->count(), 1);
        QTRY_COMPARE(h.messages()->title(), QStringLiteral("Bob B, Carol"));
        QCOMPARE(h.rows()->get(0).value("text").toString(), QStringLiteral("group message"));
        h.messages()->seen(10);
        QVERIFY(!h.messages()->directUnread());
        QVERIFY(!conversations->get(1).value("unread").toBool());
        h.session->users()->cache().offer(user(7, "bob", 2, "Updated Bob"));
        QTRY_COMPARE(h.messages()->title(), QStringLiteral("Updated Bob, Carol"));
        QTRY_COMPARE(conversations->get(1).value("displayName").toString(), QStringLiteral("Updated Bob, Carol"));
        QCOMPARE(h.messages()->groupMembers().at(1).toMap().value("displayName").toString(),
                 QStringLiteral("Updated Bob"));
        QCOMPARE(h.messages()->mentionUsers().size(), 3);
        h.messages()->core().forget_group(group.id, 2);
        QCOMPARE(h.messages()->place(), Messages::Place::None);
        QCOMPARE(conversations->count(), 1);
        QCOMPARE(h.rows()->count(), 0);
    }

    void groupNotificationPreferencePersistsForTheAccountAndUpdatesTheConversationModel() {
        Chat h;
        QVERIFY(h.openChat());
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{9};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.name = "Friends";
        group.last_message_id = 10;
        group.last_read_id = 5;
        group.version = 1;
        h.privateConversation = group;
        h.messages()->core().groups({group});
        h.messages()->muteGroup(9, true);
        h.messages()->openGroup(9);
        QVERIFY(h.messages()->groupMuted());
        h.messages()->openDirect(7);
        QVERIFY(!h.messages()->groupMuted());
        QVERIFY(!h.messages()->directUnread());
        QVERIFY(rowOf(h.messages()->conversations(), -9).value("muted").toBool());
        QVERIFY(rowOf(h.messages()->conversations(), -9).value("unread").toBool());
        QSignalSpy notified(h.messages(), &Messages::groupReceived);
        auto incoming = direct(11, 7, 42, "muted group");
        incoming.recipient_id.reset();
        incoming.conversation_id = group.id;
        h.messages()->core().received(incoming);
        QCOMPARE(notified.size(), 0);

        Messages restored(&h.api, &h.notices, h.session->users(), handlers::UserId{42});
        QVERIFY(restored.core().muted(group.id));
        QVERIFY(!restored.core().muted(handlers::UserId{9}));
        Messages otherAccount(&h.api, &h.notices, h.session->users(), handlers::UserId{43});
        QVERIFY(!otherAccount.core().muted(group.id));
        h.messages()->muteGroup(9, false);
        QVERIFY(h.messages()->directUnread());
        incoming.id = handlers::MessageId{12};
        h.messages()->core().received(incoming);
        QCOMPARE(notified.size(), 1);
    }

    void notificationModeMigratesLegacyGroupMuteWhenAnExplicitPreferenceIsChosen() {
        Chat h;
        QVERIFY(h.openChat());
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{9};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.name = "Friends";
        group.version = 1;
        h.messages()->core().groups({group});
        h.messages()->muteGroup(9, true);
        h.messages()->openGroup(9);

        QCOMPARE(h.messages()->notificationMode(), Messages::NotificationMode::None);
        QVERIFY(h.messages()->groupMuted());
        h.messages()->setNotificationMode(Messages::NotificationMode::Mentions);
        QCOMPARE(h.messages()->notificationMode(), Messages::NotificationMode::Mentions);
        QVERIFY(!h.messages()->groupMuted());
        QCOMPARE(QSettings()
                     .value(QStringLiteral("messages/42/notifications"))
                     .toMap()
                     .value(QStringLiteral("group:9"))
                     .toString(),
                 QStringLiteral("mentions"));
    }

    void notificationModeMigratesLegacyDirectMuteAndAllowsNotificationsAgain() {
        Chat h;
        QVERIFY(h.openChat());
        QSettings().setValue(QStringLiteral("messages/42/mutedDirects"), QVariantList{7});

        Messages restored(&h.api, &h.notices, h.session->users(), handlers::UserId{42});
        restored.setDefaultNotificationMode(driscord::messages::NotificationMode::All);
        restored.openDirect(7);
        QCOMPARE(restored.notificationMode(), Messages::NotificationMode::None);
        QVERIFY(restored.core().muted(handlers::UserId{7}));

        QSignalSpy modeChanged(&restored, &Messages::notificationModeChanged);
        restored.setNotificationMode(Messages::NotificationMode::All);
        QCOMPARE(restored.notificationMode(), Messages::NotificationMode::All);
        QVERIFY(!restored.core().muted(handlers::UserId{7}));
        QVERIFY(modeChanged.count() >= 1);

        QSignalSpy directReceived(&restored, &Messages::directReceived);
        restored.core().received(direct(1, 7, 42, "notifications are enabled"));
        QCOMPARE(directReceived.size(), 1);
        QCOMPARE(QSettings().value(QStringLiteral("messages/42/mutedDirects")).toList(), QVariantList{});
    }

    void notificationModesFilterMessagesAndPersistPerConversationAndAccount() {
        Chat h;
        QVERIFY(h.openChat());
        h.messages()->setShown(false);
        h.messages()->setDefaultNotificationMode(driscord::messages::NotificationMode::Mentions);
        h.messages()->setServerDocuments([&h](handlers::ServerId id) -> const handlers::Server* {
            const auto found = h.documents.constFind(id.value);
            return found == h.documents.cend() ? nullptr : &found.value();
        });

        auto document = h.documents.value(1);
        document.roles = std::vector<handlers::ServerRole>{
            {.id = handlers::RoleId{102}, .server_id = handlers::ServerId{1}, .name = "Players"},
            {.id = handlers::RoleId{103}, .server_id = handlers::ServerId{1}, .name = "Guests"},
        };
        for (auto& member : document.members)
            if (member.user.id == handlers::UserId{42})
                member.role_ids = std::vector{handlers::RoleId{102}};
        h.documents.insert(1, document);

        QSignalSpy channelReceived(h.messages(), &Messages::channelReceived);
        auto channelMessage = message(101, 7, "ordinary", stamp(0, 10, 1));
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 0);
        channelMessage.id = handlers::MessageId{102};
        channelMessage.content = "hello @alice";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 1);
        channelMessage.id = handlers::MessageId{103};
        channelMessage.content = "<@&102>";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 2);
        channelMessage.id = handlers::MessageId{104};
        channelMessage.content = "<@&103>";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 2);

        h.messages()->setServerNotificationMode(1, Messages::NotificationMode::All);
        channelMessage.id = handlers::MessageId{105};
        channelMessage.content = "ordinary, allowed by the server preference";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 3);
        h.messages()->setNotificationMode(Messages::NotificationMode::None);
        channelMessage.id = handlers::MessageId{106};
        channelMessage.content = "@alice";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 3);
        h.messages()->setNotificationMode(Messages::NotificationMode::Inherit);
        channelMessage.id = handlers::MessageId{107};
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 4);
        h.messages()->setServerNotificationMode(1, Messages::NotificationMode::Mentions);
        channelMessage.id = handlers::MessageId{108};
        channelMessage.content = "ordinary, suppressed by the server preference";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 4);
        channelMessage.id = handlers::MessageId{109};
        channelMessage.content = "@alice";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 5);
        channelMessage.id = handlers::MessageId{110};
        channelMessage.content = "<@&102>";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 6);
        h.messages()->setNotificationMode(Messages::NotificationMode::All);
        channelMessage.id = handlers::MessageId{111};
        channelMessage.content = "ordinary, allowed by this channel";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 7);
        h.messages()->setNotificationMode(Messages::NotificationMode::None);
        channelMessage.id = handlers::MessageId{112};
        channelMessage.content = "@alice";
        h.messages()->core().received(channelMessage);
        QCOMPARE(channelReceived.size(), 7);

        h.messages()->openDirect(7);
        QCOMPARE(h.messages()->notificationMode(), Messages::NotificationMode::Inherit);
        QSignalSpy directReceived(h.messages(), &Messages::directReceived);
        h.messages()->core().received(direct(113, 7, 42, "ordinary DM"));
        QCOMPARE(directReceived.size(), 0);
        h.messages()->setNotificationMode(Messages::NotificationMode::All);
        h.messages()->core().received(direct(114, 7, 42, "ordinary DM allowed"));
        QCOMPARE(directReceived.size(), 1);

        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{9};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.name = "Friends";
        group.version = 1;
        h.messages()->core().groups({group});
        h.messages()->openGroup(9);
        QCOMPARE(h.messages()->notificationMode(), Messages::NotificationMode::Inherit);
        h.messages()->setNotificationMode(Messages::NotificationMode::Mentions);
        QSignalSpy groupReceived(h.messages(), &Messages::groupReceived);
        auto groupMessage = direct(115, 7, 42, "@alice");
        groupMessage.recipient_id.reset();
        groupMessage.conversation_id = group.id;
        h.messages()->core().received(groupMessage);
        QCOMPARE(groupReceived.size(), 1);
        groupMessage.id = handlers::MessageId{116};
        groupMessage.content = "ordinary";
        h.messages()->core().received(groupMessage);
        QCOMPARE(groupReceived.size(), 1);

        const auto modes = QSettings().value(QStringLiteral("messages/42/notifications")).toMap();
        QCOMPARE(modes.value(QStringLiteral("server:1")).toString(), QStringLiteral("mentions"));
        QCOMPARE(modes.value(QStringLiteral("channel:%1").arg(kGeneral)).toString(), QStringLiteral("none"));
        QCOMPARE(modes.value(QStringLiteral("direct:7")).toString(), QStringLiteral("all"));
        QCOMPARE(modes.value(QStringLiteral("group:9")).toString(), QStringLiteral("mentions"));
        Messages otherAccount(&h.api, &h.notices, h.session->users(), handlers::UserId{43});
        QCOMPARE(otherAccount.notificationMode(), Messages::NotificationMode::Inherit);
        QCOMPARE(otherAccount.serverNotificationMode(1), Messages::NotificationMode::Inherit);
        QVERIFY(QSettings().value(QStringLiteral("messages/43/notifications")).toMap().isEmpty());
    }

    void clearingGroupHistoryPersistsOnlyForThisAccountAndNewMessagesStillAppear() {
        Chat h;
        QVERIFY(h.openChat());
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{9};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.name = "Friends";
        group.last_message_id = 10;
        group.last_read_id = 5;
        group.version = 1;
        group.last_message = handlers::MessagePreview{.author_id = handlers::UserId{7},
                                                      .content = "old group message",
                                                      .created_at = stamp(0, 9, 0)};
        h.privateConversation = group;
        auto old = direct(10, 7, 42, "old group message");
        old.recipient_id.reset();
        old.conversation_id = group.id;
        const QString path = QStringLiteral("/users/me/conversations/9/messages/history");
        h.page(path, {old}, false);
        h.messages()->core().groups({group});
        QSignalSpy changed(h.messages(), &Messages::groupHistoryChanged);
        h.messages()->clearGroupHistory(9);
        QVERIFY(h.messages()->groupHistoryClearing());
        QVERIFY(!h.messages()->groupSaving());
        QTRY_VERIFY(!h.messages()->groupHistoryClearing());
        QVERIFY(h.messages()->groupHistoryError().isEmpty());
        QVERIFY(rowOf(h.messages()->conversations(), -9).value("preview").toString().isEmpty());
        QVERIFY(changed.size() >= 2);
        QCOMPARE(h.messages()->place(), Messages::Place::Channel);
        QVERIFY(!h.messages()->directUnread());
        QCOMPARE(QSettings().value("messages/42/clearedGroups").toMap().value("9").toLongLong(), 10);

        Messages restored(&h.api, &h.notices, h.session->users(), handlers::UserId{42});
        restored.core().groups({group});
        restored.openGroup(9);
        QTRY_COMPARE(restored.history(), Messages::History::Idle);
        QCOMPARE(restored.messages()->count(), 0);
        QVERIFY(!restored.directUnread());
        QVERIFY(rowOf(restored.conversations(), -9).value("preview").toString().isEmpty());
        Messages otherAccount(&h.api, &h.notices, h.session->users(), handlers::UserId{43});
        QVERIFY(otherAccount.core().cleared_groups().empty());
        auto fresh = old;
        fresh.id = handlers::MessageId{11};
        fresh.content = "new group message";
        restored.core().received(old);
        restored.core().received(fresh);
        QCOMPARE(restored.messages()->count(), 1);
        QCOMPARE(restored.messages()->get(0).value("id").toLongLong(), 11);
        QVERIFY(restored.directUnread());
        QCOMPARE(rowOf(restored.conversations(), -9).value("preview").toString(), QStringLiteral("new group message"));
    }

    void aFailedGroupHistoryClearExposesAnErrorAndCanBeRetried() {
        Chat h;
        QVERIFY(h.openChat());
        bool fail = true;
        h.http.setHandler([&h, &fail](const HttpRequest& request) {
            if (fail && request.path == "/users/me/conversations/9/messages/history")
                return HttpResponse{.status = 500};
            return h.chat(request);
        });
        h.messages()->clearGroupHistory(9);
        QVERIFY(h.messages()->groupHistoryClearing());
        QTRY_VERIFY(!h.messages()->groupHistoryClearing());
        QVERIFY(!h.messages()->groupHistoryError().isEmpty());
        QVERIFY(h.messages()->core().cleared_groups().empty());
        fail = false;
        h.messages()->clearGroupHistory(9);
        QVERIFY(h.messages()->groupHistoryError().isEmpty());
        QTRY_VERIFY(!h.messages()->groupHistoryClearing());
        QVERIFY(h.messages()->groupHistoryError().isEmpty());
    }

    void aNewMessageAppearsBeforeTheHttpAnswerAndThenShowsAsSent() {
        Chat h;
        QVERIFY(h.openChat());
        h.sendReplies.append(
            {.status = 201, .body = json(message(99, 42, "instant", stamp(0, 10, 0))), .delayMs = 150});

        h.messages()->send("instant");
        QCOMPARE(h.rows()->count(), 1);
        QCOMPARE(h.rows()->get(0).value("id").toLongLong(), 0);
        QVERIFY(h.rows()->get(0).value("pending").toBool());
        QCOMPARE(h.rows()->get(0).value("text").toString(), QStringLiteral("instant"));
        QTRY_COMPARE(h.rows()->get(0).value("id").toLongLong(), 99);
        QVERIFY(!h.rows()->get(0).value("pending").toBool());
    }

    void sendingPostsTheTextAndCoolsDown() {
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        QSignalSpy sent(messages, &Messages::sent);
        QCOMPARE(messages->composer(), Messages::Composer::Ready);
        QVERIFY(messages->canAttach());
        QVERIFY(!messages->canSend("   "));
        QVERIFY(messages->canSend("hello"));
        QCOMPARE(messages->remaining("hello"), Messages::maxLength() - 5);
        QCOMPARE(Messages::maxLength(), 4000);
        QCOMPARE(Messages::maxUploads(), 10);
        QCOMPARE(Messages::autoGifBytes(), driscord::message_config::kAutoGifBytes);

        messages->send("hello");
        QCOMPARE(messages->sending(), Messages::Sending::Sending);
        QTRY_COMPARE(sent.size(), 1);
        QCOMPARE(h.sends.size(), 1);
        QCOMPARE(h.sends[0].path, QByteArray("/servers/1/channels/12/messages"));
        const auto body = QJsonDocument::fromJson(h.sends[0].body).object();
        QCOMPARE(body.value("content").toString(), QStringLiteral("hello"));
        QVERIFY(!body.contains("attachment_ids") || body.value("attachment_ids").isNull());
        QCOMPARE(messages->sending(), Messages::Sending::Cooling);
        QVERIFY(!messages->canSend("again"));
        QCOMPARE(h.rows()->count(), 1);
        QVERIFY(h.rows()->get(0).value("mine").toBool());
        QTRY_COMPARE(messages->sending(), Messages::Sending::Idle);

        h.sendReplies.append({.status = 429, .body = R"({"detail":"slow down"})"});
        messages->send("too fast");
        QTRY_COMPARE(messages->sending(), Messages::Sending::Cooling);
        QCOMPARE(sent.size(), 1);
        QCOMPARE(h.notices.text(), QStringLiteral("You are sending messages too fast: slow down"));
        QCOMPARE(messages->composer(), Messages::Composer::Ready);
        QTRY_COMPARE(messages->sending(), Messages::Sending::Idle);

        h.sendReplies.append({.status = 403, .body = R"({"detail":"no"})"});
        messages->send("refused");
        QTRY_COMPARE(messages->composer(), Messages::Composer::Refused);
        QCOMPARE(messages->sending(), Messages::Sending::Idle);
        QCOMPARE(sent.size(), 1);

        const auto root = messages->core().messages().front();
        h.http.setHandler([&h, root](const HttpRequest& request) {
            const auto body = QJsonDocument::fromJson(request.body).object();
            if (request.path.endsWith("/messages/browse") && body.value("around").toInteger() == root.id.value)
                return HttpResponse{.body = json(handlers::MessagePage{.messages = {root}, .has_more = false})};
            return h.chat(request);
        });
        messages->openThread(100);
        QVERIFY(messages->property("inThread").toBool());
        QCOMPARE(messages->composer(), Messages::Composer::Ready);
        h.sendReplies.append({.status = 403, .body = R"({"detail":"no"})"});
        messages->send("refused in thread");
        QTRY_COMPARE(messages->composer(), Messages::Composer::Refused);
        h.gateway.frame(handlers::ServerFrame{handlers::MessageDeletedFrame{.message_id = handlers::MessageId{100}}});
        QTRY_VERIFY(!messages->property("inThread").toBool());
        QCOMPARE(messages->composer(), Messages::Composer::Ready);

        h.directory()->selectChannel(10);
        QCOMPARE(messages->place(), Messages::Place::None);
        QCOMPARE(messages->composer(), Messages::Composer::Ready);
        h.directory()->selectChannel(int(kGeneral));
        QCOMPARE(messages->place(), Messages::Place::Channel);
        QCOMPARE(messages->composer(), Messages::Composer::Ready);
    }

    void readOnlyChannelsAndBlockedPeersCannotBeWrittenTo() {
        Chat h;
        h.blocksBody = "[8]";
        h.usersBody = json(std::vector{user(8, "carol", 1, "Carol")});
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        QAbstractItemModelTester tester(messages->blockedUsers(),
                                        QAbstractItemModelTester::FailureReportingMode::QtTest);

        h.directory()->selectChannel(int(kNews));
        QCOMPARE(messages->channelId(), int(kNews));
        QCOMPARE(messages->composer(), Messages::Composer::ReadOnly);
        QVERIFY(!messages->canAttach());

        QTRY_VERIFY(messages->blocked(8));
        QTRY_COMPARE(messages->blockedUsers()->count(), 1);
        QCOMPARE(messages->blockedUsers()->get(0).value("id").toInt(), 8);
        QTRY_COMPARE(messages->blockedUsers()->get(0).value("displayName").toString(), QStringLiteral("Carol"));
        QCOMPARE(messages->blockedUsers()->get(0).value("username").toString(), QStringLiteral("carol"));
        h.session->openDirect(8);
        QCOMPARE(messages->composer(), Messages::Composer::Blocked);
        QVERIFY(!messages->canSend("hi"));

        QSignalSpy blocks(messages, &Messages::blocksChanged);
        messages->unblock(8);
        QTRY_COMPARE(messages->composer(), Messages::Composer::Ready);
        QCOMPARE(messages->blockedUsers()->count(), 0);
        QCOMPARE(blocks.size(), 1);
        messages->block(7);
        QTRY_VERIFY(messages->blocked(7));
        QCOMPARE(messages->blockedUsers()->count(), 1);
        QCOMPARE(messages->blockedUsers()->get(0).value("displayName").toString(), QStringLiteral("Bob B"));
        QCOMPARE(messages->composer(), Messages::Composer::Ready);
    }

    void profileRevisionDoesNotCloseOrReloadTheOpenChat() {
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        auto& directory = h.directory()->core();
        auto document = h.documents.value(1);
        auto summaries = directory.servers();
        const auto summary = std::ranges::find(summaries, document.id, &handlers::ServerSummary::id);
        QVERIFY(summary != summaries.end());
        summary->version = ++document.version;
        const auto initialRequests = h.histories.size();
        QSignalSpy place(messages, &Messages::placeChanged);

        h.gateway.frame(handlers::ServerFrame{handlers::ServersFrame{.servers = summaries}});
        QTRY_COMPARE(directory.server(document.id)->version, document.version);
        QCOMPARE(h.session->content(), Session::Content::TextChannel);
        QCOMPARE(messages->channelId(), int(kGeneral));
        QCOMPARE(messages->composer(), Messages::Composer::Ready);

        h.gateway.frame(handlers::ServerFrame{handlers::ServerDocumentFrame{.server = document}});
        QTRY_VERIFY(directory.document(document.id));
        QCOMPARE(directory.document(document.id)->version, document.version);
        QCOMPARE(messages->channelId(), int(kGeneral));
        QCOMPARE(messages->composer(), Messages::Composer::Ready);
        QCOMPARE(h.histories.size(), initialRequests);
        QVERIFY(place.isEmpty());
    }

    void historyDenialNotifiesTheComposerAndSuccessfulRetryRestoresIt() {
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        QSignalSpy composer(messages, &Messages::composerChanged);

        auto channels = QList<TextChannel>{
            {.id = handlers::ChannelId{kGeneral},
             .name = QStringLiteral("general"),
             .canSend = false,
             .canAttach = false,
             .permissionsKnown = false},
        };
        messages->setChannels(handlers::ServerId{1}, channels);
        QCOMPARE(messages->composer(), Messages::Composer::Pending);
        channels.front().permissionsKnown = true;
        messages->setChannels(handlers::ServerId{1}, channels);
        QCOMPARE(messages->composer(), Messages::Composer::ReadOnly);
        QVERIFY(messages->canFetchAttachments());
        channels.front().canSend = true;
        messages->setChannels(handlers::ServerId{1}, channels);
        QCOMPARE(messages->composer(), Messages::Composer::Ready);

        h.http.setHandler([&h](const HttpRequest& request) {
            if (request.method == "POST" && request.path.endsWith("/messages/history"))
                return HttpResponse{.status = 403};
            return h.chat(request);
        });
        messages->core().pause();
        QCOMPARE(messages->composer(), Messages::Composer::Pending);
        messages->core().resume();
        const auto beforeDenied = composer.size();
        QTRY_COMPARE(messages->composer(), Messages::Composer::ReadOnly);
        QVERIFY(messages->core().denied());
        QVERIFY(!messages->canFetchAttachments());
        QVERIFY(composer.size() > beforeDenied);

        h.http.setHandler([&h](const HttpRequest& request) { return h.chat(request); });
        messages->core().older();
        const auto beforeRecovery = composer.size();
        QTRY_COMPARE(messages->composer(), Messages::Composer::Ready);
        QVERIFY(!messages->core().denied());
        QVERIFY(messages->canFetchAttachments());
        QVERIFY(composer.size() > beforeRecovery);
    }

    void uploadsGoThroughTheTransportAndAreSentWithTheMessage() {
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        auto* uploads = messages->uploads();
        QAbstractItemModelTester tester(uploads, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString photo = dir.filePath("photo.png");
        writeFile(photo, 64 * 1024, 0);

        h.uploadReplies.append({.hold = true});
        messages->attach(QUrl::fromLocalFile(photo));
        QCOMPARE(uploads->count(), 1);
        const int held = uploads->get(0).value("id").toInt();
        QCOMPARE(uploads->get(0).value("name").toString(), QStringLiteral("photo.png"));
        QCOMPARE(uploads->get(0).value("sizeText").toString(), QStringLiteral("64 KB"));
        QCOMPARE(uploads->get(0).value("state").toInt(), int(Messages::UploadState::Uploading));
        QCOMPARE(uploads->get(0).value("thumbnail").toString(), QUrl::fromLocalFile(photo).toString());
        QVERIFY(uploads->get(0).value("problem").toString().isEmpty());
        QTRY_COMPARE(uploads->get(0).value("progress").toDouble(), 1.0);
        QCOMPARE(uploads->get(0).value("state").toInt(), int(Messages::UploadState::Uploading));
        QVERIFY(!messages->canSend("with a file"));
        QTRY_COMPARE(h.uploads.size(), 1);
        QVERIFY(h.uploads[0].headers.value("content-type").startsWith("multipart/form-data"));
        QVERIFY(h.uploads[0].body.contains("filename=\"photo.png\""));
        messages->detach(held);
        QCOMPARE(uploads->count(), 0);

        messages->attach(QUrl::fromLocalFile(photo));
        QTRY_COMPARE(uploads->get(0).value("state").toInt(), int(Messages::UploadState::Ready));
        QCOMPARE(uploads->get(0).value("progress").toDouble(), 1.0);

        const QString notes = dir.filePath("notes.txt");
        writeFile(notes, 10, 0);
        h.uploadReplies.append({.status = 413, .body = R"({"detail":"Upload quota exceeded for today"})"});
        messages->attach(QUrl::fromLocalFile(notes));
        QTRY_COMPARE(uploads->get(1).value("state").toInt(), int(Messages::UploadState::Failed));
        QCOMPARE(uploads->get(1).value("problem").toString(), QStringLiteral("Upload quota exceeded"));
        QVERIFY(uploads->get(1).value("thumbnail").toString().isEmpty());
        QCOMPARE(h.notices.text(),
                 QStringLiteral("You have used up your upload storage: Upload quota exceeded for today"));

        const QString huge = dir.filePath("huge.bin");
        {
            QFile file(huge);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.resize(driscord::message_config::kFileBytes + 1));
        }
        const auto asked = h.uploads.size();
        messages->attach(QUrl::fromLocalFile(huge));
        QCOMPARE(uploads->count(), 3);
        QCOMPARE(uploads->get(2).value("state").toInt(), int(Messages::UploadState::Failed));
        QCOMPARE(uploads->get(2).value("problem").toString(), QStringLiteral("Over 50 MB"));
        QCOMPARE(h.notices.text(), QStringLiteral("Files can be at most 50 MB"));
        QCOMPARE(h.uploads.size(), asked);
        QCOMPARE(uploads->get(1).value("problem").toString(), QStringLiteral("Upload quota exceeded"));

        messages->detach(uploads->get(2).value("id").toInt());
        messages->detach(uploads->get(1).value("id").toInt());
        QVERIFY(messages->canSend(""));
        messages->send("");
        QTRY_COMPARE(h.sends.size(), 1);
        const auto ids = QJsonDocument::fromJson(h.sends[0].body).object().value("attachment_ids").toArray();
        QCOMPARE(ids.size(), 1);
        QCOMPARE(ids[0].toInteger(), 500);
        QTRY_COMPARE(uploads->count(), 0);
    }

    void restoredAttachmentsWaitForHistoryConfirmation() {
        Chat h;
        auto pictured = message(1, 7, "look", stamp(0, 9, 0));
        pictured.attachments = {attachment(31, handlers::AttachmentKind::Image, "photo.jpg", 6)};
        h.page(kHistory, {pictured}, false);
        QVERIFY(h.openChat());
        Messages restored(&h.api, &h.notices, h.session->users(), handlers::UserId{42});
        restored.core().pause();
        restored.core().open_channel(handlers::ServerId{1}, handlers::ChannelId{kGeneral});
        const handlers::MessageLocation location{.server_id = handlers::ServerId{1},
                                                 .channel_id = handlers::ChannelId{kGeneral}};
        QVERIFY(restored.core().restore(location, {.messages = {pictured}, .has_more = false}));
        QVERIFY(!restored.canFetchAttachments());
        QVERIFY(!attachmentOf(restored.messages(), 1, 31).isEmpty());
        restored.core().resume();
        QVERIFY(!restored.canFetchAttachments());
        QSignalSpy changes(&restored, &Messages::conversationChanged);
        QTRY_VERIFY(restored.canFetchAttachments());
        QVERIFY(!changes.isEmpty());
    }

    void attachmentsAreFetchedIntoTheCacheAndSaved() {
        Chat h;
        auto pictured = message(1, 7, "look", stamp(0, 9, 0));
        pictured.attachments = {attachment(31, handlers::AttachmentKind::Image, "photo.jpg", 6),
                                attachment(32, handlers::AttachmentKind::File, "notes.txt", 5)};
        pictured.attachments[0].width = 2;
        pictured.attachments[0].height = 2;
        h.page(kHistory, {pictured}, false);
        h.files.insert("/servers/1/channels/12/attachments/31/preview",
                       {.body = "small", .contentType = "application/octet-stream"});
        h.files.insert("/servers/1/channels/12/attachments/32",
                       {.body = "notes", .contentType = "application/octet-stream"});
        QVERIFY(h.openChat());
        auto* rows = h.rows();
        QTRY_COMPARE(rows->count(), 1);
        const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/attachments";

        h.messages()->fetch(31, true);
        QTRY_VERIFY(!attachmentOf(rows, 1, 31).value("preview").toString().isEmpty());
        QCOMPARE(attachmentOf(rows, 1, 31).value("preview").toString(),
                 QUrl::fromLocalFile(cache + "/31.preview").toString());
        QFile preview(cache + "/31.preview");
        QVERIFY(preview.open(QIODevice::ReadOnly));
        QCOMPARE(preview.readAll(), QByteArray("small"));
        QCOMPARE(attachmentOf(rows, 1, 31).value("progress").toDouble(), -1.0);
        QVERIFY(attachmentOf(rows, 1, 31).value("source").toString().isEmpty());

        h.files.insert("/servers/1/channels/12/attachments/31",
                       {.body = "whole!", .contentType = "application/octet-stream", .unsentTail = 1});
        h.messages()->fetch(31, false);
        QCOMPARE(attachmentOf(rows, 1, 31).value("progress").toDouble(), 0.0);
        QTRY_COMPARE(h.downloads.size(), 2);
        h.messages()->cancel(31, false);
        QCOMPARE(attachmentOf(rows, 1, 31).value("progress").toDouble(), -1.0);
        QVERIFY(attachmentOf(rows, 1, 31).value("source").toString().isEmpty());

        h.files.insert("/servers/1/channels/12/attachments/31",
                       {.body = "whole!", .contentType = "application/octet-stream"});
        h.messages()->fetch(31, false);
        QTRY_COMPARE(attachmentOf(rows, 1, 31).value("source").toString(),
                     QUrl::fromLocalFile(cache + "/31").toString());
        QCOMPARE(attachmentOf(rows, 1, 31).value("progress").toDouble(), -1.0);

        QTemporaryDir target;
        QVERIFY(target.isValid());
        writeFile(target.filePath("photo.jpg"), 3, 0);
        const auto asked = h.downloads.size();
        h.messages()->saveAs(31, QUrl::fromLocalFile(target.filePath("photo.jpg")));
        QTRY_COMPARE(QFileInfo(target.filePath("photo.jpg")).size(), qint64(6));
        QFile saved(target.filePath("photo.jpg"));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("whole!"));
        QCOMPARE(h.downloads.size(), asked);

        h.messages()->saveAs(32, QUrl::fromLocalFile(target.filePath("notes.txt")));
        QTRY_VERIFY(QFileInfo::exists(target.filePath("notes.txt")));
        QTRY_COMPARE(attachmentOf(rows, 1, 32).value("progress").toDouble(), -1.0);
        QFile notes(target.filePath("notes.txt"));
        QVERIFY(notes.open(QIODevice::ReadOnly));
        QCOMPARE(notes.readAll(), QByteArray("notes"));
        QVERIFY(!QFileInfo::exists(cache + "/32"));
        QVERIFY(attachmentOf(rows, 1, 32).value("source").toString().isEmpty());
    }

    void mediaCopyDownloadsOriginalAndKeepsClipboardFileOutsideCache() {
        Chat h;
        QImage image(2, 2, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&buffer, "PNG"));

        auto pictured = message(1, 7, "look", stamp(0, 9, 0));
        pictured.attachments = {attachment(701, handlers::AttachmentKind::Image, "photo.png", png.size()),
                                attachment(702, handlers::AttachmentKind::Video, "clip.mp4", 5)};
        h.page(kHistory, {pictured}, false);
        h.files.insert("/servers/1/channels/12/attachments/701", {.body = png, .contentType = "image/png"});
        h.files.insert("/servers/1/channels/12/attachments/702", {.body = "video", .contentType = "video/mp4"});
        QVERIFY(h.openChat());
        QTRY_COMPARE(h.rows()->count(), 1);
        auto* clipboard = QGuiApplication::clipboard();
        clipboard->clear();

        h.messages()->copyMedia(701);
        QTRY_VERIFY(clipboard->mimeData() && clipboard->mimeData()->hasImage());
        QVERIFY(clipboard->mimeData()->hasUrls());
        QCOMPARE(qvariant_cast<QImage>(clipboard->mimeData()->imageData()), image);
        const auto copied = clipboard->mimeData()->urls().front().toLocalFile();
        QCOMPARE(QFileInfo(copied).fileName(), QString("photo.png"));
        QFile file(copied);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), png);
        const auto cache = QUrl(attachmentOf(h.rows(), 1, 701).value("source").toString()).toLocalFile();
        QVERIFY(copied != cache);
        QVERIFY(QFile::remove(cache));
        QVERIFY(QFileInfo::exists(copied));

        h.messages()->copyMedia(702);
        QTRY_VERIFY(clipboard->mimeData()->hasUrls() &&
                    clipboard->mimeData()->urls().front().fileName() == QString("clip.mp4"));
        QVERIFY(!clipboard->mimeData()->hasImage());
        QFile video(clipboard->mimeData()->urls().front().toLocalFile());
        QVERIFY(video.open(QIODevice::ReadOnly));
        QCOMPARE(video.readAll(), QByteArray("video"));

        h.messages()->copyMedia(702);
        clipboard->setText("newer clipboard contents");
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::sendPostedEvents();
        QCOMPARE(clipboard->text(), QString("newer clipboard contents"));
    }

    void theCacheStaysUnderItsLimitWithoutTheFilesInView() {
        Chat h;
        auto pictured = message(1, 7, "look", stamp(0, 9, 0));
        pictured.attachments = {attachment(200, handlers::AttachmentKind::Image, "kept.jpg", 1000),
                                attachment(201, handlers::AttachmentKind::Image, "new.jpg", 500)};
        h.page(kHistory, {pictured}, false);
        h.files.insert("/servers/1/channels/12/attachments/201/preview",
                       {.body = QByteArray(500, 'n'), .contentType = "application/octet-stream"});
        QVERIFY(h.openChat());
        auto* session = h.session.get();
        session->messages()->end();

        const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/attachments";
        QVERIFY(QDir().mkpath(cache));
        for (int at = 0; at < 7; ++at) writeFile(cache + "/" + QString::number(100 + at), 1000, 2000 - at);
        writeFile(cache + "/200.preview", 1000, 1000);
        QCOMPARE(directorySize(cache), qint64(8000));

        Messages messages(&h.api, &h.notices, session->users(), handlers::UserId{42}, nullptr, 5000);
        QTRY_COMPARE(directorySize(cache), qint64(4000));
        QVERIFY(!QFileInfo::exists(cache + "/100"));
        QVERIFY(!QFileInfo::exists(cache + "/103"));
        QVERIFY(QFileInfo::exists(cache + "/104"));
        QVERIFY(QFileInfo::exists(cache + "/200.preview"));

        messages.setChannels(handlers::ServerId{1}, session->directory()->messageChannels());
        messages.openChannel(1, int(kGeneral));
        QTRY_COMPARE(messages.messages()->count(), 1);
        messages.fetch(200, true);
        QCOMPARE(attachmentOf(messages.messages(), 1, 200).value("preview").toString(),
                 QUrl::fromLocalFile(cache + "/200.preview").toString());
        for (int at = 0; at < 3; ++at) writeFile(cache + "/" + QString::number(300 + at), 1000, 5000 - at);
        messages.fetch(201, true);
        QTRY_VERIFY(!attachmentOf(messages.messages(), 1, 201).value("preview").toString().isEmpty());
        QTRY_VERIFY(directorySize(cache) <= 4500);
        QVERIFY(QFileInfo::exists(cache + "/200.preview"));
        QVERIFY(QFileInfo::exists(cache + "/201.preview"));
        QVERIFY(!QFileInfo::exists(cache + "/300"));
        QVERIFY(!attachmentOf(messages.messages(), 1, 200).value("preview").toString().isEmpty());
    }

    void onlyWebLinksAreOpened() {
        Chat h;
        h.page(kHistory, {message(1, 7, "see https://example.com/a?b=1 now", stamp(0, 9, 0))}, false);
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        QCOMPARE(messages->linkHost("https://example.com/a?b=1"), QStringLiteral("example.com"));
        QCOMPARE(messages->linkHost("http://sub.example.org:8080/x"), QStringLiteral("sub.example.org"));
        QVERIFY(messages->linkHost("javascript:alert(1)").isEmpty());
        QVERIFY(messages->linkHost("file:///etc/passwd").isEmpty());
        QVERIFY(messages->linkHost("").isEmpty());

        Opened opened;
        for (const auto* scheme : {"http", "https", "javascript", "file", "ftp"})
            QDesktopServices::setUrlHandler(scheme, &opened, "open");
        messages->openLink("javascript:alert(1)");
        messages->openLink("file:///etc/passwd");
        messages->openLink("ftp://example.com/x");
        QVERIFY(opened.urls.isEmpty());
        messages->openLink("https://example.com/a?b=1");
        QCOMPARE(opened.urls, QList<QUrl>{QUrl("https://example.com/a?b=1")});
        for (const auto* scheme : {"http", "https", "javascript", "file", "ftp"})
            QDesktopServices::unsetUrlHandler(scheme);

        messages->copyText(1);
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("see https://example.com/a?b=1 now"));
    }

    void aMessageThatIsOnlyAChannelLinkShowsItsCard() {
        Chat h;
        const auto voice = [](int peer, handlers::User user) {
            return handlers::Peer{.id = handlers::PeerId{"p" + std::to_string(peer)},
                                  .user = std::move(user),
                                  .voice = handlers::VoiceMode::Active,
                                  .publishing = {}};
        };
        h.presence = {handlers::PresenceRoom{.server_id = handlers::ServerId{2},
                                             .channel_id = handlers::ChannelId{20},
                                             .elapsed_ms = 60'000,
                                             .peers = {voice(1, user(7, "bob", 1, "Bob B")),
                                                       voice(2, user(7, "bob", 1, "Bob B")),
                                                       voice(3, user(42, "alice", 1, "Neo"))}}};
        const auto link = h.http.baseUrl().toStdString() + "/servers/2/channels/20";
        h.page(kHistory,
               {message(3, 7, "join " + link, stamp(0, 9, 2)),
                message(2, 7, "https://example.com/servers/2/channels/20", stamp(0, 9, 1)),
                message(1, 7, " " + link + "\n", stamp(0, 9, 0))},
               false);
        QVERIFY(h.openChat());
        auto* rows = h.rows();
        QTRY_COMPARE(rows->count(), 3);
        const auto card = rowOf(rows, 1LL);
        QVERIFY(card.value("html").toString().isEmpty());
        QCOMPARE(card.value("channelLink").toMap().value("serverId").toInt(), 2);
        QCOMPARE(card.value("channelLink").toMap().value("channelId").toInt(), 20);
        for (const auto id : {2LL, 3LL}) {
            QVERIFY(!rowOf(rows, id).value("html").toString().isEmpty());
            QCOMPARE(rowOf(rows, id).value("channelLink").toMap().value("serverId").toInt(), -1);
        }

        auto* directory = h.session->directory();
        QSignalSpy cards(directory, &Directory::cardsChanged);
        auto shown = directory->channelCard(2, 20);
        QVERIFY(shown.value("member").toBool());
        QCOMPARE(shown.value("serverName").toString(), QStringLiteral("Work"));
        QVERIFY(shown.value("channelName").toString().isEmpty());
        const auto members = shown.value("members").toList();
        QCOMPARE(members.size(), 2);
        QCOMPARE(members[0].toMap().value("label").toString(), QStringLiteral("Bob B"));
        QCOMPARE(members[1].toMap().value("label").toString(), QStringLiteral("Neo"));

        directory->loadChannelCard(2);
        QTRY_VERIFY(!cards.isEmpty());
        shown = directory->channelCard(2, 20);
        QCOMPARE(shown.value("channelName").toString(), QStringLiteral("w"));
        QCOMPARE(shown.value("channelKind").toString(), QStringLiteral("voice"));
        QCOMPARE(directory->selectedServerId(), 1);
        QVERIFY(!directory->channelCard(99, 1).value("member").toBool());
    }

    void aSpaceRoomLinkShowsTheParentCardAndKeepsItsRoomTarget() {
        Chat h;
        const auto link = h.http.baseUrl().toStdString() + "/servers/2/channels/20/floors/-1/rooms/4";
        h.page(kHistory, {message(1, 7, link, stamp(0, 9, 0))}, false);
        QVERIFY(h.openChat());
        QTRY_COMPARE(h.rows()->count(), 1);
        const auto card = rowOf(h.rows(), 1LL);
        QVERIFY(card.value("html").toString().isEmpty());
        const auto target = card.value("channelLink").toMap();
        QCOMPARE(target.value("serverId").toInt(), 2);
        QCOMPARE(target.value("channelId").toInt(), 20);
        QCOMPARE(target.value("roomId").toInt(), 4);
        QCOMPARE(target.value("floor").toInt(), -1);
        QSignalSpy opened(h.messages(), &Messages::spaceRoomLinkOpened);
        QVERIFY(h.messages()->openInternal(QString::fromStdString(link)));
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened[0][2].toInt(), 4);
        QCOMPARE(opened[0][3].toInt(), -1);
    }
    void aMessageThatIsOnlyAnInviteLinkShowsItsCard() {
        Chat h;
        const auto link = h.http.baseUrl().toStdString() + "/invites/aB3dE6gH";
        h.page(kHistory,
               {message(4, 7, "aB3dE6gH", stamp(0, 9, 3)),
                message(3, 7, "come " + link, stamp(0, 9, 2)),
                message(2, 7, "https://example.com/invites/aB3dE6gH", stamp(0, 9, 1)),
                message(1, 7, " " + link + "/\n", stamp(0, 9, 0))},
               false);
        QVERIFY(h.openChat());
        auto* rows = h.rows();
        QTRY_COMPARE(rows->count(), 4);
        const auto card = rowOf(rows, 1LL);
        QVERIFY(card.value("html").toString().isEmpty());
        QCOMPARE(card.value("inviteCode").toString(), QStringLiteral("aB3dE6gH"));
        for (const auto id : {2LL, 3LL, 4LL}) {
            QVERIFY2(!rowOf(rows, id).value("html").toString().isEmpty(), "a bare code, a sentence or a foreign link");
            QVERIFY(rowOf(rows, id).value("inviteCode").toString().isEmpty());
        }
        QCOMPARE(h.session->directory()->inviteCard(QStringLiteral("aB3dE6gH")).value("state").toString(),
                 QStringLiteral("loading"));
    }

    void ownInviteAndChannelLinksStayInTheApp() {
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        QSignalSpy invites(messages, &Messages::inviteLinkOpened);
        const QString origin = h.http.baseUrl();
        QVERIFY(!messages->openInternal("https://example.com/invites/aB3dE6gH"));
        QVERIFY(!messages->openInternal("https://example.com/servers/2/channels/20"));
        QVERIFY(messages->openInternal(origin + "/invites/aB3dE6gH"));
        QCOMPARE(invites.count(), 1);
        QCOMPARE(invites.at(0).at(0).toString(), QStringLiteral("aB3dE6gH"));

        QVERIFY(messages->openInternal(origin + "/servers/99/channels/1"));
        QCOMPARE(h.notices.text(), QStringLiteral("You are not a member of that server."));
        QCOMPARE(h.session->directory()->selectedServerId(), 1);

        QVERIFY(messages->openInternal(origin + "/servers/2/channels/20"));
        QCOMPARE(h.session->directory()->selectedServerId(), 2);
        QCOMPARE(h.session->directory()->selectedChannelId(), 20);
        h.gateway.frame(handlers::ServerFrame{handlers::ServerDocumentFrame{.server = h.documents.value(2)}});
        QTRY_VERIFY(h.session->call() != nullptr);
        QCOMPARE(h.session->call()->channelId(), handlers::ChannelId{20});
    }

    void pendingPasteBlocksSendingWithFilesAndCanBeCancelled() {
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        auto* uploads = messages->uploads();
        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(Qt::red);
        QGuiApplication::clipboard()->setImage(image);
        QVERIFY(messages->attachClipboard());
        QGuiApplication::clipboard()->clear();

        QCOMPARE(uploads->count(), 1);
        const int id = uploads->get(0).value("id").toInt();
        QVERIFY(id < 0);
        QVERIFY(!messages->canSend("caption"));
        QVERIFY(messages->canSend("caption", false));
        messages->send("caption");
        QCOMPARE(messages->sending(), Messages::Sending::Idle);
        messages->detach(id);
        QCOMPARE(uploads->count(), 0);
        QVERIFY(messages->canSend("caption"));

        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::sendPostedEvents();
        QCOMPARE(uploads->count(), 0);
        QVERIFY(h.uploads.isEmpty());
        QVERIFY(h.sends.isEmpty());
    }

    void pendingPasteReservesTheLastAttachmentSlot() {
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        auto* uploads = messages->uploads();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto file = QUrl::fromLocalFile(dir.filePath("note.txt"));
        writeFile(file.toLocalFile(), 8, 0);
        const auto last = Messages::maxUploads() - 1;
        for (int i = 0; i < last; ++i) messages->attach(file);
        QTRY_VERIFY(messages->canSend(""));
        QCOMPARE(uploads->count(), last);

        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QGuiApplication::clipboard()->setImage(image);
        QVERIFY(messages->attachClipboard());
        QVERIFY(messages->attachClipboard());
        QGuiApplication::clipboard()->clear();
        messages->attach(file);
        QCOMPARE(uploads->count(), Messages::maxUploads());
        QVERIFY(uploads->get(last).value("id").toInt() < 0);
        QVERIFY(!messages->canSend(""));

        QTRY_VERIFY(messages->canSend(""));
        QCOMPARE(h.uploads.size(), Messages::maxUploads());
        QVERIFY(uploads->get(last).value("id").toInt() > 0);
        QVERIFY(uploads->get(last).value("name").toString().endsWith(QStringLiteral(".png")));
    }

    void pastedImagesStayOutOfEditsAndOtherThreads() {
        Chat h;
        h.page(kHistory, {message(1, 42, "original", stamp(0, 9, 0))}, false);
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(Qt::green);
        QGuiApplication::clipboard()->setImage(image);
        QVERIFY(messages->attachClipboard());
        messages->startEdit(1);
        QCOMPARE(messages->composing(), Messages::Composing::Edit);
        QVERIFY(!messages->attachClipboard());
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::sendPostedEvents();
        QCOMPARE(messages->uploads()->count(), 0);

        messages->composeNew();
        QVERIFY(messages->attachClipboard());
        QGuiApplication::clipboard()->clear();
        messages->openThread(1);
        QVERIFY(messages->inThread());
        QCOMPARE(messages->uploads()->count(), 0);
        QVERIFY(messages->canSend("reply"));
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::sendPostedEvents();
        QCOMPARE(messages->uploads()->count(), 0);
        QVERIFY(h.uploads.isEmpty());
    }

    void copiedFilesArePastedAsAttachments() {
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        auto* clipboard = QGuiApplication::clipboard();
        clipboard->setText(QStringLiteral("just text"));
        QVERIFY(!messages->attachClipboard());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString video = dir.filePath("clip.mp4");
        writeFile(video, 2048, 0);
        auto* files = new QMimeData;
        files->setUrls({QUrl::fromLocalFile(video)});
        files->setText(QUrl::fromLocalFile(video).toString());
        clipboard->setMimeData(files);
        h.uploadReplies.append({.hold = true});
        QVERIFY(messages->attachClipboard());
        QCOMPARE(messages->uploads()->count(), 1);
        QCOMPARE(messages->uploads()->get(0).value("name").toString(), QStringLiteral("clip.mp4"));

        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(Qt::red);
        clipboard->setImage(image);
        h.uploadReplies.append({.hold = true});
        QVERIFY(messages->attachClipboard());
        QCOMPARE(messages->uploads()->count(), 2);
        QVERIFY(messages->uploads()->get(1).value("name").toString().endsWith(QStringLiteral(".png")));
        clipboard->clear();
        QTRY_COMPARE(h.uploads.size(), 2);
        const auto preview = QUrl(messages->uploads()->get(1).value("thumbnail").toString());
        QCOMPARE(QImage(preview.toLocalFile()), image);
    }

    void screenshotPaste_data() {
        QTest::addColumn<QString>("format");
        QTest::addColumn<bool>("withText");
        QTest::newRow("png-only") << QStringLiteral("image/png") << false;
        QTest::newRow("browser") << QStringLiteral("image/png") << true;
        QTest::newRow("qt-image-and-text") << QString() << true;
        QTest::newRow("qt-image-fallback") << QStringLiteral("broken") << false;
#ifdef Q_OS_WIN
        QTest::newRow("snipping-tool") << QStringLiteral("application/x-qt-windows-mime;value=\"PNG\"") << false;
#endif
    }

    void screenshotPaste() {
        QFETCH(QString, format);
        QFETCH(bool, withText);
        Chat h;
        QVERIFY(h.openChat());
        auto* messages = h.messages();
        auto* clipboard = QGuiApplication::clipboard();
        QImage image(12, 9, QImage::Format_ARGB32);
        image.fill(QColor(220, 5, 25, 180));
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&buffer, "PNG"));
        auto* data = new QMimeData;
        if (format == QStringLiteral("broken")) {
            data->setData(QStringLiteral("image/png"), QByteArrayLiteral("invalid"));
            data->setImageData(image);
        } else if (format.isEmpty())
            data->setImageData(image);
        else
            data->setData(format, png);
        if (withText)
            data->setText(QStringLiteral("https://example.org/picture.png"));
        clipboard->setMimeData(data);
        h.uploadReplies.append({.hold = true});
        QVERIFY(messages->attachClipboard());
        clipboard->clear();
        QTRY_COMPARE(h.uploads.size(), 1);
        QCOMPARE(messages->uploads()->count(), 1);
        const auto preview = QUrl(messages->uploads()->get(0).value("thumbnail").toString());
        QVERIFY(preview.isLocalFile());
        QCOMPARE(QImage(preview.toLocalFile()), image);
        QVERIFY(h.uploads[0].body.contains("filename=\"image-1.png\""));
    }

    void systemMessagesSayWhoCameOrWentAndStandAlone() {
        Chat h;
        auto joined = message(3, 7, "Bob at the time", stamp(0, 9, 1));
        joined.kind = handlers::MessageKind::MemberJoin;
        auto left = message(4, 99, "<b>Gone</b> & co", stamp(0, 9, 2));
        left.kind = handlers::MessageKind::MemberLeave;
        auto kicked = message(5, 7, "Bob", stamp(0, 9, 3));
        kicked.kind = handlers::MessageKind::MemberKick;
        h.page(kHistory,
               {message(6, 7, "after", stamp(0, 9, 4)), kicked, left, joined, message(2, 7, "before", stamp(0, 9, 0))},
               false);
        QVERIFY(h.openChat());
        auto* rows = h.rows();
        QTRY_COMPARE(rows->count(), 5);

        const auto join = rowOf(rows, 3LL);
        QCOMPARE(join.value("kind").toString(), QStringLiteral("join"));
        QCOMPARE(join.value("displayName").toString(), QStringLiteral("Bob B"));
        // One of eight greetings, the same for the same message: 3 % 8.
        // The name links to the member's profile, as a mention does.
        QCOMPARE(join.value("html").toString(),
                 QStringLiteral("<a href=\"user:7\"><b>Bob B</b></a> hopped into the server."));
        QVERIFY(!join.value("canEdit").toBool());
        QVERIFY(join.value("canDelete").toBool());

        // Gone from the cache: their name at the time stands in, escaped.
        const auto leave = rowOf(rows, 4LL);
        QCOMPARE(leave.value("kind").toString(), QStringLiteral("leave"));
        QCOMPARE(leave.value("displayName").toString(), QStringLiteral("<b>Gone</b> & co"));
        QCOMPARE(leave.value("html").toString(),
                 QStringLiteral("<a href=\"user:99\"><b>&lt;b&gt;Gone&lt;/b&gt; &amp; co</b></a> left the server."));
        QCOMPARE(leave.value("text").toString(), QStringLiteral("<b>Gone</b> & co"));
        QCOMPARE(rowOf(rows, 5LL).value("html").toString(),
                 QStringLiteral("<a href=\"user:7\"><b>Bob B</b></a> was kicked from the server."));
        QCOMPARE(rowOf(rows, 5LL).value("kind").toString(), QStringLiteral("kick"));
        QVERIFY(rowOf(rows, 6LL).value("kind").toString().isEmpty());

        // Same author, minutes apart: nothing groups into or out of a system line.
        for (const auto id : {3LL, 4LL, 5LL, 6LL})
            QVERIFY2(!rowOf(rows, id).value("grouped").toBool(), qPrintable(QString::number(id)));

        // About us, still neither ours to edit nor, without manage_messages, to delete.
        auto ours = message(7, 42, "Neo", stamp(0, 9, 5));
        ours.kind = handlers::MessageKind::MemberJoin;
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = ours}});
        QTRY_COMPARE(rows->count(), 6);
        QVERIFY(rowOf(rows, 7LL).value("mine").toBool());
        QVERIFY(!rowOf(rows, 7LL).value("canEdit").toBool());
        QVERIFY(rowOf(rows, 7LL).value("canDelete").toBool());
        auto document = h.documents.value(1);
        document.channels[2].permissions = writable(false);
        ++document.version;
        h.documents.insert(1, document);
        h.sendDocument(1);
        QTRY_VERIFY(!rowOf(rows, 7LL).value("canDelete").toBool());
        QVERIFY(!rowOf(rows, 3LL).value("canDelete").toBool());

        // Every greeting names them, in bold.
        QSet<QString> greetings;
        for (std::int64_t id = 8; id < 16; ++id) {
            auto greeted = message(id, 7, "Bob", stamp(0, 9, 6));
            greeted.kind = handlers::MessageKind::MemberJoin;
            h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = greeted}});
            const auto html = rowOf(rows, static_cast<qlonglong>(id)).value("html").toString();
            QVERIFY2(html.contains(QStringLiteral("<b>Bob B</b>")), qPrintable(html));
            greetings.insert(html);
        }
        QCOMPARE(greetings.size(), 8);
    }

    void callHistoryUpdatesOneServiceRowAndOnlyInvitedNonParticipantsSeeAMissedCall() {
        Chat h;
        QVERIFY(h.openChat());
        auto ringing = direct(100, 7, 42, "Bob B");
        ringing.kind = handlers::MessageKind::Call;
        handlers::CallHistory history;
        history.id = handlers::PrivateCallId{50};
        history.version = 1;
        history.state = handlers::PrivateCallState::Ringing;
        history.started_at = ringing.created_at;
        history.duration_seconds = 0;
        history.participant_ids = {handlers::UserId{7}};
        history.invited_user_ids = {handlers::UserId{42}};
        ringing.call = history;
        h.page("/users/7/dm/messages/history", {ringing}, false);
        h.session->openDirect(7);
        QTRY_COMPARE(h.rows()->count(), 1);
        QCOMPARE(h.rows()->get(0).value("kind").toString(), QStringLiteral("call"));
        QVERIFY(!h.rows()->get(0).value("missedCall").toBool());
        QCOMPARE(h.rows()->get(0).value("text").toString(), QStringLiteral("Bob B started a call."));
        QVERIFY(!h.rows()->get(0).value("canEdit").toBool());
        QVERIFY(!h.rows()->get(0).value("canDelete").toBool());

        h.messages()->setShown(false);
        QSignalSpy notified(h.messages(), &Messages::directReceived);
        auto ended = ringing;
        ended.call->version = 2;
        ended.call->state = handlers::PrivateCallState::Ended;
        ended.call->ended_at = stamp(0, 8, 1);
        ended.call->duration_seconds = 4;
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = ended}});
        QTRY_VERIFY(h.rows()->get(0).value("missedCall").toBool());
        QCOMPARE(h.rows()->count(), 1);
        QCOMPARE(h.rows()->get(0).value("text").toString(),
                 QStringLiteral("You missed a call from Bob B that lasted a few seconds."));
        QVERIFY(h.rows()->get(0).value("html").toString().contains(QStringLiteral("href=\"user:7\"")));

        auto connected = ended;
        connected.id = handlers::MessageId{101};
        connected.call->id = handlers::PrivateCallId{51};
        connected.call->connected_at = stamp(0, 8, 0);
        connected.call->duration_seconds = 125;
        connected.call->participant_ids.push_back(handlers::UserId{42});
        h.gateway.frame(handlers::ServerFrame{handlers::MessageFrame{.message = connected}});
        QTRY_COMPARE(h.rows()->count(), 2);
        const auto completed = rowOf(h.rows(), 101LL);
        QVERIFY(!completed.value("missedCall").toBool());
        QCOMPARE(completed.value("text").toString(), QStringLiteral("Bob B started a call that lasted 2 min 5 sec."));
        QCOMPARE(notified.count(), 0);

        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{9};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}, handlers::UserId{8}};
        group.version = 1;
        h.privateConversation = group;
        h.messages()->core().groups({group});
        auto beforeJoining = ended;
        beforeJoining.id = handlers::MessageId{102};
        beforeJoining.recipient_id.reset();
        beforeJoining.conversation_id = group.id;
        beforeJoining.call->invited_user_ids = {handlers::UserId{8}};
        h.page("/users/me/conversations/9/messages/history", {beforeJoining}, false);
        h.session->openGroup(9);
        QTRY_COMPARE(h.rows()->count(), 1);
        QVERIFY(!h.rows()->get(0).value("missedCall").toBool());
    }

    void groupMembershipServiceRowsNameAndEscapeBothTheActorAndTarget() {
        Chat h;
        QVERIFY(h.openChat());
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{9};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}};
        group.version = 1;
        h.privateConversation = group;
        h.messages()->core().groups({group});
        auto joined = direct(100, 99, 42, "<img src=x> & guest");
        joined.recipient_id.reset();
        joined.conversation_id = group.id;
        joined.actor_id = handlers::UserId{7};
        joined.kind = handlers::MessageKind::MemberJoin;
        auto left = joined;
        left.id = handlers::MessageId{101};
        left.actor_id.reset();
        left.kind = handlers::MessageKind::MemberLeave;
        h.page("/users/me/conversations/9/messages/history", {left, joined}, false);
        h.session->openGroup(9);
        QTRY_COMPARE(h.rows()->count(), 2);
        const auto addition = rowOf(h.rows(), 100LL);
        QCOMPARE(addition.value("kind").toString(), QStringLiteral("group_join"));
        QCOMPARE(addition.value("html").toString(),
                 QStringLiteral("<a href=\"user:7\"><b>Bob B</b></a> added "
                                "<a href=\"user:99\"><b>&lt;img src=x&gt; &amp; guest</b></a> to the group."));
        QCOMPARE(addition.value("text").toString(), QStringLiteral("Bob B added <img src=x> & guest to the group."));
        QCOMPARE(rowOf(h.rows(), 101LL).value("kind").toString(), QStringLiteral("group_leave"));
        QCOMPARE(rowOf(h.rows(), 101LL).value("text").toString(),
                 QStringLiteral("<img src=x> & guest left the group."));
    }

    void repliesShowTheirOriginalAndOneIsSentWithIt() {
        Chat h;
        const auto reply = [](std::int64_t id,
                              std::optional<std::int64_t> author,
                              std::string excerpt,
                              std::optional<handlers::AttachmentKind> attachment = std::nullopt,
                              std::optional<handlers::MessageKind> kind = std::nullopt) {
            return handlers::MessageReply{.id = handlers::MessageId{id},
                                          .author_id = author ? std::optional(handlers::UserId{*author}) : std::nullopt,
                                          .excerpt = std::move(excerpt),
                                          .attachment = attachment,
                                          .kind = kind};
        };
        auto answer = message(9, 7, "yes", stamp(0, 9, 5));
        answer.reply_to = reply(5, 7, "morning all");
        auto orphan = message(8, 7, "so?", stamp(0, 9, 4));
        orphan.reply_to = reply(4, std::nullopt, "");
        auto pictured = message(7, 42, "nice", stamp(0, 9, 3));
        pictured.reply_to = reply(6, 7, "", handlers::AttachmentKind::Image);
        auto greeting = message(6, 42, "welcome", stamp(0, 9, 2));
        greeting.reply_to = reply(3, 7, "Bob", std::nullopt, handlers::MessageKind::MemberJoin);
        auto original = message(5, 7, "morning\nall", stamp(0, 9, 1));
        original.attachments = {attachment(30, handlers::AttachmentKind::Image, "a.png", 6)};
        h.page(kHistory, {answer, orphan, pictured, greeting, original}, false);
        QVERIFY(h.openChat());
        auto* rows = h.rows();
        auto* messages = h.messages();
        QTRY_COMPARE(rows->count(), 5);

        const auto shown = rowOf(rows, 9LL);
        QCOMPARE(shown.value("replyId").toLongLong(), 5);
        QCOMPARE(shown.value("replyAuthorId").toInt(), 7);
        QCOMPARE(shown.value("replyAuthorName").toString(), QStringLiteral("Bob B"));
        QCOMPARE(shown.value("replyColor").toString(), QStringLiteral("#7db7ff"));
        QCOMPARE(shown.value("replyExcerpt").toString(), QStringLiteral("morning all"));
        QVERIFY(shown.value("replyAttachment").toString().isEmpty());
        QVERIFY(!shown.value("replyDeleted").toBool());
        QVERIFY(shown.value("replyKind").toString().isEmpty());
        QVERIFY2(!shown.value("grouped").toBool(), "a reply always shows whom it is from");

        const auto gone = rowOf(rows, 8LL);
        QVERIFY(gone.value("replyDeleted").toBool());
        QCOMPARE(gone.value("replyId").toLongLong(), 4);
        QVERIFY(gone.value("replyAuthorName").toString().isEmpty());
        QVERIFY(gone.value("replyExcerpt").toString().isEmpty());

        QCOMPARE(rowOf(rows, 7LL).value("replyExcerpt").toString(), QStringLiteral("Photo"));
        QCOMPARE(rowOf(rows, 7LL).value("replyAttachment").toString(), QStringLiteral("image"));
        QCOMPARE(rowOf(rows, 6LL).value("replyKind").toString(), QStringLiteral("join"));
        QCOMPARE(rowOf(rows, 6LL).value("replyExcerpt").toString(), QStringLiteral("Bob B hopped into the server."));
        QCOMPARE(rowOf(rows, 5LL).value("replyId").toLongLong(), -1);
        QVERIFY(!rowOf(rows, 5LL).value("replyDeleted").toBool());

        QCOMPARE(messages->locate(5), 4);
        QCOMPARE(messages->locate(4), -1);
        QTRY_VERIFY(!h.notices.text().isEmpty());

        QSignalSpy composer(messages, &Messages::composerChanged);
        QCOMPARE(messages->composing(), Messages::Composing::New);
        QCOMPARE(messages->aimed().value("id").toLongLong(), -1);
        messages->reply(5);
        QCOMPARE(composer.size(), 1);
        QCOMPARE(messages->composing(), Messages::Composing::Reply);
        auto aimed = messages->aimed();
        QCOMPARE(aimed.value("id").toLongLong(), 5);
        QCOMPARE(aimed.value("displayName").toString(), QStringLiteral("Bob B"));
        QCOMPARE(aimed.value("text").toString(), QStringLiteral("morning\nall"));
        QCOMPARE(aimed.value("excerpt").toString(), QStringLiteral("morning all"));

        messages->send("hi");
        QTRY_COMPARE(h.sends.size(), 1);
        const auto body = QJsonDocument::fromJson(h.sends[0].body).object();
        QCOMPARE(body.value("reply_to_id").toInteger(), 5);
        QVERIFY(!body.contains("reply_quote"));
        QTRY_COMPARE(messages->composing(), Messages::Composing::New);

        messages->startEdit(9);
        QCOMPARE(messages->composing(), Messages::Composing::New);
        messages->startEdit(7);
        QCOMPARE(messages->composing(), Messages::Composing::Edit);
        QCOMPARE(messages->aimed().value("text").toString(), QStringLiteral("nice"));
        messages->composeNew();
        QCOMPARE(messages->composing(), Messages::Composing::New);
        messages->reply(5);
        messages->editLast();
        QCOMPARE(messages->composing(), Messages::Composing::Edit);
        QVERIFY(messages->aimed().value("id").toLongLong() != 5);
    }

    void quotedReplyKeepsItsExcerptInTheComposerPendingRowAndRestoredHistory() {
        Chat h;
        const auto original = message(5, 7, "keep red\nblue in this reply", stamp(0, 9, 0));
        const auto selection = QStringLiteral("red\nblue");
        const auto quote = QStringLiteral("red blue");
        auto confirmed = message(6, 42, "yes", stamp(0, 9, 1));
        confirmed.reply_to = handlers::MessageReply{.id = original.id,
                                                    .author_id = original.author_id,
                                                    .excerpt = quote.toStdString(),
                                                    .quoted = true};
        h.page(kHistory, {original}, false);
        h.sendReplies.append({.status = 201, .body = json(confirmed)});
        QVERIFY(h.openChat());

        auto* messages = h.messages();
        messages->reply(5, selection);
        QCOMPARE(messages->aimed().value("displayName").toString(), QStringLiteral("Bob B"));
        QCOMPARE(messages->aimed().value("excerpt").toString(), quote);
        messages->send(QStringLiteral("yes"));
        const auto pending = rowOf(h.rows(), 0LL);
        QVERIFY(pending.value("pending").toBool());
        QCOMPARE(pending.value("replyId").toLongLong(), 5);
        QCOMPARE(pending.value("replyExcerpt").toString(), quote);

        QTRY_COMPARE(h.sends.size(), 1);
        const auto body = QJsonDocument::fromJson(h.sends.front().body).object();
        QCOMPARE(body.value("reply_to_id").toInteger(), 5);
        QCOMPARE(body.value("reply_quote").toString(), quote);
        QTRY_COMPARE(rowOf(h.rows(), 6LL).value("replyExcerpt").toString(), quote);
        QCOMPARE(messages->composing(), Messages::Composing::New);

        const handlers::MessagePage history{.messages = {confirmed, original}, .has_more = false};
        auto decoded = driscord::api::parse<handlers::MessagePage>(driscord::api::write(history));
        QVERIFY(decoded.has_value());
        Messages restored(&h.api, &h.notices, h.session->users(), handlers::UserId{42});
        restored.core().pause();
        restored.core().open_channel(handlers::ServerId{1}, handlers::ChannelId{kGeneral});
        const handlers::MessageLocation location{.server_id = handlers::ServerId{1},
                                                 .channel_id = handlers::ChannelId{kGeneral}};
        QVERIFY(restored.core().restore(location, std::move(*decoded)));
        const auto archived = rowOf(restored.messages(), 6LL);
        QCOMPARE(archived.value("replyAuthorName").toString(), QStringLiteral("Bob B"));
        QCOMPARE(archived.value("replyExcerpt").toString(), quote);
    }

    void threadReadsUpdateTheRootAndParentChannelWithoutClearingEachOther() {
        Chat h;
        auto root = message(5, 7, "root", stamp(0, 9, 0));
        root.thread_reply_count = 2;
        auto otherRoot = message(4, 7, "other root", stamp(0, 8, 59));
        otherRoot.thread_reply_count = 1;
        h.page(kHistory, {message(6, 7, "channel", stamp(0, 9, 1)), root, otherRoot}, false);
        QVERIFY(h.openChat());
        QTRY_COMPARE(h.rows()->count(), 3);
        auto* messages = h.messages();
        messages->core().reads(handlers::ServerId{1},
                               {{.channel_id = handlers::ChannelId{kGeneral}, .last_message_id = 6, .last_read_id = 5},
                                {.channel_id = handlers::ChannelId{kGeneral},
                                 .last_message_id = 8,
                                 .last_read_id = 5,
                                 .thread_root_id = handlers::MessageId{5}},
                                {.channel_id = handlers::ChannelId{kGeneral},
                                 .last_message_id = 9,
                                 .last_read_id = 4,
                                 .thread_root_id = handlers::MessageId{4}}});
        QVERIFY(rowOf(h.rows(), 5LL).value("threadUnread").toBool());
        QVERIFY(!rowOf(h.rows(), 6LL).value("threadUnread").toBool());
        QVERIFY(messages->hasUnreadThreads());
        messages->seen(6);
        QVERIFY(rowOf(messages->textChannels(), static_cast<int>(kGeneral)).value("unread").toBool());
        QVERIFY(rowOf(h.rows(), 5LL).value("threadUnread").toBool());
        messages->core().reads(handlers::ServerId{1},
                               {{.channel_id = handlers::ChannelId{kGeneral}, .last_message_id = 6, .last_read_id = 6},
                                {.channel_id = handlers::ChannelId{kGeneral},
                                 .last_message_id = 8,
                                 .last_read_id = 8,
                                 .thread_root_id = handlers::MessageId{5}},
                                {.channel_id = handlers::ChannelId{kGeneral},
                                 .last_message_id = 9,
                                 .last_read_id = 4,
                                 .thread_root_id = handlers::MessageId{4}}});
        QVERIFY(!rowOf(h.rows(), 5LL).value("threadUnread").toBool());
        QVERIFY(rowOf(h.rows(), 4LL).value("threadUnread").toBool());
        QVERIFY(rowOf(messages->textChannels(), static_cast<int>(kGeneral)).value("unread").toBool());
        messages->core().reads(handlers::ServerId{1},
                               {{.channel_id = handlers::ChannelId{kGeneral}, .last_message_id = 6, .last_read_id = 6},
                                {.channel_id = handlers::ChannelId{kGeneral},
                                 .last_message_id = 8,
                                 .last_read_id = 8,
                                 .thread_root_id = handlers::MessageId{5}},
                                {.channel_id = handlers::ChannelId{kGeneral},
                                 .last_message_id = 9,
                                 .last_read_id = 9,
                                 .thread_root_id = handlers::MessageId{4}}});
        QVERIFY(!rowOf(messages->textChannels(), static_cast<int>(kGeneral)).value("unread").toBool());
        QVERIFY(!messages->hasUnreadThreads());
    }

    void reactionsShowTheirEmojiCountAndWhoAndToggleOurs() {
        Chat h;
        auto reacted = message(1, 7, "react to me", stamp(0, 9, 0));
        reacted.reactions =
            std::vector<handlers::Reaction>{{.emoji = "👍", .user_ids = {handlers::UserId{7}, handlers::UserId{42}}},
                                            {.emoji = "🎉",
                                             .user_ids = {handlers::UserId{7},
                                                          handlers::UserId{42},
                                                          handlers::UserId{8},
                                                          handlers::UserId{9},
                                                          handlers::UserId{10}}}};
        h.page(kHistory, {reacted}, false);
        QVERIFY(h.openChat());
        auto* rows = h.rows();
        QTRY_COMPARE(rows->count(), 1);
        const auto chips = [rows] { return rows->get(0).value("reactions").toList(); };
        QCOMPARE(chips().size(), 2);
        auto thumbs = chips()[0].toMap();
        QCOMPARE(thumbs.value("emoji").toString(), QStringLiteral("👍"));
        QCOMPARE(thumbs.value("graphic").toString(), QStringLiteral("qrc:/emoji/svg/1f44d.svg"));
        QCOMPARE(thumbs.value("count").toInt(), 2);
        QCOMPARE(thumbs.value("userIds").toList(), QVariantList({7, 42}));
        QVERIFY(thumbs.value("mine").toBool());
        QVERIFY2(thumbs.value("who").toString().contains(QStringLiteral("Bob B")),
                 qPrintable(thumbs.value("who").toString()));
        const auto party = chips()[1].toMap();
        QCOMPARE(party.value("count").toInt(), 5);
        QCOMPARE(party.value("userIds").toList(), QVariantList({7, 42, 8, 9, 10}));
        QVERIFY2(party.value("who").toString().endsWith(QStringLiteral(" and 2 more")),
                 qPrintable(party.value("who").toString()));

        // Ours goes off at once, then to the server by the emoji's own path.
        h.messages()->react(1, QStringLiteral("👍"), false);
        thumbs = chips()[0].toMap();
        QCOMPARE(thumbs.value("count").toInt(), 1);
        QCOMPARE(thumbs.value("userIds").toList(), QVariantList{7});
        QVERIFY(!thumbs.value("mine").toBool());
        QTRY_COMPARE(h.reactions.size(), 1);
        QCOMPARE(h.reactions[0].method, QByteArray("DELETE"));
        QCOMPARE(h.reactions[0].path, QByteArray("/servers/1/channels/12/messages/1/reactions/%F0%9F%91%8D"));

        // A refused one comes back off, with a notice.
        h.reactionStatus = 403;
        h.messages()->react(1, QStringLiteral("🚀"), true);
        QCOMPARE(chips().size(), 3);
        QTRY_COMPARE(h.reactions.size(), 2);
        QTRY_COMPARE(chips().size(), 2);
        QCOMPARE(h.notices.text(),
                 QStringLiteral("Could not change the reaction: You do not have permission to perform this action."));
    }

    void thePickerOffersQualifiedEmojiByGroupAndRemembersTheRecentOnes() {
        QSettings().remove(QStringLiteral("emoji/recent"));
        Emoji emoji;
        const auto choices = emoji.choices();
        QCOMPARE(choices.size(), 1914);
        const auto first = choices.front().toMap();
        QCOMPARE(first.value("emoji").toString(), QStringLiteral("😀"));
        QCOMPARE(first.value("graphic").toString(), QStringLiteral("qrc:/emoji/svg/1f600.svg"));
        QCOMPARE(first.value("name").toString(), QStringLiteral("grinning face"));
        QCOMPARE(first.value("group").toString(), QStringLiteral("Smileys & Emotion"));
        for (const auto& choice : choices)
            QVERIFY(!choice.toMap().value("name").toString().contains(QStringLiteral("skin tone")));
        QVERIFY(std::ranges::any_of(choices, [](const QVariant& choice) {
            return choice.toMap().value("name").toString() == QStringLiteral("keycap: #");
        }));

        QStringList names;
        for (const auto& value : emoji.groups()) {
            const auto group = value.toMap();
            names.append(group.value("name").toString());
            QCOMPARE(choices[group.value("first").toInt()].toMap().value("group"), group.value("name"));
        }
        QCOMPARE(names,
                 (QStringList{"Smileys & Emotion",
                              "People & Body",
                              "Animals & Nature",
                              "Food & Drink",
                              "Travel & Places",
                              "Activities",
                              "Objects",
                              "Symbols",
                              "Flags"}));

        const auto found = emoji.search(QStringLiteral(" THUMBS "));
        QCOMPARE(found.size(), 2);
        QCOMPARE(found[0].toMap().value("emoji").toString(), QStringLiteral("👍"));
        QCOMPARE(found[1].toMap().value("emoji").toString(), QStringLiteral("👎"));
        QVERIFY(emoji.search(QStringLiteral("  ")).isEmpty());

        QSignalSpy recent(&emoji, &Emoji::recentChanged);
        emoji.use(QStringLiteral("🎉"));
        emoji.use(QStringLiteral("👍"));
        emoji.use(QStringLiteral("👍"));
        emoji.use(QStringLiteral("not one"));
        emoji.use(QStringLiteral("👍🏽"));
        QCOMPARE(recent.size(), 2);
        auto groups = emoji.groups();
        QCOMPARE(groups[0].toMap().value("name").toString(), QStringLiteral("Recent"));
        QCOMPARE(groups[1].toMap().value("first").toInt(), 2);
        QCOMPARE(emoji.choices().size(), 1916);
        QCOMPARE(emoji.choices()[0].toMap().value("emoji").toString(), QStringLiteral("👍"));
        QCOMPARE(emoji.choices()[1].toMap().value("emoji").toString(), QStringLiteral("🎉"));

        // Kept for the next picker, at most 24.
        for (const auto& value : choices.mid(100, 30)) emoji.use(value.toMap().value("emoji").toString());
        Emoji again;
        QCOMPARE(again.groups()[1].toMap().value("first").toInt(), Emoji::kRecent);
        QCOMPARE(again.choices()[0].toMap().value("emoji"), choices[129].toMap().value("emoji"));
        QSettings().remove(QStringLiteral("emoji/recent"));
    }

    void theEmojiModelExposesCatalogSearchAndRecent() {
        QSettings().remove(QStringLiteral("emoji/recent"));
        Emoji emoji;
        EmojiModel* model = emoji.model();
        QVERIFY(model != nullptr);
        QAbstractItemModelTester tester(model, QAbstractItemModelTester::FailureReportingMode::QtTest);

        QCOMPARE(model->rowCount(), 1914);
        QCOMPARE(model->count(), 1914);
        QCOMPARE(model->firstEmoji(), QStringLiteral("😀"));
        QCOMPARE(model->emojiAt(0), QStringLiteral("😀"));
        QCOMPARE(model->emojiAt(-1), QString{});
        QCOMPARE(model->emojiAt(1914), QString{});

        const auto roles = model->roleNames();
        QCOMPARE(roles.value(EmojiModel::EmojiRole), QByteArray("emoji"));
        QCOMPARE(roles.value(EmojiModel::GraphicRole), QByteArray("graphic"));
        QCOMPARE(roles.value(EmojiModel::NameRole), QByteArray("name"));
        QCOMPARE(roles.value(EmojiModel::GroupRole), QByteArray("group"));

        const QModelIndex first = model->index(0);
        QCOMPARE(model->data(first, EmojiModel::EmojiRole).toString(), QStringLiteral("😀"));
        QCOMPARE(model->data(first, EmojiModel::GraphicRole).toString(), QStringLiteral("qrc:/emoji/svg/1f600.svg"));
        QCOMPARE(model->data(first, EmojiModel::NameRole).toString(), QStringLiteral("grinning face"));
        QCOMPARE(model->data(first, EmojiModel::GroupRole).toString(), QStringLiteral("Smileys & Emotion"));
        QVERIFY(!model->data(first, Qt::DisplayRole).isValid());
        QVERIFY(!model->data(QModelIndex{}, EmojiModel::EmojiRole).isValid());

        QSignalSpy querySpy(model, &EmojiModel::queryChanged);
        QSignalSpy countSpy(model, &EmojiModel::countChanged);

        // Whitespace-only query keeps the full catalog without resetting count.
        model->setQuery(QStringLiteral("   "));
        QCOMPARE(querySpy.size(), 1);
        QCOMPARE(countSpy.size(), 0);
        QCOMPARE(model->count(), 1914);

        // Case-insensitive search and incremental refinement.
        model->setQuery(QStringLiteral(" THUMBS "));
        QCOMPARE(model->count(), 2);
        QCOMPARE(model->firstEmoji(), QStringLiteral("👍"));
        QCOMPARE(model->emojiAt(1), QStringLiteral("👎"));
        QCOMPARE(model->data(model->index(0), EmojiModel::NameRole).toString(), QStringLiteral("thumbs up"));

        model->setQuery(QStringLiteral("thumbs up"));
        QCOMPARE(model->count(), 1);
        QCOMPARE(model->firstEmoji(), QStringLiteral("👍"));

        model->setQuery(QStringLiteral("nothing like this"));
        QCOMPARE(model->count(), 0);
        QCOMPARE(model->firstEmoji(), QString{});

        // Using an emoji while searching updates recent ordering once search clears.
        emoji.use(QStringLiteral("🎉"));
        QCOMPARE(model->count(), 0);

        model->setQuery(QString{});
        QCOMPARE(model->count(), 1915);
        QCOMPARE(model->firstEmoji(), QStringLiteral("🎉"));
        QCOMPARE(model->data(model->index(0), EmojiModel::GroupRole).toString(), QStringLiteral("Recent"));
        QCOMPARE(model->emojiAt(1), QStringLiteral("😀"));

        // Reordering recent updates row 0 without changing total count.
        emoji.use(QStringLiteral("👍"));
        QCOMPARE(model->count(), 1916);
        QCOMPARE(model->emojiAt(0), QStringLiteral("👍"));
        QCOMPARE(model->emojiAt(1), QStringLiteral("🎉"));

        const int countSignalsBeforeReorder = countSpy.size();
        emoji.use(QStringLiteral("🎉"));
        QCOMPARE(model->count(), 1916);
        QCOMPARE(countSpy.size(), countSignalsBeforeReorder);
        QCOMPARE(model->emojiAt(0), QStringLiteral("🎉"));
        QCOMPARE(model->emojiAt(1), QStringLiteral("👍"));

        // Clearing stored recents and notifying refreshes the model.
        QSettings().remove(QStringLiteral("emoji/recent"));
        emit emoji.recentChanged();
        QCOMPARE(model->count(), 1914);
        QCOMPARE(model->firstEmoji(), QStringLiteral("😀"));
    }

    void endingTheSessionEmptiesTheModels() {
        Chat h;
        h.page(kHistory, {message(1, 7, "bye", stamp(0, 9, 0))}, false);
        QVERIFY(h.openChat());
        QTRY_COMPARE(h.rows()->count(), 1);
        h.session->end();
        QCOMPARE(h.rows()->count(), 0);
        QCOMPARE(h.messages()->place(), Messages::Place::None);
        QCOMPARE(h.messages()->textChannels()->count(), 0);
        h.messages()->openDirect(7);
        QCOMPARE(h.messages()->place(), Messages::Place::None);
    }

    void gifSearchEndCancelsReplyAndSuppressesLateResults() {
        std::function<void(GifSearch::Body)> reply;
        int fetches = 0;
        GifSearch search(QStringLiteral("us"), [&](const QUrl&, std::function<void(GifSearch::Body)> done) {
            ++fetches;
            reply = std::move(done);
        });
        QSignalSpy changed(&search, &GifSearch::changed);
        search.find(QStringLiteral("cats"));
        QCOMPARE(fetches, 1);
        QCOMPARE(search.state(), GifSearch::State::Loading);
        const int changesBeforeEnd = changed.count();

        search.end();
        QCOMPARE(search.state(), GifSearch::State::Empty);
        QCOMPARE(search.results()->count(), 0);
        QCOMPARE(changed.count(), changesBeforeEnd);

        // Late reply arriving after end() must not populate results or emit changed().
        QVERIFY(reply);
        reply(QByteArray(
            "{\"result\":true,\"data\":{\"current_page\":1,\"per_page\":24,\"has_next\":false,\"data\":["
            "{\"id\":1,\"slug\":\"cat-1\",\"title\":\"cat\",\"type\":\"gif\",\"file\":{"
            "\"md\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-1/md.jpg\",\"width\":498,\"height\":280},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-1/md.mp4\",\"width\":498,\"height\":280}},"
            "\"sm\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-1/sm.jpg\",\"width\":220,\"height\":124},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-1/sm.mp4\",\"width\":320,\"height\":180}}}}]}}"));
        QCOMPARE(search.state(), GifSearch::State::Empty);
        QCOMPARE(search.results()->count(), 0);
        QCOMPARE(changed.count(), changesBeforeEnd);

        // Subsequent queries (non-empty or empty) remain suppressed.
        search.find(QStringLiteral("dogs"));
        search.find(QString());
        QCOMPARE(fetches, 1);
        QCOMPARE(changed.count(), changesBeforeEnd);

        // Ending an already-empty search also blocks subsequent queries.
        int emptyFetches = 0;
        GifSearch emptySearch(QStringLiteral("us"), [&](const QUrl&, auto) { ++emptyFetches; });
        QSignalSpy emptyChanged(&emptySearch, &GifSearch::changed);
        emptySearch.end();
        emptySearch.find(QStringLiteral("cats"));
        QCOMPARE(emptyFetches, 0);
        QCOMPARE(emptyChanged.count(), 0);
    }

    void gifSearchEndDuringRowsInsertedDefersModelClearAndSuppressesChanged() {
        std::function<void(GifSearch::Body)> reply;
        GifSearch search(QStringLiteral("us"),
                         [&](const QUrl&, std::function<void(GifSearch::Body)> done) { reply = std::move(done); });
        QAbstractItemModelTester tester(search.results(), QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy changed(&search, &GifSearch::changed);

        bool endedFromInsert = false;
        QObject::connect(
            search.results(),
            &QAbstractItemModel::rowsInserted,
            &search,
            [&] {
                if (!std::exchange(endedFromInsert, true))
                    search.end();
            },
            Qt::DirectConnection);

        search.find(QStringLiteral("cats"));
        const int changesAtLoading = changed.count();
        QVERIFY(reply);
        reply(QByteArray(
            "{\"result\":true,\"data\":{\"current_page\":1,\"per_page\":24,\"has_next\":false,\"data\":["
            "{\"id\":1,\"slug\":\"cat-1\",\"title\":\"cat1\",\"type\":\"gif\",\"file\":{"
            "\"md\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-1/md.jpg\",\"width\":498,\"height\":280},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-1/md.mp4\",\"width\":498,\"height\":280}},"
            "\"sm\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-1/sm.jpg\",\"width\":220,\"height\":124},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-1/sm.mp4\",\"width\":320,\"height\":180}}}},"
            "{\"id\":2,\"slug\":\"cat-2\",\"title\":\"cat2\",\"type\":\"gif\",\"file\":{"
            "\"md\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-2/md.jpg\",\"width\":498,\"height\":280},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-2/md.mp4\",\"width\":498,\"height\":280}},"
            "\"sm\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-2/sm.jpg\",\"width\":220,\"height\":124},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-2/sm.mp4\",\"width\":320,\"height\":180}}}}]}}"));
        QVERIFY(endedFromInsert);
        QCOMPARE(search.results()->count(), 0);
        QCOMPARE(search.state(), GifSearch::State::Empty);
        QCOMPARE(changed.count(), changesAtLoading);

        // Reentrant find("") during insertion of 2 results must serialize projections cleanly.
        std::function<void(GifSearch::Body)> clearReply;
        GifSearch clearSearch(QStringLiteral("us"), [&](const QUrl&, std::function<void(GifSearch::Body)> done) {
            clearReply = std::move(done);
        });
        QAbstractItemModelTester clearTester(clearSearch.results(),
                                             QAbstractItemModelTester::FailureReportingMode::QtTest);
        bool clearedDuringInsert = false;
        QObject::connect(
            clearSearch.results(),
            &QAbstractItemModel::rowsInserted,
            &clearSearch,
            [&] {
                if (!std::exchange(clearedDuringInsert, true))
                    clearSearch.find(QString());
            },
            Qt::DirectConnection);
        clearSearch.find(QStringLiteral("cats"));
        QVERIFY(clearReply);
        clearReply(QByteArray(
            "{\"result\":true,\"data\":{\"current_page\":1,\"per_page\":24,\"has_next\":true,\"data\":["
            "{\"id\":1,\"slug\":\"cat-1\",\"title\":\"cat1\",\"type\":\"gif\",\"file\":{"
            "\"md\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-1/md.jpg\",\"width\":498,\"height\":280},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-1/md.mp4\",\"width\":498,\"height\":280}},"
            "\"sm\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-1/sm.jpg\",\"width\":220,\"height\":124},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-1/sm.mp4\",\"width\":320,\"height\":180}}}},"
            "{\"id\":2,\"slug\":\"cat-2\",\"title\":\"cat2\",\"type\":\"gif\",\"file\":{"
            "\"md\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-2/md.jpg\",\"width\":498,\"height\":280},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-2/md.mp4\",\"width\":498,\"height\":280}},"
            "\"sm\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-2/sm.jpg\",\"width\":220,\"height\":124},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-2/sm.mp4\",\"width\":320,\"height\":180}}}}]}}"));
        QVERIFY(clearedDuringInsert);
        QCOMPARE(clearSearch.results()->count(), 0);
        QCOMPARE(clearSearch.state(), GifSearch::State::Empty);

        // Reentrant more() followed by end() during insertion must not clear m_projecting early or emit changed().
        std::function<void(GifSearch::Body)> pageReply;
        GifSearch pageSearch(QStringLiteral("us"), [&](const QUrl&, std::function<void(GifSearch::Body)> done) {
            pageReply = std::move(done);
        });
        QAbstractItemModelTester pageTester(pageSearch.results(),
                                            QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy pageChanged(&pageSearch, &GifSearch::changed);
        bool pagedThenEnded = false;
        QObject::connect(
            pageSearch.results(),
            &QAbstractItemModel::rowsInserted,
            &pageSearch,
            [&] {
                if (!std::exchange(pagedThenEnded, true)) {
                    pageSearch.more();
                    pageSearch.end();
                }
            },
            Qt::DirectConnection);
        pageSearch.find(QStringLiteral("cats"));
        const int pageChangesAtLoading = pageChanged.count();
        QVERIFY(pageReply);
        pageReply(QByteArray(
            "{\"result\":true,\"data\":{\"current_page\":1,\"per_page\":24,\"has_next\":true,\"data\":["
            "{\"id\":1,\"slug\":\"cat-1\",\"title\":\"cat1\",\"type\":\"gif\",\"file\":{"
            "\"md\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-1/md.jpg\",\"width\":498,\"height\":280},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-1/md.mp4\",\"width\":498,\"height\":280}},"
            "\"sm\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-1/sm.jpg\",\"width\":220,\"height\":124},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-1/sm.mp4\",\"width\":320,\"height\":180}}}},"
            "{\"id\":2,\"slug\":\"cat-2\",\"title\":\"cat2\",\"type\":\"gif\",\"file\":{"
            "\"md\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-2/md.jpg\",\"width\":498,\"height\":280},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-2/md.mp4\",\"width\":498,\"height\":280}},"
            "\"sm\":{\"jpg\":{\"url\":\"https://static.klipy.com/cat-2/sm.jpg\",\"width\":220,\"height\":124},"
            "\"mp4\":{\"url\":\"https://static.klipy.com/cat-2/sm.mp4\",\"width\":320,\"height\":180}}}}]}}"));
        QVERIFY(pagedThenEnded);
        QCOMPARE(pageSearch.results()->count(), 0);
        QCOMPARE(pageSearch.state(), GifSearch::State::Empty);
        QCOMPARE(pageChanged.count(), pageChangesAtLoading);
    }

    void copyMediaAfterEndKeepsTempDirAliveWithoutTouchingClipboardAndClearsDocument() {
        auto h = std::make_unique<Chat>();
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(&buffer, "PNG"));

        auto pictured = message(1, 7, "copy", stamp(0, 9, 0));
        pictured.attachments = {attachment(710, handlers::AttachmentKind::Image, "pic.png", png.size())};
        h->page(kHistory, {pictured}, false);
        h->files.insert("/servers/1/channels/12/attachments/710", {.body = png, .contentType = "image/png"});
        QVERIFY(h->openChat());
        QTRY_COMPARE(h->rows()->count(), 1);

        // Prime local cache first so copyMedia launches background copy immediately.
        auto* clipboard = QGuiApplication::clipboard();
        clipboard->clear();
        h->messages()->copyMedia(710);
        QTRY_VERIFY(clipboard->mimeData() && clipboard->mimeData()->hasImage());

        clipboard->setText(QStringLiteral("keep-me"));
        int docCalls = 0;
        h->messages()->setServerDocuments([&](handlers::ServerId) -> const handlers::Server* {
            ++docCalls;
            return nullptr;
        });

        h->messages()->copyMedia(710);
        h->session->end();
        const int docCallsAfterEnd = docCalls;
        // Destroy Messages/Session while the background copy may still be running on QThreadPool.
        h.reset();
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::sendPostedEvents();
        QCOMPARE(clipboard->text(), QStringLiteral("keep-me"));
        QCOMPARE(docCalls, docCallsAfterEnd);
    }

    void pendingSendShiftsLocateAndAttachmentCompletionInvalidatesCachedProjection() {
        Chat h;
        auto first = message(10, 7, "older", stamp(0, 9, 0));
        auto second = message(11, 7, "newer", stamp(0, 9, 1));
        second.attachments = {attachment(720, handlers::AttachmentKind::Image, "pic.png", 6)};
        h.page(kHistory, {second, first}, false);
        h.files.insert("/servers/1/channels/12/attachments/720", {.body = "pngbin", .contentType = "image/png"});
        h.sendReplies.append(
            {.status = 201, .body = json(message(12, 42, "sending now", stamp(0, 9, 2))), .delayMs = 200});
        QVERIFY(h.openChat());
        QTRY_COMPARE(h.rows()->count(), 2);
        QCOMPARE(h.messages()->locate(11), 0);
        QCOMPARE(h.messages()->locate(10), 1);

        // Start a pending send so row 0 is the pending message (id == 0).
        h.messages()->send(QStringLiteral("sending now"));
        QCOMPARE(h.rows()->count(), 3);
        QCOMPARE(h.rows()->get(0).value("id").toLongLong(), 0LL);
        QCOMPARE(h.messages()->locate(11), 1);
        QCOMPARE(h.messages()->locate(10), 2);
        QCOMPARE(h.messages()->locate(0), -1);
        QCOMPARE(h.messages()->locate(999), -1);

        // Fetch and complete attachment on cached message 11 while the pending row is still present.
        QVERIFY(attachmentOf(h.rows(), 11, 720).value("source").toString().isEmpty());
        h.messages()->fetch(720, false);
        QTRY_VERIFY(!attachmentOf(h.rows(), 11, 720).value("source").toString().isEmpty());
        QCOMPARE(attachmentOf(h.rows(), 11, 720).value("progress").toDouble(), -1.0);

        // Wait for the pending send to settle cleanly.
        QTRY_COMPARE(h.rows()->get(0).value("id").toLongLong(), 12LL);
    }

    void unrelatedDirectAndProfileUpdatesPreserveInFlightMediaCopyWhileLocationChangeCancelsIt() {
        Chat h;
        QImage image(4, 4, QImage::Format_ARGB32);
        image.fill(Qt::cyan);
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&buffer, "PNG"));

        auto pictured = message(1, 7, "media", stamp(0, 9, 0));
        pictured.attachments = {attachment(730, handlers::AttachmentKind::Image, "cyan.png", png.size())};
        h.page(kHistory, {pictured}, false);
        h.files.insert("/servers/1/channels/12/attachments/730",
                       {.body = png, .contentType = "image/png", .delayMs = 80});
        QVERIFY(h.openChat());
        QTRY_COMPARE(h.rows()->count(), 1);

        auto* clipboard = QGuiApplication::clipboard();
        clipboard->setText(QStringLiteral("before"));
        QSignalSpy placeSpy(h.messages(), &Messages::placeChanged);

        // Start copy (download in flight), then deliver unrelated DM + profile metadata updates.
        h.messages()->copyMedia(730);
        h.messages()->core().directs(
            {handlers::DirectConversation{.user_id = handlers::UserId{9}, .last_message_id = 1, .last_read_id = 0}});
        h.session->users()->cache().offer(user(7, "bob", 2, "Bob Updated"));
        QVERIFY(placeSpy.count() >= 1);

        // Copy must STILL succeed despite the metadata placeChanged notifications!
        QTRY_VERIFY(clipboard->mimeData() && clipboard->mimeData()->hasImage());
        QCOMPARE(qvariant_cast<QImage>(clipboard->mimeData()->imageData()), image);

        // Actual location change while copy is in flight MUST cancel delivery.
        clipboard->setText(QStringLiteral("keep-after-switch"));
        h.files.insert("/servers/1/channels/12/attachments/730",
                       {.body = png, .contentType = "image/png", .delayMs = 100});
        // Remove cached file so copyMedia downloads again, then switch to another channel.
        const auto cache = QUrl(attachmentOf(h.rows(), 1, 730).value("source").toString()).toLocalFile();
        QVERIFY(QFile::remove(cache));
        h.messages()->copyMedia(730);
        h.messages()->openChannel(1, kNews);
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::sendPostedEvents();
        QCOMPARE(clipboard->text(), QStringLiteral("keep-after-switch"));
    }

    void endDuringRowsInsertedAndDirectDestructionDoNotCorruptMessageProjection() {
        // 1) Reentrant end() from synchronous rowsInserted handler during multi-row update.
        {
            Chat h;
            QVERIFY(h.openChat());
            QAbstractItemModelTester tester(h.rows(), QAbstractItemModelTester::FailureReportingMode::QtTest);
            bool ended = false;
            QObject::connect(
                h.rows(),
                &QAbstractItemModel::rowsInserted,
                h.messages(),
                [&] {
                    if (!std::exchange(ended, true))
                        h.messages()->end();
                },
                Qt::DirectConnection);
            h.page(QStringLiteral("/servers/1/channels/13/messages/history"),
                   {message(203, 7, "three", stamp(0, 9, 3), kNews),
                    message(202, 7, "two", stamp(0, 9, 2), kNews),
                    message(201, 7, "one", stamp(0, 9, 1), kNews)},
                   false);
            h.messages()->openChannel(1, kNews);
            QTRY_VERIFY(ended);
            QCOMPARE(h.rows()->count(), 0);
            QVERIFY(h.messages()->core().ended());
        }

        // 2) Direct destruction without calling end() first must not emit signals or crash.
        {
            Chat h;
            h.page(kHistory, {message(1, 7, "hello", stamp(0, 9, 0))}, false);
            QVERIFY(h.openChat());
            QTRY_COMPARE(h.rows()->count(), 1);
            auto standalone = std::make_unique<Messages>(&h.api, &h.notices, h.session->users(), handlers::UserId{42});
            standalone->openDirect(7);
            QSignalSpy placeSpy(standalone.get(), &Messages::placeChanged);
            standalone.reset();
            QCOMPARE(placeSpy.count(), 0);
        }
    }

    void attachmentRefreshUpdatesOnlyTargetRowAndUnrelatedUserUpdatesSkipTimeline() {
        Chat h;
        auto first = message(10, 7, "older", stamp(0, 9, 0));
        auto second = message(11, 7, "newer", stamp(0, 9, 1));
        second.attachments = {attachment(740, handlers::AttachmentKind::Image, "pic.png", 6)};
        h.page(kHistory, {second, first}, false);
        h.files.insert("/servers/1/channels/12/attachments/740", {.body = "pngbin", .contentType = "image/png"});
        QVERIFY(h.openChat());
        QTRY_COMPARE(h.rows()->count(), 2);

        const int attachmentsRole = h.rows()->roleNames().key("attachments");
        QSignalSpy dataSpy(h.rows(), &QAbstractItemModel::dataChanged);
        QSignalSpy insertSpy(h.rows(), &QAbstractItemModel::rowsInserted);
        QSignalSpy removeSpy(h.rows(), &QAbstractItemModel::rowsRemoved);
        QSignalSpy resetSpy(h.rows(), &QAbstractItemModel::modelReset);

        h.messages()->fetch(740, false);
        QTRY_VERIFY(!attachmentOf(h.rows(), 11, 740).value("source").toString().isEmpty());
        QCOMPARE(insertSpy.count(), 0);
        QCOMPARE(removeSpy.count(), 0);
        QCOMPARE(resetSpy.count(), 0);
        QVERIFY(dataSpy.count() >= 1);
        for (const auto& call : std::as_const(dataSpy)) {
            QCOMPARE(call.at(0).toModelIndex().row(), 0);
            QCOMPARE(call.at(1).toModelIndex().row(), 0);
            QCOMPARE(call.at(2).value<QList<int>>(), QList<int>{attachmentsRole});
        }

        // Unrelated user updates must not trigger a timeline dataChanged or reset.
        dataSpy.clear();
        h.session->users()->cache().offer(user(999, "stranger", 2, "Stranger"));
        QCoreApplication::processEvents();
        QCOMPARE(dataSpy.count(), 0);
        QCOMPARE(resetSpy.count(), 0);
    }

    void roleColorChangePatchesCachedRoleAndReplyColorsInPlace() {
        Chat h;
        auto root = message(10, 7, "hello", stamp(0, 9, 0));
        auto answer = message(11, 42, "reply", stamp(0, 9, 1));
        answer.reply_to = handlers::MessageReply{.id = handlers::MessageId{10},
                                                 .author_id = handlers::UserId{7},
                                                 .excerpt = "hello",
                                                 .attachment = std::nullopt,
                                                 .kind = std::nullopt};
        h.page(kHistory, {answer, root}, false);
        QVERIFY(h.openChat());
        QTRY_COMPARE(h.rows()->count(), 2);

        h.messages()->setRoleColors({{7, QStringLiteral("#7db7ff")}, {42, QStringLiteral("#ffaa00")}});
        QCOMPARE(h.rows()->get(0).value("roleColor").toString(), QStringLiteral("#ffaa00"));
        QCOMPARE(h.rows()->get(0).value("replyColor").toString(), QStringLiteral("#7db7ff"));
        QCOMPARE(h.rows()->get(1).value("roleColor").toString(), QStringLiteral("#7db7ff"));

        QSignalSpy insertSpy(h.rows(), &QAbstractItemModel::rowsInserted);
        QSignalSpy removeSpy(h.rows(), &QAbstractItemModel::rowsRemoved);
        QSignalSpy resetSpy(h.rows(), &QAbstractItemModel::modelReset);
        QSignalSpy dataSpy(h.rows(), &QAbstractItemModel::dataChanged);

        // Update user 7's color and remove user 42's color without dropping cached projections.
        h.messages()->setRoleColors({{7, QStringLiteral("#22cc88")}});
        QCOMPARE(insertSpy.count(), 0);
        QCOMPARE(removeSpy.count(), 0);
        QCOMPARE(resetSpy.count(), 0);
        QVERIFY(dataSpy.count() >= 1);
        QCOMPARE(h.rows()->get(0).value("roleColor").toString(), QString());
        QCOMPARE(h.rows()->get(0).value("replyColor").toString(), QStringLiteral("#22cc88"));
        QCOMPARE(h.rows()->get(1).value("roleColor").toString(), QStringLiteral("#22cc88"));
    }

    void warmChannelSwitchRefreshesAttachmentsAndProtectsCachedFiles() {
        Chat h;
        auto attached = message(11, 7, "with files", stamp(0, 9, 1));
        attached.attachments = {
            attachment(741, handlers::AttachmentKind::Image, "saved.png", 12),
            attachment(742, handlers::AttachmentKind::Image, "inflight.png", 12),
        };
        h.page(kHistory, {attached}, false);
        h.page(QStringLiteral("/servers/1/channels/13/messages/history"),
               {message(20, 7, "other channel", stamp(0, 9, 2), kNews)},
               false);
        h.files.insert("/servers/1/channels/12/attachments/741",
                       {.body = QByteArray(12, 'a'), .contentType = "image/png"});
        h.files.insert("/servers/1/channels/12/attachments/742",
                       {.body = QByteArray(12, 'b'), .contentType = "image/png", .delayMs = 500});

        QVERIFY(h.openChat());
        auto standalone =
            std::make_unique<Messages>(&h.api, &h.notices, h.session->users(), handlers::UserId{42}, nullptr, 16);
        standalone->setChannels(handlers::ServerId{1},
                                {TextChannel{.id = handlers::ChannelId{kGeneral},
                                             .name = QStringLiteral("general"),
                                             .canSend = true,
                                             .canAttach = true,
                                             .canManage = true,
                                             .permissionsKnown = true},
                                 TextChannel{.id = handlers::ChannelId{kNews},
                                             .name = QStringLiteral("news"),
                                             .canSend = true,
                                             .canAttach = true,
                                             .canManage = true,
                                             .permissionsKnown = true}});
        standalone->core().connected(true);
        standalone->openChannel(1, kGeneral);
        QTRY_COMPARE(standalone->messages()->count(), 1);

        // Download attachment 741 to disk and age it so only m_handed protects it from eviction.
        standalone->fetch(741, false);
        QTRY_VERIFY(!attachmentOf(standalone->messages(), 11, 741).value("source").toString().isEmpty());
        const QString cachedFile =
            QUrl(attachmentOf(standalone->messages(), 11, 741).value("source").toString()).toLocalFile();
        QVERIFY(QFileInfo::exists(cachedFile));
        QFile aging(cachedFile);
        QVERIFY(aging.open(QIODevice::Append));
        QVERIFY(aging.setFileTime(QDateTime::currentDateTime().addSecs(-3600), QFileDevice::FileModificationTime));
        aging.close();

        // Warm B -> A so message 11 is stored in MessageTimeline::m_projections with 741 populated,
        // then switch A -> B (forgetShown clears m_handed and forget_attachments clears in-memory files_)
        // -> A (guaranteed m_projections cache hit).
        standalone->openChannel(1, kNews);
        QTRY_COMPARE(standalone->messages()->count(), 1);
        standalone->openChannel(1, kGeneral);
        QCOMPARE(standalone->messages()->count(), 1);
        // Cache hit must NOT serve a stale source URL after forget_attachments() cleared files_.
        QCOMPARE(attachmentOf(standalone->messages(), 11, 741).value("source").toString(), QString());
        // Re-fetching 741 hits disk immediately and repopulates m_handed via handOut().
        standalone->fetch(741, false);
        QTRY_COMPARE(attachmentOf(standalone->messages(), 11, 741).value("source").toString(),
                     QUrl::fromLocalFile(cachedFile).toString());

        // Trigger cache eviction above the 16-byte budget; 741 must survive because cache hit called handOut().
        const QString cacheDir = QFileInfo(cachedFile).absolutePath();
        const QString decoy = cacheDir + QStringLiteral("/99999");
        writeFile(decoy, 64, 60);
        QImage posterImage(40, 22, QImage::Format_RGB32);
        posterImage.fill(Qt::green);
        QByteArray posterJpeg;
        QBuffer posterBuffer(&posterJpeg);
        QVERIFY(posterBuffer.open(QIODevice::WriteOnly));
        QVERIFY(posterImage.save(&posterBuffer, "JPEG"));
        QVERIFY(standalone->storeVideoPoster(741,
                                             QStringLiteral("data:image/jpeg;base64,") +
                                                 QString::fromLatin1(posterJpeg.toBase64())));
        QTRY_VERIFY(!QFileInfo::exists(decoy));
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
        QVERIFY(QFileInfo::exists(cachedFile));

        // Start in-flight download 742, switch A -> B, cancel while away, and verify B -> A shows -1.0 progress.
        standalone->fetch(742, false);
        QVERIFY(attachmentOf(standalone->messages(), 11, 742).value("progress").toDouble() >= 0.0);
        standalone->openChannel(1, kNews);
        standalone->cancel(742, false);
        standalone->openChannel(1, kGeneral);
        QCOMPARE(attachmentOf(standalone->messages(), 11, 742).value("progress").toDouble(), -1.0);
    }

    void groupMentionInvalidatesWhenMemberRenamesWhileAway() {
        Chat h;
        QVERIFY(h.openChat());

        auto carol = user(8, "carol", 1, "Carol");
        h.session->users()->cache().offer(carol);

        handlers::PrivateConversation group1;
        group1.id = handlers::ConversationId{10};
        group1.user_ids = {handlers::UserId{42}, handlers::UserId{7}};
        group1.name = "Group One";
        group1.version = 1;

        handlers::PrivateConversation group2;
        group2.id = handlers::ConversationId{11};
        group2.user_ids = {handlers::UserId{42}, handlers::UserId{8}};
        group2.name = "Group Two";
        group2.version = 1;

        handlers::Message mentionMsg{
            .id = handlers::MessageId{301},
            .author_id = handlers::UserId{42},
            .content = "hello @robert",
            .created_at = stamp(0, 9, 0),
            .edited_at = std::nullopt,
            .attachments = {},
            .server_id = std::nullopt,
            .channel_id = std::nullopt,
            .recipient_id = std::nullopt,
            .conversation_id = handlers::ConversationId{10},
        };
        handlers::Message otherMsg{
            .id = handlers::MessageId{302},
            .author_id = handlers::UserId{8},
            .content = "hi from group two",
            .created_at = stamp(0, 9, 1),
            .edited_at = std::nullopt,
            .attachments = {},
            .server_id = std::nullopt,
            .channel_id = std::nullopt,
            .recipient_id = std::nullopt,
            .conversation_id = handlers::ConversationId{11},
        };
        h.page(QStringLiteral("/users/me/conversations/10/messages/history"), {mentionMsg}, false);
        h.page(QStringLiteral("/users/me/conversations/11/messages/history"), {otherMsg}, false);
        h.messages()->core().groups({group1, group2});

        h.messages()->openGroup(10);
        QTRY_COMPARE(h.rows()->count(), 1);
        QVERIFY(!rowOf(h.rows(), 301LL).value("html").toString().contains(QStringLiteral("href=\"user:7\"")));

        // Switch to Group 2 so Group 1 is inactive, then rename Bob's username to "robert" while away.
        h.messages()->openGroup(11);
        QTRY_COMPARE(h.rows()->count(), 1);
        QCOMPARE(h.rows()->get(0).value("id").toLongLong(), 302);

        h.session->users()->cache().offer(user(7, "robert", 2, "Robert"));

        // Switch back Group 2 -> Group 1: cached @mention row must be invalidated and link user:7.
        h.messages()->openGroup(10);
        QCOMPARE(h.rows()->count(), 1);
        const QString html = rowOf(h.rows(), 301LL).value("html").toString();
        QVERIFY(html.contains(QStringLiteral("href=\"user:7\"")));
        QVERIFY(html.contains(QStringLiteral("@robert")));
    }
};

QTEST_MAIN(TestMessages)
#include "test_messages.moc"
