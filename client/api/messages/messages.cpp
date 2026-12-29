#include "api/messages/messages.hpp"

#include "api/messages/text.hpp"
#include "api/text.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <string_view>

namespace driscord::messages {
    namespace {
        bool has_reaction(const handlers::Message& message, const std::string& emoji, handlers::UserId user) {
            if (!message.reactions)
                return false;
            const auto& reactions = *message.reactions;
            const auto at = std::ranges::find(reactions, emoji, &handlers::Reaction::emoji);
            return at != reactions.end() && std::ranges::find(at->user_ids, user) != at->user_ids.end();
        }

        bool uncertain_reaction(const api::Failure& failure) {
            if (failure.status)
                return *failure.status == 408;
            return failure.fault == api::Fault::Offline &&
                   (failure.code.empty() || failure.code == "request_timeout" || failure.code == "connection_failed");
        }
    } // namespace

    bool Messages::TimelineHistory::patch_message(const Timeline& key,
                                                  const Timeline& active_key,
                                                  handlers::MessageId message,
                                                  const std::function<bool(handlers::Message&)>& update) {
        auto* window = find_window(key, active_key);
        if (window == nullptr)
            return false;
        bool changed = false;
        if (const auto at = std::ranges::find(window->messages, message, &handlers::Message::id);
            at != window->messages.end())
            changed = update(*at) || changed;
        if (const auto pending = window->updates.find(message); pending != window->updates.end() && pending->second)
            changed = update(*pending->second) || changed;
        return changed && window == &current_;
    }

    void Messages::abort_transfer(const std::shared_ptr<api::Transfer>& transfer) {
        if (transfer && transfer->abort)
            transfer->abort();
    }

    handlers::MessagePreview Messages::message_preview(const handlers::Message& message) {
        std::size_t bytes = 0;
        for (std::size_t count = 0; bytes < message.content.size() && count < 256; ++count)
            bytes += api::detail::decode(message.content, bytes).bytes;
        return {
            .author_id = message.author_id,
            .content = message.content.substr(0, bytes),
            .created_at = message.created_at,
            .has_attachments = !message.attachments.empty(),
            .kind = message.kind,
        };
    }

    namespace {

        std::optional<std::string> reply_fragment(std::string_view selection) {
            selection = api::trimmed(selection);
            if (selection.empty())
                return {};
            std::size_t bytes = 0;
            for (std::size_t count = 0;
                 bytes < selection.size() && count < handlers::limits::kMessageCreateReplyQuote.max_length;
                 ++count)
                bytes += api::detail::decode(selection, bytes).bytes;
            return std::string(api::trimmed(selection.substr(0, bytes)));
        }

    } // namespace

    bool valid_location(const handlers::MessageLocation& location) {
        if (location.server_id || location.channel_id)
            return location.server_id && location.server_id->value > 0 && location.channel_id &&
                   location.channel_id->value > 0 && !location.user_id && !location.conversation_id;
        if (location.user_id)
            return location.user_id->value > 0 && !location.conversation_id;
        return location.conversation_id && location.conversation_id->value > 0;
    }

    Messages::Timeline Messages::Timeline::in_channel(handlers::ServerId server,
                                                      handlers::ChannelId channel,
                                                      std::optional<handlers::MessageId> root) {
        return {
            .kind = Place::Channel,
            .server = server,
            .channel = channel,
            .root = root,
        };
    }

    Messages::Timeline Messages::Timeline::direct(handlers::UserId peer) {
        return {
            .kind = Place::Direct,
            .peer = peer,
        };
    }

    Messages::Timeline Messages::Timeline::in_group(handlers::ConversationId group) {
        return {
            .kind = Place::Group,
            .group = group,
        };
    }

    Messages::Timeline Messages::Timeline::from_location(const handlers::MessageLocation& location,
                                                         std::optional<handlers::MessageId> root) {
        if (!valid_location(location) || (root && (!location.channel_id || root->value <= 0)))
            return {};
        if (location.channel_id)
            return in_channel(*location.server_id, *location.channel_id, root);
        if (location.user_id)
            return direct(*location.user_id);
        return in_group(*location.conversation_id);
    }

    Messages::Timeline Messages::Timeline::for_message(const handlers::Message& message, handlers::UserId self) {
        auto peer = message.recipient_id;
        if (peer && message.author_id != self) {
            if (*peer != self)
                return {};
            peer = message.author_id;
        }

        return from_location(
            {
                .server_id = message.server_id,
                .channel_id = message.channel_id,
                .user_id = peer,
                .conversation_id = message.conversation_id,
            },
            message.thread_root_id);
    }

