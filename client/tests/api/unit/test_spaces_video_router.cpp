#include "api/spaces/scene/video_router.hpp"
#include <cstdlib>
#include <iostream>

using namespace driscord::spaces;
int main() {
    const auto check = [](bool condition) {
        if (!condition) {
            std::cerr << "Video routing failed\n";
            std::exit(1);
        }
    };
    VideoRouter router;
    std::vector<VideoRoute> routes{{1, 1, VideoFilter::Any, 0, {10, 11, 12}}};
    std::vector<VideoSource> sources{{1, "u:alice", 1}, {1, "u:bob", 2}};
    auto first = router.update(routes, sources);
    check(first.size() == 2 && !first.contains(12));
    sources.insert(sources.begin(), {1, "activity:1", 0, true});
    auto more = router.update(routes, sources);
    check(more.at(10) == first.at(10) && more.at(11) == first.at(11) && more.at(12) == "activity:1");
    sources.erase(sources.begin() + 1);
    auto less = router.update(routes, sources);
    check(less.size() == 2 && less.at(11) == more.at(11) && less.at(12) == more.at(12));
    routes = {{1, 2, VideoFilter::Activity, 0, {10, 11}}, {1, 3, VideoFilter::User, 2, {12, 13}}};
    auto mirrors = router.update(routes, sources);
    check(mirrors.at(10) == "activity:1" && mirrors.at(11) == "activity:1" && mirrors.at(12) == "u:bob" &&
          mirrors.at(13) == "u:bob");
    check(router.update({}, {}).empty());
}
