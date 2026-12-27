#include "api/ApiClient.h"
#include "api/directory/directory.hpp"
#include "api/gen/schemas.hpp"
#include "api/gen_support.hpp"
#include "api/messages/messages.hpp"
#include "api/messages/text.hpp"
#include "api/presence/rooms.hpp"
#include "data/AttachmentCache.h"
#include "data/ChatFeedModel.h"
#include "data/DirectoryMembers.h"
#include "data/MessageTimeline.h"
#include "data/RecordModel.h"
#include "data/UserDirectory.h"
#include "support/api_fixtures.hpp"
#include "support/bench_harness.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>

#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

DRISCORD_BENCH_INSTALL_MALLOC_HOOKS()

namespace {
    using driscord_bench::print;
    using driscord_bench::run;

    constexpr std::string_view kSuite = "client_data";

    handlers::ServerRole makeRole(std::int64_t id, std::string name, std::string color, int position) {
        return handlers::ServerRole{
            .id = handlers::RoleId{id},
            .server_id = handlers::ServerId{1},
            .name = std::move(name),
            .color = driscord::api::Nullable<std::string>{std::move(color)},
            .position = position,
            .hoist = false,
            .permissions = {},
            .is_everyone = false,
        };
    }

    handlers::Message makeRichMessage(std::int64_t id, std::int64_t author, std::string content, bool withAttachment) {
        handlers::Message msg{
            .id = handlers::MessageId{id},
            .author_id = handlers::UserId{author},
            .content = std::move(content),
            .created_at = "2026-12-27T06:00:00Z",
            .edited_at = std::nullopt,
            .attachments = {},
            .server_id = handlers::ServerId{1},
            .channel_id = handlers::ChannelId{10},
            .recipient_id = std::nullopt,
        };
        if (withAttachment) {
            msg.attachments.push_back(handlers::Attachment{
                .id = handlers::AttachmentId{id * 10 + 1},
                .kind = handlers::AttachmentKind::Image,
                .filename = "screenshot_" + std::to_string(id) + ".png",
                .size = 245760,
                .width = 1920,
                .height = 1080,
                .title = std::nullopt,
                .artist = std::nullopt,
            });
        }
        return msg;
    }

    void benchJsonDecode(int rounds) {
        std::vector<handlers::User> users;
        users.reserve(1000);
        for (int i = 0; i < 1000; ++i) users.push_back(test_support::user(i + 1, "member-" + std::to_string(i + 1)));
        const auto server = test_support::server(1,
                                                 "Large server",
                                                 handlers::Role::Member,
                                                 {test_support::channel(10, "General")},
                                                 std::move(users));
        const driscord::api::Reply serverReply{.status = 200, .body = driscord::api::write(server)};
        volatile size_t sink = 0;
        print(kSuite, "json_decode.server_1000_members", run(10, 50, rounds, [&](int) {
                  auto decoded = driscord::api::read<handlers::Server>(serverReply);
                  if (decoded)
                      sink += decoded->members.size();
              }));

        std::vector<handlers::Message> messages;
        messages.reserve(200);
        for (int i = 0; i < 200; ++i)
            messages.push_back(test_support::channel_message(i + 1, i % 1000 + 1, std::string(256, 'x')));
        const driscord::api::Reply historyReply{.status = 200, .body = driscord::api::write(messages)};
        print(kSuite, "json_decode.history_200_messages", run(10, 100, rounds, [&](int) {
                  auto decoded = driscord::api::read<std::vector<handlers::Message>>(historyReply);
                  if (decoded)
                      sink += decoded->size();
              }));
    }

    void benchMessagesToHtml(int rounds) {
        std::vector<handlers::User> users;
        users.reserve(500);
        for (int i = 0; i < 500; ++i) users.push_back(test_support::user(i + 1, "member_" + std::to_string(i + 1)));

        std::vector<handlers::ServerRole> roles;
        roles.reserve(50);
        for (int i = 0; i < 50; ++i) roles.push_back(makeRole(i + 1, "role_" + std::to_string(i + 1), "#5865F2", i));

        std::vector<std::string> plainMsgs;
        std::vector<std::string> richMsgs;
        plainMsgs.reserve(500);
        richMsgs.reserve(500);
        for (int i = 0; i < 500; ++i) {
            plainMsgs.push_back("This is a typical plain text chat message number " + std::to_string(i) +
                                " discussing latency, rendering, and frame pacing across devices without markup.");
            richMsgs.push_back("Hey @member_" + std::to_string((i % 500) + 1) + " and @role_" +
                               std::to_string((i % 50) + 1) +
                               " check https://driscord.org/docs/perf and let us ship it! \xF0\x9F\x9A\x80");
        }

        volatile size_t sink = 0;
        print(kSuite, "chat.to_html_plain_500msgs", run(2, 10, rounds, [&](int) {
                  size_t acc = 0;
                  for (const auto& m : plainMsgs) acc += driscord::messages::to_html(m, users, roles).size();
                  sink += acc;
              }));

        print(kSuite, "chat.to_html_mentions_emoji_500msgs", run(2, 10, rounds, [&](int) {
                  size_t acc = 0;
                  for (const auto& m : richMsgs) acc += driscord::messages::to_html(m, users, roles).size();
                  sink += acc;
              }));
    }

