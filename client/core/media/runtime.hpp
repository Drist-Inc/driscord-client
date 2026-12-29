#pragma once

#include "media/audio/format.hpp"
#include "media/audio/microphone/voice_processing.hpp"
#include "media/audio/playback/notification.hpp"
#include "media/types.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace webrtc {
    class VideoEncoderFactory;
}

namespace driscord::media {
    namespace detail {
        struct WebRtcRuntimeTestAccess;
    }

    class ScreenCapture;
    class LiveKitClient;

    struct InjectedAudioDeviceConfig {
        using RenderCallback =
            std::function<void(std::span<const int16_t> samples, int sample_rate_hz, size_t channels)>;

        int sample_rate_hz = kSampleRateHz;
        size_t channels = 1;
        size_t max_buffered_frames = kInjectedAudioBufferedFrames;
        RenderCallback on_rendered_audio;
        bool platform_playout = false;
    };

    struct WebRtcRuntimeConfig {
        enum class AudioRouting
        {
            Device,
            Tracks
        };
        std::optional<InjectedAudioDeviceConfig> injected_audio_device;
        bool microphone_gate = false;
        bool stereo_opus = false;
        AudioRouting audio_routing = AudioRouting::Device;
        std::string video_encoder = "auto";
        std::optional<VideoCodec> preferred_receive_codec;
        std::function<std::unique_ptr<webrtc::VideoEncoderFactory>()> create_video_encoder_factory;
    };

    class WebRtcRuntime final {
    public:
        WebRtcRuntime();
        explicit WebRtcRuntime(WebRtcRuntimeConfig config);
        ~WebRtcRuntime();

        WebRtcRuntime(const WebRtcRuntime&) = delete;
        WebRtcRuntime& operator=(const WebRtcRuntime&) = delete;

        [[nodiscard]] bool audio_device_degraded() const noexcept;

        [[nodiscard]] bool submit_recorded_audio_10ms(std::span<const int16_t> interleaved_samples);
        void submit_system_audio_10ms(std::span<const int16_t> interleaved_samples);
        [[nodiscard]] bool submit_echo_reference_10ms(std::span<const int16_t> interleaved_samples);

        [[nodiscard]] std::vector<AudioDeviceInfo> recording_devices() const;
        [[nodiscard]] std::vector<AudioDeviceInfo> playout_devices() const;
        [[nodiscard]] std::optional<std::string> set_recording_device(std::string_view id);
        [[nodiscard]] std::optional<std::string> set_playout_device(std::string_view id);
        void set_chosen_devices(std::string input, std::string output);

        [[nodiscard]] bool sessions_open() const noexcept;

        [[nodiscard]] std::string video_encoder() const;
        void set_video_encoder(std::string id);
        void list_video_encoders(std::function<void(std::vector<VideoEncoderInfo>)> done);
        void set_render_adapter(int64_t luid);
        void release_idle_hardware();
        [[nodiscard]] bool screen_h264_available() const;
        [[nodiscard]] VideoCodec screen_codec() const;

        void set_input_sensitivity(std::optional<float> threshold_dbfs);
        [[nodiscard]] float input_level_dbfs() const noexcept;
        [[nodiscard]] bool input_gate_open() const noexcept;
        void set_rnnoise(bool enabled);
        void set_noise_suppression(NoiseSuppression mode);
        void set_rnnoise_threshold(float percent);
        void set_echo_cancellation(bool enabled);
        void refresh_echo_reference();
        void set_input_gain(float gain);
        bool play_notification(NotificationSound sound, float volume);
        void ring(float volume, std::chrono::milliseconds duration, Ringtone tone = Ringtone::Incoming);
        void stop_ringing();
        void play_soundboard(std::vector<int16_t> samples, float volume);
        void set_soundboard_volume(float volume);
        void stop_soundboard();

        [[nodiscard]] bool start_microphone_test(std::chrono::milliseconds delay);
        void stop_microphone_test();
        [[nodiscard]] bool microphone_test_active() const;
        [[nodiscard]] float microphone_test_level_dbfs() const;
        [[nodiscard]] bool microphone_test_gate_open() const;
        void set_microphone_test_volume(float volume);
        void set_microphone_test_processing(const AudioProcessingSettings& settings);

    private:
        friend class ScreenCapture;
        friend class LiveKitClient;
        friend struct detail::WebRtcRuntimeTestAccess;

        struct Impl;
        [[nodiscard]] static bool ensure_audio_device(Impl& impl);
        [[nodiscard]] bool audio_device_initialized() const;

        std::shared_ptr<Impl> impl_;
    };

} // namespace driscord::media
