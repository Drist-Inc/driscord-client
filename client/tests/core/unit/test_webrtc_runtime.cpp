#include "config.hpp"
#include "headless_audio.hpp"
#include "media/runtime.hpp"
#include "media/video/screen/capture.hpp"
#include "wait_helpers.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace driscord::media::detail {
    struct WebRtcRuntimeTestAccess {
        static bool initialized(const WebRtcRuntime& runtime) { return runtime.audio_device_initialized(); }
    };
} // namespace driscord::media::detail

namespace {

    using namespace std::chrono_literals;
    using driscord::media::InjectedAudioDeviceConfig;
    using driscord::media::kDefaultAudioDeviceId;
    using driscord::media::ScreenCapture;
    using driscord::media::WebRtcRuntime;
    using driscord::media::WebRtcRuntimeConfig;
    using driscord::media::detail::WebRtcRuntimeTestAccess;
    using test_util::EventCollector;

    WebRtcRuntimeConfig injected_audio(int sample_rate_hz, size_t channels, size_t max_buffered_frames) {
        return {.injected_audio_device = InjectedAudioDeviceConfig{
                    .sample_rate_hz = sample_rate_hz,
                    .channels = channels,
                    .max_buffered_frames = max_buffered_frames,
                    .on_rendered_audio = {},
                }};
    }

} // namespace

TEST(WebRtcRuntime, IdlePlatformAudioCanShutDownWithoutOpeningADevice) {
    WebRtcRuntimeConfig config;
    config.microphone_gate = true;
    config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
    {
        WebRtcRuntime idle(config);
        EXPECT_FALSE(WebRtcRuntimeTestAccess::initialized(idle));
    }

    WebRtcRuntime runtime(config);
    runtime.set_echo_cancellation(true);
    runtime.set_chosen_devices("saved-input", "saved-output");
    runtime.set_microphone_test_processing({});
    runtime.set_microphone_test_volume(0.5f);
    runtime.stop_ringing();
    runtime.stop_soundboard();
    EXPECT_FALSE(runtime.microphone_test_active());
    EXPECT_FALSE(WebRtcRuntimeTestAccess::initialized(runtime));
}

TEST(WebRtcRuntime, FirstNotificationInitializesPlatformAudioWithoutASession) {
    WebRtcRuntime runtime;
    EXPECT_FALSE(runtime.play_notification(driscord::media::NotificationSound::Message, 0));
    EXPECT_FALSE(WebRtcRuntimeTestAccess::initialized(runtime));
    // Exercise native playout below one PCM quantization step.
    ASSERT_TRUE(runtime.play_notification(driscord::media::NotificationSound::Message, 1e-6f));
    EXPECT_TRUE(WebRtcRuntimeTestAccess::initialized(runtime));
    EXPECT_FALSE(runtime.sessions_open());
}