    void benchDirectoryMembers(int rounds) {
        QNetworkAccessManager network;
        ApiClient apiClient(&network);
        UserDirectory userDirectory(&apiClient, QStringLiteral("https://api.test"));
        driscord::presence::Rooms rooms([] {});
        driscord::directory::Directory::Listener dirListener{
            .servers = [] {},
            .channels = [] {},
            .selection = [](bool) {},
            .users = [] {},
            .notice = [](driscord::directory::Problem) {},
            .subscribe = [](std::optional<handlers::ServerId>) {},
        };
        driscord::directory::Directory core(handlers::UserId{1},
                                            handlers::RestApi(apiClient),
                                            userDirectory.cache(),
                                            std::move(dirListener));

        std::vector<handlers::User> users;
        users.reserve(1000);
        std::vector<handlers::UserPresence> initialPresence;
        initialPresence.reserve(1000);
        for (int i = 0; i < 1000; ++i) {
            users.push_back(test_support::user(i + 1, "member_" + std::to_string(i + 1)));
            initialPresence.push_back(handlers::UserPresence{
                .user_id = handlers::UserId{i + 1},
                .status = (i % 3 == 0) ? handlers::UserStatus::Online : handlers::UserStatus::Offline,
            });
        }
        auto server = test_support::server(1,
                                           "Large Server",
                                           handlers::Role::Member,
                                           {test_support::channel(10, "General")},
                                           std::move(users));
        std::vector<handlers::ServerRole> roles;
        roles.reserve(20);
        for (int i = 0; i < 20; ++i) roles.push_back(makeRole(i + 1, "Role " + std::to_string(i + 1), "#3BA55D", i));
        server.roles = std::move(roles);

        userDirectory.cache().replace_presence(initialPresence, true);
        core.received(server);
        core.select_server(handlers::ServerId{1});

        DirectoryMembers members(&userDirectory, handlers::UserId{1}, &rooms);
        members.refresh(core, false);

        print(kSuite, "roster.directory_members_refresh_1000", run(3, 15, rounds, [&](int iter) {
                  userDirectory.cache().presence(handlers::UserPresence{
                      .user_id = handlers::UserId{(iter % 1000) + 1},
                      .status = (iter % 2 == 0) ? handlers::UserStatus::Online : handlers::UserStatus::Offline,
                  });
                  members.refresh(core, false);
              }));
    }

    void benchChatFeed(int rounds) {
        RecordModel conversations(
            {"id", "groupId", "savedMessages", "displayName", "avatarUrl", "unread", "lastMessageId"});
        RecordModel servers({"id", "name", "avatarUrl"});
        QVariantList convRows;
        QVariantList srvRows;
        QVariantMap previews;
        QVariantMap unread;

        for (int i = 0; i < 60; ++i) {
            convRows.push_back(QVariantMap{
                {"id", i + 1},
                {"groupId", -1},
                {"savedMessages", i == 0},
                {"displayName", QStringLiteral("User %1").arg(i + 1)},
                {"avatarUrl", QString()},
                {"unread", (i % 4) != 0},
                {"lastMessageId", static_cast<qlonglong>(10000 - i * 17)},
            });
        }
        for (int i = 0; i < 40; ++i) {
            srvRows.push_back(QVariantMap{
                {"id", i + 1},
                {"name", QStringLiteral("Server %1").arg(i + 1)},
                {"avatarUrl", QString()},
            });
            previews.insert(QString::number(i + 1),
                            QVariantMap{
                                {"preview", QStringLiteral("Latest message in server %1").arg(i + 1)},
                                {"author", QStringLiteral("Author %1").arg(i + 1)},
                                {"timestamp", QStringLiteral("06:%1").arg(i % 60, 2, 10, QLatin1Char('0'))},
                                {"lastMessageId", static_cast<qlonglong>(9000 - i * 23)},
                            });
            unread.insert(QString::number(i + 1), (i % 3) != 0);
        }

        conversations.setRecords(convRows);
        servers.setRecords(srvRows);

        ChatFeedModel feed;
        feed.setConversations(&conversations);
        feed.setServers(&servers);
        feed.setServerPreviews(previews);
        feed.setUnreadServers(unread);
        QCoreApplication::processEvents();

        print(kSuite, "feed.chat_feed_refresh_100", run(3, 25, rounds, [&](int iter) {
                  unread.insert(QString::number((iter % 40) + 1), (iter % 9) + 1);
                  feed.setUnreadServers(unread);
                  QCoreApplication::processEvents();
              }));
    }

