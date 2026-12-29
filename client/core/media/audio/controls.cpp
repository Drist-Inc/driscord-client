#include "media/audio/controls.hpp"

#include "media/audio/format.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <utility>

namespace {
    namespace media = driscord::media;

    std::string* device_of(media::AudioSettings& settings, media::AudioDirection direction) {
        switch (direction) {
            case media::AudioDirection::Input:
                return &settings.input_device;
            case media::AudioDirection::Output:
                return &settings.output_device;
        }
        LOG_ERROR() << "Audio: unknown device direction " << static_cast<int>(direction);
        return nullptr;
    }

    std::optional<std::string>
    open_device(media::WebRtcRuntime& runtime, media::AudioDirection direction, const std::string& id) {
        switch (direction) {
            case media::AudioDirection::Input:
                return runtime.set_recording_device(id);
            case media::AudioDirection::Output:
                return runtime.set_playout_device(id);
        }
        LOG_ERROR() << "Audio device chosen for an unknown direction " << static_cast<int>(direction);
        return std::nullopt;
    }

    enum class TestStart
    {
        Overtaken,
        Opened,
        Failed,
    };

    media::NotificationSound voice_notification(handlers::VoiceMode before, handlers::VoiceMode after) {
        switch (after) {
            case handlers::VoiceMode::Active:
                return before == handlers::VoiceMode::Deafened ? media::NotificationSound::Undeafen
                                                               : media::NotificationSound::MicrophoneUnmute;
            case handlers::VoiceMode::Muted:
                return before == handlers::VoiceMode::Deafened ? media::NotificationSound::Undeafen
                                                               : media::NotificationSound::MicrophoneMute;
            case handlers::VoiceMode::Deafened:
                return media::NotificationSound::Deafen;
            case handlers::VoiceMode::Unknown:
                break;
        }
        LOG_ERROR() << "Audio: unknown own voice " << static_cast<int>(after);
        return media::NotificationSound::MicrophoneMute;
    }
    void apply_runtime_settings(media::WebRtcRuntime& runtime, const media::AudioSettings& settings) {
        runtime.set_echo_cancellation(settings.processing.echo_cancellation);
        runtime.set_input_sensitivity(media::input_gate_threshold(settings));
        runtime.set_noise_suppression(settings.processing.noise_suppression);
        runtime.set_rnnoise_threshold(settings.rnnoise_threshold);
        runtime.set_input_gain(settings.input_volume);
        runtime.set_microphone_test_processing(settings.processing);
        runtime.set_microphone_test_volume(settings.master_volume);
    }
} // namespace

namespace driscord::media {

    struct AudioControls::View {
        AudioSettings settings;
        AudioDevices devices;
        std::optional<AudioDirection> refused_direction;
        std::string refused_requested;
        LocalVoiceState voice;
        MicrophoneTestState microphone_test = MicrophoneTestState::Off;
        uint64_t microphone_test_request = 0;
        VoicePreferences voice_preferences;
    };

    AudioControls::AudioControls(WebRtcRuntime& voice_runtime, Callbacks callbacks)
        : voice_runtime_(voice_runtime)
        , callbacks_(std::move(callbacks))
        , applied_settings_(settings_) {
        apply_runtime_settings(voice_runtime_, settings_);
        publish_locked();
    }

    AudioControls::~AudioControls() { shutdown(); }

    void AudioControls::shutdown() {
        worker_.stop();
        device_worker_.stop();
        if (voice_runtime_.microphone_test_active()) {
            voice_runtime_.stop_microphone_test();
            LOG_INFO() << "Microphone test stopped";
        }
    }

