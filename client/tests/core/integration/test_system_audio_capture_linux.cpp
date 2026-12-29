#include "media/audio/format.hpp"
#include "media/audio/microphone/echo_reference.hpp"
#include "media/audio/system/capture.hpp"
#include "media/runtime_internal.hpp"
#include "media/types.hpp"
#include "wait_helpers.hpp"

#include <gtest/gtest.h>

#include <pulse/pulseaudio.h>
#include <pulse/simple.h>

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <memory>
#include <mutex>
#include <numbers>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace driscord::media::detail {
    struct WebRtcRuntimeTestAccess {
        static auto& impl(WebRtcRuntime& runtime) { return *runtime.impl_; }
    };
} // namespace driscord::media::detail

namespace {

    constexpr int kRate = driscord::media::kSampleRateHz;
    constexpr size_t kChannels = driscord::media::kSystemAudioChannels;
    constexpr const char* kSink = "driscord_capture_test";
    constexpr const char* kThirdSink = "driscord_capture_test_third";
    constexpr double kOwnHz = 440.0;
    constexpr double kOtherHz = 1000.0;
    constexpr double kThirdHz = 2500.0;
    constexpr const char* kOtherApplication = "driscord-test-other";
    constexpr const char* kThirdApplication = "driscord-test-third";
    constexpr const char* kOwnApplication = "driscord-test-own";
    constexpr double kPlayTime = 15.0;
    constexpr auto kCaptureTime = std::chrono::milliseconds(1500);

