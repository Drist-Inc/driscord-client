#include "api/presence/rooms.hpp"
#include "api_fixtures.hpp"

#include <array>
#include <gtest/gtest.h>

namespace {

    using namespace driscord;
    using test_support::room;
    using test_support::user;

    TEST(PresenceRooms, ServerActivityAggregatesEveryRoomAndPrefersScreenSharing) {
        using Activity = presence::Rooms::Activity;
        std::map<handlers::ServerId, Activity> observed;
        presence::Rooms rooms([&] { observed = rooms.server_activity(); });
        auto voice = room(10, {user(1, "a")});
        voice.server_id = handlers::ServerId{1};
        voice.peers.front().voice = handlers::VoiceMode::Muted;
        voice.peers.front().publishing = {handlers::ConnectionId::Camera};
        auto screen = room(11, {user(2, "b")});
        screen.server_id = handlers::ServerId{1};
        screen.peers.front().publishing = {handlers::ConnectionId::Screen};
        auto other = room(20, {user(3, "c")});
        other.server_id = handlers::ServerId{2};
        rooms.replace({voice, screen, other});
        EXPECT_EQ(observed,
                  (std::map<handlers::ServerId, Activity>{{handlers::ServerId{1}, Activity::Stream},
                                                          {handlers::ServerId{2}, Activity::Voice}}));

        screen.peers.clear();
        rooms.update(screen);
        EXPECT_EQ(observed,
                  (std::map<handlers::ServerId, Activity>{{handlers::ServerId{1}, Activity::Voice},
                                                          {handlers::ServerId{2}, Activity::Voice}}));
        voice.peers.clear();
        rooms.update(voice);
        EXPECT_EQ(observed, (std::map<handlers::ServerId, Activity>{{handlers::ServerId{2}, Activity::Voice}}));
        rooms.replace({});
        EXPECT_TRUE(observed.empty());
        EXPECT_TRUE(rooms.server_activity().empty());
    }

    TEST(PresenceRooms, ServerActivityUsesLocalMembershipOverDelayedGatewayStreams) {
        using Activity = presence::Rooms::Activity;
        presence::Rooms rooms({});
        const handlers::UserId self{1};
        const handlers::ServerId home{1};
        const handlers::ServerId other{2};
        auto gateway = room(10, {user(1, "self"), user(2, "stays")});
        gateway.server_id = home;
        gateway.peers.front().publishing = {handlers::ConnectionId::Screen};
        auto elsewhere = room(20, {user(3, "moved")});
        elsewhere.server_id = other;
        elsewhere.peers.front().publishing = {handlers::ConnectionId::Screen};
        rooms.replace({gateway, elsewhere});
        auto local = room(10, {user(1, "self"), user(3, "moved")});
        local.server_id = home;
        rooms.set_local_room(self, local);
        EXPECT_EQ(rooms.server_activity(), (std::map<handlers::ServerId, Activity>{{home, Activity::Voice}}));

        local.peers.front().publishing = {handlers::ConnectionId::Screen};
        rooms.set_local_room(self, local);
        EXPECT_EQ(rooms.server_activity(), (std::map<handlers::ServerId, Activity>{{home, Activity::Stream}}));
        local.peers.pop_back();
        rooms.set_local_room(self, local);
        rooms.set_local_room(self, std::nullopt);
        EXPECT_EQ(rooms.server_activity(), (std::map<handlers::ServerId, Activity>{{home, Activity::Voice}}))
            << "departed local peers stay suppressed while other gateway peers remain visible";

        auto empty = elsewhere;
        empty.peers.clear();
        rooms.update(empty);
        rooms.update(elsewhere);
        EXPECT_EQ(rooms.server_activity(),
                  (std::map<handlers::ServerId, Activity>{{home, Activity::Voice}, {other, Activity::Stream}}));
    }

    TEST(PresenceRooms, LocalOnlyServerActivityEndsWithTheService) {
        using Activity = presence::Rooms::Activity;
        presence::Rooms rooms({});
        auto local = room(10, {user(1, "self")});
        local.server_id = handlers::ServerId{4};
        rooms.set_local_room(handlers::UserId{1}, local);
        EXPECT_TRUE(rooms.rooms().empty());
        EXPECT_EQ(rooms.server_activity(),
                  (std::map<handlers::ServerId, Activity>{{handlers::ServerId{4}, Activity::Voice}}));
        rooms.end();
        EXPECT_TRUE(rooms.server_activity().empty());
        rooms.replace({local});
        rooms.update(local);
        rooms.set_local_room(handlers::UserId{1}, local);
        EXPECT_TRUE(rooms.server_activity().empty());
    }

