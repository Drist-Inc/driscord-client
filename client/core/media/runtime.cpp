#include "media/runtime.hpp"
#include "media/audio/devices/create_adm.hpp"
#include "media/audio/devices/selection.hpp"
#include "media/audio/devices/sysaudio_adm.hpp"
#include "media/audio/microphone/echo_reference.hpp"
#include "media/audio/microphone/processor.hpp"
#include "media/audio/microphone/test.hpp"
#include "media/audio/playback/notification_mixer.hpp"
#include "media/runtime_internal.hpp"
#include "media/video/codecs/codec_probe_cache.hpp"
#include "media/video/codecs/factory.hpp"
#include "soundboard.hpp"
#if !defined(__ANDROID__)
#include "media/video/codecs/ffmpeg_decoder.hpp"
#endif
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/codecs/nvenc_api.hpp"

#include "api/audio/builtin_audio_processing_builder.h"
#include "api/audio_codecs/audio_decoder_factory_template.h"
#include "api/audio_codecs/audio_encoder_factory_template.h"
#include "api/audio_codecs/opus/audio_decoder_opus.h"
#include "api/audio_codecs/opus/audio_encoder_opus.h"
#include "api/create_modular_peer_connection_factory.h"
#include "api/enable_media_with_defaults.h"
#include "api/environment/environment_factory.h"
#include "api/make_ref_counted.h"
#include "modules/audio_device/include/test_audio_device.h"
#include "rtc_base/buffer.h"
#include "rtc_base/logging.h"
#include "rtc_base/ssl_adapter.h"

#if defined(WEBRTC_WIN)
#include <objbase.h>
#endif

