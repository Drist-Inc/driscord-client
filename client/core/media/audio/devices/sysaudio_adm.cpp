#include "media/audio/devices/sysaudio_adm.hpp"

#include "media/media_config.hpp"
#include "media/types.hpp"

#include "api/make_ref_counted.h"

#include "utils/log.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_set>
#include <utility>

namespace {
    using driscord::media::kDefaultAudioDeviceId;
    using driscord::media::kDefaultAudioDeviceName;
    using driscord::media::kSampleRateHz;
    using driscord::media::detail::SysaudioDeviceModule;

#if defined(WEBRTC_WIN)
    constexpr bool kPrependDefaultEntry = false;
#else
    constexpr bool kPrependDefaultEntry = true;
#endif

    struct SysaudioRegistry {
        std::mutex mutex;
        std::unordered_set<const webrtc::AudioDeviceModule*> instances;
    };

    SysaudioRegistry& sysaudio_registry() {
        static SysaudioRegistry registry;
        return registry;
    }

    void register_sysaudio_instance(const SysaudioDeviceModule* instance) {
        auto& reg = sysaudio_registry();
        std::scoped_lock lock(reg.mutex);
        reg.instances.insert(instance);
    }

    void unregister_sysaudio_instance(const SysaudioDeviceModule* instance) {
        auto& reg = sysaudio_registry();
        std::scoped_lock lock(reg.mutex);
        reg.instances.erase(instance);
    }

    const SysaudioDeviceModule* find_sysaudio_instance(const webrtc::AudioDeviceModule* adm) {
        auto& reg = sysaudio_registry();
        std::scoped_lock lock(reg.mutex);
        return reg.instances.contains(adm) ? static_cast<const SysaudioDeviceModule*>(adm) : nullptr;
    }

    void copy_cstr(char* dst, size_t dst_size, std::string_view src) noexcept {
        if (!dst || dst_size == 0) {
            return;
        }
        const size_t count = std::min(src.size(), dst_size - 1);
        if (count > 0) {
            std::memcpy(dst, src.data(), count);
        }
        dst[count] = '\0';
    }

    std::string normalize_device_id(std::string_view id) {
        if (id.empty()) {
            return std::string(kDefaultAudioDeviceId);
        }
        return std::string(id);
    }

    class DummyAudioDevice : public webrtc::webrtc_impl::AudioDeviceModuleDefault<webrtc::AudioDeviceModule> {
    public:
        int32_t ActiveAudioLayer(AudioLayer* audio_layer) const override {
            if (!audio_layer) {
                return -1;
            }
            *audio_layer = kDummyAudio;
            return 0;
        }

        int32_t Init() override {
            initialized_.store(true, std::memory_order_release);
            return 0;
        }

        int32_t Terminate() override {
            playing_.store(false, std::memory_order_release);
            recording_.store(false, std::memory_order_release);
            playout_initialized_.store(false, std::memory_order_release);
            recording_initialized_.store(false, std::memory_order_release);
            speaker_initialized_.store(false, std::memory_order_release);
            microphone_initialized_.store(false, std::memory_order_release);
            initialized_.store(false, std::memory_order_release);
            return 0;
        }

        bool Initialized() const override { return initialized_.load(std::memory_order_acquire); }

        int32_t
        PlayoutDeviceName(uint16_t, char[webrtc::kAdmMaxDeviceNameSize], char[webrtc::kAdmMaxGuidSize]) override {
            return -1;
        }

        int32_t
        RecordingDeviceName(uint16_t, char[webrtc::kAdmMaxDeviceNameSize], char[webrtc::kAdmMaxGuidSize]) override {
            return -1;
        }

        int32_t PlayoutIsAvailable(bool* available) override {
            if (!available) {
                return -1;
            }
            *available = true;
            return 0;
        }

        int32_t InitPlayout() override {
            playout_initialized_.store(true, std::memory_order_release);
            return 0;
        }

