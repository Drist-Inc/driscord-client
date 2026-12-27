#include "call/policy/reconnect.hpp"
#include <algorithm>
#include <gtest/gtest.h>
#include <map>

namespace {
    using namespace driscord::call;
    using namespace std::chrono_literals;
    struct Harness {
        Reconnect::Clock::time_point now{100s};
        std::map<Reconnect::Timer, std::pair<uint64_t, Reconnect::Clock::time_point>> timers;
        uint64_t requested = 0;
        int joins = 0;
        int migrations = 0;
        bool primary_connected = true;
        int resumes = 0;
        int disconnects = 0;
        std::vector<std::string> order;
        Reconnect policy{CallDelays{.jitter = 0ms},
                         {},
                         {
                             .token =
                                 [this](uint64_t id, driscord::api::Freshness) {
                                     requested = id;
                                     order.push_back("token");
                                 },
                             .connect =
                                 [this](const handlers::LiveKitToken& access) {
                                     ++joins;
                                     EXPECT_EQ(access.url, "ws://test");
                                     order.push_back("connect");
                                 },
                             .migrate =
                                 [this](const handlers::LiveKitToken& access) {
                                     ++migrations;
                                     EXPECT_EQ(access.url, "ws://test");
                                     order.push_back("migrate");
                                 },
                             .primary_connected = [this] { return primary_connected; },
                             .resume =
                                 [this] {
                                     ++resumes;
                                     order.push_back("resume");
                                 },
                             .disconnect =
                                 [this] {
                                     ++disconnects;
                                     order.push_back("disconnect");
                                 },
                             .wake = [this](auto timer, auto serial, auto at) { timers[timer] = {serial, at}; },
                             .end = [this](auto) { order.push_back("end"); },
                             .changed = [this](const auto&) { order.push_back("state"); },
                         }};
        void access() { policy.token(requested, handlers::LiveKitToken{.url = "ws://test", .token = "token"}, now); }
        void up() {
            policy.join(now);
            access();
            policy.connected();
        }
        void fire(Reconnect::Timer timer) {
            const auto [serial, at] = timers.at(timer);
            now = at;
            policy.timer(timer, serial, now);
        }
    };

