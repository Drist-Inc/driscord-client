#pragma once

#include "api/client.hpp"
#include "api/gen/operations.hpp"
#include "api/messages/discovery.hpp"
#include "api/messages/downloads.hpp"
#include "api/messages/typing.hpp"
#include "config.hpp"

#include <chrono>
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace driscord::messages {

    [[nodiscard]] bool valid_location(const handlers::MessageLocation& location);

    class Messages {
    public:
        using Clock = std::chrono::steady_clock;

        static constexpr std::size_t kMaxUploads = handlers::limits::kMessageCreateAttachmentIds.max_items;

        using History = messages::History;

        enum class Sending
        {
            Idle,
            Sending,
            Cooling,
        };

        enum class Forwarding
        {
            Idle,
            Sending,
            Failed,
        };

        enum class Composing
        {
            New,
            Reply,
            Edit,
        };

        enum class UploadState
        {
            Uploading,
            Ready,
            Failed,
        };

        enum class GifUpload
        {
            Idle,
            Uploading,
            Failed,
            TooLarge,
            Quota,
            Full,
            Unsupported,
        };

        enum class Problem
        {
            HistoryFailed,
            SendFailed,
            TooFast,
            Refused,
            EditFailed,
            DeleteFailed,
            UploadFailed,
            UploadTooLarge,
            UploadQuota,
            DownloadFailed,
            BlockFailed,
            ReactFailed,
            GifFailed,
            GifsFull,
            BrowseFailed,
            PinFailed,
            GroupFailed,
            ClearHistoryFailed,
        };

        struct Upload {
            std::uint64_t id = 0;
            std::string name;
            std::int64_t size = 0;
            std::int64_t sent = 0;
            UploadState state = UploadState::Uploading;
            std::optional<handlers::Attachment> attachment;

            bool operator==(const Upload&) const = default;
        };

        struct Ports {
            std::function<Clock::time_point()> now = Clock::now;
            std::function<void(Clock::time_point at, std::function<void()> wake)> wake;
            std::function<std::string(handlers::AttachmentId attachment, bool preview)> cache_path;
            std::function<bool(const std::string& path)> cached;
            std::function<std::string(handlers::GifId gif, bool preview)> gif_cache_path;
        };

        struct AttachmentSource {
            handlers::Attachment attachment;
            std::variant<handlers::ChannelAttachmentGet, handlers::DmAttachmentGet, handlers::ConversationAttachmentGet>
                request;
        };

        struct Listener {
            std::function<void()> conversation;
            std::function<void()> composer;
            std::function<void()> sent;
            std::function<void()> queued;
            std::function<void(Problem)> send_failed;
            std::function<void()> directs;
            std::function<void()> reads;
            std::function<void()> blocks;
            std::function<void(handlers::AttachmentId attachment, bool preview)> file;
            std::function<void()> gifs;
            std::function<void(handlers::GifId gif, bool preview)> gif_file;
            std::function<void()> gif_upload;
            std::function<void(Problem)> notice;
            std::function<void(const handlers::Message&)> incoming;
            std::function<void()> discovery;
            std::function<void()> typing;
            std::function<void(handlers::MessageId)> jumped;
            std::function<void(handlers::ConversationId)> group_opened;
            std::function<void(handlers::ConversationId)> group_removed;
            std::function<void()> group_history;
            std::function<void()> forwarding;
            std::function<void()> forwarded;
            std::function<void(const handlers::MessageLocation&)> invalidated{};
            std::function<void(Problem, const api::Failure&)> failed{};
        };

        Messages(handlers::UserId self, handlers::RestApi api, Ports ports, Listener listener);
        ~Messages();
        Messages(const Messages&) = delete;
        Messages& operator=(const Messages&) = delete;

        [[nodiscard]] std::size_t trim_inactive_history();
        void pause();
        void resume();
        [[nodiscard]] bool live() const noexcept;
        [[nodiscard]] bool restored() const noexcept;
        [[nodiscard]] bool denied() const noexcept;
        [[nodiscard]] std::optional<handlers::MessagePage> cached_page() const;
        bool restore(const handlers::MessageLocation& location, handlers::MessagePage page);
        bool restore_conversations(const std::vector<handlers::DirectConversation>& directs,
                                   const std::vector<handlers::PrivateConversation>& groups);

        void open_channel(handlers::ServerId server, handlers::ChannelId channel);
        void open_thread(handlers::MessageId message);
        void open_next_unread_thread();
        void close_thread();
        void open_direct(handlers::UserId peer);
        void open_group(handlers::ConversationId conversation);
        void create_group(const std::vector<handlers::UserId>& users, const std::string& name);
        void rename_group(const std::string& name);
        void add_group_members(const std::vector<handlers::UserId>& users);
        void leave_group();
        void clear_group_history(handlers::ConversationId conversation);
        void cleared_groups(std::map<handlers::ConversationId, std::int64_t> cutoffs);
        void groups(const std::vector<handlers::PrivateConversation>& conversations);
        void group(const handlers::PrivateConversation& conversation);
        void forget_group(handlers::ConversationId conversation, std::int64_t version);
        void close();
        void older();
        void search(std::string query);
        void more_results();
        void refresh_pins(bool more = false);
        void pin(handlers::MessageId message, bool on);
        void jump(handlers::MessageId message);
        void latest();
        void typing(bool active);
        void typing(const handlers::TypingFrame& frame, std::chrono::milliseconds remaining);
        [[nodiscard]] const std::vector<handlers::Message>& results() const noexcept;
        [[nodiscard]] const std::vector<handlers::Message>& pins() const noexcept;
        [[nodiscard]] History searching() const noexcept;
        [[nodiscard]] History loading_pins() const noexcept;
        [[nodiscard]] bool more_results_available() const noexcept;
        [[nodiscard]] bool more_pins_available() const noexcept;
        [[nodiscard]] bool in_context() const noexcept;
        [[nodiscard]] std::vector<handlers::UserId> typists() const;
        [[nodiscard]] handlers::MessageLocation location() const;
        void forward(const handlers::MessageLocation& source,
                     const handlers::MessageLocation& destination,
                     std::vector<handlers::MessageId> messages);
        void reset_forward();
        [[nodiscard]] Forwarding forwarding() const noexcept;
        void send(const std::string& text, bool with_files = true);
        void send_direct(handlers::UserId peer, const std::string& text);
        void send_report(api::File file,
                         const std::string& description,
                         std::function<void(std::expected<void, api::Failure>)> done);
        void edit(handlers::MessageId message, const std::string& text);
        void reply(handlers::MessageId message, std::string_view quote = {});
        void begin_edit(handlers::MessageId message);
        void edit_last();
        void compose_new();
        void remove(handlers::MessageId message);
        void react(handlers::MessageId message, std::string emoji, bool on);
        void seen(handlers::MessageId newest);

        void attach(const std::string& path, const std::string& name, std::int64_t size);
        void detach(std::uint64_t upload);

        void fetch(handlers::AttachmentId attachment, bool preview, bool reportFailure = true);
        void save(handlers::AttachmentId attachment, const std::string& path);
        void cancel(handlers::AttachmentId attachment, bool preview);
        [[nodiscard]] std::optional<AttachmentSource> attachment_source(handlers::AttachmentId attachment) const;

        void refresh_gifs();
        void upload_gif(const std::string& path, const std::string& name, std::int64_t size);
        void cancel_gif_upload();
        void save_gif(handlers::AttachmentId attachment);
        void remove_gif(handlers::GifId gif);
        void send_gif(handlers::GifId gif);
        void send_link(const std::string& link);
        void fetch_gif(handlers::GifId gif, bool preview);
        void cancel_gif(handlers::GifId gif, bool preview);

        void block(handlers::UserId user);
        void unblock(handlers::UserId user);
        void mute(handlers::UserId user, bool on);
        void mute(handlers::ConversationId conversation, bool on);

        void connected(bool online);
        void resync();
        void servers(const std::vector<handlers::ServerSummary>& servers);
        void forget_channel(handlers::ChannelId channel);
        void directs(const std::vector<handlers::DirectConversation>& conversations);
        void reads(handlers::ServerId server, const std::vector<handlers::ChannelRead>& reads);
        void unread_servers(const std::vector<handlers::ServerId>& servers);
        void received(const handlers::Message& message);
        void read(const handlers::MessageReadFrame& receipt);
        void deleted(handlers::MessageId message);

        void end();
        [[nodiscard]] bool ended() const noexcept;

        [[nodiscard]] std::optional<handlers::ServerId> open_server() const noexcept;
        [[nodiscard]] std::optional<handlers::ChannelId> open_channel() const;
        [[nodiscard]] std::optional<handlers::MessageId> thread_root() const;
        [[nodiscard]] const handlers::Message& thread_message() const noexcept;
        [[nodiscard]] std::optional<handlers::UserId> open_peer() const;
        [[nodiscard]] std::optional<handlers::ConversationId> open_group() const;
        [[nodiscard]] const std::vector<handlers::PrivateConversation>& groups() const noexcept;
        [[nodiscard]] const std::vector<handlers::Message>& messages() const noexcept;
        [[nodiscard]] const handlers::Message* pending_message() const noexcept;
        [[nodiscard]] bool has_more() const noexcept;
        [[nodiscard]] History history() const noexcept;
        [[nodiscard]] Sending sending() const noexcept;
        [[nodiscard]] std::int64_t read_before_open() const noexcept;
        [[nodiscard]] const std::vector<Upload>& uploads() const noexcept;
        [[nodiscard]] bool has_upload(std::uint64_t id) const;
        [[nodiscard]] bool can_send(const std::string& text, bool with_files = true) const;
        [[nodiscard]] bool can_edit(const handlers::Message& message) const noexcept;
        [[nodiscard]] Composing composing() const noexcept;
        [[nodiscard]] const handlers::Message& aimed() const noexcept;
        [[nodiscard]] const std::optional<std::string>& aimed_quote() const noexcept;

        [[nodiscard]] const std::vector<handlers::DirectConversation>& conversations() const noexcept;
        [[nodiscard]] const std::map<handlers::ServerId, std::vector<handlers::ChannelRead>>&
        channel_reads() const noexcept;
        [[nodiscard]] bool unread(handlers::ChannelId channel) const;
        [[nodiscard]] bool thread_unread(handlers::MessageId root) const;
        [[nodiscard]] std::optional<handlers::MessageId> next_unread_thread() const;
        [[nodiscard]] const std::set<handlers::ServerId>& unread_servers() const noexcept;
        [[nodiscard]] bool unread(handlers::UserId peer) const;
        [[nodiscard]] bool direct_unread() const;
        [[nodiscard]] bool blocked(handlers::UserId user) const;
        [[nodiscard]] const std::set<handlers::UserId>& blocked_users() const noexcept;
        [[nodiscard]] bool muted(handlers::UserId user) const;
        [[nodiscard]] const std::set<handlers::UserId>& muted_users() const noexcept;
        [[nodiscard]] bool muted(handlers::ConversationId conversation) const;
        [[nodiscard]] const std::set<handlers::ConversationId>& muted_groups() const noexcept;
        [[nodiscard]] bool group_saving() const;
        [[nodiscard]] bool group_history_clearing() const;
        [[nodiscard]] const std::map<handlers::ConversationId, std::int64_t>& cleared_groups() const noexcept;

        [[nodiscard]] std::string file(handlers::AttachmentId attachment, bool preview) const;
        [[nodiscard]] std::optional<double> progress(handlers::AttachmentId attachment, bool preview) const;

        [[nodiscard]] const std::vector<handlers::SavedGif>& gifs() const noexcept;
        [[nodiscard]] bool gifs_loaded() const noexcept;
        [[nodiscard]] GifUpload gif_upload() const noexcept;
        [[nodiscard]] double gif_upload_progress() const noexcept;
        [[nodiscard]] std::string gif_file(handlers::GifId gif, bool preview) const;
        [[nodiscard]] std::optional<double> gif_progress(handlers::GifId gif, bool preview) const;

    private:
        enum class Place
        {
            None,
            Channel,
            Direct,
            Group,
        };

        using Transfers = std::vector<std::shared_ptr<api::Transfer>>;

        struct Timeline {
            Place kind = Place::None;
            handlers::ServerId server{};
            handlers::ChannelId channel{};
            handlers::UserId peer{};
            handlers::ConversationId group{};
            std::optional<handlers::MessageId> root{};

            static Timeline in_channel(handlers::ServerId server,
                                       handlers::ChannelId channel,
                                       std::optional<handlers::MessageId> root = {});
            static Timeline direct(handlers::UserId peer);
            static Timeline in_group(handlers::ConversationId group);
            static Timeline from_location(const handlers::MessageLocation& location,
                                          std::optional<handlers::MessageId> root = {});
            static Timeline for_message(const handlers::Message& message, handlers::UserId self);
            [[nodiscard]] handlers::MessageLocation location() const;

            auto operator<=>(const Timeline&) const = default;
        };

        enum class Source
        {
            Empty,
            Restored,
            Live,
            Denied
        };
        enum class Mode
        {
            Live,
            Paused
        };

        struct Window {
            Source source = Source::Empty;
            std::vector<handlers::Message> messages;
            bool has_more = false;
            History history = History::Idle;
            std::uint64_t request = 0;
            std::int64_t stale_through = 0;
            bool stale = true;
            std::uint64_t used = 0;
            std::map<handlers::MessageId, std::optional<handlers::Message>> updates;
        };

        struct ChannelReceipt {
            std::int64_t last_message_id = 0;
            bool seeded = false;
        };

        class TimelineHistory final {
        public:
            struct LoadApplied {
                bool accepted = false;
                bool active = false;
                bool was_restored = false;
                std::int64_t newest = 0;
            };

            struct LoadFailed {
                bool accepted = false;
                bool active = false;
                bool became_denied = false;
                bool denied = false;
            };

            struct JumpTicket {
                std::uint64_t request = 0;
                std::uint64_t sequence = 0;
            };

            enum class JumpApplied
            {
                Ignored,
                Superseded,
                Applied,
            };

            [[nodiscard]] const Window& active() const noexcept;
            [[nodiscard]] Window& active() noexcept;
            [[nodiscard]] std::uint64_t active_request() const noexcept;
            [[nodiscard]] std::uint64_t jump_sequence() const noexcept;
            [[nodiscard]] std::uint64_t next_jump_sequence() noexcept;

            void pause();
            void mark_all_stale();
            [[nodiscard]] std::optional<handlers::MessagePage> cached_page(bool in_thread, bool valid) const;
            bool restore(const Timeline& key, const Timeline& active_key, handlers::MessagePage page);
            void switch_place(const Timeline& leaving, const Timeline& entering, bool force_stale);
            void reset_current();
            void clear_all();
            [[nodiscard]] std::size_t trim_inactive();
            void clear_cache();
            void erase_group(handlers::ConversationId conversation);
            void erase_servers(const std::function<bool(handlers::ServerId)>& gone);
            void erase_channel(handlers::ChannelId channel);
            void erase_missing_channels(handlers::ServerId server, const std::vector<handlers::ChannelRead>& reads);
            void erase_thread_root(handlers::MessageId root);
            void clear_active_group_history(handlers::MessagePage remaining);

            [[nodiscard]] std::uint64_t begin_load(bool older);
            [[nodiscard]] LoadApplied finish_load(const Timeline& key,
                                                  const Timeline& active_key,
                                                  std::uint64_t request,
                                                  handlers::MessagePage page,
                                                  bool older,
                                                  const std::function<void(handlers::Message&)>& apply_read_state);
            [[nodiscard]] LoadFailed
            fail_load(const Timeline& key, const Timeline& active_key, std::uint64_t request, bool older, bool denied);

            bool cancel_pending_jump();
            [[nodiscard]] JumpTicket begin_jump();
            [[nodiscard]] JumpApplied
            finish_jump(std::uint64_t request, std::uint64_t sequence, std::optional<handlers::MessagePage> page);

            bool receive(const Timeline& key,
                         const Timeline& active_key,
                         bool apply_to_active_window,
                         const handlers::Message& message);
            bool erase_message(handlers::MessageId message);
            bool patch_message(const Timeline& key,
                               const Timeline& active_key,
                               handlers::MessageId message,
                               const std::function<bool(handlers::Message&)>& update);
            [[nodiscard]] handlers::Message* find_in_active(handlers::MessageId message);
            [[nodiscard]] const handlers::Message* find_in_active(handlers::MessageId message) const;
            [[nodiscard]] bool known_read(handlers::MessageId id) const;
            bool apply_read_to_all(const std::function<void(handlers::Message&)>& update);

        private:
            static void trim(Window& window);
            static bool upsert(Window& window, const handlers::Message& message);
            void evict_oldest();
            [[nodiscard]] Window* find_window(const Timeline& key, const Timeline& active_key);

            Window current_;
            std::map<Timeline, Window> cache_;
            std::uint64_t used_ = 0;
            std::uint64_t asked_ = 0;
            std::uint64_t jump_sequence_ = 0;
            std::uint64_t jump_request_ = 0;
        };

        class ReadState final {
        public:
            struct ResyncPut {
                Timeline key;
                std::uint64_t request = 0;
                handlers::ChannelReadPut op;
            };

            void apply_receipt(handlers::Message& message,
                               handlers::UserId self,
                               bool preserve,
                               const TimelineHistory& history,
                               const Discovery& discovery) const;
            bool record_receipt(const Timeline& key,
                                handlers::MessageId message_id,
                                handlers::UserId self,
                                TimelineHistory& history,
                                handlers::Message& thread_message,
                                Discovery& discovery);

            [[nodiscard]] handlers::ChannelRead* channel_read(const Timeline& key);
            [[nodiscard]] const handlers::ChannelRead* channel_read(const Timeline& key) const;
            bool track_thread(const Timeline& key);
            bool mark_channel(const Timeline& key,
                              const handlers::Message& message,
                              handlers::UserId self,
                              std::optional<handlers::MessageId> active_thread_root);
            bool fresh_channel_message(const Timeline& key, handlers::MessageId id);
            bool update_server_reads(handlers::ServerId server, const std::vector<handlers::ChannelRead>& reads);
            bool update_unread_servers(const std::vector<handlers::ServerId>& servers);
            bool erase_servers(const std::function<bool(handlers::ServerId)>& gone);
            void forget_channel(handlers::ChannelId channel);
            bool on_message_deleted(handlers::MessageId message);

            void reset_place();
            void pause();
            void clear_all();
            void seed_for_resync();
            [[nodiscard]] std::vector<ResyncPut> prepare_resync_thread_reads();

            [[nodiscard]] std::uint64_t begin_put(const Timeline& key);
            bool consume_failed_thread_read(const Timeline& key, const api::Failure& failure, std::uint64_t request);
            [[nodiscard]] std::optional<handlers::MessageId> finish_put();
            void clear_mark_next();
            void queue_next_mark(handlers::MessageId message);

            void set_read_before_open(std::int64_t id) noexcept;
            void clear_read_before_open_if_caught_up(std::int64_t newest) noexcept;
            void raise_seen(std::int64_t id) noexcept;
            [[nodiscard]] std::int64_t read_before_open() const noexcept;
            [[nodiscard]] std::int64_t seen() const noexcept;
            [[nodiscard]] bool marking() const noexcept;
            [[nodiscard]] const std::optional<handlers::MessageId>& mark_next() const noexcept;

            [[nodiscard]] const std::map<handlers::ServerId, std::vector<handlers::ChannelRead>>&
            channel_reads() const noexcept;
            [[nodiscard]] const std::set<handlers::ServerId>& unread_servers() const noexcept;
            [[nodiscard]] bool unread(handlers::ChannelId channel) const;
            [[nodiscard]] bool thread_unread(handlers::MessageId root) const;
            [[nodiscard]] std::optional<handlers::MessageId> next_unread_thread(const Timeline& current) const;

        private:
            std::map<Timeline, handlers::MessageId> receipts_;
            std::map<handlers::ServerId, std::vector<handlers::ChannelRead>> reads_;
            std::map<Timeline, ChannelReceipt> received_channels_;
            std::map<Timeline, std::uint64_t> pending_thread_reads_;
            std::uint64_t read_asked_ = 0;
            std::set<handlers::ServerId> unread_servers_;
            std::int64_t read_before_open_ = 0;
            std::int64_t seen_ = 0;
            bool marking_ = false;
            std::optional<handlers::MessageId> mark_next_;
        };

        class Uploads final {
        public:
            struct Started {
                std::uint64_t id = 0;
                std::shared_ptr<api::Transfer> transfer;
            };

            struct Detached {
                bool removed = false;
                Timeline place;
                std::shared_ptr<api::Transfer> transfer;
            };

            enum class Completed
            {
                Missing,
                Ready,
                Failed,
            };

            struct Finished {
                Completed status = Completed::Missing;
                Timeline place;
            };

            [[nodiscard]] const std::vector<Upload>& items(const Timeline& place) const noexcept;
            [[nodiscard]] bool contains(std::uint64_t id) const;
            [[nodiscard]] bool empty(const Timeline& place) const noexcept;
            [[nodiscard]] std::size_t size(const Timeline& place) const noexcept;
            [[nodiscard]] std::uint64_t last_id() const noexcept;
            [[nodiscard]] bool any_uploading(const Timeline& place) const;
            [[nodiscard]] std::size_t ready_count(const Timeline& place) const;
            [[nodiscard]] std::optional<std::vector<handlers::AttachmentId>>
            ready_attachment_ids(const Timeline& place) const;
            void collect_attachments(const Timeline& place,
                                     const std::vector<handlers::AttachmentId>& ids,
                                     std::vector<handlers::Attachment>& out) const;

            [[nodiscard]] Started begin(const Timeline& place, const std::string& name, std::int64_t size, bool fits);
            [[nodiscard]] std::optional<Timeline> progress(std::uint64_t id, std::int64_t sent);
            [[nodiscard]] Finished finish(std::uint64_t id, const api::Answer<handlers::AttachmentsCreate>& reply);
            [[nodiscard]] Detached detach(std::uint64_t id);
            void remove_through(const Timeline& place, std::uint64_t through);
            [[nodiscard]] Transfers extract_and_erase_if(const std::function<bool(const Timeline&)>& pred);
            [[nodiscard]] Transfers extract_and_clear();

        private:
            std::map<Timeline, std::vector<Upload>> by_place_;
            std::map<std::uint64_t, Timeline> place_of_;
            std::uint64_t last_id_ = 0;
            std::map<std::uint64_t, std::shared_ptr<api::Transfer>> transfers_;
        };

        static void abort_transfer(const std::shared_ptr<api::Transfer>& transfer);
        [[nodiscard]] static handlers::MessagePreview message_preview(const handlers::Message& message);

        template<class Op, class Answered>
        void ask(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                 const Op& op,
                 Answered answered,
                 api::SendOptions options = {}) {
            if (!live())
                return;
            (api_.*method)(
                op,
                [this,
                 alive = std::weak_ptr(alive_),
                 transport = transport_generation_,
                 answered = std::move(answered)](const api::Answer<Op>& reply) {
                    if (alive.expired() || !live() || transport != transport_generation_)
                        return;
                    answered(reply);
                },
                std::move(options));
        }
        void say(const std::function<void()>& listener) const;
        void notice(Problem problem) const;
        void notice(Problem problem, const api::Failure& failure) const;
        void filed(const DownloadKey& file) const;
        [[nodiscard]] std::string cache_path(const DownloadKey& file) const;

        void enter(Timeline next, handlers::Message root = {});
        [[nodiscard]] Transfers forget_place();
        void apply_directs(const std::vector<handlers::DirectConversation>& conversations);
        void apply_groups(const std::vector<handlers::PrivateConversation>& conversations);
        void put_group(const handlers::PrivateConversation& conversation);
        void load_newest();
        void refresh_group(handlers::ConversationId conversation);
        void refresh_thread();
        void load(std::optional<handlers::MessageId> before);
        void filter_history(handlers::MessagePage& page, handlers::ConversationId conversation);
        void conceal_reply(handlers::Message& message) const;
        void read_state(handlers::Message& message, bool preserve = false);
        [[nodiscard]] std::int64_t cleared_through(handlers::ConversationId conversation) const;
        [[nodiscard]] handlers::Message* held(handlers::MessageId message);
        bool mark_reaction(handlers::Message& message, const std::string& emoji, bool on) const;
        [[nodiscard]] std::optional<bool> pending_reaction(handlers::MessageId message, const std::string& emoji);
        void send_reaction(handlers::MessageId message, const std::string& emoji, api::Attempt attempt);
        void reacted(handlers::MessageId message,
                     const std::string& emoji,
                     api::Attempt attempt,
                     const api::Failure* failure);
        void finish_reaction(handlers::MessageId message, const std::string& emoji, const api::Failure* failure);

        bool mark_direct(const handlers::Message& message, handlers::UserId other);
        bool mark_group(const handlers::Message& message);
        [[nodiscard]] bool fresh_message(const Timeline& key, const handlers::Message& message);
        [[nodiscard]] std::int64_t* read_mark();
        bool raise_read(std::int64_t message);
        void put_read(handlers::MessageId message);
        void failed_thread_read(const Timeline& key, const api::Failure& failure, std::uint64_t request);

        void aim(Composing composing, handlers::Message message, std::optional<std::string> quote = {});
        [[nodiscard]] std::optional<handlers::MessageId> replying() const;
        bool post(handlers::MessageCreate body, std::uint64_t through);
        void created(const api::Answer<handlers::ChannelMessagesCreate>& reply,
                     std::uint64_t through,
                     std::optional<handlers::MessageId> replied,
                     const std::optional<std::string>& quote);
        void cool();
        void uploading(std::uint64_t upload, std::int64_t sent);
        void uploaded(std::uint64_t upload, const api::Answer<handlers::AttachmentsCreate>& reply);

        [[nodiscard]] bool pending_attachment(handlers::AttachmentId attachment) const;
        void start_download(const DownloadKey& file,
                            api::SendOptions options,
                            std::function<void(std::expected<void, api::Failure>)> done);

        void gif_saved(const handlers::SavedGif& gif);
        bool lift_gif(handlers::GifId gif);

        void load_blocks();

        const handlers::UserId self_;
        handlers::RestApi api_;
        const Ports ports_;
        const Listener listener_;
        Typing typing_;
        Discovery discovery_;
        Downloads downloads_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        bool ended_ = false;
        Mode mode_ = Mode::Live;
        std::uint64_t transport_generation_ = 0;
        Source directs_source_ = Source::Empty;
        Source groups_source_ = Source::Empty;

        Timeline current_;
        handlers::Message thread_message_;
        std::uint64_t generation_ = 0;

        enum class View
        {
            Latest,
            Context
        };
        void send_typing(bool active);
        template<class Answered>
        bool browse_current(handlers::MessageBrowse body, Answered answered);
        [[nodiscard]] bool browse(const handlers::MessageBrowse& body, Discovery::Answered answered);
        View view_ = View::Latest;

        TimelineHistory history_;
        ReadState read_state_;
        std::uint64_t thread_asked_ = 0;
        handlers::MessageId opening_thread_;
        bool away_ = false;

        std::vector<handlers::DirectConversation> conversations_;
        std::vector<handlers::PrivateConversation> groups_;
        std::map<handlers::ConversationId, std::int64_t> group_versions_;
        std::map<handlers::ConversationId, std::int64_t> removed_groups_;
        std::set<handlers::ConversationId> group_changes_;
        handlers::ConversationId clearing_group_;
        std::map<handlers::ConversationId, std::int64_t> cleared_groups_;

        Forwarding forwarding_ = Forwarding::Idle;
        std::uint64_t forward_asked_ = 0;

        Sending sending_ = Sending::Idle;
        std::optional<handlers::Message> pending_message_;
        Timeline pending_place_;
        bool pending_confirmed_ = false;
        std::uint64_t cooling_ = 0;
        Composing composing_ = Composing::New;
        handlers::Message aimed_;
        std::optional<std::string> aimed_quote_;
        Uploads uploads_;

        std::vector<handlers::SavedGif> gifs_;
        std::uint64_t gifs_asked_ = 0;
        bool gifs_loaded_ = false;
        bool gifs_loading_ = false;
        GifUpload gif_upload_ = GifUpload::Idle;
        std::int64_t gif_upload_size_ = 0;
        std::int64_t gif_upload_sent_ = 0;
        std::uint64_t gif_upload_asked_ = 0;
        std::shared_ptr<api::Transfer> gif_upload_transfer_;
        std::shared_ptr<api::Transfer> report_transfer_;

        struct PendingBlock {
            std::size_t count = 0;
            bool conflicted = false;
        };
        std::set<handlers::UserId> blocked_;
        std::set<handlers::UserId> muted_;
        std::set<handlers::ConversationId> muted_groups_;
        std::uint64_t blocks_asked_ = 0;
        bool blocks_loading_ = false;
        std::map<handlers::UserId, PendingBlock> block_pending_;

        struct PendingEdit {
            std::uint64_t serial = 0;
            std::string baseline_content;
        };
        struct PendingPin {
            std::uint64_t serial = 0;
            Timeline place;
            bool had_shown = false;
            std::optional<bool> baseline_pinned;
        };
        std::map<handlers::MessageId, PendingPin> pinning_;
        std::uint64_t pin_serial_ = 0;
        struct PendingReaction {
            bool on;
            bool confirmed = false;
        };
        std::map<std::pair<handlers::MessageId, std::string>, PendingReaction> reacting_;
        std::map<handlers::MessageId, PendingEdit> editing_;
        std::uint64_t edit_serial_ = 0;
    };

    [[nodiscard]] const char* to_string(Messages::Problem problem);

} // namespace driscord::messages
