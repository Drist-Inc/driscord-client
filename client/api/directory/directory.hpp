#pragma once

#include "api/client.hpp"
#include "api/directory/invites.hpp"
#include "api/directory/problem.hpp"
#include "api/directory/rights.hpp"
#include "api/directory/user_cache.hpp"
#include "api/gen/operations.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace driscord::directory {

    class Directory {
    public:
        struct SpaceRoomLink {
            handlers::ServerId server;
            handlers::ChannelId channel;
            int room;
            int floor;
            bool operator==(const SpaceRoomLink&) const = default;
        };
        using RoleAssignment = directory::RoleAssignment;
        using Problem = directory::Problem;
        using InvitePreviewProblem = directory::InvitePreviewProblem;
        using OwnInviteProblem = directory::OwnInviteProblem;

        struct Selection {
            std::optional<handlers::ServerId> server;
            std::optional<handlers::ChannelId> channel;

            bool operator==(const Selection&) const = default;
        };

        struct Listener {
            std::function<void()> servers;
            std::function<void()> channels;
            std::function<void(bool server_changed)> selection;
            std::function<void()> users;
            std::function<void(Problem)> notice;
            std::function<void(std::optional<handlers::ServerId> server)> subscribe;
            std::function<void()> preview{};
            std::function<void()> roles{};
            std::function<void()> invites{};
            std::function<void()> channel_deletion{};
            std::function<void(handlers::ChannelId)> channel_deleted{};
            std::function<void()> invite_preview{};
            std::function<void(const std::string& name)> removed{};
            std::function<void()> discovery{};
            std::function<void()> public_joined{};
            std::function<void()> server_created{};
            std::function<void()> server_loaded{};
            std::function<void()> invite_cards{};
            std::function<void(handlers::ServerId)> invalidated{};
            std::function<void(handlers::ServerId, std::optional<handlers::ChannelId>, std::uint64_t)>
                invite_accepted{};
            std::function<void(Problem, const api::Failure&)> failed{};
            std::function<void()> invite_template{};
            std::function<void(bool saved)> server_media_template{};
            std::function<void()> voice_regions{};
            std::function<void()> channel_members{};
            std::function<void(std::uint64_t request, bool applied)> channel_overwrite_finished{};
        };

        Directory(handlers::UserId user_id, handlers::RestApi api, UserCache& users, Listener listener);
        Directory(const Directory&) = delete;
        Directory& operator=(const Directory&) = delete;

        void end();
        void pause();
        void resume();

        void load_servers();
        bool restore_servers(std::vector<handlers::ServerSummary> servers);
        bool restore_server(const handlers::Server& server);
        [[nodiscard]] bool restored() const noexcept;
        [[nodiscard]] bool confirmed(handlers::ServerId server) const noexcept;
        void listed(const std::vector<handlers::ServerSummary>& servers);
        void received(const handlers::Server& server);
        void deleted(handlers::ServerId server);

        void select_server(std::optional<handlers::ServerId> server);
        void select_channel(std::optional<handlers::ChannelId> channel);
        void preview_server(std::optional<handlers::ServerId> server);
        void load_server(handlers::ServerId server);

        void create_server(std::string_view name, std::string_view description, std::string_view username = {});
        void set_server_username(std::string_view username);
        [[nodiscard]] bool can_set_server_username(std::string_view username) const;
        [[nodiscard]] static std::string server_username(std::string_view input);
        [[nodiscard]] static bool valid_server_username(std::string_view input);
        [[nodiscard]] static bool
        valid_server_tag(std::string_view text, std::string_view icon, std::string_view color);
        [[nodiscard]] bool
        can_set_server_tag(std::string_view text, std::string_view icon, std::string_view color) const;
        void set_server_tag(std::string_view text, std::string_view icon, std::string_view color);
        void clear_server_tag();
        void search_servers(std::string_view query);
        void join_server(handlers::ServerId server);
        [[nodiscard]] const std::vector<handlers::PublicServer>& public_servers() const noexcept;
        [[nodiscard]] bool discovery_busy() const noexcept;
        [[nodiscard]] std::optional<Problem> discovery_problem() const noexcept;
        void rename_server(std::string_view name);
        void set_server_appearance_accent(std::optional<std::string> accent);
        void describe_server(std::string_view description);
        void set_system_channel(std::optional<handlers::ChannelId> channel);
        [[nodiscard]] bool can_set_afk_timeout_minutes(int minutes) const;
        void set_afk_timeout_minutes(int minutes);
        void set_server_avatar(std::string png);
        void read_server_avatar(std::function<void(const std::string&)> taken);
        void create_channel(std::string_view name, handlers::ChannelKind kind);
        void rename_channel(handlers::ChannelId channel, std::string_view name);
        void set_channel_media(handlers::ChannelId channel, const handlers::ChannelMedia& media);
        void set_channel_media_and_voice_region(handlers::ChannelId channel,
                                                std::optional<handlers::ChannelMedia> media,
                                                std::string_view voice_region);
        void load_voice_regions();
        [[nodiscard]] const std::vector<std::string>& voice_regions() const noexcept;
        [[nodiscard]] bool voice_regions_loading() const noexcept;
        [[nodiscard]] bool voice_regions_available() const noexcept;
        [[nodiscard]] std::string channel_voice_region(handlers::ChannelId channel) const;
        [[nodiscard]] bool is_ordinary_voice_channel(handlers::ChannelId channel) const;
        void set_server_media_template(const handlers::ChannelMedia& media, bool apply_to_existing);
        [[nodiscard]] std::optional<handlers::ChannelMedia> selected_server_media_template() const;
        [[nodiscard]] bool server_media_template_saving() const noexcept;
        [[nodiscard]] bool can_edit_server_media_template() const;
        [[nodiscard]] bool can_apply_server_media_template() const;
        void set_channel_appearance_accent(handlers::ChannelId channel, std::optional<std::string> accent);
        void delete_channel(handlers::ChannelId channel);
        [[nodiscard]] bool can_delete_channel(handlers::ChannelId channel) const;
        [[nodiscard]] bool channel_deleting() const noexcept;
        [[nodiscard]] std::optional<Problem> channel_delete_problem() const noexcept;
        void accept_invite(std::string_view input, std::string_view api_origin = {});
        void preview_invite(std::string_view input, std::string_view api_origin = {});
        [[nodiscard]] const std::optional<handlers::InvitePreview>& invite_preview() const noexcept;
        [[nodiscard]] const std::string& invite_preview_code() const noexcept;
        [[nodiscard]] bool invite_preview_loading() const noexcept;
        [[nodiscard]] std::optional<InvitePreviewProblem> invite_preview_problem() const noexcept;
        void load_invite_card(std::string_view code);
        [[nodiscard]] const InviteCards::Card* invite_card(std::string_view code) const;
        [[nodiscard]] ServerInvites& server_invites() & noexcept;
        [[nodiscard]] const ServerInvites& server_invites() const& noexcept;
        ServerInvites& server_invites() && = delete;
        const ServerInvites& server_invites() const&& = delete;
        void search_users(std::string_view query);
        bool cancel_user_search();
        void invite_user(handlers::UserId user, std::string_view api_origin);
        void cancel_user_invites();
        [[nodiscard]] bool user_invite_pending(handlers::UserId user) const;
        [[nodiscard]] bool user_invite_sent(handlers::UserId user) const;
        void leave_server(handlers::ServerId server);
        void delete_server(handlers::ServerId server);
        [[nodiscard]] bool can_kick_member(handlers::UserId user) const;
        void kick_member(handlers::UserId user);
        [[nodiscard]] bool member_kicking() const noexcept;
        [[nodiscard]] std::optional<Problem> kick_problem() const noexcept;

        [[nodiscard]] bool roles_supported() const;
        [[nodiscard]] bool roles_enabled() const;
        [[nodiscard]] bool is_owner() const;
        [[nodiscard]] bool has_permission(handlers::Permission permission,
                                          std::optional<handlers::ChannelId> channel = {}) const;
        [[nodiscard]] std::optional<std::vector<handlers::Permission>>
        channel_permissions(handlers::ServerId server, handlers::ChannelId channel) const;
        void refresh_permissions(handlers::ServerId server, bool retry = false);
        [[nodiscard]] bool can_manage_roles() const;
        [[nodiscard]] RoleAssignment role_assignment(handlers::UserId user, handlers::RoleId role, bool assigned) const;
        [[nodiscard]] bool can_move_role(handlers::RoleId role, int direction) const;
        [[nodiscard]] bool can_edit_role(handlers::RoleId role) const;
        [[nodiscard]] bool can_assign_role(handlers::UserId user, handlers::RoleId role, bool assigned = true) const;
        [[nodiscard]] bool can_edit_overwrite(handlers::ChannelId channel,
                                              std::optional<handlers::RoleId> role,
                                              std::optional<handlers::UserId> user) const;
        [[nodiscard]] int highest_role_position(handlers::UserId user) const;
        [[nodiscard]] bool role_pending() const noexcept;
        [[nodiscard]] bool role_reordering() const noexcept;
        [[nodiscard]] std::optional<Problem> role_problem() const noexcept;
        [[nodiscard]] const std::optional<handlers::ChannelOverwrites>& channel_overwrites() const noexcept;
        [[nodiscard]] std::optional<handlers::ChannelId> overwrite_channel() const noexcept;
        [[nodiscard]] const std::optional<std::vector<handlers::ServerMember>>& channel_members() const noexcept;
        void create_role(const handlers::ServerRoleCreate& body);
        void update_role(handlers::RoleId role, const handlers::ServerRoleUpdate& body);
        void delete_role(handlers::RoleId role);
        void move_role(handlers::RoleId role, int direction);
        [[nodiscard]] bool can_move_role_to(handlers::RoleId role, handlers::RoleId target, bool before) const;
        void move_role_to(handlers::RoleId role, handlers::RoleId target, bool before);
        void set_member_role(handlers::UserId user, handlers::RoleId role, bool assigned);
        void load_channel_overwrites(handlers::ChannelId channel);
        std::uint64_t set_channel_overwrite(handlers::ChannelId channel,
                                            handlers::RoleId role,
                                            const handlers::ChannelOverwriteUpdate& body);
        std::uint64_t set_channel_overwrite(handlers::ChannelId channel,
                                            handlers::UserId user,
                                            const handlers::ChannelOverwriteUpdate& body);
        std::uint64_t delete_channel_overwrite(handlers::ChannelId channel, handlers::RoleId role);
        std::uint64_t delete_channel_overwrite(handlers::ChannelId channel, handlers::UserId user);
        void activate_roles();
        void transfer_ownership(handlers::UserId user);

        [[nodiscard]] bool ended() const noexcept;
        [[nodiscard]] const std::vector<handlers::ServerSummary>& servers() const noexcept;
        [[nodiscard]] const handlers::Server* document() const noexcept;
        [[nodiscard]] const handlers::Server* document(handlers::ServerId server) const noexcept;
        [[nodiscard]] const std::vector<handlers::Channel>& channels() const noexcept;
        [[nodiscard]] std::optional<handlers::ServerId> preview_server() const noexcept;
        [[nodiscard]] bool preview_loading() const noexcept;
        [[nodiscard]] const std::vector<handlers::Channel>& preview_channels() const noexcept;
        [[nodiscard]] const Selection& selection() const noexcept;
        [[nodiscard]] const std::vector<handlers::User>& invitable() const noexcept;
        [[nodiscard]] bool searched() const noexcept;
        [[nodiscard]] const handlers::ServerSummary* server(handlers::ServerId id) const;
        [[nodiscard]] const handlers::ServerSummary* selected_server() const;
        [[nodiscard]] const handlers::Channel* channel(handlers::ChannelId id) const;
        [[nodiscard]] const handlers::Channel* server_channel(handlers::ServerId server,
                                                              handlers::ChannelId channel) const;
        [[nodiscard]] bool is_voice_channel(handlers::ChannelId id) const;
        [[nodiscard]] std::vector<handlers::ChannelId> voice_channel_ids() const;
        [[nodiscard]] bool can_manage_selected_server() const;

        [[nodiscard]] static bool
        can_create_server(std::string_view name, std::string_view description, std::string_view username = {});
        [[nodiscard]] bool can_rename_server(std::string_view name) const;
        [[nodiscard]] bool can_describe_server(std::string_view description) const;
        [[nodiscard]] static bool can_create_channel(std::string_view name);
        [[nodiscard]] bool can_rename_channel(handlers::ChannelId channel, std::string_view name) const;
        [[nodiscard]] static std::optional<std::string_view> invite_code(std::string_view input,
                                                                         std::string_view api_origin = {});
        [[nodiscard]] static std::string invite_link(std::string_view code, std::string_view api_origin);
        [[nodiscard]] static bool can_accept_invite(std::string_view input, std::string_view api_origin = {});
        [[nodiscard]] static std::optional<std::pair<handlers::ServerId, handlers::ChannelId>>
        channel_link(std::string_view input, std::string_view api_origin);
        [[nodiscard]] static std::optional<SpaceRoomLink> space_room_link(std::string_view input,
                                                                          std::string_view api_origin);

    private:
        enum class State
        {
            Live,
            Paused,
            Ended,
        };
        enum class DiscoveryState
        {
            Idle,
            Searching,
            Joining
        };
        enum class RoleMutationState
        {
            Idle,
            Editing,
            Reordering,
        };

        enum class UserInviteState
        {
            Creating,
            Delivering,
            Sent,
        };

        struct UserInvite {
            UserInviteState state;
            std::uint64_t request;
        };

        enum class Authority
        {
            Restored,
            Live,
        };

        enum class ServerListState
        {
            Empty,
            Restored,
            Live,
        };

        struct ChannelSnapshot {
            std::int64_t version;
            std::vector<handlers::Channel> channels;
            std::optional<handlers::Server> document;
            std::map<handlers::ChannelId, std::vector<handlers::ServerMember>> members;
            std::map<handlers::ChannelId, std::uint64_t> member_requests;
            Authority authority = Authority::Live;
        };

        struct PreviewRequest {
            std::uint64_t serial;
            std::int64_t version;
        };

        struct PendingOverwrite {
            std::uint64_t request = 0;
            handlers::ServerId server;
            handlers::ChannelId channel;
            std::uint64_t reload_serial = 0;
        };

        template<class Op, class Answered>
        void ask(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                 const Op& op,
                 Answered answered);
        template<class Op>
        std::uint64_t write_roles(void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                                  const Op& op,
                                  std::optional<handlers::ChannelId> overwrite_channel = {});
        void load_channel_overwrites(handlers::ChannelId channel, bool keep_pending_overwrite);
        [[nodiscard]] std::optional<std::uint64_t> take_pending_overwrite();
        [[nodiscard]] std::optional<std::uint64_t> reset_role_mutations();
        void notify_overwrite_finished(std::optional<std::uint64_t> request, bool applied) const;
        void notice(Problem problem, const api::Failure& failure) const;
        void notify_roles();
        void notify_channel_deletion();
        void reset_channel_deletion();
        [[nodiscard]] Rights rights() const;
        void reload_selected_server(handlers::ServerId server);
        void load_channel_members();
        void select(std::optional<handlers::ServerId> server);
        void take(const handlers::Server& server);
        void show(const handlers::Server& server,
                  bool authority_changed = false,
                  std::optional<bool> previous_invite_rights = {});
        void list(handlers::ServerSummary summary);
        void drop(handlers::ServerId server);
        void invalidate(handlers::ServerId server);
        void removed(const handlers::ServerSummary& server);
        void update_server(const handlers::ServerUpdate& body);
        void reset_server_media_template();
        void show_users(bool searched = false);

        const handlers::UserId user_id_;
        handlers::RestApi api_;
        UserCache& users_;
        const Listener listener_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        State state_ = State::Live;
        std::uint64_t requests_generation_ = 0;
        std::uint64_t selection_generation_ = 0;
        std::uint64_t server_selection_generation_ = 0;
        std::uint64_t invite_accept_asked_ = 0;
        std::uint64_t user_invites_generation_ = 0;
        std::uint64_t user_invites_asked_ = 0;
        ServerInvites invites_;
        InvitePreview invite_preview_;
        InviteCards invite_cards_;
        std::set<std::string, std::less<>> wanted_invite_cards_;
        std::optional<std::string> wanted_invite_preview_;
        std::set<handlers::ServerId> wanted_servers_;
        DiscoveryState discovery_state_ = DiscoveryState::Idle;
        std::vector<handlers::PublicServer> public_servers_;
        std::optional<Problem> discovery_problem_;
        std::uint64_t discovery_asked_ = 0;
        std::vector<handlers::ServerSummary> servers_;
        ServerListState server_list_state_ = ServerListState::Empty;
        std::set<handlers::ServerId> live_servers_;
        std::set<handlers::ServerId> invalidated_servers_;
        std::uint64_t servers_asked_ = 0;
        std::set<handlers::ServerId> departing_;
        std::optional<handlers::Server> document_;
        std::optional<handlers::ServerId> preview_server_;
        std::map<handlers::ServerId, ChannelSnapshot> channel_cache_;
        std::map<handlers::ServerId, PreviewRequest> preview_requests_;
        std::uint64_t preview_asked_ = 0;
        Selection selection_;
        std::string query_;
        std::vector<handlers::User> found_;
        std::vector<handlers::User> invitable_;
        std::map<std::pair<handlers::ServerId, handlers::UserId>, UserInvite> user_invites_;
        std::uint64_t users_asked_ = 0;
        RoleMutationState role_mutation_state_ = RoleMutationState::Idle;
        std::uint64_t role_mutation_asked_ = 0;
        std::optional<handlers::ServerId> role_mutation_server_;
        std::uint32_t overwrite_write_asked_ = 0;
        std::optional<PendingOverwrite> pending_overwrite_;
        std::optional<handlers::UserId> kicking_member_;
        std::optional<Problem> kick_problem_;
        std::uint64_t kicks_asked_ = 0;
        std::optional<Problem> role_problem_;
        std::optional<handlers::ChannelOverwrites> channel_overwrites_;
        std::optional<handlers::ChannelId> overwrite_channel_;
        std::uint64_t overwrites_asked_ = 0;
        std::uint64_t channel_members_asked_ = 0;
        std::optional<std::vector<handlers::ServerMember>> channel_members_;
        std::map<handlers::ServerId, std::int64_t> permission_requests_;
        std::map<handlers::ServerId, std::int64_t> server_loads_;
        std::map<handlers::ServerId, std::int64_t> permission_failures_;
        std::optional<handlers::ChannelId> deleting_channel_;
        std::optional<Problem> channel_delete_problem_;
        std::uint64_t channel_deletes_asked_ = 0;
        bool server_media_template_saving_ = false;
        std::uint64_t server_media_template_asked_ = 0;
        std::vector<std::string> voice_regions_;
        bool voice_regions_loaded_ = false;
        bool voice_regions_loading_ = false;
        std::uint64_t voice_regions_asked_ = 0;
    };

} // namespace driscord::directory
