#pragma once

#include "api/audio/audio_device.h"
#include "api/scoped_refptr.h"
#include "modules/audio_device/include/audio_device_default.h"

#include "sysaudio/device.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::media::detail {

    class SysaudioDeviceModule : public webrtc::webrtc_impl::AudioDeviceModuleDefault<webrtc::AudioDeviceModule> {
    public:
        explicit SysaudioDeviceModule(std::unique_ptr<sysaudio::AudioDeviceEngine> engine);
        ~SysaudioDeviceModule() override;

        SysaudioDeviceModule(const SysaudioDeviceModule&) = delete;
        SysaudioDeviceModule& operator=(const SysaudioDeviceModule&) = delete;

        int32_t ActiveAudioLayer(AudioLayer* audio_layer) const override;
        int32_t RegisterAudioCallback(webrtc::AudioTransport* audio_callback) override;

        int32_t Init() override;
        int32_t Terminate() override;
        bool Initialized() const override;

        int16_t PlayoutDevices() override;
        int16_t RecordingDevices() override;
        int32_t PlayoutDeviceName(uint16_t index,
                                  char name[webrtc::kAdmMaxDeviceNameSize],
                                  char guid[webrtc::kAdmMaxGuidSize]) override;
        int32_t RecordingDeviceName(uint16_t index,
                                    char name[webrtc::kAdmMaxDeviceNameSize],
                                    char guid[webrtc::kAdmMaxGuidSize]) override;

        int32_t SetPlayoutDevice(uint16_t index) override;
        int32_t SetPlayoutDevice(WindowsDeviceType device) override;
        int32_t SetRecordingDevice(uint16_t index) override;
        int32_t SetRecordingDevice(WindowsDeviceType device) override;

        int32_t PlayoutIsAvailable(bool* available) override;
        int32_t InitPlayout() override;
        bool PlayoutIsInitialized() const override;
        int32_t RecordingIsAvailable(bool* available) override;
        int32_t InitRecording() override;
        bool RecordingIsInitialized() const override;

        int32_t StartPlayout() override;
        int32_t StopPlayout() override;
        bool Playing() const override;
        int32_t StartRecording() override;
        int32_t StopRecording() override;
        bool Recording() const override;

        int32_t InitSpeaker() override;
        bool SpeakerIsInitialized() const override;
        int32_t InitMicrophone() override;
        bool MicrophoneIsInitialized() const override;

        int32_t SpeakerVolumeIsAvailable(bool* available) override;
        int32_t MicrophoneVolumeIsAvailable(bool* available) override;
        int32_t SpeakerMuteIsAvailable(bool* available) override;
        int32_t MicrophoneMuteIsAvailable(bool* available) override;

        int32_t StereoPlayoutIsAvailable(bool* available) const override;
        int32_t SetStereoPlayout(bool enable) override;
        int32_t StereoPlayout(bool* enabled) const override;
        int32_t StereoRecordingIsAvailable(bool* available) const override;
        int32_t SetStereoRecording(bool enable) override;
        int32_t StereoRecording(bool* enabled) const override;

        int32_t PlayoutDelay(uint16_t* delay_ms) const override;

        bool BuiltInAECIsAvailable() const override;
        bool BuiltInAGCIsAvailable() const override;
        bool BuiltInNSIsAvailable() const override;
        int32_t EnableBuiltInAEC(bool enable) override;
        int32_t EnableBuiltInAGC(bool enable) override;
        int32_t EnableBuiltInNS(bool enable) override;

        int32_t GetPlayoutUnderrunCount() const override;
        std::optional<Stats> GetStats() const override;

        [[nodiscard]] bool output_on_default_device() const;
        [[nodiscard]] std::string backend_name() const;

    private:
        struct CachedDevice {
            std::string id;
            std::string name;
            bool is_default_entry = false;
        };

        struct CallbackDrain final {
            std::atomic<uint32_t> in_flight{0};
            std::atomic<uint32_t> waiters{0};

            void enter() noexcept;
            void leave() noexcept;
            void wait_idle() noexcept;
        };

        int16_t refresh_devices(sysaudio::AudioDirection direction);
        int32_t copy_device_name(sysaudio::AudioDirection direction,
                                 uint16_t index,
                                 char name[webrtc::kAdmMaxDeviceNameSize],
                                 char guid[webrtc::kAdmMaxGuidSize]) const;
        int32_t select_device_by_index(sysaudio::AudioDirection direction, uint16_t index);
        int32_t select_device_id(sysaudio::AudioDirection direction, std::string_view id);

        size_t on_playout_request(sysaudio::AudioPlayoutRequest request);
        void on_capture_frame(const sysaudio::AudioCaptureFrame& frame);

        std::unique_ptr<sysaudio::AudioDeviceEngine> engine_;
        mutable std::mutex control_mutex_;

        std::atomic<webrtc::AudioTransport*> audio_transport_{nullptr};
        CallbackDrain playout_drain_;
        CallbackDrain capture_drain_;

        std::atomic<bool> initialized_{false};
        std::atomic<bool> playout_initialized_{false};
        std::atomic<bool> recording_initialized_{false};
        std::atomic<bool> playout_active_{false};
        std::atomic<bool> recording_active_{false};
        std::atomic<bool> speaker_initialized_{false};
        std::atomic<bool> microphone_initialized_{false};
        std::atomic<bool> stereo_playout_{true};
        std::atomic<bool> stereo_recording_{false};

        std::string selected_output_id_;
        std::string selected_input_id_;
        std::vector<CachedDevice> playout_devices_;
        std::vector<CachedDevice> recording_devices_;
        bool playout_devices_populated_ = false;
        bool recording_devices_populated_ = false;
    };

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    make_sysaudio_device(std::unique_ptr<sysaudio::AudioDeviceEngine> engine);

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioDeviceModule> make_dummy_audio_device();

    [[nodiscard]] bool sysaudio_output_on_default_device(const webrtc::AudioDeviceModule& adm);

} // namespace driscord::media::detail
