#include "api/activities/service.hpp"
#include "api_fixtures.hpp"
#include "config.hpp"
#include "driscord/version.hpp"
#include "fake_api.hpp"
#include "fake_gateway.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
    using namespace driscord;
    using Service = activities::ActivityService;
    using Phase = Service::Phase;
    using namespace std::chrono_literals;

    const handlers::ServerId kServer{2};
    const handlers::ChannelId kChannel{10};

    rfl::Generic object(const std::string& json = R"({"move":{"x":4,"y":2}})") {
        return *api::parse<rfl::Generic>(json);
    }

    handlers::ActivityLaunch launch(const std::string& id = "activity-one") {
        return {.activity_id = id,
                .app_id = "board",
                .app_name = "Board game",
                .url = "https://apps.example.test/board/index.html",
                .origin = "https://apps.example.test",
                .sdk_version = 1};
    }

    handlers::ActivityApp app() {
        return {.app_id = "board",
                .name = "Board game",
                .url = launch().url,
                .origin = launch().origin,
                .sdk_version = 1};
    }

    class ActivityServiceTest : public testing::Test {
    protected:
        struct Wake {
            Service::Clock::time_point at;
            std::function<void()> wake;
        };

        void SetUp() override {
            service = std::make_unique<Service>(
                handlers::RestApi{transport},
                socket,
                "https://api.example.test",
                Service::Ports{
                    .token =
                        [this](api::Freshness freshness, Service::TokenDone done) {
                            token_freshness.push_back(freshness);
                            tokens.push_back(std::move(done));
                        },
                    .wake = [this](Service::Clock::time_point at,
                                   std::function<void()> wake) { wakes.push_back({at, std::move(wake)}); },
                    .now = [this] { return now; },
                    .wall_now = [] { return api::WallClock::time_point(10'000s); },
                    .voice_ready = [this] { return voice_ready; },
                },
                Service::Listener{
                    .changed = [this] { ++changes; },
                    .availability = [this] { ++availability_changes; },
                    .snapshot = [this](const auto& snapshot) { snapshots.push_back(snapshot); },
                    .ack = [this](const auto& ack) { acknowledgements.push_back(ack); },
                    .error = [this](const auto& error) { errors.push_back(error); },
                });
        }

        handlers::ListActivities list() const {
            return {.server_id = service->server(),
                    .channel_id = service->channel(),
                    .client_version = std::string(kVersionCore),
                    .client_beta = !kReleaseVersion};
        }
        handlers::JoinActivity join() const {
            const auto pending = transport.asked<handlers::JoinActivity>();
            if (!pending.empty())
                return pending.back();
            return {.server_id = service->server(),
                    .channel_id = service->channel(),
                    .body = {.app_id = "board",
                             .listener = service->participation() == Service::Participation::Listener,
                             .client_version = std::string(kVersionCore),
                             .client_beta = !kReleaseVersion}};
        }

        void authorize_mutation(const std::string& token = "activity-bearer-a") {
            for (;;) {
                ASSERT_FALSE(tokens.empty());
                const auto previous = tokens.size();
                auto done = std::move(tokens.back());
                tokens.pop_back();
                done(token);
                if (tokens.size() < previous)
                    return;
            }
        }

        template<class Action>
        void authenticated(Action action) {
            const auto previous = tokens.size();
            action();
            if (tokens.size() > previous)
                authorize_mutation();
        }

        void join_app() {
            authenticated([this] { service->join("board"); });
        }
        void choose_running_while_connecting() {
            service->update_availability({.server_id = kServer,
                                          .channel_id = kChannel,
                                          .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                                                .app_id = "board",
                                                                                .app_name = "Board game",
                                                                                .participant_count = 2}});
            voice_ready = false;
            service->set_call(1, kServer, kChannel);
            service->join_available("board");
            voice_ready = true;
            refresh_activity();
        }
        void fail_join_for_missing_voice_participant() {
            transport.reply(handlers::encode(join()),
                            {.status = 403, .body = R"({"detail":"Active voice participation required"})"});
        }
        void leave_activity() {
            authenticated([this] { service->leave(); });
        }
        void refresh_activity() {
            authenticated([this] { service->refresh(); });
        }
        void clear_voice() {
            authenticated([this] { service->clear_call(); });
        }
        void switch_voice() {
            authenticated([this] { service->set_call(2, handlers::ServerId{3}, handlers::ChannelId{11}); });
        }

        void list_apps() {
            service->set_call(1, kServer, kChannel);
            service->list_apps();
            transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        }

        void connect(const std::string& token = "native-token") {
            list_apps();
            join_app();
            transport.answer(join(), launch());
            ASSERT_EQ(tokens.size(), 1u);
            std::exchange(tokens, {}).front()(token);
            ASSERT_TRUE(socket.is_open());
        }

        handlers::ActivitySnapshotFrame snapshot(std::int64_t revision = 1, const std::string& id = "activity-one") {
            return {.activity_id = id,
                    .app_id = "board",
                    .revision = revision,
                    .server_time_ms = 100'000,
                    .participants = {{.user_id = handlers::UserId{1}}, {.user_id = handlers::UserId{5}}},
                    .state = object(R"({"turn":1,"pieces":["rook","king"]})")};
        }

        void ready(const std::string& token = "native-token") {
            connect(token);
            frame(snapshot());
            ASSERT_EQ(service->phase(), Phase::Ready);
        }

        void frame(const handlers::ActivityServerFrame& frame) { socket.frame(api::write(frame)); }

        void advance(std::chrono::milliseconds delta) {
            now += delta;
            for (;;) {
                auto found = std::ranges::find_if(wakes, [this](const auto& wake) { return wake.at <= now; });
                if (found == wakes.end())
                    return;
                auto wake = std::move(found->wake);
                wakes.erase(found);
                wake();
            }
        }

        test_support::FakeApi transport;
        test_support::FakeGatewaySocket socket;
        Service::Clock::time_point now{};
        std::vector<Service::TokenDone> tokens;
        std::vector<api::Freshness> token_freshness;
        std::vector<Wake> wakes;
        std::vector<handlers::ActivitySnapshotFrame> snapshots;
        std::vector<handlers::ActivityAckFrame> acknowledgements;
        std::vector<handlers::ActivityErrorFrame> errors;
        int changes = 0;
        int availability_changes = 0;
        bool voice_ready = true;
        std::unique_ptr<Service> service;
    };

    TEST(ActivityDisplayName, LocalizesOnlyAppNamesAndPreservesCustomPreviewTitles) {
        handlers::ActivitySummary summary{.app_name = "Board"};
        EXPECT_EQ(activities::preview_title(summary, true), "Board");
        summary.name_ru = "Доска";
        summary.preview.emplace().title = "Board";
        EXPECT_EQ(activities::preview_title(summary, true), "Доска");
        EXPECT_EQ(activities::preview_title(summary, false), "Board");
        summary.preview->title = "Round 3";
        EXPECT_EQ(activities::preview_title(summary, true), "Round 3");
    }

    TEST_F(ActivityServiceTest, ParticipantPopupsOnlyAnnounceFreshEventsOncePerActivity) {
        handlers::ActivitySummary summary{.activity_id = "session-a",
                                          .app_id = "board",
                                          .app_name = "Board",
                                          .participant_count = 1};
        summary.participant_user_ids = {handlers::UserId{42}};
        auto& preview = summary.preview.emplace();
        preview.title = "Board";
        auto& events = preview.popups.emplace();
        auto& event = events.emplace_back();
        event.user_id = summary.participant_user_ids.front();
        event.sequence = 1;
        event.created_ms = 9'999'000;
        event.marks.emplace_back().label = "12";
        const auto update = [&] {
            return service->update_availability({.server_id = kServer, .channel_id = kChannel, .activity = summary});
        };
        const auto first = update();
        ASSERT_EQ(first.size(), 1u);
        EXPECT_EQ(first.front().duration_ms, 4000);
        EXPECT_TRUE(update().empty());
        summary.activity_id = "session-b";
        EXPECT_EQ(update().size(), 1u);
        event.sequence++;
        event.created_ms = 9'995'000;
        EXPECT_TRUE(update().empty());
        event.sequence++;
        event.created_ms = 10'000'000;
        summary.participant_user_ids.clear();
        EXPECT_TRUE(update().empty());
    }

    TEST_F(ActivityServiceTest, PluralAvailabilityReplacesWholeChannelAndOverridesLegacyProjection) {
        const handlers::ActivitySummary board{.activity_id = "activity-board",
                                              .app_id = "board",
                                              .app_name = "Board",
                                              .participant_count = 2};
        const handlers::ActivitySummary music{.activity_id = "activity-music",
                                              .app_id = "music",
                                              .app_name = "Music",
                                              .participant_count = 3};
        service->update_availability({.server_id = kServer, .channel_id = kChannel, .activity = board});
        ASSERT_NE(service->availability(kServer, kChannel, "board"), nullptr);
        service->update_availability(
            {.server_id = kServer, .channel_id = kChannel, .activity = board, .activities = std::vector{board, music}});
        ASSERT_EQ(service->availability().at({kServer, kChannel}).size(), 2U);
        EXPECT_EQ(service->availability(kServer, kChannel, "music")->activity_id, "activity-music");
        service->update_availability(
            {.server_id = kServer, .channel_id = kChannel, .activity = board, .activities = std::vector{music}});
        EXPECT_EQ(service->availability(kServer, kChannel, "board"), nullptr);
        EXPECT_NE(service->availability(kServer, kChannel, "music"), nullptr);
        service->update_availability({.server_id = kServer,
                                      .channel_id = kChannel,
                                      .activity = board,
                                      .activities = std::vector<handlers::ActivitySummary>{}});
        EXPECT_EQ(service->availability(kServer, kChannel), nullptr);
        EXPECT_TRUE(service->availability().empty());
        service->replace_availability(
            {{.server_id = kServer, .channel_id = kChannel, .activities = std::vector{board, music}}});
        EXPECT_EQ(service->availability().at({kServer, kChannel}).size(), 2U);
        service->replace_availability({});
        EXPECT_TRUE(service->availability().empty());
    }

    TEST_F(ActivityServiceTest, IndependentServicesKeepSiblingSocketAndCommandsWhenOneLeaves) {
        ready();
        test_support::FakeGatewaySocket sibling_socket;
        std::vector<Service::TokenDone> sibling_tokens;
        Service sibling(
            handlers::RestApi{transport},
            sibling_socket,
            "https://api.example.test",
            {.token = [&](api::Freshness, Service::TokenDone done) { sibling_tokens.push_back(std::move(done)); },
             .wake = [](auto, auto) {}},
            {});
        sibling.set_call(1, kServer, kChannel);
        auto other = app();
        other.app_id = "music";
        sibling.set_apps({other});
        sibling.join("music");
        ASSERT_EQ(sibling_tokens.size(), 1U);
        std::exchange(sibling_tokens, {}).front()("native-token");
        auto other_launch = launch("activity-music");
        other_launch.app_id = "music";
        const auto pending_joins = transport.asked<handlers::JoinActivity>();
        ASSERT_FALSE(pending_joins.empty());
        const auto other_join = pending_joins.back();
        transport.answer(other_join, other_launch);
        ASSERT_EQ(sibling_tokens.size(), 1U);
        std::exchange(sibling_tokens, {}).front()("native-token");
        auto other_snapshot = snapshot(1, "activity-music");
        other_snapshot.app_id = "music";
        sibling_socket.frame(api::write(handlers::ActivityServerFrame{other_snapshot}));
        ASSERT_EQ(sibling.phase(), Phase::Ready);
        leave_activity();
        EXPECT_FALSE(socket.is_open());
        EXPECT_TRUE(sibling_socket.is_open());
        EXPECT_EQ(sibling.phase(), Phase::Ready);
        EXPECT_TRUE(sibling.send_command(sibling.generation(), "sibling-command", object()));
        service->end();
        EXPECT_TRUE(sibling_socket.is_open());
        sibling.end();
        EXPECT_FALSE(sibling_socket.is_open());
    }

    TEST_F(ActivityServiceTest, PrivateResourcesUseFreshNativeAuthorizationAndNeverTheSharedSocket) {
        ready();
        std::optional<std::expected<rfl::Generic, std::string>> result;
        const handlers::ActivityResourceRequest body{
            .resource_path = "private/complete",
            .payload = object(R"({"request":"opaque","callbackUrl":"https://callback.example.test/#code=private"})")};
        ASSERT_TRUE(service->request_resource(service->generation(), body, [&result](auto reply) {
            result = std::move(reply);
        }));
        EXPECT_FALSE(result);
        EXPECT_TRUE(transport.asked<handlers::PostActivityResource>().empty());
        ASSERT_EQ(tokens.size(), 1u);
        EXPECT_EQ(token_freshness.back(), api::Freshness::Fresh);
        std::exchange(tokens, {}).front()("private-native-token");
        const auto requests = transport.asked<handlers::PostActivityResource>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().activity_id, "activity-one");
        EXPECT_EQ(requests.front().body.resource_path, "private/complete");
        EXPECT_EQ(api::write(requests.front().body.payload), api::write(body.payload));
        EXPECT_TRUE(socket.sent.empty());
        transport.answer(requests.front(), object(R"({"connected":true})"));
        ASSERT_TRUE(result);
        ASSERT_TRUE(*result);
        EXPECT_EQ(api::write(**result), R"({"connected":true})");
    }

    TEST_F(ActivityServiceTest, PrivateResourceRequestsCannotOutliveTheirActivityOrUseMissingTokens) {
        ready();
        const handlers::ActivityResourceRequest body{.resource_path = "private/complete", .payload = object("{}")};
        std::optional<std::expected<rfl::Generic, std::string>> result;
        ASSERT_TRUE(service->request_resource(service->generation(), body, [&result](auto reply) {
            result = std::move(reply);
        }));
        std::exchange(tokens, {}).front()(std::nullopt);
        ASSERT_TRUE(result);
        ASSERT_FALSE(*result);
        EXPECT_EQ(result->error(), "unauthorized");
        result.reset();
        ASSERT_TRUE(service->request_resource(service->generation(), body, [&result](auto reply) {
            result = std::move(reply);
        }));
        auto token = std::exchange(tokens, {}).front();
        service->end();
        token("private-native-token");
        EXPECT_FALSE(result);
        EXPECT_TRUE(transport.asked<handlers::PostActivityResource>().empty());
    }

    TEST_F(ActivityServiceTest, PrivateResourcesRequireTheCurrentReadyParticipant) {
        ready();
        const handlers::ActivityResourceRequest body{.resource_path = "private/complete", .payload = object("{}")};
        EXPECT_FALSE(service->request_resource(service->generation() + 1, body, [](auto) {}));
        voice_ready = false;
        EXPECT_FALSE(service->request_resource(service->generation(), body, [](auto) {}));
        voice_ready = true;
        service->set_participation(Service::Participation::Listener);
        const auto denied = service->request_resource(service->generation(), body, [](auto) {});
        ASSERT_FALSE(denied);
        EXPECT_EQ(denied.error(), "not_participating");
    }

    TEST_F(ActivityServiceTest, AVoiceCallListsAppsWithoutJoiningOrOpeningABrowserSession) {
        service->set_call(1, kServer, kChannel);
        EXPECT_TRUE(transport.asked().empty());
        EXPECT_FALSE(service->launch());
        service->list_apps();
        EXPECT_EQ(service->phase(), Phase::Listing);
        EXPECT_EQ(transport.count(list()), 1u);
        transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_EQ(service->apps().size(), 1u);
        EXPECT_TRUE(socket.opened.empty());
        EXPECT_TRUE(tokens.empty());
    }

    TEST_F(ActivityServiceTest, CachedAppsCanStartWhileOneCatalogRefreshIsPending) {
        list_apps();
        service->list_apps();
        service->list_apps();
        EXPECT_EQ(transport.count(list()), 1u);
        EXPECT_EQ(service->phase(), Phase::Idle);

        join_app();
        ASSERT_EQ(transport.count(join()), 1u);
        transport.answer(list(), {.apps = {}, .activity = std::nullopt});
        EXPECT_EQ(service->phase(), Phase::Joining);
        EXPECT_EQ(service->apps().size(), 1u);
        EXPECT_TRUE(errors.empty());
    }

    TEST_F(ActivityServiceTest, ATimeoutKeepsTheCatalogUntilAnAuthoritativeRefresh) {
        list_apps();
        service->list_apps();
        transport.fail(list());
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_EQ(service->apps().size(), 1u);
        EXPECT_TRUE(errors.empty());

        service->list_apps();
        transport.answer(list(), {.apps = {}, .activity = std::nullopt});
        EXPECT_TRUE(service->apps().empty());
        service->list_apps();
        EXPECT_EQ(service->phase(), Phase::Listing);
        transport.fail(list());
        EXPECT_EQ(service->phase(), Phase::Idle);
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors.front().code, "list_failed");
    }

    TEST_F(ActivityServiceTest, ARefreshCannotEraseNewerGatewayAvailability) {
        list_apps();
        service->list_apps();
        service->update_availability({.server_id = kServer,
                                      .channel_id = kChannel,
                                      .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                                            .app_id = "board",
                                                                            .app_name = "Board game",
                                                                            .participant_count = 1}});
        auto renamed = app();
        renamed.name = "Updated";
        transport.answer(list(), {.apps = {renamed}, .activity = std::nullopt});

        ASSERT_EQ(service->apps().size(), 1u);
        EXPECT_EQ(service->apps().front().name, "Updated");
        ASSERT_TRUE(service->availability(kServer, kChannel, "board"));
        EXPECT_EQ(service->availability(kServer, kChannel, "board")->activity_id, "activity-one");
    }

    TEST_F(ActivityServiceTest, AChangedCallCannotReuseThePreviousCatalogOrItsPendingRefresh) {
        list_apps();
        service->list_apps();
        const auto old = list();
        switch_voice();
        service->list_apps();
        transport.answer(old, {.apps = {app()}, .activity = std::nullopt});
        EXPECT_TRUE(service->apps().empty());
        EXPECT_EQ(service->phase(), Phase::Listing);

        transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        service->list_apps();
        transport.fail(list(), 403);
        EXPECT_TRUE(service->apps().empty());
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors.front().code, "list_failed");
    }

    TEST_F(ActivityServiceTest, OnlyAnExplicitStartMayCreateAnActivityAfterThePreviousOneClosed) {
        list_apps();
        join_app();
        auto request = transport.asked<handlers::JoinActivity>().back();
        EXPECT_FALSE(request.body.expected_activity_id);
        transport.answer(request, launch());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("native-token");
        frame(snapshot());
        voice_ready = false;
        service->suspend();
        // Keep the previous availability/launch: the gateway's null update
        // has not arrived when the server closes the final expired member.
        voice_ready = true;
        refresh_activity();
        const auto reconnect = transport.asked<handlers::JoinActivity>();
        ASSERT_EQ(reconnect.size(), 1u);
        ASSERT_TRUE(reconnect.front().body.expected_activity_id);
        EXPECT_EQ(*reconnect.front().body.expected_activity_id, "activity-one");
        transport.fail(reconnect.front(), 404);
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_FALSE(service->launch());
        advance(60s);
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        authenticated([this] { service->join("board"); });
        request = transport.asked<handlers::JoinActivity>().back();
        EXPECT_FALSE(request.body.expected_activity_id);
    }

    TEST_F(ActivityServiceTest, AnAppOmittedByTheServerCannotStart) {
        service->set_call(1, kServer, kChannel);
        service->list_apps();
        transport.answer(list(), {.apps = {}, .activity = std::nullopt});
        EXPECT_TRUE(service->apps().empty());
        service->join("board");
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        EXPECT_TRUE(tokens.empty());
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors.front().code, "unknown_app");
    }

    TEST_F(ActivityServiceTest, EveryAdmissionSendsTheRunningClientBuild) {
        service->set_call(1, kServer, kChannel);
        service->list_apps();
        const auto listings = transport.asked<handlers::ListActivities>();
        ASSERT_EQ(listings.size(), 1u);
        EXPECT_EQ(listings.front().client_version, kVersionCore);
        EXPECT_EQ(listings.front().client_beta, !kReleaseVersion);
        transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        join_app();
        const auto admissions = transport.asked<handlers::JoinActivity>();
        ASSERT_EQ(admissions.size(), 1u);
        EXPECT_EQ(admissions.front().body.client_version, kVersionCore);
        EXPECT_EQ(admissions.front().body.client_beta, !kReleaseVersion);
        transport.answer(admissions.front(), launch());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("native-token");
        const auto target =
            handlers::activity_socket("activity-one",
                                      {.client_version = std::string(kVersionCore), .client_beta = !kReleaseVersion});
        ASSERT_EQ(socket.opened.size(), 1u);
        EXPECT_EQ(socket.opened.front().first, "wss://api.example.test" + target);
    }

    TEST_F(ActivityServiceTest, AnAvailabilityJoinRetainsTheObservedSessionAcrossRetries) {
        service->set_call(1, kServer, kChannel);
        service->update_availability({.server_id = kServer,
                                      .channel_id = kChannel,
                                      .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                                            .app_id = "board",
                                                                            .app_name = "Board game",
                                                                            .participant_count = 1}});
        voice_ready = false;
        service->join_available("board");
        voice_ready = true;
        refresh_activity();
        auto request = transport.asked<handlers::JoinActivity>().back();
        ASSERT_EQ(request.body.expected_activity_id, std::optional<std::string>("activity-one"));
        service->update_availability({.server_id = kServer, .channel_id = kChannel, .activity = std::nullopt});
        transport.fail(request, 503);
        advance(60s);
        authorize_mutation();
        request = transport.asked<handlers::JoinActivity>().back();
        EXPECT_EQ(request.body.expected_activity_id, std::optional<std::string>("activity-one"));
    }

    TEST_F(ActivityServiceTest, AnUnconfirmedInitialAdmissionIsCancelledOnVoiceLossInsteadOfRestarted) {
        list_apps();
        join_app();
        const auto pending = transport.asked<handlers::JoinActivity>().back();
        voice_ready = false;
        service->suspend();
        voice_ready = true;
        service->refresh();
        transport.answer(pending, launch());
        authorize_mutation();
        const handlers::LeaveActivity cleanup{.server_id = kServer,
                                              .channel_id = kChannel,
                                              .activity_id = "activity-one"};
        ASSERT_EQ(transport.count(cleanup), 1u);
        transport.done(cleanup);
        advance(60s);
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        EXPECT_FALSE(service->launch());
        EXPECT_EQ(service->phase(), Phase::Idle);
    }

    TEST_F(ActivityServiceTest, ListingTheSwitcherKeepsTheCurrentPlayerAndParticipationAlive) {
        ready();
        const auto generation = service->generation();
        const auto connections = socket.opened.size();
        service->list_apps();
        EXPECT_EQ(service->phase(), Phase::Ready);
        transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        EXPECT_EQ(service->phase(), Phase::Ready);
        EXPECT_EQ(service->generation(), generation);
        EXPECT_EQ(socket.opened.size(), connections);
        EXPECT_TRUE(service->launch());
        EXPECT_TRUE(service->snapshot());
        EXPECT_TRUE(socket.is_open());
        EXPECT_TRUE(transport.asked<handlers::LeaveActivity>().empty());
    }

    TEST_F(ActivityServiceTest, RunningActivityChoiceWaitsForTheSelectedVoiceChannelToConnect) {
        service->update_availability({.server_id = kServer,
                                      .channel_id = kChannel,
                                      .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                                            .app_id = "board",
                                                                            .app_name = "Board game",
                                                                            .participant_count = 2}});
        voice_ready = false;
        service->set_call(1, kServer, kChannel);
        service->join_available("board");
        EXPECT_EQ(service->phase(), Phase::Joining);
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked().empty());
        voice_ready = true;
        refresh_activity();
        EXPECT_EQ(transport.count(join()), 1u);
        transport.answer(join(), launch());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("native-token");
        EXPECT_TRUE(socket.is_open());
    }

    TEST_F(ActivityServiceTest, AnExplicitChoicePromotesAPendingListenerJoin) {
        service->set_call(1, kServer, kChannel);
        service->update_availability({.server_id = kServer,
                                      .channel_id = kChannel,
                                      .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                                            .app_id = "board",
                                                                            .app_name = "Board game",
                                                                            .participant_count = 0}});
        authenticated([this] { service->join_available("board", Service::Participation::Listener); });
        const auto pending = join();
        service->join_available("board");
        EXPECT_EQ(service->participation(), Service::Participation::Participant);
        transport.answer(pending, launch());
        authorize_mutation();
        EXPECT_TRUE(transport.asked<handlers::LeaveActivity>().empty());
        const auto explicit_join = join();
        ASSERT_FALSE(explicit_join.body.listener.value_or(false));
        EXPECT_EQ(explicit_join.body.expected_activity_id, std::optional<std::string>("activity-one"));
        ASSERT_EQ(transport.count(explicit_join), 1u);
        transport.answer(explicit_join, launch());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("explicit-token");
        frame(snapshot());
        EXPECT_EQ(service->phase(), Phase::Ready);
    }

    TEST_F(ActivityServiceTest, ParticipationChangesPreserveThePlayerAndSerializeTheLatestIntent) {
        ready();
        const auto generation = service->generation();
        const auto original_url = service->launch()->url;
        const auto connections = socket.opened.size();
        authenticated([this] { service->set_participation(Service::Participation::Listener); });
        const auto demote = join();
        ASSERT_TRUE(demote.body.listener.value_or(false));
        EXPECT_EQ(service->phase(), Phase::Ready);
        EXPECT_TRUE(socket.is_open());

        // Change intent while the first POST is in flight. Its response must
        // not delete the same lease or replace the still-playing browser.
        service->set_participation(Service::Participation::Participant);
        auto replacement = launch();
        replacement.url = "https://apps.example.test/new-unused-ticket";
        transport.answer(demote, replacement);
        authorize_mutation();
        const auto promote = join();
        ASSERT_FALSE(promote.body.listener.value_or(false));
        transport.answer(promote, replacement);
        EXPECT_TRUE(transport.asked<handlers::LeaveActivity>().empty());
        EXPECT_EQ(service->phase(), Phase::Ready);
        EXPECT_EQ(service->generation(), generation);
        EXPECT_EQ(service->launch()->url, original_url);
        ASSERT_TRUE(service->snapshot());
        EXPECT_EQ(service->snapshot()->revision, 1);
        EXPECT_EQ(socket.opened.size(), connections);
        EXPECT_TRUE(socket.is_open());
        EXPECT_TRUE(tokens.empty());
    }

    TEST_F(ActivityServiceTest, LeavingVoiceDuringAModeChangeCleansTheLeaseWithoutReopening) {
        ready();
        const auto connections = socket.opened.size();
        authenticated([this] { service->set_participation(Service::Participation::Listener); });
        const auto pending = join();
        clear_voice();
        transport.answer(pending, launch());
        authorize_mutation();
        const handlers::LeaveActivity cleanup{.server_id = kServer,
                                              .channel_id = kChannel,
                                              .activity_id = "activity-one"};
        ASSERT_EQ(transport.count(cleanup), 1u);
        transport.done(cleanup);
        EXPECT_FALSE(service->launch());
        EXPECT_FALSE(socket.is_open());
        EXPECT_EQ(socket.opened.size(), connections);
        EXPECT_EQ(service->phase(), Phase::Unavailable);
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
    }

    TEST_F(ActivityServiceTest, ListenerModeSurvivesVoiceRebinding) {
        ready();
        authenticated([this] { service->set_participation(Service::Participation::Listener); });
        transport.answer(join(), launch());
        voice_ready = false;
        service->suspend();
        voice_ready = true;
        refresh_activity();
        const auto rebound = join();
        ASSERT_TRUE(rebound.body.listener.value_or(false));
        ASSERT_EQ(transport.count(rebound), 1u);
        transport.answer(rebound, launch());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("rebound-listener-token");
        frame(snapshot(3));
        EXPECT_EQ(service->phase(), Phase::Ready);
        EXPECT_EQ(service->participation(), Service::Participation::Listener);
    }

    TEST_F(ActivityServiceTest, ParticipationChangeWhileConnectingPreservesThePendingSocket) {
        connect();
        const auto generation = service->generation();
        const auto connections = socket.opened.size();
        authenticated([this] { service->set_participation(Service::Participation::Listener); });
        auto replacement = launch();
        replacement.url = "https://apps.example.test/unused-ticket";
        transport.answer(join(), replacement);
        EXPECT_EQ(service->phase(), Phase::Connecting);
        EXPECT_EQ(service->generation(), generation);
        EXPECT_EQ(service->launch()->url, launch().url);
        EXPECT_EQ(socket.opened.size(), connections);
        frame(snapshot());
        EXPECT_EQ(service->phase(), Phase::Ready);
    }

    TEST_F(ActivityServiceTest, ManualStartRetriesWhenVoiceVerificationLagsBehindTheClient) {
        list_apps();
        join_app();
        transport.reply(handlers::encode(join()),
                        {.status = 403, .body = R"({"code":"voice_participation_required"})"});
        EXPECT_TRUE(errors.empty());
        ASSERT_EQ(service->phase(), Phase::Reconnecting);

        advance(1s);
        authorize_mutation();
        transport.answer(join(), launch());
        ASSERT_TRUE(service->launch());
        EXPECT_EQ(service->phase(), Phase::Connecting);
    }

    TEST_F(ActivityServiceTest, UnsupportedClientIsRejectedWithoutWaitingForVoiceVerification) {
        choose_running_while_connecting();
        transport.reply(handlers::encode(join()), {.status = 403, .body = R"({"code":"activity_unsupported_client"})"});
        EXPECT_EQ(service->phase(), Phase::Idle);
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors.back().code, "join_failed");
        advance(60s);
        EXPECT_TRUE(tokens.empty());
    }

    TEST_F(ActivityServiceTest, RunningActivityActivationRetriesVoiceVerificationAndKeepsPendingVisible) {
        choose_running_while_connecting();
        ASSERT_EQ(transport.count(join()), 1u);
        fail_join_for_missing_voice_participant();
        EXPECT_EQ(service->phase(), Phase::Reconnecting);
        EXPECT_TRUE(errors.empty());
        EXPECT_TRUE(tokens.empty());

        advance(999ms);
        EXPECT_TRUE(tokens.empty());
        advance(1ms);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        transport.answer(join(), launch());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("native-token");
        EXPECT_TRUE(socket.is_open());
    }

    TEST_F(ActivityServiceTest, RunningActivityActivationStopsAfterBoundedVoiceVerificationRetries) {
        choose_running_while_connecting();
        ASSERT_EQ(transport.count(join()), 1u);
        fail_join_for_missing_voice_participant();
        advance(1s);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        fail_join_for_missing_voice_participant();
        advance(2s);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        fail_join_for_missing_voice_participant();

        EXPECT_EQ(service->phase(), Phase::Idle);
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors.back().code, "join_failed");
        advance(60s);
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
    }

    TEST_F(ActivityServiceTest, LeavingVoiceCancelsPendingRunningActivityActivationRetry) {
        choose_running_while_connecting();
        ASSERT_EQ(transport.count(join()), 1u);
        fail_join_for_missing_voice_participant();
        EXPECT_EQ(service->phase(), Phase::Reconnecting);

        clear_voice();
        EXPECT_EQ(service->phase(), Phase::Unavailable);
        advance(60s);
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
    }

    TEST_F(ActivityServiceTest, RunningChoiceDoesNotJoinAnotherChannelsActivityAndIsCancelledOnVoiceLeave) {
        service->update_availability({.server_id = kServer,
                                      .channel_id = kChannel,
                                      .activity = handlers::ActivitySummary{.activity_id = "activity-one",
                                                                            .app_id = "board",
                                                                            .app_name = "Board game",
                                                                            .participant_count = 2}});
        service->set_call(1, handlers::ServerId{3}, handlers::ChannelId{11});
        service->join_available("board");
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_TRUE(tokens.empty());
        voice_ready = false;
        service->set_call(2, kServer, kChannel);
        service->join_available("board");
        EXPECT_EQ(service->phase(), Phase::Joining);
        clear_voice();
        voice_ready = true;
        service->refresh();
        EXPECT_EQ(service->phase(), Phase::Unavailable);
        EXPECT_TRUE(transport.asked().empty());
        EXPECT_TRUE(tokens.empty());
    }

    TEST_F(ActivityServiceTest, JoinsOnlyARegisteredAppAndUsesNativeAuthorization) {
        list_apps();
        service->join("unknown");
        EXPECT_TRUE(transport.asked().empty());
        join_app();
        EXPECT_EQ(transport.count(join()), 1u);
        ASSERT_TRUE(transport.options(join()));
        EXPECT_EQ(transport.options(join())->bearer_token, "activity-bearer-a");
        transport.answer(join(), launch());
        tokens.back()("private-access-token");
        ASSERT_EQ(socket.opened.size(), 1u);
        EXPECT_EQ(socket.opened.front().first,
                  "wss://api.example.test" + handlers::activity_socket("activity-one",
                                                                       {.client_version = std::string(kVersionCore),
                                                                        .client_beta = !kReleaseVersion}));
        EXPECT_EQ(socket.opened.front().second, "private-access-token");
        EXPECT_TRUE(snapshots.empty());
    }

    TEST_F(ActivityServiceTest, AnOutdatedConditionalJoinReportsTheChangedInstanceWithoutRetryingIt) {
        list_apps();
        auto previous = handlers::ActivitySummary{.activity_id = "activity-before-replacement",
                                                  .app_id = "board",
                                                  .app_name = "Board game",
                                                  .participant_count = 2};
        service->update_availability({.server_id = kServer, .channel_id = kChannel, .activity = previous});
        authenticated([this] { service->join_available("board"); });
        const auto stale_join = join();
        ASSERT_EQ(stale_join.body.expected_activity_id, std::optional<std::string>{previous.activity_id});
        transport.reply(handlers::encode(stale_join),
                        {.status = 409, .body = R"({"detail":"Activity instance changed"})"});
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_FALSE(service->launch());
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors.back().code, "activity_busy");
        EXPECT_NE(errors.back().message.find("changed"), std::string::npos);
        EXPECT_NE(errors.back().message.find("current instance"), std::string::npos);
        EXPECT_EQ(errors.back().message.find("Check the voice connection"), std::string::npos);
        advance(60s);
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        EXPECT_TRUE(voice_ready);
        previous.activity_id = "activity-current";
        service->update_availability({.server_id = kServer, .channel_id = kChannel, .activity = previous});
        authenticated([this] { service->join_available("board"); });
        EXPECT_EQ(join().body.expected_activity_id, std::optional<std::string>{"activity-current"});
    }

    TEST_F(ActivityServiceTest, LeavingVoiceClosesImmediatelyAndRejectsEveryLateCallback) {
        ready();
        ASSERT_TRUE(service->send_command(service->generation(), "move-1", object()));
        const auto stale = socket.attempts.back();
        const auto generation = service->generation();
        clear_voice();
        EXPECT_FALSE(socket.is_open());
        EXPECT_FALSE(service->launch());
        EXPECT_EQ(service->phase(), Phase::Unavailable);
        stale.on_message(api::write(handlers::ActivityServerFrame{snapshot(99)}));
        stale.on_closed({.code = 4003, .http_status = std::nullopt});
        advance(30s);
        EXPECT_EQ(snapshots.size(), 1u);
        EXPECT_TRUE(tokens.empty());
        EXPECT_FALSE(service->send_command(generation, "move-2", object()));
        EXPECT_EQ(
            transport.count(
                handlers::LeaveActivity{.server_id = kServer, .channel_id = kChannel, .activity_id = "activity-one"}),
            1u);
    }

    TEST_F(ActivityServiceTest, SwitchingVoiceWhileJoiningCompensatesALateJoinAndKeepsTheNewCall) {
        list_apps();
        join_app();
        const auto old_join = join();
        switch_voice();
        transport.answer(old_join, launch());
        authorize_mutation();
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_EQ(service->call(), 2u);
        EXPECT_EQ(service->server(), handlers::ServerId{3});
        EXPECT_EQ(service->channel(), handlers::ChannelId{11});
        EXPECT_FALSE(service->launch());
        EXPECT_TRUE(tokens.empty());
        EXPECT_EQ(transport.asked<handlers::LeaveActivity>().size(), 1u);
    }

    TEST_F(ActivityServiceTest, ATokenArrivingAfterLeavingCannotReopenTheSocket) {
        list_apps();
        join_app();
        transport.answer(join(), launch());
        leave_activity();
        tokens.back()("late-token");
        EXPECT_FALSE(socket.is_open());
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_EQ(service->call(), 1u);
    }

    TEST_F(ActivityServiceTest, OpaqueStateAndCommandsHaveNoNativeAppSemantics) {
        ready();
        EXPECT_EQ(api::write(service->snapshot()->state), R"({"turn":1,"pieces":["rook","king"]})");
        ASSERT_TRUE(service->send_command(service->generation(), "move-1", object()));
        ASSERT_EQ(socket.sent.size(), 1u);
        const auto command = api::parse<handlers::ActivityCommandFrame>(socket.sent.back());
        ASSERT_TRUE(command);
        EXPECT_EQ(command->type, handlers::ActivityCommandFrameType::AppMessage);
        EXPECT_EQ(command->request_id, "move-1");
        EXPECT_EQ(api::write(command->payload), api::write(object()));
        frame(handlers::ActivityAckFrame{.request_id = "move-1", .revision = 2});
        ASSERT_EQ(acknowledgements.size(), 1u);
        EXPECT_EQ(acknowledgements.front().request_id, "move-1");
        frame(handlers::ActivityAckFrame{.request_id = "unknown", .revision = 3});
        EXPECT_EQ(acknowledgements.size(), 1u);
    }

    TEST_F(ActivityServiceTest, ReconnectResnapshotsAndNeverReplaysCommands) {
        ready();
        ASSERT_TRUE(service->send_command(service->generation(), "move-1", object()));
        const auto old = socket.attempts.back();
        socket.closed_by_server({.code = 1006, .http_status = std::nullopt});
        EXPECT_EQ(service->phase(), Phase::Reconnecting);
        ASSERT_FALSE(errors.empty());
        EXPECT_EQ(errors.back().code, "disconnected");
        EXPECT_EQ(errors.back().request_id, "move-1");
        EXPECT_FALSE(service->send_command(service->generation(), "move-2", object()));
        advance(1s);
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("new-native-token");
        old.on_message(api::write(handlers::ActivityServerFrame{snapshot(100)}));
        frame(snapshot(3));
        EXPECT_EQ(service->phase(), Phase::Ready);
        EXPECT_EQ(service->snapshot()->revision, 3);
        EXPECT_EQ(socket.sent.size(), 1u);
        frame(handlers::ActivityAckFrame{.request_id = "move-1", .revision = 3});
        EXPECT_TRUE(acknowledgements.empty());
    }

    TEST_F(ActivityServiceTest, RejectsOtherActivitiesAndOlderRevisions) {
        ready();
        frame(snapshot(4));
        frame(snapshot(3));
        frame(snapshot(99, "other-activity"));
        auto other_app = snapshot(100);
        other_app.app_id = "another-app";
        frame(other_app);
        EXPECT_EQ(service->snapshot()->revision, 4);
        EXPECT_EQ(snapshots.size(), 2u);
    }

    TEST_F(ActivityServiceTest, RefreshKeepsTheSameActivityAndDisarmsTheOldConnectionAndCommands) {
        ready();
        const auto generation = service->generation();
        const auto old = socket.attempts.back();
        ASSERT_TRUE(service->send_command(generation, "move-1", object()));
        refresh_activity();
        EXPECT_EQ(service->phase(), Phase::Reconnecting);
        EXPECT_EQ(service->generation(), generation);
        ASSERT_TRUE(service->launch());
        EXPECT_EQ(service->launch()->activity_id, "activity-one");
        EXPECT_FALSE(socket.is_open());
        EXPECT_TRUE(tokens.empty());
        ASSERT_EQ(transport.count(join()), 1u);
        transport.answer(join(), launch());
        ASSERT_EQ(tokens.size(), 1u);
        EXPECT_EQ(token_freshness.back(), api::Freshness::Fresh);
        EXPECT_FALSE(service->send_command(generation, "move-2", object()));
        old.on_message(api::write(handlers::ActivityServerFrame{snapshot(100)}));
        EXPECT_EQ(service->snapshot()->revision, 1);
        std::exchange(tokens, {}).front()("refreshed-token");
        frame(snapshot(3));
        frame(handlers::ActivityAckFrame{.request_id = "move-1", .revision = 3});
        EXPECT_EQ(service->phase(), Phase::Ready);
        EXPECT_EQ(service->snapshot()->revision, 3);
        EXPECT_TRUE(acknowledgements.empty());
        EXPECT_EQ(socket.sent.size(), 1u);
    }

    TEST_F(ActivityServiceTest, ScopedCancellationRejectsPendingAcksWithoutDroppingTheAuthorizedSocket) {
        ready();
        ASSERT_TRUE(service->send_command(service->generation(), "move-1", object()));
        service->cancel_commands("voice_reconnecting", "The voice channel is reconnecting.");
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_EQ(errors.back().code, "voice_reconnecting");
        EXPECT_EQ(errors.back().request_id, "move-1");
        frame(handlers::ActivityAckFrame{.request_id = "move-1", .revision = 2});
        EXPECT_TRUE(acknowledgements.empty());
        EXPECT_TRUE(socket.is_open());
        EXPECT_EQ(service->phase(), Phase::Ready);
    }

    TEST_F(ActivityServiceTest, RevocationStopsTheActivityWithoutLeavingVoiceOrRetrying) {
        ready();
        socket.closed_by_server({.code = 4003, .http_status = std::nullopt});
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_EQ(service->call(), 1u);
        EXPECT_FALSE(service->launch());
        EXPECT_EQ(errors.back().code, "access_revoked");
        advance(60s);
        EXPECT_TRUE(tokens.empty());
        EXPECT_EQ(socket.opened.size(), 1u);
    }

    TEST_F(ActivityServiceTest, ScheduledTokenRenewalRetainsMediaUntilTheNewSnapshot) {
        connect(test_support::jwt(R"({"exp":10060})"));
        EXPECT_FALSE(service->media_authorized());
        frame(snapshot());
        ASSERT_TRUE(service->media_authorized());
        advance(60s - client_config::kGatewayRenewBefore);
        EXPECT_EQ(service->phase(), Phase::Reconnecting);
        EXPECT_FALSE(socket.is_open());
        EXPECT_TRUE(service->media_authorized());
        EXPECT_EQ(service->send_command(service->generation(), "during-renewal", object()).error(), "not_ready");

        advance(api::kBackoff.front());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("renewed-token");
        EXPECT_TRUE(socket.is_open());
        EXPECT_TRUE(service->media_authorized());
        frame(snapshot(2));
        EXPECT_EQ(service->phase(), Phase::Ready);
        EXPECT_TRUE(service->media_authorized());

        socket.closed_by_server({.code = 1006, .http_status = std::nullopt});
        EXPECT_FALSE(service->media_authorized());
    }

    TEST_F(ActivityServiceTest, UnconfirmedRenewalStopsAuthorizingMediaAtTokenExpiry) {
        ready(test_support::jwt(R"({"exp":10060})"));
        advance(60s - client_config::kGatewayRenewBefore);
        advance(client_config::kGatewayRenewBefore - 1s);
        ASSERT_TRUE(service->media_authorized());
        const auto previous_changes = changes;
        advance(1s);
        EXPECT_FALSE(service->media_authorized());
        EXPECT_GT(changes, previous_changes);
    }

    TEST_F(ActivityServiceTest, RevocationDuringTokenRenewalStopsAuthorizingMediaImmediately) {
        ready(test_support::jwt(R"({"exp":10060})"));
        advance(60s - client_config::kGatewayRenewBefore);
        advance(api::kBackoff.front());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("renewed-token");
        ASSERT_TRUE(service->media_authorized());
        socket.closed_by_server({.code = 4003, .http_status = std::nullopt});
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_FALSE(service->media_authorized());
        EXPECT_EQ(errors.back().code, "access_revoked");
    }

    TEST_F(ActivityServiceTest, VoiceSuspensionDuringTokenRenewalClearsMediaAuthorization) {
        ready(test_support::jwt(R"({"exp":10060})"));
        advance(60s - client_config::kGatewayRenewBefore);
        ASSERT_TRUE(service->media_authorized());
        voice_ready = false;
        service->suspend();
        EXPECT_FALSE(service->media_authorized());

        voice_ready = true;
        refresh_activity();
        EXPECT_FALSE(service->media_authorized());
    }

    TEST_F(ActivityServiceTest, ExpiredAuthorizationRenewsWithoutPuttingTokensInAppFrames) {
        ready();
        socket.closed_by_server({.code = 4001, .http_status = std::nullopt});
        ASSERT_EQ(tokens.size(), 1u);
        EXPECT_EQ(token_freshness.back(), api::Freshness::Renewed);
        tokens.back()("renewed-private-token");
        frame(snapshot(2));
        EXPECT_EQ(socket.opened.back().second, "renewed-private-token");
        EXPECT_TRUE(socket.sent.empty());
    }

    TEST_F(ActivityServiceTest, BoundsCommandsAndReportsTimeoutInsteadOfReplaying) {
        ready();
        EXPECT_FALSE(service->send_command(service->generation() - 1, "stale", object()));
        EXPECT_FALSE(service->send_command(service->generation(), "bad\nrequest", object()));
        const auto huge = object(R"({"text":")" + std::string(activity_config::kCommandBytes, 'x') + R"("})");
        EXPECT_FALSE(service->send_command(service->generation(), "large", huge));
        for (unsigned count = 0; count < activity_config::kCommandsPerSecond; ++count)
            ASSERT_TRUE(service->send_command(service->generation(), std::to_string(count), object()));
        EXPECT_EQ(service->send_command(service->generation(), "rate-limited", object()).error(), "rate_limited");
        advance(10s);
        EXPECT_EQ(socket.sent.size(), activity_config::kCommandsPerSecond);
        EXPECT_EQ(errors.size(), activity_config::kCommandsPerSecond);
        EXPECT_EQ(errors.front().code, "command_timeout");
        EXPECT_TRUE(service->send_command(service->generation(), "later", object()));
    }

    TEST_F(ActivityServiceTest, AvailabilitySnapshotsReplaceTheDirectoryAndIncrementalClearsAreApplied) {
        const handlers::ActivitySummary summary{.activity_id = "activity-one",
                                                .app_id = "board",
                                                .app_name = "Board game",
                                                .participant_count = 2};
        service->replace_availability({{.server_id = kServer, .channel_id = kChannel, .activity = summary}});
        ASSERT_NE(service->availability(kServer, kChannel), nullptr);
        EXPECT_EQ(service->availability(kServer, kChannel)->participant_count, 2);
        service->update_availability({.server_id = kServer, .channel_id = kChannel, .activity = std::nullopt});
        EXPECT_EQ(service->availability(kServer, kChannel), nullptr);
        service->replace_availability({{.server_id = kServer, .channel_id = kChannel, .activity = summary}});
        service->replace_availability({});
        EXPECT_EQ(service->availability(kServer, kChannel), nullptr);
    }

    TEST_F(ActivityServiceTest, EndingDuringJoinDisarmsLateRepliesAndRetainsNoSessionState) {
        list_apps();
        join_app();
        const auto request = join();
        service->end();
        transport.answer(request, launch());
        advance(60s);
        EXPECT_EQ(service->phase(), Phase::Ended);
        EXPECT_FALSE(service->launch());
        EXPECT_TRUE(service->apps().empty());
        EXPECT_TRUE(service->availability().empty());
        EXPECT_TRUE(socket.opened.empty());
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked().empty());
    }

    TEST_F(ActivityServiceTest, DestroyingTheServiceDisarmsSocketTokenAndTimerCallbacks) {
        ready();
        const auto old = socket.attempts.back();
        ASSERT_TRUE(service->send_command(service->generation(), "move-1", object()));
        refresh_activity();
        transport.answer(join(), launch());
        ASSERT_EQ(tokens.size(), 1u);
        const auto token = std::exchange(tokens, {}).front();
        const auto previous_changes = changes;
        const auto previous_errors = errors.size();
        service.reset();
        token("late-token");
        old.on_message(api::write(handlers::ActivityServerFrame{snapshot(100)}));
        old.on_closed({.code = 4003, .http_status = std::nullopt});
        advance(60s);
        EXPECT_FALSE(socket.is_open());
        EXPECT_EQ(socket.opened.size(), 1u);
        EXPECT_EQ(snapshots.size(), 1u);
        EXPECT_EQ(errors.size(), previous_errors);
        EXPECT_EQ(changes, previous_changes);
    }

    TEST_F(ActivityServiceTest, VoiceSuspensionClosesTheSocketAndRebindsParticipationBeforeReopening) {
        ready();
        const auto generation = service->generation();
        const auto old = socket.attempts.back();
        ASSERT_TRUE(service->send_command(generation, "pending", object()));
        voice_ready = false;
        service->suspend();
        EXPECT_FALSE(socket.is_open());
        EXPECT_EQ(service->generation(), generation);
        ASSERT_TRUE(service->launch());
        ASSERT_TRUE(service->snapshot());
        EXPECT_EQ(service->phase(), Phase::Reconnecting);
        EXPECT_EQ(errors.back().code, "voice_reconnecting");
        advance(60s);
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        voice_ready = true;
        refresh_activity();
        EXPECT_EQ(transport.count(join()), 1u);
        EXPECT_TRUE(tokens.empty());
        old.on_message(api::write(handlers::ActivityServerFrame{snapshot(100)}));
        transport.answer(join(), launch());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("new-voice-token");
        frame(snapshot(4));
        EXPECT_EQ(service->phase(), Phase::Ready);
        EXPECT_EQ(service->snapshot()->revision, 4);
        EXPECT_EQ(socket.sent.size(), 1u);
    }

    TEST_F(ActivityServiceTest, ANewJoinWaitsUntilThePreviousLeaveHasCompleted) {
        ready();
        leave_activity();
        const handlers::LeaveActivity leaving{.server_id = kServer,
                                              .channel_id = kChannel,
                                              .activity_id = "activity-one"};
        ASSERT_EQ(transport.count(leaving), 1u);
        join_app();
        EXPECT_EQ(service->phase(), Phase::Joining);
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        transport.done(leaving);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        transport.answer(join(), launch());
        ASSERT_EQ(tokens.size(), 1u);
        EXPECT_TRUE(transport.asked<handlers::LeaveActivity>().empty());
    }

    TEST_F(ActivityServiceTest, AStaleJoinIsCleanedBeforeTheNextJoinCanBindTheSameActivity) {
        list_apps();
        join_app();
        const auto old_join = join();
        leave_activity();
        join_app();
        EXPECT_EQ(transport.count(old_join), 1u);
        transport.answer(old_join, launch());
        authorize_mutation();
        const handlers::LeaveActivity leaving{.server_id = kServer,
                                              .channel_id = kChannel,
                                              .activity_id = "activity-one"};
        ASSERT_EQ(transport.count(leaving), 1u);
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        transport.done(leaving);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        transport.answer(join(), launch());
        ASSERT_EQ(tokens.size(), 1u);
        EXPECT_TRUE(transport.asked<handlers::LeaveActivity>().empty());
    }

    TEST_F(ActivityServiceTest, ChangingChannelsSerializesCleanupUsingTheOriginalScope) {
        ready();
        switch_voice();
        const handlers::LeaveActivity old_leave{.server_id = kServer,
                                                .channel_id = kChannel,
                                                .activity_id = "activity-one"};
        ASSERT_EQ(transport.count(old_leave), 1u);
        service->list_apps();
        transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        join_app();
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        transport.done(old_leave);
        authorize_mutation();
        const auto requests = transport.asked<handlers::JoinActivity>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().server_id, handlers::ServerId{3});
        EXPECT_EQ(requests.front().channel_id, handlers::ChannelId{11});
    }

    TEST_F(ActivityServiceTest, FailedCleanupCannotRaceWithAFreshOptIn) {
        ready();
        leave_activity();
        const handlers::LeaveActivity leaving{.server_id = kServer,
                                              .channel_id = kChannel,
                                              .activity_id = "activity-one"};
        join_app();
        transport.fail(leaving, 503);
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_EQ(errors.back().code, "leave_failed");
        join_app();
        ASSERT_EQ(transport.count(leaving), 1u);
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        transport.done(leaving);
        authorize_mutation();
        EXPECT_EQ(transport.count(join()), 1u);
    }

    TEST_F(ActivityServiceTest, ADeletedOldChannelReleasesCleanupBeforeJoiningTheNewVoiceScope) {
        ready();
        switch_voice();
        const handlers::LeaveActivity old_leave{.server_id = kServer,
                                                .channel_id = kChannel,
                                                .activity_id = "activity-one"};
        service->list_apps();
        transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        join_app();
        transport.fail(old_leave, 404);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        EXPECT_TRUE(transport.asked<handlers::LeaveActivity>().empty());
    }

    TEST_F(ActivityServiceTest, LostPermissionInTheOldChannelCannotBlockAnotherAuthorizedCall) {
        ready();
        switch_voice();
        const handlers::LeaveActivity old_leave{.server_id = kServer,
                                                .channel_id = kChannel,
                                                .activity_id = "activity-one"};
        service->list_apps();
        transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        join_app();
        transport.fail(old_leave, 403);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        EXPECT_TRUE(transport.asked<handlers::LeaveActivity>().empty());
    }

    TEST_F(ActivityServiceTest, TransientStaleVoiceCleanupKeepsWatchIntentAndRetriesBeforeRebinding) {
        ready();
        refresh_activity();
        const auto old_rejoin = join();
        voice_ready = false;
        service->suspend();
        voice_ready = true;
        refresh_activity();
        transport.answer(old_rejoin, launch());
        authorize_mutation();
        const handlers::LeaveActivity leaving{.server_id = kServer,
                                              .channel_id = kChannel,
                                              .activity_id = "activity-one"};
        transport.fail(leaving, 503);
        EXPECT_EQ(service->phase(), Phase::Reconnecting);
        ASSERT_TRUE(service->launch());
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        advance(1s);
        authorize_mutation();
        ASSERT_EQ(transport.count(leaving), 1u);
        transport.done(leaving);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        transport.answer(join(), launch());
        EXPECT_EQ(tokens.size(), 1u);
    }

    TEST_F(ActivityServiceTest, RepeatedVoiceReconnectRejectsTheOlderJoinProof) {
        ready();
        refresh_activity();
        const auto old_rejoin = join();
        voice_ready = false;
        service->suspend();
        voice_ready = true;
        refresh_activity();
        EXPECT_EQ(transport.count(old_rejoin), 1u);
        transport.answer(old_rejoin, launch());
        authorize_mutation();
        EXPECT_TRUE(tokens.empty());
        const handlers::LeaveActivity leaving{.server_id = kServer,
                                              .channel_id = kChannel,
                                              .activity_id = "activity-one"};
        ASSERT_EQ(transport.count(leaving), 1u);
        transport.done(leaving);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        transport.answer(join(), launch());
        EXPECT_EQ(tokens.size(), 1u);
    }

    TEST_F(ActivityServiceTest, AJoinCompletingDuringVoiceSuspensionCannotOpenAnAuthorizedView) {
        list_apps();
        join_app();
        const auto pending = join();
        voice_ready = false;
        service->suspend();
        transport.answer(pending, launch());
        authorize_mutation();
        EXPECT_TRUE(tokens.empty());
        EXPECT_FALSE(socket.is_open());
        const auto leaves = transport.asked<handlers::LeaveActivity>();
        ASSERT_EQ(leaves.size(), 1u);
        transport.done(leaves.front());
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        voice_ready = true;
        refresh_activity();
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_FALSE(service->launch());
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
    }

    TEST_F(ActivityServiceTest, AParticipationChangeCannotRetainAnOlderVoiceProof) {
        ready();
        authenticated([this] { service->set_participation(Service::Participation::Listener); });
        const auto old_participation = join();
        voice_ready = false;
        service->suspend();
        voice_ready = true;
        refresh_activity();
        transport.answer(old_participation, launch());
        authorize_mutation();
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        const handlers::LeaveActivity leaving{.server_id = kServer,
                                              .channel_id = kChannel,
                                              .activity_id = "activity-one"};
        ASSERT_EQ(transport.count(leaving), 1u);
        transport.done(leaving);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        EXPECT_EQ(join().body.listener, true);
        transport.answer(join(), launch());
        EXPECT_EQ(tokens.size(), 1u);
    }

    TEST_F(ActivityServiceTest, DeadOrEndedJoinRepliesNeverIssueCleanupWithAnotherSessionsTransport) {
        list_apps();
        join_app();
        const auto request = join();
        service.reset();
        transport.answer(request, launch());
        EXPECT_TRUE(transport.asked().empty());
    }

    TEST_F(ActivityServiceTest, FailedVoiceRejoinUsesBackoffBeforeRequestingANewProof) {
        ready();
        refresh_activity();
        transport.fail(join(), 503);
        EXPECT_EQ(service->phase(), Phase::Reconnecting);
        ASSERT_TRUE(service->launch());
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked<handlers::JoinActivity>().empty());
        advance(1s);
        authorize_mutation();
        ASSERT_EQ(transport.count(join()), 1u);
        transport.answer(join(), launch());
        EXPECT_EQ(tokens.size(), 1u);
    }

    TEST_F(ActivityServiceTest, ANewActivityAfterVoiceRecoveryGetsANewBridgeGenerationAndCleanSnapshot) {
        ready();
        const auto generation = service->generation();
        refresh_activity();
        transport.answer(join(), launch("activity-new"));
        EXPECT_GT(service->generation(), generation);
        ASSERT_TRUE(service->launch());
        EXPECT_EQ(service->launch()->activity_id, "activity-new");
        EXPECT_FALSE(service->snapshot());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("new-token");
        frame(snapshot(1, "activity-new"));
        EXPECT_EQ(service->phase(), Phase::Ready);
    }

    TEST_F(ActivityServiceTest, PendingJoinAuthorizationCannotSendAfterLogout) {
        list_apps();
        service->join("board");
        ASSERT_EQ(tokens.size(), 1u);
        EXPECT_TRUE(transport.asked().empty());
        service->end();
        std::exchange(tokens, {}).front()("next-account-token");
        EXPECT_TRUE(transport.asked().empty());
        EXPECT_TRUE(socket.opened.empty());
        EXPECT_EQ(service->phase(), Phase::Ended);
    }

    TEST_F(ActivityServiceTest, PendingLeaveAuthorizationCannotSendAfterDestruction) {
        ready();
        service->leave();
        ASSERT_EQ(tokens.size(), 1u);
        EXPECT_TRUE(transport.asked().empty());
        service.reset();
        std::exchange(tokens, {}).front()("next-account-token");
        EXPECT_TRUE(transport.asked().empty());
    }

    TEST_F(ActivityServiceTest, AChangedCallDiscardsPendingAuthorizationBeforeSendingTheOldJoin) {
        list_apps();
        service->join("board");
        ASSERT_EQ(tokens.size(), 1u);
        const auto old_token = std::exchange(tokens, {}).front();
        service->set_call(2, handlers::ServerId{3}, handlers::ChannelId{11});
        service->list_apps();
        transport.answer(list(), {.apps = {app()}, .activity = std::nullopt});
        service->join("board");
        old_token("old-call-token");
        EXPECT_TRUE(transport.asked().empty());
        ASSERT_EQ(tokens.size(), 1u);
        std::exchange(tokens, {}).front()("current-call-token");
        const auto requests = transport.asked<handlers::JoinActivity>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().server_id, handlers::ServerId{3});
        EXPECT_EQ(requests.front().channel_id, handlers::ChannelId{11});
        EXPECT_EQ(transport.options(requests.front())->bearer_token, "current-call-token");
    }

    TEST_F(ActivityServiceTest, RejoinAndLeaveEachPinTheTokenFetchedForThatMutation) {
        ready();
        service->refresh();
        ASSERT_EQ(tokens.size(), 1u);
        EXPECT_TRUE(transport.asked().empty());
        authorize_mutation("rejoin-token-a");
        ASSERT_TRUE(transport.options(join()));
        EXPECT_EQ(transport.options(join())->bearer_token, "rejoin-token-a");
        transport.answer(join(), launch());
        service->leave();
        authorize_mutation("leave-token-a");
        const auto leaves = transport.asked<handlers::LeaveActivity>();
        ASSERT_EQ(leaves.size(), 1u);
        EXPECT_EQ(transport.options(leaves.front())->bearer_token, "leave-token-a");
        EXPECT_EQ(leaves.front().server_id, kServer);
        EXPECT_EQ(leaves.front().channel_id, kChannel);
        EXPECT_EQ(leaves.front().activity_id, "activity-one");
    }

    TEST_F(ActivityServiceTest, AnUnauthorizedOldLeaveDoesNotBlockANewPinnedOptIn) {
        ready();
        leave_activity();
        const auto leaves = transport.asked<handlers::LeaveActivity>();
        ASSERT_EQ(leaves.size(), 1u);
        join_app();
        transport.fail(leaves.front(), 401);
        EXPECT_TRUE(transport.asked().empty());
        authorize_mutation("refreshed-session-token");
        ASSERT_TRUE(transport.options(join()));
        EXPECT_EQ(transport.options(join())->bearer_token, "refreshed-session-token");
    }

    TEST_F(ActivityServiceTest, AForbiddenVoiceRejoinDisarmsTheWatchAndNeverRetries) {
        ready();
        refresh_activity();
        fail_join_for_missing_voice_participant();
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_FALSE(service->launch());
        EXPECT_FALSE(service->snapshot());
        EXPECT_FALSE(socket.is_open());
        advance(60s);
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked().empty());
    }

    TEST_F(ActivityServiceTest, ADeletedVoiceScopeDisarmsTheWatchAndNeverRetries) {
        ready();
        refresh_activity();
        transport.fail(join(), 404);
        EXPECT_EQ(service->phase(), Phase::Idle);
        EXPECT_FALSE(service->launch());
        EXPECT_FALSE(service->snapshot());
        EXPECT_FALSE(socket.is_open());
        advance(60s);
        EXPECT_TRUE(tokens.empty());
        EXPECT_TRUE(transport.asked().empty());
    }
} // namespace