    class PulseModules {
    public:
        PulseModules()
            : loop_(pa_mainloop_new())
            , context_(pa_context_new(pa_mainloop_get_api(loop_), "driscord-test")) {
            if (pa_context_connect(context_, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0) {
                return;
            }
            for (;;) {
                const auto state = pa_context_get_state(context_);
                if (state == PA_CONTEXT_READY) {
                    ready_ = true;
                    run(pa_context_subscribe(context_, PA_SUBSCRIPTION_MASK_SERVER, nullptr, nullptr));
                    original_default_ = default_sink();
                    return;
                }
                if (!PA_CONTEXT_IS_GOOD(state)) {
                    return;
                }
                pa_mainloop_iterate(loop_, 1, nullptr);
            }
        }

        ~PulseModules() {
            if (!original_default_.empty()) {
                (void) set_default_sink(original_default_.c_str());
            }
            for (const auto module : modules_) {
                run(pa_context_unload_module(context_, module, nullptr, nullptr));
            }
            pa_context_disconnect(context_);
            pa_context_unref(context_);
            pa_mainloop_free(loop_);
        }

        [[nodiscard]] bool ready() const { return ready_; }

        uint32_t load_null_sink(const char* name) {
            uint32_t index = PA_INVALID_INDEX;
            const std::string args = std::string("sink_name=") + name + " rate=48000 channels=2";
            run(pa_context_load_module(
                context_,
                "module-null-sink",
                args.c_str(),
                [](pa_context*, uint32_t loaded, void* data) { *static_cast<uint32_t*>(data) = loaded; },
                &index));
            if (index != PA_INVALID_INDEX) {
                modules_.push_back(index);
            }
            return index;
        }

        bool wait_for_sink(const char* name) {
            for (int attempt = 0; attempt < 100; ++attempt) {
                bool found = false;
                run(pa_context_get_sink_info_by_name(
                    context_,
                    name,
                    [](pa_context*, const pa_sink_info* info, int eol, void* data) {
                        if (eol == 0 && info) {
                            *static_cast<bool*>(data) = true;
                        }
                    },
                    &found));
                if (found) {
                    return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return false;
        }

        void unload(uint32_t index) {
            run(pa_context_unload_module(context_, index, nullptr, nullptr));
            std::erase(modules_, index);
        }

        bool set_default_sink(const char* name) {
            bool changed = false;
            run(pa_context_set_default_sink(
                context_,
                name,
                [](pa_context*, int success, void* data) { *static_cast<bool*>(data) = success != 0; },
                &changed));
            if (!changed)
                return false;

            // PipeWire can acknowledge the request before the new default becomes visible.
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (default_sink() != name) {
                const auto left =
                    std::chrono::duration_cast<std::chrono::microseconds>(deadline - std::chrono::steady_clock::now());
                if (left.count() <= 0 || pa_mainloop_prepare(loop_, static_cast<int>(left.count())) < 0 ||
                    pa_mainloop_poll(loop_) < 0 || pa_mainloop_dispatch(loop_) < 0)
                    return false;
            }
            return true;
        }

        bool move_application(const char* name, const char* sink) {
            struct Inputs {
                const char* name;
                std::vector<uint32_t> ids;
            } inputs{name, {}};
            run(pa_context_get_sink_input_info_list(
                context_,
                [](pa_context*, const pa_sink_input_info* info, int eol, void* data) {
                    auto& inputs = *static_cast<Inputs*>(data);
                    const char* application =
                        info ? pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME) : nullptr;
                    if (eol == 0 && application && std::string_view(application) == inputs.name) {
                        inputs.ids.push_back(info->index);
                    }
                },
                &inputs));
            bool moved = !inputs.ids.empty();
            for (const auto id : inputs.ids) {
                bool success = false;
                run(pa_context_move_sink_input_by_name(
                    context_,
                    id,
                    sink,
                    [](pa_context*, int result, void* data) { *static_cast<bool*>(data) = result != 0; },
                    &success));
                moved = moved && success;
            }
            return moved;
        }

    private:
        std::string default_sink() {
            std::string name;
            run(pa_context_get_server_info(
                context_,
                [](pa_context*, const pa_server_info* info, void* data) {
                    if (info && info->default_sink_name)
                        *static_cast<std::string*>(data) = info->default_sink_name;
                },
                &name));
            return name;
        }

        void run(pa_operation* operation) {
            if (!operation) {
                return;
            }
            while (pa_operation_get_state(operation) == PA_OPERATION_RUNNING) {
                pa_mainloop_iterate(loop_, 1, nullptr);
            }
            pa_operation_unref(operation);
        }

        pa_mainloop* loop_;
        pa_context* context_;
        bool ready_ = false;
        std::string original_default_;
        std::vector<uint32_t> modules_;
    };

    void play_tone(const char* application,
                   const char* sink,
                   double hz,
                   double seconds,
                   const std::atomic<bool>* stop = nullptr) {
        pa_sample_spec spec{PA_SAMPLE_FLOAT32LE, kRate, static_cast<uint8_t>(kChannels)};
        int error = 0;
        pa_simple* stream =
            pa_simple_new(nullptr, application, PA_STREAM_PLAYBACK, sink, "tone", &spec, nullptr, nullptr, &error);
        if (!stream) {
            return;
        }
        std::vector<float> block(driscord::media::kFramesPer10ms * kChannels);
        size_t frame = 0;
        const auto blocks = static_cast<int>(seconds * 100);
        for (int b = 0; b < blocks && !(stop && *stop); ++b) {
            for (size_t i = 0; i < block.size() / kChannels; ++i, ++frame) {
                const auto value = static_cast<float>(
                    0.4 * std::sin(2.0 * std::numbers::pi * hz * static_cast<double>(frame) / kRate));
                block[i * kChannels] = value;
                block[i * kChannels + 1] = value;
            }
            (void) pa_simple_write(stream, block.data(), block.size() * sizeof(float), &error);
        }
        (void) pa_simple_drain(stream, &error);
        pa_simple_free(stream);
    }

    double power_at(const std::vector<float>& interleaved, double hz) {
        const double coefficient = 2.0 * std::cos(2.0 * std::numbers::pi * hz / kRate);
        double previous = 0.0;
        double before = 0.0;
        for (size_t i = 0; i < interleaved.size(); i += kChannels) {
            const double current = interleaved[i] + coefficient * previous - before;
            before = previous;
            previous = current;
        }
        const double samples = static_cast<double>(interleaved.size() / kChannels);
        return (previous * previous + before * before - coefficient * previous * before) / (samples * samples);
    }

    std::vector<float> capture_for(AudioCaptureScope scope, const std::string& id) {
        std::mutex mutex;
        std::vector<float> captured;
        auto capture = SystemAudioCapture::create();
        if (!capture->start(scope, id, [&](std::span<const int16_t> frame) {
                std::scoped_lock lock(mutex);
                for (const int16_t sample : frame) {
                    captured.push_back(static_cast<float>(sample) / 32768.0f);
                }
            })) {
            return {};
        }
        std::this_thread::sleep_for(kCaptureTime);
        capture->stop();
        return captured;
    }

    bool starts(AudioCaptureScope scope, const std::string& id) {
        auto capture = SystemAudioCapture::create();
        const bool started = capture->start(scope, id, [](std::span<const int16_t>) {});
        capture->stop();
        return started;
    }

    const AudioCaptureTarget*
    find_target(const std::vector<AudioCaptureTarget>& targets, AudioCaptureScope scope, const std::string& name) {
        const auto found = std::ranges::find_if(targets, [&](const AudioCaptureTarget& target) {
            return target.scope == scope && (target.name == name || target.id == name);
        });
        return found == targets.end() ? nullptr : &*found;
    }

    pid_t spawn_tone(std::string application) {
        // libpulse cannot be reused after fork when an earlier test initialized it.
        char executable[] = "/proc/self/exe";
        char option[] = "--play-tone";
        char* args[] = {executable, option, application.data(), nullptr};
        pid_t child;
        return posix_spawn(&child, executable, nullptr, nullptr, args, environ) == 0 ? child : -1;
    }

    struct Heard {
        double chosen = 0.0;
        double own = 0.0;
        double other = 0.0;
    };

    Heard listen(const std::vector<float>& captured, double chosen_hz, double other_hz) {
        return {.chosen = power_at(captured, chosen_hz),
                .own = power_at(captured, kOwnHz),
                .other = power_at(captured, other_hz)};
    }

    TEST(SystemAudioCaptureLinux, SharesTheChosenScopeButNeverItsOwnPlayback) {
        PulseModules modules;
        if (!modules.ready())
            GTEST_SKIP() << "no PulseAudio server";
        const uint32_t sink_module = modules.load_null_sink(kSink);
        const uint32_t third_sink_module = modules.load_null_sink(kThirdSink);
        ASSERT_NE(sink_module, PA_INVALID_INDEX);
        ASSERT_NE(third_sink_module, PA_INVALID_INDEX);
        ASSERT_TRUE(modules.wait_for_sink(kSink));
        ASSERT_TRUE(modules.wait_for_sink(kThirdSink));
        const pid_t other = spawn_tone(kOtherApplication);
        ASSERT_GT(other, 0);
        const pid_t third = spawn_tone(kThirdApplication);
        if (third <= 0) {
            kill(other, SIGTERM);
            waitpid(other, nullptr, 0);
            FAIL() << "Could not start the second playback process";
        }

        std::atomic<bool> stop_own{false};
        std::thread own_as_other([&stop_own] { play_tone(kOtherApplication, kSink, kOwnHz, kPlayTime, &stop_own); });
        std::thread own([&stop_own] { play_tone(kOwnApplication, kThirdSink, kOwnHz, kPlayTime, &stop_own); });
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        const auto targets = SystemAudioCapture::list_targets();
        const auto* other_application = find_target(targets, AudioCaptureScope::Application, kOtherApplication);
        const auto* third_application = find_target(targets, AudioCaptureScope::Application, kThirdApplication);
        const auto* own_application = find_target(targets, AudioCaptureScope::Application, kOwnApplication);
        const auto* device = find_target(targets, AudioCaptureScope::Device, kSink);
        const std::string other_key = other_application ? other_application->id : std::string();

        const auto from_everything = capture_for(AudioCaptureScope::Everything, {});
        const auto from_device = capture_for(AudioCaptureScope::Device, kSink);
        const auto from_process = capture_for(AudioCaptureScope::Process, std::to_string(other));
        const auto from_ancestor = capture_for(AudioCaptureScope::Process, std::to_string(getppid()));
        const auto from_application = capture_for(AudioCaptureScope::Application, other_key);
        const bool bad_process = starts(AudioCaptureScope::Process, "not-a-pid");
        const bool bad_device = starts(AudioCaptureScope::Device, "driscord_no_such_sink");
        const bool no_application = starts(AudioCaptureScope::Application, {});

        stop_own = true;
        own_as_other.join();
        own.join();
        for (const pid_t child : {other, third}) {
            kill(child, SIGTERM);
            waitpid(child, nullptr, 0);
        }
        modules.unload(sink_module);
        modules.unload(third_sink_module);

        EXPECT_NE(other_application, nullptr) << "a playing application is not listed";
        EXPECT_NE(third_application, nullptr) << "a playing application is not listed";
        EXPECT_EQ(own_application, nullptr) << "Driscord lists itself";
        EXPECT_NE(device, nullptr) << "the test sink is not listed";
        EXPECT_FALSE(bad_process);
        EXPECT_FALSE(bad_device);
        EXPECT_FALSE(no_application);

        constexpr size_t kHalfSecond = static_cast<size_t>(kRate) * kChannels / 2;
        constexpr double kHeard = 1e-3;

        ASSERT_GT(from_everything.size(), kHalfSecond);
        const auto everything = listen(from_everything, kOtherHz, kThirdHz);
        EXPECT_GT(everything.chosen, kHeard) << "Everything misses an application";
        EXPECT_GT(everything.other, kHeard) << "Everything misses an application on another device";
        EXPECT_LT(everything.own, everything.chosen / 1000.0) << "Everything shares Driscord";

        ASSERT_GT(from_device.size(), kHalfSecond);
        const auto on_device = listen(from_device, kOtherHz, kThirdHz);
        EXPECT_GT(on_device.chosen, kHeard) << "Device misses an application on it";
        EXPECT_LT(on_device.own, on_device.chosen / 1000.0) << "Device shares Driscord";
        EXPECT_LT(on_device.other, on_device.chosen / 1000.0) << "Device shares another device";

        ASSERT_GT(from_process.size(), kHalfSecond);
        const auto process = listen(from_process, kOtherHz, kThirdHz);
        EXPECT_GT(process.chosen, kHeard) << "Process misses the chosen process";
        EXPECT_LT(process.own, process.chosen / 1000.0) << "Process shares Driscord";
        EXPECT_LT(process.other, process.chosen / 1000.0) << "Process shares a process outside the tree";

        ASSERT_GT(from_ancestor.size(), kHalfSecond);
        const auto ancestor = listen(from_ancestor, kOtherHz, kThirdHz);
        EXPECT_GT(ancestor.chosen, kHeard) << "Process misses a descendant";
        EXPECT_GT(ancestor.other, kHeard) << "Process misses a descendant on another device";
        EXPECT_LT(ancestor.own, ancestor.chosen / 1000.0) << "Process shares Driscord under its ancestor";

        ASSERT_GT(from_application.size(), kHalfSecond);
        const auto application = listen(from_application, kOtherHz, kThirdHz);
        EXPECT_GT(application.chosen, kHeard) << "Application misses the chosen application";
        EXPECT_LT(application.own, application.chosen / 1000.0) << "Application shares Driscord";
        EXPECT_LT(application.other, application.chosen / 1000.0) << "Application shares another application";
    }

    TEST(SystemAudioCaptureLinux, OnlyOneOwnPlayoutOnTheCurrentDefaultCanBeReused) {
        PulseModules modules;
        if (!modules.ready())
            GTEST_SKIP() << "no PulseAudio server";
        for (const auto* sink : {kSink, kThirdSink}) {
            ASSERT_NE(modules.load_null_sink(sink), PA_INVALID_INDEX);
            ASSERT_TRUE(modules.wait_for_sink(sink));
        }
        ASSERT_TRUE(modules.set_default_sink(kSink));
        const auto open = [] {
            const pa_sample_spec spec{PA_SAMPLE_FLOAT32LE, kRate, static_cast<uint8_t>(kChannels)};
            return std::unique_ptr<pa_simple, decltype(&pa_simple_free)>(pa_simple_new(nullptr,
                                                                                       kOwnApplication,
                                                                                       PA_STREAM_PLAYBACK,
                                                                                       kSink,
                                                                                       "playStream",
                                                                                       &spec,
                                                                                       nullptr,
                                                                                       nullptr,
                                                                                       nullptr),
                                                                         pa_simple_free);
        };
        EXPECT_FALSE(pulse_playout_on_default_sink());
        auto first = open();
        ASSERT_TRUE(first);
        EXPECT_TRUE(pulse_playout_on_default_sink());
        auto second = open();
        ASSERT_TRUE(second);
        EXPECT_FALSE(pulse_playout_on_default_sink());
        second.reset();
        ASSERT_TRUE(modules.set_default_sink(kThirdSink));
        ASSERT_TRUE(modules.move_application(kOwnApplication, kSink));
        EXPECT_FALSE(pulse_playout_on_default_sink());
    }

    TEST(SystemAudioCaptureLinux, CallEchoReferenceHearsTheExplicitOutputAcrossAecToggle) {
        PulseModules modules;
        if (!modules.ready())
            GTEST_SKIP() << "no PulseAudio server";
        ASSERT_NE(modules.load_null_sink(kSink), PA_INVALID_INDEX);
        ASSERT_NE(modules.load_null_sink(kThirdSink), PA_INVALID_INDEX);
        ASSERT_TRUE(modules.wait_for_sink(kSink));
        ASSERT_TRUE(modules.wait_for_sink(kThirdSink));
        ASSERT_TRUE(modules.set_default_sink(kSink));
        driscord::media::WebRtcRuntimeConfig config;
        config.microphone_gate = true;
        driscord::media::WebRtcRuntime runtime(config);
        auto& impl = driscord::media::detail::WebRtcRuntimeTestAccess::impl(runtime);
        ASSERT_TRUE(impl.echo_reference);
        runtime.set_chosen_devices("default", std::string("guid:") + kThirdSink);
        impl.session_opened();
        std::jthread tone([](std::stop_token stop) {
            std::atomic<bool> cancelled{false};
            std::stop_callback on_stop(stop, [&] { cancelled = true; });
            play_tone(kThirdApplication, kThirdSink, kThirdHz, kPlayTime, &cancelled);
        });
        driscord::media::detail::EchoReference::Snapshot snapshot;
        std::vector<float> samples(driscord::media::kFramesPer10ms * kChannels);
        const auto hears_tone = [&] {
            impl.echo_reference->read(snapshot);
            for (const auto& frame : snapshot.frames) {
                std::ranges::transform(frame, samples.begin(), [](int16_t sample) { return sample / 32768.0f; });
                if (power_at(samples, kThirdHz) > 1e-3)
                    return true;
            }
            return false;
        };
        EXPECT_TRUE(test_util::wait_until(hears_tone, std::chrono::seconds(5)));
        runtime.set_echo_cancellation(false);
        // Let the device owner process the stop before requesting a fresh capture.
        impl.audio_helper_thread->BlockingCall([] {});
        impl.echo_reference->read(snapshot);
        EXPECT_FALSE(snapshot.available);
        runtime.set_echo_cancellation(true);
        EXPECT_TRUE(test_util::wait_until(hears_tone, std::chrono::seconds(5)));
        impl.session_closed();
    }

    TEST(SystemAudioCaptureLinux, EchoReferenceFollowsDefaultOutputAndIncludesOwnPlayback) {
        PulseModules modules;
        if (!modules.ready()) {
            GTEST_SKIP() << "no PulseAudio server";
        }
        const auto first_module = modules.load_null_sink(kSink);
        const auto second_module = modules.load_null_sink(kThirdSink);
        ASSERT_NE(first_module, PA_INVALID_INDEX);
        ASSERT_NE(second_module, PA_INVALID_INDEX);
        ASSERT_TRUE(modules.wait_for_sink(kSink));
        ASSERT_TRUE(modules.wait_for_sink(kThirdSink));
        ASSERT_TRUE(modules.set_default_sink(kSink));

        const auto play = [](std::stop_token stop, const char* application, const char* sink, double hz) {
            std::atomic<bool> cancelled{false};
            std::stop_callback on_stop(stop, [&] { cancelled = true; });
            play_tone(application, sink, hz, kPlayTime, &cancelled);
        };
        std::jthread first_tone(play, kOwnApplication, kSink, kOwnHz);
        std::jthread second_tone(play, kThirdApplication, kThirdSink, kThirdHz);

        std::mutex mutex;
        std::condition_variable received;
        std::vector<float> samples;
        std::atomic<size_t> resets{0};
        auto capture = SystemAudioCapture::create();
        ASSERT_TRUE(capture->start(AudioCaptureScope::EchoReference,
                                   std::string(driscord::media::kDefaultAudioDeviceId),
                                   [&](std::span<const int16_t> frame) {
                                       if (frame.empty()) {
                                           ++resets;
                                           return;
                                       }
                                       std::scoped_lock lock(mutex);
                                       for (const auto sample : frame) {
                                           samples.push_back(static_cast<float>(sample) / 32768.0f);
                                       }
                                       received.notify_one();
                                   }));
        EXPECT_FALSE(capture->own_audio_excluded());
        const auto hear = [&](const char* phase, double wanted, double unwanted) {
            SCOPED_TRACE(::testing::Message() << phase << ", output tone " << wanted << ", resets " << resets.load());
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            std::vector<float> heard;
            bool enough = false;
            {
                std::unique_lock lock(mutex);
                samples.clear();
                enough = received.wait_for(lock, std::chrono::seconds(5), [&] {
                    return samples.size() >= static_cast<size_t>(kRate) * kChannels;
                });
                heard.swap(samples);
            }
            ASSERT_TRUE(enough) << "the output monitor did not deliver a second of audio";
            const auto wanted_power = power_at(heard, wanted);
            EXPECT_GT(wanted_power, 1e-3);
            EXPECT_LT(power_at(heard, unwanted), wanted_power / 1000.0);
        };
        hear("initial", kOwnHz, kThirdHz);
        const auto initial_resets = resets.load();
        EXPECT_EQ(initial_resets, 1u);
        for (int i = 0; i < 20; ++i) {
            ASSERT_TRUE(modules.set_default_sink(kSink));
        }
        hear("unchanged default", kOwnHz, kThirdHz);
        EXPECT_EQ(resets, initial_resets) << "unchanged default output reset the echo reference";

        ASSERT_TRUE(modules.set_default_sink(kThirdSink));
        // PulseAudio moves streams off the former default; keep the two fixture tones on separate sinks.
        ASSERT_TRUE(modules.move_application(kOwnApplication, kSink));
        hear("changed default", kThirdHz, kOwnHz);
        EXPECT_EQ(resets, initial_resets + 1);

        second_tone.request_stop();
        second_tone.join();
        modules.unload(second_module);
        ASSERT_TRUE(modules.set_default_sink(kSink));
        hear("removed default", kOwnHz, kThirdHz);
        EXPECT_GE(resets, initial_resets + 2) << "removing the default output did not follow the fallback";

        capture->stop();
        first_tone.request_stop();
        first_tone.join();
        modules.unload(first_module);
    }

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--play-tone") {
        const std::string_view application = argv[2];
        if (application == kOtherApplication)
            play_tone(kOtherApplication, kSink, kOtherHz, kPlayTime);
        else if (application == kThirdApplication)
            play_tone(kThirdApplication, kThirdSink, kThirdHz, kPlayTime);
        else
            return 1;
        return 0;
    }
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
