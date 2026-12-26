#include "api/messages/messages.hpp"

#include "utils/log.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace driscord::messages {
    namespace {
        bool stale_call_update(const handlers::Message& incoming, const handlers::Message& held) {
            return incoming.id == held.id && incoming.call && held.call && incoming.call->id == held.call->id &&
                   incoming.call->version < held.call->version;
        }
    } // namespace

    const Messages::Window& Messages::TimelineHistory::active() const noexcept { return current_; }
    Messages::Window& Messages::TimelineHistory::active() noexcept { return current_; }
    std::uint64_t Messages::TimelineHistory::active_request() const noexcept { return current_.request; }
    std::uint64_t Messages::TimelineHistory::jump_sequence() const noexcept { return jump_sequence_; }
    std::uint64_t Messages::TimelineHistory::next_jump_sequence() noexcept { return ++jump_sequence_; }

    void Messages::TimelineHistory::pause() {
        ++asked_;
        current_.history = History::Idle;
        current_.stale = true;
        for (auto& [key, window] : cache_) {
            window.history = History::Idle;
            window.stale = true;
        }
    }

    void Messages::TimelineHistory::mark_all_stale() {
        current_.stale = true;
        for (auto& [key, window] : cache_) window.stale = true;
    }

    std::optional<handlers::MessagePage> Messages::TimelineHistory::cached_page(bool in_thread, bool valid) const {
        const bool is_restored = current_.source == Source::Restored || current_.source == Source::Denied;
        if (in_thread || is_restored || current_.history != History::Idle || current_.stale || !valid)
            return std::nullopt;

        const auto count = std::min(current_.messages.size(), message_config::kCachedMessages);
        return handlers::MessagePage{
            .messages = {current_.messages.begin(), current_.messages.begin() + count},
            .has_more = current_.has_more || current_.messages.size() > count,
        };
    }

    bool
    Messages::TimelineHistory::restore(const Timeline& key, const Timeline& active_key, handlers::MessagePage page) {
        const bool is_current = key == active_key;
        auto& window = is_current ? current_ : cache_[key];
        if (window.source != Source::Empty)
            return false;
        newest_first(page.messages);
        window.messages = std::move(page.messages);
        window.has_more = page.has_more;
        window.source = Source::Restored;
        window.stale = true;
        window.used = ++used_;
        if (!is_current)
            evict_oldest();
        return true;
    }

    void Messages::TimelineHistory::trim(Window& window) {
        if (window.history == History::Loading)
            return;
        auto& messages = window.messages;
        if (messages.size() > message_config::kCachedMessages) {
            messages.resize(message_config::kCachedMessages);
            window.has_more = true;
        }
        // Keep room for routine live inserts, but release the backing store of deeply scrolled chats.
        if (messages.capacity() > 4 * message_config::kCachedMessages)
            messages.shrink_to_fit();
    }

    void Messages::TimelineHistory::switch_place(const Timeline& leaving, const Timeline& entering, bool force_stale) {
        // Extract the destination before remembering the departing window so cache eviction at capacity
        // cannot discard the timeline we are switching directly into.
        auto cached = entering.kind == Place::None ? decltype(cache_)::node_type{} : cache_.extract(entering);
        if (leaving.kind != Place::None) {
            if (jump_request_ != 0 && current_.request == jump_request_) {
                jump_request_ = 0;
                current_.request = 0;
                current_.updates.clear();
                current_.history = History::Idle;
            }
            current_.used = ++used_;
            if (force_stale)
                current_.stale = true;
            trim(current_);
            cache_.insert_or_assign(leaving, std::move(current_));
            evict_oldest();
        }
        current_ = cached.empty() ? Window{} : std::move(cached.mapped());
        jump_request_ = 0;
    }

    void Messages::TimelineHistory::reset_current() {
        current_ = {};
        jump_request_ = 0;
    }

    void Messages::TimelineHistory::clear_all() {
        current_ = {};
        cache_.clear();
        jump_request_ = 0;
    }

    void Messages::TimelineHistory::clear_cache() { cache_.clear(); }

    std::size_t Messages::TimelineHistory::trim_inactive() {
        constexpr std::size_t keep = 4;
        if (cache_.size() <= keep)
            return 0;
        return std::erase_if(cache_, [this](const auto& entry) {
            const auto& window = entry.second;
            return window.source == Source::Live && window.history == History::Idle && !window.stale &&
                   used_ - window.used >= keep;
        });
    }

    void Messages::TimelineHistory::evict_oldest() {
        if (cache_.size() > message_config::kCachedConversations) {
            const auto oldest =
                std::ranges::min_element(cache_, {}, [](const auto& entry) { return entry.second.used; });
            cache_.erase(oldest);
        }
    }

    void Messages::TimelineHistory::erase_group(handlers::ConversationId conversation) {
        std::erase_if(cache_, [conversation](const auto& held) { return held.first.group == conversation; });
    }

    void Messages::TimelineHistory::erase_servers(const std::function<bool(handlers::ServerId)>& gone) {
        std::erase_if(cache_, [&gone](const auto& entry) { return gone(entry.first.server); });
    }

    void Messages::TimelineHistory::erase_channel(handlers::ChannelId channel) {
        std::erase_if(cache_, [channel](const auto& entry) { return entry.first.channel == channel; });
    }

    void Messages::TimelineHistory::erase_missing_channels(handlers::ServerId server,
                                                           const std::vector<handlers::ChannelRead>& reads) {
        std::erase_if(cache_, [server, &reads](const auto& entry) {
            return entry.first.server == server &&
                   std::ranges::find(reads, entry.first.channel, &handlers::ChannelRead::channel_id) == reads.end();
        });
    }

    void Messages::TimelineHistory::erase_thread_root(handlers::MessageId root) {
        std::erase_if(cache_, [root](const auto& entry) { return entry.first.root == root; });
    }

    void Messages::TimelineHistory::clear_active_group_history(handlers::MessagePage remaining) {
        current_ = {};
        current_.messages = std::move(remaining.messages);
        current_.stale = false;
        current_.request = ++asked_;
        jump_request_ = 0;
    }

    Messages::Window* Messages::TimelineHistory::find_window(const Timeline& key, const Timeline& active_key) {
        if (key == active_key)
            return &current_;
        const auto cached = cache_.find(key);
        return cached != cache_.end() ? &cached->second : nullptr;
    }

    std::uint64_t Messages::TimelineHistory::begin_load(bool older) {
        if (!older) {
            current_.stale = false;
            current_.stale_through = current_.messages.empty() ? 0 : current_.messages.front().id.value;
        }
        current_.history = History::Loading;
        current_.request = ++asked_;
        current_.updates.clear();
        return current_.request;
    }

    Messages::TimelineHistory::LoadApplied
    Messages::TimelineHistory::finish_load(const Timeline& key,
                                           const Timeline& active_key,
                                           std::uint64_t request,
                                           handlers::MessagePage page,
                                           bool older,
                                           const std::function<void(handlers::Message&)>& apply_read_state) {
        auto* window = find_window(key, active_key);
        if (!window || request != window->request)
            return {};
        const bool is_active = window == &current_;
        const bool was_restored = is_active && (window->source == Source::Restored || window->source == Source::Denied);
        newest_first(page.messages);
        if (!older && window->source == Source::Restored)
            window->messages.clear();
        window->source = Source::Live;
        if (!older)
            window->stale = false;
        std::int64_t newest = 0;
        if (older) {
            std::erase_if(page.messages, [window](const handlers::Message& message) {
                return !window->messages.empty() && message.id >= window->messages.back().id;
            });
        } else {
            newest = page.messages.empty() ? 0 : page.messages.front().id.value;
            const auto replaced = std::max(window->stale_through, newest);
            std::erase_if(window->messages,
                          [replaced](const handlers::Message& message) { return message.id.value <= replaced; });
        }
        std::ranges::move(page.messages, std::back_inserter(window->messages));
        window->has_more = page.has_more;
        window->history = History::Idle;
        for (const auto& [id, message] : window->updates) {
            if (message)
                upsert(*window, *message);
            else
                std::erase_if(window->messages, [id](const auto& held) { return held.id == id; });
        }
        window->updates.clear();
        for (auto& message : window->messages) apply_read_state(message);
        if (!is_active)
            trim(*window);
        return LoadApplied{
            .accepted = true,
            .active = is_active,
            .was_restored = was_restored,
            .newest = newest,
        };
    }

    Messages::TimelineHistory::LoadFailed Messages::TimelineHistory::fail_load(const Timeline& key,
                                                                               const Timeline& active_key,
                                                                               std::uint64_t request,
                                                                               bool older,
                                                                               bool denied) {
        auto* window = find_window(key, active_key);
        if (!window || request != window->request)
            return {};
        window->history = History::Failed;
        window->updates.clear();
        if (!older)
            window->stale = true;
        const bool became_denied = denied && window->source != Source::Denied;
        if (denied) {
            window->messages.clear();
            window->has_more = false;
            window->source = Source::Denied;
        }
        return LoadFailed{
            .accepted = true,
            .active = window == &current_,
            .became_denied = became_denied,
            .denied = denied,
        };
    }

    bool Messages::TimelineHistory::cancel_pending_jump() {
        if (jump_request_ == 0 || current_.request != jump_request_)
            return false;
        jump_request_ = 0;
        current_.request = 0;
        current_.updates.clear();
        current_.history = History::Idle;
        return true;
    }

    Messages::TimelineHistory::JumpTicket Messages::TimelineHistory::begin_jump() {
        const auto request = ++asked_;
        const auto sequence = ++jump_sequence_;
        if (current_.history != History::Idle && (jump_request_ == 0 || current_.request != jump_request_))
            current_.stale = true;
        jump_request_ = request;
        current_.request = request;
        current_.updates.clear();
        current_.history = History::Loading;
        return {.request = request, .sequence = sequence};
    }

    Messages::TimelineHistory::JumpApplied
    Messages::TimelineHistory::finish_jump(std::uint64_t request,
                                           std::uint64_t sequence,
                                           std::optional<handlers::MessagePage> page) {
        if (request != current_.request)
            return JumpApplied::Ignored;
        if (jump_request_ == request)
            jump_request_ = 0;
        current_.history = History::Idle;
        if (sequence != jump_sequence_) {
            current_.updates.clear();
            return JumpApplied::Superseded;
        }
        if (!page)
            return JumpApplied::Superseded;
        current_.messages = std::move(page->messages);
        for (const auto& [id, update] : current_.updates) {
            const auto at = std::ranges::find(current_.messages, id, &handlers::Message::id);
            if (at != current_.messages.end()) {
                if (update)
                    *at = *update;
                else
                    current_.messages.erase(at);
            }
        }
        newest_first(current_.messages);
        current_.has_more = page->has_more;
        current_.updates.clear();
        current_.stale = false;
        return JumpApplied::Applied;
    }

    bool Messages::TimelineHistory::upsert(Window& window, const handlers::Message& message) {
        if (window.source == Source::Empty)
            window.source = Source::Live;
        const auto at = std::ranges::lower_bound(window.messages, message.id, std::greater{}, &handlers::Message::id);
        if (at != window.messages.end() && at->id == message.id && stale_call_update(message, *at))
            return false;
        auto value = message;
        if (at != window.messages.end() && at->id == value.id && at->read.value_or(false))
            value.read = true;
        if (window.history == History::Loading) {
            const auto pending = window.updates.find(value.id);
            if (pending != window.updates.end() && pending->second) {
                if (stale_call_update(value, *pending->second))
                    return false;
                if (pending->second->read.value_or(false))
                    value.read = true;
            }
            window.updates.insert_or_assign(value.id, value);
        }
        if (at != window.messages.end() && at->id == value.id) {
            if (*at == value)
                return false;
            *at = std::move(value);
            return true;
        }
        if (at == window.messages.end() && window.has_more && !window.messages.empty())
            return false;
        window.messages.insert(at, std::move(value));
        return true;
    }

    bool Messages::TimelineHistory::receive(const Timeline& key,
                                            const Timeline& active_key,
                                            bool apply_to_active_window,
                                            const handlers::Message& message) {
        bool active_changed = false;
        if (key == active_key) {
            if (current_.history == History::Loading) {
                const auto at =
                    std::ranges::lower_bound(current_.messages, message.id, std::greater{}, &handlers::Message::id);
                const auto pending = current_.updates.find(message.id);
                const bool older_than_held =
                    at != current_.messages.end() && at->id == message.id && stale_call_update(message, *at);
                const bool older_than_pending = pending != current_.updates.end() && pending->second &&
                                                stale_call_update(message, *pending->second);
                if (!older_than_held && !older_than_pending)
                    current_.updates[message.id] = message;
            }
            if (apply_to_active_window)
                active_changed = upsert(current_, message);
        }
        if (const auto cached = cache_.find(key); cached != cache_.end()) {
            upsert(cached->second, message);
            trim(cached->second);
        }
        return active_changed;
    }

    bool Messages::TimelineHistory::erase_message(handlers::MessageId message) {
        for (auto& [key, window] : cache_) {
            if (window.history == History::Loading)
                window.updates.insert_or_assign(message, std::nullopt);
            std::erase_if(window.messages, [message](const auto& held) { return held.id == message; });
        }
        if (current_.history == History::Loading)
            current_.updates.insert_or_assign(message, std::nullopt);
        return std::erase_if(current_.messages,
                             [message](const handlers::Message& held) { return held.id == message; }) > 0;
    }

    handlers::Message* Messages::TimelineHistory::find_in_active(handlers::MessageId message) {
        const auto at = std::ranges::find(current_.messages, message, &handlers::Message::id);
        return at == current_.messages.end() ? nullptr : &*at;
    }

    const handlers::Message* Messages::TimelineHistory::find_in_active(handlers::MessageId message) const {
        const auto at = std::ranges::find(current_.messages, message, &handlers::Message::id);
        return at == current_.messages.end() ? nullptr : &*at;
    }

    bool Messages::TimelineHistory::known_read(handlers::MessageId id) const {
        const auto read_in = [id](const Window& window) {
            const auto at = std::ranges::find(window.messages, id, &handlers::Message::id);
            if (at != window.messages.end() && at->read.value_or(false))
                return true;
            const auto pending = window.updates.find(id);
            return pending != window.updates.end() && pending->second && pending->second->read.value_or(false);
        };
        if (read_in(current_))
            return true;
        return std::ranges::any_of(cache_, [&read_in](const auto& entry) { return read_in(entry.second); });
    }

    bool Messages::TimelineHistory::apply_read_to_all(const std::function<void(handlers::Message&)>& update) {
        const auto patch = [&update](Window& window) {
            bool changed = false;
            for (auto& message : window.messages) {
                const auto before = message.read;
                update(message);
                changed = changed || message.read != before;
            }
            for (auto& [id, message] : window.updates)
                if (message)
                    update(*message);
            return changed;
        };
        const bool changed = patch(current_);
        for (auto& [place, window] : cache_) patch(window);
        return changed;
    }

    std::optional<handlers::MessagePage> Messages::cached_page() const {
        return history_.cached_page(current_.root.has_value(), valid_location(location()));
    }

    bool Messages::restore(const handlers::MessageLocation& location, handlers::MessagePage page) {
        const auto key = Timeline::from_location(location);
        if (ended_ || key.kind == Place::None || page.messages.size() > message_config::kCachedMessages)
            return false;

        std::set<handlers::MessageId> ids;
        for (const auto& message : page.messages) {
            if (message.id.value <= 0 || message.author_id.value <= 0 || !ids.insert(message.id).second ||
                Timeline::for_message(message, self_) != key)
                return false;
        }

        if (!history_.restore(key, current_, std::move(page)))
            return false;
        if (key == current_) {
            say(listener_.conversation);
            say(listener_.composer);
        }
        return true;
    }

    void Messages::load_newest() {
        if (!live())
            return;
        load(std::nullopt);
    }

    void Messages::load(std::optional<handlers::MessageId> before) {
        if (!live())
            return;
        const bool older = before.has_value();
        const auto request = history_.begin_load(older);
        const handlers::MessageHistory body{.thread_root_id = thread_root(),
                                            .before = before,
                                            .limit = message_config::kPage};
        const auto answered = [this, key = current_, request, older](const auto& reply) {
            if (reply) {
                auto page = *reply;
                filter_history(page, key.group);
                const auto applied = history_.finish_load(key,
                                                          current_,
                                                          request,
                                                          std::move(page),
                                                          older,
                                                          [this](handlers::Message& message) { read_state(message); });
                if (!applied.accepted)
                    return;
                if (applied.active && !older)
                    read_state_.clear_read_before_open_if_caught_up(applied.newest);
                if (!applied.active)
                    return;
                say(listener_.conversation);
                if (applied.was_restored)
                    say(listener_.composer);
                return;
            }
            const bool denied =
                reply.error().fault == api::Fault::Forbidden || reply.error().fault == api::Fault::NotFound;
            const auto failed = history_.fail_load(key, current_, request, older, denied);
            if (!failed.accepted)
                return;
            if (failed.denied) {
                if (listener_.invalidated && !key.root)
                    listener_.invalidated(key.location());
                if (!live() || current_ != key || history_.active_request() != request)
                    return;
                if (key.root && reply.error().fault == api::Fault::NotFound)
                    return deleted(*key.root);
            }
            if (failed.active && live() && current_ == key && history_.active_request() == request) {
                say(listener_.conversation);
                if (failed.became_denied)
                    say(listener_.composer);
                notice(Problem::HistoryFailed, reply.error());
            }
        };
        switch (current_.kind) {
            case Place::Channel:
                return ask(&handlers::RestApi::channel_messages_list,
                           handlers::ChannelMessagesList{.server_id = current_.server,
                                                         .channel_id = current_.channel,
                                                         .body = body},
                           answered);
            case Place::Direct:
                return ask(&handlers::RestApi::dm_messages_list,
                           handlers::DmMessagesList{.user_id = current_.peer, .body = body},
                           answered);
            case Place::Group:
                return ask(&handlers::RestApi::conversation_messages_history,
                           handlers::ConversationMessagesHistory{.conversation_id = current_.group, .body = body},
                           answered);
            case Place::None:
                return;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
    }

    void Messages::older() {
        if (!live())
            return;
        if (current_.kind == Place::None)
            return;
        const auto& active = history_.active();
        switch (active.history) {
            case History::Loading:
                return;
            case History::Idle:
                if (!active.has_more || active.messages.empty())
                    return;
                break;
            case History::Failed:
                break;
        }
        if (active.messages.empty() || active.stale)
            load_newest();
        else
            load(active.messages.back().id);
        say(listener_.conversation);
    }

    handlers::Message* Messages::held(handlers::MessageId message) { return history_.find_in_active(message); }

    template<class Answered>
    bool Messages::browse_current(handlers::MessageBrowse body, Answered answered) {
        if (!live() || current_.kind == Place::None)
            return false;
        auto done = [this,
                     generation = generation_,
                     kind = current_.kind,
                     conversation = current_.group,
                     answered = std::move(answered)](const auto& reply) {
            if (generation != generation_)
                return;
            if (!reply) {
                answered(std::expected<handlers::MessagePage, api::Failure>(std::unexpected(reply.error())));
                return;
            }
            auto page = *reply;
            if (kind == Place::Group)
                filter_history(page, conversation);
            else
                for (auto& message : page.messages) read_state(message, true);
            answered(std::expected<handlers::MessagePage, api::Failure>(std::move(page)));
        };
        switch (current_.kind) {
            case Place::Channel:
                body.thread_root_id = thread_root();
                ask(&handlers::RestApi::channel_messages_browse,
                    handlers::ChannelMessagesBrowse{
                        .server_id = current_.server,
                        .channel_id = current_.channel,
                        .body = std::move(body),
                    },
                    std::move(done));
                return true;
            case Place::Group:
                ask(&handlers::RestApi::conversation_messages_browse,
                    handlers::ConversationMessagesBrowse{
                        .conversation_id = current_.group,
                        .body = std::move(body),
                    },
                    std::move(done));
                return true;
            case Place::Direct:
                ask(&handlers::RestApi::dm_messages_browse,
                    handlers::DmMessagesBrowse{
                        .user_id = current_.peer,
                        .body = std::move(body),
                    },
                    std::move(done));
                return true;
            case Place::None:
                return false;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
        return false;
    }

    bool Messages::browse(const handlers::MessageBrowse& body, Discovery::Answered answered) {
        return browse_current(body, std::move(answered));
    }

    void Messages::jump(handlers::MessageId message) {
        if (!live())
            return;
        if (current_.kind == Place::None || message.value <= 0 ||
            (current_.kind == Place::Group && message.value <= cleared_through(current_.group)))
            return;
        const auto cancel_pending_jump = [&] {
            if (history_.cancel_pending_jump())
                say(listener_.conversation);
        };
        if (thread_root() == message) {
            const auto generation = generation_;
            const auto jump = history_.next_jump_sequence();
            cancel_pending_jump();
            if (live() && generation == generation_ && jump == history_.jump_sequence())
                close_thread();
            return;
        }
        if (held(message) && !history_.active().stale) {
            const auto generation = generation_;
            const auto jump = history_.next_jump_sequence();
            cancel_pending_jump();
            if (live() && generation == generation_ && jump == history_.jump_sequence() && listener_.jumped)
                listener_.jumped(message);
            return;
        }
        const auto generation = generation_;
        const auto ticket = history_.begin_jump();
        browse_current(
            handlers::MessageBrowse{
                .around = message,
                .limit = message_config::kPage,
            },
            [this, message, request = ticket.request, generation, jump = ticket.sequence](
                std::expected<handlers::MessagePage, api::Failure> reply) {
                const auto result = history_.finish_jump(request,
                                                         jump,
                                                         reply ? std::optional<handlers::MessagePage>(std::move(*reply))
                                                               : std::nullopt);
                switch (result) {
                    case TimelineHistory::JumpApplied::Ignored:
                        return;
                    case TimelineHistory::JumpApplied::Superseded:
                        if (!reply && jump == history_.jump_sequence())
                            notice(Problem::BrowseFailed, reply.error());
                        say(listener_.conversation);
                        return;
                    case TimelineHistory::JumpApplied::Applied:
                        view_ = View::Context;
                        say(listener_.conversation);
                        if (live() && generation == generation_ && request == history_.active_request() &&
                            jump == history_.jump_sequence() && listener_.jumped)
                            listener_.jumped(message);
                        return;
                }
                LOG_ERROR() << "Messages: unknown jump state " << static_cast<int>(result);
            });
        say(listener_.conversation);
    }

    void Messages::latest() {
        if (!live())
            return;
        if (current_.kind == Place::None)
            return;
        view_ = View::Latest;
        history_.reset_current();
        load_newest();
        say(listener_.conversation);
    }

    const std::vector<handlers::Message>& Messages::messages() const noexcept { return history_.active().messages; }
    bool Messages::has_more() const noexcept { return history_.active().has_more; }
    Messages::History Messages::history() const noexcept { return history_.active().history; }
} // namespace driscord::messages
