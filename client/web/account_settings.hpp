#pragma once

#include "api/gen/operations.hpp"

#include <memory>
#include <optional>

namespace driscord::directory {
    class Directory;
    class UserCache;
} // namespace driscord::directory

namespace driscord::messages {
    class Messages;
}

namespace driscord::web {
    // Shares the session's user cache and block list, including people with no open DM.
    class AccountSettings {
    public:
        AccountSettings(handlers::RestApi& api,
                        handlers::UserId self,
                        directory::UserCache& users,
                        directory::Directory& directory,
                        const messages::Messages& messages);
        void show(bool visible);
        void refresh() const;
        void select_tag(std::optional<handlers::ServerId> id);
        void unlink_telegram();

    private:
        void refresh_telegram();

        handlers::RestApi& api_;
        handlers::UserId self_;
        directory::UserCache& users_;
        directory::Directory& directory_;
        const messages::Messages& messages_;
        bool visible_ = false;
        bool saving_tag_ = false;
        bool unlinking_ = false;
        unsigned telegram_request_ = 0;
        std::shared_ptr<int> alive_ = std::make_shared<int>(0);
    };
} // namespace driscord::web
