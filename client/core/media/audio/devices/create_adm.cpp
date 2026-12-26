#include "media/audio/devices/create_adm.hpp"
#include "media/audio/devices/selection.hpp"
#include "media/audio/devices/sysaudio_adm.hpp"
#include "media/audio/format.hpp"
#include "media/audio/playback/notification.hpp"
#include "media/audio/system/capture.hpp"

#include "api/audio/audio_device_defines.h"
#include "api/make_ref_counted.h"
#include "api/task_queue/pending_task_safety_flag.h"
#include "rtc_base/thread.h"

#include "sysaudio/device.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace {
    using namespace driscord;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    struct ForwardingRegistry {
        std::mutex mutex;
        std::unordered_map<const webrtc::AudioDeviceModule*, const webrtc::AudioDeviceModule*> targets;
    };

    ForwardingRegistry& forwarding_registry() {
        static ForwardingRegistry registry;
        return registry;
    }

    const webrtc::AudioDeviceModule* unwrap_audio_device(const webrtc::AudioDeviceModule* adm) {
        auto& reg = forwarding_registry();
        std::scoped_lock lock(reg.mutex);
        const webrtc::AudioDeviceModule* current = adm;
        for (int depth = 0; current && depth < 16; ++depth) {
            const auto it = reg.targets.find(current);
            if (it == reg.targets.end() || it->second == current) {
                break;
            }
            current = it->second;
        }
        return current;
    }

#if defined(__linux__) && !defined(__ANDROID__) && !defined(SYSAUDIO_STUB)
    bool pulse_server_ready() {
        const auto state = probe_pulse_server(kPulseConnectTimeout);
        switch (state) {
            case PulseServerState::Ready:
                return true;
            case PulseServerState::Stalled:
                LOG_WARNING() << "PulseAudio did not answer within " << kPulseConnectTimeout.count()
                              << " s; using no platform audio device";
                return false;
            case PulseServerState::Absent:
                LOG_WARNING() << "PulseAudio server is not running; using no platform audio device";
                return false;
        }
        LOG_ERROR() << "PulseAudio probe: unknown server state " << static_cast<int>(state);
        return false;
    }
