#pragma once

#include "config.hpp"
#include "media/enums.hpp"

#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace driscord::media {

    enum class VideoCodec;
    [[nodiscard]] VideoCodec screen_publication_codec(ScreenEncoder encoder, VideoCodec native_codec);
    struct ScreenCodecSupport {
        bool av1;
        bool hybrid_tile;
        bool h264;

        [[nodiscard]] static ScreenCodecSupport from_server(const std::set<std::string>& codecs);
        [[nodiscard]] std::optional<VideoCodec> select(VideoCodec preferred) const;
        [[nodiscard]] std::optional<VideoCodec> fallback_for(VideoCodec primary) const;
    };

    struct ScreenMode {
        int width;
        int height;
        double refresh_hz;

        [[nodiscard]] bool fits(int required_width, int required_height) const;
    };

    [[nodiscard]] std::vector<stream_defaults::ScreenResolution>
    fitting_screen_resolutions(std::span<const ScreenMode> screens);
    [[nodiscard]] std::span<const int>
    screen_frame_rates(int width, int height, std::span<const ScreenMode> screens = {});
    [[nodiscard]] int normalized_screen_fps(int width, int height, int fps);

    class SharingState final {
    public:
        enum class State
        {
            Off,
            Live,
            Paused,
        };

        enum class Outgoing
        {
            Off,
            Screen,
            ScreenWithAudio,
        };

        void start(bool audio, bool capture_paused);

        [[nodiscard]] bool stop();

        [[nodiscard]] bool follow_capture(bool paused);

        [[nodiscard]] bool active() const;

        [[nodiscard]] bool paused() const;

        [[nodiscard]] Outgoing outgoing() const;

        [[nodiscard]] State state() const;

    private:
        enum class Phase
        {
            Off,
            Screen,
            PausedScreen,
            ScreenWithAudio,
            PausedScreenWithAudio,
        };
        Phase phase_ = Phase::Off;
    };

} // namespace driscord::media