#include "utils/log.hpp"
#include "utils/metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace driscord::media {

    namespace {
        bool supports_system_echo_reference() {
#if defined(__ANDROID__)
            return false;
#elif defined(__APPLE__)
            if (__builtin_available(macOS 14.2, *))
                return true;
            return false;
#else
            return true;
#endif
        }

        std::atomic<int> g_active_webrtc_log_sinks{0};
        std::mutex g_webrtc_log_mutex;
        const webrtc::LogSink* g_primary_log_sink = nullptr;
        std::unique_ptr<webrtc::LogSink> g_fallback_log_sink;
        int g_fallback_log_sink_refs = 0;

        class ForwardingWebRtcLogSink final : public webrtc::LogSink {
        public:
            void OnLogMessage(const webrtc::LogLineRef& line) override {
                if (g_active_webrtc_log_sinks.load(std::memory_order_acquire) <= 0)
                    return;
                if (line.severity() < webrtc::LS_WARNING)
                    return;
                std::string_view message = line.DefaultLogLine();
                while (!message.empty() && message.back() == '\n') message.remove_suffix(1);
                if (line.severity() >= webrtc::LS_ERROR)
                    LOG_ERROR() << "[webrtc] " << message;
                else
                    LOG_WARNING() << "[webrtc] " << message;
            }
        };

        void add_fallback_webrtc_log_sink(webrtc::LogSink* sink) {
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
            webrtc::LogMessage::AddLogToStream(sink, webrtc::LS_WARNING);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
        }

        void remove_fallback_webrtc_log_sink(webrtc::LogSink* sink) {
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
            webrtc::LogMessage::RemoveLogToStream(sink);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
        }
    } // namespace

    WebRtcLogSink::WebRtcLogSink() {
        std::scoped_lock lock(g_webrtc_log_mutex);
        g_active_webrtc_log_sinks.fetch_add(1, std::memory_order_release);
        auto sink = std::make_unique<ForwardingWebRtcLogSink>();
        const webrtc::LogSink* sink_ptr = sink.get();
        webrtc::LoggingConfig config;
        config.set_min_severity(webrtc::LS_WARNING);
        config.set_debug_severity(webrtc::LS_NONE);
        config.set_log_to_stderr(false);
        config.AddSink(std::move(sink));
        if (webrtc::InitializeLogging(std::move(config))) {
            g_primary_log_sink = sink_ptr;
            return;
        }
        const auto active_sinks = webrtc::GetLoggingConfig().sinks();
        const bool primary_installed =
            g_primary_log_sink != nullptr &&
            std::ranges::any_of(active_sinks, [](const auto& s) { return s.get() == g_primary_log_sink; });
        if (!primary_installed) {
            if (g_fallback_log_sink_refs++ == 0) {
                g_fallback_log_sink = std::make_unique<ForwardingWebRtcLogSink>();
                add_fallback_webrtc_log_sink(g_fallback_log_sink.get());
            }
            uses_fallback_sink_ = true;
        }
    }

    WebRtcLogSink::~WebRtcLogSink() {
        std::scoped_lock lock(g_webrtc_log_mutex);
        if (uses_fallback_sink_ && --g_fallback_log_sink_refs == 0 && g_fallback_log_sink) {
            remove_fallback_webrtc_log_sink(g_fallback_log_sink.get());
            g_fallback_log_sink.reset();
        }
        g_active_webrtc_log_sinks.fetch_sub(1, std::memory_order_acq_rel);
    }

    class InjectedPcmSource final {
    public:
        explicit InjectedPcmSource(const InjectedAudioDeviceConfig& config)
            : sample_rate_hz_(config.sample_rate_hz)
            , channels_(config.channels)
            , samples_per_frame_(frames_per_10ms(config.sample_rate_hz) * config.channels)
            , max_buffered_frames_(config.max_buffered_frames) {}

        [[nodiscard]] int sample_rate_hz() const noexcept { return sample_rate_hz_; }
        [[nodiscard]] int channels() const noexcept { return static_cast<int>(channels_); }
        [[nodiscard]] size_t samples_per_frame() const noexcept { return samples_per_frame_; }

        [[nodiscard]] bool submit(std::span<const int16_t> samples) {
            if (samples.size() != samples_per_frame_) {
                return false;
            }
            std::scoped_lock lock(mutex_);
            if (frames_.size() >= max_buffered_frames_) {
                return false;
            }
            frames_.emplace_back(samples.begin(), samples.end());
            return true;
        }

        bool next_frame(std::vector<int16_t>& frame) {
            std::scoped_lock lock(mutex_);
            if (frames_.empty()) {
                return false;
            }
            frame = std::move(frames_.front());
            frames_.pop_front();
            return true;
        }

    private:
        const int sample_rate_hz_;
        const size_t channels_;
        const size_t samples_per_frame_;
        const size_t max_buffered_frames_;
        std::mutex mutex_;
        std::deque<std::vector<int16_t>> frames_;
    };

    namespace {
        bool is_supported_sample_rate(int sample_rate_hz) {
            switch (sample_rate_hz) {
                case 8'000:
                case 16'000:
                case 24'000:
                case 32'000:
                case 44'100:
                case 48'000:
                    return true;
                default:
                    return false;
            }
        }

        void validate(const InjectedAudioDeviceConfig& config) {
            if (!is_supported_sample_rate(config.sample_rate_hz)) {
                throw std::invalid_argument("unsupported injected audio sample rate");
            }
            if (config.channels == 0 || config.channels > 2) {
                throw std::invalid_argument("injected audio must have one or two channels");
            }
            if (config.max_buffered_frames == 0) {
                throw std::invalid_argument("injected audio queue must not be empty");
            }
            if (config.platform_playout && config.on_rendered_audio) {
                throw std::invalid_argument("injected audio plays through the platform device or a callback, not both");
            }
        }

        class QueuedPcmCapturer final : public webrtc::TestAudioDeviceModule::Capturer {
        public:
            explicit QueuedPcmCapturer(std::shared_ptr<InjectedPcmSource> source)
                : source_(std::move(source))
                , silence_(source_->samples_per_frame(), 0) {}

            int SamplingFrequency() const override { return source_->sample_rate_hz(); }
            int NumChannels() const override { return source_->channels(); }

            bool Capture(webrtc::BufferT<int16_t>* buffer) override {
                if (source_->next_frame(frame_)) {
                    buffer->SetData(frame_);
                } else {
                    buffer->SetData(silence_);
                }
                return true;
            }

        private:
            std::shared_ptr<InjectedPcmSource> source_;
            const std::vector<int16_t> silence_;
            std::vector<int16_t> frame_;
        };

        class CallbackPcmRenderer final : public webrtc::TestAudioDeviceModule::Renderer {
        public:
            explicit CallbackPcmRenderer(const InjectedAudioDeviceConfig& config)
                : sample_rate_hz_(config.sample_rate_hz)
                , channels_(static_cast<int>(config.channels))
                , callback_(config.on_rendered_audio) {}

            int SamplingFrequency() const override { return sample_rate_hz_; }
            int NumChannels() const override { return channels_; }

            bool Render(std::span<const int16_t> samples) override {
                if (callback_) {
                    callback_(samples, sample_rate_hz_, static_cast<size_t>(channels_));
                }
                return true;
            }

        private:
            const int sample_rate_hz_;
            const int channels_;
            const InjectedAudioDeviceConfig::RenderCallback callback_;
        };

        std::vector<webrtc::AudioCodecSpec> with_opus_stereo(std::vector<webrtc::AudioCodecSpec> specs) {
            for (auto& spec : specs) {
                if (spec.format.name == "opus") {
                    spec.format.parameters["stereo"] = "1";
                    spec.format.parameters["sprop-stereo"] = "1";
                }
            }
            return specs;
        }

        struct StereoOpusEncoder : webrtc::AudioEncoderOpus {
#ifdef DRISCORD_WEBRTC_OPUS_DRED
            static std::optional<Config> SdpToConfig(const webrtc::SdpAudioFormat& format) {
                const auto* packet_ms = std::getenv("DRISCORD_OPUS_PACKET_MS");
                const auto minimum = format.parameters.find("minptime");
                if (packet_ms && std::string_view(packet_ms) == "10" &&
                    (minimum == format.parameters.end() || minimum->second == "10")) {
                    auto experiment = format;
                    experiment.parameters["ptime"] = "10";
                    return webrtc::AudioEncoderOpus::SdpToConfig(experiment);
                }
                return webrtc::AudioEncoderOpus::SdpToConfig(format);
            }
#endif

            static void AppendSupportedEncoders(std::vector<webrtc::AudioCodecSpec>* specs) {
                webrtc::AudioEncoderOpus::AppendSupportedEncoders(specs);
                *specs = with_opus_stereo(std::move(*specs));
            }
        };
        struct StereoOpusDecoder : webrtc::AudioDecoderOpus {
            static void AppendSupportedDecoders(std::vector<webrtc::AudioCodecSpec>* specs) {
                webrtc::AudioDecoderOpus::AppendSupportedDecoders(specs);
                *specs = with_opus_stereo(std::move(*specs));
            }
        };

        class LiveKitFieldTrials final : public webrtc::FieldTrialsView {
        public:
            explicit LiveKitFieldTrials(webrtc::Environment defaults)
                : defaults_(std::move(defaults)) {
                const auto* adaptive = std::getenv("DRISCORD_EXPERIMENTAL_ADAPTIVE_RED");
                adaptive_red_ = adaptive && std::string_view(adaptive) == "1";
#ifdef DRISCORD_WEBRTC_OPUS_DRED
                const auto* dred = std::getenv("DRISCORD_OPUS_DRED");
                opus_dred_ = !dred || std::string_view(dred) != "0";
                LOG_INFO() << "LiveKit Opus DRED enabled=" << opus_dred_;
#endif
            }

            std::string Lookup(absl::string_view key) const override {
                if (key == "WebRTC-LegacySimulcastLayerLimit") {
                    return "Disabled";
                }
                if (key == "WebRTC-MutedStateKillSwitch") {
                    return "Enabled";
                }
                if (key == "WebRTC-SdpBundlePayloadTypeCollisionCheck") {
                    // LiveKit uses one Opus payload type for voice and stereo screen audio,
                    // with distinct DTX/bitrate fmtp. Keep WebRTC's compatibility path;
                    // rewriting those parameters would change per-track audio settings.
                    return "Disabled";
                }
                if (key == "WebRTC-Audio-Red-For-Opus") {
                    return "Enabled-2";
                }
                if (key == "WebRTC-Audio-StereoFullRed") {
                    return adaptive_red_ ? "Enabled-Adaptive" : "Enabled";
                }
#ifdef DRISCORD_WEBRTC_OPUS_DRED
                if (key == "WebRTC-Audio-OpusDred") {
                    return opus_dred_ ? "Enabled" : "Disabled";
                }
#endif
                if (key == "WebRTC-Bwe-LossBasedBweV2") {
                    return "InstantUpperBoundLossOffset:0.1,InherentLossUpperBoundOffset:0.1,"
                           "InstantUpperBoundBwBalance:1000kbps,InherentLossUpperBoundBwBalance:1000kbps";
                }
                if (key == "WebRTC-LowLatencyScreenPacing") {
                    return "Enabled";
                }
                if (key == "WebRTC-FrameDropper") {
                    return "Disabled";
                }
                return defaults_.field_trials().Lookup(key);
            }

            std::unique_ptr<webrtc::FieldTrialsView> CreateCopy() const override {
                return std::make_unique<LiveKitFieldTrials>(*this);
            }

        private:
            const webrtc::Environment defaults_;
            bool adaptive_red_ = false;
#ifdef DRISCORD_WEBRTC_OPUS_DRED
            bool opus_dred_ = false;
#endif
        };

        std::unique_ptr<webrtc::Thread> make_thread(const char* name, bool with_socket_server) {
            auto thread = with_socket_server ? webrtc::Thread::CreateWithSocketServer() : webrtc::Thread::Create();
            if (!thread || !thread->SetName(name, nullptr) || !thread->Start()) {
                throw std::runtime_error(std::string("Failed to start WebRTC thread: ") + name);
            }
            return thread;
        }

    } // namespace

    webrtc::Environment detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting audio_routing) {
        const auto defaults = webrtc::CreateEnvironment();
        if (audio_routing != WebRtcRuntimeConfig::AudioRouting::Tracks) {
            return defaults;
        }
        webrtc::EnvironmentFactory factory(defaults);
        factory.Set(std::make_unique<LiveKitFieldTrials>(defaults));
        return factory.Create();
    }

