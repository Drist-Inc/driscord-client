#pragma once
#include "api/gen/schemas.hpp"
#include "media/audio/controls.hpp"
#include "media/types.hpp"
#include "media/video/camera/capture.hpp"
#include "media/video/screen/sharing.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace driscord::call {
    struct DetachedPreviewTarget {
        handlers::ServerId server;
        handlers::ChannelId channel;
        handlers::UserId user;
        handlers::PeerId peer;
        std::string activity{};
        int64_t space_channel_id = 0;
        int space_room_id = 0;
        int space_floor = 0;
        bool operator==(const DetachedPreviewTarget&) const = default;
    };

    using FrameCb = std::function<void(driscord::media::Kind, const std::string&, const media::VideoFrameView&)>;
    using FrameRemovedCb = std::function<void(driscord::media::Kind, const std::string&)>;
    using RenderTap = std::function<void(std::span<const int16_t>, int, size_t)>;
    using PreviewDecoder = std::function<std::optional<media::BgraVideoFrameView>(std::string_view)>;
    using PreviewEncoder = std::function<std::string(const media::BgraVideoFrameView&)>;

    struct MediaCallbacks {
        FrameCb on_frame;
        FrameRemovedCb on_frame_removed;
        media::ScreenSharing::Callbacks sharing;
        media::CameraCapture::Callbacks camera;
        media::AudioControls::Callbacks audio;
        PreviewDecoder decode_preview;
        PreviewEncoder encode_snapshot;
        std::function<void(const std::string&, bool)> on_activity_preview_demand;
    };
} // namespace driscord::call