        bool PlayoutIsInitialized() const override { return playout_initialized_.load(std::memory_order_acquire); }

        int32_t RecordingIsAvailable(bool* available) override {
            if (!available) {
                return -1;
            }
            *available = true;
            return 0;
        }

        int32_t InitRecording() override {
            recording_initialized_.store(true, std::memory_order_release);
            return 0;
        }

        bool RecordingIsInitialized() const override { return recording_initialized_.load(std::memory_order_acquire); }

        int32_t StartPlayout() override {
            playing_.store(true, std::memory_order_release);
            return 0;
        }

        int32_t StopPlayout() override {
            playing_.store(false, std::memory_order_release);
            playout_initialized_.store(false, std::memory_order_release);
            return 0;
        }

        bool Playing() const override { return playing_.load(std::memory_order_acquire); }

        int32_t StartRecording() override {
            recording_.store(true, std::memory_order_release);
            return 0;
        }

        int32_t StopRecording() override {
            recording_.store(false, std::memory_order_release);
            recording_initialized_.store(false, std::memory_order_release);
            return 0;
        }

        bool Recording() const override { return recording_.load(std::memory_order_acquire); }

        int32_t InitSpeaker() override {
            speaker_initialized_.store(true, std::memory_order_release);
            return 0;
        }

        bool SpeakerIsInitialized() const override { return speaker_initialized_.load(std::memory_order_acquire); }

        int32_t InitMicrophone() override {
            microphone_initialized_.store(true, std::memory_order_release);
            return 0;
        }

        bool MicrophoneIsInitialized() const override {
            return microphone_initialized_.load(std::memory_order_acquire);
        }

        int32_t StereoPlayoutIsAvailable(bool* available) const override {
            if (!available) {
                return -1;
            }
            *available = true;
            return 0;
        }

        int32_t SetStereoPlayout(bool enable) override {
            stereo_playout_.store(enable, std::memory_order_release);
            return 0;
        }

        int32_t StereoPlayout(bool* enabled) const override {
            if (!enabled) {
                return -1;
            }
            *enabled = stereo_playout_.load(std::memory_order_acquire);
            return 0;
        }

        int32_t StereoRecordingIsAvailable(bool* available) const override {
            if (!available) {
                return -1;
            }
            *available = true;
            return 0;
        }

        int32_t SetStereoRecording(bool enable) override {
            stereo_recording_.store(enable, std::memory_order_release);
            return 0;
        }

        int32_t StereoRecording(bool* enabled) const override {
            if (!enabled) {
                return -1;
            }
            *enabled = stereo_recording_.load(std::memory_order_acquire);
            return 0;
        }

        int32_t PlayoutDelay(uint16_t* delay_ms) const override {
            if (!delay_ms) {
                return -1;
            }
            *delay_ms = 0;
            return 0;
        }

    private:
        std::atomic<bool> initialized_{false};
        std::atomic<bool> playout_initialized_{false};
        std::atomic<bool> recording_initialized_{false};
        std::atomic<bool> playing_{false};
        std::atomic<bool> recording_{false};
        std::atomic<bool> speaker_initialized_{false};
        std::atomic<bool> microphone_initialized_{false};
        std::atomic<bool> stereo_playout_{true};
        std::atomic<bool> stereo_recording_{false};
    };

} // namespace

namespace driscord::media::detail {

    void SysaudioDeviceModule::CallbackDrain::enter() noexcept { in_flight.fetch_add(1, std::memory_order_seq_cst); }

    void SysaudioDeviceModule::CallbackDrain::leave() noexcept {
        if (in_flight.fetch_sub(1, std::memory_order_seq_cst) == 1 && waiters.load(std::memory_order_seq_cst) > 0) {
            in_flight.notify_all();
        }
    }

