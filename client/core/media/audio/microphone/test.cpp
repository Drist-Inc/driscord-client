#include "media/audio/microphone/test.hpp"
#include "media/audio/devices/create_adm.hpp"
#include "media/audio/devices/selection.hpp"
#include "media/audio/microphone/echo_reference.hpp"
#include "media/audio/microphone/processor.hpp"
#include "media/media_config.hpp"

#include "api/audio/audio_view.h"
#include "api/audio/builtin_audio_processing_builder.h"
#include "audio/remix_resample.h"
#include "audio/utility/audio_frame_operations.h"
#include "modules/audio_processing/include/audio_frame_proxies.h"

#include "utils/log.hpp"

#include <algorithm>
#include <cstring>
#include <span>
#include <utility>

namespace {
    constexpr size_t kSlackFrames = driscord::media::kMonitorSlackFrames;
    using namespace driscord;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    bool valid_frame(size_t frames, size_t bytes_per_frame, size_t channels, uint32_t sample_rate_hz) {
        return channels >= 1 && channels <= 2 && bytes_per_frame == channels * sizeof(int16_t) &&
               sample_rate_hz >= driscord::media::kMinMonitorSampleRateHz &&
               frames == frames_per_10ms(static_cast<int>(sample_rate_hz)) &&
               frames * channels <= webrtc::AudioFrame::kMaxDataSizeSamples;
    }

    int capture_processing_rate(uint32_t sample_rate_hz) {
        const int wanted = std::min(static_cast<int>(sample_rate_hz), kSampleRateHz);
        for (const int rate : webrtc::AudioProcessing::kNativeSampleRatesHz) {
            if (rate >= wanted) {
                return rate;
            }
        }
        return webrtc::AudioProcessing::kMaxNativeSampleRateHz;
    }

    bool check(std::string_view step, int32_t result) {
        if (result != 0) {
            LOG_WARNING() << "Microphone test: " << step << " failed (rc=" << result << ")";
        }
        return result == 0;
    }
} // namespace

namespace driscord::media::detail {

    MicrophoneTestTransport::MicrophoneTestTransport(webrtc::scoped_refptr<webrtc::AudioProcessing> audio_processing,
                                                     size_t delay_frames,
                                                     std::shared_ptr<EchoReference> reference)
        : audio_processing_(std::move(audio_processing))
        , echo_reference_(std::move(reference))
        , delay_line_(delay_frames, kSlackFrames) {}

    int32_t MicrophoneTestTransport::RecordedDataIsAvailable(const void* samples,
                                                             size_t frames,
                                                             size_t bytes_per_frame,
                                                             size_t channels,
                                                             uint32_t sample_rate_hz,
                                                             uint32_t delay_ms,
                                                             int32_t,
                                                             uint32_t,
                                                             bool key_pressed,
                                                             uint32_t& new_mic_level) {
        new_mic_level = 0;
        if (!samples || !valid_frame(frames, bytes_per_frame, channels, sample_rate_hz)) {
            return -1;
        }
        const auto format = (std::uint64_t(sample_rate_hz) << 32) | channels;
        if (format != capture_format_.load(std::memory_order_relaxed) &&
            capture_format_.exchange(format, std::memory_order_relaxed) != format) {
            LOG_INFO() << "[audio-format] context=microphone-test direction=input stage=adm-callback rate="
                       << sample_rate_hz << " channels=" << channels << " bytes_per_frame=" << bytes_per_frame;
        }
        capture_frame_.SetSampleRateAndChannelSize(capture_processing_rate(sample_rate_hz));
        capture_frame_.num_channels_ = 1;
        webrtc::voe::RemixAndResample(
            webrtc::InterleavedView<const int16_t>(static_cast<const int16_t*>(samples), frames, channels),
            static_cast<int>(sample_rate_hz),
            &capture_resampler_,
            &capture_frame_);
        audio_processing_->set_stream_delay_ms(static_cast<int>(delay_ms));
        audio_processing_->set_stream_key_pressed(key_pressed);
        if (webrtc::ProcessAudioFrame(audio_processing_.get(), &capture_frame_) != webrtc::AudioProcessing::kNoError) {
            return -1;
        }
        processing_rate_hz_.store(capture_frame_.sample_rate_hz_);
        const std::span<const int16_t> processed(capture_frame_.data(),
                                                 capture_frame_.samples_per_channel_ * capture_frame_.num_channels_);
        bool pushed = false;
        {
            std::scoped_lock lock(delay_mutex_);
            pushed = delay_line_.push(processed);
        }
        if (!pushed) {
            if (!overflow_reported_.exchange(true)) {
                LOG_WARNING() << "Microphone test: a frame of " << processed.size()
                              << " samples does not fit its delay line";
            }
            return -1;
        }
        return 0;
    }