    void benchMessageTimeline(int rounds) {
        QTemporaryDir tempDir;
        AttachmentCache cache(tempDir.path(), 64 * 1024 * 1024, {}, {});
        QNetworkAccessManager network;
        ApiClient apiClient(&network);

        std::vector<handlers::User> users;
        users.reserve(500);
        for (int i = 0; i < 500; ++i) users.push_back(test_support::user(i + 1, "member_" + std::to_string(i + 1)));

        std::vector<handlers::ServerRole> roles;
        roles.reserve(25);
        for (int i = 0; i < 25; ++i) roles.push_back(makeRole(i + 1, "role_" + std::to_string(i + 1), "#EB459E", i));

        driscord::messages::Messages::Ports ports{};
        ports.now = [] { return std::chrono::steady_clock::now(); };
        ports.wake = [](driscord::messages::Messages::Clock::time_point, std::function<void()>) {};
        ports.cache_path = [](handlers::AttachmentId, bool) { return std::string{}; };
        ports.cached = [](const std::string&) { return false; };
        ports.gif_cache_path = [](handlers::GifId, bool) { return std::string{}; };
        driscord::messages::Messages::Listener msgListener{
            .conversation = [] {},
            .composer = [] {},
            .sent = [] {},
            .queued = [] {},
            .send_failed = [](driscord::messages::Messages::Problem) {},
            .directs = [] {},
            .reads = [] {},
            .blocks = [] {},
            .file = [](handlers::AttachmentId, bool) {},
            .gifs = [] {},
            .gif_file = [](handlers::GifId, bool) {},
            .gif_upload = [] {},
            .notice = [](driscord::messages::Messages::Problem) {},
            .incoming = [](const handlers::Message&) {},
            .discovery = [] {},
            .typing = [] {},
            .jumped = [](handlers::MessageId) {},
            .group_opened = [](handlers::ConversationId) {},
            .group_removed = [](handlers::ConversationId) {},
            .group_history = [] {},
            .forwarding = [] {},
            .forwarded = [] {},
        };
        driscord::messages::Messages core(handlers::UserId{1},
                                          handlers::RestApi(apiClient),
                                          std::move(ports),
                                          std::move(msgListener));

        core.open_channel(handlers::ServerId{1}, handlers::ChannelId{10});
        for (int i = 1; i <= 300; ++i) {
            std::string body = "Message #" + std::to_string(i) + " from @member_" + std::to_string((i % 500) + 1) +
                               " checking rendering performance.";
            core.received(makeRichMessage(i, (i % 500) + 1, std::move(body), (i % 5) == 0));
        }

        QObject owner;
        MessageTimeline timeline(
            handlers::UserId{1},
            &cache,
            [](handlers::UserId id) {
                return QVariantMap{
                    {"id", static_cast<qlonglong>(id.value)},
                    {"username", QStringLiteral("member_%1").arg(id.value)},
                    {"displayName", QStringLiteral("Member %1").arg(id.value)},
                    {"avatarUrl", QString()},
                };
            },
            [&users]() { return users; },
            [&roles]() { return std::span<const handlers::ServerRole>(roles); },
            []() { return std::pair{true, true}; },
            []() { return std::string("https://api.test"); },
            &owner);

        print(kSuite, "timeline.cold_300msgs_60att", run(2, 10, rounds, [&](int) {
                  timeline.clearCache();
                  timeline.refresh(core);
              }));

        // Slide the window by one row so every refresh inserts a new message.
        std::int64_t newest = 300;
        const auto result = run(3, 25, rounds, [&](int) {
            const auto id = ++newest;
            core.received(makeRichMessage(id, id % 500 + 1, "Live message #" + std::to_string(id), id % 5 == 0));
            core.deleted(handlers::MessageId{id - 300});
            timeline.refresh(core);
        });
        if (core.messages().size() != 300 || timeline.model()->count() != 300 || timeline.indexOfId(newest) != 0 ||
            timeline.model()->get(0).value("text").toString() != QStringLiteral("Live message #%1").arg(newest))
            qFatal("Expected the latest incoming message in a 300-row timeline");
        print(kSuite, "timeline.incremental_1msg_in_300", result);
    }
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 7;

    benchJsonDecode(rounds);
    benchMessagesToHtml(rounds);
    benchDirectoryMembers(rounds);
    benchChatFeed(rounds);
    benchMessageTimeline(rounds);
    return 0;
}