    void AudioControls::load(AudioSettings settings) {
        auto normalized = settings.normalized();
        {
            std::scoped_lock lock(state_mutex_);
            settings_ = normalized;
            (void) devices_.chose(settings_);
            publish_locked();
        }
        worker_.schedule([this,
                          input = normalized.input_device,
                          output = normalized.output_device,
                          echo = normalized.processing.echo_cancellation] {
            LOG_INFO() << "[audio-choice] event=settings-loaded input=\"" << input << "\" output=\"" << output
                       << "\" echo_cancellation=" << (echo ? "on" : "off") << " deferred_hardware_selection=1";
            sync_settings_on_worker();
            std::string chosen_input;
            std::string chosen_output;
            {
                std::scoped_lock lock(state_mutex_);
                chosen_input = settings_.input_device;
                chosen_output = settings_.output_device;
            }
            voice_runtime_.set_chosen_devices(chosen_input, chosen_output);
        });
    }

    AudioSettings AudioControls::settings() const { return view()->settings; }

    void AudioControls::set_master_volume(float volume) {
        change_settings([volume = clamp_gain(volume)](AudioSettings& settings) { settings.master_volume = volume; });
    }

    void AudioControls::set_notification_volume(float volume) {
        change_settings([volume = std::min(clamp_gain(volume), 1.0f)](AudioSettings& settings) {
            settings.notification_volume = volume;
        });
    }

    void AudioControls::set_input_volume(float gain) {
        change_settings([gain = clamp_gain(gain)](AudioSettings& settings) { settings.input_volume = gain; });
    }

    void AudioControls::set_input_sensitivity(float threshold_dbfs) {
        change_settings([threshold = clamp_input_sensitivity(threshold_dbfs)](AudioSettings& settings) {
            settings.input_sensitivity_dbfs = threshold;
        });
    }

    void AudioControls::set_rnnoise_threshold(float percent) {
        change_settings([percent = clamp_rnnoise_threshold(percent)](AudioSettings& settings) {
            settings.rnnoise_threshold = percent;
        });
    }

    void AudioControls::update_processing(const std::function<void(AudioProcessingSettings&)>& change) {
        change_settings([&change](AudioSettings& settings) { change(settings.processing); });
    }

    AudioDevices AudioControls::devices() const { return view()->devices; }

    std::optional<AudioDirection> AudioControls::refused_device_choice(std::string& requested) const {
        const auto seen = view();
        requested = seen->refused_requested;
        return seen->refused_direction;
    }

    void AudioControls::refresh_devices() {
        bool cleared_refused = false;
        {
            std::scoped_lock lock(state_mutex_);
            cleared_refused = devices_.refused(std::nullopt);
            if (cleared_refused) {
                publish_locked();
            }
        }
        worker_.schedule([this, cleared_refused] {
            if (cleared_refused) {
                notify_refused_choice();
            }
            device_worker_.schedule([this] {
                AudioDevices listed{
                    .inputs = voice_runtime_.recording_devices(),
                    .outputs = voice_runtime_.playout_devices(),
                };
                voice_runtime_.refresh_echo_reference();
                worker_.schedule([this, listed = std::move(listed)] {
                    std::vector<AudioDirection> to_reopen;
                    {
                        std::scoped_lock lock(state_mutex_);
                        to_reopen = devices_.listed(listed, settings_);
                        publish_locked();
                    }
                    for (const auto direction : to_reopen) {
                        reopen_device(direction);
                    }
                    notify_devices_listed();
                });
            });
        });
    }

    void AudioControls::choose_input_device(std::string id) { choose_device(AudioDirection::Input, std::move(id)); }

    void AudioControls::choose_output_device(std::string id) { choose_device(AudioDirection::Output, std::move(id)); }

