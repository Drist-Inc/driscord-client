#include "api/calls/calls.hpp"
#include "api/calls/ringing.hpp"
#include "fake_api.hpp"
#include "utils/timestamp.hpp"
#include <gtest/gtest.h>

namespace {
    using namespace driscord;
    constexpr handlers::UserId self{1};
    constexpr handlers::ConversationId conversation{8};
    constexpr handlers::ConversationId conference{9};
    constexpr handlers::PrivateCallId call_id{12};

    handlers::PrivateCall call(std::int64_t version = 1) {
        handlers::PrivateCall result;
        result.id = call_id;
        result.conversation_id = conversation;
        result.caller_id = self;
        result.state = handlers::PrivateCallState::Ringing;
        result.participant_ids = {self};
        result.ringing_user_ids = {handlers::UserId{2}};
        result.started_at = "2026-10-22T10:00:00Z";
        result.expires_at = "2026-10-22T10:01:00Z";
        result.version = version;
        return result;
    }

    handlers::PrivateConversation group(handlers::ConversationId id = conference) {
        return {.id = id,
                .user_ids = {self, handlers::UserId{2}, handlers::UserId{3}, handlers::UserId{4}},
                .name = std::nullopt,
                .peer_id = std::nullopt,
                .last_message_id = 0,
                .last_read_id = 0,
                .version = 1};
    }

    class PrivateCallsTest : public testing::Test {
    protected:
        test_support::FakeApi api;
        int joined = 0;
        int left = 0;
        int failed = 0;
        int group_updates = 0;
        int conferences = 0;
        int shown_existing = 0;
        std::optional<driscord::calls::Calls::Problem> last_problem;
        calls::Calls calls{self,
                           handlers::RestApi{api},
                           {
                               .changed = [] {},
                               .join = [this](const auto&) { ++joined; },
                               .leave = [this] { ++left; },
                               .failed =
                                   [this](driscord::calls::Calls::Problem problem) {
                                       ++failed;
                                       last_problem = problem;
                                   },
                               .conversation_updated = [this](const auto&) { ++group_updates; },
                               .conference_created = [this](const auto&) { ++conferences; },
                               .show_existing_call = [this] { ++shown_existing; },
                           }};
    };

    TEST_F(PrivateCallsTest, EndedGatewayUpdateWinsOverLateStartReply) {
        calls.start(conversation);
        auto ended = call(2);
        ended.state = handlers::PrivateCallState::Ended;
        ended.participant_ids.clear();
        calls.update(ended);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        EXPECT_EQ(joined, 0);
        EXPECT_FALSE(calls.active());
        EXPECT_TRUE(calls.available().empty());
    }

    TEST_F(PrivateCallsTest, CancellingPendingStartReleasesTheLateCall) {
        calls.start(conversation);
        calls.leave();
        api.answer(handlers::ConversationCallStart{conversation}, call());
        EXPECT_EQ(joined, 0);
        EXPECT_EQ(api.count(handlers::ConversationCallLeave{conversation, call_id}), 1u);
    }

    TEST_F(PrivateCallsTest, MembershipRemovalStopsMediaAndRejectsLateFrames) {
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        ASSERT_EQ(joined, 1);
        calls.forget(conversation);
        calls.update(call(3));
        EXPECT_EQ(left, 1);
        EXPECT_FALSE(calls.active());
        EXPECT_TRUE(calls.available().empty());
    }

    TEST_F(PrivateCallsTest, AnAbandonedReplyCannotCancelTheNewRequestForTheSameCall) {
        calls.start(conversation);
        calls.leave();
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        EXPECT_EQ(api.count(handlers::ConversationCallLeave{conversation, call_id}), 0u);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        EXPECT_EQ(joined, 1);
        ASSERT_TRUE(calls.active());
        EXPECT_EQ(calls.active()->id, call_id);
    }

    TEST_F(PrivateCallsTest, FailedRetryReleasesTheAbandonedSuccessfulCall) {
        calls.start(conversation);
        calls.leave();
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        api.fail(handlers::ConversationCallStart{conversation}, 500);
        EXPECT_EQ(joined, 0);
        EXPECT_EQ(failed, 1);
        EXPECT_FALSE(calls.active());
        EXPECT_EQ(api.count(handlers::ConversationCallLeave{conversation, call_id}), 1u);
    }

