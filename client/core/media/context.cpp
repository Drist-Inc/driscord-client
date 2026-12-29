#include "media/context.hpp"
#include "utils/log.hpp"

#include <atomic>

namespace {
    namespace media = driscord::media;
    media::WebRtcRuntimeConfig runtime_config(MediaContext::RenderTap tap) {
        media::WebRtcRuntimeConfig config;
        config.microphone_gate = true;
        config.audio_routing = media::WebRtcRuntimeConfig::AudioRouting::Tracks;
        if (tap) {
            config.injected_audio_device = media::InjectedAudioDeviceConfig{.on_rendered_audio = std::move(tap)};
        }
        return config;
    }
} // namespace

struct MediaContext::Impl {
    Impl(Callbacks callbacks, RenderTap tap);
    std::atomic<bool> video_allowed{true};
    std::atomic<bool> stream_allowed{true};
    media::WebRtcRuntime runtime;
    media::AudioControls audio;
    media::ScreenSharing sharing;
    media::CameraCapture camera;
    std::atomic<media::VideoBitrateMode> video_bitrate_mode{media::kDefaultVideoBitrateMode};
    const std::function<void()> on_video_bitrate_mode_changed;
};

MediaContext::Impl::Impl(Callbacks callbacks, RenderTap tap)
    : runtime(runtime_config(std::move(tap)))
    , audio(runtime, std::move(callbacks.audio))
    , sharing(runtime,
              [this, cb = std::move(callbacks.sharing)]() mutable {
                  cb.ready = [this, ready = std::move(cb.ready)] { return stream_allowed.load() && ready && ready(); };
                  return std::move(cb);
              }())
    , camera([this, cb = std::move(callbacks.camera)]() mutable {
        cb.ready = [this, ready = std::move(cb.ready)] { return video_allowed.load() && ready && ready(); };
        return std::move(cb);
    }())
    , on_video_bitrate_mode_changed(std::move(callbacks.on_video_bitrate_mode_changed)) {}

MediaContext::MediaContext(Callbacks callbacks, RenderTap tap)
    : impl_(std::make_unique<Impl>(std::move(callbacks), std::move(tap))) {}
MediaContext::~MediaContext() { shutdown(); }
void MediaContext::shutdown() {
    impl_->audio.shutdown();
    impl_->sharing.shutdown();
    impl_->camera.shutdown();
}
media::AudioControls& MediaContext::audio() const { return impl_->audio; }
media::ScreenSharing& MediaContext::sharing() const { return impl_->sharing; }
media::CameraCapture& MediaContext::camera() const { return impl_->camera; }
media::VideoBitrateMode MediaContext::video_bitrate_mode() const { return impl_->video_bitrate_mode.load(); }
void MediaContext::set_video_bitrate_mode(media::VideoBitrateMode mode) {
    switch (mode) {
        case media::VideoBitrateMode::Adaptive:
        case media::VideoBitrateMode::Static:
            if (impl_->video_bitrate_mode.exchange(mode) != mode && impl_->on_video_bitrate_mode_changed)
                impl_->on_video_bitrate_mode_changed();
            return;
    }
    LOG_ERROR() << "Video bitrate: unknown mode " << static_cast<int>(mode);
}
media::ScreenEncoder MediaContext::screen_encoder() const { return impl_->sharing.encoder(); }
void MediaContext::set_screen_encoder(media::ScreenEncoder encoder) { impl_->sharing.set_encoder(encoder); }
bool MediaContext::screen_h264_available() const { return impl_->runtime.screen_h264_available(); }
std::string MediaContext::video_encoder() const { return impl_->runtime.video_encoder(); }
void MediaContext::set_video_encoder(std::string id) { impl_->runtime.set_video_encoder(std::move(id)); }
void MediaContext::set_render_adapter(int64_t luid) { impl_->runtime.set_render_adapter(luid); }
void MediaContext::set_publishing_permissions(bool speak, bool video, bool stream) {
    impl_->video_allowed.store(video);
    impl_->stream_allowed.store(stream);
    impl_->audio.set_publishing_allowed(speak);
    if (!video)
        impl_->camera.request_stop();
    if (!stream)
        impl_->sharing.request_stop();
}
media::WebRtcRuntime& MediaContext::runtime() const { return impl_->runtime; }
