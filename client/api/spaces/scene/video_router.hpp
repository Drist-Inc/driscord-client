#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace driscord::spaces {
    enum class VideoFilter
    {
        Any,
        Activity,
        User
    };
    struct VideoRoute {
        int room;
        int connection;
        VideoFilter filter;
        std::int64_t user;
        std::vector<int> monitors;
    };
    struct VideoSource {
        int room;
        std::string key;
        std::int64_t user = 0;
        bool activity = false;
    };
    class VideoRouter {
    public:
        std::map<int, std::string> update(std::span<const VideoRoute> routes, std::span<const VideoSource> sources);

    private:
        std::map<int, std::string> assignments_;
        std::map<int, std::pair<int, int>> owners_;
    };
} // namespace driscord::spaces
