#include "media/audio/devices/create_adm.hpp"
#include "media/audio/devices/selection.hpp"
#include "media/audio/playback/notification.hpp"
#include "media/runtime_internal.hpp"
#include "wait_helpers.hpp"

#include "api/environment/environment_factory.h"
#include "api/make_ref_counted.h"
#include "modules/audio_device/include/audio_device_default.h"
#include "modules/audio_device/include/test_audio_device.h"
#include "rtc_base/buffer.h"
#include "rtc_base/thread.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

    using driscord::media::kDefaultAudioDeviceId;
    using driscord::media::detail::guard_stream_starts;
    using driscord::media::detail::list_audio_devices;
    using driscord::media::detail::restartable_audio_device;
    using driscord::media::detail::select_audio_device;
    using driscord::media::detail::StreamStartBackoff;
    using driscord::media::detail::with_injected_capture;
    using webrtc::TimeDelta;

    constexpr int kAlwaysFails = std::numeric_limits<int>::max();

    struct FakeEndpoint {
        std::vector<std::string> names;
        std::vector<std::string> guids;
        uint16_t selected = 0;
        bool initialized = false;
        std::atomic<bool> active{false};
        int endpoint_inits = 0;
        int refused = -1;
        std::atomic<int> failing_starts{0};
        std::atomic<int> failing_stops{0};
        std::atomic<int> stream_inits{0};
        std::atomic<int> start_calls{0};
        std::atomic<int> stop_calls{0};
        int calls = 0;

        int32_t select(uint16_t index) {
            ++calls;
            if (initialized || index >= names.size() || index == refused) {
                return -1;
            }
            selected = index;
            return 0;
        }
        int32_t init() {
            ++calls;
            ++stream_inits;
            initialized = true;
            return 0;
        }
        int32_t start() {
            ++calls;
            ++start_calls;
            if (!initialized) {
                return -1;
            }
            if (failing_starts > 0) {
                --failing_starts;
                initialized = false;
                return -1;
            }
            active = true;
            return 0;
        }
        int32_t stop() {
            ++calls;
            ++stop_calls;
            if (failing_stops > 0) {
                --failing_stops;
                return -1;
            }
            initialized = false;
            active = false;
            return 0;
        }
        int32_t name(uint16_t index, char* out, char* guid) const {
            if (index >= names.size()) {
                return -1;
            }
            std::snprintf(out, webrtc::kAdmMaxDeviceNameSize, "%s", names[index].c_str());
            std::snprintf(guid, webrtc::kAdmMaxGuidSize, "%s", index < guids.size() ? guids[index].c_str() : "");
            return 0;
        }
        int32_t call(int32_t result = 0) { return ++calls, result; }
    };

    class FakeAdm : public webrtc::webrtc_impl::AudioDeviceModuleDefault<webrtc::AudioDeviceModule> {
    public:
        FakeEndpoint input{.names = {"Built-in", "Headset mic", "USB mic"}};
        FakeEndpoint output{.names = {"Built-in", "Headphones"}};
        webrtc::AudioTransport* callback = nullptr;
        int inits = 0;
        int32_t init_result = 0;
        int terminates = 0;
        bool initialized = true;
        bool hardware_aec = false;
        bool aec_enabled = false;
        bool stereo_recording = false;
        bool stereo_playout = false;
        AudioLayer audio_layer = kPlatformDefaultAudio;
        bool stats_available = true;

        int32_t RegisterAudioCallback(webrtc::AudioTransport* transport) override {
            std::scoped_lock lock(callback_mutex_);
            callback = transport;
            return 0;
        }
        bool record(std::optional<int64_t> capture_time = std::nullopt) {
            std::scoped_lock lock(callback_mutex_);
            if (!callback || !input.active) {
                return false;
            }
            const int16_t silence[480]{};
            uint32_t level = 0;
            captured_frames_.fetch_add(480);
            return callback->RecordedDataIsAvailable(silence,
                                                     480,
                                                     sizeof(int16_t),
                                                     1,
                                                     48'000,
                                                     0,
                                                     0,
                                                     0,
                                                     false,
                                                     level,
                                                     capture_time) == 0;
        }
        int32_t ActiveAudioLayer(AudioLayer* layer) const override {
            *layer = audio_layer;
            return 0;
        }
        std::optional<Stats> GetStats() const override {
            if (!stats_available)
                return std::nullopt;
            Stats stats;
            stats.total_capture_samples_count = captured_frames_.load();
            return stats;
        }
        int32_t Init() override { return ++inits, init_result; }
        int32_t Terminate() override { return ++terminates, 0; }
        bool Initialized() const override { return initialized; }

        int16_t RecordingDevices() override { return static_cast<int16_t>(input.names.size()); }
        int16_t PlayoutDevices() override { return static_cast<int16_t>(output.names.size()); }
        int32_t RecordingDeviceName(uint16_t index,
                                    char name[webrtc::kAdmMaxDeviceNameSize],
                                    char guid[webrtc::kAdmMaxGuidSize]) override {
            return input.name(index, name, guid);
        }
        int32_t PlayoutDeviceName(uint16_t index,
                                  char name[webrtc::kAdmMaxDeviceNameSize],
                                  char guid[webrtc::kAdmMaxGuidSize]) override {
            return output.name(index, name, guid);
        }
        int32_t SetRecordingDevice(uint16_t index) override { return input.select(index); }
        int32_t SetRecordingDevice(WindowsDeviceType) override { return input.call(); }
        int32_t SetPlayoutDevice(uint16_t index) override { return output.select(index); }
        int32_t SetPlayoutDevice(WindowsDeviceType) override { return output.call(); }
        int32_t InitMicrophone() override { return ++input.endpoint_inits, input.call(); }
        int32_t InitSpeaker() override { return ++output.endpoint_inits, output.call(); }
        bool RecordingIsInitialized() const override { return input.initialized; }
        bool PlayoutIsInitialized() const override { return output.initialized; }
        bool Recording() const override { return input.active; }
        bool Playing() const override { return output.active; }
        int32_t InitRecording() override { return hardware_aec && !aec_enabled ? -1 : input.init(); }
        int32_t InitPlayout() override { return output.init(); }
        int32_t StartRecording() override { return input.start(); }
        int32_t StartPlayout() override { return output.start(); }
        int32_t StopRecording() override { return input.stop(); }
        int32_t StopPlayout() override { return output.stop(); }
        int32_t SetMicrophoneVolume(uint32_t) override { return input.call(); }
        int32_t SetMicrophoneMute(bool) override { return input.call(); }
        int32_t SetStereoRecording(bool enabled) override { return stereo_recording = enabled, input.call(); }
        bool BuiltInAECIsAvailable() const override { return hardware_aec; }
        int32_t EnableBuiltInAEC(bool enabled) override {
            if (!hardware_aec) {
                return input.call(-1);
            }
            aec_enabled = enabled;
            return input.call();
        }
        int32_t SetSpeakerVolume(uint32_t) override { return output.call(); }
        int32_t SetStereoPlayout(bool enabled) override { return stereo_playout = enabled, output.call(); }

    private:
        std::mutex callback_mutex_;
        std::atomic<uint64_t> captured_frames_{0};
    };

    TEST(AudioDevices, CaptureFailureDoesNotEnableHardwareAec) {
        auto native = webrtc::make_ref_counted<FakeAdm>();
        native->hardware_aec = true;
        auto device = restartable_audio_device(native, [native] { return native; });
        EXPECT_TRUE(device->BuiltInAECIsAvailable());
        EXPECT_EQ(device->InitRecording(), -1);
        EXPECT_FALSE(native->aec_enabled);
        EXPECT_FALSE(device->RecordingIsInitialized());
        ASSERT_EQ(device->EnableBuiltInAEC(true), 0);
        ASSERT_EQ(device->InitRecording(), 0);
        EXPECT_TRUE(native->aec_enabled);
        EXPECT_TRUE(device->RecordingIsInitialized());
        EXPECT_EQ(device->StartRecording(), 0);
        EXPECT_TRUE(device->Recording());
    }

    TEST(AudioDevices, NotificationHoldSurvivesStopAndDoesNotStopANewReceivingStream) {
        auto worker = webrtc::Thread::Create();
        ASSERT_TRUE(worker->Start());
        auto native = webrtc::make_ref_counted<FakeAdm>();
        std::unique_ptr<driscord::media::detail::NotificationPlayout> playout;
        worker->BlockingCall([&] {
            playout = std::make_unique<driscord::media::detail::NotificationPlayout>(
                native,
                worker.get(),
                std::make_shared<driscord::media::NotificationPlayer>());
            playout->play(std::chrono::milliseconds(300));
            EXPECT_TRUE(native->Playing());
            EXPECT_FALSE(playout->device()->Playing());
            EXPECT_EQ(playout->device()->StopPlayout(), 0);
            EXPECT_TRUE(native->Playing());
            EXPECT_EQ(playout->device()->InitPlayout(), 0);
            EXPECT_EQ(playout->device()->StartPlayout(), 0);
        });
        std::this_thread::sleep_for(driscord::media::kNotificationPlayoutTail + std::chrono::milliseconds(400));
        EXPECT_TRUE(native->output.active);
        worker->BlockingCall([&] {
            EXPECT_EQ(playout->device()->StopPlayout(), 0);
            EXPECT_FALSE(native->Playing());
            playout.reset();
        });
    }

    TEST(AudioDevices, NotificationAloneReleasesTheOutputAfterItsHold) {
        auto worker = webrtc::Thread::Create();
        ASSERT_TRUE(worker->Start());
        auto native = webrtc::make_ref_counted<FakeAdm>();
        std::unique_ptr<driscord::media::detail::NotificationPlayout> playout;
        worker->BlockingCall([&] {
            playout = std::make_unique<driscord::media::detail::NotificationPlayout>(
                native,
                worker.get(),
                std::make_shared<driscord::media::NotificationPlayer>());
            playout->play(std::chrono::milliseconds(200));
            EXPECT_TRUE(native->Playing());
        });
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (native->output.active && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        EXPECT_FALSE(native->output.active);
        worker->BlockingCall([&] { playout.reset(); });
    }

    TEST(AudioDevices, NotificationWaitsForDelayedMixingBeforeReleasingTheOutput) {
        auto worker = webrtc::Thread::Create();
        ASSERT_TRUE(worker->Start());
        auto native = webrtc::make_ref_counted<FakeAdm>();
        auto player = std::make_shared<driscord::media::NotificationPlayer>();
        const auto duration = player->play(driscord::media::NotificationSound::MicrophoneUnmute, 1);
        std::unique_ptr<driscord::media::detail::NotificationPlayout> playout;
        worker->BlockingCall([&] {
            playout = std::make_unique<driscord::media::detail::NotificationPlayout>(native, worker.get(), player);
            playout->play(duration);
        });
        std::this_thread::sleep_for(duration + driscord::media::kNotificationPlayoutTail +
                                    std::chrono::milliseconds(100));
        EXPECT_TRUE(native->output.active);
        std::vector<int16_t> audio(48'000);
        player->mix(audio, 48'000, 1);
        EXPECT_TRUE(test_util::wait_until([&] { return !native->output.active; }, std::chrono::seconds(3)));
        worker->BlockingCall([&] { playout.reset(); });
    }

    TEST(AudioDevices, VoiceEngineTeardownStopsAHeldNotificationBeforeItsTransportGoes) {
        class ActiveTransportAdm : public FakeAdm {
        public:
            int32_t RegisterAudioCallback(webrtc::AudioTransport* transport) override {
                return Playing() || Recording() ? -1 : FakeAdm::RegisterAudioCallback(transport);
            }
        };
        auto worker = webrtc::Thread::Create();
        ASSERT_TRUE(worker->Start());
        auto native = webrtc::make_ref_counted<ActiveTransportAdm>();
        worker->BlockingCall([&] {
            driscord::media::detail::NotificationPlayout playout(
                native,
                worker.get(),
                std::make_shared<driscord::media::NotificationPlayer>());
            ASSERT_EQ(playout.device()->InitPlayout(), 0);
            ASSERT_EQ(playout.device()->StartPlayout(), 0);
            playout.play(std::chrono::milliseconds(300));
            EXPECT_EQ(playout.device()->StopPlayout(), 0);
            EXPECT_TRUE(native->Playing());
            EXPECT_EQ(playout.device()->RegisterAudioCallback(nullptr), 0);
            EXPECT_FALSE(native->Playing());
        });
    }

    class NotificationSelection : public ::testing::Test {
    protected:
        class NativeAdm : public FakeAdm {
        public:
            using FakeAdm::SetPlayoutDevice;
            int32_t SetPlayoutDevice(WindowsDeviceType device) override {
                EXPECT_EQ(device, kDefaultDevice);
                return output.select(0);
            }
        };

        void SetUp() override {
            worker_ = webrtc::Thread::Create();
            ASSERT_TRUE(worker_->Start());
            native_->output.guids = {"built-in", "headphones"};
            worker_->BlockingCall([this] {
                playout_ = std::make_unique<driscord::media::detail::NotificationPlayout>(
                    guard_stream_starts(native_, worker_.get()),
                    worker_.get(),
                    player_);
                ASSERT_EQ(playout_->device()->InitPlayout(), 0);
                ASSERT_EQ(playout_->device()->StartPlayout(), 0);
            });
        }

        void TearDown() override {
            worker_->BlockingCall([this] { playout_.reset(); });
            worker_->Stop();
        }

        std::chrono::milliseconds leave_room() {
            const auto duration = player_->play(driscord::media::NotificationSound::ChannelLeave, 1);
            worker_->BlockingCall([this, duration] {
                playout_->play(duration);
                EXPECT_EQ(playout_->device()->StopPlayout(), 0);
                EXPECT_TRUE(native_->Playing());
                EXPECT_FALSE(playout_->device()->Playing());
            });
            return duration;
        }

        void finish_sound(std::chrono::milliseconds duration) {
            std::vector<int16_t> samples(static_cast<size_t>(duration.count() + 1) * 48);
            player_->mix(samples, 48'000, 1);
            EXPECT_FALSE(player_->playing());
        }

        std::unique_ptr<webrtc::Thread> worker_;
        const webrtc::scoped_refptr<NativeAdm> native_ = webrtc::make_ref_counted<NativeAdm>();
        const std::shared_ptr<driscord::media::NotificationPlayer> player_ =
            std::make_shared<driscord::media::NotificationPlayer>();
        std::unique_ptr<driscord::media::detail::NotificationPlayout> playout_;
    };

    TEST_F(NotificationSelection, LeaveAfterVoiceTeardownReturnsAFullStereoBlock) {
        worker_->BlockingCall([this] {
            ASSERT_EQ(playout_->device()->StopPlayout(), 0);
            playout_->play(player_->play(driscord::media::NotificationSound::ChannelLeave, 1));
            ASSERT_NE(native_->callback, nullptr);

            constexpr size_t frames = driscord::media::kFramesPer10ms;
            int16_t samples[2 * frames]{};
            size_t written = 0;
            ASSERT_EQ(native_->callback->NeedMorePlayData(frames,
                                                          2 * sizeof(int16_t),
                                                          2,
                                                          driscord::media::kSampleRateHz,
                                                          samples,
                                                          written,
                                                          nullptr,
                                                          nullptr),
                      0);
            EXPECT_EQ(written, std::size(samples));
            EXPECT_TRUE(std::ranges::any_of(samples, [](int16_t sample) { return sample != 0; }));
        });
    }

#if defined(__linux__) && !defined(__ANDROID__)
    TEST_F(NotificationSelection, PulseNotificationHandsRunningOutputToNextRoomWithoutRestart) {
        native_->audio_layer = webrtc::AudioDeviceModule::kLinuxPulseAudio;
        const auto starts = native_->output.start_calls.load();
        std::chrono::milliseconds duration{};
        for (int room = 0; room < 3; ++room) {
            duration = leave_room();
            worker_->BlockingCall([this, starts] {
                ASSERT_EQ(playout_->device()->InitPlayout(), 0);
                ASSERT_EQ(playout_->device()->StartPlayout(), 0);
                EXPECT_TRUE(playout_->device()->Playing());
                EXPECT_EQ(native_->output.start_calls.load(), starts);
                EXPECT_EQ(native_->output.stop_calls.load(), 0);
            });
        }
        finish_sound(duration);
        std::this_thread::sleep_for(duration + driscord::media::kNotificationPlayoutTail +
                                    std::chrono::milliseconds(200));
        worker_->BlockingCall([this] {
            EXPECT_TRUE(playout_->device()->Playing());
            EXPECT_FALSE(playout_->holding_default_output());
            EXPECT_EQ(playout_->device()->StopPlayout(), 0);
            EXPECT_FALSE(native_->Playing());
        });
    }
#endif

    TEST_F(NotificationSelection, MissingStoredOutputReopensAcrossRoomsWhileTheLeaveSoundIsHeld) {
        std::chrono::milliseconds duration{};
        for (int room = 0; room < 3; ++room) {
            duration = leave_room();
            worker_->BlockingCall([this] {
                EXPECT_EQ(playout_->select_device(false, "guid:missing-output"), kDefaultAudioDeviceId);
                EXPECT_EQ(native_->output.selected, 0);
                EXPECT_TRUE(native_->Playing());
                EXPECT_FALSE(playout_->device()->Playing());
                EXPECT_EQ(playout_->device()->InitPlayout(), 0);
                EXPECT_EQ(playout_->device()->StartPlayout(), 0);
                EXPECT_TRUE(playout_->device()->Playing());
            });
        }
        finish_sound(duration);
        std::this_thread::sleep_for(duration + driscord::media::kNotificationPlayoutTail +
                                    std::chrono::milliseconds(200));
        worker_->BlockingCall([this] {
            EXPECT_TRUE(native_->Playing()) << "the new room stopped with the leave sound";
            EXPECT_TRUE(playout_->device()->Playing());
            EXPECT_EQ(playout_->device()->StopPlayout(), 0);
            EXPECT_FALSE(native_->Playing()) << "the finished notification still holds the output";
        });
    }

    TEST_F(NotificationSelection, NamedOutputSwitchesDuringTheLeaveSoundAndReleasesWithoutANewRoom) {
        const auto duration = leave_room();
        worker_->BlockingCall([this] {
            EXPECT_EQ(playout_->select_device(false, "guid:headphones"), "guid:headphones");
            EXPECT_EQ(native_->output.selected, 1);
            EXPECT_TRUE(native_->Playing());
            EXPECT_FALSE(playout_->device()->Playing());
        });
        finish_sound(duration);
        EXPECT_TRUE(test_util::wait_until([this] { return !native_->output.active; }, std::chrono::seconds(3)))
            << "switching the output kept a notification-only stream alive";
    }

    class Transport final : public webrtc::AudioTransport {
    public:
        using webrtc::AudioTransport::RecordedDataIsAvailable;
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
            ++recorded;
            return 0;
        }
        int32_t
        NeedMorePlayData(size_t, size_t, size_t, uint32_t, void*, size_t& samples_out, int64_t*, int64_t*) override {
            samples_out = 0;
            ++played;
            return 0;
        }
        void PullRenderData(int, int, size_t, size_t, void*, int64_t*, int64_t*) override {}

        std::atomic<int> recorded{0};
        std::atomic<int> played{0};
    };

    TEST(AudioDeviceLifetime, ReopensAfterTerminationWithoutReusingStoppedNativeThreads) {
        class OneLifetimeAdm : public FakeAdm {
        public:
            int32_t Init() override {
                initialized = true;
                return FakeAdm::Init();
            }
            int32_t Terminate() override {
                retired = true;
                initialized = false;
                return FakeAdm::Terminate();
            }
            int32_t StartRecording() override { return retired ? -1 : FakeAdm::StartRecording(); }
            int32_t StartPlayout() override { return retired ? -1 : FakeAdm::StartPlayout(); }
            bool retired = false;
        };

        auto native = webrtc::make_ref_counted<OneLifetimeAdm>();
        int creations = 0;
        bool refuse_creation = false;
        auto device = restartable_audio_device(native, [&]() -> webrtc::scoped_refptr<webrtc::AudioDeviceModule> {
            ++creations;
            if (refuse_creation) {
                return nullptr;
            }
            native = webrtc::make_ref_counted<OneLifetimeAdm>();
            return native;
        });
        Transport transport;
        ASSERT_EQ(device->RegisterAudioCallback(&transport), 0);
        ASSERT_EQ(device->Init(), 0);
        ASSERT_EQ(device->Init(), 0);
        EXPECT_EQ(creations, 0);

        for (int call = 0; call < 3; ++call) {
            ASSERT_EQ(device->InitRecording(), 0);
            ASSERT_EQ(device->StartRecording(), 0);
            ASSERT_EQ(device->InitPlayout(), 0);
            ASSERT_EQ(device->StartPlayout(), 0);
            EXPECT_TRUE(device->Recording());
            EXPECT_TRUE(device->Playing());
            ASSERT_EQ(device->StopRecording(), 0);
            ASSERT_EQ(device->StopPlayout(), 0);
            ASSERT_EQ(device->Terminate(), 0);
            EXPECT_FALSE(device->Initialized());
            auto previous = native;
            refuse_creation = true;
            ASSERT_EQ(device->Init(), -1);
            EXPECT_FALSE(device->Initialized());
            refuse_creation = false;
            ASSERT_EQ(device->Init(), 0);
            EXPECT_NE(native, previous);
            EXPECT_EQ(previous->input.start_calls, 1);
            EXPECT_EQ(previous->output.start_calls, 1);
            EXPECT_EQ(native->callback, &transport);
            EXPECT_TRUE(device->Initialized());
        }
        ASSERT_EQ(device->RegisterAudioCallback(nullptr), 0);
        ASSERT_EQ(device->Terminate(), 0);
        ASSERT_EQ(device->Init(), 0);
        EXPECT_EQ(native->callback, nullptr);
    }

    std::string id_of(webrtc::AudioDeviceModule& adm, bool recording, const std::string& name) {
        for (const auto& device : list_audio_devices(adm, recording)) {
            if (device.name == name) {
                return device.id;
            }
        }
        return {};
    }

    class GuardedDeviceTest : public ::testing::Test {
    protected:
        void SetUp() override {
            worker_ = webrtc::Thread::Create();
            worker_->Start();
        }

        void TearDown() override {
            worker_->BlockingCall([this] { guarded_ = nullptr; });
            worker_->Stop();
        }

        void guard(StreamStartBackoff backoff) {
            fake_->audio_layer = webrtc::AudioDeviceModule::kWindowsCoreAudio2;
            guarded_ = guard_stream_starts(fake_, worker_.get(), backoff);
        }

        template<typename Read>
        auto on_worker(Read&& read) {
            return worker_->BlockingCall(std::forward<Read>(read));
        }

        void add_receive_stream() {
            on_worker([this] {
                if (!guarded_->Playing() && guarded_->InitPlayout() == 0) {
                    guarded_->StartPlayout();
                }
            });
        }

        void start_capture() {
            on_worker([this] {
                ASSERT_EQ(guarded_->RegisterAudioCallback(&transport_), 0);
                ASSERT_EQ(guarded_->InitRecording(), 0);
                ASSERT_EQ(guarded_->StartRecording(), 0);
            });
        }

        template<typename Pred>
        bool eventually(Pred&& pred, std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
            const auto until = std::chrono::steady_clock::now() + timeout;
            while (std::chrono::steady_clock::now() < until) {
                if (on_worker(pred)) {
                    return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return on_worker(pred);
        }

        std::unique_ptr<webrtc::Thread> worker_;
        const webrtc::scoped_refptr<FakeAdm> fake_ = webrtc::make_ref_counted<FakeAdm>();
        Transport transport_;
        webrtc::scoped_refptr<webrtc::AudioDeviceModule> guarded_;
    };

    TEST_F(GuardedDeviceTest, AFailedStartIsNotTriedAgainByEveryStream) {
        fake_->output.failing_starts = kAlwaysFails;
        guard({.first = TimeDelta::Seconds(30), .longest = TimeDelta::Seconds(60)});
        for (int stream = 0; stream < 16; ++stream) {
            add_receive_stream();
        }
        EXPECT_EQ(fake_->output.start_calls, 1);
        EXPECT_EQ(fake_->output.stream_inits, 1);
        EXPECT_FALSE(fake_->output.active);
    }

    TEST_F(GuardedDeviceTest, ItTriesAgainLaterAndKeepsTheStreamOnceItStarts) {
        fake_->output.failing_starts = kAlwaysFails;
        guard({.first = TimeDelta::Millis(50), .longest = TimeDelta::Millis(200)});
        add_receive_stream();
        ASSERT_EQ(fake_->output.start_calls, 1);

        ASSERT_TRUE(eventually([this] { return fake_->output.start_calls >= 2; })) << "no retry after the backoff";
        fake_->output.failing_starts = 0;
        EXPECT_TRUE(eventually([this] { return fake_->output.active.load(); }))
            << "the stream never came up once the device could start it";
        const int calls = fake_->output.start_calls;
        add_receive_stream();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        EXPECT_EQ(fake_->output.start_calls, calls) << "a running stream was started again";
    }

    TEST_F(GuardedDeviceTest, AStopCancelsTheRetry) {
        fake_->output.failing_starts = kAlwaysFails;
        guard({.first = TimeDelta::Millis(50), .longest = TimeDelta::Millis(200)});
        add_receive_stream();
        on_worker([this] { guarded_->StopPlayout(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        EXPECT_EQ(fake_->output.start_calls, 1) << "a stopped stream was retried";

        fake_->output.failing_starts = 0;
        add_receive_stream();
        EXPECT_EQ(fake_->output.start_calls, 2);
        EXPECT_TRUE(fake_->output.active);
    }

    TEST_F(GuardedDeviceTest, AnotherDeviceIsTriedAtOnce) {
        fake_->output.failing_starts = kAlwaysFails;
        guard({.first = TimeDelta::Seconds(30), .longest = TimeDelta::Seconds(60)});
        add_receive_stream();
        ASSERT_EQ(fake_->output.start_calls, 1);

        fake_->output.failing_starts = 0;
        on_worker([this] { guarded_->SetPlayoutDevice(uint16_t{1}); });
        EXPECT_TRUE(eventually([this] { return fake_->output.active.load(); }))
            << "a device change did not try the stream again";
        EXPECT_EQ(fake_->output.start_calls, 2);
    }

    TEST_F(GuardedDeviceTest, RecordingIsGuardedApart) {
        fake_->input.failing_starts = kAlwaysFails;
        guard({.first = TimeDelta::Seconds(30), .longest = TimeDelta::Seconds(60)});
        on_worker([this] {
            for (int attempt = 0; attempt < 3; ++attempt) {
                if (!guarded_->Recording() && guarded_->InitRecording() == 0) {
                    guarded_->StartRecording();
                }
            }
        });
        add_receive_stream();
        EXPECT_EQ(fake_->input.start_calls, 1);
        EXPECT_TRUE(fake_->output.active) << "a failed input held the output back";
    }

    TEST_F(GuardedDeviceTest, ASwitchAfterAFailedStartBringsTheStreamUpOnTheNewDevice) {
        fake_->input.failing_starts = 1;
        guard({.first = TimeDelta::Millis(50), .longest = TimeDelta::Millis(200)});
        const auto usb = id_of(*fake_, true, "USB mic");

        const auto applied = on_worker([this, &usb] {
            if (!guarded_->Recording() && guarded_->InitRecording() == 0) {
                guarded_->StartRecording();
            }
            return select_audio_device(*guarded_, true, usb);
        });
        EXPECT_EQ(applied, usb);
        EXPECT_TRUE(eventually([this] { return fake_->input.active.load(); }))
            << "the stream WebRTC started never came back";
        EXPECT_EQ(on_worker([this] { return fake_->input.selected; }), 2);
    }

    TEST_F(GuardedDeviceTest, AStalledCaptureRestartsEvenWhenTheNativeDeviceStillReportsRecording) {
        guard({.first = TimeDelta::Seconds(30),
               .longest = TimeDelta::Seconds(60),
               .capture_timeout = TimeDelta::Millis(60)});
        on_worker([this] {
            ASSERT_EQ(guarded_->SetRecordingDevice(uint16_t{2}), 0);
            ASSERT_EQ(guarded_->SetStereoRecording(true), 0);
            ASSERT_EQ(guarded_->SetStereoPlayout(true), 0);
        });
        add_receive_stream();
        start_capture();
        ASSERT_TRUE(fake_->record());
        ASSERT_TRUE(fake_->input.active);
        ASSERT_TRUE(eventually([this] { return fake_->input.start_calls >= 2; }));
        EXPECT_TRUE(fake_->input.active);
        EXPECT_EQ(on_worker([this] { return fake_->input.selected; }), 2);
        EXPECT_TRUE(on_worker([this] { return fake_->stereo_recording && fake_->stereo_playout; }));
        EXPECT_EQ(fake_->output.start_calls, 1);
        EXPECT_EQ(fake_->output.stop_calls, 0);
    }

    TEST_F(GuardedDeviceTest, SilentPcmKeepsCaptureHealthy) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(100)});
        start_capture();
        for (int frame = 0; frame < 40; ++frame) {
            ASSERT_TRUE(fake_->record());
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        EXPECT_EQ(transport_.recorded, 40);
        EXPECT_EQ(fake_->input.start_calls, 1);
        EXPECT_EQ(fake_->input.stop_calls, 0);
    }

    TEST_F(GuardedDeviceTest, ATricklingCaptureRestartsAlthoughItsSampleCountStillGrows) {
        // 400 ms needs at least 1600 samples at the minimum capture rate. A 480-sample buffer every 150 ms
        // gives every window some progress, but at most three buffers (1440 samples).
        guard({.first = TimeDelta::Seconds(30),
               .longest = TimeDelta::Seconds(60),
               .capture_timeout = TimeDelta::Millis(400)});
        start_capture();
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (fake_->input.start_calls < 2 && std::chrono::steady_clock::now() < until) {
            fake_->record();
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
        EXPECT_GE(fake_->input.start_calls, 2) << "stray buffers kept a starved capture alive";
        EXPECT_GT(transport_.recorded, 0);
        EXPECT_TRUE(fake_->input.active);
    }

    TEST_F(GuardedDeviceTest, SuccessfulStartsWithoutPcmBackOffAfterTheFirstRecovery) {
        guard({.first = TimeDelta::Millis(200),
               .longest = TimeDelta::Millis(800),
               .capture_timeout = TimeDelta::Millis(40)});
        start_capture();
        ASSERT_TRUE(eventually([this] { return fake_->input.start_calls >= 2; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(130));
        EXPECT_EQ(fake_->input.start_calls, 2) << "a successful start reset the failed capture backoff";
        ASSERT_TRUE(eventually([this] { return fake_->input.start_calls >= 3; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        EXPECT_EQ(fake_->input.start_calls, 3) << "capture retries did not increase their delay";
    }

    TEST_F(GuardedDeviceTest, AFailedRecoveryStartUsesTheRetryBackoff) {
        guard({.first = TimeDelta::Millis(200),
               .longest = TimeDelta::Millis(800),
               .capture_timeout = TimeDelta::Millis(40)});
        start_capture();
        fake_->input.failing_starts = kAlwaysFails;
        ASSERT_TRUE(eventually([this] { return fake_->input.start_calls >= 2; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(130));
        EXPECT_EQ(fake_->input.start_calls, 2);
        EXPECT_TRUE(eventually([this] { return fake_->input.start_calls >= 3; }));
    }

    TEST_F(GuardedDeviceTest, AFailedStopWaitsForTheNativeRestartBeforeReinitializingCapture) {
        guard({.first = TimeDelta::Millis(200),
               .longest = TimeDelta::Millis(800),
               .capture_timeout = TimeDelta::Millis(40)});
        start_capture();
        fake_->input.failing_stops = kAlwaysFails;
        ASSERT_TRUE(eventually([this] { return fake_->input.stop_calls >= 1; }));
        EXPECT_EQ(fake_->input.start_calls, 1);
        EXPECT_EQ(fake_->input.stream_inits, 1);
        fake_->input.failing_stops = 0;
        EXPECT_TRUE(eventually([this] { return fake_->input.start_calls >= 2; }));
    }

    TEST_F(GuardedDeviceTest, NativePcmRecoveryDuringTheBackoffKeepsTheRecoveredStream) {
        guard({.first = TimeDelta::Millis(200),
               .longest = TimeDelta::Millis(800),
               .capture_timeout = TimeDelta::Millis(40)});
        start_capture();
        fake_->input.failing_stops = kAlwaysFails;
        ASSERT_TRUE(eventually([this] { return fake_->input.stop_calls >= 1; }));
        for (int frame = 0; frame < 35; ++frame) {
            ASSERT_TRUE(fake_->record());
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        EXPECT_EQ(fake_->input.start_calls, 1);
        EXPECT_EQ(fake_->input.stop_calls, 1) << "the pending retry stopped a stream that recovered natively";
        fake_->input.failing_stops = 0;
    }

    TEST_F(GuardedDeviceTest, PlayoutOnlyStatsOnOtherAudioLayersDoNotArmCaptureRecovery) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(40)});
        on_worker([this] { fake_->audio_layer = webrtc::AudioDeviceModule::kPlatformDefaultAudio; });
        start_capture();
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        EXPECT_EQ(fake_->input.start_calls, 1);
        EXPECT_EQ(fake_->input.stop_calls, 0);
    }

    TEST_F(GuardedDeviceTest, AnAdmWithoutCaptureStatsKeepsItsExistingStartBehavior) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(40)});
        on_worker([this] { fake_->stats_available = false; });
        start_capture();
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        EXPECT_EQ(fake_->input.start_calls, 1);
        EXPECT_EQ(fake_->input.stop_calls, 0);
    }

    TEST_F(GuardedDeviceTest, CaptureWithoutATransportDoesNotArmRecovery) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(40)});
        on_worker([this] {
            ASSERT_EQ(guarded_->InitRecording(), 0);
            ASSERT_EQ(guarded_->StartRecording(), 0);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        EXPECT_EQ(fake_->input.start_calls, 1);
        EXPECT_EQ(fake_->input.stop_calls, 0);
    }

    TEST_F(GuardedDeviceTest, UnsupportedCaptureStatsKeepTheSuccessfulStartBackoffReset) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(800),
               .capture_timeout = TimeDelta::Millis(40)});
        on_worker([this] {
            fake_->stats_available = false;
            fake_->input.failing_starts = 2;
            ASSERT_EQ(guarded_->RegisterAudioCallback(&transport_), 0);
            ASSERT_EQ(guarded_->InitRecording(), 0);
            EXPECT_EQ(guarded_->StartRecording(), -1);
        });
        ASSERT_TRUE(eventually([this] { return fake_->input.active.load(); }));
        ASSERT_EQ(fake_->input.start_calls, 3);
        on_worker([this] {
            fake_->input.active = false;
            fake_->input.failing_starts = 1;
            ASSERT_EQ(guarded_->InitRecording(), 0);
            EXPECT_EQ(guarded_->StartRecording(), -1);
        });
        EXPECT_TRUE(eventually([this] { return fake_->input.start_calls >= 5; }, std::chrono::milliseconds(250)))
            << "an unsupported backend retained the old failures' longer backoff after a successful start";
    }

    TEST_F(GuardedDeviceTest, PcmProgressRestoresImmediateRecoveryAfterAnEarlierBackoff) {
        guard({.first = TimeDelta::Millis(500),
               .longest = TimeDelta::Seconds(2),
               .capture_timeout = TimeDelta::Millis(40)});
        start_capture();
        ASSERT_TRUE(eventually([this] { return fake_->input.start_calls >= 3; }));
        for (int frame = 0; frame < 10; ++frame) {
            ASSERT_TRUE(fake_->record());
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        EXPECT_TRUE(eventually([this] { return fake_->input.start_calls >= 4; }, std::chrono::milliseconds(300)))
            << "PCM progress did not restore the first immediate recovery";
    }

    TEST_F(GuardedDeviceTest, StopAndTerminationCancelCaptureRecovery) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(40)});
        start_capture();
        on_worker([this] { EXPECT_EQ(guarded_->StopRecording(), 0); });
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        EXPECT_EQ(fake_->input.start_calls, 1);
        start_capture();
        on_worker([this] { EXPECT_EQ(guarded_->Terminate(), 0); });
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        EXPECT_EQ(fake_->input.start_calls, 2);
    }

    TEST_F(GuardedDeviceTest, RegisteringANewTransportPreservesThePendingStartRetry) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(100)});
        Transport replacement;
        on_worker([&] {
            fake_->input.failing_starts = 1;
            ASSERT_EQ(guarded_->RegisterAudioCallback(&transport_), 0);
            ASSERT_EQ(guarded_->InitRecording(), 0);
            EXPECT_EQ(guarded_->StartRecording(), -1);
            EXPECT_EQ(guarded_->RegisterAudioCallback(&replacement), 0);
        });
        ASSERT_TRUE(eventually([this] { return fake_->input.active.load(); }));
        EXPECT_EQ(fake_->input.start_calls, 2);
        ASSERT_TRUE(fake_->record());
        EXPECT_EQ(replacement.recorded, 1);
        on_worker([this] {
            EXPECT_EQ(guarded_->StopRecording(), 0);
            EXPECT_EQ(guarded_->RegisterAudioCallback(nullptr), 0);
        });
    }

    TEST_F(GuardedDeviceTest, RemovingTheTransportCancelsAPendingRetryAndRegistrationResumesIt) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(100)});
        on_worker([this] {
            fake_->input.failing_starts = 1;
            ASSERT_EQ(guarded_->RegisterAudioCallback(&transport_), 0);
            ASSERT_EQ(guarded_->InitRecording(), 0);
            EXPECT_EQ(guarded_->StartRecording(), -1);
            EXPECT_EQ(guarded_->RegisterAudioCallback(nullptr), 0);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        EXPECT_EQ(fake_->input.start_calls, 1);
        on_worker([this] { EXPECT_EQ(guarded_->RegisterAudioCallback(&transport_), 0); });
        EXPECT_TRUE(eventually([this] { return fake_->input.active.load(); }));
        EXPECT_EQ(fake_->input.start_calls, 2);
    }

    TEST_F(GuardedDeviceTest, RemovingTheTransportCancelsCaptureRecovery) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(40)});
        start_capture();
        on_worker([this] {
            EXPECT_EQ(guarded_->StopRecording(), 0);
            EXPECT_EQ(guarded_->RegisterAudioCallback(nullptr), 0);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        EXPECT_EQ(fake_->input.start_calls, 1);
        EXPECT_FALSE(fake_->record());
    }

    TEST_F(GuardedDeviceTest, DestructionCancelsRecoveryWhileNativeCallbacksAreRunning) {
        guard({.first = TimeDelta::Millis(100),
               .longest = TimeDelta::Millis(400),
               .capture_timeout = TimeDelta::Millis(40)});
        start_capture();
        std::atomic<bool> keep_recording{true};
        std::thread capture([&] {
            while (keep_recording) {
                fake_->record();
                std::this_thread::yield();
            }
        });
        EXPECT_TRUE(eventually([this] { return transport_.recorded > 0; }));
        on_worker([this] { guarded_ = nullptr; });
        // The native ADM keeps the original transport. The guard owns only its delayed work.
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        keep_recording = false;
        capture.join();
        on_worker([this] { EXPECT_EQ(fake_->StopRecording(), 0); });
        EXPECT_FALSE(fake_->record());
        EXPECT_EQ(fake_->input.start_calls, 1);
    }

    TEST(AudioDeviceSelection, Adm2SkipsPseudoDevicesAndSelectsEveryRealGuid) {
        class Adm2 : public FakeAdm {
        public:
            using FakeAdm::SetPlayoutDevice;
            using FakeAdm::SetRecordingDevice;

            int32_t ActiveAudioLayer(AudioLayer* layer) const override {
                *layer = kWindowsCoreAudio2;
                return 0;
            }
            int16_t RecordingDevices() override { return static_cast<int16_t>(input.names.size()) - 2; }
            int16_t PlayoutDevices() override { return static_cast<int16_t>(output.names.size()) - 2; }
            int32_t SetRecordingDevice(WindowsDeviceType device) override {
                EXPECT_EQ(device, kDefaultDevice);
                return input.select(0);
            }
            int32_t SetPlayoutDevice(WindowsDeviceType device) override {
                EXPECT_EQ(device, kDefaultDevice);
                return output.select(0);
            }
        };
        auto adm = webrtc::make_ref_counted<Adm2>();
        for (const bool recording : {true, false}) {
            auto& endpoint = recording ? adm->input : adm->output;
            endpoint.names = {"Default - Built-in", "Communication - USB", "Built-in", "USB"};
            endpoint.guids = {"built-in", "usb", "built-in", "usb"};
            const auto devices = list_audio_devices(*adm, recording);
            ASSERT_EQ(devices.size(), 3U);
            EXPECT_EQ(devices[0].id, kDefaultAudioDeviceId);
            EXPECT_EQ(devices[1].id, "guid:built-in");
            EXPECT_EQ(devices[1].name, "Built-in");
            EXPECT_EQ(devices[2].id, "guid:usb");
            EXPECT_EQ(devices[2].name, "USB");
            EXPECT_EQ(select_audio_device(*adm, recording, "guid:built-in"), "guid:built-in");
            EXPECT_EQ(endpoint.selected, 2);
            EXPECT_EQ(select_audio_device(*adm, recording, "guid:usb"), "guid:usb");
            EXPECT_EQ(endpoint.selected, 3);
            EXPECT_EQ(select_audio_device(*adm, recording, kDefaultAudioDeviceId), kDefaultAudioDeviceId);
            EXPECT_EQ(endpoint.selected, 0);
            EXPECT_EQ(select_audio_device(*adm, recording, "guid:missing"), kDefaultAudioDeviceId);
            EXPECT_EQ(endpoint.selected, 0);

            endpoint.names.resize(3);
            endpoint.guids = {"built-in", "built-in", "built-in"};
            const auto single = list_audio_devices(*adm, recording);
            ASSERT_EQ(single.size(), 2U);
            EXPECT_EQ(single[1].id, "guid:built-in");
            endpoint.names.resize(2);
            EXPECT_TRUE(list_audio_devices(*adm, recording).empty());
        }
    }

#if defined(WEBRTC_WIN)
    TEST(AudioDeviceSelection, LegacyWindowsAdmKeepsTheFirstTwoRealDevices) {
        auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->input.guids = {"built-in", "headset", "usb"};
        const auto devices = list_audio_devices(*adm, true);
        ASSERT_EQ(devices.size(), 4U);
        EXPECT_EQ(devices[0].id, kDefaultAudioDeviceId);
        EXPECT_EQ(select_audio_device(*adm, true, "guid:built-in"), "guid:built-in");
        EXPECT_EQ(adm->input.selected, 0);
        EXPECT_EQ(select_audio_device(*adm, true, "guid:headset"), "guid:headset");
        EXPECT_EQ(adm->input.selected, 1);
    }
#endif

    TEST(AudioDeviceSelection, EchoReferenceTargetsTheSelectedOutputWithDuplicateNames) {
        using driscord::media::detail::echo_output_id;
        auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->output.names = {"Speakers", "Speakers", "Speakers"};
        adm->output.guids = {"", "first", "second"};
        EXPECT_EQ(echo_output_id(*adm, kDefaultAudioDeviceId), "default");
#if defined(WEBRTC_WIN)
        EXPECT_EQ(echo_output_id(*adm, "guid:second"), "guid:second");
#else
        EXPECT_EQ(echo_output_id(*adm, "guid:first"), "name:Speakers#0");
        EXPECT_EQ(echo_output_id(*adm, "guid:second"), "name:Speakers#1");
        adm->output.names.erase(adm->output.names.begin() + 1);
        adm->output.guids.erase(adm->output.guids.begin() + 1);
        EXPECT_EQ(echo_output_id(*adm, "guid:second"), "name:Speakers#0");
        EXPECT_FALSE(echo_output_id(*adm, "guid:first"));
#endif
    }

    TEST(AudioDeviceSelection, ListedIdsKeepGuidsDuplicateOrdinalsAndFallbackNames) {
        auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->input.names = {"System default", "USB Mic #2", "USB Mic #2", "", "Headset"};
        adm->input.guids = {"", "", "", "", "{0.0.1}"};
        const auto devices = list_audio_devices(*adm, true);
        for (const auto& [id, name] :
             std::vector<std::pair<std::string, std::string>>{{"default", "System default"},
                                                              {"name:USB Mic #2#0", "USB Mic #2"},
                                                              {"name:USB Mic #2#1", "USB Mic #2"},
                                                              {"name:Unnamed audio device#0", "Unnamed audio device"},
                                                              {"guid:{0.0.1}", "Headset"}}) {
            const auto found =
                std::find_if(devices.begin(), devices.end(), [&id](const auto& device) { return device.id == id; });
            ASSERT_NE(found, devices.end()) << id;
            EXPECT_EQ(found->name, name);
            EXPECT_TRUE(found->available);
        }
    }

#if !defined(WEBRTC_WIN)

    TEST(AudioDeviceSelection, IndexZeroIsListedAsTheSystemDefault) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        const auto devices = list_audio_devices(*adm, true);
        ASSERT_EQ(devices.size(), 3U);
        EXPECT_EQ(devices[0].id, kDefaultAudioDeviceId);
        EXPECT_EQ(devices[0].name, "System default (Built-in)");
        EXPECT_EQ(devices[1].name, "Headset mic");
    }

    TEST(AudioDeviceSelection, SwitchesAnInitializedIdleInputAndKeepsItInitialized) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->input.initialized = true;

        const auto usb = id_of(*adm, true, "USB mic");
        ASSERT_EQ(select_audio_device(*adm, true, usb), usb);
        EXPECT_EQ(adm->input.selected, 2);
        EXPECT_TRUE(adm->input.initialized);
        EXPECT_FALSE(adm->input.active);
    }

    TEST(AudioDeviceSelection, RestartsAnActiveOutputOnTheNewDevice) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->output.initialized = true;
        adm->output.active = true;

        const auto headphones = id_of(*adm, false, "Headphones");
        ASSERT_EQ(select_audio_device(*adm, false, headphones), headphones);
        EXPECT_EQ(adm->output.selected, 1);
        EXPECT_TRUE(adm->output.active);

        ASSERT_EQ(select_audio_device(*adm, false, kDefaultAudioDeviceId), kDefaultAudioDeviceId);
        EXPECT_EQ(adm->output.selected, 0);
        EXPECT_TRUE(adm->output.active);
    }

    TEST(AudioDeviceSelection, AnIdleDeviceOnlyChangesItsEndpoint) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        const auto headset = id_of(*adm, true, "Headset mic");
        ASSERT_EQ(select_audio_device(*adm, true, headset), headset);
        EXPECT_EQ(adm->input.selected, 1);
        EXPECT_EQ(adm->input.endpoint_inits, 1);
        EXPECT_FALSE(adm->input.initialized);
    }

    TEST(AudioDeviceSelection, AnUnknownIdFallsBackToTheDefault) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->input.initialized = true;
        adm->input.active = true;
        adm->input.selected = 1;

        EXPECT_EQ(select_audio_device(*adm, true, "name:Gone#0"), kDefaultAudioDeviceId);
        EXPECT_EQ(adm->input.selected, 0);
        EXPECT_TRUE(adm->input.active);
    }

    TEST(AudioDeviceSelection, AFailedSwitchFallsBackToTheDefault) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->output.initialized = true;
        adm->output.active = true;
        adm->output.selected = 1;
        adm->output.refused = 1;

        EXPECT_EQ(select_audio_device(*adm, false, id_of(*adm, false, "Headphones")), kDefaultAudioDeviceId);
        EXPECT_EQ(adm->output.selected, 0);
        EXPECT_TRUE(adm->output.active);
    }

    TEST(AudioDeviceSelection, ARefusedDefaultKeepsTheDeviceItHad) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->input.refused = 0;
        adm->input.selected = 1;
        adm->input.initialized = true;
        adm->input.active = true;

        EXPECT_EQ(select_audio_device(*adm, true, kDefaultAudioDeviceId), std::nullopt);
        EXPECT_EQ(adm->input.selected, 1);
        EXPECT_TRUE(adm->input.active);

        EXPECT_EQ(select_audio_device(*adm, true, "name:Gone#0"), std::nullopt);
        EXPECT_EQ(adm->input.selected, 1);
        EXPECT_TRUE(adm->input.active);
    }

