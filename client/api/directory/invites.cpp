#include "api/directory/invites.hpp"

#include "api/text.hpp"
#include "api/validation.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace driscord::directory {

    namespace {

        InvitePreviewProblem preview_problem(const api::Failure& failure) {
            if (failure.code == "invite_expired")
                return InvitePreviewProblem::Expired;
            if (failure.code == "invite_exhausted")
                return InvitePreviewProblem::Exhausted;
            if (failure.code == "invite_invalid" || failure.fault == api::Fault::NotFound)
                return InvitePreviewProblem::Invalid;
            return InvitePreviewProblem::Unavailable;
        }

        InviteCards::State card_problem(const api::Failure& failure) {
            const auto problem = preview_problem(failure);
            switch (problem) {
                case InvitePreviewProblem::Invalid:
                    return InviteCards::State::Invalid;
                case InvitePreviewProblem::Expired:
                    return InviteCards::State::Expired;
                case InvitePreviewProblem::Exhausted:
                    return InviteCards::State::Exhausted;
                case InvitePreviewProblem::Unavailable:
                    return InviteCards::State::Unavailable;
            }
            LOG_ERROR() << "Directory: unknown invite preview problem " << static_cast<int>(problem);
            return InviteCards::State::Unavailable;
        }

        handlers::InviteAppearanceUpdate
        appearance_update(std::string greeting, std::string accent, handlers::InviteAppearanceUpdate body) {
            body.greeting = api::trimmed(greeting).empty() ? api::Nullable<std::string>{}
                                                           : api::Nullable<std::string>{std::move(greeting)};
            body.appearance_accent =
                accent.empty() ? api::Nullable<std::string>{} : api::Nullable<std::string>{std::move(accent)};
            return body;
        }

    } // namespace

    ServerInvites::ServerInvites(handlers::UserId self,
                                 handlers::RestApi api,
                                 std::function<std::optional<handlers::ServerId>()> selected,
                                 std::function<bool(handlers::Permission)> allowed,
                                 std::function<void(const handlers::User&)> offer,
                                 std::function<void(handlers::ServerId)> reload,
                                 std::function<void()> changed,
                                 std::function<void()> template_changed,
                                 std::function<void(std::string_view)> appearance_changed)
        : self_(self)
        , api_(api)
        , selected_(std::move(selected))
        , allowed_(std::move(allowed))
        , offer_(std::move(offer))
        , reload_(std::move(reload))
        , changed_(std::move(changed))
        , template_changed_(std::move(template_changed))
        , appearance_changed_(std::move(appearance_changed)) {}

    template<class Op, class Answered>
    void ServerInvites::ask(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                            const Op& op,
                            Answered answered) {
        if (ended_)
            return;
        (api_.*
         method)(op,
                 [this, alive = std::weak_ptr(alive_), answered = std::move(answered)](const api::Answer<Op>& reply) {
                     if (alive.expired() || ended_)
                         return;
                     if (!reply && api::unreadable(reply.error().fault))
                         LOG_WARNING() << "Directory: unreadable reply: " << api::to_string(reply.error().fault);
                     answered(reply);
                 },
                 {});
    }

    void ServerInvites::clear() {
        ++asked_;
        state_ = State::Idle;
        all_ = {};
        deleting_code_.clear();
        created_code_.clear();
        reset_own();
        ++template_asked_;
        template_state_ = TemplateState::Idle;
        template_ = {};
        template_cover_.clear();
        template_failure_.reset();
        problem_.reset();
        appearance_error_.clear();
    }

    void ServerInvites::reset() {
        clear();
        template_changed_();
        changed_();
    }

    void ServerInvites::stop() {
        ended_ = true;
        clear();
    }

    void ServerInvites::end() {
        if (ended_)
            return;
        stop();
        template_changed_();
        changed_();
    }

    void ServerInvites::reset_own() {
        ++own_asked_;
        own_state_ = OwnState::Unloaded;
        own_ = {};
        own_problem_.reset();
    }

    void ServerInvites::reset_template() {
        ++template_asked_;
        template_state_ = TemplateState::Idle;
        template_ = {};
        template_cover_.clear();
        template_failure_.reset();
        template_changed_();
    }

    bool ServerInvites::owns(std::string_view code) const {
        return std::ranges::any_of(own_.items, [this, code](const auto& invite) {
            return invite.code == code && invite.creator_id == self_;
        });
    }

    void ServerInvites::denied(handlers::ServerId server) {
        all_ = {};
        reload_(server);
    }

    void ServerInvites::rights_changed(bool could_manage) {
        bool changed = false;
        if (could_manage && !allowed_(handlers::Permission::ManageInvites)) {
            reset_template();
            all_ = {};
            if (state_ == State::Loading || state_ == State::UploadingCover || state_ == State::UpdatingAppearance ||
                (state_ == State::Deleting && !owns(deleting_code_))) {
                ++asked_;
                state_ = State::Idle;
            }
            changed = true;
        }
        if (state_ == State::Creating && !allowed_(handlers::Permission::CreateInvite)) {
            ++asked_;
            state_ = State::Idle;
            created_code_.clear();
            problem_.reset();
            changed = true;
        }
        if (changed)
            changed_();
    }

    void ServerInvites::load_own() {
        const auto selected = selected_();
        if (ended_ || own_loading() || !selected)
            return;
        const auto server = *selected;
        const auto request = ++own_asked_;
        own_state_ = OwnState::Loading;
        own_problem_.reset();
        changed_();
        if (ended_ || request != own_asked_ || selected_() != server)
            return;
        ask(&handlers::RestApi::servers_invites_own_detailed,
            handlers::ServersInvitesOwnDetailed{.server_id = server},
            [this, server, request](const api::Answer<handlers::ServersInvitesOwnDetailed>& reply) {
                if (request != own_asked_ || selected_() != server)
                    return;
                if (reply) {
                    own_ = *reply;
                    own_state_ = OwnState::Ready;
                    if (!created_code_.empty() && !owns(created_code_))
                        created_code_.clear();
                    for (const auto& invite : reply->items) {
                        if (invite.creator) {
                            offer_(*invite.creator);
                            if (ended_ || request != own_asked_ || selected_() != server)
                                return;
                        }
                    }
                } else {
                    own_state_ = OwnState::Failed;
                    own_problem_ = reply.error().fault == api::Fault::Forbidden ? OwnInviteProblem::Denied
                                                                                : OwnInviteProblem::Unavailable;
                    if (reply.error().fault == api::Fault::Forbidden) {
                        own_ = {};
                        created_code_.clear();
                        reload_(server);
                    }
                }
                changed_();
            });
    }

    void ServerInvites::load() {
        const auto selected = selected_();
        if (ended_ || pending() || !selected || !allowed_(handlers::Permission::ManageInvites))
            return;
        const auto server = *selected;
        const auto request = ++asked_;
        state_ = State::Loading;
        changed_();
        if (ended_ || request != asked_ || selected_() != server)
            return;
        if (!allowed_(handlers::Permission::ManageInvites))
            return rights_changed(true);
        ask(&handlers::RestApi::servers_invites_list_detailed,
            handlers::ServersInvitesListDetailed{.server_id = server},
            [this, server, request](const api::Answer<handlers::ServersInvitesListDetailed>& reply) {
                if (request != asked_ || selected_() != server)
                    return;
                if (!allowed_(handlers::Permission::ManageInvites))
                    return rights_changed(true);
                state_ = State::Idle;
                if (reply) {
                    all_ = *reply;
                    if (problem_ == Problem::InvitesFailed)
                        problem_.reset();
                    for (const auto& invite : reply->items) {
                        if (invite.creator) {
                            offer_(*invite.creator);
                            if (ended_ || request != asked_ || selected_() != server)
                                return;
                        }
                    }
                } else {
                    // Reconciling history cannot settle a create whose reply was lost.
                    if (problem_ != Problem::CreateInviteFailed)
                        problem_ = reply.error().fault == api::Fault::Forbidden ? Problem::InvitesDenied
                                                                                : Problem::InvitesFailed;
                    if (reply.error().fault == api::Fault::Forbidden)
                        denied(server);
                }
                changed_();
            });
    }

    void ServerInvites::refresh() {
        if (ended_ || !selected_())
            return;
        if (state_ == State::Loading) {
            ++asked_;
            state_ = State::Idle;
        }
        // Invalidate pre-mutation reads, including an own request still in flight.
        ++own_asked_;
        own_state_ = OwnState::Unloaded;
        load_own();
        load();
    }

    bool ServerInvites::reconcile(handlers::ServerId server, std::uint64_t request, std::uint64_t own_request) {
        if (ended_ || selected_() != server)
            return false;
        const bool reconcile_own = own_asked_ == own_request;
        const bool reconcile_all = request == asked_;
        if (!reconcile_own && !reconcile_all)
            return false;
        if (reconcile_own)
            load_own();
        if (ended_ || selected_() != server)
            return false;
        if (reconcile_all && request == asked_)
            load();
        return !ended_ && selected_() == server;
    }

    void ServerInvites::create(handlers::InviteCreateOptions options) {
        const auto selected = selected_();
        if (ended_ || pending() || own_loading() || !selected || !allowed_(handlers::Permission::CreateInvite))
            return;
        const auto server = *selected;
        const auto request = ++asked_;
        state_ = State::Creating;
        problem_.reset();
        created_code_.clear();
        changed_();
        if (ended_ || request != asked_ || selected_() != server)
            return;
        if (!allowed_(handlers::Permission::CreateInvite))
            return rights_changed(false);
        ask(&handlers::RestApi::servers_invites_create_configured,
            handlers::ServersInvitesCreateConfigured{.server_id = server, .body = std::move(options)},
            [this, server, request](const api::Answer<handlers::ServersInvitesCreateConfigured>& reply) {
                if (request != asked_ || selected_() != server)
                    return;
                if (!allowed_(handlers::Permission::CreateInvite))
                    return rights_changed(false);
                state_ = State::Idle;
                if (reply) {
                    const auto own_request = ++own_asked_;
                    own_state_ = OwnState::Unloaded;
                    created_code_ = reply->code;
                    std::erase_if(own_.items, [code = reply->code](const auto& invite) { return invite.code == code; });
                    own_.items.insert(own_.items.begin(), *reply);
                    if (allowed_(handlers::Permission::ManageInvites)) {
                        std::erase_if(all_.items,
                                      [code = reply->code](const auto& invite) { return invite.code == code; });
                        all_.items.insert(all_.items.begin(), *reply);
                    }
                    if (reply->creator)
                        offer_(*reply->creator);
                    if (!reconcile(server, request, own_request))
                        return;
                    changed_();
                    return;
                } else {
                    switch (reply.error().fault) {
                        case api::Fault::Forbidden:
                            problem_ = Problem::InvitesDenied;
                            denied(server);
                            break;
                        case api::Fault::Conflict:
                            problem_ = Problem::InviteLimitReached;
                            break;
                        case api::Fault::Offline:
                        case api::Fault::Unauthorized:
                        case api::Fault::NotFound:
                        case api::Fault::Refused:
                        case api::Fault::ServerFailed:
                        case api::Fault::NotJson:
                        case api::Fault::Malformed:
                            problem_ = Problem::CreateInviteFailed;
                            break;
                    }
                }
                // A failed POST may already have committed. Refresh history but never
                // replay it or use any loaded code as evidence of this create.
                refresh();
                if (!ended_ && selected_() == server)
                    changed_();
            });
    }

    void ServerInvites::upload_cover(std::string_view code, std::string content, std::string content_type) {
        code = api::trimmed(code);
        const auto selected = selected_();
        if (ended_ || (pending() && state_ != State::Loading) || !selected ||
            !allowed_(handlers::Permission::ManageInvites) || !api::valid_invite_code(code) || content.empty())
            return;
        const auto server = *selected;
        change_appearance(
            State::UploadingCover,
            &handlers::RestApi::servers_invites_upload_cover,
            handlers::ServersInvitesUploadCover{
                .server_id = server,
                .code = std::string(code),
                .file = {.name = "cover", .bytes = std::move(content), .mime_type = std::move(content_type)},
            });
    }

    void ServerInvites::remove_cover(std::string_view code) {
        code = api::trimmed(code);
        const auto selected = selected_();
        if (ended_ || pending() || !selected || !allowed_(handlers::Permission::ManageInvites) ||
            !api::valid_invite_code(code))
            return;
        const auto server = *selected;
        change_appearance(State::UploadingCover,
                          &handlers::RestApi::servers_invites_delete_cover,
                          handlers::ServersInvitesDeleteCover{.server_id = server, .code = std::string(code)});
    }

    void ServerInvites::update_appearance(std::string_view code,
                                          std::string greeting,
                                          std::string accent,
                                          handlers::InviteAppearanceUpdate decorations) {
        code = api::trimmed(code);
        const auto selected = selected_();
        if (ended_ || pending() || !selected || !allowed_(handlers::Permission::ManageInvites) ||
            !api::valid_invite_code(code))
            return;
        const auto server = *selected;
        change_appearance(State::UpdatingAppearance,
                          &handlers::RestApi::servers_invites_update_appearance,
                          handlers::ServersInvitesUpdateAppearance{
                              .server_id = server,
                              .code = std::string(code),
                              .body = appearance_update(std::move(greeting), std::move(accent), std::move(decorations)),
                          });
    }

    template<class Op>
    void ServerInvites::change_appearance(State state,
                                          void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                                          const Op& op) {
        const auto request = ++asked_;
        state_ = state;
        problem_.reset();
        appearance_error_.clear();
        changed_();
        if (ended_ || request != asked_ || selected_() != op.server_id)
            return;
        if (!allowed_(handlers::Permission::ManageInvites))
            return rights_changed(true);
        ask(method, op, [this, server = op.server_id, request, code = op.code](const api::Answer<Op>& reply) {
            if (request != asked_ || selected_() != server)
                return;
            state_ = State::Idle;
            if (reply) {
                const auto own_request = ++own_asked_;
                own_state_ = OwnState::Unloaded;
                appearance_changed_(code);
                if (!reconcile(server, request, own_request))
                    return;
            } else {
                problem_ = reply.error().fault == api::Fault::Forbidden ? Problem::InvitesDenied
                                                                        : Problem::InviteAppearanceFailed;
                appearance_error_ = reply.error().message;
            }
            changed_();
        });
    }

    void ServerInvites::load_template() {
        const auto selected = selected_();
        if (ended_ || template_loading() || !selected || !allowed_(handlers::Permission::ManageInvites))
            return;

        const auto server = *selected;
        const auto request = ++template_asked_;
        template_state_ = TemplateState::Loading;
        template_failure_.reset();
        template_changed_();
        if (ended_ || request != template_asked_ || selected_() != server)
            return;
        if (!allowed_(handlers::Permission::ManageInvites))
            return rights_changed(true);
        ask(&handlers::RestApi::servers_invites_get_template,
            handlers::ServersInvitesGetTemplate{.server_id = server},
            [this, server, request](const api::Answer<handlers::ServersInvitesGetTemplate>& reply) {
                if (request != template_asked_ || selected_() != server)
                    return;
                if (reply) {
                    if (reply->cover_revision != template_.cover_revision)
                        template_cover_.clear();
                    template_ = *reply;
                    if (template_.cover_revision && template_cover_.empty()) {
                        load_template_cover(server, request);
                        return;
                    }
                } else {
                    template_failure_ = reply.error();
                }
                template_state_ = TemplateState::Idle;
                template_changed_();
            });
    }

    void ServerInvites::load_template_cover(handlers::ServerId server, std::uint64_t request) {
        ask(&handlers::RestApi::servers_invites_get_template_cover,
            handlers::ServersInvitesGetTemplateCover{.server_id = server},
            [this, server, request](const api::Answer<handlers::ServersInvitesGetTemplateCover>& reply) {
                if (request != template_asked_ || selected_() != server)
                    return;
                if (reply)
                    template_cover_ = reply->bytes;
                else
                    template_failure_ = reply.error();
                template_state_ = TemplateState::Idle;
                template_changed_();
            });
    }

    template<class Op>
    void ServerInvites::change_template(handlers::ServerId server,
                                        void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                                        const Op& op) {
        const auto request = ++template_asked_;
        template_state_ = TemplateState::Updating;
        template_failure_.reset();
        template_changed_();
        if (ended_ || request != template_asked_ || selected_() != server)
            return;
        if (!allowed_(handlers::Permission::ManageInvites))
            return rights_changed(true);
        ask(method, op, [this, server, request](const api::Answer<Op>& reply) {
            if (request != template_asked_ || selected_() != server)
                return;
            template_state_ = TemplateState::Idle;
            if (!reply) {
                template_failure_ = reply.error();
                template_changed_();
                return;
            }

            std::set<std::string, std::less<>> codes;
            for (const auto& invite : all_.items) codes.insert(invite.code);
            for (const auto& invite : own_.items) codes.insert(invite.code);
            for (const auto& code : codes) {
                appearance_changed_(code);
                if (ended_ || request != template_asked_ || selected_() != server)
                    return;
            }
            load_template();
        });
    }

    void ServerInvites::update_template(std::string greeting,
                                        std::string accent,
                                        handlers::InviteAppearanceUpdate decorations) {
        const auto server = selected_();
        if (ended_ || template_loading() || !server || !allowed_(handlers::Permission::ManageInvites))
            return;
        change_template(*server,
                        &handlers::RestApi::servers_invites_update_template,
                        handlers::ServersInvitesUpdateTemplate{
                            .server_id = *server,
                            .body = appearance_update(std::move(greeting), std::move(accent), std::move(decorations)),
                        });
    }

    void ServerInvites::upload_template_cover(std::string content, std::string content_type) {
        const auto server = selected_();
        if (ended_ || template_loading() || !server || !allowed_(handlers::Permission::ManageInvites) ||
            content.empty())
            return;
        change_template(
            *server,
            &handlers::RestApi::servers_invites_upload_template_cover,
            handlers::ServersInvitesUploadTemplateCover{
                .server_id = *server,
                .file = {.name = "cover", .bytes = std::move(content), .mime_type = std::move(content_type)},
            });
    }

    void ServerInvites::remove_template_cover() {
        const auto server = selected_();
        if (ended_ || template_loading() || !server || !allowed_(handlers::Permission::ManageInvites))
            return;
        change_template(*server,
                        &handlers::RestApi::servers_invites_delete_template_cover,
                        handlers::ServersInvitesDeleteTemplateCover{.server_id = *server});
    }

    void ServerInvites::remove(std::string_view code) {
        const std::string target(api::trimmed(code));
        const auto selected = selected_();
        if (ended_ || pending() || !selected || !api::valid_invite_code(target) ||
            (!allowed_(handlers::Permission::ManageInvites) && !owns(target)))
            return;
        const auto server = *selected;
        const auto request = ++asked_;
        state_ = State::Deleting;
        deleting_code_ = target;
        problem_.reset();
        changed_();
        if (ended_ || request != asked_ || selected_() != server)
            return;
        if (!allowed_(handlers::Permission::ManageInvites) && !owns(target)) {
            ++asked_;
            state_ = State::Idle;
            deleting_code_.clear();
            changed_();
            return;
        }
        ask(&handlers::RestApi::servers_invites_delete,
            handlers::ServersInvitesDelete{.server_id = server, .code = target},
            [this, server, request, code = target](const api::Answer<handlers::ServersInvitesDelete>& reply) {
                if (request != asked_ || selected_() != server)
                    return;
                state_ = State::Idle;
                deleting_code_.clear();
                if (reply || reply.error().fault == api::Fault::NotFound) {
                    // Invalidate pre-mutation own-history reads before external callbacks.
                    const auto own_request = ++own_asked_;
                    own_state_ = OwnState::Unloaded;
                    std::erase_if(own_.items, [&code](const auto& invite) { return invite.code == code; });
                    std::erase_if(all_.items, [&code](const auto& invite) { return invite.code == code; });
                    if (created_code_ == code)
                        created_code_.clear();
                    appearance_changed_(code);
                    if (!reconcile(server, request, own_request))
                        return;
                } else {
                    problem_ = reply.error().fault == api::Fault::Forbidden ? Problem::InvitesDenied
                                                                            : Problem::DeleteInviteFailed;
                    if (reply.error().fault == api::Fault::Forbidden)
                        denied(server);
                }
                changed_();
            });
    }

    const handlers::ServerInviteCollection& ServerInvites::own_invites() const noexcept { return own_; }
    const handlers::ServerInviteCollection& ServerInvites::all_invites() const noexcept { return all_; }
    std::vector<handlers::ServerInvite> ServerInvites::invites() const {
        std::vector<handlers::ServerInvite> result;
        result.reserve(all_.items.size());
        for (const auto& item : all_.items)
            result.push_back({.code = item.code,
                              .creator_id = item.creator_id,
                              .created_at = item.created_at,
                              .creator = item.creator});
        return result;
    }
    bool ServerInvites::pending() const noexcept { return state_ != State::Idle; }
    std::optional<Problem> ServerInvites::problem() const noexcept { return problem_; }
    const std::string& ServerInvites::appearance_error() const noexcept { return appearance_error_; }
    const std::string& ServerInvites::created_code() const noexcept { return created_code_; }
    std::optional<handlers::ServerInvite> ServerInvites::own() const {
        if (own_.items.empty())
            return {};
        const auto& item = own_.items.front();
        return handlers::ServerInvite{.code = item.code,
                                      .creator_id = item.creator_id,
                                      .created_at = item.created_at,
                                      .creator = item.creator};
    }
    bool ServerInvites::own_loading() const noexcept { return own_state_ == OwnState::Loading; }
    bool ServerInvites::own_known() const noexcept { return own_state_ == OwnState::Ready; }
    std::optional<OwnInviteProblem> ServerInvites::own_problem() const noexcept { return own_problem_; }
    const handlers::InviteTemplate& ServerInvites::invite_template() const noexcept { return template_; }
    const std::string& ServerInvites::template_cover() const noexcept { return template_cover_; }
    bool ServerInvites::template_loading() const noexcept { return template_state_ != TemplateState::Idle; }
    const std::optional<api::Failure>& ServerInvites::template_failure() const noexcept { return template_failure_; }

    InvitePreview::InvitePreview(handlers::RestApi api, std::function<void()> changed)
        : api_(api)
        , changed_(std::move(changed)) {}

    void InvitePreview::show(bool blank, std::optional<std::string> code) {
        if (ended_)
            return;
        if (code && *code == code_ && (state_ == State::Loading || state_ == State::Ready))
            return;
        const auto before = asked_;
        reset();
        if (ended_ || asked_ != before + 1)
            return;
        if (blank)
            return;
        if (!code) {
            state_ = State::Failed;
            problem_ = InvitePreviewProblem::Invalid;
            changed_();
            return;
        }
        const auto request = asked_;
        code_ = std::move(*code);
        state_ = State::Loading;
        changed_();
        if (ended_ || request != asked_)
            return;
        api_.invites_preview(
            handlers::InvitesPreview{.code = code_},
            [this, alive = std::weak_ptr(alive_), request](const api::Answer<handlers::InvitesPreview>& reply) {
                if (alive.expired() || ended_ || request != asked_)
                    return;
                if (!reply && api::unreadable(reply.error().fault))
                    LOG_WARNING() << "Directory: unreadable reply: " << api::to_string(reply.error().fault);
                if (reply) {
                    preview_ = *reply;
                    state_ = State::Ready;
                } else {
                    state_ = State::Failed;
                    problem_ = preview_problem(reply.error());
                }
                changed_();
            },
            {});
    }

    void InvitePreview::clear() {
        ++asked_;
        state_ = State::Idle;
        code_.clear();
        preview_.reset();
        problem_.reset();
    }

    void InvitePreview::reset() {
        clear();
        changed_();
    }

    void InvitePreview::stop() {
        ended_ = true;
        clear();
    }

    void InvitePreview::end() {
        if (ended_)
            return;
        stop();
        changed_();
    }

    const std::optional<handlers::InvitePreview>& InvitePreview::preview() const noexcept { return preview_; }
    const std::string& InvitePreview::code() const noexcept { return code_; }
    bool InvitePreview::loading() const noexcept { return state_ == State::Loading; }
    std::optional<InvitePreviewProblem> InvitePreview::problem() const noexcept { return problem_; }

    InviteCards::InviteCards(handlers::RestApi api, std::function<void()> changed)
        : api_(api)
        , changed_(std::move(changed)) {}

    void InviteCards::load(std::string_view code) {
        if (ended_ || !api::valid_invite_code(code))
            return;
        using namespace std::chrono_literals;
        if (const auto held = cards_.find(code); held != cards_.end()) {
            switch (held->second.state) {
                case State::Ready:
                    if (std::chrono::steady_clock::now() - held->second.checked < 60s)
                        return;
                    break;
                case State::Loading:
                case State::Invalid:
                case State::Expired:
                case State::Exhausted:
                    return;
                case State::Unavailable:
                    break;
            }
        }
        if (!requests_.contains(code))
            request(code);
    }

    void InviteCards::refresh(std::string_view code) {
        if (!ended_ && cards_.contains(code))
            request(code);
    }

    void InviteCards::request(std::string_view code) {
        if (!cards_.contains(code) && cards_.size() >= kInviteCardLimit) {
            std::erase_if(cards_, [this](const auto& item) { return !requests_.contains(item.first); });
            if (cards_.size() >= kInviteCardLimit)
                return;
        }
        const auto key = std::string(code);
        auto [entry, inserted] = cards_.try_emplace(key);
        const bool show_loading = inserted || entry->second.state == State::Unavailable;
        if (show_loading)
            entry->second = {};
        const auto request = ++asked_;
        requests_.insert_or_assign(key, request);
        if (show_loading)
            changed_();
        if (ended_)
            return;
        if (const auto pending = requests_.find(key); pending == requests_.end() || pending->second != request)
            return;
        api_.invites_preview(handlers::InvitesPreview{.code = key},
                             [this, alive = std::weak_ptr(alive_), code = key, request](
                                 const api::Answer<handlers::InvitesPreview>& reply) {
                                 if (alive.expired() || ended_)
                                     return;
                                 const auto pending = requests_.find(code);
                                 if (pending == requests_.end() || pending->second != request)
                                     return;
                                 requests_.erase(pending);
                                 if (!reply && api::unreadable(reply.error().fault))
                                     LOG_WARNING()
                                         << "Directory: unreadable reply: " << api::to_string(reply.error().fault);
                                 auto& card = cards_[code];
                                 const auto checked = std::chrono::steady_clock::now();
                                 if (reply) {
                                     card = Card{.state = State::Ready, .preview = *reply, .checked = checked};
                                 } else {
                                     const auto failed = card_problem(reply.error());
                                     if (failed == State::Unavailable && card.state == State::Ready) {
                                         card.checked = checked;
                                         return;
                                     }
                                     card = Card{.state = failed, .preview = std::nullopt, .checked = checked};
                                 }
                                 changed_();
                             },
                             {});
    }

    std::vector<std::string> InviteCards::cancel_pending() {
        std::vector<std::string> cancelled;
        cancelled.reserve(requests_.size());
        for (const auto& [code, request] : requests_) {
            cancelled.push_back(code);
            if (const auto card = cards_.find(code); card != cards_.end()) {
                if (card->second.state == State::Loading)
                    cards_.erase(card);
                else if (card->second.state == State::Ready)
                    card->second.checked = {};
            }
        }
        requests_.clear();
        ++asked_;
        return cancelled;
    }

    void InviteCards::end() {
        ended_ = true;
        requests_.clear();
        cards_.clear();
    }

    const InviteCards::Card* InviteCards::card(std::string_view code) const {
        const auto held = cards_.find(code);
        return held != cards_.end() ? &held->second : nullptr;
    }

    std::optional<handlers::InviteCreateOptionsLifetime> parse_invite_lifetime(std::string_view lifetime) {
        const auto parsed = api::from_string<handlers::InviteCreateOptionsLifetime>(lifetime);
        if (!parsed || *parsed == handlers::InviteCreateOptionsLifetime::Unknown)
            return std::nullopt;
        return parsed;
    }

    std::optional<std::optional<std::string>> normalize_invite_max_uses(std::string_view max_uses) {
        if (max_uses.empty())
            return std::optional<std::string>{std::nullopt};
        if (!std::ranges::all_of(max_uses, [](char ch) { return ch >= '0' && ch <= '9'; }))
            return std::nullopt;
        const auto first_nonzero = max_uses.find_first_not_of('0');
        if (first_nonzero == std::string_view::npos)
            return std::nullopt;
        return std::optional<std::string>{std::string(max_uses.substr(first_nonzero))};
    }

    std::optional<handlers::InviteCreateOptions>
    parse_configured_invite(std::string_view lifetime,
                            std::string_view max_uses,
                            std::optional<handlers::ChannelId> target_channel,
                            std::string_view greeting,
                            std::string_view appearance_accent,
                            handlers::InviteAppearanceUpdate decorations) {
        const auto parsed_lifetime = parse_invite_lifetime(lifetime);
        const auto normalized_uses = normalize_invite_max_uses(max_uses);
        if (!parsed_lifetime || !normalized_uses)
            return std::nullopt;
        if (target_channel && target_channel->value <= 0)
            return std::nullopt;

        handlers::InviteCreateOptions options;
        options.lifetime = *parsed_lifetime;
        if (*normalized_uses)
            options.max_uses = api::Nullable<std::string>{**normalized_uses};
        if (target_channel)
            options.target_channel_id = api::Nullable<handlers::ChannelId>{*target_channel};
        if (!greeting.empty())
            options.greeting = std::string(greeting);
        if (!appearance_accent.empty()) {
            std::string accent(appearance_accent);
            std::ranges::transform(accent, accent.begin(), [](char ch) {
                return ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - 'a' + 'A') : ch;
            });
            options.appearance_accent = std::move(accent);
        }
        options.appearance_effect = std::move(decorations.appearance_effect);
        options.appearance_frame = std::move(decorations.appearance_frame);
        options.appearance_font = std::move(decorations.appearance_font);
        return options;
    }

} // namespace driscord::directory
