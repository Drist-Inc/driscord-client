#include "api/directory/rights.hpp"

#include "utils/log.hpp"

#include <algorithm>
#include <iterator>

namespace driscord::directory {

    bool owner(handlers::Role role) {
        switch (role) {
            case handlers::Role::Owner:
                return true;
            case handlers::Role::Member:
            case handlers::Role::Unknown:
                return false;
        }
        LOG_ERROR() << "Directory: unknown role " << static_cast<int>(role);
        return false;
    }

    Rights::Rights(handlers::UserId self, const handlers::Server* document, const handlers::ServerSummary* summary)
        : self_(self)
        , document_(document)
        , summary_(summary) {}

    const handlers::Channel* Rights::channel(handlers::ChannelId id) const {
        if (!document_)
            return nullptr;
        const auto it = std::ranges::find(document_->channels, id, &handlers::Channel::id);
        return it != document_->channels.end() ? &*it : nullptr;
    }

    const handlers::ServerMember* Rights::member(handlers::UserId user) const {
        if (!document_)
            return nullptr;
        const auto it = std::ranges::find_if(document_->members, [user](const auto& m) { return m.user.id == user; });
        return it != document_->members.end() ? &*it : nullptr;
    }

    bool Rights::roles_supported() const {
        return document_ && document_->owner_id && document_->roles && document_->permissions &&
               document_->authorization_mode;
    }

    bool Rights::roles_enabled() const {
        return roles_supported() && document_->authorization_mode == handlers::AuthorizationMode::Roles;
    }

    bool Rights::is_owner() const { return roles_supported() && document_->owner_id == self_; }

    bool Rights::has_permission(handlers::Permission permission, std::optional<handlers::ChannelId> id) const {
        if (permission == handlers::Permission::Unknown)
            return false;
        if (id) {
            const auto* known = channel(*id);
            if (!known)
                return false;
            if (known->permissions)
                return std::ranges::find(*known->permissions, permission) != known->permissions->end();
        }
        const auto* permissions = document_ && document_->permissions ? &*document_->permissions
                                  : summary_ && summary_->permissions ? &*summary_->permissions
                                                                      : nullptr;
        if (permissions)
            return std::ranges::find(*permissions, permission) != permissions->end();
        if (summary_ == nullptr)
            return false;
        switch (permission) {
            case handlers::Permission::ViewChannel:
            case handlers::Permission::Connect:
            case handlers::Permission::Speak:
            case handlers::Permission::Video:
            case handlers::Permission::Stream:
            case handlers::Permission::CreateInvite:
                return true;
            default:
                return owner(summary_->role);
        }
    }

    int Rights::highest_role_position(handlers::UserId user) const {
        if (!roles_supported())
            return 0;
        const auto* held = member(user);
        if (!held || !held->role_ids)
            return 0;
        int highest = 0;
        for (const auto& role : *document_->roles)
            if (std::ranges::find(*held->role_ids, role.id) != held->role_ids->end())
                highest = std::max(highest, static_cast<int>(role.position));
        return highest;
    }

    bool Rights::can_edit_role(handlers::RoleId id) const {
        if (!roles_supported() || !has_permission(handlers::Permission::ManageRoles))
            return false;
        const auto role = std::ranges::find(*document_->roles, id, &handlers::ServerRole::id);
        return role != document_->roles->end() && (is_owner() || role->position < highest_role_position(self_));
    }

    bool Rights::can_manage_roles() const {
        return roles_supported() && has_permission(handlers::Permission::ManageRoles) &&
               (is_owner() || highest_role_position(self_) > 0);
    }