TEST(WebRtcRuntime, InjectedAudioValidatesFrameShapeAndBoundsQueue) {
    WebRtcRuntime runtime(injected_audio(48'000, 1, 1));
    EXPECT_TRUE(WebRtcRuntimeTestAccess::initialized(runtime));
    std::vector<int16_t> short_frame(479, 1);
    std::vector<int16_t> frame(480, 1);

    EXPECT_FALSE(runtime.submit_recorded_audio_10ms(short_frame));
    EXPECT_TRUE(runtime.submit_recorded_audio_10ms(frame));
    EXPECT_FALSE(runtime.submit_recorded_audio_10ms(frame));
}

TEST(WebRtcRuntime, SystemEchoReferenceIsIndependentOfNoiseSuppression) {
    auto config = injected_audio(48'000, 1, 1);
    config.microphone_gate = true;
    WebRtcRuntime runtime(config);
    const std::vector<int16_t> reference(driscord::media::kFramesPer10ms * driscord::media::kSystemAudioChannels, 1234);
    using driscord::media::NoiseSuppression;
    for (const auto mode : {NoiseSuppression::WebRtc, NoiseSuppression::Rnnoise, NoiseSuppression::Off}) {
        runtime.set_noise_suppression(mode);
        EXPECT_TRUE(runtime.submit_echo_reference_10ms(reference));
        runtime.set_echo_cancellation(false);
        EXPECT_FALSE(runtime.submit_echo_reference_10ms(reference));
        runtime.set_echo_cancellation(true);
        EXPECT_TRUE(runtime.submit_echo_reference_10ms(reference));
    }
}

TEST(WebRtcRuntime, NotificationsPlayWithoutAConnectedRoom) {
    std::atomic<size_t> audible{0};
    std::atomic<size_t> silent_after{0};
    WebRtcRuntimeConfig config;
    config.injected_audio_device =
        InjectedAudioDeviceConfig{.on_rendered_audio = [&](std::span<const int16_t> samples, int, size_t) {
            if (std::ranges::any_of(samples, [](auto sample) { return sample != 0; }))
                ++audible;
            else if (audible > 0)
                ++silent_after;
        }};
    WebRtcRuntime runtime(config);
    runtime.play_notification(driscord::media::NotificationSound::ChannelJoin, 1);
    ASSERT_TRUE(test_util::wait_until([&] { return audible > 0; }, std::chrono::seconds(3)));
    ASSERT_TRUE(test_util::wait_until([&] { return silent_after > 5; }, std::chrono::seconds(3)));
    EXPECT_FALSE(runtime.sessions_open());
}

TEST(WebRtcRuntime, IncomingRingingUsesExistingPlayoutAndCancelsWithoutAConnectedRoom) {
    std::atomic<size_t> audible{0};
    std::atomic<size_t> silent_after{0};
    WebRtcRuntimeConfig config;
    config.injected_audio_device =
        InjectedAudioDeviceConfig{.on_rendered_audio = [&](std::span<const int16_t> samples, int, size_t) {
            if (std::ranges::any_of(samples, [](auto sample) { return sample != 0; }))
                ++audible;
            else if (audible > 0)
                ++silent_after;
        }};
    WebRtcRuntime runtime(config);
    runtime.ring(1, std::chrono::seconds(12));
    ASSERT_TRUE(test_util::wait_until([&] { return audible > 0; }, std::chrono::seconds(3)));
    runtime.stop_ringing();
    ASSERT_TRUE(test_util::wait_until([&] { return silent_after > 5; }, std::chrono::seconds(3)));
    const auto stopped_at = audible.load();
    EXPECT_FALSE(test_util::wait_until([&] { return audible > stopped_at; }, std::chrono::milliseconds(5600)));
    EXPECT_FALSE(runtime.sessions_open());
}

TEST(WebRtcRuntime, PlatformAudioRejectsInjectedFrames) {
    WebRtcRuntime runtime;
    const std::vector<int16_t> frame(480, 1);
    EXPECT_FALSE(runtime.submit_recorded_audio_10ms(frame));
}

TEST(WebRtcRuntime, EnumeratesNativeAudioDevicesWithOpaqueUniqueIds) {
    WebRtcRuntime runtime;
    EXPECT_FALSE(WebRtcRuntimeTestAccess::initialized(runtime));
    const auto inputs = runtime.recording_devices();
    EXPECT_TRUE(WebRtcRuntimeTestAccess::initialized(runtime));
    const auto outputs = runtime.playout_devices();
    if (inputs.empty() || outputs.empty()) {
        GTEST_SKIP() << "No native audio service/devices in this environment";
    }

    const auto verify = [](const auto& devices) {
        EXPECT_EQ(devices.front().id, "default");
        std::unordered_set<std::string> ids;
        for (const auto& device : devices) {
            EXPECT_FALSE(device.id.empty());
            EXPECT_FALSE(device.name.empty());
            EXPECT_TRUE(ids.insert(device.id).second) << device.id;
        }
    };
    verify(inputs);
    verify(outputs);

    EXPECT_EQ(runtime.set_recording_device(kDefaultAudioDeviceId), kDefaultAudioDeviceId);
    EXPECT_EQ(runtime.set_playout_device(kDefaultAudioDeviceId), kDefaultAudioDeviceId);
    if (inputs.size() > 1) {
        const auto applied = runtime.set_recording_device(inputs[1].id);
        ASSERT_TRUE(applied.has_value());
        EXPECT_TRUE(*applied == inputs[1].id || *applied == kDefaultAudioDeviceId) << *applied;
        EXPECT_EQ(runtime.set_recording_device(kDefaultAudioDeviceId), kDefaultAudioDeviceId);
    }
    if (outputs.size() > 1) {
        const auto applied = runtime.set_playout_device(outputs[1].id);
        ASSERT_TRUE(applied.has_value());
        EXPECT_TRUE(*applied == outputs[1].id || *applied == kDefaultAudioDeviceId) << *applied;
        EXPECT_EQ(runtime.set_playout_device(kDefaultAudioDeviceId), kDefaultAudioDeviceId);
    }
    EXPECT_EQ(runtime.set_recording_device("missing-device"), kDefaultAudioDeviceId);
    EXPECT_EQ(runtime.set_playout_device("missing-device"), kDefaultAudioDeviceId);
}

TEST(WebRtcRuntime, InjectedAudioWithoutPlatformPlayoutChoosesNoDevice) {
    WebRtcRuntime runtime(injected_audio(48'000, 2, 10));
    EXPECT_TRUE(runtime.recording_devices().empty());
    EXPECT_TRUE(runtime.playout_devices().empty());
    EXPECT_EQ(runtime.set_recording_device(kDefaultAudioDeviceId), std::nullopt);
    EXPECT_EQ(runtime.set_playout_device(kDefaultAudioDeviceId), std::nullopt);
}

TEST(WebRtcRuntime, UnsupportedInjectedDeviceQueriesDoNotWaitForPlayout) {
    std::promise<void> rendering;
    std::promise<void> queried;
    auto done = queried.get_future();
    auto config = injected_audio(48'000, 1, 10);
    config.injected_audio_device->on_rendered_audio = [&](auto, int, size_t) {
        if (!done.valid())
            return;
        rendering.set_value();
        EXPECT_EQ(done.wait_for(3s), std::future_status::ready);
        done = {};
    };
    WebRtcRuntime runtime(std::move(config));
    ASSERT_TRUE(runtime.play_notification(driscord::media::NotificationSound::Message, 1));
    ASSERT_EQ(rendering.get_future().wait_for(3s), std::future_status::ready);

    // The helper must wait for the in-flight render before it can start the next playout.
    EXPECT_TRUE(runtime.play_notification(driscord::media::NotificationSound::Message, 1));
    EXPECT_TRUE(runtime.recording_devices().empty());
    EXPECT_TRUE(runtime.playout_devices().empty());
    EXPECT_FALSE(runtime.set_recording_device(kDefaultAudioDeviceId));
    EXPECT_FALSE(runtime.set_playout_device(kDefaultAudioDeviceId));
    queried.set_value();
}

TEST(WebRtcRuntime, PlatformPlayoutTakesInjectedFramesAndChoosesOnlyTheOutput) {
    auto config = injected_audio(48'000, 2, 2);
    config.injected_audio_device->platform_playout = true;
    WebRtcRuntime runtime(std::move(config));

    const std::vector<int16_t> frame(960, 1);
    EXPECT_FALSE(runtime.submit_recorded_audio_10ms(std::vector<int16_t>(480, 1)));
    EXPECT_TRUE(runtime.submit_recorded_audio_10ms(frame));
    EXPECT_TRUE(runtime.submit_recorded_audio_10ms(frame));
    EXPECT_FALSE(runtime.submit_recorded_audio_10ms(frame));

    EXPECT_TRUE(runtime.recording_devices().empty());
    EXPECT_EQ(runtime.set_recording_device(kDefaultAudioDeviceId), std::nullopt);

    if (runtime.audio_device_degraded()) {
        EXPECT_TRUE(runtime.playout_devices().empty());
        EXPECT_EQ(runtime.set_playout_device(kDefaultAudioDeviceId), std::nullopt);
        return;
    }
    const auto outputs = runtime.playout_devices();
    if (outputs.empty()) {
        GTEST_SKIP() << "No native audio output in this environment";
    }
    EXPECT_EQ(outputs.front().id, kDefaultAudioDeviceId);
    EXPECT_EQ(runtime.set_playout_device("missing-device"), kDefaultAudioDeviceId);
    EXPECT_EQ(runtime.set_playout_device(kDefaultAudioDeviceId), kDefaultAudioDeviceId);
}

TEST(WebRtcRuntime, RejectsInvalidInjectedAudio) {
    EXPECT_THROW(WebRtcRuntime(injected_audio(12'345, 1, 500)), std::invalid_argument);
    auto config = injected_audio(48'000, 2, 500);
    config.injected_audio_device->platform_playout = true;
    config.injected_audio_device->on_rendered_audio = [](std::span<const int16_t>, int, size_t) {};
    EXPECT_THROW(WebRtcRuntime(std::move(config)), std::invalid_argument);
}

TEST(WebRtcRuntime, MicrophoneTestNeedsTheGateAndAPlatformDevice) {
    auto config = test_util::headless_audio_runtime();
    config.microphone_gate = true;
    WebRtcRuntime injected(std::move(config));
    EXPECT_FALSE(injected.start_microphone_test(400ms));
    EXPECT_FALSE(injected.microphone_test_active());

    WebRtcRuntime ungated;
    EXPECT_FALSE(ungated.start_microphone_test(400ms));
    EXPECT_FALSE(ungated.microphone_test_active());
    EXPECT_EQ(ungated.microphone_test_level_dbfs(), driscord::media::kSilenceDbfs);
    EXPECT_FALSE(ungated.microphone_test_gate_open());
    ungated.stop_microphone_test();
}

TEST(WebRtcRuntime, MicrophoneTestStartsStopsAndEndsWithItsRuntime) {
    WebRtcRuntimeConfig config;
    config.microphone_gate = true;
    auto runtime = std::make_unique<WebRtcRuntime>(std::move(config));
    if (runtime->audio_device_degraded()) {
        EXPECT_FALSE(runtime->start_microphone_test(400ms));
        return;
    }
    if (!runtime->start_microphone_test(400ms)) {
        GTEST_SKIP() << "The native audio devices do not open in this environment";
    }
    EXPECT_TRUE(runtime->microphone_test_active());
    EXPECT_TRUE(runtime->start_microphone_test(400ms));

    runtime->set_microphone_test_volume(0.5f);
    runtime->set_microphone_test_processing({});
    runtime->set_input_gain(1.5f);
    runtime->set_rnnoise(true);
    EXPECT_EQ(runtime->set_recording_device(kDefaultAudioDeviceId), kDefaultAudioDeviceId);
    EXPECT_EQ(runtime->set_playout_device(kDefaultAudioDeviceId), kDefaultAudioDeviceId);
    EXPECT_TRUE(runtime->microphone_test_active());

    runtime->stop_microphone_test();
    EXPECT_FALSE(runtime->microphone_test_active());
    EXPECT_EQ(runtime->microphone_test_level_dbfs(), driscord::media::kSilenceDbfs);

    runtime->set_chosen_devices("name:Gone#0", "name:Gone#0");
    ASSERT_TRUE(runtime->start_microphone_test(400ms));
    runtime.reset();
}

TEST(ScreenCapture, PreviewCanBeDetachedWhileTheSenderHasNoConsumers) {
    WebRtcRuntime runtime(test_util::headless_audio_runtime());
    EventCollector<std::pair<int, int>> previews;
    driscord::media::ScreenCaptureCallbacks callbacks;
    callbacks.on_preview = [&previews](auto, driscord::media::VideoFrameView frame) {
        const auto& bgra = std::get<driscord::media::BgraVideoFrameView>(frame);
        previews.push({bgra.width, bgra.height});
    };
    ScreenCapture capture(runtime, std::move(callbacks));
    capture.set_preview_enabled(true);

    constexpr int kWidth = 64;
    constexpr int kHeight = 36;
    const std::vector<uint8_t> bgra(static_cast<size_t>(kWidth * kHeight * 4), 127);
    // Preview delivery is independent of the sender rejecting an unwatched frame.
    EXPECT_FALSE(capture.submit_bgra_frame(bgra, kWidth, kHeight, kWidth * 4, 1'000'000));
    ASSERT_TRUE(previews.wait_for_count(1, 2s));
    EXPECT_EQ(previews.snapshot().front(), std::make_pair(kWidth, kHeight));

    capture.set_preview_enabled(false);
    (void) capture.submit_bgra_frame(bgra, kWidth, kHeight, kWidth * 4, 1'033'333);
    EXPECT_EQ(previews.snapshot().size(), 1u);

    capture.set_preview_enabled(true);
    EXPECT_FALSE(capture.submit_bgra_frame(bgra, kWidth, kHeight, kWidth * 4, 2'000'000));
    EXPECT_TRUE(previews.wait_for_count(2, 2s));
}

TEST(ScreenCapture, CpuCaptureRoutesSharedPixelsToBothPreviewConsumers) {
    WebRtcRuntime runtime(test_util::headless_audio_runtime());
    EventCollector<std::pair<int, int>> previews, remote;
    driscord::media::ScreenCaptureCallbacks callbacks;
    callbacks.on_preview = [&](auto mode, driscord::media::VideoFrameView frame) {
        const auto* bgra = std::get_if<driscord::media::BgraVideoFrameView>(&frame);
        (mode == driscord::media::PreviewMode::Remote ? remote : previews)
            .push(bgra ? std::pair{bgra->width, bgra->height} : std::pair{0, 0});
    };
    ScreenCapture capture(runtime, std::move(callbacks));
    capture.set_remote_preview_enabled(true);
    capture.set_preview_enabled(true);

    constexpr int kWidth = 1920;
    constexpr int kHeight = 1080;
    const std::vector<uint8_t> bgra(static_cast<size_t>(kWidth * kHeight * 4), 127);
    (void) capture.submit_bgra_frame(bgra, kWidth, kHeight, kWidth * 4, 1'000'000);
    ASSERT_TRUE(previews.wait_for_count(1, 2s));
    EXPECT_EQ(previews.snapshot().back(),
              std::make_pair(driscord::media::kLocalPreviewMaxWidth, driscord::media::kLocalPreviewMaxHeight));

    ASSERT_TRUE(remote.wait_for_count(1, 2s));
    EXPECT_EQ(remote.snapshot(), previews.snapshot());
    capture.set_preview_enabled(false);
    (void) capture.submit_bgra_frame(bgra, kWidth, kHeight, kWidth * 4, 2'000'000);
    ASSERT_TRUE(remote.wait_for_count(2, 2s));
    EXPECT_EQ(previews.snapshot().size(), 1u);
    EXPECT_EQ(remote.snapshot().back(),
              std::make_pair(driscord::media::kRemotePreviewMaxWidth, driscord::media::kRemotePreviewMaxHeight));
}

TEST(ScreenCapture, DesktopCaptureProducesPreviewFrame) {
    using driscord::media::DesktopCaptureKind;

    if (std::getenv("DRISCORD_TEST_NO_DESKTOP_CAPTURE") != nullptr) {
        GTEST_SKIP() << "Desktop capture disabled for this environment";
    }

    const auto sources = ScreenCapture::sources(DesktopCaptureKind::Screen);
    if (sources.empty()) {
        GTEST_SKIP() << "No desktop capture source in this environment";
    }

    WebRtcRuntime runtime(injected_audio(48'000, 2, 500));
    EventCollector<std::pair<int, int>> previews;
    EventCollector<std::string> errors;
    driscord::media::ScreenCaptureCallbacks callbacks;
    callbacks.on_error = [&errors](std::string message) { errors.push(std::move(message)); };
    callbacks.on_preview = [&previews](auto, driscord::media::VideoFrameView frame) {
        const auto& bgra = std::get<driscord::media::BgraVideoFrameView>(frame);
        previews.push({bgra.width, bgra.height});
    };
    ScreenCapture capture(runtime, std::move(callbacks));
    capture.set_preview_enabled(true);
    ASSERT_TRUE(capture.start(DesktopCaptureKind::Screen,
                              sources.front().id,
                              30,
                              1920,
                              1080,
                              driscord::media::kDefaultWindowCaptureMethod));
    ASSERT_TRUE(test_util::wait_until([&] { return !previews.snapshot().empty() || !errors.snapshot().empty(); }, 5s));
    ASSERT_TRUE(errors.snapshot().empty()) << errors.snapshot().front();
    const auto [width, height] = previews.snapshot().front();
    EXPECT_GT(width, 0);
    EXPECT_GT(height, 0);
    capture.stop();
}

TEST(ScreenCapture, PortalTargetIsListedWithoutThePicker) {
    using driscord::media::DesktopCaptureKind;

    if (!ScreenCapture::portal_available()) {
        GTEST_SKIP() << "No Wayland session with PipeWire";
    }

    const auto first = ScreenCapture::sources(DesktopCaptureKind::Portal);
    const auto second = ScreenCapture::sources(DesktopCaptureKind::Portal);
    ASSERT_EQ(first.size(), 1u);
    ASSERT_EQ(second.size(), 1u);
    EXPECT_NE(first.front().id, second.front().id);

    const auto thumbnail = ScreenCapture::thumbnail(DesktopCaptureKind::Portal, first.front().id, 240, 150);
    EXPECT_TRUE(thumbnail.rgba.empty());
}