    void SysaudioDeviceModule::CallbackDrain::wait_idle() noexcept {
        waiters.fetch_add(1, std::memory_order_seq_cst);
        for (;;) {
            const uint32_t count = in_flight.load(std::memory_order_seq_cst);
            if (count == 0) {
                break;
            }
            in_flight.wait(count, std::memory_order_acquire);
        }
        waiters.fetch_sub(1, std::memory_order_release);
    }

    SysaudioDeviceModule::SysaudioDeviceModule(std::unique_ptr<sysaudio::AudioDeviceEngine> engine)
        : engine_(std::move(engine))
        , selected_output_id_(kDefaultAudioDeviceId)
        , selected_input_id_(kDefaultAudioDeviceId) {
        register_sysaudio_instance(this);
    }

    SysaudioDeviceModule::~SysaudioDeviceModule() {
        unregister_sysaudio_instance(this);
        (void) Terminate();
    }

    int32_t SysaudioDeviceModule::ActiveAudioLayer(AudioLayer* audio_layer) const {
        if (!audio_layer) {
            return -1;
        }
        *audio_layer = kPlatformDefaultAudio;
        return 0;
    }

    int32_t SysaudioDeviceModule::RegisterAudioCallback(webrtc::AudioTransport* audio_callback) {
        std::scoped_lock lock(control_mutex_);
        auto* const previous = audio_transport_.exchange(audio_callback, std::memory_order_seq_cst);
        if (previous != nullptr && previous != audio_callback) {
            playout_drain_.wait_idle();
            capture_drain_.wait_idle();
        }
        return 0;
    }

    int32_t SysaudioDeviceModule::Init() {
        std::scoped_lock lock(control_mutex_);
        if (!engine_) {
            return -1;
        }
        initialized_.store(true, std::memory_order_release);
        return 0;
    }

    int32_t SysaudioDeviceModule::Terminate() {
        std::scoped_lock lock(control_mutex_);
        playout_active_.store(false, std::memory_order_seq_cst);
        recording_active_.store(false, std::memory_order_seq_cst);

        if (engine_) {
            engine_->stop_output();
            engine_->stop_input();
        }

        playout_drain_.wait_idle();
        capture_drain_.wait_idle();

        playout_initialized_.store(false, std::memory_order_release);
        recording_initialized_.store(false, std::memory_order_release);
        speaker_initialized_.store(false, std::memory_order_release);
        microphone_initialized_.store(false, std::memory_order_release);
        initialized_.store(false, std::memory_order_release);
        return 0;
    }

    bool SysaudioDeviceModule::Initialized() const { return initialized_.load(std::memory_order_acquire); }

    int16_t SysaudioDeviceModule::PlayoutDevices() { return refresh_devices(sysaudio::AudioDirection::Output); }

    int16_t SysaudioDeviceModule::RecordingDevices() { return refresh_devices(sysaudio::AudioDirection::Input); }

    int32_t SysaudioDeviceModule::PlayoutDeviceName(uint16_t index,
                                                    char name[webrtc::kAdmMaxDeviceNameSize],
                                                    char guid[webrtc::kAdmMaxGuidSize]) {
        return copy_device_name(sysaudio::AudioDirection::Output, index, name, guid);
    }

    int32_t SysaudioDeviceModule::RecordingDeviceName(uint16_t index,
                                                      char name[webrtc::kAdmMaxDeviceNameSize],
                                                      char guid[webrtc::kAdmMaxGuidSize]) {
        return copy_device_name(sysaudio::AudioDirection::Input, index, name, guid);
    }

    int32_t SysaudioDeviceModule::SetPlayoutDevice(uint16_t index) {
        return select_device_by_index(sysaudio::AudioDirection::Output, index);
    }

    int32_t SysaudioDeviceModule::SetPlayoutDevice(WindowsDeviceType device) {
        switch (device) {
            case kDefaultDevice:
            case kDefaultCommunicationDevice:
                return select_device_id(sysaudio::AudioDirection::Output, kDefaultAudioDeviceId);
        }
        LOG_ERROR() << "SysaudioDeviceModule: unknown playout WindowsDeviceType " << static_cast<int>(device);
        return -1;
    }