    TEST_F(PrivateCallsTest, CancellingRetryReleasesTheAbandonedSuccessfulCall) {
        calls.start(conversation);
        calls.leave();
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        calls.leave();
        EXPECT_EQ(joined, 0);
        EXPECT_FALSE(calls.active());
        EXPECT_EQ(api.count(handlers::ConversationCallLeave{conversation, call_id}), 1u);
    }

    TEST_F(PrivateCallsTest, SnapshotNeverEnablesMicrophoneWithoutAcceptance) {
        calls.replace({call()});
        EXPECT_EQ(joined, 0);
        EXPECT_FALSE(calls.active());
        ASSERT_EQ(calls.available().size(), 1u);
        calls.accept(call_id);
        api.answer(handlers::ConversationCallAccept{conversation, call_id}, call(2));
        EXPECT_EQ(joined, 1);
        calls.replace({});
        EXPECT_EQ(left, 0);
        api.fail(handlers::ConversationCallGet{conversation}, 404);
        EXPECT_EQ(left, 1);
        EXPECT_FALSE(calls.active());
    }

    TEST_F(PrivateCallsTest, OlderReadySnapshotCannotStopAnExplicitlyJoinedCall) {
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        calls.replace({});
        EXPECT_EQ(left, 0);
        api.answer(handlers::ConversationCallGet{conversation}, call());
        EXPECT_EQ(left, 0);
        EXPECT_EQ(joined, 1);
        ASSERT_TRUE(calls.active());
        EXPECT_EQ(calls.active()->id, call_id);
    }

    TEST_F(PrivateCallsTest, MembershipVerificationCannotUndoANewerCallFrame) {
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        calls.replace({});
        calls.update(call(2));
        api.fail(handlers::ConversationCallGet{conversation}, 404);
        EXPECT_EQ(left, 0);
        ASSERT_TRUE(calls.active());
        EXPECT_EQ(calls.active()->version, 2);
    }

    TEST_F(PrivateCallsTest, DirectCallOwnsConversationResolutionAndStart) {
        calls.start_direct(handlers::UserId{2});
        EXPECT_TRUE(calls.pending());
        api.answer(handlers::ConversationsCreate{.body = {.user_ids = {handlers::UserId{2}}}}, group());
        EXPECT_TRUE(calls.pending());
        auto direct_call = call();
        direct_call.conversation_id = conference;
        api.answer(handlers::ConversationCallStart{conference}, direct_call);
        EXPECT_EQ(joined, 1);
        ASSERT_TRUE(calls.active());
        EXPECT_EQ(calls.active()->conversation_id, conference);
    }

    TEST_F(PrivateCallsTest, LeavingDuringDirectResolutionIgnoresLateConversation) {
        calls.start_direct(handlers::UserId{2});
        calls.leave();
        api.answer(handlers::ConversationsCreate{.body = {.user_ids = {handlers::UserId{2}}}}, group());
        EXPECT_FALSE(calls.pending());
        EXPECT_EQ(api.count(handlers::ConversationCallStart{conference}), 0u);
        EXPECT_EQ(joined, 0);
    }

    TEST_F(PrivateCallsTest, ResolvingAnExistingDirectCallPreservesAndShowsIt) {
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        calls.start_direct(handlers::UserId{2});
        EXPECT_TRUE(calls.pending());
        EXPECT_EQ(left, 0);
        api.answer(handlers::ConversationsCreate{.body = {.user_ids = {handlers::UserId{2}}}}, group(conversation));
        EXPECT_FALSE(calls.pending());
        EXPECT_EQ(shown_existing, 1);
        EXPECT_EQ(joined, 1);
        EXPECT_EQ(api.count(handlers::ConversationCallStart{conversation}), 0u);
        EXPECT_TRUE(calls.active());
    }

    TEST_F(PrivateCallsTest, FailedDirectResolutionPreservesTheCurrentCall) {
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        calls.start_direct(handlers::UserId{2});
        api.fail(handlers::ConversationsCreate{.body = {.user_ids = {handlers::UserId{2}}}}, 500);
        EXPECT_FALSE(calls.pending());
        EXPECT_EQ(failed, 1);
        ASSERT_TRUE(last_problem);
        EXPECT_EQ(*last_problem, driscord::calls::Calls::Problem::Start);
        EXPECT_EQ(left, 0);
        EXPECT_TRUE(calls.active());
    }

