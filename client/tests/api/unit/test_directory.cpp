#include "api/directory/directory.hpp"
#include "api/gen/operations.hpp"
#include "api/validation.hpp"
#include "api_fixtures.hpp"
#include "fake_api.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

    using namespace driscord;
    using directory::Directory;
    static_assert(!std::is_copy_constructible_v<directory::ServerInvites>);
    static_assert(!std::is_copy_assignable_v<directory::ServerInvites>);
    static_assert(!std::is_move_constructible_v<directory::ServerInvites>);
    static_assert(!std::is_move_assignable_v<directory::ServerInvites>);
    using handlers::ChannelKind;
    using handlers::Role;
    using test_support::channel;
    using test_support::server;
    using test_support::summary;
    using test_support::user;

    constexpr handlers::UserId kSelf{1};

    handlers::ServerSummary summary_of(const handlers::Server& doc) {
        return {.id = doc.id,
                .name = doc.name,
                .role = doc.role,
                .owner_id = doc.owner_id,
                .authorization_mode = doc.authorization_mode,
                .permissions = doc.permissions,
                .version = doc.version};
    }

    handlers::ConfiguredServerInvite invite(std::string code, handlers::UserId creator = kSelf) {
        return {.code = std::move(code),
                .creator_id = creator,
                .created_at = "2026-10-12T12:00:00Z",
                .uses_count = "0",
                .status = handlers::ConfiguredServerInviteStatus::Active,
                .usage_count_since = "2026-10-12T12:00:00Z"};
    }

    handlers::ServerInviteCollection collection(std::vector<handlers::ConfiguredServerInvite> items = {}) {
        return {.items = std::move(items), .server_time = "2026-10-13T12:00:00Z"};
    }

    handlers::InvitePreview invite_preview(std::string name = "Team") {
        return {.server_name = std::move(name),
                .server_description = std::string("A place to talk"),
                .avatar_url = {},
                .member_count = 42,
                .online_count = 8};
    }

    handlers::Server role_server() {
        using P = handlers::Permission;
        auto doc = server(2,
                          "roles",
                          Role::Owner,
                          {channel(10, "voice"), channel(11, "private")},
                          {user(1, "self"), user(3, "member"), user(9, "owner")});
        doc.owner_id = handlers::UserId{9};
        doc.authorization_mode = handlers::AuthorizationMode::Roles;
        doc.permissions = std::vector{P::ViewChannel, P::Connect, P::ManageRoles, P::ManageChannels};
        doc.channels[0].permissions = std::vector{P::ViewChannel, P::Connect};
        doc.channels[1].permissions = std::vector{P::ViewChannel};
        doc.roles = std::vector<handlers::ServerRole>{};
        for (int i = 0; i < 4; ++i)
            doc.roles->push_back({.id = handlers::RoleId{100 + i},
                                  .server_id = doc.id,
                                  .name = i == 0 ? "@everyone" : "role",
                                  .color = {},
                                  .position = i,
                                  .hoist = false,
                                  .permissions = {},
                                  .is_everyone = i == 0});
        doc.members[0].role_ids = std::vector{handlers::RoleId{103}};
        doc.members[1].role_ids = std::vector{handlers::RoleId{101}};
        doc.members[2].role_ids = std::vector<handlers::RoleId>{};
        return doc;
    }

    class DirectoryTest : public testing::Test {
    protected:
        Directory::Listener listener() {
            return {
                .servers = [this] { said.push_back("servers"); },
                .channels = [this] { said.push_back("channels"); },
                .selection =
                    [this](bool server) {
                        said.push_back(server ? "server" : "channel");
                        if (after_selection)
                            std::exchange(after_selection, {})();
                    },
                .users =
                    [this] {
                        said.push_back("users");
                        if (after_users)
                            std::exchange(after_users, {})();
                    },
                .notice = [this](Directory::Problem problem) { problems.push_back(problem); },
                .subscribe = [this](std::optional<handlers::ServerId> server) { subscribed.push_back(server); },
                .preview = [this] { ++preview_changes; },
                .invites = [this] { ++invite_changes; },
                .channel_deletion = [this] { ++channel_delete_changes; },
                .channel_deleted = [this](handlers::ChannelId channel) { deleted_channels.push_back(channel); },
                .invite_preview = [this] { ++invite_preview_changes; },
                .removed = [this](const std::string& name) { removed.push_back(name); },
                .server_created =
                    [this] {
                        ASSERT_NE(dir.document(), nullptr);
                        EXPECT_EQ(dir.selection().server, dir.document()->id);
                        created_servers.push_back(dir.document()->id);
                    },
                .server_loaded = [this] { ++server_loads; },
                .invite_cards = [this] { ++invite_card_changes; },
                .invalidated = [this](handlers::ServerId server) { invalidated.push_back(server); },
                .invite_accepted =
                    [this](handlers::ServerId server,
                           std::optional<handlers::ChannelId> target,
                           std::uint64_t operation) {
                        EXPECT_NE(dir.document(server), nullptr);
                        EXPECT_EQ(dir.selection().server, server);
                        if (target)
                            EXPECT_NE(dir.server_channel(server, *target), nullptr);
                        accepted.push_back({server, target, operation});
                    },
            };
        }

        std::vector<std::string> heard() { return std::exchange(said, {}); }

        void open(handlers::ServerId id, handlers::Server document) {
            dir.select_server(id);
            dir.received(document);
            said.clear();
            subscribed.clear();
        }

        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        std::vector<std::string> said;
        std::vector<Directory::Problem> problems;
        std::vector<std::optional<handlers::ServerId>> subscribed;
        int preview_changes = 0;
        int invite_changes = 0;
        int invite_preview_changes = 0;
        int channel_delete_changes = 0;
        std::vector<handlers::ServerId> created_servers;
        int server_loads = 0;
        int invite_card_changes = 0;
        std::vector<handlers::ChannelId> deleted_channels;
        std::vector<std::string> removed;
        std::vector<handlers::ServerId> invalidated;
        struct Acceptance {
            handlers::ServerId server;
            std::optional<handlers::ChannelId> target;
            std::uint64_t operation;
        };
        std::vector<Acceptance> accepted;
        std::function<void()> after_selection;
        std::function<void()> after_users;
        Directory dir{kSelf, handlers::RestApi{api}, users, listener()};
    };

    TEST_F(DirectoryTest, ServerActionKeepsTheReasonAtThePresentationBoundary) {
        std::optional<driscord::api::Failure> shown;
        auto callbacks = listener();
        callbacks.failed = [&](Directory::Problem problem, const driscord::api::Failure& failure) {
            EXPECT_EQ(problem, Directory::Problem::CreateServerFailed);
            shown = failure;
        };
        Directory detailed{kSelf, handlers::RestApi{api}, users, std::move(callbacks)};
        detailed.create_server("new server", "");
        const auto pending = api.asked<handlers::ServersCreate>();
        ASSERT_EQ(pending.size(), 1u);
        const driscord::api::Failure failure{.fault = driscord::api::Fault::Refused,
                                             .status = 429,
                                             .code = "rate_limited",
                                             .message = "Слишком много запросов."};
        api.reply(encode(pending.front()), {.failure = failure});
        ASSERT_TRUE(shown);
        EXPECT_EQ(*shown, failure);
    }

    TEST_F(DirectoryTest, ConfiguredCreateIsExplicitAndAmbiguousFailureRefreshesWithoutReplay) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        dir.server_invites().create();
        dir.server_invites().create();
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        ASSERT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>(), std::vector{create});
        EXPECT_FALSE(handlers::encode(create).retry_safe);
        api.fail(create);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::CreateInviteFailed);
        EXPECT_TRUE(dir.server_invites().created_code().empty());
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        EXPECT_EQ(api.asked<handlers::ServersInvitesOwnDetailed>(),
                  std::vector{handlers::ServersInvitesOwnDetailed{.server_id = doc.id}});
        EXPECT_EQ(api.asked<handlers::ServersInvitesListDetailed>(),
                  std::vector{handlers::ServersInvitesListDetailed{.server_id = doc.id}});
    }

    TEST_F(DirectoryTest, DmConfiguredDefaultsDoNotSendAfterSelectionRoundTrip) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        ASSERT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>(), std::vector{create});
        dir.select_server(handlers::ServerId{3});
        dir.select_server(doc.id);
        dir.received(doc);
        api.answer(create,
                   {.code = "aB3dE6gH",
                    .creator_id = kSelf,
                    .created_at = "2026-10-12T12:00:00Z",
                    .uses_count = "0",
                    .status = handlers::ConfiguredServerInviteStatus::Active,
                    .usage_count_since = "2026-10-12T12:00:00Z"});
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
    }

    TEST_F(DirectoryTest, ContextualAcceptanceCannotApplyAfterSelectionRoundTrip) {
        const auto doc = server(2, "current", Role::Owner, {});
        open(doc.id, doc);
        dir.accept_invite("aB3dE6gH");
        const auto accept = handlers::InvitesAcceptContext{.code = "aB3dE6gH"};
        ASSERT_EQ(api.asked<handlers::InvitesAcceptContext>(), std::vector{accept});
        dir.select_server(handlers::ServerId{3});
        dir.select_server(doc.id);
        api.answer(accept,
                   {.server = server(4, "obsolete", Role::Member, {channel(40, "voice")}),
                    .target_channel_id = handlers::ChannelId{40}});
        EXPECT_EQ(dir.selection().server, doc.id);
        EXPECT_EQ(dir.server(handlers::ServerId{4}), nullptr);
    }

    TEST_F(DirectoryTest, OwnDetailedHistoryRemainsAccessibleWithoutCreateOrManage) {
        auto doc = role_server();
        doc.permissions = std::vector<handlers::Permission>{};
        open(doc.id, doc);
        dir.server_invites().load_own();
        ASSERT_EQ(api.asked<handlers::ServersInvitesOwnDetailed>(),
                  std::vector{handlers::ServersInvitesOwnDetailed{.server_id = doc.id}});
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersInvitesListDetailed>().empty());
    }

    TEST_F(DirectoryTest, OwnHistoryRequiresConfirmedMembershipAndInvalidationCancelsPendingDm) {
        dir.select_server(handlers::ServerId{2});
        dir.server_invites().load_own();
        EXPECT_TRUE(api.asked<handlers::ServersInvitesOwnDetailed>().empty());
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::CreateInvite};
        dir.received(doc);
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        ASSERT_EQ(api.count(create), 1u);
        auto newer = dir.servers();
        ++newer.front().version;
        dir.listed(newer);
        dir.load_server(doc.id);
        ASSERT_EQ(api.count(handlers::ServersGet{.server_id = doc.id}), 1u);
        api.fail(handlers::ServersGet{.server_id = doc.id}, 403);
        ++doc.version;
        dir.received(doc);
        api.answer(create, invite("LateCode"));
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
    }

    TEST_F(DirectoryTest, CancelledDmReplyCannotSendOrEraseANewerCapturedRecipientRequest) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        dir.cancel_user_invites();
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        dir.invite_user(handlers::UserId{7}, "https://api.test");
        api.answer(create, invite("LateCode"));
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_TRUE(dir.user_invite_pending(handlers::UserId{6}));
        api.answer(create, invite("UserSix1"));
        api.answer(create, invite("UserSev1"));
        const auto six = handlers::DmMessagesCreate{.user_id = handlers::UserId{6},
                                                    .body = {.content = "https://api.test/invites/UserSix1"}};
        const auto seven = handlers::DmMessagesCreate{.user_id = handlers::UserId{7},
                                                      .body = {.content = "https://api.test/invites/UserSev1"}};
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>(), (std::vector{six, seven}));
        api.answer(six, test_support::direct_message(10, kSelf.value, 6, six.body.content));
        dir.cancel_user_invites();
        EXPECT_TRUE(dir.user_invite_sent(handlers::UserId{6}));
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        api.answer(seven, test_support::direct_message(11, kSelf.value, 7, seven.body.content));
        // Cancellation stops creation continuations, but an issued delivery is truthful.
        EXPECT_TRUE(dir.user_invite_sent(handlers::UserId{7}));
    }

    TEST_F(DirectoryTest, IssuedDmStaysPendingAcrossCloseReopenAndPreventsDuplicateDelivery) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto recipient = handlers::UserId{6};
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        dir.invite_user(recipient, "https://api.test");
        api.answer(create, invite("Direct12"));
        const auto message =
            handlers::DmMessagesCreate{.user_id = recipient, .body = {.content = "https://api.test/invites/Direct12"}};
        ASSERT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{message});
        dir.cancel_user_invites();
        EXPECT_TRUE(dir.user_invite_pending(recipient));
        dir.invite_user(recipient, "https://api.test");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{message});
        api.answer(message, test_support::direct_message(10, kSelf.value, recipient.value, message.body.content));
        EXPECT_FALSE(dir.user_invite_pending(recipient));
        EXPECT_TRUE(dir.user_invite_sent(recipient));
        EXPECT_TRUE(problems.empty());
    }

    TEST_F(DirectoryTest, IssuedDmSuccessWhileClosedSurvivesSelectionRoundTrip) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto recipient = handlers::UserId{6};
        dir.invite_user(recipient, "https://api.test");
        api.answer(handlers::ServersInvitesCreateConfigured{.server_id = doc.id}, invite("Direct12"));
        const auto message =
            handlers::DmMessagesCreate{.user_id = recipient, .body = {.content = "https://api.test/invites/Direct12"}};
        ASSERT_EQ(api.count(message), 1u);
        dir.cancel_user_invites();
        dir.select_server(handlers::ServerId{3});
        api.answer(message, test_support::direct_message(10, kSelf.value, recipient.value, message.body.content));
        EXPECT_FALSE(dir.user_invite_sent(recipient));
        open(doc.id, doc);
        EXPECT_TRUE(dir.user_invite_sent(recipient));
        dir.invite_user(recipient, "https://api.test");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_TRUE(problems.empty());
    }

    TEST_F(DirectoryTest, IssuedDmFailureAfterCloseAllowsRetryWithoutStaleNotice) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto recipient = handlers::UserId{6};
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        dir.invite_user(recipient, "https://api.test");
        api.answer(create, invite("Direct12"));
        const auto failed =
            handlers::DmMessagesCreate{.user_id = recipient, .body = {.content = "https://api.test/invites/Direct12"}};
        ASSERT_EQ(api.count(failed), 1u);
        dir.cancel_user_invites();
        dir.invite_user(recipient, "https://api.test");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        api.fail(failed, 500);
        EXPECT_FALSE(dir.user_invite_pending(recipient));
        EXPECT_FALSE(dir.user_invite_sent(recipient));
        EXPECT_TRUE(problems.empty());
        dir.invite_user(recipient, "https://api.test");
        ASSERT_EQ(api.count(create), 1u);
        api.answer(create, invite("Retry123"));
        const auto retried =
            handlers::DmMessagesCreate{.user_id = recipient, .body = {.content = "https://api.test/invites/Retry123"}};
        ASSERT_EQ(api.count(retried), 1u);
        api.answer(retried, test_support::direct_message(11, kSelf.value, recipient.value, retried.body.content));
        EXPECT_TRUE(dir.user_invite_sent(recipient));
        EXPECT_TRUE(problems.empty());
    }

    TEST_F(DirectoryTest, AccountResetAndEndDiscardIssuedDmReplies) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto recipient = handlers::UserId{6};
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        dir.invite_user(recipient, "https://api.test");
        api.answer(create, invite("Direct12"));
        const auto oldMessage =
            handlers::DmMessagesCreate{.user_id = recipient, .body = {.content = "https://api.test/invites/Direct12"}};
        ASSERT_EQ(api.count(oldMessage), 1u);
        dir.pause();
        dir.resume();
        dir.listed({summary(doc.id.value, doc.name, doc.role, doc.version)});
        dir.received(doc);
        dir.invite_user(recipient, "https://api.test");
        ASSERT_EQ(api.count(create), 1u);
        api.fail(oldMessage, 500);
        EXPECT_TRUE(dir.user_invite_pending(recipient));
        EXPECT_TRUE(problems.empty());
        api.answer(create, invite("Retry123"));
        const auto current =
            handlers::DmMessagesCreate{.user_id = recipient, .body = {.content = "https://api.test/invites/Retry123"}};
        ASSERT_EQ(api.count(current), 1u);
        dir.end();
        api.answer(current, test_support::direct_message(11, kSelf.value, recipient.value, current.body.content));
        EXPECT_FALSE(dir.user_invite_sent(recipient));
        EXPECT_FALSE(dir.user_invite_pending(recipient));
        EXPECT_TRUE(problems.empty());
    }

    TEST_F(DirectoryTest, DmFailureNotificationCannotLeakIntoAReentrantRetry) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto recipient = handlers::UserId{6};
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        dir.invite_user(recipient, "https://api.test");
        api.answer(create, invite("Direct12"));
        const auto message =
            handlers::DmMessagesCreate{.user_id = recipient, .body = {.content = "https://api.test/invites/Direct12"}};
        ASSERT_EQ(api.count(message), 1u);
        after_users = [this, recipient] { dir.invite_user(recipient, "https://api.test"); };
        api.fail(message, 500);
        EXPECT_TRUE(dir.user_invite_pending(recipient));
        EXPECT_EQ(api.count(create), 1u);
        EXPECT_TRUE(problems.empty());
        // An older failure cannot erase the replacement even if its own users notification retries.
        after_users = [this, recipient] { dir.invite_user(recipient, "https://api.test"); };
        api.fail(create, 500);
        EXPECT_TRUE(dir.user_invite_pending(recipient));
        EXPECT_EQ(api.count(create), 1u);
        EXPECT_TRUE(problems.empty());
    }

    TEST_F(DirectoryTest, DmPermissionRoundTripInvalidatesCreateAndQuotaNeverSendsACard) {
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::CreateInvite};
        open(doc.id, doc);
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        doc.permissions = std::vector<handlers::Permission>{};
        ++doc.version;
        dir.received(doc);
        doc.permissions = std::vector{handlers::Permission::CreateInvite};
        ++doc.version;
        dir.received(doc);
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        api.answer(create, invite("LateCode"));
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_TRUE(dir.user_invite_pending(handlers::UserId{6}));
        api.fail(create, 409);
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
        EXPECT_EQ(problems.back(), Directory::Problem::InviteLimitReached);
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
    }

    TEST_F(DirectoryTest, DmAlwaysCreatesSeparateDefaultsFromConfiguredSharingOptions) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto options = handlers::InviteCreateOptions{
            .lifetime = handlers::InviteCreateOptionsLifetime::Never,
            .max_uses = api::Nullable<std::string>{"9007199254740993"},
            .target_channel_id = api::Nullable<handlers::ChannelId>{handlers::ChannelId{10}}};
        dir.server_invites().create(options);
        api.answer(handlers::ServersInvitesCreateConfigured{.server_id = doc.id, .body = options}, invite("Share123"));
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        const auto defaults = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        ASSERT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>(), std::vector{defaults});
        api.answer(defaults, invite("Direct12"));
        ASSERT_EQ(api.asked<handlers::DmMessagesCreate>().size(), 1u);
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>().front().body.content, "https://api.test/invites/Direct12");
        EXPECT_EQ(dir.server_invites().created_code(), "Share123");
    }

    TEST_F(DirectoryTest, ProductionDmInviteUsesThePublicWebHost) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        dir.invite_user(handlers::UserId{6}, "https://api.driscord.org");
        const auto defaults = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        api.answer(defaults, invite("Direct12"));
        ASSERT_EQ(api.asked<handlers::DmMessagesCreate>().size(), 1u);
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>().front().body.content,
                  "https://web.driscord.org/invites/Direct12");
    }

    TEST_F(DirectoryTest, BrowserDmInvitesUseThePublicWebHost) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);

        dir.invite_user(handlers::UserId{6}, "https://web.driscord.org");
        const auto web_defaults = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        api.answer(web_defaults, invite("Browser1"));
        ASSERT_EQ(api.asked<handlers::DmMessagesCreate>().size(), 1u);
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>().back().body.content,
                  "https://web.driscord.org/invites/Browser1");

        dir.invite_user(handlers::UserId{7}, "https://beta.web.driscord.org");
        const auto beta_defaults = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        api.answer(beta_defaults, invite("Browser2"));
        ASSERT_EQ(api.asked<handlers::DmMessagesCreate>().size(), 2u);
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>().back().body.content,
                  "https://web.driscord.org/invites/Browser2");
    }

    TEST_F(DirectoryTest, CancellationDuringPendingNotificationInvalidatesTheDmRequest) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        after_users = [this] { dir.cancel_user_invites(); };
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        if (api.count(create))
            api.answer(create, invite("LateCode"));
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
    }

    TEST_F(DirectoryTest, AcceptanceSelectionListenerCannotContinueAnObsoleteTarget) {
        dir.accept_invite("aB3dE6gH");
        after_selection = [this] { dir.select_server(handlers::ServerId{2}); };
        api.answer(handlers::InvitesAcceptContext{.code = "aB3dE6gH"},
                   {.server = server(4, "joined", Role::Member, {channel(40, "voice")}),
                    .target_channel_id = handlers::ChannelId{40}});
        EXPECT_EQ(dir.selection().server, handlers::ServerId{2});
        EXPECT_NE(dir.document(handlers::ServerId{4}), nullptr);
        EXPECT_TRUE(accepted.empty());
        ASSERT_FALSE(subscribed.empty());
        EXPECT_EQ(subscribed.back(), handlers::ServerId{2});
    }

    TEST_F(DirectoryTest, DmCreationRefreshesBothHistoriesAndInvalidatesOlderReadsWithoutClaimingSharingCode) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().load_own();
        dir.server_invites().load();
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        api.answer(handlers::ServersInvitesCreateConfigured{.server_id = doc.id}, invite("Direct12"));
        EXPECT_EQ(api.count(own), 2u);
        EXPECT_EQ(api.count(all), 2u);
        api.answer(own, collection({invite("OldCode1")}));
        api.answer(all, collection({invite("OldCode1")}));
        EXPECT_TRUE(dir.server_invites().own_invites().items.empty());
        EXPECT_TRUE(dir.server_invites().all_invites().items.empty());
        ASSERT_EQ(api.count(own), 1u);
        ASSERT_EQ(api.count(all), 1u);
        api.answer(own, collection({invite("Direct12")}));
        api.answer(all, collection({invite("Direct12")}));
        EXPECT_EQ(dir.server_invites().own_invites().items.front().code, "Direct12");
        EXPECT_TRUE(dir.server_invites().created_code().empty());
    }

    TEST_F(DirectoryTest, SuccessfulHistoryRetryClearsReadErrorWithoutCreating) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().load();
        api.fail(all, 500);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::InvitesFailed);
        dir.server_invites().load();
        api.answer(all, collection({invite("Saved123")}));
        EXPECT_FALSE(dir.server_invites().problem());
        EXPECT_EQ(dir.server_invites().all_invites().items.size(), 1u);
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
    }

    TEST_F(DirectoryTest, CachedDocumentsResolveOtherServersAndExpireWithTheirAuthorizationSnapshot) {
        const auto first = server(2, "first", Role::Member, {channel(10, "text", ChannelKind::Text)});
        const auto second = server(3, "second", Role::Member, {channel(11, "text", ChannelKind::Text)});
        dir.listed({summary(2, "first", Role::Member), summary(3, "second", Role::Member)});
        open(first.id, first);
        dir.received(second);
        ASSERT_NE(dir.document(), nullptr);
        EXPECT_EQ(dir.document()->id, first.id);
        ASSERT_NE(dir.document(second.id), nullptr);
        EXPECT_EQ(*dir.document(second.id), second);
        EXPECT_EQ(dir.document(handlers::ServerId{99}), nullptr);

        auto newer = summary(3, "second", Role::Member);
        newer.version = second.version + 1;
        dir.listed({summary(2, "first", Role::Member), newer});
        EXPECT_EQ(dir.document(second.id), nullptr) << "a summary invalidates stale role membership";
        auto refreshed = second;
        refreshed.version = newer.version;
        dir.received(refreshed);
        ASSERT_NE(dir.document(second.id), nullptr);
        dir.deleted(second.id);
        EXPECT_EQ(dir.document(second.id), nullptr);
        dir.end();
        EXPECT_EQ(dir.document(first.id), nullptr);
    }

    TEST_F(DirectoryTest, RestoredDocumentsDisplayChannelsWithoutAuthorityOrRequests) {
        auto doc = role_server();
        doc.owner_id = kSelf;
        ASSERT_TRUE(dir.restore_servers({summary(2, "roles", Role::Owner)}));
        ASSERT_TRUE(dir.restore_server(doc));
        dir.select_server(doc.id);
        dir.select_channel(doc.channels.front().id);
        EXPECT_TRUE(dir.restored());
        EXPECT_FALSE(dir.confirmed(doc.id));
        ASSERT_NE(dir.document(), nullptr);
        EXPECT_EQ(dir.channels(), doc.channels);
        EXPECT_TRUE(dir.has_permission(handlers::Permission::ViewChannel, doc.channels.front().id));
        EXPECT_FALSE(dir.has_permission(handlers::Permission::Connect, doc.channels.front().id));
        EXPECT_FALSE(dir.has_permission(handlers::Permission::ManageChannels));
        EXPECT_FALSE(dir.is_owner());
        EXPECT_FALSE(dir.can_manage_roles());
        EXPECT_FALSE(dir.can_kick_member(handlers::UserId{3}));
        EXPECT_FALSE(dir.can_manage_selected_server());
        EXPECT_EQ(dir.channel_permissions(doc.id, doc.channels.front().id),
                  std::optional(std::vector<handlers::Permission>{}));

        dir.load_server(doc.id);
        dir.refresh_permissions(doc.id);
        dir.load_channel_overwrites(doc.channels.front().id);
        dir.create_channel("cached mutation", ChannelKind::Text);
        dir.rename_channel(doc.channels.front().id, "cached mutation");
        dir.delete_channel(doc.channels.front().id);
        dir.create_role({.name = "cached mutation"});
        dir.transfer_ownership(handlers::UserId{3});
        dir.leave_server(doc.id);
        dir.delete_server(doc.id);
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsMembersList>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsOverwritesList>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsCreate>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsPatch>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsDelete>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersRolesCreate>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersOwnerPut>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersLeave>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersDelete>().empty());
        EXPECT_TRUE(subscribed.empty());
    }

    TEST_F(DirectoryTest, PausedDirectoriesHydrateAndQueueCardsWithoutAnyNetworkOrMutation) {
        const auto doc = server(2, "team", Role::Owner, {channel(10, "text", ChannelKind::Text)});
        const auto listed = summary(2, "team", Role::Owner);
        const auto other = summary(3, "other", Role::Member);
        const std::string code = "aB3dE6gH";
        dir.pause();
        dir.load_servers();
        dir.create_server("new server", "description");
        dir.search_servers("public");
        dir.search_users("someone");
        dir.accept_invite(code);
        dir.preview_invite(code);
        dir.load_invite_card(code);
        ASSERT_TRUE(dir.restore_servers({listed, other}));
        ASSERT_TRUE(dir.restore_server(doc));
        dir.select_server(doc.id);
        dir.select_channel(doc.channels.front().id);
        dir.load_server(other.id);
        dir.create_channel("new", ChannelKind::Text);
        dir.server_invites().load();
        dir.server_invites().load_own();
        dir.server_invites().create();
        EXPECT_TRUE(api.asked().empty());
        EXPECT_TRUE(subscribed.empty());
        EXPECT_TRUE(dir.restored());
        EXPECT_EQ(dir.channels(), doc.channels);

        dir.resume();
        EXPECT_TRUE(dir.restored()) << "resuming alone does not confirm cached membership";
        EXPECT_EQ(api.asked<handlers::InvitesPreview>().size(), 2u)
            << "the same automatic card and preview resume without QML recreation";
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        dir.load_servers();
        const auto servers = handlers::ServersList{};
        ASSERT_EQ(api.count(servers), 1u);
        api.answer(servers, std::vector{listed, other});
        EXPECT_TRUE(dir.confirmed(doc.id));
        EXPECT_FALSE(dir.restored());
        EXPECT_EQ(subscribed, std::vector<std::optional<handlers::ServerId>>{doc.id});
        EXPECT_EQ(api.asked<handlers::ServersGet>(), std::vector{handlers::ServersGet{.server_id = other.id}});
        EXPECT_TRUE(api.asked<handlers::ServersCreate>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersSearch>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsCreate>().empty());
        const auto preview = handlers::InvitesPreview{.code = code};
        api.answer(preview, invite_preview());
        api.answer(preview, invite_preview());
        ASSERT_NE(dir.invite_card(code), nullptr);
        EXPECT_EQ(dir.invite_card(code)->state, directory::InviteCards::State::Ready);
        EXPECT_TRUE(dir.invite_preview());
    }

    TEST_F(DirectoryTest, PauseInvalidatesOldRepliesAndAnEndedDirectoryCannotResume) {
        dir.search_servers("team");
        const auto search = handlers::ServersSearch{.body = {.query = "team"}};
        ASSERT_EQ(api.count(search), 1u);
        dir.pause();
        dir.resume();
        api.fail(search, 500);
        EXPECT_FALSE(dir.discovery_busy());
        EXPECT_TRUE(dir.public_servers().empty());
        EXPECT_FALSE(dir.discovery_problem()) << "the old request cannot fail the promoted session";
        dir.pause();
        dir.load_invite_card("aB3dE6gH");
        dir.end();
        dir.resume();
        dir.load_servers();
        EXPECT_TRUE(api.asked().empty());
        EXPECT_TRUE(dir.ended());
    }

    TEST_F(DirectoryTest, RestoringServerMembersCannotChangeAnExistingLiveUserProfile) {
        auto live = user(7, "live", 2);
        live.visibility = handlers::UserVisibility::Online;
        ASSERT_TRUE(users.offer(live));
        auto saved = user(7, "saved", 2);
        saved.visibility = handlers::UserVisibility::Invisible;
        const auto doc = server(2, "team", Role::Member, {}, {saved});
        ASSERT_TRUE(dir.restore_servers({summary(2, "team", Role::Member)}));
        ASSERT_TRUE(dir.restore_server(doc));
        ASSERT_NE(users.find(handlers::UserId{7}), nullptr);
        EXPECT_EQ(*users.find(handlers::UserId{7}), live);
    }

    TEST_F(DirectoryTest, MatchingLiveListConfirmsCachedDocumentWithoutFullServerFetch) {
        auto doc = server(2, "team", Role::Owner, {channel(10, "text", ChannelKind::Text)});
        const auto cached_summary = summary(2, "team", Role::Owner);
        ASSERT_TRUE(dir.restore_servers({cached_summary}));
        ASSERT_TRUE(dir.restore_server(doc));
        dir.select_server(doc.id);
        EXPECT_TRUE(dir.restored());
        dir.listed({cached_summary});
        EXPECT_FALSE(dir.restored());
        EXPECT_TRUE(dir.confirmed(doc.id));
        EXPECT_TRUE(dir.can_manage_selected_server());
        ASSERT_NE(dir.document(), nullptr);
        EXPECT_EQ(*dir.document(), doc);
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        EXPECT_EQ(subscribed, std::vector<std::optional<handlers::ServerId>>{doc.id});
    }

    TEST_F(DirectoryTest, ConfirmingCachedMembersRefreshesProfilesAfterLiveMembershipIsKnown) {
        const auto doc = server(2, "team", Role::Member, {}, {user(7, "saved", 99), user(8, "saved", 99)});
        const auto listed = summary(2, "team", Role::Member);
        ASSERT_TRUE(dir.restore_servers({listed}));
        ASSERT_TRUE(dir.restore_server(doc));
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty());
        dir.listed({listed});
        auto queries = api.asked<handlers::UsersList>();
        ASSERT_EQ(queries.size(), 1u);
        ASSERT_TRUE(queries.front().body.ids);
        EXPECT_EQ(*queries.front().body.ids, std::vector{handlers::UserId{7}});
        const auto live = user(7, "live", 1);
        api.answer(queries.front(), std::vector{live});
        EXPECT_EQ(*users.find(handlers::UserId{7}), live);
        queries = api.asked<handlers::UsersList>();
        ASSERT_EQ(queries.size(), 1u);
        EXPECT_EQ(*queries.front().body.ids, std::vector{handlers::UserId{8}});
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
    }

    TEST_F(DirectoryTest, NewLiveVersionDropsRestoredDocumentAndRefetchesSelectedServer) {
        const auto doc = server(2, "team", Role::Owner, {channel(10, "text", ChannelKind::Text)});
        auto cached_summary = summary(2, "team", Role::Owner);
        ASSERT_TRUE(dir.restore_servers({cached_summary}));
        ASSERT_TRUE(dir.restore_server(doc));
        dir.select_server(doc.id);
        ++cached_summary.version;
        dir.listed({cached_summary});
        EXPECT_EQ(dir.document(), nullptr);
        EXPECT_EQ(dir.document(doc.id), nullptr);
        EXPECT_TRUE(dir.channels().empty());
        EXPECT_EQ(api.asked<handlers::ServersGet>(), std::vector{handlers::ServersGet{.server_id = doc.id}});
        EXPECT_FALSE(dir.restore_server(doc));
    }

    TEST_F(DirectoryTest, ProfileRevisionKeepsTheSelectedChannelUntilItsDocumentArrives) {
        using P = handlers::Permission;
        auto doc = role_server();
        auto& channel = doc.channels[0];
        channel.kind = ChannelKind::Text;
        channel.permissions = std::vector{P::ViewChannel, P::SendMessages};
        const auto channel_id = channel.id;
        open(doc.id, doc);
        dir.select_channel(channel_id);
        heard();

        auto summaries = dir.servers();
        ++summaries[0].version;
        dir.listed(summaries);

        EXPECT_EQ(heard(), std::vector<std::string>{"servers"});
        EXPECT_EQ(dir.selection().channel, channel_id);
        EXPECT_NE(dir.channel(channel_id), nullptr);
        EXPECT_TRUE(dir.has_permission(P::SendMessages, channel_id));
        EXPECT_EQ(dir.document(doc.id), nullptr);
        EXPECT_FALSE(dir.channel_permissions(doc.id, channel_id));

        dir.received(doc);
        EXPECT_EQ(heard(), std::vector<std::string>{});

        ++doc.version;
        doc.members[0].user.version = doc.members[0].user.version.value_or(0) + 1;
        dir.received(doc);
        ASSERT_NE(dir.document(), nullptr);
        EXPECT_EQ(*dir.document(), doc);
        EXPECT_EQ(dir.selection().channel, channel_id);
        EXPECT_TRUE(dir.has_permission(P::SendMessages, channel_id));

        ++summaries[0].version;
        dir.listed(summaries);
        ++doc.version;
        channel.permissions = std::vector{P::ViewChannel};
        dir.received(doc);
        EXPECT_EQ(dir.selection().channel, channel_id);
        EXPECT_FALSE(dir.has_permission(P::SendMessages, channel_id));
    }

    TEST_F(DirectoryTest, ANewSummaryWithDifferentRightsInvalidatesTheSelectedDocument) {
        const auto doc = role_server();
        open(doc.id, doc);
        dir.select_channel(doc.channels[0].id);
        auto summaries = dir.servers();
        ++summaries[0].version;
        summaries[0].permissions = std::vector<handlers::Permission>{};
        dir.listed(summaries);
        EXPECT_EQ(dir.document(), nullptr);
        EXPECT_TRUE(dir.channels().empty());
        EXPECT_FALSE(dir.has_permission(handlers::Permission::ManageRoles));
    }

    TEST_F(DirectoryTest, MembershipRemovalDiscardsRestoredDocumentsAndLateHydrationCannotResurrectThem) {
        const auto doc = server(2, "team", Role::Owner, {channel(10, "text", ChannelKind::Text)});
        const auto cached_summary = summary(2, "team", Role::Owner);
        ASSERT_TRUE(dir.restore_servers({cached_summary}));
        ASSERT_TRUE(dir.restore_server(doc));
        dir.select_server(doc.id);
        dir.listed({});
        EXPECT_TRUE(dir.servers().empty());
        EXPECT_EQ(dir.document(doc.id), nullptr);
        EXPECT_FALSE(dir.selection().server);
        EXPECT_FALSE(dir.restore_servers({cached_summary}));
        EXPECT_FALSE(dir.restore_server(doc));
        EXPECT_EQ(invalidated, std::vector{doc.id});
    }

    TEST_F(DirectoryTest, AuthoritativeForbiddenAndNotFoundInvalidateStoredDocuments) {
        const auto doc = server(2, "team", Role::Owner, {channel(10, "text", ChannelKind::Text)});
        const auto listed = summary(2, "team", Role::Owner);
        dir.listed({listed});
        dir.select_server(doc.id);
        dir.load_server(doc.id);
        const auto get = handlers::ServersGet{.server_id = doc.id};
        api.fail(get, 403);
        EXPECT_EQ(invalidated, std::vector{doc.id});
        EXPECT_FALSE(dir.confirmed(doc.id));
        EXPECT_TRUE(dir.restored());
        EXPECT_FALSE(dir.restore_server(doc)) << "late disk jobs cannot repopulate a denied document";
        dir.listed({listed});
        EXPECT_FALSE(dir.restore_server(doc));
        ASSERT_EQ(api.count(get), 1u);
        api.answer(get, doc);
        EXPECT_TRUE(dir.confirmed(doc.id));
        EXPECT_FALSE(dir.restored());
        dir.received(doc);
        dir.listed({});
        EXPECT_EQ(invalidated, (std::vector{doc.id, doc.id}));

        dir.listed({listed});
        dir.load_server(doc.id);
        api.fail(get, 404);
        EXPECT_EQ(invalidated, (std::vector{doc.id, doc.id, doc.id}));
        EXPECT_EQ(dir.server(doc.id), nullptr);
        EXPECT_FALSE(dir.restore_server(doc));
    }

    TEST_F(DirectoryTest, LiveDocumentsWinOverLateHydrationEvenAtTheSameVersion) {
        const auto cached = server(2, "cached", Role::Owner, {channel(10, "cached", ChannelKind::Text)});
        auto live = cached;
        live.name = "live";
        live.channels.front().name = "live";
        dir.received(live);
        EXPECT_FALSE(dir.restore_servers({summary(2, "cached", Role::Owner)}));
        EXPECT_FALSE(dir.restore_server(cached));
        ASSERT_NE(dir.document(live.id), nullptr);
        EXPECT_EQ(*dir.document(live.id), live);
    }

    TEST(DirectoryTag, TextIsOneToTenAsciiLettersOrDigitsWithAnAllowedIconAndRgbColor) {
        EXPECT_TRUE(Directory::valid_server_tag("a", "shield", "#ABC123"));
        EXPECT_TRUE(Directory::valid_server_tag("ABC123DEF4", "shield", "#ABC123"));
        EXPECT_TRUE(Directory::valid_server_tag("AbC12", "gem", "#a1b2c3"));
        EXPECT_TRUE(Directory::valid_server_tag("AbC12", "star-six", "#a1b2c3"));
        EXPECT_TRUE(Directory::valid_server_tag("AbC12", "menorah", "#a1b2c3"));
        EXPECT_TRUE(Directory::valid_server_tag("AbC12", "pizza", "#a1b2c3"));
        for (const auto* text : {"", "ABC123DEF45", " A ", "a_b", "<b>", "\xD0\xA2\xD0\x95\xD0\x93", "a\xC3\xA9"})
            EXPECT_FALSE(Directory::valid_server_tag(text, "shield", "#ABC123")) << text;
        EXPECT_FALSE(Directory::valid_server_tag("TAG", "https://example.test/icon.svg", "#ABC123"));
        EXPECT_FALSE(Directory::valid_server_tag("TAG", "shield", "red"));
        EXPECT_FALSE(Directory::valid_server_tag("TAG", "shield", "#12345G"));
    }

    TEST_F(DirectoryTest, ServerTagsUseWholeObjectPatchesAndKeepTheServerSummaryCurrent) {
        auto doc = server(2, "Team", Role::Owner, {});
        open(doc.id, doc);
        ASSERT_TRUE(dir.can_set_server_tag("AbC12", "shield", "#a1b2c3"));
        dir.set_server_tag("AbC12", "shield", "#a1b2c3");
        const handlers::ServerTag tag{.text = "AbC12", .icon = "shield", .color = "#A1B2C3"};
        const handlers::ServersPatch set{.server_id = doc.id, .body = {.tag = api::Nullable<handlers::ServerTag>{tag}}};
        EXPECT_EQ(api.asked<handlers::ServersPatch>(), std::vector{set});
        doc.tag = api::Nullable<handlers::ServerTag>{tag};
        ++doc.version;
        api.answer(set, doc);
        ASSERT_NE(dir.selected_server(), nullptr);
        EXPECT_EQ(dir.selected_server()->tag, doc.tag);
        EXPECT_FALSE(dir.can_set_server_tag("AbC12", "shield", "#a1b2c3"));
        EXPECT_TRUE(dir.can_set_server_tag("AbC12", "star", "#a1b2c3"));
        EXPECT_TRUE(dir.can_set_server_tag("AbC12", "shield", "#123456"));
        dir.set_server_tag("\xD0\xA2\xD0\x95\xD0\x93", "shield", "#A1B2C3");
        EXPECT_TRUE(api.asked<handlers::ServersPatch>().empty());

        dir.clear_server_tag();
        const handlers::ServersPatch clear{.server_id = doc.id, .body = {.tag = api::Nullable<handlers::ServerTag>{}}};
        EXPECT_EQ(api.asked<handlers::ServersPatch>(), std::vector{clear});
        doc.tag = api::Nullable<handlers::ServerTag>{};
        ++doc.version;
        api.answer(clear, doc);
        EXPECT_EQ(dir.selected_server()->tag, doc.tag);
        dir.clear_server_tag();
        EXPECT_TRUE(api.asked<handlers::ServersPatch>().empty());
    }

    TEST_F(DirectoryTest, ServerTagChangesRequireManageServerPermission) {
        auto doc = role_server();
        doc.tag = api::Nullable<handlers::ServerTag>{
            handlers::ServerTag{.text = "TEAM", .icon = "shield", .color = "#123456"}};
        open(doc.id, doc);
        EXPECT_FALSE(dir.can_set_server_tag("NEW", "star", "#ABCDEF"));
        dir.set_server_tag("NEW", "star", "#ABCDEF");
        dir.clear_server_tag();
        EXPECT_TRUE(api.asked<handlers::ServersPatch>().empty());
    }

    TEST_F(DirectoryTest, AServerUsernameConflictIsRecognizedByItsCode) {
        dir.create_server("Team", "", "team");
        const auto create =
            handlers::ServersCreate{.body = {.name = "Team", .username = api::Nullable<std::string>{"team"}}};
        api.reply(encode(create), {.status = 409, .body = R"({"detail":"Reworded","code":"server_username_taken"})"});
        EXPECT_EQ(problems, std::vector{Directory::Problem::UsernameTaken});

        problems.clear();
        dir.create_server("Team", "", "team");
        api.reply(encode(create),
                  {.status = 409, .body = R"({"detail":"Server username already taken","code":"server_limit"})"});
        EXPECT_EQ(problems, std::vector{Directory::Problem::CreateServerFailed});
    }

    TEST_F(DirectoryTest, PublicServerCreationNormalizesUsernameAndReportsConflicts) {
        dir.create_server("Team", "", " @TEAM_42 ");
        const auto create =
            handlers::ServersCreate{.body = {.name = "Team", .username = api::Nullable<std::string>{"team_42"}}};
        EXPECT_EQ(api.asked<handlers::ServersCreate>(), std::vector{create});
        api.reply(encode(create), {.status = 409, .body = R"({"detail":"Server username already taken"})"});
        EXPECT_EQ(problems, std::vector{Directory::Problem::UsernameTaken});
        EXPECT_TRUE(dir.servers().empty());
        dir.create_server("Team", "", "@new_team");
        auto doc = server(2, "Team", Role::Owner, {});
        doc.username = api::Nullable<std::string>{"new_team"};
        api.answer(
            handlers::ServersCreate{.body = {.name = "Team", .username = api::Nullable<std::string>{"new_team"}}},
            doc);
        ASSERT_NE(dir.selected_server(), nullptr);
        EXPECT_EQ(dir.selected_server()->username, doc.username);
    }

    TEST_F(DirectoryTest, ServerUsernameValidationAndPrivacyPatch) {
        EXPECT_TRUE(Directory::valid_server_username(""));
        EXPECT_TRUE(Directory::valid_server_username(" @Team_42 "));
        for (const auto invalid : {"@", "ab", "has space", "кириллица", "x-y", "a/b"})
            EXPECT_FALSE(Directory::valid_server_username(invalid));
        auto doc = server(2, "a", Role::Owner, {});
        doc.username = api::Nullable<std::string>{"team_42"};
        dir.listed({summary(2, "a", Role::Owner)});
        open(doc.id, doc);
        EXPECT_FALSE(dir.can_set_server_username("@TEAM_42"));
        ASSERT_TRUE(dir.can_set_server_username(""));
        dir.set_server_username("");
        const auto patch =
            handlers::ServersPatch{.server_id = doc.id, .body = {.username = api::Nullable<std::string>{}}};
        EXPECT_EQ(api.asked<handlers::ServersPatch>(), std::vector{patch});
        doc.username = api::Nullable<std::string>{};
        ++doc.version;
        api.answer(patch, doc);
        ASSERT_TRUE(dir.selected_server()->username);
        EXPECT_FALSE(dir.selected_server()->username->as_optional());
    }

    TEST_F(DirectoryTest, PublicSearchRejectsStaleRepliesAndJoinHandlesPrivacyRace) {
        const handlers::PublicServer found{.id = handlers::ServerId{2},
                                           .name = "Team",
                                           .username = "team",
                                           .member_count = 5};
        const auto first = handlers::ServersSearch{.body = {.query = "t"}};
        const auto second = handlers::ServersSearch{.body = {.query = "team"}};
        dir.search_servers("@T");
        EXPECT_TRUE(dir.discovery_busy());
        dir.search_servers("@TEAM");
        api.answer(first, {found});
        EXPECT_TRUE(dir.discovery_busy());
        EXPECT_TRUE(dir.public_servers().empty());
        api.answer(second, {found});
        EXPECT_FALSE(dir.discovery_busy());
        EXPECT_TRUE(dir.servers().empty());
        const auto join = handlers::ServersJoin{.server_id = found.id};
        dir.join_server(found.id);
        dir.join_server(found.id);
        EXPECT_EQ(api.count(join), 1u);
        api.fail(join, 404);
        EXPECT_EQ(dir.discovery_problem(), Directory::Problem::PublicServerUnavailable);
        EXPECT_FALSE(dir.selection().server);
        dir.join_server(found.id);
        auto doc = server(2, "Team", Role::Member, {});
        doc.username = api::Nullable<std::string>{"team"};
        api.answer(join, doc);
        EXPECT_EQ(dir.selection().server, found.id);
        ASSERT_NE(dir.selected_server(), nullptr);
        EXPECT_EQ(dir.selected_server()->username, doc.username);
        dir.search_servers("@t");
        dir.search_servers("");
        api.answer(first, {found});
        EXPECT_TRUE(dir.public_servers().empty());
    }

    TEST_F(DirectoryTest, LegacyMembersCanKickOtherMembersButNotSelfOrOwner) {
        auto doc = role_server();
        doc.authorization_mode = handlers::AuthorizationMode::Legacy;
        doc.permissions = std::vector{handlers::Permission::ViewChannel};
        open(doc.id, doc);
        EXPECT_TRUE(dir.can_kick_member(handlers::UserId{3}));
        EXPECT_FALSE(dir.can_kick_member(kSelf));
        EXPECT_FALSE(dir.can_kick_member(handlers::UserId{9}));
        EXPECT_FALSE(dir.can_kick_member(handlers::UserId{999}));
        dir.kick_member(kSelf);
        dir.kick_member(handlers::UserId{9});
        EXPECT_TRUE(api.asked<handlers::ServersMembersKick>().empty());
        dir.kick_member(handlers::UserId{3});
        EXPECT_TRUE(dir.member_kicking());
        dir.kick_member(handlers::UserId{3});
        ASSERT_EQ(api.asked<handlers::ServersMembersKick>().size(), 1u);
    }

    TEST_F(DirectoryTest, RolesKickRequiresPermissionAndStrictMemberHierarchy) {
        auto doc = role_server();
        open(doc.id, doc);
        EXPECT_FALSE(dir.can_kick_member(handlers::UserId{3}));
        doc.permissions->push_back(handlers::Permission::KickMembers);
        ++doc.version;
        dir.received(doc);
        EXPECT_TRUE(dir.can_kick_member(handlers::UserId{3}));
        doc.members[1].role_ids = std::vector{handlers::RoleId{103}};
        doc.permissions->push_back(handlers::Permission::Administrator);
        ++doc.version;
        dir.received(doc);
        EXPECT_FALSE(dir.can_kick_member(handlers::UserId{3}));
        dir.kick_member(handlers::UserId{3});
        EXPECT_TRUE(api.asked<handlers::ServersMembersKick>().empty());
        doc.owner_id = kSelf;
        doc.permissions = std::vector<handlers::Permission>{};
        ++doc.version;
        dir.received(doc);
        EXPECT_TRUE(dir.can_kick_member(handlers::UserId{3}));
        EXPECT_FALSE(dir.can_kick_member(kSelf));
    }

    TEST_F(DirectoryTest, KickSuccessReloadsTheAuthoritativeMembershipWithoutDroppingTheServer) {
        auto doc = role_server();
        doc.permissions->push_back(handlers::Permission::KickMembers);
        open(doc.id, doc);
        dir.kick_member(handlers::UserId{3});
        api.done(handlers::ServersMembersKick{.server_id = doc.id, .user_id = handlers::UserId{3}});
        EXPECT_FALSE(dir.member_kicking());
        EXPECT_FALSE(dir.kick_problem());
        const auto get = handlers::ServersGet{.server_id = doc.id};
        ASSERT_EQ(api.asked<handlers::ServersGet>(), std::vector{get});
        doc.members.erase(doc.members.begin() + 1);
        ++doc.version;
        api.answer(get, doc);
        ASSERT_NE(dir.document(), nullptr);
        EXPECT_EQ(dir.document()->members.size(), 2u);
        EXPECT_EQ(dir.selection().server, doc.id);
        ASSERT_EQ(dir.servers().size(), 1u);
        EXPECT_EQ(dir.servers().front().version, doc.version);
    }

    TEST_F(DirectoryTest, KickFailureKeepsMembershipAndRefreshesRevokedPermissions) {
        auto doc = role_server();
        doc.permissions->push_back(handlers::Permission::KickMembers);
        open(doc.id, doc);
        const auto kick = handlers::ServersMembersKick{.server_id = doc.id, .user_id = handlers::UserId{3}};
        dir.kick_member(kick.user_id);
        api.fail(kick, 500);
        EXPECT_EQ(dir.kick_problem(), Directory::Problem::KickMemberFailed);
        EXPECT_FALSE(dir.member_kicking());
        EXPECT_TRUE(dir.can_kick_member(kick.user_id));
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        dir.kick_member(kick.user_id);
        EXPECT_FALSE(dir.kick_problem());
        api.fail(kick, 403);
        EXPECT_EQ(dir.kick_problem(), Directory::Problem::KickDenied);
        doc.permissions = std::vector{handlers::Permission::ViewChannel};
        ++doc.version;
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        EXPECT_FALSE(dir.can_kick_member(kick.user_id));
        EXPECT_EQ(dir.document()->members.size(), 3u);
    }

    TEST_F(DirectoryTest, LateKickRepliesCannotMutateAnotherSelectionOrAnEndedDirectory) {
        auto doc = role_server();
        doc.permissions->push_back(handlers::Permission::KickMembers);
        open(doc.id, doc);
        const auto kick = handlers::ServersMembersKick{.server_id = doc.id, .user_id = handlers::UserId{3}};
        dir.kick_member(kick.user_id);
        open(handlers::ServerId{4}, server(4, "other", Role::Member, {}));
        EXPECT_FALSE(dir.member_kicking());
        api.fail(kick, 403);
        EXPECT_FALSE(dir.kick_problem());
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        EXPECT_TRUE(problems.empty());
        open(doc.id, doc);
        dir.kick_member(kick.user_id);
        dir.end();
        api.done(kick);
        EXPECT_FALSE(dir.member_kicking());
        EXPECT_FALSE(dir.can_kick_member(kick.user_id));
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
    }

    TEST_F(DirectoryTest, NothingIsAskedOfTheApiUntilACommand) {
        EXPECT_TRUE(api.asked().empty());
        EXPECT_TRUE(dir.servers().empty());
    }

    TEST_F(DirectoryTest, InitialServerListArrivesWithoutWaitingForTheGateway) {
        dir.load_servers();
        ASSERT_EQ(api.asked<handlers::ServersList>().size(), 1u);
        const auto servers = std::vector{summary(2, "a"), summary(3, "b")};
        api.answer(handlers::ServersList{}, servers);
        EXPECT_EQ(dir.servers(), servers);
        EXPECT_EQ(heard(), std::vector<std::string>{"servers"});
        EXPECT_EQ(dir.selection(), Directory::Selection{});
        EXPECT_TRUE(subscribed.empty());
    }

    TEST_F(DirectoryTest, LateInitialListCannotOverwriteAGatewaySnapshotEvenWhenTheSnapshotIsEmpty) {
        dir.load_servers();
        dir.listed({});
        api.answer(handlers::ServersList{}, std::vector{summary(2, "old")});
        EXPECT_TRUE(dir.servers().empty());
        EXPECT_TRUE(heard().empty());

        dir.load_servers();
        const auto current = std::vector{summary(3, "new", Role::Member, 2)};
        dir.listed(current);
        api.answer(handlers::ServersList{}, std::vector{summary(2, "old")});
        EXPECT_EQ(dir.servers(), current);
        EXPECT_EQ(heard(), std::vector<std::string>{"servers"});
    }

    TEST_F(DirectoryTest, LateInitialListCannotUndoAServerDocumentOrDeletion) {
        dir.load_servers();
        dir.received(server(3, "new", Role::Member, {}));
        api.answer(handlers::ServersList{}, std::vector{summary(2, "old")});
        ASSERT_EQ(dir.servers().size(), 1u);
        EXPECT_EQ(dir.servers().front().id, handlers::ServerId{3});

        dir.load_servers();
        dir.deleted(handlers::ServerId{3});
        api.answer(handlers::ServersList{}, std::vector{summary(3, "deleted")});
        EXPECT_TRUE(dir.servers().empty());

        dir.load_servers();
        dir.deleted(handlers::ServerId{2});
        api.answer(handlers::ServersList{}, std::vector{summary(2, "deleted before arrival")});
        EXPECT_TRUE(dir.servers().empty());
    }

    TEST_F(DirectoryTest, ANewListRequestSupersedesAnOlderReply) {
        dir.load_servers();
        dir.load_servers();
        api.answer(handlers::ServersList{}, std::vector{summary(2, "old")});
        EXPECT_TRUE(dir.servers().empty());
        const auto current = std::vector{summary(3, "new")};
        api.answer(handlers::ServersList{}, current);
        EXPECT_EQ(dir.servers(), current);
    }

    TEST_F(DirectoryTest, InitialListFailureLeavesTheGatewayAbleToPopulateServers) {
        dir.load_servers();
        api.fail(handlers::ServersList{}, 503);
        EXPECT_TRUE(dir.servers().empty());
        EXPECT_TRUE(problems.empty());
        EXPECT_TRUE(api.asked().empty());
        const auto current = std::vector{summary(2, "a")};
        dir.listed(current);
        EXPECT_EQ(dir.servers(), current);
    }

    TEST_F(DirectoryTest, EndingRejectsLateInitialListsAndNewRequests) {
        dir.load_servers();
        dir.end();
        api.answer(handlers::ServersList{}, std::vector{summary(2, "a")});
        dir.load_servers();
        EXPECT_TRUE(dir.servers().empty());
        EXPECT_TRUE(heard().empty());
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(DirectoryTest, RoleAssignmentExplainsTheSameDecisionUsedByMutations) {
        using Result = Directory::RoleAssignment;
        const handlers::RoleId role{102};
        EXPECT_EQ(dir.role_assignment(kSelf, role, true), Result::Unavailable);
        auto doc = role_server();
        open(doc.id, doc);
        EXPECT_TRUE(dir.can_manage_roles());
        EXPECT_EQ(dir.role_assignment(kSelf, role, true), Result::Allowed);
        EXPECT_EQ(dir.role_assignment(kSelf, handlers::RoleId{103}, true), Result::RoleHierarchy);
        EXPECT_EQ(dir.role_assignment(handlers::UserId{9}, role, true), Result::OwnerProtected);
        EXPECT_EQ(dir.role_assignment(handlers::UserId{99}, role, true), Result::Unavailable);
        EXPECT_EQ(dir.role_assignment(kSelf, handlers::RoleId{100}, true), Result::Unavailable);

        doc.members[1].role_ids = std::vector{handlers::RoleId{103}};
        doc.roles->at(2).permissions = std::vector{handlers::Permission::Administrator};
        ++doc.version;
        dir.received(doc);
        EXPECT_EQ(dir.role_assignment(handlers::UserId{3}, role, true), Result::MemberHierarchy);
        EXPECT_EQ(dir.role_assignment(kSelf, role, true), Result::MissingGrantPermission);
        EXPECT_EQ(dir.role_assignment(kSelf, role, false), Result::Allowed);
        EXPECT_FALSE(dir.can_assign_role(kSelf, role));
        EXPECT_TRUE(dir.can_assign_role(kSelf, role, false));
        dir.set_member_role(kSelf, role, true);
        EXPECT_TRUE(api.asked<handlers::ServersMembersRolesPut>().empty());

        doc.permissions = std::vector{handlers::Permission::ViewChannel};
        ++doc.version;
        dir.received(doc);
        EXPECT_FALSE(dir.can_manage_roles());
        EXPECT_EQ(dir.role_assignment(kSelf, role, true), Result::MissingPermission);
    }

    TEST_F(DirectoryTest, RoleHierarchyPreventsSelfAndPeerElevationAndReorderIncludesEveryone) {
        open(handlers::ServerId{2}, role_server());
        EXPECT_FALSE(dir.is_owner());
        EXPECT_TRUE(dir.can_edit_role(handlers::RoleId{101}));
        EXPECT_FALSE(dir.can_edit_role(handlers::RoleId{103}));
        EXPECT_TRUE(dir.can_assign_role(handlers::UserId{3}, handlers::RoleId{102}));
        EXPECT_TRUE(dir.can_assign_role(kSelf, handlers::RoleId{102}));
        EXPECT_FALSE(dir.can_assign_role(kSelf, handlers::RoleId{103}));
        EXPECT_FALSE(dir.can_assign_role(handlers::UserId{9}, handlers::RoleId{102}));
        EXPECT_TRUE(dir.can_move_role(handlers::RoleId{101}, 1));
        EXPECT_FALSE(dir.can_move_role(handlers::RoleId{101}, -1));
        EXPECT_FALSE(dir.can_move_role(handlers::RoleId{102}, 1));
        EXPECT_FALSE(dir.can_move_role(handlers::RoleId{100}, 1));
        EXPECT_FALSE(dir.can_move_role(handlers::RoleId{101}, 0));
        dir.move_role(handlers::RoleId{101}, 1);
        const auto requests = api.asked<handlers::ServersRolesOrder>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(
            requests[0].body.role_ids,
            (std::vector{handlers::RoleId{100}, handlers::RoleId{102}, handlers::RoleId{101}, handlers::RoleId{103}}));
        EXPECT_TRUE(dir.role_pending());
    }

    TEST_F(DirectoryTest, SteppingDownUsesPositionsEvenWhenTheDocumentIsNotSorted) {
        auto doc = role_server();
        for (auto& role : *doc.roles) role.position *= 10;
        std::swap(doc.roles->at(1), doc.roles->at(2));
        open(doc.id, doc);
        EXPECT_TRUE(dir.can_move_role(handlers::RoleId{102}, -1));
        dir.move_role(handlers::RoleId{102}, -1);
        const auto requests = api.asked<handlers::ServersRolesOrder>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(
            requests[0].body.role_ids,
            (std::vector{handlers::RoleId{100}, handlers::RoleId{102}, handlers::RoleId{101}, handlers::RoleId{103}}));
    }

    TEST_F(DirectoryTest, ReorderKeepsPermissionChecksStableAndSerializesOtherMutations) {
        auto doc = role_server();
        doc.channels[0].permissions->push_back(handlers::Permission::ManageChannels);
        open(doc.id, doc);
        const auto editable = handlers::RoleId{101};
        const auto higher = handlers::RoleId{103};
        const auto assignable = handlers::RoleId{102};
        const auto member = handlers::UserId{3};
        const auto channel = handlers::ChannelId{10};
        ASSERT_TRUE(dir.can_edit_role(editable));
        ASSERT_FALSE(dir.can_edit_role(higher));
        ASSERT_TRUE(dir.can_assign_role(member, assignable));
        ASSERT_FALSE(dir.can_assign_role(handlers::UserId{9}, assignable));
        ASSERT_TRUE(dir.can_edit_overwrite(channel, editable, {}));
        ASSERT_TRUE(dir.can_edit_overwrite(channel, {}, member));
        ASSERT_FALSE(dir.role_pending());
        ASSERT_FALSE(dir.role_reordering());

        dir.move_role_to(editable, assignable, true);
        const auto orders = api.asked<handlers::ServersRolesOrder>();
        ASSERT_EQ(orders.size(), 1u);
        EXPECT_TRUE(dir.role_pending());
        EXPECT_TRUE(dir.role_reordering());
        EXPECT_TRUE(dir.can_edit_role(editable));
        EXPECT_FALSE(dir.can_edit_role(higher));
        EXPECT_TRUE(dir.can_assign_role(member, assignable));
        EXPECT_FALSE(dir.can_assign_role(handlers::UserId{9}, assignable));
        EXPECT_TRUE(dir.can_edit_overwrite(channel, editable, {}));
        EXPECT_TRUE(dir.can_edit_overwrite(channel, {}, member));
        EXPECT_FALSE(dir.can_move_role_to(editable, assignable, true));
        dir.move_role_to(editable, assignable, true);
        dir.move_role(editable, 1);
        dir.update_role(editable, {.name = "edited"});
        dir.delete_role(editable);
        dir.create_role({.name = "created"});
        dir.set_member_role(member, assignable, true);
        EXPECT_EQ(api.asked().size(), 1u);

        doc.roles->at(1).position = 2;
        doc.roles->at(2).position = 1;
        ++doc.version;
        api.answer(orders.front(), doc);
        EXPECT_FALSE(dir.role_pending());
        EXPECT_FALSE(dir.role_reordering());
        EXPECT_TRUE(dir.can_edit_role(editable));
        EXPECT_TRUE(dir.can_assign_role(member, assignable));
        EXPECT_TRUE(dir.can_edit_overwrite(channel, editable, {}));
        EXPECT_TRUE(dir.can_edit_overwrite(channel, {}, member));
    }

    TEST_F(DirectoryTest, MetadataEditReportsBusyWithoutReorderAndCanRecoverIntoReordering) {
        auto doc = role_server();
        open(doc.id, doc);
        dir.update_role(handlers::RoleId{101}, {.name = "edited"});
        const auto edits = api.asked<handlers::ServersRolesPatch>();
        ASSERT_EQ(edits.size(), 1u);
        EXPECT_TRUE(dir.role_pending());
        EXPECT_FALSE(dir.role_reordering());
        EXPECT_TRUE(dir.can_edit_role(handlers::RoleId{101}));
        EXPECT_TRUE(dir.can_assign_role(handlers::UserId{3}, handlers::RoleId{102}));
        dir.update_role(handlers::RoleId{101}, {.name = "duplicate"});
        dir.move_role_to(handlers::RoleId{101}, handlers::RoleId{102}, true);
        EXPECT_EQ(api.asked().size(), 1u);
        api.fail(edits.front(), 503);
        EXPECT_FALSE(dir.role_pending());
        EXPECT_FALSE(dir.role_reordering());
        EXPECT_EQ(dir.role_problem(), Directory::Problem::RoleChangeFailed);

        dir.move_role(handlers::RoleId{101}, 1);
        const auto orders = api.asked<handlers::ServersRolesOrder>();
        ASSERT_EQ(orders.size(), 1u);
        EXPECT_TRUE(dir.role_pending());
        EXPECT_TRUE(dir.role_reordering());
        EXPECT_FALSE(dir.role_problem());
        doc.roles->at(1).position = 2;
        doc.roles->at(2).position = 1;
        ++doc.version;
        api.answer(orders.front(), doc);
        EXPECT_FALSE(dir.role_pending());
        EXPECT_FALSE(dir.role_reordering());
    }

    TEST_F(DirectoryTest, ForbiddenReorderClearsBusyStateAndRefreshesActualPermissions) {
        auto doc = role_server();
        doc.channels[0].permissions->push_back(handlers::Permission::ManageChannels);
        open(doc.id, doc);
        dir.move_role(handlers::RoleId{101}, 1);
        const auto orders = api.asked<handlers::ServersRolesOrder>();
        ASSERT_EQ(orders.size(), 1u);
        ASSERT_TRUE(dir.role_pending());
        ASSERT_TRUE(dir.role_reordering());
        api.fail(orders.front(), 403);
        EXPECT_FALSE(dir.role_pending());
        EXPECT_FALSE(dir.role_reordering());
        EXPECT_EQ(dir.role_problem(), Directory::Problem::RolesDenied);
        EXPECT_TRUE(dir.can_edit_role(handlers::RoleId{101}));
        ASSERT_EQ(api.asked<handlers::ServersGet>().size(), 1u);

        doc.permissions = std::vector{handlers::Permission::ViewChannel, handlers::Permission::Connect};
        ++doc.version;
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        EXPECT_FALSE(dir.role_pending());
        EXPECT_FALSE(dir.role_reordering());
        EXPECT_FALSE(dir.can_edit_role(handlers::RoleId{101}));
        EXPECT_FALSE(dir.can_assign_role(handlers::UserId{3}, handlers::RoleId{102}));
        EXPECT_FALSE(dir.can_edit_overwrite(handlers::ChannelId{10}, handlers::RoleId{101}, {}));
        dir.move_role(handlers::RoleId{101}, 1);
        EXPECT_TRUE(api.asked<handlers::ServersRolesOrder>().empty());
    }

    TEST_F(DirectoryTest, SelfAssignmentUsesTheCurrentHierarchyAndPermissionMask) {
        auto doc = role_server();
        doc.roles->at(2).permissions = std::vector{handlers::Permission::ManageRoles};
        open(doc.id, doc);
        EXPECT_TRUE(dir.can_assign_role(kSelf, handlers::RoleId{102}));
        EXPECT_FALSE(dir.can_assign_role(kSelf, handlers::RoleId{100}));
        EXPECT_FALSE(dir.can_assign_role(kSelf, handlers::RoleId{103}, false));
        EXPECT_FALSE(dir.can_edit_overwrite(handlers::ChannelId{10}, {}, kSelf));
        dir.set_member_role(kSelf, handlers::RoleId{102}, true);
        const auto grant =
            handlers::ServersMembersRolesPut{.server_id = doc.id, .user_id = kSelf, .role_id = handlers::RoleId{102}};
        EXPECT_EQ(api.asked<handlers::ServersMembersRolesPut>(), std::vector{grant});
        doc.members[0].role_ids->push_back(handlers::RoleId{102});
        ++doc.version;
        api.answer(grant, doc);
        dir.set_member_role(kSelf, handlers::RoleId{102}, false);
        const auto remove = handlers::ServersMembersRolesDelete{.server_id = doc.id,
                                                                .user_id = kSelf,
                                                                .role_id = handlers::RoleId{102}};
        EXPECT_EQ(api.asked<handlers::ServersMembersRolesDelete>(), std::vector{remove});
        doc.members[0].role_ids->pop_back();
        doc.roles->at(2).permissions = std::vector{handlers::Permission::Administrator};
        ++doc.version;
        api.answer(remove, doc);
        EXPECT_FALSE(dir.can_assign_role(kSelf, handlers::RoleId{102}));
        EXPECT_TRUE(dir.can_assign_role(kSelf, handlers::RoleId{102}, false));
        dir.set_member_role(kSelf, handlers::RoleId{102}, true);
        EXPECT_TRUE(api.asked<handlers::ServersMembersRolesPut>().empty());
        doc.permissions = std::vector{handlers::Permission::ViewChannel};
        ++doc.version;
        dir.received(doc);
        EXPECT_FALSE(dir.can_assign_role(kSelf, handlers::RoleId{101}));
    }

    TEST_F(DirectoryTest, SelfRoleChangeStillProtectsPeerOwnerAndMissingMembers) {
        auto doc = role_server();
        doc.members[1].role_ids = std::vector{handlers::RoleId{103}};
        open(doc.id, doc);
        EXPECT_FALSE(dir.can_assign_role(handlers::UserId{3}, handlers::RoleId{102}));
        EXPECT_FALSE(dir.can_assign_role(handlers::UserId{9}, handlers::RoleId{102}));
        EXPECT_FALSE(dir.can_assign_role(handlers::UserId{999}, handlers::RoleId{102}));
        doc.owner_id = kSelf;
        ++doc.version;
        dir.received(doc);
        EXPECT_TRUE(dir.can_assign_role(kSelf, handlers::RoleId{103}));
        EXPECT_TRUE(dir.can_assign_role(handlers::UserId{3}, handlers::RoleId{103}));
    }

    TEST_F(DirectoryTest, ForbiddenRoleWriteReloadsRightsAndClearsHiddenChannelSelection) {
        auto doc = role_server();
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        dir.update_role(handlers::RoleId{101}, {.name = "changed"});
        const auto requests = api.asked<handlers::ServersRolesPatch>();
        ASSERT_EQ(requests.size(), 1u);
        api.fail(requests[0], 403);
        EXPECT_FALSE(dir.role_pending());
        EXPECT_EQ(dir.role_problem(), Directory::Problem::RolesDenied);
        doc.version++;
        doc.channels.erase(doc.channels.begin());
        doc.permissions = std::vector{handlers::Permission::ViewChannel};
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        EXPECT_FALSE(dir.selection().channel);
        EXPECT_FALSE(dir.can_edit_role(handlers::RoleId{101}));
    }

    TEST_F(DirectoryTest, DraggingARoleAcrossMultiplePositionsSubmitsOneCompleteAscendingOrder) {
        auto doc = role_server();
        doc.owner_id = kSelf;
        open(doc.id, doc);
        EXPECT_TRUE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{103}, true));
        dir.move_role_to(handlers::RoleId{101}, handlers::RoleId{103}, true);
        const auto requests = api.asked<handlers::ServersRolesOrder>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(
            requests.front().body.role_ids,
            (std::vector{handlers::RoleId{100}, handlers::RoleId{102}, handlers::RoleId{103}, handlers::RoleId{101}}));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{103}, handlers::RoleId{100}, true));
        dir.move_role_to(handlers::RoleId{103}, handlers::RoleId{100}, true);
        EXPECT_EQ(api.asked<handlers::ServersRolesOrder>().size(), 1u);
    }

    TEST_F(DirectoryTest, DraggingToEveryonePlacesTheRoleImmediatelyAboveIt) {
        auto doc = role_server();
        doc.owner_id = kSelf;
        open(doc.id, doc);
        EXPECT_TRUE(dir.can_move_role_to(handlers::RoleId{103}, handlers::RoleId{100}, true));
        dir.move_role_to(handlers::RoleId{103}, handlers::RoleId{100}, true);
        const auto requests = api.asked<handlers::ServersRolesOrder>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(
            requests.front().body.role_ids,
            (std::vector{handlers::RoleId{100}, handlers::RoleId{103}, handlers::RoleId{101}, handlers::RoleId{102}}));
    }

    TEST_F(DirectoryTest, DraggingRespectsHierarchyEveryoneAndNoOpBoundaries) {
        const auto doc = role_server();
        open(doc.id, doc);
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{103}, true));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{103}, handlers::RoleId{101}, false));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{100}, handlers::RoleId{101}, true));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{102}, handlers::RoleId{100}, false));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{100}, true));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{102}, false));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{101}, true));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{999}, true));
        EXPECT_FALSE(dir.can_assign_role(handlers::UserId{3}, handlers::RoleId{103}));
        dir.move_role_to(handlers::RoleId{101}, handlers::RoleId{103}, true);
        EXPECT_TRUE(api.asked<handlers::ServersRolesOrder>().empty());
        // Dropping just below one's highest role only moves roles below the boundary.
        EXPECT_TRUE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{103}, false));
        auto revoked = doc;
        ++revoked.version;
        revoked.permissions = std::vector{handlers::Permission::ViewChannel};
        dir.received(revoked);
        dir.move_role_to(handlers::RoleId{101}, handlers::RoleId{102}, true);
        EXPECT_TRUE(api.asked<handlers::ServersRolesOrder>().empty());
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{102}, true));
    }

    TEST_F(DirectoryTest, DraggingCannotSubmitToAnEndedOrLegacyDirectory) {
        open(handlers::ServerId{2}, server(2, "legacy", Role::Owner, {}));
        EXPECT_FALSE(dir.can_move_role_to(handlers::RoleId{101}, handlers::RoleId{102}, true));
        open(handlers::ServerId{2}, role_server());
        dir.end();
        dir.move_role_to(handlers::RoleId{101}, handlers::RoleId{102}, true);
        EXPECT_TRUE(api.asked<handlers::ServersRolesOrder>().empty());
    }

    TEST_F(DirectoryTest, ChannelPermissionsOverrideLegacyOwnerAndOldRosterRepliesAreDiscarded) {
        auto doc = role_server();
        open(doc.id, doc);
        EXPECT_FALSE(dir.has_permission(handlers::Permission::Speak, handlers::ChannelId{10}));
        EXPECT_FALSE(dir.has_permission(handlers::Permission::Connect, handlers::ChannelId{11}));
        dir.select_channel(handlers::ChannelId{10});
        dir.select_channel(handlers::ChannelId{11});
        const auto old =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        const auto current =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{11}};
        api.answer(old, doc.members);
        EXPECT_FALSE(dir.channel_members());
        api.answer(current, std::vector<handlers::ServerMember>{doc.members[0]});
        ASSERT_TRUE(dir.channel_members());
        EXPECT_EQ(dir.channel_members()->size(), 1u);
        dir.delete_server(doc.id);
        EXPECT_TRUE(api.asked<handlers::ServersDelete>().empty());
    }

    TEST_F(DirectoryTest, MemberRoleRefreshKeepsThePermittedRosterAndUpdatesItsAssignments) {
        auto doc = role_server();
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto roster =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        api.answer(roster, std::vector{doc.members[0], doc.members[1]});
        dir.set_member_role(handlers::UserId{3}, handlers::RoleId{102}, true);
        const auto grant = handlers::ServersMembersRolesPut{.server_id = doc.id,
                                                            .user_id = handlers::UserId{3},
                                                            .role_id = handlers::RoleId{102}};
        doc.members[1].role_ids->push_back(handlers::RoleId{102});
        doc.members[1].user = user(3, "member", 2, "Renamed");
        ++doc.version;
        api.answer(grant, doc);

        ASSERT_TRUE(dir.channel_members());
        EXPECT_EQ(*dir.channel_members(), (std::vector{doc.members[0], doc.members[1]}));
        EXPECT_EQ(api.count(roster), 1u);
        api.answer(roster, std::vector{doc.members[1]});
        ASSERT_TRUE(dir.channel_members());
        EXPECT_EQ(*dir.channel_members(), std::vector{doc.members[1]});
    }

    TEST_F(DirectoryTest, RefreshPrunesDeparturesWithoutAddingUnconfirmedChannelMembers) {
        auto doc = role_server();
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto roster =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        api.answer(roster, std::vector{doc.members[0], doc.members[1]});
        doc.members.erase(doc.members.begin() + 1);
        doc.members.push_back({.user = user(5, "new"), .role = Role::Member});
        ++doc.version;
        dir.received(doc);

        ASSERT_TRUE(dir.channel_members());
        EXPECT_EQ(*dir.channel_members(), std::vector{doc.members[0]});
        api.answer(roster, std::vector{doc.members[0], doc.members.back()});
        EXPECT_EQ(*dir.channel_members(), (std::vector{doc.members[0], doc.members.back()}));
    }

    TEST_F(DirectoryTest, OlderRosterRefreshCannotRestoreADepartedMember) {
        auto doc = role_server();
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto roster =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        api.answer(roster, doc.members);
        ++doc.version;
        dir.received(doc);
        const auto older = doc.members;
        doc.members.erase(doc.members.begin() + 1);
        ++doc.version;
        dir.received(doc);
        ASSERT_EQ(api.count(roster), 2u);

        api.answer(roster, older);
        ASSERT_TRUE(dir.channel_members());
        EXPECT_EQ(*dir.channel_members(), doc.members);
        api.answer(roster, std::vector{doc.members[0]});
        EXPECT_EQ(*dir.channel_members(), std::vector{doc.members[0]});
    }

    TEST_F(DirectoryTest, RevokedChannelViewClearsTheCachedRosterAndRejectsItsLateRefresh) {
        auto doc = role_server();
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto roster =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        api.answer(roster, doc.members);
        ++doc.version;
        dir.received(doc);
        doc.channels[0].permissions = std::vector{handlers::Permission::Connect};
        ++doc.version;
        dir.received(doc);

        EXPECT_FALSE(dir.selection().channel);
        EXPECT_FALSE(dir.channel_members());
        ASSERT_EQ(api.count(roster), 1u);
        api.answer(roster, doc.members);
        EXPECT_FALSE(dir.channel_members());
        EXPECT_FALSE(dir.selection().channel);
    }

    TEST_F(DirectoryTest, SwitchingChannelsAndServersClearsACachedRosterBeforeAnyReply) {
        auto doc = role_server();
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto old =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        const auto current =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{11}};
        api.answer(old, doc.members);
        ++doc.version;
        dir.received(doc);
        dir.select_channel(handlers::ChannelId{11});
        EXPECT_FALSE(dir.channel_members());
        api.answer(old, doc.members);
        EXPECT_FALSE(dir.channel_members());
        api.answer(current, std::vector{doc.members[0]});
        ASSERT_TRUE(dir.channel_members());
        ++doc.version;
        dir.received(doc);
        dir.select_server(handlers::ServerId{3});
        EXPECT_FALSE(dir.channel_members());
        api.answer(current, doc.members);
        EXPECT_FALSE(dir.channel_members());
        EXPECT_EQ(dir.selection().server, handlers::ServerId{3});
    }

    TEST_F(DirectoryTest, CallServerRightsCanRefreshWithoutChangingTheBrowsedServer) {
        auto doc = role_server();
        open(doc.id, doc);
        dir.received(server(3, "other", Role::Member, {channel(20, "other")}));
        dir.select_server(handlers::ServerId{3});
        auto summaries = dir.servers();
        for (auto& summary : summaries)
            if (summary.id == doc.id)
                summary.version++;
        dir.listed(summaries);
        EXPECT_FALSE(dir.channel_permissions(doc.id, handlers::ChannelId{10}));
        dir.refresh_permissions(doc.id);
        dir.refresh_permissions(doc.id);
        EXPECT_EQ(api.asked<handlers::ServersGet>().size(), 1u);
        doc.version++;
        doc.channels.erase(doc.channels.begin());
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        const auto rights = dir.channel_permissions(doc.id, handlers::ChannelId{10});
        ASSERT_TRUE(rights);
        EXPECT_TRUE(rights->empty());
        EXPECT_EQ(dir.selection().server, handlers::ServerId{3});
    }

    TEST_F(DirectoryTest, LegacyMembersRetainVoiceAccessWithoutManagementRights) {
        open(handlers::ServerId{2}, server(2, "old", Role::Member, {channel(10, "voice")}));
        EXPECT_TRUE(dir.has_permission(handlers::Permission::Connect, handlers::ChannelId{10}));
        EXPECT_TRUE(dir.has_permission(handlers::Permission::Speak, handlers::ChannelId{10}));
        EXPECT_FALSE(dir.has_permission(handlers::Permission::ManageRoles));
    }

    TEST_F(DirectoryTest, DelayedPermissionNotFoundDoesNotDeleteANewerPermittedServer) {
        auto doc = role_server();
        open(doc.id, doc);
        auto summaries = dir.servers();
        summaries[0].version++;
        dir.listed(summaries);
        dir.refresh_permissions(doc.id);
        doc.version += 2;
        dir.received(doc);
        api.fail(handlers::ServersGet{.server_id = doc.id}, 404);
        ASSERT_NE(dir.server(doc.id), nullptr);
        EXPECT_EQ(dir.server(doc.id)->version, doc.version);
        ASSERT_TRUE(dir.channel_permissions(doc.id, handlers::ChannelId{10}));
        EXPECT_TRUE(dir.selection().server);
    }

    TEST_F(DirectoryTest, FailedPermissionRefreshDoesNotLoopAndCanRetryAfterNetworkRecovery) {
        auto doc = role_server();
        open(doc.id, doc);
        auto summaries = dir.servers();
        summaries[0].version++;
        dir.listed(summaries);
        dir.refresh_permissions(doc.id);
        api.fail(handlers::ServersGet{.server_id = doc.id}, 503);
        dir.refresh_permissions(doc.id);
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        dir.refresh_permissions(doc.id, true);
        EXPECT_EQ(api.asked<handlers::ServersGet>().size(), 1u);
        doc.version++;
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        EXPECT_TRUE(dir.channel_permissions(doc.id, handlers::ChannelId{10}));
    }

    TEST_F(DirectoryTest, StalePermissionDocumentWaitsForASeparateRetry) {
        auto doc = role_server();
        open(doc.id, doc);
        auto summaries = dir.servers();
        summaries[0].version++;
        dir.listed(summaries);
        dir.refresh_permissions(doc.id);
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        EXPECT_FALSE(dir.channel_permissions(doc.id, handlers::ChannelId{10}));
        dir.refresh_permissions(doc.id);
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        dir.listed(summaries);
        dir.refresh_permissions(doc.id);
        EXPECT_EQ(api.asked<handlers::ServersGet>().size(), 1u);
        doc.version++;
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        EXPECT_TRUE(dir.channel_permissions(doc.id, handlers::ChannelId{10}));
    }

    TEST_F(DirectoryTest, TheGatewaysListIsReportedOnlyAsItChangesAndSelectsNothing) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        EXPECT_EQ(heard(), std::vector<std::string>{"servers"});
        EXPECT_EQ(dir.selection(), Directory::Selection{});
        dir.listed({summary(2, "a"), summary(3, "b")});
        EXPECT_TRUE(heard().empty());
        dir.listed({summary(2, "a", Role::Member, 2), summary(3, "b")});
        EXPECT_EQ(heard(), std::vector<std::string>{"servers"}) << "a newer version";
    }

    TEST_F(DirectoryTest, SelectingAServerSubscribesToItAndItsDocumentBringsTheChannels) {
        dir.listed({summary(2, "a")});
        heard();
        dir.select_server(handlers::ServerId{2});
        EXPECT_EQ(heard(), std::vector<std::string>{"server"});
        EXPECT_EQ(subscribed, (std::vector<std::optional<handlers::ServerId>>{handlers::ServerId{2}}));
        EXPECT_TRUE(dir.channels().empty());

        dir.received(server(2,
                            "a",
                            Role::Member,
                            {channel(10, "Voice"), channel(11, "text", ChannelKind::Text)},
                            {user(5, "e")}));
        EXPECT_EQ(heard(), std::vector<std::string>{"channels"});
        EXPECT_EQ(dir.voice_channel_ids(), std::vector<handlers::ChannelId>{handlers::ChannelId{10}});
        EXPECT_TRUE(dir.is_voice_channel(handlers::ChannelId{10}));
        EXPECT_FALSE(dir.is_voice_channel(handlers::ChannelId{11}));
        ASSERT_NE(users.find(handlers::UserId{5}), nullptr) << "the members go to the users' cache";

        dir.select_server(handlers::ServerId{2});
        EXPECT_TRUE(heard().empty()) << "the open one again";
        EXPECT_EQ(subscribed.size(), 1u);
    }

    TEST_F(DirectoryTest, AnotherServersDocumentOrAnOlderOneIsNotShown) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {channel(10, "Voice")}, {}, 2));
        dir.received(server(3, "b", Role::Member, {channel(20, "Other")}));
        EXPECT_EQ(dir.channels().front().id, handlers::ChannelId{10});
        dir.received(server(2, "a", Role::Member, {channel(12, "Stale")}, {}, 1));
        EXPECT_EQ(dir.channels().front().id, handlers::ChannelId{10});
        dir.received(server(2, "a", Role::Member, {channel(10, "Lobby")}, {}, 3));
        EXPECT_EQ(dir.channels().front().name, "Lobby");
    }

    TEST_F(DirectoryTest, SwitchingServersDropsTheOldDocumentAtOnce) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {channel(10, "Voice")}));
        dir.select_server(handlers::ServerId{3});
        EXPECT_EQ(heard(), (std::vector<std::string>{"server", "channels"}));
        EXPECT_TRUE(dir.channels().empty());
        EXPECT_EQ(subscribed, (std::vector<std::optional<handlers::ServerId>>{handlers::ServerId{3}}));
    }

    TEST_F(DirectoryTest, ReturningToAnUnchangedServerRestoresItsDocumentAndChannelRoster) {
        const auto doc = role_server();
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto roster =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        api.answer(roster, std::vector{doc.members[0]});
        dir.select_server(std::nullopt);
        EXPECT_EQ(dir.document(), nullptr);
        dir.select_server(doc.id);
        ASSERT_NE(dir.document(), nullptr);
        EXPECT_EQ(*dir.document(), doc);
        dir.select_channel(handlers::ChannelId{10});
        ASSERT_TRUE(dir.channel_members());
        EXPECT_EQ(*dir.channel_members(), std::vector{doc.members[0]});
        EXPECT_TRUE(api.asked().empty());
        dir.received(doc);
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(DirectoryTest, ChangedOrRemovedServerCannotRestoreItsCachedDocument) {
        const auto doc = role_server();
        open(doc.id, doc);
        dir.select_server(std::nullopt);
        auto changed = dir.servers();
        ++changed[0].version;
        dir.listed(changed);
        dir.select_server(doc.id);
        EXPECT_EQ(dir.document(), nullptr);
        auto newer = doc;
        ++newer.version;
        dir.received(newer);
        dir.deleted(doc.id);
        dir.listed(changed);
        dir.select_server(doc.id);
        EXPECT_EQ(dir.document(), nullptr);
    }

    TEST_F(DirectoryTest, ChannelRosterRequestsFinishInTheBackgroundAndAreNotRepeatedOnReturn) {
        const auto doc = role_server();
        open(doc.id, doc);
        const auto first =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        const auto second =
            handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = handlers::ChannelId{11}};
        dir.select_channel(first.channel_id);
        dir.select_channel(second.channel_id);
        api.answer(first, std::vector{doc.members[0]});
        EXPECT_FALSE(dir.channel_members());
        dir.select_channel(first.channel_id);
        ASSERT_TRUE(dir.channel_members());
        EXPECT_EQ(*dir.channel_members(), std::vector{doc.members[0]});
        EXPECT_EQ(api.count(first), 0u);
        dir.select_channel(second.channel_id);
        EXPECT_EQ(api.count(second), 1u);
        api.answer(second, std::vector{doc.members[1]});
        ASSERT_TRUE(dir.channel_members());
        EXPECT_EQ(*dir.channel_members(), std::vector{doc.members[1]});
    }

    TEST_F(DirectoryTest, AServerGoneIsNoLongerSelected) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {channel(10, "Voice")}));
        dir.deleted(handlers::ServerId{2});
        EXPECT_EQ(heard(), (std::vector<std::string>{"servers", "server", "channels"}));
        EXPECT_EQ(dir.selection().server, std::nullopt);
        EXPECT_EQ(subscribed, (std::vector<std::optional<handlers::ServerId>>{std::nullopt}));

        open(handlers::ServerId{3}, server(3, "b", Role::Member, {}));
        dir.listed({summary(4, "c")});
        EXPECT_EQ(dir.selection().server, std::nullopt) << "a list without it";
    }

    TEST_F(DirectoryTest, AChannelIsSelectedOnce) {
        dir.listed({summary(2, "a")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {channel(10, "Voice")}));
        dir.select_channel(handlers::ChannelId{10});
        dir.select_channel(handlers::ChannelId{10});
        EXPECT_EQ(heard(), std::vector<std::string>{"channel"});
        EXPECT_EQ(dir.selection().channel, handlers::ChannelId{10});
    }

    TEST_F(DirectoryTest, PreviewingAnotherServerGetsItsChannelsWithoutChangingSelectionOrSubscription) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {channel(10, "Voice")}));
        dir.select_channel(handlers::ChannelId{10});
        heard();
        dir.preview_server(handlers::ServerId{3});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{3}};
        EXPECT_EQ(api.asked<handlers::ServersGet>(), std::vector{get});
        EXPECT_TRUE(dir.preview_loading());
        EXPECT_TRUE(dir.preview_channels().empty());
        api.answer(get, server(3, "b", Role::Member, {channel(20, "Other")}));
        EXPECT_FALSE(dir.preview_loading());
        ASSERT_EQ(dir.preview_channels().size(), 1u);
        EXPECT_EQ(dir.preview_channels().front().id, handlers::ChannelId{20});
        EXPECT_EQ(dir.selection(), (Directory::Selection{handlers::ServerId{2}, handlers::ChannelId{10}}));
        EXPECT_TRUE(subscribed.empty());
        EXPECT_TRUE(heard().empty());
        EXPECT_EQ(preview_changes, 2);
    }

    TEST_F(DirectoryTest, PreviewingTheSelectedServerUsesItsDocumentAndFollowsNewDocuments) {
        dir.listed({summary(2, "a")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {channel(10, "Voice")}));
        dir.preview_server(handlers::ServerId{2});
        EXPECT_TRUE(api.asked().empty());
        EXPECT_EQ(dir.preview_channels().front().name, "Voice");
        dir.received(server(2, "a", Role::Member, {channel(10, "Lobby")}, {}, 2));
        EXPECT_EQ(dir.preview_channels().front().name, "Lobby");
    }

    TEST_F(DirectoryTest, ClosedPreviewReopensFromChannelCacheWithoutAnotherRequest) {
        dir.listed({summary(2, "a")});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{2}};
        dir.preview_server(handlers::ServerId{2});
        api.answer(get, server(2, "a", Role::Member, {channel(10, "Voice")}));
        dir.preview_server(std::nullopt);
        EXPECT_TRUE(dir.preview_channels().empty());
        dir.preview_server(handlers::ServerId{2});
        EXPECT_FALSE(dir.preview_loading());
        ASSERT_EQ(dir.preview_channels().size(), 1u);
        EXPECT_EQ(dir.preview_channels().front().id, handlers::ChannelId{10});
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(DirectoryTest, LoadingAServerHoldsItsChannelsWithoutSelectingOrPreviewingIt) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {channel(10, "Voice")}));
        EXPECT_EQ(std::exchange(server_loads, 0), 1) << "the opened server's channels are held too";
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{3}};
        EXPECT_EQ(dir.server_channel(handlers::ServerId{3}, handlers::ChannelId{20}), nullptr);
        dir.load_server(handlers::ServerId{3});
        dir.load_server(handlers::ServerId{3});
        EXPECT_EQ(api.count(get), 1u) << "one request per version";
        api.answer(get, server(3, "b", Role::Member, {channel(20, "Lounge")}));
        const auto* lounge = dir.server_channel(handlers::ServerId{3}, handlers::ChannelId{20});
        ASSERT_NE(lounge, nullptr);
        EXPECT_EQ(lounge->name, "Lounge");
        EXPECT_EQ(dir.server_channel(handlers::ServerId{2}, handlers::ChannelId{10})->name, "Voice");
        EXPECT_EQ(dir.server_channel(handlers::ServerId{2}, handlers::ChannelId{20}), nullptr);
        EXPECT_EQ(server_loads, 1);
        EXPECT_EQ(dir.selection().server, handlers::ServerId{2});
        EXPECT_EQ(preview_changes, 0);
        EXPECT_TRUE(subscribed.empty());

        dir.load_server(handlers::ServerId{3});
        dir.load_server(handlers::ServerId{2});
        dir.load_server(handlers::ServerId{9});
        EXPECT_TRUE(api.asked().empty()) << "held channels and servers we are not in are not asked for";
    }

    TEST_F(DirectoryTest, AFailedServerLoadIsHeardAndAskedAgainOnlyForANewerVersion) {
        dir.listed({summary(3, "b")});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{3}};
        dir.load_server(handlers::ServerId{3});
        api.fail(get, 503);
        EXPECT_EQ(server_loads, 1);
        dir.load_server(handlers::ServerId{3});
        EXPECT_TRUE(api.asked().empty());

        dir.listed({summary(3, "b", handlers::Role::Member, 2)});
        dir.load_server(handlers::ServerId{3});
        EXPECT_EQ(api.count(get), 1u);
    }

    TEST_F(DirectoryTest, AnEmptyChannelDocumentIsCompleteAndCached) {
        dir.listed({summary(2, "a")});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{2}};
        dir.preview_server(handlers::ServerId{2});
        api.answer(get, server(2, "a", Role::Member, {}));
        EXPECT_FALSE(dir.preview_loading());
        EXPECT_TRUE(dir.preview_channels().empty());
        dir.preview_server(std::nullopt);
        dir.preview_server(handlers::ServerId{2});
        EXPECT_FALSE(dir.preview_loading());
        EXPECT_TRUE(dir.preview_channels().empty());
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(DirectoryTest, PreviouslySelectedServerSuppliesPreviewChannelsAfterSwitchingAway) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {channel(10, "Voice")}));
        dir.select_server(handlers::ServerId{3});
        dir.preview_server(handlers::ServerId{2});
        EXPECT_FALSE(dir.preview_loading());
        ASSERT_EQ(dir.preview_channels().size(), 1u);
        EXPECT_EQ(dir.preview_channels().front().id, handlers::ChannelId{10});
        EXPECT_TRUE(api.asked().empty());
        EXPECT_EQ(dir.selection().server, handlers::ServerId{3});
    }

    TEST_F(DirectoryTest, PendingPreviewIsCoalescedAndItsReplyIsCachedAfterClosing) {
        dir.listed({summary(2, "a")});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{2}};
        dir.preview_server(handlers::ServerId{2});
        dir.preview_server(std::nullopt);
        EXPECT_FALSE(dir.preview_loading());
        dir.preview_server(handlers::ServerId{2});
        EXPECT_TRUE(dir.preview_loading());
        EXPECT_EQ(api.count(get), 1u);
        dir.preview_server(std::nullopt);
        api.answer(get, server(2, "a", Role::Member, {channel(10, "Voice")}));
        EXPECT_EQ(dir.preview_server(), std::nullopt);
        EXPECT_TRUE(dir.preview_channels().empty());
        dir.preview_server(handlers::ServerId{2});
        EXPECT_FALSE(dir.preview_loading());
        EXPECT_EQ(dir.preview_channels().front().name, "Voice");
        EXPECT_TRUE(api.asked().empty());
        EXPECT_TRUE(subscribed.empty());
    }

    TEST_F(DirectoryTest, ANewerSummaryInvalidatesClosedCachedChannelsWithoutPrefetching) {
        dir.listed({summary(2, "a")});
        dir.received(server(2, "a", Role::Member, {channel(10, "Old")}));
        dir.preview_server(handlers::ServerId{2});
        dir.preview_server(std::nullopt);
        dir.listed({summary(2, "a", Role::Member, 2)});
        EXPECT_TRUE(api.asked().empty());
        dir.preview_server(handlers::ServerId{2});
        EXPECT_TRUE(dir.preview_loading());
        EXPECT_TRUE(dir.preview_channels().empty());
        api.answer(handlers::ServersGet{.server_id = handlers::ServerId{2}},
                   server(2, "a", Role::Member, {channel(20, "Current")}, {}, 2));
        EXPECT_FALSE(dir.preview_loading());
        EXPECT_EQ(dir.preview_channels().front().name, "Current");
    }

    TEST_F(DirectoryTest, RemovedAndRejoinedServerCannotUseEarlierPreviewRequestsOrCache) {
        dir.listed({summary(2, "a")});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{2}};
        dir.preview_server(handlers::ServerId{2});
        dir.deleted(handlers::ServerId{2});
        dir.listed({summary(2, "a")});
        dir.preview_server(handlers::ServerId{2});
        ASSERT_EQ(api.count(get), 2u);
        api.answer(get, server(2, "a", Role::Member, {channel(10, "Former membership")}));
        EXPECT_TRUE(dir.preview_loading());
        EXPECT_TRUE(dir.preview_channels().empty());
        api.answer(get, server(2, "a", Role::Member, {channel(20, "Current membership")}));
        EXPECT_EQ(dir.preview_channels().front().id, handlers::ChannelId{20});
        dir.listed({});
        dir.listed({summary(2, "a")});
        dir.preview_server(handlers::ServerId{2});
        EXPECT_TRUE(dir.preview_loading());
        EXPECT_TRUE(dir.preview_channels().empty());
        EXPECT_EQ(api.count(get), 1u);
    }

    TEST_F(DirectoryTest, GatewayDocumentCompletesPendingPreviewAndRejectsItsOlderGet) {
        dir.listed({summary(2, "a")});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{2}};
        dir.preview_server(handlers::ServerId{2});
        dir.received(server(2, "a", Role::Member, {channel(20, "Current")}, {}, 2));
        EXPECT_FALSE(dir.preview_loading());
        EXPECT_EQ(dir.preview_channels().front().id, handlers::ChannelId{20});
        api.answer(get, server(2, "a", Role::Member, {channel(10, "Old")}));
        EXPECT_EQ(dir.preview_channels().front().id, handlers::ChannelId{20});
    }

    TEST_F(DirectoryTest, LatePreviewResponsesCannotRestoreAClosedOrDifferentServer) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        dir.preview_server(handlers::ServerId{2});
        dir.preview_server(handlers::ServerId{3});
        api.answer(handlers::ServersGet{.server_id = handlers::ServerId{2}},
                   server(2, "a", Role::Member, {channel(10, "Old")}));
        EXPECT_EQ(dir.preview_server(), handlers::ServerId{3});
        EXPECT_TRUE(dir.preview_channels().empty());
        dir.preview_server(std::nullopt);
        api.answer(handlers::ServersGet{.server_id = handlers::ServerId{3}},
                   server(3, "b", Role::Member, {channel(20, "Closed")}));
        EXPECT_EQ(dir.preview_server(), std::nullopt);
        EXPECT_TRUE(dir.preview_channels().empty());
    }

    TEST_F(DirectoryTest, FailedPreviewCanBeOpenedAgainAndRemovedServersIgnoreLateReplies) {
        dir.listed({summary(2, "a")});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{2}};
        dir.preview_server(handlers::ServerId{2});
        api.fail(get, 404);
        EXPECT_FALSE(dir.preview_loading());
        EXPECT_TRUE(dir.preview_channels().empty());
        EXPECT_TRUE(problems.empty());
        dir.preview_server(std::nullopt);
        dir.preview_server(handlers::ServerId{2});
        ASSERT_EQ(api.asked<handlers::ServersGet>(), std::vector{get});
        dir.listed({});
        api.answer(get, server(2, "a", Role::Member, {channel(10, "Removed")}));
        EXPECT_EQ(dir.preview_server(), std::nullopt);
        EXPECT_TRUE(dir.preview_channels().empty());
        EXPECT_TRUE(dir.servers().empty());
    }

    TEST_F(DirectoryTest, ANewerServerSummaryRefreshesAnOpenPreviewAndRejectsAnOlderPendingReply) {
        dir.listed({summary(2, "a")});
        const auto get = handlers::ServersGet{.server_id = handlers::ServerId{2}};
        dir.preview_server(handlers::ServerId{2});
        dir.listed({summary(2, "a", Role::Member, 2)});
        ASSERT_EQ(api.count(get), 2u);
        api.answer(get, server(2, "a", Role::Member, {channel(10, "Old")}, {}, 1));
        EXPECT_TRUE(dir.preview_channels().empty());
        api.answer(get, server(2, "a", Role::Member, {channel(20, "Current")}, {}, 2));
        ASSERT_EQ(dir.preview_channels().size(), 1u);
        EXPECT_EQ(dir.preview_channels().front().name, "Current");
        dir.listed({summary(2, "a", Role::Member, 3)});
        ASSERT_EQ(api.count(get), 1u);
        EXPECT_TRUE(dir.preview_channels().empty());
        api.answer(get, server(2, "a", Role::Member, {channel(30, "Newest")}, {}, 3));
        EXPECT_EQ(dir.preview_channels().front().name, "Newest");
    }

    TEST_F(DirectoryTest, FormsTakeWhatTheApiTakes) {
        EXPECT_TRUE(Directory::can_create_server("Zion", ""));
        EXPECT_FALSE(Directory::can_create_server("  ", ""));
        EXPECT_FALSE(Directory::can_create_channel(std::string(65, 'a')));
        EXPECT_TRUE(Directory::can_accept_invite("aB3dE6gH"));
        EXPECT_FALSE(Directory::can_accept_invite("short"));
    }

    TEST_F(DirectoryTest, ACreatedServerIsListedAndOpenedLikeAnAcceptedInvite) {
        dir.listed({summary(2, "b")});
        heard();
        dir.create_server("  a  ", "");
        EXPECT_TRUE(created_servers.empty());
        const auto request = handlers::ServersCreate{.body = {.name = "a", .description = std::nullopt}};
        ASSERT_EQ(api.asked<handlers::ServersCreate>(), std::vector{request});
        api.answer(request,
                   server(9, "a", Role::Owner, {channel(90, "general", ChannelKind::Text), channel(91, "general")}));
        ASSERT_EQ(dir.servers().size(), 2u);
        EXPECT_EQ(created_servers, std::vector{handlers::ServerId{9}});
        EXPECT_EQ(dir.servers().front().id, handlers::ServerId{9}) << "by name";
        EXPECT_EQ(dir.selection().server, handlers::ServerId{9});
        EXPECT_EQ(dir.selection().channel, std::nullopt) << "the client's channel choice opens one";
        EXPECT_EQ(subscribed, (std::vector<std::optional<handlers::ServerId>>{handlers::ServerId{9}}));
        ASSERT_NE(dir.document(), nullptr);
        EXPECT_EQ(dir.channels().size(), 2u);
        EXPECT_TRUE(removed.empty());
    }

    TEST_F(DirectoryTest, AFailedCommandSaysSo) {
        dir.create_server("a", "");
        api.fail(api.asked<handlers::ServersCreate>().front(), 500);
        EXPECT_EQ(problems, std::vector{Directory::Problem::CreateServerFailed});
        EXPECT_TRUE(created_servers.empty());
    }

    TEST_F(DirectoryTest, AChannelCreatedOrRenamedTakesTheReturnedDocument) {
        dir.listed({summary(2, "a", Role::Owner)});
        open(handlers::ServerId{2}, server(2, "a", Role::Owner, {channel(10, "Voice")}));
        dir.create_channel("Music", ChannelKind::Voice);
        const auto create = handlers::ServersChannelsCreate{
            .server_id = handlers::ServerId{2},
            .body = {.name = "Music", .kind = ChannelKind::Voice, .position = std::nullopt}};
        ASSERT_EQ(api.asked<handlers::ServersChannelsCreate>(), std::vector{create});
        api.answer(create, server(2, "a", Role::Owner, {channel(10, "Voice"), channel(12, "Music")}, {}, 2));
        EXPECT_EQ(dir.voice_channel_ids(),
                  (std::vector<handlers::ChannelId>{handlers::ChannelId{10}, handlers::ChannelId{12}}));

        EXPECT_FALSE(dir.can_rename_channel(handlers::ChannelId{12}, " Music "));
        dir.rename_channel(handlers::ChannelId{12}, "Jazz");
        const auto rename = handlers::ServersChannelsPatch{.server_id = handlers::ServerId{2},
                                                           .channel_id = handlers::ChannelId{12},
                                                           .body = {.name = "Jazz", .position = std::nullopt}};
        ASSERT_EQ(api.asked<handlers::ServersChannelsPatch>(), std::vector{rename});
        api.answer(rename, server(2, "a", Role::Owner, {channel(10, "Voice"), channel(12, "Jazz")}, {}, 3));
        EXPECT_EQ(dir.channel(handlers::ChannelId{12})->name, "Jazz");
    }

    TEST_F(DirectoryTest, ChannelMediaIsPatchedWholeForVoiceChannelsAndFailureIsReported) {
        dir.listed({summary(2, "a", Role::Owner)});
        open(handlers::ServerId{2}, server(2, "a", Role::Owner, {channel(10, "Voice")}));
        const handlers::ChannelMedia media{.voice_bitrate = 32,
                                           .stream_audio_bitrate = 96,
                                           .stream_max_bitrate = 4000,
                                           .stream_max_height = 720,
                                           .stream_max_fps = std::nullopt};
        dir.set_channel_media(handlers::ChannelId{99}, media);
        EXPECT_TRUE(api.asked<handlers::ServersChannelsPatch>().empty()) << "no such channel";
        dir.set_channel_media(handlers::ChannelId{10}, media);
        const auto patch =
            handlers::ServersChannelsPatch{.server_id = handlers::ServerId{2},
                                           .channel_id = handlers::ChannelId{10},
                                           .body = {.name = std::nullopt, .position = std::nullopt, .media = media}};
        ASSERT_EQ(api.asked<handlers::ServersChannelsPatch>(), std::vector{patch});
        api.fail(patch, 422);
        EXPECT_EQ(problems, std::vector{Directory::Problem::ChannelMediaFailed});
    }

    TEST_F(DirectoryTest, TheSelectedServerIsRenamedAndPicturedByThoseWhoManageIt) {
        dir.listed({summary(2, "a", Role::Owner), summary(3, "b", Role::Owner)});
        open(handlers::ServerId{2}, server(2, "a", Role::Owner, {}));
        EXPECT_FALSE(dir.can_rename_server(" a ")) << "the same name";
        EXPECT_FALSE(dir.can_rename_server("  "));
        ASSERT_TRUE(dir.can_rename_server(" Zed "));
        dir.rename_server(" Zed ");
        const auto rename = handlers::ServersPatch{.server_id = handlers::ServerId{2},
                                                   .body = {.name = "Zed", .description = std::nullopt}};
        ASSERT_EQ(api.asked<handlers::ServersPatch>(), std::vector{rename});
        api.answer(rename, server(2, "Zed", Role::Owner, {}, {}, 2));
        EXPECT_EQ(dir.selected_server()->name, "Zed");

        std::vector<std::string> read;
        dir.read_server_avatar([&read](const std::string& png) { read.push_back(png); });
        EXPECT_TRUE(api.asked<handlers::ServersAvatarRevisionGet>().empty()) << "no avatar to read";
        dir.set_server_avatar("");
        EXPECT_TRUE(api.asked<handlers::ServersAvatarPut>().empty()) << "nothing to send";
        dir.set_server_avatar("png-bytes");
        const auto upload =
            handlers::ServersAvatarPut{.server_id = handlers::ServerId{2},
                                       .file = {.name = "avatar.png", .bytes = "png-bytes", .mime_type = "image/png"}};
        ASSERT_EQ(api.asked<handlers::ServersAvatarPut>(), std::vector{upload});
        auto pictured = server(2, "Zed", Role::Owner, {}, {}, 3);
        pictured.avatar_url = std::string("/servers/2/avatar/abc");
        api.answer(upload, pictured);
        EXPECT_EQ(dir.selected_server()->avatar_url.as_optional(), std::optional<std::string>("/servers/2/avatar/abc"));

        // The current avatar is read back by the revision its URL ends with.
        const auto current = handlers::ServersAvatarRevisionGet{.server_id = handlers::ServerId{2}, .revision = "abc"};
        dir.read_server_avatar([&read](const std::string& png) { read.push_back(png); });
        ASSERT_EQ(api.asked<handlers::ServersAvatarRevisionGet>(), std::vector{current});
        api.answer(current, api::Binary{.bytes = "stored-png"});
        dir.read_server_avatar([&read](const std::string& png) { read.push_back(png); });
        api.fail(current, 404);
        EXPECT_EQ(read, (std::vector<std::string>{"stored-png", ""}));

        // A member without manage_server sends nothing.
        auto plain = server(2, "Zed", Role::Member, {}, {}, 4);
        plain.permissions = std::vector{handlers::Permission::ViewChannel, handlers::Permission::ManageChannels};
        dir.received(plain);
        EXPECT_FALSE(dir.can_rename_server("Other"));
        dir.rename_server("Other");
        dir.set_server_avatar("png-bytes");
        EXPECT_TRUE(api.asked<handlers::ServersPatch>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersAvatarPut>().empty());
    }

    TEST_F(DirectoryTest, TheDescriptionAndSystemChannelArePatchedByThoseWhoManageIt) {
        auto doc = server(2, "a", Role::Owner, {channel(10, "general", ChannelKind::Text), channel(11, "Voice")});
        doc.description = std::string("old");
        doc.system_channel_id = api::Nullable<handlers::ChannelId>{handlers::ChannelId{10}};
        dir.listed({summary(2, "a", Role::Owner)});
        open(handlers::ServerId{2}, doc);

        EXPECT_FALSE(dir.can_describe_server(" old ")) << "the same description";
        EXPECT_TRUE(dir.can_describe_server(""));
        EXPECT_FALSE(dir.can_describe_server(std::string(api::kDescriptionMaxLength + 1, 'a')));
        dir.describe_server("  new  ");
        const auto described = handlers::ServersPatch{
            .server_id = handlers::ServerId{2},
            .body = {.name = std::nullopt, .description = api::Nullable<std::string>{"new"}, .system_channel_id = {}}};
        ASSERT_EQ(api.asked<handlers::ServersPatch>(), std::vector{described});
        auto next = doc;
        next.description = std::string("new");
        next.version = 2;
        api.answer(described, next);
        EXPECT_EQ(dir.document()->description.as_optional(), std::optional<std::string>("new"));

        dir.describe_server(" ");
        const auto cleared = handlers::ServersPatch{
            .server_id = handlers::ServerId{2},
            .body = {.name = std::nullopt, .description = api::Nullable<std::string>{}, .system_channel_id = {}}};
        ASSERT_EQ(api.asked<handlers::ServersPatch>(), std::vector{cleared});
        EXPECT_EQ(api.asked().front().body, R"({"description":null})") << "null clears it";
        api.fail(cleared, 500);
        EXPECT_EQ(problems, std::vector{Directory::Problem::UpdateServerFailed});

        dir.set_system_channel(handlers::ChannelId{10});
        dir.set_system_channel(handlers::ChannelId{11});
        dir.set_system_channel(handlers::ChannelId{99});
        EXPECT_TRUE(api.asked<handlers::ServersPatch>().empty()) << "already it, a voice channel, or unknown";
        dir.set_system_channel(std::nullopt);
        const auto silenced =
            handlers::ServersPatch{.server_id = handlers::ServerId{2},
                                   .body = {.name = std::nullopt,
                                            .description = std::nullopt,
                                            .system_channel_id = api::Nullable<handlers::ChannelId>{}}};
        ASSERT_EQ(api.asked<handlers::ServersPatch>(), std::vector{silenced});
        EXPECT_EQ(api.asked().front().body, R"({"system_channel_id":null})");
        next.system_channel_id = api::Nullable<handlers::ChannelId>{};
        next.version = 3;
        api.answer(silenced, next);
        dir.set_system_channel(handlers::ChannelId{10});
        ASSERT_EQ(api.asked<handlers::ServersPatch>().size(), 1u);
        EXPECT_EQ(api.asked().front().body, R"({"system_channel_id":10})");
        api.forget();

        auto plain = next;
        plain.role = Role::Member;
        plain.permissions = std::vector{handlers::Permission::ViewChannel};
        plain.version = 4;
        dir.received(plain);
        EXPECT_FALSE(dir.can_describe_server("x"));
        dir.describe_server("x");
        dir.set_system_channel(handlers::ChannelId{10});
        EXPECT_TRUE(api.asked<handlers::ServersPatch>().empty()) << "without manage_server";
    }

    TEST_F(DirectoryTest, AfkTimeoutUsesOneToSeventyTwoHoursAndRequiresManageServer) {
        auto doc = server(2, "a", Role::Owner, {channel(10, "Voice")});
        dir.listed({summary(2, "a", Role::Owner)});
        open(handlers::ServerId{2}, doc);

        EXPECT_FALSE(dir.can_set_afk_timeout_minutes(4320)) << "missing values use the 4320 minute default";
        EXPECT_FALSE(dir.can_set_afk_timeout_minutes(0));
        EXPECT_FALSE(dir.can_set_afk_timeout_minutes(4321));
        EXPECT_TRUE(dir.can_set_afk_timeout_minutes(1));
        dir.set_afk_timeout_minutes(1);
        const auto first = handlers::ServersPatch{.server_id = handlers::ServerId{2},
                                                  .body = {.name = std::nullopt,
                                                           .description = std::nullopt,
                                                           .system_channel_id = std::nullopt,
                                                           .afk_timeout_minutes = 1}};
        ASSERT_EQ(api.asked<handlers::ServersPatch>(), std::vector{first});
        EXPECT_EQ(api.asked().front().body, R"({"afk_timeout_minutes":1})");
        doc.afk_timeout_minutes = 1;
        doc.version = 2;
        api.answer(first, doc);

        EXPECT_TRUE(dir.can_set_afk_timeout_minutes(4320));
        dir.set_afk_timeout_minutes(4320);
        const auto restored = handlers::ServersPatch{.server_id = handlers::ServerId{2},
                                                     .body = {.name = std::nullopt,
                                                              .description = std::nullopt,
                                                              .system_channel_id = std::nullopt,
                                                              .afk_timeout_minutes = 4320}};
        ASSERT_EQ(api.asked<handlers::ServersPatch>(), std::vector{restored});
        api.forget();

        auto plain = doc;
        plain.role = Role::Member;
        plain.permissions = std::vector{handlers::Permission::ViewChannel};
        plain.version = 3;
        dir.received(plain);
        EXPECT_FALSE(dir.can_set_afk_timeout_minutes(30));
        dir.set_afk_timeout_minutes(30);
        EXPECT_TRUE(api.asked<handlers::ServersPatch>().empty()) << "without manage_server";
    }

    TEST_F(DirectoryTest, AFailedServerRenameOrAvatarSaysSo) {
        dir.listed({summary(2, "a", Role::Owner)});
        open(handlers::ServerId{2}, server(2, "a", Role::Owner, {}));
        dir.rename_server("b");
        api.fail(api.asked<handlers::ServersPatch>().front(), 403);
        dir.set_server_avatar("png-bytes");
        api.fail(api.asked<handlers::ServersAvatarPut>().front(), 415);
        EXPECT_EQ(problems,
                  (std::vector{Directory::Problem::RenameServerFailed, Directory::Problem::ServerAvatarFailed}));
        EXPECT_EQ(dir.selected_server()->name, "a");
    }

    TEST_F(DirectoryTest, DeletingAChannelRequiresItsEffectiveManagePermission) {
        const handlers::ChannelId target{10};
        EXPECT_FALSE(dir.can_delete_channel(target));
        dir.delete_channel(target);
        open(handlers::ServerId{2}, server(2, "owner", Role::Owner, {channel(10, "Voice")}));
        EXPECT_TRUE(dir.can_delete_channel(target));
        EXPECT_FALSE(dir.can_delete_channel(handlers::ChannelId{99}));
        auto doc = role_server();
        dir.received(doc);
        EXPECT_FALSE(dir.can_delete_channel(target)) << "channel overrides deny the server's manage permission";
        dir.delete_channel(target);
        EXPECT_TRUE(api.asked<handlers::ServersChannelsDelete>().empty());
        doc.channels[0].permissions->push_back(handlers::Permission::ManageChannels);
        ++doc.version;
        dir.received(doc);
        EXPECT_TRUE(dir.can_delete_channel(target));
        dir.delete_channel(target);
        EXPECT_EQ(api.asked<handlers::ServersChannelsDelete>().size(), 1u);
    }

    TEST_F(DirectoryTest, DeletingAChannelRefreshesTheDocumentAndClearsRemovedSelectionAndOverwrites) {
        auto doc = role_server();
        doc.channels[0].permissions->push_back(handlers::Permission::ManageChannels);
        open(doc.id, doc);
        const handlers::ChannelId target{10};
        dir.select_channel(target);
        dir.load_channel_overwrites(target);
        const auto changes = channel_delete_changes;
        const auto remove = handlers::ServersChannelsDelete{.server_id = doc.id, .channel_id = target};
        dir.delete_channel(target);
        EXPECT_TRUE(dir.channel_deleting());
        EXPECT_FALSE(dir.channel_delete_problem());
        EXPECT_EQ(channel_delete_changes, changes + 1);
        dir.delete_channel(target);
        ASSERT_EQ(api.asked<handlers::ServersChannelsDelete>(), std::vector{remove});
        api.done(remove);
        EXPECT_FALSE(dir.channel_deleting());
        EXPECT_EQ(deleted_channels, std::vector{target});
        EXPECT_EQ(channel_delete_changes, changes + 2);
        EXPECT_EQ(dir.selection().server, doc.id);
        const auto refresh = handlers::ServersGet{.server_id = doc.id};
        ASSERT_EQ(api.asked<handlers::ServersGet>(), std::vector{refresh});
        doc.channels.erase(doc.channels.begin());
        ++doc.version;
        api.answer(refresh, doc);
        EXPECT_EQ(dir.selection().server, doc.id);
        EXPECT_FALSE(dir.selection().channel);
        EXPECT_EQ(dir.channel(target), nullptr);
        EXPECT_FALSE(dir.overwrite_channel());
        api.answer(handlers::ServersChannelsMembersList{.server_id = doc.id, .channel_id = target}, doc.members);
        api.fail(handlers::ServersChannelsOverwritesList{.server_id = doc.id, .channel_id = target}, 403);
        EXPECT_FALSE(dir.channel_members());
        EXPECT_FALSE(dir.channel_overwrites());
        EXPECT_FALSE(dir.role_problem());
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
    }

    TEST_F(DirectoryTest, ChannelDeleteErrorsKeepTheChannelAndCanBeRetried) {
        auto doc = server(2, "owner", Role::Owner, {channel(10, "Voice")});
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto remove = handlers::ServersChannelsDelete{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        dir.delete_channel(remove.channel_id);
        api.fail(remove, 500);
        EXPECT_FALSE(dir.channel_deleting());
        EXPECT_EQ(dir.channel_delete_problem(), Directory::Problem::DeleteChannelFailed);
        EXPECT_NE(dir.channel(remove.channel_id), nullptr);
        EXPECT_EQ(dir.selection().channel, remove.channel_id);
        EXPECT_TRUE(deleted_channels.empty());
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        dir.delete_channel(remove.channel_id);
        EXPECT_TRUE(dir.channel_deleting());
        EXPECT_FALSE(dir.channel_delete_problem());
        api.fail(remove, 403);
        EXPECT_EQ(dir.channel_delete_problem(), Directory::Problem::ChannelDeleteDenied);
        doc.permissions = std::vector{handlers::Permission::ViewChannel};
        ++doc.version;
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        EXPECT_FALSE(dir.can_delete_channel(remove.channel_id));
        EXPECT_EQ(problems,
                  (std::vector{Directory::Problem::DeleteChannelFailed, Directory::Problem::ChannelDeleteDenied}));
    }

    TEST_F(DirectoryTest, MissingChannelDeleteRefreshesTheChannelListWithoutReportingSuccess) {
        auto doc = server(2, "owner", Role::Owner, {channel(10, "Voice")});
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto remove = handlers::ServersChannelsDelete{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        dir.delete_channel(remove.channel_id);
        api.fail(remove, 404);
        doc.channels.clear();
        ++doc.version;
        api.answer(handlers::ServersGet{.server_id = doc.id}, doc);
        EXPECT_FALSE(dir.selection().channel);
        EXPECT_TRUE(dir.channels().empty());
        EXPECT_TRUE(deleted_channels.empty());
        EXPECT_EQ(dir.channel_delete_problem(), Directory::Problem::DeleteChannelFailed);
    }

    TEST_F(DirectoryTest, AFailedChannelDeleteRefreshPreservesTheSuccessfulDeleteResult) {
        const auto doc = server(2, "owner", Role::Owner, {channel(10, "Voice")});
        open(doc.id, doc);
        const auto remove = handlers::ServersChannelsDelete{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        dir.delete_channel(remove.channel_id);
        api.done(remove);
        EXPECT_FALSE(dir.channel_deleting());
        EXPECT_FALSE(dir.channel_delete_problem());
        EXPECT_EQ(deleted_channels, std::vector{remove.channel_id});
        api.fail(handlers::ServersGet{.server_id = doc.id}, 500);
        EXPECT_EQ(dir.channel_delete_problem(), Directory::Problem::ChannelDeleteRefreshFailed);
        EXPECT_EQ(problems, std::vector{Directory::Problem::ChannelDeleteRefreshFailed});
        EXPECT_EQ(deleted_channels, std::vector{remove.channel_id});
        EXPECT_FALSE(dir.channel_deleting());
        EXPECT_NE(dir.channel(remove.channel_id), nullptr) << "the gateway or reopening the server will refresh it";
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
    }

    TEST_F(DirectoryTest, AFailedChannelDeleteRetainsItsErrorWhenTheRefreshAlsoFails) {
        const auto doc = server(2, "owner", Role::Owner, {channel(10, "Voice")});
        open(doc.id, doc);
        const auto remove = handlers::ServersChannelsDelete{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        for (const auto status : {403, 404}) {
            dir.delete_channel(remove.channel_id);
            api.fail(remove, status);
            const auto expected =
                status == 403 ? Directory::Problem::ChannelDeleteDenied : Directory::Problem::DeleteChannelFailed;
            ASSERT_EQ(dir.channel_delete_problem(), expected);
            const auto notices = problems;
            api.fail(handlers::ServersGet{.server_id = doc.id}, 500);
            EXPECT_EQ(dir.channel_delete_problem(), expected);
            EXPECT_EQ(problems, notices);
            EXPECT_FALSE(dir.channel_deleting());
            EXPECT_TRUE(deleted_channels.empty());
        }
    }

    TEST_F(DirectoryTest, StaleChannelDeleteCannotFinishANewRequestAfterSwitchingAwayAndBack) {
        const auto doc = server(2, "owner", Role::Owner, {channel(10, "Voice")});
        open(doc.id, doc);
        const auto remove = handlers::ServersChannelsDelete{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        dir.delete_channel(remove.channel_id);
        dir.select_server(handlers::ServerId{3});
        EXPECT_FALSE(dir.channel_deleting());
        EXPECT_FALSE(dir.channel_delete_problem());
        open(doc.id, doc);
        dir.delete_channel(remove.channel_id);
        api.fail(remove, 403);
        EXPECT_TRUE(dir.channel_deleting());
        EXPECT_FALSE(dir.channel_delete_problem());
        EXPECT_TRUE(problems.empty());
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        api.done(remove);
        EXPECT_FALSE(dir.channel_deleting());
        EXPECT_EQ(deleted_channels, std::vector{remove.channel_id});
    }

    TEST_F(DirectoryTest, StaleChannelDeleteRefreshCannotDropAReopenedServer) {
        const auto doc = server(2, "owner", Role::Owner, {channel(10, "Voice")});
        open(doc.id, doc);
        const auto remove = handlers::ServersChannelsDelete{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        dir.delete_channel(remove.channel_id);
        api.done(remove);
        dir.select_server(handlers::ServerId{3});
        open(doc.id, doc);
        api.fail(handlers::ServersGet{.server_id = doc.id}, 404);
        EXPECT_EQ(dir.selection().server, doc.id);
        EXPECT_NE(dir.selected_server(), nullptr);
        EXPECT_NE(dir.channel(remove.channel_id), nullptr);
    }

    TEST_F(DirectoryTest, EndingTheDirectoryClearsDeletionStateAndRejectsLateReplies) {
        const auto doc = server(2, "owner", Role::Owner, {channel(10, "Voice")});
        open(doc.id, doc);
        const auto remove = handlers::ServersChannelsDelete{.server_id = doc.id, .channel_id = handlers::ChannelId{10}};
        dir.delete_channel(remove.channel_id);
        dir.end();
        EXPECT_FALSE(dir.channel_deleting());
        EXPECT_FALSE(dir.channel_delete_problem());
        EXPECT_FALSE(dir.can_delete_channel(remove.channel_id));
        dir.delete_channel(remove.channel_id);
        ASSERT_EQ(api.asked<handlers::ServersChannelsDelete>(), std::vector{remove});
        api.done(remove);
        EXPECT_TRUE(deleted_channels.empty());
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
        EXPECT_TRUE(problems.empty());
    }

    TEST_F(DirectoryTest, InvitePreviewLoadsThroughTheConfiguredApiWithoutJoiningOrChangingSelection) {
        const auto doc = server(2, "current", Role::Member, {channel(10, "voice")});
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        const auto selection = dir.selection();
        constexpr std::string_view origin = "https://api.driscord.test";
        dir.preview_invite(" https://api.driscord.test/invites/aB3dE6gH/ ", origin);
        const auto request = handlers::InvitesPreview{.code = "aB3dE6gH"};
        ASSERT_EQ(api.asked<handlers::InvitesPreview>(), std::vector{request});
        EXPECT_TRUE(dir.invite_preview_loading());
        EXPECT_EQ(dir.invite_preview_code(), request.code);
        EXPECT_FALSE(dir.invite_preview());
        dir.preview_invite("aB3dE6gH", origin);
        EXPECT_EQ(api.count(request), 1);
        api.answer(request, invite_preview("<b>Team</b>"));
        ASSERT_TRUE(dir.invite_preview());
        EXPECT_EQ(dir.invite_preview()->server_name, "<b>Team</b>");
        EXPECT_EQ(dir.invite_preview()->member_count, 42);
        EXPECT_FALSE(dir.invite_preview_loading());
        EXPECT_FALSE(dir.invite_preview_problem());
        EXPECT_EQ(dir.selection(), selection);
        EXPECT_TRUE(api.asked<handlers::InvitesAcceptContext>().empty());
        EXPECT_TRUE(problems.empty());
        EXPECT_GT(invite_preview_changes, 0);
    }

    TEST_F(DirectoryTest, InviteCardsAreKeptByCodeApartFromTheJoinPreview) {
        using State = directory::InviteCards::State;
        const auto team = handlers::InvitesPreview{.code = "aB3dE6gH"};
        const auto gone = handlers::InvitesPreview{.code = "Ab12Cd34"};
        const auto flaky = handlers::InvitesPreview{.code = "Zz98Yy76"};
        dir.load_invite_card("not a code");
        EXPECT_TRUE(api.asked().empty());
        EXPECT_EQ(dir.invite_card(team.code), nullptr);

        dir.load_invite_card(team.code);
        dir.load_invite_card(team.code);
        dir.load_invite_card(gone.code);
        dir.load_invite_card(flaky.code);
        EXPECT_EQ(api.count(team), 1u);
        ASSERT_NE(dir.invite_card(team.code), nullptr);
        EXPECT_EQ(dir.invite_card(team.code)->state, State::Loading);
        dir.preview_invite("Qq55Rr66");
        EXPECT_FALSE(dir.invite_preview()) << "the join dialog's preview is its own";

        api.answer(team, invite_preview("Team"));
        api.fail(gone, 404);
        api.fail(flaky, 503);
        EXPECT_EQ(dir.invite_card(team.code)->state, State::Ready);
        EXPECT_EQ(dir.invite_card(team.code)->preview->server_name, "Team");
        EXPECT_EQ(dir.invite_card(gone.code)->state, State::Invalid);
        EXPECT_EQ(dir.invite_card(flaky.code)->state, State::Unavailable);
        EXPECT_FALSE(dir.invite_preview());
        EXPECT_EQ(invite_card_changes, 6) << "three started, three settled";

        dir.load_invite_card(team.code);
        dir.load_invite_card(gone.code);
        dir.load_invite_card(flaky.code);
        EXPECT_EQ(api.count(team) + api.count(gone), 0u) << "settled cards are not asked again";
        EXPECT_EQ(api.count(flaky), 1u) << "an unavailable one is";

        dir.end();
        api.answer(flaky, invite_preview("Late"));
        EXPECT_EQ(dir.invite_card(flaky.code), nullptr);
    }

    TEST_F(DirectoryTest, InvitePreviewDiscardsReplacedClosedAndEndedReplies) {
        const auto first = handlers::InvitesPreview{.code = "aB3dE6gH"};
        const auto second = handlers::InvitesPreview{.code = "Ab12Cd34"};
        dir.preview_invite(first.code);
        dir.preview_invite(second.code);
        dir.preview_invite(first.code);
        api.answer(first, invite_preview("Old first"));
        EXPECT_TRUE(dir.invite_preview_loading());
        EXPECT_FALSE(dir.invite_preview());
        api.answer(second, invite_preview("Replaced"));
        EXPECT_FALSE(dir.invite_preview());
        api.answer(first, invite_preview("Current"));
        ASSERT_TRUE(dir.invite_preview());
        EXPECT_EQ(dir.invite_preview()->server_name, "Current");

        dir.preview_invite(second.code);
        dir.preview_invite("");
        api.answer(second, invite_preview("Closed"));
        EXPECT_FALSE(dir.invite_preview());
        EXPECT_FALSE(dir.invite_preview_loading());
        EXPECT_TRUE(dir.invite_preview_code().empty());

        dir.preview_invite(first.code);
        dir.end();
        const auto changes = invite_preview_changes;
        api.answer(first, invite_preview("Ended"));
        EXPECT_FALSE(dir.invite_preview());
        EXPECT_FALSE(dir.invite_preview_loading());
        EXPECT_EQ(invite_preview_changes, changes);
        dir.preview_invite(second.code);
        EXPECT_TRUE(api.asked<handlers::InvitesPreview>().empty());
        EXPECT_TRUE(api.asked<handlers::InvitesAcceptContext>().empty());
    }

    TEST_F(DirectoryTest, UpdatingInviteCoverRefreshesACardBeforeItsOldPreviewCompletes) {
        const auto doc = server(2, "current", Role::Owner, {});
        open(doc.id, doc);
        const auto preview = handlers::InvitesPreview{.code = "Saved123"};
        dir.load_invite_card(preview.code);
        dir.server_invites().remove_cover(preview.code);
        api.done(handlers::ServersInvitesDeleteCover{.server_id = doc.id, .code = preview.code});
        ASSERT_EQ(api.count(preview), 2u);

        auto old_preview = invite_preview();
        old_preview.cover_url = driscord::api::Nullable<std::string>{"/old.png"};
        api.answer(preview, old_preview);
        EXPECT_FALSE(dir.invite_card(preview.code)->preview);
        api.answer(preview, invite_preview());
        ASSERT_TRUE(dir.invite_card(preview.code)->preview);
        EXPECT_FALSE(dir.invite_card(preview.code)->preview->cover_url);
    }

    TEST_F(DirectoryTest, InviteTemplateReadsItsCoverAndDiscardsRepliesAfterChangingServer) {
        const auto first = server(2, "first", Role::Owner, {});
        const auto second = server(3, "second", Role::Owner, {});
        open(first.id, first);
        dir.server_invites().load_template();
        api.answer(handlers::ServersInvitesGetTemplate{.server_id = first.id},
                   handlers::InviteTemplate{.greeting = "First", .cover_revision = std::string(64, 'a')});
        EXPECT_TRUE(dir.server_invites().template_loading());

        open(second.id, second);
        dir.server_invites().load_template();
        api.answer(handlers::ServersInvitesGetTemplateCover{.server_id = first.id}, {.bytes = "first image"});
        EXPECT_TRUE(dir.server_invites().template_loading());
        EXPECT_TRUE(dir.server_invites().template_cover().empty());

        api.answer(handlers::ServersInvitesGetTemplate{.server_id = second.id},
                   handlers::InviteTemplate{.greeting = "Second", .cover_revision = std::string(64, 'b')});
        api.answer(handlers::ServersInvitesGetTemplateCover{.server_id = second.id}, {.bytes = "second image"});
        EXPECT_FALSE(dir.server_invites().template_loading());
        EXPECT_EQ(dir.server_invites().invite_template().greeting, "Second");
        EXPECT_EQ(dir.server_invites().template_cover(), "second image");

        dir.server_invites().update_template("  ", "#102030");
        const auto updates = api.asked<handlers::ServersInvitesUpdateTemplate>();
        ASSERT_EQ(updates.size(), 1u);
        ASSERT_TRUE(updates.front().body.greeting);
        EXPECT_FALSE(*updates.front().body.greeting);
    }

    TEST_F(DirectoryTest, InvitePreviewKeepsExpiredExhaustedAndInvalidCodesDistinctWithoutReadingDetail) {
        const auto request = handlers::InvitesPreview{.code = "aB3dE6gH"};
        dir.preview_invite(request.code);
        api.reply(handlers::encode(request),
                  {.status = 404, .body = R"({"detail":"invalid","code":"invite_expired"})"});
        const auto expired = dir.invite_preview_problem();
        ASSERT_TRUE(expired);
        EXPECT_EQ(expired, Directory::InvitePreviewProblem::Expired);
        EXPECT_NE(expired, Directory::InvitePreviewProblem::Invalid);
        EXPECT_NE(expired, Directory::InvitePreviewProblem::Unavailable);
        dir.preview_invite(request.code);
        api.reply(handlers::encode(request),
                  {.status = 404, .body = R"({"detail":"invalid","code":"invite_exhausted"})"});
        const auto exhausted = dir.invite_preview_problem();
        ASSERT_TRUE(exhausted);
        EXPECT_EQ(exhausted, Directory::InvitePreviewProblem::Exhausted);
        EXPECT_NE(exhausted, expired);
        EXPECT_NE(exhausted, Directory::InvitePreviewProblem::Invalid);
        EXPECT_NE(exhausted, Directory::InvitePreviewProblem::Unavailable);
        dir.preview_invite(request.code);
        api.reply(handlers::encode(request),
                  {.status = 404, .body = R"({"detail":"expired exhausted","code":"invite_invalid"})"});
        EXPECT_EQ(dir.invite_preview_problem(), Directory::InvitePreviewProblem::Invalid);
        EXPECT_TRUE(api.asked<handlers::InvitesAcceptContext>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
    }

    TEST_F(DirectoryTest, InviteCardsKeepSpecificInactiveReasonsAndDoNotReloadPermanentFailures) {
        using State = directory::InviteCards::State;
        const auto expired = handlers::InvitesPreview{.code = "Expir123"};
        const auto exhausted = handlers::InvitesPreview{.code = "Exhaus12"};
        const auto invalid = handlers::InvitesPreview{.code = "Invalid1"};
        for (const auto& request : {expired, exhausted, invalid}) dir.load_invite_card(request.code);
        api.reply(handlers::encode(expired),
                  {.status = 404, .body = R"({"detail":"invalid","code":"invite_expired"})"});
        api.reply(handlers::encode(exhausted),
                  {.status = 404, .body = R"({"detail":"invalid","code":"invite_exhausted"})"});
        api.reply(handlers::encode(invalid),
                  {.status = 404, .body = R"({"detail":"expired exhausted","code":"invite_invalid"})"});
        ASSERT_NE(dir.invite_card(expired.code), nullptr);
        ASSERT_NE(dir.invite_card(exhausted.code), nullptr);
        EXPECT_EQ(dir.invite_card(expired.code)->state, State::Expired);
        EXPECT_EQ(dir.invite_card(exhausted.code)->state, State::Exhausted);
        EXPECT_NE(dir.invite_card(expired.code)->state, State::Invalid);
        EXPECT_NE(dir.invite_card(expired.code)->state, State::Unavailable);
        EXPECT_NE(dir.invite_card(exhausted.code)->state, State::Invalid);
        EXPECT_NE(dir.invite_card(exhausted.code)->state, dir.invite_card(expired.code)->state);
        EXPECT_EQ(dir.invite_card(invalid.code)->state, State::Invalid);
        for (const auto& request : {expired, exhausted, invalid}) dir.load_invite_card(request.code);
        EXPECT_TRUE(api.asked<handlers::InvitesPreview>().empty());
    }

    TEST_F(DirectoryTest, InvitePreviewRejectsForeignInputsAndDistinguishesMissingFromUnavailable) {
        dir.preview_invite("https://foreign.test/invites/aB3dE6gH", "https://api.driscord.test");
        EXPECT_EQ(dir.invite_preview_problem(), Directory::InvitePreviewProblem::Invalid);
        EXPECT_TRUE(api.asked().empty());
        const auto request = handlers::InvitesPreview{.code = "aB3dE6gH"};
        dir.preview_invite(request.code);
        api.fail(request, 404);
        EXPECT_EQ(dir.invite_preview_problem(), Directory::InvitePreviewProblem::Invalid);
        EXPECT_FALSE(dir.invite_preview_loading());
        dir.preview_invite(request.code);
        api.fail(request, 500);
        EXPECT_EQ(dir.invite_preview_problem(), Directory::InvitePreviewProblem::Unavailable);
        dir.preview_invite(request.code);
        api.answer(request, invite_preview());
        EXPECT_TRUE(dir.invite_preview());
        EXPECT_FALSE(dir.invite_preview_problem());
        EXPECT_TRUE(api.asked<handlers::InvitesAcceptContext>().empty());
        EXPECT_TRUE(problems.empty());
    }

    TEST_F(DirectoryTest, AnAcceptedInviteOpensItsServer) {
        dir.accept_invite(" aB3dE6gH ");
        const auto request = handlers::InvitesAcceptContext{.code = std::string("aB3dE6gH")};
        ASSERT_EQ(api.asked<handlers::InvitesAcceptContext>(), std::vector{request});
        api.answer(request, {.server = server(4, "joined", Role::Member, {channel(40, "Voice")})});
        EXPECT_EQ(dir.selection().server, handlers::ServerId{4});
        EXPECT_EQ(dir.voice_channel_ids(), std::vector<handlers::ChannelId>{handlers::ChannelId{40}});
        EXPECT_EQ(subscribed, (std::vector<std::optional<handlers::ServerId>>{handlers::ServerId{4}}));
    }

    TEST_F(DirectoryTest, ARefusedInviteSaysSo) {
        dir.accept_invite("aB3dE6gH");
        api.fail(api.asked<handlers::InvitesAcceptContext>().front(), 404);
        EXPECT_EQ(problems, std::vector{Directory::Problem::InvalidInvite});
    }

    TEST(Directory, InviteInputAcceptsCodesAndOnlyLinksToTheConfiguredOrigin) {
        constexpr std::string_view origin = "https://api.driscord.test";
        for (const auto input : {"aB3dE6gH",
                                 " \t aB3dE6gH\r\n",
                                 "https://api.driscord.test/invites/aB3dE6gH",
                                 "https://api.driscord.test/invites/aB3dE6gH/",
                                 "https://api.driscord.test/invites/aB3dE6gH/accept",
                                 " https://api.driscord.test/invites/aB3dE6gH/accept/ "}) {
            SCOPED_TRACE(input);
            EXPECT_EQ(Directory::invite_code(input, origin), std::optional<std::string_view>{"aB3dE6gH"});
            EXPECT_TRUE(Directory::can_accept_invite(input, origin));
        }
        EXPECT_EQ(Directory::invite_code("http://localhost:8000/invites/aB3dE6gH", "http://localhost:8000/"),
                  std::optional<std::string_view>{"aB3dE6gH"});
        EXPECT_EQ(Directory::invite_code("\xC2\xA0"
                                         "aB3dE6gH"
                                         "\xC2\xA0"),
                  std::optional<std::string_view>{"aB3dE6gH"});
    }

    TEST(Directory, ProductionInviteLinksUseWebHostsAndKeepLegacyApiLinksValid) {
        constexpr std::string_view production_api = "https://api.driscord.org";
        const std::array production_origins{production_api,
                                            std::string_view{"https://web.driscord.org"},
                                            std::string_view{"https://beta.web.driscord.org"}};
        for (const auto configured_origin : production_origins) {
            for (const auto input : {"https://web.driscord.org/invites/aB3dE6gH",
                                     "https://web.driscord.org/invites/aB3dE6gH/accept",
                                     "https://beta.web.driscord.org/invites/aB3dE6gH",
                                     "https://api.driscord.org/invites/aB3dE6gH"}) {
                SCOPED_TRACE(input);
                EXPECT_EQ(Directory::invite_code(input, configured_origin),
                          std::optional<std::string_view>{"aB3dE6gH"});
            }
            EXPECT_EQ(Directory::invite_link("aB3dE6gH", configured_origin),
                      "https://web.driscord.org/invites/aB3dE6gH");
            EXPECT_EQ(Directory::invite_link("aB3dE6gH", std::string(configured_origin) + "/"),
                      "https://web.driscord.org/invites/aB3dE6gH");
        }

        for (const auto api_origin : {"https://api.driscord.test", "http://127.0.0.1:9003"}) {
            EXPECT_EQ(Directory::invite_link("aB3dE6gH", api_origin), std::string(api_origin) + "/invites/aB3dE6gH");
            EXPECT_FALSE(Directory::invite_code("https://web.driscord.org/invites/aB3dE6gH", api_origin));
            EXPECT_FALSE(Directory::invite_code("https://beta.web.driscord.org/invites/aB3dE6gH", api_origin));
        }
        for (const auto input : {"https://web.driscord.org.evil.test/invites/aB3dE6gH",
                                 "https://beta.web.driscord.org:443/invites/aB3dE6gH",
                                 "http://web.driscord.org/invites/aB3dE6gH",
                                 "https://web.driscord.org/invites/aB3dE6gH?x"})
            EXPECT_FALSE(Directory::invite_code(input, production_api));
    }

    TEST(Directory, TestingInvitesStayInTheTestingEnvironment) {
        constexpr std::string_view api = "https://api-testing.driscord.org";
        constexpr std::string_view link = "https://testing.web.driscord.org/invites/aB3dE6gH";
        EXPECT_EQ(Directory::invite_link("aB3dE6gH", api), link);
        EXPECT_EQ(Directory::invite_code(link, api), std::optional<std::string_view>{"aB3dE6gH"});
        EXPECT_FALSE(Directory::invite_code(link, "https://api.driscord.org"));
        EXPECT_FALSE(Directory::invite_code("https://web.driscord.org/invites/aB3dE6gH", api));
    }

    TEST(Directory, InviteInputRejectsForeignUrlsAndExtraUrlComponents) {
        constexpr std::string_view origin = "https://api.driscord.test";
        for (const auto input : {"",
                                 "short",
                                 "aB3dE6g!",
                                 "aB3d E6gH",
                                 "aB3dE6gH/junk",
                                 "https://evil.test/invites/aB3dE6gH",
                                 "http://api.driscord.test/invites/aB3dE6gH",
                                 "https://api.driscord.test.evil.test/invites/aB3dE6gH",
                                 "https://api.driscord.test:443/invites/aB3dE6gH",
                                 "https://api.driscord.test@evil.test/invites/aB3dE6gH",
                                 "https://user:pass@api.driscord.test/invites/aB3dE6gH",
                                 "//api.driscord.test/invites/aB3dE6gH",
                                 "https://api.driscord.test/invites/aB3dE6gH?query",
                                 "https://api.driscord.test/invites/aB3dE6gH#fragment",
                                 "https://api.driscord.test/invites/aB3dE6gH/accept/junk",
                                 "https://api.driscord.test/invites/aB3dE6gH//",
                                 "https://api.driscord.test/invites/ aB3dE6gH",
                                 "https://api.driscord.test/invites/aB3dE6gH /accept",
                                 "https://api.driscord.test/invites/aB3d%456gH",
                                 "https://api.driscord.test/invites/../aB3dE6gH",
                                 "https://api.driscord.test/servers/aB3dE6gH"}) {
            SCOPED_TRACE(input);
            EXPECT_FALSE(Directory::can_accept_invite(input, origin));
        }
        EXPECT_FALSE(Directory::can_accept_invite("https://api.driscord.test/invites/aB3dE6gH"));
        EXPECT_FALSE(Directory::can_accept_invite("https://user@api.driscord.test/invites/aB3dE6gH",
                                                  "https://user@api.driscord.test"));
    }

    TEST(Directory, SpaceRoomLinksKeepParentRoomAndSignedFloorOnTheConfiguredOrigin) {
        constexpr std::string_view origin = "https://api.driscord.test";
        const auto link =
            Directory::space_room_link("https://api.driscord.test/servers/3/channels/17/floors/-2/rooms/4", origin);
        ASSERT_TRUE(link);
        EXPECT_EQ(link->server, handlers::ServerId{3});
        EXPECT_EQ(link->channel, handlers::ChannelId{17});
        EXPECT_EQ(link->floor, -2);
        EXPECT_EQ(link->room, 4);
        for (const auto input : {"https://evil.test/servers/3/channels/17/floors/0/rooms/4",
                                 "https://api.driscord.test.evil.test/servers/3/channels/17/floors/0/rooms/4",
                                 "https://api.driscord.test/servers/3/channels/17/floors/0/rooms/0",
                                 "https://api.driscord.test/servers/3/channels/17/floors/0/rooms/2147483648",
                                 "https://api.driscord.test/servers/3/channels/17/floors/99999999999/rooms/4",
                                 "https://api.driscord.test/servers/3/channels/17/floors/0/rooms/4?x",
                                 "https://api.driscord.test/servers/3/channels/17/floors/0/rooms/4#x"})
            EXPECT_EQ(Directory::space_room_link(input, origin), std::nullopt);
    }

    TEST(Directory, ChannelLinksNameAServerAndChannelOfTheConfiguredOrigin) {
        constexpr std::string_view origin = "https://api.driscord.test/";
        const std::optional expected{std::pair{handlers::ServerId{3}, handlers::ChannelId{17}}};
        EXPECT_EQ(Directory::channel_link("https://api.driscord.test/servers/3/channels/17", origin), expected);
        EXPECT_EQ(Directory::channel_link(" https://api.driscord.test/servers/3/channels/17/\n", origin), expected);
        for (const auto input : {"https://evil.test/servers/3/channels/17",
                                 "https://api.driscord.test.evil.test/servers/3/channels/17",
                                 "https://api.driscord.test/servers/3/channels/17?x",
                                 "https://api.driscord.test/servers/3/channels/17#x",
                                 "https://api.driscord.test/servers/3/channels/17/junk",
                                 "https://api.driscord.test/servers/3/channels/",
                                 "https://api.driscord.test/servers/0/channels/17",
                                 "https://api.driscord.test/servers/-3/channels/17",
                                 "https://api.driscord.test/servers/3x/channels/17",
                                 "https://api.driscord.test/servers/3/invites/17",
                                 "https://api.driscord.test/invites/aB3dE6gH"}) {
            SCOPED_TRACE(input);
            EXPECT_EQ(Directory::channel_link(input, origin), std::nullopt);
        }
        EXPECT_EQ(Directory::channel_link("https://api.driscord.test/servers/3/channels/17", ""), std::nullopt);
    }

    TEST_F(DirectoryTest, InviteLinksAreSubmittedAsCodesToTheExistingApi) {
        dir.accept_invite("https://evil.test/invites/aB3dE6gH", "https://api.driscord.test");
        EXPECT_TRUE(api.asked().empty());
        dir.accept_invite(" https://api.driscord.test/invites/aB3dE6gH/ ", "https://api.driscord.test");
        const auto request = handlers::InvitesAcceptContext{.code = "aB3dE6gH"};
        ASSERT_EQ(api.asked<handlers::InvitesAcceptContext>(), std::vector{request});
        api.answer(request, {.server = server(4, "joined", Role::Member, {channel(40, "Voice")})});
        EXPECT_EQ(dir.selection().server, handlers::ServerId{4});
        EXPECT_EQ(dir.voice_channel_ids(), std::vector{handlers::ChannelId{40}});
    }

    TEST_F(DirectoryTest, InviteAcceptanceFailuresDistinguishInvalidCodeFromServiceFailure) {
        for (const auto status : {403, 409, 429, 500}) {
            dir.accept_invite("aB3dE6gH");
            api.fail(handlers::InvitesAcceptContext{.code = "aB3dE6gH"}, status);
            ASSERT_FALSE(problems.empty());
            EXPECT_EQ(problems.back(), Directory::Problem::AcceptInviteFailed);
        }
        dir.accept_invite("aB3dE6gH");
        api.fail(handlers::InvitesAcceptContext{.code = "aB3dE6gH"});
        EXPECT_EQ(problems.back(), Directory::Problem::AcceptInviteFailed);
    }

    TEST_F(DirectoryTest, AcceptingAnInviteToTheSelectedServerKeepsTheSelectedChannel) {
        const auto doc = server(2, "current", Role::Member, {channel(10, "voice")});
        open(doc.id, doc);
        dir.select_channel(handlers::ChannelId{10});
        dir.accept_invite("aB3dE6gH");
        api.answer(handlers::InvitesAcceptContext{.code = "aB3dE6gH"}, {.server = doc});
        EXPECT_EQ(dir.selection().channel, handlers::ChannelId{10});
        EXPECT_TRUE(subscribed.empty());
    }

    TEST_F(DirectoryTest, ConfiguredInvitesKeepExactLimitsAndIndependentCodes) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        const auto terms1 = handlers::InviteCreateOptions{
            .lifetime = handlers::InviteCreateOptionsLifetime::Never,
            .max_uses = api::Nullable<std::string>{"9007199254740993"},
            .target_channel_id = api::Nullable<handlers::ChannelId>{handlers::ChannelId{10}}};
        const auto terms2 =
            handlers::InviteCreateOptions{.lifetime = handlers::InviteCreateOptionsLifetime::V30m,
                                          .max_uses = api::Nullable<std::string>{"9223372036854775808"}};
        auto first = invite("First123");
        first.max_uses = "9007199254740993";
        first.target_channel_id = handlers::ChannelId{10};
        const auto create1 = handlers::ServersInvitesCreateConfigured{.server_id = doc.id, .body = terms1};
        dir.server_invites().create(terms1);
        ASSERT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>(), std::vector{create1});
        api.answer(create1, first);
        EXPECT_EQ(dir.server_invites().created_code(), first.code);
        first.uses_count = "9007199254740993";
        first.status = handlers::ConfiguredServerInviteStatus::Exhausted;
        api.answer(own, collection({first}));
        api.answer(all, collection({first}));
        auto second = invite("Second12");
        second.max_uses = "9223372036854775808";
        const auto create2 = handlers::ServersInvitesCreateConfigured{.server_id = doc.id, .body = terms2};
        dir.server_invites().create(terms2);
        ASSERT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>(), std::vector{create2});
        api.answer(create2, second);
        second.uses_count = "9223372036854775808";
        second.status = handlers::ConfiguredServerInviteStatus::Exhausted;
        api.answer(own, collection({second, first}));
        api.answer(all, collection({second, first, invite("Other123", handlers::UserId{9})}));
        ASSERT_EQ(dir.server_invites().own_invites().items.size(), 2u);
        EXPECT_EQ(dir.server_invites().own_invites().items[1].max_uses, api::Nullable<std::string>{"9007199254740993"});
        EXPECT_EQ(dir.server_invites().own_invites().items[1].uses_count, "9007199254740993");
        EXPECT_EQ(dir.server_invites().own_invites().items[0].max_uses,
                  api::Nullable<std::string>{"9223372036854775808"});
        EXPECT_EQ(dir.server_invites().own_invites().items[0].uses_count, "9223372036854775808");
        EXPECT_EQ(dir.server_invites().all_invites().items.size(), 3u);
        EXPECT_EQ(dir.server_invites().own_invites().server_time, "2026-10-13T12:00:00Z");
        EXPECT_EQ(dir.server_invites().all_invites().server_time, "2026-10-13T12:00:00Z");
        dir.server_invites().load_own();
        dir.server_invites().load();
        EXPECT_EQ(dir.server_invites().own()->code, second.code);
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreate>().empty());
    }

    TEST_F(DirectoryTest, AmbiguousCreateHistoryNeverProvesCreationAndExplicitRetryMakesAnotherCode) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().create();
        api.fail(create);
        api.answer(own, collection({invite("Commit12")}));
        api.answer(all, collection({invite("Commit12")}));
        EXPECT_TRUE(dir.server_invites().created_code().empty());
        EXPECT_EQ(dir.server_invites().own_invites().items.front().code, "Commit12");
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::CreateInviteFailed);
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        dir.server_invites().create();
        api.answer(create, invite("Retry123"));
        EXPECT_EQ(dir.server_invites().created_code(), "Retry123");
        api.answer(own, collection({invite("Retry123"), invite("Commit12")}));
        api.answer(all, collection({invite("Retry123"), invite("Commit12")}));
        EXPECT_EQ(dir.server_invites().own_invites().items.size(), 2u);
    }

    TEST_F(DirectoryTest, AmbiguousCreateSurvivesAutomaticAllHistoryFailureAndSuccessfulReadRetry) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().create();
        api.fail(create);
        api.answer(own, collection({invite("Commit12")}));
        api.fail(all, 500);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::CreateInviteFailed);
        dir.server_invites().load();
        api.answer(all, collection({invite("Commit12")}));
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::CreateInviteFailed);
        EXPECT_TRUE(dir.server_invites().created_code().empty());
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        ASSERT_EQ(dir.server_invites().all_invites().items.size(), 1u);
        EXPECT_EQ(dir.server_invites().all_invites().items.front().code, "Commit12");

        dir.server_invites().create();
        ASSERT_EQ(api.count(create), 1u);
        api.answer(create, invite("Retry123"));
        api.answer(own, collection({invite("Retry123"), invite("Commit12")}));
        api.answer(all, collection({invite("Retry123"), invite("Commit12")}));
        EXPECT_FALSE(dir.server_invites().problem());
        EXPECT_EQ(dir.server_invites().created_code(), "Retry123");
    }

    TEST_F(DirectoryTest, AmbiguousCreateSurvivesOwnHistoryFailuresAndIndependentAllHistoryRecovery) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().create();
        api.fail(create);
        api.fail(own, 500);
        EXPECT_EQ(dir.server_invites().own_problem(), Directory::OwnInviteProblem::Unavailable);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::CreateInviteFailed);
        api.fail(all, 403);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::CreateInviteFailed);
        dir.server_invites().load_own();
        dir.server_invites().load();
        api.fail(own, 403);
        EXPECT_EQ(dir.server_invites().own_problem(), Directory::OwnInviteProblem::Denied);
        api.answer(all, collection({invite("Commit12")}));
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::CreateInviteFailed);
        dir.server_invites().load_own();
        api.answer(own, collection({invite("Commit12")}));
        EXPECT_FALSE(dir.server_invites().own_problem());
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::CreateInviteFailed);
        EXPECT_EQ(dir.server_invites().own_invites().items.front().code, "Commit12");
        EXPECT_TRUE(dir.server_invites().created_code().empty());
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
    }

    TEST_F(DirectoryTest, OwnAndManagerReadsAreIndependentAndDoNotInventACreatedCode) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().load_own();
        dir.server_invites().load_own();
        dir.server_invites().load();
        dir.server_invites().load();
        dir.server_invites().create();
        EXPECT_EQ(api.count(own), 1u);
        EXPECT_EQ(api.count(all), 1u);
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        api.answer(own, collection());
        api.answer(all, collection({invite("Saved123")}));
        EXPECT_TRUE(dir.server_invites().own_invites().items.empty());
        EXPECT_EQ(dir.server_invites().all_invites().items.size(), 1u);
        EXPECT_TRUE(dir.server_invites().created_code().empty());
        dir.server_invites().load_own();
        dir.server_invites().load();
        api.fail(own, 403);
        api.answer(all, collection({invite("Saved123")}));
        EXPECT_FALSE(dir.server_invites().own_known());
        EXPECT_EQ(dir.server_invites().own_problem(), Directory::OwnInviteProblem::Denied);
        EXPECT_TRUE(dir.server_invites().own_invites().items.empty());
        EXPECT_TRUE(dir.server_invites().created_code().empty());
    }

    TEST_F(DirectoryTest, LosingCreationAndManagementRetainsOwnHistoryAndAllowsOwnRevocation) {
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::CreateInvite, handlers::Permission::ManageInvites};
        open(doc.id, doc);
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().load_own();
        dir.server_invites().load();
        api.answer(own, collection({invite("Saved123")}));
        api.answer(all, collection({invite("Saved123"), invite("Other123", handlers::UserId{9})}));
        dir.server_invites().load();
        doc.permissions = std::vector<handlers::Permission>{};
        ++doc.version;
        dir.received(doc);
        EXPECT_EQ(dir.server_invites().own_invites().items.size(), 1u);
        EXPECT_TRUE(dir.server_invites().all_invites().items.empty());
        EXPECT_FALSE(dir.server_invites().pending());
        doc.permissions = std::vector{handlers::Permission::ManageInvites};
        ++doc.version;
        dir.received(doc);
        api.answer(all, collection({invite("LateCode")}));
        EXPECT_TRUE(dir.server_invites().all_invites().items.empty());
        doc.permissions = std::vector<handlers::Permission>{};
        ++doc.version;
        dir.received(doc);
        dir.server_invites().create();
        dir.server_invites().remove("Other123");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersInvitesDelete>().empty());
        dir.server_invites().remove("Saved123");
        const auto remove = handlers::ServersInvitesDelete{.server_id = doc.id, .code = "Saved123"};
        ASSERT_EQ(api.asked<handlers::ServersInvitesDelete>(), std::vector{remove});
        EXPECT_EQ(dir.server_invites().own_invites().items.size(), 1u);
        api.done(remove);
        EXPECT_TRUE(dir.server_invites().own_invites().items.empty());
        EXPECT_EQ(api.count(own), 1u);
        EXPECT_TRUE(api.asked<handlers::ServersInvitesListDetailed>().empty());
        api.answer(own, collection());
    }

    TEST_F(DirectoryTest, ConfirmedRevocationInvalidatesOlderOwnReadAndRefreshesBothHistories) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().load_own();
        api.answer(own, collection({invite("Saved123"), invite("NewCode2")}));
        dir.server_invites().load_own();
        dir.server_invites().remove("Saved123");
        api.fail(handlers::ServersInvitesDelete{.server_id = doc.id, .code = "Saved123"}, 404);
        ASSERT_EQ(dir.server_invites().own_invites().items.size(), 1u);
        EXPECT_EQ(dir.server_invites().own_invites().items.front().code, "NewCode2");
        api.answer(own, collection({invite("Saved123")}));
        EXPECT_TRUE(dir.server_invites().own_loading());
        EXPECT_EQ(dir.server_invites().own_invites().items.front().code, "NewCode2");
        api.answer(own, collection({invite("NewCode2")}));
        api.answer(all, collection({invite("NewCode2")}));
        EXPECT_TRUE(dir.server_invites().own_known());
        EXPECT_FALSE(dir.server_invites().problem());
    }

    TEST_F(DirectoryTest, InviteFailuresKeepHistoryAndReportQuotaDeleteAndReadFailures) {
        const auto doc = server(2, "owner", Role::Owner, {});
        open(doc.id, doc);
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        dir.server_invites().load_own();
        api.answer(own, collection({invite("Saved123")}));
        dir.server_invites().load();
        api.fail(all, 500);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::InvitesFailed);
        dir.server_invites().create();
        api.fail(handlers::ServersInvitesCreateConfigured{.server_id = doc.id}, 409);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::InviteLimitReached);
        EXPECT_EQ(dir.server_invites().own_invites().items.size(), 1u);
        api.answer(own, collection({invite("Saved123")}));
        api.answer(all, collection({invite("Saved123")}));
        dir.server_invites().remove("Saved123");
        api.fail(handlers::ServersInvitesDelete{.server_id = doc.id, .code = "Saved123"}, 500);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::DeleteInviteFailed);
        EXPECT_EQ(dir.server_invites().own_invites().items.size(), 1u);
        dir.server_invites().load();
        api.fail(all, 403);
        EXPECT_EQ(dir.server_invites().problem(), Directory::Problem::InvitesDenied);
        EXPECT_TRUE(dir.server_invites().all_invites().items.empty());
        EXPECT_EQ(dir.server_invites().own_invites().items.size(), 1u);
        EXPECT_EQ(api.count(handlers::ServersGet{.server_id = doc.id}), 1u);
    }

    TEST_F(DirectoryTest, InviteReadsAndMutationsCannotCrossSelectionAccountOrRightsRoundTrips) {
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::CreateInvite, handlers::Permission::ManageInvites};
        open(doc.id, doc);
        const auto own = handlers::ServersInvitesOwnDetailed{.server_id = doc.id};
        const auto all = handlers::ServersInvitesListDetailed{.server_id = doc.id};
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        dir.server_invites().load_own();
        dir.server_invites().load();
        dir.select_server(handlers::ServerId{3});
        dir.select_server(doc.id);
        dir.server_invites().load_own();
        dir.server_invites().load();
        api.answer(own, collection({invite("OldCode1")}));
        api.answer(all, collection({invite("OldCode1")}));
        EXPECT_TRUE(dir.server_invites().own_loading());
        EXPECT_TRUE(dir.server_invites().pending());
        EXPECT_TRUE(dir.server_invites().own_invites().items.empty());
        EXPECT_TRUE(dir.server_invites().all_invites().items.empty());
        api.answer(own, collection());
        api.answer(all, collection());
        dir.server_invites().create();
        doc.permissions = std::vector<handlers::Permission>{};
        ++doc.version;
        dir.received(doc);
        doc.permissions = std::vector{handlers::Permission::CreateInvite};
        ++doc.version;
        dir.received(doc);
        dir.server_invites().create();
        api.answer(create, invite("OldCode1"));
        EXPECT_TRUE(dir.server_invites().created_code().empty());
        EXPECT_TRUE(dir.server_invites().pending());
        dir.pause();
        dir.resume();
        api.answer(create, invite("LateCode"));
        EXPECT_TRUE(dir.server_invites().created_code().empty());
        EXPECT_TRUE(dir.server_invites().own_invites().items.empty());
        dir.end();
        dir.server_invites().load_own();
        dir.server_invites().load();
        dir.server_invites().create();
        dir.server_invites().remove("Saved123");
        EXPECT_FALSE(dir.server_invites().pending());
    }

    TEST_F(DirectoryTest, ContextualAcceptanceAppliesServerBeforeTargetAndUsesSpecificErrorCodes) {
        const auto accept = handlers::InvitesAcceptContext{.code = "aB3dE6gH"};
        dir.accept_invite(accept.code);
        api.answer(accept,
                   {.server = server(4, "joined", Role::Member, {channel(40, "voice")}),
                    .target_channel_id = handlers::ChannelId{40}});
        ASSERT_EQ(accepted.size(), 1u);
        EXPECT_EQ(accepted.front().target, handlers::ChannelId{40});
        EXPECT_GT(accepted.front().operation, 0u);
        for (const auto& [code, expected] : std::vector<std::pair<std::string, Directory::Problem>>{
                 {"invite_invalid", Directory::Problem::InvalidInvite},
                 {"invite_expired", Directory::Problem::ExpiredInvite},
                 {"invite_exhausted", Directory::Problem::ExhaustedInvite}}) {
            dir.accept_invite(accept.code);
            api.reply(
                handlers::encode(accept),
                {.status = 404, .body = "{\"detail\":\"misleading expired exhausted\",\"code\":\"" + code + "\"}"});
            EXPECT_EQ(problems.back(), expected);
        }
        EXPECT_EQ(accepted.size(), 1u);
    }

    TEST_F(DirectoryTest, ClosingPreviewAfterConfirmationKeepsTheDelayedJoinAndVoiceTarget) {
        const auto preview = handlers::InvitesPreview{.code = "First123"};
        const auto accept = handlers::InvitesAcceptContext{.code = preview.code};
        const auto joined = server(4, "joined", Role::Member, {channel(40, "voice")});
        dir.preview_invite("https://api.test/invites/First123", "https://api.test");
        api.answer(preview, invite_preview("joined"));
        ASSERT_TRUE(dir.invite_preview());
        dir.accept_invite(dir.invite_preview_code());
        dir.preview_invite("");
        EXPECT_FALSE(dir.invite_preview());
        EXPECT_TRUE(dir.invite_preview_code().empty());
        api.answer(accept, {.server = joined, .target_channel_id = handlers::ChannelId{40}});
        ASSERT_EQ(accepted.size(), 1u);
        EXPECT_EQ(dir.selection().server, joined.id);
        EXPECT_EQ(accepted.front().target, handlers::ChannelId{40});

        dir.accept_invite(accept.code);
        dir.preview_invite("");
        dir.preview_invite("Second12");
        api.answer(accept, {.server = server(5, "obsolete", Role::Member, {})});
        EXPECT_EQ(accepted.size(), 1u);
        EXPECT_EQ(dir.selection().server, joined.id);
    }

    TEST_F(DirectoryTest, ContextualAcceptanceDropsSupersededPreviewChannelAndAccountContinuations) {
        const auto first = handlers::InvitesAcceptContext{.code = "First123"};
        const auto second = handlers::InvitesAcceptContext{.code = "Second12"};
        const auto result =
            handlers::ContextualInviteAcceptance{.server = server(4, "joined", Role::Member, {channel(40, "voice")})};
        dir.accept_invite(first.code);
        dir.accept_invite(second.code);
        api.answer(first, result);
        EXPECT_TRUE(accepted.empty());
        EXPECT_EQ(dir.server(result.server.id), nullptr);
        api.answer(second, result);
        ASSERT_EQ(accepted.size(), 1u);
        const auto operation = accepted.front().operation;
        dir.accept_invite(first.code);
        dir.preview_invite("Third123");
        api.answer(first, result);
        EXPECT_EQ(accepted.size(), 1u);
        dir.accept_invite(first.code);
        dir.select_channel(handlers::ChannelId{40});
        api.answer(first, result);
        EXPECT_EQ(accepted.size(), 1u);
        dir.accept_invite(first.code);
        dir.pause();
        dir.resume();
        api.answer(first, {.server = server(5, "obsolete account", Role::Member, {})});
        EXPECT_EQ(accepted.size(), 1u);
        EXPECT_EQ(dir.server(handlers::ServerId{5}), nullptr);
        EXPECT_EQ(accepted.front().operation, operation);
        dir.accept_invite(first.code);
        dir.end();
        api.answer(first, result);
        EXPECT_EQ(accepted.size(), 1u);
    }

    TEST_F(DirectoryTest, ASearchListsWhoCouldBeInvitedLeavingOutUsAndTheMembers) {
        dir.listed({summary(2, "a", Role::Owner)});
        open(handlers::ServerId{2}, server(2, "a", Role::Owner, {}, {user(5, "member")}));
        dir.search_users(" m ");
        const auto request = handlers::UsersList{.body = {.ids = std::nullopt, .query = "m", .limit = 50}};
        ASSERT_EQ(api.asked<handlers::UsersList>(), std::vector{request});
        api.answer(request, std::vector{user(kSelf.value, "me"), user(5, "member"), user(6, "mike")});
        ASSERT_EQ(dir.invitable().size(), 1u);
        EXPECT_EQ(dir.invitable().front().id, handlers::UserId{6});
        EXPECT_TRUE(dir.searched());
        EXPECT_EQ(heard(), std::vector<std::string>{"users"});

        dir.search_users("");
        EXPECT_TRUE(dir.invitable().empty());
        EXPECT_FALSE(dir.searched());
        EXPECT_TRUE(api.asked().empty()) << "nothing typed asks nothing";
    }

    TEST_F(DirectoryTest, OnlyTheLatestSearchCounts) {
        dir.search_users("a");
        dir.search_users("ab");
        const auto first = handlers::UsersList{.body = {.ids = std::nullopt, .query = "a", .limit = 50}};
        const auto second = handlers::UsersList{.body = {.ids = std::nullopt, .query = "ab", .limit = 50}};
        api.answer(second, std::vector{user(6, "abe")});
        api.answer(first, std::vector{user(7, "al")});
        ASSERT_EQ(dir.invitable().size(), 1u);
        EXPECT_EQ(dir.invitable().front().id, handlers::UserId{6});
    }

    TEST_F(DirectoryTest, InvitingSendsAnAcceptableLinkWithoutAddingTheRecipient) {
        dir.listed({summary(2, "a", Role::Owner)});
        const auto doc = server(2, "a", Role::Owner, {});
        open(doc.id, doc);
        dir.search_users("m");
        api.answer(api.asked<handlers::UsersList>().front(), std::vector{user(6, "mike")});
        dir.invite_user(handlers::UserId{6}, "https://api.test/");
        EXPECT_TRUE(dir.user_invite_pending(handlers::UserId{6}));
        EXPECT_FALSE(dir.user_invite_sent(handlers::UserId{6}));
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        ASSERT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>(), std::vector{create});
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        EXPECT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>().size(), 1u);
        api.answer(create, invite("aB3dE6gH"));
        const auto send = handlers::DmMessagesCreate{.user_id = handlers::UserId{6},
                                                     .body = {.content = "https://api.test/invites/aB3dE6gH"}};
        ASSERT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{send});
        EXPECT_EQ(Directory::invite_code(send.body.content, "https://api.test"), "aB3dE6gH");
        api.answer(send, test_support::direct_message(10, kSelf.value, 6, send.body.content));
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
        EXPECT_TRUE(dir.user_invite_sent(handlers::UserId{6}));
        ASSERT_NE(dir.document(), nullptr);
        EXPECT_EQ(*dir.document(), doc);
        EXPECT_EQ(dir.invitable().size(), 1u);
        EXPECT_EQ(heard(), (std::vector<std::string>{"users", "users", "users"}));
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        EXPECT_TRUE(api.asked<handlers::ServersMembersAdd>().empty());
        EXPECT_TRUE(api.asked<handlers::InvitesAcceptContext>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
    }

    TEST_F(DirectoryTest, AFailedInviteCreationSendsNothingAndCanBeRetried) {
        const auto doc = server(2, "a", Role::Owner, {});
        open(doc.id, doc);
        const auto create = handlers::ServersInvitesCreateConfigured{.server_id = doc.id};
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        api.fail(create, 403);
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
        EXPECT_FALSE(dir.user_invite_sent(handlers::UserId{6}));
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_EQ(problems, std::vector{Directory::Problem::SendInviteFailed});
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        EXPECT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>().size(), 1u);
    }

    TEST_F(DirectoryTest, ARefusedDirectMessageDoesNotMarkTheInvitationSent) {
        const auto doc = server(2, "a", Role::Owner, {});
        open(doc.id, doc);
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        api.answer(handlers::ServersInvitesCreateConfigured{.server_id = doc.id}, invite("aB3dE6gH"));
        api.fail(api.asked<handlers::DmMessagesCreate>().front(), 403);
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
        EXPECT_FALSE(dir.user_invite_sent(handlers::UserId{6}));
        EXPECT_EQ(problems, std::vector{Directory::Problem::SendInviteFailed});
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        EXPECT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>().size(), 1u);
        EXPECT_EQ(dir.document()->members, doc.members);
    }

    TEST_F(DirectoryTest, InvitationRequiresCreateInvitePermissionAndANonmemberRecipient) {
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::AddMembers};
        open(doc.id, doc);
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        doc.permissions = std::vector{handlers::Permission::CreateInvite};
        ++doc.version;
        dir.received(doc);
        dir.invite_user(kSelf, "https://api.test");
        dir.invite_user(handlers::UserId{3}, "https://api.test");
        dir.invite_user(handlers::UserId{0}, "https://api.test");
        dir.invite_user(handlers::UserId{6}, "");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        EXPECT_EQ(api.asked<handlers::ServersInvitesCreateConfigured>().size(), 1u);
    }

    TEST_F(DirectoryTest, ChangingServersBeforeTheInviteArrivesCancelsTheSend) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {}));
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        dir.select_server(handlers::ServerId{3});
        api.answer(handlers::ServersInvitesCreateConfigured{.server_id = handlers::ServerId{2}}, invite("aB3dE6gH"));
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        dir.select_server(handlers::ServerId{2});
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
    }

    TEST_F(DirectoryTest, LosingInvitePermissionBeforeCreationCompletesCancelsTheSend) {
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::CreateInvite};
        open(doc.id, doc);
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        doc.permissions = std::vector<handlers::Permission>{};
        ++doc.version;
        dir.received(doc);
        api.answer(handlers::ServersInvitesCreateConfigured{.server_id = doc.id}, invite("aB3dE6gH"));
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
    }

    TEST_F(DirectoryTest, EndingTheDirectoryStopsInvitationDelivery) {
        const auto doc = server(2, "a", Role::Owner, {});
        open(doc.id, doc);
        dir.invite_user(handlers::UserId{6}, "https://api.test");
        dir.end();
        api.answer(handlers::ServersInvitesCreateConfigured{.server_id = doc.id}, invite("aB3dE6gH"));
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_FALSE(dir.user_invite_pending(handlers::UserId{6}));
    }

    TEST_F(DirectoryTest, LeavingAServerDropsIt) {
        dir.listed({summary(2, "a"), summary(3, "b")});
        open(handlers::ServerId{2}, server(2, "a", Role::Member, {}));
        dir.leave_server(handlers::ServerId{2});
        api.done(handlers::ServersLeave{.server_id = handlers::ServerId{2}});
        EXPECT_EQ(dir.servers().size(), 1u);
        EXPECT_EQ(dir.selection().server, std::nullopt);
    }

    TEST_F(DirectoryTest, LosingAServerIsToldUnlessWeLeftOrDeletedIt) {
        dir.listed({summary(2, "a"), summary(3, "b"), summary(4, "c", Role::Owner), summary(5, "e")});
        dir.deleted(handlers::ServerId{2});
        dir.listed({summary(4, "c", Role::Owner), summary(5, "e")});
        EXPECT_EQ(removed, (std::vector<std::string>{"a", "b"})) << "by the gateway or by a new list";

        // Ours is no news, whether the gateway tells it first or last.
        dir.leave_server(handlers::ServerId{5});
        dir.deleted(handlers::ServerId{5});
        api.done(handlers::ServersLeave{.server_id = handlers::ServerId{5}});
        dir.delete_server(handlers::ServerId{4});
        api.done(handlers::ServersDelete{.server_id = handlers::ServerId{4}});
        dir.deleted(handlers::ServerId{4});
        EXPECT_TRUE(dir.servers().empty());
        EXPECT_EQ(removed, (std::vector<std::string>{"a", "b"}));

        // A refused leave keeps the server, and losing it later is news.
        dir.listed({summary(6, "f")});
        dir.leave_server(handlers::ServerId{6});
        api.fail(handlers::ServersLeave{.server_id = handlers::ServerId{6}}, 500);
        EXPECT_EQ(problems, std::vector{Directory::Problem::LeaveServerFailed});
        EXPECT_EQ(dir.servers().size(), 1u);
        dir.deleted(handlers::ServerId{6});
        EXPECT_EQ(removed, (std::vector<std::string>{"a", "b", "f"}));
    }

    TEST_F(DirectoryTest, AfterTheEndNothingHappens) {
        dir.create_server("a", "");
        dir.end();
        api.answer(api.asked<handlers::ServersCreate>().front(), server(9, "a", Role::Owner, {}));
        dir.listed({summary(2, "a")});
        EXPECT_TRUE(dir.servers().empty());
    }

    TEST(Directory, AnAnswerAfterTheDirectoryIsGoneIsDropped) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        auto dir = std::make_unique<Directory>(kSelf,
                                               handlers::RestApi{api},
                                               users,
                                               Directory::Listener{[] {},
                                                                   [] {},
                                                                   [](bool) {},
                                                                   [] {},
                                                                   [](Directory::Problem) {},
                                                                   [](std::optional<handlers::ServerId>) {}});
        dir->create_server("a", "");
        dir.reset();
        api.answer(api.asked<handlers::ServersCreate>().front(), server(9, "a", Role::Owner, {}));
    }

    TEST_F(DirectoryTest, InviteCardsCancelInFlightRequestsOnPauseAndResumeWithoutNotifyingWhilePaused) {
        const handlers::InvitesPreview op{.code = "aB3dE6gH"};
        dir.load_invite_card("aB3dE6gH");
        ASSERT_EQ(api.asked<handlers::InvitesPreview>(), std::vector{op});
        const auto changes_before_pause = invite_card_changes;

        dir.pause();
        EXPECT_EQ(dir.invite_card("aB3dE6gH"), nullptr);

        // Late reply arriving while paused must be ignored and never emit invite_cards changed.
        api.answer(op, invite_preview("Stale"));
        EXPECT_EQ(invite_card_changes, changes_before_pause);
        EXPECT_EQ(dir.invite_card("aB3dE6gH"), nullptr);

        // Resuming re-requests the cancelled card and delivers its response.
        dir.resume();
        ASSERT_EQ(api.asked<handlers::InvitesPreview>().size(), 1u);
        api.answer(op, invite_preview("Fresh"));
        ASSERT_NE(dir.invite_card("aB3dE6gH"), nullptr);
        EXPECT_EQ(dir.invite_card("aB3dE6gH")->state, directory::InviteCards::State::Ready);
        EXPECT_EQ(dir.invite_card("aB3dE6gH")->preview->server_name, "Fresh");
    }

    TEST(Directory, ReentrantInvitesListenerSwitchingServerOrEndingCancelsUnsentRequests) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        std::function<void()> on_invites;
        Directory::Listener l{
            .servers = [] {},
            .channels = [] {},
            .selection = [](bool) {},
            .users = [] {},
            .notice = [](Directory::Problem) {},
            .subscribe = [](std::optional<handlers::ServerId>) {},
            .invites =
                [&] {
                    if (on_invites)
                        std::exchange(on_invites, {})();
                },
        };
        Directory local(kSelf, handlers::RestApi{api}, users, std::move(l));
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::CreateInvite, handlers::Permission::ManageInvites};
        auto other = server(3, "other", Role::Owner, {channel(30, "general")});
        local.listed({summary(doc.id.value, "roles"), summary(3, "other", Role::Owner)});
        local.received(doc);
        local.received(other);
        local.select_server(doc.id);

        // Switching server inside invitesChanged during create_invite cancels the unsent POST.
        on_invites = [&] { local.select_server(handlers::ServerId{3}); };
        local.server_invites().create();
        EXPECT_TRUE(api.asked<handlers::ServersInvitesCreateConfigured>().empty());
        EXPECT_FALSE(local.server_invites().pending());

        // Switching server inside invitesChanged during upload_invite_cover / update_invite_appearance cancels the request.
        local.select_server(doc.id);
        on_invites = [&] { local.select_server(handlers::ServerId{3}); };
        local.server_invites().upload_cover("aB3dE6gH", "pngdata", "image/png");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesUploadCover>().empty());

        local.select_server(doc.id);
        on_invites = [&] { local.end(); };
        local.server_invites().update_appearance("aB3dE6gH", "hi", "#112233");
        EXPECT_TRUE(api.asked<handlers::ServersInvitesUpdateAppearance>().empty());
        EXPECT_TRUE(local.ended());
    }

    TEST(Directory, InvitePreviewShowGuardsAgainstReentrantShowDuringReset) {
        test_support::FakeApi api;
        directory::InvitePreview* self = nullptr;
        bool once = true;
        directory::InvitePreview view(handlers::RestApi{api}, [&] {
            if (std::exchange(once, false))
                self->show(false, std::string("Second12"));
        });
        self = &view;
        view.show(false, std::string("First123"));
        EXPECT_EQ(view.code(), "Second12");
        ASSERT_EQ(api.asked<handlers::InvitesPreview>().size(), 1u);
        EXPECT_EQ(api.asked<handlers::InvitesPreview>().front().code, "Second12");
    }

    TEST(Directory, ResumeRequeuesRemainingInviteCardsIfPausedDuringReplay) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        Directory* owner = nullptr;
        bool pause = false;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .invite_cards =
                                [&] {
                                    if (std::exchange(pause, false))
                                        owner->pause();
                                },
                        });
        owner = &local;
        local.load_invite_card("First123");
        local.load_invite_card("Second12");
        local.pause();
        api.forget();

        pause = true;
        local.resume();
        EXPECT_FALSE(pause);
        EXPECT_TRUE(api.asked<handlers::InvitesPreview>().empty());

        // Subsequent resume replays both cards cleanly.
        local.resume();
        EXPECT_EQ(api.asked<handlers::InvitesPreview>().size(), 2u);
    }

    TEST(Directory, ServerInvitesLoadSurvivesReentrantEndDuringCreatorOffer) {
        test_support::FakeApi api;
        Directory* owner = nullptr;
        bool stop = false;
        directory::UserCache users{handlers::RestApi{api}, [&](handlers::UserId) {
                                       if (std::exchange(stop, false))
                                           owner->end();
                                   }};
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                        });
        owner = &local;
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::ManageInvites};
        local.listed({summary(doc.id.value, "roles")});
        local.received(doc);
        local.select_server(doc.id);
        local.server_invites().load();
        const auto requests = api.asked<handlers::ServersInvitesListDetailed>();
        ASSERT_EQ(requests.size(), 1u);
        auto a = invite("First123", handlers::UserId{12});
        auto b = invite("Second12", handlers::UserId{13});
        a.creator = user(12, "bob");
        b.creator = user(13, "tom");
        stop = true;
        api.answer(requests.front(), collection({a, b}));
        EXPECT_TRUE(local.ended());
        EXPECT_FALSE(users.find(handlers::UserId{13}));
    }

    TEST(Directory, ReentrantResumeDuringPauseDoesNotStrandPendingInviteCard) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        Directory* owner = nullptr;
        bool resume_now = false;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .invites =
                                [&] {
                                    if (std::exchange(resume_now, false))
                                        owner->resume();
                                },
                        });
        owner = &local;
        local.load_invite_card("CardA123");
        ASSERT_EQ(api.asked<handlers::InvitesPreview>().size(), 1u);

        // Re-entering resume() from invites_.reset() inside pause() must replay CardA123
        // and leave it live rather than letting outer pause() re-cancel it.
        resume_now = true;
        local.pause();
        EXPECT_FALSE(resume_now);
        ASSERT_EQ(api.asked<handlers::InvitesPreview>().size(), 2u);
        api.answer(handlers::InvitesPreview{.code = "CardA123"}, invite_preview("Old"));
        EXPECT_EQ(local.invite_card("CardA123")->state, directory::InviteCards::State::Loading);
        api.answer(handlers::InvitesPreview{.code = "CardA123"}, invite_preview("Live"));
        ASSERT_NE(local.invite_card("CardA123"), nullptr);
        EXPECT_EQ(local.invite_card("CardA123")->state, directory::InviteCards::State::Ready);
        EXPECT_EQ(local.invite_card("CardA123")->preview->server_name, "Live");
    }

    TEST(Directory, InviteDeletionAppliesLocallyBeforeCardRefreshAndOwnsBorrowedCode) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        Directory* owner = nullptr;
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::CreateInvite, handlers::Permission::ManageInvites};
        bool revoke_manage = false;
        bool load_on_card = false;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .invites =
                                [&] {
                                    if (std::exchange(revoke_manage, false)) {
                                        // Revoke ManageInvites (clears all_.items while user still owns the invite).
                                        doc.permissions = std::vector{handlers::Permission::CreateInvite};
                                        ++doc.version;
                                        owner->received(doc);
                                    }
                                },
                            .invite_cards =
                                [&] {
                                    if (std::exchange(load_on_card, false))
                                        owner->server_invites().load();
                                },
                        });
        owner = &local;
        local.listed({summary(doc.id.value, "roles")});
        local.received(doc);
        local.select_server(doc.id);

        local.server_invites().load_own();
        local.server_invites().load();
        api.answer(handlers::ServersInvitesOwnDetailed{.server_id = doc.id}, collection({invite("OwnCode1")}));
        api.answer(handlers::ServersInvitesListDetailed{.server_id = doc.id}, collection({invite("OwnCode1")}));

        // Seed card as Unavailable so appearance_changed triggers a loading notification.
        local.load_invite_card("OwnCode1");
        api.fail(handlers::InvitesPreview{.code = "OwnCode1"}, 500);

        // Pass a borrowed string_view pointing into all_invites().items while invitesChanged clears all_.items.
        ASSERT_EQ(local.server_invites().all_invites().items.size(), 1u);
        const std::string_view borrowed = local.server_invites().all_invites().items.front().code;
        revoke_manage = true;
        local.server_invites().remove(borrowed);
        const auto deletes = api.asked<handlers::ServersInvitesDelete>();
        ASSERT_EQ(deletes.size(), 1u);
        EXPECT_EQ(deletes.front().code, "OwnCode1");

        // Restore ManageInvites so load_invites() inside invite_cards callback increments asked_.
        doc.permissions = std::vector{handlers::Permission::CreateInvite, handlers::Permission::ManageInvites};
        ++doc.version;
        local.received(doc);
        load_on_card = true;
        api.done(deletes.front());
        EXPECT_TRUE(local.server_invites().own_invites().items.empty());
        EXPECT_TRUE(local.server_invites().all_invites().items.empty());
        EXPECT_TRUE(local.server_invites().created_code().empty());
    }

    TEST(Directory, ResumeDoesNotOverwriteNewerLiveInvitePreview) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        Directory* owner = nullptr;
        bool open_b = false;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels =
                                [&] {
                                    if (std::exchange(open_b, false))
                                        owner->preview_invite("Second12");
                                },
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                        });
        owner = &local;
        local.pause();
        local.preview_invite("First123");
        open_b = true;
        local.resume();
        EXPECT_EQ(local.invite_preview_code(), "Second12");
        ASSERT_EQ(api.asked<handlers::InvitesPreview>().size(), 1u);
        EXPECT_EQ(api.asked<handlers::InvitesPreview>().front().code, "Second12");
    }

    TEST(Directory, ReentrantResumeDuringPauseStillCancelsChannelDeletionAndInvitePreview) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        Directory* owner = nullptr;
        bool resume_on_invites = false;
        int preview_notifications = 0;
        int channel_delete_notifications = 0;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .invites =
                                [&] {
                                    if (std::exchange(resume_on_invites, false))
                                        owner->resume();
                                },
                            .channel_deletion = [&] { ++channel_delete_notifications; },
                            .invite_preview = [&] { ++preview_notifications; },
                        });
        owner = &local;
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::ManageChannels};
        doc.channels.push_back(channel(101, "general", handlers::ChannelKind::Text));
        doc.channels.push_back(channel(102, "temp", handlers::ChannelKind::Text));
        local.listed({summary(doc.id.value, "ops")});
        local.received(doc);
        local.select_server(doc.id);

        local.delete_channel(handlers::ChannelId{102});
        ASSERT_TRUE(local.channel_deleting());
        const auto old_delete = api.asked<handlers::ServersChannelsDelete>();
        ASSERT_EQ(old_delete.size(), 1u);

        local.preview_invite("Prev1234");
        ASSERT_TRUE(local.invite_preview_loading());
        const auto old_preview = api.asked<handlers::InvitesPreview>();
        ASSERT_EQ(old_preview.size(), 1u);

        const int preview_before_pause = preview_notifications;
        const int delete_before_pause = channel_delete_notifications;
        resume_on_invites = true;
        local.pause();
        EXPECT_FALSE(local.channel_deleting());
        EXPECT_FALSE(local.invite_preview_loading());
        EXPECT_GT(preview_notifications, preview_before_pause);
        EXPECT_GT(channel_delete_notifications, delete_before_pause);

        // Stale pre-pause responses must be discarded even though pause was reentrantly resumed.
        api.answer(old_preview.front(), invite_preview("ops"));
        EXPECT_FALSE(local.invite_preview().has_value());
        api.done(old_delete.front());
        EXPECT_FALSE(local.channel_deleting());

        // Subsequent channel deletion must not be blocked once live authority is restored.
        local.listed({summary(doc.id.value, "ops")});
        local.received(doc);
        local.delete_channel(handlers::ChannelId{102});
        EXPECT_TRUE(local.channel_deleting());
        EXPECT_EQ(api.asked<handlers::ServersChannelsDelete>().size(), 1u);
    }

    TEST(Directory, ReentrantEndFromListenersIsIdempotentAndInvalidatesChildrenFirst) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        Directory* owner = nullptr;
        int invites_calls = 0;
        int preview_calls = 0;
        int delete_calls = 0;
        int voice_region_calls = 0;
        bool saw_preview_cleared_on_voice_regions = false;
        bool saw_cards_cleared_on_voice_regions = false;
        bool ending = false;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .invites =
                                [&] {
                                    if (!ending)
                                        return;
                                    ++invites_calls;
                                    owner->end();
                                },
                            .channel_deletion =
                                [&] {
                                    if (!ending)
                                        return;
                                    ++delete_calls;
                                    owner->end();
                                },
                            .invite_preview =
                                [&] {
                                    if (!ending)
                                        return;
                                    ++preview_calls;
                                    owner->end();
                                },
                            .voice_regions =
                                [&] {
                                    if (!ending)
                                        return;
                                    ++voice_region_calls;
                                    saw_preview_cleared_on_voice_regions = !owner->invite_preview_loading();
                                    saw_cards_cleared_on_voice_regions = owner->invite_card("Card9999") == nullptr;
                                    owner->end();
                                },
                        });
        owner = &local;
        local.load_voice_regions();
        local.preview_invite("Prev9999");
        local.load_invite_card("Card9999");
        ASSERT_TRUE(local.invite_preview_loading());
        ASSERT_NE(local.invite_card("Card9999"), nullptr);

        ending = true;
        local.end();
        EXPECT_TRUE(local.ended());
        EXPECT_EQ(voice_region_calls, 1);
        EXPECT_EQ(invites_calls, 1);
        EXPECT_EQ(preview_calls, 1);
        EXPECT_EQ(delete_calls, 1);
        EXPECT_TRUE(saw_preview_cleared_on_voice_regions);
        EXPECT_TRUE(saw_cards_cleared_on_voice_regions);

        // Repeated end() is a complete no-op.
        local.end();
        EXPECT_EQ(invites_calls, 1);
        EXPECT_EQ(preview_calls, 1);
        EXPECT_EQ(delete_calls, 1);
    }

    TEST(Directory, InviteDeletionInvalidatesOlderOwnReadWhenCardRefreshStartsLoadInvites) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        auto doc = role_server();
        doc.permissions = std::vector{handlers::Permission::CreateInvite, handlers::Permission::ManageInvites};
        Directory* owner = nullptr;
        bool load_on_card = false;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .invite_cards =
                                [&] {
                                    if (std::exchange(load_on_card, false))
                                        owner->server_invites().load();
                                },
                        });
        owner = &local;
        local.listed({summary(doc.id.value, "roles")});
        local.received(doc);
        local.select_server(doc.id);

        // Seed own and all invites with OwnCode1, plus an Unavailable card so appearance_changed fires invite_cards.
        local.server_invites().load_own();
        local.server_invites().load();
        api.answer(handlers::ServersInvitesOwnDetailed{.server_id = doc.id}, collection({invite("OwnCode1")}));
        api.answer(handlers::ServersInvitesListDetailed{.server_id = doc.id}, collection({invite("OwnCode1")}));
        local.load_invite_card("OwnCode1");
        api.fail(handlers::InvitesPreview{.code = "OwnCode1"}, 500);

        // Start a pre-mutation own-invites GET that will finish AFTER deletion.
        local.server_invites().load_own();
        const auto old_own = api.asked<handlers::ServersInvitesOwnDetailed>();
        ASSERT_EQ(old_own.size(), 1u);

        // Delete OwnCode1; card refresh listener synchronously calls load_invites() (bumping asked_).
        local.server_invites().remove("OwnCode1");
        const auto deletes = api.asked<handlers::ServersInvitesDelete>();
        ASSERT_EQ(deletes.size(), 1u);
        load_on_card = true;
        api.done(deletes.front());

        // Own collection must be cleared locally AND a fresh own-invites GET must have been queued.
        EXPECT_TRUE(local.server_invites().own_invites().items.empty());
        const auto own_requests = api.asked<handlers::ServersInvitesOwnDetailed>();
        ASSERT_EQ(own_requests.size(), 2u);

        // Completing the older pre-mutation own-invites GET must NOT resurrect OwnCode1.
        api.answer(old_own.front(), collection({invite("OwnCode1")}));
        EXPECT_TRUE(local.server_invites().own_invites().items.empty());

        // Completing the newer post-mutation own-invites GET settles cleanly.
        api.answer(own_requests.back(), collection({}));
        EXPECT_TRUE(local.server_invites().own_invites().items.empty());
        EXPECT_FALSE(local.server_invites().own_loading());
    }

    TEST(Directory, ReentrantTakeAndCachedSelectionPreserveExactFinalSubscription) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        std::vector<std::optional<handlers::ServerId>> subscribed;
        Directory* owner = nullptr;
        bool switch_on_load = false;
        bool select_channel_on_selection = false;
        Directory local(
            kSelf,
            handlers::RestApi{api},
            users,
            {
                .servers = [] {},
                .channels = [] {},
                .selection =
                    [&](bool server_changed) {
                        if (server_changed && std::exchange(select_channel_on_selection, false))
                            owner->select_channel(handlers::ChannelId{10});
                    },
                .users = [] {},
                .notice = [](Directory::Problem) {},
                .subscribe = [&](std::optional<handlers::ServerId> server) { subscribed.push_back(server); },
                .server_loaded =
                    [&] {
                        if (std::exchange(switch_on_load, false))
                            owner->select_server(handlers::ServerId{3});
                    },
            });
        owner = &local;

        // 1) Restored server A receives live take(A); listener synchronously switches to server B.
        const auto doc_a = server(2, "alpha", Role::Member, {channel(10, "voice")});
        const auto doc_b = server(3, "beta", Role::Member, {channel(20, "voice")});
        local.restore_servers({summary(2, "alpha"), summary(3, "beta")});
        local.restore_server(doc_a);
        local.select_server(doc_a.id);
        local.received(doc_b);
        ASSERT_TRUE(local.restored());
        subscribed.clear();
        switch_on_load = true;
        local.received(doc_a);
        EXPECT_FALSE(switch_on_load);
        EXPECT_EQ(local.selection().server, doc_b.id);
        ASSERT_EQ(subscribed.size(), 1u);
        EXPECT_EQ(subscribed.back(), doc_b.id);

        // 2) Legitimate same-server channel selection during cached selection still subscribes to A.
        subscribed.clear();
        select_channel_on_selection = true;
        local.select_server(doc_a.id);
        EXPECT_EQ(local.selection().server, doc_a.id);
        EXPECT_EQ(local.selection().channel, handlers::ChannelId{10});
        ASSERT_EQ(subscribed.size(), 1u);
        EXPECT_EQ(subscribed.back(), doc_a.id);
    }

    TEST_F(DirectoryTest, ObsoleteRoleWriteFailureDoesNotClobberCurrentServer) {
        auto doc_a = role_server();
        auto doc_b = role_server();
        doc_b.id = handlers::ServerId{3};
        doc_b.name = "beta";
        for (auto& role : *doc_b.roles) role.server_id = doc_b.id;

        dir.listed({summary(doc_a.id.value, doc_a.name), summary(doc_b.id.value, doc_b.name)});
        dir.received(doc_a);
        dir.received(doc_b);
        dir.select_server(doc_a.id);

        dir.update_role(handlers::RoleId{101}, {.name = "renamed"});
        const auto edits = api.asked<handlers::ServersRolesPatch>();
        ASSERT_EQ(edits.size(), 1u);
        EXPECT_TRUE(dir.role_pending());

        dir.select_server(doc_b.id);
        EXPECT_FALSE(dir.role_pending());
        EXPECT_FALSE(dir.role_problem());
        problems.clear();

        // Delayed failure from server A must neither install role_problem_ on B nor emit a notice.
        api.fail(edits.front(), 403);
        EXPECT_EQ(dir.selection().server, doc_b.id);
        EXPECT_FALSE(dir.role_pending());
        EXPECT_FALSE(dir.role_problem());
        EXPECT_TRUE(problems.empty());
        EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());

        // Server B can start and complete its own role edit cleanly.
        dir.update_role(handlers::RoleId{101}, {.name = "beta-edit"});
        const auto beta_edits = api.asked<handlers::ServersRolesPatch>();
        ASSERT_EQ(beta_edits.size(), 1u);
        EXPECT_EQ(beta_edits.front().server_id, doc_b.id);
        EXPECT_TRUE(dir.role_pending());
    }

    TEST_F(DirectoryTest, ImmediateUserSearchInvalidationClearsResultsAndDropsStaleReply) {
        dir.listed({summary(2, "a", Role::Owner)});
        open(handlers::ServerId{2}, server(2, "a", Role::Owner, {}, {}));

        dir.search_users("al");
        const auto first = handlers::UsersList{.body = {.ids = std::nullopt, .query = "al", .limit = 50}};
        ASSERT_EQ(api.asked<handlers::UsersList>(), std::vector{first});
        api.answer(first, std::vector{user(6, "alice")});
        ASSERT_EQ(dir.invitable().size(), 1u);
        EXPECT_TRUE(dir.searched());

        // Start a second search, then immediately cancel before it completes.
        dir.search_users("bo");
        const auto second = handlers::UsersList{.body = {.ids = std::nullopt, .query = "bo", .limit = 50}};
        ASSERT_EQ(api.asked<handlers::UsersList>(), std::vector{second});
        EXPECT_TRUE(dir.cancel_user_search());
        EXPECT_TRUE(dir.invitable().empty());
        EXPECT_FALSE(dir.searched());

        // Stale reply for "bo" arrives after invalidation and must be dropped.
        api.answer(second, std::vector{user(7, "bob")});
        EXPECT_TRUE(dir.invitable().empty());
        EXPECT_FALSE(dir.searched());
    }

    TEST(Directory, ConfiguredInviteParsingValidatesAndNormalizesInputs) {
        EXPECT_EQ(driscord::directory::parse_invite_lifetime("30m"), handlers::InviteCreateOptionsLifetime::V30m);
        EXPECT_EQ(driscord::directory::parse_invite_lifetime("never"), handlers::InviteCreateOptionsLifetime::Never);
        EXPECT_FALSE(driscord::directory::parse_invite_lifetime("bogus").has_value());

        const auto unlimited = driscord::directory::normalize_invite_max_uses("");
        ASSERT_TRUE(unlimited.has_value());
        EXPECT_FALSE(unlimited->has_value());
        const auto stripped = driscord::directory::normalize_invite_max_uses("0042");
        ASSERT_TRUE(stripped.has_value());
        EXPECT_EQ(*stripped, "42");
        EXPECT_FALSE(driscord::directory::normalize_invite_max_uses("000").has_value());
        EXPECT_FALSE(driscord::directory::normalize_invite_max_uses("12a").has_value());

        const auto parsed = driscord::directory::parse_configured_invite(
            "7d",
            "007",
            handlers::ChannelId{10},
            "welcome",
            "#aabbcc",
            {.appearance_effect = driscord::api::Nullable<std::string>{"sparkle"}});
        ASSERT_TRUE(parsed.has_value());
        EXPECT_EQ(parsed->lifetime, handlers::InviteCreateOptionsLifetime::V7d);
        ASSERT_TRUE(parsed->max_uses.has_value());
        EXPECT_EQ(parsed->max_uses->as_optional(), std::optional<std::string>{"7"});
        ASSERT_TRUE(parsed->target_channel_id.has_value());
        EXPECT_EQ(parsed->target_channel_id->as_optional(),
                  std::optional<handlers::ChannelId>{handlers::ChannelId{10}});
        EXPECT_EQ(parsed->greeting, "welcome");
        EXPECT_EQ(parsed->appearance_accent, "#AABBCC");
        EXPECT_FALSE(
            driscord::directory::parse_configured_invite("7d", "5", handlers::ChannelId{0}, "", "", {}).has_value());
    }

    TEST(Directory, ChannelOverwriteCompletionNotifiesExplicitlyAcrossSuccessFailureAndCancellation) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        std::vector<std::pair<std::uint64_t, bool>> finished;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .channel_overwrite_finished =
                                [&](std::uint64_t request, bool applied) { finished.emplace_back(request, applied); },
                        });
        auto doc = role_server();
        doc.channels[0].permissions->push_back(handlers::Permission::ManageChannels);
        local.listed({summary(doc.id.value, doc.name)});
        local.received(doc);
        local.select_server(doc.id);

        const handlers::ChannelId channel_id{10};
        local.load_channel_overwrites(channel_id);
        api.answer(handlers::ServersChannelsOverwritesList{.server_id = doc.id, .channel_id = channel_id}, {});

        const auto req1 = local.set_channel_overwrite(channel_id, handlers::RoleId{101}, {});
        ASSERT_GT(req1, 0u);
        EXPECT_TRUE(local.role_pending());
        ++doc.version;
        api.answer(api.asked<handlers::ServersChannelsRoleOverwritesPut>().front(), doc);
        EXPECT_TRUE(finished.empty());
        EXPECT_TRUE(local.role_pending());
        api.answer(api.asked<handlers::ServersChannelsOverwritesList>().front(), {});
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished[0], (std::pair{req1, true}));
        EXPECT_FALSE(local.role_pending());

        // Switching servers cancels an in-flight overwrite explicitly.
        const auto req2 = local.delete_channel_overwrite(channel_id, handlers::RoleId{101});
        ASSERT_GT(req2, req1);
        local.select_server(std::nullopt);
        ASSERT_EQ(finished.size(), 2u);
        EXPECT_EQ(finished[1], (std::pair{req2, false}));
        EXPECT_FALSE(local.role_pending());
    }

    TEST(Directory, ListedClearingOverwriteChannelFinishesPendingOverwriteAndUnlocksRoles) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        std::vector<std::pair<std::uint64_t, bool>> finished;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .channel_overwrite_finished =
                                [&](std::uint64_t request, bool applied) { finished.emplace_back(request, applied); },
                        });
        auto doc = role_server();
        doc.channels[0].permissions->push_back(handlers::Permission::ManageChannels);
        local.listed({summary_of(doc)});
        local.received(doc);
        local.select_server(doc.id);

        const handlers::ChannelId channel_id{10};
        local.load_channel_overwrites(channel_id);
        api.answer(handlers::ServersChannelsOverwritesList{.server_id = doc.id, .channel_id = channel_id}, {});

        const auto req = local.set_channel_overwrite(channel_id, handlers::RoleId{101}, {});
        ASSERT_GT(req, 0u);
        ++doc.version;
        api.answer(api.asked<handlers::ServersChannelsRoleOverwritesPut>().front(), doc);
        ASSERT_TRUE(local.role_pending());
        ASSERT_TRUE(finished.empty());
        const auto stale_reload = api.asked<handlers::ServersChannelsOverwritesList>();
        ASSERT_EQ(stale_reload.size(), 1u);

        // Server summary advances version and changes permissions, so listed() drops document_ and overwrite_channel_.
        auto updated = summary_of(doc);
        ++updated.version;
        updated.permissions = std::vector{handlers::Permission::ViewChannel};
        local.listed({updated});

        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished[0], (std::pair{req, false}));
        EXPECT_FALSE(local.role_pending());
        EXPECT_FALSE(local.overwrite_channel().has_value());

        // Stale overwrite reload reply arriving afterward must be ignored.
        api.answer(stale_reload.front(), {});
        EXPECT_EQ(finished.size(), 1u);
        EXPECT_FALSE(local.role_pending());
    }

    TEST(Directory, ReentrantOverwriteCompletionAndRoleNotificationStaySafe) {
        const handlers::ChannelId ch10{10};
        const handlers::ChannelId ch11{11};

        auto make_pair = [] {
            auto doc_a = role_server();
            doc_a.channels[0].permissions->push_back(handlers::Permission::ManageChannels);
            doc_a.channels[1].permissions->push_back(handlers::Permission::ManageChannels);
            auto doc_b = doc_a;
            doc_b.id = handlers::ServerId{3};
            doc_b.name = "beta";
            for (auto& role : *doc_b.roles) role.server_id = doc_b.id;
            auto doc_c = doc_a;
            doc_c.id = handlers::ServerId{4};
            doc_c.name = "gamma";
            for (auto& role : *doc_c.roles) role.server_id = doc_c.id;
            return std::tuple{doc_a, doc_b, doc_c};
        };

        // 1) Reentrant channel_overwrite_finished during load_channel_overwrites() switches server safely.
        {
            test_support::FakeApi api;
            directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
            auto [doc_a, doc_b, doc_c] = make_pair();
            Directory* owner = nullptr;
            std::vector<std::pair<std::uint64_t, bool>> finished;
            bool switch_on_finish = false;
            Directory local(kSelf,
                            handlers::RestApi{api},
                            users,
                            {
                                .servers = [] {},
                                .channels = [] {},
                                .selection = [](bool) {},
                                .users = [] {},
                                .notice = [](Directory::Problem) {},
                                .subscribe = [](auto) {},
                                .channel_overwrite_finished =
                                    [&](std::uint64_t req, bool applied) {
                                        finished.emplace_back(req, applied);
                                        if (std::exchange(switch_on_finish, false))
                                            owner->select_server(doc_b.id);
                                    },
                            });
            owner = &local;
            local.listed({summary_of(doc_a), summary_of(doc_b)});
            local.received(doc_a);
            local.received(doc_b);
            local.select_server(doc_a.id);
            local.load_channel_overwrites(ch10);
            api.answer(api.asked<handlers::ServersChannelsOverwritesList>().front(), {});

            const auto req = local.set_channel_overwrite(ch10, handlers::RoleId{101}, {});
            ASSERT_GT(req, 0u);
            switch_on_finish = true;
            local.load_channel_overwrites(ch11);
            EXPECT_FALSE(switch_on_finish);
            EXPECT_EQ(local.selection().server, doc_b.id);
            ASSERT_EQ(finished.size(), 1u);
            EXPECT_EQ(finished[0], (std::pair{req, false}));
            EXPECT_TRUE(api.asked<handlers::ServersChannelsOverwritesList>().empty());
        }

        // 2) Reentrant channel_overwrite_finished during write_roles() failure switches server cleanly.
        {
            test_support::FakeApi api;
            directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
            auto [doc_a, doc_b, doc_c] = make_pair();
            Directory* owner = nullptr;
            std::vector<Directory::Problem> notices;
            std::vector<std::pair<std::uint64_t, bool>> finished;
            bool switch_on_finish = false;
            Directory local(kSelf,
                            handlers::RestApi{api},
                            users,
                            {
                                .servers = [] {},
                                .channels = [] {},
                                .selection = [](bool) {},
                                .users = [] {},
                                .notice = [&](Directory::Problem problem) { notices.push_back(problem); },
                                .subscribe = [](auto) {},
                                .channel_overwrite_finished =
                                    [&](std::uint64_t req, bool applied) {
                                        finished.emplace_back(req, applied);
                                        if (std::exchange(switch_on_finish, false))
                                            owner->select_server(doc_b.id);
                                    },
                            });
            owner = &local;
            local.listed({summary_of(doc_a), summary_of(doc_b)});
            local.received(doc_a);
            local.received(doc_b);
            local.select_server(doc_a.id);
            local.load_channel_overwrites(ch10);
            api.answer(api.asked<handlers::ServersChannelsOverwritesList>().front(), {});

            const auto req = local.set_channel_overwrite(ch10, handlers::RoleId{101}, {});
            ASSERT_GT(req, 0u);
            const auto puts = api.asked<handlers::ServersChannelsRoleOverwritesPut>();
            ASSERT_EQ(puts.size(), 1u);
            switch_on_finish = true;
            api.fail(puts.front(), 403);
            EXPECT_FALSE(switch_on_finish);
            EXPECT_EQ(local.selection().server, doc_b.id);
            EXPECT_FALSE(local.role_problem().has_value());
            EXPECT_FALSE(local.role_pending());
            EXPECT_TRUE(notices.empty());
            EXPECT_TRUE(api.asked<handlers::ServersGet>().empty());
            ASSERT_EQ(finished.size(), 1u);
            EXPECT_EQ(finished[0], (std::pair{req, false}));
        }

        // 3) Reentrant channel_overwrite_finished during select() redirects to server C without subscribing B.
        {
            test_support::FakeApi api;
            directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
            auto [doc_a, doc_b, doc_c] = make_pair();
            Directory* owner = nullptr;
            std::vector<std::optional<handlers::ServerId>> subscribed;
            bool switch_to_c = false;
            Directory local(kSelf,
                            handlers::RestApi{api},
                            users,
                            {
                                .servers = [] {},
                                .channels = [] {},
                                .selection = [](bool) {},
                                .users = [] {},
                                .notice = [](Directory::Problem) {},
                                .subscribe = [&](std::optional<handlers::ServerId> id) { subscribed.push_back(id); },
                                .channel_overwrite_finished =
                                    [&](std::uint64_t, bool) {
                                        if (std::exchange(switch_to_c, false))
                                            owner->select_server(doc_c.id);
                                    },
                            });
            owner = &local;
            local.listed({summary_of(doc_a), summary_of(doc_b), summary_of(doc_c)});
            local.received(doc_a);
            local.received(doc_b);
            local.received(doc_c);
            local.select_server(doc_a.id);
            local.load_channel_overwrites(ch10);
            api.answer(api.asked<handlers::ServersChannelsOverwritesList>().front(), {});
            ASSERT_GT(local.set_channel_overwrite(ch10, handlers::RoleId{101}, {}), 0u);

            subscribed.clear();
            switch_to_c = true;
            local.select_server(doc_b.id);
            EXPECT_FALSE(switch_to_c);
            EXPECT_EQ(local.selection().server, doc_c.id);
            ASSERT_EQ(subscribed.size(), 1u);
            EXPECT_EQ(subscribed.back(), doc_c.id);
        }

        // 4) Reentrant notify_roles() cancelling pending_overwrite_ before REST send aborts cleanly and returns 0.
        {
            test_support::FakeApi api;
            directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
            auto [doc_a, doc_b, doc_c] = make_pair();
            Directory* owner = nullptr;
            std::vector<std::pair<std::uint64_t, bool>> finished;
            bool cancel_on_roles = false;
            Directory local(kSelf,
                            handlers::RestApi{api},
                            users,
                            {
                                .servers = [] {},
                                .channels = [] {},
                                .selection = [](bool) {},
                                .users = [] {},
                                .notice = [](Directory::Problem) {},
                                .subscribe = [](auto) {},
                                .roles =
                                    [&] {
                                        if (std::exchange(cancel_on_roles, false))
                                            owner->select_channel(ch11);
                                    },
                                .channel_overwrite_finished =
                                    [&](std::uint64_t req, bool applied) { finished.emplace_back(req, applied); },
                            });
            owner = &local;
            local.listed({summary_of(doc_a)});
            local.received(doc_a);
            local.select_server(doc_a.id);
            local.load_channel_overwrites(ch10);
            api.answer(api.asked<handlers::ServersChannelsOverwritesList>().front(), {});

            cancel_on_roles = true;
            const auto req = local.set_channel_overwrite(ch10, handlers::RoleId{101}, {});
            EXPECT_EQ(req, 0u);
            EXPECT_FALSE(cancel_on_roles);
            EXPECT_FALSE(local.role_pending());
            EXPECT_TRUE(api.asked<handlers::ServersChannelsRoleOverwritesPut>().empty());
            ASSERT_EQ(finished.size(), 1u);
            EXPECT_FALSE(finished[0].second);
        }
    }

    TEST(Directory, ChannelOverwritePutFailureReloadFailureAndPermissionLossFinishExplicitly) {
        test_support::FakeApi api;
        directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
        std::vector<std::pair<std::uint64_t, bool>> finished;
        Directory local(kSelf,
                        handlers::RestApi{api},
                        users,
                        {
                            .servers = [] {},
                            .channels = [] {},
                            .selection = [](bool) {},
                            .users = [] {},
                            .notice = [](Directory::Problem) {},
                            .subscribe = [](auto) {},
                            .channel_overwrite_finished =
                                [&](std::uint64_t request, bool applied) { finished.emplace_back(request, applied); },
                        });
        auto doc = role_server();
        doc.channels[0].permissions->push_back(handlers::Permission::ManageChannels);
        local.listed({summary_of(doc)});
        local.received(doc);
        local.select_server(doc.id);

        const handlers::ChannelId channel_id{10};
        local.load_channel_overwrites(channel_id);
        api.answer(api.asked<handlers::ServersChannelsOverwritesList>().front(), {});

        // 1) Overwrite PUT failure (500).
        const auto req_put_fail = local.set_channel_overwrite(channel_id, handlers::RoleId{101}, {});
        ASSERT_GT(req_put_fail, 0u);
        api.fail(api.asked<handlers::ServersChannelsRoleOverwritesPut>().front(), 500);
        ASSERT_EQ(finished.size(), 1u);
        EXPECT_EQ(finished.back(), (std::pair{req_put_fail, false}));
        EXPECT_FALSE(local.role_pending());
        EXPECT_EQ(local.role_problem(), Directory::Problem::RoleChangeFailed);

        // 2) Overwrite reload GET failure (403) after PUT success.
        const auto req_reload_fail = local.set_channel_overwrite(channel_id, handlers::RoleId{101}, {});
        ASSERT_GT(req_reload_fail, req_put_fail);
        ++doc.version;
        api.answer(api.asked<handlers::ServersChannelsRoleOverwritesPut>().front(), doc);
        EXPECT_TRUE(local.role_pending());
        api.fail(api.asked<handlers::ServersChannelsOverwritesList>().front(), 403);
        ASSERT_EQ(finished.size(), 2u);
        EXPECT_EQ(finished.back(), (std::pair{req_reload_fail, false}));
        EXPECT_FALSE(local.role_pending());
        EXPECT_EQ(local.role_problem(), Directory::Problem::RolesDenied);
        ASSERT_EQ(api.asked<handlers::ServersGet>().size(), 1u);
        ++doc.version;
        api.answer(api.asked<handlers::ServersGet>().front(), doc);

        // 3) Permission loss mid-overwrite (gateway doc revokes ManageChannels before PUT reply arrives).
        const auto req_perm_loss = local.set_channel_overwrite(channel_id, handlers::RoleId{101}, {});
        ASSERT_GT(req_perm_loss, req_reload_fail);
        const auto put_in_flight = api.asked<handlers::ServersChannelsRoleOverwritesPut>();
        ASSERT_EQ(put_in_flight.size(), 1u);
        auto revoked = doc;
        ++revoked.version;
        revoked.channels[0].permissions = std::vector{handlers::Permission::ViewChannel};
        local.received(revoked);
        ASSERT_EQ(finished.size(), 3u);
        EXPECT_EQ(finished.back(), (std::pair{req_perm_loss, false}));

        // When the in-flight PUT finishes afterward, it unlocks role_pending without re-emitting completion.
        ++revoked.version;
        api.answer(put_in_flight.front(), revoked);
        EXPECT_EQ(finished.size(), 3u);
        EXPECT_FALSE(local.role_pending());
    }

    TEST(Directory, ListedSynchronousServerSwitchDoesNotSubscribeObsoleteServer) {
        // 1) Switching servers synchronously inside listener_.servers() must not subscribe the previously restored A.
        {
            test_support::FakeApi api;
            directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
            std::vector<std::optional<handlers::ServerId>> subscribed;
            Directory* owner = nullptr;
            bool switch_on_servers = false;
            Directory local(kSelf,
                            handlers::RestApi{api},
                            users,
                            {
                                .servers =
                                    [&] {
                                        if (std::exchange(switch_on_servers, false))
                                            owner->select_server(handlers::ServerId{3});
                                    },
                                .channels = [] {},
                                .selection = [](bool) {},
                                .users = [] {},
                                .notice = [](Directory::Problem) {},
                                .subscribe = [&](std::optional<handlers::ServerId> id) { subscribed.push_back(id); },
                            });
            owner = &local;
            const auto doc_a = server(2, "alpha", Role::Member, {channel(10, "voice")});
            const auto doc_b = server(3, "beta", Role::Member, {channel(20, "voice")});
            local.restore_servers({summary_of(doc_a), summary_of(doc_b)});
            local.restore_server(doc_a);
            local.select_server(doc_a.id);
            local.received(doc_b);
            ASSERT_TRUE(local.restored());

            subscribed.clear();
            switch_on_servers = true;
            auto updated_b = summary_of(doc_b);
            updated_b.name = "beta-renamed";
            local.listed({summary_of(doc_a), updated_b});
            EXPECT_FALSE(switch_on_servers);
            EXPECT_EQ(local.selection().server, doc_b.id);
            ASSERT_EQ(subscribed.size(), 1u);
            EXPECT_EQ(subscribed.back(), doc_b.id);
        }

        // 2) Switching servers synchronously inside listener_.channels() during listed() must not subscribe A.
        {
            test_support::FakeApi api;
            directory::UserCache users{handlers::RestApi{api}, [](handlers::UserId) {}};
            std::vector<std::optional<handlers::ServerId>> subscribed;
            Directory* owner = nullptr;
            bool switch_on_channels = false;
            Directory local(kSelf,
                            handlers::RestApi{api},
                            users,
                            {
                                .servers = [] {},
                                .channels =
                                    [&] {
                                        if (std::exchange(switch_on_channels, false))
                                            owner->select_server(handlers::ServerId{3});
                                    },
                                .selection = [](bool) {},
                                .users = [] {},
                                .notice = [](Directory::Problem) {},
                                .subscribe = [&](std::optional<handlers::ServerId> id) { subscribed.push_back(id); },
                            });
            owner = &local;
            auto doc_a = server(2, "alpha", Role::Member, {channel(10, "voice")});
            const auto doc_b = server(3, "beta", Role::Member, {channel(20, "voice")});
            local.restore_servers({summary_of(doc_a), summary_of(doc_b)});
            local.restore_server(doc_a);
            local.select_server(doc_a.id);
            local.received(doc_b);

            auto newer_a = summary_of(doc_a);
            ++newer_a.version;
            subscribed.clear();
            switch_on_channels = true;
            local.listed({newer_a, summary_of(doc_b)});
            EXPECT_FALSE(switch_on_channels);
            EXPECT_EQ(local.selection().server, doc_b.id);
            ASSERT_EQ(subscribed.size(), 1u);
            EXPECT_EQ(subscribed.back(), doc_b.id);
        }
    }

} // namespace
