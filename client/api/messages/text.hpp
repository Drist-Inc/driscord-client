#pragma once

#include "api/gen/schemas.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::messages {

    enum class NotificationMode
    {
        All,
        Mentions,
        None,
    };

    [[nodiscard]] bool notify(NotificationMode mode, bool mentioned);
    [[nodiscard]] bool mentioned(std::string_view text,
                                 handlers::UserId self,
                                 std::span<const handlers::User> users,
                                 std::span<const handlers::ServerRole> roles = {},
                                 std::span<const handlers::RoleId> self_roles = {});
    // The source users and roles must outlive the batch.
    class HtmlMentions {
    public:
        HtmlMentions(std::span<const handlers::User> users, std::span<const handlers::ServerRole> roles);
        [[nodiscard]] std::string to_html(std::string_view text) const;

    private:
        struct Entry {
            std::string_view name;
            const handlers::User* user = nullptr;
            const handlers::ServerRole* role = nullptr;
        };
        std::span<const handlers::ServerRole> roles_;
        std::vector<Entry> names_;
        std::size_t longest_ = 0;
    };

    [[nodiscard]] std::string to_html(std::string_view text,
                                      std::span<const handlers::User> users = {},
                                      std::span<const handlers::ServerRole> roles = {});
    [[nodiscard]] std::string to_plain(std::string_view text, std::span<const handlers::ServerRole> roles = {});
    [[nodiscard]] std::optional<std::size_t> mention_start(std::string_view before_cursor);

    [[nodiscard]] std::string_view emoji_graphic(std::string_view emoji);

    [[nodiscard]] std::size_t length(std::string_view text);

    [[nodiscard]] long long remaining(std::string_view text);

    [[nodiscard]] bool sendable(std::string_view text, std::size_t attachments);

    [[nodiscard]] std::optional<std::string> link_host(std::string_view url);

} // namespace driscord::messages