    handlers::MessageLocation Messages::Timeline::location() const {
        switch (kind) {
            case Place::Channel:
                return {
                    .server_id = server,
                    .channel_id = channel,
                };
            case Place::Direct:
                return {
                    .user_id = peer,
                };
            case Place::Group:
                return {
                    .conversation_id = group,
                };
            case Place::None:
                return {};
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(kind);
        return {};
    }

    Messages::Messages(handlers::UserId self, handlers::RestApi api, Ports ports, Listener listener)
        : self_(self)
        , api_(api)
        , ports_(std::move(ports))
        , listener_(std::move(listener))
        , typing_(
              ports_.now,
              ports_.wake,
              [this](bool active) { send_typing(active); },
              [this] { say(listener_.typing); })
        , discovery_([this](const handlers::MessageBrowse& body,
                            Discovery::Answered answered) { return browse(body, std::move(answered)); },
                     [this] { say(listener_.discovery); },
                     [this](const api::Failure& failure) { notice(Problem::BrowseFailed, failure); })
        , downloads_([this](const DownloadKey& file) { return cache_path(file); },
                     [this](const std::string& path) { return ports_.cached(path); },
                     [this](const DownloadKey& file,
                            api::SendOptions options,
                            std::function<void(std::expected<void, api::Failure>)> done) {
                         start_download(file, std::move(options), std::move(done));
                     },
                     [this](const DownloadKey& file) { filed(file); },
                     [this](const api::Failure& failure) { notice(Problem::DownloadFailed, failure); }) {}

    Messages::~Messages() { end(); }

    bool Messages::live() const noexcept { return !ended_ && mode_ == Mode::Live; }
    bool Messages::restored() const noexcept {
        const auto source = history_.active().source;
        return source == Source::Restored || source == Source::Denied;
    }
    bool Messages::denied() const noexcept { return history_.active().source == Source::Denied; }

    std::size_t Messages::trim_inactive_history() { return live() && !away_ ? history_.trim_inactive() : 0; }

    void Messages::pause() {
        if (ended_ || mode_ == Mode::Paused)
            return;
        mode_ = Mode::Paused;
        ++transport_generation_;
        history_.pause();
        typing_.forget(false);
        discovery_.reset();
        sending_ = Sending::Idle;
        pending_message_.reset();
        reacting_.clear();
        pinning_.clear();
        editing_.clear();
        group_changes_.clear();
        clearing_group_ = {};
        read_state_.pause();
        blocks_loading_ = false;
        block_pending_.clear();
        gifs_loading_ = false;
        ++gif_upload_asked_;
        gif_upload_ = GifUpload::Idle;
        gif_upload_size_ = 0;
        gif_upload_sent_ = 0;
        const auto upload_transfers = uploads_.extract_and_clear();
        const auto download_transfers = downloads_.clear();
        const auto gif_upload = std::exchange(gif_upload_transfer_, {});
        const auto report = std::exchange(report_transfer_, {});
        abort_transfer(report);
        abort_transfer(gif_upload);
        for (const auto& transfer : download_transfers) abort_transfer(transfer);
        for (const auto& transfer : upload_transfers) abort_transfer(transfer);
        say(listener_.composer);
        say(listener_.conversation);
    }

    void Messages::resume() {
        if (ended_ || mode_ == Mode::Live)
            return;
        mode_ = Mode::Live;
        ++transport_generation_;
        if (current_.kind != Place::None) {
            load_newest();
            refresh_pins();
            if (current_.kind == Place::Group)
                refresh_group(current_.group);
        }
        say(listener_.composer);
        say(listener_.conversation);
    }

    bool Messages::restore_conversations(const std::vector<handlers::DirectConversation>& directs,
                                         const std::vector<handlers::PrivateConversation>& groups) {
        if (ended_)
            return false;
        bool accepted = false;
        if (directs_source_ == Source::Empty) {
            std::set<handlers::UserId> ids;
            if (std::ranges::any_of(directs, [&ids](const auto& direct) {
                    return direct.user_id.value <= 0 || !ids.insert(direct.user_id).second;
                }))
                return false;
            directs_source_ = Source::Restored;
            apply_directs(directs);
            accepted = true;
        }
        if (groups_source_ == Source::Empty) {
            std::set<handlers::ConversationId> ids;
            if (std::ranges::any_of(groups, [this, &ids](const auto& group) {
                    return group.id.value <= 0 || group.peer_id || !ids.insert(group.id).second ||
                           std::ranges::find(group.user_ids, self_) == group.user_ids.end();
                }))
                return accepted;
            groups_source_ = Source::Restored;
            apply_groups(groups);
            accepted = true;
        }
        return accepted;
    }

    void Messages::say(const std::function<void()>& listener) const {
        if (!ended_ && listener)
            listener();
    }

    void Messages::notice(Problem problem) const {
        if (!ended_ && listener_.notice)
            listener_.notice(problem);
    }

    void Messages::notice(Problem problem, const api::Failure& failure) const {
        if (ended_)
            return;
        if (listener_.failed)
            listener_.failed(problem, failure);
        else
            notice(problem);
    }

    void Messages::filed(const DownloadKey& file) const {
        if (ended_)
            return;
        if (const auto* attachment = std::get_if<FileKey>(&file)) {
            if (listener_.file)
                listener_.file(attachment->first, attachment->second);
        } else {
            const auto& gif = std::get<GifKey>(file);
            if (listener_.gif_file)
                listener_.gif_file(gif.first, gif.second);
        }
    }

    std::string Messages::cache_path(const DownloadKey& file) const {
        if (const auto* attachment = std::get_if<FileKey>(&file))
            return ports_.cache_path ? ports_.cache_path(attachment->first, attachment->second) : std::string{};
        const auto& gif = std::get<GifKey>(file);
        return ports_.gif_cache_path(gif.first, gif.second);
    }

    void Messages::open_channel(handlers::ServerId server, handlers::ChannelId channel) {
        const auto next = Timeline::in_channel(server, channel);
        if (!ended_ && current_ != next)
            enter(next);
    }

    void Messages::open_thread(handlers::MessageId message) {
        if (ended_ || current_.kind != Place::Channel || thread_root() == message || message.value <= 0)
            return;
        const auto request = ++thread_asked_;
        const auto find = [message](const auto& messages) -> const handlers::Message* {
            const auto at = std::ranges::find(messages, message, &handlers::Message::id);
            return at == messages.end() ? nullptr : &*at;
        };
        const auto* root = held(message);
        if (!root)
            root = find(results());
        if (!root)
            root = find(pins());
        if (!root) {
            opening_thread_ = message;
            ask(&handlers::RestApi::channel_messages_browse,
                handlers::ChannelMessagesBrowse{.server_id = current_.server,
                                                .channel_id = current_.channel,
                                                .body = {.around = message, .limit = 1}},
                [this, message, request, generation = generation_](const auto& reply) {
                    if (generation != generation_ || request != thread_asked_)
                        return;
                    opening_thread_ = {};
                    if (!reply) {
                        if (reply.error().fault == api::Fault::NotFound)
                            deleted(message);
                        return notice(Problem::BrowseFailed, reply.error());
                    }
                    const auto at = std::ranges::find(reply->messages, message, &handlers::Message::id);
                    if (at == reply->messages.end() || at->thread_root_id || at->kind ||
                        at->channel_id != current_.channel)
                        return notice(Problem::BrowseFailed);
                    auto root = *at;
                    read_state(root, true);
                    enter(current_, std::move(root));
                });
            return;
        }
        if (root->thread_root_id || root->kind || root->channel_id != current_.channel)
            return;
        enter(current_, *root);
    }

    void Messages::open_next_unread_thread() {
        if (const auto root = next_unread_thread())
            open_thread(*root);
    }

    void Messages::close_thread() {
        const auto root = thread_root();
        if (!ended_ && root) {
            enter(current_);
            jump(*root);
        }
    }

    void Messages::open_direct(handlers::UserId peer) {
        const auto next = Timeline::direct(peer);
        if (!ended_ && current_ != next)
            enter(next);
    }

    void Messages::open_group(handlers::ConversationId conversation) {
        const auto next = Timeline::in_group(conversation);
        if (ended_ || current_ == next)
            return;

        enter(next);
        refresh_group(conversation);
    }

    void Messages::refresh_group(handlers::ConversationId conversation) {
        ask(&handlers::RestApi::conversation_get,
            handlers::ConversationGet{.conversation_id = conversation},
            [this, conversation, version = group_versions_[conversation]](
                const api::Answer<handlers::ConversationGet>& reply) {
                if (reply)
                    group(*reply);
                else if (group_versions_[conversation] == version &&
                         (reply.error().fault == api::Fault::Forbidden || reply.error().fault == api::Fault::NotFound))
                    forget_group(conversation, version + 1);
            });
    }

    void Messages::create_group(const std::vector<handlers::UserId>& users, const std::string& name) {
        if (!live() || restored())
            return;
        std::vector<handlers::UserId> members;
        for (const auto id : users) {
            if (id != self_ && std::ranges::find(members, id) == members.end())
                members.push_back(id);
        }
        if (ended_ || members.size() < 2 || members.size() > handlers::limits::kConversationCreateUserIds.max_items)
            return;
        ask(&handlers::RestApi::conversations_create,
            handlers::ConversationsCreate{
                .body = {.user_ids = members, .name = name.empty() ? std::nullopt : std::optional(name)}},
            [this](const api::Answer<handlers::ConversationsCreate>& reply) {
                if (!reply)
                    return notice(Problem::GroupFailed, reply.error());
                group(*reply);
                open_group(reply->id);
                if (listener_.group_opened)
                    listener_.group_opened(reply->id);
            });
    }

    void Messages::rename_group(const std::string& name) {
        if (!live() || restored())
            return;
        const auto clean = api::trimmed(name);
        if (current_.kind != Place::Group || clean.empty() ||
            api::length(clean) > handlers::limits::kConversationRenameName.max_length ||
            !group_changes_.insert(current_.group).second)
            return;
        say(listener_.directs);
        ask(&handlers::RestApi::conversation_update,
            handlers::ConversationUpdate{.conversation_id = current_.group, .body = {.name = std::string(clean)}},
            [this, id = current_.group](const api::Answer<handlers::ConversationUpdate>& reply) {
                group_changes_.erase(id);
                say(listener_.directs);
                if (reply)
                    return group(*reply);
                notice(Problem::GroupFailed, reply.error());
            });
    }

    void Messages::add_group_members(const std::vector<handlers::UserId>& users) {
        if (!live() || restored())
            return;
        if (current_.kind != Place::Group || users.empty() || !group_changes_.insert(current_.group).second)
            return;
        say(listener_.directs);
        ask(&handlers::RestApi::conversation_members_add,
            handlers::ConversationMembersAdd{.conversation_id = current_.group, .body = {.user_ids = users}},
            [this, id = current_.group](const api::Answer<handlers::ConversationMembersAdd>& reply) {
                group_changes_.erase(id);
                say(listener_.directs);
                if (reply)
                    return group(*reply);
                notice(Problem::GroupFailed, reply.error());
            });
    }

    void Messages::leave_group() {
        if (!live() || restored())
            return;
        if (current_.kind != Place::Group || !group_changes_.insert(current_.group).second)
            return;
        say(listener_.directs);
        ask(&handlers::RestApi::conversation_leave,
            handlers::ConversationLeave{.conversation_id = current_.group},
            [this, id = current_.group, version = group_versions_[current_.group]](
                const api::Answer<handlers::ConversationLeave>& reply) {
                group_changes_.erase(id);
                say(listener_.directs);
                if (!reply)
                    return notice(Problem::GroupFailed, reply.error());
                forget_group(id, version + 1);
            });
    }

    void Messages::clear_group_history(handlers::ConversationId conversation) {
        if (!live() || restored())
            return;
        if (conversation.value <= 0 || clearing_group_.value > 0)
            return;
        clearing_group_ = conversation;
        say(listener_.group_history);
        ask(&handlers::RestApi::conversation_messages_history,
            handlers::ConversationMessagesHistory{.conversation_id = conversation, .body = {.limit = 1}},
            [this, conversation](const api::Answer<handlers::ConversationMessagesHistory>& reply) {
                clearing_group_ = {};
                if (!reply) {
                    notice(Problem::ClearHistoryFailed, reply.error());
                    say(listener_.group_history);
                    return;
                }
                auto& cutoff = cleared_groups_[conversation];
                for (const auto& message : reply->messages) cutoff = std::max(cutoff, message.id.value);
                const auto group = std::ranges::find(groups_, conversation, &handlers::PrivateConversation::id);
                if (group != groups_.end()) {
                    cutoff = std::max(cutoff, group->last_message_id);
                    group->last_read_id = std::max(group->last_read_id, cutoff);
                    group->last_message.reset();
                }
                history_.erase_group(conversation);
                if (open_group() == conversation) {
                    handlers::MessagePage page{.messages = std::move(history_.active().messages)};
                    filter_history(page, conversation);
                    for (auto& value : page.messages) read_state(value, true);
                    history_.clear_active_group_history(std::move(page));
                    read_state_.set_read_before_open(0);
                    read_state_.raise_seen(cutoff);
                    read_state_.clear_mark_next();
                    view_ = View::Latest;
                    discovery_.reset();
                    if (aimed_.id.value <= cutoff && composing_ != Composing::New)
                        aim(Composing::New, {});
                    say(listener_.discovery);
                    say(listener_.conversation);
                }
                say(listener_.directs);
                say(listener_.group_history);
            });
    }

    void Messages::cleared_groups(std::map<handlers::ConversationId, std::int64_t> cutoffs) {
        cleared_groups_ = std::move(cutoffs);
    }

    std::int64_t Messages::cleared_through(handlers::ConversationId conversation) const {
        const auto at = cleared_groups_.find(conversation);
        return at == cleared_groups_.end() ? 0 : at->second;
    }

    void Messages::conceal_reply(handlers::Message& message) const {
        if (message.conversation_id && message.reply_to &&
            message.reply_to->id.value <= cleared_through(*message.conversation_id))
            message.reply_to.reset();
    }

    void Messages::filter_history(handlers::MessagePage& page, handlers::ConversationId conversation) {
        for (auto& message : page.messages) read_state(message, true);
        const auto cutoff = cleared_through(conversation);
        if (cutoff <= 0)
            return;
        if (std::erase_if(page.messages, [cutoff](const auto& message) { return message.id.value <= cutoff; }) > 0)
            page.has_more = false;
        for (auto& message : page.messages) conceal_reply(message);
    }

    void Messages::groups(const std::vector<handlers::PrivateConversation>& conversations) {
        if (!live())
            return;
        const bool replacingCached = groups_source_ == Source::Restored;
        if (replacingCached) {
            groups_.clear();
            group_versions_.clear();
            removed_groups_.clear();
        }
        groups_source_ = Source::Live;
        apply_groups(conversations);
        if (replacingCached)
            say(listener_.directs);
    }

    void Messages::apply_groups(const std::vector<handlers::PrivateConversation>& conversations) {
        const auto previous = groups_;
        for (const auto& conversation : conversations) put_group(conversation);
        for (const auto& held : previous) {
            if (std::ranges::find(conversations, held.id, &handlers::PrivateConversation::id) == conversations.end())
                refresh_group(held.id);
        }
    }

    void Messages::group(const handlers::PrivateConversation& conversation) {
        if (!live())
            return;
        groups_source_ = Source::Live;
        put_group(conversation);
    }

    void Messages::put_group(const handlers::PrivateConversation& conversation) {
        if (ended_ || conversation.peer_id)
            return;
        auto& version = group_versions_[conversation.id];
        if (conversation.version < version)
            return;
        if (const auto removed = removed_groups_.find(conversation.id);
            removed != removed_groups_.end() && conversation.version <= removed->second)
            return;
        version = conversation.version;
        const auto at = std::ranges::find(groups_, conversation.id, &handlers::PrivateConversation::id);
        if (std::ranges::find(conversation.user_ids, self_) == conversation.user_ids.end()) {
            if (at != groups_.end())
                groups_.erase(at);
            if (open_group() == conversation.id)
                close();
            removed_groups_[conversation.id] = conversation.version;
            history_.erase_group(conversation.id);
            const auto dropped = uploads_.extract_and_erase_if([id = conversation.id](const Timeline& place) {
                return place.kind == Place::Group && place.group == id;
            });
            for (const auto& transfer : dropped) abort_transfer(transfer);
            if (listener_.group_removed)
                listener_.group_removed(conversation.id);
        } else if (at == groups_.end()) {
            groups_.push_back(conversation);
        } else {
            auto next = conversation;
            if (at->last_message_id > next.last_message_id)
                next.last_message = at->last_message;
            next.last_message_id = std::max(at->last_message_id, next.last_message_id);
            next.last_read_id = std::max(at->last_read_id, next.last_read_id);
            *at = std::move(next);
        }
        const auto current = std::ranges::find(groups_, conversation.id, &handlers::PrivateConversation::id);
        if (current != groups_.end()) {
            const auto cutoff = cleared_through(conversation.id);
            current->last_read_id = std::max(current->last_read_id, cutoff);
            if (current->last_message_id <= cutoff)
                current->last_message.reset();
        }
        raise_read(read_state_.seen());
        say(listener_.directs);
    }

    void Messages::forget_group(handlers::ConversationId id, std::int64_t version) {
        if (ended_ || version < group_versions_[id])
            return;
        group_versions_[id] = version;
        removed_groups_[id] = version;
        std::erase_if(groups_, [id](const auto& held) { return held.id == id; });
        if (open_group() == id)
            close();
        history_.erase_group(id);
        const auto dropped = uploads_.extract_and_erase_if(
            [id](const Timeline& place) { return place.kind == Place::Group && place.group == id; });
        for (const auto& transfer : dropped) abort_transfer(transfer);
        if (listener_.group_removed)
            listener_.group_removed(id);
        say(listener_.directs);
    }

    void Messages::close() {
        if (ended_ || current_.kind == Place::None)
            return;
        enter({});
    }

    void Messages::enter(Timeline next, handlers::Message root) {
        next.root = root.id.value > 0 ? std::optional(root.id) : std::nullopt;
        typing(false);
        const bool has_pending_pin =
            std::ranges::any_of(pinning_, [this](const auto& entry) { return entry.second.place == current_; });
        const bool force_stale =
            view_ == View::Context || !reacting_.empty() || has_pending_pin || sending_ == Sending::Sending || away_;
        if (const auto pending_mark = read_state_.mark_next())
            put_read(*pending_mark);
        const bool composed = !uploads_.empty(current_) || !uploads_.empty(next) || sending_ == Sending::Sending ||
                              composing_ != Composing::New;
        const Timeline leaving = current_;
        const auto transfers = forget_place();
        if (sending_ == Sending::Sending)
            sending_ = Sending::Idle;
        pending_message_.reset();
        pending_confirmed_ = false;
        current_ = next;
        thread_message_ = std::move(root);
        const bool tracked = read_state_.track_thread(current_);
        history_.switch_place(leaving, current_, force_stale);
        const auto* mark = read_mark();
        read_state_.set_read_before_open(mark != nullptr ? *mark : 0);
        const auto& active = history_.active();
        if (!active.stale && active.history == History::Idle && !active.messages.empty())
            read_state_.clear_read_before_open_if_caught_up(active.messages.front().id.value);
        for (const auto& transfer : transfers) abort_transfer(transfer);
        if (current_.kind != Place::None && (history_.active().stale || history_.active().history == History::Failed))
            load_newest();
        if (current_.kind != Place::None)
            refresh_pins();
        if (thread_root())
            refresh_thread();
        if (tracked)
            say(listener_.reads);
        say(listener_.discovery);
        say(listener_.typing);
        say(listener_.conversation);
        if (composed)
            say(listener_.composer);
    }

    void Messages::servers(const std::vector<handlers::ServerSummary>& servers) {
        if (ended_)
            return;
        const auto gone = [&servers](handlers::ServerId id) {
            return id.value != 0 && std::ranges::find(servers, id, &handlers::ServerSummary::id) == servers.end();
        };
        if (read_state_.erase_servers(gone))
            say(listener_.reads);
        if (current_.kind == Place::Channel && gone(current_.server)) {
            if (thread_root())
                close();
            else
                history_.reset_current();
        }
        history_.erase_servers(gone);
        const auto dropped = uploads_.extract_and_erase_if(
            [&gone](const Timeline& place) { return place.kind == Place::Channel && gone(place.server); });
        for (const auto& transfer : dropped) abort_transfer(transfer);
    }

    void Messages::forget_channel(handlers::ChannelId channel) {
        read_state_.forget_channel(channel);
        if (open_channel() == channel) {
            if (thread_root())
                close();
            else
                history_.reset_current();
        }
        history_.erase_channel(channel);
        const auto dropped = uploads_.extract_and_erase_if(
            [channel](const Timeline& place) { return place.kind == Place::Channel && place.channel == channel; });
        for (const auto& transfer : dropped) abort_transfer(transfer);
    }

    Messages::Transfers Messages::forget_place() {
        Transfers transfers = downloads_.forget_attachments();
        ++generation_;
        ++thread_asked_;
        opening_thread_ = {};
        discovery_.reset();
        view_ = View::Latest;
        typing_.forget(false);
        current_ = {};
        thread_message_ = {};
        read_state_.reset_place();
        composing_ = Composing::New;
        aimed_ = {};
        aimed_quote_.reset();
        reacting_.clear();
        return transfers;
    }

    void Messages::refresh_thread() {
        const auto root = thread_root();
        if (!root)
            return;
        ask(&handlers::RestApi::channel_messages_browse,
            handlers::ChannelMessagesBrowse{.server_id = current_.server,
                                            .channel_id = current_.channel,
                                            .body = {.around = root, .limit = 1}},
            [this, root = *root, snapshot = thread_message_, generation = generation_](
                const api::Answer<handlers::ChannelMessagesBrowse>& reply) {
                if (generation != generation_ || thread_message_ != snapshot)
                    return;
                if (!reply) {
                    if (reply.error().fault == api::Fault::NotFound)
                        deleted(root);
                    return;
                }
                const auto at = std::ranges::find(reply->messages, root, &handlers::Message::id);
                if (at != reply->messages.end())
                    received(*at);
                else
                    deleted(root);
            });
    }

    bool Messages::mark_direct(const handlers::Message& message, handlers::UserId other) {
        const bool ours = message.author_id == self_;
        const auto held = std::ranges::find(conversations_, other, &handlers::DirectConversation::user_id);
        const bool open = current_.kind == Place::Direct && other == current_.peer;
        auto next = held != conversations_.end()
                        ? *held
                        : handlers::DirectConversation{.user_id = other,
                                                       .last_message_id = 0,
                                                       .last_read_id = open ? read_state_.seen() : 0};
        if (message.id.value >= next.last_message_id)
            next.last_message = message_preview(message);
        next.last_message_id = std::max(next.last_message_id, message.id.value);
        if (ours)
            next.last_read_id = std::max(next.last_read_id, message.id.value);
        if (held != conversations_.end()) {
            if (*held == next)
                return false;
            if (held->last_message_id == next.last_message_id) {
                *held = next;
                return true;
            }
            conversations_.erase(held);
        }
        conversations_.insert(std::ranges::lower_bound(conversations_,
                                                       next.last_message_id,
                                                       std::greater{},
                                                       &handlers::DirectConversation::last_message_id),
                              next);
        return true;
    }

    bool Messages::fresh_message(const Timeline& key, const handlers::Message& message) {
        // Edits and reactions arrive as complete messages too. Always advance the channel cursor.
        const bool notify = message.author_id != self_ && !message.edited_at && !message.reactions && !message.kind &&
                            !blocked_.contains(message.author_id);
        switch (key.kind) {
            case Place::Channel:
                return read_state_.fresh_channel_message(key, message.id) && notify;
            case Place::Direct: {
                const auto held = std::ranges::find(conversations_, key.peer, &handlers::DirectConversation::user_id);
                return notify && !muted(key.peer) &&
                       (held == conversations_.end() || held->last_message_id < message.id.value);
            }
            case Place::Group: {
                const auto group = std::ranges::find(groups_, key.group, &handlers::PrivateConversation::id);
                return notify && !muted(key.group) && group != groups_.end() &&
                       group->last_message_id < message.id.value;
            }
            case Place::None:
                return false;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(key.kind);
        return false;
    }

    bool Messages::mark_group(const handlers::Message& message) {
        const auto held = std::ranges::find(groups_, *message.conversation_id, &handlers::PrivateConversation::id);
        if (held == groups_.end())
            return false;
        const auto before = *held;
        if (message.id.value >= held->last_message_id)
            held->last_message = message_preview(message);
        held->last_message_id = std::max(held->last_message_id, message.id.value);
        if (message.author_id == self_)
            held->last_read_id = std::max(held->last_read_id, message.id.value);
        return *held != before;
    }

    void Messages::received(const handlers::Message& incoming) {
        if (!live())
            return;
        if (incoming.conversation_id && incoming.id.value <= cleared_through(*incoming.conversation_id))
            return;
        const auto key = Timeline::for_message(incoming, self_);
        if (key.kind == Place::None)
            return;

        if (incoming.conversation_id)
            groups_source_ = Source::Live;
        else if (!incoming.channel_id)
            directs_source_ = Source::Live;
        auto message = incoming;
        editing_.erase(message.id);
        pinning_.erase(message.id);
        read_state(message, true);
        conceal_reply(message);
        if (pending_message_ && pending_place_ == current_ && message.author_id == self_ && !message.forwarded &&
            key == current_ && message.content == pending_message_->content &&
            std::ranges::equal(message.attachments,
                               pending_message_->attachments,
                               {},
                               &handlers::Attachment::id,
                               &handlers::Attachment::id)) {
            pending_message_.reset();
            pending_confirmed_ = true;
        }
        const bool fresh = fresh_message(key, message) && held(message.id) == nullptr;
        if (key == current_) {
            typing_.stopped(message.author_id);
            discovery_.received(message);
        }
        const bool visible = view_ == View::Latest || held(message.id);
        // Keep pending changes visible over unrelated updates. Only the server can confirm them.
        if (key == current_ && visible && !reacting_.empty()) {
            for (auto it = reacting_.lower_bound({message.id, {}});
                 it != reacting_.end() && it->first.first == message.id;
                 ++it) {
                auto& [reaction, change] = *it;
                if (change.confirmed)
                    continue;
                const auto& emoji = reaction.second;
                if (has_reaction(message, emoji, self_) == change.on)
                    change.confirmed = true;
                else
                    mark_reaction(message, emoji, change.on);
            }
        }
        const bool root = thread_root() == message.id;
        if (root)
            thread_message_ = message;
        const bool window = history_.receive(key, current_, visible, message);
        const bool channel = key.kind == Place::Channel;
        const bool marks = channel                    ? read_state_.mark_channel(key, message, self_, thread_root())
                           : key.kind == Place::Group ? mark_group(message)
                                                      : mark_direct(message, key.peer);
        if (window || root)
            say(listener_.conversation);
        if (marks)
            say(channel ? listener_.reads : listener_.directs);
        if (fresh && listener_.incoming)
            listener_.incoming(message);
    }

    void Messages::deleted(handlers::MessageId message) {
        if (!live())
            return;
        if (opening_thread_ == message) {
            ++thread_asked_;
            opening_thread_ = {};
        }
        bool directsChanged = false;
        const auto clearPreview = [message](auto& entry) {
            if (entry.last_message_id != message.value || !entry.last_message)
                return false;
            // shortcut: clear deleted text now; restoring an earlier group preview waits for a newer list state.
            entry.last_message.reset();
            return true;
        };
        for (auto& direct : conversations_) directsChanged = clearPreview(direct) || directsChanged;
        for (auto& group : groups_) directsChanged = clearPreview(group) || directsChanged;
        if (directsChanged)
            say(listener_.directs);
        const bool marks = read_state_.on_message_deleted(message);
        editing_.erase(message);
        pinning_.erase(message);
        if (thread_root() == message) {
            read_state_.clear_mark_next();
            enter(current_);
        }
        history_.erase_thread_root(message);
        const auto dropped =
            uploads_.extract_and_erase_if([message](const Timeline& place) { return place.root == message; });
        for (const auto& transfer : dropped) abort_transfer(transfer);
        discovery_.deleted(message);
        if (history_.erase_message(message))
            say(listener_.conversation);
        if (composing_ != Composing::New && aimed_.id == message)
            aim(Composing::New, {});
        if (marks)
            say(listener_.reads);
    }

    void Messages::directs(const std::vector<handlers::DirectConversation>& conversations) {
        if (!live())
            return;
        directs_source_ = Source::Live;
        apply_directs(conversations);
    }

    void Messages::apply_directs(const std::vector<handlers::DirectConversation>& conversations) {
        const auto before = std::exchange(conversations_, conversations);
        raise_read(read_state_.seen());
        if (conversations_ != before)
            say(listener_.directs);
    }

    bool Messages::can_send(const std::string& text, bool with_files) const {
        if (!live() || restored())
            return false;
        if (current_.kind == Place::None || sending_ != Sending::Idle ||
            (current_.kind == Place::Direct && blocked_.contains(current_.peer)))
            return false;
        if (!with_files)
            return sendable(text, 0);
        if (uploads_.any_uploading(current_))
            return false;
        return sendable(text, uploads_.ready_count(current_));
    }

    handlers::MessageLocation Messages::location() const { return current_.location(); }

    void Messages::forward(const handlers::MessageLocation& source,
                           const handlers::MessageLocation& destination,
                           std::vector<handlers::MessageId> messages) {
        if (!live() || restored())
            return;
        if (forwarding_ == Forwarding::Sending)
            return;

        std::ranges::sort(messages);
        if (!valid_location(source) || !valid_location(destination) || messages.empty() ||
            messages.size() > handlers::limits::kMessageForwardMessageIds.max_items || messages.front().value <= 0 ||
            std::ranges::adjacent_find(messages) != messages.end()) {
            forwarding_ = Forwarding::Failed;
            say(listener_.forwarding);
            return;
        }

        forwarding_ = Forwarding::Sending;
        const auto request = ++forward_asked_;
        say(listener_.forwarding);
        ask(&handlers::RestApi::messages_forward,
            handlers::MessagesForward{
                .body = {.source = source, .destination = destination, .message_ids = std::move(messages)}},
            [this, request](const auto& reply) {
                if (request != forward_asked_)
                    return;

                forwarding_ = reply ? Forwarding::Idle : Forwarding::Failed;
                if (reply)
                    for (const auto& message : reply->messages) received(message);
                say(listener_.forwarding);
                if (reply)
                    say(listener_.forwarded);
            });
    }

    void Messages::reset_forward() {
        if (ended_ || forwarding_ != Forwarding::Failed)
            return;
        forwarding_ = Forwarding::Idle;
        say(listener_.forwarding);
    }

    Messages::Forwarding Messages::forwarding() const noexcept { return forwarding_; }

    void Messages::send(const std::string& text, bool with_files) {
        if (ended_ || !can_send(text, with_files))
            return;
        handlers::MessageCreate body{.content = text,
                                     .attachment_ids =
                                         with_files ? uploads_.ready_attachment_ids(current_) : std::nullopt,
                                     .reply_to_id = replying(),
                                     .gif_id = std::nullopt};
        sending_ = Sending::Sending;
        if (post(body, with_files ? uploads_.last_id() : 0))
            say(listener_.composer);
    }

    void Messages::send_gif(handlers::GifId gif) {
        if (!live() || restored())
            return;
        if (current_.kind == Place::None || sending_ != Sending::Idle ||
            (current_.kind == Place::Direct && blocked_.contains(current_.peer)))
            return;
        sending_ = Sending::Sending;
        if (post({.content = {}, .attachment_ids = std::nullopt, .reply_to_id = replying(), .gif_id = gif}, 0)) {
            say(listener_.composer);
            (void) lift_gif(gif);
        }
    }

    void Messages::send_link(const std::string& link) { send(link, false); }

    void Messages::send_direct(handlers::UserId peer, const std::string& text) {
        if (!live() || restored())
            return;
        if (blocked_.contains(peer) || !sendable(text, 0))
            return;
        ask(&handlers::RestApi::dm_messages_create,
            handlers::DmMessagesCreate{
                .user_id = peer,
                .body =
                    handlers::MessageCreate{.content = text, .attachment_ids = std::nullopt, .gif_id = std::nullopt}},
            [this](const api::Answer<handlers::DmMessagesCreate>& reply) {
                if (reply)
                    return received(*reply);
                const auto status = reply.error().status;
                notice(status == 429   ? Problem::TooFast
                       : status == 403 ? Problem::Refused
                                       : Problem::SendFailed,
                       reply.error());
            });
    }

    std::optional<handlers::MessageId> Messages::replying() const {
        return composing_ == Composing::Reply ? std::optional(aimed_.id) : std::nullopt;
    }

    bool Messages::post(handlers::MessageCreate body, std::uint64_t through) {
        const auto place = current_;
        const auto generation = generation_;
        const auto transport = transport_generation_;
        const auto unchanged = [&] {
            return live() && generation_ == generation && transport_generation_ == transport && current_ == place &&
                   sending_ == Sending::Sending;
        };
        if (body.reply_to_id)
            body.reply_quote = aimed_quote_;
        typing(false);
        if (view_ == View::Context)
            latest();
        if (!unchanged())
            return false;
        pending_message_ = handlers::Message{.id = handlers::MessageId{}, .author_id = self_, .content = body.content};
        pending_confirmed_ = false;
        pending_place_ = place;
        const auto where = place.location();
        pending_message_->server_id = where.server_id;
        pending_message_->channel_id = where.channel_id;
        pending_message_->recipient_id = where.user_id;
        pending_message_->conversation_id = where.conversation_id;
        pending_message_->thread_root_id = place.root;
        if (body.reply_to_id) {
            handlers::MessageReply reply{.id = *body.reply_to_id};
            if (const auto* original = held(*body.reply_to_id)) {
                reply.author_id = original->author_id;
                reply.excerpt = original->content;
            }
            if (body.reply_quote) {
                reply.author_id = aimed_.author_id;
                reply.excerpt = body.reply_quote;
                reply.quoted = true;
            }
            pending_message_->reply_to = std::move(reply);
        }
        if (body.attachment_ids)
            uploads_.collect_attachments(place, *body.attachment_ids, pending_message_->attachments);
        if (body.gif_id && pending_message_->content.empty())
            pending_message_->content = "GIF";
        say(listener_.conversation);
        say(listener_.queued);
        if (!unchanged())
            return false;
        const auto answered =
            [this, generation, through, replied = body.reply_to_id, quote = body.reply_quote, key = place](
                const auto& reply) {
                if (generation == generation_)
                    created(reply, through, replied, quote);
                else if (reply) {
                    if (through > 0) {
                        uploads_.remove_through(key, through);
                        if (key == current_)
                            say(listener_.composer);
                    }
                    if (!key.root || read_state_.channel_read(key))
                        received(*reply);
                }
            };
        switch (place.kind) {
            case Place::Channel: {
                auto scoped = body;
                scoped.thread_root_id = place.root;
                ask(&handlers::RestApi::channel_messages_create,
                    handlers::ChannelMessagesCreate{.server_id = place.server,
                                                    .channel_id = place.channel,
                                                    .body = scoped},
                    answered);
                return true;
            }
            case Place::Direct:
                ask(&handlers::RestApi::dm_messages_create,
                    handlers::DmMessagesCreate{.user_id = place.peer, .body = body},
                    answered);
                return true;
            case Place::Group:
                ask(&handlers::RestApi::conversation_messages_create,
                    handlers::ConversationMessagesCreate{.conversation_id = place.group, .body = body},
                    answered);
                return true;
            case Place::None:
                return false;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(place.kind);
        return false;
    }

    void Messages::created(const api::Answer<handlers::ChannelMessagesCreate>& reply,
                           std::uint64_t through,
                           std::optional<handlers::MessageId> replied,
                           const std::optional<std::string>& quote) {
        pending_message_.reset();
        const bool confirmed = std::exchange(pending_confirmed_, false);
        if (!reply && !confirmed) {
            say(listener_.conversation);
            const auto status = reply.error().status;
            if (status == 429)
                cool();
            else
                sending_ = Sending::Idle;
            say(listener_.composer);
            const auto problem = status == 429   ? Problem::TooFast
                                 : status == 403 ? Problem::Refused
                                                 : Problem::SendFailed;
            if (!ended_ && listener_.send_failed)
                listener_.send_failed(problem);
            return notice(problem, reply.error());
        }
        uploads_.remove_through(current_, through);
        if (replied && replying() == replied && aimed_quote_ == quote) {
            composing_ = Composing::New;
            aimed_ = {};
            aimed_quote_.reset();
        }
        cool();
        if (reply)
            received(*reply);
        say(listener_.sent);
        say(listener_.composer);
    }

    void Messages::cool() {
        sending_ = Sending::Cooling;
        ports_.wake(ports_.now() + message_config::kSendPause,
                    [this, alive = std::weak_ptr(alive_), serial = ++cooling_] {
                        if (alive.expired() || ended_ || serial != cooling_ || sending_ != Sending::Cooling)
                            return;
                        sending_ = Sending::Idle;
                        say(listener_.composer);
                    });
    }

    bool Messages::can_edit(const handlers::Message& message) const noexcept {
        return live() && !restored() && message.id.value > 0 && message.author_id == self_ && !message.kind &&
               !message.forwarded;
    }

    void Messages::edit(handlers::MessageId message, const std::string& text) {
        auto* shown = held(message);
        if (shown == nullptr || !can_edit(*shown) || !sendable(text, shown->attachments.size()))
            return;
        const std::string next_content(api::trimmed(text));
        const bool same = next_content == shown->content;
        if (composing_ == Composing::Edit && aimed_.id == message)
            aim(Composing::New, {});
        if (same)
            return;
        const Timeline place = current_;
        const auto serial = ++edit_serial_;
        auto& pending_edit = editing_[message];
        if (pending_edit.serial == 0)
            pending_edit.baseline_content = shown->content;
        pending_edit.serial = serial;
        shown->content = next_content;
        say(listener_.conversation);
        const handlers::MessageUpdate body{.content = text};
        const auto answered = [this, generation = generation_, message, serial, place](const auto& reply) {
            const auto pending = editing_.find(message);
            const bool current_edit = pending != editing_.end() && pending->second.serial == serial;
            std::string baseline_content;
            if (current_edit) {
                baseline_content = std::move(pending->second.baseline_content);
                editing_.erase(pending);
            }
            if (reply)
                return received(*reply);
            if (current_edit) {
                const bool active_changed =
                    history_.patch_message(place, current_, message, [&baseline_content](handlers::Message& value) {
                        if (value.content == baseline_content)
                            return false;
                        value.content = baseline_content;
                        return true;
                    });
                if (active_changed)
                    say(listener_.conversation);
            }
            if (generation == generation_)
                notice(Problem::EditFailed, reply.error());
        };
        switch (current_.kind) {
            case Place::Channel:
                return ask(&handlers::RestApi::channel_messages_patch,
                           handlers::ChannelMessagesPatch{.server_id = current_.server,
                                                          .channel_id = current_.channel,
                                                          .message_id = message,
                                                          .body = body},
                           answered);
            case Place::Direct:
                return ask(&handlers::RestApi::dm_messages_patch,
                           handlers::DmMessagesPatch{.user_id = current_.peer, .message_id = message, .body = body},
                           answered);
            case Place::Group:
                return ask(&handlers::RestApi::conversation_message_update,
                           handlers::ConversationMessageUpdate{.conversation_id = current_.group,
                                                               .message_id = message,
                                                               .body = body},
                           answered);
            case Place::None:
                return;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
    }

    void Messages::reply(handlers::MessageId message, std::string_view selection) {
        if (!live() || restored())
            return;
        const auto* shown = held(message);
        if (shown == nullptr || shown->kind == handlers::MessageKind::Call)
            return;
        auto quote = shown->kind ? std::nullopt : reply_fragment(selection);
        if (composing_ == Composing::Reply && aimed_.id == message && aimed_quote_ == quote)
            return;
        aim(Composing::Reply, *shown, std::move(quote));
    }

    void Messages::begin_edit(handlers::MessageId message) {
        const auto* shown = held(message);
        if (shown == nullptr || !can_edit(*shown) || (composing_ == Composing::Edit && aimed_.id == message))
            return;
        aim(Composing::Edit, *shown);
    }

    void Messages::edit_last() {
        if (!live() || restored())
            return;
        const auto& active = history_.active().messages;
        const auto last =
            std::ranges::find_if(active, [this](const handlers::Message& message) { return can_edit(message); });
        if (last != active.end())
            begin_edit(last->id);
    }

    void Messages::compose_new() {
        if (ended_ || composing_ == Composing::New)
            return;
        aim(Composing::New, {});
    }

    void Messages::aim(Composing composing, handlers::Message message, std::optional<std::string> quote) {
        composing_ = composing;
        aimed_ = std::move(message);
        aimed_quote_ = std::move(quote);
        say(listener_.composer);
    }

    void Messages::remove(handlers::MessageId message) {
        if (!live() || restored())
            return;
        if (held(message) == nullptr)
            return;
        const auto answered = [this, generation = generation_, message](const auto& reply) {
            if (reply || reply.error().fault == api::Fault::NotFound)
                return deleted(message);
            if (generation == generation_)
                notice(Problem::DeleteFailed, reply.error());
        };
        switch (current_.kind) {
            case Place::Channel:
                return ask(&handlers::RestApi::channel_messages_delete,
                           handlers::ChannelMessagesDelete{.server_id = current_.server,
                                                           .channel_id = current_.channel,
                                                           .message_id = message},
                           answered);
            case Place::Direct:
                return ask(&handlers::RestApi::dm_messages_delete,
                           handlers::DmMessagesDelete{.user_id = current_.peer, .message_id = message},
                           answered);
            case Place::Group:
                return ask(
                    &handlers::RestApi::conversation_message_delete,
                    handlers::ConversationMessageDelete{.conversation_id = current_.group, .message_id = message},
                    answered);
            case Place::None:
                return;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
    }

    void Messages::react(handlers::MessageId message, std::string emoji, bool on) {
        if (!live() || restored())
            return;
        const auto* shown = held(message);
        if (shown == nullptr || shown->kind == handlers::MessageKind::Call || emoji_graphic(emoji).empty() ||
            reacting_.contains({message, emoji}) || has_reaction(*shown, emoji, self_) == on)
            return;
        history_.patch_message(current_, current_, message, [this, &emoji, on](handlers::Message& row) {
            return mark_reaction(row, emoji, on);
        });
        reacting_.emplace(std::pair{message, emoji}, PendingReaction{.on = on});
        const auto generation = generation_;
        const auto transport = transport_generation_;
        say(listener_.conversation);
        if (live() && generation == generation_ && transport == transport_generation_)
            send_reaction(message, emoji, api::Attempt::First);
    }

    std::optional<bool> Messages::pending_reaction(handlers::MessageId message, const std::string& emoji) {
        const auto pending = reacting_.find({message, emoji});
        if (pending == reacting_.end())
            return std::nullopt;
        if (pending->second.confirmed || restored() || !held(message)) {
            reacting_.erase(pending);
            return std::nullopt;
        }
        return pending->second.on;
    }

    void Messages::send_reaction(handlers::MessageId message, const std::string& emoji, api::Attempt attempt) {
        const auto on = pending_reaction(message, emoji);
        if (!on.has_value())
            return;
        const auto answered = [this, generation = generation_, message, emoji, attempt](const auto& reply) {
            if (generation == generation_)
                reacted(message, emoji, attempt, reply ? nullptr : &reply.error());
        };
        switch (current_.kind) {
            case Place::Channel:
                if (*on)
                    return ask(&handlers::RestApi::channel_message_reaction_put,
                               handlers::ChannelMessageReactionPut{.server_id = current_.server,
                                                                   .channel_id = current_.channel,
                                                                   .message_id = message,
                                                                   .emoji = emoji},
                               answered);
                return ask(&handlers::RestApi::channel_message_reaction_delete,
                           handlers::ChannelMessageReactionDelete{.server_id = current_.server,
                                                                  .channel_id = current_.channel,
                                                                  .message_id = message,
                                                                  .emoji = emoji},
                           answered);
            case Place::Direct:
                if (*on)
                    return ask(
                        &handlers::RestApi::dm_message_reaction_put,
                        handlers::DmMessageReactionPut{.user_id = current_.peer, .message_id = message, .emoji = emoji},
                        answered);
                return ask(
                    &handlers::RestApi::dm_message_reaction_delete,
                    handlers::DmMessageReactionDelete{.user_id = current_.peer, .message_id = message, .emoji = emoji},
                    answered);
            case Place::Group:
                if (*on)
                    return ask(&handlers::RestApi::conversation_message_reaction_put,
                               handlers::ConversationMessageReactionPut{.conversation_id = current_.group,
                                                                        .message_id = message,
                                                                        .emoji = emoji},
                               answered);
                return ask(&handlers::RestApi::conversation_message_reaction_delete,
                           handlers::ConversationMessageReactionDelete{.conversation_id = current_.group,
                                                                       .message_id = message,
                                                                       .emoji = emoji},
                           answered);
            case Place::None:
                return;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
    }

    bool Messages::mark_reaction(handlers::Message& message, const std::string& emoji, bool on) const {
        if (!on && !message.reactions)
            return false;
        auto& reactions = message.reactions ? *message.reactions : message.reactions.emplace();
        const auto reaction = std::ranges::find(reactions, emoji, &handlers::Reaction::emoji);
        if (on) {
            if (reaction == reactions.end()) {
                reactions.push_back({.emoji = emoji, .user_ids = {self_}});
                return true;
            }
            if (std::ranges::find(reaction->user_ids, self_) != reaction->user_ids.end())
                return false;
            reaction->user_ids.push_back(self_);
            return true;
        }
        if (reaction == reactions.end() || std::erase(reaction->user_ids, self_) == 0)
            return false;
        if (reaction->user_ids.empty())
            reactions.erase(reaction);
        if (reactions.empty())
            message.reactions.reset();
        return true;
    }

    void Messages::reacted(handlers::MessageId message,
                           const std::string& emoji,
                           api::Attempt attempt,
                           const api::Failure* failure) {
        if (!failure || (attempt == api::Attempt::First && !uncertain_reaction(*failure)))
            return finish_reaction(message, emoji, failure);
        if (!pending_reaction(message, emoji).has_value())
            return;
        // PUT and DELETE set the requested state, even if the first response was lost.
        if (attempt == api::Attempt::First && ports_.wake && !failure->retry_after) {
            ports_.wake(ports_.now() + api::backoff_delay(0),
                        [this,
                         alive = std::weak_ptr(alive_),
                         generation = generation_,
                         transport = transport_generation_,
                         message,
                         emoji] {
                            if (!alive.expired() && live() && generation == generation_ &&
                                transport == transport_generation_)
                                send_reaction(message, emoji, api::Attempt::Again);
                        });
            return;
        }
        // Even a refused retry cannot tell us whether the original request succeeded.
        if (!browse({.around = message, .limit = 1}, [this, message, emoji, failure = *failure](const auto& page) {
                const auto on = pending_reaction(message, emoji);
                if (!on.has_value())
                    return;
                if (page) {
                    const auto& messages = page->messages;
                    const auto at = std::ranges::find(messages, message, &handlers::Message::id);
                    if (at != messages.end() && has_reaction(*at, emoji, self_) == *on)
                        return finish_reaction(message, emoji, nullptr);
                }
                finish_reaction(message, emoji, &failure);
            }))
            finish_reaction(message, emoji, failure);
    }

    void Messages::finish_reaction(handlers::MessageId message, const std::string& emoji, const api::Failure* failure) {
        const auto pending = reacting_.extract({message, emoji});
        if (pending.empty() || restored() || !held(message))
            return;
        const auto& change = pending.mapped();
        if (!failure && change.confirmed)
            return;
        const auto generation = generation_;
        const bool on = failure ? !change.on : change.on;
        if (history_.patch_message(current_, current_, message, [this, &emoji, on](handlers::Message& row) {
                return mark_reaction(row, emoji, on);
            }))
            say(listener_.conversation);
        if (failure && generation == generation_)
            notice(Problem::ReactFailed, *failure);
    }

    std::optional<Messages::AttachmentSource> Messages::attachment_source(handlers::AttachmentId id) const {
        if (ended_)
            return std::nullopt;
        for (const auto& message : history_.active().messages) {
            const auto found = std::ranges::find(message.attachments, id, &handlers::Attachment::id);
            if (found == message.attachments.end())
                continue;
            switch (current_.kind) {
                case Place::Channel:
                    return AttachmentSource{*found,
                                            handlers::ChannelAttachmentGet{.server_id = current_.server,
                                                                           .channel_id = current_.channel,
                                                                           .attachment_id = id}};
                case Place::Direct:
                    return AttachmentSource{*found,
                                            handlers::DmAttachmentGet{.user_id = current_.peer, .attachment_id = id}};
                case Place::Group:
                    return AttachmentSource{
                        *found,
                        handlers::ConversationAttachmentGet{.conversation_id = current_.group, .attachment_id = id}};
                case Place::None:
                    return std::nullopt;
            }
            LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
        }
        return std::nullopt;
    }

    bool Messages::pending_attachment(handlers::AttachmentId attachment) const {
        // Optimistic rows expose upload IDs before the message POST links them.
        const auto* pending = pending_message();
        return pending && std::ranges::find(pending->attachments, attachment, &handlers::Attachment::id) !=
                              pending->attachments.end();
    }

    void Messages::fetch(handlers::AttachmentId attachment, bool preview, bool reportFailure) {
        if (!live())
            return;
        if (current_.kind != Place::None && !pending_attachment(attachment))
            downloads_.fetch(FileKey{attachment, preview}, reportFailure);
    }

    void Messages::save(handlers::AttachmentId attachment, const std::string& path) {
        if (!live())
            return;
        if (current_.kind != Place::None && !pending_attachment(attachment))
            downloads_.save(FileKey{attachment, false}, path);
    }

    void Messages::cancel(handlers::AttachmentId attachment, bool preview) {
        if (!ended_)
            downloads_.cancel(FileKey{attachment, preview});
    }

    void Messages::start_download(const DownloadKey& file,
                                  api::SendOptions options,
                                  std::function<void(std::expected<void, api::Failure>)> done) {
        if (!live()) {
            done(std::unexpected(api::Failure{.fault = api::Fault::Unauthorized}));
            return;
        }
        const auto answered = [done = std::move(done)](const auto& reply) {
            if (reply)
                done({});
            else
                done(std::unexpected(reply.error()));
        };
        if (const auto* gif = std::get_if<GifKey>(&file)) {
            if (gif->second)
                return ask(&handlers::RestApi::gif_preview_get,
                           handlers::GifPreviewGet{.gif_id = gif->first},
                           answered,
                           std::move(options));
            return ask(&handlers::RestApi::gif_get,
                       handlers::GifGet{.gif_id = gif->first},
                       answered,
                       std::move(options));
        }
        const auto [attachment, preview] = std::get<FileKey>(file);
        switch (current_.kind) {
            case Place::Channel:
                if (preview)
                    return ask(&handlers::RestApi::channel_attachment_preview_get,
                               handlers::ChannelAttachmentPreviewGet{.server_id = current_.server,
                                                                     .channel_id = current_.channel,
                                                                     .attachment_id = attachment},
                               answered,
                               std::move(options));
                return ask(&handlers::RestApi::channel_attachment_get,
                           handlers::ChannelAttachmentGet{.server_id = current_.server,
                                                          .channel_id = current_.channel,
                                                          .attachment_id = attachment},
                           answered,
                           std::move(options));
            case Place::Direct:
                if (preview)
                    return ask(&handlers::RestApi::dm_attachment_preview_get,
                               handlers::DmAttachmentPreviewGet{.user_id = current_.peer, .attachment_id = attachment},
                               answered,
                               std::move(options));
                return ask(&handlers::RestApi::dm_attachment_get,
                           handlers::DmAttachmentGet{.user_id = current_.peer, .attachment_id = attachment},
                           answered,
                           std::move(options));
            case Place::Group:
                if (preview)
                    return ask(&handlers::RestApi::conversation_attachment_preview_get,
                               handlers::ConversationAttachmentPreviewGet{.conversation_id = current_.group,
                                                                          .attachment_id = attachment},
                               answered,
                               std::move(options));
                return ask(
                    &handlers::RestApi::conversation_attachment_get,
                    handlers::ConversationAttachmentGet{.conversation_id = current_.group, .attachment_id = attachment},
                    answered,
                    std::move(options));
            case Place::None:
                return;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
    }

    void Messages::refresh_gifs() {
        if (!live())
            return;
        gifs_loading_ = true;
        ask(&handlers::RestApi::gifs_list,
            handlers::GifsList{},
            [this, request = ++gifs_asked_](const api::Answer<handlers::GifsList>& reply) {
                if (request != gifs_asked_)
                    return;
                gifs_loading_ = false;
                if (!reply)
                    return notice(Problem::GifFailed, reply.error());
                const bool first = !std::exchange(gifs_loaded_, true);
                if (std::exchange(gifs_, *reply) != gifs_ || first)
                    say(listener_.gifs);
            });
    }

    void Messages::save_gif(handlers::AttachmentId attachment) {
        if (!live() || restored())
            return;
        if (current_.kind == Place::None ||
            std::ranges::find(gifs_, std::optional(attachment), &handlers::SavedGif::attachment_id) != gifs_.end())
            return;
        const auto answered = [this](const auto& reply) {
            if (reply) {
                const bool superseded = std::exchange(gifs_loading_, false);
                ++gifs_asked_;
                gif_saved(*reply);
                if (superseded)
                    refresh_gifs();
                return;
            }
            notice(reply.error().status == 409 ? Problem::GifsFull : Problem::GifFailed, reply.error());
        };
        switch (current_.kind) {
            case Place::Channel:
                return ask(&handlers::RestApi::channel_attachment_gif_create,
                           handlers::ChannelAttachmentGifCreate{.server_id = current_.server,
                                                                .channel_id = current_.channel,
                                                                .attachment_id = attachment},
                           answered);
            case Place::Direct:
                return ask(&handlers::RestApi::dm_attachment_gif_create,
                           handlers::DmAttachmentGifCreate{.user_id = current_.peer, .attachment_id = attachment},
                           answered);
            case Place::Group:
                return ask(&handlers::RestApi::conversation_attachment_gif_create,
                           handlers::ConversationAttachmentGifCreate{.conversation_id = current_.group,
                                                                     .attachment_id = attachment},
                           answered);
            case Place::None:
                return;
        }
        LOG_ERROR() << "Messages: unknown place " << static_cast<int>(current_.kind);
    }

    void Messages::gif_saved(const handlers::SavedGif& gif) {
        if (lift_gif(gif.id))
            return;
        gifs_.insert(gifs_.begin(), gif);
        say(listener_.gifs);
    }

    bool Messages::lift_gif(handlers::GifId gif) {
        const auto held = std::ranges::find(gifs_, gif, &handlers::SavedGif::id);
        if (held == gifs_.end())
            return false;
        if (held != gifs_.begin()) {
            std::rotate(gifs_.begin(), held, std::next(held));
            say(listener_.gifs);
        }
        return true;
    }

    void Messages::remove_gif(handlers::GifId gif) {
        if (!live() || restored())
            return;
        ask(&handlers::RestApi::gif_delete,
            handlers::GifDelete{.gif_id = gif},
            [this, gif](const api::Answer<handlers::GifDelete>& reply) {
                if (!reply && reply.error().status != 404)
                    return notice(Problem::GifFailed, reply.error());
                const bool superseded = std::exchange(gifs_loading_, false);
                ++gifs_asked_;
                if (std::erase_if(gifs_, [gif](const handlers::SavedGif& held) { return held.id == gif; }) > 0)
                    say(listener_.gifs);
                if (superseded)
                    refresh_gifs();
            });
    }

    void Messages::fetch_gif(handlers::GifId gif, bool preview) {
        if (!live())
            return;
        if (ports_.gif_cache_path && std::ranges::find(gifs_, gif, &handlers::SavedGif::id) != gifs_.end())
            downloads_.fetch(GifKey{gif, preview});
    }

    void Messages::cancel_gif(handlers::GifId gif, bool preview) {
        if (!ended_)
            downloads_.cancel(GifKey{gif, preview});
    }

    void Messages::block(handlers::UserId user) {
        if (!live() || restored())
            return;
        auto& pending = block_pending_[user];
        if (pending.count++ > 0)
            pending.conflicted = true;
        ask(&handlers::RestApi::block_put,
            handlers::BlockPut{.user_id = user},
            [this, user](const api::Answer<handlers::BlockPut>& reply) {
                bool reconcile = false;
                if (const auto at = block_pending_.find(user); at != block_pending_.end()) {
                    if (--at->second.count == 0) {
                        reconcile = at->second.conflicted;
                        block_pending_.erase(at);
                    }
                }
                if (!reply) {
                    notice(Problem::BlockFailed, reply.error());
                    if (reconcile)
                        load_blocks();
                    return;
                }
                const bool superseded = std::exchange(blocks_loading_, false);
                ++blocks_asked_;
                if (blocked_.insert(user).second) {
                    typing_.stopped(user);
                    if (open_peer() == user)
                        typing_.own(false);
                    say(listener_.blocks);
                }
                if (superseded || reconcile)
                    load_blocks();
            });
    }

    void Messages::mute(handlers::UserId user, bool on) {
        if (!live() || restored())
            return;
        if (on ? muted_.insert(user).second : muted_.erase(user) > 0)
            say(listener_.directs);
    }

    void Messages::mute(handlers::ConversationId conversation, bool on) {
        if (!live() || restored())
            return;
        if (conversation.value <= 0)
            return;
        if (on ? muted_groups_.insert(conversation).second : muted_groups_.erase(conversation) > 0)
            say(listener_.directs);
    }

    void Messages::unblock(handlers::UserId user) {
        if (!live() || restored())
            return;
        auto& pending = block_pending_[user];
        if (pending.count++ > 0)
            pending.conflicted = true;
        ask(&handlers::RestApi::block_delete,
            handlers::BlockDelete{.user_id = user},
            [this, user](const api::Answer<handlers::BlockDelete>& reply) {
                bool reconcile = false;
                if (const auto at = block_pending_.find(user); at != block_pending_.end()) {
                    if (--at->second.count == 0) {
                        reconcile = at->second.conflicted;
                        block_pending_.erase(at);
                    }
                }
                if (!reply) {
                    notice(Problem::BlockFailed, reply.error());
                    if (reconcile)
                        load_blocks();
                    return;
                }
                const bool superseded = std::exchange(blocks_loading_, false);
                ++blocks_asked_;
                if (blocked_.erase(user) > 0)
                    say(listener_.blocks);
                if (superseded || reconcile)
                    load_blocks();
            });
    }

    void Messages::load_blocks() {
        if (!live())
            return;
        blocks_loading_ = true;
        ask(&handlers::RestApi::blocks_list,
            handlers::BlocksList{},
            [this, request = ++blocks_asked_](const api::Answer<handlers::BlocksList>& reply) {
                if (request != blocks_asked_)
                    return;
                blocks_loading_ = false;
                if (!reply)
                    return;
                std::set<handlers::UserId> blocked(reply->begin(), reply->end());
                if (std::exchange(blocked_, blocked) != blocked)
                    say(listener_.blocks);
            });
    }

    void Messages::connected(bool online) {
        if (ended_)
            return;
        if (!online) {
            typing_.forget(true);
            away_ = true;
            history_.mark_all_stale();
            return;
        }
        const bool returned = std::exchange(away_, false);
        load_blocks();
        if (returned)
            resync();
    }

    void Messages::resync() {
        if (!live())
            return;
        read_state_.seed_for_resync();
        for (const auto& put : read_state_.prepare_resync_thread_reads()) {
            ask(&handlers::RestApi::channel_read_put,
                put.op,
                [this, key = put.key, request = put.request](const auto& reply) {
                    if (!reply)
                        failed_thread_read(key, reply.error(), request);
                });
        }
        history_.mark_all_stale();
        if (current_.kind == Place::None)
            return;
        if (thread_root())
            refresh_thread();
        refresh_pins();
        if (view_ == View::Latest)
            load_newest();
        else if (!history_.active().messages.empty())
            jump(history_.active().messages.front().id);
        say(listener_.conversation);
    }

    void Messages::end() {
        if (ended_)
            return;
        ended_ = true;
        abort_transfer(std::exchange(report_transfer_, {}));
        const auto transfers = forget_place();
        const auto upload_transfers = uploads_.extract_and_clear();
        editing_.clear();
        pinning_.clear();
        history_.clear_all();
        read_state_.clear_all();
        forwarding_ = Forwarding::Idle;
        ++forward_asked_;
        sending_ = Sending::Idle;
        pending_message_.reset();
        ++cooling_;
        ++blocks_asked_;
        blocks_loading_ = false;
        block_pending_.clear();
        ++gifs_asked_;
        gifs_loading_ = false;
        away_ = false;
        conversations_.clear();
        groups_.clear();
        group_versions_.clear();
        removed_groups_.clear();
        clearing_group_ = {};
        blocked_.clear();
        gifs_.clear();
        gifs_loaded_ = false;
        ++gif_upload_asked_;
        gif_upload_ = GifUpload::Idle;
        gif_upload_size_ = 0;
        gif_upload_sent_ = 0;
        abort_transfer(std::exchange(gif_upload_transfer_, {}));
        for (const auto& transfer : downloads_.clear()) abort_transfer(transfer);
        for (const auto& transfer : upload_transfers) abort_transfer(transfer);
        for (const auto& transfer : transfers) abort_transfer(transfer);
    }

    bool Messages::ended() const noexcept { return ended_; }

    std::optional<handlers::ServerId> Messages::open_server() const noexcept {
        return current_.kind == Place::Channel ? std::optional(current_.server) : std::nullopt;
    }

    std::optional<handlers::ChannelId> Messages::open_channel() const {
        return current_.kind == Place::Channel ? std::optional(current_.channel) : std::nullopt;
    }

    std::optional<handlers::MessageId> Messages::thread_root() const { return current_.root; }

    const handlers::Message& Messages::thread_message() const noexcept { return thread_message_; }

    std::optional<handlers::UserId> Messages::open_peer() const {
        return current_.kind == Place::Direct ? std::optional(current_.peer) : std::nullopt;
    }

    std::optional<handlers::ConversationId> Messages::open_group() const {
        return current_.kind == Place::Group ? std::optional(current_.group) : std::nullopt;
    }

    const std::vector<handlers::PrivateConversation>& Messages::groups() const noexcept { return groups_; }

    const handlers::Message* Messages::pending_message() const noexcept {
        return pending_message_ && pending_place_ == current_ ? &*pending_message_ : nullptr;
    }
    Messages::Sending Messages::sending() const noexcept { return sending_; }
    Messages::Composing Messages::composing() const noexcept { return composing_; }
    const handlers::Message& Messages::aimed() const noexcept { return aimed_; }
    const std::optional<std::string>& Messages::aimed_quote() const noexcept { return aimed_quote_; }

    const std::vector<handlers::DirectConversation>& Messages::conversations() const noexcept { return conversations_; }

    bool Messages::unread(handlers::UserId peer) const {
        const auto held = std::ranges::find(conversations_, peer, &handlers::DirectConversation::user_id);
        return held != conversations_.end() && held->last_message_id > held->last_read_id;
    }

    bool Messages::direct_unread() const {
        return std::ranges::any_of(
                   groups_,
                   [this](const auto& held) { return held.last_message_id > held.last_read_id && !muted(held.id); }) ||
               std::ranges::any_of(conversations_, [this](const handlers::DirectConversation& held) {
                   return held.last_message_id > held.last_read_id && !muted_.contains(held.user_id);
               });
    }

    bool Messages::blocked(handlers::UserId user) const { return blocked_.contains(user); }

    const std::set<handlers::UserId>& Messages::blocked_users() const noexcept { return blocked_; }

    bool Messages::muted(handlers::UserId user) const { return muted_.contains(user); }

    const std::set<handlers::UserId>& Messages::muted_users() const noexcept { return muted_; }

    bool Messages::muted(handlers::ConversationId conversation) const { return muted_groups_.contains(conversation); }

    const std::set<handlers::ConversationId>& Messages::muted_groups() const noexcept { return muted_groups_; }

    bool Messages::group_saving() const { return open_group() && group_changes_.contains(current_.group); }

    bool Messages::group_history_clearing() const { return clearing_group_.value > 0; }

    const std::map<handlers::ConversationId, std::int64_t>& Messages::cleared_groups() const noexcept {
        return cleared_groups_;
    }

    std::string Messages::file(handlers::AttachmentId attachment, bool preview) const {
        return downloads_.file(FileKey{attachment, preview});
    }

    std::optional<double> Messages::progress(handlers::AttachmentId attachment, bool preview) const {
        return downloads_.progress(FileKey{attachment, preview});
    }

    const std::vector<handlers::SavedGif>& Messages::gifs() const noexcept { return gifs_; }

    bool Messages::gifs_loaded() const noexcept { return gifs_loaded_; }

    std::string Messages::gif_file(handlers::GifId gif, bool preview) const {
        return downloads_.file(GifKey{gif, preview});
    }

    std::optional<double> Messages::gif_progress(handlers::GifId gif, bool preview) const {
        return downloads_.progress(GifKey{gif, preview});
    }

    const char* to_string(Messages::Problem problem) {
        switch (problem) {
            case Messages::Problem::HistoryFailed:
                return "history failed";
            case Messages::Problem::SendFailed:
                return "send failed";
            case Messages::Problem::TooFast:
                return "too fast";
            case Messages::Problem::Refused:
                return "refused";
            case Messages::Problem::EditFailed:
                return "edit failed";
            case Messages::Problem::DeleteFailed:
                return "delete failed";
            case Messages::Problem::UploadFailed:
                return "upload failed";
            case Messages::Problem::UploadTooLarge:
                return "upload too large";
            case Messages::Problem::UploadQuota:
                return "upload quota";
            case Messages::Problem::DownloadFailed:
                return "download failed";
            case Messages::Problem::BlockFailed:
                return "block failed";
            case Messages::Problem::ReactFailed:
                return "react failed";
            case Messages::Problem::GifFailed:
                return "gif failed";
            case Messages::Problem::BrowseFailed:
                return "browse failed";
            case Messages::Problem::PinFailed:
                return "pin failed";
            case Messages::Problem::GifsFull:
                return "gifs full";
            case Messages::Problem::GroupFailed:
                return "group failed";
            case Messages::Problem::ClearHistoryFailed:
                return "clear history failed";
        }
        LOG_ERROR() << "Messages: unknown problem " << static_cast<int>(problem);
        return "unknown";
    }

    const std::vector<handlers::Message>& Messages::results() const noexcept { return discovery_.results(); }
    const std::vector<handlers::Message>& Messages::pins() const noexcept { return discovery_.pins(); }
    Messages::History Messages::searching() const noexcept { return discovery_.searching(); }
    Messages::History Messages::loading_pins() const noexcept { return discovery_.loading_pins(); }
    bool Messages::more_results_available() const noexcept { return discovery_.more_results_available(); }
    bool Messages::more_pins_available() const noexcept { return discovery_.more_pins_available(); }
    bool Messages::in_context() const noexcept { return view_ == View::Context; }

    void Messages::search(std::string query) {
        if (!live())
            return;
        discovery_.search(std::move(query));
    }
    void Messages::more_results() {
        if (!live())
            return;
        discovery_.more_results();
    }
    void Messages::refresh_pins(bool more) {
        if (!live())
            return;
        discovery_.refresh_pins(more);
    }

    void Messages::pin(handlers::MessageId message, bool on) {
        if (!live() || restored())
            return;
        auto* shown = held(message);
        if (shown && shown->kind == handlers::MessageKind::Call)
            return;
        if (current_.kind == Place::None || message.value <= 0 || pinning_.contains(message))
            return;
        const Timeline place = current_;
        const auto serial = ++pin_serial_;
        const bool had_shown = shown != nullptr;
        const std::optional<bool> baseline_pinned = shown ? shown->pinned : std::nullopt;
        pinning_.emplace(message,
                         PendingPin{
                             .serial = serial,
                             .place = place,
                             .had_shown = had_shown,
                             .baseline_pinned = baseline_pinned,
                         });
        if (shown) {
            shown->pinned = on;
            say(listener_.conversation);
        }
        const auto answered = [this, message, on, serial, place, generation = generation_](const auto& reply) {
            const auto pending = pinning_.find(message);
            const bool current_pin = pending != pinning_.end() && pending->second.serial == serial;
            bool restore_shown = false;
            std::optional<bool> baseline_pinned;
            if (current_pin) {
                restore_shown = pending->second.had_shown;
                baseline_pinned = pending->second.baseline_pinned;
                pinning_.erase(pending);
            }
            if (!reply) {
                if (current_pin && restore_shown) {
                    const bool active_changed =
                        history_.patch_message(place, current_, message, [baseline_pinned](handlers::Message& value) {
                            if (value.pinned == baseline_pinned)
                                return false;
                            value.pinned = baseline_pinned;
                            return true;
                        });
                    if (active_changed)
                        say(listener_.conversation);
                }
                if (generation == generation_)
                    notice(Problem::PinFailed, reply.error());
                return;
            }
            if (current_pin) {
                const bool active_changed =
                    history_.patch_message(place, current_, message, [on](handlers::Message& value) {
                        if (value.pinned == std::optional(on))
                            return false;
                        value.pinned = on;
                        return true;
                    });
                if (active_changed)
                    say(listener_.conversation);
            }
            if (generation == generation_)
                refresh_pins();
        };
        if (current_.kind == Place::Channel)
            ask(&handlers::RestApi::channel_messages_pin,
                handlers::ChannelMessagesPin{.server_id = current_.server,
                                             .channel_id = current_.channel,
                                             .message_id = message,
                                             .body = {.pinned = on}},
                answered);
        else if (current_.kind == Place::Group)
            ask(&handlers::RestApi::conversation_message_pin,
                handlers::ConversationMessagePin{.conversation_id = current_.group,
                                                 .message_id = message,
                                                 .body = {.pinned = on}},
                answered);
        else
            ask(&handlers::RestApi::dm_messages_pin,
                handlers::DmMessagesPin{.user_id = current_.peer, .message_id = message, .body = {.pinned = on}},
                answered);
    }

    void Messages::typing(bool active) {
        if (ended_ || current_.kind == Place::None)
            return;
        typing_.own(active);
    }

    void Messages::send_typing(bool active) {
        if (!live())
            return;
        const auto answered = [](const auto&) {};
        if (current_.kind == Place::Channel)
            ask(&handlers::RestApi::channel_typing,
                handlers::ChannelTyping{.server_id = current_.server,
                                        .channel_id = current_.channel,
                                        .body = {.thread_root_id = thread_root(), .active = active}},
                answered);
        else if (current_.kind == Place::Direct && current_.peer != self_)
            ask(&handlers::RestApi::dm_typing,
                handlers::DmTyping{.user_id = current_.peer, .body = {.active = active}},
                answered);
        else if (current_.kind == Place::Group)
            ask(&handlers::RestApi::conversation_typing,
                handlers::ConversationTyping{.conversation_id = current_.group, .body = {.active = active}},
                answered);
    }

    void Messages::typing(const handlers::TypingFrame& frame, std::chrono::milliseconds remaining) {
        if (ended_ || frame.user_id == self_ || blocked_.contains(frame.user_id))
            return;
        const bool matches =
            current_.kind == Place::Channel
                ? frame.server_id == current_.server && frame.channel_id == current_.channel &&
                      frame.thread_root_id == thread_root()
            : current_.kind == Place::Group
                ? frame.conversation_id == current_.group
                : current_.kind == Place::Direct && frame.user_id == current_.peer && frame.recipient_id == self_;
        if (matches)
            typing_.heard(frame.user_id, frame.active, remaining);
    }

    std::vector<handlers::UserId> Messages::typists() const { return typing_.typists(); }

} // namespace driscord::messages