    void AudioControls::choose_device(AudioDirection direction, std::string id) {
        bool cleared_refused = false;
        {
            std::scoped_lock lock(state_mutex_);
            cleared_refused = devices_.request(direction);
            if (cleared_refused) {
                publish_locked();
            }
        }
        worker_.schedule([this, direction, id = std::move(id), cleared_refused]() mutable {
            LOG_INFO() << "[audio-choice] event=user-request direction="
                       << (direction == AudioDirection::Input ? "input" : "output") << " desired=\"" << id << "\"";
            if (cleared_refused) {
                notify_refused_choice();
            }
            device_worker_.schedule([this, direction, id = std::move(id)]() mutable {
                auto applied = open_device(voice_runtime_, direction, id);
                worker_.schedule([this, direction, id = std::move(id), applied = std::move(applied)]() mutable {
                    LOG_INFO() << "[audio-choice] event=completed direction="
                               << (direction == AudioDirection::Input ? "input" : "output") << " desired=\"" << id
                               << "\" applied=\"" << applied.value_or("<failed>")
                               << "\" exact=" << (applied == std::optional(id));
                    bool settings_changed = false;
                    bool devices_changed = false;
                    bool refused_changed = false;
                    {
                        std::scoped_lock lock(state_mutex_);
                        auto* device = applied ? device_of(settings_, direction) : nullptr;
                        if (device) {
                            const auto before = settings_;
                            *device = *applied;
                            if (settings_ != before) {
                                settings_changed = true;
                                if (devices_.chose(settings_)) {
                                    devices_changed = true;
                                }
                            }
                        }
                        if (devices_.applied(direction, id, applied)) {
                            refused_changed = true;
                        }
                        publish_locked();
                    }
                    if (settings_changed) {
                        sync_settings_on_worker();
                        notify_settings();
                        if (devices_changed) {
                            notify_devices_listed();
                        }
                    }
                    notify(callbacks_.on_device_applied, direction, std::move(id), std::move(applied));
                    if (refused_changed) {
                        notify_refused_choice();
                    }
                });
            });
        });
    }

    void AudioControls::reopen_device(AudioDirection direction) {
        std::string id;
        {
            std::scoped_lock lock(state_mutex_);
            const auto* chosen = device_of(settings_, direction);
            if (!chosen) {
                return;
            }
            id = *chosen;
        }
        device_worker_.schedule([this, direction, id = std::move(id)]() mutable {
            auto applied = open_device(voice_runtime_, direction, id);
            LOG_INFO() << "[audio-choice] event=device-list-reopen direction="
                       << (direction == AudioDirection::Input ? "input" : "output") << " desired=\"" << id
                       << "\" applied=\"" << applied.value_or("<failed>") << "\"";
            LOG_INFO() << "Audio devices changed; reopened '" << id << "' as '" << applied.value_or("nothing") << "'";
            worker_.schedule([this, direction, id = std::move(id), applied = std::move(applied)]() mutable {
                bool refused_changed = false;
                {
                    std::scoped_lock lock(state_mutex_);
                    if (devices_.applied(direction, id, applied)) {
                        refused_changed = true;
                    }
                    publish_locked();
                }
                notify(callbacks_.on_device_applied, direction, std::move(id), std::move(applied));
                if (refused_changed) {
                    notify_refused_choice();
                }
            });
        });
    }

    handlers::VoiceMode AudioControls::voice() const { return view()->voice.voice; }

    void AudioControls::play_soundboard(std::vector<int16_t> samples, float volume) {
        const float clamped = std::min(clamp_gain(volume), 1.0f);
        {
            std::scoped_lock lock(state_mutex_);
            soundboard_volume_ = clamped;
        }
        worker_.schedule([this, samples = std::move(samples)]() mutable {
            handlers::VoiceMode current_voice = handlers::VoiceMode::Active;
            float gain = 0.0f;
            {
                std::scoped_lock lock(state_mutex_);
                current_voice = own_voice_.voice();
                gain = soundboard_volume_ * settings_.master_volume;
            }
            if (current_voice != handlers::VoiceMode::Deafened)
                voice_runtime_.play_soundboard(std::move(samples), gain);
        });
    }

    void AudioControls::set_soundboard_volume(float volume) {
        const float clamped = std::min(clamp_gain(volume), 1.0f);
        {
            std::scoped_lock lock(state_mutex_);
            soundboard_volume_ = clamped;
        }
        worker_.schedule([this] {
            float gain = 0.0f;
            {
                std::scoped_lock lock(state_mutex_);
                gain = soundboard_volume_ * settings_.master_volume;
            }
            voice_runtime_.set_soundboard_volume(gain);
        });
    }

