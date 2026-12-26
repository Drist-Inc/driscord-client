#include "media/audio/devices/create_adm.hpp"
#include "media/audio/devices/selection.hpp"
#include "media/audio/devices/sysaudio_adm.hpp"
#include "media/audio/playback/notification.hpp"
#include "media/audio/system/capture.hpp"
#include "media/media_config.hpp"

#include "api/audio/audio_device_defines.h"
#include "rtc_base/thread.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
    using driscord::media::kDefaultAudioDeviceId;
    using driscord::media::kFramesPer10ms;
    using driscord::media::kSampleRateHz;
    using driscord::media::detail::guard_stream_starts;
    using driscord::media::detail::list_audio_devices;
    using driscord::media::detail::make_dummy_audio_device;
    using driscord::media::detail::make_sysaudio_device;
    using driscord::media::detail::NotificationPlayout;
    using driscord::media::detail::select_audio_device;
    using driscord::media::detail::sysaudio_output_on_default_device;

    class MockAudioDeviceEngine final : public sysaudio::AudioDeviceEngine {
    public:
        std::vector<sysaudio::AudioDeviceInfo> inputs;
        std::vector<sysaudio::AudioDeviceInfo> outputs;

        std::atomic<bool> fail_start_input{false};
        std::atomic<bool> fail_start_output{false};
        std::atomic<bool> fail_set_input_device{false};
        std::atomic<bool> fail_set_output_device{false};
        std::atomic<bool> on_default_output{true};
        std::atomic<uint32_t> capture_delay{0};
        std::atomic<uint32_t> playout_delay{0};

        std::atomic<int> start_input_calls{0};
        std::atomic<int> stop_input_calls{0};
        std::atomic<int> set_input_device_calls{0};
        std::atomic<int> start_output_calls{0};
        std::atomic<int> stop_output_calls{0};
        std::atomic<int> set_output_device_calls{0};

        std::string last_input_device_id;
        std::string last_output_device_id;
        sysaudio::AudioStreamConfig last_input_config{};
        sysaudio::AudioStreamConfig last_output_config{};
        sysaudio::AudioDeviceStats mock_input_stats{};
        sysaudio::AudioDeviceStats mock_output_stats{};

        std::vector<sysaudio::AudioDeviceInfo> list_devices(sysaudio::AudioDirection direction) override {
            std::scoped_lock lock(mutex_);
            return direction == sysaudio::AudioDirection::Input ? inputs : outputs;
        }

        bool start_input(std::string_view device_id, sysaudio::AudioStreamConfig config, CaptureCallback cb) override {
            ++start_input_calls;
            std::scoped_lock lock(mutex_);
            if (fail_start_input.load(std::memory_order_acquire) || !cb || !config.valid()) {
                return false;
            }
            last_input_device_id = std::string(device_id);
            last_input_config = config;
            capture_cb_ = std::move(cb);
            input_running_.store(true, std::memory_order_release);
            return true;
        }

        void stop_input() override {
            ++stop_input_calls;
            input_running_.store(false, std::memory_order_release);
            std::scoped_lock lock(mutex_);
            capture_cb_ = nullptr;
        }

        bool input_running() const override { return input_running_.load(std::memory_order_acquire); }

        bool set_input_device(std::string_view device_id) override {
            ++set_input_device_calls;
            std::scoped_lock lock(mutex_);
            if (fail_set_input_device.load(std::memory_order_acquire)) {
                return false;
            }
            last_input_device_id = std::string(device_id);
            return true;
        }

        bool start_output(std::string_view device_id, sysaudio::AudioStreamConfig config, PlayoutCallback cb) override {
            ++start_output_calls;
            std::scoped_lock lock(mutex_);
            if (fail_start_output.load(std::memory_order_acquire) || !cb || !config.valid()) {
                return false;
            }
            last_output_device_id = std::string(device_id);
            last_output_config = config;
            playout_cb_ = std::move(cb);
            output_running_.store(true, std::memory_order_release);
            return true;
        }

        void stop_output() override {
            ++stop_output_calls;
            output_running_.store(false, std::memory_order_release);
            std::scoped_lock lock(mutex_);
            playout_cb_ = nullptr;
        }

        bool output_running() const override { return output_running_.load(std::memory_order_acquire); }

        bool set_output_device(std::string_view device_id) override {
            ++set_output_device_calls;
            std::scoped_lock lock(mutex_);
            if (fail_set_output_device.load(std::memory_order_acquire)) {
                return false;
            }
            last_output_device_id = std::string(device_id);
            return true;
        }

        uint32_t capture_delay_ms() const override { return capture_delay.load(std::memory_order_acquire); }

        uint32_t playout_delay_ms() const override { return playout_delay.load(std::memory_order_acquire); }

        sysaudio::AudioDeviceStats input_stats() const override {
            std::scoped_lock lock(mutex_);
            auto stats = mock_input_stats;
            stats.delay_ms = capture_delay.load(std::memory_order_acquire);
            return stats;
        }

        sysaudio::AudioDeviceStats output_stats() const override {
            std::scoped_lock lock(mutex_);
            auto stats = mock_output_stats;
            stats.delay_ms = playout_delay.load(std::memory_order_acquire);
            return stats;
        }

        bool output_on_default_device() const override {
            return output_running_.load(std::memory_order_acquire) && on_default_output.load(std::memory_order_acquire);
        }

        std::string backend_name() const override { return "mock"; }

        CaptureCallback snapshot_capture_cb() const {
            std::scoped_lock lock(mutex_);
            return capture_cb_;
        }

        PlayoutCallback snapshot_playout_cb() const {
            std::scoped_lock lock(mutex_);
            return playout_cb_;
        }

        void emit_capture(const sysaudio::AudioCaptureFrame& frame) const {
            if (auto cb = snapshot_capture_cb()) {
                cb(frame);
            }
        }

        size_t pull_playout(sysaudio::AudioPlayoutRequest request) const {
            if (auto cb = snapshot_playout_cb()) {
                return cb(request);
            }
            return 0;
        }

    private:
        mutable std::mutex mutex_;
        std::atomic<bool> input_running_{false};
        std::atomic<bool> output_running_{false};
        CaptureCallback capture_cb_;
        PlayoutCallback playout_cb_;
    };

    class RecordingTransport final : public webrtc::AudioTransport {
    public:
        using webrtc::AudioTransport::RecordedDataIsAvailable;

        int32_t RecordedDataIsAvailable(const void* audio_samples,
                                        size_t n_samples,
                                        size_t n_bytes_per_sample,
                                        size_t n_channels,
                                        uint32_t samples_per_sec,
                                        uint32_t total_delay_ms,
                                        int32_t clock_drift,
                                        uint32_t current_mic_level,
                                        bool key_pressed,
                                        uint32_t& new_mic_level,
                                        std::optional<int64_t> capture_time_ns) override {
            new_mic_level = 0;
            {
                std::scoped_lock lock(mutex_);
                last_capture_frames = n_samples;
                last_capture_bytes_per_frame = n_bytes_per_sample;
                last_capture_channels = n_channels;
                last_capture_rate = samples_per_sec;
                last_total_delay_ms = total_delay_ms;
                last_clock_drift = clock_drift;
                last_mic_level = current_mic_level;
                last_key_pressed = key_pressed;
                last_capture_time_ns = capture_time_ns;
                const auto* pcm = static_cast<const int16_t*>(audio_samples);
                last_capture_samples.assign(pcm, pcm + (n_samples * n_channels));
            }
            capture_calls.fetch_add(1, std::memory_order_release);
            if (on_capture) {
                on_capture();
            }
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
            {
                std::scoped_lock lock(mutex_);
                last_playout_frames = n_samples;
                last_playout_bytes_per_frame = n_bytes_per_sample;
                last_playout_channels = n_channels;
                last_playout_rate = samples_per_sec;
            }
            if (elapsed_time_ms) {
                *elapsed_time_ms = 0;
            }
            if (ntp_time_ms) {
                *ntp_time_ms = -1;
            }
            if (playout_return_code != 0) {
                n_samples_out = 0;
                playout_calls.fetch_add(1, std::memory_order_release);
                return playout_return_code;
            }
            auto* dst = static_cast<int16_t*>(audio_samples);
            const size_t frames_to_fill = playout_frames_override.value_or(n_samples);
            for (size_t i = 0; i < frames_to_fill * n_channels; ++i) {
                dst[i] = playout_fill_value;
            }
            n_samples_out = frames_to_fill * n_channels;
            playout_calls.fetch_add(1, std::memory_order_release);
            if (on_playout) {
                on_playout();
            }
            return 0;
        }

        void PullRenderData(int, int, size_t, size_t, void*, int64_t*, int64_t*) override {}

        std::atomic<int> capture_calls{0};
        std::atomic<int> playout_calls{0};
        std::function<void()> on_capture;
        std::function<void()> on_playout;
        int16_t playout_fill_value = 1234;
        std::optional<size_t> playout_frames_override;
        int32_t playout_return_code = 0;

        mutable std::mutex mutex_;
        size_t last_capture_frames = 0;
        size_t last_capture_bytes_per_frame = 0;
        size_t last_capture_channels = 0;
        uint32_t last_capture_rate = 0;
        uint32_t last_total_delay_ms = 0;
        int32_t last_clock_drift = -1;
        uint32_t last_mic_level = 99;
        bool last_key_pressed = true;
        std::optional<int64_t> last_capture_time_ns;
        std::vector<int16_t> last_capture_samples;

        size_t last_playout_frames = 0;
        size_t last_playout_bytes_per_frame = 0;
        size_t last_playout_channels = 0;
        uint32_t last_playout_rate = 0;
    };

    TEST(SysaudioAdm, LifecycleCapabilitiesAndNullEngine) {
        EXPECT_EQ(make_sysaudio_device(nullptr), nullptr);

        auto engine = std::make_unique<MockAudioDeviceEngine>();
        auto adm = make_sysaudio_device(std::move(engine));
        ASSERT_NE(adm, nullptr);

        webrtc::AudioDeviceModule::AudioLayer layer = webrtc::AudioDeviceModule::kDummyAudio;
        EXPECT_EQ(adm->ActiveAudioLayer(&layer), 0);
        EXPECT_EQ(layer, webrtc::AudioDeviceModule::kPlatformDefaultAudio);
        EXPECT_EQ(adm->ActiveAudioLayer(nullptr), -1);

        EXPECT_FALSE(adm->Initialized());
        EXPECT_EQ(adm->InitPlayout(), -1);
        EXPECT_EQ(adm->InitRecording(), -1);
        EXPECT_EQ(adm->Init(), 0);
        EXPECT_TRUE(adm->Initialized());

        bool available = false;
        EXPECT_EQ(adm->PlayoutIsAvailable(&available), 0);
        EXPECT_TRUE(available);
        available = false;
        EXPECT_EQ(adm->RecordingIsAvailable(&available), 0);
        EXPECT_TRUE(available);

        EXPECT_EQ(adm->InitSpeaker(), 0);
        EXPECT_TRUE(adm->SpeakerIsInitialized());
        EXPECT_EQ(adm->InitMicrophone(), 0);
        EXPECT_TRUE(adm->MicrophoneIsInitialized());

        bool stereo = false;
        EXPECT_EQ(adm->StereoPlayoutIsAvailable(&stereo), 0);
        EXPECT_TRUE(stereo);
        EXPECT_EQ(adm->StereoPlayout(&stereo), 0);
        EXPECT_TRUE(stereo);
        EXPECT_EQ(adm->SetStereoPlayout(false), 0);
        EXPECT_EQ(adm->StereoPlayout(&stereo), 0);
        EXPECT_FALSE(stereo);

        stereo = false;
        EXPECT_EQ(adm->StereoRecordingIsAvailable(&stereo), 0);
        EXPECT_TRUE(stereo);
        EXPECT_EQ(adm->StereoRecording(&stereo), 0);
        EXPECT_FALSE(stereo);
        EXPECT_EQ(adm->SetStereoRecording(true), 0);
        EXPECT_EQ(adm->StereoRecording(&stereo), 0);
        EXPECT_TRUE(stereo);

        EXPECT_FALSE(adm->BuiltInAECIsAvailable());
        EXPECT_FALSE(adm->BuiltInAGCIsAvailable());
        EXPECT_FALSE(adm->BuiltInNSIsAvailable());
        EXPECT_EQ(adm->EnableBuiltInAEC(true), -1);
        EXPECT_EQ(adm->EnableBuiltInAGC(true), -1);
        EXPECT_EQ(adm->EnableBuiltInNS(true), -1);

        EXPECT_EQ(adm->Terminate(), 0);
        EXPECT_FALSE(adm->Initialized());
        EXPECT_FALSE(adm->SpeakerIsInitialized());
        EXPECT_FALSE(adm->MicrophoneIsInitialized());

        EXPECT_EQ(adm->Init(), 0);
        EXPECT_TRUE(adm->Initialized());
    }

    TEST(SysaudioAdm, DeviceEnumerationGuidSelectionAndBufferTermination) {
        auto mock = std::make_unique<MockAudioDeviceEngine>();
        auto* const raw = mock.get();
        const std::string long_name(static_cast<size_t>(webrtc::kAdmMaxDeviceNameSize) + 32, 'A');
        const std::string long_id(static_cast<size_t>(webrtc::kAdmMaxGuidSize) + 32, 'B');
        raw->outputs = {
            {.id = "sink-builtin", .name = "Built-in Speakers", .is_default = true},
            {.id = "sink-usb", .name = "USB DAC", .is_default = false},
            {.id = long_id, .name = long_name, .is_default = false},
        };
        raw->inputs = {
            {.id = "src-mic", .name = "Built-in Mic", .is_default = false},
            {.id = "src-headset", .name = "Headset Mic", .is_default = true},
        };

        auto adm = make_sysaudio_device(std::move(mock));
        ASSERT_EQ(adm->Init(), 0);

        const auto outputs = list_audio_devices(*adm, false);
        ASSERT_EQ(outputs.size(), 4u);
        EXPECT_EQ(outputs[0].id, kDefaultAudioDeviceId);
        EXPECT_EQ(outputs[1].id, "guid:sink-builtin");
        EXPECT_EQ(outputs[1].name, "Built-in Speakers");
        EXPECT_EQ(outputs[2].id, "guid:sink-usb");
        EXPECT_EQ(outputs[2].name, "USB DAC");
        EXPECT_EQ(outputs[3].name.size(), static_cast<size_t>(webrtc::kAdmMaxDeviceNameSize - 1));

        // Verify strict null termination for oversized names and GUIDs.
        std::array<char, webrtc::kAdmMaxDeviceNameSize> name_buf{};
        std::array<char, webrtc::kAdmMaxGuidSize> guid_buf{};
        name_buf.fill('X');
        guid_buf.fill('Y');
#if defined(WEBRTC_WIN)
        constexpr uint16_t kLongIndex = 2;
        constexpr uint16_t kOutOfRangeIndex = 3;
#else
        constexpr uint16_t kLongIndex = 3;
        constexpr uint16_t kOutOfRangeIndex = 4;
#endif
        ASSERT_EQ(adm->PlayoutDeviceName(kLongIndex, name_buf.data(), guid_buf.data()), 0);
        EXPECT_EQ(name_buf.back(), '\0');
        EXPECT_EQ(guid_buf.back(), '\0');
        EXPECT_EQ(std::strlen(name_buf.data()), static_cast<size_t>(webrtc::kAdmMaxDeviceNameSize - 1));
        EXPECT_EQ(std::strlen(guid_buf.data()), static_cast<size_t>(webrtc::kAdmMaxGuidSize - 1));
        EXPECT_EQ(adm->PlayoutDeviceName(kOutOfRangeIndex, name_buf.data(), guid_buf.data()), -1);

        const auto inputs = list_audio_devices(*adm, true);
        ASSERT_EQ(inputs.size(), 3u);
        EXPECT_EQ(inputs[0].id, kDefaultAudioDeviceId);
        EXPECT_EQ(inputs[1].id, "guid:src-mic");
        EXPECT_EQ(inputs[2].id, "guid:src-headset");

        // Selection resolves GUIDs and passes full untruncated engine IDs on start.
        ASSERT_EQ(select_audio_device(*adm, false, outputs[3].id), outputs[3].id);
        ASSERT_EQ(adm->InitPlayout(), 0);
        ASSERT_EQ(adm->StartPlayout(), 0);
        EXPECT_EQ(raw->last_output_device_id, long_id);
        ASSERT_EQ(adm->StopPlayout(), 0);

        ASSERT_EQ(select_audio_device(*adm, true, "guid:src-headset"), "guid:src-headset");
        ASSERT_EQ(adm->InitRecording(), 0);
        ASSERT_EQ(adm->StartRecording(), 0);
        EXPECT_EQ(raw->last_input_device_id, "src-headset");
        ASSERT_EQ(adm->StopRecording(), 0);

        // Missing GUID falls back to default.
        EXPECT_EQ(select_audio_device(*adm, false, "guid:does-not-exist"), kDefaultAudioDeviceId);

        // Empty device list returns 0 devices.
        raw->inputs.clear();
        EXPECT_EQ(adm->RecordingDevices(), 0);
        EXPECT_TRUE(list_audio_devices(*adm, true).empty());
    }

    TEST(SysaudioAdm, HotSwitchesDevicesWhileActiveAndPreservesSelectionOnFailure) {
        auto mock = std::make_unique<MockAudioDeviceEngine>();
        auto* const raw = mock.get();
        raw->outputs = {
            {.id = "out-a", .name = "Output A", .is_default = true},
            {.id = "out-b", .name = "Output B", .is_default = false},
        };
        raw->inputs = {
            {.id = "in-a", .name = "Input A", .is_default = true},
            {.id = "in-b", .name = "Input B", .is_default = false},
        };

        auto adm = make_sysaudio_device(std::move(mock));
        ASSERT_EQ(adm->Init(), 0);
        ASSERT_GT(adm->PlayoutDevices(), 0);
        ASSERT_GT(adm->RecordingDevices(), 0);

        ASSERT_EQ(adm->InitPlayout(), 0);
        ASSERT_EQ(adm->StartPlayout(), 0);
        EXPECT_TRUE(adm->Playing());
        EXPECT_EQ(raw->last_output_config.sample_rate_hz, kSampleRateHz);
        EXPECT_EQ(raw->last_output_config.channels, 2u);

        ASSERT_EQ(adm->InitRecording(), 0);
        ASSERT_EQ(adm->StartRecording(), 0);
        EXPECT_TRUE(adm->Recording());
        EXPECT_EQ(raw->last_input_config.sample_rate_hz, kSampleRateHz);
        EXPECT_EQ(raw->last_input_config.channels, 1u);

#if defined(WEBRTC_WIN)
        constexpr uint16_t kSecondDeviceIdx = 1;
#else
        constexpr uint16_t kSecondDeviceIdx = 2;
#endif
        EXPECT_EQ(adm->SetPlayoutDevice(kSecondDeviceIdx), 0);
        EXPECT_EQ(raw->set_output_device_calls.load(), 1);
        EXPECT_EQ(raw->last_output_device_id, "out-b");

        EXPECT_EQ(adm->SetPlayoutDevice(webrtc::AudioDeviceModule::kDefaultDevice), 0);
        EXPECT_EQ(raw->set_output_device_calls.load(), 2);
        EXPECT_EQ(raw->last_output_device_id, kDefaultAudioDeviceId);

        EXPECT_EQ(adm->SetPlayoutDevice(webrtc::AudioDeviceModule::kDefaultCommunicationDevice), 0);
        EXPECT_EQ(raw->set_output_device_calls.load(), 3);
        EXPECT_EQ(raw->last_output_device_id, kDefaultAudioDeviceId);

        EXPECT_EQ(adm->SetRecordingDevice(kSecondDeviceIdx), 0);
        EXPECT_EQ(raw->set_input_device_calls.load(), 1);
        EXPECT_EQ(raw->last_input_device_id, "in-b");

        EXPECT_EQ(adm->SetRecordingDevice(webrtc::AudioDeviceModule::kDefaultDevice), 0);
        EXPECT_EQ(raw->set_input_device_calls.load(), 2);
        EXPECT_EQ(raw->last_input_device_id, kDefaultAudioDeviceId);

        // Failed hot-switch returns -1 without stopping the running stream.
        raw->fail_set_output_device.store(true, std::memory_order_release);
        EXPECT_EQ(adm->SetPlayoutDevice(kSecondDeviceIdx), -1);
        EXPECT_TRUE(adm->Playing());
        raw->fail_set_output_device.store(false, std::memory_order_release);

        raw->fail_set_input_device.store(true, std::memory_order_release);
        EXPECT_EQ(adm->SetRecordingDevice(kSecondDeviceIdx), -1);
        EXPECT_TRUE(adm->Recording());
        raw->fail_set_input_device.store(false, std::memory_order_release);

        // Toggling mono playout and stereo recording applies on next stream start.
        ASSERT_EQ(adm->StopPlayout(), 0);
        ASSERT_EQ(adm->StopRecording(), 0);
        ASSERT_EQ(adm->SetStereoPlayout(false), 0);
        ASSERT_EQ(adm->SetStereoRecording(true), 0);
        ASSERT_EQ(adm->InitPlayout(), 0);
        ASSERT_EQ(adm->StartPlayout(), 0);
        ASSERT_EQ(adm->InitRecording(), 0);
        ASSERT_EQ(adm->StartRecording(), 0);
        EXPECT_EQ(raw->last_output_config.channels, 1u);
        EXPECT_EQ(raw->last_input_config.channels, 2u);
        ASSERT_EQ(adm->StopPlayout(), 0);
        ASSERT_EQ(adm->StopRecording(), 0);

        // Start failures leave streams inactive and return -1.
        raw->fail_start_output.store(true, std::memory_order_release);
        ASSERT_EQ(adm->InitPlayout(), 0);
        EXPECT_EQ(adm->StartPlayout(), -1);
        EXPECT_FALSE(adm->Playing());
        raw->fail_start_output.store(false, std::memory_order_release);

        raw->fail_start_input.store(true, std::memory_order_release);
        ASSERT_EQ(adm->InitRecording(), 0);
        EXPECT_EQ(adm->StartRecording(), -1);
        EXPECT_FALSE(adm->Recording());
        raw->fail_start_input.store(false, std::memory_order_release);

        ASSERT_EQ(adm->Terminate(), 0);
    }

    TEST(SysaudioAdm, Delivers10msPcmCallbacksDelayAndStats) {
        auto mock = std::make_unique<MockAudioDeviceEngine>();
        auto* const raw = mock.get();
        raw->capture_delay.store(14, std::memory_order_release);
        raw->playout_delay.store(27, std::memory_order_release);
        raw->mock_output_stats = {
            .callbacks = 10,
            .frames = 4800,
            .underruns = 3,
            .overruns = 0,
            .delay_ms = 27,
        };
        raw->mock_input_stats = {
            .callbacks = 12,
            .frames = 5760,
            .underruns = 0,
            .overruns = 2,
            .delay_ms = 14,
        };

        auto adm = make_sysaudio_device(std::move(mock));
        RecordingTransport transport;
        ASSERT_EQ(adm->Init(), 0);
        ASSERT_EQ(adm->RegisterAudioCallback(&transport), 0);
        ASSERT_EQ(adm->InitPlayout(), 0);
        ASSERT_EQ(adm->StartPlayout(), 0);
        ASSERT_EQ(adm->InitRecording(), 0);
        ASSERT_EQ(adm->StartRecording(), 0);

        // Full 10 ms stereo playout request.
        std::array<int16_t, kFramesPer10ms * 2> play_buf{};
        play_buf.fill(0);
        const size_t written = raw->pull_playout(sysaudio::AudioPlayoutRequest{
            .samples = play_buf,
            .sample_rate_hz = kSampleRateHz,
            .channels = 2,
        });
        EXPECT_EQ(written, kFramesPer10ms);
        EXPECT_EQ(transport.playout_calls.load(), 1);
        EXPECT_EQ(transport.last_playout_frames, kFramesPer10ms);
        EXPECT_EQ(transport.last_playout_bytes_per_frame, 2 * sizeof(int16_t));
        EXPECT_EQ(transport.last_playout_channels, 2u);
        EXPECT_EQ(transport.last_playout_rate, static_cast<uint32_t>(kSampleRateHz));
        EXPECT_TRUE(std::ranges::all_of(play_buf, [](int16_t s) { return s == 1234; }));

        // Partial fill zero-pads remaining samples.
        play_buf.fill(0x7777);
        transport.playout_frames_override = 100;
        const size_t partial_written = raw->pull_playout(sysaudio::AudioPlayoutRequest{
            .samples = play_buf,
            .sample_rate_hz = kSampleRateHz,
            .channels = 2,
        });
        EXPECT_EQ(partial_written, 100u);
        for (size_t i = 0; i < 200; ++i) {
            EXPECT_EQ(play_buf[i], 1234);
        }
        for (size_t i = 200; i < play_buf.size(); ++i) {
            EXPECT_EQ(play_buf[i], 0);
        }

        // Error return zero-fills output buffer and returns 0 frames.
        play_buf.fill(0x5555);
        transport.playout_frames_override.reset();
        transport.playout_return_code = -1;
        EXPECT_EQ(raw->pull_playout(sysaudio::AudioPlayoutRequest{
                      .samples = play_buf,
                      .sample_rate_hz = kSampleRateHz,
                      .channels = 2,
                  }),
                  0u);
        EXPECT_TRUE(std::ranges::all_of(play_buf, [](int16_t s) { return s == 0; }));
        transport.playout_return_code = 0;

        // 10 ms mono capture delivery with combined delay (capture + playout) and capture timestamp.
        std::array<int16_t, kFramesPer10ms> cap_buf{};
        for (size_t i = 0; i < cap_buf.size(); ++i) {
            cap_buf[i] = static_cast<int16_t>(i - 240);
        }
        constexpr int64_t kCaptureTimeNs = 9876543210LL;
        raw->emit_capture(sysaudio::AudioCaptureFrame{
            .samples = cap_buf,
            .sample_rate_hz = kSampleRateHz,
            .channels = 1,
            .delay_ms = 14,
            .capture_time_ns = kCaptureTimeNs,
        });
        EXPECT_EQ(transport.capture_calls.load(), 1);
        EXPECT_EQ(transport.last_capture_frames, kFramesPer10ms);
        EXPECT_EQ(transport.last_capture_bytes_per_frame, sizeof(int16_t));
        EXPECT_EQ(transport.last_capture_channels, 1u);
        EXPECT_EQ(transport.last_capture_rate, static_cast<uint32_t>(kSampleRateHz));
        EXPECT_EQ(transport.last_total_delay_ms, 41u);
        EXPECT_EQ(transport.last_clock_drift, 0);
        EXPECT_EQ(transport.last_mic_level, 0u);
        EXPECT_FALSE(transport.last_key_pressed);
        EXPECT_EQ(transport.last_capture_time_ns, kCaptureTimeNs);
        ASSERT_EQ(transport.last_capture_samples.size(), cap_buf.size());
        EXPECT_TRUE(std::ranges::equal(transport.last_capture_samples, cap_buf));

        // Delay, underruns, and GetStats().
        uint16_t delay_ms = 0;
        EXPECT_EQ(adm->PlayoutDelay(&delay_ms), 0);
        EXPECT_EQ(delay_ms, 27u);
        EXPECT_EQ(adm->GetPlayoutUnderrunCount(), 3);

        const auto stats = adm->GetStats();
        ASSERT_TRUE(stats.has_value());
        EXPECT_EQ(stats->synthesized_samples_events, 3u);
        EXPECT_EQ(stats->total_samples_count, 4800u);
        EXPECT_EQ(stats->dropped_samples_events, 2u);
        EXPECT_EQ(stats->total_capture_samples_count, 5760u);

        ASSERT_EQ(adm->Terminate(), 0);
    }

    TEST(SysaudioAdm, NotificationPlayoutQueriesOutputOnDefaultDeviceThroughWrappers) {
        auto worker = webrtc::Thread::Create();
        ASSERT_TRUE(worker->Start());

        auto mock = std::make_unique<MockAudioDeviceEngine>();
        auto* const raw = mock.get();
        raw->outputs = {{.id = "default-sink", .name = "Speakers", .is_default = true}};
        raw->on_default_output.store(true, std::memory_order_release);

        auto sysaudio_adm = make_sysaudio_device(std::move(mock));
        ASSERT_EQ(sysaudio_adm->Init(), 0);
        EXPECT_FALSE(sysaudio_output_on_default_device(*sysaudio_adm));

        std::unique_ptr<NotificationPlayout> playout;
        worker->BlockingCall([&] {
            playout = std::make_unique<NotificationPlayout>(guard_stream_starts(sysaudio_adm, worker.get()),
                                                            worker.get(),
                                                            std::make_shared<driscord::media::NotificationPlayer>());
            playout->play(std::chrono::milliseconds(500));
            EXPECT_TRUE(sysaudio_adm->Playing());
            EXPECT_TRUE(sysaudio_output_on_default_device(*sysaudio_adm));
            EXPECT_TRUE(playout->holding_default_output());

            raw->on_default_output.store(false, std::memory_order_release);
            EXPECT_FALSE(playout->holding_default_output());
            raw->on_default_output.store(true, std::memory_order_release);
            EXPECT_TRUE(playout->holding_default_output());

            // Starting call playout takes ownership so holding_default_output becomes false without restarting.
            const int starts_before = raw->start_output_calls.load();
            ASSERT_EQ(playout->device()->InitPlayout(), 0);
            ASSERT_EQ(playout->device()->StartPlayout(), 0);
            EXPECT_EQ(raw->start_output_calls.load(), starts_before);
            EXPECT_FALSE(playout->holding_default_output());
            ASSERT_EQ(playout->device()->StopPlayout(), 0);
            playout.reset();
        });
        worker->Stop();
    }

    TEST(SysaudioAdm, TeardownAndCallbackUnregistrationAreSafeWhileCallbacksFireConcurrently) {
        auto mock = std::make_unique<MockAudioDeviceEngine>();
        auto* const raw = mock.get();
        auto adm = make_sysaudio_device(std::move(mock));
        ASSERT_EQ(adm->Init(), 0);

        auto transport = std::make_unique<RecordingTransport>();
        std::promise<void> playout_entered;
        std::promise<void> capture_entered;
        std::atomic<bool> playout_signaled{false};
        std::atomic<bool> capture_signaled{false};
        transport->on_playout = [&] {
            if (!playout_signaled.exchange(true, std::memory_order_acq_rel)) {
                playout_entered.set_value();
            }
        };
        transport->on_capture = [&] {
            if (!capture_signaled.exchange(true, std::memory_order_acq_rel)) {
                capture_entered.set_value();
            }
        };

        ASSERT_EQ(adm->RegisterAudioCallback(transport.get()), 0);
        ASSERT_EQ(adm->InitPlayout(), 0);
        ASSERT_EQ(adm->StartPlayout(), 0);
        ASSERT_EQ(adm->InitRecording(), 0);
        ASSERT_EQ(adm->StartRecording(), 0);

        // Snapshot callbacks so producer threads keep invoking them concurrently during teardown.
        auto play_cb = raw->snapshot_playout_cb();
        auto cap_cb = raw->snapshot_capture_cb();
        ASSERT_TRUE(play_cb);
        ASSERT_TRUE(cap_cb);

        std::atomic<bool> keep_running{true};
        std::thread play_thread([&] {
            std::array<int16_t, kFramesPer10ms * 2> buf{};
            while (keep_running.load(std::memory_order_acquire)) {
                (void) play_cb(sysaudio::AudioPlayoutRequest{
                    .samples = buf,
                    .sample_rate_hz = kSampleRateHz,
                    .channels = 2,
                });
            }
        });
        std::thread cap_thread([&] {
            std::array<int16_t, kFramesPer10ms> buf{};
            while (keep_running.load(std::memory_order_acquire)) {
                cap_cb(sysaudio::AudioCaptureFrame{
                    .samples = buf,
                    .sample_rate_hz = kSampleRateHz,
                    .channels = 1,
                    .delay_ms = 5,
                    .capture_time_ns = 1,
                });
            }
        });

        ASSERT_EQ(playout_entered.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);
        ASSERT_EQ(capture_entered.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);

        // Unregister transport while threads are hammering callbacks, then destroy transport immediately.
        ASSERT_EQ(adm->RegisterAudioCallback(nullptr), 0);
        transport.reset();

        // Stop and terminate while producer threads are still firing callbacks into the ADM.
        ASSERT_EQ(adm->StopPlayout(), 0);
        ASSERT_EQ(adm->StopRecording(), 0);
        ASSERT_EQ(adm->Terminate(), 0);

        keep_running.store(false, std::memory_order_release);
        play_thread.join();
        cap_thread.join();
    }

    TEST(SysaudioAdm, DummyAudioDeviceLifecycle) {
        auto dummy = make_dummy_audio_device();
        ASSERT_NE(dummy, nullptr);

        webrtc::AudioDeviceModule::AudioLayer layer = webrtc::AudioDeviceModule::kPlatformDefaultAudio;
        EXPECT_EQ(dummy->ActiveAudioLayer(&layer), 0);
        EXPECT_EQ(layer, webrtc::AudioDeviceModule::kDummyAudio);

        EXPECT_FALSE(dummy->Initialized());
        EXPECT_EQ(dummy->Init(), 0);
        EXPECT_TRUE(dummy->Initialized());

        EXPECT_EQ(dummy->PlayoutDevices(), 0);
        EXPECT_EQ(dummy->RecordingDevices(), 0);
        std::array<char, webrtc::kAdmMaxDeviceNameSize> name{};
        std::array<char, webrtc::kAdmMaxGuidSize> guid{};
        EXPECT_EQ(dummy->PlayoutDeviceName(0, name.data(), guid.data()), -1);
        EXPECT_EQ(dummy->RecordingDeviceName(0, name.data(), guid.data()), -1);

        EXPECT_EQ(dummy->InitPlayout(), 0);
        EXPECT_TRUE(dummy->PlayoutIsInitialized());
        EXPECT_EQ(dummy->StartPlayout(), 0);
        EXPECT_TRUE(dummy->Playing());
        EXPECT_EQ(dummy->StopPlayout(), 0);
        EXPECT_FALSE(dummy->Playing());
        EXPECT_FALSE(dummy->PlayoutIsInitialized());

        EXPECT_EQ(dummy->InitRecording(), 0);
        EXPECT_TRUE(dummy->RecordingIsInitialized());
        EXPECT_EQ(dummy->StartRecording(), 0);
        EXPECT_TRUE(dummy->Recording());
        EXPECT_EQ(dummy->StopRecording(), 0);
        EXPECT_FALSE(dummy->Recording());
        EXPECT_FALSE(dummy->RecordingIsInitialized());

        uint16_t delay = 42;
        EXPECT_EQ(dummy->PlayoutDelay(&delay), 0);
        EXPECT_EQ(delay, 0u);
        EXPECT_FALSE(dummy->BuiltInAECIsAvailable());
        EXPECT_FALSE(dummy->BuiltInAGCIsAvailable());
        EXPECT_FALSE(dummy->BuiltInNSIsAvailable());

        EXPECT_EQ(dummy->Terminate(), 0);
        EXPECT_FALSE(dummy->Initialized());
    }

