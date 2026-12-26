#pragma once

#include "media/audio/devices/selection_state.hpp"
#include "media/audio/microphone/test_state.hpp"
#include "media/audio/microphone/voice_processing.hpp"
#include "media/audio/settings.hpp"
#include "media/audio/voice_mode.hpp"
#include "media/runtime.hpp"
#include "utils/delayed_worker.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace driscord::media {

    class AudioControls final {
    public:
        struct Callbacks {
            std::function<void(AudioSettings)> on_settings_changed;
            std::function<void(AudioDevices)> on_devices_listed;
            std::function<void(AudioDirection, std::string, std::optional<std::string>)> on_device_applied;
            std::function<void(std::optional<AudioDirection>, std::string)> on_refused_choice_changed;
            std::function<void(MicrophoneTestState)> on_microphone_test_changed;
            std::function<void(handlers::VoiceMode, handlers::VoiceMode)> on_own_voice_changed;
            std::function<void()> on_playback_changed;
            std::function<void(const AudioProcessingSettings&)> on_processing_changed;
        };

        AudioControls(WebRtcRuntime& voice_runtime, Callbacks callbacks);
        ~AudioControls();

        AudioControls(const AudioControls&) = delete;
        AudioControls& operator=(const AudioControls&) = delete;

        void shutdown();

        void load(AudioSettings settings);
        [[nodiscard]] AudioSettings settings() const;
        void set_master_volume(float volume);
        void set_notification_volume(float volume);
        void set_input_volume(float gain);
        void set_input_sensitivity(float threshold_dbfs);
        void set_rnnoise_threshold(float percent);
        void update_processing(const std::function<void(AudioProcessingSettings&)>& change);

        [[nodiscard]] AudioDevices devices() const;
        [[nodiscard]] std::optional<AudioDirection> refused_device_choice(std::string& requested) const;
        void refresh_devices();
        void choose_input_device(std::string id);
        void choose_output_device(std::string id);

        [[nodiscard]] handlers::VoiceMode voice() const;
        [[nodiscard]] VoicePreferences voice_preferences() const;
        void load_voice(VoicePreferences preferences);
        [[nodiscard]] LocalVoiceState local_voice_state() const;
        handlers::VoiceMode toggle_mute();
        handlers::VoiceMode toggle_deafen();
        void play_notification(NotificationSound sound);
        void ring(std::chrono::milliseconds duration, Ringtone tone = Ringtone::Incoming);
        void stop_ringing();
        void play_soundboard(std::vector<int16_t> samples, float volume);
        void set_soundboard_volume(float volume);
        void stop_soundboard();
        void set_publishing_allowed(bool allowed);
        void set_push_to_talk(bool enabled, bool held);
        [[nodiscard]] float input_level_dbfs() const;
        [[nodiscard]] bool input_gate_open() const;
        [[nodiscard]] bool speaking() const;

        [[nodiscard]] MicrophoneTestState microphone_test() const;
        void request_microphone_test(bool on);

    private:
        struct View;

        void publish_locked();
        [[nodiscard]] std::shared_ptr<const View> view() const;
        template<typename Callback, typename... Args>
        void notify(Callback callback, Args... args) {
            if (callback) {
                worker_.schedule([callback = std::move(callback), ... args = std::move(args)] { callback(args...); });
            }
        }

        void notify_settings();
        void notify_devices_listed();
        void notify_refused_choice();
        void notify_own_voice();
        void notify_microphone_test();
        void notify_processing();

        void sync_settings_on_worker();
        void apply_on_worker(const AudioSettings& next, float soundboard_volume);
        void change_settings(const std::function<void(AudioSettings&)>& change);
        void choose_device(AudioDirection direction, std::string id);
        void reopen_device(AudioDirection direction);
        handlers::VoiceMode change_voice(handlers::VoiceMode (OwnVoice::*toggle)());
        void run_microphone_test(bool on, uint64_t request);
        bool change_microphone_test_locked(void (MicrophoneTestRequests::*change)());
        [[nodiscard]] LocalVoiceState local_voice_locked() const;

        WebRtcRuntime& voice_runtime_;
        const Callbacks callbacks_;

        mutable std::mutex state_mutex_;
        AudioSettings settings_;
        DeviceSelection devices_;
        OwnVoice own_voice_;
        bool publishing_allowed_ = true;
        float soundboard_volume_ = 1;
        bool push_to_talk_enabled_ = false;
        bool push_to_talk_held_ = false;
        MicrophoneTestRequests microphone_test_;
        std::shared_ptr<const View> view_;

        AudioSettings applied_settings_;
        utils::DelayedWorker worker_;
        utils::DelayedWorker device_worker_;
    };

} // namespace driscord::media