    int32_t SysaudioDeviceModule::SetRecordingDevice(uint16_t index) {
        return select_device_by_index(sysaudio::AudioDirection::Input, index);
    }

    int32_t SysaudioDeviceModule::SetRecordingDevice(WindowsDeviceType device) {
        switch (device) {
            case kDefaultDevice:
            case kDefaultCommunicationDevice:
                return select_device_id(sysaudio::AudioDirection::Input, kDefaultAudioDeviceId);
        }
        LOG_ERROR() << "SysaudioDeviceModule: unknown recording WindowsDeviceType " << static_cast<int>(device);
        return -1;
    }

    int32_t SysaudioDeviceModule::PlayoutIsAvailable(bool* available) {
        if (!available) {
            return -1;
        }
        *available = initialized_.load(std::memory_order_acquire);
        return 0;
    }

    int32_t SysaudioDeviceModule::InitPlayout() {
        std::scoped_lock lock(control_mutex_);
        if (!initialized_.load(std::memory_order_acquire)) {
            return -1;
        }
        playout_initialized_.store(true, std::memory_order_release);
        return 0;
    }

    bool SysaudioDeviceModule::PlayoutIsInitialized() const {
        return playout_initialized_.load(std::memory_order_acquire);
    }

    int32_t SysaudioDeviceModule::RecordingIsAvailable(bool* available) {
        if (!available) {
            return -1;
        }
        *available = initialized_.load(std::memory_order_acquire);
        return 0;
    }

    int32_t SysaudioDeviceModule::InitRecording() {
        std::scoped_lock lock(control_mutex_);
        if (!initialized_.load(std::memory_order_acquire)) {
            return -1;
        }
        recording_initialized_.store(true, std::memory_order_release);
        return 0;
    }

    bool SysaudioDeviceModule::RecordingIsInitialized() const {
        return recording_initialized_.load(std::memory_order_acquire);
    }

    int32_t SysaudioDeviceModule::StartPlayout() {
        std::scoped_lock lock(control_mutex_);
        if (!initialized_.load(std::memory_order_acquire) || !playout_initialized_.load(std::memory_order_acquire) ||
            !engine_) {
            return -1;
        }
        if (playout_active_.load(std::memory_order_acquire) && engine_->output_running()) {
            return 0;
        }

        const sysaudio::AudioStreamConfig config{
            .sample_rate_hz = kSampleRateHz,
            .channels = stereo_playout_.load(std::memory_order_acquire) ? size_t{2} : size_t{1},
        };
        playout_active_.store(true, std::memory_order_release);
        const bool started =
            engine_->start_output(selected_output_id_, config, [this](sysaudio::AudioPlayoutRequest request) -> size_t {
                return on_playout_request(request);
            });
        if (!started) {
            playout_active_.store(false, std::memory_order_seq_cst);
            playout_drain_.wait_idle();
            return -1;
        }
        return 0;
    }

    int32_t SysaudioDeviceModule::StopPlayout() {
        std::scoped_lock lock(control_mutex_);
        playout_active_.store(false, std::memory_order_seq_cst);
        if (engine_) {
            engine_->stop_output();
        }
        playout_drain_.wait_idle();
        playout_initialized_.store(false, std::memory_order_release);
        return 0;
    }

    bool SysaudioDeviceModule::Playing() const {
        return playout_active_.load(std::memory_order_acquire) && engine_ && engine_->output_running();
    }