#endif

    TEST(AudioDeviceSelection, NoDeviceSelectsNothing) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        adm->input.names.clear();

        EXPECT_TRUE(list_audio_devices(*adm, true).empty());
        EXPECT_EQ(select_audio_device(*adm, true, kDefaultAudioDeviceId), std::nullopt);
        EXPECT_EQ(select_audio_device(*adm, true, "name:Gone#0"), std::nullopt);
    }

    TEST(AudioDeviceSelection, AnUnknownIdIsReportedAsTheDefault) {
        const auto adm = webrtc::make_ref_counted<FakeAdm>();
        EXPECT_EQ(select_audio_device(*adm, false, "name:Gone#0"), kDefaultAudioDeviceId);
        EXPECT_EQ(select_audio_device(*adm, false, ""), kDefaultAudioDeviceId);
    }

    class InjectedCaptureTest : public ::testing::Test {
    protected:
        InjectedCaptureTest() { capture->input.names = {"Injected"}; }

        webrtc::scoped_refptr<FakeAdm> playout = webrtc::make_ref_counted<FakeAdm>();
        webrtc::scoped_refptr<FakeAdm> capture = webrtc::make_ref_counted<FakeAdm>();
        webrtc::scoped_refptr<webrtc::AudioDeviceModule> device = with_injected_capture(playout, capture);
    };

    TEST_F(InjectedCaptureTest, NeedsBothDevices) {
        EXPECT_EQ(with_injected_capture(nullptr, capture), nullptr);
        EXPECT_EQ(with_injected_capture(playout, nullptr), nullptr);
    }

    TEST_F(InjectedCaptureTest, TheCallbackAndTheLifetimeReachBoth) {
        Transport transport;
        EXPECT_EQ(device->RegisterAudioCallback(&transport), 0);
        EXPECT_EQ(playout->callback, &transport);
        EXPECT_EQ(capture->callback, &transport);

        EXPECT_EQ(device->Init(), 0);
        EXPECT_EQ(playout->inits, 1);
        EXPECT_EQ(capture->inits, 1);
        EXPECT_TRUE(device->Initialized());
        capture->initialized = false;
        EXPECT_FALSE(device->Initialized());

        capture->init_result = -1;
        EXPECT_EQ(device->Init(), -1);
        EXPECT_EQ(playout->inits, 2);

        EXPECT_EQ(device->Terminate(), 0);
        EXPECT_EQ(playout->terminates, 1);
        EXPECT_EQ(capture->terminates, 1);
    }

    TEST_F(InjectedCaptureTest, RecordingReachesOnlyTheCapture) {
        (void) device->SetRecordingDevice(uint16_t{0});
        (void) device->SetRecordingDevice(webrtc::AudioDeviceModule::kDefaultDevice);
        (void) device->InitMicrophone();
        (void) device->InitRecording();
        (void) device->StartRecording();
        (void) device->SetMicrophoneVolume(10);
        (void) device->SetMicrophoneMute(true);
        (void) device->SetStereoRecording(true);
        (void) device->EnableBuiltInAEC(true);
        (void) device->StopRecording();
        EXPECT_GT(capture->input.calls, 0);
        EXPECT_EQ(playout->input.calls, 0);
        EXPECT_EQ(capture->output.calls, 0);
    }

    TEST_F(InjectedCaptureTest, PlayoutReachesOnlyThePlayout) {
        (void) device->SetPlayoutDevice(uint16_t{1});
        (void) device->SetPlayoutDevice(webrtc::AudioDeviceModule::kDefaultDevice);
        (void) device->InitSpeaker();
        (void) device->InitPlayout();
        (void) device->StartPlayout();
        (void) device->SetSpeakerVolume(10);
        (void) device->SetStereoPlayout(true);
        (void) device->StopPlayout();
        EXPECT_GT(playout->output.calls, 0);
        EXPECT_EQ(capture->output.calls, 0);
        EXPECT_EQ(playout->input.calls, 0);
    }

