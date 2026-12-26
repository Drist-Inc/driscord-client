#pragma once

namespace driscord::update {

    enum class UpdateState
    {
        Disabled,
        Idle,
        Checking,
        UpToDate,
        UpdateAvailable,
        Downloading,
        Verifying,
        Extracting,
        ReadyToApply,
        Applying,
        Error,
    };

} // namespace driscord::update
