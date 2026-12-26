#pragma once

#include "api/audio/audio_device.h"
#include "api/environment/environment.h"
#include "api/scoped_refptr.h"
#include "api/units/time_delta.h"
#include "media/media_config.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace webrtc {
    class Thread;
}

namespace driscord::media {
    class NotificationPlayer;
}

namespace driscord::media::detail {

    class NotificationPlayout final {
    public:
        NotificationPlayout(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
                            webrtc::Thread* worker_thread,
                            std::shared_ptr<NotificationPlayer> player);
        ~NotificationPlayout();
        NotificationPlayout(const NotificationPlayout&) = delete;
        NotificationPlayout& operator=(const NotificationPlayout&) = delete;
        [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule> device() const;
        [[nodiscard]] std::optional<std::string> select_device(bool recording, std::string_view id);
        [[nodiscard]] bool holding_default_output() const;
        void play(std::chrono::milliseconds duration, std::string_view output = {});

    private:
        struct Impl;
        webrtc::scoped_refptr<Impl> impl_;
    };

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    open_platform_audio_device(const webrtc::Environment& environment);

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    restartable_audio_device(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
                             std::function<webrtc::scoped_refptr<webrtc::AudioDeviceModule>()> create);

    struct StreamStartBackoff {
        webrtc::TimeDelta first = webrtc::TimeDelta::Seconds(kAudioStartRetry.count());
        webrtc::TimeDelta longest =
            webrtc::TimeDelta::Seconds(std::chrono::duration_cast<std::chrono::seconds>(kAudioStartRetryMax).count());
        webrtc::TimeDelta capture_timeout = webrtc::TimeDelta::Seconds(kAudioCaptureTimeout.count());
    };

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    guard_stream_starts(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
                        webrtc::Thread* worker_thread,
                        StreamStartBackoff backoff = {});

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    with_injected_capture(webrtc::scoped_refptr<webrtc::AudioDeviceModule> playout,
                          webrtc::scoped_refptr<webrtc::AudioDeviceModule> capture);

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    bind_audio_device_to_thread(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device, webrtc::Thread* audio_thread);

} // namespace driscord::media::detail
