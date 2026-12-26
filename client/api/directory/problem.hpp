#pragma once

namespace driscord::directory {

    enum class Problem
    {
        CreateServerFailed,
        CreateChannelFailed,
        RenameChannelFailed,
        ChannelMediaFailed,
        UpdateChannelAppearanceFailed,
        DeleteChannelFailed,
        ChannelDeleteDenied,
        ChannelDeleteRefreshFailed,
        InvalidInvite,
        ExpiredInvite,
        ExhaustedInvite,
        UsersFailed,
        NotOwner,
        SendInviteFailed,
        LeaveServerFailed,
        DeleteServerFailed,
        KickMemberFailed,
        KickDenied,
        RoleChangeFailed,
        RolesDenied,
        OverwritesFailed,
        InvitesFailed,
        CreateInviteFailed,
        DeleteInviteFailed,
        InviteAppearanceFailed,
        InviteLimitReached,
        InvitesDenied,
        AcceptInviteFailed,
        RenameServerFailed,
        ServerAvatarFailed,
        UpdateServerFailed,
        UsernameTaken,
        SearchServersFailed,
        JoinServerFailed,
        PublicServerUnavailable,
        MembershipLimit,
    };

} // namespace driscord::directory