#endif

    class ForwardingAudioDevice : public webrtc::AudioDeviceModule {
    public:
        int32_t ActiveAudioLayer(AudioLayer* audio_layer) const override {
            return device_->ActiveAudioLayer(audio_layer);
        }
        int32_t RegisterAudioCallback(webrtc::AudioTransport* callback) override {
            return device_->RegisterAudioCallback(callback);
        }
        int32_t Init() override { return device_->Init(); }
        int32_t Terminate() override { return device_->Terminate(); }
        bool Initialized() const override { return device_->Initialized(); }

        int16_t PlayoutDevices() override { return device_->PlayoutDevices(); }
        int16_t RecordingDevices() override { return device_->RecordingDevices(); }
        int32_t PlayoutDeviceName(uint16_t index,
                                  char name[webrtc::kAdmMaxDeviceNameSize],
                                  char guid[webrtc::kAdmMaxGuidSize]) override {
            return device_->PlayoutDeviceName(index, name, guid);
        }
        int32_t RecordingDeviceName(uint16_t index,
                                    char name[webrtc::kAdmMaxDeviceNameSize],
                                    char guid[webrtc::kAdmMaxGuidSize]) override {
            return device_->RecordingDeviceName(index, name, guid);
        }

        int32_t SetPlayoutDevice(uint16_t index) override { return device_->SetPlayoutDevice(index); }
        int32_t SetPlayoutDevice(WindowsDeviceType device) override { return device_->SetPlayoutDevice(device); }
        int32_t SetRecordingDevice(uint16_t index) override { return device_->SetRecordingDevice(index); }
        int32_t SetRecordingDevice(WindowsDeviceType device) override { return device_->SetRecordingDevice(device); }

        int32_t PlayoutIsAvailable(bool* available) override { return device_->PlayoutIsAvailable(available); }
        int32_t InitPlayout() override { return device_->InitPlayout(); }
        bool PlayoutIsInitialized() const override { return device_->PlayoutIsInitialized(); }
        int32_t RecordingIsAvailable(bool* available) override { return device_->RecordingIsAvailable(available); }
        int32_t InitRecording() override { return device_->InitRecording(); }
        bool RecordingIsInitialized() const override { return device_->RecordingIsInitialized(); }

        int32_t StartPlayout() override { return device_->StartPlayout(); }
        int32_t StopPlayout() override { return device_->StopPlayout(); }
        bool Playing() const override { return device_->Playing(); }
        int32_t StartRecording() override { return device_->StartRecording(); }
        int32_t StopRecording() override { return device_->StopRecording(); }
        bool Recording() const override { return device_->Recording(); }

        int32_t InitSpeaker() override { return device_->InitSpeaker(); }
        bool SpeakerIsInitialized() const override { return device_->SpeakerIsInitialized(); }
        int32_t InitMicrophone() override { return device_->InitMicrophone(); }
        bool MicrophoneIsInitialized() const override { return device_->MicrophoneIsInitialized(); }

        int32_t SpeakerVolumeIsAvailable(bool* available) override {
            return device_->SpeakerVolumeIsAvailable(available);
        }
        int32_t SetSpeakerVolume(uint32_t volume) override { return device_->SetSpeakerVolume(volume); }
        int32_t SpeakerVolume(uint32_t* volume) const override { return device_->SpeakerVolume(volume); }
        int32_t MaxSpeakerVolume(uint32_t* volume) const override { return device_->MaxSpeakerVolume(volume); }
        int32_t MinSpeakerVolume(uint32_t* volume) const override { return device_->MinSpeakerVolume(volume); }

        int32_t MicrophoneVolumeIsAvailable(bool* available) override {
            return device_->MicrophoneVolumeIsAvailable(available);
        }
        int32_t SetMicrophoneVolume(uint32_t volume) override { return device_->SetMicrophoneVolume(volume); }
        int32_t MicrophoneVolume(uint32_t* volume) const override { return device_->MicrophoneVolume(volume); }
        int32_t MaxMicrophoneVolume(uint32_t* volume) const override { return device_->MaxMicrophoneVolume(volume); }
        int32_t MinMicrophoneVolume(uint32_t* volume) const override { return device_->MinMicrophoneVolume(volume); }

        int32_t SpeakerMuteIsAvailable(bool* available) override { return device_->SpeakerMuteIsAvailable(available); }
        int32_t SetSpeakerMute(bool enable) override { return device_->SetSpeakerMute(enable); }
        int32_t SpeakerMute(bool* enabled) const override { return device_->SpeakerMute(enabled); }

        int32_t MicrophoneMuteIsAvailable(bool* available) override {
            return device_->MicrophoneMuteIsAvailable(available);
        }
        int32_t SetMicrophoneMute(bool enable) override { return device_->SetMicrophoneMute(enable); }
        int32_t MicrophoneMute(bool* enabled) const override { return device_->MicrophoneMute(enabled); }

        int32_t StereoPlayoutIsAvailable(bool* available) const override {
            return device_->StereoPlayoutIsAvailable(available);
        }
        int32_t SetStereoPlayout(bool enable) override { return device_->SetStereoPlayout(enable); }
        int32_t StereoPlayout(bool* enabled) const override { return device_->StereoPlayout(enabled); }
        int32_t StereoRecordingIsAvailable(bool* available) const override {
            return device_->StereoRecordingIsAvailable(available);
        }
        int32_t SetStereoRecording(bool enable) override { return device_->SetStereoRecording(enable); }
        int32_t StereoRecording(bool* enabled) const override { return device_->StereoRecording(enabled); }

        int32_t PlayoutDelay(uint16_t* delay_ms) const override { return device_->PlayoutDelay(delay_ms); }

        bool BuiltInAECIsAvailable() const override { return device_->BuiltInAECIsAvailable(); }
        bool BuiltInAGCIsAvailable() const override { return device_->BuiltInAGCIsAvailable(); }
        bool BuiltInNSIsAvailable() const override { return device_->BuiltInNSIsAvailable(); }
        int32_t EnableBuiltInAEC(bool enable) override { return device_->EnableBuiltInAEC(enable); }
        int32_t EnableBuiltInAGC(bool enable) override { return device_->EnableBuiltInAGC(enable); }
        int32_t EnableBuiltInNS(bool enable) override { return device_->EnableBuiltInNS(enable); }

        int32_t GetPlayoutUnderrunCount() const override { return device_->GetPlayoutUnderrunCount(); }
        std::optional<Stats> GetStats() const override { return device_->GetStats(); }

    protected:
        explicit ForwardingAudioDevice(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device)
            : device_(std::move(device)) {
            auto& reg = forwarding_registry();
            std::scoped_lock lock(reg.mutex);
            reg.targets[this] = device_.get();
        }
        ~ForwardingAudioDevice() override {
            auto& reg = forwarding_registry();
            std::scoped_lock lock(reg.mutex);
            reg.targets.erase(this);
        }

        void replace_underlying(webrtc::scoped_refptr<webrtc::AudioDeviceModule> replacement) {
            device_ = std::move(replacement);
            auto& reg = forwarding_registry();
            std::scoped_lock lock(reg.mutex);
            reg.targets[this] = device_.get();
        }

        webrtc::scoped_refptr<webrtc::AudioDeviceModule> device_;
    };

    class RestartableAudioDevice : public ForwardingAudioDevice {
    public:
        RestartableAudioDevice(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
                               std::function<webrtc::scoped_refptr<webrtc::AudioDeviceModule>()> create)
            : ForwardingAudioDevice(std::move(device))
            , create_(std::move(create)) {}

        int32_t RegisterAudioCallback(webrtc::AudioTransport* callback) override {
            const int32_t result = device_->RegisterAudioCallback(callback);
            if (result == 0) {
                callback_ = callback;
            }
            return result;
        }

        int32_t Init() override {
            if (terminated_) {
                auto replacement = create_();
                if (!replacement || replacement->Init() != 0 || replacement->RegisterAudioCallback(callback_) != 0) {
                    return -1;
                }
                replace_underlying(std::move(replacement));
                terminated_ = false;
                return 0;
            }
            return device_->Init();
        }

        int32_t Terminate() override {
            const int32_t result = device_->Terminate();
            if (result == 0) {
                terminated_ = true;
            }
            return result;
        }

    private:
        const std::function<webrtc::scoped_refptr<webrtc::AudioDeviceModule>()> create_;
        webrtc::AudioTransport* callback_ = nullptr;
        bool terminated_ = false;
    };

    class StreamStartGuard : public ForwardingAudioDevice {
    public:
        StreamStartGuard(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
                         webrtc::Thread* worker_thread,
                         StreamStartBackoff backoff)
            : ForwardingAudioDevice(std::move(device))
            , worker_thread_(worker_thread)
            , backoff_(backoff)
            , playout_{.recording = false, .next_retry = backoff.first}
            , recording_{.recording = true, .next_retry = backoff.first} {}

        int32_t RegisterAudioCallback(webrtc::AudioTransport* callback) override {
            const int32_t result = device_->RegisterAudioCallback(callback);
            if (result == 0) {
                callback_ = callback;
                if (!callback) {
                    cancel_capture_watch();
                    ++recording_.retry_id;
                    recording_.failed = false;
                    recording_.next_retry = backoff_.first;
                } else if (recording_.wanted && !recording_.failed) {
                    if (device_->Recording())
                        watch_capture();
                    else
                        retry_after(recording_, webrtc::TimeDelta::Zero());
                }
            }
            return result;
        }

        int32_t Terminate() override {
            cancel(playout_);
            cancel(recording_);
            return device_->Terminate();
        }

        int32_t SetPlayoutDevice(uint16_t index) override {
            return changed(playout_, device_->SetPlayoutDevice(index));
        }
        int32_t SetPlayoutDevice(WindowsDeviceType device) override {
            return changed(playout_, device_->SetPlayoutDevice(device));
        }
        int32_t SetRecordingDevice(uint16_t index) override {
            return changed(recording_, device_->SetRecordingDevice(index));
        }
        int32_t SetRecordingDevice(WindowsDeviceType device) override {
            return changed(recording_, device_->SetRecordingDevice(device));
        }

        int32_t InitPlayout() override { return init(playout_); }
        int32_t InitRecording() override { return init(recording_); }
        int32_t StartPlayout() override { return start(playout_); }
        int32_t StopPlayout() override {
            cancel(playout_);
            return device_->StopPlayout();
        }
        int32_t StartRecording() override { return start(recording_); }
        int32_t StopRecording() override {
            cancel(recording_);
            return device_->StopRecording();
        }

    private:
        enum class CaptureState
        {
            Idle,
            Watching,
            Recovering,
        };

        struct Direction {
            bool recording = false;
            bool wanted = false;
            bool failed = false;
            webrtc::TimeDelta next_retry;
            uint64_t retry_id = 0;
        };

        int32_t init(Direction& direction) {
            if (direction.failed)
                return -1;
            return direction.recording ? device_->InitRecording() : device_->InitPlayout();
        }

        int32_t start(Direction& direction) {
            if (direction.failed)
                return -1;
            direction.wanted = true;
            const int32_t result = direction.recording ? device_->StartRecording() : device_->StartPlayout();
            if (result == 0) {
                if (direction.recording) {
                    if (!watch_capture()) {
                        cancel_capture_watch();
                        direction.next_retry = backoff_.first;
                    }
                } else {
                    direction.next_retry = backoff_.first;
                }
            } else {
                (void) (direction.recording ? device_->StopRecording() : device_->StopPlayout());
                failed(direction);
            }
            return result;
        }

        bool running(const Direction& direction) const {
            return direction.recording ? device_->Recording() : device_->Playing();
        }

        void failed(Direction& direction, std::string_view reason = "did not start") {
            direction.failed = true;
            if (direction.recording) {
                ++capture_id_;
                capture_state_ = CaptureState::Recovering;
                recovery_samples_ = captured_samples();
            }
            const auto delay = direction.next_retry;
            direction.next_retry = std::min(direction.next_retry * 2, backoff_.longest);
            LOG_WARNING() << "Audio " << (direction.recording ? "input" : "output") << " " << reason
                          << "; trying again in " << delay.seconds() << " s";
            retry_after(direction, delay);
        }

        int32_t changed(Direction& direction, int32_t result) {
            if (result == 0 && direction.failed) {
                direction.failed = false;
                direction.next_retry = backoff_.first;
                retry_after(direction, webrtc::TimeDelta::Zero());
            }
            return result;
        }

        void retry_after(Direction& direction, webrtc::TimeDelta delay) {
            const uint64_t id = ++direction.retry_id;
            worker_thread_->PostDelayedTask(
                webrtc::SafeTask(safety_.flag(), [this, &direction, id] { retry(direction, id); }),
                delay);
        }

        void retry(Direction& direction, uint64_t id) {
            if (id != direction.retry_id)
                return;
            direction.failed = false;
            if (!direction.wanted)
                return;
            if (direction.recording && capture_state_ == CaptureState::Recovering) {
                const auto samples = captured_samples();
                if (device_->Recording() && samples && recovery_samples_ &&
                    delivered_samples(*recovery_samples_, *samples) >= minimum_capture_samples()) {
                    capture_state_ = CaptureState::Watching;
                    recording_.next_retry = backoff_.first;
                    recovery_samples_.reset();
                    watch_capture();
                    return;
                }
                recover_capture();
                return;
            }
            if (running(direction))
                return;
            if (init(direction) != 0) {
                failed(direction);
                return;
            }
            (void) start(direction);
        }

        void cancel(Direction& direction) {
            direction.wanted = false;
            direction.failed = false;
            direction.next_retry = backoff_.first;
            ++direction.retry_id;
            if (direction.recording)
                cancel_capture_watch();
        }

        void cancel_capture_watch() {
            ++capture_id_;
            capture_state_ = CaptureState::Idle;
            recovery_samples_.reset();
        }

        std::optional<uint64_t> captured_samples() const {
            AudioLayer layer{};
            // Other ADMs can expose playout-only statistics with a zero capture count.
            if (device_->ActiveAudioLayer(&layer) != 0 || layer != kWindowsCoreAudio2)
                return std::nullopt;
            const auto stats = device_->GetStats();
            return stats ? std::optional(stats->total_capture_samples_count) : std::nullopt;
        }

        static uint64_t delivered_samples(uint64_t previous, uint64_t current) {
            // A replaced native device counts again from zero.
            return current >= previous ? current - previous : current;
        }

        uint64_t minimum_capture_samples() const {
            const int64_t samples = backoff_.capture_timeout.ms() * kAudioCaptureMinRateHz / 1000;
            return static_cast<uint64_t>(std::max<int64_t>(samples, 1));
        }

        bool watch_capture() {
            const auto samples = captured_samples();
            if (!callback_ || !samples)
                return false;
            if (capture_state_ == CaptureState::Idle)
                capture_state_ = CaptureState::Watching;
            const uint64_t id = ++capture_id_;
            worker_thread_->PostDelayedTask(
                webrtc::SafeTask(safety_.flag(), [this, id, samples = *samples] { check_capture(id, samples); }),
                backoff_.capture_timeout);
            return true;
        }

        void check_capture(uint64_t id, uint64_t previous_samples) {
            if (id != capture_id_ || !recording_.wanted || !callback_)
                return;
            const auto samples = captured_samples();
            if (!samples) {
                cancel_capture_watch();
                return;
            }
            const uint64_t delivered = delivered_samples(previous_samples, *samples);
            const uint64_t minimum = minimum_capture_samples();
            if (delivered >= minimum) {
                // Digital silence is healthy PCM. Only native sample progress at a capture rate resets the backoff.
                capture_state_ = CaptureState::Watching;
                recording_.next_retry = backoff_.first;
                recovery_samples_.reset();
                watch_capture();
                return;
            }

            ++capture_id_;
            if (capture_state_ == CaptureState::Recovering) {
                (void) device_->StopRecording();
                failed(recording_, "stopped delivering PCM");
                return;
            }
            // A stream that trickles stray buffers passes a progress check but starves the send path.
            LOG_WARNING() << "Audio input stopped delivering PCM (" << delivered << " of at least " << minimum
                          << " samples in " << backoff_.capture_timeout.ms() << " ms); restarting capture";
            capture_state_ = CaptureState::Recovering;
            recover_capture();
        }

        void recover_capture() {
            // Recording() can stay true after the native capture thread has exited.
            // A failed stop can also mean the native device is still restarting itself.
            if (device_->StopRecording() != 0 || device_->InitRecording() != 0) {
                failed(recording_);
                return;
            }
            (void) start(recording_);
        }

        webrtc::Thread* const worker_thread_;
        const StreamStartBackoff backoff_;
        Direction playout_;
        Direction recording_;
        webrtc::AudioTransport* callback_ = nullptr;
        std::optional<uint64_t> recovery_samples_;
        CaptureState capture_state_ = CaptureState::Idle;
        uint64_t capture_id_ = 0;
        webrtc::ScopedTaskSafetyDetached safety_;
    };

    class InjectedCaptureDevice : public ForwardingAudioDevice {
    public:
        InjectedCaptureDevice(webrtc::scoped_refptr<webrtc::AudioDeviceModule> playout,
                              webrtc::scoped_refptr<webrtc::AudioDeviceModule> capture)
            : ForwardingAudioDevice(std::move(playout))
            , capture_(std::move(capture)) {}

        int32_t RegisterAudioCallback(webrtc::AudioTransport* callback) override {
            return on_both(
                [callback](webrtc::AudioDeviceModule& device) { return device.RegisterAudioCallback(callback); });
        }
        int32_t Init() override {
            return on_both([](webrtc::AudioDeviceModule& device) { return device.Init(); });
        }
        int32_t Terminate() override {
            return on_both([](webrtc::AudioDeviceModule& device) { return device.Terminate(); });
        }
        bool Initialized() const override { return device_->Initialized() && capture_->Initialized(); }

        int16_t RecordingDevices() override { return capture_->RecordingDevices(); }
        int32_t RecordingDeviceName(uint16_t index,
                                    char name[webrtc::kAdmMaxDeviceNameSize],
                                    char guid[webrtc::kAdmMaxGuidSize]) override {
            return capture_->RecordingDeviceName(index, name, guid);
        }
        int32_t SetRecordingDevice(uint16_t index) override { return capture_->SetRecordingDevice(index); }
        int32_t SetRecordingDevice(WindowsDeviceType device) override { return capture_->SetRecordingDevice(device); }

        int32_t RecordingIsAvailable(bool* available) override { return capture_->RecordingIsAvailable(available); }
        int32_t InitRecording() override { return capture_->InitRecording(); }
        bool RecordingIsInitialized() const override { return capture_->RecordingIsInitialized(); }
        int32_t StartRecording() override { return capture_->StartRecording(); }
        int32_t StopRecording() override { return capture_->StopRecording(); }
        bool Recording() const override { return capture_->Recording(); }

        int32_t InitMicrophone() override { return capture_->InitMicrophone(); }
        bool MicrophoneIsInitialized() const override { return capture_->MicrophoneIsInitialized(); }
        int32_t MicrophoneVolumeIsAvailable(bool* available) override {
            return capture_->MicrophoneVolumeIsAvailable(available);
        }
        int32_t SetMicrophoneVolume(uint32_t volume) override { return capture_->SetMicrophoneVolume(volume); }
        int32_t MicrophoneVolume(uint32_t* volume) const override { return capture_->MicrophoneVolume(volume); }
        int32_t MaxMicrophoneVolume(uint32_t* volume) const override { return capture_->MaxMicrophoneVolume(volume); }
        int32_t MinMicrophoneVolume(uint32_t* volume) const override { return capture_->MinMicrophoneVolume(volume); }
        int32_t MicrophoneMuteIsAvailable(bool* available) override {
            return capture_->MicrophoneMuteIsAvailable(available);
        }
        int32_t SetMicrophoneMute(bool enable) override { return capture_->SetMicrophoneMute(enable); }
        int32_t MicrophoneMute(bool* enabled) const override { return capture_->MicrophoneMute(enabled); }

        int32_t StereoRecordingIsAvailable(bool* available) const override {
            return capture_->StereoRecordingIsAvailable(available);
        }
        int32_t SetStereoRecording(bool enable) override { return capture_->SetStereoRecording(enable); }
        int32_t StereoRecording(bool* enabled) const override { return capture_->StereoRecording(enabled); }

        bool BuiltInAECIsAvailable() const override { return capture_->BuiltInAECIsAvailable(); }
        bool BuiltInAGCIsAvailable() const override { return capture_->BuiltInAGCIsAvailable(); }
        bool BuiltInNSIsAvailable() const override { return capture_->BuiltInNSIsAvailable(); }
        int32_t EnableBuiltInAEC(bool enable) override { return capture_->EnableBuiltInAEC(enable); }
        int32_t EnableBuiltInAGC(bool enable) override { return capture_->EnableBuiltInAGC(enable); }
        int32_t EnableBuiltInNS(bool enable) override { return capture_->EnableBuiltInNS(enable); }

    private:
        template<typename Call>
        int32_t on_both(const Call& call) {
            const int32_t playout = call(*device_);
            const int32_t capture = call(*capture_);
            return playout != 0 ? playout : capture;
        }

        const webrtc::scoped_refptr<webrtc::AudioDeviceModule> capture_;
    };
} // namespace