    void AudioControls::stop_soundboard() {
        worker_.schedule([this] { voice_runtime_.stop_soundboard(); });
    }

    VoicePreferences AudioControls::voice_preferences() const { return view()->voice_preferences; }

    void AudioControls::load_voice(VoicePreferences preferences) {
        {
            std::scoped_lock lock(state_mutex_);
            if (own_voice_.preferences() == preferences)
                return;
            own_voice_.load(preferences);
            publish_locked();
        }
        worker_.schedule([this] {
            handlers::VoiceMode current_voice = handlers::VoiceMode::Active;
            {
                std::scoped_lock lock(state_mutex_);
                current_voice = own_voice_.voice();
            }
            if (current_voice == handlers::VoiceMode::Deafened)
                voice_runtime_.stop_soundboard();
            notify_own_voice();
        });
    }

    LocalVoiceState AudioControls::local_voice_state() const { return view()->voice; }

    handlers::VoiceMode AudioControls::toggle_mute() { return change_voice(&OwnVoice::toggle_mute); }

    handlers::VoiceMode AudioControls::toggle_deafen() { return change_voice(&OwnVoice::toggle_deafen); }

    void AudioControls::play_notification(NotificationSound sound) {
        voice_runtime_.play_notification(sound, view()->settings.notification_volume);
    }

    void AudioControls::ring(std::chrono::milliseconds duration, Ringtone tone) {
        const auto current = view();
        if (current->voice.voice != handlers::VoiceMode::Deafened)
            voice_runtime_.ring(current->settings.notification_volume, duration, tone);
    }

    void AudioControls::stop_ringing() { voice_runtime_.stop_ringing(); }

    void AudioControls::set_publishing_allowed(bool allowed) {
        {
            std::scoped_lock lock(state_mutex_);
            if (publishing_allowed_ == allowed)
                return;
            publishing_allowed_ = allowed;
            publish_locked();
        }
        notify_own_voice();
    }

    void AudioControls::set_push_to_talk(bool enabled, bool held) {
        bool announced_changed = false;
        {
            std::scoped_lock lock(state_mutex_);
            if (push_to_talk_enabled_ == enabled && push_to_talk_held_ == held)
                return;
            const auto before = local_voice_locked().announced();
            push_to_talk_enabled_ = enabled;
            push_to_talk_held_ = enabled && held;
            announced_changed = before != local_voice_locked().announced();
            publish_locked();
        }
        if (announced_changed) {
            notify_own_voice();
        }
    }

    float AudioControls::input_level_dbfs() const {
        const auto voice = view()->voice;
        if (voice.microphone_test) {
            return voice_runtime_.microphone_test_level_dbfs();
        }
        if (!voice_runtime_.sessions_open() || !voice.microphone_on()) {
            return kSilenceDbfs;
        }
        return voice_runtime_.input_level_dbfs();
    }

    bool AudioControls::input_gate_open() const {
        if (view()->voice.microphone_test) {
            return voice_runtime_.microphone_test_gate_open();
        }
        return speaking();
    }

    bool AudioControls::speaking() const {
        return voice_runtime_.sessions_open() && view()->voice.microphone_on() && voice_runtime_.input_gate_open();
    }

    MicrophoneTestState AudioControls::microphone_test() const { return view()->microphone_test; }

    void AudioControls::request_microphone_test(bool on) {
        uint64_t request = 0;
        bool state_changed = false;
        {
            std::scoped_lock lock(state_mutex_);
            const auto before = microphone_test_.state();
            request = microphone_test_.request(on);
            state_changed = microphone_test_.state() != before;
            publish_locked();
        }
        worker_.schedule([this, on, request, state_changed] {
            if (state_changed) {
                notify_microphone_test();
            }
            device_worker_.schedule([this, on, request] { run_microphone_test(on, request); });
        });
    }

