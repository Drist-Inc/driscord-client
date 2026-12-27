#include "storage/EncryptedCache.h"
#include "storage/SessionCache.h"
#include "support/session_harness.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

using test_support::SessionHarness;
using test_support::user;

namespace {
    template<class Match>
    bool readUntil(EncryptedCache& cache, QObject* receiver, const QString& identity, QByteArray& bytes, Match match) {
        for (int attempt = 0; attempt < 150; ++attempt) {
            struct ReadState {
                bool done = false;
                EncryptedCache::ReadResult result;
            };
            auto state = std::make_shared<ReadState>();
            cache.read(EncryptedCache::Kind::Metadata, identity, receiver, [state](auto value) {
                state->result = std::move(value);
                state->done = true;
            });
            if (!QTest::qWaitFor([state] { return state->done; }, 1000))
                return false;
            if (state->result.status == EncryptedCache::Status::Hit && match(state->result.bytes)) {
                bytes = std::move(state->result.bytes);
                return true;
            }
            QTest::qWait(10);
        }
        return false;
    }

    bool readUntilHit(EncryptedCache& cache, QObject* receiver, const QString& identity, QByteArray& bytes) {
        return readUntil(cache, receiver, identity, bytes, [](const QByteArray&) { return true; });
    }

    QString serverMemberName(const Directory* directory, int userId) {
        for (const auto& member : directory->serverMembers()) {
            const auto record = member.toMap();
            if (record.value(QStringLiteral("id")).toInt() == userId)
                return record.value(QStringLiteral("displayName")).toString();
        }
        return {};
    }
} // namespace

class TestSessionCache : public QObject {
    Q_OBJECT

private slots:
    void revertingBeforeWriteCompletionRestoresOriginalBytes_data() {
        QTest::addColumn<QString>("identity");
        QTest::newRow("catalogue") << QStringLiteral("catalogue");
        QTest::newRow("conversation") << QStringLiteral("chat/channel/1/12");
    }

    void revertingBeforeWriteCompletionRestoresOriginalBytes() {
        QFETCH(QString, identity);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        EncryptedCache encrypted(directory.path());
        QVERIFY(encrypted.activate(QStringLiteral("test-account"), QByteArray(32, 'k')));
        SessionHarness source;
        const bool catalogue = identity == QStringLiteral("catalogue");
        if (!catalogue)
            source.documents[1].channels.push_back(test_support::channel(12, "general", handlers::ChannelKind::Text));
        QVERIFY(source.ready());
        auto& messages = source.session->messages()->core();
        if (!catalogue) {
            messages.open_channel(handlers::ServerId{1}, handlers::ChannelId{12});
            QTRY_COMPARE(messages.history(), driscord::messages::Messages::History::Idle);
        }
        const auto setSnapshot = [&](int version) {
            if (catalogue) {
                handlers::DirectConversation direct;
                direct.user_id = handlers::UserId{7};
                direct.last_message_id = version;
                direct.last_read_id = 1;
                messages.directs({direct});
            } else {
                messages.received({.id = handlers::MessageId{1},
                                   .author_id = handlers::UserId{42},
                                   .content = std::to_string(version),
                                   .created_at = "2026-11-12T00:00:00Z",
                                   .attachments = {},
                                   .server_id = handlers::ServerId{1},
                                   .channel_id = handlers::ChannelId{12}});
            }
        };
        setSnapshot(1);
        SessionCache save(source.session.get(), &encrypted);
        save.start();
        QByteArray server;
        QVERIFY(readUntilHit(encrypted, this, QStringLiteral("server/1"), server));
        QByteArray original;
        QVERIFY(readUntilHit(encrypted, this, identity, original));

        // Supersede the replacement after it reaches disk, before its queued completion records the hash.
        struct BeforeCompletion : QObject {
            std::function<void()> revert;
            bool eventFilter(QObject* receiver, QEvent* event) override {
                if (event->type() == QEvent::MetaCall) {
                    receiver->removeEventFilter(this);
                    revert();
                }
                return false;
            }
        } completion;
        QByteArray replacement;
        completion.revert = [&] {
            encrypted.read(EncryptedCache::Kind::Metadata, identity, &completion, [&](auto result) {
                replacement = std::move(result.bytes);
            });
            setSnapshot(1);
            save.flush();
        };
        save.installEventFilter(&completion);
        setSnapshot(2);
        save.flush();
        QTRY_VERIFY(!replacement.isEmpty());
        QVERIFY(replacement != original);
        QByteArray restored;
        QVERIFY(readUntil(encrypted, this, identity, restored, [&](const auto& bytes) { return bytes == original; }));
    }

