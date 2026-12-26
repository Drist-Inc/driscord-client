#pragma once

#include "call/enums.hpp"
#include "call/state.hpp"
#include "call/viewport.hpp"
#include "media/livekit_client.hpp"
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace driscord::call {
    class AdaptiveStream {
    public:
        explicit AdaptiveStream(std::function<void(livekit::UpdateTrackSettings)> send);
        void tracks(std::vector<media::LiveKitTrack> tracks);
        void viewport(TileViewport viewport);
        void focus(const Focus& focus);
        void speaking(const std::vector<std::string>& keys);
        void clear();

    private:
        struct ViewportKey {
            std::string key;
            TileKind kind;
            auto operator<=>(const ViewportKey&) const = default;
        };
        struct TrackSettingValues {
            unsigned priority = 0;
            unsigned width = 0;
            unsigned height = 0;
            bool disabled = false;
            bool is_video = false;
            bool operator==(const TrackSettingValues&) const = default;
        };
        void update_track(size_t index);
        void update_view_target(const ViewportKey& target);
        std::function<void(livekit::UpdateTrackSettings)> send_;
        std::vector<media::LiveKitTrack> tracks_;
        std::vector<std::string> track_keys_;
        std::map<ViewportKey, std::vector<size_t>> video_tracks_by_view_;
        std::map<std::string, std::vector<size_t>> camera_tracks_by_key_;
        std::map<std::string, std::vector<size_t>> screen_tracks_by_key_;
        std::map<uint64_t, TileViewport> views_;
        std::map<ViewportKey, std::set<uint64_t>> views_by_target_;
        std::map<std::string, TrackSettingValues> sent_;
        std::set<std::string> speakers_;
        std::string pinned_screen_;
    };
} // namespace driscord::call
