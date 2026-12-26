#include "media/audio/devices/selection_state.hpp"
#include "media/audio/settings.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {

    using driscord::media::AudioDeviceInfo;
    using driscord::media::AudioDevices;
    using driscord::media::AudioDirection;
    using driscord::media::AudioSettings;
    using driscord::media::DeviceSelection;
    using driscord::media::NoiseSuppression;

    TEST(AudioSettings, DefaultsAreTheSystemDevicesAtFullVolumeWithRnnoise) {
        const AudioSettings settings;
        EXPECT_EQ(settings.input_device, driscord::media::kDefaultAudioDeviceId);
        EXPECT_EQ(settings.output_device, driscord::media::kDefaultAudioDeviceId);
        EXPECT_FLOAT_EQ(settings.master_volume, 1.0f);
        EXPECT_FLOAT_EQ(settings.notification_volume, 1.0f);
        EXPECT_FLOAT_EQ(settings.input_volume, 1.0f);
        EXPECT_TRUE(settings.processing.echo_cancellation);
        EXPECT_EQ(settings.processing.noise_suppression, NoiseSuppression::Rnnoise);
        EXPECT_TRUE(settings.processing.auto_gain_control);
        EXPECT_FLOAT_EQ(settings.input_sensitivity_dbfs, driscord::media::kDefaultInputSensitivityDbfs);
    }

    TEST(AudioSettings, NormalizedKeepsWhatIsInRange) {
        AudioSettings settings;
        settings.input_device = "mic";
        settings.output_device = "speakers";
        settings.master_volume = 0.0f;
        settings.notification_volume = 0.25f;
        settings.input_volume = driscord::media::kMaxGain;
        settings.processing = {
            .echo_cancellation = false,
            .noise_suppression = NoiseSuppression::Off,
            .auto_gain_control = false,
        };
        settings.input_sensitivity_dbfs = -35.0f;
        EXPECT_EQ(settings.normalized(), settings);
        EXPECT_EQ(AudioSettings{}.normalized(), AudioSettings{});
    }

    TEST(AudioSettings, NormalizedClampsEachVolumeToItsRange) {
        AudioSettings settings;
        settings.master_volume = -1.0f;
        settings.notification_volume = 9.0f;
        settings.input_volume = 9.0f;
        auto normalized = settings.normalized();
        EXPECT_FLOAT_EQ(normalized.master_volume, 0.0f);
        EXPECT_FLOAT_EQ(normalized.notification_volume, 1.0f);
        EXPECT_FLOAT_EQ(normalized.input_volume, driscord::media::kMaxGain);

        settings.master_volume = std::numeric_limits<float>::quiet_NaN();
        settings.notification_volume = std::numeric_limits<float>::quiet_NaN();
        settings.input_volume = std::numeric_limits<float>::quiet_NaN();
        normalized = settings.normalized();
        EXPECT_FLOAT_EQ(normalized.master_volume, 1.0f);
        EXPECT_FLOAT_EQ(normalized.notification_volume, 1.0f);
        EXPECT_FLOAT_EQ(normalized.input_volume, 1.0f);

        settings.notification_volume = -1.0f;
        EXPECT_FLOAT_EQ(settings.normalized().notification_volume, 0.0f);
    }

    TEST(AudioSettings, NormalizedKeepsTheSensitivityBetweenSilenceAndFullScale) {
        AudioSettings settings;
        settings.input_sensitivity_dbfs = 12.0f;
        EXPECT_FLOAT_EQ(settings.normalized().input_sensitivity_dbfs, 0.0f);
        settings.input_sensitivity_dbfs = -500.0f;
        EXPECT_FLOAT_EQ(settings.normalized().input_sensitivity_dbfs, driscord::media::kSilenceDbfs);
        settings.input_sensitivity_dbfs = std::numeric_limits<float>::quiet_NaN();
        EXPECT_FLOAT_EQ(settings.normalized().input_sensitivity_dbfs, driscord::media::kDefaultInputSensitivityDbfs);
    }

    TEST(AudioSettings, NormalizedGivesAnEmptyDeviceTheSystemDefault) {
        AudioSettings settings;
        settings.input_device.clear();
        settings.output_device.clear();
        const auto normalized = settings.normalized();
        EXPECT_EQ(normalized.input_device, driscord::media::kDefaultAudioDeviceId);
        EXPECT_EQ(normalized.output_device, driscord::media::kDefaultAudioDeviceId);
    }

    TEST(AudioSettings, NormalizedReplacesAnUnknownNoiseSuppression) {
        AudioSettings settings;
        settings.processing.noise_suppression = static_cast<NoiseSuppression>(42);
        EXPECT_EQ(settings.normalized().processing.noise_suppression, NoiseSuppression::Rnnoise);
        EXPECT_EQ(driscord::media::parse_noise_suppression("krisp"), std::nullopt);
        EXPECT_EQ(driscord::media::parse_noise_suppression("drisp"), std::nullopt);
    }

    TEST(AudioSettings, TheGateThresholdIsTheSensitivityOnlyWithoutNoiseSuppression) {
        AudioSettings settings;
        settings.input_sensitivity_dbfs = -35.0f;
        settings.processing.noise_suppression = NoiseSuppression::Off;
        EXPECT_EQ(input_gate_threshold(settings), std::optional(-35.0f));
        settings.processing.noise_suppression = NoiseSuppression::WebRtc;
        EXPECT_EQ(input_gate_threshold(settings), std::nullopt);
        settings.processing.noise_suppression = NoiseSuppression::Rnnoise;
        EXPECT_EQ(input_gate_threshold(settings), std::nullopt);
        EXPECT_EQ(input_gate_threshold(AudioSettings{}), std::nullopt) << "RNNoise by default";

        settings.processing.noise_suppression = static_cast<NoiseSuppression>(42);
        EXPECT_EQ(input_gate_threshold(settings), std::optional(-35.0f));
    }

    TEST(AudioDevices, AnUnavailableChoiceKeepsTheNameStoredInItsId) {
        for (const auto& [id, name] :
             std::vector<std::pair<std::string, std::string>>{{"name:USB Mic #2#1", "USB Mic #2"},
                                                              {"name:#0", ""},
                                                              {"guid:{0.0.1}", ""},
                                                              {"default", "System default"},
                                                              {"name:", ""},
                                                              {"stored-input", ""}}) {
            const auto devices = driscord::media::with_chosen_device({}, id, {});
            ASSERT_EQ(devices.size(), 1u);
            EXPECT_EQ(devices.front().id, id);
            EXPECT_EQ(devices.front().name, name);
            EXPECT_FALSE(devices.front().available);
        }
    }

    TEST(AudioDevices, AGoneChoiceIsListedUnavailable) {
        using driscord::media::with_chosen_devices;
        const AudioDevices listed{
            .inputs = {{.id = "default", .name = "System default"}, {.id = "name:Mic#0", .name = "Mic"}},
            .outputs = {{.id = "default", .name = "System default"}},
        };
        AudioSettings settings;
        settings.input_device = "name:Mic#0";
        EXPECT_EQ(with_chosen_devices(listed, settings, {}), listed) << "nothing gone";

        settings.input_device = "name:USB Mic#0";
        settings.output_device = "guid:{headset}";
        auto shown = with_chosen_devices(listed, settings, {});
        ASSERT_EQ(shown.inputs.size(), 3u);
        EXPECT_EQ(shown.inputs.back(),
                  (AudioDeviceInfo{.id = "name:USB Mic#0", .name = "USB Mic", .available = false}));
        ASSERT_EQ(shown.outputs.size(), 2u);
        EXPECT_EQ(shown.outputs.back(), (AudioDeviceInfo{.id = "guid:{headset}", .name = "", .available = false}));

        AudioDevices before = listed;
        before.outputs.push_back({.id = "guid:{headset}", .name = "Headset"});
        shown = with_chosen_devices(listed, settings, before);
        EXPECT_EQ(shown.outputs.back(),
                  (AudioDeviceInfo{.id = "guid:{headset}", .name = "Headset", .available = false}));
        shown = with_chosen_devices(listed, settings, shown);
        EXPECT_EQ(shown.outputs.back(),
                  (AudioDeviceInfo{.id = "guid:{headset}", .name = "Headset", .available = false}));

        EXPECT_EQ(with_chosen_devices({}, AudioSettings{}, {}).inputs,
                  (std::vector{AudioDeviceInfo{.id = "default", .name = "System default", .available = false}}));
    }

    const AudioDevices kListed{
        .inputs = {{.id = "default", .name = "System default"}, {.id = "name:Mic#0", .name = "Mic"}},
        .outputs = {{.id = "default", .name = "System default"}},
    };

    TEST(DeviceSelection, NothingIsShownBeforeAListing) {
        DeviceSelection selection;
        AudioSettings settings;
        settings.input_device = "name:Gone#0";
        EXPECT_FALSE(selection.chose(settings));
        EXPECT_EQ(selection.shown(), AudioDevices{});
        EXPECT_EQ(selection.refused_direction(), std::nullopt);
    }

    TEST(DeviceSelection, AListingShowsTheChoiceEvenWhenGone) {
        DeviceSelection selection;
        AudioSettings settings;
        EXPECT_TRUE(selection.listed(kListed, settings).empty());
        EXPECT_EQ(selection.shown(), kListed);

        settings.input_device = "name:Gone#0";
        ASSERT_TRUE(selection.chose(settings));
        ASSERT_EQ(selection.shown().inputs.size(), 3u);
        EXPECT_EQ(selection.shown().inputs.back(),
                  (AudioDeviceInfo{.id = "name:Gone#0", .name = "Gone", .available = false}));
        EXPECT_FALSE(selection.chose(settings)) << "the same choice shows nothing new";

        settings.input_device = "name:Mic#0";
        ASSERT_TRUE(selection.chose(settings));
        EXPECT_EQ(selection.shown(), kListed);
    }

    TEST(DeviceSelection, AListingReportsTheDirectionsWhoseChoiceCameOrWent) {
        DeviceSelection selection;
        AudioSettings settings;
        settings.input_device = "name:Mic#0";
        const AudioDevices without_mic{.inputs = {kListed.inputs.front()}, .outputs = kListed.outputs};
        EXPECT_TRUE(selection.listed(kListed, settings).empty()) << "the first listing has nothing to compare with";
        EXPECT_EQ(selection.listed(without_mic, settings), std::vector{AudioDirection::Input});
        EXPECT_TRUE(selection.listed(without_mic, settings).empty());
        EXPECT_EQ(selection.listed(kListed, settings), std::vector{AudioDirection::Input});

        settings.input_device = "default";
        auto other_default = kListed;
        other_default.inputs.front().name = "System default (Webcam)";
        other_default.outputs.front().name = "System default (Speakers)";
        EXPECT_EQ(selection.listed(other_default, settings),
                  (std::vector{AudioDirection::Input, AudioDirection::Output}));
    }

    TEST(DeviceSelection, UnchangedDefaultsAndUnrelatedAggregateChangesDoNotReopenDevices) {
        DeviceSelection selection;
        const AudioSettings settings;
        EXPECT_TRUE(selection.listed(kListed, settings).empty());
        for (int notification = 0; notification < 20; ++notification)
            EXPECT_TRUE(selection.listed(kListed, settings).empty());

        auto with_aggregate = kListed;
        with_aggregate.inputs.push_back({.id = "name:Driscord screen share#0", .name = "Driscord screen share"});
        EXPECT_TRUE(selection.listed(with_aggregate, settings).empty())
            << "an unrelated aggregate appearing must not reopen the selected defaults";
        EXPECT_TRUE(selection.listed(kListed, settings).empty())
            << "an unrelated aggregate disappearing must not reopen the selected defaults";
    }

    TEST(DeviceSelection, ARefusalChangesOnlyWhenItDiffers) {
        DeviceSelection selection;
        const std::string requested = "name:Gone#0";
        EXPECT_FALSE(selection.refused(std::nullopt));
        EXPECT_TRUE(selection.refused(AudioDirection::Input, requested));
        EXPECT_FALSE(selection.refused(AudioDirection::Input, requested));
        EXPECT_EQ(selection.refused_direction(), AudioDirection::Input);
        EXPECT_EQ(selection.refused_requested(), requested);
        EXPECT_TRUE(selection.refused(std::nullopt));
        EXPECT_EQ(selection.refused_direction(), std::nullopt);
    }

} // namespace