namespace driscord::media::detail {

    struct NotificationPlayout::Impl : ForwardingAudioDevice {
        struct FallbackTransport final : webrtc::AudioTransport {
            explicit FallbackTransport(std::shared_ptr<NotificationPlayer> player)
                : player_(std::move(player)) {}

            int32_t RecordedDataIsAvailable(const void*,
                                            size_t,
                                            size_t,
                                            size_t,
                                            uint32_t,
                                            uint32_t,
                                            int32_t,
                                            uint32_t,
                                            bool,
                                            uint32_t& new_mic_level) override {
                new_mic_level = 0;
                return 0;
            }

            int32_t NeedMorePlayData(size_t n_samples,
                                     size_t n_bytes_per_sample,
                                     size_t n_channels,
                                     uint32_t samples_per_sec,
                                     void* audio_samples,
                                     size_t& n_samples_out,
                                     int64_t* elapsed_time_ms,
                                     int64_t* ntp_time_ms) override {
                if (audio_samples && n_samples > 0 && n_bytes_per_sample > 0) {
                    std::memset(audio_samples, 0, n_samples * n_bytes_per_sample);
                    if (n_channels > 0 && n_bytes_per_sample == n_channels * sizeof(int16_t)) {
                        player_->mix({static_cast<int16_t*>(audio_samples), n_samples * n_channels},
                                     static_cast<int>(samples_per_sec),
                                     n_channels);
                    }
                }
                n_samples_out = n_samples * n_channels;
                if (elapsed_time_ms)
                    *elapsed_time_ms = 0;
                if (ntp_time_ms)
                    *ntp_time_ms = -1;
                return 0;
            }

