#pragma once

#include <cstdint>
#include <string>

namespace driscord::media {

    struct CallProxy {
        enum class Type
        {
            Socks5,
            Http,
            System,
            Link
        };

        Type type = Type::Socks5;
        std::string host;
        std::uint16_t port = 0;
        std::string username;
        std::string password;
        std::string link{};
        bool all_traffic = false;
        bool operator==(const CallProxy&) const = default;
    };

} // namespace driscord::media
