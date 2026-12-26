#include "api/messages/messages.hpp"

#include "utils/log.hpp"

#include <algorithm>
#include <utility>

namespace driscord::messages {
    void Messages::ReadState::apply_receipt(handlers::Message& message,
                                            handlers::UserId self,
                                            bool preserve,
                                            const TimelineHistory& history,
                                            const Discovery& discovery) const {
        if (message.author_id != self || message.kind || message.id.value <= 0 || message.read.value_or(false))
            return;
        const auto key = Timeline::for_message(message, self);
        if (const auto at = receipts_.find(key); at != receipts_.end() && message.id <= at->second) {
            message.read = true;
            return;
        }
        if (!message.thread_root_id && message.channel_id &&
            receipts_.contains(Timeline::in_channel(key.server, key.channel, message.id))) {
            message.read = true;
            return;
        }
        if (!preserve)
            return;
        const auto read_before = [&message](const auto& messages) {
            const auto at = std::ranges::find(messages, message.id, &handlers::Message::id);
            return at != messages.end() && at->read.value_or(false);
        };
        if (history.known_read(message.id) || read_before(discovery.results()) || read_before(discovery.pins()))
            message.read = true;
    }

    bool Messages::ReadState::record_receipt(const Timeline& key,
                                             handlers::MessageId message_id,
                                             handlers::UserId self,
                                             TimelineHistory& history,
                                             handlers::Message& thread_message,
                                             Discovery& discovery) {
        auto& through = receipts_[key];
        through = std::max(through, message_id);
        const auto update = [this, self, &history, &discovery](handlers::Message& message) {
            apply_receipt(message, self, false, history, discovery);
        };
        bool changed = history.apply_read_to_all(update);
        const auto root_read = thread_message.read;
        update(thread_message);
        changed = changed || thread_message.read != root_read;
        discovery.read(update);
        return changed;
    }

    handlers::ChannelRead* Messages::ReadState::channel_read(const Timeline& key) {
        const auto held = reads_.find(key.server);
        if (held == reads_.end())
            return nullptr;
        const auto at = std::ranges::find_if(held->second, [&key](const auto& mark) {
            return mark.channel_id == key.channel && mark.thread_root_id == key.root;
        });
        return at == held->second.end() ? nullptr : &*at;
    }

    const handlers::ChannelRead* Messages::ReadState::channel_read(const Timeline& key) const {
        const auto held = reads_.find(key.server);
        if (held == reads_.end())
            return nullptr;
        const auto at = std::ranges::find_if(held->second, [&key](const auto& mark) {
            return mark.channel_id == key.channel && mark.thread_root_id == key.root;
        });
        return at == held->second.end() ? nullptr : &*at;
    }

    bool Messages::ReadState::track_thread(const Timeline& key) {
        if (!key.root || channel_read(key))
            return false;
        handlers::ChannelRead mark;
        mark.channel_id = key.channel;
        mark.thread_root_id = key.root;
        mark.last_message_id = key.root->value;
        mark.last_read_id = key.root->value;
        reads_[key.server].push_back(mark);
        return true;
    }

    bool Messages::ReadState::mark_channel(const Timeline& key,
                                           const handlers::Message& message,
                                           handlers::UserId self,
                                           std::optional<handlers::MessageId> active_thread_root) {
        if (key.root && message.author_id == self)
            return track_thread(key);
        auto* held = channel_read(key);
        if (!held)
            return false;
        const auto before = *held;
        if (!key.root && message.id.value >= held->last_message_id)
            held->last_message = message_preview(message);
        held->last_message_id = std::max(held->last_message_id, message.id.value);
        if (message.author_id == self && active_thread_root != message.id)
            held->last_read_id = std::max(held->last_read_id, message.id.value);
        return *held != before;
    }

    bool Messages::ReadState::fresh_channel_message(const Timeline& key, handlers::MessageId id) {
        auto& received = received_channels_[key];
        const bool fresh = id.value > received.last_message_id;
        received.last_message_id = std::max(received.last_message_id, id.value);
        return fresh;
    }