    void AudioControls::run_microphone_test(bool on, uint64_t request) {
        LOG_INFO() << "[audio-context] context=microphone-test event=request enabled=" << on << " request=" << request;
        if (!on) {
            voice_runtime_.stop_microphone_test();
            worker_.schedule([this] {
                bool was_running = false;
                bool announced_changed = false;
                {
                    std::scoped_lock lock(state_mutex_);
                    was_running = microphone_test_.running();
                    announced_changed = change_microphone_test_locked(&MicrophoneTestRequests::stopped);
                    publish_locked();
                }
                if (was_running) {
                    LOG_INFO() << "Microphone test stopped";
                }
                if (announced_changed) {
                    notify_own_voice();
                }
                notify_microphone_test();
            });
            return;
        }
        auto start = TestStart::Overtaken;
        if (view()->microphone_test_request == request) {
            start = voice_runtime_.start_microphone_test(kMicrophoneTestDelay) ? TestStart::Opened : TestStart::Failed;
        }
        worker_.schedule([this, request, start] {
            LOG_INFO() << "[audio-context] context=microphone-test event=start-result request=" << request
                       << " result=" << static_cast<int>(start);
            bool started_now = false;
            bool failed_now = false;
            bool announced_changed = false;
            {
                std::scoped_lock lock(state_mutex_);
                switch (start) {
                    case TestStart::Overtaken:
                        break;
                    case TestStart::Opened:
                        if (!microphone_test_.running()) {
                            announced_changed = change_microphone_test_locked(&MicrophoneTestRequests::opened);
                            started_now = true;
                        }
                        break;
                    case TestStart::Failed:
                        microphone_test_.failed(request);
                        failed_now = true;
                        break;
                }
                publish_locked();
            }
            if (started_now) {
                LOG_INFO() << "Microphone test started";
            } else if (failed_now) {
                LOG_WARNING() << "Microphone test could not open the audio devices";
            }
            if (announced_changed) {
                notify_own_voice();
            }
            notify_microphone_test();
        });
    }

    void AudioControls::publish_locked() {
        view_ = std::make_shared<const View>(View{
            .settings = settings_,
            .devices = devices_.shown(),
            .refused_direction = devices_.refused_direction(),
            .refused_requested = devices_.refused_requested(),
            .voice = local_voice_locked(),
            .microphone_test = microphone_test_.state(),
            .microphone_test_request = microphone_test_.latest_request(),
            .voice_preferences = own_voice_.preferences(),
        });
    }

    std::shared_ptr<const AudioControls::View> AudioControls::view() const {
        std::scoped_lock lock(state_mutex_);
        return view_;
    }

    void AudioControls::notify_settings() {
        if (!callbacks_.on_settings_changed)
            return;
        worker_.schedule([this] {
            AudioSettings current;
            {
                std::scoped_lock lock(state_mutex_);
                current = settings_;
            }
            callbacks_.on_settings_changed(std::move(current));
        });
    }

    void AudioControls::notify_devices_listed() {
        if (!callbacks_.on_devices_listed)
            return;
        worker_.schedule([this] {
            AudioDevices shown;
            {
                std::scoped_lock lock(state_mutex_);
                shown = devices_.shown();
            }
            callbacks_.on_devices_listed(std::move(shown));
        });
    }

    void AudioControls::notify_refused_choice() {
        if (!callbacks_.on_refused_choice_changed)
            return;
        worker_.schedule([this] {
            std::optional<AudioDirection> direction;
            std::string requested;
            {
                std::scoped_lock lock(state_mutex_);
                direction = devices_.refused_direction();
                requested = devices_.refused_requested();
            }
            callbacks_.on_refused_choice_changed(direction, std::move(requested));
        });
    }

    void AudioControls::notify_own_voice() {
        if (!callbacks_.on_own_voice_changed)
            return;
        worker_.schedule([this] {
            handlers::VoiceMode voice = handlers::VoiceMode::Active;
            handlers::VoiceMode announced = handlers::VoiceMode::Active;
            {
                std::scoped_lock lock(state_mutex_);
                const auto current = local_voice_locked();
                voice = current.voice;
                announced = current.announced();
            }
            callbacks_.on_own_voice_changed(voice, announced);
        });
    }