    TEST(PresenceRooms, RoomStartsAreSmoothedAndRemovedWithTheirRooms) {
        int64_t now = 1'000'000;
        int changes = 0;
        presence::Rooms rooms(
            [&] {
                ++changes;
                if (rooms.room(handlers::ChannelId{10})) {
                    EXPECT_TRUE(rooms.started_at_ms(handlers::ChannelId{10}));
                }
            },
            [&] { return now; });
        auto report = room(10, {user(1, "a")});
        report.elapsed_ms = 60'000;
        rooms.replace({report});
        EXPECT_EQ(rooms.started_at_ms(report.channel_id), now - 60'000);
        now += 5'000;
        report.elapsed_ms = 66'900;
        rooms.update(report);
        EXPECT_EQ(rooms.started_at_ms(report.channel_id), 940'000);
        report.elapsed_ms = 63'000;
        rooms.update(report);
        EXPECT_EQ(rooms.started_at_ms(report.channel_id), 940'000);
        rooms.update(room(10, {}));
        EXPECT_FALSE(rooms.started_at_ms(report.channel_id));
        report.elapsed_ms = -50;
        rooms.update(report);
        EXPECT_EQ(rooms.started_at_ms(report.channel_id), now);
        rooms.replace({});
        EXPECT_FALSE(rooms.started_at_ms(report.channel_id));
        EXPECT_EQ(changes, 6);
    }

    TEST(PresenceRooms, ReplacingAllPeerSidsKeepsServerAgeUntilTheChannelEmpties) {
        int64_t now = 1'000'000;
        const auto clock = [&] { return now; };
        presence::Rooms observer({}, clock);
        auto current = room(10, {user(1, "a"), user(2, "b")}, 60'000);
        observer.replace({current});
        const auto start = now - current.elapsed_ms;

        now += 4'000;
        current.elapsed_ms += 4'000;
        current.peers[0].id = handlers::PeerId{"new-a"};
        current.peers[1].id = handlers::PeerId{"new-b"};
        observer.update(current);
        presence::Rooms reopened({}, clock);
        reopened.replace({current});
        EXPECT_EQ(observer.started_at_ms(current.channel_id), start);
        EXPECT_EQ(reopened.started_at_ms(current.channel_id), start);

        now += 2'000;
        observer.update(room(10, {}));
        reopened.replace({});
        EXPECT_FALSE(observer.started_at_ms(current.channel_id));
        EXPECT_FALSE(reopened.started_at_ms(current.channel_id));
        auto next = room(10, {user(1, "a")}, 0);
        observer.replace({next});
        reopened.update(next);
        EXPECT_EQ(observer.started_at_ms(next.channel_id), now);
        EXPECT_EQ(reopened.started_at_ms(next.channel_id), now);
    }

    TEST(PresenceRooms, OtherRoomsDoNotChangeWhenOneRoomUpdates) {
        int64_t now = 1'000'000;
        presence::Rooms rooms({}, [&] { return now; });
        auto first = room(10, {user(1, "a")});
        first.elapsed_ms = 60'000;
        auto second = room(11, {user(2, "b")});
        second.elapsed_ms = 30'000;
        rooms.replace({first, second});

        now += 10'000;
        second.elapsed_ms += 10'000;
        second.peers.front().voice = handlers::VoiceMode::Muted;
        rooms.update(second);
        EXPECT_EQ(rooms.started_at_ms(first.channel_id), 940'000);
        EXPECT_EQ(rooms.started_at_ms(second.channel_id), 970'000);
        EXPECT_EQ(presence::format_elapsed(std::chrono::milliseconds(now - *rooms.started_at_ms(first.channel_id))),
                  "00:01:10");

        now += 10'000;
        rooms.update(room(11, {}));
        EXPECT_EQ(rooms.started_at_ms(first.channel_id), 940'000);
        EXPECT_FALSE(rooms.started_at_ms(second.channel_id));

        now += 10'000;
        second.elapsed_ms = 0;
        rooms.update(second);
        EXPECT_EQ(rooms.started_at_ms(first.channel_id), 940'000);
        EXPECT_EQ(rooms.started_at_ms(second.channel_id), now);
    }

    TEST(PresenceRooms, JoiningAnOccupiedRoomCannotMoveItsStartForward) {
        int64_t now = 1'000'000;
        presence::Rooms rooms({}, [&] { return now; });
        auto occupied = room(10, {user(1, "a")}, 60'000);
        rooms.replace({occupied});

        now += 10'000;
        auto joining = room(10, {user(1, "a"), user(2, "b")}, 500);
        rooms.update(joining);
        EXPECT_EQ(rooms.started_at_ms(joining.channel_id), 940'000);
        EXPECT_EQ(presence::format_elapsed(std::chrono::milliseconds(now - *rooms.started_at_ms(joining.channel_id))),
                  "00:01:10");

        now += 10'000;
        auto refreshed = room(10, {user(1, "a"), user(2, "b"), user(3, "c")}, 1'000);
        rooms.replace({refreshed});
        EXPECT_EQ(rooms.started_at_ms(refreshed.channel_id), 940'000);
    }

    TEST(PresenceRooms, FreshSnapshotsAdvanceAllRoomsAndDropMissingStarts) {
        int64_t now = 1'000'000;
        presence::Rooms rooms({}, [&] { return now; });
        auto first = room(10, {user(1, "a")});
        first.elapsed_ms = 60'000;
        auto second = room(11, {user(2, "b")});
        second.elapsed_ms = 30'000;
        rooms.replace({first, second});

        now += 10'000;
        first.elapsed_ms += 10'000;
        second.elapsed_ms += 10'000;
        rooms.replace({first, second});
        EXPECT_EQ(rooms.started_at_ms(first.channel_id), 940'000);
        EXPECT_EQ(rooms.started_at_ms(second.channel_id), 970'000);

        now += 10'000;
        first.elapsed_ms += 10'000;
        rooms.replace({first});
        EXPECT_EQ(rooms.started_at_ms(first.channel_id), 940'000);
        EXPECT_FALSE(rooms.started_at_ms(second.channel_id));
    }

    TEST(PresenceRooms, AuthoritativeNewOccupancyCanResetWithoutAnEmptyFrame) {
        int64_t now = 1'000'000;
        presence::Rooms rooms({}, [&] { return now; });
        auto first = room(10, {user(1, "a")});
        first.elapsed_ms = 60'000;
        rooms.replace({first});

        now += 10'000;
        auto next = room(10, {user(2, "b")});
        next.peers.front().id = handlers::PeerId{"p2"};
        next.elapsed_ms = 500;
        rooms.update(next);
        EXPECT_EQ(rooms.started_at_ms(next.channel_id), now - 500);
    }

    TEST(PresenceRooms, ElapsedTimeIsWholeSecondsWithUnboundedHours) {
        using namespace std::chrono_literals;
        using presence::format_elapsed;
        EXPECT_EQ(format_elapsed(0ms), "00:00:00");
        EXPECT_EQ(format_elapsed(999ms), "00:00:00");
        EXPECT_EQ(format_elapsed(1s), "00:00:01");
        EXPECT_EQ(format_elapsed(59min + 59s + 999ms), "00:59:59");
        EXPECT_EQ(format_elapsed(1h + 2min + 3s + 500ms), "01:02:03");
        EXPECT_EQ(format_elapsed(23h + 59min + 59s), "23:59:59");
        EXPECT_EQ(format_elapsed(-1ms), "00:00:00");
        EXPECT_EQ(format_elapsed(-5s), "00:00:00");
        EXPECT_EQ(format_elapsed(100h + 1min), "100:01:00");
        EXPECT_EQ(format_elapsed(1000h), "1000:00:00");
    }

    TEST(PresenceRooms, ReadyReplacesTheRoomsAndAFrameChangesOne) {
        int changes = 0;
        presence::Rooms rooms([&changes] { ++changes; });
        rooms.replace({room(10, {user(1, "a")}), room(11, {})});
        EXPECT_EQ(changes, 1);
        EXPECT_EQ(rooms.rooms().size(), 1u) << "an empty room is none";
        ASSERT_NE(rooms.room(handlers::ChannelId{10}), nullptr);
        EXPECT_EQ(rooms.room(handlers::ChannelId{11}), nullptr);

        rooms.replace({room(10, {user(1, "a")})});
        EXPECT_EQ(changes, 1) << "nothing changed";

        rooms.update(room(11, {user(2, "b")}));
        EXPECT_EQ(changes, 2);
        rooms.update(room(10, {}));
        EXPECT_EQ(changes, 3);
        EXPECT_EQ(rooms.room(handlers::ChannelId{10}), nullptr);
        rooms.update(room(12, {}));
        EXPECT_EQ(changes, 3) << "an unknown room emptied";

        rooms.end();
        rooms.update(room(13, {user(3, "c")}));
        EXPECT_EQ(rooms.room(handlers::ChannelId{13}), nullptr);
    }

    TEST(PresenceRooms, ConfirmedLocalMembersWinOverDelayedGatewayRooms) {
        presence::Rooms rooms({});
        const std::array channels{handlers::ChannelId{10}, handlers::ChannelId{11}};
        const handlers::UserId self{1};
        const handlers::UserId other{2};
        auto local = room(10, {user(1, "self"), user(2, "other")});
        rooms.set_local_room(self, local);
        ASSERT_TRUE(rooms.member(self, channels));
        EXPECT_EQ(rooms.member(self, channels)->channel_id, handlers::ChannelId{10});
        EXPECT_TRUE(rooms.member(self, channels)->local);
        EXPECT_TRUE(rooms.rooms().empty()) << "local membership does not change gateway room clocks";

        rooms.update(room(11, {user(2, "other")}));
        EXPECT_EQ(rooms.member(other, channels)->channel_id, handlers::ChannelId{10});
        const std::array another_server{handlers::ChannelId{11}};
        EXPECT_FALSE(rooms.member(other, another_server));
        rooms.update(room(10, {user(1, "self")}));
        EXPECT_EQ(rooms.member(other, channels)->channel_id, handlers::ChannelId{10});

        local.peers.pop_back();
        rooms.set_local_room(self, local);
        EXPECT_FALSE(rooms.member(other, channels));
        rooms.set_local_room(self, std::nullopt);
        EXPECT_FALSE(rooms.member(self, channels));
        EXPECT_FALSE(rooms.member(other, channels));
        rooms.replace({room(10, {user(1, "self")}), room(11, {user(2, "other")})});
        EXPECT_FALSE(rooms.member(self, channels));
        EXPECT_FALSE(rooms.member(other, channels));

        rooms.update(room(11, {}));
        rooms.update(room(11, {user(2, "other")}));
        EXPECT_EQ(rooms.member(other, channels)->channel_id, handlers::ChannelId{11});
    }

    TEST(PresenceRooms, ServerMemberLookupIncludesHiddenChannelsAndPreservesLocalPrecedence) {
        presence::Rooms rooms({});
        const handlers::UserId self{1}, other{2};
        const handlers::ServerId home{1}, elsewhere{2};
        auto hidden = room(1201, {user(2, "other")});
        hidden.server_id = home;
        rooms.replace({hidden});
        ASSERT_TRUE(rooms.member_in_server(other, home));
        EXPECT_EQ(rooms.member_in_server(other, home)->channel_id, hidden.channel_id);
        EXPECT_FALSE(rooms.member_in_server(other, elsewhere));

        auto local = room(1202, {user(1, "self"), user(2, "other")});
        local.server_id = elsewhere;
        rooms.set_local_room(self, local);
        EXPECT_FALSE(rooms.member_in_server(other, home));
        ASSERT_TRUE(rooms.member_in_server(other, elsewhere));
        EXPECT_TRUE(rooms.member_in_server(other, elsewhere)->local);
        EXPECT_EQ(rooms.member_in_server(other, elsewhere)->channel_id, local.channel_id);
        local.peers.pop_back();
        rooms.set_local_room(self, local);
        EXPECT_FALSE(rooms.member_in_server(other, home));
        EXPECT_FALSE(rooms.member_in_server(other, elsewhere));
        hidden.peers.clear();
        rooms.update(hidden);
        hidden.peers = room(1201, {user(2, "other")}).peers;
        rooms.update(hidden);
        EXPECT_TRUE(rooms.member_in_server(other, home));
        rooms.end();
        EXPECT_FALSE(rooms.member_in_server(other, home));
    }

    TEST(PresenceRooms, LeavingOnlyMasksOurDepartedMembership) {
        presence::Rooms rooms({});
        const std::array channels{handlers::ChannelId{10}, handlers::ChannelId{11}};
        const handlers::UserId self{1};
        rooms.replace({room(10, {user(1, "self"), user(2, "other")})});
        rooms.set_local_room(self, room(10, {user(1, "self"), user(2, "other")}));
        rooms.set_local_room(self, std::nullopt);
        EXPECT_FALSE(rooms.member(self, channels));
        const auto* listed = rooms.room(handlers::ChannelId{10});
        ASSERT_NE(listed, nullptr);
        EXPECT_FALSE(rooms.shows_listed_member(*listed, self));
        EXPECT_TRUE(rooms.shows_listed_member(*listed, handlers::UserId{2}));
        ASSERT_TRUE(rooms.member(handlers::UserId{2}, channels));
        EXPECT_EQ(rooms.member(handlers::UserId{2}, channels)->channel_id, handlers::ChannelId{10});
        rooms.update(room(11, {user(1, "self")}));
        EXPECT_EQ(rooms.member(self, channels)->channel_id, handlers::ChannelId{11})
            << "another client's membership remains visible";

        rooms.set_local_room(self, room(11, {user(1, "self")}));
        rooms.update(room(10, {user(1, "self"), user(2, "other")}));
        EXPECT_EQ(rooms.member(self, channels)->channel_id, handlers::ChannelId{11});
        rooms.set_local_room(self, std::nullopt);
        EXPECT_FALSE(rooms.member(self, channels));
        rooms.replace({});
        rooms.update(room(10, {user(1, "self")}));
        EXPECT_EQ(rooms.member(self, channels)->channel_id, handlers::ChannelId{10});
    }

    TEST(PresenceRooms, LeavingOrSwitchingBeforeTheSelfRosterArrivesMasksTheOldGatewaySession) {
        const std::array channels{handlers::ChannelId{10}, handlers::ChannelId{11}};
        const handlers::UserId self{1};
        for (const bool remote_roster : std::array{false, true}) {
            SCOPED_TRACE(remote_roster);
            for (const bool switching : std::array{false, true}) {
                SCOPED_TRACE(switching);
                presence::Rooms rooms({});
                rooms.replace({room(10, {user(1, "self")})});
                auto local = room(10, {user(2, "other")});
                if (!remote_roster)
                    local.peers.clear();
                rooms.set_local_room(self, local);
                EXPECT_FALSE(rooms.member(self, channels));
                if (switching)
                    rooms.set_local_room(self, room(11, {}));
                else
                    rooms.set_local_room(self, std::nullopt);
                EXPECT_FALSE(rooms.member(self, channels));
                const auto previous = room(10, {user(1, "self")});
                rooms.update(previous);
                EXPECT_FALSE(rooms.member(self, channels));
                EXPECT_FALSE(rooms.shows_listed_member(previous, self));
            }
        }
    }

    TEST(PresenceRooms, ActivityWhitelistExcludesHiddenSpaceVoiceAndKeepsLocalSuppression) {
        presence::Rooms rooms({});
        auto normal = room(10, {user(1, "self")});
        normal.server_id = handlers::ServerId{1};
        auto space = room(20, {user(2, "other")});
        space.server_id = normal.server_id;
        space.peers.front().publishing = {handlers::ConnectionId::Screen};
        rooms.replace({normal, space});
        const std::array visible{normal.channel_id};
        EXPECT_EQ(rooms.server_activity().at(normal.server_id), presence::Rooms::Activity::Stream);
        EXPECT_EQ(rooms.server_activity(std::span<const handlers::ChannelId>{visible}).at(normal.server_id),
                  presence::Rooms::Activity::Voice);
        rooms.set_local_room(handlers::UserId{1}, normal);
        rooms.set_local_room(handlers::UserId{1}, std::nullopt);
        EXPECT_TRUE(rooms.server_activity(std::span<const handlers::ChannelId>{visible}).empty());
        EXPECT_FALSE(rooms.server_activity().empty());
        EXPECT_TRUE(rooms.server_activity(std::span<const handlers::ChannelId>{}).empty());
    }

    TEST(PresenceRooms, ANewPeerSidCanReplaceADepartedSessionWithoutAnEmptyRoom) {
        presence::Rooms rooms({});
        const std::array channels{handlers::ChannelId{10}};
        const handlers::UserId self{1};
        rooms.replace({room(10, {user(1, "self")})});
        rooms.set_local_room(self, room(10, {user(1, "self")}));
        rooms.set_local_room(self, std::nullopt);
        EXPECT_FALSE(rooms.member(self, channels));
        auto next = room(10, {user(1, "self")});
        next.peers.front().id = handlers::PeerId{"replacement-sid"};
        rooms.update(next);
        EXPECT_TRUE(rooms.shows_listed_member(next, self));
        ASSERT_TRUE(rooms.member(self, channels));
        EXPECT_EQ(rooms.member(self, channels)->peer.id, handlers::PeerId{"replacement-sid"});
        rooms.set_local_room(self, next);
        rooms.set_local_room(self, std::nullopt);
        EXPECT_FALSE(rooms.member(self, channels));
        rooms.member_replaced(self, handlers::ChannelId{10});
        EXPECT_TRUE(rooms.member(self, channels));
    }

} // namespace