    int32_t SysaudioDeviceModule::StartRecording() {
        std::scoped_lock lock(control_mutex_);
        if (!initialized_.load(std::memory_order_acquire) || !recording_initialized_.load(std::memory_order_acquire) ||
            !engine_) {
            return -1;
        }
        if (recording_active_.load(std::memory_order_acquire) && engine_->input_running()) {
            return 0;
        }

        const sysaudio::AudioStreamConfig config{
            .sample_rate_hz = kSampleRateHz,
            .channels = stereo_recording_.load(std::memory_order_acquire) ? size_t{2} : size_t{1},
        };
        recording_active_.store(true, std::memory_order_release);
        const bool started =
            engine_->start_input(selected_input_id_, config, [this](const sysaudio::AudioCaptureFrame& frame) {
                on_capture_frame(frame);
            });
        if (!started) {
            recording_active_.store(false, std::memory_order_seq_cst);
            capture_drain_.wait_idle();
            return -1;
        }
        return 0;
    }

    int32_t SysaudioDeviceModule::StopRecording() {
        std::scoped_lock lock(control_mutex_);
        recording_active_.store(false, std::memory_order_seq_cst);
        if (engine_) {
            engine_->stop_input();
        }
        capture_drain_.wait_idle();
        recording_initialized_.store(false, std::memory_order_release);
        return 0;
    }

    bool SysaudioDeviceModule::Recording() const {
        return recording_active_.load(std::memory_order_acquire) && engine_ && engine_->input_running();
    }

    int32_t SysaudioDeviceModule::InitSpeaker() {
        if (!initialized_.load(std::memory_order_acquire)) {
            return -1;
        }
        speaker_initialized_.store(true, std::memory_order_release);
        return 0;
    }

    bool SysaudioDeviceModule::SpeakerIsInitialized() const {
        return speaker_initialized_.load(std::memory_order_acquire);
    }

    int32_t SysaudioDeviceModule::InitMicrophone() {
        if (!initialized_.load(std::memory_order_acquire)) {
            return -1;
        }
        microphone_initialized_.store(true, std::memory_order_release);
        return 0;
    }

    bool SysaudioDeviceModule::MicrophoneIsInitialized() const {
        return microphone_initialized_.load(std::memory_order_acquire);
    }

    int32_t SysaudioDeviceModule::SpeakerVolumeIsAvailable(bool* available) {
        if (!available) {
            return -1;
        }
        *available = false;
        return 0;
    }

    int32_t SysaudioDeviceModule::MicrophoneVolumeIsAvailable(bool* available) {
        if (!available) {
            return -1;
        }
        *available = false;
        return 0;
    }

    int32_t SysaudioDeviceModule::SpeakerMuteIsAvailable(bool* available) {
        if (!available) {
            return -1;
        }
        *available = false;
        return 0;
    }

    int32_t SysaudioDeviceModule::MicrophoneMuteIsAvailable(bool* available) {
        if (!available) {
            return -1;
        }
        *available = false;
        return 0;
    }

    int32_t SysaudioDeviceModule::StereoPlayoutIsAvailable(bool* available) const {
        if (!available) {
            return -1;
        }
        *available = true;
        return 0;
    }

    int32_t SysaudioDeviceModule::SetStereoPlayout(bool enable) {
        stereo_playout_.store(enable, std::memory_order_release);
        return 0;
    }

    int32_t SysaudioDeviceModule::StereoPlayout(bool* enabled) const {
        if (!enabled) {
            return -1;
        }
        *enabled = stereo_playout_.load(std::memory_order_acquire);
        return 0;
    }

    int32_t SysaudioDeviceModule::StereoRecordingIsAvailable(bool* available) const {
        if (!available) {
            return -1;
        }
        *available = true;
        return 0;
    }

    int32_t SysaudioDeviceModule::SetStereoRecording(bool enable) {
        stereo_recording_.store(enable, std::memory_order_release);
        return 0;
    }

    int32_t SysaudioDeviceModule::StereoRecording(bool* enabled) const {
        if (!enabled) {
            return -1;
        }
        *enabled = stereo_recording_.load(std::memory_order_acquire);
        return 0;
    }