    bool Messages::ReadState::update_server_reads(handlers::ServerId server,
                                                  const std::vector<handlers::ChannelRead>& reads) {
        auto& marks = reads_[server];
        const auto before = std::exchange(marks, reads);
        for (auto& mark : marks) {
            const auto key = Timeline::in_channel(server, mark.channel_id, mark.thread_root_id);
            auto& received = received_channels_[key];
            if (!received.seeded) {
                received.last_message_id = std::max(received.last_message_id, mark.last_message_id);
                received.seeded = true;
            }
            const auto held = std::ranges::find_if(before, [&mark](const auto& held) {
                return held.channel_id == mark.channel_id && held.thread_root_id == mark.thread_root_id;
            });
            if (mark.thread_root_id && (held == before.end() || mark.last_read_id >= held->last_read_id))
                pending_thread_reads_.erase(key);
            if (held != before.end())
                mark.last_read_id = std::max(mark.last_read_id, held->last_read_id);
        }
        // A server frame queued before opening may omit a subscription whose PUT is still in flight.
        for (const auto& mark : before) {
            if (mark.thread_root_id &&
                pending_thread_reads_.contains(Timeline::in_channel(server, mark.channel_id, mark.thread_root_id)) &&
                std::ranges::none_of(marks,
                                     [&mark](const auto& held) {
                                         return held.channel_id == mark.channel_id &&
                                                held.thread_root_id == mark.thread_root_id;
                                     }) &&
                std::ranges::any_of(marks, [&mark](const auto& main) {
                    return main.channel_id == mark.channel_id && !main.thread_root_id;
                }))
                marks.push_back(mark);
        }
        std::erase_if(pending_thread_reads_, [server, &marks](const auto& entry) {
            const auto& key = entry.first;
            return key.server == server && std::ranges::none_of(marks, [&key](const auto& mark) {
                       return mark.channel_id == key.channel && !mark.thread_root_id;
                   });
        });
        return marks != before;
    }

    bool Messages::ReadState::update_unread_servers(const std::vector<handlers::ServerId>& servers) {
        const std::set<handlers::ServerId> next(servers.begin(), servers.end());
        return std::exchange(unread_servers_, next) != next;
    }

    bool Messages::ReadState::erase_servers(const std::function<bool(handlers::ServerId)>& gone) {
        const auto removed_reads = std::erase_if(reads_, [&gone](const auto& entry) { return gone(entry.first); });
        std::erase_if(pending_thread_reads_, [&gone](const auto& entry) { return gone(entry.first.server); });
        std::erase_if(received_channels_, [&gone](const auto& entry) { return gone(entry.first.server); });
        const auto removed_unread = std::erase_if(unread_servers_, gone);
        return removed_reads > 0 || removed_unread > 0;
    }

    void Messages::ReadState::forget_channel(handlers::ChannelId channel) {
        std::erase_if(pending_thread_reads_, [channel](const auto& entry) { return entry.first.channel == channel; });
        std::erase_if(received_channels_, [channel](const auto& entry) { return entry.first.channel == channel; });
    }

    bool Messages::ReadState::on_message_deleted(handlers::MessageId message) {
        std::erase_if(pending_thread_reads_, [message](const auto& entry) { return entry.first.root == message; });
        bool marks = false;
        for (auto& [server, reads] : reads_) {
            for (auto& read : reads) {
                if (read.last_message_id == message.value && read.last_message) {
                    read.last_message.reset();
                    marks = true;
                }
            }
            marks = std::erase_if(reads, [message](const auto& mark) { return mark.thread_root_id == message; }) > 0 ||
                    marks;
        }
        return marks;
    }

    void Messages::ReadState::reset_place() {
        read_before_open_ = 0;
        seen_ = 0;
        marking_ = false;
        mark_next_.reset();
    }

    void Messages::ReadState::pause() {
        marking_ = false;
        mark_next_.reset();
    }

    void Messages::ReadState::clear_all() {
        receipts_.clear();
        reads_.clear();
        received_channels_.clear();
        pending_thread_reads_.clear();
        unread_servers_.clear();
        reset_place();
    }

    void Messages::ReadState::seed_for_resync() {
        for (auto& [key, received] : received_channels_) received.seeded = false;
    }

    std::vector<Messages::ReadState::ResyncPut> Messages::ReadState::prepare_resync_thread_reads() {
        std::vector<ResyncPut> puts;
        for (auto& [key, request] : pending_thread_reads_) {
            const auto* mark = channel_read(key);
            if (!mark)
                continue;
            request = ++read_asked_;
            puts.push_back(ResyncPut{
                .key = key,
                .request = request,
                .op =
                    handlers::ChannelReadPut{
                        .server_id = key.server,
                        .channel_id = key.channel,
                        .body =
                            {
                                .message_id = handlers::MessageId{mark->last_read_id},
                                .thread_root_id = key.root,
                            },
                    },
            });
        }
        return puts;
    }

