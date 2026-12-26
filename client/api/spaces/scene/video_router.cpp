#include "api/spaces/scene/video_router.hpp"
#include <algorithm>
#include <set>

namespace driscord::spaces {
    std::map<int, std::string> VideoRouter::update(std::span<const VideoRoute> routes,
                                                   std::span<const VideoSource> sources) {
        std::map<int, std::string> next;
        std::map<int, std::pair<int, int>> owners;
        for (const auto& route : routes) {
            std::vector<std::string> available;
            for (const auto& source : sources) {
                if (source.room != route.room || (route.filter == VideoFilter::Activity && !source.activity) ||
                    (route.filter == VideoFilter::User && (source.activity || source.user != route.user)))
                    continue;
                available.push_back(source.key);
            }
            std::ranges::sort(available);
            available.erase(std::unique(available.begin(), available.end()), available.end());
            const auto owner = std::pair(route.room, route.connection);
            if (route.filter != VideoFilter::Any) {
                if (!available.empty())
                    for (int monitor : route.monitors) next[monitor] = available.front();
            } else {
                std::set<std::string> used;
                for (int monitor : route.monitors) {
                    const auto old = assignments_.find(monitor);
                    if (old != assignments_.end() && owners_.contains(monitor) && owners_.at(monitor) == owner &&
                        std::ranges::find(available, old->second) != available.end() && used.insert(old->second).second)
                        next[monitor] = old->second;
                }
                for (int monitor : route.monitors) {
                    if (next.contains(monitor))
                        continue;
                    const auto free =
                        std::ranges::find_if(available, [&](const auto& key) { return !used.contains(key); });
                    if (free == available.end())
                        break;
                    next[monitor] = *free;
                    used.insert(*free);
                }
            }
            for (int monitor : route.monitors) owners[monitor] = owner;
        }
        assignments_ = next;
        owners_ = std::move(owners);
        return next;
    }
} // namespace driscord::spaces
