#include "api/calls/calls.hpp"
#include <algorithm>
#include <utility>

namespace driscord::calls {
    namespace {
        bool participating(const handlers::PrivateCall& call, handlers::UserId user) {
            return call.state != handlers::PrivateCallState::Ended &&
                   std::ranges::find(call.participant_ids, user) != call.participant_ids.end();
        }
    } // namespace

    Calls::Calls(handlers::UserId self, handlers::RestApi api, Listener listener)
        : self_(self)
        , api_(std::move(api))
        , listener_(std::move(listener)) {}
    Calls::~Calls() = default;

    void Calls::changed() {
        if (listener_.changed)
            listener_.changed();
    }

    void Calls::fail(Problem problem) {
        if (listener_.failed)
            listener_.failed(problem);
    }

    template<class Op>
    void Calls::request(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                        const Op& op,
                        Problem problem) {
        const auto alive = std::weak_ptr(alive_);
        stage_ = Stage::Requesting;
        requested_conversation_ = op.conversation_id;
        const auto serial = ++request_;
        changed();
        if (alive.expired() || stage_ != Stage::Requesting || serial != request_)
            return;
        (api_.*method)(op,
                       [this, alive, serial, problem](const api::Answer<Op>& result) {
                           if (alive.expired())
                               return;
                           if (serial != request_ || stage_ == Stage::Ended) {
                               if (result && active_ != result->id) {
                                   if (requested_conversation_ == result->conversation_id)
                                       abandoned_ = *result;
                                   else
                                       depart(*result);
                               }
                               return;
                           }
                           stage_ = Stage::Open;
                           requested_conversation_.reset();
                           if (auto abandoned = std::exchange(abandoned_, std::nullopt);
                               abandoned && (!result || abandoned->id != result->id))
                               depart(*abandoned);
                           if (!result) {
                               changed();
                               fail(problem);
                               return;
                           }
                           update(*result);
                           if (alive.expired())
                               return;
                           if (serial != request_ || stage_ == Stage::Ended) {
                               if (active_ != result->id) {
                                   if (requested_conversation_ == result->conversation_id)
                                       abandoned_ = *result;
                                   else
                                       depart(*result);
                               }
                               return;
                           }
                           const auto found = calls_.find(result->id);
                           if (found == calls_.end()) {
                               depart(*result);
                               changed();
                               return;
                           }
                           const auto newest = found->second;
                           if (participating(newest, self_)) {
                               active_ = newest.id;
                               stage_ = Stage::Calling;
                               if (listener_.join)
                                   listener_.join(newest);
                           }
                           if (!alive.expired())
                               changed();
                       },
                       {});
    }

    void Calls::start(handlers::ConversationId conversation) {
        if (stage_ == Stage::Ended || pending())
            return;
        if (const auto current = active(); current && current->conversation_id == conversation)
            return;
        const auto alive = std::weak_ptr(alive_);
        const auto expected = request_ + 1;
        leave();
        if (alive.expired() || stage_ == Stage::Ended || request_ != expected || pending() ||
            forbidden_.contains(conversation))
            return;
        request(&handlers::RestApi::conversation_call_start,
                handlers::ConversationCallStart{conversation},
                Problem::Start);
    }

    void Calls::start_direct(handlers::UserId peer) {
        if (stage_ == Stage::Ended || pending() || peer.value <= 0 || peer == self_)
            return;
        const auto alive = std::weak_ptr(alive_);
        stage_ = Stage::Resolving;
        requested_conversation_.reset();
        const auto serial = ++request_;
        changed();
        if (alive.expired() || stage_ != Stage::Resolving || serial != request_)
            return;
        api_.conversations_create({.body = {.user_ids = {peer}}}, [this, alive, serial](const auto& result) {
            if (alive.expired() || stage_ == Stage::Ended || serial != request_ || stage_ != Stage::Resolving)
                return;
            if (!result) {
                stage_ = active_ ? Stage::Calling : Stage::Open;
                changed();
                fail(Problem::Start);
                return;
            }
            if (const auto current = active(); current && current->conversation_id == result->id) {
                stage_ = Stage::Calling;
                changed();
                if (listener_.show_existing_call)
                    listener_.show_existing_call();
                return;
            }
            stage_ = Stage::Open;
            start(result->id);
        });
    }

    void Calls::invite(handlers::UserId user, bool group_conversation) {
        const auto current = active();
        if (stage_ == Stage::Ended || !current || user.value <= 0 || user == self_)
            return;

        const auto call = current->id;
        if (group_conversation) {
            api_.conversation_members_add({current->conversation_id, {.user_ids = {user}}},
                                          [this, alive = std::weak_ptr(alive_), call](const auto& result) {
                                              if (alive.expired() || stage_ == Stage::Ended || active_ != call)
                                                  return;
                                              if (result) {
                                                  if (listener_.conversation_updated)
                                                      listener_.conversation_updated(*result);
                                              } else {
                                                  fail(Problem::Invite);
                                              }
                                          });
            return;
        }

        auto users = current->participant_ids;
        users.insert(users.end(), current->ringing_user_ids.begin(), current->ringing_user_ids.end());
        users.push_back(user);
        std::erase(users, self_);
        std::ranges::sort(users);
        users.erase(std::unique(users.begin(), users.end()), users.end());
        const auto serial = ++conference_request_;
        api_.conversations_create({.body = {.user_ids = std::move(users)}},
                                  [this, alive = std::weak_ptr(alive_), serial, call](const auto& result) {
                                      if (alive.expired() || stage_ == Stage::Ended || serial != conference_request_ ||
                                          active_ != call)
                                          return;
                                      if (!result) {
                                          fail(Problem::Conference);
                                          return;
                                      }
                                      if (listener_.conference_created)
                                          listener_.conference_created(*result);
                                      if (stage_ != Stage::Ended && serial == conference_request_ && active_ == call)
                                          start(result->id);
                                  });
    }