    int32_t MicrophoneTestTransport::NeedMorePlayData(size_t frames,
                                                      size_t bytes_per_frame,
                                                      size_t channels,
                                                      uint32_t sample_rate_hz,
                                                      void* samples,
                                                      size_t& samples_out,
                                                      int64_t* elapsed_time_ms,
                                                      int64_t* ntp_time_ms) {
        samples_out = 0;
        if (elapsed_time_ms) {
            *elapsed_time_ms = -1;
        }
        if (ntp_time_ms) {
            *ntp_time_ms = -1;
        }
        if (!samples || !valid_frame(frames, bytes_per_frame, channels, sample_rate_hz)) {
            return -1;
        }
        const auto format = (std::uint64_t(sample_rate_hz) << 32) | channels;
        if (format != playout_format_.load(std::memory_order_relaxed) &&
            playout_format_.exchange(format, std::memory_order_relaxed) != format) {
            LOG_INFO() << "[audio-format] context=microphone-test direction=output stage=adm-callback rate="
                       << sample_rate_hz << " channels=" << channels << " bytes_per_frame=" << bytes_per_frame;
        }
        size_t popped = 0;
        {
            std::scoped_lock lock(delay_mutex_);
            popped = delay_line_.pop([this](std::span<const int16_t> delayed) {
                std::ranges::copy(delayed, render_frame_.mutable_data(delayed.size(), 1).data().begin());
                render_frame_.sample_rate_hz_ = static_cast<int>(delayed.size() * 100);
            });
        }
        if (popped > 0) {
            (void) webrtc::AudioFrameOperations::ScaleWithSat(volume_.load(), &render_frame_);
        } else {
            render_frame_.SetSampleRateAndChannelSize(processing_rate_hz_.load());
            render_frame_.num_channels_ = 1;
            render_frame_.Mute();
        }
        (void) webrtc::ProcessReverseAudioFrame(audio_processing_.get(), &render_frame_);

        auto* const out = static_cast<int16_t*>(samples);
        render_resampler_.Resample(
            webrtc::MonoView<const int16_t>(render_frame_.data(), render_frame_.samples_per_channel_),
            webrtc::MonoView<int16_t>(out, frames));
        if (channels == 2) {
            for (size_t frame = frames; frame-- > 0;) {
                const int16_t sample = out[frame];
                out[2 * frame] = sample;
                out[2 * frame + 1] = sample;
            }
        }
        samples_out = frames * channels;
        return 0;
    }

    void MicrophoneTestTransport::PullRenderData(int bits_per_sample,
                                                 int,
                                                 size_t channels,
                                                 size_t frames,
                                                 void* samples,
                                                 int64_t* elapsed_time_ms,
                                                 int64_t* ntp_time_ms) {
        if (samples && bits_per_sample > 0) {
            std::memset(samples, 0, static_cast<size_t>(bits_per_sample / 8) * channels * frames);
        }
        if (elapsed_time_ms) {
            *elapsed_time_ms = -1;
        }
        if (ntp_time_ms) {
            *ntp_time_ms = -1;
        }
    }

    void MicrophoneTestTransport::set_volume(float volume) noexcept { volume_.store(clamp_gain(volume)); }

    void MicrophoneTestTransport::set_audio_processing(const AudioProcessingSettings& settings) {
        if (echo_reference_)
            echo_reference_->set_enabled(settings.echo_cancellation);
        audio_processing_->ApplyConfig(to_audio_processing_config(settings));
    }

    webrtc::AudioProcessing::Config MicrophoneTestTransport::audio_processing_config() const {
        return audio_processing_->GetConfig();
    }

    std::shared_ptr<MicrophoneTestTransport> make_microphone_test_transport(const webrtc::Environment& environment,
                                                                            std::shared_ptr<MicrophoneMonitor> monitor,
                                                                            const AudioProcessingSettings& settings,
                                                                            size_t delay_frames,
                                                                            std::shared_ptr<EchoReference> reference) {
        webrtc::BuiltinAudioProcessingBuilder builder(to_audio_processing_config(settings));
        if (reference) {
            reference->set_enabled(settings.echo_cancellation);
            builder.SetEchoControlFactory(make_echo_control_factory(reference, false));
        }
        auto audio_processing =
            builder.SetCapturePostProcessing(make_microphone_processor(std::move(monitor))).Build(environment);
        if (!audio_processing) {
            return nullptr;
        }
        return std::make_shared<MicrophoneTestTransport>(std::move(audio_processing),
                                                         delay_frames,
                                                         std::move(reference));
    }

    MicrophoneTestDevice::MicrophoneTestDevice(std::shared_ptr<MicrophoneTestTransport> transport,
                                               webrtc::scoped_refptr<webrtc::AudioDeviceModule> device)
        : transport_(std::move(transport))
        , device_(std::move(device)) {}

