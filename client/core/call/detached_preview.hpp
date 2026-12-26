#pragma once

#include "api/gen/schemas.hpp"
#include "call/media_callbacks.hpp"
#include "config.hpp"
#include "media/livekit_client.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

namespace utils {
    class DelayedWorker;
}

namespace driscord::call {
    class PreviewVideo final {
    public:
        struct Callbacks {
            std::function<void(media::VideoFrameView)> on_frame;
            std::function<void()> on_closed;
        };

        PreviewVideo(media::WebRtcRuntime& runtime, media::LiveKitPort::Factory factory, utils::DelayedWorker& worker);
        ~PreviewVideo();
        PreviewVideo(const PreviewVideo&) = delete;
        PreviewVideo& operator=(const PreviewVideo&) = delete;
        bool connect(handlers::LiveKitToken access, std::string identity, Callbacks callbacks);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    class DetachedPreview final {
    public:
        struct Callbacks {
            std::function<void(uint64_t, DetachedPreviewTarget)> on_token_needed;
            FrameCb on_frame;
            FrameRemovedCb on_frame_removed;
            PreviewDecoder decode_preview;
        };
        using MediaFactory = media::LiveKitPort::Factory;

        DetachedPreview(media::WebRtcRuntime& runtime,
                        Callbacks callbacks,
                        MediaFactory factory,
                        std::chrono::milliseconds idle_timeout = client_config::kDetachedPreviewIdleTimeout);
        ~DetachedPreview();
        DetachedPreview(const DetachedPreview&) = delete;
        DetachedPreview& operator=(const DetachedPreview&) = delete;
        void set_target(std::optional<DetachedPreviewTarget> target);
        void stop();
        void provide_token(uint64_t request, std::optional<handlers::LiveKitToken> token);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

    class DetachedPreviews final {
    public:
        using Callbacks = DetachedPreview::Callbacks;
        using MediaFactory = DetachedPreview::MediaFactory;
        DetachedPreviews(media::WebRtcRuntime& runtime,
                         Callbacks callbacks,
                         MediaFactory factory,
                         std::chrono::milliseconds idle_timeout = client_config::kDetachedPreviewIdleTimeout);
        ~DetachedPreviews();
        DetachedPreviews(const DetachedPreviews&) = delete;
        DetachedPreviews& operator=(const DetachedPreviews&) = delete;
        void set_target(uint64_t owner, std::optional<DetachedPreviewTarget> target);
        void stop(uint64_t owner);
        void provide_token(uint64_t request, std::optional<handlers::LiveKitToken> token);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace driscord::call