            void PullRenderData(int, int, size_t, size_t, void*, int64_t*, int64_t*) override {}

            const std::shared_ptr<NotificationPlayer> player_;
        };

        Impl(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
             webrtc::Thread* worker_thread,
             std::shared_ptr<NotificationPlayer> player)
            : ForwardingAudioDevice(std::move(device))
            , worker_thread_(worker_thread)
            , player_(std::move(player))
            , fallback_transport_(player_) {}

        ~Impl() override {
            if (fallback_registered_) {
                if (device_->Playing())
                    device_->StopPlayout();
                device_->RegisterAudioCallback(nullptr);
                fallback_registered_ = false;
            }
        }

        int32_t StartPlayout() override {
            wanted_ = true;
            return start_output();
        }

        bool pulse_playing() const {
#if defined(__linux__) && !defined(__ANDROID__)
            AudioLayer layer = kDummyAudio;
            if (!device_->Playing() || !device_->PlayoutIsInitialized() || device_->ActiveAudioLayer(&layer) != 0) {
                return false;
            }
            // TestAudioDeviceModule::ActiveAudioLayer returns 0 without initializing its output enum.
            std::underlying_type_t<AudioLayer> raw_layer = 0;
            std::memcpy(&raw_layer, &layer, sizeof(raw_layer));
            return raw_layer == static_cast<std::underlying_type_t<AudioLayer>>(kLinuxPulseAudio);
#else
            return false;
#endif
        }