    int32_t SysaudioDeviceModule::PlayoutDelay(uint16_t* delay_ms) const {
        if (!delay_ms) {
            return -1;
        }
        const uint32_t delay = engine_ ? engine_->playout_delay_ms() : 0;
        *delay_ms = static_cast<uint16_t>(std::min<uint32_t>(delay, std::numeric_limits<uint16_t>::max()));
        return 0;
    }

    bool SysaudioDeviceModule::BuiltInAECIsAvailable() const { return false; }

    bool SysaudioDeviceModule::BuiltInAGCIsAvailable() const { return false; }

    bool SysaudioDeviceModule::BuiltInNSIsAvailable() const { return false; }

    int32_t SysaudioDeviceModule::EnableBuiltInAEC(bool) { return -1; }

    int32_t SysaudioDeviceModule::EnableBuiltInAGC(bool) { return -1; }

    int32_t SysaudioDeviceModule::EnableBuiltInNS(bool) { return -1; }

    int32_t SysaudioDeviceModule::GetPlayoutUnderrunCount() const {
        if (!engine_) {
            return -1;
        }
        const uint64_t underruns = engine_->output_stats().underruns;
        return static_cast<int32_t>(
            std::min<uint64_t>(underruns, static_cast<uint64_t>(std::numeric_limits<int32_t>::max())));
    }

    std::optional<webrtc::AudioDeviceModule::Stats> SysaudioDeviceModule::GetStats() const {
        if (!engine_) {
            return std::nullopt;
        }
        const auto in = engine_->input_stats();
        const auto out = engine_->output_stats();

        Stats stats{};
        stats.synthesized_samples_events = out.underruns;
        stats.total_samples_count = out.frames;
        stats.total_samples_duration_s = static_cast<double>(out.frames) / static_cast<double>(kSampleRateHz);
        stats.total_playout_delay_s = (static_cast<double>(out.delay_ms) / 1000.0) * stats.total_samples_duration_s;

        stats.dropped_samples_events = in.overruns;
        stats.total_capture_samples_count = in.frames;
        stats.total_capture_samples_duration_s = static_cast<double>(in.frames) / static_cast<double>(kSampleRateHz);
        stats.total_capture_delay_s =
            (static_cast<double>(in.delay_ms) / 1000.0) * stats.total_capture_samples_duration_s;
        return stats;
    }

    bool SysaudioDeviceModule::output_on_default_device() const {
        return engine_ && engine_->output_on_default_device();
    }

    std::string SysaudioDeviceModule::backend_name() const { return engine_ ? engine_->backend_name() : std::string{}; }

    int16_t SysaudioDeviceModule::refresh_devices(sysaudio::AudioDirection direction) {
        if (!engine_) {
            return 0;
        }

        const auto listed = engine_->list_devices(direction);
        std::vector<CachedDevice> next;
        if (!listed.empty()) {
            next.reserve(listed.size() + (kPrependDefaultEntry ? 1u : 0u));
            if (kPrependDefaultEntry) {
                const auto default_it =
                    std::ranges::find_if(listed, [](const sysaudio::AudioDeviceInfo& info) { return info.is_default; });
                std::string default_name = (default_it != listed.end() && !default_it->name.empty())
                                               ? default_it->name
                                               : std::string(kDefaultAudioDeviceName);
                next.push_back(CachedDevice{
                    .id = std::string(kDefaultAudioDeviceId),
                    .name = std::move(default_name),
                    .is_default_entry = true,
                });
            }

            const size_t max_devices = static_cast<size_t>(std::numeric_limits<int16_t>::max());
            for (const auto& device : listed) {
                if (next.size() >= max_devices) {
                    break;
                }
                next.push_back(CachedDevice{
                    .id = device.id,
                    .name = device.name,
                    .is_default_entry = false,
                });
            }
        }

        std::scoped_lock lock(control_mutex_);
        auto& cache = (direction == sysaudio::AudioDirection::Input) ? recording_devices_ : playout_devices_;
        auto& populated =
            (direction == sysaudio::AudioDirection::Input) ? recording_devices_populated_ : playout_devices_populated_;
        cache = std::move(next);
        populated = true;
        return static_cast<int16_t>(cache.size());
    }