    void restoresCachedServerBeforeLoginAndReplacesItWithTheLiveVersion() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());

        EncryptedCache encrypted(directory.filePath(QStringLiteral("cache")));
        QVERIFY(encrypted.activate(QStringLiteral("test-account"), QByteArray(32, 'k')));

        SessionHarness source;
        auto sourceServer = source.documents.value(1);
        sourceServer.channels.push_back(test_support::channel(12, "general", handlers::ChannelKind::Text));
        source.documents.insert(1, sourceServer);
        QVERIFY(source.ready());

        SessionCache save(source.session.get(), &encrypted);
        save.start();

        auto& sourceMessages = source.session->messages()->core();
        handlers::DirectConversation direct;
        direct.user_id = handlers::UserId{7};
        direct.last_message_id = 1;
        direct.last_read_id = 1;
        sourceMessages.directs({direct});
        sourceMessages.open_channel(handlers::ServerId{1}, handlers::ChannelId{12});
        QTRY_COMPARE_WITH_TIMEOUT(sourceMessages.history(),
                                  driscord::messages::Messages::History::Idle,
                                  test_support::kHarnessWaitMs);
        QVERIFY(sourceMessages.messages().empty());
        save.flush();

        QByteArray catalogue;
        QByteArray server;
        QByteArray emptyConversation;
        QVERIFY(readUntilHit(encrypted, this, QStringLiteral("catalogue"), catalogue));
        QVERIFY(readUntilHit(encrypted, this, QStringLiteral("server/1"), server));
        QVERIFY(readUntilHit(encrypted, this, QStringLiteral("chat/channel/1/12"), emptyConversation));
        QVERIFY(catalogue.contains("Home"));
        QVERIFY(server.contains("Home"));
        const auto savedCatalogue = QJsonDocument::fromJson(catalogue).object();
        QCOMPARE(savedCatalogue.value("selected_server").toInt(), 1);
        auto emptyPage = QJsonDocument::fromJson(emptyConversation).object().value("page").toObject();
        QVERIFY(emptyPage.contains("messages"));
        QVERIFY(emptyPage.value("messages").toArray().isEmpty());

        for (std::int64_t id = 1; id <= 205; ++id) {
            handlers::Message message{.id = handlers::MessageId{id},
                                      .author_id = handlers::UserId{42},
                                      .content = std::to_string(id),
                                      .created_at = "2026-11-12T00:00:00Z",
                                      .attachments = {},
                                      .server_id = handlers::ServerId{1},
                                      .channel_id = handlers::ChannelId{12}};
            sourceMessages.received(message);
        }
        QCOMPARE(sourceMessages.messages().size(), 205U);
        save.flush();
        QByteArray conversation;
        QVERIFY(readUntil(encrypted, this, QStringLiteral("chat/channel/1/12"), conversation, [](const auto& bytes) {
            const auto page = QJsonDocument::fromJson(bytes).object().value("page").toObject();
            return page.value("messages").toArray().size() == 200;
        }));
        const auto savedPage = QJsonDocument::fromJson(conversation).object().value("page").toObject();
        const auto savedMessages = savedPage.value("messages").toArray();
        QCOMPARE(savedMessages.size(), 200);
        QCOMPARE(savedMessages.first().toObject().value("id").toInt(), 205);
        QCOMPARE(savedMessages.last().toObject().value("id").toInt(), 6);
        QVERIFY(savedPage.value("has_more").toBool());

        SessionHarness restored;
        restored.replyDelayMs = 2000;
        auto updated = restored.documents.value(1);
        updated.name = "Remote Home";
        ++updated.version;
        restored.documents.insert(1, updated);
        restored.refreshResponse = test_support::tokenResponse();
        session_storage::save(test_support::storedSession("refresh-before-cache"));
        restored.auth.tryRestoreSession();
        QTRY_COMPARE_WITH_TIMEOUT(restored.auth.restoringUserId(), 42, test_support::kHarnessWaitMs);

        restored.startSession();
        QObject::connect(&restored.auth, &AuthManager::authChanged, restored.session.get(), &Session::promote);
        QSignalSpy hydratedPlace(restored.session->messages(), &Messages::placeChanged);
        SessionCache replay(restored.session.get(), &encrypted);
        replay.start();

        QTRY_COMPARE_WITH_TIMEOUT(restored.directory()->selectedServerId(), 1, test_support::kHarnessWaitMs);
        QTRY_COMPARE_WITH_TIMEOUT(restored.directory()->voiceChannels().size(), 2, test_support::kHarnessWaitMs);
        QCOMPARE(restored.directory()->selectedServerName(), QStringLiteral("Home"));
        QVERIFY(restored.session->restoring());
        QVERIFY(hydratedPlace.count() > 0);

        QTRY_VERIFY_WITH_TIMEOUT(restored.auth.loggedIn(), test_support::kHarnessWaitMs);
        QTRY_COMPARE_WITH_TIMEOUT(restored.directory()->selectedServerName(),
                                  QStringLiteral("Remote Home"),
                                  test_support::kHarnessWaitMs);
        QTRY_VERIFY_WITH_TIMEOUT(restored.directory()->core().document() &&
                                     restored.directory()->core().document()->version == updated.version,
                                 test_support::kHarnessWaitMs);
        QVERIFY(std::ranges::any_of(restored.http.requests(), [](const auto& request) {
            return request.method == "GET" && request.path == "/servers/1";
        }));
    }

    void lateCachedProfileDoesNotReplaceTheLiveProfile() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());

        EncryptedCache encrypted(directory.filePath(QStringLiteral("cache")));
        QVERIFY(encrypted.activate(QStringLiteral("test-account"), QByteArray(32, 'k')));

        SessionHarness source;
        QVERIFY(source.ready());
        handlers::DirectConversation direct;
        direct.user_id = handlers::UserId{7};
        direct.last_message_id = 1;
        direct.last_read_id = 1;
        source.session->messages()->core().directs({direct});
        SessionCache save(source.session.get(), &encrypted);
        save.start();
        save.flush();
        QByteArray catalogue;
        QVERIFY(readUntilHit(encrypted, this, QStringLiteral("catalogue"), catalogue));
        const auto users = QJsonDocument::fromJson(catalogue).object().value("users").toArray();
        QVERIFY(std::ranges::any_of(users, [](const auto& item) {
            const auto user = item.toObject();
            return user.value("id").toInt() == 7 && user.value("display_name").toString() == "Bob B";
        }));

        SessionHarness live;
        auto current = live.documents.value(1);
        current.members[1].user = user(7, "bob", 2, "Fresh Bob");
        ++current.version;
        live.documents.insert(1, current);
        QVERIFY(live.ready());
        QCOMPARE(serverMemberName(live.directory(), 7), QStringLiteral("Fresh Bob"));

        QSignalSpy selection(live.directory(), &Directory::selectionChanged);
        SessionCache restore(live.session.get(), &encrypted);
        restore.start();
        QByteArray refreshedServer;
        QVERIFY(readUntil(encrypted, this, QStringLiteral("server/1"), refreshedServer, [](const auto& bytes) {
            return bytes.contains("Fresh Bob");
        }));
        QCOMPARE(selection.count(), 0);
        QCOMPARE(serverMemberName(live.directory(), 7), QStringLiteral("Fresh Bob"));
    }

    void removingAGroupRemovesItsCachedHistoryAndRecentIndexEntry() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());

        EncryptedCache encrypted(directory.filePath(QStringLiteral("cache")));
        QVERIFY(encrypted.activate(QStringLiteral("test-account"), QByteArray(32, 'k')));

        SessionHarness source;
        QVERIFY(source.ready());
        handlers::PrivateConversation group;
        group.id = handlers::ConversationId{9};
        group.user_ids = {handlers::UserId{42}, handlers::UserId{7}};
        group.name = "Friends";
        group.version = 1;
        source.http.setHandler([&source, group](const test_support::HttpRequest& request) {
            if (request.method == "GET" && request.path == "/users/me/conversations/9")
                return test_support::HttpResponse{.body = QByteArray::fromStdString(driscord::api::write(group))};
            return source.respond(request);
        });
        auto& messages = source.session->messages()->core();
        messages.groups({group});

        SessionCache save(source.session.get(), &encrypted);
        save.start();
        messages.open_group(group.id);
        QTRY_COMPARE_WITH_TIMEOUT(messages.history(),
                                  driscord::messages::Messages::History::Idle,
                                  test_support::kHarnessWaitMs);
        save.flush();

        QByteArray cachedConversation;
        QVERIFY(readUntilHit(encrypted, this, QStringLiteral("chat/group/9"), cachedConversation));
        QByteArray initialCatalogueBytes;
        QVERIFY(readUntilHit(encrypted, this, QStringLiteral("catalogue"), initialCatalogueBytes));
        const auto initialCatalogue = QJsonDocument::fromJson(initialCatalogueBytes).object();
        QCOMPARE(initialCatalogue.value("recent").toArray().size(), 1);

        messages.forget_group(group.id, 2);

        QByteArray catalogue;
        QVERIFY(readUntil(encrypted, this, QStringLiteral("catalogue"), catalogue, [](const auto& bytes) {
            return QJsonDocument::fromJson(bytes).object().value("recent").toArray().isEmpty();
        }));

        auto status = std::make_shared<std::optional<EncryptedCache::Status>>();
        encrypted.read(EncryptedCache::Kind::Metadata, QStringLiteral("chat/group/9"), this, [status](auto result) {
            *status = result.status;
        });
        QTRY_VERIFY(status->has_value());
        QCOMPARE(**status, EncryptedCache::Status::Miss);
    }
};

QTEST_MAIN(TestSessionCache)
#include "test_session_cache.moc"