        int32_t start_output() { return pulse_playing() ? 0 : device_->StartPlayout(); }

        bool holding_default_output() const {
            if (!held_ || wanted_ || !device_->Playing()) {
                return false;
            }
            if (const auto* leaf = unwrap_audio_device(device_.get());
                leaf && sysaudio_output_on_default_device(*leaf)) {
                return true;
            }
#if defined(__linux__) && !defined(__ANDROID__) && !defined(SYSAUDIO_STUB)
            return pulse_playing() && pulse_playout_on_default_sink();
#else
            return false;
#endif
        }

        bool Playing() const override { return wanted_ && device_->Playing(); }
        int32_t InitPlayout() override { return device_->PlayoutIsInitialized() ? 0 : device_->InitPlayout(); }

        int32_t StopPlayout() override {
            wanted_ = false;
            return held_ ? 0 : device_->StopPlayout();
        }

        int32_t RegisterAudioCallback(webrtc::AudioTransport* callback) override {
            external_callback_ = callback;
            if (callback) {
                if (fallback_registered_) {
                    const bool was_playing = device_->Playing();
                    if (was_playing)
                        device_->StopPlayout();
                    fallback_registered_ = false;
                    const int32_t rc = device_->RegisterAudioCallback(callback);
                    if (rc == 0 && (wanted_ || held_) && was_playing) {
                        if (!device_->PlayoutIsInitialized())
                            device_->InitPlayout();
                        start_output();
                    }
                    return rc;
                }
                return device_->RegisterAudioCallback(callback);
            }
            fallback_registered_ = false;
            if (held_) {
                held_ = false;
                ++serial_;
                if (!wanted_)
                    device_->StopPlayout();
            }
            return device_->RegisterAudioCallback(nullptr);
        }

        std::optional<std::string> select_device(bool recording, std::string_view id) {
            // Explicit endpoint changes must stop native playout even while a chime holds it.
            // Keep WebRTC's receive intent and the notification hold through the native restart.
            auto applied = select_audio_device(*device_, recording, id);
            if (applied && !recording)
                output_selected_ = true;
            return applied;
        }

        int32_t Terminate() override {
            held_ = false;
            wanted_ = false;
            fallback_registered_ = false;
            external_callback_ = nullptr;
            output_selected_ = false;
            ++serial_;
            return device_->Terminate();
        }

        void ensure_fallback_transport([[maybe_unused]] std::string_view output) {
            if (external_callback_ || fallback_registered_ || device_->Playing())
                return;
            if (!device_->Initialized() && device_->Init() != 0)
                return;
            if (!output_selected_ && !device_->PlayoutIsInitialized()) {
#if !defined(__ANDROID__)
                // A new ADM can renumber desktop outputs. Android routing belongs to CallService.
                if (!output.empty() && output != kDefaultAudioDeviceId)
                    (void) select_device(false, output);
#endif
                if (!output_selected_) {
#if defined(WEBRTC_WIN)
                    (void) device_->SetPlayoutDevice(kDefaultDevice);
#else
                    (void) device_->SetPlayoutDevice(0u);
#endif
                    (void) device_->InitSpeaker();
                }
                bool stereo = false;
                if (device_->StereoPlayoutIsAvailable(&stereo) == 0)
                    (void) device_->SetStereoPlayout(stereo);
                output_selected_ = true;
            }
            if (device_->RegisterAudioCallback(&fallback_transport_) == 0)
                fallback_registered_ = true;
        }

