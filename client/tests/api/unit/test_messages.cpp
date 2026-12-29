#include "api/messages/messages.hpp"

#include "api/gen/operations.hpp"
#include "api/response.hpp"
#include "api_fixtures.hpp"
#include "fake_api.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

    using namespace driscord;
    using M = messages::Messages;
    using test_support::attachment;
    using test_support::channel_message;
    using test_support::direct_message;
    using Said = std::vector<std::string>;
    using Ids = std::vector<std::int64_t>;

    constexpr handlers::UserId kSelf{1};
    constexpr handlers::UserId kPeer{7};
    constexpr handlers::ServerId kServer{2};
    constexpr handlers::ChannelId kChannel{10};
    constexpr handlers::AttachmentId kFile{5};

    std::optional<handlers::MessageId> before_of(std::int64_t before) {
        return before > 0 ? std::optional(handlers::MessageId{before}) : std::nullopt;
    }

    handlers::ChannelMessagesList history(std::int64_t before = 0, handlers::ChannelId channel = kChannel) {
        return {.server_id = kServer,
                .channel_id = channel,
                .body = {.before = before_of(before), .limit = message_config::kPage}};
    }

    handlers::DmMessagesList direct_history(std::int64_t before = 0, handlers::UserId peer = kPeer) {
        return {.user_id = peer, .body = {.before = before_of(before), .limit = message_config::kPage}};
    }

    handlers::ChannelMessagesList thread_history(std::int64_t root, std::int64_t before = 0) {
        auto op = history(before);
        op.body.thread_root_id = handlers::MessageId{root};
        return op;
    }

    handlers::MessagePage page(std::initializer_list<std::int64_t> ids, bool has_more = false) {
        handlers::MessagePage page{.messages = {}, .has_more = has_more};
        for (const auto id : ids) page.messages.push_back(channel_message(id, kPeer.value, "m" + std::to_string(id)));
        return page;
    }

    handlers::MessagePage direct_page(std::initializer_list<std::int64_t> ids, bool has_more = false) {
        handlers::MessagePage page{.messages = {}, .has_more = has_more};
        for (const auto id : ids)
            page.messages.push_back(direct_message(id, kPeer.value, kSelf.value, "m" + std::to_string(id)));
        return page;
    }

    handlers::MessagePage
    thread_page(std::int64_t root, std::initializer_list<std::int64_t> ids, bool has_more = false) {
        auto replies = page(ids, has_more);
        for (auto& message : replies.messages) message.thread_root_id = handlers::MessageId{root};
        return replies;
    }

    handlers::MessageCreate body(std::string text, std::initializer_list<std::int64_t> attachments = {}) {
        handlers::MessageCreate body{.content = std::move(text), .attachment_ids = std::nullopt};
        for (const auto id : attachments) {
            if (!body.attachment_ids)
                body.attachment_ids.emplace();
            body.attachment_ids->push_back(handlers::AttachmentId{id});
        }
        return body;
    }

    handlers::ChannelMessagesCreate create(std::string text, std::initializer_list<std::int64_t> attachments = {}) {
        return {.server_id = kServer, .channel_id = kChannel, .body = body(std::move(text), attachments)};
    }

    handlers::DmMessagesCreate direct_create(std::string text) {
        return {.user_id = kPeer, .body = body(std::move(text))};
    }

    handlers::ChannelMessagesPatch patch(std::int64_t message, std::string text) {
        return {.server_id = kServer,
                .channel_id = kChannel,
                .message_id = handlers::MessageId{message},
                .body = {.content = std::move(text)}};
    }

    handlers::ChannelMessagesDelete erase(std::int64_t message) {
        return {.server_id = kServer, .channel_id = kChannel, .message_id = handlers::MessageId{message}};
    }

    handlers::Message system_message(std::int64_t id, std::int64_t member, handlers::MessageKind kind) {
        auto message = channel_message(id, member, "Bob");
        message.kind = kind;
        return message;
    }

    handlers::Message call_message(std::int64_t id,
                                   std::int64_t call_id,
                                   std::int64_t version,
                                   handlers::PrivateCallState state,
                                   std::string content) {
        auto message = channel_message(id, kPeer.value, std::move(content));
        message.kind = handlers::MessageKind::Call;
        message.call =
            handlers::CallHistory{.id = handlers::PrivateCallId{call_id}, .version = version, .state = state};
        return message;
    }

    handlers::Reaction reaction(std::string emoji, std::initializer_list<std::int64_t> users) {
        handlers::Reaction reaction{.emoji = std::move(emoji), .user_ids = {}};
        for (const auto user : users) reaction.user_ids.push_back(handlers::UserId{user});
        return reaction;
    }

    std::optional<std::vector<handlers::Reaction>> reactions(std::initializer_list<handlers::Reaction> held) {
        return std::vector<handlers::Reaction>(held);
    }

    handlers::ChannelMessageReactionPut put(std::int64_t message, std::string emoji) {
        return {.server_id = kServer,
                .channel_id = kChannel,
                .message_id = handlers::MessageId{message},
                .emoji = std::move(emoji)};
    }

    handlers::ChannelMessageReactionDelete take(std::int64_t message, std::string emoji) {
        return {.server_id = kServer,
                .channel_id = kChannel,
                .message_id = handlers::MessageId{message},
                .emoji = std::move(emoji)};
    }

    handlers::ChannelReadPut read_put(std::int64_t message) {
        return {.server_id = kServer, .channel_id = kChannel, .body = {.message_id = handlers::MessageId{message}}};
    }

    handlers::ChannelReadPut thread_read_put(std::int64_t root, std::int64_t message) {
        auto op = read_put(message);
        op.body.thread_root_id = handlers::MessageId{root};
        return op;
    }

    handlers::DmReadPut direct_read(std::int64_t message) {
        return {.user_id = kPeer, .body = {.message_id = handlers::MessageId{message}}};
    }

    handlers::AttachmentsCreate upload(std::string path, std::string name) {
        return {.file = {.name = std::move(name),
                         .bytes = {},
                         .mime_type = "application/octet-stream",
                         .field_name = "file",
                         .path = std::move(path)}};
    }

    handlers::UploadGif gif_upload(std::string name = "a.gif", bool animation = false) {
        handlers::UploadGif op;
        op.file = {.name = name,
                   .bytes = {},
                   .mime_type = animation ? "video/mp4" : "image/gif",
                   .field_name = {},
                   .path = "/tmp/" + name};
        return op;
    }

    handlers::ChannelAttachmentGet original(handlers::AttachmentId file = kFile) {
        return {.server_id = kServer, .channel_id = kChannel, .attachment_id = file};
    }

    handlers::ChannelAttachmentPreviewGet preview(handlers::AttachmentId file = kFile) {
        return {.server_id = kServer, .channel_id = kChannel, .attachment_id = file};
    }

    handlers::SavedGif saved(std::int64_t id, std::optional<std::int64_t> from = std::nullopt) {
        return {.id = handlers::GifId{id},
                .kind = handlers::SavedGifKind::Gif,
                .size = 100,
                .width = 20,
                .height = 10,
                .attachment_id = from ? std::optional(handlers::AttachmentId{*from}) : std::nullopt};
    }

    handlers::ChannelAttachmentGifCreate star(handlers::AttachmentId file = kFile) {
        return {.server_id = kServer, .channel_id = kChannel, .attachment_id = file};
    }

    handlers::ChannelRead channel_read(std::int64_t channel, std::int64_t last, std::int64_t read) {
        return {.channel_id = handlers::ChannelId{channel}, .last_message_id = last, .last_read_id = read};
    }

    handlers::ChannelRead thread_read(std::int64_t root, std::int64_t last, std::int64_t read) {
        auto mark = channel_read(kChannel.value, last, read);
        mark.thread_root_id = handlers::MessageId{root};
        return mark;
    }

    handlers::DirectConversation conversation(std::int64_t user, std::int64_t last, std::int64_t read) {
        return {.user_id = handlers::UserId{user}, .last_message_id = last, .last_read_id = read};
    }

    constexpr handlers::ConversationId kGroup{9};

    handlers::PrivateConversation group_conversation(std::int64_t version = 1) {
        handlers::PrivateConversation group;
        group.id = kGroup;
        group.user_ids = {kSelf, kPeer, handlers::UserId{8}};
        group.name = "Friends";
        group.last_message_id = 5;
        group.last_read_id = 2;
        group.version = version;
        return group;
    }

    handlers::Message group_message(std::int64_t id, handlers::UserId author = kPeer) {
        auto message = direct_message(id, author.value, kSelf.value, "group");
        message.recipient_id.reset();
        message.conversation_id = kGroup;
        return message;
    }

    handlers::ConversationMessagesHistory group_history() {
        return {.conversation_id = kGroup, .body = {.limit = message_config::kPage}};
    }

    M::Listener listener(Said& said, Ids& incoming) {
        return {
            .conversation = [&said] { said.push_back("conversation"); },
            .composer = [&said] { said.push_back("composer"); },
            .sent = [&said] { said.push_back("sent"); },
            .queued = {},
            .send_failed = {},
            .directs = [&said] { said.push_back("directs"); },
            .reads = [&said] { said.push_back("reads"); },
            .blocks = [&said] { said.push_back("blocks"); },
            .file =
                [&said](handlers::AttachmentId file, bool preview) {
                    said.push_back("file " + std::to_string(file.value) + (preview ? "p" : "o"));
                },
            .gifs = [&said] { said.push_back("gifs"); },
            .gif_file =
                [&said](handlers::GifId gif, bool preview) {
                    said.push_back("gif " + std::to_string(gif.value) + (preview ? "p" : "o"));
                },
            .gif_upload = [&said] { said.push_back("gif upload"); },
            .notice = [&said](M::Problem problem) { said.push_back(std::string("notice ") + to_string(problem)); },
            .incoming = [&incoming](const handlers::Message& message) { incoming.push_back(message.id.value); },
            .discovery = {},
            .typing = {},
            .jumped = {},
            .group_opened = {},
            .group_removed = {},
            .group_history = {},
            .forwarding = [&said] { said.push_back("forwarding"); },
            .forwarded = [&said] { said.push_back("forwarded"); },
        };
    }

    class MessagesTest : public testing::Test {
    protected:
        M::Ports ports() {
            return {
                .now = [this] { return now; },
                .wake = [this](M::Clock::time_point at,
                               std::function<void()> wake) { wakes.emplace_back(at, std::move(wake)); },
                .cache_path =
                    [](handlers::AttachmentId file, bool preview) {
                        return "/cache/" + std::to_string(file.value) + (preview ? "p" : "o");
                    },
                .cached = [this](const std::string& path) { return cache.contains(path); },
                .gif_cache_path =
                    [](handlers::GifId gif, bool preview) {
                        return "/cache/g" + std::to_string(gif.value) + (preview ? "p" : "o");
                    },
            };
        }

        std::vector<api::Request> pending_actions() const {
            auto requests = api.asked();
            std::erase_if(requests, [](const auto& request) { return request.path.ends_with("/messages/browse"); });
            return requests;
        }

        Said heard() { return std::exchange(said, {}); }

        Ids ids() const {
            Ids ids;
            for (const auto& message : m.messages()) ids.push_back(message.id.value);
            return ids;
        }

        void open(std::initializer_list<std::int64_t> shown = {}, bool has_more = false) {
            m.open_channel(kServer, kChannel);
            api.answer(history(), page(shown, has_more));
            said.clear();
        }

        void open_direct(std::initializer_list<std::int64_t> shown = {}, bool has_more = false) {
            m.open_direct(kPeer);
            api.answer(direct_history(), direct_page(shown, has_more));
            said.clear();
        }

        void attach_ready(std::int64_t id, const std::string& name = "a.png") {
            m.attach("/tmp/" + name, name, 100);
            api.answer(upload("/tmp/" + name, name), attachment(id, name, 90));
            said.clear();
        }

        test_support::FakeApi api;
        M::Clock::time_point now{std::chrono::seconds(100)};
        std::vector<std::pair<M::Clock::time_point, std::function<void()>>> wakes;
        std::set<std::string> cache;
        Said said;
        Ids incoming;
        M m{kSelf, handlers::RestApi{api}, ports(), listener(said, incoming)};
    };

    handlers::MessageReadFrame channel_receipt(std::int64_t through, std::optional<std::int64_t> root = std::nullopt) {
        handlers::MessageReadFrame receipt;
        receipt.message_id = handlers::MessageId{through};
        receipt.server_id = kServer;
        receipt.channel_id = kChannel;
        if (root)
            receipt.thread_root_id = handlers::MessageId{*root};
        return receipt;
    }

    TEST_F(MessagesTest, AuthorReceiptsOnlyMarkWrittenOwnMessagesInTheExactTimeline) {
        open({3});
        m.received(channel_message(4, kSelf.value, "ours"));
        m.received(channel_message(8, kSelf.value, "newer"));
        auto service = system_message(5, kSelf.value, handlers::MessageKind::MemberJoin);
        m.received(service);
        m.seen(handlers::MessageId{8});
        EXPECT_FALSE(m.messages().front().read.value_or(false));
        m.read(channel_receipt(5));
        const auto own = std::ranges::find(m.messages(), handlers::MessageId{4}, &handlers::Message::id);
        ASSERT_NE(own, m.messages().end());
        EXPECT_TRUE(own->read.value_or(false));
        for (const auto& message : m.messages())
            if (message.id != handlers::MessageId{4})
                EXPECT_FALSE(message.read.value_or(false));
        auto stale = channel_message(4, kSelf.value, "edited");
        stale.read = false;
        m.received(stale);
        EXPECT_TRUE(std::ranges::find(m.messages(), stale.id, &handlers::Message::id)->read.value_or(false));
    }

    TEST_F(MessagesTest, AuthorReceiptsSurviveNavigationAndAnOlderHistoryAnswer) {
        m.open_channel(kServer, kChannel);
        m.read(channel_receipt(5));
        auto messages = page({5, 3});
        for (auto& message : messages.messages) message.author_id = kSelf;
        api.answer(history(), messages);
        EXPECT_TRUE(m.messages().front().read.value_or(false));
        m.open_direct(kPeer);
        api.answer(direct_history(), direct_page({}));
        m.received(direct_message(8, kSelf.value, kPeer.value, "direct"));
        handlers::MessageReadFrame receipt;
        receipt.message_id = handlers::MessageId{8};
        receipt.recipient_id = handlers::UserId{9};
        m.read(receipt);
        EXPECT_FALSE(m.messages().front().read.value_or(false));
        receipt.recipient_id = kPeer;
        m.read(receipt);
        EXPECT_TRUE(m.messages().front().read.value_or(false));
        m.read(channel_receipt(10));
        m.open_channel(kServer, kChannel);
        ASSERT_EQ(m.messages().size(), 2U);
        for (const auto& message : m.messages()) EXPECT_TRUE(message.read.value_or(false));
    }

    TEST_F(MessagesTest, AuthorReceiptsSeparateChannelRootsFromThreadReplies) {
        open({});
        m.received(channel_message(4, kSelf.value, "root"));
        m.open_thread(handlers::MessageId{4});
        auto replies = thread_page(4, {5});
        replies.messages.front().author_id = kSelf;
        api.answer(thread_history(4), replies);
        EXPECT_FALSE(m.thread_message().read.value_or(false));
        m.read(channel_receipt(5, 4));
        EXPECT_TRUE(m.thread_message().read.value_or(false));
        EXPECT_TRUE(m.messages().front().read.value_or(false));
        m.close_thread();
        EXPECT_TRUE(
            std::ranges::find(m.messages(), handlers::MessageId{4}, &handlers::Message::id)->read.value_or(false));
        m.received(channel_message(3, kSelf.value, "older top-level message"));
        EXPECT_FALSE(
            std::ranges::find(m.messages(), handlers::MessageId{3}, &handlers::Message::id)->read.value_or(false));
        m.read(channel_receipt(3));
        EXPECT_TRUE(
            std::ranges::find(m.messages(), handlers::MessageId{3}, &handlers::Message::id)->read.value_or(false));
    }

    TEST_F(MessagesTest, AVisibleEmptyThreadRootCanBeAcknowledgedWithoutAReplyRow) {
        open({4});
        m.open_thread(handlers::MessageId{4});
        EXPECT_EQ(api.count(thread_read_put(4, 4)), 0U) << "entering a thread is not proof of viewing";
        m.resync();
        EXPECT_EQ(api.count(thread_read_put(4, 4)), 0U) << "unviewed thread tracking must not replay a receipt";
        m.seen(handlers::MessageId{4});
        EXPECT_EQ(api.count(thread_read_put(4, 4)), 0U) << "loading history is not visible confirmation";
        api.answer(thread_history(4), thread_page(4, {}));
        api.answer(thread_history(4), thread_page(4, {}));
        m.seen(handlers::MessageId{3});
        EXPECT_EQ(api.count(thread_read_put(4, 4)), 0U);
        m.seen(handlers::MessageId{4});
        EXPECT_EQ(api.count(thread_read_put(4, 4)), 1U);
        m.seen(handlers::MessageId{4});
        EXPECT_EQ(api.count(thread_read_put(4, 4)), 1U);
    }

    TEST_F(MessagesTest, ExplicitViewingIsAcknowledgedEvenWhenAutomaticUnreadCursorAlreadyCoversIt) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        open({5, 3});
        m.seen(handlers::MessageId{3});
        EXPECT_EQ(api.count(read_put(3)), 1U);
        m.seen(handlers::MessageId{3});
        EXPECT_EQ(api.count(read_put(3)), 1U);
    }

    TEST_F(MessagesTest, AReadSnapshotCannotBeOverwrittenByAnOlderPendingUpdate) {
        m.open_channel(kServer, kChannel);
        auto own = channel_message(5, kSelf.value, "ours");
        own.read = false;
        m.received(own);
        own.read = true;
        api.answer(history(), handlers::MessagePage{.messages = {own}, .has_more = false});
        ASSERT_EQ(m.messages().size(), 1U);
        EXPECT_TRUE(m.messages().front().read.value_or(false));
        m.search("query");
        const auto requests = api.asked<handlers::ChannelMessagesBrowse>();
        const auto query = std::ranges::find_if(requests, [](const auto& op) { return op.body.query == "query"; });
        ASSERT_NE(query, requests.end());
        own.id = handlers::MessageId{6};
        own.read = false;
        m.received(own);
        own.read = true;
        api.answer(*query, handlers::MessagePage{.messages = {own}, .has_more = false});
        ASSERT_EQ(m.results().size(), 1U);
        EXPECT_TRUE(m.results().front().read.value_or(false));
    }

    TEST_F(MessagesTest, AuthorReceiptsUpdateDiscoveryAndIgnoreMalformedOrEndedFrames) {
        open({});
        m.search("query");
        const auto requests = api.asked<handlers::ChannelMessagesBrowse>();
        const auto query = std::ranges::find_if(requests, [](const auto& op) { return op.body.query == "query"; });
        ASSERT_NE(query, requests.end());
        auto found = page({5});
        found.messages.front().author_id = kSelf;
        api.answer(*query, found);
        m.read(channel_receipt(5));
        ASSERT_EQ(m.results().size(), 1U);
        EXPECT_TRUE(m.results().front().read.value_or(false));
        m.received(channel_message(8, kSelf.value, "not read"));
        auto malformed = channel_receipt(8);
        malformed.recipient_id = kPeer;
        m.read(malformed);
        EXPECT_FALSE(m.messages().front().read.value_or(false));
        m.end();
        m.read(channel_receipt(8));
        EXPECT_TRUE(m.messages().empty());
    }

    TEST_F(MessagesTest, ForwardCapturesSourceAndSortsBatchWithoutChangingComposerOrUploads) {
        open({8, 3});
        m.reply(handlers::MessageId{3});
        attach_ready(5);
        const auto source = m.location();
        const handlers::MessageLocation destination{.user_id = kSelf};
        m.forward(source, destination, {handlers::MessageId{8}, handlers::MessageId{3}});

        const auto requests = api.asked<handlers::MessagesForward>();
        ASSERT_EQ(requests.size(), 1U);
        EXPECT_EQ(requests.front().body.source, source);
        EXPECT_EQ(requests.front().body.destination, destination);
        EXPECT_EQ(requests.front().body.message_ids, (std::vector{handlers::MessageId{3}, handlers::MessageId{8}}));
        EXPECT_EQ(m.forwarding(), M::Forwarding::Sending);
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_EQ(m.aimed().id, handlers::MessageId{3});
        ASSERT_EQ(m.uploads().size(), 1U);
        EXPECT_EQ(m.uploads().front().state, M::UploadState::Ready);

        auto first = direct_message(20, kSelf.value, kSelf.value, "m3");
        auto second = direct_message(21, kSelf.value, kSelf.value, "m8");
        api.answer(requests.front(), handlers::MessageForwardResult{.messages = {first, second}});
        EXPECT_EQ(m.forwarding(), M::Forwarding::Idle);
        EXPECT_EQ(m.location(), source);
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_EQ(m.uploads().size(), 1U);
        EXPECT_EQ(m.messages().size(), 2U);
        EXPECT_EQ(std::ranges::count(said, "forwarded"), 1);
        EXPECT_EQ(std::ranges::count(said, "sent"), 0);
    }

    TEST_F(MessagesTest, ForwardCompletesAfterNavigationAndUpdatesTheChosenDestination) {
        open({3});
        const auto source = m.location();
        m.forward(source, {.user_id = kPeer}, {handlers::MessageId{3}});
        const auto request = api.asked<handlers::MessagesForward>().front();
        m.open_direct(kPeer);
        api.answer(direct_history(), direct_page({}));
        api.answer(request,
                   handlers::MessageForwardResult{.messages = {direct_message(20, kSelf.value, kPeer.value, "m3")}});

        EXPECT_EQ(request.body.source, source);
        EXPECT_EQ(m.open_peer(), kPeer);
        ASSERT_EQ(m.messages().size(), 1U);
        EXPECT_EQ(m.messages().front().id, handlers::MessageId{20});
        EXPECT_EQ(m.forwarding(), M::Forwarding::Idle);
        EXPECT_EQ(std::ranges::count(said, "forwarded"), 1);
    }

    TEST_F(MessagesTest, ForwardFailurePreservesComposerAndRequiresAnExplicitRetry) {
        open({3});
        m.reply(handlers::MessageId{3});
        attach_ready(5);
        m.forward(m.location(), {.conversation_id = kGroup}, {handlers::MessageId{3}});
        const auto request = api.asked<handlers::MessagesForward>().front();
        m.forward(m.location(), {.user_id = kSelf}, {handlers::MessageId{3}});
        EXPECT_EQ(api.asked<handlers::MessagesForward>().size(), 1U);
        api.fail(request, 403);

        EXPECT_EQ(m.forwarding(), M::Forwarding::Failed);
        EXPECT_TRUE(api.asked<handlers::MessagesForward>().empty());
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_EQ(m.aimed().id, handlers::MessageId{3});
        EXPECT_EQ(m.uploads().size(), 1U);
        EXPECT_EQ(std::ranges::count(said, "forwarded"), 0);
        m.reset_forward();
        EXPECT_EQ(m.forwarding(), M::Forwarding::Idle);
        m.forward(request.body.source, request.body.destination, request.body.message_ids);
        EXPECT_EQ(api.asked<handlers::MessagesForward>().size(), 1U);
    }

    TEST_F(MessagesTest, ForwardedMessagesDoNotConfirmAnUnrelatedPendingComposerSend) {
        open({3});
        m.send("same text");
        ASSERT_NE(m.pending_message(), nullptr);
        m.forward(m.location(), m.location(), {handlers::MessageId{3}});
        const auto request = api.asked<handlers::MessagesForward>().front();
        auto forwarded = channel_message(4, kSelf.value, "same text");
        forwarded.forwarded = handlers::MessageForwardOrigin{.message_id = handlers::MessageId{3},
                                                             .author_id = kPeer,
                                                             .author_name = "Original author"};
        api.answer(request, handlers::MessageForwardResult{.messages = {forwarded}});
        ASSERT_NE(m.pending_message(), nullptr);
        EXPECT_EQ(m.pending_message()->content, "same text");
        EXPECT_EQ(m.sending(), M::Sending::Sending);
        api.answer(create("same text"), channel_message(5, kSelf.value, "same text"));
        EXPECT_EQ(m.pending_message(), nullptr);
    }

    TEST_F(MessagesTest, ForwardRejectsInvalidBatchesAndLocationsBeforeNetworkIo) {
        open({3});
        const auto source = m.location();
        m.forward(source, {.user_id = kSelf}, {});
        EXPECT_EQ(m.forwarding(), M::Forwarding::Failed);
        m.forward(source, {.user_id = kSelf}, {handlers::MessageId{3}, handlers::MessageId{3}});
        m.forward(source, {.user_id = kSelf}, {handlers::MessageId{0}});
        m.forward(source, {.server_id = kServer, .user_id = kSelf}, {handlers::MessageId{3}});
        m.forward({}, {.user_id = kSelf}, {handlers::MessageId{3}});
        std::vector<handlers::MessageId> oversized;
        for (int id = 1; id <= 51; ++id) oversized.emplace_back(id);
        m.forward(source, {.user_id = kSelf}, oversized);
        EXPECT_TRUE(api.asked<handlers::MessagesForward>().empty());
    }

    TEST_F(MessagesTest, ForwardSupportsEverySourceAndDestinationKindAndIgnoresEndedReplies) {
        m.open_direct(kSelf);
        EXPECT_EQ(m.location(), (handlers::MessageLocation{.user_id = kSelf}));
        m.open_direct(kPeer);
        EXPECT_EQ(m.location(), (handlers::MessageLocation{.user_id = kPeer}));
        m.open_group(kGroup);
        EXPECT_EQ(m.location(), (handlers::MessageLocation{.conversation_id = kGroup}));
        const std::vector<handlers::MessageLocation> places{{.user_id = kSelf},
                                                            {.user_id = kPeer},
                                                            {.conversation_id = kGroup},
                                                            {.server_id = kServer, .channel_id = kChannel}};
        for (std::size_t at = 0; at < places.size(); ++at) {
            m.forward(places[at], places[(at + 1) % places.size()], {handlers::MessageId{3}});
            const auto requests = api.asked<handlers::MessagesForward>();
            ASSERT_EQ(requests.size(), 1U);
            EXPECT_EQ(requests.front().body.source, places[at]);
            EXPECT_EQ(requests.front().body.destination, places[(at + 1) % places.size()]);
            api.answer(requests.front(), handlers::MessageForwardResult{});
        }
        m.forward(places[0], places[1], {handlers::MessageId{3}});
        const auto request = api.asked<handlers::MessagesForward>().front();
        m.end();
        said.clear();
        api.answer(request, handlers::MessageForwardResult{});
        EXPECT_TRUE(said.empty());
    }

    TEST_F(MessagesTest, ForwardedMessagesKeepProvenanceAndCannotEnterEditMode) {
        open({3});
        auto forwarded = channel_message(4, kSelf.value, "original");
        forwarded.forwarded = handlers::MessageForwardOrigin{.message_id = handlers::MessageId{1},
                                                             .author_id = kPeer,
                                                             .author_name = "Original author"};
        m.received(forwarded);
        m.begin_edit(forwarded.id);
        m.edit(forwarded.id, "changed");
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesPatch>().empty());
        m.edit_last();
        EXPECT_EQ(m.composing(), M::Composing::New);
        ASSERT_TRUE(m.messages().front().forwarded);
        EXPECT_EQ(m.messages().front().forwarded->author_name, "Original author");
    }

    TEST_F(MessagesTest, CallHistoryRejectsReplyReactionAndPinWithoutChangingMembershipReplies) {
        open({1});
        const auto service = system_message(10, kPeer.value, handlers::MessageKind::Call);
        m.received(service);
        m.reply(service.id);
        m.react(service.id, "👍", true);
        m.pin(service.id, true);
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_TRUE(api.asked<handlers::ChannelMessageReactionPut>().empty());
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesPin>().empty());
        m.reply(handlers::MessageId{1});
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        m.compose_new();
        const auto joined = system_message(11, kPeer.value, handlers::MessageKind::MemberJoin);
        m.received(joined);
        m.reply(joined.id);
        EXPECT_EQ(m.composing(), M::Composing::Reply);
    }

    TEST_F(MessagesTest, NewChannelAlertsDeduplicateWithoutChangingReadCursors) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        m.received(channel_message(6, kPeer.value, "new"));
        m.received(channel_message(6, kPeer.value, "duplicate"));
        m.received(channel_message(4, kPeer.value, "older update"));
        m.received(channel_message(7, kSelf.value, "ours"));
        auto edited = channel_message(8, kPeer.value, "edited");
        edited.edited_at = "2026-10-24T12:00:00Z";
        m.received(edited);
        auto reacted = channel_message(9, kPeer.value, "reaction");
        reacted.reactions = reactions({reaction("👍", {kSelf.value})});
        m.received(reacted);
        EXPECT_EQ(incoming, Ids{6});

        m.received(channel_message(10, kPeer.value, "new after updates"));
        EXPECT_EQ(incoming, (Ids{6, 10}));
        EXPECT_TRUE(m.unread(kChannel));
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
    }

    TEST_F(MessagesTest, ADocumentRefreshCannotConsumeANewChannelAlert) {
        m.reads(kServer, {channel_read(kChannel.value, 10, 9)});
        m.reads(kServer, {channel_read(kChannel.value, 11, 9)});
        m.received(channel_message(11, kPeer.value, "arrived after its document"));
        m.received(channel_message(11, kPeer.value, "duplicate"));
        EXPECT_EQ(incoming, Ids{11});
        EXPECT_TRUE(m.unread(kChannel));
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
    }

    TEST_F(MessagesTest, TheInitialChannelSnapshotSuppressesExistingMessages) {
        m.reads(kServer, {channel_read(kChannel.value, 11, 9)});
        m.received(channel_message(11, kPeer.value, "already in the initial snapshot"));
        m.received(channel_message(12, kPeer.value, "new"));
        EXPECT_EQ(incoming, Ids{12});
    }

    TEST_F(MessagesTest, ResyncReseedsChannelAlertsOnlyFromTheNextSnapshot) {
        m.reads(kServer, {channel_read(kChannel.value, 10, 9)});
        m.received(channel_message(11, kPeer.value, "before resync"));
        m.resync();
        m.reads(kServer, {channel_read(kChannel.value, 20, 9)});
        m.received(channel_message(11, kPeer.value, "old replay"));
        m.received(channel_message(20, kPeer.value, "snapshot replay"));
        m.received(channel_message(21, kPeer.value, "after resync"));
        m.reads(kServer, {channel_read(kChannel.value, 22, 9)});
        m.received(channel_message(22, kPeer.value, "after an ordinary refresh"));
        EXPECT_EQ(incoming, (Ids{11, 21, 22}));
    }

    TEST_F(MessagesTest, AReconnectSnapshotSuppressesMessagesCommittedWhileAway) {
        m.reads(kServer, {channel_read(kChannel.value, 10, 9)});
        m.received(channel_message(11, kPeer.value, "before disconnect"));
        m.connected(false);
        m.connected(true);
        m.reads(kServer, {channel_read(kChannel.value, 20, 9)});
        m.received(channel_message(20, kPeer.value, "replayed from the new snapshot"));
        m.received(channel_message(21, kPeer.value, "new after reconnect"));
        m.reads(kServer, {channel_read(kChannel.value, 22, 9)});
        m.received(channel_message(22, kPeer.value, "new after a document refresh"));
        EXPECT_EQ(incoming, (Ids{11, 21, 22}));
    }

    TEST_F(MessagesTest, ReconnectReseedsChannelAlertsWithoutForgettingProcessedIds) {
        m.reads(kServer, {channel_read(kChannel.value, 10, 9)});
        m.received(channel_message(11, kPeer.value, "before disconnect"));
        m.connected(false);
        m.connected(true);
        m.reads(kServer, {channel_read(kChannel.value, 8, 8)});
        m.received(channel_message(11, kPeer.value, "already processed"));
        m.reads(kServer, {channel_read(kChannel.value, 12, 9)});
        m.received(channel_message(12, kPeer.value, "new after the reconnect snapshot"));
        EXPECT_EQ(incoming, (Ids{11, 12}));
    }

    TEST_F(MessagesTest, ChannelAlertsKeepThreadsIndependentAndRejectBlockedAuthors) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        auto reply = channel_message(20, kPeer.value, "untracked thread");
        reply.thread_root_id = handlers::MessageId{3};
        m.received(reply);
        m.received(reply);
        m.received(channel_message(19, kPeer.value, "top-level commit"));
        EXPECT_EQ(incoming, (Ids{20, 19}));
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{3})) << "an alert does not track a thread";

        m.block(kPeer);
        api.done(handlers::BlockPut{.user_id = kPeer});
        m.received(channel_message(21, kPeer.value, "blocked"));
        m.received(system_message(22, kPeer.value, handlers::MessageKind::MemberJoin));
        EXPECT_EQ(incoming, (Ids{20, 19}));
        m.unblock(kPeer);
        api.done(handlers::BlockDelete{.user_id = kPeer});
        m.received(channel_message(21, kPeer.value, "old blocked event"));
        m.received(channel_message(23, kPeer.value, "after unblock"));
        EXPECT_EQ(incoming, (Ids{20, 19, 23}));
    }

    TEST_F(MessagesTest, OpeningAChannelAsksTheNewestPageAndShowsIt) {
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_EQ(m.open_channel(), std::nullopt);
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(m.open_channel(), kChannel);
        EXPECT_EQ(m.open_peer(), std::nullopt);
        EXPECT_EQ(m.history(), M::History::Loading);
        EXPECT_EQ(heard(), Said{"conversation"});
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>(), std::vector{history()});
        EXPECT_EQ(pending_actions().size(), 1u);

        m.open_channel(kServer, kChannel);
        EXPECT_EQ(pending_actions().size(), 1u) << "already open";
        EXPECT_TRUE(heard().empty());

        api.answer(history(), page({5, 4, 3}, true));
        EXPECT_EQ(ids(), (Ids{5, 4, 3}));
        EXPECT_TRUE(m.has_more());
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_EQ(heard(), Said{"conversation"});
    }

    TEST_F(MessagesTest, OpeningADirectConversationAsksItsNewestPage) {
        m.open_direct(kPeer);
        EXPECT_EQ(m.open_peer(), kPeer);
        EXPECT_EQ(m.open_channel(), std::nullopt);
        EXPECT_EQ(api.asked<handlers::DmMessagesList>(), std::vector{direct_history()});
        m.open_direct(kPeer);
        EXPECT_EQ(pending_actions().size(), 1u);
        api.answer(direct_history(), direct_page({9, 8}));
        EXPECT_EQ(ids(), (Ids{9, 8}));
        EXPECT_FALSE(m.has_more());
        EXPECT_EQ(heard(), (Said{"conversation", "conversation"}));
    }

    TEST_F(MessagesTest, GroupUsesTheSharedHistoryComposerReadAndAttachmentState) {
        m.groups({group_conversation()});
        EXPECT_TRUE(m.direct_unread());
        m.open_group(kGroup);
        EXPECT_EQ(m.open_group(), kGroup);
        EXPECT_FALSE(m.open_peer());
        EXPECT_FALSE(m.open_channel());
        api.answer(handlers::ConversationGet{.conversation_id = kGroup}, group_conversation());
        auto first = group_message(5);
        first.attachments = {attachment(kFile.value, "a.png", 90)};
        api.answer(group_history(), handlers::MessagePage{.messages = {first}, .has_more = false});
        EXPECT_EQ(ids(), Ids{5});
        EXPECT_EQ(m.read_before_open(), 2);
        ASSERT_TRUE(m.attachment_source(kFile));
        EXPECT_TRUE(std::holds_alternative<handlers::ConversationAttachmentGet>(m.attachment_source(kFile)->request));
        m.seen(handlers::MessageId{5});
        const handlers::ConversationRead read{.conversation_id = kGroup,
                                              .body = {.message_id = handlers::MessageId{5}}};
        EXPECT_EQ(api.asked<handlers::ConversationRead>(), std::vector{read});
        api.done(read);
        EXPECT_FALSE(m.direct_unread());
        m.reply(handlers::MessageId{5});
        m.send("hello");
        auto outgoing = body("hello");
        outgoing.reply_to_id = handlers::MessageId{5};
        const handlers::ConversationMessagesCreate send{.conversation_id = kGroup, .body = outgoing};
        EXPECT_EQ(api.asked<handlers::ConversationMessagesCreate>(), std::vector{send});
        api.answer(send, group_message(6, kSelf));
        EXPECT_EQ(ids(), (Ids{6, 5}));
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_EQ(m.groups().front().last_message_id, 6);
        EXPECT_EQ(m.groups().front().last_read_id, 6);
    }

    TEST_F(MessagesTest, GroupUpdatesRejectStaleMembershipAndCloseOnRemoval) {
        m.groups({group_conversation()});
        m.open_group(kGroup);
        m.rename_group("New name");
        auto newer = group_conversation(3);
        newer.name = "Current name";
        m.group(newer);
        auto stale = group_conversation(2);
        stale.name = "Old name";
        api.answer(handlers::ConversationUpdate{.conversation_id = kGroup, .body = {.name = "New name"}}, stale);
        ASSERT_EQ(m.groups().size(), 1u);
        EXPECT_EQ(m.groups().front().name, "Current name");
        m.forget_group(kGroup, 4);
        EXPECT_FALSE(m.open_group());
        EXPECT_TRUE(m.groups().empty());
        api.answer(handlers::ConversationGet{.conversation_id = kGroup}, group_conversation());
        m.group(newer);
        EXPECT_TRUE(m.groups().empty());
        auto rejoined = group_conversation(5);
        m.group(rejoined);
        ASSERT_EQ(m.groups().size(), 1u);
        EXPECT_EQ(m.groups().front().version, 5);
    }

    TEST_F(MessagesTest, GroupReceiveUsesItsOwnCachedWindowAndUnreadMarks) {
        m.groups({group_conversation()});
        m.open_group(kGroup);
        api.answer(handlers::ConversationGet{.conversation_id = kGroup}, group_conversation());
        api.answer(group_history(), handlers::MessagePage{.messages = {group_message(5)}, .has_more = false});
        open_direct({7});
        m.received(group_message(6));
        EXPECT_EQ(ids(), Ids{7});
        EXPECT_EQ(incoming, Ids{6});
        EXPECT_EQ(m.groups().front().last_message_id, 6);
        m.open_group(kGroup);
        EXPECT_EQ(ids(), (Ids{6, 5}));
        EXPECT_EQ(m.open_group(), kGroup);
    }

    TEST_F(MessagesTest, ClearingGroupHistoryRejectsLatePagesAndKeepsOnlyNewMessages) {
        m.groups({group_conversation()});
        m.open_group(kGroup);
        m.search("group");
        m.jump(handlers::MessageId{4});
        const handlers::ConversationMessagesHistory newest{.conversation_id = kGroup, .body = {.limit = 1}};
        m.clear_group_history(kGroup);
        EXPECT_TRUE(m.group_history_clearing());
        EXPECT_FALSE(m.group_saving());
        api.answer(newest, handlers::MessagePage{.messages = {group_message(5)}, .has_more = true});
        EXPECT_FALSE(m.group_history_clearing());
        EXPECT_EQ(m.cleared_groups().at(kGroup), 5);
        EXPECT_FALSE(m.direct_unread());
        EXPECT_EQ(m.read_before_open(), 0);
        api.answer(group_history(), handlers::MessagePage{.messages = {group_message(5)}, .has_more = true});
        EXPECT_TRUE(m.messages().empty());
        EXPECT_FALSE(m.has_more());
        api.answer(handlers::ConversationGet{.conversation_id = kGroup}, group_conversation());
        EXPECT_FALSE(m.direct_unread()) << "a stale summary must not restore old unread messages";

        handlers::ConversationMessagesBrowse pins{.conversation_id = kGroup};
        pins.body.pinned = true;
        pins.body.limit = message_config::kPage;
        handlers::ConversationMessagesBrowse search{.conversation_id = kGroup};
        search.body.query = "group";
        search.body.limit = message_config::kPage;
        api.answer(pins, handlers::MessagePage{.messages = {group_message(5)}, .has_more = true});
        api.answer(search, handlers::MessagePage{.messages = {group_message(5)}, .has_more = true});
        handlers::ConversationMessagesBrowse around{.conversation_id = kGroup};
        around.body.around = handlers::MessageId{4};
        around.body.limit = message_config::kPage;
        api.answer(around, handlers::MessagePage{.messages = {group_message(5), group_message(4)}, .has_more = true});
        EXPECT_TRUE(m.pins().empty());
        EXPECT_TRUE(m.results().empty());
        EXPECT_FALSE(m.in_context());
        m.received(group_message(5));
        EXPECT_TRUE(m.messages().empty());
        EXPECT_TRUE(incoming.empty());

        auto fresh = group_message(6);
        fresh.reply_to.emplace();
        fresh.reply_to->id = handlers::MessageId{5};
        m.received(fresh);
        EXPECT_EQ(ids(), Ids{6});
        EXPECT_FALSE(m.messages().front().reply_to);
        EXPECT_EQ(incoming, Ids{6});
        EXPECT_TRUE(m.direct_unread());
        m.search("group");
        m.refresh_pins();
        const handlers::MessagePage mixed{.messages = {fresh, group_message(5)}, .has_more = true};
        api.answer(search, mixed);
        api.answer(pins, mixed);
        ASSERT_EQ(m.results().size(), 1u);
        ASSERT_EQ(m.pins().size(), 1u);
        EXPECT_EQ(m.results().front().id.value, 6);
        EXPECT_FALSE(m.results().front().reply_to);
        EXPECT_FALSE(m.more_results_available());
        EXPECT_FALSE(m.more_pins_available());
        m.jump(handlers::MessageId{5});
        EXPECT_TRUE(api.asked<handlers::ConversationMessagesBrowse>().empty());
        m.jump(handlers::MessageId{7});
        around.body.around = handlers::MessageId{7};
        api.answer(around,
                   handlers::MessagePage{.messages = {group_message(7), fresh, group_message(5)}, .has_more = true});
        EXPECT_EQ(ids(), (Ids{7, 6}));
        EXPECT_TRUE(m.in_context());
        EXPECT_FALSE(m.has_more());
        EXPECT_TRUE(api.asked<handlers::ConversationMessageDelete>().empty());
    }

    TEST_F(MessagesTest, ClearingAnInactiveGroupPreservesADirectWithTheSameNumericId) {
        const handlers::UserId sameId{kGroup.value};
        m.groups({group_conversation()});
        m.open_group(kGroup);
        m.open_direct(sameId);
        api.answer(direct_history(0, sameId),
                   handlers::MessagePage{.messages = {direct_message(9, sameId.value, kSelf.value, "direct")},
                                         .has_more = false});
        m.clear_group_history(kGroup);
        const handlers::ConversationMessagesHistory newest{.conversation_id = kGroup, .body = {.limit = 1}};
        api.answer(newest, handlers::MessagePage{.messages = {group_message(5)}, .has_more = false});
        api.answer(group_history(), handlers::MessagePage{.messages = {group_message(5)}, .has_more = false});
        EXPECT_EQ(ids(), Ids{9});
        m.open_group(kGroup);
        api.answer(group_history(),
                   handlers::MessagePage{.messages = {group_message(6), group_message(5)}, .has_more = true});
        EXPECT_EQ(ids(), Ids{6});
        EXPECT_FALSE(m.has_more());
        m.older();
        EXPECT_TRUE(api.asked<handlers::ConversationMessagesHistory>().empty());
        m.open_direct(sameId);
        EXPECT_EQ(ids(), Ids{9});
        EXPECT_TRUE(api.asked<handlers::DmMessagesList>().empty());
    }

    TEST_F(MessagesTest, AFailedGroupClearKeepsHistoryAndAllowsRetry) {
        m.groups({group_conversation()});
        m.open_group(kGroup);
        api.answer(group_history(), handlers::MessagePage{.messages = {group_message(5)}, .has_more = true});
        const handlers::ConversationMessagesHistory newest{.conversation_id = kGroup, .body = {.limit = 1}};
        m.clear_group_history(kGroup);
        m.clear_group_history(kGroup);
        EXPECT_EQ(api.count(newest), 1u);
        said.clear();
        api.fail(newest);
        EXPECT_FALSE(m.group_history_clearing());
        EXPECT_TRUE(m.cleared_groups().empty());
        EXPECT_EQ(ids(), Ids{5});
        EXPECT_TRUE(m.has_more());
        EXPECT_EQ(heard(), Said{"notice clear history failed"});
        m.clear_group_history(kGroup);
        EXPECT_EQ(api.count(newest), 1u);
    }

    TEST_F(MessagesTest, APageOutOfOrderIsShownNewestFirstWithoutRepeats) {
        m.open_channel(kServer, kChannel);
        api.answer(history(), page({3, 5, 4, 5}));
        EXPECT_EQ(ids(), (Ids{5, 4, 3}));
    }

    TEST_F(MessagesTest, AFailedPageIsReportedAndRetriedOnlyOnRequest) {
        m.open_channel(kServer, kChannel);
        said.clear();
        api.fail(history(), 500);
        EXPECT_EQ(m.history(), M::History::Failed);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_EQ(heard(), (Said{"conversation", "notice history failed"}));
        EXPECT_TRUE(pending_actions().empty()) << "nothing retries by itself";

        m.older();
        EXPECT_EQ(m.history(), M::History::Loading);
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>(), std::vector{history()}) << "the newest page again";
        EXPECT_EQ(heard(), Said{"conversation"});
        api.answer(history(), page({5, 4}));
        EXPECT_EQ(ids(), (Ids{5, 4}));
        EXPECT_EQ(m.history(), M::History::Idle);
    }

    TEST_F(MessagesTest, OlderPagesAreAppendedOneAtATime) {
        open({5, 4, 3}, true);
        m.older();
        EXPECT_EQ(m.history(), M::History::Loading);
        EXPECT_EQ(heard(), Said{"conversation"});
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>(), std::vector{history(3)});
        m.older();
        EXPECT_EQ(pending_actions().size(), 1u) << "one page at a time";

        api.answer(history(3), page({4, 3, 2, 1}));
        EXPECT_EQ(ids(), (Ids{5, 4, 3, 2, 1})) << "what is held already is not repeated";
        EXPECT_FALSE(m.has_more());
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_EQ(heard(), Said{"conversation"});

        m.older();
        EXPECT_TRUE(pending_actions().empty()) << "nothing older exists";
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AFailedOlderPageKeepsTheWindow) {
        open({5, 4}, true);
        m.older();
        said.clear();
        api.fail(history(4));
        EXPECT_EQ(m.history(), M::History::Failed);
        EXPECT_EQ(ids(), (Ids{5, 4}));
        EXPECT_TRUE(m.has_more());
        EXPECT_EQ(heard(), (Said{"conversation", "notice history failed"}));

        m.older();
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>(), std::vector{history(4)}) << "the same older page again";
        api.answer(history(4), page({3}));
        EXPECT_EQ(ids(), (Ids{5, 4, 3}));
    }

    TEST_F(MessagesTest, OlderNeedsAnOpenPlaceWithAWindow) {
        m.older();
        open({}, true);
        EXPECT_TRUE(m.has_more());
        m.older();
        EXPECT_TRUE(pending_actions().empty());
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AnotherPlaceKeepsLateAnswersInItsOwnCache) {
        m.open_channel(kServer, kChannel);
        m.open_direct(kPeer);
        EXPECT_EQ(m.open_peer(), kPeer);
        EXPECT_EQ(m.history(), M::History::Loading);
        said.clear();
        api.answer(history(), page({5, 4}));
        EXPECT_TRUE(m.messages().empty()) << "the channel is not open any more";
        EXPECT_TRUE(heard().empty());
        api.answer(direct_history(), direct_page({9}, true));
        EXPECT_EQ(ids(), Ids{9});

        m.older();
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(ids(), (Ids{5, 4}));
        EXPECT_FALSE(m.has_more());
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesList>().empty());
        said.clear();
        api.answer(direct_history(9), direct_page({8}));
        EXPECT_TRUE(heard().empty());
        m.open_direct(kPeer);
        EXPECT_EQ(ids(), (Ids{9, 8}));
        EXPECT_TRUE(pending_actions().empty());
    }

    TEST_F(MessagesTest, ReturningToALoadingConversationDoesNotRepeatTheRequest) {
        m.open_direct(kPeer);
        m.close();
        m.open_direct(kPeer);
        EXPECT_EQ(api.count(direct_history()), 1u);
        api.answer(direct_history(), direct_page({9, 8}));
        EXPECT_EQ(ids(), (Ids{9, 8}));
    }

    TEST_F(MessagesTest, CachedConversationsKeepOlderPagesAndReceiveEditsAndDeletes) {
        open({5, 4}, true);
        m.older();
        api.answer(history(4), page({3, 2}));
        open_direct({9, 8});
        m.received(channel_message(5, 7, "edited"));
        m.received(channel_message(6, 7, "new"));
        m.deleted(handlers::MessageId{4});
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(ids(), (Ids{6, 5, 3, 2}));
        EXPECT_EQ(m.messages()[1].content, "edited");
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_FALSE(m.has_more());
        EXPECT_TRUE(pending_actions().empty());

        m.received(direct_message(9, 7, 1, "edited direct"));
        m.received(direct_message(10, 7, 1, "new direct"));
        m.deleted(handlers::MessageId{8});
        m.open_direct(kPeer);
        EXPECT_EQ(ids(), (Ids{10, 9}));
        EXPECT_EQ(m.messages()[1].content, "edited direct");
        EXPECT_TRUE(pending_actions().empty());
    }

    TEST_F(MessagesTest, AnEmptyConversationIsCachedToo) {
        open_direct({});
        m.close();
        m.open_direct(kPeer);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_TRUE(pending_actions().empty());
    }

    TEST_F(MessagesTest, BackgroundEditsAndDeletesCannotBeUndoneByAnOlderHistoryReply) {
        m.open_direct(kPeer);
        m.close();
        m.received(direct_message(9, 7, 1, "edited"));
        m.deleted(handlers::MessageId{8});
        api.answer(direct_history(), direct_page({9, 8, 7}));
        m.open_direct(kPeer);
        EXPECT_EQ(ids(), (Ids{9, 7}));
        EXPECT_EQ(m.messages().front().content, "edited");
        EXPECT_TRUE(pending_actions().empty());
    }

    TEST_F(MessagesTest, LosingChannelOrServerAccessDropsCachedHistoryAndItsPendingReply) {
        m.reads(kServer, {channel_read(10, 5, 2)});
        open({5, 4}, true);
        m.older();
        m.close();
        m.reads(kServer, {});
        api.answer(history(4), page({3}));
        m.open_channel(kServer, kChannel);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_EQ(api.count(history()), 1u);
        api.answer(history(), page({5}));
        m.close();
        m.servers({});
        m.open_channel(kServer, kChannel);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_EQ(api.count(history()), 1u);
    }

    TEST_F(MessagesTest, ReturningFromAnotherServerUsesTheHistoryUpdatedInTheBackground) {
        open({5, 4, 3});
        const auto other = handlers::ChannelMessagesList{.server_id = handlers::ServerId{3},
                                                         .channel_id = handlers::ChannelId{20},
                                                         .body = {.before = {}, .limit = message_config::kPage}};
        m.open_channel(other.server_id, other.channel_id);
        api.answer(other, page({}));
        m.received(channel_message(6, 7, "new in background"));
        m.deleted(handlers::MessageId{5});
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(ids(), (Ids{6, 4, 3}));
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_TRUE(pending_actions().empty());
    }

    TEST_F(MessagesTest, DisconnectInvalidatesInactiveDirectsAndARefreshFailureRetriesTheNewestPage) {
        open_direct({9, 8});
        m.close();
        m.connected(false);
        m.connected(true);
        m.open_direct(kPeer);
        EXPECT_EQ(ids(), (Ids{9, 8}));
        EXPECT_EQ(api.count(direct_history()), 1u);
        api.fail(direct_history(), 500);
        EXPECT_EQ(ids(), (Ids{9, 8}));
        m.older();
        EXPECT_EQ(api.count(direct_history()), 1u);
        EXPECT_TRUE(api.asked<handlers::DmMessagesList>().front().body.before == std::nullopt);
        api.fail(direct_history(), 403);
        EXPECT_TRUE(m.messages().empty());
    }

    TEST_F(MessagesTest, MissedEventsRefreshTheOpenChatAndInvalidateInactiveHistory) {
        open({5, 4});
        open_direct({9, 8});
        m.resync();
        EXPECT_EQ(ids(), (Ids{9, 8}));
        EXPECT_EQ(api.count(direct_history()), 1u);
        api.answer(direct_history(), direct_page({8}));
        EXPECT_EQ(ids(), Ids{8});
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(ids(), (Ids{5, 4}));
        EXPECT_EQ(api.count(history()), 1u);
        api.answer(history(), page({4}));
        EXPECT_EQ(ids(), Ids{4});
    }

    TEST_F(MessagesTest, AStaleCacheKeepsTheUnreadBoundaryUntilNewHistoryArrives) {
        open_direct({9});
        m.directs({conversation(7, 9, 9)});
        m.close();
        m.resync();
        m.directs({conversation(7, 10, 9)});
        m.open_direct(kPeer);
        EXPECT_EQ(m.read_before_open(), 9);
        api.answer(direct_history(), direct_page({10, 9}));
        EXPECT_EQ(m.read_before_open(), 9);
    }

    TEST_F(MessagesTest, LeavingDeepHistoryReleasesExcessStorageAndKeepsTheNewestPage) {
        m.open_direct(kPeer);
        constexpr auto count = 8192;
        auto page = direct_page({});
        page.messages.reserve(count);
        for (int id = count; id > 0; --id) page.messages.push_back(direct_message(id, 7, 1, "message"));
        api.answer(direct_history(), page);
        ASSERT_EQ(m.messages().size(), count);
        m.close();
        m.open_direct(kPeer);
        ASSERT_EQ(m.messages().size(), message_config::kCachedMessages);
        EXPECT_LE(m.messages().capacity(), 2 * message_config::kCachedMessages);
        EXPECT_EQ(m.messages().front().id.value, count);
        EXPECT_EQ(m.messages().back().id.value, count + 1 - message_config::kCachedMessages);
        EXPECT_TRUE(m.has_more());
        m.older();
        EXPECT_EQ(api.count(direct_history(count + 1 - message_config::kCachedMessages)), 1u);
    }

    TEST_F(MessagesTest, CachedWindowsAreBoundedAndEvictTheLeastRecentlyOpenedConversation) {
        m.open_direct(kPeer);
        auto many = direct_page({});
        for (std::size_t i = message_config::kCachedMessages + 10; i > 0; --i)
            many.messages.push_back(direct_message(static_cast<std::int64_t>(i), 7, 1, "message"));
        api.answer(direct_history(), many);
        m.close();
        m.open_direct(kPeer);
        EXPECT_EQ(m.messages().size(), message_config::kCachedMessages);
        EXPECT_TRUE(m.has_more());
        m.older();
        EXPECT_EQ(api.count(direct_history(11)), 1u);
        api.answer(direct_history(11), direct_page({10}));
        for (std::size_t i = 0; i < message_config::kCachedConversations; ++i) {
            const handlers::UserId peer{100 + static_cast<std::int64_t>(i)};
            m.open_direct(peer);
            api.answer(direct_history(0, peer), direct_page({}));
        }
        m.close();
        m.open_direct(kPeer);
        EXPECT_EQ(api.count(direct_history()), 1u);
        EXPECT_TRUE(m.messages().empty());
    }

    TEST_F(MessagesTest, BackgroundTrimKeepsCurrentRecentAndLoadingConversations) {
        open_direct({5, 4});
        const handlers::UserId pending{90};
        m.open_direct(pending);
        for (int i = 0; i < 4; ++i) {
            const handlers::UserId peer{100 + i};
            m.open_direct(peer);
            api.answer(direct_history(0, peer), direct_page({}));
        }
        m.open_channel(kServer, kChannel);
        api.answer(history(), page({7}));
        EXPECT_EQ(m.trim_inactive_history(), 1u);
        EXPECT_EQ(ids(), (Ids{7}));
        api.answer(direct_history(0, pending), direct_page({}));
        m.open_direct(pending);
        EXPECT_EQ(api.count(direct_history(0, pending)), 0u);
        m.open_direct(handlers::UserId{100});
        EXPECT_EQ(api.count(direct_history(0, handlers::UserId{100})), 0u);
        m.open_direct(kPeer);
        EXPECT_EQ(api.count(direct_history()), 1u);
    }

    TEST_F(MessagesTest, ClosingForgetsThePlace) {
        open({5, 4}, true);
        m.older();
        said.clear();
        m.close();
        EXPECT_EQ(m.open_channel(), std::nullopt);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_FALSE(m.has_more());
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_EQ(heard(), Said{"conversation"});
        api.answer(history(4), page({3}));
        EXPECT_TRUE(m.messages().empty());
        m.close();
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AMessageArrivingWhileThePageLoadsSurvivesThePage) {
        m.open_channel(kServer, kChannel);
        m.received(channel_message(9, 7, "new"));
        EXPECT_EQ(ids(), Ids{9});
        api.answer(history(), page({8, 7}));
        EXPECT_EQ(ids(), (Ids{9, 8, 7}));
        EXPECT_EQ(m.messages().front().content, "new");
    }

    TEST_F(MessagesTest, AStaleQueuedCallUpdateCannotReplaceANewerHistorySnapshot) {
        m.open_channel(kServer, kChannel);
        m.received(call_message(9, 12, 1, handlers::PrivateCallState::Ringing, "Ringing"));
        m.received(call_message(9, 12, 2, handlers::PrivateCallState::Ended, "Call ended"));
        m.received(call_message(9, 12, 1, handlers::PrivateCallState::Ringing, "Ringing"));

        auto ended = call_message(9, 12, 3, handlers::PrivateCallState::Ended, "Call ended");
        api.answer(history(), handlers::MessagePage{.messages = {ended}, .has_more = false});

        ASSERT_EQ(m.messages().size(), 1U);
        EXPECT_EQ(m.messages().front().content, "Call ended");
        ASSERT_TRUE(m.messages().front().call);
        EXPECT_EQ(m.messages().front().call->version, 3);
        EXPECT_EQ(m.messages().front().call->state, handlers::PrivateCallState::Ended);
    }

    TEST_F(MessagesTest, AStaleCallUpdateCannotRegressAnAlreadyHeldEndedRow) {
        open({9});
        m.received(call_message(9, 12, 3, handlers::PrivateCallState::Ended, "Call ended"));
        m.received(call_message(9, 12, 2, handlers::PrivateCallState::Ringing, "Ringing"));

        ASSERT_EQ(m.messages().size(), 1U);
        EXPECT_EQ(m.messages().front().content, "Call ended");
        ASSERT_TRUE(m.messages().front().call);
        EXPECT_EQ(m.messages().front().call->version, 3);
        EXPECT_EQ(m.messages().front().call->state, handlers::PrivateCallState::Ended);
    }

    TEST_F(MessagesTest, ReceivedMessagesAreInsertedInOrderAndReplaceTheHeldOne) {
        open({6, 4, 2});
        m.received(channel_message(8, 7, "newest"));
        m.received(channel_message(5, 7, "between"));
        m.received(channel_message(1, 7, "oldest"));
        EXPECT_EQ(ids(), (Ids{8, 6, 5, 4, 2, 1}));
        EXPECT_EQ(heard(), (Said{"conversation", "conversation", "conversation"}));

        m.received(channel_message(5, 7, "between"));
        EXPECT_TRUE(heard().empty()) << "the same message again";
        m.received(channel_message(5, 7, "edited"));
        EXPECT_EQ(ids(), (Ids{8, 6, 5, 4, 2, 1}));
        EXPECT_EQ(m.messages()[2].content, "edited");
        EXPECT_EQ(heard(), Said{"conversation"});

        m.received(channel_message(9, 7, "elsewhere", 11));
        m.received(direct_message(10, 7, 1, "direct"));
        EXPECT_EQ(ids(), (Ids{8, 6, 5, 4, 2, 1})) << "not this channel";
        EXPECT_EQ(heard(), Said{"directs"});
    }

    TEST_F(MessagesTest, AnEditOlderThanTheLoadedWindowIsIgnoredWhileMoreExists) {
        open({6, 5}, true);
        m.received(channel_message(3, 7, "edited"));
        EXPECT_EQ(ids(), (Ids{6, 5}));
        EXPECT_TRUE(heard().empty());
        m.received(channel_message(5, 7, "edited"));
        EXPECT_EQ(m.messages().back().content, "edited") << "a held one is replaced";
        m.received(channel_message(7, 7, "new"));
        EXPECT_EQ(ids(), (Ids{7, 6, 5}));
    }

    TEST_F(MessagesTest, ADirectMessageBelongsToTheOpenPeerOnly) {
        open_direct({4});
        m.received(direct_message(5, 7, 1, "theirs"));
        m.received(direct_message(6, 1, 7, "ours"));
        EXPECT_EQ(ids(), (Ids{6, 5, 4}));
        m.received(direct_message(7, 9, 1, "another peer"));
        m.received(direct_message(8, 1, 9, "ours to another"));
        m.received(direct_message(9, 7, 9, "not ours at all"));
        m.received(channel_message(10, 7, "a channel"));
        EXPECT_EQ(ids(), (Ids{6, 5, 4}));
    }

    TEST_F(MessagesTest, ADeletedMessageLeavesTheWindow) {
        open({6, 5, 4});
        m.deleted(handlers::MessageId{5});
        EXPECT_EQ(ids(), (Ids{6, 4}));
        EXPECT_EQ(heard(), Said{"conversation"});
        m.deleted(handlers::MessageId{5});
        m.deleted(handlers::MessageId{99});
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, ChannelMarksAreReplacedAndTellWhatIsUnread) {
        EXPECT_FALSE(m.unread(kChannel));
        m.reads(kServer, {channel_read(10, 5, 5), channel_read(11, 8, 3)});
        EXPECT_EQ(heard(), Said{"reads"});
        EXPECT_FALSE(m.unread(kChannel));
        EXPECT_TRUE(m.unread(handlers::ChannelId{11}));
        EXPECT_FALSE(m.unread(handlers::ChannelId{12})) << "nothing is held for it";
        m.reads(kServer, {channel_read(10, 5, 5), channel_read(11, 8, 3)});
        EXPECT_TRUE(heard().empty()) << "nothing changed";
        m.reads(handlers::ServerId{3}, {channel_read(20, 1, 0)});
        EXPECT_EQ(heard(), Said{"reads"});
        EXPECT_TRUE(m.unread(handlers::ChannelId{11})) << "the other server keeps its read marks";
        EXPECT_TRUE(m.unread(handlers::ChannelId{20}));
    }

    TEST_F(MessagesTest, AChannelMessageRaisesItsChannelsMark) {
        m.reads(kServer, {channel_read(10, 5, 5), channel_read(11, 8, 8)});
        said.clear();
        m.received(channel_message(9, 7, "theirs", 11));
        EXPECT_TRUE(m.unread(handlers::ChannelId{11}));
        EXPECT_EQ(heard(), Said{"reads"});
        m.received(channel_message(9, 7, "edited", 11));
        EXPECT_EQ(heard(), Said{"reads"}) << "the latest preview changed";
        EXPECT_EQ(m.channel_reads().at(kServer).back().last_message->content, "edited");
        m.received(channel_message(4, 7, "an old one", 11));
        EXPECT_TRUE(heard().empty()) << "the mark did not move";

        m.received(channel_message(12, 1, "ours", 11));
        EXPECT_FALSE(m.unread(handlers::ChannelId{11})) << "what we wrote is read";
        EXPECT_EQ(heard(), Said{"reads"});

        m.received(channel_message(13, 7, "no mark held", 12));
        EXPECT_FALSE(m.unread(handlers::ChannelId{12}));
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, ConversationsAreReplacedAndKeptLatestFirst) {
        EXPECT_FALSE(m.direct_unread());
        m.directs({conversation(7, 20, 20), conversation(8, 10, 10)});
        EXPECT_EQ(heard(), Said{"directs"});
        EXPECT_FALSE(m.direct_unread());
        m.directs({conversation(7, 20, 20), conversation(8, 10, 10)});
        EXPECT_TRUE(heard().empty());

        m.received(direct_message(30, 9, 1, "from a stranger"));
        auto stranger = conversation(9, 30, 0);
        stranger.last_message = handlers::MessagePreview{.author_id = handlers::UserId{9},
                                                         .content = "from a stranger",
                                                         .created_at = "2026-10-14T12:00:00Z"};
        EXPECT_EQ(m.conversations(), (std::vector{stranger, conversation(7, 20, 20), conversation(8, 10, 10)}));
        EXPECT_TRUE(m.unread(handlers::UserId{9}));
        EXPECT_FALSE(m.unread(kPeer));
        EXPECT_TRUE(m.direct_unread());
        EXPECT_EQ(heard(), Said{"directs"});

        m.received(direct_message(31, 1, 8, "ours from another device"));
        auto ours = conversation(8, 31, 31);
        ours.last_message = handlers::MessagePreview{.author_id = kSelf,
                                                     .content = "ours from another device",
                                                     .created_at = "2026-10-14T12:00:00Z"};
        EXPECT_EQ(m.conversations(), (std::vector{ours, stranger, conversation(7, 20, 20)}));
        EXPECT_FALSE(m.unread(handlers::UserId{8}));
        EXPECT_EQ(heard(), Said{"directs"});

        m.received(direct_message(30, 9, 1, "edited"));
        EXPECT_EQ(heard(), Said{"directs"});
        EXPECT_EQ(m.conversations()[1].last_message->content, "edited");
        m.received(direct_message(15, 7, 1, "an old one edited"));
        EXPECT_TRUE(heard().empty());
        m.received(direct_message(40, 5, 6, "not ours"));
        EXPECT_EQ(m.conversations().size(), 3u);
        EXPECT_TRUE(heard().empty());

        m.directs({});
        EXPECT_FALSE(m.direct_unread());
        EXPECT_EQ(heard(), Said{"directs"});
    }

    TEST_F(MessagesTest, LivePreviewsAreBoundedAndDeletedWithTheirMessages) {
        std::string content;
        for (int i = 0; i < 300; ++i) content += "Я";
        auto message = direct_message(30, kPeer.value, kSelf.value, content);
        message.attachments = {attachment(kFile.value)};
        m.received(message);
        ASSERT_EQ(m.conversations().size(), 1u);
        const auto& preview = m.conversations().front().last_message;
        ASSERT_TRUE(preview);
        EXPECT_EQ(preview->content, content.substr(0, 512));
        EXPECT_EQ(preview->author_id, kPeer);
        EXPECT_EQ(preview->created_at, message.created_at);
        EXPECT_TRUE(preview->has_attachments);
        EXPECT_EQ(heard(), Said{"directs"});

        m.deleted(message.id);
        EXPECT_FALSE(m.conversations().front().last_message);
        EXPECT_EQ(heard(), Said{"directs"});
        m.deleted(message.id);
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, DetailedReadCacheCannotOverrideAuthoritativeServerUnread) {
        const handlers::ServerId other{3};
        m.reads(kServer, {channel_read(10, 5, 5), channel_read(11, 7, 2)});
        m.reads(other, {channel_read(20, 3, 0)});
        EXPECT_TRUE(m.unread_servers().empty());
        m.unread_servers({kServer, other});
        EXPECT_EQ(m.unread_servers(), (std::set{kServer, other}));
        EXPECT_EQ(m.open_channel(), std::nullopt);
        EXPECT_TRUE(pending_actions().empty());
        m.reads(kServer, {channel_read(10, 5, 5), channel_read(11, 7, 7)});
        EXPECT_EQ(m.unread_servers(), (std::set{kServer, other}));
        m.reads(other, {});
        EXPECT_EQ(m.unread_servers(), (std::set{kServer, other}));
    }

    TEST_F(MessagesTest, GlobalServerUnreadSnapshotsReplaceUnopenedServerState) {
        const handlers::ServerId other{3};
        m.unread_servers({kServer, other});
        EXPECT_EQ(m.unread_servers(), (std::set{kServer, other}));
        EXPECT_EQ(heard(), Said{"reads"});
        EXPECT_EQ(m.open_channel(), std::nullopt);
        EXPECT_TRUE(pending_actions().empty());
        m.unread_servers({other, kServer});
        EXPECT_TRUE(heard().empty());

        m.unread_servers({other});
        EXPECT_EQ(m.unread_servers(), std::set{other});
        EXPECT_EQ(heard(), Said{"reads"});
        m.servers({handlers::ServerSummary{.id = kServer}});
        EXPECT_TRUE(m.unread_servers().empty());
        EXPECT_EQ(heard(), Said{"reads"});
        m.unread_servers({other});
        m.end();
        heard();
        m.unread_servers({kServer});
        EXPECT_TRUE(m.unread_servers().empty());
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, ServerUnreadWaitsForTheAuthoritativeReadClearAfterSeeingLocalHistory) {
        m.reads(kServer, {channel_read(10, 8, 4)});
        m.unread_servers({kServer});
        open({8, 7});
        m.seen(handlers::MessageId{8});
        EXPECT_FALSE(m.unread(kChannel));
        EXPECT_EQ(m.unread_servers(), std::set{kServer});
        api.done(read_put(8));
        heard();
        m.unread_servers({});
        EXPECT_TRUE(m.unread_servers().empty());
        EXPECT_EQ(heard(), Said{"reads"});
    }

    TEST_F(MessagesTest, GlobalVisibilityUpdatesDoNotChangePersistedChannelReadMarkers) {
        m.reads(kServer, {channel_read(10, 8, 4), channel_read(11, 9, 6)});
        m.unread_servers({kServer});
        m.unread_servers({});
        EXPECT_TRUE(m.unread_servers().empty());
        m.received(channel_message(8, kPeer.value, "old"));
        EXPECT_TRUE(m.unread_servers().empty());
        m.unread_servers({kServer});
        EXPECT_EQ(m.unread_servers(), std::set{kServer});
        EXPECT_TRUE(m.unread(kChannel));
        EXPECT_TRUE(m.unread(handlers::ChannelId{11}));
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(m.read_before_open(), 4);
    }

    TEST_F(MessagesTest, OpeningRemembersWhatWasReadBefore) {
        EXPECT_EQ(m.read_before_open(), 0);
        m.reads(kServer, {channel_read(10, 5, 3)});
        m.directs({conversation(7, 20, 12)});
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(m.read_before_open(), 3);
        m.reads(kServer, {channel_read(10, 5, 5)});
        EXPECT_EQ(m.read_before_open(), 3) << "as it was when the place was opened";
        m.open_direct(kPeer);
        EXPECT_EQ(m.read_before_open(), 12);
        m.open_direct(handlers::UserId{8});
        EXPECT_EQ(m.read_before_open(), 0) << "unknown";
        m.open_channel(kServer, handlers::ChannelId{11});
        EXPECT_EQ(m.read_before_open(), 0);
        m.close();
        EXPECT_EQ(m.read_before_open(), 0);
    }

    TEST_F(MessagesTest, NothingUnreadOnOpeningLeavesNoMarkForLaterMessages) {
        m.reads(kServer, {channel_read(10, 5, 5)});
        open({5, 4});
        EXPECT_EQ(m.read_before_open(), 0);
        m.received(channel_message(6, kPeer.value, "live"));
        EXPECT_EQ(m.read_before_open(), 0);

        m.reads(kServer, {channel_read(11, 9, 7)});
        m.open_channel(kServer, handlers::ChannelId{11});
        api.answer(history(0, handlers::ChannelId{11}), page({9, 8, 7}));
        EXPECT_EQ(m.read_before_open(), 7) << "unread at opening";
    }

    TEST_F(MessagesTest, SeeingANewerMessageMarksItReadHereAndOnTheServer) {
        m.reads(kServer, {channel_read(10, 5, 2)});
        open({5, 4, 3});
        EXPECT_TRUE(m.unread(kChannel));
        m.seen(handlers::MessageId{5});
        EXPECT_FALSE(m.unread(kChannel));
        EXPECT_EQ(heard(), Said{"reads"});
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), std::vector{read_put(5)});

        m.seen(handlers::MessageId{5});
        m.seen(handlers::MessageId{4});
        EXPECT_EQ(pending_actions().size(), 1u) << "not above the mark";
        EXPECT_TRUE(heard().empty());
        api.done(read_put(5));
        EXPECT_TRUE(pending_actions().empty());
    }

    TEST_F(MessagesTest, SeenNeedsAnOpenPlace) {
        m.reads(kServer, {channel_read(10, 5, 2)});
        said.clear();
        m.seen(handlers::MessageId{5});
        EXPECT_TRUE(m.unread(kChannel));
        EXPECT_TRUE(pending_actions().empty());
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, MarksOnTheirWayAreCoalescedToTheLatest) {
        m.reads(kServer, {channel_read(10, 9, 2)});
        open({9, 8, 7});
        m.seen(handlers::MessageId{7});
        m.seen(handlers::MessageId{8});
        m.seen(handlers::MessageId{9});
        EXPECT_EQ(heard(), (Said{"reads", "reads", "reads"}));
        EXPECT_FALSE(m.unread(kChannel));
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), std::vector{read_put(7)});
        api.fail(read_put(7), 500);
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), std::vector{read_put(9)}) << "only the latest follows";
        EXPECT_TRUE(heard().empty()) << "a failure is only logged";
        api.done(read_put(9));
        EXPECT_TRUE(pending_actions().empty());
        EXPECT_FALSE(m.unread(kChannel));
    }

    TEST_F(MessagesTest, ADirectConversationIsMarkedReadTheSameWay) {
        m.directs({conversation(7, 9, 4)});
        open_direct({9, 8});
        EXPECT_TRUE(m.unread(kPeer));
        m.seen(handlers::MessageId{9});
        EXPECT_FALSE(m.unread(kPeer));
        EXPECT_FALSE(m.direct_unread());
        EXPECT_EQ(heard(), Said{"directs"});
        EXPECT_EQ(api.asked<handlers::DmReadPut>(), std::vector{direct_read(9)});
    }

    TEST_F(MessagesTest, AMarkWeDoNotHoldIsStillSentOnce) {
        open({5, 4});
        m.seen(handlers::MessageId{5});
        m.seen(handlers::MessageId{5});
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), std::vector{read_put(5)});
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, ASnapshotDoesNotMoveOurOwnMarkBack) {
        m.reads(kServer, {channel_read(10, 5, 2)});
        open({5, 4});
        m.seen(handlers::MessageId{5});
        said.clear();
        m.reads(kServer, {channel_read(10, 5, 2)});
        EXPECT_FALSE(m.unread(kChannel));
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, LeavingAPlaceSendsTheMarkThatWaited) {
        open({9, 8, 7});
        m.seen(handlers::MessageId{7});
        m.seen(handlers::MessageId{9});
        m.open_direct(kPeer);
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), (std::vector{read_put(7), read_put(9)}));
        api.done(read_put(7));
        api.done(read_put(9));
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
        EXPECT_TRUE(api.asked<handlers::DmReadPut>().empty());
    }

    TEST_F(MessagesTest, CanSendOnlyWhenThereIsSomethingToSendSomewhere) {
        EXPECT_FALSE(m.can_send("hi")) << "no place";
        open();
        EXPECT_TRUE(m.can_send("hi"));
        EXPECT_FALSE(m.can_send(""));
        EXPECT_FALSE(m.can_send(" \n "));
        EXPECT_FALSE(m.can_send(std::string(4001, 'a')));
        EXPECT_TRUE(m.can_send(std::string(4000, 'a')));

        m.attach("/tmp/a.png", "a.png", 100);
        EXPECT_FALSE(m.can_send("hi")) << "an upload is on its way";
        api.answer(upload("/tmp/a.png", "a.png"), attachment(31));
        EXPECT_TRUE(m.can_send("hi"));
        EXPECT_TRUE(m.can_send("")) << "an attachment alone";
        m.detach(m.uploads().front().id);
        m.attach("/tmp/b.png", "b.png", 0);
        EXPECT_FALSE(m.can_send("")) << "a failed upload is not an attachment";
        EXPECT_TRUE(m.can_send("hi"));

        m.send("hi");
        EXPECT_FALSE(m.can_send("again")) << "sending";
        api.answer(create("hi"), channel_message(6, 1, "hi"));
        EXPECT_FALSE(m.can_send("again")) << "cooling";
        wakes.back().second();
        EXPECT_TRUE(m.can_send("again"));
    }

    TEST_F(MessagesTest, ABlockedPeerCannotBeWrittenTo) {
        m.block(kPeer);
        api.done(handlers::BlockPut{.user_id = kPeer});
        open_direct();
        EXPECT_FALSE(m.can_send("hi"));
        m.send("hi");
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        m.unblock(kPeer);
        api.done(handlers::BlockDelete{.user_id = kPeer});
        EXPECT_TRUE(m.can_send("hi"));
        m.block(kPeer);
        api.done(handlers::BlockPut{.user_id = kPeer});
        open();
        EXPECT_TRUE(m.can_send("hi")) << "a channel is not a conversation with them";
    }

    TEST_F(MessagesTest, TextOnlyLeavesReadyAndInFlightUploadsForTheNextSend) {
        open();
        attach_ready(31, "a.png");
        m.attach("/tmp/b.png", "b.png", 100);
        EXPECT_FALSE(m.can_send("hi"));
        EXPECT_FALSE(m.can_send(" ", false));
        EXPECT_TRUE(m.can_send("hi", false));
        m.send("hi", false);
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{create("hi")});
        api.answer(upload("/tmp/b.png", "b.png"), attachment(32));
        api.answer(create("hi"), channel_message(6, 1, "hi"));
        ASSERT_EQ(m.uploads().size(), 2u);
        wakes.back().second();
        m.send("");
        api.answer(create("", {31, 32}), channel_message(7, 1, ""));
        EXPECT_TRUE(m.uploads().empty());
    }

    TEST_F(MessagesTest, SendingPostsTheTextAsTypedWithTheReadyAttachments) {
        open({5});
        attach_ready(31, "a.png");
        attach_ready(32, "b.png");
        m.attach("/tmp/empty", "empty", 0);
        said.clear();

        m.send("  hi there \n");
        EXPECT_EQ(m.sending(), M::Sending::Sending);
        EXPECT_EQ(heard(), (Said{"conversation", "composer"}));
        ASSERT_NE(m.pending_message(), nullptr);
        EXPECT_EQ(m.pending_message()->content, "  hi there \n");
        EXPECT_EQ(m.pending_message()->attachments.size(), 2u);
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{create("  hi there \n", {31, 32})});
        m.send("again");
        EXPECT_EQ(pending_actions().size(), 1u);

        auto sent = channel_message(6, 1, "hi there");
        sent.attachments = {attachment(31), attachment(32)};
        api.answer(create("  hi there \n", {31, 32}), sent);
        EXPECT_EQ(m.pending_message(), nullptr);
        EXPECT_EQ(ids(), (Ids{6, 5}));
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_EQ(m.sending(), M::Sending::Cooling);
        EXPECT_EQ(heard(), (Said{"conversation", "sent", "composer"}));

        ASSERT_EQ(wakes.size(), 1u);
        EXPECT_EQ(wakes.front().first, now + message_config::kSendPause);
        m.send("too soon");
        EXPECT_TRUE(pending_actions().empty());
        wakes.front().second();
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        EXPECT_EQ(heard(), Said{"composer"});
        wakes.front().second();
        EXPECT_TRUE(heard().empty()) << "the pause ended once";
    }

    TEST_F(MessagesTest, FailedSendRemovesThePendingRowAndKeepsTheDraftSendable) {
        open({5});
        m.send("hi");
        ASSERT_NE(m.pending_message(), nullptr);
        EXPECT_EQ(m.pending_message()->author_id, kSelf);
        EXPECT_EQ(m.pending_message()->channel_id, kChannel);
        api.fail(create("hi"), 500);
        EXPECT_EQ(m.pending_message(), nullptr);
        EXPECT_TRUE(m.can_send("hi"));
        EXPECT_EQ(ids(), (Ids{5}));
    }

    TEST_F(MessagesTest, GatewayEchoReplacesThePendingRowBeforeTheHttpAnswer) {
        open({5});
        m.send("hi");
        ASSERT_NE(m.pending_message(), nullptr);
        const auto sent = channel_message(6, kSelf.value, "hi");
        m.received(sent);
        EXPECT_EQ(m.pending_message(), nullptr);
        EXPECT_EQ(ids(), (Ids{6, 5}));
        said.clear();
        api.fail(create("hi"), 500);
        EXPECT_EQ(ids(), (Ids{6, 5}));
        EXPECT_EQ(m.sending(), M::Sending::Cooling);
        EXPECT_EQ(heard(), (Said{"sent", "composer"}));
    }

    TEST_F(MessagesTest, SavedMessagesSyncWithoutNotifyingTheAuthor) {
        m.open_direct(kSelf);
        api.answer(direct_history(0, kSelf), handlers::MessagePage{});
        const handlers::DmMessagesCreate save{.user_id = kSelf, .body = body("note")};
        m.send("note");
        ASSERT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{save});
        api.answer(save, direct_message(6, kSelf.value, kSelf.value, "note"));
        m.received(direct_message(7, kSelf.value, kSelf.value, "another device"));
        EXPECT_EQ(ids(), (Ids{7, 6}));
        EXPECT_FALSE(m.unread(kSelf));
        EXPECT_TRUE(incoming.empty());
        m.typing(true);
        EXPECT_TRUE(api.asked<handlers::DmTyping>().empty());
    }

    TEST_F(MessagesTest, LogReportSendsZipAndOptionalTextWithoutTouchingTheComposer) {
        open({5});
        m.reply(handlers::MessageId{5});
        const auto composing = m.composing();
        attach_ready(45, "draft");
        const auto uploads = m.uploads();
        for (const std::string& description : {std::string{}, std::string{"broken audio"}}) {
            const api::File file{.name = "driscord-logs.zip",
                                 .bytes = {},
                                 .mime_type = "application/zip",
                                 .field_name = "file",
                                 .path = "/tmp/logs.zip"};
            std::optional<std::expected<void, api::Failure>> done;
            m.send_report(file, description, [&](auto result) { done = std::move(result); });
            const handlers::UsersList search{.body = {.query = "admin", .limit = 100}};
            ASSERT_EQ(api.asked<handlers::UsersList>(), std::vector{search});
            api.answer(search, {test_support::user(9, "admin2", 1, "admin"), test_support::user(7, "Admin")});
            const handlers::LogReportsCreate upload{.file = file};
            ASSERT_EQ(api.count(upload), 1u);
            api.answer(upload, attachment(44));
            const handlers::DmMessagesCreate create{.user_id = kPeer, .body = body(description, {44})};
            ASSERT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{create});
            EXPECT_FALSE(done.has_value());
            api.answer(create, direct_message(70, kSelf.value, kPeer.value, description));
            ASSERT_TRUE(done);
            EXPECT_TRUE(done->has_value());
            EXPECT_EQ(m.open_channel(), kChannel);
            EXPECT_EQ(m.composing(), composing);
            EXPECT_EQ(m.uploads(), uploads);
        }
    }

    TEST_F(MessagesTest, LogReportStopsOnLookupUploadAndSendErrors) {
        const api::File file{.name = "driscord-logs.zip", .bytes = {}, .mime_type = {}, .path = "/tmp/logs.zip"};
        const handlers::UsersList search{.body = {.query = "admin", .limit = 100}};
        const handlers::LogReportsCreate upload{.file = file};
        for (int stage = 0; stage < 4; ++stage) {
            std::optional<std::expected<void, api::Failure>> done;
            m.send_report(file, "problem", [&](auto result) { done = std::move(result); });
            if (stage == 0) {
                api.fail(search, 500);
            } else if (stage == 1) {
                api.answer(search, {test_support::user(9, "admin2", 1, "admin")});
            } else {
                api.answer(search, {test_support::user(7, "admin")});
                if (stage == 2)
                    api.fail(upload, 413);
                else {
                    api.answer(upload, attachment(44));
                    api.fail(handlers::DmMessagesCreate{.user_id = kPeer, .body = body("problem", {44})}, 403);
                }
            }
            ASSERT_TRUE(done);
            ASSERT_FALSE(done->has_value());
            if (stage == 1)
                EXPECT_EQ(done->error().code, "log_report_admin_missing");
            else
                EXPECT_EQ(done->error().status, stage == 0 ? 500 : stage == 2 ? 413 : 403);
            EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
            EXPECT_TRUE(api.asked<handlers::LogReportsCreate>().empty());
        }
    }

    TEST_F(MessagesTest, DirectSendKeepsTheReasonAtThePresentationBoundary) {
        std::optional<api::Failure> shown;
        auto callbacks = listener(said, incoming);
        callbacks.failed = [&](M::Problem problem, const api::Failure& failure) {
            EXPECT_EQ(problem, M::Problem::Refused);
            shown = failure;
        };
        M detailed{kSelf, handlers::RestApi{api}, ports(), std::move(callbacks)};
        detailed.send_direct(kPeer, "hi");
        const api::Failure failure{.fault = api::Fault::Forbidden,
                                   .status = 403,
                                   .code = "direct_message_refused",
                                   .message = "Вы не можете написать этому пользователю."};
        api.reply(encode(handlers::DmMessagesCreate{.user_id = kPeer, .body = body("hi")}), {.failure = failure});
        ASSERT_TRUE(shown);
        EXPECT_EQ(*shown, failure);
    }

    TEST_F(MessagesTest, LogReportKeepsTheServersLocalizedRejection) {
        const api::File file{.name = "logs.zip", .bytes = "zip", .mime_type = "application/zip"};
        std::optional<std::expected<void, api::Failure>> done;
        m.send_report(file, "problem", [&](auto reply) { done = std::move(reply); });
        api.answer(handlers::UsersList{.body = {.query = "admin", .limit = 100}}, {test_support::user(7, "admin")});
        const api::Failure failure{.fault = api::Fault::Refused,
                                   .status = 413,
                                   .code = "log_report_too_large",
                                   .message = "Архив слишком большой: предел 300 МиБ."};
        api.reply(encode(handlers::LogReportsCreate{.file = file}), {.failure = failure});
        ASSERT_TRUE(done);
        ASSERT_FALSE(done->has_value());
        EXPECT_EQ(done->error(), failure);
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
    }

    TEST_F(MessagesTest, LogReportRejectsOverlongDescriptionsBeforeUploading) {
        std::optional<std::expected<void, api::Failure>> done;
        m.send_report({.name = "driscord-logs.zip", .bytes = {}, .mime_type = {}, .path = "/tmp/logs.zip"},
                      std::string(100000, 'x'),
                      [&](auto result) { done = std::move(result); });
        ASSERT_TRUE(done);
        ASSERT_FALSE(done->has_value());
        EXPECT_EQ(done->error().code, "log_report_description_too_long");
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty());
    }

    TEST_F(MessagesTest, EndingSessionAbortsReportUpload) {
        const api::File file{.name = "driscord-logs.zip", .bytes = {}, .mime_type = {}, .path = "/tmp/logs.zip"};
        bool completed = false;
        m.send_report(file, "", [&](auto) { completed = true; });
        const handlers::UsersList search{.body = {.query = "admin", .limit = 100}};
        api.answer(search, {test_support::user(7, "admin")});
        const handlers::LogReportsCreate upload{.file = file};
        const auto options = api.options(upload);
        ASSERT_TRUE(options && options->transfer && options->transfer->abort);
        m.end();
        api.answer(upload, attachment(44));
        EXPECT_FALSE(completed);
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
    }

    TEST_F(MessagesTest, EndingSessionPreventsLateReportUpload) {
        bool completed = false;
        m.send_report({.name = "driscord-logs.zip", .bytes = {}, .mime_type = {}, .path = "/tmp/logs.zip"},
                      "",
                      [&](auto) { completed = true; });
        const handlers::UsersList search{.body = {.query = "admin", .limit = 100}};
        m.end();
        api.answer(search, {test_support::user(7, "admin")});
        EXPECT_FALSE(completed);
        EXPECT_TRUE(api.asked<handlers::LogReportsCreate>().empty());
    }

    TEST_F(MessagesTest, SavingToSelfKeepsTheOpenConversation) {
        open();
        const handlers::DmMessagesCreate save{.user_id = kSelf, .body = body("note")};
        m.send_direct(kSelf, "note");
        ASSERT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{save});
        api.answer(save, direct_message(6, kSelf.value, kSelf.value, "note"));
        EXPECT_EQ(m.open_channel(), kChannel);
        EXPECT_FALSE(m.unread(kSelf));
        EXPECT_TRUE(incoming.empty());
    }

    TEST_F(MessagesTest, SendingToAPeerStartsTheConversationAndMarksItRead) {
        open_direct();
        m.send("hi");
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{direct_create("hi")});
        said.clear();
        api.answer(direct_create("hi"), direct_message(6, 1, 7, "hi"));
        EXPECT_EQ(ids(), Ids{6});
        auto expected = conversation(7, 6, 6);
        expected.last_message =
            handlers::MessagePreview{.author_id = kSelf, .content = "hi", .created_at = "2026-10-14T12:00:00Z"};
        EXPECT_EQ(m.conversations(), std::vector{expected});
        EXPECT_FALSE(m.unread(kPeer));
        EXPECT_EQ(heard(), (Said{"conversation", "directs", "sent", "composer"}));
        m.received(direct_message(6, 1, 7, "hi"));
        EXPECT_TRUE(heard().empty()) << "the gateway brings the same message";
    }

    TEST_F(MessagesTest, OnlyNewDirectAndChannelMessagesFromOthersAreIncoming) {
        m.directs({conversation(kPeer.value, 4, 4)});
        m.received(direct_message(5, kPeer.value, kSelf.value, "hi"));
        m.received(direct_message(5, kPeer.value, kSelf.value, "hi"));
        m.received(direct_message(3, kPeer.value, kSelf.value, "older"));
        m.received(direct_message(6, kSelf.value, kPeer.value, "mine"));
        m.received(channel_message(7, kPeer.value, "in a channel"));
        auto edited = direct_message(8, kPeer.value, kSelf.value, "fixed");
        edited.edited_at = "2026-10-14T12:01:00Z";
        m.received(edited);
        EXPECT_EQ(incoming, (Ids{5, 7}));
    }

    TEST_F(MessagesTest, DirectCallsAndGroupMembershipRowsDoNotTriggerMessageAlerts) {
        m.directs({conversation(kPeer.value, 4, 4)});
        m.groups({group_conversation()});

        auto call = direct_message(5, kPeer.value, kSelf.value, "Call ended");
        call.kind = handlers::MessageKind::Call;
        call.call = handlers::CallHistory{.id = handlers::PrivateCallId{12},
                                          .version = 1,
                                          .state = handlers::PrivateCallState::Ended};
        m.received(call);

        auto joined = group_message(6);
        joined.kind = handlers::MessageKind::MemberJoin;
        m.received(joined);

        EXPECT_TRUE(incoming.empty());
        EXPECT_TRUE(m.unread(kPeer)) << "call history remains in the DM unread state";
        EXPECT_EQ(m.groups().front().last_message_id, 6);
        EXPECT_TRUE(m.direct_unread()) << "the membership row still advances group unread state";

        m.received(direct_message(7, kPeer.value, kSelf.value, "ordinary text"));
        EXPECT_EQ(incoming, Ids{7});
    }

    TEST_F(MessagesTest, AMutedConversationNeitherNotifiesNorCountsAsUnread) {
        m.directs({conversation(kPeer.value, 4, 4)});
        heard();
        m.mute(kPeer, true);
        EXPECT_EQ(heard(), Said{"directs"});
        EXPECT_TRUE(m.muted(kPeer));
        m.mute(kPeer, true);
        EXPECT_TRUE(heard().empty());

        m.received(direct_message(5, kPeer.value, kSelf.value, "hi"));
        EXPECT_TRUE(incoming.empty());
        EXPECT_TRUE(m.unread(kPeer)) << "the list still shows it";
        EXPECT_FALSE(m.direct_unread());

        m.mute(kPeer, false);
        EXPECT_TRUE(m.direct_unread());
        m.received(direct_message(6, kPeer.value, kSelf.value, "again"));
        EXPECT_EQ(incoming, Ids{6});
    }

    TEST_F(MessagesTest, MutingAGroupKeepsItsUnreadMessagesAndDoesNotMuteTheSameUserId) {
        m.groups({group_conversation()});
        m.mute(kGroup, true);
        EXPECT_TRUE(m.muted(kGroup));
        EXPECT_FALSE(m.muted(handlers::UserId{kGroup.value}));
        EXPECT_FALSE(m.direct_unread());
        m.received(group_message(6));
        EXPECT_TRUE(incoming.empty());
        EXPECT_EQ(m.groups().front().last_message_id, 6);
        EXPECT_EQ(m.groups().front().last_read_id, 2);

        m.received(direct_message(7, kGroup.value, kSelf.value, "direct"));
        EXPECT_EQ(incoming, Ids{7});
        EXPECT_TRUE(m.direct_unread());
        m.mute(handlers::UserId{kGroup.value}, true);
        EXPECT_FALSE(m.direct_unread());
        m.mute(kGroup, false);
        EXPECT_TRUE(m.direct_unread());
        m.received(group_message(8));
        EXPECT_EQ(incoming, (Ids{7, 8}));
    }

    TEST_F(MessagesTest, GroupSettingsSerializeChangesAndKeepFailuresRetryable) {
        m.groups({group_conversation()});
        m.open_group(kGroup);
        api.answer(handlers::ConversationGet{.conversation_id = kGroup}, group_conversation());
        api.answer(group_history(), handlers::MessagePage{.messages = {}, .has_more = false});
        m.rename_group("   ");
        m.rename_group(std::string(101, 'a'));
        EXPECT_FALSE(m.group_saving());
        EXPECT_TRUE(api.asked<handlers::ConversationUpdate>().empty());
        m.rename_group("  Renamed  ");
        EXPECT_TRUE(m.group_saving());
        const handlers::ConversationUpdate rename{.conversation_id = kGroup, .body = {.name = "Renamed"}};
        EXPECT_EQ(api.asked<handlers::ConversationUpdate>(), std::vector{rename});
        m.rename_group("Duplicate");
        m.add_group_members({handlers::UserId{10}});
        m.leave_group();
        EXPECT_EQ(api.asked<handlers::ConversationUpdate>().size(), 1u);
        EXPECT_TRUE(api.asked<handlers::ConversationMembersAdd>().empty());
        EXPECT_TRUE(api.asked<handlers::ConversationLeave>().empty());
        api.fail(rename, 500);
        EXPECT_FALSE(m.group_saving());
        EXPECT_EQ(m.open_group(), kGroup);
        EXPECT_EQ(m.groups().front().name, "Friends");
        m.leave_group();
        EXPECT_TRUE(m.group_saving());
        api.fail(handlers::ConversationLeave{.conversation_id = kGroup}, 500);
        EXPECT_FALSE(m.group_saving());
        EXPECT_EQ(m.open_group(), kGroup);
        m.leave_group();
        api.done(handlers::ConversationLeave{.conversation_id = kGroup});
        EXPECT_FALSE(m.open_group());
        EXPECT_TRUE(m.groups().empty());
    }

    TEST_F(MessagesTest, ADirectMessageToAnyPeerKeepsTheOpenChannel) {
        open();
        m.send_direct(kPeer, "join");
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{direct_create("join")});
        api.answer(direct_create("join"), direct_message(6, kSelf.value, kPeer.value, "join"));
        EXPECT_EQ(m.open_channel(), kChannel);
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        auto expected = conversation(kPeer.value, 6, 6);
        expected.last_message =
            handlers::MessagePreview{.author_id = kSelf, .content = "join", .created_at = "2026-10-14T12:00:00Z"};
        EXPECT_EQ(m.conversations(), std::vector{expected});
        EXPECT_EQ(heard(), Said{"directs"});
        m.send_direct(kPeer, "again");
        api.fail(direct_create("again"), 403);
        EXPECT_EQ(heard(), Said{"notice refused"});
        EXPECT_TRUE(incoming.empty());
    }

    TEST_F(MessagesTest, TooFastKeepsTheDraftAndCoolsDown) {
        open();
        attach_ready(31);
        m.send("hi");
        said.clear();
        api.fail(create("hi", {31}), 429);
        EXPECT_EQ(m.sending(), M::Sending::Cooling);
        EXPECT_EQ(m.uploads().size(), 1u);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_EQ(heard(), (Said{"conversation", "composer", "notice too fast"}));
        ASSERT_EQ(wakes.size(), 1u);
        EXPECT_EQ(wakes.front().first, now + message_config::kSendPause);
        wakes.front().second();
        EXPECT_EQ(m.sending(), M::Sending::Idle);

        m.send("hi");
        api.fail(create("hi", {31}), 429);
        ASSERT_EQ(wakes.size(), 2u);
        wakes.front().second();
        EXPECT_EQ(m.sending(), M::Sending::Cooling) << "an earlier pause's timer";
        wakes.back().second();
        EXPECT_EQ(m.sending(), M::Sending::Idle);
    }

    TEST_F(MessagesTest, ARefusedOrFailedSendIsReportedAndCanBeRepeated) {
        open();
        m.send("hi");
        said.clear();
        api.fail(create("hi"), 403);
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        EXPECT_EQ(heard(), (Said{"conversation", "composer", "notice refused"}));

        m.send("hi");
        said.clear();
        api.fail(create("hi"), 500);
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        EXPECT_EQ(heard(), (Said{"conversation", "composer", "notice send failed"}));

        m.send("hi");
        said.clear();
        api.fail(create("hi"));
        EXPECT_EQ(heard(), (Said{"conversation", "composer", "notice send failed"}));
        EXPECT_TRUE(wakes.empty());
        EXPECT_TRUE(m.can_send("hi"));
    }

    TEST_F(MessagesTest, ASendAnsweredAfterLeavingThePlaceChangesNothing) {
        open();
        m.send("hi");
        m.open_direct(kPeer);
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        said.clear();
        api.answer(create("hi"), channel_message(6, 1, "hi"));
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        EXPECT_TRUE(heard().empty()) << "the draft now belongs to another place";
        EXPECT_TRUE(wakes.empty());

        api.answer(direct_history(), direct_page({}));
        m.send("there");
        m.close();
        said.clear();
        api.fail(direct_create("there"), 403);
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, ThePauseOutlivesThePlace) {
        open();
        m.send("hi");
        api.answer(create("hi"), channel_message(6, 1, "hi"));
        open_direct();
        EXPECT_EQ(m.sending(), M::Sending::Cooling);
        EXPECT_FALSE(m.can_send("there"));
        wakes.back().second();
        EXPECT_TRUE(m.can_send("there"));
        EXPECT_EQ(heard(), Said{"composer"});
    }

    TEST_F(MessagesTest, AnUploadAddedWhileSendingStays) {
        open();
        attach_ready(31);
        m.send("hi");
        m.attach("/tmp/late.png", "late.png", 100);
        api.answer(create("hi", {31}), channel_message(6, 1, "hi"));
        ASSERT_EQ(m.uploads().size(), 1u);
        EXPECT_EQ(m.uploads().front().name, "late.png");
        EXPECT_EQ(api.aborted(upload("/tmp/late.png", "late.png")), 0u);
    }

    TEST_F(MessagesTest, OnlyOurHeldMessageWithANewSendableTextIsEdited) {
        open({6, 5});
        m.received(channel_message(7, 1, "mine"));
        auto pictured = channel_message(8, 1, "caption");
        pictured.attachments = {attachment(31)};
        m.received(pictured);
        said.clear();

        m.edit(handlers::MessageId{99}, "x");
        m.edit(handlers::MessageId{6}, "not mine");
        m.edit(handlers::MessageId{7}, "mine");
        m.edit(handlers::MessageId{7}, "  mine \n");
        m.edit(handlers::MessageId{7}, "");
        m.edit(handlers::MessageId{7}, "   ");
        m.edit(handlers::MessageId{7}, std::string(4001, 'a'));
        EXPECT_TRUE(pending_actions().empty());

        m.edit(handlers::MessageId{7}, " better ");
        EXPECT_EQ(api.asked<handlers::ChannelMessagesPatch>(), std::vector{patch(7, " better ")});
        EXPECT_EQ(m.messages()[1].content, "better");
        EXPECT_EQ(heard(), Said{"conversation"});
        auto edited = channel_message(7, 1, "better");
        edited.edited_at = "2026-10-14T12:01:00Z";
        api.answer(patch(7, " better "), edited);
        EXPECT_EQ(m.messages()[1], edited);
        EXPECT_EQ(heard(), Said{"conversation"});

        m.edit(handlers::MessageId{8}, "");
        EXPECT_EQ(api.asked<handlers::ChannelMessagesPatch>(), std::vector{patch(8, "")})
            << "its attachments keep it sendable";
        EXPECT_EQ(m.messages().front().content, "");
        EXPECT_EQ(heard(), Said{"conversation"});
        api.fail(patch(8, ""), 403);
        EXPECT_EQ(m.messages().front().content, "caption");
        EXPECT_EQ(heard(), (Said{"conversation", "notice edit failed"}));
    }

    TEST_F(MessagesTest, EditingAndRemovingInAConversationUseItsOperations) {
        open_direct({5});
        m.received(direct_message(6, 1, 7, "mine"));
        m.edit(handlers::MessageId{6}, "better");
        m.remove(handlers::MessageId{6});
        const handlers::DmMessagesPatch patched{.user_id = kPeer,
                                                .message_id = handlers::MessageId{6},
                                                .body = {.content = "better"}};
        const handlers::DmMessagesDelete erased{.user_id = kPeer, .message_id = handlers::MessageId{6}};
        EXPECT_EQ(api.asked<handlers::DmMessagesPatch>(), std::vector{patched});
        EXPECT_EQ(api.asked<handlers::DmMessagesDelete>(), std::vector{erased});
    }

    TEST_F(MessagesTest, AHeldMessageIsRemovedWhenTheServerAgrees) {
        open({6, 5, 4});
        m.remove(handlers::MessageId{99});
        EXPECT_TRUE(pending_actions().empty()) << "not held";

        m.remove(handlers::MessageId{5});
        EXPECT_EQ(api.asked<handlers::ChannelMessagesDelete>(), std::vector{erase(5)});
        EXPECT_EQ(ids(), (Ids{6, 5, 4})) << "until the server agrees";
        api.done(erase(5));
        EXPECT_EQ(ids(), (Ids{6, 4}));
        EXPECT_EQ(heard(), Said{"conversation"});

        m.remove(handlers::MessageId{6});
        api.fail(erase(6), 403);
        EXPECT_EQ(ids(), (Ids{6, 4}));
        EXPECT_EQ(heard(), Said{"notice delete failed"});

        m.remove(handlers::MessageId{4});
        api.fail(erase(4), 404);
        EXPECT_EQ(ids(), Ids{6}) << "already gone there";
        EXPECT_EQ(heard(), Said{"conversation"});
    }

    TEST_F(MessagesTest, ReturningToACachedConversationAppliesDeletionButNotAnOldEditFailure) {
        open({6});
        m.received(channel_message(7, 1, "mine"));
        m.edit(handlers::MessageId{7}, "better");
        m.remove(handlers::MessageId{6});
        m.close();
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(api.count(history()), 0u);
        said.clear();
        api.fail(patch(7, "better"), 500);
        api.done(erase(6));
        EXPECT_EQ(ids(), Ids{7});
        EXPECT_EQ(m.messages().front().content, "mine");
        EXPECT_EQ(heard(), (Said{"conversation", "conversation"}));
    }

    TEST_F(MessagesTest, DoubleOptimisticEditBothFailingRollsBackToConfirmedText) {
        open({6});
        m.received(channel_message(7, 1, "original"));
        said.clear();

        m.edit(handlers::MessageId{7}, "first");
        EXPECT_EQ(m.messages().front().content, "first");
        m.edit(handlers::MessageId{7}, "second");
        EXPECT_EQ(m.messages().front().content, "second");
        said.clear();

        api.fail(patch(7, "first"), 500);
        EXPECT_EQ(m.messages().front().content, "second");
        EXPECT_EQ(heard(), Said{"notice edit failed"});

        api.fail(patch(7, "second"), 500);
        EXPECT_EQ(m.messages().front().content, "original");
        EXPECT_EQ(heard(), (Said{"conversation", "notice edit failed"}));

        // Reverse failure order also rolls back to the original confirmed text.
        m.edit(handlers::MessageId{7}, "third");
        m.edit(handlers::MessageId{7}, "fourth");
        said.clear();
        api.fail(patch(7, "fourth"), 500);
        EXPECT_EQ(m.messages().front().content, "original");
        EXPECT_EQ(heard(), (Said{"conversation", "notice edit failed"}));
        api.fail(patch(7, "third"), 500);
        EXPECT_EQ(m.messages().front().content, "original");
        EXPECT_EQ(heard(), Said{"notice edit failed"});
    }

    TEST_F(MessagesTest, OptimisticEditFailureAfterChannelSwitchRestoresOnlyContentWithoutClobberingPinned) {
        open({6});
        m.received(channel_message(7, 1, "original"));
        m.edit(handlers::MessageId{7}, "optimistic");
        EXPECT_EQ(m.messages().front().content, "optimistic");

        const handlers::ChannelMessagesPin pinOp{.server_id = kServer,
                                                 .channel_id = kChannel,
                                                 .message_id = handlers::MessageId{7},
                                                 .body = {.pinned = true}};
        m.pin(handlers::MessageId{7}, true);
        api.done(pinOp);
        EXPECT_TRUE(m.messages().front().pinned.value_or(false));

        m.open_direct(kPeer);
        said.clear();
        api.fail(patch(7, "optimistic"), 500);
        EXPECT_TRUE(heard().empty());

        m.open_channel(kServer, kChannel);
        ASSERT_FALSE(m.messages().empty());
        EXPECT_EQ(m.messages().front().id, handlers::MessageId{7});
        EXPECT_EQ(m.messages().front().content, "original");
        EXPECT_TRUE(m.messages().front().pinned.value_or(false));
    }

    TEST_F(MessagesTest, AttachingUploadsTheFileFromItsPath) {
        m.attach("/tmp/a.png", "a.png", 100);
        EXPECT_TRUE(m.uploads().empty()) << "no place";
        open();
        m.attach("/tmp/a.png", "a.png", 100);
        const auto op = upload("/tmp/a.png", "a.png");
        EXPECT_EQ(api.count(op), 1u);
        const M::Upload started{.id = 1,
                                .name = "a.png",
                                .size = 100,
                                .sent = 0,
                                .state = M::UploadState::Uploading,
                                .attachment = std::nullopt};
        EXPECT_EQ(m.uploads(), std::vector{started});
        EXPECT_EQ(heard(), Said{"composer"});
        const auto options = api.options(op);
        ASSERT_TRUE(options);
        EXPECT_TRUE(options->transfer);
        EXPECT_TRUE(options->save_to.empty());

        api.progress(op, 40, 120);
        EXPECT_EQ(m.uploads().front().sent, 40);
        EXPECT_EQ(heard(), Said{"composer"});
        api.progress(op, 40, 120);
        EXPECT_TRUE(heard().empty());
        api.progress(op, 120, 120);
        EXPECT_EQ(m.uploads().front().sent, 100) << "never beyond the file";
        said.clear();

        api.answer(op, attachment(31, "a.png", 90));
        EXPECT_EQ(m.uploads().front().state, M::UploadState::Ready);
        EXPECT_EQ(m.uploads().front().sent, 100);
        EXPECT_EQ(m.uploads().front().attachment, attachment(31, "a.png", 90));
        EXPECT_EQ(heard(), Said{"composer"});
        options->progress(10, 120);
        EXPECT_EQ(m.uploads().front().sent, 100) << "a report after the answer";
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AFileOfTheWrongSizeIsRefusedWithoutARequest) {
        open();
        m.attach("/tmp/empty", "empty", 0);
        m.attach("/tmp/huge", "huge", message_config::kFileBytes + 1);
        EXPECT_TRUE(pending_actions().empty());
        ASSERT_EQ(m.uploads().size(), 2u);
        EXPECT_EQ(m.uploads()[0].state, M::UploadState::Failed);
        EXPECT_EQ(m.uploads()[1].state, M::UploadState::Failed);
        EXPECT_EQ(heard(), (Said{"composer", "notice upload failed", "composer", "notice upload too large"}));
        m.attach("/tmp/edge", "edge", message_config::kFileBytes);
        EXPECT_EQ(api.count(upload("/tmp/edge", "edge")), 1u);
        EXPECT_EQ(m.uploads()[2].state, M::UploadState::Uploading);
    }

    TEST_F(MessagesTest, ARefusedUploadSaysWhy) {
        open();
        const auto op = upload("/tmp/a", "a");
        m.attach("/tmp/a", "a", 100);
        m.attach("/tmp/a", "a", 100);
        m.attach("/tmp/a", "a", 100);
        m.attach("/tmp/a", "a", 100);
        m.attach("/tmp/a", "a", 100);
        m.attach("/tmp/a", "a", 100);
        said.clear();
        api.reply(encode(op), {.status = 413, .body = R"j({"detail":"File too large (max 50 MB)"})j"});
        EXPECT_EQ(heard(), (Said{"composer", "notice upload too large"}));
        api.reply(encode(op), {.status = 413, .body = R"({"detail":"Upload quota exceeded"})"});
        EXPECT_EQ(heard(), (Said{"composer", "notice upload quota"}));
        api.reply(encode(op), {.status = 413, .body = R"({"detail":"Storage full","code":"upload_quota_exceeded"})"});
        EXPECT_EQ(heard(), (Said{"composer", "notice upload quota"}));
        api.reply(encode(op), {.status = 413, .body = R"({"detail":"Upload quota exceeded","code":"file_too_large"})"});
        EXPECT_EQ(heard(), (Said{"composer", "notice upload too large"}));
        api.fail(op, 500);
        EXPECT_EQ(heard(), (Said{"composer", "notice upload failed"}));
        api.fail(op);
        EXPECT_EQ(heard(), (Said{"composer", "notice upload failed"}));
        for (const auto& held : m.uploads()) {
            EXPECT_EQ(held.state, M::UploadState::Failed);
            EXPECT_FALSE(held.attachment);
        }
    }

    TEST_F(MessagesTest, NoMoreUploadsThanAMessageTakes) {
        open();
        for (std::size_t i = 0; i < M::kMaxUploads; ++i) m.attach("/tmp/a", "a", i % 2 == 0 ? 100 : 0);
        EXPECT_EQ(m.uploads().size(), M::kMaxUploads);
        said.clear();
        m.attach("/tmp/b", "b", 100);
        m.attach("/tmp/c", "c", 0);
        EXPECT_EQ(m.uploads().size(), M::kMaxUploads);
        EXPECT_EQ(api.count(upload("/tmp/b", "b")), 0u);
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, DetachingAbortsAnUploadOnItsWay) {
        open();
        const auto op = upload("/tmp/a", "a");
        m.attach("/tmp/a", "a", 100);
        attach_ready(32, "b");
        m.detach(99);
        EXPECT_TRUE(heard().empty());
        EXPECT_EQ(api.aborted(op), 0u);

        m.detach(1);
        EXPECT_EQ(api.aborted(op), 1u);
        ASSERT_EQ(m.uploads().size(), 1u);
        EXPECT_EQ(m.uploads().front().name, "b");
        EXPECT_EQ(heard(), Said{"composer"});
        api.progress(op, 50, 100);
        api.answer(op, attachment(31));
        EXPECT_EQ(m.uploads().size(), 1u);
        EXPECT_TRUE(heard().empty()) << "a late answer of the aborted upload";

        m.detach(2);
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_EQ(api.aborted(upload("/tmp/b", "b")), 0u) << "it was complete";
        EXPECT_EQ(heard(), Said{"composer"});
    }

    TEST_F(MessagesTest, LeavingAPlacePreservesItsUploadsAndScopesThemPerPlace) {
        open();
        const auto op = upload("/tmp/a", "a");
        m.attach("/tmp/a", "a", 100);
        attach_ready(32, "b");
        said.clear();
        m.open_direct(kPeer);
        EXPECT_EQ(api.aborted(op), 0u);
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_EQ(heard(), (Said{"conversation", "composer"}));

        // Progress and completion for the background channel upload update it without disturbing the DM composer.
        api.progress(op, 50, 100);
        api.answer(op, attachment(31, "a", 100));
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_TRUE(heard().empty());

        // Switching back to the channel restores its uploads, including the completed background upload.
        m.open_channel(kServer, kChannel);
        ASSERT_EQ(m.uploads().size(), 2u);
        EXPECT_EQ(m.uploads()[0].state, M::UploadState::Ready);
        EXPECT_EQ(m.uploads()[0].attachment, attachment(31, "a", 100));
        EXPECT_EQ(m.uploads()[1].state, M::UploadState::Ready);

        // Closing the channel keeps uploads until logout/end or explicit detach.
        m.close();
        EXPECT_TRUE(m.uploads().empty());
        said.clear();
        m.close();
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, ACachedFileIsThereAtOnce) {
        cache.insert("/cache/5p");
        m.fetch(kFile, true);
        EXPECT_EQ(m.file(kFile, true), "") << "no place";
        open();
        m.fetch(kFile, true);
        EXPECT_EQ(m.file(kFile, true), "/cache/5p");
        EXPECT_EQ(m.file(kFile, false), "");
        EXPECT_EQ(m.progress(kFile, true), std::nullopt);
        EXPECT_EQ(heard(), Said{"file 5p"});
        EXPECT_TRUE(pending_actions().empty());
        m.fetch(kFile, true);
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AFileNotCachedIsDownloadedIntoTheCache) {
        open();
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);
        m.fetch(kFile, false);
        EXPECT_EQ(api.asked<handlers::ChannelAttachmentGet>(), std::vector{original()});
        const auto options = api.options(original());
        ASSERT_TRUE(options);
        EXPECT_EQ(options->save_to, "/cache/5o");
        EXPECT_TRUE(options->transfer);
        EXPECT_EQ(m.progress(kFile, false), 0.0);
        EXPECT_EQ(m.file(kFile, false), "");
        EXPECT_EQ(heard(), Said{"file 5o"});

        m.fetch(kFile, false);
        EXPECT_EQ(api.count(original()), 1u) << "already on its way";
        EXPECT_TRUE(heard().empty());

        api.progress(original(), 0, 0);
        EXPECT_EQ(m.progress(kFile, false), 0.0) << "a size not known yet";
        api.progress(original(), 50, 200);
        EXPECT_EQ(m.progress(kFile, false), 0.25);
        EXPECT_EQ(heard(), Said{"file 5o"});
        api.progress(original(), 50, 200);
        EXPECT_TRUE(heard().empty());
        api.progress(original(), 300, 200);
        EXPECT_EQ(m.progress(kFile, false), 1.0);
        said.clear();

        api.answer(original(), api::Binary{});
        EXPECT_EQ(m.file(kFile, false), "/cache/5o");
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);
        EXPECT_EQ(heard(), Said{"file 5o"});
    }

    TEST_F(MessagesTest, PendingAttachmentsWaitForTheMessageBeforeDownloading) {
        open();
        attach_ready(kFile.value);
        m.send("photo");
        ASSERT_NE(m.pending_message(), nullptr);
        said.clear();

        m.fetch(kFile, true);
        m.fetch(kFile, false);
        m.save(kFile, "/home/me/photo.png");
        EXPECT_TRUE(api.asked<handlers::ChannelAttachmentPreviewGet>().empty())
            << "the upload is not linked to a message until the send is confirmed";
        EXPECT_TRUE(api.asked<handlers::ChannelAttachmentGet>().empty());
        EXPECT_EQ(m.progress(kFile, true), std::nullopt);
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);
        EXPECT_TRUE(heard().empty());

        auto sent = channel_message(6, kSelf.value, "photo");
        sent.attachments = {attachment(kFile.value, "a.png", 90)};
        api.answer(create("photo", {kFile.value}), sent);
        ASSERT_EQ(m.pending_message(), nullptr);
        said.clear();

        m.fetch(kFile, true);
        ASSERT_EQ(api.asked<handlers::ChannelAttachmentPreviewGet>(), std::vector{preview()});
        api.answer(preview(), api::Binary{});
        EXPECT_EQ(m.file(kFile, true), "/cache/5p");
        EXPECT_EQ(heard(), (Said{"file 5p", "file 5p"}));
    }

    TEST_F(MessagesTest, GatewayConfirmationAllowsDownloadsBeforeTheSendHttpAnswer) {
        open();
        attach_ready(kFile.value);
        m.send("photo");
        ASSERT_NE(m.pending_message(), nullptr);

        auto sent = channel_message(6, kSelf.value, "photo");
        sent.attachments = {attachment(kFile.value, "a.png", 90)};
        m.received(sent);
        ASSERT_EQ(m.pending_message(), nullptr);
        ASSERT_EQ(m.sending(), M::Sending::Sending);
        said.clear();

        m.fetch(kFile, true);
        ASSERT_EQ(api.asked<handlers::ChannelAttachmentPreviewGet>(), std::vector{preview()});
        api.answer(preview(), api::Binary{});
        EXPECT_EQ(m.file(kFile, true), "/cache/5p");
        EXPECT_EQ(heard(), (Said{"file 5p", "file 5p"}));
    }

    TEST_F(MessagesTest, StreamSourcesCaptureTheAuthorizedPlaceAndOnlyExposeHeldAttachments) {
        EXPECT_FALSE(m.attachment_source(kFile));
        open();
        auto message = channel_message(7, 1, "video");
        message.attachments = {attachment(kFile.value, "movie.mp4", 4000000)};
        m.received(message);
        const auto channel = m.attachment_source(kFile);
        ASSERT_TRUE(channel);
        EXPECT_EQ(channel->attachment, message.attachments.front());
        EXPECT_EQ(std::get<handlers::ChannelAttachmentGet>(channel->request), original());
        EXPECT_FALSE(m.attachment_source(handlers::AttachmentId{99}));
        open_direct();
        EXPECT_FALSE(m.attachment_source(kFile));
        auto direct = direct_message(8, kPeer.value, kSelf.value, "video");
        direct.attachments = message.attachments;
        m.received(direct);
        ASSERT_TRUE(m.attachment_source(kFile));
        EXPECT_EQ(std::get<handlers::DmAttachmentGet>(m.attachment_source(kFile)->request),
                  (handlers::DmAttachmentGet{.user_id = kPeer, .attachment_id = kFile}));
        EXPECT_EQ(std::get<handlers::ChannelAttachmentGet>(channel->request), original());
        m.end();
        EXPECT_FALSE(m.attachment_source(kFile));
    }

    TEST_F(MessagesTest, PreviewsAndConversationsHaveTheirOwnDownloads) {
        open();
        m.fetch(kFile, true);
        EXPECT_EQ(api.asked<handlers::ChannelAttachmentPreviewGet>(), std::vector{preview()});
        EXPECT_EQ(api.options(preview())->save_to, "/cache/5p");
        EXPECT_EQ(m.progress(kFile, true), 0.0);
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);

        open_direct();
        const handlers::DmAttachmentGet direct{.user_id = kPeer, .attachment_id = kFile};
        const handlers::DmAttachmentPreviewGet direct_preview{.user_id = kPeer, .attachment_id = kFile};
        m.fetch(kFile, false);
        m.fetch(kFile, true);
        EXPECT_EQ(api.asked<handlers::DmAttachmentGet>(), std::vector{direct});
        EXPECT_EQ(api.asked<handlers::DmAttachmentPreviewGet>(), std::vector{direct_preview});
        api.answer(direct_preview, api::Binary{});
        EXPECT_EQ(m.file(kFile, true), "/cache/5p");
        EXPECT_EQ(m.file(kFile, false), "");
        EXPECT_EQ(heard(), (Said{"file 5o", "file 5p", "file 5p"}));
    }

    TEST_F(MessagesTest, AFailedDownloadIsReported) {
        open();
        m.fetch(kFile, false);
        said.clear();
        api.fail(original(), 404);
        EXPECT_EQ(m.file(kFile, false), "");
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);
        EXPECT_EQ(heard(), (Said{"file 5o", "notice download failed"}));
        m.fetch(kFile, false);
        EXPECT_EQ(api.count(original()), 1u) << "asked again when wanted again";
    }

    TEST_F(MessagesTest, ACancelledDownloadIsAbortedAndItsAnswerDropped) {
        open();
        m.cancel(kFile, false);
        EXPECT_TRUE(heard().empty()) << "nothing on its way";
        m.fetch(kFile, false);
        said.clear();
        m.cancel(kFile, true);
        EXPECT_EQ(api.aborted(original()), 0u) << "the preview is another download";
        m.cancel(kFile, false);
        EXPECT_EQ(api.aborted(original()), 1u);
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);
        EXPECT_EQ(heard(), Said{"file 5o"});

        m.fetch(kFile, false);
        EXPECT_EQ(api.count(original()), 2u);
        said.clear();
        api.progress(original(), 10, 20);
        api.answer(original(), api::Binary{});
        EXPECT_EQ(m.file(kFile, false), "") << "the aborted one answers late";
        EXPECT_EQ(m.progress(kFile, false), 0.0);
        EXPECT_TRUE(heard().empty());
        api.answer(original(), api::Binary{});
        EXPECT_EQ(m.file(kFile, false), "/cache/5o");
    }

    TEST_F(MessagesTest, LeavingAPlaceAbortsItsDownloadsAndForgetsItsFiles) {
        cache.insert("/cache/6p");
        open();
        m.fetch(handlers::AttachmentId{6}, true);
        m.fetch(kFile, false);
        m.open_direct(kPeer);
        EXPECT_EQ(api.aborted(original()), 1u);
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);
        EXPECT_EQ(m.file(handlers::AttachmentId{6}, true), "");
        said.clear();
        api.progress(original(), 10, 20);
        api.answer(original(), api::Binary{});
        EXPECT_EQ(m.file(kFile, false), "");
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, SavingDownloadsTheOriginalStraightToThePath) {
        cache.insert("/cache/5o");
        m.save(kFile, "/home/me/a.bin");
        EXPECT_TRUE(pending_actions().empty()) << "no place";
        open();
        m.save(kFile, "");
        EXPECT_TRUE(pending_actions().empty());
        m.save(kFile, "/home/me/a.bin");
        EXPECT_EQ(api.asked<handlers::ChannelAttachmentGet>(), std::vector{original()});
        EXPECT_EQ(api.options(original())->save_to, "/home/me/a.bin");
        EXPECT_EQ(m.progress(kFile, false), 0.0);
        EXPECT_EQ(heard(), Said{"file 5o"});
        m.save(kFile, "/home/me/b.bin");
        EXPECT_EQ(api.count(original()), 1u);
        api.answer(original(), api::Binary{});
        EXPECT_EQ(m.file(kFile, false), "") << "a copy saved elsewhere is not the cached file";
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);
        EXPECT_EQ(heard(), Said{"file 5o"});

        m.save(kFile, "/home/me/c.bin");
        said.clear();
        api.fail(original());
        EXPECT_EQ(heard(), (Said{"file 5o", "notice download failed"}));
    }

    TEST_F(MessagesTest, BlockingAndUnblockingFollowTheServer) {
        const handlers::BlockPut put{.user_id = kPeer};
        const handlers::BlockDelete del{.user_id = kPeer};
        m.block(kPeer);
        EXPECT_FALSE(m.blocked(kPeer)) << "until the server agrees";
        api.done(put);
        EXPECT_TRUE(m.blocked(kPeer));
        EXPECT_FALSE(m.blocked(kSelf));
        EXPECT_EQ(heard(), Said{"blocks"});
        m.block(kPeer);
        api.done(put);
        EXPECT_TRUE(heard().empty()) << "already blocked";

        m.unblock(kPeer);
        api.fail(del, 500);
        EXPECT_TRUE(m.blocked(kPeer));
        EXPECT_EQ(heard(), Said{"notice block failed"});
        m.unblock(kPeer);
        api.done(del);
        EXPECT_FALSE(m.blocked(kPeer));
        EXPECT_EQ(heard(), Said{"blocks"});
        m.unblock(kPeer);
        api.done(del);
        EXPECT_TRUE(heard().empty());

        m.block(kPeer);
        api.fail(put, 404);
        EXPECT_FALSE(m.blocked(kPeer));
        EXPECT_EQ(heard(), Said{"notice block failed"});
    }

    TEST_F(MessagesTest, ConnectingReplacesTheBlockList) {
        const handlers::BlocksList list{};
        m.connected(true);
        EXPECT_EQ(api.asked<handlers::BlocksList>().size(), 1u);
        api.answer(list, std::vector{kPeer, handlers::UserId{9}});
        EXPECT_TRUE(m.blocked(kPeer));
        EXPECT_TRUE(m.blocked(handlers::UserId{9}));
        EXPECT_EQ(heard(), Said{"blocks"});

        m.connected(true);
        api.answer(list, std::vector{handlers::UserId{9}, kPeer});
        EXPECT_TRUE(heard().empty()) << "the same set";
        m.connected(true);
        api.fail(list, 500);
        EXPECT_TRUE(m.blocked(kPeer)) << "a failure keeps what is known";
        m.connected(true);
        m.connected(true);
        api.answer(list, std::vector{kPeer});
        EXPECT_TRUE(m.blocked(handlers::UserId{9})) << "a newer question is on its way";
        api.answer(list, std::vector<handlers::UserId>{});
        EXPECT_FALSE(m.blocked(kPeer));
        EXPECT_FALSE(m.blocked(handlers::UserId{9}));
        EXPECT_EQ(heard(), Said{"blocks"});
    }

    TEST_F(MessagesTest, AReconnectReadsTheNewestPageAgain) {
        open({5, 4, 3}, true);
        m.older();
        api.answer(history(3), page({2, 1}));
        m.connected(true);
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesList>().empty()) << "it was never away";
        m.connected(false);
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>().size(), 0u);
        said.clear();

        m.connected(true);
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>(), std::vector{history()});
        EXPECT_EQ(m.history(), M::History::Loading);
        EXPECT_EQ(ids(), (Ids{5, 4, 3, 2, 1})) << "shown until the page arrives";
        EXPECT_EQ(heard(), Said{"conversation"});
        api.answer(history(), page({7, 6, 5}, true));
        EXPECT_EQ(ids(), (Ids{7, 6, 5})) << "older pages are dropped";
        EXPECT_TRUE(m.has_more());
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_EQ(heard(), Said{"conversation"});

        m.connected(true);
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesList>().empty());
    }

    TEST_F(MessagesTest, AReconnectWithoutAPlaceOnlyAsksTheBlocks) {
        m.connected(false);
        m.connected(true);
        EXPECT_EQ(pending_actions().size(), 1u);
        EXPECT_EQ(api.asked<handlers::BlocksList>().size(), 1u);
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AReconnectSupersedesAnOlderPageOnItsWay) {
        open({5, 4}, true);
        m.older();
        m.connected(false);
        m.connected(true);
        api.answer(history(4), page({3, 2}));
        EXPECT_EQ(ids(), (Ids{5, 4}));
        EXPECT_EQ(m.history(), M::History::Loading);
        api.fail(history(), 500);
        EXPECT_EQ(ids(), (Ids{5, 4})) << "a failed reload keeps the window";
        EXPECT_EQ(m.history(), M::History::Failed);
    }

    TEST_F(MessagesTest, AReloadKeepsWhatArrivedSinceAndDropsWhatIsGone) {
        open({5, 4, 3});
        m.connected(false);
        m.connected(true);
        m.received(channel_message(8, 7, "live"));
        api.answer(history(), page({6, 4, 3}));
        EXPECT_EQ(ids(), (Ids{8, 6, 4, 3})) << "5 was deleted while we were away, 8 came after the question";

        m.connected(false);
        m.connected(true);
        api.answer(history(), page({6, 4}));
        EXPECT_EQ(ids(), (Ids{6, 4})) << "the newest held one is gone too";
        m.connected(false);
        m.connected(true);
        api.answer(history(), page({}));
        EXPECT_TRUE(m.messages().empty());
    }

    TEST_F(MessagesTest, TheEndAbortsForgetsAndSilencesEverything) {
        m.directs({conversation(7, 9, 4)});
        m.reads(kServer, {channel_read(10, 5, 2)});
        m.block(kPeer);
        api.done(handlers::BlockPut{.user_id = kPeer});
        open({5, 4}, true);
        m.send("hi");
        api.answer(create("hi"), channel_message(6, 1, "hi"));
        m.older();
        m.fetch(kFile, false);
        m.attach("/tmp/a", "a", 100);
        said.clear();

        m.end();
        EXPECT_TRUE(m.ended());
        EXPECT_EQ(api.aborted(original()), 1u);
        EXPECT_EQ(api.aborted(upload("/tmp/a", "a")), 1u);
        EXPECT_EQ(m.open_channel(), std::nullopt);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_FALSE(m.has_more());
        EXPECT_EQ(m.history(), M::History::Idle);
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_TRUE(m.conversations().empty());
        EXPECT_FALSE(m.unread(kChannel));
        EXPECT_FALSE(m.blocked(kPeer));
        EXPECT_EQ(m.progress(kFile, false), std::nullopt);

        api.answer(history(4), page({3}));
        api.answer(original(), api::Binary{});
        api.answer(upload("/tmp/a", "a"), attachment(31));
        wakes.back().second();
        const auto asked = pending_actions().size();
        m.open_channel(kServer, kChannel);
        m.open_direct(kPeer);
        m.connected(false);
        m.connected(true);
        m.received(channel_message(9, 7, "late"));
        m.deleted(handlers::MessageId{5});
        m.directs({conversation(7, 9, 4)});
        m.reads(kServer, {channel_read(10, 5, 2)});
        m.seen(handlers::MessageId{9});
        m.send("hi");
        m.attach("/tmp/b", "b", 0);
        m.fetch(kFile, true);
        m.save(kFile, "/home/me/a.bin");
        m.block(kPeer);
        m.unblock(kPeer);
        m.close();
        m.end();
        EXPECT_EQ(pending_actions().size(), asked);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_TRUE(m.conversations().empty());
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, NobodyEditsASystemMessage) {
        open();
        m.received(system_message(7, kSelf.value, handlers::MessageKind::MemberJoin));
        said.clear();
        m.edit(handlers::MessageId{7}, "renamed");
        EXPECT_TRUE(pending_actions().empty()) << "though it is about us";
        m.remove(handlers::MessageId{7});
        EXPECT_EQ(api.asked<handlers::ChannelMessagesDelete>(), std::vector{erase(7)})
            << "the server tells who may delete it";
    }

    TEST_F(MessagesTest, AReplyNamesItsOriginalAndEndsWithItsSend) {
        open({6, 5});
        EXPECT_EQ(m.composing(), M::Composing::New);
        m.reply(handlers::MessageId{99});
        EXPECT_EQ(m.composing(), M::Composing::New) << "not held";
        EXPECT_TRUE(heard().empty());

        m.reply(handlers::MessageId{5});
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_EQ(m.aimed(), channel_message(5, kPeer.value, "m5"));
        EXPECT_EQ(heard(), Said{"composer"});
        m.reply(handlers::MessageId{5});
        EXPECT_TRUE(heard().empty()) << "already the reply";

        m.send("yes");
        auto answer = create("yes");
        answer.body.reply_to_id = handlers::MessageId{5};
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{answer});
        api.fail(answer, 422);
        EXPECT_EQ(m.composing(), M::Composing::Reply) << "a failed send keeps the reply";
        said.clear();

        m.send("yes");
        auto sent = channel_message(7, kSelf.value, "yes");
        sent.reply_to = handlers::MessageReply{.id = handlers::MessageId{5},
                                               .author_id = kPeer,
                                               .excerpt = "m5",
                                               .attachment = std::nullopt,
                                               .kind = std::nullopt};
        api.answer(answer, sent);
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_EQ(m.aimed(), handlers::Message{});
        EXPECT_EQ(m.messages().front(), sent);
        EXPECT_EQ(heard(), (Said{"conversation", "composer", "conversation", "sent", "composer"}));
    }

    TEST_F(MessagesTest, AQuotedReplySendsAndKeepsItsFragmentUntilSuccessful) {
        open({5});
        const auto original = channel_message(5, kPeer.value, "keep red and green");
        m.received(original);
        const std::string quote = "red";
        m.reply(original.id, " red ");
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_EQ(m.aimed(), original);
        EXPECT_EQ(m.aimed_quote(), quote);

        m.send("yes");
        auto post = create("yes");
        post.body.reply_to_id = original.id;
        post.body.reply_quote = quote;
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{post});
        const handlers::MessageReply excerpt{.id = original.id, .author_id = kPeer, .excerpt = quote, .quoted = true};
        ASSERT_NE(m.pending_message(), nullptr);
        EXPECT_EQ(m.pending_message()->reply_to, excerpt);

        api.fail(post, 422);
        EXPECT_EQ(m.pending_message(), nullptr);
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_EQ(m.aimed_quote(), quote);

        m.send("yes");
        auto sent = channel_message(6, kSelf.value, "yes");
        sent.reply_to = excerpt;
        api.answer(post, sent);
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_FALSE(m.aimed_quote());
        EXPECT_EQ(m.messages().front().reply_to, excerpt);
    }

    TEST_F(MessagesTest, ReplacingTheQuoteForTheSameReplySurvivesAnEarlierSend) {
        open({5});
        const auto original = channel_message(5, kPeer.value, "keep red and green");
        m.received(original);
        m.reply(original.id, "red");
        m.send("one");
        auto first = create("one");
        first.body.reply_to_id = original.id;
        first.body.reply_quote = "red";
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{first});

        m.reply(original.id, "green");
        EXPECT_EQ(m.aimed().id, original.id);
        EXPECT_EQ(m.aimed_quote(), std::string("green"));
        api.answer(first, channel_message(6, kSelf.value, "one"));
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_EQ(m.aimed_quote(), std::string("green"));

        m.reply(original.id);
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_FALSE(m.aimed_quote());
        m.reply(original.id, "green");
        ASSERT_TRUE(m.aimed_quote());
        m.compose_new();
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_FALSE(m.aimed_quote());
    }

    TEST_F(MessagesTest, AnotherReplyChosenWhileSendingStays) {
        open({6, 5});
        m.reply(handlers::MessageId{5});
        m.send("one");
        auto first = create("one");
        first.body.reply_to_id = handlers::MessageId{5};
        m.reply(handlers::MessageId{6});
        api.answer(first, channel_message(7, kSelf.value, "one"));
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        EXPECT_EQ(m.aimed().id, handlers::MessageId{6});
    }

    TEST_F(MessagesTest, ASavedGifCarriesTheReply) {
        open({5});
        m.reply(handlers::MessageId{5});
        m.send_gif(handlers::GifId{3});
        const handlers::ChannelMessagesCreate op{.server_id = kServer,
                                                 .channel_id = kChannel,
                                                 .body = {.content = {},
                                                          .attachment_ids = std::nullopt,
                                                          .reply_to_id = handlers::MessageId{5},
                                                          .gif_id = handlers::GifId{3}}};
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{op});
        api.answer(op, channel_message(6, kSelf.value, ""));
        EXPECT_EQ(m.composing(), M::Composing::New);
    }

    TEST_F(MessagesTest, AReplyEndsWithItsPlaceOrItsOriginal) {
        open({6, 5});
        m.reply(handlers::MessageId{5});
        said.clear();
        m.deleted(handlers::MessageId{6});
        EXPECT_EQ(m.composing(), M::Composing::Reply);
        m.deleted(handlers::MessageId{5});
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_EQ(heard(), (Said{"conversation", "conversation", "composer"}));

        m.received(channel_message(7, kPeer.value, "m7"));
        m.reply(handlers::MessageId{7});
        said.clear();
        m.open_direct(kPeer);
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_EQ(heard(), (Said{"conversation", "composer"}));
        api.answer(direct_history(), direct_page({4}));
        m.send("plain");
        EXPECT_EQ(api.asked<handlers::DmMessagesCreate>(), std::vector{direct_create("plain")});
    }

    TEST_F(MessagesTest, OurMessageIsEditedInTheComposerInsteadOfAReply) {
        open({6, 5});
        m.received(channel_message(7, kSelf.value, "mine"));
        m.received(channel_message(8, kSelf.value, "newest"));
        m.received(system_message(9, kSelf.value, handlers::MessageKind::MemberJoin));
        said.clear();

        m.begin_edit(handlers::MessageId{6});
        m.begin_edit(handlers::MessageId{9});
        EXPECT_EQ(m.composing(), M::Composing::New) << "neither theirs nor a system message";
        m.edit_last();
        EXPECT_EQ(m.composing(), M::Composing::Edit);
        EXPECT_EQ(m.aimed().id, handlers::MessageId{8});
        m.reply(handlers::MessageId{6});
        EXPECT_EQ(m.composing(), M::Composing::Reply) << "a reply replaces the edit";
        m.begin_edit(handlers::MessageId{7});
        EXPECT_EQ(m.composing(), M::Composing::Edit) << "and an edit the reply";
        EXPECT_EQ(m.aimed().id, handlers::MessageId{7});
        EXPECT_EQ(heard(), (Said{"composer", "composer", "composer"}));

        m.edit(handlers::MessageId{7}, "   ");
        EXPECT_EQ(m.composing(), M::Composing::Edit) << "nothing to save keeps editing";
        m.edit(handlers::MessageId{7}, "mine");
        EXPECT_EQ(m.composing(), M::Composing::New) << "the same text ends it without a request";
        EXPECT_TRUE(pending_actions().empty());

        m.begin_edit(handlers::MessageId{7});
        said.clear();
        m.edit(handlers::MessageId{7}, "better");
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_EQ(api.asked<handlers::ChannelMessagesPatch>(), std::vector{patch(7, "better")});
        EXPECT_EQ(heard(), (Said{"composer", "conversation"}));

        m.begin_edit(handlers::MessageId{8});
        m.compose_new();
        EXPECT_EQ(m.composing(), M::Composing::New);
        m.compose_new();
        EXPECT_EQ(heard(), (Said{"composer", "composer"}));
        m.send("fresh");
        EXPECT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{create("fresh")});
    }

    TEST_F(MessagesTest, OurReactionShowsAtOnceAndGoesToTheServer) {
        open({6});
        m.react(handlers::MessageId{6}, "👍", true);
        EXPECT_EQ(api.asked<handlers::ChannelMessageReactionPut>(), std::vector{put(6, "👍")});
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {1})}));
        EXPECT_EQ(heard(), Said{"conversation"});
        m.react(handlers::MessageId{6}, "👍", false);
        EXPECT_EQ(pending_actions().size(), 1u) << "one change of an emoji at a time";
        api.done(put(6, "👍"));
        EXPECT_TRUE(heard().empty()) << "the gateway brings the message again";

        auto theirs = channel_message(6, kPeer.value, "m6");
        theirs.reactions = reactions({reaction("👍", {1, 7}), reaction("🎉", {7})});
        m.received(theirs);
        m.react(handlers::MessageId{6}, "👍", false);
        EXPECT_EQ(api.asked<handlers::ChannelMessageReactionDelete>(), std::vector{take(6, "👍")});
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {7}), reaction("🎉", {7})}));
        api.done(take(6, "👍"));
        m.react(handlers::MessageId{6}, "🎉", true);
        api.done(put(6, "🎉"));
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {7}), reaction("🎉", {7, 1})}));

        auto ours = channel_message(6, kPeer.value, "m6");
        ours.reactions = reactions({reaction("😀", {1})});
        m.received(ours);
        m.react(handlers::MessageId{6}, "😀", false);
        EXPECT_EQ(m.messages().front().reactions, std::nullopt) << "the last one leaves none";
        api.done(take(6, "😀"));
        said.clear();

        m.react(handlers::MessageId{6}, "😀", false);
        m.react(handlers::MessageId{99}, "👍", true);
        m.react(handlers::MessageId{6}, "x", true);
        m.react(handlers::MessageId{6}, "👍👍", true);
        EXPECT_TRUE(pending_actions().empty()) << "already so, not held, or not an emoji";
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AReactionTheServerRefusesIsUndone) {
        open({6});
        m.react(handlers::MessageId{6}, "👍", true);
        said.clear();
        api.fail(put(6, "👍"), 429);
        EXPECT_EQ(m.messages().front().reactions, std::nullopt);
        EXPECT_EQ(heard(), (Said{"conversation", "notice react failed"}));

        auto theirs = channel_message(6, kPeer.value, "m6");
        theirs.reactions = reactions({reaction("🎉", {1})});
        m.received(theirs);
        m.react(handlers::MessageId{6}, "🎉", false);
        theirs.reactions = reactions({reaction("🎉", {7})});
        m.received(theirs);
        said.clear();
        api.fail(take(6, "🎉"), 403);
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("🎉", {7, 1})}));
        EXPECT_EQ(heard(), (Said{"conversation", "notice react failed"}));
        EXPECT_TRUE(wakes.empty());
    }

    TEST_F(MessagesTest, AReactionTimeoutRetriesTheSameChangeOnceWithoutFlicker) {
        open({6});
        const auto op = put(6, "👍");
        m.react(op.message_id, op.emoji, true);
        api.reply(encode(op), {.failure = api::Failure{.fault = api::Fault::Offline, .code = "request_timeout"}});
        m.react(op.message_id, op.emoji, false);
        EXPECT_TRUE(pending_actions().empty());
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {1})}));
        EXPECT_EQ(heard(), Said{"conversation"});
        ASSERT_EQ(wakes.size(), 1u);
        EXPECT_EQ(wakes.front().first, now + api::backoff_delay(0));
        wakes.front().second();
        EXPECT_EQ(api.asked<handlers::ChannelMessageReactionPut>(), std::vector{op});
        api.done(op);
        EXPECT_TRUE(heard().empty());
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {1})}));
        m.react(op.message_id, op.emoji, false);
        EXPECT_EQ(api.count(take(6, "👍")), 1u);
    }

    TEST_F(MessagesTest, GatewayConfirmationPreventsASecondWriteAfterALostReply) {
        open({6});
        auto update = channel_message(6, kPeer.value, "m6");
        m.react(update.id, "👍", true);
        update.reactions = reactions({reaction("👍", {7, 1})});
        m.received(update);
        said.clear();
        api.fail(put(6, "👍"));
        EXPECT_TRUE(wakes.empty());
        EXPECT_EQ(m.messages().front().reactions, update.reactions);
        EXPECT_TRUE(heard().empty());

        m.react(update.id, "👍", false);
        api.fail(take(6, "👍"), 408);
        ASSERT_EQ(wakes.size(), 1u);
        update.reactions = reactions({reaction("👍", {7})});
        m.received(update);
        said.clear();
        wakes.back().second();
        EXPECT_TRUE(pending_actions().empty());
        EXPECT_EQ(m.messages().front().reactions, update.reactions);
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, LostReactionRepliesCheckOnlyOurEmojiOnTheRequestedMessage) {
        open({6});
        const auto op = put(6, "👍");
        m.react(op.message_id, op.emoji, true);
        api.fail(op, 408);
        ASSERT_EQ(wakes.size(), 1u);
        wakes.front().second();
        api.fail(op);
        EXPECT_EQ(wakes.size(), 1u);
        const handlers::ChannelMessagesBrowse check{.server_id = kServer,
                                                    .channel_id = kChannel,
                                                    .body = {.around = op.message_id, .limit = 1}};
        ASSERT_EQ(api.count(check), 1u);
        auto updated = channel_message(6, kPeer.value, "newer");
        updated.reactions = reactions({reaction("🎉", {7})});
        m.received(updated);
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("🎉", {7}), reaction("👍", {1})}));
        said.clear();
        auto snapshot = page({6});
        snapshot.messages.front().reactions = reactions({reaction("👍", {1})});
        api.answer(check, snapshot);
        EXPECT_EQ(m.messages().front().content, "newer");
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("🎉", {7}), reaction("👍", {1})}));
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, HistoryLoadingKeepsRecoveredReactionsAndDiscardsRolledBackOnes) {
        open({6}, true);
        m.react(handlers::MessageId{6}, "👍", true);
        m.react(handlers::MessageId{6}, "🎉", true);
        api.fail(put(6, "👍"), 408);
        ASSERT_EQ(wakes.size(), 1u);
        wakes.front().second();
        m.older();
        auto update = channel_message(6, kPeer.value, "newer");
        update.reactions = reactions({reaction("😀", {7})});
        m.received(update);
        api.done(put(6, "👍"));
        api.fail(put(6, "🎉"), 429);
        const auto expected = reactions({reaction("😀", {7}), reaction("👍", {1})});
        EXPECT_EQ(m.messages().front().reactions, expected);
        api.answer(history(6), page({5}));
        EXPECT_EQ(m.messages().front().reactions, expected);
    }

    TEST_F(MessagesTest, HistoryLoadingDoesNotUndoAReactionStartedAfterAGatewayUpdate) {
        open({6}, true);
        m.older();
        m.received(channel_message(6, kPeer.value, "newer"));
        m.react(handlers::MessageId{6}, "👍", true);
        api.fail(put(6, "👍"), 408);
        ASSERT_EQ(wakes.size(), 1u);
        api.answer(history(6), page({5}));
        EXPECT_EQ(m.messages().front().content, "newer");
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {1})}));
        wakes.front().second();
        api.done(put(6, "👍"));
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {1})}));
    }

    TEST_F(MessagesTest, AnOffscreenGatewayUpdateCannotResurrectARefusedReaction) {
        open({6});
        m.react(handlers::MessageId{6}, "👍", true);
        m.jump(handlers::MessageId{7});
        const handlers::ChannelMessagesBrowse around{
            .server_id = kServer,
            .channel_id = kChannel,
            .body = {.around = handlers::MessageId{7}, .limit = message_config::kPage}};
        api.answer(around, page({7}, true));
        m.older();
        m.received(channel_message(6, kPeer.value, "newer"));
        api.fail(put(6, "👍"), 403);
        api.answer(history(7), page({6}));
        ASSERT_EQ(ids(), (Ids{7, 6}));
        EXPECT_EQ(m.messages().back().content, "newer");
        EXPECT_EQ(m.messages().back().reactions, std::nullopt);
    }

    TEST_F(MessagesTest, AFailedSecureConnectionDoesNotRepeatAReaction) {
        open({6});
        const auto op = put(6, "👍");
        m.react(op.message_id, op.emoji, true);
        said.clear();
        api.reply(encode(op),
                  {.failure = api::Failure{.fault = api::Fault::Offline, .code = "secure_connection_failed"}});
        EXPECT_TRUE(wakes.empty());
        EXPECT_EQ(m.messages().front().reactions, std::nullopt);
        EXPECT_EQ(heard(), (Said{"conversation", "notice react failed"}));
    }

    TEST_F(MessagesTest, FailedReactionRecoveryRollsBackOnceAndReleasesTheEmoji) {
        open({6});
        const auto op = put(6, "👍");
        m.react(op.message_id, op.emoji, true);
        api.fail(op);
        ASSERT_EQ(wakes.size(), 1u);
        wakes.front().second();
        api.fail(op, 408);
        EXPECT_EQ(heard(), Said{"conversation"});
        const handlers::ChannelMessagesBrowse check{.server_id = kServer,
                                                    .channel_id = kChannel,
                                                    .body = {.around = op.message_id, .limit = 1}};
        api.fail(check);
        EXPECT_EQ(m.messages().front().reactions, std::nullopt);
        EXPECT_EQ(heard(), (Said{"conversation", "notice react failed"}));
        EXPECT_EQ(wakes.size(), 1u);
        m.react(op.message_id, op.emoji, true);
        EXPECT_EQ(api.count(op), 1u);
    }

    TEST_F(MessagesTest, GatewayConfirmationWinsOverAnOlderDirectReactionCheck) {
        open_direct({5});
        const handlers::DmMessageReactionDelete op{.user_id = kPeer,
                                                   .message_id = handlers::MessageId{5},
                                                   .emoji = "👍"};
        auto before = direct_page({5});
        before.messages.front().reactions = reactions({reaction("👍", {1, 7})});
        m.received(before.messages.front());
        m.react(op.message_id, op.emoji, false);
        api.fail(op, 408);
        ASSERT_EQ(wakes.size(), 1u);
        wakes.front().second();
        api.fail(op, 429);
        const handlers::DmMessagesBrowse check{.user_id = kPeer, .body = {.around = op.message_id, .limit = 1}};
        ASSERT_EQ(api.count(check), 1u);
        auto removed = before.messages.front();
        removed.reactions = reactions({reaction("👍", {7})});
        m.received(removed);
        said.clear();
        api.answer(check, before);
        EXPECT_EQ(m.messages().front().reactions, removed.reactions);
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AGroupReactionIsNotConfirmedByAnotherUsersEmoji) {
        m.groups({group_conversation()});
        m.open_group(kGroup);
        auto message = group_message(5);
        api.answer(group_history(), handlers::MessagePage{.messages = {message}, .has_more = false});
        const handlers::ConversationMessageReactionPut op{.conversation_id = kGroup,
                                                          .message_id = message.id,
                                                          .emoji = "👍"};
        m.react(message.id, op.emoji, true);
        api.fail(op, 408);
        ASSERT_EQ(wakes.size(), 1u);
        wakes.front().second();
        api.fail(op, 408);
        const handlers::ConversationMessagesBrowse check{.conversation_id = kGroup,
                                                         .body = {.around = message.id, .limit = 1}};
        message.reactions = reactions({reaction("👍", {7})});
        said.clear();
        api.answer(check, handlers::MessagePage{.messages = {message}, .has_more = false});
        EXPECT_EQ(m.messages().front().reactions, std::nullopt);
        EXPECT_EQ(heard(), (Said{"conversation", "notice react failed"}));
    }

    TEST_F(MessagesTest, ADelayedReactionCannotFollowUsBackIntoTheSameChat) {
        open({6});
        const auto op = put(6, "👍");
        m.react(op.message_id, op.emoji, true);
        api.fail(op, 408);
        ASSERT_EQ(wakes.size(), 1u);
        m.close();
        open({6});
        m.react(op.message_id, op.emoji, true);
        wakes.front().second();
        EXPECT_EQ(api.count(op), 1u);
        api.done(op);
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {1})}));
    }

    TEST_F(MessagesTest, ARemovedMessageCancelsItsDelayedReaction) {
        open({6});
        const auto op = put(6, "👍");
        m.react(op.message_id, op.emoji, true);
        api.fail(op);
        ASSERT_EQ(wakes.size(), 1u);
        m.deleted(op.message_id);
        said.clear();
        wakes.front().second();
        EXPECT_TRUE(pending_actions().empty());
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AReactionRetryCannotOutliveTheTransportThatScheduledIt) {
        open({6});
        const auto op = put(6, "👍");
        m.react(op.message_id, op.emoji, true);
        api.fail(op);
        ASSERT_EQ(wakes.size(), 1u);
        m.pause();
        m.resume();
        api.answer(history(), page({6}));
        m.react(op.message_id, op.emoji, true);
        wakes.front().second();
        EXPECT_EQ(api.count(op), 1u);
        api.done(op);
        EXPECT_EQ(m.messages().front().reactions, reactions({reaction("👍", {1})}));
    }

    TEST_F(MessagesTest, ReactionsInAConversationUseItsOperations) {
        open_direct({5});
        m.react(handlers::MessageId{5}, "👍", true);
        const handlers::DmMessageReactionPut put_on{.user_id = kPeer,
                                                    .message_id = handlers::MessageId{5},
                                                    .emoji = "👍"};
        EXPECT_EQ(api.asked<handlers::DmMessageReactionPut>(), std::vector{put_on});
        // The emoji travels in the path, percent-encoded.
        EXPECT_EQ(pending_actions().front().path, "/users/7/dm/messages/5/reactions/%F0%9F%91%8D");
        api.done(put_on);
        m.react(handlers::MessageId{5}, "👍", false);
        const handlers::DmMessageReactionDelete taken{.user_id = kPeer,
                                                      .message_id = handlers::MessageId{5},
                                                      .emoji = "👍"};
        EXPECT_EQ(api.asked<handlers::DmMessageReactionDelete>(), std::vector{taken});
    }

    TEST_F(MessagesTest, AReactionAnsweredAfterLeavingChangesNothing) {
        open({6});
        m.react(handlers::MessageId{6}, "👍", true);
        m.close();
        open({6});
        api.fail(put(6, "👍"), 500);
        EXPECT_EQ(m.messages().front().reactions, std::nullopt);
        EXPECT_TRUE(heard().empty());
        m.react(handlers::MessageId{6}, "👍", true);
        EXPECT_EQ(api.count(put(6, "👍")), 1u) << "nothing of the old place waits";
    }

    TEST_F(MessagesTest, AMessageComingBackWithReactionsIsNotNew) {
        auto direct = conversation(kPeer.value, 4, 4);
        direct.last_message =
            handlers::MessagePreview{.author_id = kPeer, .content = "m4", .created_at = "2026-10-14T12:00:00Z"};
        m.directs({direct});
        open_direct({4});
        auto reacted = direct_message(4, kPeer.value, kSelf.value, "m4");
        reacted.reactions = reactions({reaction("👍", {7})});
        m.received(reacted);
        EXPECT_EQ(m.messages().front(), reacted);
        EXPECT_EQ(heard(), Said{"conversation"});
        m.received(direct_message(4, kPeer.value, kSelf.value, "m4"));
        EXPECT_EQ(heard(), Said{"conversation"});
        EXPECT_FALSE(m.unread(kPeer));
        EXPECT_EQ(m.read_before_open(), 0);

        m.close();
        said.clear();
        auto old = direct_message(3, kPeer.value, kSelf.value, "m3");
        old.reactions = reactions({reaction("🎉", {7})});
        m.received(old);
        EXPECT_TRUE(incoming.empty()) << "a reaction never notifies";
        EXPECT_TRUE(heard().empty());
        EXPECT_FALSE(m.unread(kPeer));
    }

    TEST_F(MessagesTest, TheSavedGifsAreAskedAndShownOnlyWhenTheyChange) {
        EXPECT_FALSE(m.gifs_loaded());
        m.refresh_gifs();
        EXPECT_EQ(api.asked<handlers::GifsList>().size(), 1u);
        api.answer(handlers::GifsList{}, {saved(3), saved(2, 5)});
        EXPECT_EQ(m.gifs(), (std::vector{saved(3), saved(2, 5)}));
        EXPECT_TRUE(m.gifs_loaded());
        EXPECT_EQ(heard(), Said{"gifs"});

        m.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(3), saved(2, 5)});
        EXPECT_TRUE(heard().empty());

        m.refresh_gifs();
        m.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(9)});
        EXPECT_EQ(m.gifs().size(), 2u) << "the earlier ask is dropped";
        EXPECT_TRUE(heard().empty());
        api.fail(handlers::GifsList{}, 500);
        EXPECT_EQ(heard(), Said{"notice gif failed"});
    }

    TEST_F(MessagesTest, AFileUploadsDirectlyToTheGifLibraryWithoutSendingAMessage) {
        m.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(3)});
        said.clear();
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Idle);
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 0);

        const auto op = gif_upload();
        m.upload_gif("/tmp/a.gif", "a.gif", 100);
        ASSERT_EQ(api.asked<handlers::UploadGif>(), std::vector{op});
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Uploading);
        EXPECT_EQ(heard(), Said{"gif upload"});
        const auto options = api.options(op);
        ASSERT_TRUE(options);
        ASSERT_TRUE(options->transfer);
        EXPECT_TRUE(options->save_to.empty());

        api.progress(op, 40, 120);
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 0.4);
        EXPECT_EQ(heard(), Said{"gif upload"});
        api.progress(op, 40, 120);
        EXPECT_TRUE(heard().empty());
        api.progress(op, 120, 120);
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 1);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Uploading) << "the server still processes the file";
        said.clear();

        api.answer(op, saved(4));
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Idle);
        EXPECT_EQ(m.gifs(), (std::vector{saved(4), saved(3)}));
        EXPECT_EQ(heard(), (Said{"gifs", "gif upload"}));
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        EXPECT_TRUE(pending_actions().empty()) << "saving never creates a chat message";
        options->progress(10, 120);
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 1);
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, Mp4GifUploadsUseTheirMimeTypeAndAllowMixedCaseExtensions) {
        const auto op = gif_upload("LOOP.MP4", true);
        m.upload_gif("/tmp/LOOP.MP4", "LOOP.MP4", 100);
        ASSERT_EQ(api.asked<handlers::UploadGif>(), std::vector{op});
        const auto requests = api.asked();
        ASSERT_EQ(requests.size(), 1u);
        const auto& request = requests.front();
        EXPECT_EQ(request.method, api::Method::Post);
        EXPECT_EQ(request.path, "/users/me/gifs");
        ASSERT_TRUE(request.file);
        EXPECT_EQ(request.file->mime_type, "video/mp4");
        EXPECT_EQ(request.file->field_name, "file");
        EXPECT_EQ(request.file->path, "/tmp/LOOP.MP4");
        EXPECT_TRUE(request.file->bytes.empty());
        api.fail(op, 500);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Failed);
        m.upload_gif("/tmp/a.GIF", "a.GIF", 100);
        EXPECT_EQ(api.count(gif_upload("a.GIF")), 1u);
    }

    TEST_F(MessagesTest, InvalidGifFilesFailBeforeMakingARequest) {
        m.upload_gif("/tmp/a.png", "a.png", 100);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Unsupported);
        m.upload_gif("/tmp/a.gif", "a.gif", 0);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Failed);
        m.upload_gif({}, "a.gif", 100);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Failed);
        m.upload_gif("/tmp/a.gif", "a.gif", message_config::kFileBytes + 1);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::TooLarge);
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 0);
        EXPECT_TRUE(pending_actions().empty());
        EXPECT_TRUE(m.uploads().empty());
        m.upload_gif("/tmp/a.gif", "a.gif", message_config::kFileBytes);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Uploading);
        EXPECT_EQ(api.count(gif_upload()), 1u);
    }

    TEST_F(MessagesTest, GifUploadsReportLimitsAndCanBeRetried) {
        const auto op = gif_upload();
        const std::vector<std::pair<int, M::GifUpload>> failures{
            {409, M::GifUpload::Full},
            {413, M::GifUpload::TooLarge},
            {415, M::GifUpload::Unsupported},
            {422, M::GifUpload::Unsupported},
            {500, M::GifUpload::Failed},
        };
        for (const auto& [status, state] : failures) {
            m.upload_gif("/tmp/a.gif", "a.gif", 100);
            EXPECT_EQ(m.gif_upload(), M::GifUpload::Uploading);
            api.fail(op, status);
            EXPECT_EQ(m.gif_upload(), state);
            EXPECT_EQ(heard(), (Said{"gif upload", "gif upload"}));
        }
        m.upload_gif("/tmp/a.gif", "a.gif", 100);
        api.reply(encode(op), {.status = 413, .body = R"({"detail":"Upload quota exceeded"})"});
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Quota);
        EXPECT_TRUE(m.gifs().empty());
        m.cancel_gif_upload();
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Idle);
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 0);
    }

    TEST_F(MessagesTest, OnlyOneGifUploadsAtATimeAndCancellationDropsItsLateCallbacks) {
        const auto op = gif_upload();
        m.upload_gif("/tmp/a.gif", "a.gif", 100);
        const auto options = api.options(op);
        ASSERT_TRUE(options);
        m.upload_gif("/tmp/b.mp4", "b.mp4", 100);
        EXPECT_EQ(api.asked<handlers::UploadGif>(), std::vector{op});
        m.cancel_gif_upload();
        EXPECT_EQ(api.aborted(op), 1u);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Idle);
        m.upload_gif("/tmp/a.gif", "a.gif", 100);
        said.clear();
        options->progress(90, 100);
        api.answer(op, saved(8));
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 0);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Uploading);
        EXPECT_TRUE(m.gifs().empty());
        EXPECT_TRUE(heard().empty());
        api.answer(op, saved(9));
        EXPECT_EQ(m.gifs(), std::vector{saved(9)});
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Idle);
    }

    TEST_F(MessagesTest, GifUploadSurvivesChatSwitchesAndEndsWithTheSession) {
        const auto op = gif_upload();
        m.upload_gif("/tmp/a.gif", "a.gif", 100);
        open();
        m.close();
        EXPECT_EQ(api.aborted(op), 0u);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Uploading);
        m.end();
        EXPECT_EQ(api.aborted(op), 1u);
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Idle);
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 0);
        said.clear();
        api.progress(op, 50, 100);
        api.answer(op, saved(9));
        m.upload_gif("/tmp/a.gif", "a.gif", 100);
        EXPECT_TRUE(m.gifs().empty());
        EXPECT_TRUE(api.asked<handlers::UploadGif>().empty());
        EXPECT_TRUE(heard().empty());
    }

    TEST_F(MessagesTest, AListRequestedBeforeAnUploadCannotEraseTheNewGif) {
        m.refresh_gifs();
        m.upload_gif("/tmp/a.gif", "a.gif", 100);
        api.answer(gif_upload(), saved(9));
        EXPECT_EQ(api.asked<handlers::GifsList>().size(), 2u);
        api.answer(handlers::GifsList{}, {saved(3)});
        EXPECT_EQ(m.gifs(), std::vector{saved(9)});
        api.answer(handlers::GifsList{}, {saved(9), saved(3)});
        EXPECT_EQ(m.gifs(), (std::vector{saved(9), saved(3)}));
        EXPECT_TRUE(m.gifs_loaded());
    }

    TEST_F(MessagesTest, AGifStarredFromAChannelMessageIsSavedFirstOnce) {
        m.save_gif(kFile);
        EXPECT_TRUE(pending_actions().empty()) << "no place";
        open({5});
        m.save_gif(kFile);
        ASSERT_EQ(api.asked<handlers::ChannelAttachmentGifCreate>(), std::vector{star()});
        api.answer(star(), saved(4, kFile.value));
        EXPECT_EQ(m.gifs(), std::vector{saved(4, kFile.value)});
        EXPECT_EQ(heard(), Said{"gifs"});

        m.save_gif(kFile);
        EXPECT_TRUE(pending_actions().empty()) << "already saved";

        m.save_gif(handlers::AttachmentId{6});
        api.answer(star(handlers::AttachmentId{6}), saved(5, 6));
        EXPECT_EQ(m.gifs().front().id.value, 5);
        EXPECT_EQ(m.gifs().size(), 2u);
    }

    TEST_F(MessagesTest, ASentGifOrOneSavedAgainComesFirst) {
        open({5});
        m.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(3), saved(2), saved(1)});
        said.clear();

        m.send_gif(handlers::GifId{1});
        EXPECT_EQ(m.gifs(), (std::vector{saved(1), saved(3), saved(2)}));
        EXPECT_EQ(heard(), (Said{"conversation", "composer", "gifs"}));

        m.save_gif(handlers::AttachmentId{9});
        api.answer(star(handlers::AttachmentId{9}), saved(2, 9));
        EXPECT_EQ(m.gifs(), (std::vector{saved(2), saved(1), saved(3)}));
        EXPECT_EQ(heard(), Said{"gifs"});
    }

    TEST_F(MessagesTest, AGifStarredFromADirectMessageIsSavedThroughTheConversation) {
        open_direct({5});
        m.save_gif(kFile);
        const handlers::DmAttachmentGifCreate op{.user_id = kPeer, .attachment_id = kFile};
        ASSERT_EQ(api.asked<handlers::DmAttachmentGifCreate>(), std::vector{op});
        api.answer(op, saved(4, kFile.value));
        EXPECT_EQ(m.gifs().size(), 1u);
    }

    TEST_F(MessagesTest, AFullOrFailedSaveIsReported) {
        open({5});
        m.save_gif(kFile);
        api.fail(star(), 409);
        m.save_gif(kFile);
        api.fail(star(), 500);
        EXPECT_EQ(heard(), (Said{"notice gifs full", "notice gif failed"}));
        EXPECT_TRUE(m.gifs().empty());
    }

    TEST_F(MessagesTest, ARemovedGifLeavesTheListEvenWhenTheServerAlreadyForgotIt) {
        m.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(3), saved(2), saved(1)});
        said.clear();

        m.remove_gif(handlers::GifId{3});
        api.fail(handlers::GifDelete{.gif_id = handlers::GifId{3}}, 500);
        EXPECT_EQ(m.gifs().size(), 3u);
        EXPECT_EQ(heard(), Said{"notice gif failed"});

        m.remove_gif(handlers::GifId{3});
        api.done(handlers::GifDelete{.gif_id = handlers::GifId{3}});
        EXPECT_EQ(m.gifs(), (std::vector{saved(2), saved(1)}));
        EXPECT_EQ(heard(), Said{"gifs"});

        m.remove_gif(handlers::GifId{2});
        api.fail(handlers::GifDelete{.gif_id = handlers::GifId{2}}, 404);
        EXPECT_EQ(m.gifs(), std::vector{saved(1)});
        EXPECT_EQ(heard(), Said{"gifs"});
    }

    TEST_F(MessagesTest, ASavedGifIsSentAloneAsAnAttachmentOfANewMessage) {
        m.send_gif(handlers::GifId{3});
        EXPECT_TRUE(pending_actions().empty()) << "no place";
        open({5});
        attach_ready(31);
        m.send_gif(handlers::GifId{3});
        EXPECT_EQ(m.sending(), M::Sending::Sending);
        handlers::MessageCreate gif_body{.content = {}, .attachment_ids = std::nullopt, .gif_id = handlers::GifId{3}};
        const handlers::ChannelMessagesCreate op{.server_id = kServer, .channel_id = kChannel, .body = gif_body};
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{op});
        m.send_gif(handlers::GifId{4});
        EXPECT_EQ(pending_actions().size(), 1u) << "one send at a time";
        EXPECT_EQ(heard(), (Said{"conversation", "composer"}));

        auto sent = channel_message(6, 1, "");
        sent.attachments = {attachment(40)};
        api.answer(op, sent);
        EXPECT_EQ(ids(), (Ids{6, 5}));
        EXPECT_EQ(m.uploads().size(), 1u) << "what was attached waits for its own message";
        EXPECT_EQ(m.sending(), M::Sending::Cooling);
        EXPECT_EQ(heard(), (Said{"conversation", "sent", "composer"}));
    }

    TEST_F(MessagesTest, AFoundGifIsSentAloneAsALinkCarryingTheReply) {
        const std::string link = "https://static.klipy.com/a/md.mp4#498x280";
        m.send_link(link);
        EXPECT_TRUE(pending_actions().empty()) << "no place";
        open({5});
        attach_ready(31);
        m.reply(handlers::MessageId{5});
        m.send_link(link);
        const handlers::ChannelMessagesCreate op{.server_id = kServer,
                                                 .channel_id = kChannel,
                                                 .body = {.content = link,
                                                          .attachment_ids = std::nullopt,
                                                          .reply_to_id = handlers::MessageId{5},
                                                          .gif_id = std::nullopt}};
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{op});
        m.send_link(link);
        EXPECT_EQ(pending_actions().size(), 1u) << "one send at a time";

        api.answer(op, channel_message(6, kSelf.value, link));
        EXPECT_EQ(m.uploads().size(), 1u) << "what was attached waits for its own message";
        EXPECT_EQ(m.composing(), M::Composing::New);
    }

    TEST_F(MessagesTest, ASavedGifIsNotSentToABlockedPeer) {
        open_direct({5});
        m.block(kPeer);
        api.done(handlers::BlockPut{.user_id = kPeer});
        m.send_gif(handlers::GifId{3});
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
    }

    TEST_F(MessagesTest, GifFilesHaveTheirOwnKeysAndSurviveLeavingThePlace) {
        m.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(3)});
        said.clear();
        const handlers::GifPreviewGet preview_op{.gif_id = handlers::GifId{3}};
        const handlers::GifGet original_op{.gif_id = handlers::GifId{3}};

        m.fetch_gif(handlers::GifId{4}, true);
        EXPECT_TRUE(pending_actions().empty()) << "not one of ours";

        m.fetch_gif(handlers::GifId{3}, true);
        ASSERT_EQ(api.asked<handlers::GifPreviewGet>(), std::vector{preview_op});
        EXPECT_EQ(api.options(preview_op)->save_to, "/cache/g3p");
        EXPECT_EQ(m.gif_progress(handlers::GifId{3}, true), 0.0);
        m.fetch_gif(handlers::GifId{3}, true);
        EXPECT_EQ(api.count(preview_op), 1u) << "already on its way";
        api.progress(preview_op, 50, 200);
        EXPECT_EQ(m.gif_progress(handlers::GifId{3}, true), 0.25);
        api.answer(preview_op, api::Binary{});
        EXPECT_EQ(m.gif_file(handlers::GifId{3}, true), "/cache/g3p");
        EXPECT_EQ(m.gif_progress(handlers::GifId{3}, true), std::nullopt);
        EXPECT_EQ(m.gif_file(handlers::GifId{3}, false), "");
        EXPECT_EQ(heard(), (Said{"gif 3p", "gif 3p", "gif 3p"}));

        cache.insert("/cache/g3o");
        m.fetch_gif(handlers::GifId{3}, false);
        EXPECT_EQ(m.gif_file(handlers::GifId{3}, false), "/cache/g3o");
        EXPECT_EQ(api.count(original_op), 0u);
        EXPECT_EQ(heard(), Said{"gif 3o"});

        open();
        m.close();
        EXPECT_EQ(m.gif_file(handlers::GifId{3}, true), "/cache/g3p");
        EXPECT_EQ(m.gifs().size(), 1u);
    }

    TEST_F(MessagesTest, SwitchingChatsCancelsOnlyAttachmentsEvenWhenGifIdsMatch) {
        open();
        const handlers::GifId gif{kFile.value};
        const handlers::GifGet gif_op{.gif_id = gif};
        m.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(kFile.value)});
        m.fetch(kFile, false);
        m.fetch_gif(gif, false);
        api.progress(original(), 1, 4);
        api.progress(gif_op, 3, 4);
        EXPECT_EQ(m.progress(kFile, false), 0.25);
        EXPECT_EQ(m.gif_progress(gif, false), 0.75);

        m.close();
        EXPECT_EQ(api.aborted(original()), 1u);
        EXPECT_EQ(api.aborted(gif_op), 0u);
        api.answer(original(), api::Binary{});
        api.answer(gif_op, api::Binary{});
        EXPECT_TRUE(m.file(kFile, false).empty());
        EXPECT_EQ(m.gif_file(gif, false), "/cache/g5o");
        EXPECT_EQ(m.gif_progress(gif, false), std::nullopt);

        m.fetch_gif(gif, true);
        const handlers::GifPreviewGet preview_op{.gif_id = gif};
        m.end();
        EXPECT_EQ(api.aborted(preview_op), 1u);
        api.answer(preview_op, api::Binary{});
        EXPECT_TRUE(m.gif_file(gif, false).empty());
        EXPECT_TRUE(m.gif_file(gif, true).empty());
    }

    TEST_F(MessagesTest, AFailedOrCancelledGifDownloadIsReportedOrDropped) {
        m.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(3)});
        said.clear();
        const handlers::GifGet original_op{.gif_id = handlers::GifId{3}};
        m.fetch_gif(handlers::GifId{3}, false);
        api.fail(original_op, 404);
        EXPECT_EQ(heard(), (Said{"gif 3o", "gif 3o", "notice download failed"}));
        EXPECT_EQ(m.gif_file(handlers::GifId{3}, false), "");

        m.fetch_gif(handlers::GifId{3}, false);
        m.cancel_gif(handlers::GifId{3}, false);
        EXPECT_EQ(api.aborted(original_op), 1u);
        api.answer(original_op, api::Binary{});
        EXPECT_EQ(m.gif_file(handlers::GifId{3}, false), "");
    }

    TEST(Messages, AnswersAfterTheServiceIsGoneAreDropped) {
        test_support::FakeApi api;
        Said said;
        Ids incoming;
        std::vector<std::function<void()>> wakes;
        auto m = std::make_unique<M>(
            kSelf,
            handlers::RestApi{api},
            M::Ports{.now = M::Clock::now,
                     .wake = [&wakes](M::Clock::time_point, std::function<void()> wake) { wakes.push_back(wake); },
                     .cache_path = [](handlers::AttachmentId, bool) { return std::string("/cache/x"); },
                     .cached = [](const std::string&) { return false; },
                     .gif_cache_path = [](handlers::GifId, bool) { return std::string("/cache/g"); }},
            listener(said, incoming));
        m->open_channel(kServer, kChannel);
        api.answer(history(), page({5}, true));
        m->send("hi");
        api.answer(create("hi"), channel_message(6, 1, "hi"));
        m->older();
        m->fetch(kFile, false);
        m->attach("/tmp/a", "a", 100);
        m->block(kPeer);
        m->seen(handlers::MessageId{6});
        said.clear();
        m.reset();
        api.progress(original(), 1, 2);
        api.progress(upload("/tmp/a", "a"), 1, 2);
        api.answer(history(5), page({4}));
        api.answer(original(), api::Binary{});
        api.answer(upload("/tmp/a", "a"), attachment(31));
        api.done(handlers::BlockPut{.user_id = kPeer});
        api.done(read_put(6));
        ASSERT_EQ(wakes.size(), 1u);
        wakes.front()();
        EXPECT_TRUE(said.empty());
    }

    TEST(Messages, EmptyListenersAreNeverCalled) {
        test_support::FakeApi api;
        std::vector<std::function<void()>> wakes;
        M m{kSelf,
            handlers::RestApi{api},
            M::Ports{.now = M::Clock::now,
                     .wake = [&wakes](M::Clock::time_point, std::function<void()> wake) { wakes.push_back(wake); },
                     .cache_path = [](handlers::AttachmentId, bool) { return std::string("/cache/x"); },
                     .cached = [](const std::string&) { return true; },
                     .gif_cache_path = [](handlers::GifId, bool) { return std::string("/cache/g"); }},
            M::Listener{}};
        m.directs({conversation(7, 9, 4)});
        m.reads(kServer, {channel_read(10, 5, 2)});
        m.open_channel(kServer, kChannel);
        api.fail(history(), 500);
        m.connected(false);
        m.connected(true);
        api.answer(handlers::BlocksList{}, std::vector{kPeer});
        api.answer(history(), page({5}));
        m.seen(handlers::MessageId{5});
        m.received(channel_message(6, 7, "new"));
        m.deleted(handlers::MessageId{6});
        m.attach("/tmp/a", "a", 0);
        m.fetch(kFile, true);
        m.send("hi");
        api.answer(create("hi"), channel_message(7, 1, "hi"));
        wakes.front()();
        m.unblock(kPeer);
        api.fail(handlers::BlockDelete{.user_id = kPeer}, 500);
        m.close();
        EXPECT_EQ(m.sending(), M::Sending::Idle);
        EXPECT_TRUE(m.blocked(kPeer));
    }

    TEST_F(MessagesTest, OlderReadySnapshotCannotTombstoneAnHttpCreatedGroup) {
        const handlers::ConversationsCreate create{
            .body = {.user_ids = {kPeer, handlers::UserId{8}}, .name = "Friends"}};
        m.create_group(create.body.user_ids, "Friends");
        api.answer(create, group_conversation());
        ASSERT_EQ(m.groups().size(), 1U);
        m.groups({});
        m.group(group_conversation());
        ASSERT_EQ(m.groups().size(), 1U);
        EXPECT_EQ(m.open_group(), kGroup);
        api.answer(handlers::ConversationGet{kGroup}, group_conversation());
        EXPECT_EQ(m.groups().size(), 1U);
    }

    TEST_F(MessagesTest, AGroupMissingFromReadyIsRemovedOnlyAfterFreshMembershipVerification) {
        m.group(group_conversation());
        m.groups({});
        ASSERT_EQ(m.groups().size(), 1U);
        api.fail(handlers::ConversationGet{kGroup}, 404);
        EXPECT_TRUE(m.groups().empty());
        m.group(group_conversation(3));
        m.groups({});
        m.group(group_conversation(4));
        api.fail(handlers::ConversationGet{kGroup}, 404);
        ASSERT_EQ(m.groups().size(), 1U);
        EXPECT_EQ(m.groups().front().version, 4);
    }

    TEST_F(MessagesTest, ThreadHistoryAndLiveRepliesStaySeparateFromTheChannelAndOtherThreads) {
        open({5, 4});
        m.reply(handlers::MessageId{5});
        m.open_thread(handlers::MessageId{5});
        EXPECT_EQ(m.thread_root(), handlers::MessageId{5});
        EXPECT_EQ(m.thread_message().content, "m5");
        EXPECT_EQ(m.composing(), M::Composing::New);
        EXPECT_TRUE(m.messages().empty());
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>(), std::vector{thread_history(5)});
        m.open_thread(handlers::MessageId{4});
        EXPECT_EQ(m.thread_root(), handlers::MessageId{5}) << "threads cannot be nested";

        m.close_thread();
        EXPECT_EQ(ids(), (Ids{5, 4}));
        auto reply = thread_page(5, {8}).messages.front();
        reply.content = "edited while loading";
        m.received(reply);
        api.answer(thread_history(5), thread_page(5, {8, 7}));
        EXPECT_EQ(ids(), (Ids{5, 4})) << "a late thread page cannot replace the channel";
        m.open_thread(handlers::MessageId{4});
        api.answer(thread_history(4), thread_page(4, {9}));
        m.received(thread_page(5, {10}).messages.front());
        EXPECT_EQ(ids(), Ids{9});
        m.close_thread();
        auto root = channel_message(5, kPeer.value, "root updated");
        root.thread_reply_count = 3;
        m.received(root);
        m.open_thread(handlers::MessageId{5});
        EXPECT_EQ(ids(), (Ids{10, 8, 7}));
        EXPECT_EQ(m.messages()[1].content, "edited while loading");
        EXPECT_EQ(m.thread_message(), root);
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesList>().empty()) << "the thread window is cached";
        m.open_channel(kServer, kChannel);
        EXPECT_FALSE(m.thread_root());
        EXPECT_EQ(ids(), (Ids{5, 4}));
    }

    TEST_F(MessagesTest, ThreadRepliesNeverAdvanceTheChannelReadMarker) {
        m.reads(kServer, {channel_read(kChannel.value, 6, 4), thread_read(5, 8, 5)});
        open({5});
        const auto own_root = channel_message(5, kSelf.value, "own root");
        m.open_thread(handlers::MessageId{5});
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
        api.answer(thread_history(5), thread_page(5, {8}));
        const handlers::ChannelMessagesBrowse root{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.around = handlers::MessageId{5}, .limit = 1}};
        api.answer(root, handlers::MessagePage{.messages = {own_root}, .has_more = false});
        EXPECT_TRUE(m.unread(kChannel)) << "refreshing our root cannot advance the channel cursor";
        EXPECT_EQ(m.read_before_open(), 5);
        m.received(thread_page(5, {9}).messages.front());
        auto own = thread_page(5, {10}).messages.front();
        own.author_id = kSelf;
        m.received(own);
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{5})) << "our send cannot acknowledge older unseen replies";
        m.received(channel_message(6, kPeer.value, "new channel message"));
        m.seen(handlers::MessageId{10});
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), std::vector{thread_read_put(5, 10)});
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        EXPECT_TRUE(m.unread(kChannel));
        m.close_thread();
        EXPECT_EQ(ids(), (Ids{6, 5}));
        EXPECT_EQ(m.read_before_open(), 4);
        m.seen(handlers::MessageId{6});
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), (std::vector{thread_read_put(5, 10), read_put(6)}));
    }

    TEST_F(MessagesTest, MainReadsAndOtherThreadsKeepIndependentUnreadCursors) {
        m.reads(kServer, {thread_read(4, 9, 4), channel_read(kChannel.value, 6, 5), thread_read(5, 8, 5)});
        open({6, 5, 4});
        m.seen(handlers::MessageId{6});
        EXPECT_TRUE(m.unread(kChannel));
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{4}));
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{5}));
        m.open_thread(handlers::MessageId{5});
        api.answer(thread_history(5), thread_page(5, {8}));
        m.seen(handlers::MessageId{8});
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{4}));
        EXPECT_EQ(m.next_unread_thread(), handlers::MessageId{4});
        m.close_thread();
        EXPECT_TRUE(m.unread(kChannel));
    }

    TEST_F(MessagesTest, SeenRejectsRowsFromThePreviousScopeAndOlderThreadRows) {
        m.reads(kServer, {channel_read(kChannel.value, 100, 5), thread_read(5, 9, 5)});
        open({100, 5});
        m.open_thread(handlers::MessageId{5});
        m.seen(handlers::MessageId{100});
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{5}));
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
        api.answer(thread_history(5), thread_page(5, {9, 8}));
        m.seen(handlers::MessageId{8});
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
        m.seen(handlers::MessageId{9});
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        m.close_thread();
        m.seen(handlers::MessageId{9});
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), std::vector{thread_read_put(5, 9)});
        EXPECT_TRUE(m.unread(kChannel));
        m.seen(handlers::MessageId{100});
        EXPECT_FALSE(m.unread(kChannel));
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), (std::vector{thread_read_put(5, 9), read_put(100)}));
    }

    TEST_F(MessagesTest, OpeningAnEmptyThreadTracksItBeforeHistoryAnswersAndOnlyOtherRepliesMakeItUnread) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        open({5, 4});
        m.open_thread(handlers::MessageId{5});
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        api.fail(thread_history(5), 500);
        m.close_thread();
        auto own = thread_page(5, {8}).messages.front();
        own.author_id = kSelf;
        m.received(own);
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        m.received(thread_page(4, {9}).messages.front());
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{4})) << "unopened threads are not tracked";
        m.received(thread_page(5, {10}).messages.front());
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{5}));
        EXPECT_TRUE(m.unread(kChannel));
    }

    TEST_F(MessagesTest, ThreadSnapshotsPreserveExactOptimisticCursorAndAllowDeletedNewestReplyToDisappear) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5), thread_read(4, 9, 4), thread_read(5, 8, 5)});
        open({5, 4});
        m.open_thread(handlers::MessageId{5});
        api.answer(thread_history(5), thread_page(5, {8}));
        m.seen(handlers::MessageId{8});
        m.close_thread();
        m.reads(kServer, {channel_read(kChannel.value, 5, 5), thread_read(4, 9, 4), thread_read(5, 8, 5)});
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{4}));
        m.reads(kServer, {channel_read(kChannel.value, 5, 5), thread_read(4, 4, 4), thread_read(5, 8, 5)});
        EXPECT_FALSE(m.unread(kChannel)) << "a deleted latest other-author reply leaves no ghost unread";
        m.deleted(handlers::MessageId{5});
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        EXPECT_FALSE(m.next_unread_thread());
    }

    TEST_F(MessagesTest, PendingThreadTrackingRetriesAfterReconnectAndRejectsAnInvalidRoot) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        open({5});
        m.open_thread(handlers::MessageId{5});
        api.answer(thread_history(5), thread_page(5, {}));
        m.seen(handlers::MessageId{5});
        api.fail(thread_read_put(5, 5), 500);
        m.close();
        m.connected(false);
        m.connected(true);
        EXPECT_EQ(api.asked<handlers::ChannelReadPut>(), std::vector{thread_read_put(5, 5)})
            << "a previously explicit visible acknowledgement must retry after reconnect";
        api.fail(thread_read_put(5, 5), 404);
        m.received(thread_page(5, {9}).messages.front());
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        m.connected(false);
        m.connected(true);
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
    }

    TEST_F(MessagesTest, AnOldReadFailureCannotRemoveAReopenedConfirmedThread) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5), thread_read(5, 9, 5)});
        open({5});
        m.open_thread(handlers::MessageId{5});
        api.answer(thread_history(5), thread_page(5, {8}));
        m.seen(handlers::MessageId{8});
        m.close_thread();
        m.open_thread(handlers::MessageId{5});
        m.reads(kServer, {channel_read(kChannel.value, 5, 5), thread_read(5, 9, 8)});
        api.fail(thread_read_put(5, 8), 403);
        EXPECT_EQ(m.thread_root(), handlers::MessageId{5});
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{5}));
    }

    TEST_F(MessagesTest, AResyncReadSupersedesAnOlderFailureForTheSameCursor) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        open({5});
        m.open_thread(handlers::MessageId{5});
        api.answer(thread_history(5), thread_page(5, {}));
        m.seen(handlers::MessageId{5});
        m.resync();
        ASSERT_EQ(api.count(thread_read_put(5, 5)), 2U);
        api.fail(thread_read_put(5, 5), 403);
        EXPECT_EQ(m.thread_root(), handlers::MessageId{5});
        api.done(thread_read_put(5, 5));
        m.reads(kServer, {channel_read(kChannel.value, 5, 5), thread_read(5, 8, 5)});
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{5}));
    }

    TEST_F(MessagesTest, SendingOurFirstReplyTracksOnlyThatThreadWithoutMarkingItUnread) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        open({5});
        auto own = thread_page(4, {8}).messages.front();
        own.author_id = kSelf;
        m.received(own);
        EXPECT_FALSE(m.unread(kChannel));
        m.received(thread_page(5, {9}).messages.front());
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        m.received(thread_page(4, {10}).messages.front());
        EXPECT_TRUE(m.thread_unread(handlers::MessageId{4}));
        EXPECT_EQ(m.next_unread_thread(), handlers::MessageId{4});
    }

    TEST_F(MessagesTest, NextUnreadThreadBrowsesAnUncachedRootAndRejectsStaleNavigation) {
        m.reads(kServer, {channel_read(kChannel.value, 100, 100), thread_read(5, 9, 5)});
        open({100, 99});
        const handlers::ChannelMessagesBrowse root{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.around = handlers::MessageId{5}, .limit = 1}};
        m.open_next_unread_thread();
        EXPECT_EQ(api.count(root), 1U);
        m.open_direct(kPeer);
        api.answer(root, page({5}));
        EXPECT_FALSE(m.thread_root());
        m.open_channel(kServer, kChannel);
        m.open_next_unread_thread();
        api.answer(root, page({5}));
        EXPECT_EQ(m.thread_root(), handlers::MessageId{5});
        EXPECT_EQ(m.thread_message().content, "m5");
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>(), std::vector{thread_history(5)});
    }

    TEST_F(MessagesTest, UnrelatedDeletionDoesNotCancelUnreadThreadNavigationButRootDeletionDoes) {
        m.reads(kServer, {channel_read(kChannel.value, 100, 100), thread_read(5, 9, 5)});
        open({100, 99});
        const handlers::ChannelMessagesBrowse root{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.around = handlers::MessageId{5}, .limit = 1}};
        m.open_next_unread_thread();
        m.deleted(handlers::MessageId{99});
        api.answer(root, page({5}));
        EXPECT_EQ(m.thread_root(), handlers::MessageId{5});
        m.close_thread();
        m.open_thread(handlers::MessageId{4});
        auto other = root;
        other.body.around = handlers::MessageId{4};
        m.deleted(handlers::MessageId{4});
        api.answer(other, page({4}));
        EXPECT_FALSE(m.thread_root());
    }

    TEST_F(MessagesTest, ThreadSendReusesUploadsAndQuotesOnlyItsOwnTimeline) {
        open({5, 4});
        m.open_thread(handlers::MessageId{5});
        auto replies = thread_page(5, {8});
        replies.messages.front().author_id = kSelf;
        api.answer(thread_history(5), replies);
        m.reply(handlers::MessageId{4});
        EXPECT_EQ(m.composing(), M::Composing::New);
        m.reply(handlers::MessageId{8});
        attach_ready(31);
        m.send("thread answer");
        auto op = create("thread answer", {31});
        op.body.reply_to_id = handlers::MessageId{8};
        op.body.thread_root_id = handlers::MessageId{5};
        EXPECT_EQ(api.asked<handlers::ChannelMessagesCreate>(), std::vector{op});
        auto sent = thread_page(5, {9}).messages.front();
        sent.author_id = kSelf;
        api.answer(op, sent);
        EXPECT_EQ(ids(), (Ids{9, 8}));
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_EQ(m.composing(), M::Composing::New);
        m.edit(handlers::MessageId{8}, "edited reply");
        EXPECT_EQ(api.asked<handlers::ChannelMessagesPatch>(), std::vector{patch(8, "edited reply")});
        m.react(handlers::MessageId{8}, "👍", true);
        EXPECT_EQ(api.asked<handlers::ChannelMessageReactionPut>(), std::vector{put(8, "👍")});
        m.jump(handlers::MessageId{5});
        EXPECT_FALSE(m.thread_root()) << "a quote of the root returns to the parent message";
        EXPECT_EQ(ids(), (Ids{5, 4}));
    }

    TEST_F(MessagesTest, RootDeletionClosesTheThreadAndDropsItsPendingHistory) {
        open({5, 4});
        m.open_thread(handlers::MessageId{5});
        m.deleted(handlers::MessageId{5});
        EXPECT_FALSE(m.thread_root());
        EXPECT_EQ(ids(), Ids{4});
        api.answer(thread_history(5), thread_page(5, {8}));
        EXPECT_EQ(ids(), Ids{4});
        m.open_thread(handlers::MessageId{5});
        EXPECT_FALSE(m.thread_root());
        m.open_thread(handlers::MessageId{4});
        m.open_direct(kPeer);
        api.answer(thread_history(4), thread_page(4, {9}));
        EXPECT_FALSE(m.thread_root());
        EXPECT_TRUE(m.messages().empty());
        m.open_thread(handlers::MessageId{9});
        EXPECT_FALSE(m.thread_root()) << "direct conversations have no threads";
    }

    TEST_F(MessagesTest, MissingRootOnHistoryRefreshReturnsToTheChannel) {
        open({5, 4});
        m.open_thread(handlers::MessageId{5});
        api.fail(thread_history(5), 404);
        EXPECT_FALSE(m.thread_root());
        EXPECT_EQ(ids(), Ids{4});
    }

    TEST_F(MessagesTest, AReplyPostThatFinishesAfterRootDeletionCannotRestoreTracking) {
        m.reads(kServer, {channel_read(kChannel.value, 5, 5)});
        open({5});
        m.open_thread(handlers::MessageId{5});
        m.send("reply");
        auto op = create("reply");
        op.body.thread_root_id = handlers::MessageId{5};
        m.deleted(handlers::MessageId{5});
        auto own = thread_page(5, {8}).messages.front();
        own.author_id = kSelf;
        api.answer(op, own);
        m.received(thread_page(5, {9}).messages.front());
        EXPECT_FALSE(m.thread_root());
        EXPECT_FALSE(m.thread_unread(handlers::MessageId{5}));
        EXPECT_FALSE(m.unread(kChannel));
    }

    TEST_F(MessagesTest, RootSnapshotsCannotUndoLiveUpdatesOrReopenAnotherConversation) {
        open({5, 4});
        m.open_thread(handlers::MessageId{5});
        const handlers::ChannelMessagesBrowse root{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.around = handlers::MessageId{5}, .limit = 1}};
        auto updated = channel_message(5, kPeer.value, "updated root");
        updated.thread_reply_count = 2;
        m.received(updated);
        api.answer(root, page({5}));
        EXPECT_EQ(m.thread_message(), updated);
        m.close_thread();
        m.open_thread(handlers::MessageId{5});
        m.open_direct(kPeer);
        api.answer(root, page({5}));
        EXPECT_FALSE(m.thread_root());
        m.open_channel(kServer, kChannel);
        m.open_thread(handlers::MessageId{5});
        api.answer(root, page({4}));
        EXPECT_FALSE(m.thread_root()) << "a nearby message is not the requested root";
        EXPECT_EQ(ids(), Ids{4});
    }

    TEST_F(MessagesTest, ThreadSearchPinsContextPagingAndTypingUseTheSameScope) {
        open({5});
        m.open_thread(handlers::MessageId{5});
        api.answer(thread_history(5), thread_page(5, {9}, true));
        m.older();
        EXPECT_EQ(api.asked<handlers::ChannelMessagesList>(), std::vector{thread_history(5, 9)});
        api.answer(thread_history(5, 9), thread_page(5, {8}));
        const handlers::ChannelMessagesBrowse pins{
            .server_id = kServer,
            .channel_id = kChannel,
            .body = {.thread_root_id = handlers::MessageId{5}, .pinned = true, .limit = 50}};
        EXPECT_EQ(api.count(pins), 1U);
        m.search("needle");
        auto search = pins;
        search.body.pinned = std::nullopt;
        search.body.query = "needle";
        EXPECT_EQ(api.count(search), 1U);
        m.jump(handlers::MessageId{7});
        auto context = pins;
        context.body.pinned = std::nullopt;
        context.body.around = handlers::MessageId{7};
        EXPECT_EQ(api.count(context), 1U);
        api.answer(context, thread_page(5, {7, 6}));
        EXPECT_EQ(ids(), (Ids{7, 6}));

        m.typing(true);
        const handlers::ChannelTyping typing{.server_id = kServer,
                                             .channel_id = kChannel,
                                             .body = {.thread_root_id = handlers::MessageId{5}, .active = true}};
        EXPECT_EQ(api.count(typing), 1U);
        auto frame =
            handlers::TypingFrame{.user_id = kPeer, .server_id = kServer, .channel_id = kChannel, .active = true};
        m.typing(frame, std::chrono::seconds(6));
        EXPECT_TRUE(m.typists().empty());
        frame.thread_root_id = handlers::MessageId{5};
        m.typing(frame, std::chrono::seconds(6));
        EXPECT_EQ(m.typists(), std::vector{kPeer});
        m.close_thread();
        EXPECT_TRUE(m.typists().empty());
        EXPECT_TRUE(m.results().empty());
        api.answer(search, thread_page(5, {9}));
        EXPECT_TRUE(m.results().empty()) << "late search results cannot cross timelines";
    }

    TEST_F(MessagesTest, SearchRejectsStaleQueriesAndConversationReplies) {
        open({100});
        m.search("first");
        m.search("second");
        const handlers::ChannelMessagesBrowse first{.server_id = kServer,
                                                    .channel_id = kChannel,
                                                    .body = {.query = "first", .limit = 50}};
        auto second = first;
        second.body.query = "second";
        api.answer(first, page({9}));
        EXPECT_TRUE(m.results().empty());
        api.answer(second, page({8}, true));
        ASSERT_EQ(m.results().size(), 1U);
        EXPECT_EQ(m.results().front().id.value, 8);
        m.more_results();
        second.body.before = handlers::MessageId{8};
        m.open_direct(kPeer);
        api.answer(second, page({7}));
        EXPECT_TRUE(m.results().empty());
    }

    TEST_F(MessagesTest, CallSearchResultsRefreshWhenTheCallEndsAndRejectOlderFrames) {
        open_direct();
        auto ringing = call_message(9, 12, 1, handlers::PrivateCallState::Ringing, "Caller");
        ringing.server_id.reset();
        ringing.channel_id.reset();
        ringing.recipient_id = kSelf;
        m.search("Caller");
        const handlers::DmMessagesBrowse search{.user_id = kPeer, .body = {.query = "Caller", .limit = 50}};
        api.answer(search, handlers::MessagePage{.messages = {ringing}, .has_more = false});
        ASSERT_EQ(m.results().size(), 1U);
        ASSERT_TRUE(m.results().front().call);
        EXPECT_EQ(m.results().front().call->state, handlers::PrivateCallState::Ringing);

        auto ended = ringing;
        ended.call->version = 2;
        ended.call->state = handlers::PrivateCallState::Ended;
        m.received(ended);
        EXPECT_EQ(m.results().front().call->state, handlers::PrivateCallState::Ended);
        m.received(ringing);
        EXPECT_EQ(m.results().front().call->version, 2);
        EXPECT_EQ(m.results().front().call->state, handlers::PrivateCallState::Ended);
    }

    TEST_F(MessagesTest, AnOlderQueuedCallCannotOverwriteANewerSearchReply) {
        open_direct();
        auto call = call_message(9, 12, 2, handlers::PrivateCallState::Ended, "Caller");
        call.server_id.reset();
        call.channel_id.reset();
        call.recipient_id = kSelf;
        m.search("Caller");
        m.received(call);
        auto newer = call;
        newer.call->version = 3;
        newer.call->duration_seconds = 70;
        const handlers::DmMessagesBrowse search{.user_id = kPeer, .body = {.query = "Caller", .limit = 50}};
        api.answer(search, handlers::MessagePage{.messages = {newer}, .has_more = false});

        ASSERT_EQ(m.results().size(), 1U);
        ASSERT_TRUE(m.results().front().call);
        EXPECT_EQ(m.results().front().call->version, 3);
        EXPECT_EQ(m.results().front().call->duration_seconds, 70);
    }

    TEST_F(MessagesTest, APendingCallSearchUpdateKeepsTheHighestVersionBeforeTheReply) {
        open_direct();
        auto call = call_message(9, 12, 3, handlers::PrivateCallState::Ended, "Caller");
        call.server_id.reset();
        call.channel_id.reset();
        call.recipient_id = kSelf;
        m.search("Caller");
        m.received(call);
        auto older = call;
        older.call->version = 1;
        older.call->state = handlers::PrivateCallState::Ringing;
        m.received(older);
        const handlers::DmMessagesBrowse search{.user_id = kPeer, .body = {.query = "Caller", .limit = 50}};
        api.answer(search, handlers::MessagePage{.messages = {older}, .has_more = false});

        ASSERT_EQ(m.results().size(), 1U);
        ASSERT_TRUE(m.results().front().call);
        EXPECT_EQ(m.results().front().call->version, 3);
        EXPECT_EQ(m.results().front().call->state, handlers::PrivateCallState::Ended);
    }

    TEST_F(MessagesTest, OldContextDoesNotMixFreshMessagesOrAdvanceReadMark) {
        open({100, 99});
        m.jump(handlers::MessageId{10});
        const handlers::ChannelMessagesBrowse around{.server_id = kServer,
                                                     .channel_id = kChannel,
                                                     .body = {.around = handlers::MessageId{10}, .limit = 50}};
        m.deleted(handlers::MessageId{9});
        api.answer(around, page({10, 9, 8}, true));
        EXPECT_TRUE(m.in_context());
        EXPECT_EQ(ids(), (Ids{10, 8}));
        m.received(channel_message(101, kPeer.value, "new"));
        EXPECT_EQ(ids(), (Ids{10, 8}));
        m.seen(handlers::MessageId{101});
        EXPECT_TRUE(api.asked<handlers::ChannelReadPut>().empty());
        m.latest();
        api.answer(history(), page({101, 100}));
        EXPECT_FALSE(m.in_context());
        EXPECT_EQ(ids(), (Ids{101, 100}));
    }

    TEST_F(MessagesTest, PinSnapshotCannotRestoreAnUnpinnedOrDeletedMessage) {
        open({100});
        const handlers::ChannelMessagesBrowse pins{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.pinned = true, .limit = 50}};
        m.deleted(handlers::MessageId{8});
        auto unpinned = channel_message(9, kPeer.value, "old");
        m.received(unpinned);
        auto old = page({9, 8});
        for (auto& message : old.messages) message.pinned = true;
        api.answer(pins, old);
        EXPECT_TRUE(m.pins().empty());
        unpinned.pinned = true;
        m.received(unpinned);
        ASSERT_EQ(m.pins().size(), 1U);
        unpinned.pinned = false;
        m.received(unpinned);
        EXPECT_TRUE(m.pins().empty());
    }

    TEST_F(MessagesTest, TypingThrottlesExpiresAndStopsOnConversationChange) {
        open();
        m.typing(true);
        m.typing(true);
        const handlers::ChannelTyping start{.server_id = kServer, .channel_id = kChannel, .body = {.active = true}};
        EXPECT_EQ(api.count(start), 1U);
        now += std::chrono::seconds(4);
        m.typing(true);
        EXPECT_EQ(api.count(start), 2U);
        auto frame =
            handlers::TypingFrame{.user_id = kPeer, .server_id = kServer, .channel_id = kChannel, .active = true};
        m.typing(frame, std::chrono::seconds(6));
        EXPECT_EQ(m.typists(), std::vector<handlers::UserId>{kPeer});
        frame.user_id = kSelf;
        m.typing(frame, std::chrono::seconds(6));
        EXPECT_EQ(m.typists().size(), 1U);
        now += std::chrono::seconds(7);
        const auto pending = std::exchange(wakes, {});
        for (const auto& [at, wake] : pending)
            if (at <= now)
                wake();
        EXPECT_TRUE(m.typists().empty());
        const handlers::ChannelTyping stop{.server_id = kServer, .channel_id = kChannel, .body = {.active = false}};
        EXPECT_EQ(api.count(stop), 1U);
        m.typing(true);
        m.open_direct(kPeer);
        EXPECT_EQ(api.count(stop), 2U);
        frame.user_id = kPeer;
        m.typing(frame, std::chrono::seconds(6));
        EXPECT_TRUE(m.typists().empty());
    }

    TEST_F(MessagesTest, PinAcknowledgmentUpdatesTheMenuAndSerializesOneMessage) {
        open({5});
        const handlers::ChannelMessagesPin pin{.server_id = kServer,
                                               .channel_id = kChannel,
                                               .message_id = handlers::MessageId{5},
                                               .body = {.pinned = true}};
        m.pin(handlers::MessageId{5}, true);
        EXPECT_TRUE(m.messages().front().pinned.value_or(false));
        m.pin(handlers::MessageId{5}, false);
        EXPECT_EQ(api.asked<handlers::ChannelMessagesPin>().size(), 1U);
        api.done(pin);
        ASSERT_TRUE(m.messages().front().pinned.value_or(false));
        auto unpin = pin;
        unpin.body.pinned = false;
        m.pin(handlers::MessageId{5}, false);
        EXPECT_FALSE(m.messages().front().pinned.value_or(true));
        api.fail(unpin, 500);
        EXPECT_TRUE(m.messages().front().pinned.value_or(false));
        m.pin(handlers::MessageId{5}, false);
        m.open_direct(kPeer);
        api.done(unpin);
        m.open_channel(kServer, kChannel);
        EXPECT_EQ(m.history(), M::History::Loading);
    }

    TEST_F(MessagesTest, OptimisticPinFailureRespectsGatewayConfirmationAndRestoresCachedChannelAfterSwitch) {
        open({5});
        const handlers::ChannelMessagesPin pinOp{.server_id = kServer,
                                                 .channel_id = kChannel,
                                                 .message_id = handlers::MessageId{5},
                                                 .body = {.pinned = true}};
        m.pin(handlers::MessageId{5}, true);
        EXPECT_TRUE(m.messages().front().pinned.value_or(false));

        auto confirmed = channel_message(5, kPeer.value, "m");
        confirmed.pinned = true;
        m.received(confirmed);
        said.clear();

        api.fail(pinOp, 500);
        EXPECT_TRUE(m.messages().front().pinned.value_or(false));

        auto unpinOp = pinOp;
        unpinOp.body.pinned = false;
        m.pin(handlers::MessageId{5}, false);
        EXPECT_FALSE(m.messages().front().pinned.value_or(true));

        m.open_direct(kPeer);
        said.clear();
        api.fail(unpinOp, 500);
        EXPECT_TRUE(heard().empty());

        m.open_channel(kServer, kChannel);
        ASSERT_FALSE(m.messages().empty());
        EXPECT_EQ(m.messages().front().id, handlers::MessageId{5});
        EXPECT_TRUE(m.messages().front().pinned.value_or(false));
    }

    handlers::MessageLocation cached_channel() { return {.server_id = kServer, .channel_id = kChannel}; }

    TEST_F(MessagesTest, OnlySettledParentHistoryCanReplaceTheDiskPage) {
        EXPECT_FALSE(m.cached_page());
        m.open_channel(kServer, kChannel);
        EXPECT_FALSE(m.cached_page());
        ASSERT_TRUE(m.restore(cached_channel(), page({4})));
        EXPECT_FALSE(m.cached_page());

        api.answer(history(), page({5, 4}, true));
        EXPECT_EQ(m.cached_page(), page({5, 4}, true));
        m.open_thread(handlers::MessageId{5});
        api.answer(thread_history(5), thread_page(5, {8}));
        EXPECT_EQ(m.location(), cached_channel());
        EXPECT_FALSE(m.cached_page());

        m.open_channel(kServer, kChannel);
        EXPECT_EQ(m.cached_page(), page({5, 4}, true));
    }

    TEST_F(MessagesTest, DirectAndGroupTimelinesWithEqualIdsRemainIndependentAcrossNavigation) {
        const handlers::UserId peer{kGroup.value};
        const handlers::MessageLocation direct{.user_id = peer};
        const handlers::MessageLocation group{.conversation_id = kGroup};
        const auto sent = direct_message(5, kSelf.value, peer.value, "sent");
        const auto received = direct_message(6, peer.value, kSelf.value, "received");
        m.pause();
        ASSERT_TRUE(m.restore(direct, {.messages = {sent, received}, .has_more = false}));
        ASSERT_TRUE(m.restore(group, {.messages = {group_message(7)}, .has_more = false}));
        m.open_direct(peer);
        EXPECT_EQ(ids(), (Ids{6, 5}));
        m.open_group(kGroup);
        EXPECT_EQ(ids(), Ids{7});

        m.resume();
        m.received(direct_message(8, peer.value, kSelf.value, "background"));
        m.received(direct_message(9, peer.value, kPeer.value, "unrelated"));
        EXPECT_EQ(ids(), Ids{7});
        m.open_direct(peer);
        EXPECT_EQ(m.location(), direct);
        EXPECT_EQ(ids(), (Ids{8, 6, 5}));
    }

    TEST_F(MessagesTest, DelayedDenialInvalidatesTheOriginalAddressAndNeverTheParentOfAThread) {
        std::vector<handlers::MessageLocation> invalidated;
        auto events = listener(said, incoming);
        events.invalidated = [&](const auto& where) { invalidated.push_back(where); };
        M local(kSelf, handlers::RestApi{api}, ports(), std::move(events));
        local.open_direct(kPeer);
        local.open_channel(kServer, kChannel);
        api.answer(history(), page({5}));
        local.open_thread(handlers::MessageId{5});
        local.open_group(kGroup);

        api.fail(direct_history(), 403);
        api.fail(thread_history(5), 403);
        api.fail(group_history(), 403);
        EXPECT_EQ(invalidated,
                  (std::vector<handlers::MessageLocation>{{.user_id = kPeer}, {.conversation_id = kGroup}}));
        EXPECT_FALSE(local.cached_page());
    }

    TEST_F(MessagesTest, APausedServiceRestoresReadOnlyHistoryWithoutNetworkTraffic) {
        m.pause();
        m.open_channel(kServer, kChannel);
        EXPECT_TRUE(api.asked().empty());
        ASSERT_TRUE(m.restore(cached_channel(), page({7, 5, 3}, true)));
        EXPECT_EQ(ids(), (Ids{7, 5, 3}));
        EXPECT_TRUE(m.restored());
        EXPECT_FALSE(m.live());
        EXPECT_FALSE(m.can_send("hello"));
        m.send("hello");
        m.remove({7});
        m.react({7}, "x", true);
        m.seen({7});
        m.attach("/tmp/file", "file", 10);
        m.create_group({kPeer, handlers::UserId{8}}, "group");
        EXPECT_TRUE(api.asked().empty());
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_EQ(ids(), (Ids{7, 5, 3}));
    }

    TEST_F(MessagesTest, ResumingReplacesACachedWindowAcrossAnUnobservedGap) {
        m.pause();
        m.open_channel(kServer, kChannel);
        ASSERT_TRUE(m.restore(cached_channel(), page({100, 99}, true)));
        m.resume();
        EXPECT_TRUE(m.live());
        EXPECT_TRUE(m.restored());
        EXPECT_FALSE(m.can_send("hello"));
        api.answer(history(), page({500, 499}, true));
        EXPECT_EQ(ids(), (Ids{500, 499}));
        EXPECT_FALSE(m.restored());
        EXPECT_TRUE(m.can_send("hello"));
    }

    TEST_F(MessagesTest, LiveHistoryUnlocksTheComposerAfterAnEarlierDiskLoad) {
        bool writable = true;
        M local{kSelf, handlers::RestApi{api}, ports(), {.composer = [&] { writable = local.can_send("hello"); }}};
        local.open_channel(kServer, kChannel);
        ASSERT_TRUE(local.restore(cached_channel(), page({100, 99}, true)));
        ASSERT_FALSE(writable);

        api.answer(history(), page({500, 499}, true));
        EXPECT_TRUE(local.can_send("hello"));
        EXPECT_TRUE(writable);
    }

    TEST_F(MessagesTest, ANewerNetworkAnswerAlwaysWinsAnInFlightDiskLoad) {
        m.open_channel(kServer, kChannel);
        ASSERT_TRUE(m.restore(cached_channel(), page({100, 99}, true)));
        api.answer(history(), page({500, 499}, true));
        EXPECT_EQ(ids(), (Ids{500, 499}));
        EXPECT_FALSE(m.restore(cached_channel(), page({100, 99})));
        EXPECT_EQ(ids(), (Ids{500, 499}));
    }

    TEST_F(MessagesTest, ALiveEmptyHistoryCannotBeRepopulatedByALateSnapshot) {
        open({});
        EXPECT_FALSE(m.restore(cached_channel(), page({100})));
        EXPECT_TRUE(m.messages().empty());
    }

    TEST_F(MessagesTest, CachedHistoryMustMatchOneExactLocationAndUniquePositiveIds) {
        m.pause();
        m.open_channel(kServer, kChannel);
        auto mixed = page({3, 2});
        mixed.messages.back().channel_id = handlers::ChannelId{11};
        EXPECT_FALSE(m.restore(cached_channel(), mixed));
        EXPECT_FALSE(m.restore(cached_channel(), page({3, 3})));
        EXPECT_FALSE(m.restore(cached_channel(), page({0})));
        auto threaded = page({3});
        threaded.messages.front().thread_root_id = handlers::MessageId{2};
        EXPECT_FALSE(m.restore(cached_channel(), threaded));
        auto invalid = cached_channel();
        invalid.user_id = kPeer;
        EXPECT_FALSE(m.restore(invalid, page({3})));
        EXPECT_TRUE(m.messages().empty());
    }

    TEST_F(MessagesTest, FreshConversationCatalogsCannotBeOverwrittenByLateCache) {
        m.directs({conversation(kPeer.value, 5, 2)});
        m.groups({group_conversation()});
        EXPECT_FALSE(m.restore_conversations({}, {}));
        ASSERT_EQ(m.conversations().size(), 1u);
        EXPECT_EQ(m.conversations().front().last_message_id, 5);
        ASSERT_EQ(m.groups().size(), 1u);
        EXPECT_EQ(m.groups().front().id, kGroup);
    }

    TEST_F(MessagesTest, CachedConversationCatalogsYieldToFreshEmptySnapshots) {
        m.pause();
        ASSERT_TRUE(m.restore_conversations({conversation(kPeer.value, 5, 2)}, {group_conversation()}));
        EXPECT_TRUE(api.asked().empty());
        m.resume();
        m.directs({});
        m.groups({});
        EXPECT_TRUE(m.conversations().empty());
        EXPECT_TRUE(m.groups().empty());
        EXPECT_FALSE(m.restore_conversations({conversation(kPeer.value, 5, 2)}, {group_conversation()}));
    }

    TEST_F(MessagesTest, PausingRejectsResponsesFromThePrecedingTransportGeneration) {
        m.open_channel(kServer, kChannel);
        m.pause();
        api.answer(history(), page({8}));
        EXPECT_TRUE(m.messages().empty());
        ASSERT_TRUE(m.restore(cached_channel(), page({3})));
        m.resume();
        api.answer(history(), page({9}));
        EXPECT_EQ(ids(), (Ids{9}));
    }

    TEST_F(MessagesTest, RefusedHistoryInvalidatesItsDiskSnapshotAndRejectsLateHydration) {
        std::vector<handlers::MessageLocation> invalidated;
        auto events = listener(said, incoming);
        events.invalidated = [&](const auto& location) { invalidated.push_back(location); };
        M local(kSelf, handlers::RestApi{api}, ports(), std::move(events));
        local.pause();
        local.open_channel(kServer, kChannel);
        ASSERT_TRUE(local.restore(cached_channel(), page({3})));
        local.resume();
        api.fail(history(), 403);
        EXPECT_EQ(invalidated, std::vector{cached_channel()});
        EXPECT_TRUE(local.messages().empty());
        EXPECT_TRUE(local.restored());
        EXPECT_FALSE(local.restore(cached_channel(), page({3})));
        EXPECT_FALSE(local.can_send("hello"));
    }

    TEST_F(MessagesTest, ReentrantTimelineSwitchDuringQueuedCancelsUnsentPost) {
        std::function<void()> on_queued;
        auto events = listener(said, incoming);
        events.queued = [&] {
            said.push_back("queued");
            if (on_queued)
                std::exchange(on_queued, {})();
        };
        M local(kSelf, handlers::RestApi{api}, ports(), std::move(events));
        local.open_channel(kServer, kChannel);
        api.answer(history(), page({5}));
        said.clear();

        // Switching A -> B inside queued() must cancel the unsent post instead of sending A's body into B.
        on_queued = [&] { local.open_direct(kPeer); };
        local.send("secret for A");
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesCreate>().empty());
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_EQ(local.sending(), M::Sending::Idle);
        EXPECT_EQ(local.pending_message(), nullptr);
        EXPECT_EQ(local.open_peer(), kPeer);

        // Same protection for send_gif: cancelled post must neither send nor lift the GIF.
        local.refresh_gifs();
        api.answer(handlers::GifsList{}, {saved(3), saved(1)});
        api.answer(direct_history(), direct_page({2}));
        said.clear();
        on_queued = [&] { local.open_channel(kServer, kChannel); };
        local.send_gif(handlers::GifId{1});
        EXPECT_TRUE(api.asked<handlers::DmMessagesCreate>().empty());
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesCreate>().empty());
        EXPECT_EQ(local.gifs(), (std::vector{saved(3), saved(1)}));

        // After submission succeeds, switching A -> B still handles the reply for original key A.
        local.open_channel(kServer, kChannel);
        local.send("already sent");
        ASSERT_EQ(api.asked<handlers::ChannelMessagesCreate>().size(), 1u);
        local.open_direct(kPeer);
        api.answer(create("already sent"), channel_message(99, kSelf.value, "already sent"));
        local.open_channel(kServer, kChannel);
        ASSERT_FALSE(local.messages().empty());
        EXPECT_EQ(local.messages().front().id, handlers::MessageId{99});
    }

    TEST_F(MessagesTest, PauseInvalidatesUploadsBeforeAbortingSoSynchronousProgressIsDropped) {
        open({5});
        m.attach("/tmp/a.bin", "a.bin", 100);
        m.upload_gif("/tmp/a.gif", "a.gif", 100);
        const auto attach_op = handlers::AttachmentsCreate{.file = {.name = "a.bin",
                                                                    .bytes = {},
                                                                    .mime_type = "application/octet-stream",
                                                                    .field_name = "file",
                                                                    .path = "/tmp/a.bin"}};
        const auto gif_op = gif_upload();
        const auto attach_opts = api.options(attach_op);
        const auto gif_opts = api.options(gif_op);
        ASSERT_TRUE(attach_opts && attach_opts->transfer && attach_opts->progress);
        ASSERT_TRUE(gif_opts && gif_opts->transfer && gif_opts->progress);

        bool attach_aborted = false;
        bool gif_aborted = false;
        const auto prev_attach_abort = attach_opts->transfer->abort;
        attach_opts->transfer->abort = [&, prev_attach_abort] {
            attach_aborted = true;
            attach_opts->progress(50, 100);
            if (prev_attach_abort)
                prev_attach_abort();
        };
        const auto prev_gif_abort = gif_opts->transfer->abort;
        gif_opts->transfer->abort = [&, prev_gif_abort] {
            gif_aborted = true;
            gif_opts->progress(50, 100);
            if (prev_gif_abort)
                prev_gif_abort();
        };

        said.clear();
        m.pause();
        EXPECT_TRUE(attach_aborted);
        EXPECT_TRUE(gif_aborted);
        EXPECT_TRUE(m.uploads().empty());
        EXPECT_EQ(m.gif_upload(), M::GifUpload::Idle);
        EXPECT_DOUBLE_EQ(m.gif_upload_progress(), 0);
        EXPECT_EQ(heard(), (Said{"composer", "conversation"}));
    }

    TEST_F(MessagesTest, StaleBlocksListCannotOverwriteMutationAndOverlappingOpsReconcile) {
        const handlers::BlocksList list{};
        const handlers::BlockPut put{.user_id = kPeer};
        const handlers::BlockDelete del{.user_id = kPeer};

        // GET blocks in flight -> PUT succeeds -> stale GET ignored and fresh GET re-fetched.
        m.connected(true);
        ASSERT_EQ(api.asked<handlers::BlocksList>().size(), 1u);
        m.block(kPeer);
        api.done(put);
        EXPECT_TRUE(m.blocked(kPeer));
        ASSERT_EQ(api.asked<handlers::BlocksList>().size(), 2u);
        api.answer(list, std::vector{handlers::UserId{9}});
        EXPECT_TRUE(m.blocked(kPeer));
        EXPECT_FALSE(m.blocked(handlers::UserId{9})) << "stale GET must be ignored";
        api.answer(list, std::vector{kPeer, handlers::UserId{9}});
        EXPECT_TRUE(m.blocked(kPeer));
        EXPECT_TRUE(m.blocked(handlers::UserId{9}));

        // Overlapping block + unblock on the same user reconciles with the server once both settle.
        m.unblock(kPeer);
        m.block(kPeer);
        api.done(put);
        EXPECT_TRUE(api.asked<handlers::BlocksList>().empty());
        api.done(del);
        ASSERT_EQ(api.asked<handlers::BlocksList>().size(), 1u);
        api.answer(list, std::vector{kPeer, handlers::UserId{9}});
        EXPECT_TRUE(m.blocked(kPeer));
    }

    TEST_F(MessagesTest, StaleGifsListCannotOverwriteSavedOrRemovedGif) {
        open({5});
        m.refresh_gifs();
        ASSERT_EQ(api.asked<handlers::GifsList>().size(), 1u);
        m.save_gif(kFile);
        api.answer(star(), saved(9, kFile.value));
        ASSERT_EQ(api.asked<handlers::GifsList>().size(), 2u);
        api.answer(handlers::GifsList{}, {saved(3)});
        EXPECT_EQ(m.gifs(), std::vector{saved(9, kFile.value)});
        api.answer(handlers::GifsList{}, {saved(9, kFile.value), saved(3)});
        EXPECT_EQ(m.gifs(), (std::vector{saved(9, kFile.value), saved(3)}));
        EXPECT_TRUE(m.gifs_loaded());

        // Same protection when remove_gif finishes while a refresh_gifs GET is in flight.
        m.refresh_gifs();
        ASSERT_EQ(api.asked<handlers::GifsList>().size(), 1u);
        m.remove_gif(handlers::GifId{9});
        api.done(handlers::GifDelete{.gif_id = handlers::GifId{9}});
        ASSERT_EQ(api.asked<handlers::GifsList>().size(), 2u);
        api.answer(handlers::GifsList{}, {saved(9, kFile.value), saved(3)});
        EXPECT_EQ(m.gifs(), std::vector{saved(3)});
        api.answer(handlers::GifsList{}, {saved(3)});
        EXPECT_EQ(m.gifs(), std::vector{saved(3)});
    }

    TEST_F(MessagesTest, JumpPreservesLocalReadReceiptsAndSuppressesStaleJumpedOnConversationReentrancy) {
        // 1. Channel context jump preserves local read receipts for self-authored messages.
        open({50});
        m.read(handlers::MessageReadFrame{
            .message_id = handlers::MessageId{20},
            .server_id = kServer,
            .channel_id = kChannel,
        });
        m.jump(handlers::MessageId{15});
        auto jumped_msg = channel_message(15, kSelf.value, "m15");
        jumped_msg.read = false;
        api.answer(handlers::ChannelMessagesBrowse{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.around = handlers::MessageId{15},
                                                            .limit = driscord::message_config::kPage}},
                   handlers::MessagePage{.messages = {jumped_msg}, .has_more = false});
        ASSERT_EQ(m.messages().size(), 1u);
        EXPECT_TRUE(m.messages().front().read.value_or(false));

        // 2. Switching timeline synchronously inside listener_.conversation during jump suppresses stale jumped().
        std::vector<std::int64_t> jumped_ids;
        bool switch_on_context = false;
        M* target = nullptr;
        M local{kSelf,
                handlers::RestApi{api},
                ports(),
                {
                    .conversation =
                        [&] {
                            if (switch_on_context && target->in_context()) {
                                switch_on_context = false;
                                target->open_channel(kServer, handlers::ChannelId{99});
                            }
                        },
                    .jumped = [&](handlers::MessageId id) { jumped_ids.push_back(id.value); },
                }};
        target = &local;
        local.open_channel(kServer, kChannel);
        api.answer(history(), page({50}));
        local.jump(handlers::MessageId{10});
        switch_on_context = true;
        api.answer(handlers::ChannelMessagesBrowse{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.around = handlers::MessageId{10},
                                                            .limit = driscord::message_config::kPage}},
                   page({10}));
        EXPECT_TRUE(jumped_ids.empty());
        EXPECT_EQ(local.open_channel(), handlers::ChannelId{99});

        // 3. A reentrant jump to an already loaded message inside listener_.conversation
        // must not be overwritten by the outer jump's stale jumped() callback.
        jumped_ids.clear();
        bool jump_to_11 = false;
        M local_cached{kSelf,
                       handlers::RestApi{api},
                       ports(),
                       {
                           .conversation =
                               [&] {
                                   if (jump_to_11 && target->in_context()) {
                                       jump_to_11 = false;
                                       target->jump(handlers::MessageId{11});
                                   }
                               },
                           .jumped = [&](handlers::MessageId id) { jumped_ids.push_back(id.value); },
                       }};
        target = &local_cached;
        local_cached.open_channel(kServer, kChannel);
        api.answer(history(), page({50}));
        local_cached.jump(handlers::MessageId{10});
        jump_to_11 = true;
        api.answer(handlers::ChannelMessagesBrowse{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.around = handlers::MessageId{10},
                                                            .limit = driscord::message_config::kPage}},
                   page({11, 10}));
        EXPECT_EQ(jumped_ids, (std::vector<std::int64_t>{11}));

        // 4. A cached jump issued BEFORE an older asynchronous jump completes must cancel the older
        // browse without overwriting the window or reporting a stale browse error.
        jumped_ids.clear();
        std::vector<M::Problem> problems;
        M local_preempt{kSelf,
                        handlers::RestApi{api},
                        ports(),
                        {
                            .notice = [&](M::Problem p) { problems.push_back(p); },
                            .jumped = [&](handlers::MessageId id) { jumped_ids.push_back(id.value); },
                        }};
        local_preempt.open_channel(kServer, kChannel);
        api.answer(history(), page({50}));
        local_preempt.jump(handlers::MessageId{10});
        EXPECT_EQ(local_preempt.history(), M::History::Loading);
        local_preempt.jump(handlers::MessageId{50});
        EXPECT_EQ(local_preempt.history(), M::History::Idle);
        EXPECT_EQ(jumped_ids, (std::vector<std::int64_t>{50}));
        api.answer(handlers::ChannelMessagesBrowse{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.around = handlers::MessageId{10},
                                                            .limit = driscord::message_config::kPage}},
                   page({10}));
        ASSERT_EQ(local_preempt.messages().size(), 1u);
        EXPECT_EQ(local_preempt.messages().front().id, handlers::MessageId{50});
        EXPECT_FALSE(local_preempt.in_context());
        EXPECT_EQ(jumped_ids, (std::vector<std::int64_t>{50}));

        // Same check when the superseded older browse fails: no BrowseFailed problem is reported.
        local_preempt.jump(handlers::MessageId{10});
        local_preempt.jump(handlers::MessageId{50});
        api.fail(handlers::ChannelMessagesBrowse{.server_id = kServer,
                                                 .channel_id = kChannel,
                                                 .body = {.around = handlers::MessageId{10},
                                                          .limit = driscord::message_config::kPage}},
                 500);
        EXPECT_TRUE(problems.empty());
        EXPECT_EQ(local_preempt.history(), M::History::Idle);

        // 5. Navigating to thread_root() while a jump is pending must not close the thread if
        // cancel_pending_jump()'s conversation callback reentrantly jumps to a cached reply.
        jumped_ids.clear();
        bool jump_to_8 = false;
        M local_thread{kSelf,
                       handlers::RestApi{api},
                       ports(),
                       {
                           .conversation =
                               [&] {
                                   if (jump_to_8) {
                                       jump_to_8 = false;
                                       target->jump(handlers::MessageId{8});
                                   }
                               },
                           .jumped = [&](handlers::MessageId id) { jumped_ids.push_back(id.value); },
                       }};
        target = &local_thread;
        local_thread.open_channel(kServer, kChannel);
        api.answer(history(), page({5}));
        local_thread.open_thread(handlers::MessageId{5});
        api.answer(thread_history(5), thread_page(5, {8}));
        local_thread.jump(handlers::MessageId{7});
        jump_to_8 = true;
        local_thread.jump(handlers::MessageId{5});
        EXPECT_EQ(local_thread.thread_root(), handlers::MessageId{5});
        EXPECT_EQ(jumped_ids, (std::vector<std::int64_t>{8}));
        api.answer(handlers::ChannelMessagesBrowse{.server_id = kServer,
                                                   .channel_id = kChannel,
                                                   .body = {.thread_root_id = handlers::MessageId{5},
                                                            .around = handlers::MessageId{7},
                                                            .limit = driscord::message_config::kPage}},
                   thread_page(5, {7}));
        EXPECT_EQ(local_thread.thread_root(), handlers::MessageId{5});
        EXPECT_EQ(jumped_ids, (std::vector<std::int64_t>{8}));
        ASSERT_EQ(local_thread.messages().size(), 1u);
        EXPECT_EQ(local_thread.messages().front().id, handlers::MessageId{8});

        // 6. Leaving a conversation during a pending jump settles its cached loading state
        // so returning restores History::Idle rather than stranding pagination.
        M local_leave{kSelf, handlers::RestApi{api}, ports(), {}};
        local_leave.open_channel(kServer, kChannel);
        api.answer(history(), page({50}, true));
        local_leave.jump(handlers::MessageId{10});
        EXPECT_EQ(local_leave.history(), M::History::Loading);
        local_leave.open_channel(kServer, handlers::ChannelId{99});
        api.answer(history(0, handlers::ChannelId{99}), page({99}));
        local_leave.open_channel(kServer, kChannel);
        EXPECT_EQ(local_leave.history(), M::History::Idle);
        local_leave.older();
        EXPECT_EQ(local_leave.history(), M::History::Loading);

        // 7. If a jump interrupts unfinished initial history and the user leaves before either
        // finishes, returning must mark the empty window stale and start a fresh history load.
        M local_interrupted{kSelf, handlers::RestApi{api}, ports(), {}};
        local_interrupted.open_channel(kServer, kChannel);
        EXPECT_EQ(local_interrupted.history(), M::History::Loading);
        local_interrupted.jump(handlers::MessageId{10});
        local_interrupted.open_channel(kServer, handlers::ChannelId{99});
        api.answer(history(0, handlers::ChannelId{99}), page({99}));
        local_interrupted.open_channel(kServer, kChannel);
        EXPECT_EQ(local_interrupted.history(), M::History::Loading);
        EXPECT_FALSE(local_interrupted.cached_page());
        // Discard the stale initial history request and answer the fresh reload.
        api.answer(history(), page({1}));
        api.answer(history(), page({50, 49}));
        ASSERT_EQ(local_interrupted.messages().size(), 2u);
        EXPECT_EQ(local_interrupted.messages().front().id, handlers::MessageId{50});
        EXPECT_EQ(local_interrupted.history(), M::History::Idle);
    }

    TEST_F(MessagesTest, DirectNavigationToOldestCachedConversationAtCapacityRestoresWithoutReload) {
        const auto count = static_cast<std::int64_t>(driscord::message_config::kCachedConversations);
        // Open and load kCachedConversations + 1 channels so the cache is at full capacity (32)
        // with channel 101 as the least recently used cached entry and channel 101 + count active.
        for (std::int64_t i = 0; i <= count; ++i) {
            const handlers::ChannelId ch{101 + i};
            m.open_channel(kServer, ch);
            api.answer(history(0, ch), page({1000 + i}));
        }
        EXPECT_TRUE(pending_actions().empty());

        // Navigate directly to the oldest cached conversation without calling close() first.
        const handlers::ChannelId oldest{101};
        m.open_channel(kServer, oldest);
        EXPECT_TRUE(api.asked<handlers::ChannelMessagesList>().empty());
        EXPECT_EQ(m.history(), M::History::Idle);
        ASSERT_EQ(m.messages().size(), 1u);
        EXPECT_EQ(m.messages().front().id, handlers::MessageId{1000});
    }

    TEST_F(MessagesTest, ReentrantInvalidationListenerOpeningAnotherThreadDoesNotDeleteIt) {
        const handlers::ChannelId doomed{101};
        const handlers::ChannelId other{202};
        M* target = nullptr;
        bool switched = false;
        M local{kSelf,
                handlers::RestApi{api},
                ports(),
                {
                    .invalidated =
                        [&](const handlers::MessageLocation& location) {
                            if (location.channel_id == doomed && !switched) {
                                switched = true;
                                target->open_channel(kServer, other);
                                auto root_page = page({50});
                                root_page.messages.front().channel_id = other;
                                api.answer(history(0, other), root_page);
                                target->open_thread(handlers::MessageId{50});
                                auto reply_page = thread_page(50, {51});
                                reply_page.messages.front().channel_id = other;
                                api.answer(
                                    handlers::ChannelMessagesList{.server_id = kServer,
                                                                  .channel_id = other,
                                                                  .body = {.thread_root_id = handlers::MessageId{50},
                                                                           .limit = driscord::message_config::kPage}},
                                    reply_page);
                            }
                        },
                }};
        target = &local;
        local.open_channel(kServer, doomed);
        api.fail(history(0, doomed), 404);
        EXPECT_TRUE(switched);
        EXPECT_EQ(local.location().channel_id, other);
        EXPECT_EQ(local.thread_root(), handlers::MessageId{50});
        EXPECT_EQ(local.history(), M::History::Idle);
        ASSERT_EQ(local.messages().size(), 1u);
        EXPECT_EQ(local.messages().front().id, handlers::MessageId{51});
    }

    TEST_F(MessagesTest, CanEditCentralizesEligibilityForPendingCommittedSystemAndForwarded) {
        m.open_channel(kServer, kChannel);
        api.answer(history(), page({10}));

        handlers::Message own = channel_message(10, kSelf.value, "mine");
        EXPECT_TRUE(m.can_edit(own));

        handlers::Message pending = own;
        pending.id = handlers::MessageId{0};
        EXPECT_FALSE(m.can_edit(pending));

        handlers::Message theirs = own;
        theirs.author_id = handlers::UserId{99};
        EXPECT_FALSE(m.can_edit(theirs));

        handlers::Message system = own;
        system.kind = handlers::MessageKind::MemberJoin;
        EXPECT_FALSE(m.can_edit(system));

        handlers::Message forwarded = own;
        forwarded.forwarded.emplace();
        forwarded.forwarded->author_name = "Alice";
        EXPECT_FALSE(m.can_edit(forwarded));

        m.pause();
        EXPECT_FALSE(m.can_edit(own));
        m.resume();
        EXPECT_TRUE(m.can_edit(own));
        m.end();
        EXPECT_FALSE(m.can_edit(own));
    }

} // namespace
