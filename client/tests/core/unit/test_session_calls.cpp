#include "call/peer_sound.hpp"
#include "call/policy/session_calls.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace {

    using namespace driscord::call;

    struct Place {
        handlers::ServerId server;
        handlers::ChannelId channel;
        bool operator==(const Place&) const = default;
    };

    const Place kLounge{.server = handlers::ServerId{1}, .channel = handlers::ChannelId{10}};
    const Place kOffice{.server = handlers::ServerId{1}, .channel = handlers::ChannelId{11}};
    const Place kElsewhere{.server = handlers::ServerId{2}, .channel = handlers::ChannelId{20}};

    struct Calls {
        std::vector<std::string> calls;
        std::optional<Place> joined;
        std::optional<SessionCalls::Room> space_joined;
        int changes = 0;
        SessionCalls service{{
            .leave = [this] { calls.push_back("leave"); },
            .join =
                [this](handlers::ServerId server, handlers::ChannelId channel) {
                    calls.push_back("join");
                    joined = Place{server, channel};
                },
            .join_space =
                [this](SessionCalls::Room room) {
                    calls.push_back("join_space");
                    space_joined = room;
                    return true;
                },
            .close_space = [this] { calls.push_back("close_space"); },
            .retry = [this] { calls.push_back("retry"); },
            .channel_gone = [this] { calls.push_back("gone"); },
            .changed = [this] { ++changes; },
        }};
        void join(Place place) {
            service.join_voice_channel(place.server, place.channel, true);
            calls.clear();
            changes = 0;
        }
    };

    TEST(SessionCalls, AListedChannelIsJoined) {
        Calls f;
        f.service.join_voice_channel(kLounge.server, kLounge.channel, true);
        EXPECT_EQ(f.calls, std::vector<std::string>{"join"});
        EXPECT_EQ(f.joined, kLounge);
        EXPECT_EQ(f.service.server(), kLounge.server);
        EXPECT_EQ(f.service.channel(), kLounge.channel);
        EXPECT_EQ(f.changes, 1);
    }

    TEST(SessionCalls, AChannelNoLongerListedIsNotJoined) {
        Calls f;
        f.service.join_voice_channel(kLounge.server, kLounge.channel, false);
        EXPECT_EQ(f.calls, std::vector<std::string>{"gone"});
        f.join(kOffice);
        f.service.join_voice_channel(kLounge.server, kLounge.channel, false);
        EXPECT_EQ(f.calls, std::vector<std::string>{"gone"});
        EXPECT_EQ(f.service.server(), kOffice.server);
        EXPECT_EQ(f.service.channel(), kOffice.channel);
        EXPECT_EQ(f.changes, 0);
    }

    TEST(SessionCalls, TheJoinedChannelAgainRetriesNow) {
        Calls f;
        f.join(kLounge);
        f.service.join_voice_channel(kLounge.server, kLounge.channel, true);
        EXPECT_EQ(f.calls, std::vector<std::string>{"retry"});
        EXPECT_EQ(f.changes, 0);
    }

    TEST(SessionCalls, AnotherChannelLeavesTheCallThenJoins) {
        for (const auto place : {kOffice, kElsewhere}) {
            Calls f;
            f.join(kLounge);
            f.service.join_voice_channel(place.server, place.channel, true);
            EXPECT_EQ(f.calls, (std::vector<std::string>{"leave", "join"}));
            EXPECT_EQ(f.service.server(), place.server);
            EXPECT_EQ(f.service.channel(), place.channel);
            EXPECT_EQ(f.changes, 1);
        }
    }

    TEST(SessionCalls, AnEndedSessionJoinsNothing) {
        Calls f;
        f.service.end();
        f.service.join_voice_channel(kLounge.server, kLounge.channel, true);
        f.service.join_voice_channel(kLounge.server, kLounge.channel, false);
        EXPECT_TRUE(f.calls.empty());
        EXPECT_TRUE(f.service.ended());
    }

    TEST(SessionCalls, LeavingLeavesTheCallThereIs) {
        Calls f;
        f.service.leave();
        EXPECT_TRUE(f.calls.empty());
        f.join(kLounge);
        f.service.leave();
        EXPECT_EQ(f.calls, std::vector<std::string>{"leave"});
        EXPECT_FALSE(f.service.server());
        EXPECT_FALSE(f.service.channel());
        f.service.leave();
        EXPECT_EQ(f.changes, 1);
    }

    TEST(SessionCalls, TheCallLeavesWithItsServer) {
        const std::vector<handlers::ServerId> both{handlers::ServerId{1}, handlers::ServerId{2}};
        const std::vector<handlers::ServerId> work{handlers::ServerId{2}};
        Calls f;
        f.join(kLounge);
        f.service.servers_listed(both);
        EXPECT_TRUE(f.calls.empty());
        f.service.servers_listed(work);
        EXPECT_EQ(f.calls, std::vector<std::string>{"leave"});
        f.join(kLounge);
        f.service.servers_listed({});
        EXPECT_EQ(f.calls, std::vector<std::string>{"leave"});
        f.calls.clear();
        f.service.servers_listed(work);
        EXPECT_TRUE(f.calls.empty());
    }

    TEST(SessionCalls, TheSessionEndsLeavingTheCall) {
        Calls f;
        f.join(kLounge);
        f.service.end();
        EXPECT_EQ(f.calls, std::vector<std::string>{"leave"});
        EXPECT_FALSE(f.service.server());
        EXPECT_FALSE(f.service.channel());
        f.service.end();
        EXPECT_EQ(f.changes, 1);
        Calls empty;
        empty.service.end();
        EXPECT_TRUE(empty.calls.empty());
    }

    TEST(SessionCalls, AnEndedCallIsForgottenBeforeTheNextJoin) {
        Calls f;
        f.join(kLounge);
        f.service.call_ended(EndReason::Left);
        f.service.join_voice_channel(kOffice.server, kOffice.channel, true);
        EXPECT_EQ(f.calls, std::vector<std::string>{"join"});
    }

    TEST(SessionCalls, SpaceVoiceAutoJoinsSwitchesAndOptsOutOnLeave) {
        Calls f;
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        const SessionCalls::Room roomB{.id = 2, .channel = handlers::ChannelId{102}};
        f.service.enter_space(std::nullopt);
        f.service.follow_space_voice(
            {.location = roomA, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        EXPECT_EQ(f.calls, std::vector<std::string>{"join_space"});
        EXPECT_EQ(f.space_joined, roomA);
        EXPECT_EQ(f.changes, 1);

        f.calls.clear();
        f.service.follow_space_voice(
            {.location = roomB, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        EXPECT_EQ(f.calls, (std::vector<std::string>{"leave", "join_space"}));
        EXPECT_EQ(f.space_joined, roomB);

        f.calls.clear();
        f.service.leave();
        EXPECT_EQ(f.calls, std::vector<std::string>{"leave"});

        f.calls.clear();
        f.service.follow_space_voice(
            {.location = roomB, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        EXPECT_TRUE(f.calls.empty());

        f.service.follow_space_voice(
            {.location = roomB, .global = {}, .floor = 0, .can_connect = true, .auto_join = true},
            SessionCalls::SpaceJoin::Explicit);
        EXPECT_EQ(f.calls, std::vector<std::string>{"join_space"});

        f.calls.clear();
        f.service.follow_space_voice(
            {.location = {}, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        EXPECT_EQ(f.calls, std::vector<std::string>{"leave"});

        f.calls.clear();
        f.service.leave();
        EXPECT_EQ(f.calls, std::vector<std::string>{"close_space"});
    }

    TEST(SessionCalls, RoomPhoneWaitsForArrivalAndCanBeCancelled) {
        const SessionCalls::Room destination{.id = 2, .channel = handlers::ChannelId{102}};
        for (const bool cancel : {false, true}) {
            Calls f;
            f.service.enter_space(std::nullopt);
            f.service.enter_space(handlers::SpaceRoomTarget{.room_id = 2, .floor = 1});
            f.service.follow_space_voice({.location = {.id = 1, .channel = handlers::ChannelId{101}},
                                          .global = {},
                                          .floor = 0,
                                          .can_connect = true,
                                          .auto_join = false});
            EXPECT_TRUE(f.calls.empty());
            if (cancel)
                f.service.cancel_space_join();
            const SessionCalls::SpaceVoice arrived{
                .location = destination,
                .global = {},
                .floor = 1,
                .can_connect = true,
                .auto_join = false,
            };
            f.service.follow_space_voice(arrived);
            f.service.follow_space_voice(arrived);
            if (cancel) {
                EXPECT_TRUE(f.calls.empty());
            } else {
                EXPECT_EQ(f.calls, std::vector<std::string>{"join_space"});
                EXPECT_EQ(f.space_joined, destination);
            }
        }
    }

    TEST(SessionCalls, SpaceVoiceEndReasonsAndReselect) {
        Calls f;
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        const SessionCalls::Room globalRoom{.id = 9, .channel = handlers::ChannelId{109}};
        f.service.enter_space(handlers::SpaceRoomTarget{.room_id = 9, .floor = 0});
        f.service.follow_space_voice(
            {.location = roomA, .global = globalRoom, .floor = 0, .can_connect = true, .auto_join = false});
        EXPECT_EQ(f.calls, std::vector<std::string>{"join_space"});
        EXPECT_EQ(f.space_joined, globalRoom);

        f.calls.clear();
        f.service.call_ended(EndReason::Disconnected);
        f.service.follow_space_voice(
            {.location = roomA, .global = globalRoom, .floor = 0, .can_connect = true, .auto_join = true});
        EXPECT_TRUE(f.calls.empty());

        f.service.follow_space_voice(
            {.location = roomA, .global = globalRoom, .floor = 0, .can_connect = true, .auto_join = true},
            SessionCalls::SpaceJoin::Reselect);
        EXPECT_EQ(f.calls, std::vector<std::string>{"join_space"});

        f.calls.clear();
        f.service.call_ended(EndReason::SessionReplaced);
        EXPECT_EQ(f.calls, std::vector<std::string>{"close_space"});
    }

    TEST(SessionCalls, JoiningVoiceChannelClosesSpaceFirst) {
        Calls f;
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        f.service.enter_space(std::nullopt);
        f.service.follow_space_voice(
            {.location = roomA, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        f.calls.clear();
        f.service.join_voice_channel(kLounge.server, kLounge.channel, true);
        EXPECT_EQ(f.calls, (std::vector<std::string>{"leave", "close_space", "join"}));
    }

    TEST(CallPermissions, DecidesLeaveRefreshAndReconnectTransitions) {
        int refreshes = 0;
        int leaves = 0;
        int changes = 0;
        std::vector<std::pair<CallPermissions::Publishing, bool>> published;
        CallPermissions permissions({
            .refresh = [&] { ++refreshes; },
            .leave = [&] { ++leaves; },
            .publish = [&](CallPermissions::Publishing rights,
                           bool reconnect) { published.emplace_back(rights, reconnect); },
            .changed = [&] { ++changes; },
        });

        permissions.update(false, std::nullopt);
        EXPECT_EQ(leaves, 1);

        permissions.update(true, std::nullopt);
        EXPECT_EQ(refreshes, 1);

        const std::vector<handlers::Permission> full{
            handlers::Permission::ViewChannel,
            handlers::Permission::Connect,
            handlers::Permission::Speak,
            handlers::Permission::Video,
        };
        permissions.update(true, full);
        ASSERT_EQ(published.size(), 1u);
        EXPECT_EQ(published.back().first, (CallPermissions::Publishing{.speak = true, .video = true, .stream = false}));
        EXPECT_FALSE(published.back().second);
        EXPECT_EQ(changes, 1);

        permissions.update(true, full);
        EXPECT_EQ(published.size(), 1u);

        const std::vector<handlers::Permission> voiceOnly{
            handlers::Permission::ViewChannel,
            handlers::Permission::Connect,
            handlers::Permission::Speak,
        };
        permissions.update(true, voiceOnly);
        ASSERT_EQ(published.size(), 2u);
        EXPECT_EQ(published.back().first,
                  (CallPermissions::Publishing{.speak = true, .video = false, .stream = false}));
        EXPECT_TRUE(published.back().second);
        EXPECT_EQ(changes, 2);

        const std::vector<handlers::Permission> viewOnly{handlers::Permission::ViewChannel};
        permissions.update(true, viewOnly);
        ASSERT_EQ(published.size(), 3u);
        EXPECT_EQ(published.back().first,
                  (CallPermissions::Publishing{.speak = false, .video = false, .stream = false}));
        EXPECT_FALSE(published.back().second);
        EXPECT_EQ(changes, 3);
        EXPECT_EQ(leaves, 2);

        permissions.update(true, viewOnly);
        EXPECT_EQ(changes, 3);
        EXPECT_EQ(leaves, 3);
    }

    TEST(SessionCalls, ReentrantEndDuringSwitchDoesNotStartANewCall) {
        std::vector<std::string> calls;
        std::optional<SessionCalls> service;
        bool end_on_leave = false;
        const auto make_ports = [&] {
            return SessionCalls::Ports{
                .leave =
                    [&] {
                        calls.push_back("leave");
                        if (end_on_leave)
                            service->end();
                    },
                .join = [&](handlers::ServerId, handlers::ChannelId) { calls.push_back("join"); },
                .join_space =
                    [&](SessionCalls::Room) {
                        calls.push_back("join_space");
                        return true;
                    },
                .close_space = [&] { calls.push_back("close_space"); },
                .retry = [&] { calls.push_back("retry"); },
                .channel_gone = [&] { calls.push_back("gone"); },
                .changed = [&] { calls.push_back("changed"); },
            };
        };

        service.emplace(make_ports());
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        const SessionCalls::Room roomB{.id = 2, .channel = handlers::ChannelId{102}};
        service->enter_space(std::nullopt);
        service->follow_space_voice(
            {.location = roomA, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        calls.clear();
        end_on_leave = true;
        service->follow_space_voice(
            {.location = roomB, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        EXPECT_TRUE(service->ended());
        EXPECT_EQ(std::ranges::count(calls, "join_space"), 0);

        calls.clear();
        end_on_leave = false;
        service.emplace(make_ports());
        service->join_voice_channel(kLounge.server, kLounge.channel, true);
        calls.clear();
        end_on_leave = true;
        service->join_voice_channel(kOffice.server, kOffice.channel, true);
        EXPECT_TRUE(service->ended());
        EXPECT_EQ(std::ranges::count(calls, "join"), 0);
    }

    TEST(SessionCalls, ReentrantEndDuringCloseSpaceStillLeavesActiveSpaceCall) {
        std::vector<std::string> calls;
        std::optional<SessionCalls> service;
        service.emplace(SessionCalls::Ports{
            .leave = [&] { calls.push_back("leave"); },
            .join = [&](handlers::ServerId, handlers::ChannelId) { calls.push_back("join"); },
            .join_space =
                [&](SessionCalls::Room) {
                    calls.push_back("join_space");
                    return true;
                },
            .close_space =
                [&] {
                    calls.push_back("close_space");
                    service->end();
                },
            .retry = [&] { calls.push_back("retry"); },
            .channel_gone = [&] { calls.push_back("gone"); },
            .changed = [&] { calls.push_back("changed"); },
        });
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        service->enter_space(std::nullopt);
        service->follow_space_voice(
            {.location = roomA, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        calls.clear();
        service->leave_space();
        EXPECT_TRUE(service->ended());
        EXPECT_EQ(std::ranges::count(calls, "leave"), 1);
    }

    TEST(SessionCalls, ReentrantLeaveCancelsChannelSwitchAndNewerJoinWinsOverSpaceExit) {
        std::vector<std::string> calls;
        std::optional<SessionCalls> service;
        bool leave_on_leave = false;
        service.emplace(SessionCalls::Ports{
            .leave =
                [&] {
                    calls.push_back("leave");
                    if (std::exchange(leave_on_leave, false))
                        service->leave();
                },
            .join = [&](handlers::ServerId,
                        handlers::ChannelId ch) { calls.push_back("join:" + std::to_string(ch.value)); },
            .join_space =
                [&](SessionCalls::Room) {
                    calls.push_back("join_space");
                    return true;
                },
            .close_space = [&] { calls.push_back("close_space"); },
            .retry = [&] { calls.push_back("retry"); },
            .channel_gone = [&] { calls.push_back("gone"); },
            .changed = [&] { calls.push_back("changed"); },
        });
        service->join_voice_channel(kLounge.server, kLounge.channel, true);
        calls.clear();
        leave_on_leave = true;
        service->join_voice_channel(kOffice.server, kOffice.channel, true);
        EXPECT_FALSE(service->channel().has_value());
        EXPECT_EQ(std::ranges::count(calls, "join:11"), 0);
        EXPECT_EQ(std::ranges::count(calls, "changed"), 1);

        calls.clear();
        bool join_office_on_changed = false;
        service.emplace(SessionCalls::Ports{
            .leave = [&] { calls.push_back("leave"); },
            .join = [&](handlers::ServerId,
                        handlers::ChannelId ch) { calls.push_back("join:" + std::to_string(ch.value)); },
            .join_space =
                [&](SessionCalls::Room) {
                    calls.push_back("join_space");
                    return true;
                },
            .close_space = [&] { calls.push_back("close_space"); },
            .retry = [&] { calls.push_back("retry"); },
            .channel_gone = [&] { calls.push_back("gone"); },
            .changed =
                [&] {
                    calls.push_back("changed");
                    if (std::exchange(join_office_on_changed, false))
                        service->join_voice_channel(kOffice.server, kOffice.channel, true);
                },
        });
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        service->enter_space(std::nullopt);
        service->follow_space_voice(
            {.location = roomA, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        calls.clear();
        join_office_on_changed = true;
        service->join_voice_channel(kLounge.server, kLounge.channel, true);
        EXPECT_EQ(service->channel(), kOffice.channel);
        EXPECT_EQ(std::ranges::count(calls, "join:11"), 1);
        EXPECT_EQ(std::ranges::count(calls, "join:10"), 0);
    }

    TEST(SessionCalls, NestedLeaveNotifiesChangedOnOrdinaryLeaveAndSpaceSwitch) {
        std::vector<std::string> calls;
        std::optional<SessionCalls> service;
        bool leave_on_leave = false;
        const auto make_ports = [&] {
            return SessionCalls::Ports{
                .leave =
                    [&] {
                        calls.push_back("leave");
                        if (std::exchange(leave_on_leave, false))
                            service->leave();
                    },
                .join = [&](handlers::ServerId,
                            handlers::ChannelId ch) { calls.push_back("join:" + std::to_string(ch.value)); },
                .join_space =
                    [&](SessionCalls::Room) {
                        calls.push_back("join_space");
                        return true;
                    },
                .close_space = [&] { calls.push_back("close_space"); },
                .retry = [&] { calls.push_back("retry"); },
                .channel_gone = [&] { calls.push_back("gone"); },
                .changed = [&] { calls.push_back("changed"); },
            };
        };

        service.emplace(make_ports());
        service->join_voice_channel(kLounge.server, kLounge.channel, true);
        calls.clear();
        leave_on_leave = true;
        service->leave();
        EXPECT_FALSE(service->channel().has_value());
        EXPECT_EQ(std::ranges::count(calls, "changed"), 1);

        calls.clear();
        service.emplace(make_ports());
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        service->enter_space(std::nullopt);
        service->follow_space_voice(
            {.location = roomA, .global = {}, .floor = 0, .can_connect = true, .auto_join = true});
        calls.clear();
        leave_on_leave = true;
        service->join_voice_channel(kOffice.server, kOffice.channel, true);
        EXPECT_FALSE(service->channel().has_value());
        EXPECT_EQ(std::ranges::count(calls, "join:11"), 0);
        EXPECT_EQ(std::ranges::count(calls, "changed"), 1);
    }

    TEST(SessionCalls, CancelledSpaceJoinRemainsRetryable) {
        std::vector<std::string> calls;
        bool allow_space_join = false;
        SessionCalls service({
            .leave = [&] { calls.push_back("leave"); },
            .join = [&](handlers::ServerId, handlers::ChannelId) { calls.push_back("join"); },
            .join_space =
                [&](SessionCalls::Room) {
                    calls.push_back("join_space");
                    return allow_space_join;
                },
            .close_space = [&] { calls.push_back("close_space"); },
            .retry = [&] { calls.push_back("retry"); },
            .channel_gone = [&] { calls.push_back("gone"); },
            .changed = [&] { calls.push_back("changed"); },
        });
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        const SessionCalls::SpaceVoice voice{.location = roomA,
                                             .global = {},
                                             .floor = 0,
                                             .can_connect = true,
                                             .auto_join = false};
        service.enter_space(std::nullopt);
        service.follow_space_voice(voice, SessionCalls::SpaceJoin::Explicit);
        EXPECT_EQ(std::ranges::count(calls, "join_space"), 1);
        EXPECT_EQ(std::ranges::count(calls, "changed"), 0);

        allow_space_join = true;
        service.follow_space_voice(voice, SessionCalls::SpaceJoin::Explicit);
        EXPECT_EQ(std::ranges::count(calls, "join_space"), 2);
        EXPECT_EQ(std::ranges::count(calls, "changed"), 1);
    }

    TEST(SessionCalls, SameSpaceReselectDuringJoinPreservesRetryAndNotification) {
        std::vector<std::string> calls;
        bool allow_join = false;
        std::optional<SessionCalls> service;
        service.emplace(SessionCalls::Ports{
            .leave = [&] { calls.push_back("leave"); },
            .join = [&](handlers::ServerId, handlers::ChannelId) { calls.push_back("join"); },
            .join_space =
                [&](SessionCalls::Room) {
                    calls.push_back("join_space");
                    service->enter_space(std::nullopt);
                    return allow_join;
                },
            .close_space = [&] { calls.push_back("close_space"); },
            .retry = [&] { calls.push_back("retry"); },
            .channel_gone = [&] { calls.push_back("gone"); },
            .changed = [&] { calls.push_back("changed"); },
        });
        const SessionCalls::Room roomA{.id = 1, .channel = handlers::ChannelId{101}};
        const SessionCalls::SpaceVoice voice{.location = roomA,
                                             .global = {},
                                             .floor = 0,
                                             .can_connect = true,
                                             .auto_join = false};
        service->enter_space(std::nullopt);

        // Reselect during cancelled join must still leave a retryable state.
        service->follow_space_voice(voice, SessionCalls::SpaceJoin::Explicit);
        EXPECT_EQ(std::ranges::count(calls, "join_space"), 1);
        EXPECT_EQ(std::ranges::count(calls, "changed"), 0);

        // Reselect during successful retry must still notify changed once.
        allow_join = true;
        service->follow_space_voice(voice, SessionCalls::SpaceJoin::Explicit);
        EXPECT_EQ(std::ranges::count(calls, "join_space"), 2);
        EXPECT_EQ(std::ranges::count(calls, "changed"), 1);
    }

    TEST(InviteVoiceTracker, TracksActiveCallAndSuppressesOnlyPresentedTerminalNotice) {
        InviteVoiceTracker tracker;

        // Selection change during acceptance prevents tracking stale join.
        tracker.begin_acceptance(7);
        const auto expected = tracker.expected_selection(true);
        tracker.note_selection_changed();
        tracker.note_selection_changed();
        EXPECT_FALSE(tracker.matches_acceptance(7, expected));
        tracker.track(7, expected, 100);
        EXPECT_FALSE(tracker.is_active(100));

        // Clean acceptance tracks active call until connected or failed.
        tracker.begin_acceptance(8);
        const auto expected_ok = tracker.expected_selection(true);
        tracker.note_selection_changed();
        EXPECT_TRUE(tracker.matches_acceptance(8, expected_ok));
        tracker.track(8, expected_ok, 101);
        EXPECT_TRUE(tracker.is_active(101));

        // Marking unavailable moves active into presented and suppresses its terminal notice.
        tracker.mark_presented();
        EXPECT_FALSE(tracker.is_active(101));
        EXPECT_EQ(tracker.on_call_ended(101, true, EndReason::NoLongerAllowed),
                  InviteVoiceTracker::EndOutcome::SuppressNotice);
        // Second call gets its normal notice.
        EXPECT_EQ(tracker.on_call_ended(102, true, EndReason::Disconnected),
                  InviteVoiceTracker::EndOutcome::NormalNotice);

        // Non-current terminal event consumes only its presented record without disturbing a newer tracked call.
        tracker.begin_acceptance(80);
        tracker.track(80, tracker.expected_selection(false), 110);
        tracker.mark_presented();
        tracker.begin_acceptance(81);
        tracker.track(81, tracker.expected_selection(false), 111);
        EXPECT_EQ(tracker.on_call_ended(110, false, EndReason::NoLongerAllowed),
                  InviteVoiceTracker::EndOutcome::SuppressNotice);
        EXPECT_TRUE(tracker.is_active(111));
        EXPECT_EQ(tracker.on_call_ended(111, true, EndReason::Disconnected),
                  InviteVoiceTracker::EndOutcome::InviteUnavailable);

        // Active call failing before connect reports InviteUnavailable, except Left and Afk.
        tracker.begin_acceptance(9);
        tracker.track(9, tracker.expected_selection(false), 103);
        EXPECT_EQ(tracker.on_call_ended(103, true, EndReason::Disconnected),
                  InviteVoiceTracker::EndOutcome::InviteUnavailable);

        tracker.begin_acceptance(10);
        tracker.track(10, tracker.expected_selection(false), 104);
        EXPECT_EQ(tracker.on_call_ended(104, true, EndReason::Left), InviteVoiceTracker::EndOutcome::NormalNotice);

        tracker.begin_acceptance(11);
        tracker.track(11, tracker.expected_selection(false), 105);
        EXPECT_EQ(tracker.on_call_ended(105, true, EndReason::Afk), InviteVoiceTracker::EndOutcome::AfkNotice);

        // Connected clears active so subsequent end shows NormalNotice.
        tracker.begin_acceptance(12);
        tracker.track(12, tracker.expected_selection(false), 106);
        tracker.on_connected(106);
        EXPECT_FALSE(tracker.is_active(106));
        EXPECT_EQ(tracker.on_call_ended(106, true, EndReason::Disconnected),
                  InviteVoiceTracker::EndOutcome::NormalNotice);

        // end() clears active, presented, and operation.
        tracker.begin_acceptance(13);
        tracker.track(13, tracker.expected_selection(false), 107);
        tracker.mark_presented();
        tracker.end();
        EXPECT_EQ(tracker.on_call_ended(107, true, EndReason::Disconnected),
                  InviteVoiceTracker::EndOutcome::NormalNotice);
    }

} // namespace

TEST(PeerSound, TypedAndTextKeysSharePreferencesAndNotifyWithoutALock) {
    using ConnectionId = driscord::media::Kind;
    driscord::call::PeerSound* current = nullptr;
    int notifications = 0;
    driscord::call::PeerSound sound([&](const driscord::ParticipantKey& key) {
        ++notifications;
        EXPECT_TRUE(current->preferences_of(key).has_value());
    });
    current = &sound;
    const driscord::ParticipantKey key = handlers::UserId{7};
    EXPECT_EQ(sound.volume(key, ConnectionId::Voice), 1.0f);
    sound.set_volume(key, ConnectionId::Voice, 0.5f);
    sound.set_muted(std::string{"u:7"}, ConnectionId::Screen, true);
    EXPECT_EQ(sound.volume(std::string{"u:7"}, ConnectionId::Voice), 0.5f);
    EXPECT_EQ(sound.volume(key, ConnectionId::Screen), 1.0f);
    EXPECT_TRUE(sound.muted(key, ConnectionId::Screen));
    EXPECT_FALSE(sound.muted(key, ConnectionId::Voice));
    sound.set_volume(key, ConnectionId::Voice, -1.0f);
    EXPECT_EQ(sound.volume(key, ConnectionId::Voice), 0.0f);
    sound.set_muted(key, ConnectionId::Camera, true);
    sound.set_muted(std::string{"invalid"}, ConnectionId::Voice, true);
    EXPECT_FALSE(sound.muted(key, ConnectionId::Camera));
    EXPECT_EQ(notifications, 3);
}