        void play(std::chrono::milliseconds duration, std::string_view output) {
            LOG_INFO() << "[audio-context] context=notification event=play duration_ms=" << duration.count()
                       << " call_playout_wanted=" << wanted_ << " native_playing=" << device_->Playing();
            if (duration <= std::chrono::milliseconds::zero())
                return;
            ensure_fallback_transport(output);
            if ((!device_->PlayoutIsInitialized() && device_->InitPlayout() != 0) || start_output() != 0) {
                LOG_WARNING() << "Could not start notification audio";
                return;
            }
            held_ = true;
            const auto serial = ++serial_;
            // Keep the last chime audible after WebRTC closes the room's receive channels.
            worker_thread_->PostDelayedTask(
                webrtc::SafeTask(safety_.flag(), [this, serial] { check_finished(serial); }),
                webrtc::TimeDelta::Millis(duration.count()));
        }

        void check_finished(uint64_t serial) {
            if (serial != serial_)
                return;
            const auto tail = webrtc::TimeDelta::Millis(kNotificationPlayoutTail.count());
            // Scheduling delays can leave PCM unmixed after the WAV's nominal duration.
            if (player_->playing() && device_->Playing()) {
                worker_thread_->PostDelayedTask(
                    webrtc::SafeTask(safety_.flag(), [this, serial] { check_finished(serial); }),
                    tail);
                return;
            }
            worker_thread_->PostDelayedTask(webrtc::SafeTask(safety_.flag(), [this, serial] { release(serial); }),
                                            tail);
        }

        void release(uint64_t serial) {
            if (serial != serial_)
                return;
            held_ = false;
            LOG_INFO() << "[audio-context] context=notification event=release call_playout_wanted=" << wanted_
                       << " native_playing=" << device_->Playing();
            if (!wanted_) {
                device_->StopPlayout();
                if (fallback_registered_ && !external_callback_) {
                    device_->RegisterAudioCallback(nullptr);
                    fallback_registered_ = false;
                }
            }
        }

        webrtc::Thread* const worker_thread_;
        const std::shared_ptr<NotificationPlayer> player_;
        FallbackTransport fallback_transport_;
        webrtc::AudioTransport* external_callback_ = nullptr;
        bool fallback_registered_ = false;
        bool output_selected_ = false;
        bool wanted_ = false;
        bool held_ = false;
        uint64_t serial_ = 0;
        webrtc::ScopedTaskSafetyDetached safety_;
    };

    NotificationPlayout::NotificationPlayout(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
                                             webrtc::Thread* worker_thread,
                                             std::shared_ptr<NotificationPlayer> player)
        : impl_(webrtc::make_ref_counted<Impl>(std::move(device), worker_thread, std::move(player))) {}
    NotificationPlayout::~NotificationPlayout() = default;
    webrtc::scoped_refptr<webrtc::AudioDeviceModule> NotificationPlayout::device() const { return impl_; }
    std::optional<std::string> NotificationPlayout::select_device(bool recording, std::string_view id) {
        return impl_->select_device(recording, id);
    }
    void NotificationPlayout::play(std::chrono::milliseconds duration, std::string_view output) {
        impl_->play(duration, output);
    }
    bool NotificationPlayout::holding_default_output() const { return impl_->holding_default_output(); }

    webrtc::scoped_refptr<webrtc::AudioDeviceModule> open_platform_audio_device(const webrtc::Environment&) {
#if defined(__linux__) && !defined(__ANDROID__) && !defined(SYSAUDIO_STUB)
        if (!pulse_server_ready()) {
            return nullptr;
        }
#endif
        auto engine = sysaudio::AudioDeviceEngine::create();
        if (!engine || engine->backend_name() == "stub") {
            LOG_WARNING() << "No platform audio device on this system";
            return nullptr;
        }
        const auto backend = engine->backend_name();
        auto device = make_sysaudio_device(std::move(engine));
        if (!device) {
            LOG_WARNING() << "No platform audio device on this system";
            return nullptr;
        }
        if (const int32_t result = device->Init(); result != 0) {
            LOG_WARNING() << "Platform audio device failed to initialise (rc=" << result << ")";
            return nullptr;
        }
        LOG_INFO() << "Native sysaudio device ready (backend=" << backend << ")";
        return device;
    }

    webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    restartable_audio_device(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
                             std::function<webrtc::scoped_refptr<webrtc::AudioDeviceModule>()> create) {
        return webrtc::make_ref_counted<RestartableAudioDevice>(std::move(device), std::move(create));
    }

    webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    guard_stream_starts(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device,
                        webrtc::Thread* worker_thread,
                        StreamStartBackoff backoff) {
        if (!device || !worker_thread) {
            return device;
        }
        return webrtc::make_ref_counted<StreamStartGuard>(std::move(device), worker_thread, backoff);
    }

    class ThreadBoundAudioDevice : public webrtc::AudioDeviceModule {
    public:
        ThreadBoundAudioDevice(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device, webrtc::Thread* audio_thread)
            : device_(std::move(device))
            , thread_(audio_thread) {
            on_thread([this] {
                safety_ = std::make_unique<webrtc::ScopedTaskSafetyDetached>();
                safety_flag_ = safety_->flag();
                refresh_telemetry_on_thread();
            });
        }

        ~ThreadBoundAudioDevice() override {
            on_thread([this] {
                safety_.reset();
                device_ = nullptr;
            });
        }

        int32_t ActiveAudioLayer(AudioLayer* audio_layer) const override {
            return on_thread([this, audio_layer] { return device_->ActiveAudioLayer(audio_layer); });
        }
        int32_t RegisterAudioCallback(webrtc::AudioTransport* callback) override {
            return on_thread([this, callback] { return device_->RegisterAudioCallback(callback); });
        }
        int32_t Init() override {
            return on_thread([this] {
                const int32_t rc = device_->Init();
                refresh_telemetry_on_thread();
                return rc;
            });
        }
        int32_t Terminate() override {
            return on_thread([this] {
                const int32_t rc = device_->Terminate();
                refresh_telemetry_on_thread();
                return rc;
            });
        }
        bool Initialized() const override {
            return on_thread([this] { return device_->Initialized(); });
        }

