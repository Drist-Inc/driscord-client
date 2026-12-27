#include "api/ApiClient.h"
#include "api/support/api_fixtures.hpp"
#include "data/DirectoryMembers.h"
#include "data/UserDirectory.h"

#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <QTest>
#include <QTranslator>

namespace {
    using test_support::user;

    struct Roster {
        QNetworkAccessManager network;
        ApiClient api{&network};
        UserDirectory users{&api, QStringLiteral("https://api.example.test")};
        driscord::presence::Rooms rooms{[] {}};
        DirectoryMembers::Core core{handlers::UserId{1},
                                    handlers::RestApi(api),
                                    users.cache(),
                                    {.servers = [] {},
                                     .channels = [] {},
                                     .selection = [](bool) {},
                                     .users = [] {},
                                     .notice = [](driscord::directory::Problem) {},
                                     .subscribe = [](std::optional<handlers::ServerId>) {}}};
        DirectoryMembers members{&users, handlers::UserId{1}, &rooms};

        void show(std::vector<handlers::User> roster) {
            core.received(test_support::server(1, "Server", handlers::Role::Member, {}, std::move(roster)));
            core.select_server(handlers::ServerId{1});
            refresh();
        }

        void refresh() { members.refresh(core, false); }

        // Cached rows retain the same implicitly shared map across refreshes.
        QVariantMap row(int index = 0) const { return members.members().value(index).toMap(); }
    };

    class SectionTranslator final : public QTranslator {
    public:
        bool isEmpty() const override { return false; }
        QString translate(const char* context, const char* source, const char*, int) const override {
            if (qstrcmp(context, "Directory") == 0 && qstrcmp(source, "Members") == 0)
                return QStringLiteral("Mitglieder");
            if (qstrcmp(context, "Directory") == 0 && qstrcmp(source, "Space voice chat") == 0)
                return QStringLiteral("Sprachchat im Space");
            return {};
        }
    };
} // namespace

class TestDirectoryMembers final : public QObject {
    Q_OBJECT

private slots:
    void voiceRowsStaySharedUntilTheirActivityOrChannelChanges() {
        Roster roster;
        const auto alice = user(2, "alice");
        roster.show({alice});
        const auto idle = roster.row();
        QVERIFY(!idle.value("inVoice").toBool());
        QVERIFY(idle.value("channelName").toString().isEmpty());
        auto room = test_support::room(42, {alice});
        room.server_id = handlers::ServerId{1};
        QVERIFY(!roster.core.channel(room.channel_id));
        roster.rooms.update(room);
        roster.refresh();
        QCOMPARE(roster.members.voiceMemberCount(), 1);
        const auto speaking = roster.row();
        QVERIFY(speaking.value("inVoice").toBool());
        QCOMPARE(speaking.value("channelId").toInt(), -1);
        QCOMPARE(speaking.value("channelName").toString(), QStringLiteral("Space voice chat"));
        ++room.elapsed_ms;
        roster.rooms.update(room);
        roster.refresh();
        QVERIFY(roster.row().isSharedWith(speaking));

        SectionTranslator translator;
        QVERIFY(QCoreApplication::installTranslator(&translator));
        roster.refresh();
        QCOMPARE(roster.row().value("channelName").toString(), QStringLiteral("Sprachchat im Space"));
        QVERIFY(QCoreApplication::removeTranslator(&translator));
        roster.refresh();
        QCOMPARE(roster.row().value("channelName").toString(), QStringLiteral("Space voice chat"));

        room.peers.front().publishing = {handlers::ConnectionId::Screen};
        roster.rooms.update(room);
        roster.refresh();
        const auto streaming = roster.row();
        QVERIFY(streaming.value("activity").toMap().value("streaming").toBool());
        QVERIFY(!streaming.value("activity").toMap().value("watching").toBool());
        room.peers.front().watching = true;
        roster.rooms.update(room);
        roster.refresh();
        QVERIFY(roster.row().value("activity").toMap().value("watching").toBool());

        room.channel_id = handlers::ChannelId{43};
        roster.rooms.replace({room});
        roster.refresh();
        QCOMPARE(roster.row().value("channelId").toInt(), -1);
        QCOMPARE(roster.row().value("activity").toMap().value("voiceChannelId").toInt(), 43);
        auto server =
            test_support::server(1, "Server", handlers::Role::Member, {test_support::channel(43, "Lobby")}, {alice}, 2);
        roster.core.received(server);
        roster.refresh();
        const auto lobby = roster.row();
        QCOMPARE(lobby.value("channelId").toInt(), 43);
        QCOMPARE(lobby.value("channelName").toString(), QStringLiteral("Lobby"));
        roster.refresh();
        QVERIFY(roster.row().isSharedWith(lobby));
        server.channels.front().name = "Studio";
        ++server.version;
        roster.core.received(server);
        roster.refresh();
        QCOMPARE(roster.row().value("channelName").toString(), QStringLiteral("Studio"));

        roster.rooms.replace({});
        roster.refresh();
        QCOMPARE(roster.members.voiceMemberCount(), 0);
        const auto left = roster.row();
        QCOMPARE(left, idle);
        QVERIFY(!left.isSharedWith(idle));
        roster.refresh();
        QVERIFY(roster.row().isSharedWith(left));
    }

