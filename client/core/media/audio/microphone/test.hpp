#pragma once

#include "media/audio/format.hpp"
#include "media/audio/microphone/voice_processing.hpp"

#include "api/audio/audio_device.h"
#include "api/audio/audio_device_defines.h"
#include "api/audio/audio_frame.h"
#include "api/audio/audio_processing.h"
#include "api/environment/environment.h"
#include "api/scoped_refptr.h"
#include "common_audio/resampler/include/push_resampler.h"
#include "rtc_base/thread.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace driscord::media::detail {

    class EchoReference;

    class MicrophoneTestTransport final : public webrtc::AudioTransport {
    public:
        MicrophoneTestTransport(webrtc::scoped_refptr<webrtc::AudioProcessing> audio_processing,
                                size_t delay_frames,
                                std::shared_ptr<EchoReference> reference = {});

        using webrtc::AudioTransport::RecordedDataIsAvailable;
        int32_t RecordedDataIsAvailable(const void* samples,
                                        size_t frames,
                                        size_t bytes_per_frame,
                                        size_t channels,
                                        uint32_t sample_rate_hz,
                                        uint32_t delay_ms,
                                        int32_t clock_drift,
                                        uint32_t mic_level,
                                        bool key_pressed,
                                        uint32_t& new_mic_level) override;
        int32_t NeedMorePlayData(size_t frames,
                                 size_t bytes_per_frame,
                                 size_t channels,
                                 uint32_t sample_rate_hz,
                                 void* samples,
                                 size_t& samples_out,
                                 int64_t* elapsed_time_ms,
                                 int64_t* ntp_time_ms) override;
        void PullRenderData(int bits_per_sample,
                            int sample_rate_hz,
                            size_t channels,
                            size_t frames,
                            void* samples,
                            int64_t* elapsed_time_ms,
                            int64_t* ntp_time_ms) override;

        void set_volume(float volume) noexcept;
        void set_audio_processing(const AudioProcessingSettings& settings);
        [[nodiscard]] webrtc::AudioProcessing::Config audio_processing_config() const;

    private:
        const webrtc::scoped_refptr<webrtc::AudioProcessing> audio_processing_;
        const std::shared_ptr<EchoReference> echo_reference_;
        std::atomic<float> volume_{1.0f};
        std::atomic<int> processing_rate_hz_{kSampleRateHz};
        std::atomic_uint64_t capture_format_{0};
        std::atomic_uint64_t playout_format_{0};

        std::mutex delay_mutex_;
        MonitorDelayLine delay_line_;
        std::atomic<bool> overflow_reported_{false};

        webrtc::AudioFrame capture_frame_;
        webrtc::PushResampler<int16_t> capture_resampler_;
        webrtc::AudioFrame render_frame_;
        webrtc::PushResampler<int16_t> render_resampler_;
    };

    [[nodiscard]] std::shared_ptr<MicrophoneTestTransport>
    make_microphone_test_transport(const webrtc::Environment& environment,
                                   std::shared_ptr<MicrophoneMonitor> monitor,
                                   const AudioProcessingSettings& settings,
                                   size_t delay_frames,
                                   std::shared_ptr<EchoReference> reference = {});

    class MicrophoneTestDevice final {
    public:
        [[nodiscard]] static std::unique_ptr<MicrophoneTestDevice>
        open(const webrtc::Environment& environment,
             webrtc::Thread& worker_thread,
             std::shared_ptr<MicrophoneTestTransport> transport,
             std::string_view recording_id,
             std::string_view playout_id);

        ~MicrophoneTestDevice();
        MicrophoneTestDevice(const MicrophoneTestDevice&) = delete;
        MicrophoneTestDevice& operator=(const MicrophoneTestDevice&) = delete;

        std::optional<std::string> select(bool recording, std::string_view id);
        [[nodiscard]] std::optional<std::string> echo_output() const;

    private:
        MicrophoneTestDevice(std::shared_ptr<MicrophoneTestTransport> transport,
                             webrtc::scoped_refptr<webrtc::AudioDeviceModule> device);

        const std::shared_ptr<MicrophoneTestTransport> transport_;
        webrtc::scoped_refptr<webrtc::AudioDeviceModule> device_;
        std::string output_id_;
    };

    class MicrophoneTestRig final {
    public:
        MicrophoneTestRig(const webrtc::Environment& environment,
                          webrtc::Thread& device_thread,
                          std::shared_ptr<const MicrophoneMonitor> call_monitor,
                          std::shared_ptr<EchoReference> reference = {});
        ~MicrophoneTestRig();

        MicrophoneTestRig(const MicrophoneTestRig&) = delete;
        MicrophoneTestRig& operator=(const MicrophoneTestRig&) = delete;

        [[nodiscard]] bool
        start(std::chrono::milliseconds delay, std::string_view input_id, std::string_view output_id);
        void stop();
        [[nodiscard]] std::shared_ptr<MicrophoneMonitor> monitor() const;
        [[nodiscard]] std::optional<std::string> echo_output() const;
        void set_volume(float volume);
        void set_processing(const AudioProcessingSettings& settings);
        void follow_device(bool recording, std::string_view id);

    private:
        const webrtc::Environment environment_;
        webrtc::Thread& device_thread_;
        const std::shared_ptr<const MicrophoneMonitor> call_monitor_;
        const std::shared_ptr<EchoReference> echo_reference_;
        std::unique_ptr<MicrophoneTestDevice> device_;

        mutable std::mutex mutex_;
        std::shared_ptr<MicrophoneMonitor> monitor_;
        std::shared_ptr<MicrophoneTestTransport> transport_;
        AudioProcessingSettings processing_;
        float volume_ = 1.0f;
    };

} // namespace driscord::media::detail