    std::uint64_t Messages::ReadState::begin_put(const Timeline& key) {
        marking_ = true;
        mark_next_.reset();
        const auto request = key.root ? ++read_asked_ : 0;
        if (key.root)
            pending_thread_reads_[key] = request;
        return request;
    }

    bool Messages::ReadState::consume_failed_thread_read(const Timeline& key,
                                                         const api::Failure& failure,
                                                         std::uint64_t request) {
        if (!key.root || (failure.status != 400 && failure.status != 403 && failure.status != 404))
            return false;
        const auto pending = pending_thread_reads_.find(key);
        if (pending == pending_thread_reads_.end() || pending->second != request)
            return false;
        pending_thread_reads_.erase(pending);
        return true;
    }

    std::optional<handlers::MessageId> Messages::ReadState::finish_put() {
        marking_ = false;
        return std::exchange(mark_next_, std::nullopt);
    }

    void Messages::ReadState::clear_mark_next() { mark_next_.reset(); }

    void Messages::ReadState::queue_next_mark(handlers::MessageId message) { mark_next_ = message; }

    void Messages::ReadState::set_read_before_open(std::int64_t id) noexcept { read_before_open_ = id; }

    void Messages::ReadState::clear_read_before_open_if_caught_up(std::int64_t newest) noexcept {
        if (read_before_open_ >= newest)
            read_before_open_ = 0;
    }

    void Messages::ReadState::raise_seen(std::int64_t id) noexcept { seen_ = std::max(seen_, id); }
    std::int64_t Messages::ReadState::read_before_open() const noexcept { return read_before_open_; }
    std::int64_t Messages::ReadState::seen() const noexcept { return seen_; }
    bool Messages::ReadState::marking() const noexcept { return marking_; }
    const std::optional<handlers::MessageId>& Messages::ReadState::mark_next() const noexcept { return mark_next_; }

    const std::map<handlers::ServerId, std::vector<handlers::ChannelRead>>&
    Messages::ReadState::channel_reads() const noexcept {
        return reads_;
    }

    const std::set<handlers::ServerId>& Messages::ReadState::unread_servers() const noexcept { return unread_servers_; }

    bool Messages::ReadState::unread(handlers::ChannelId channel) const {
        return std::ranges::any_of(reads_, [channel](const auto& entry) {
            return std::ranges::any_of(entry.second, [channel](const auto& mark) {
                return mark.channel_id == channel && mark.last_message_id > mark.last_read_id;
            });
        });
    }

    bool Messages::ReadState::thread_unread(handlers::MessageId root) const {
        return std::ranges::any_of(reads_, [root](const auto& entry) {
            return std::ranges::any_of(entry.second, [root](const auto& mark) {
                return mark.thread_root_id == root && mark.last_message_id > mark.last_read_id;
            });
        });
    }

    std::optional<handlers::MessageId> Messages::ReadState::next_unread_thread(const Timeline& current) const {
        if (current.kind != Place::Channel)
            return std::nullopt;
        const auto server = reads_.find(current.server);
        if (server == reads_.end())
            return std::nullopt;
        const auto at = std::ranges::find_if(server->second, [&current](const auto& mark) {
            return mark.channel_id == current.channel && mark.thread_root_id && mark.thread_root_id != current.root &&
                   mark.last_message_id > mark.last_read_id;
        });
        return at == server->second.end() ? std::nullopt : at->thread_root_id;
    }

    void Messages::read_state(handlers::Message& message, bool preserve) {
        read_state_.apply_receipt(message, self_, preserve, history_, discovery_);
    }

    void Messages::read(const handlers::MessageReadFrame& receipt) {
        if (!live())
            return;
        const handlers::MessageLocation location{.server_id = receipt.server_id,
                                                 .channel_id = receipt.channel_id,
                                                 .user_id = receipt.recipient_id,
                                                 .conversation_id = receipt.conversation_id};
        const auto key = Timeline::from_location(location, receipt.thread_root_id);
        if (receipt.message_id.value <= 0 || key.kind == Place::None)
            return;
        if (read_state_.record_receipt(key, receipt.message_id, self_, history_, thread_message_, discovery_))
            say(listener_.conversation);
    }

    const std::map<handlers::ServerId, std::vector<handlers::ChannelRead>>& Messages::channel_reads() const noexcept {
        return read_state_.channel_reads();
    }