    void Calls::accept(handlers::PrivateCallId id) {
        if (stage_ == Stage::Ended || pending() || active_ == id)
            return;
        const auto found = calls_.find(id);
        if (found == calls_.end() || found->second.state == handlers::PrivateCallState::Ended)
            return;
        const auto conversation = found->second.conversation_id;
        const auto alive = std::weak_ptr(alive_);
        const auto expected = request_ + 1;
        leave();
        if (alive.expired() || stage_ == Stage::Ended || request_ != expected || pending())
            return;
        const auto refreshed = calls_.find(id);
        if (refreshed == calls_.end() || refreshed->second.state == handlers::PrivateCallState::Ended ||
            refreshed->second.conversation_id != conversation)
            return;
        request(&handlers::RestApi::conversation_call_accept,
                handlers::ConversationCallAccept{conversation, id},
                Problem::Call);
    }

    void Calls::decline(handlers::PrivateCallId id) {
        if (stage_ == Stage::Ended)
            return;
        const auto found = calls_.find(id);
        if (found == calls_.end())
            return;
        api_.conversation_call_decline({found->second.conversation_id, id},
                                       [this, alive = std::weak_ptr(alive_)](const auto& result) {
                                           if (!alive.expired() && stage_ != Stage::Ended) {
                                               if (result)
                                                   update(*result);
                                               else
                                                   fail(Problem::Call);
                                           }
                                       });
    }

    void Calls::depart(const handlers::PrivateCall& call) {
        api_.conversation_call_leave({call.conversation_id, call.id},
                                     [this, alive = std::weak_ptr(alive_)](const auto& result) {
                                         if (!alive.expired() && stage_ != Stage::Ended && result)
                                             update(*result);
                                     });
    }

    void Calls::leave() {
        if (stage_ == Stage::Ended)
            return;
        ++request_;
        ++conference_request_;
        requested_conversation_.reset();
        const auto current = active();
        const auto abandoned = std::exchange(abandoned_, std::nullopt);
        active_.reset();
        stage_ = Stage::Open;
        if (current) {
            if (listener_.leave)
                listener_.leave();
            depart(*current);
        }
        if (abandoned && (!current || abandoned->id != current->id))
            depart(*abandoned);
        changed();
    }

    void Calls::update(const handlers::PrivateCall& call) {
        if (stage_ == Stage::Ended || forbidden_.contains(call.conversation_id))
            return;
        auto found = calls_.find(call.id);
        if (found != calls_.end() && found->second.version >= call.version)
            return;
        calls_.insert_or_assign(call.id, call);
        if (active_ == call.id && !participating(call, self_)) {
            active_.reset();
            if (stage_ != Stage::Resolving)
                stage_ = Stage::Open;
            if (listener_.leave)
                listener_.leave();
        }
        changed();
    }

    void Calls::replace(const std::vector<handlers::PrivateCall>& calls) {
        if (stage_ == Stage::Ended)
            return;
        // An HTTP mutation can finish after the ready snapshot was captured.
        if (const auto current = active();
            current && std::ranges::none_of(calls, [&current](const auto& call) { return call.id == current->id; })) {
            api_.conversation_call_get(
                {current->conversation_id},
                [this, alive = std::weak_ptr(alive_), current = *current, serial = request_](const auto& result) {
                    if (alive.expired() || stage_ == Stage::Ended || active_ != current.id || serial != request_)
                        return;
                    const auto found = calls_.find(current.id);
                    if (found == calls_.end() || found->second.version != current.version)
                        return;
                    if (result && result->id == current.id) {
                        update(*result);
                        return;
                    }
                    if (!result && result.error().fault != api::Fault::Forbidden &&
                        result.error().fault != api::Fault::NotFound)
                        return;
                    active_.reset();
                    stage_ = Stage::Open;
                    calls_.erase(current.id);
                    if (listener_.leave)
                        listener_.leave();
                    changed();
                });
        }
        std::erase_if(calls_, [this, &calls](const auto& entry) {
            return active_ != entry.first && entry.second.state != handlers::PrivateCallState::Ended &&
                   std::ranges::none_of(calls, [&entry](const auto& call) { return call.id == entry.first; });
        });
        for (const auto& call : calls) update(call);
        changed();
    }

    void Calls::end() {
        leave();
        stage_ = Stage::Ended;
        ++request_;
        calls_.clear();
    }

    void Calls::forget(handlers::ConversationId conversation) {
        forbidden_.insert(conversation);
        if (const auto current = active(); current && current->conversation_id == conversation)
            leave();
        std::erase_if(calls_,
                      [conversation](const auto& entry) { return entry.second.conversation_id == conversation; });
        changed();
    }

    void Calls::allow(handlers::ConversationId conversation) { forbidden_.erase(conversation); }

    std::vector<handlers::PrivateCall> Calls::available() const {
        std::vector<handlers::PrivateCall> result;
        for (const auto& [id, call] : calls_)
            if (call.state != handlers::PrivateCallState::Ended)
                result.push_back(call);
        return result;
    }
    std::optional<handlers::PrivateCall> Calls::active() const {
        if (active_)
            return calls_.at(*active_);
        return std::nullopt;
    }
    bool Calls::pending() const { return stage_ == Stage::Resolving || stage_ == Stage::Requesting; }
} // namespace driscord::calls
