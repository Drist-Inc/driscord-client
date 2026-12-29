#pragma once

namespace driscord::media {

    enum class MicrophoneTestState
    {
        Off,
        Starting,
        On,
        Failed,
    };

    enum class VideoBitrateMode
    {
        Adaptive,
        Static,
    };

    inline constexpr auto kDefaultVideoBitrateMode = VideoBitrateMode::Static;

    enum class ScreenEncoder
    {
        Automatic,
        H264,
        HybridTile,
        Av1,
    };

    inline constexpr auto kDefaultScreenEncoder = ScreenEncoder::Automatic;

    enum class BenchPhase
    {
        Pattern,
        Video,
        Finished,
    };

    enum class VideoEncodingMode
    {
        Software,
        Nvenc,
        WindowsH264,
        Vaapi,
        VideoToolbox,
    };

} // namespace driscord::media

namespace driscord::media::camera {

    enum class State
    {
        Off,
        Previewing,
        Sending,
        Failed,
    };

} // namespace driscord::media::camera