        int16_t PlayoutDevices() override {
            return on_thread([this] { return device_->PlayoutDevices(); });
        }
        int16_t RecordingDevices() override {
            return on_thread([this] { return device_->RecordingDevices(); });
        }
        int32_t PlayoutDeviceName(uint16_t index,
                                  char name[webrtc::kAdmMaxDeviceNameSize],
                                  char guid[webrtc::kAdmMaxGuidSize]) override {
            return on_thread([this, index, name, guid] { return device_->PlayoutDeviceName(index, name, guid); });
        }
        int32_t RecordingDeviceName(uint16_t index,
                                    char name[webrtc::kAdmMaxDeviceNameSize],
                                    char guid[webrtc::kAdmMaxGuidSize]) override {
            return on_thread([this, index, name, guid] { return device_->RecordingDeviceName(index, name, guid); });
        }

        int32_t SetPlayoutDevice(uint16_t index) override {
            return on_thread([this, index] { return device_->SetPlayoutDevice(index); });
        }
        int32_t SetPlayoutDevice(WindowsDeviceType device) override {
            return on_thread([this, device] { return device_->SetPlayoutDevice(device); });
        }
        int32_t SetRecordingDevice(uint16_t index) override {
            return on_thread([this, index] { return device_->SetRecordingDevice(index); });
        }
        int32_t SetRecordingDevice(WindowsDeviceType device) override {
            return on_thread([this, device] { return device_->SetRecordingDevice(device); });
        }

        int32_t PlayoutIsAvailable(bool* available) override {
            return on_thread([this, available] { return device_->PlayoutIsAvailable(available); });
        }
        int32_t InitPlayout() override {
            return on_thread([this] {
                const int32_t rc = device_->InitPlayout();
                refresh_telemetry_on_thread();
                return rc;
            });
        }
        bool PlayoutIsInitialized() const override {
            return on_thread([this] { return device_->PlayoutIsInitialized(); });
        }
        int32_t RecordingIsAvailable(bool* available) override {
            return on_thread([this, available] { return device_->RecordingIsAvailable(available); });
        }
        int32_t InitRecording() override {
            return on_thread([this] {
                const int32_t rc = device_->InitRecording();
                refresh_telemetry_on_thread();
                return rc;
            });
        }
        bool RecordingIsInitialized() const override {
            return on_thread([this] { return device_->RecordingIsInitialized(); });
        }

        int32_t StartPlayout() override {
            return on_thread([this] {
                const int32_t rc = device_->StartPlayout();
                refresh_telemetry_on_thread();
                return rc;
            });
        }
        int32_t StopPlayout() override {
            return on_thread([this] {
                const int32_t rc = device_->StopPlayout();
                refresh_telemetry_on_thread();
                return rc;
            });
        }
        bool Playing() const override {
            return on_thread([this] { return device_->Playing(); });
        }
        int32_t StartRecording() override {
            return on_thread([this] {
                const int32_t rc = device_->StartRecording();
                refresh_telemetry_on_thread();
                return rc;
            });
        }
        int32_t StopRecording() override {
            return on_thread([this] {
                const int32_t rc = device_->StopRecording();
                refresh_telemetry_on_thread();
                return rc;
            });
        }
        bool Recording() const override {
            return on_thread([this] { return device_->Recording(); });
        }

        int32_t InitSpeaker() override {
            return on_thread([this] { return device_->InitSpeaker(); });
        }
        bool SpeakerIsInitialized() const override {
            return on_thread([this] { return device_->SpeakerIsInitialized(); });
        }
        int32_t InitMicrophone() override {
            return on_thread([this] { return device_->InitMicrophone(); });
        }
        bool MicrophoneIsInitialized() const override {
            return on_thread([this] { return device_->MicrophoneIsInitialized(); });
        }

        int32_t SpeakerVolumeIsAvailable(bool* available) override {
            return on_thread([this, available] { return device_->SpeakerVolumeIsAvailable(available); });
        }
        int32_t SetSpeakerVolume(uint32_t volume) override {
            return on_thread([this, volume] { return device_->SetSpeakerVolume(volume); });
        }
        int32_t SpeakerVolume(uint32_t* volume) const override {
            return on_thread([this, volume] { return device_->SpeakerVolume(volume); });
        }
        int32_t MaxSpeakerVolume(uint32_t* volume) const override {
            return on_thread([this, volume] { return device_->MaxSpeakerVolume(volume); });
        }
        int32_t MinSpeakerVolume(uint32_t* volume) const override {
            return on_thread([this, volume] { return device_->MinSpeakerVolume(volume); });
        }

        int32_t MicrophoneVolumeIsAvailable(bool* available) override {
            return on_thread([this, available] { return device_->MicrophoneVolumeIsAvailable(available); });
        }
        int32_t SetMicrophoneVolume(uint32_t volume) override {
            return on_thread([this, volume] { return device_->SetMicrophoneVolume(volume); });
        }
        int32_t MicrophoneVolume(uint32_t* volume) const override {
            return on_thread([this, volume] { return device_->MicrophoneVolume(volume); });
        }
        int32_t MaxMicrophoneVolume(uint32_t* volume) const override {
            return on_thread([this, volume] { return device_->MaxMicrophoneVolume(volume); });
        }
        int32_t MinMicrophoneVolume(uint32_t* volume) const override {
            return on_thread([this, volume] { return device_->MinMicrophoneVolume(volume); });
        }

        int32_t SpeakerMuteIsAvailable(bool* available) override {
            return on_thread([this, available] { return device_->SpeakerMuteIsAvailable(available); });
        }
        int32_t SetSpeakerMute(bool enable) override {
            return on_thread([this, enable] { return device_->SetSpeakerMute(enable); });
        }
        int32_t SpeakerMute(bool* enabled) const override {
            return on_thread([this, enabled] { return device_->SpeakerMute(enabled); });
        }

        int32_t MicrophoneMuteIsAvailable(bool* available) override {
            return on_thread([this, available] { return device_->MicrophoneMuteIsAvailable(available); });
        }
        int32_t SetMicrophoneMute(bool enable) override {
            return on_thread([this, enable] { return device_->SetMicrophoneMute(enable); });
        }
        int32_t MicrophoneMute(bool* enabled) const override {
            return on_thread([this, enabled] { return device_->MicrophoneMute(enabled); });
        }