    RoleAssignment Rights::role_assignment(handlers::UserId user, handlers::RoleId id, bool assigned) const {
        if (!roles_supported())
            return RoleAssignment::Unavailable;
        if (!has_permission(handlers::Permission::ManageRoles))
            return RoleAssignment::MissingPermission;
        if (!can_edit_role(id))
            return RoleAssignment::RoleHierarchy;
        const auto role = std::ranges::find(*document_->roles, id, &handlers::ServerRole::id);
        if (role->is_everyone || !member(user))
            return RoleAssignment::Unavailable;
        if (is_owner())
            return RoleAssignment::Allowed;
        if (user != self_) {
            if (document_->owner_id == user)
                return RoleAssignment::OwnerProtected;
            if (highest_role_position(user) >= highest_role_position(self_))
                return RoleAssignment::MemberHierarchy;
        }
        if (assigned && !std::ranges::all_of(role->permissions,
                                             [this](const auto permission) { return has_permission(permission); }))
            return RoleAssignment::MissingGrantPermission;
        return RoleAssignment::Allowed;
    }

    bool Rights::can_edit_overwrite(handlers::ChannelId id,
                                    std::optional<handlers::RoleId> role,
                                    std::optional<handlers::UserId> user) const {
        if (!roles_supported() || !has_permission(handlers::Permission::ManageRoles) ||
            !has_permission(handlers::Permission::ManageChannels, id) || !channel(id))
            return false;
        if (role)
            return !user && can_edit_role(*role);
        if (!user)
            return false;
        return member(*user) && (is_owner() || (*user != self_ && document_->owner_id != user &&
                                                highest_role_position(*user) < highest_role_position(self_)));
    }

    bool Rights::can_kick_member(handlers::UserId user) const {
        if (!document_ || user == self_ || document_->owner_id == user)
            return false;
        const auto* held = member(user);
        if (!held)
            return false;
        if (document_->authorization_mode != handlers::AuthorizationMode::Roles)
            return document_->owner_id ? document_->owner_id != user : !owner(held->role);
        return roles_supported() && (is_owner() || (has_permission(handlers::Permission::KickMembers) &&
                                                    highest_role_position(self_) > highest_role_position(user)));
    }

    const handlers::ServerRole* Rights::role_move_target(handlers::RoleId role, int direction) const {
        if (!can_edit_role(role) || (direction != -1 && direction != 1))
            return nullptr;
        const auto& roles = *document_->roles;
        const auto at = std::ranges::find(roles, role, &handlers::ServerRole::id);
        if (at == roles.end() || at->is_everyone)
            return nullptr;
        const handlers::ServerRole* next = nullptr;
        for (const auto& candidate : roles) {
            if (direction > 0 ? candidate.position > at->position && (!next || candidate.position < next->position)
                              : candidate.position < at->position && (!next || candidate.position > next->position))
                next = &candidate;
        }
        return next && !next->is_everyone && can_edit_role(next->id) ? next : nullptr;
    }

    std::optional<std::vector<handlers::RoleId>>
    Rights::moved_role_order(handlers::RoleId role, handlers::RoleId target, bool before) const {
        if (role == target || !can_edit_role(role))
            return {};
        auto roles = *document_->roles;
        std::ranges::sort(roles, {}, &handlers::ServerRole::position);
        const auto source = std::ranges::find(roles, role, &handlers::ServerRole::id);
        const auto destination = std::ranges::find(roles, target, &handlers::ServerRole::id);
        if (source == roles.end() || source->is_everyone || destination == roles.end())
            return {};
        const auto from = source - roles.begin();
        // The API order is ascending; "before" places the role above the target in the UI.
        auto to = destination - roles.begin() + (before ? 1 : 0);
        if (from < to)
            --to;
        if (to <= 0 || to >= std::ssize(roles) || from == to)
            return {};
        for (auto at = std::min(from, to); at <= std::max(from, to); ++at)
            if (!can_edit_role(roles[at].id))
                return {};
        const auto moving = *source;
        roles.erase(source);
        roles.insert(roles.begin() + to, moving);
        std::vector<handlers::RoleId> ids;
        for (const auto& ordered : roles) ids.push_back(ordered.id);
        return ids;
    }

} // namespace driscord::directory