    void Messages::reads(handlers::ServerId server, const std::vector<handlers::ChannelRead>& reads) {
        if (ended_)
            return;
        const bool marks_changed = read_state_.update_server_reads(server, reads);
        history_.erase_missing_channels(server, reads);
        const bool raised = raise_read(read_state_.seen());
        if (marks_changed || (current_.kind == Place::Channel && current_.server == server && raised))
            say(listener_.reads);
    }

    void Messages::unread_servers(const std::vector<handlers::ServerId>& servers) {
        if (ended_)
            return;
        if (read_state_.update_unread_servers(servers))
            say(listener_.reads);
    }

    std::int64_t* Messages::read_mark() {
        switch (current_.kind) {
            case Place::None:
                return nullptr;
            case Place::Channel: {
                auto* held = read_state_.channel_read(current_);
                return held ? &held->last_read_id : nullptr;
            }
            case Place::Direct: {
                const auto held =
                    std::ranges::find(conversations_, current_.peer, &handlers::DirectConversation::user_id);
                return held == conversations_.end() ? nullptr : &held->last_read_id;
            }
            case Place::Group: {
                const auto held = std::ranges::find(groups_, current_.group, &handlers::PrivateConversation::id);
                return held == groups_.end() ? nullptr : &held->last_read_id;
            }
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
        return nullptr;
    }

    bool Messages::raise_read(std::int64_t message) {
        auto* mark = read_mark();
        if (mark == nullptr || *mark >= message)
            return false;
        *mark = message;
        return true;
    }

    void Messages::seen(handlers::MessageId newest) {
        if (!live() || restored())
            return;
        if (view_ == View::Context)
            return;
        if (current_.kind == Place::None)
            return;
        const auto& active = history_.active();
        const bool root_only = thread_root() == newest && active.messages.empty() && active.history == History::Idle;
        if (!root_only) {
            const auto* message = held(newest);
            if (!message || Timeline::for_message(*message, self_) != current_ ||
                (thread_root() && active.messages.front().id != newest))
                return;
        }
        // Automatic unread-cursor bookkeeping is not proof of viewing. Send
        // the first explicit visible acknowledgement even when that cursor
        // already covers this message, then deduplicate within this visit.
        if (newest.value <= read_state_.seen())
            return;
        read_state_.raise_seen(newest.value);
        const bool raised = raise_read(read_state_.seen());
        const bool direct = current_.kind == Place::Direct || current_.kind == Place::Group;
        if (read_state_.marking())
            read_state_.queue_next_mark(newest);
        else
            put_read(newest);
        if (raised)
            say(direct ? listener_.directs : listener_.reads);
    }

    void Messages::put_read(handlers::MessageId message) {
        const auto request = read_state_.begin_put(current_);
        const handlers::ReadMarker body{.message_id = message, .thread_root_id = thread_root()};
        const auto answered = [this, generation = generation_, key = current_, request](const auto& reply) {
            if (!reply) {
                LOG_WARNING() << "Messages: the read mark was not kept: " << api::to_string(reply.error().fault);
                failed_thread_read(key, reply.error(), request);
            }
            if (generation != generation_)
                return;
            if (const auto next = read_state_.finish_put())
                put_read(*next);
        };
        switch (current_.kind) {
            case Place::Channel:
                return ask(&handlers::RestApi::channel_read_put,
                           handlers::ChannelReadPut{.server_id = current_.server,
                                                    .channel_id = current_.channel,
                                                    .body = body},
                           answered);
            case Place::Direct:
                return ask(&handlers::RestApi::dm_read_put,
                           handlers::DmReadPut{.user_id = current_.peer, .body = body},
                           answered);
            case Place::Group:
                return ask(&handlers::RestApi::conversation_read,
                           handlers::ConversationRead{.conversation_id = current_.group, .body = body},
                           answered);
            case Place::None:
                return;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
    }

    void Messages::failed_thread_read(const Timeline& key, const api::Failure& failure, std::uint64_t request) {
        if (read_state_.consume_failed_thread_read(key, failure, request))
            deleted(*key.root);
    }

    std::int64_t Messages::read_before_open() const noexcept { return read_state_.read_before_open(); }
    bool Messages::unread(handlers::ChannelId channel) const { return read_state_.unread(channel); }
    bool Messages::thread_unread(handlers::MessageId root) const { return read_state_.thread_unread(root); }
    std::optional<handlers::MessageId> Messages::next_unread_thread() const {
        return read_state_.next_unread_thread(current_);
    }
    const std::set<handlers::ServerId>& Messages::unread_servers() const noexcept {
        return read_state_.unread_servers();
    }
} // namespace driscord::messages
