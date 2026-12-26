#pragma once

#include "api/client.hpp"
#include "api/directory/problem.hpp"
#include "api/gen/operations.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::directory {

    enum class OwnInviteProblem
    {
        Unavailable,
        Denied,
    };

    enum class InvitePreviewProblem
    {
        Invalid,
        Expired,
        Exhausted,
        Unavailable,
    };

    [[nodiscard]] std::optional<handlers::InviteCreateOptionsLifetime> parse_invite_lifetime(std::string_view lifetime);
    [[nodiscard]] std::optional<std::optional<std::string>> normalize_invite_max_uses(std::string_view max_uses);
    [[nodiscard]] std::optional<handlers::InviteCreateOptions>
    parse_configured_invite(std::string_view lifetime,
                            std::string_view max_uses,
                            std::optional<handlers::ChannelId> target_channel,
                            std::string_view greeting = {},
                            std::string_view appearance_accent = {},
                            handlers::InviteAppearanceUpdate decorations = {});

    class Directory;

    class ServerInvites {
    public:
        ServerInvites(const ServerInvites&) = delete;
        ServerInvites& operator=(const ServerInvites&) = delete;
        ServerInvites(ServerInvites&&) = delete;
        ServerInvites& operator=(ServerInvites&&) = delete;

        void load();
        void load_own();
        void create(handlers::InviteCreateOptions options = {});
        void upload_cover(std::string_view code, std::string content, std::string content_type);
        void remove_cover(std::string_view code);
        void update_appearance(std::string_view code,
                               std::string greeting,
                               std::string accent,
                               handlers::InviteAppearanceUpdate decorations = {});
        void load_template();
        void
        update_template(std::string greeting, std::string accent, handlers::InviteAppearanceUpdate decorations = {});
        void upload_template_cover(std::string content, std::string content_type);
        void remove_template_cover();
        void remove(std::string_view code);

        [[nodiscard]] const handlers::ServerInviteCollection& own_invites() const noexcept;
        [[nodiscard]] const handlers::ServerInviteCollection& all_invites() const noexcept;
        [[nodiscard]] std::vector<handlers::ServerInvite> invites() const;
        [[nodiscard]] bool pending() const noexcept;
        [[nodiscard]] std::optional<Problem> problem() const noexcept;
        [[nodiscard]] const std::string& appearance_error() const noexcept;
        [[nodiscard]] const std::string& created_code() const noexcept;
        [[nodiscard]] std::optional<handlers::ServerInvite> own() const;
        [[nodiscard]] bool own_loading() const noexcept;
        [[nodiscard]] bool own_known() const noexcept;
        [[nodiscard]] std::optional<OwnInviteProblem> own_problem() const noexcept;
        [[nodiscard]] const handlers::InviteTemplate& invite_template() const noexcept;
        [[nodiscard]] const std::string& template_cover() const noexcept;
        [[nodiscard]] bool template_loading() const noexcept;
        [[nodiscard]] const std::optional<api::Failure>& template_failure() const noexcept;

    private:
        friend class Directory;

        ServerInvites(handlers::UserId self,
                      handlers::RestApi api,
                      std::function<std::optional<handlers::ServerId>()> selected,
                      std::function<bool(handlers::Permission)> allowed,
                      std::function<void(const handlers::User&)> offer,
                      std::function<void(handlers::ServerId)> reload,
                      std::function<void()> changed,
                      std::function<void()> template_changed,
                      std::function<void(std::string_view)> appearance_changed);

        void refresh();
        void clear();
        void reset();
        void stop();
        void rights_changed(bool could_manage);
        void end();
        enum class State
        {
            Idle,
            Loading,
            Creating,
            UploadingCover,
            UpdatingAppearance,
            Deleting,
        };

        enum class OwnState
        {
            Unloaded,
            Loading,
            Ready,
            Failed,
        };

        enum class TemplateState
        {
            Idle,
            Loading,
            Updating,
        };

        template<class Op, class Answered>
        void ask(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                 const Op& op,
                 Answered answered);
        void reset_own();
        void reset_template();
        bool reconcile(handlers::ServerId server, std::uint64_t request, std::uint64_t own_request);
        void load_template_cover(handlers::ServerId server, std::uint64_t request);
        template<class Op>
        void change_appearance(State state,
                               void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                               const Op& op);
        template<class Op>
        void change_template(handlers::ServerId server,
                             void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                             const Op& op);
        [[nodiscard]] bool owns(std::string_view code) const;
        void denied(handlers::ServerId server);

        const handlers::UserId self_;
        handlers::RestApi api_;
        const std::function<std::optional<handlers::ServerId>()> selected_;
        const std::function<bool(handlers::Permission)> allowed_;
        const std::function<void(const handlers::User&)> offer_;
        const std::function<void(handlers::ServerId)> reload_;
        const std::function<void()> changed_;
        const std::function<void()> template_changed_;
        const std::function<void(std::string_view)> appearance_changed_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        bool ended_ = false;

        State state_ = State::Idle;
        std::uint64_t asked_ = 0;
        handlers::ServerInviteCollection all_;
        std::optional<Problem> problem_;
        std::string appearance_error_;
        std::string created_code_;
        OwnState own_state_ = OwnState::Unloaded;
        std::uint64_t own_asked_ = 0;
        handlers::ServerInviteCollection own_;
        std::string deleting_code_;
        std::optional<OwnInviteProblem> own_problem_;
        TemplateState template_state_ = TemplateState::Idle;
        std::uint64_t template_asked_ = 0;
        handlers::InviteTemplate template_;
        std::string template_cover_;
        std::optional<api::Failure> template_failure_;
    };

    class InvitePreview {
    public:
        InvitePreview(handlers::RestApi api, std::function<void()> changed);

        void show(bool blank, std::optional<std::string> code);
        void clear();
        void reset();
        void stop();
        void end();

        [[nodiscard]] const std::optional<handlers::InvitePreview>& preview() const noexcept;
        [[nodiscard]] const std::string& code() const noexcept;
        [[nodiscard]] bool loading() const noexcept;
        [[nodiscard]] std::optional<InvitePreviewProblem> problem() const noexcept;

    private:
        enum class State
        {
            Idle,
            Loading,
            Ready,
            Failed,
        };

        handlers::RestApi api_;
        const std::function<void()> changed_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        bool ended_ = false;

        State state_ = State::Idle;
        std::uint64_t asked_ = 0;
        std::string code_;
        std::optional<handlers::InvitePreview> preview_;
        std::optional<InvitePreviewProblem> problem_;
    };

    class InviteCards {
    public:
        static constexpr std::size_t kInviteCardLimit = 256;

        enum class State
        {
            Loading,
            Ready,
            Invalid,
            Expired,
            Exhausted,
            Unavailable,
        };

        struct Card {
            State state = State::Loading;
            std::optional<handlers::InvitePreview> preview;
            std::chrono::steady_clock::time_point checked;
        };

        InviteCards(handlers::RestApi api, std::function<void()> changed);

        void load(std::string_view code);
        void refresh(std::string_view code);
        [[nodiscard]] std::vector<std::string> cancel_pending();
        void end();

        [[nodiscard]] const Card* card(std::string_view code) const;

    private:
        void request(std::string_view code);

        handlers::RestApi api_;
        const std::function<void()> changed_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        bool ended_ = false;
        std::uint64_t asked_ = 0;
        std::map<std::string, std::uint64_t, std::less<>> requests_;
        std::map<std::string, Card, std::less<>> cards_;
    };

} // namespace driscord::directory
