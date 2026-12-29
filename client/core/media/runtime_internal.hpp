#pragma once

#include "media/audio/microphone/voice_processing.hpp"
#include "media/audio/track_source.hpp"
#include "media/runtime.hpp"

#include "api/audio/audio_device.h"
#include "api/environment/environment.h"
#include "api/peer_connection_interface.h"
#include "api/scoped_refptr.h"
#include "rtc_base/logging.h"
#include "rtc_base/thread.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(WEBRTC_WIN)
namespace driscord::media::detail {
    class ScopedComMta;
}
#endif

namespace driscord::media {

    class WebRtcLogSink final {
    public:
        WebRtcLogSink();
        ~WebRtcLogSink();
        WebRtcLogSink(const WebRtcLogSink&) = delete;
        WebRtcLogSink& operator=(const WebRtcLogSink&) = delete;

    private:
        bool uses_fallback_sink_ = false;
    };

    class InjectedPcmSource;

    namespace detail {
        class HardwareEncoding;
        class MicrophoneTestRig;
        class EchoReference;
        class EchoReferenceCapture;
        class NotificationPlayout;
        class PlaybackSelection;
        [[nodiscard]] webrtc::Environment make_runtime_environment(WebRtcRuntimeConfig::AudioRouting audio_routing);
    } // namespace detail

    enum class RuntimeAudio
    {
        Platform,
        Silent,
        Injected,
        InjectedPlatformPlayout,
        InjectedNoPlayout,
    };

    struct WebRtcRuntime::Impl {
        std::unique_ptr<webrtc::Thread> audio_helper_thread;
        std::unique_ptr<webrtc::Thread> network_thread;
        std::unique_ptr<webrtc::Thread> signaling_thread;
#if defined(WEBRTC_WIN)
        std::unique_ptr<detail::ScopedComMta> com_initializer;
        std::unique_ptr<detail::ScopedComMta> helper_com_initializer;
#endif
        const webrtc::Environment env;
        const WebRtcRuntimeConfig::AudioRouting audio_routing;
        const bool stereo_opus = false;
        const bool microphone_gate = true;
        std::function<std::unique_ptr<webrtc::VideoEncoderFactory>()> create_video_encoder_factory;
        RuntimeAudio audio = RuntimeAudio::Platform;
        webrtc::scoped_refptr<webrtc::AudioDeviceModule> audio_device;
        std::unique_ptr<detail::NotificationPlayout> notification_playout;
        std::shared_ptr<NotificationPlayer> notifications;
        const std::shared_ptr<detail::PlaybackSelection> playback;
        webrtc::scoped_refptr<webrtc::PeerConnectionFactoryInterface> factory;
        webrtc::scoped_refptr<detail::AudioTrackSource> microphone_source;
        webrtc::scoped_refptr<detail::AudioTrackSource> system_source;
        std::shared_ptr<InjectedPcmSource> injected_pcm_source;
        std::shared_ptr<MicrophoneMonitor> microphone_monitor;
        std::shared_ptr<detail::EchoReference> echo_reference;
        std::unique_ptr<detail::EchoReferenceCapture> echo_capture;
        std::unique_ptr<detail::MicrophoneTestRig> microphone_test;
        std::string chosen_input{kDefaultAudioDeviceId};
        std::string chosen_output{kDefaultAudioDeviceId};
        std::string active_output{kDefaultAudioDeviceId};
        std::shared_ptr<detail::HardwareEncoding> hardware_video;
        const std::optional<VideoCodec> preferred_receive_codec;

        explicit Impl(const WebRtcRuntimeConfig& config);
        ~Impl();

        void ensure_peer_connection_factory();

        [[nodiscard]] bool degraded() const;
        [[nodiscard]] bool submit_recorded_audio_10ms(std::span<const int16_t> samples);
        [[nodiscard]] std::vector<AudioDeviceInfo> audio_devices(bool recording) const;
        [[nodiscard]] std::optional<std::string> set_audio_device(bool recording, std::string_view id);
        void open_chosen_devices();
        bool retry_hardware_encoding();
        void session_opened();
        void session_closed();
        [[nodiscard]] bool sessions_open() const noexcept;
        [[nodiscard]] std::shared_ptr<MicrophoneMonitor> microphone_test_monitor() const;
        void set_echo_cancellation(bool enabled);
        [[nodiscard]] std::optional<std::string> echo_output() const;
        void update_echo_reference(bool reopen = false);

        template<typename Change>
        void update_monitors(const Change& change) {
            if (!microphone_monitor) {
                return;
            }
            change(*microphone_monitor);
            if (auto test = microphone_test_monitor()) {
                change(*test);
            }
        }

    private:
        std::mutex factory_mutex_;
        std::atomic<bool> factory_ready_{false};
        bool ssl_initialized_ = false;
        std::atomic<size_t> sessions_{0};

        void release_audio();
        [[nodiscard]] bool lists_devices(bool recording) const;
        [[nodiscard]] std::optional<std::string> select(bool recording, std::string_view id);
        [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule>
        with_platform_playout(const webrtc::Environment& env);
    };

} // namespace driscord::media