    int32_t SysaudioDeviceModule::copy_device_name(sysaudio::AudioDirection direction,
                                                   uint16_t index,
                                                   char name[webrtc::kAdmMaxDeviceNameSize],
                                                   char guid[webrtc::kAdmMaxGuidSize]) const {
        if (!name) {
            return -1;
        }
        std::scoped_lock lock(control_mutex_);
        const auto& cache = (direction == sysaudio::AudioDirection::Input) ? recording_devices_ : playout_devices_;
        if (index >= cache.size()) {
            return -1;
        }

        const auto& device = cache[index];
        copy_cstr(name, webrtc::kAdmMaxDeviceNameSize, device.name);
        if (guid) {
            copy_cstr(guid, webrtc::kAdmMaxGuidSize, device.is_default_entry ? std::string_view{} : device.id);
        }
        return 0;
    }

    int32_t SysaudioDeviceModule::select_device_by_index(sysaudio::AudioDirection direction, uint16_t index) {
        if (!initialized_.load(std::memory_order_acquire)) {
            return -1;
        }

        if (kPrependDefaultEntry && index == 0) {
            return select_device_id(direction, kDefaultAudioDeviceId);
        }

        bool needs_refresh = false;
        {
            std::scoped_lock lock(control_mutex_);
            const bool populated = (direction == sysaudio::AudioDirection::Input) ? recording_devices_populated_
                                                                                  : playout_devices_populated_;
            needs_refresh = !populated;
        }
        if (needs_refresh) {
            (void) refresh_devices(direction);
        }

        std::string target_id;
        {
            std::scoped_lock lock(control_mutex_);
            const auto& cache = (direction == sysaudio::AudioDirection::Input) ? recording_devices_ : playout_devices_;
            if (index >= cache.size()) {
                return -1;
            }
            target_id = cache[index].id;
        }
        return select_device_id(direction, target_id);
    }

    int32_t SysaudioDeviceModule::select_device_id(sysaudio::AudioDirection direction, std::string_view id) {
        if (!initialized_.load(std::memory_order_acquire) || !engine_) {
            return -1;
        }

        const std::string normalized = normalize_device_id(id);
        std::scoped_lock lock(control_mutex_);

        switch (direction) {
            case sysaudio::AudioDirection::Input: {
                const bool running = recording_active_.load(std::memory_order_acquire) && engine_->input_running();
                if (running && !engine_->set_input_device(normalized)) {
                    return -1;
                }
                selected_input_id_ = normalized;
                return 0;
            }
            case sysaudio::AudioDirection::Output: {
                const bool running = playout_active_.load(std::memory_order_acquire) && engine_->output_running();
                if (running && !engine_->set_output_device(normalized)) {
                    return -1;
                }
                selected_output_id_ = normalized;
                return 0;
            }
        }
        LOG_ERROR() << "SysaudioDeviceModule: unknown AudioDirection " << static_cast<int>(direction);
        return -1;
    }