#if defined(__linux__) && !defined(__ANDROID__) && !defined(SYSAUDIO_STUB)
    TEST(SysaudioAdm, LivePulseAudioNullSinkAndVirtualSourceEndToEnd) {
        if (sysaudio::probe_pulse_server(std::chrono::milliseconds(500)) != sysaudio::PulseServerState::Ready) {
            GTEST_SKIP() << "No live PulseAudio server running in this environment";
        }

        auto run_pactl = [](const std::string& args) -> std::optional<std::string> {
            const std::string cmd = "pactl " + args + " 2>/dev/null";
            FILE* pipe = popen(cmd.c_str(), "r");
            if (!pipe) {
                return std::nullopt;
            }
            std::string out;
            std::array<char, 256> buf{};
            while (std::fgets(buf.data(), static_cast<int>(buf.size()), pipe)) {
                out += buf.data();
            }
            const int rc = pclose(pipe);
            if (rc != 0) {
                return std::nullopt;
            }
            while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
                out.pop_back();
            }
            return out;
        };

        const auto sink_mod = run_pactl("load-module module-null-sink sink_name=driscord_test_sink");
        if (!sink_mod || sink_mod->empty()) {
            GTEST_SKIP() << "pactl could not load module-null-sink";
        }
        struct ModuleGuard {
            std::function<void()> cleanup;
            ~ModuleGuard() {
                if (cleanup) {
                    cleanup();
                }
            }
        };
        ModuleGuard sink_guard{[&] { (void) run_pactl("unload-module " + *sink_mod); }};

        const auto src_mod = run_pactl(
            "load-module module-remap-source master=driscord_test_sink.monitor source_name=driscord_test_source");
        if (!src_mod || src_mod->empty()) {
            GTEST_SKIP() << "pactl could not load module-remap-source";
        }
        ModuleGuard src_guard{[&] { (void) run_pactl("unload-module " + *src_mod); }};

        auto adm = make_sysaudio_device(sysaudio::AudioDeviceEngine::create());
        ASSERT_NE(adm, nullptr);
        ASSERT_EQ(adm->Init(), 0);

        const auto outputs = list_audio_devices(*adm, false);
        const auto inputs = list_audio_devices(*adm, true);
        EXPECT_TRUE(std::ranges::any_of(outputs, [](const auto& d) { return d.id == "guid:driscord_test_sink"; }));
        EXPECT_TRUE(std::ranges::any_of(inputs, [](const auto& d) { return d.id == "guid:driscord_test_source"; }));

        ASSERT_EQ(select_audio_device(*adm, false, "guid:driscord_test_sink"), "guid:driscord_test_sink");
        ASSERT_EQ(select_audio_device(*adm, true, "guid:driscord_test_source"), "guid:driscord_test_source");

        RecordingTransport transport;
        std::promise<void> got_playout;
        std::promise<void> got_capture;
        std::atomic<bool> playout_done{false};
        std::atomic<bool> capture_done{false};
        transport.on_playout = [&] {
            if (!playout_done.exchange(true, std::memory_order_acq_rel)) {
                got_playout.set_value();
            }
        };
        transport.on_capture = [&] {
            if (!capture_done.exchange(true, std::memory_order_acq_rel)) {
                got_capture.set_value();
            }
        };

        ASSERT_EQ(adm->RegisterAudioCallback(&transport), 0);
        ASSERT_EQ(adm->InitPlayout(), 0);
        ASSERT_EQ(adm->StartPlayout(), 0);
        ASSERT_EQ(adm->InitRecording(), 0);
        ASSERT_EQ(adm->StartRecording(), 0);

        EXPECT_EQ(got_playout.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);
        EXPECT_EQ(got_capture.get_future().wait_for(std::chrono::seconds(3)), std::future_status::ready);
        EXPECT_GT(transport.playout_calls.load(), 0);
        EXPECT_GT(transport.capture_calls.load(), 0);

        ASSERT_EQ(adm->StopRecording(), 0);
        ASSERT_EQ(adm->StopPlayout(), 0);
        ASSERT_EQ(adm->RegisterAudioCallback(nullptr), 0);
        ASSERT_EQ(adm->Terminate(), 0);
    }
#endif

} // namespace