    TEST(Reconnect, ResumeWithinBudgetThenNewTokenAndLateRepliesIgnored) {
        Harness h;
        h.up();
        h.policy.disconnected({}, h.now);
        ASSERT_EQ(h.requested, 1u);
        const auto deadline = h.timers.at(Reconnect::Timer::ResumeBudget);
        EXPECT_EQ(deadline.second - h.now, 12s);
        h.fire(Reconnect::Timer::Retry);
        EXPECT_EQ(h.resumes, 1);
        h.policy.disconnected({}, h.now);
        h.fire(Reconnect::Timer::Retry);
        EXPECT_EQ(h.resumes, 2);
        h.fire(Reconnect::Timer::ResumeBudget);
        EXPECT_EQ(h.requested, 2u);
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Reconnecting>(h.policy.phase()));
        h.policy.token(1, handlers::LiveKitToken{.url = "ws://test", .token = "old"}, h.now);
        EXPECT_EQ(h.joins, 1);
        h.access();
        EXPECT_EQ(h.joins, 2);
        h.policy.connected();
        h.policy.timer(Reconnect::Timer::ResumeBudget, deadline.first, deadline.second);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }
    TEST(Reconnect, EstablishedCallSurvivesOfflineTokenRequestsAfterResumeBudgetExpires) {
        Harness h;
        h.up();
        h.policy.disconnected({}, h.now);
        h.fire(Reconnect::Timer::ResumeBudget);
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto request = h.requested;
            h.policy.token(request, std::nullopt, h.now);
            ASSERT_TRUE(std::holds_alternative<Reconnecting>(h.policy.phase()));
            h.fire(Reconnect::Timer::Retry);
            EXPECT_GT(h.requested, request);
        }
        h.access();
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        EXPECT_EQ(h.joins, 2);
        EXPECT_EQ(std::ranges::count(h.order, "end"), 0);
    }

    TEST(Reconnect, SuccessfulResumeAndRefusalDoNotLoseCall) {
        Harness h;
        h.up();
        h.policy.disconnected({}, h.now);
        h.fire(Reconnect::Timer::Retry);
        h.policy.connected();
        EXPECT_EQ(h.requested, 1u);
        h.policy.disconnected({}, h.now);
        h.fire(Reconnect::Timer::Retry);
        h.policy.disconnected(401, h.now);
        EXPECT_EQ(h.requested, 2u);
        h.access();
        h.policy.connected();
        EXPECT_EQ(h.disconnects, 0);
    }
    TEST(Reconnect, ResumeBeforeNoticePublishesNothing) {
        Harness h;
        h.up();
        h.order.clear();
        h.policy.disconnected({}, h.now);
        h.fire(Reconnect::Timer::Retry);
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        EXPECT_TRUE(h.order.end() == std::find(h.order.begin(), h.order.end(), "state"));
        const auto notice = h.timers.at(Reconnect::Timer::ResumeNotice);
        h.policy.timer(Reconnect::Timer::ResumeNotice, notice.first, notice.second);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }
    TEST(Reconnect, PendingResumePublishesReconnectingWhenNoticeElapses) {
        Harness h;
        h.up();
        h.order.clear();
        h.policy.disconnected({}, h.now);
        h.fire(Reconnect::Timer::Retry);
        h.policy.disconnected({}, h.now);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        EXPECT_TRUE(h.order.end() == std::find(h.order.begin(), h.order.end(), "state"));
        h.fire(Reconnect::Timer::ResumeNotice);
        EXPECT_TRUE(std::holds_alternative<Reconnecting>(h.policy.phase()));
        EXPECT_EQ(std::count(h.order.begin(), h.order.end(), "state"), 1);
    }
    TEST(Reconnect, FallbackToRejoinAnnouncesImmediately) {
        Harness h;
        h.up();
        h.policy.disconnected({}, h.now);
        h.fire(Reconnect::Timer::Retry);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        h.policy.disconnected(404, h.now);
        EXPECT_TRUE(std::holds_alternative<Reconnecting>(h.policy.phase()));
        EXPECT_EQ(h.requested, 2u);
        const auto notice = h.timers.at(Reconnect::Timer::ResumeNotice);
        h.policy.timer(Reconnect::Timer::ResumeNotice, notice.first, notice.second);
        EXPECT_TRUE(std::holds_alternative<Reconnecting>(h.policy.phase()));
    }
    TEST(Reconnect, LeaveActionsAndReplacementEndInOrder) {
        Harness h;
        h.up();
        h.policy.rejoin_requested(h.now);
        EXPECT_EQ(h.requested, 2u);
        h.access();
        h.policy.connected();
        h.policy.resume_requested(h.now);
        h.fire(Reconnect::Timer::Retry);
        EXPECT_EQ(h.resumes, 1);
        h.order.clear();
        h.policy.session_replaced();
        EXPECT_EQ(h.order, (std::vector<std::string>{"disconnect", "end", "state"}));
        EXPECT_EQ(std::get<Ended>(h.policy.phase()).why, EndReason::SessionReplaced);
        h.access();
        EXPECT_EQ(h.joins, 2);
        h.policy.join(h.now);
        h.access();
        h.policy.server_disconnect(6);
        EXPECT_EQ(std::get<Ended>(h.policy.phase()).server_reason, 6);
    }
    TEST(Reconnect, HttpRouteChangesLeaveAHealthyCallAlone) {
        Harness h;
        h.up();
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::RouteChanged);
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::RouteChanged);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        EXPECT_EQ(h.requested, 1u);
        EXPECT_EQ(h.joins, 1);
        EXPECT_EQ(h.resumes, 0);
        EXPECT_EQ(h.disconnects, 0);

        h.policy.disconnected({}, h.now);
        h.fire(Reconnect::Timer::Retry);
        EXPECT_EQ(h.resumes, 1);
    }

    TEST(Reconnect, ProxyChangeClosesHealthyMediaBeforeRequestingNewAccess) {
        Harness h;
        h.up();
        h.order.clear();
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::ProxyChanged);
        EXPECT_EQ(h.order, (std::vector<std::string>{"disconnect", "state", "token"}));
        EXPECT_TRUE(std::holds_alternative<Reconnecting>(h.policy.phase()));
        h.access();
        EXPECT_EQ(h.joins, 2);
        EXPECT_EQ(h.resumes, 0);
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }

    TEST(Reconnect, ProxyChangeCancelsMigrationAndIgnoresItsLateToken) {
        Harness h;
        h.up();
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::Migration);
        const auto stale = h.requested;
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::ProxyChanged);
        EXPECT_EQ(h.disconnects, 1);
        h.policy.token(stale, handlers::LiveKitToken{.url = "ws://test", .token = "old"}, h.now);
        EXPECT_EQ(h.migrations, 0);
        EXPECT_EQ(h.joins, 1);
        h.access();
        EXPECT_EQ(h.joins, 2);
    }

    TEST(Reconnect, RouteChangeRestartsPendingJoinWithFreshToken) {
        Harness h;
        h.up();
        h.policy.disconnected({}, h.now);
        h.policy.network_changed(h.now);
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::RouteChanged);
        ASSERT_EQ(h.requested, 2u);
        ASSERT_TRUE(std::holds_alternative<Reconnecting>(h.policy.phase()));
        const auto [oldTokenTimer, oldTokenDeadline] = h.timers.at(Reconnect::Timer::Token);

        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::RouteChanged);
        ASSERT_EQ(h.requested, 3u);
        h.policy.timer(Reconnect::Timer::Token, oldTokenTimer, oldTokenDeadline);
        h.fire(Reconnect::Timer::NetworkSettle);
        h.policy.token(2, handlers::LiveKitToken{.url = "ws://test", .token = "old"}, h.now);
        EXPECT_EQ(h.joins, 1);
        EXPECT_EQ(h.resumes, 0);

        h.access();
        EXPECT_EQ(h.joins, 2);
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        EXPECT_EQ(h.disconnects, 0);
    }
    TEST(Reconnect, TokenTimeoutAndStaleNetworkTimer) {
        Harness h;
        h.policy.join(h.now);
        h.fire(Reconnect::Timer::Token);
        EXPECT_EQ(std::get<Ended>(h.policy.phase()).why, EndReason::TokenUnavailable);
        h.access();
        EXPECT_EQ(h.joins, 0);
        h.up();
        h.policy.network_changed(h.now);
        auto old = h.timers.at(Reconnect::Timer::NetworkSettle);
        h.policy.leave();
        h.policy.timer(Reconnect::Timer::NetworkSettle, old.first, old.second);
        EXPECT_EQ(h.resumes, 0);
    }

    TEST(Reconnect, OldConnectionCannotInterruptFullRejoinOrItsBackoff) {
        Harness h;
        h.up();
        h.policy.rejoin_requested(h.now);
        const auto request = h.requested;
        const auto timeout = h.timers.at(Reconnect::Timer::Token);
        h.policy.rejoin_requested(h.now);
        h.policy.resume_requested(h.now);
        h.policy.disconnected({}, h.now);
        EXPECT_EQ(h.requested, request);
        EXPECT_EQ(h.timers.at(Reconnect::Timer::Token), timeout);
        h.fire(Reconnect::Timer::Token);
        const auto retry = h.timers.at(Reconnect::Timer::Retry);
        h.policy.resume_requested(h.now);
        h.policy.rejoin_requested(h.now);
        EXPECT_EQ(h.requested, request);
        EXPECT_EQ(h.timers.at(Reconnect::Timer::Retry), retry);
        h.fire(Reconnect::Timer::Retry);
        h.access();
        h.policy.connected();
        EXPECT_EQ(h.joins, 2);
        EXPECT_EQ(h.resumes, 0);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }

    TEST(Reconnect, NetworkRecoveryWakesRetriesWithoutExtendingResumeBudget) {
        Harness h;
        h.up();
        h.policy.disconnected({}, h.now);
        const auto budget = h.timers.at(Reconnect::Timer::ResumeBudget);
        h.policy.network_changed(h.now);
        h.fire(Reconnect::Timer::NetworkSettle);
        EXPECT_EQ(h.resumes, 1);
        EXPECT_EQ(h.timers.at(Reconnect::Timer::ResumeBudget), budget);
        h.fire(Reconnect::Timer::Retry);
        EXPECT_EQ(h.resumes, 1);
        h.fire(Reconnect::Timer::ResumeBudget);
        h.fire(Reconnect::Timer::Token);
        const auto requested = h.requested;
        h.policy.network_changed(h.now);
        h.fire(Reconnect::Timer::NetworkSettle);
        EXPECT_EQ(h.requested, requested + 1);
        h.fire(Reconnect::Timer::Retry);
        EXPECT_EQ(h.requested, requested + 1);
        h.access();
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }

    TEST(Reconnect, MigrationKeepsConnectedPhaseAndUsesMigratePort) {
        Harness h;
        h.up();
        h.order.clear();

        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::Migration);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        EXPECT_EQ(h.order, (std::vector<std::string>{"token"}));

        // Duplicate migration signal while token is in flight must be ignored cleanly
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::Migration);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        EXPECT_EQ(h.order, (std::vector<std::string>{"token"}));

        h.access();
        EXPECT_EQ(h.migrations, 1);
        EXPECT_EQ(h.joins, 1);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));

        // Duplicate migration signal while standby is dialing must also be ignored
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::Migration);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        EXPECT_EQ(h.migrations, 1);

        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }

    TEST(Reconnect, RedundantRejoinDoesNotTurnPendingMigrationIntoADestructiveDial) {
        Harness h;
        h.up();
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::Migration);
        h.policy.rejoin_requested(h.now);
        h.fire(Reconnect::Timer::Token);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        h.policy.rejoin_requested(h.now);
        h.fire(Reconnect::Timer::Retry);
        h.access();
        EXPECT_EQ(h.migrations, 1);
        EXPECT_EQ(h.joins, 1);
    }

    TEST(Reconnect, RetryFailedStandbyWithoutInterruptingTheConnectedPrimary) {
        Harness h;
        h.up();
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::Migration);
        h.fire(Reconnect::Timer::Token);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        h.fire(Reconnect::Timer::Retry);
        h.access();
        h.policy.disconnected({}, h.now);
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
        h.primary_connected = false;
        h.policy.disconnected({}, h.now);
        EXPECT_TRUE(std::holds_alternative<Reconnecting>(h.policy.phase()));
        h.fire(Reconnect::Timer::Retry);
        h.access();
        EXPECT_EQ(h.migrations, 2);
        EXPECT_EQ(h.disconnects, 0);
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }

    TEST(Reconnect, MigrationDuringInitialJoinTriggersFreshConnectionInsteadOfStalling) {
        Harness h;
        h.policy.join(h.now);
        ASSERT_EQ(h.requested, 1u);
        h.access();
        ASSERT_EQ(h.joins, 1);
        ASSERT_EQ(h.migrations, 0);

        // MIGRATION + RECONNECT arrives before the initial join completes (Stage::Joining, migrating_ == false).
        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::Migration);
        EXPECT_EQ(h.requested, 2u);
        EXPECT_TRUE(std::holds_alternative<Connecting>(h.policy.phase()));

        // Fresh token must dial via connect(), not migrate().
        h.access();
        EXPECT_EQ(h.joins, 2);
        EXPECT_EQ(h.migrations, 0);
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }

    TEST(Reconnect, EndingDuringMigrationClearsMigrationStateForNextJoin) {
        Harness h;
        h.up();
        ASSERT_EQ(h.joins, 1);
        ASSERT_EQ(h.migrations, 0);

        h.policy.rejoin_requested(h.now, Reconnect::RejoinReason::Migration);
        h.policy.server_disconnect(1000);
        EXPECT_EQ(std::get<Ended>(h.policy.phase()).why, EndReason::Disconnected);

        h.policy.join(h.now);
        h.access();
        EXPECT_EQ(h.joins, 2);
        EXPECT_EQ(h.migrations, 0);
        h.policy.connected();
        EXPECT_TRUE(std::holds_alternative<Connected>(h.policy.phase()));
    }
} // namespace
