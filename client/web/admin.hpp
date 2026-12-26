#pragma once
#include <emscripten/val.h>
#include <string>
namespace handlers {
    struct Server;
    struct ServerMember;
    struct ServerRole;
} // namespace handlers
namespace driscord::directory {
    class Directory;
    class UserCache;
} // namespace driscord::directory
namespace driscord::web {
    struct MemberRoles {
        const handlers::ServerRole* top = nullptr;
        const handlers::ServerRole* hoisted = nullptr;
        const handlers::ServerRole* colored = nullptr;
        std::string color() const;
    };
    MemberRoles member_roles(const handlers::Server&, const handlers::ServerMember&);
    void write_channel_deletion(emscripten::val& data, const directory::Directory& dir);
    void write_voice_regions(emscripten::val& data, const directory::Directory& dir);
    void show_overwrites(directory::Directory&);
    void server_action(directory::Directory&,
                       const directory::UserCache&,
                       const std::string& name,
                       const std::string& payload);
} // namespace driscord::web
