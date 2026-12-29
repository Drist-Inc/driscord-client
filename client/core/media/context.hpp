#pragma once

#include "media/audio/controls.hpp"
#include "media/audio/settings.hpp"
#include "media/enums.hpp"
#include "media/runtime.hpp"
#include "media/video/camera/capture.hpp"
#include "media/video/screen/sharing.hpp"

#include <functional>
#include <memory>
#include <vector>

class MediaContext final {
public:
    struct Callbacks {
        driscord::media::ScreenSharing::Callbacks sharing;
        driscord::media::AudioControls::Callbacks audio;
        driscord::media::CameraCapture::Callbacks camera;
        std::function<void()> on_video_bitrate_mode_changed;
    };
    using RenderTap = driscord::media::InjectedAudioDeviceConfig::RenderCallback;

    explicit MediaContext(Callbacks callbacks = {}, RenderTap audio_tap = {});
    ~MediaContext();

    MediaContext(const MediaContext&) = delete;
    MediaContext& operator=(const MediaContext&) = delete;

    [[nodiscard]] driscord::media::AudioControls& audio() const;
    [[nodiscard]] driscord::media::ScreenSharing& sharing() const;
    [[nodiscard]] driscord::media::CameraCapture& camera() const;
    [[nodiscard]] driscord::media::VideoBitrateMode video_bitrate_mode() const;
    void set_video_bitrate_mode(driscord::media::VideoBitrateMode mode);
    [[nodiscard]] driscord::media::ScreenEncoder screen_encoder() const;
    void set_screen_encoder(driscord::media::ScreenEncoder encoder);
    [[nodiscard]] bool screen_h264_available() const;
    [[nodiscard]] std::string video_encoder() const;
    void set_video_encoder(std::string id);
    void set_render_adapter(int64_t luid);
    void set_publishing_permissions(bool speak, bool video, bool stream);

    [[nodiscard]] driscord::media::WebRtcRuntime& runtime() const;
    void shutdown();

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};
