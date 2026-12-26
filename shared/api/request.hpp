#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace driscord::api {

    enum class Method
    {
        Get,
        Post,
        Put,
        Patch,
        Delete,
    };

    enum class Auth
    {
        Bearer,
        Anonymous,
    };

    struct File {
        std::string name;
        std::string bytes;
        std::string mime_type;
        std::string field_name{};
        std::string path{};

        bool operator==(const File&) const = default;
    };

    struct Request {
        Method method = Method::Get;
        std::string path;
        std::string body;
        Auth auth = Auth::Bearer;
        std::optional<File> file{};
        bool retry_safe = false;

        bool operator==(const Request&) const = default;
    };

    [[nodiscard]] std::string_view to_string(Method method);

} // namespace driscord::api
