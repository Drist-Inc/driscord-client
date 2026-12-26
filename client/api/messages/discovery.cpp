#include "api/messages/discovery.hpp"

#include "api/text.hpp"
#include "config.hpp"

#include <algorithm>
#include <functional>
#include <utility>

namespace driscord::messages {

    namespace {
        bool stale_call_update(const handlers::Message& incoming, const handlers::Message& held) {
            return incoming.id == held.id && incoming.call && held.call && incoming.call->id == held.call->id &&
                   incoming.call->version < held.call->version;
        }
    } // namespace

    void newest_first(std::vector<handlers::Message>& messages) {
        std::ranges::sort(messages, std::greater{}, &handlers::Message::id);
        const auto repeated = std::ranges::unique(messages, {}, &handlers::Message::id);
        messages.erase(repeated.begin(), repeated.end());
    }

    Discovery::Discovery(Browse browse, std::function<void()> changed, std::function<void(const api::Failure&)> failed)
        : browse_(std::move(browse))
        , changed_(std::move(changed))
        , failed_(std::move(failed)) {}

    void Discovery::search(std::string query) {
        query_ = api::trimmed(query);
        search_ = {};
        search_.request = ++asked_;
        if (!query_.empty())
            browse(false, false);
        changed_();
    }

    void Discovery::more_results() {
        if (search_.more && search_.state != History::Loading)
            browse(false, true);
    }

    void Discovery::refresh_pins(bool more) {
        if (more && (!pins_.more || pins_.state == History::Loading))
            return;
        browse(true, more);
    }

    void Discovery::browse(bool pins, bool more) {
        auto& listed = pins ? pins_ : search_;
        handlers::MessageBrowse body;
        body.limit = message_config::kPage;
        if (pins)
            body.pinned = true;
        else
            body.query = query_;
        if (more && !listed.messages.empty())
            body.before = listed.messages.back().id;
        const auto request = ++asked_;
        const bool asked =
            browse_(body, [this, pins, more, request](const std::expected<handlers::MessagePage, api::Failure>& page) {
                answered(pins, more, request, page);
            });
        if (!asked)
            return;
        listed.state = History::Loading;
        listed.request = request;
        listed.updates.clear();
        changed_();
    }

    void Discovery::answered(bool pins,
                             bool more,
                             std::uint64_t request,
                             const std::expected<handlers::MessagePage, api::Failure>& page) {
        auto& listed = pins ? pins_ : search_;
        if (request != listed.request)
            return;
        listed.state = page ? History::Idle : History::Failed;
        if (page) {
            if (!more)
                listed.messages.clear();
            listed.messages.insert(listed.messages.end(), page->messages.begin(), page->messages.end());
            for (const auto& [id, update] : listed.updates) {
                const auto at = std::ranges::find(listed.messages, id, &handlers::Message::id);
                if (at != listed.messages.end()) {
                    if (update && stale_call_update(*update, *at))
                        continue;
                    if (!update || (pins && !update->pinned.value_or(false)))
                        listed.messages.erase(at);
                    else {
                        const bool read = at->read.value_or(false);
                        *at = *update;
                        if (read)
                            at->read = true;
                    }
                } else if (pins && update && update->pinned.value_or(false) &&
                           (!page->has_more || listed.messages.empty() || id > listed.messages.back().id))
                    listed.messages.push_back(*update);
            }
            newest_first(listed.messages);
            listed.more = page->has_more;
        } else
            failed_(page.error());
        listed.updates.clear();
        changed_();
    }

    void Discovery::note(Listed& listed, handlers::MessageId id, const std::optional<handlers::Message>& update) {
        if (listed.state != History::Loading)
            return;
        if (update) {
            const auto held = std::ranges::find(listed.messages, id, &handlers::Message::id);
            if (held != listed.messages.end() && stale_call_update(*update, *held))
                return;
            const auto pending = listed.updates.find(id);
            if (pending != listed.updates.end() && pending->second && stale_call_update(*update, *pending->second))
                return;
        }
        auto value = update;
        if (value) {
            const auto pending = listed.updates.find(id);
            if (pending != listed.updates.end() && pending->second && pending->second->read.value_or(false))
                value->read = true;
        }
        listed.updates.insert_or_assign(id, std::move(value));
    }

    void Discovery::read(const std::function<void(handlers::Message&)>& update) {
        bool changed = false;
        for (auto* listed : {&search_, &pins_}) {
            for (auto& message : listed->messages) {
                const auto before = message.read;
                update(message);
                changed = changed || message.read != before;
            }
            for (auto& [id, message] : listed->updates)
                if (message)
                    update(*message);
        }
        if (changed)
            changed_();
    }

    void Discovery::received(const handlers::Message& message) {
        note(pins_, message.id, message);
        note(search_, message.id, message);
        auto at = std::ranges::find(pins_.messages, message.id, &handlers::Message::id);
        const bool was_pinned = at != pins_.messages.end();
        const bool pinned = message.pinned.value_or(false);
        const bool current = !was_pinned || !stale_call_update(message, *at);
        if (current && pinned) {
            if (was_pinned)
                *at = message;
            else if (!pins_.more || pins_.messages.empty() || message.id > pins_.messages.back().id)
                pins_.messages.push_back(message);
            newest_first(pins_.messages);
        } else if (current && was_pinned)
            pins_.messages.erase(at);
        if (current && (was_pinned || pinned))
            changed_();
        if (message.call) {
            const auto result = std::ranges::find(search_.messages, message.id, &handlers::Message::id);
            if (result != search_.messages.end() && !stale_call_update(message, *result) && *result != message) {
                *result = message;
                changed_();
            }
        }
        // Search membership may change after an edit; a fresh query reconciles it.
        if (!query_.empty() && message.edited_at)
            search(query_);
    }

    void Discovery::deleted(handlers::MessageId message) {
        note(pins_, message, std::nullopt);
        note(search_, message, std::nullopt);
        std::erase_if(pins_.messages, [message](const auto& held) { return held.id == message; });
        std::erase_if(search_.messages, [message](const auto& held) { return held.id == message; });
        changed_();
    }

    void Discovery::reset() {
        search_ = {};
        pins_ = {};
        query_.clear();
    }

    const std::vector<handlers::Message>& Discovery::results() const noexcept { return search_.messages; }
    const std::vector<handlers::Message>& Discovery::pins() const noexcept { return pins_.messages; }
    History Discovery::searching() const noexcept { return search_.state; }
    History Discovery::loading_pins() const noexcept { return pins_.state; }
    bool Discovery::more_results_available() const noexcept { return search_.more; }
    bool Discovery::more_pins_available() const noexcept { return pins_.more; }

} // namespace driscord::messages