        int32_t StereoPlayoutIsAvailable(bool* available) const override {
            return on_thread([this, available] { return device_->StereoPlayoutIsAvailable(available); });
        }
        int32_t SetStereoPlayout(bool enable) override {
            return on_thread([this, enable] { return device_->SetStereoPlayout(enable); });
        }
        int32_t StereoPlayout(bool* enabled) const override {
            return on_thread([this, enabled] { return device_->StereoPlayout(enabled); });
        }
        int32_t StereoRecordingIsAvailable(bool* available) const override {
            return on_thread([this, available] { return device_->StereoRecordingIsAvailable(available); });
        }
        int32_t SetStereoRecording(bool enable) override {
            return on_thread([this, enable] { return device_->SetStereoRecording(enable); });
        }
        int32_t StereoRecording(bool* enabled) const override {
            return on_thread([this, enabled] { return device_->StereoRecording(enabled); });
        }

        // Telemetry queries are polled from WebRTC's network thread during active calls.
        // Serve cached snapshots off-thread and coalesce async refreshes on the audio thread
        // so a stalled OS audio daemon cannot block ICE, DTLS, or RTP processing.
        int32_t PlayoutDelay(uint16_t* delay_ms) const override {
            if (!delay_ms) {
                return -1;
            }
            if (thread_->IsCurrent()) {
                uint16_t delay = 0;
                const int32_t rc = device_->PlayoutDelay(&delay);
                cached_playout_delay_rc_.store(rc, std::memory_order_release);
                if (rc == 0) {
                    cached_playout_delay_ms_.store(delay, std::memory_order_release);
                    *delay_ms = delay;
                }
                return rc;
            }
            schedule_telemetry_refresh();
            const int32_t rc = cached_playout_delay_rc_.load(std::memory_order_acquire);
            if (rc == 0) {
                *delay_ms = cached_playout_delay_ms_.load(std::memory_order_acquire);
            }
            return rc;
        }

        bool BuiltInAECIsAvailable() const override {
            return on_thread([this] { return device_->BuiltInAECIsAvailable(); });
        }
        bool BuiltInAGCIsAvailable() const override {
            return on_thread([this] { return device_->BuiltInAGCIsAvailable(); });
        }
        bool BuiltInNSIsAvailable() const override {
            return on_thread([this] { return device_->BuiltInNSIsAvailable(); });
        }
        int32_t EnableBuiltInAEC(bool enable) override {
            return on_thread([this, enable] { return device_->EnableBuiltInAEC(enable); });
        }
        int32_t EnableBuiltInAGC(bool enable) override {
            return on_thread([this, enable] { return device_->EnableBuiltInAGC(enable); });
        }
        int32_t EnableBuiltInNS(bool enable) override {
            return on_thread([this, enable] { return device_->EnableBuiltInNS(enable); });
        }

        int32_t GetPlayoutUnderrunCount() const override {
            if (thread_->IsCurrent()) {
                const int32_t count = device_->GetPlayoutUnderrunCount();
                cached_underrun_count_.store(count, std::memory_order_release);
                return count;
            }
            schedule_telemetry_refresh();
            return cached_underrun_count_.load(std::memory_order_acquire);
        }

        std::optional<Stats> GetStats() const override {
            if (thread_->IsCurrent()) {
                auto stats = device_->GetStats();
                std::scoped_lock lock(stats_mutex_);
                cached_stats_ = stats;
                return stats;
            }
            schedule_telemetry_refresh();
            std::scoped_lock lock(stats_mutex_);
            return cached_stats_;
        }

    private:
        template<typename Fn>
        auto on_thread(Fn&& fn) const -> decltype(fn()) {
            if (thread_->IsCurrent()) {
                return fn();
            }
            return thread_->BlockingCall(std::forward<Fn>(fn));
        }

        void refresh_telemetry_on_thread() const {
            if (!device_ || !device_->Initialized()) {
                return;
            }
            uint16_t delay = 0;
            const int32_t delay_rc = device_->PlayoutDelay(&delay);
            cached_playout_delay_rc_.store(delay_rc, std::memory_order_release);
            if (delay_rc == 0) {
                cached_playout_delay_ms_.store(delay, std::memory_order_release);
            }
            cached_underrun_count_.store(device_->GetPlayoutUnderrunCount(), std::memory_order_release);
            auto stats = device_->GetStats();
            std::scoped_lock lock(stats_mutex_);
            cached_stats_ = std::move(stats);
        }

        void schedule_telemetry_refresh() const {
            if (refresh_pending_.exchange(true, std::memory_order_acq_rel)) {
                return;
            }
            if (!safety_flag_) {
                refresh_pending_.store(false, std::memory_order_release);
                return;
            }
            thread_->PostTask(webrtc::SafeTask(safety_flag_, [this] {
                refresh_telemetry_on_thread();
                refresh_pending_.store(false, std::memory_order_release);
            }));
        }

        webrtc::scoped_refptr<webrtc::AudioDeviceModule> device_;
        webrtc::Thread* const thread_;
        std::unique_ptr<webrtc::ScopedTaskSafetyDetached> safety_;
        webrtc::scoped_refptr<webrtc::PendingTaskSafetyFlag> safety_flag_;
        mutable std::atomic<bool> refresh_pending_{false};
        mutable std::atomic<int32_t> cached_playout_delay_rc_{-1};
        mutable std::atomic<uint16_t> cached_playout_delay_ms_{0};
        mutable std::atomic<int32_t> cached_underrun_count_{-1};
        mutable std::mutex stats_mutex_;
        mutable std::optional<Stats> cached_stats_;
    };

    webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    with_injected_capture(webrtc::scoped_refptr<webrtc::AudioDeviceModule> playout,
                          webrtc::scoped_refptr<webrtc::AudioDeviceModule> capture) {
        if (!playout || !capture) {
            return nullptr;
        }
        return webrtc::make_ref_counted<InjectedCaptureDevice>(std::move(playout), std::move(capture));
    }

    webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    bind_audio_device_to_thread(webrtc::scoped_refptr<webrtc::AudioDeviceModule> device, webrtc::Thread* audio_thread) {
        if (!device || !audio_thread) {
            return device;
        }
        return webrtc::make_ref_counted<ThreadBoundAudioDevice>(std::move(device), audio_thread);
    }

} // namespace driscord::media::detail