    size_t SysaudioDeviceModule::on_playout_request(sysaudio::AudioPlayoutRequest request) {
        if (request.samples.empty() || request.channels == 0) {
            return 0;
        }
        if (!playout_active_.load(std::memory_order_acquire)) {
            std::ranges::fill(request.samples, int16_t{0});
            return 0;
        }

        struct DrainGuard final {
            CallbackDrain& drain;
            explicit DrainGuard(CallbackDrain& d) noexcept
                : drain(d) {
                drain.enter();
            }
            ~DrainGuard() noexcept { drain.leave(); }
            DrainGuard(const DrainGuard&) = delete;
            DrainGuard& operator=(const DrainGuard&) = delete;
        };

        DrainGuard guard(playout_drain_);
        if (!playout_active_.load(std::memory_order_seq_cst)) {
            std::ranges::fill(request.samples, int16_t{0});
            return 0;
        }
        auto* const transport = audio_transport_.load(std::memory_order_seq_cst);
        if (!transport) {
            std::ranges::fill(request.samples, int16_t{0});
            return 0;
        }

        const size_t frames = request.samples.size() / request.channels;
        if (frames == 0) {
            std::ranges::fill(request.samples, int16_t{0});
            return 0;
        }
        size_t samples_out = 0;
        int64_t elapsed_time_ms = 0;
        int64_t ntp_time_ms = 0;
        const int32_t rc = transport->NeedMorePlayData(frames,
                                                       request.channels * sizeof(int16_t),
                                                       request.channels,
                                                       static_cast<uint32_t>(request.sample_rate_hz),
                                                       request.samples.data(),
                                                       samples_out,
                                                       &elapsed_time_ms,
                                                       &ntp_time_ms);
        if (rc != 0) {
            std::ranges::fill(request.samples, int16_t{0});
            return 0;
        }

        const size_t frames_out = std::min(samples_out / request.channels, frames);
        if (frames_out < frames) {
            std::ranges::fill(request.samples.subspan(frames_out * request.channels), int16_t{0});
        }
        return frames_out;
    }

    void SysaudioDeviceModule::on_capture_frame(const sysaudio::AudioCaptureFrame& frame) {
        if (frame.samples.empty() || frame.channels == 0) {
            return;
        }
        if (!recording_active_.load(std::memory_order_acquire)) {
            return;
        }

        struct DrainGuard final {
            CallbackDrain& drain;
            explicit DrainGuard(CallbackDrain& d) noexcept
                : drain(d) {
                drain.enter();
            }
            ~DrainGuard() noexcept { drain.leave(); }
            DrainGuard(const DrainGuard&) = delete;
            DrainGuard& operator=(const DrainGuard&) = delete;
        };

        DrainGuard guard(capture_drain_);
        if (!recording_active_.load(std::memory_order_seq_cst)) {
            return;
        }
        auto* const transport = audio_transport_.load(std::memory_order_seq_cst);
        if (!transport) {
            return;
        }

        const size_t frames = frame.samples.size() / frame.channels;
        if (frames == 0) {
            return;
        }
        const uint64_t delay_sum = static_cast<uint64_t>(frame.delay_ms) + (engine_ ? engine_->playout_delay_ms() : 0);
        const uint32_t total_delay_ms =
            static_cast<uint32_t>(std::min<uint64_t>(delay_sum, std::numeric_limits<uint32_t>::max()));
        uint32_t new_mic_level = 0;
        (void) transport->RecordedDataIsAvailable(frame.samples.data(),
                                                  frames,
                                                  frame.channels * sizeof(int16_t),
                                                  frame.channels,
                                                  static_cast<uint32_t>(frame.sample_rate_hz),
                                                  total_delay_ms,
                                                  0,
                                                  0,
                                                  false,
                                                  new_mic_level,
                                                  frame.capture_time_ns);
    }

    webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    make_sysaudio_device(std::unique_ptr<sysaudio::AudioDeviceEngine> engine) {
        if (!engine) {
            return nullptr;
        }
        return webrtc::make_ref_counted<SysaudioDeviceModule>(std::move(engine));
    }

    webrtc::scoped_refptr<webrtc::AudioDeviceModule> make_dummy_audio_device() {
        return webrtc::make_ref_counted<DummyAudioDevice>();
    }

    bool sysaudio_output_on_default_device(const webrtc::AudioDeviceModule& adm) {
        const auto* const instance = find_sysaudio_instance(&adm);
        return instance && instance->output_on_default_device();
    }

} // namespace driscord::media::detail