    void AudioControls::notify_microphone_test() {
        if (!callbacks_.on_microphone_test_changed)
            return;
        worker_.schedule([this] {
            MicrophoneTestState state = MicrophoneTestState::Off;
            {
                std::scoped_lock lock(state_mutex_);
                state = microphone_test_.state();
            }
            callbacks_.on_microphone_test_changed(state);
        });
    }

    void AudioControls::notify_processing() {
        if (!callbacks_.on_processing_changed)
            return;
        worker_.schedule([this] {
            AudioProcessingSettings processing;
            {
                std::scoped_lock lock(state_mutex_);
                processing = settings_.processing;
            }
            callbacks_.on_processing_changed(processing);
        });
    }

    void AudioControls::sync_settings_on_worker() {
        AudioSettings current;
        float soundboard_volume = 1.0f;
        {
            std::scoped_lock lock(state_mutex_);
            current = settings_;
            soundboard_volume = soundboard_volume_;
        }
        apply_on_worker(current, soundboard_volume);
    }

    void AudioControls::apply_on_worker(const AudioSettings& next, float soundboard_volume) {
        const auto before = applied_settings_;
        apply_runtime_settings(voice_runtime_, next);
        applied_settings_ = next;
        if (next.master_volume != before.master_volume) {
            voice_runtime_.set_soundboard_volume(soundboard_volume * next.master_volume);
            notify(callbacks_.on_playback_changed);
        }
        if (next.processing != before.processing) {
            const auto& processing = next.processing;
            LOG_INFO() << "Voice processing: echo cancellation " << (processing.echo_cancellation ? "on" : "off")
                       << ", noise suppression " << noise_suppression_name(processing.noise_suppression)
                       << ", automatic gain control " << (processing.auto_gain_control ? "on" : "off");
            notify_processing();
        }
    }

    void AudioControls::change_settings(const std::function<void(AudioSettings&)>& change) {
        bool devices_changed = false;
        {
            std::scoped_lock lock(state_mutex_);
            const auto before = settings_;
            change(settings_);
            if (settings_ == before) {
                return;
            }
            devices_changed = devices_.chose(settings_);
            publish_locked();
        }
        worker_.schedule([this, devices_changed] {
            sync_settings_on_worker();
            notify_settings();
            if (devices_changed) {
                notify_devices_listed();
            }
        });
    }

    handlers::VoiceMode AudioControls::change_voice(handlers::VoiceMode (OwnVoice::*toggle)()) {
        handlers::VoiceMode before = handlers::VoiceMode::Active;
        handlers::VoiceMode voice = handlers::VoiceMode::Active;
        float notification_volume = 0.0f;
        {
            std::scoped_lock lock(state_mutex_);
            before = own_voice_.voice();
            voice = (own_voice_.*toggle)();
            notification_volume = settings_.notification_volume;
            publish_locked();
        }
        worker_.schedule([this, before, voice, notification_volume] {
            handlers::VoiceMode current_voice = handlers::VoiceMode::Active;
            {
                std::scoped_lock lock(state_mutex_);
                current_voice = own_voice_.voice();
            }
            if (current_voice == handlers::VoiceMode::Deafened)
                voice_runtime_.stop_soundboard();
            notify_own_voice();
            voice_runtime_.play_notification(voice_notification(before, voice), notification_volume);
            LOG_INFO() << "Own voice: " << handlers::to_string(voice);
        });
        return voice;
    }

    bool AudioControls::change_microphone_test_locked(void (MicrophoneTestRequests::*change)()) {
        const auto before = local_voice_locked();
        (microphone_test_.*change)();
        const auto after = local_voice_locked();
        return after.announced() != before.announced();
    }

    LocalVoiceState AudioControls::local_voice_locked() const {
        return {
            .voice = own_voice_.voice(),
            .microphone_test = microphone_test_.running(),
            .publishing_allowed = publishing_allowed_,
            .push_to_talk_enabled = push_to_talk_enabled_,
            .push_to_talk_held = push_to_talk_held_,
        };
    }

} // namespace driscord::media
