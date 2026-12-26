#pragma once

#include "api/gen/operations.hpp"

#include <optional>
#include <vector>

namespace driscord::directory {

    enum class RoleAssignment
    {
        Allowed,
        Unavailable,
        MissingPermission,
        RoleHierarchy,
        OwnerProtected,
        MemberHierarchy,
        MissingGrantPermission,
    };

    [[nodiscard]] bool owner(handlers::Role role);

    // What a user may do in a server: by its document once that is loaded,
    // and until then by its summary's permissions or, before roles, by the
    // member's role. Built for the question at hand; it points into the
    // caller's state and does not outlive it.
    class Rights {
    public:
        Rights(handlers::UserId self, const handlers::Server* document, const handlers::ServerSummary* summary);

        [[nodiscard]] bool roles_supported() const;
        [[nodiscard]] bool roles_enabled() const;
        [[nodiscard]] bool is_owner() const;
        [[nodiscard]] bool has_permission(handlers::Permission permission,
                                          std::optional<handlers::ChannelId> channel = {}) const;
        [[nodiscard]] int highest_role_position(handlers::UserId user) const;
        [[nodiscard]] bool can_manage_roles() const;
        [[nodiscard]] bool can_edit_role(handlers::RoleId role) const;
        [[nodiscard]] RoleAssignment role_assignment(handlers::UserId user, handlers::RoleId role, bool assigned) const;
        [[nodiscard]] bool can_edit_overwrite(handlers::ChannelId channel,
                                              std::optional<handlers::RoleId> role,
                                              std::optional<handlers::UserId> user) const;
        [[nodiscard]] bool can_kick_member(handlers::UserId user) const;
        // The next editable role above (1) or below (-1) one, to swap it with.
        [[nodiscard]] const handlers::ServerRole* role_move_target(handlers::RoleId role, int direction) const;
        // The role order, ascending as the API takes it, with `role` moved next
        // to `target`: above it in the UI when `before`. Nothing when a role it
        // passes cannot be edited.
        [[nodiscard]] std::optional<std::vector<handlers::RoleId>>
        moved_role_order(handlers::RoleId role, handlers::RoleId target, bool before) const;

    private:
        [[nodiscard]] const handlers::Channel* channel(handlers::ChannelId id) const;
        [[nodiscard]] const handlers::ServerMember* member(handlers::UserId user) const;

        const handlers::UserId self_;
        const handlers::Server* const document_;
        const handlers::ServerSummary* const summary_;
    };

} // namespace driscord::directory
