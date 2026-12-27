#include "headless_audio.hpp"
#include "media/context.hpp"
#include "wait_helpers.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace std::chrono_literals;

    struct ToggleCase {
        std::vector<bool> preparation;
        bool deafen;
        NotificationSound sound;
        handlers::VoiceMode voice;
    };

    class AudioToggleSound : public testing::TestWithParam<ToggleCase> {};

    TEST(AudioControls, LoadedPreferencesKeepTheMicrophoneChoiceWhenUndeafening) {
        MediaContext context({}, test_util::discard_audio);
        auto& controls = context.audio();
        controls.load_voice({.microphone_muted = true, .deafened = true});
        EXPECT_EQ(controls.voice(), handlers::VoiceMode::Deafened);
        EXPECT_TRUE(controls.local_voice_state().playout_muted());
        EXPECT_FALSE(controls.local_voice_state().microphone_on());
        EXPECT_TRUE(controls.voice_preferences().microphone_muted);
        EXPECT_TRUE(controls.voice_preferences().deafened);
        controls.toggle_deafen();
        EXPECT_EQ(controls.voice(), handlers::VoiceMode::Muted);
        EXPECT_TRUE(controls.voice_preferences().microphone_muted);
        EXPECT_FALSE(controls.voice_preferences().deafened);
    }

    TEST(AudioControls, PermissionsOnlyChangeTheEffectiveVoice) {
        MediaContext context({}, test_util::discard_audio);
        auto& controls = context.audio();
        controls.load_voice({});
        controls.set_publishing_allowed(false);
        EXPECT_EQ(controls.local_voice_state().announced(), handlers::VoiceMode::Muted);
        EXPECT_EQ(controls.voice_preferences(), VoicePreferences{});
        controls.set_publishing_allowed(true);
        EXPECT_EQ(controls.voice(), handlers::VoiceMode::Active);
        EXPECT_TRUE(controls.local_voice_state().microphone_on());
    }

    TEST(AudioControls, PushToTalkMutesUntilHeldAndRestoresPreferences) {
        MediaContext context({}, test_util::discard_audio);
        auto& controls = context.audio();
        controls.load_voice({.microphone_muted = true});
        controls.set_push_to_talk(true, false);
        EXPECT_EQ(controls.local_voice_state().announced(), handlers::VoiceMode::Muted);
        controls.set_push_to_talk(true, true);
        EXPECT_EQ(controls.local_voice_state().announced(), handlers::VoiceMode::Active);
        EXPECT_TRUE(controls.voice_preferences().microphone_muted);
        controls.set_publishing_allowed(false);
        EXPECT_FALSE(controls.local_voice_state().microphone_on());
        controls.set_publishing_allowed(true);
        controls.toggle_deafen();
        EXPECT_EQ(controls.local_voice_state().announced(), handlers::VoiceMode::Deafened);
        controls.toggle_deafen();
        controls.set_push_to_talk(true, false);
        EXPECT_FALSE(controls.local_voice_state().microphone_on());
        controls.set_push_to_talk(false, false);
        EXPECT_EQ(controls.local_voice_state().announced(), handlers::VoiceMode::Muted);
    }

    TEST(AudioControls, RolePermissionsBlockCaptureAndKeepUserMutePreference) {
        std::atomic<int> cameraResult{-1};
        std::atomic<int> screenResult{-1};
        MediaContext context(
            {
                .sharing = {.ready = [] { return true; },
                            .on_start_finished = [&](uint64_t,
                                                     StartResult result) { screenResult = static_cast<int>(result); }},
                .audio = {},
                .camera = {.ready = [] { return true; },
                           .on_start_finished = [&](uint64_t,
                                                    StartResult result) { cameraResult = static_cast<int>(result); }},
            },
            test_util::discard_audio);
        context.set_publishing_permissions(false, false, false);
        EXPECT_FALSE(context.audio().local_voice_state().microphone_on());
        EXPECT_FALSE(context.audio().local_voice_state().playout_muted());
        (void) context.camera().request_start();
        (void) context.sharing().request_start({});
        ASSERT_TRUE(test_util::wait_until([&] { return cameraResult >= 0 && screenResult >= 0; }, 3s));
        EXPECT_EQ(cameraResult, static_cast<int>(StartResult::NoSession));
        EXPECT_EQ(screenResult, static_cast<int>(StartResult::NoSession));
        EXPECT_FALSE(context.camera().active());
        EXPECT_FALSE(context.sharing().active());
        context.audio().toggle_mute();
        context.set_publishing_permissions(true, true, true);
        EXPECT_EQ(context.audio().voice(), handlers::VoiceMode::Muted);
        EXPECT_FALSE(context.audio().local_voice_state().microphone_on());
        context.audio().toggle_mute();
        EXPECT_TRUE(context.audio().local_voice_state().microphone_on());
    }

    TEST(AudioControls, ZeroNotificationVolumeSilencesAllToggles) {
        std::atomic<size_t> changes{0};
        std::atomic<bool> audible{false};
        MediaContext context({.audio = {.on_own_voice_changed = [&](auto, auto) { ++changes; }}},
                             [&](std::span<const int16_t> samples, int, size_t) {
                                 if (std::ranges::any_of(samples, [](auto sample) { return sample != 0; }))
                                     audible = true;
                             });
        auto& controls = context.audio();
        controls.set_notification_volume(0);
        controls.toggle_mute();
        controls.toggle_mute();
        controls.toggle_deafen();
        controls.toggle_deafen();
        ASSERT_TRUE(test_util::wait_until([&] { return changes == 4; }, 3s));
        EXPECT_FALSE(test_util::wait_until([&] { return audible.load(); }, 200ms));
        EXPECT_EQ(controls.voice(), handlers::VoiceMode::Active);
    }

    struct PlayoutProbe {
        std::atomic<int> peak{0};
        std::atomic<int> silent_blocks{0};

        void operator()(std::span<const int16_t> samples, int, size_t) {
            int level = 0;
            for (const auto sample : samples) level = std::max(level, std::abs(static_cast<int>(sample)));
            if (level == 0) {
                ++silent_blocks;
                return;
            }
            silent_blocks = 0;
            if (level > peak.load())
                peak = level;
        }

        bool wait_for_sound() const {
            return test_util::wait_until([&] { return peak > 0; }, 3s);
        }

        bool drained() {
            silent_blocks = 0;
            return test_util::wait_until([&] { return silent_blocks >= 10; }, 3s);
        }

        bool stays_silent(int blocks) {
            silent_blocks = 0;
            return test_util::wait_until([&] { return peak > 0 || silent_blocks >= blocks; }, 3s) && peak == 0;
        }
    };

    TEST(AudioControls, OutgoingRingUsesTheExistingPlayoutAndHonorsNotificationVolumeAndDeafen) {
        PlayoutProbe audio;
        MediaContext context({}, std::ref(audio));
        auto& controls = context.audio();
        controls.set_master_volume(0);
        controls.set_notification_volume(0.25f);
        // Keep the injected output running across both suppressed ring requests.
        controls.ring(5s, Ringtone::Outgoing);
        ASSERT_TRUE(audio.wait_for_sound());
        controls.stop_ringing();
        ASSERT_TRUE(audio.drained());
        audio.peak = 0;
        // Outgoing ringtone has a ~760ms natural gap; verify silence outlasts it.
        EXPECT_TRUE(audio.stays_silent(85));
        controls.set_notification_volume(0);
        controls.ring(500ms, Ringtone::Outgoing);
        EXPECT_TRUE(audio.stays_silent(50));
        controls.set_notification_volume(0.25f);
        controls.load_voice({.deafened = true});
        controls.ring(500ms, Ringtone::Outgoing);
        EXPECT_TRUE(audio.stays_silent(50));
        EXPECT_FALSE(context.runtime().sessions_open());
    }

    TEST(AudioControls, SoundboardUsesWebRtcPlayoutAndHonorsMasterVolumeAndDeafen) {
        PlayoutProbe audio;
        std::atomic<int> settings_changes{0};
        MediaContext context({.audio = {.on_settings_changed = [&](AudioSettings) { ++settings_changes; }}},
                             std::ref(audio));
        auto& controls = context.audio();
        // A zero-gain request alone never starts the injected output.
        context.runtime().play_soundboard(std::vector<int16_t>(4 * 48000), 1);
        controls.set_master_volume(0);
        controls.play_soundboard(std::vector<int16_t>(48000, 10000), 1);
        controls.set_notification_volume(0);
        ASSERT_TRUE(test_util::wait_until([&] { return settings_changes == 2; }, 3s));
        ASSERT_TRUE(audio.stays_silent(15));

        controls.set_master_volume(0.5f);
        controls.play_soundboard(std::vector<int16_t>(4 * 48000, 10000), 0.5f);
        ASSERT_TRUE(audio.wait_for_sound());
        EXPECT_EQ(audio.peak, 2500);
        controls.set_master_volume(0);
        ASSERT_TRUE(audio.drained());
        audio.peak = 0;
        EXPECT_TRUE(audio.stays_silent(10));

        controls.load_voice({.deafened = true});
        controls.set_master_volume(1);
        controls.play_soundboard(std::vector<int16_t>(48000, 10000), 1);
        ASSERT_TRUE(test_util::wait_until([&] { return settings_changes == 5; }, 3s));
        EXPECT_TRUE(audio.stays_silent(15));
        controls.load_voice({});
        controls.play_soundboard(std::vector<int16_t>(4 * 48000, 10000), 1);
        ASSERT_TRUE(audio.wait_for_sound());
        controls.load_voice({.deafened = true});
        ASSERT_TRUE(audio.drained());
        audio.peak = 0;
        EXPECT_TRUE(audio.stays_silent(10));
        EXPECT_FALSE(context.runtime().sessions_open());
    }

    TEST_P(AudioToggleSound, PlaysTheSelectedSampleWithoutARoomOrSpeakerVolume) {
        const auto nonzero = [](auto sample) { return sample != 0; };
        const auto trim = [&](std::vector<int16_t>& samples) {
            const auto first = std::find_if(samples.begin(), samples.end(), nonzero);
            const auto last = std::find_if(samples.rbegin(), samples.rend(), nonzero).base();
            samples = first < last ? std::vector<int16_t>(first, last) : std::vector<int16_t>{};
        };
        NotificationPlayer player;
        player.play(GetParam().sound, 0.25f);
        std::vector<int16_t> expected(48'000);
        player.mix(expected, 48'000, 1);
        trim(expected);
        ASSERT_FALSE(expected.empty());
        std::mutex mutex;
        std::vector<int16_t> rendered;
        std::atomic<size_t> changes{0};
        MediaContext context({.audio = {.on_own_voice_changed = [&](auto, auto) { ++changes; }}},
                             [&](std::span<const int16_t> samples, int, size_t channels) {
                                 std::scoped_lock lock(mutex);
                                 for (size_t i = 0; i < samples.size(); i += channels) rendered.push_back(samples[i]);
                             });
        auto& controls = context.audio();
        controls.set_master_volume(0);
        controls.set_notification_volume(0);
        for (const bool deafen : GetParam().preparation) {
            if (deafen)
                controls.toggle_deafen();
            else
                controls.toggle_mute();
        }
        ASSERT_TRUE(test_util::wait_until([&] { return changes == GetParam().preparation.size(); }, 3s));
        {
            std::scoped_lock lock(mutex);
            EXPECT_TRUE(std::ranges::all_of(rendered, [](auto sample) { return sample == 0; }));
            rendered.clear();
        }
        controls.set_notification_volume(0.25f);
        const auto voice = GetParam().deafen ? controls.toggle_deafen() : controls.toggle_mute();
        EXPECT_EQ(voice, GetParam().voice);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(mutex);
                const auto first = std::find_if(rendered.begin(), rendered.end(), nonzero);
                return static_cast<size_t>(rendered.end() - first) >= expected.size();
            },
            3s));
        std::vector<int16_t> actual;
        {
            std::scoped_lock lock(mutex);
            actual = rendered;
        }
        trim(actual);
        ASSERT_FALSE(actual.empty());
        ASSERT_EQ(actual.size(), expected.size());
        double error = 0, energy = 0;
        for (size_t i = 0; i < actual.size(); ++i) {
            error += std::pow(static_cast<double>(actual[i]) - expected[i], 2);
            energy += std::pow(static_cast<double>(expected[i]), 2);
        }
        EXPECT_LT(error / energy, 0.001);
        EXPECT_FALSE(context.runtime().sessions_open());
    }

    INSTANTIATE_TEST_SUITE_P(
        VoiceTransitions,
        AudioToggleSound,
        testing::Values(ToggleCase{{}, false, NotificationSound::MicrophoneMute, handlers::VoiceMode::Muted},
                        ToggleCase{{false}, false, NotificationSound::MicrophoneUnmute, handlers::VoiceMode::Active},
                        ToggleCase{{}, true, NotificationSound::Deafen, handlers::VoiceMode::Deafened},
                        ToggleCase{{true}, true, NotificationSound::Undeafen, handlers::VoiceMode::Active},
                        ToggleCase{{false, true}, true, NotificationSound::Undeafen, handlers::VoiceMode::Muted},
                        ToggleCase{{true}, false, NotificationSound::Undeafen, handlers::VoiceMode::Active}));

    TEST(AudioControls, SettersUpdatePublishedSnapshotImmediatelyWithoutBlockingOnWorker) {
        std::atomic<int> settings_notifications{0};
        std::atomic<int> voice_notifications{0};
        MediaContext context(
            {
                .audio = {
                    .on_settings_changed = [&](AudioSettings) { ++settings_notifications; },
                    .on_own_voice_changed = [&](handlers::VoiceMode, handlers::VoiceMode) { ++voice_notifications; },
                },
            },
            test_util::discard_audio);
        auto& controls = context.audio();
        controls.set_master_volume(0.35f);
        controls.set_notification_volume(0.45f);
        controls.set_input_volume(1.25f);
        controls.set_input_sensitivity(-35.0f);
        controls.set_rnnoise_threshold(60.0f);
        EXPECT_FLOAT_EQ(controls.settings().master_volume, 0.35f);
        EXPECT_FLOAT_EQ(controls.settings().notification_volume, 0.45f);
        EXPECT_FLOAT_EQ(controls.settings().input_volume, 1.25f);
        EXPECT_FLOAT_EQ(controls.settings().input_sensitivity_dbfs, -35.0f);
        EXPECT_FLOAT_EQ(controls.settings().rnnoise_threshold, 60.0f);

        EXPECT_EQ(controls.toggle_mute(), handlers::VoiceMode::Muted);
        EXPECT_EQ(controls.voice(), handlers::VoiceMode::Muted);
        EXPECT_EQ(controls.toggle_deafen(), handlers::VoiceMode::Deafened);
        EXPECT_EQ(controls.voice(), handlers::VoiceMode::Deafened);

        ASSERT_TRUE(test_util::wait_until([&] { return settings_notifications >= 5 && voice_notifications >= 2; }, 3s));
    }

    TEST(AudioControls, ConcurrentSettingsVoiceAndDeviceUpdatesNeverDeliverStaleSnapshots) {
        std::mutex observed_mutex;
        float max_master_seen = -1.0f;
        float max_input_seen = -1.0f;
        bool settings_regressed = false;
        AudioSettings last_settings;
        handlers::VoiceMode last_voice = handlers::VoiceMode::Active;
        handlers::VoiceMode last_announced = handlers::VoiceMode::Active;
        std::atomic<int> settings_count{0};
        std::atomic<int> voice_count{0};
        std::atomic<int> device_list_count{0};

        MediaContext context(
            {
                .audio = {
                    .on_settings_changed =
                        [&](AudioSettings settings) {
                            std::scoped_lock lock(observed_mutex);
                            if (settings.master_volume < max_master_seen || settings.input_volume < max_input_seen) {
                                settings_regressed = true;
                            }
                            max_master_seen = std::max(max_master_seen, settings.master_volume);
                            max_input_seen = std::max(max_input_seen, settings.input_volume);
                            last_settings = std::move(settings);
                            ++settings_count;
                        },
                    .on_devices_listed = [&](AudioDevices) { ++device_list_count; },
                    .on_own_voice_changed =
                        [&](handlers::VoiceMode voice, handlers::VoiceMode announced) {
                            std::scoped_lock lock(observed_mutex);
                            last_voice = voice;
                            last_announced = announced;
                            ++voice_count;
                        },
                },
            },
            test_util::discard_audio);

        auto& controls = context.audio();
        controls.set_notification_volume(0.0f);
        controls.set_master_volume(0.0f);
        controls.set_input_volume(0.0f);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(observed_mutex);
                return settings_count.load() >= 3 && last_settings.master_volume == 0.0f &&
                       last_settings.input_volume == 0.0f;
            },
            3s));
        {
            std::scoped_lock lock(observed_mutex);
            max_master_seen = 0.0f;
            max_input_seen = 0.0f;
            settings_regressed = false;
        }

        constexpr int kSteps = 64;
        std::thread master_writer([&] {
            for (int step = 1; step <= kSteps; ++step) {
                controls.set_master_volume(static_cast<float>(step) / static_cast<float>(kSteps));
            }
        });
        std::thread input_writer([&] {
            for (int step = 1; step <= kSteps; ++step) {
                controls.set_input_volume(static_cast<float>(step) / static_cast<float>(kSteps));
            }
        });
        std::thread voice_and_device_writer([&] {
            for (int step = 0; step < 16; ++step) {
                controls.set_publishing_allowed((step % 2) == 0);
                controls.set_push_to_talk(true, (step % 2) != 0);
                controls.toggle_mute();
                if ((step % 4) == 0) {
                    controls.refresh_devices();
                }
            }
            controls.set_push_to_talk(false, false);
            controls.set_publishing_allowed(true);
            controls.load_voice({.microphone_muted = true, .deafened = false});
        });

        master_writer.join();
        input_writer.join();
        voice_and_device_writer.join();

        const auto expected_settings = controls.settings();
        const auto expected_voice = controls.voice();
        const auto expected_announced = controls.local_voice_state().announced();
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(observed_mutex);
                return last_settings == expected_settings && last_voice == expected_voice &&
                       last_announced == expected_announced && device_list_count.load() > 0;
            },
            3s));

        std::scoped_lock lock(observed_mutex);
        EXPECT_FALSE(settings_regressed);
        EXPECT_FLOAT_EQ(last_settings.master_volume, 1.0f);
        EXPECT_FLOAT_EQ(last_settings.input_volume, 1.0f);
        EXPECT_EQ(last_voice, handlers::VoiceMode::Muted);
        EXPECT_EQ(last_announced, handlers::VoiceMode::Muted);
        EXPECT_GT(voice_count.load(), 0);
    }
} // namespace
