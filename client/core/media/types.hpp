#pragma once

#include "utils/log.hpp"

#include <hwvideo/types.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace driscord::media {

    struct VideoEncoderInfo {
        std::string id;
        std::string name;
        bool available = true;
        std::string unavailable_reason;
    };

    enum class Kind
    {
        Unknown,
        Voice,
        Screen,
        Camera
    };

    enum class VideoCodec
    {
        Av1,
        H264,
        HybridTile
    };

    inline constexpr std::string_view kDefaultAudioDeviceId = "default";
    inline constexpr std::string_view kDefaultAudioDeviceName = "System default";

    struct AudioDeviceInfo {
        std::string id;
        std::string name;
        bool available = true;

        bool operator==(const AudioDeviceInfo&) const = default;
    };

    enum class MediaConnectionState
    {
        New,
        Connecting,
        Connected,
        Disconnected,
        Failed,
        Closed,
    };

    [[nodiscard]] constexpr const char* to_string(MediaConnectionState state) {
        switch (state) {
            case MediaConnectionState::New:
                return "new";
            case MediaConnectionState::Connecting:
                return "connecting";
            case MediaConnectionState::Connected:
                return "connected";
            case MediaConnectionState::Disconnected:
                return "disconnected";
            case MediaConnectionState::Failed:
                return "failed";
            case MediaConnectionState::Closed:
                return "closed";
        }
        LOG_ERROR() << "to_string: no media connection state " << static_cast<int>(state);
        return "unknown";
    }

    struct DecodedAudioFrameView {
        std::span<const int16_t> samples;
        int sample_rate_hz = 0;
        size_t channels = 0;
        size_t frames = 0;
    };

    using ::hwvideo::DecodedVideoFormat;
    using ::hwvideo::DecodedVideoFrameView;
    using ::hwvideo::GpuFrame;
    using ::hwvideo::GpuFrameBackend;
    using ::hwvideo::GpuVideoFrameView;
    using ::hwvideo::read_back;
    using ::hwvideo::VideoColor;

    struct BgraVideoFrameView {
        const uint8_t* data = nullptr;
        int stride = 0;
        int width = 0;
        int height = 0;
        int64_t timestamp_us = 0;
        std::shared_ptr<const void> keep_alive;
    };

    using VideoFrameView = std::variant<DecodedVideoFrameView, BgraVideoFrameView, GpuVideoFrameView>;

} // namespace driscord::media
