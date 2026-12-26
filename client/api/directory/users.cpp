#include "api/directory/users.hpp"

namespace driscord::directory {

    const handlers::User& newest_profile(const handlers::User& user, const handlers::User* cached) {
        return cached && cached->id == user.id && cached->version >= user.version ? *cached : user;
    }

    std::string display_label(std::string_view display_name, std::string_view username, std::string_view fallback) {
        if (!display_name.empty()) {
            return std::string(display_name);
        }
        return std::string(username.empty() ? fallback : username);
    }

    std::string avatar_url(std::string_view api_base, std::string_view avatar) {
        const std::string_view path = api::trimmed(avatar);
        if (path.empty()) {
            return {};
        }
        if (path.find("://") != std::string_view::npos) {
            return std::string(path);
        }
        std::string url(api_base);
        if (!url.empty() && url.back() == '/' && path.front() == '/') {
            url.pop_back();
        }
        url += path;
        return url;
    }

    std::string masked_email(std::string_view email) {
        const std::size_t sign = email.find('@');
        if (sign == 0 || sign == std::string_view::npos) {
            return std::string(email);
        }
        return std::string(api::length(email.substr(0, sign)), '*') + std::string(email.substr(sign));
    }

} // namespace driscord::directory