    void liveProfileOverridesRestoredDocumentAndReordersMembers() {
        Roster roster;
        const auto stale = user(2, "alice", 9, "Zoe");
        QVERIFY(roster.core.restore_servers({test_support::summary(1, "Server")}));
        QVERIFY(roster.core.restore_server(
            test_support::server(1, "Server", handlers::Role::Member, {}, {stale, user(3, "bob")})));
        roster.core.select_server(handlers::ServerId{1});
        roster.refresh();
        QCOMPARE(roster.row(1).value("displayName").toString(), QStringLiteral("Zoe"));
        QVERIFY(roster.users.cache().offer(user(2, "alice", 1, "Alice")));
        roster.refresh();
        QVERIFY(roster.core.document());
        QCOMPARE(roster.core.document()->members.size(), 2u);
        QVERIFY(roster.core.document()->members.front().user == stale);
        const auto current = roster.row();
        QCOMPARE(current.value("displayName").toString(), QStringLiteral("Alice"));
        QVERIFY(current.value("avatarUrl").toString().endsWith(QStringLiteral("?v=1")));
        roster.refresh();
        QVERIFY(roster.row().isSharedWith(current));
    }

    void fullWidthIdsBreakNameTiesAndKeepSeparateCacheEntries() {
        Roster roster;
        constexpr qint64 high = 1LL << 40;
        roster.show(
            {user(high + 7, "large", 1, "Same"), user(high + 3, "other", 1, "Same"), user(7, "small", 1, "Same")});
        QCOMPARE(roster.members.memberCount(), 3);
        QVERIFY(roster.members.containsMember(7));
        QVERIFY(roster.members.containsMember(high + 7));
        QVERIFY(roster.members.containsMember(high + 3));
        QVERIFY(!roster.members.containsMember(3));
        QCOMPARE(roster.row(0).value("username").toString(), QStringLiteral("small"));
        QCOMPARE(roster.row(1).value("username").toString(), QStringLiteral("other"));
        QCOMPARE(roster.row(2).value("username").toString(), QStringLiteral("large"));
        const auto verifyIds = [&] {
            auto* model = roster.members.model();
            QCOMPARE(model->count(), 3);
            int row = 0;
            for (const qint64 id : {qint64{7}, high + 3, high + 7}) {
                QCOMPARE(roster.row(row).value("id").toLongLong(), id);
                QCOMPARE(model->get(row).value("id").toLongLong(), id);
                QCOMPARE(model->indexOfId(id), row);
                ++row;
            }
            QCOMPARE(model->indexOfId(3), -1);
        };
        verifyIds();
        const auto before = roster.members.members();
        roster.refresh();
        verifyIds();
        for (int i = 0; i < 3; ++i) QVERIFY(roster.row(i).isSharedWith(before.at(i).toMap()));
    }

    void translatedSectionInvalidatesCachedRows() {
        Roster roster;
        roster.show({user(2, "alice")});
        QCOMPARE(roster.row().value("section").toString(), QStringLiteral("Members"));
        SectionTranslator translator;
        QVERIFY(QCoreApplication::installTranslator(&translator));
        roster.refresh();
        QCOMPARE(roster.row().value("section").toString(), QStringLiteral("Mitglieder"));
        QVERIFY(QCoreApplication::removeTranslator(&translator));
        roster.refresh();
        QCOMPARE(roster.row().value("section").toString(), QStringLiteral("Members"));
    }

    void departurePrunesCacheAndPromotesNextHeaderUntilRejoin() {
        Roster roster;
        const auto alice = user(2, "alice");
        const auto bob = user(3, "bob");
        roster.show({alice, bob});
        const auto header = roster.row();
        QVERIFY(header.value("startsSection").toBool());
        QCOMPARE(header.value("sectionCount").toInt(), 2);
        QVERIFY(!roster.row(1).value("startsSection").toBool());
        QCOMPARE(roster.row(1).value("sectionCount").toInt(), 0);

        roster.show({bob});
        QCOMPARE(roster.members.memberCount(), 1);
        QVERIFY(!roster.members.containsMember(2));
        QCOMPARE(roster.row().value("username").toString(), QStringLiteral("bob"));
        QVERIFY(roster.row().value("startsSection").toBool());
        QCOMPARE(roster.row().value("sectionCount").toInt(), 1);

        roster.show({alice, bob});
        QCOMPARE(roster.members.memberCount(), 2);
        QCOMPARE(roster.row(1).value("username").toString(), QStringLiteral("bob"));
        QCOMPARE(roster.row(), header);
        QVERIFY(!roster.row().isSharedWith(header));
        QVERIFY(!roster.row(1).value("startsSection").toBool());
        QCOMPARE(roster.row(1).value("sectionCount").toInt(), 0);
    }
};

QTEST_GUILESS_MAIN(TestDirectoryMembers)
#include "test_directory_members.moc"