#if defined(WEBRTC_WIN)
    namespace detail {
        class ScopedComMta final {
        public:
            ScopedComMta() noexcept
                : hr_(::CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
            ~ScopedComMta() {
                if (SUCCEEDED(hr_))
                    ::CoUninitialize();
            }
            ScopedComMta(const ScopedComMta&) = delete;
            ScopedComMta& operator=(const ScopedComMta&) = delete;

            [[nodiscard]] bool succeeded() const noexcept { return SUCCEEDED(hr_); }

        private:
            HRESULT hr_;
        };
    } // namespace detail
#endif

    WebRtcRuntime::Impl::Impl(const WebRtcRuntimeConfig& config)
        : audio_helper_thread(make_thread("driscord-audio-helper", false))
        , env(detail::make_runtime_environment(config.audio_routing))
        , audio_routing(config.audio_routing)
        , stereo_opus(config.stereo_opus)
        , microphone_gate(config.microphone_gate)
        , create_video_encoder_factory(config.create_video_encoder_factory)
        , playback(std::make_shared<detail::PlaybackSelection>())
        , preferred_receive_codec(config.preferred_receive_codec) {
        try {
            notifications = std::make_shared<NotificationPlayer>();
            if (microphone_gate) {
                microphone_monitor = std::make_shared<MicrophoneMonitor>();
                if (config.injected_audio_device || supports_system_echo_reference())
                    echo_reference = std::make_shared<detail::EchoReference>();
                if (!config.injected_audio_device) {
                    // The rig stores restored settings without opening its device until start().
                    microphone_test = std::make_unique<detail::MicrophoneTestRig>(env,
                                                                                  *audio_helper_thread,
                                                                                  microphone_monitor,
                                                                                  echo_reference);
                }
            }
            if (audio_routing == WebRtcRuntimeConfig::AudioRouting::Tracks) {
                microphone_source = webrtc::make_ref_counted<detail::AudioTrackSource>();
                system_source = webrtc::make_ref_counted<detail::AudioTrackSource>();
            }
#if defined(__ANDROID__)
            hardware_video =
                std::make_shared<detail::HardwareEncoding>(detail::NvencLoader{}, detail::builtin_offers_h264());
#else
            hardware_video = std::make_shared<detail::HardwareEncoding>([] { return detail::load_nvenc_api(); },
                                                                        detail::builtin_offers_h264(),
                                                                        detail::hardware_decode_support,
                                                                        std::make_shared<detail::CodecProbeCache>());
#endif
            hardware_video->set_encoder(std::move(config.video_encoder));
            if (!config.injected_audio_device)
                return;

            const auto& injected = *config.injected_audio_device;
            validate(injected);
            injected_pcm_source = std::make_shared<InjectedPcmSource>(injected);
            audio = RuntimeAudio::Injected;
            const bool ready = audio_helper_thread->BlockingCall([this, &injected] {
#if defined(WEBRTC_WIN)
                helper_com_initializer = std::make_unique<detail::ScopedComMta>();
                if (!helper_com_initializer->succeeded())
                    return false;
#endif
                if (injected.platform_playout) {
                    audio_device = with_platform_playout(env);
                    if (audio_device) {
                        audio = RuntimeAudio::InjectedPlatformPlayout;
                    } else {
                        LOG_WARNING() << "Injected audio has no platform output device; "
                                         "what it plays goes nowhere";
                        audio = RuntimeAudio::InjectedNoPlayout;
                    }
                }
                if (!audio_device) {
                    auto renderer =
                        injected.on_rendered_audio
                            ? std::unique_ptr<webrtc::TestAudioDeviceModule::Renderer>(
                                  std::make_unique<CallbackPcmRenderer>(injected))
                            : webrtc::TestAudioDeviceModule::CreateDiscardRenderer(injected.sample_rate_hz,
                                                                                   static_cast<int>(injected.channels));
                    audio_device =
                        webrtc::TestAudioDeviceModule::Create(env,
                                                              std::make_unique<QueuedPcmCapturer>(injected_pcm_source),
                                                              std::move(renderer));
                    if (audio_device && !audio_device->Initialized())
                        (void) audio_device->Init();
                }
                return audio_device && ensure_audio_device(*this);
            });
            if (!ready)
                throw std::runtime_error("Google WebRTC injected audio device creation failed");
            if (audio == RuntimeAudio::InjectedPlatformPlayout && !set_audio_device(false, kDefaultAudioDeviceId)) {
                LOG_WARNING() << "Injected audio could not select the default output";
            }
        } catch (...) {
            release_audio();
            audio_helper_thread->Stop();
            throw;
        }
    }

    // Only the audio helper creates or replaces the device. Publish it to the factory via BlockingCall.
    bool WebRtcRuntime::ensure_audio_device(Impl& impl) {
        if (impl.notification_playout)
            return true;
        if (impl.audio == RuntimeAudio::Silent)
            return false;
        if (!impl.audio_device) {
#if defined(WEBRTC_WIN)
            impl.helper_com_initializer = std::make_unique<detail::ScopedComMta>();
            if (!impl.helper_com_initializer->succeeded()) {
                LOG_ERROR() << "Google WebRTC audio helper COM MTA initialization failed";
                impl.audio = RuntimeAudio::Silent;
                return false;
            }
#endif
            impl.audio_device = detail::guard_stream_starts(detail::open_platform_audio_device(impl.env),
                                                            impl.audio_helper_thread.get());
            if (!impl.audio_device) {
                impl.audio = RuntimeAudio::Silent;
#if defined(__ANDROID__)
                LOG_ERROR() << "Android audio device initialization failed";
                return false;
#else
                LOG_WARNING() << "Falling back to the silent dummy audio device - "
                                 "sessions still connect, but nothing is captured "
                                 "or played out";
                impl.audio_device = detail::make_dummy_audio_device();
                if (!impl.audio_device) {
                    LOG_ERROR() << "Google WebRTC dummy audio device creation failed";
                    return false;
                }
                if (!impl.audio_device->Initialized())
                    (void) impl.audio_device->Init();
#endif
            }
        }
        impl.notification_playout = std::make_unique<detail::NotificationPlayout>(impl.audio_device,
                                                                                  impl.audio_helper_thread.get(),
                                                                                  impl.notifications);
        impl.audio_device = impl.notification_playout->device();
        return true;
    }

    void WebRtcRuntime::Impl::ensure_peer_connection_factory() {
        if (factory_ready_.load(std::memory_order_acquire))
            return;
        const bool audio_ready = audio_helper_thread->BlockingCall([this] { return ensure_audio_device(*this); });
        std::scoped_lock lock(factory_mutex_);
        if (factory_ready_.load(std::memory_order_relaxed))
            return;

        if (!ssl_initialized_) {
            if (!webrtc::InitializeSSL())
                throw std::runtime_error("Google WebRTC SSL initialization failed");
            ssl_initialized_ = true;
        }
        if (!network_thread) {
            network_thread = make_thread("driscord-webrtc-network", true);
#if defined(WEBRTC_WIN)
            network_thread->BlockingCall([this] {
                com_initializer = std::make_unique<detail::ScopedComMta>();
                if (!com_initializer->succeeded())
                    LOG_ERROR() << "Google WebRTC network COM MTA initialization failed";
            });
#endif
        }
        if (!signaling_thread) {
            signaling_thread = make_thread("driscord-webrtc-signaling", false);
        }

        webrtc::PeerConnectionFactoryDependencies dependencies;
        dependencies.network_thread = network_thread.get();
        dependencies.signaling_thread = signaling_thread.get();
        dependencies.socket_factory = network_thread->socketserver();
        dependencies.env = env;
        dependencies.audio_mixer = detail::notification_mixer(notifications, playback);
        // LiveKit needs a usable factory even when platform audio initialization failed.
        dependencies.adm = audio_ready ? detail::bind_audio_device_to_thread(audio_device, audio_helper_thread.get())
                                       : detail::make_dummy_audio_device();
        if (microphone_gate) {
            auto builder = std::make_unique<webrtc::BuiltinAudioProcessingBuilder>();
            if (echo_reference) {
                webrtc::AudioProcessing::Config processing;
                processing.pipeline.maximum_internal_processing_rate = kSampleRateHz;
                builder->SetConfig(processing);
                builder->SetEchoControlFactory(detail::make_echo_control_factory(echo_reference, true));
            }
            builder->SetCapturePostProcessing(detail::make_microphone_processor(microphone_monitor));
            dependencies.audio_processing_builder = std::move(builder);
        }
        if (stereo_opus || audio_routing == WebRtcRuntimeConfig::AudioRouting::Tracks) {
            dependencies.audio_encoder_factory = webrtc::CreateAudioEncoderFactory<StereoOpusEncoder>();
            dependencies.audio_decoder_factory = webrtc::CreateAudioDecoderFactory<StereoOpusDecoder>();
        }
        if (audio_routing == WebRtcRuntimeConfig::AudioRouting::Tracks) {
            dependencies.audio_frame_processor = detail::route_microphone(microphone_source);
        }
        dependencies.video_encoder_factory = create_video_encoder_factory
                                                 ? create_video_encoder_factory()
                                                 : detail::create_video_encoder_factory(hardware_video);
        dependencies.video_decoder_factory = detail::create_video_decoder_factory(hardware_video);
        webrtc::EnableMediaWithDefaults(dependencies);

        factory = webrtc::CreateModularPeerConnectionFactory(std::move(dependencies));
        if (!factory) {
            throw std::runtime_error("Google WebRTC PeerConnectionFactory creation failed");
        }
        factory_ready_.store(true, std::memory_order_release);
    }

    webrtc::scoped_refptr<webrtc::AudioDeviceModule>
    WebRtcRuntime::Impl::with_platform_playout(const webrtc::Environment& env) {
        auto platform = detail::guard_stream_starts(detail::open_platform_audio_device(env), audio_helper_thread.get());
        if (!platform) {
            return nullptr;
        }
        auto capture = webrtc::TestAudioDeviceModule::Create(env,
                                                             std::make_unique<QueuedPcmCapturer>(injected_pcm_source),
                                                             nullptr);
        if (!capture) {
            return nullptr;
        }
        return detail::with_injected_capture(std::move(platform), std::move(capture));
    }

    bool WebRtcRuntime::Impl::submit_recorded_audio_10ms(std::span<const int16_t> samples) {
        return injected_pcm_source && injected_pcm_source->submit(samples);
    }

    bool WebRtcRuntime::Impl::degraded() const {
        switch (audio) {
            case RuntimeAudio::Platform:
            case RuntimeAudio::Injected:
            case RuntimeAudio::InjectedPlatformPlayout:
                return false;
            case RuntimeAudio::Silent:
            case RuntimeAudio::InjectedNoPlayout:
                return true;
        }
        LOG_ERROR() << "WebRTC runtime: unknown audio " << static_cast<int>(audio);
        return true;
    }

    bool WebRtcRuntime::Impl::lists_devices(bool recording) const {
        switch (audio) {
            case RuntimeAudio::Platform:
                return true;
            case RuntimeAudio::InjectedPlatformPlayout:
                return !recording;
            case RuntimeAudio::Silent:
            case RuntimeAudio::Injected:
            case RuntimeAudio::InjectedNoPlayout:
                return false;
        }
        LOG_ERROR() << "WebRTC runtime: unknown audio " << static_cast<int>(audio);
        return false;
    }

    std::vector<AudioDeviceInfo> WebRtcRuntime::Impl::audio_devices(bool recording) const {
        if (!lists_devices(recording)) {
            return {};
        }
        return audio_helper_thread->BlockingCall(
            [this, recording] { return detail::list_audio_devices(*audio_device, recording); });
    }

    std::optional<std::string> WebRtcRuntime::Impl::set_audio_device(bool recording, std::string_view id) {
        if (injected_pcm_source && !lists_devices(recording))
            return std::nullopt;
        return audio_helper_thread->BlockingCall([this, recording, id]() -> std::optional<std::string> {
            if (!ensure_audio_device(*this) || !lists_devices(recording))
                return std::nullopt;
            LOG_INFO() << "[audio-context] context=device-choice direction=" << (recording ? "input" : "output")
                       << " desired=\"" << id << "\" sessions=" << sessions_.load()
                       << " mic_test=" << bool(microphone_test_monitor());
            auto applied = select(recording, id);
            LOG_INFO() << "[audio-context] context=device-choice direction=" << (recording ? "input" : "output")
                       << " desired=\"" << id << "\" applied=\"" << applied.value_or("<failed>") << "\"";
            if (!applied) {
                return applied;
            }
            (recording ? chosen_input : chosen_output) = *applied;
            if (!recording) {
                update_echo_reference(true);
            }
            return applied;
        });
    }

    void WebRtcRuntime::Impl::open_chosen_devices() {
        audio_helper_thread->BlockingCall([this] {
            if (!ensure_audio_device(*this))
                return;
            const auto input = select(true, chosen_input);
            // A ringing call can already own the current PulseAudio sink. Reselecting it stops the stream.
            const bool reuse = chosen_output == kDefaultAudioDeviceId && active_output == chosen_output &&
                               notification_playout && notification_playout->holding_default_output();
            const auto output = reuse ? std::optional(active_output) : select(false, chosen_output);
            LOG_INFO() << "[audio-context] context=main-call event=open-chosen desired_input=\"" << chosen_input
                       << "\" applied_input=\"" << input.value_or("<failed>") << "\" desired_output=\"" << chosen_output
                       << "\" applied_output=\"" << output.value_or("<failed>") << "\" reused_output=" << reuse;
            update_echo_reference(true);
        });
    }

    std::optional<std::string> WebRtcRuntime::Impl::select(bool recording, std::string_view id) {
        if (!lists_devices(recording) || !notification_playout) {
            return std::nullopt;
        }
        auto applied = notification_playout->select_device(recording, id);
        if (applied && !recording)
            active_output = *applied;
        if (applied && microphone_test) {
            microphone_test->follow_device(recording, *applied);
        }
        return applied;
    }

    std::shared_ptr<MicrophoneMonitor> WebRtcRuntime::Impl::microphone_test_monitor() const {
        return microphone_test ? microphone_test->monitor() : nullptr;
    }

    void WebRtcRuntime::Impl::release_audio() {
        LOG_INFO() << "[audio-context] context=runtime event=release-audio sessions=" << sessions_.load();
        // Drain queued first-use tasks before releasing the factory and its bound device.
        audio_helper_thread->BlockingCall([this] {
            echo_capture = nullptr;
            microphone_test = nullptr;
        });
        factory = nullptr;
        factory_ready_.store(false, std::memory_order_release);
        audio_helper_thread->BlockingCall([this] {
            notification_playout = nullptr;
            audio_device = nullptr;
#if defined(WEBRTC_WIN)
            helper_com_initializer.reset();
#endif
        });
#if defined(WEBRTC_WIN)
        if (network_thread)
            network_thread->BlockingCall([this] { com_initializer.reset(); });
#endif
    }

    WebRtcRuntime::Impl::~Impl() {
        release_audio();
        if (signaling_thread)
            signaling_thread->Stop();
        if (network_thread)
            network_thread->Stop();
        audio_helper_thread->Stop();
        if (ssl_initialized_)
            webrtc::CleanupSSL();
    }

    WebRtcRuntime::WebRtcRuntime()
        : WebRtcRuntime(WebRtcRuntimeConfig{}) {}

    WebRtcRuntime::WebRtcRuntime(WebRtcRuntimeConfig config)
        : impl_(std::make_shared<Impl>(config)) {}

    WebRtcRuntime::~WebRtcRuntime() = default;

    bool WebRtcRuntime::audio_device_initialized() const {
        return impl_->audio_helper_thread->BlockingCall([this] { return impl_->audio_device != nullptr; });
    }

    bool WebRtcRuntime::audio_device_degraded() const noexcept {
        if (impl_->injected_pcm_source)
            return impl_->degraded();
        return impl_->audio_helper_thread->BlockingCall(
            [this] { return !ensure_audio_device(*impl_) || impl_->degraded(); });
    }

    bool WebRtcRuntime::submit_recorded_audio_10ms(std::span<const int16_t> interleaved_samples) {
        return impl_->submit_recorded_audio_10ms(interleaved_samples);
    }

    void WebRtcRuntime::submit_system_audio_10ms(std::span<const int16_t> interleaved_samples) {
        if (impl_->system_source && interleaved_samples.size() == kFramesPer10ms * kSystemAudioChannels) {
            impl_->system_source->deliver(interleaved_samples.data(),
                                          kSampleRateHz,
                                          kSystemAudioChannels,
                                          kFramesPer10ms);
        }
    }

    bool WebRtcRuntime::submit_echo_reference_10ms(std::span<const int16_t> samples) {
        return impl_->injected_pcm_source && impl_->echo_reference && impl_->echo_reference->submit(samples);
    }

    std::vector<AudioDeviceInfo> WebRtcRuntime::recording_devices() const {
        if (impl_->injected_pcm_source)
            return impl_->audio_devices(true);
        return impl_->audio_helper_thread->BlockingCall([this] {
            return ensure_audio_device(*impl_) ? impl_->audio_devices(true) : std::vector<AudioDeviceInfo>{};
        });
    }

    std::vector<AudioDeviceInfo> WebRtcRuntime::playout_devices() const {
        if (impl_->injected_pcm_source)
            return impl_->audio_devices(false);
        return impl_->audio_helper_thread->BlockingCall([this] {
            return ensure_audio_device(*impl_) ? impl_->audio_devices(false) : std::vector<AudioDeviceInfo>{};
        });
    }

    std::optional<std::string> WebRtcRuntime::set_recording_device(std::string_view id) {
        return impl_->set_audio_device(true, id);
    }

    std::optional<std::string> WebRtcRuntime::set_playout_device(std::string_view id) {
        return impl_->set_audio_device(false, id);
    }

    void WebRtcRuntime::set_input_sensitivity(std::optional<float> threshold_dbfs) {
        impl_->update_monitors([threshold_dbfs](MicrophoneMonitor& monitor) { monitor.set_threshold(threshold_dbfs); });
    }

    float WebRtcRuntime::input_level_dbfs() const noexcept {
        return impl_->microphone_monitor ? impl_->microphone_monitor->level_dbfs() : kSilenceDbfs;
    }

    void WebRtcRuntime::set_rnnoise(bool enabled) {
        set_noise_suppression(enabled ? NoiseSuppression::Rnnoise : NoiseSuppression::Off);
    }

    void WebRtcRuntime::set_noise_suppression(NoiseSuppression mode) {
        impl_->update_monitors([mode](MicrophoneMonitor& monitor) { monitor.set_noise_suppression(mode); });
    }

    void WebRtcRuntime::set_rnnoise_threshold(float percent) {
        impl_->update_monitors([percent](MicrophoneMonitor& monitor) { monitor.set_rnnoise_threshold(percent); });
    }

    void WebRtcRuntime::set_echo_cancellation(bool enabled) { impl_->set_echo_cancellation(enabled); }

    void WebRtcRuntime::Impl::set_echo_cancellation(bool enabled) {
        if (echo_reference && echo_reference->set_enabled(enabled))
            audio_helper_thread->PostTask([this] { update_echo_reference(); });
    }

    void WebRtcRuntime::refresh_echo_reference() {
        impl_->audio_helper_thread->PostTask([impl = impl_.get()] {
            if (impl->echo_capture)
                impl->echo_capture->refresh(impl->echo_output());
            else
                impl->update_echo_reference();
        });
    }

    std::optional<std::string> WebRtcRuntime::Impl::echo_output() const {
        if (!echo_reference || !echo_reference->enabled() || audio != RuntimeAudio::Platform || !audio_device)
            return std::nullopt;
        if (sessions_open())
            return detail::echo_output_id(*audio_device, active_output);
        return microphone_test ? microphone_test->echo_output() : std::nullopt;
    }

    void WebRtcRuntime::Impl::update_echo_reference(bool reopen) {
        auto output = echo_output();
        if (!echo_capture) {
            if (!output)
                return;
#if defined(__APPLE__)
            constexpr bool follows_output_changes = true;
#else
            constexpr bool follows_output_changes = false;
#endif
            echo_capture = std::make_unique<detail::EchoReferenceCapture>(echo_reference, follows_output_changes);
        }
        echo_capture->update(std::move(output), reopen);
    }

    void WebRtcRuntime::set_input_gain(float gain) {
        impl_->update_monitors([gain](MicrophoneMonitor& monitor) { monitor.set_input_gain(gain); });
    }

    bool WebRtcRuntime::input_gate_open() const noexcept {
        return impl_->microphone_monitor && impl_->microphone_monitor->open();
    }

    void WebRtcRuntime::set_chosen_devices(std::string input, std::string output) {
        impl_->audio_helper_thread->PostTask(
            [impl = impl_.get(), input = std::move(input), output = std::move(output)] {
                LOG_INFO() << "[audio-context] context=settings-restored desired_input=\"" << input
                           << "\" desired_output=\"" << output << "\" hardware_applied=0";
                impl->chosen_input = input;
                impl->chosen_output = output;
            });
    }

    void WebRtcRuntime::Impl::session_opened() {
        const auto before = sessions_.fetch_add(1);
        LOG_INFO() << "[audio-context] context=main-call event=session-open sessions_before=" << before
                   << " sessions_after=" << (before + 1);
        if (before == 0) {
            hardware_video->new_call();
            open_chosen_devices();
        }
    }

    void WebRtcRuntime::Impl::session_closed() {
        const auto before = sessions_.fetch_sub(1);
        LOG_INFO() << "[audio-context] context=main-call event=session-close sessions_before=" << before
                   << " sessions_after=" << (before - 1);
        if (before == 1) {
            audio_helper_thread->PostTask([this] { update_echo_reference(); });
            hardware_video->release_idle();
        }
    }

    bool WebRtcRuntime::Impl::sessions_open() const noexcept { return sessions_.load() > 0; }

    bool WebRtcRuntime::sessions_open() const noexcept { return impl_->sessions_open(); }

    bool WebRtcRuntime::Impl::retry_hardware_encoding() { return hardware_video->retry(utils::MetricsClock::now()); }

    std::string WebRtcRuntime::video_encoder() const { return impl_->hardware_video->encoder(); }

    void WebRtcRuntime::set_video_encoder(std::string id) { impl_->hardware_video->set_encoder(std::move(id)); }

    void WebRtcRuntime::set_render_adapter(int64_t luid) { impl_->hardware_video->set_render_adapter(luid); }

    void WebRtcRuntime::release_idle_hardware() { impl_->hardware_video->release_idle(); }

    void WebRtcRuntime::list_video_encoders(std::function<void(std::vector<VideoEncoderInfo>)> done) {
        impl_->hardware_video->list_encoders(std::move(done));
    }

    bool WebRtcRuntime::screen_h264_available() const { return impl_->hardware_video->supports_h264(); }

    VideoCodec WebRtcRuntime::screen_codec() const { return impl_->hardware_video->screen_codec(); }

    bool WebRtcRuntime::play_notification(NotificationSound sound, float volume) {
        if (!std::isfinite(volume) || volume <= 0)
            return false;
        impl_->audio_helper_thread->PostTask([impl = impl_.get(), sound, volume] {
            if (!ensure_audio_device(*impl))
                return;
            const auto duration = impl->notifications->play(sound, volume);
            impl->notification_playout->play(duration, impl->chosen_output);
        });
        return true;
    }

    void WebRtcRuntime::ring(float volume, std::chrono::milliseconds duration, Ringtone tone) {
        impl_->audio_helper_thread->PostTask([impl = impl_.get(), volume, duration, tone] {
            const auto bounded = impl->notifications->ring(volume, duration, tone);
            if (bounded.count() <= 0)
                return;
            if (ensure_audio_device(*impl))
                impl->notification_playout->play(bounded, impl->chosen_output);
            else
                impl->notifications->stop_ringing();
        });
    }

    void WebRtcRuntime::stop_ringing() {
        impl_->audio_helper_thread->PostTask([impl = impl_.get()] { impl->notifications->stop_ringing(); });
    }

    void WebRtcRuntime::play_soundboard(std::vector<int16_t> samples, float volume) {
        if (samples.empty() || samples.size() > soundboard::kMaxSamples || !std::isfinite(volume) || volume <= 0)
            return;
        impl_->audio_helper_thread->PostTask([impl = impl_.get(), samples = std::move(samples), volume]() mutable {
            const auto duration = std::chrono::milliseconds((samples.size() * 1000 + soundboard::kSampleRate - 1) /
                                                            soundboard::kSampleRate);
            if (!ensure_audio_device(*impl))
                return;
            impl->notifications->play_soundboard(std::move(samples), volume);
            impl->notification_playout->play(duration, impl->chosen_output);
        });
    }

    void WebRtcRuntime::set_soundboard_volume(float volume) {
        impl_->audio_helper_thread->PostTask(
            [impl = impl_.get(), volume] { impl->notifications->set_soundboard_volume(volume); });
    }

    void WebRtcRuntime::stop_soundboard() {
        impl_->audio_helper_thread->PostTask([impl = impl_.get()] { impl->notifications->stop_soundboard(); });
    }

    bool WebRtcRuntime::start_microphone_test(std::chrono::milliseconds delay) {
        if (!impl_->microphone_test) {
            return false;
        }
        return impl_->audio_helper_thread->BlockingCall([impl = impl_.get(), delay] {
            if (!ensure_audio_device(*impl) || impl->audio != RuntimeAudio::Platform)
                return false;
            const bool started = impl->microphone_test->start(delay, impl->chosen_input, impl->chosen_output);
            impl->update_echo_reference();
            return started;
        });
    }

    void WebRtcRuntime::stop_microphone_test() {
        if (impl_->microphone_test) {
            impl_->microphone_test->stop();
            impl_->audio_helper_thread->PostTask([impl = impl_.get()] { impl->update_echo_reference(); });
        }
    }

    bool WebRtcRuntime::microphone_test_active() const { return impl_->microphone_test_monitor() != nullptr; }

    float WebRtcRuntime::microphone_test_level_dbfs() const {
        const auto monitor = impl_->microphone_test_monitor();
        return monitor ? monitor->level_dbfs() : kSilenceDbfs;
    }

    bool WebRtcRuntime::microphone_test_gate_open() const {
        const auto monitor = impl_->microphone_test_monitor();
        return monitor && monitor->open();
    }

    void WebRtcRuntime::set_microphone_test_volume(float volume) {
        if (impl_->microphone_test) {
            impl_->microphone_test->set_volume(volume);
        }
    }

    void WebRtcRuntime::set_microphone_test_processing(const AudioProcessingSettings& settings) {
        if (impl_->microphone_test) {
            impl_->microphone_test->set_processing(settings);
        }
    }

} // namespace driscord::media