#if !defined(WEBRTC_WIN)

    TEST_F(InjectedCaptureTest, PlayoutSelectionGoesThroughThePlayoutDevices) {
        const auto outputs = list_audio_devices(*device, false);
        ASSERT_EQ(outputs.size(), 2U);
        EXPECT_EQ(outputs[0].id, kDefaultAudioDeviceId);
        EXPECT_EQ(outputs[1].name, "Headphones");
        const auto inputs = list_audio_devices(*device, true);
        ASSERT_EQ(inputs.size(), 1U);
        EXPECT_EQ(inputs[0].name, "System default (Injected)");

        EXPECT_EQ(select_audio_device(*device, false, outputs[1].id), outputs[1].id);
        EXPECT_EQ(playout->output.selected, 1);
        EXPECT_EQ(capture->input.calls, 0);
        EXPECT_EQ(capture->output.calls, 0);
    }

#endif

    TEST(InjectedCapture, ATestDeviceRecordsWhileAnotherPlays) {
        class Silence final : public webrtc::TestAudioDeviceModule::Capturer {
        public:
            int SamplingFrequency() const override { return 48'000; }
            int NumChannels() const override { return 1; }
            bool Capture(webrtc::BufferT<int16_t>* buffer) override {
                buffer->SetData(std::vector<int16_t>(480, 0));
                return true;
            }
        };

        const auto environment = webrtc::CreateEnvironment();
        auto playout = webrtc::make_ref_counted<FakeAdm>();
        auto capture = webrtc::TestAudioDeviceModule::Create(environment, std::make_unique<Silence>(), nullptr);
        ASSERT_NE(capture, nullptr);
        auto device = with_injected_capture(playout, capture);

        Transport transport;
        ASSERT_EQ(device->Init(), 0);
        ASSERT_EQ(device->RegisterAudioCallback(&transport), 0);
        ASSERT_EQ(device->InitPlayout(), 0);
        ASSERT_EQ(device->StartPlayout(), 0);
        ASSERT_EQ(device->InitRecording(), 0);
        ASSERT_EQ(device->StartRecording(), 0);
        EXPECT_TRUE(device->Recording());

        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (transport.recorded < 3 && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        EXPECT_GE(transport.recorded, 3);
        EXPECT_TRUE(playout->output.active);
        EXPECT_EQ(playout->input.calls, 0);

        EXPECT_EQ(device->StopRecording(), 0);
        EXPECT_EQ(device->StopPlayout(), 0);
        EXPECT_EQ(device->RegisterAudioCallback(nullptr), 0);
        EXPECT_EQ(device->Terminate(), 0);
        EXPECT_EQ(transport.played, 0);
    }

} // namespace

namespace driscord::media::detail {
    struct WebRtcRuntimeTestAccess {
        static auto& impl(WebRtcRuntime& runtime) { return *runtime.impl_; }
    };
} // namespace driscord::media::detail

namespace {
    TEST(WebRtcRuntimeNetworkIsolation, BlockingLiveAdmDoesNotStallNetworkThreadAndSerializesConcurrentSessionOpen) {
        class BlockingAdm : public FakeAdm {
        public:
            int16_t RecordingDevices() override {
                if (block_first_enum.exchange(false, std::memory_order_acq_rel)) {
                    entered.set_value();
                    release_future.wait();
                }
                return FakeAdm::RecordingDevices();
            }

            std::atomic<bool> block_first_enum{false};
            std::promise<void> entered;
            std::promise<void> release;
            std::shared_future<void> release_future{release.get_future().share()};
        };

        struct GateReleaseGuard final {
            std::promise<void>& gate;
            bool released = false;
            void release_now() {
                if (!released) {
                    released = true;
                    gate.set_value();
                }
            }
            ~GateReleaseGuard() { release_now(); }
        };

        driscord::media::WebRtcRuntimeConfig config;
        config.injected_audio_device = driscord::media::InjectedAudioDeviceConfig{};
        driscord::media::WebRtcRuntime runtime(config);
        auto& impl = driscord::media::detail::WebRtcRuntimeTestAccess::impl(runtime);
        impl.ensure_peer_connection_factory();

        auto fake = webrtc::make_ref_counted<BlockingAdm>();
        const auto headset_id = id_of(*fake, true, "Headset mic");
        auto bound = driscord::media::detail::bind_audio_device_to_thread(fake, impl.audio_helper_thread.get());
        impl.audio_helper_thread->BlockingCall([&] {
            impl.audio = driscord::media::RuntimeAudio::Platform;
            impl.notification_playout =
                std::make_unique<driscord::media::detail::NotificationPlayout>(fake,
                                                                               impl.audio_helper_thread.get(),
                                                                               impl.notifications);
            impl.audio_device = impl.notification_playout->device();
        });

        fake->block_first_enum.store(true, std::memory_order_release);
        auto entered_future = fake->entered.get_future();

        std::optional<std::string> switched_device;
        std::jthread switch_caller([&] { switched_device = runtime.set_recording_device(headset_id); });
        std::jthread session_opener;
        GateReleaseGuard gate_guard{fake->release};

        ASSERT_EQ(entered_future.wait_for(std::chrono::seconds(3)), std::future_status::ready);

        // Start a concurrent session open while the live ADM switch is actively blocked.
        session_opener = std::jthread([&] { impl.session_opened(); });

        // Verify network_thread AND off-thread ADM telemetry queries stay non-blocking while
        // the live ADM is blocked inside RecordingDevices() on audio_helper_thread.
        for (int probe = 0; probe < 5; ++probe) {
            const auto start = std::chrono::steady_clock::now();
            EXPECT_TRUE(impl.network_thread->BlockingCall([&bound] {
                uint16_t delay_ms = 0;
                (void) bound->PlayoutDelay(&delay_ms);
                (void) bound->GetPlayoutUnderrunCount();
                (void) bound->GetStats();
                return true;
            }));
            const auto elapsed = std::chrono::steady_clock::now() - start;
            EXPECT_LT(elapsed, std::chrono::milliseconds(100));
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        gate_guard.release_now();
        switch_caller.join();
        session_opener.join();

        EXPECT_EQ(switched_device, headset_id);
        impl.audio_helper_thread->BlockingCall([&] {
            EXPECT_EQ(impl.chosen_input, headset_id);
            EXPECT_EQ(fake->input.selected, 1) << "concurrent session open reverted input device to stale default";
        });
        impl.session_closed();
    }

    TEST(WebRtcRuntimeLazyFactory, LeaveSoundResolvesTheSelectedOutputAfterVoiceTeardown) {
        for (const bool connected : {true, false}) {
            SCOPED_TRACE(connected);
            driscord::media::WebRtcRuntimeConfig config;
            config.injected_audio_device = driscord::media::InjectedAudioDeviceConfig{};
            driscord::media::WebRtcRuntime runtime(config);
            auto& impl = driscord::media::detail::WebRtcRuntimeTestAccess::impl(runtime);
            auto first = webrtc::make_ref_counted<FakeAdm>();
            first->output.guids = {"builtin", "headphones"};
            auto next = webrtc::make_ref_counted<FakeAdm>();
            next->output.names = {"Built-in", "Monitor", "USB"};
            next->output.guids = {"builtin", "monitor", connected ? "headphones" : "other"};
            impl.audio_helper_thread->BlockingCall([&] {
                impl.audio = driscord::media::RuntimeAudio::Platform;
                impl.notification_playout = std::make_unique<driscord::media::detail::NotificationPlayout>(
                    restartable_audio_device(first, [next] { return next; }),
                    impl.audio_helper_thread.get(),
                    impl.notifications);
                impl.audio_device = impl.notification_playout->device();
            });
            ASSERT_EQ(runtime.set_playout_device("guid:headphones"), "guid:headphones");
            impl.audio_helper_thread->BlockingCall([&] {
                EXPECT_EQ(first->output.selected, 1);
                ASSERT_EQ(impl.audio_device->StopPlayout(), 0);
                ASSERT_EQ(impl.audio_device->RegisterAudioCallback(nullptr), 0);
                ASSERT_EQ(impl.audio_device->Terminate(), 0);
                first->initialized = false;
            });
            ASSERT_TRUE(runtime.play_notification(driscord::media::NotificationSound::ChannelLeave, 1));
            impl.audio_helper_thread->BlockingCall([&] {
                EXPECT_EQ(next->output.selected, connected ? 2 : 0);
                EXPECT_EQ(next->output.endpoint_inits, 1);
                EXPECT_TRUE(next->Playing());
                EXPECT_NE(next->callback, nullptr);
                EXPECT_EQ(impl.chosen_output, "guid:headphones");
            });
        }
    }

    TEST(WebRtcRuntimeLazyFactory, PlaysNotificationsWithoutCreatingPeerConnectionFactory) {
        std::atomic<bool> heard_audio{false};
        driscord::media::WebRtcRuntimeConfig config;
        driscord::media::InjectedAudioDeviceConfig injected;
        injected.on_rendered_audio = [&](std::span<const int16_t> samples, int, size_t) {
            if (std::ranges::any_of(samples, [](int16_t s) { return s != 0; }))
                heard_audio.store(true, std::memory_order_release);
        };
        config.injected_audio_device = std::move(injected);

        driscord::media::WebRtcRuntime runtime(config);
        auto& impl = driscord::media::detail::WebRtcRuntimeTestAccess::impl(runtime);

        // Idle chat state: no PeerConnectionFactory, network_thread, or signaling_thread yet.
        EXPECT_EQ(impl.factory, nullptr);
        EXPECT_EQ(impl.network_thread, nullptr);
        EXPECT_EQ(impl.signaling_thread, nullptr);

        ASSERT_TRUE(runtime.play_notification(driscord::media::NotificationSound::Message, 1.0f));
        EXPECT_TRUE(test_util::wait_until([&] { return heard_audio.load(std::memory_order_acquire); },
                                          std::chrono::seconds(3)));
        EXPECT_EQ(impl.factory, nullptr);

        // First call path initializes the factory cleanly while notification audio may still be active.
        impl.ensure_peer_connection_factory();
        EXPECT_NE(impl.factory, nullptr);
        EXPECT_NE(impl.network_thread, nullptr);
        EXPECT_NE(impl.signaling_thread, nullptr);
    }
} // namespace