    std::unique_ptr<MicrophoneTestDevice> MicrophoneTestDevice::open(const webrtc::Environment& environment,
                                                                     webrtc::Thread& worker_thread,
                                                                     std::shared_ptr<MicrophoneTestTransport> transport,
                                                                     std::string_view recording_id,
                                                                     std::string_view playout_id) {
        if (!transport) {
            return nullptr;
        }
        auto device = guard_stream_starts(open_platform_audio_device(environment), &worker_thread);
        if (!device) {
            return nullptr;
        }
        std::unique_ptr<MicrophoneTestDevice> test(new MicrophoneTestDevice(std::move(transport), std::move(device)));
        if (!test->select(true, recording_id) || !test->select(false, playout_id)) {
            return nullptr;
        }
        auto& adm = *test->device_;
        if (!check("register", adm.RegisterAudioCallback(test->transport_.get())) ||
            !check("init recording", adm.InitRecording()) || !check("start recording", adm.StartRecording()) ||
            !check("init playout", adm.InitPlayout()) || !check("start playout", adm.StartPlayout())) {
            return nullptr;
        }
        return test;
    }

    MicrophoneTestDevice::~MicrophoneTestDevice() {
        (void) device_->StopRecording();
        (void) device_->StopPlayout();
        (void) device_->RegisterAudioCallback(nullptr);
        (void) device_->Terminate();
        device_ = nullptr;
    }

    std::optional<std::string> MicrophoneTestDevice::select(bool recording, std::string_view id) {
        auto applied = select_audio_device(*device_, recording, id);
        if (!recording && applied)
            output_id_ = *applied;
        return applied;
    }

    std::optional<std::string> MicrophoneTestDevice::echo_output() const {
        return echo_output_id(*device_, output_id_);
    }

    MicrophoneTestRig::MicrophoneTestRig(const webrtc::Environment& environment,
                                         webrtc::Thread& device_thread,
                                         std::shared_ptr<const MicrophoneMonitor> call_monitor,
                                         std::shared_ptr<EchoReference> reference)
        : environment_(environment)
        , device_thread_(device_thread)
        , call_monitor_(std::move(call_monitor))
        , echo_reference_(std::move(reference)) {}

    MicrophoneTestRig::~MicrophoneTestRig() { stop(); }

    bool
    MicrophoneTestRig::start(std::chrono::milliseconds delay, std::string_view input_id, std::string_view output_id) {
        const auto delay_frames =
            static_cast<size_t>(std::max<std::chrono::milliseconds::rep>(0, delay / kFrameDuration));
        return device_thread_.BlockingCall([this, delay_frames, input_id, output_id] {
            if (device_) {
                return true;
            }
            auto monitor = std::make_shared<MicrophoneMonitor>();
            monitor->copy_settings_from(*call_monitor_);
            AudioProcessingSettings processing;
            {
                std::scoped_lock lock(mutex_);
                processing = processing_;
            }
            auto transport =
                make_microphone_test_transport(environment_, monitor, processing, delay_frames, echo_reference_);
            auto device = MicrophoneTestDevice::open(environment_, device_thread_, transport, input_id, output_id);
            if (!device) {
                return false;
            }
            {
                std::scoped_lock lock(mutex_);
                monitor->copy_settings_from(*call_monitor_);
                transport->set_audio_processing(processing_);
                transport->set_volume(volume_);
                monitor_ = std::move(monitor);
                transport_ = std::move(transport);
            }
            device_ = std::move(device);
            return true;
        });
    }

    void MicrophoneTestRig::stop() {
        device_thread_.BlockingCall([this] {
            device_ = nullptr;
            std::scoped_lock lock(mutex_);
            monitor_ = nullptr;
            transport_ = nullptr;
        });
    }

    std::shared_ptr<MicrophoneMonitor> MicrophoneTestRig::monitor() const {
        std::scoped_lock lock(mutex_);
        return monitor_;
    }

    std::optional<std::string> MicrophoneTestRig::echo_output() const {
        return device_ ? device_->echo_output() : std::nullopt;
    }

    void MicrophoneTestRig::set_volume(float volume) {
        std::scoped_lock lock(mutex_);
        volume_ = volume;
        if (transport_) {
            transport_->set_volume(volume);
        }
    }

    void MicrophoneTestRig::set_processing(const AudioProcessingSettings& settings) {
        std::scoped_lock lock(mutex_);
        processing_ = settings;
        if (transport_) {
            transport_->set_audio_processing(settings);
        }
    }

    void MicrophoneTestRig::follow_device(bool recording, std::string_view id) {
        if (device_ && !device_->select(recording, id)) {
            LOG_WARNING() << "Microphone test did not follow the " << (recording ? "input" : "output") << " device";
        }
    }

} // namespace driscord::media::detail