    TEST_F(PrivateCallsTest, GroupCallInviteAddsMemberAndReportsUpdatedGroup) {
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        const handlers::ConversationMembersAdd add{conversation, {.user_ids = {handlers::UserId{4}}}};
        calls.invite(handlers::UserId{4}, true);
        api.answer(add, group(conversation));
        EXPECT_EQ(group_updates, 1);
        EXPECT_EQ(conferences, 0);
        EXPECT_EQ(api.count(handlers::ConversationsCreate{.body = {.user_ids = {handlers::UserId{4}}}}), 0u);
    }

    TEST_F(PrivateCallsTest, ConcurrentGroupInvitesCompleteIndependently) {
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, call());
        const handlers::ConversationMembersAdd add_four{conversation, {.user_ids = {handlers::UserId{4}}}};
        const handlers::ConversationMembersAdd add_five{conversation, {.user_ids = {handlers::UserId{5}}}};
        calls.invite(handlers::UserId{4}, true);
        calls.invite(handlers::UserId{5}, true);
        api.answer(add_five, group(conversation));
        api.answer(add_four, group(conversation));
        EXPECT_EQ(group_updates, 2);
    }

    TEST_F(PrivateCallsTest, DirectCallInviteCreatesConferenceThenStartsIt) {
        auto active = call();
        active.participant_ids = {self, handlers::UserId{2}};
        active.ringing_user_ids = {handlers::UserId{3}};
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, active);
        const handlers::ConversationsCreate create{
            .body = {.user_ids = {handlers::UserId{2}, handlers::UserId{3}, handlers::UserId{4}}}};
        calls.invite(handlers::UserId{4}, false);
        api.answer(create, group());
        EXPECT_EQ(conferences, 1);
        EXPECT_EQ(api.count(handlers::ConversationCallStart{conference}), 1u);
        auto next = call(2);
        next.id = handlers::PrivateCallId{13};
        next.conversation_id = conference;
        api.answer(handlers::ConversationCallStart{conference}, next);
        ASSERT_TRUE(calls.active());
        EXPECT_EQ(calls.active()->conversation_id, conference);
    }

    TEST_F(PrivateCallsTest, LeavingCallInvalidatesPendingConferenceCreation) {
        auto active = call();
        calls.start(conversation);
        api.answer(handlers::ConversationCallStart{conversation}, active);
        const handlers::ConversationsCreate create{.body = {.user_ids = {handlers::UserId{2}, handlers::UserId{4}}}};
        calls.invite(handlers::UserId{4}, false);
        calls.leave();
        api.answer(create, group());
        EXPECT_EQ(conferences, 0);
        EXPECT_EQ(api.count(handlers::ConversationCallStart{conference}), 0u);
    }

    TEST(PrivateCallsReentrancyTest, ReentrantLeaveDuringStartUpdateCancelsAndDepartsCall) {
        test_support::FakeApi api;
        int joined = 0;
        bool cancel_on_change = false;
        std::optional<calls::Calls> calls;
        calls.emplace(self,
                      handlers::RestApi{api},
                      calls::Calls::Listener{
                          .changed =
                              [&] {
                                  if (std::exchange(cancel_on_change, false))
                                      calls->leave();
                              },
                          .join = [&](const auto&) { ++joined; },
                          .leave = [] {},
                          .failed = [](driscord::calls::Calls::Problem) {},
                          .conversation_updated = [](const auto&) {},
                          .conference_created = [](const auto&) {},
                          .show_existing_call = [] {},
                      });
        calls->start(conversation);
        cancel_on_change = true;
        api.answer(handlers::ConversationCallStart{conversation}, call());
        EXPECT_EQ(joined, 0);
        EXPECT_FALSE(calls->active());
        EXPECT_EQ(api.count(handlers::ConversationCallLeave{conversation, call_id}), 1u);
    }

    TEST(PrivateCallsReentrancyTest, ReentrantLeaveBeforeAcceptOrStartCancelsSubmission) {
        test_support::FakeApi api;
        int joined = 0;
        bool cancel_on_change = false;
        std::optional<calls::Calls> calls;
        calls.emplace(self,
                      handlers::RestApi{api},
                      calls::Calls::Listener{
                          .changed =
                              [&] {
                                  if (std::exchange(cancel_on_change, false))
                                      calls->leave();
                              },
                          .join = [&](const auto&) { ++joined; },
                          .leave = [] {},
                          .failed = [](driscord::calls::Calls::Problem) {},
                          .conversation_updated = [](const auto&) {},
                          .conference_created = [](const auto&) {},
                          .show_existing_call = [] {},
                      });
        auto incoming = call();
        incoming.caller_id = handlers::UserId{2};
        incoming.participant_ids = {handlers::UserId{2}};
        incoming.ringing_user_ids = {self};
        calls->update(incoming);

        // Cancel during accept()'s preliminary leave() notification.
        cancel_on_change = true;
        calls->accept(incoming.id);
        EXPECT_EQ(api.count(handlers::ConversationCallAccept{conversation, incoming.id}), 0u);
        EXPECT_FALSE(calls->pending());

        // Cancel during start()'s preliminary leave() notification.
        cancel_on_change = true;
        calls->start(conversation);
        EXPECT_EQ(api.count(handlers::ConversationCallStart{conversation}), 0u);
        EXPECT_FALSE(calls->pending());
        EXPECT_EQ(joined, 0);
    }

    TEST(RingAnnouncementsTest, ClampsIncomingDeadlineAndTracksOutgoingPriority) {
        const auto now = utils::parse_rfc3339("2026-10-22T10:00:00Z").value();

        std::vector<std::pair<std::int64_t, int>> incoming_started;
        std::vector<std::int64_t> incoming_stopped;
        std::vector<std::pair<std::int64_t, int>> outgoing_started;
        std::vector<std::int64_t> outgoing_stopped;
        std::optional<int> scheduled;

        calls::RingAnnouncements ringing({
            .incoming_started = [&](const handlers::PrivateCall& c,
                                    int ms) { incoming_started.emplace_back(c.id.value, ms); },
            .incoming_stopped = [&](handlers::PrivateCallId id) { incoming_stopped.push_back(id.value); },
            .outgoing_started = [&](handlers::PrivateCallId id,
                                    int ms) { outgoing_started.emplace_back(id.value, ms); },
            .outgoing_stopped = [&](handlers::PrivateCallId id) { outgoing_stopped.push_back(id.value); },
            .schedule_expiry = [&](std::optional<int> delay) { scheduled = delay; },
        });

        auto outgoing = call();
        outgoing.expires_at = "2026-10-22T10:00:45Z";
        const std::vector<handlers::PrivateCall> none;

        // Gateway not ready yet: outgoing ring is suppressed.
        ringing.reconcile(self, none, outgoing, false, now);
        EXPECT_TRUE(outgoing_started.empty());
        EXPECT_FALSE(scheduled.has_value());

        // Gateway ready: outgoing starts with full 45s remaining (not clamped to incoming 12s).
        ringing.reconcile(self, none, outgoing, true, now);
        ASSERT_EQ(outgoing_started.size(), 1u);
        EXPECT_EQ(outgoing_started[0], (std::pair<std::int64_t, int>{12, 45'000}));
        EXPECT_EQ(scheduled, 45'000);

        // Incoming invitation overrides outgoing and clamps to kIncomingCallRingTimeout (12s).
        auto incoming = call();
        incoming.id = handlers::PrivateCallId{20};
        incoming.caller_id = handlers::UserId{2};
        incoming.participant_ids = {handlers::UserId{2}};
        incoming.ringing_user_ids = {self};
        incoming.expires_at = "2026-10-22T10:00:30Z";
        EXPECT_TRUE(calls::is_incoming_ringing(incoming, self, now));
        const std::vector<handlers::PrivateCall> incoming_list{incoming};

        ringing.reconcile(self, incoming_list, outgoing, true, now);
        ASSERT_EQ(incoming_started.size(), 1u);
        EXPECT_EQ(incoming_started[0], (std::pair<std::int64_t, int>{20, 12'000}));
        EXPECT_EQ(outgoing_stopped, std::vector<std::int64_t>{12});
        EXPECT_EQ(scheduled, 12'000);

        // Expiry clears incoming and restores outgoing if still ringing.
        const auto after_incoming = utils::parse_rfc3339("2026-10-22T10:00:31Z").value();
        EXPECT_FALSE(calls::is_incoming_ringing(incoming, self, after_incoming));
        ringing.reconcile(self, incoming_list, outgoing, true, after_incoming);
        EXPECT_EQ(incoming_stopped, std::vector<std::int64_t>{20});
        ASSERT_EQ(outgoing_started.size(), 2u);
        EXPECT_EQ(outgoing_started[1], (std::pair<std::int64_t, int>{12, 14'000}));
        EXPECT_EQ(scheduled, 14'000);

        // end() stops expiry timer and emits outgoing_stopped once (idempotent).
        ringing.end();
        ringing.end();
        EXPECT_TRUE(ringing.ended());
        EXPECT_FALSE(scheduled.has_value());
        EXPECT_EQ(outgoing_stopped, (std::vector<std::int64_t>{12, 12}));
    }

    TEST(RingAnnouncementsTest, ReentrantEndDuringIncomingCallbackNeverRearmsExpiryTimer) {
        const auto now = utils::parse_rfc3339("2026-10-22T10:00:00Z").value();

        std::vector<std::int64_t> started;
        std::vector<std::int64_t> stopped;
        std::vector<std::optional<int>> timer_updates;
        std::optional<calls::RingAnnouncements> ringing;

        ringing.emplace(calls::RingAnnouncements::Ports{
            .incoming_started =
                [&](const handlers::PrivateCall& c, int) {
                    started.push_back(c.id.value);
                    ringing->end();
                },
            .incoming_stopped = [&](handlers::PrivateCallId id) { stopped.push_back(id.value); },
            .outgoing_started = [](handlers::PrivateCallId, int) {},
            .outgoing_stopped = [](handlers::PrivateCallId) {},
            .schedule_expiry = [&](std::optional<int> delay) { timer_updates.push_back(delay); },
        });

        auto first = call();
        first.id = handlers::PrivateCallId{21};
        first.caller_id = handlers::UserId{2};
        first.participant_ids = {handlers::UserId{2}};
        first.ringing_user_ids = {self};
        first.expires_at = "2026-10-22T10:00:05Z";

        auto second = first;
        second.id = handlers::PrivateCallId{22};
        const std::vector<handlers::PrivateCall> available{first, second};

        ringing->reconcile(self, available, std::nullopt, true, now);
        EXPECT_TRUE(ringing->ended());
        EXPECT_EQ(started, std::vector<std::int64_t>{21});
        EXPECT_EQ(stopped, std::vector<std::int64_t>{21});
        ASSERT_EQ(timer_updates.size(), 1u);
        EXPECT_FALSE(timer_updates[0].has_value());

        // Further reconciles after end() are completely ignored.
        ringing->reconcile(self, available, std::nullopt, true, now);
        EXPECT_EQ(started.size(), 1u);
        EXPECT_EQ(timer_updates.size(), 1u);
    }

    TEST(RingAnnouncementsTest, NestedReconcileDuringStopCallbackAndAncientTimestampsAreSafe) {
        const auto now = utils::parse_rfc3339("2026-10-22T10:00:00Z").value();

        auto ancient = call();
        ancient.expires_at = "1700-01-01T00:00:00Z";
        ASSERT_TRUE(utils::parse_rfc3339(ancient.expires_at).has_value());
        EXPECT_EQ(calls::remaining_ring_ms(ancient, now), 0);

        std::vector<std::int64_t> stopped;
        std::vector<std::optional<int>> timer_updates;
        bool trigger_nested = false;
        std::optional<calls::RingAnnouncements> ringing;

        const std::vector<handlers::PrivateCall> empty;
        ringing.emplace(calls::RingAnnouncements::Ports{
            .incoming_started = [](const handlers::PrivateCall&, int) {},
            .incoming_stopped =
                [&](handlers::PrivateCallId id) {
                    stopped.push_back(id.value);
                    if (std::exchange(trigger_nested, false))
                        ringing->reconcile(self, empty, std::nullopt, true, now);
                },
            .outgoing_started = [](handlers::PrivateCallId, int) {},
            .outgoing_stopped = [](handlers::PrivateCallId) {},
            .schedule_expiry = [&](std::optional<int> delay) { timer_updates.push_back(delay); },
        });

        auto first = call();
        first.id = handlers::PrivateCallId{31};
        first.caller_id = handlers::UserId{2};
        first.participant_ids = {handlers::UserId{2}};
        first.ringing_user_ids = {self};
        first.expires_at = "2026-10-22T10:00:05Z";
        auto second = first;
        second.id = handlers::PrivateCallId{32};
        const std::vector<handlers::PrivateCall> two{first, second};

        ringing->reconcile(self, two, std::nullopt, true, now);
        timer_updates.clear();

        trigger_nested = true;
        ringing->reconcile(self, empty, std::nullopt, true, now);
        EXPECT_EQ(stopped, (std::vector<std::int64_t>{31, 32}));
        ASSERT_EQ(timer_updates.size(), 1u);
        EXPECT_FALSE(timer_updates[0].has_value());
    }
} // namespace
