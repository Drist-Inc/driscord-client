#include "media/audio/microphone/echo_reference.hpp"
#include "media/audio/system/capture.hpp"

#include "modules/audio_processing/aec3/echo_canceller3.h"
#include "modules/audio_processing/audio_buffer.h"
#include "utils/log.hpp"

#include <algorithm>
#include <cassert>
#include <optional>
#include <sysaudio/primed_ring.hpp>
#include <utility>

namespace driscord::media::detail {

    EchoReference::Snapshot::Snapshot() { frames.reserve(kEchoReferenceFrames); }

    bool EchoReference::submit(std::span<const int16_t> samples, Clock::time_point now) {
        if (samples.size() != std::tuple_size_v<Frame> || !enabled())
            return false;
        std::scoped_lock lock(mutex_);
        auto& frame = frames_[serial_++ % frames_.size()];
        frame.at = now;
        std::ranges::copy(samples, frame.samples.begin());
        used_ = std::min(used_ + 1, frames_.size());
        return true;
    }

    void EchoReference::read(Snapshot& snapshot, Clock::time_point now) const {
        snapshot.frames.clear();
        std::scoped_lock lock(mutex_);
        snapshot.available =
            enabled() && used_ && now - frames_[(serial_ - 1) % frames_.size()].at <= kEchoReferenceStale;
        snapshot.muted = muted_;
        snapshot.epoch = epoch_;
        snapshot.capture_epoch = capture_epoch_;

        // The call and microphone test consume the same history at independent rates.
        const auto first = std::max(snapshot.cursor, serial_ - used_);
        snapshot.cursor = serial_;
        if (!snapshot.available)
            return;
        for (auto i = first; i < serial_; ++i) {
            const auto& frame = frames_[i % frames_.size()];
            if (now - frame.at <= kEchoReferenceStale)
                snapshot.frames.push_back(frame.samples);
        }
    }

    void EchoReference::reset() {
        std::scoped_lock lock(mutex_);
        used_ = 0;
        ++epoch_;
    }

    bool EchoReference::set_enabled(bool enabled_value) {
        if (enabled_.exchange(enabled_value) == enabled_value)
            return false;
        reset();
        return true;
    }

    bool EchoReference::enabled() const { return enabled_.load(std::memory_order_relaxed); }

    void EchoReference::set_muted(bool muted) {
        std::scoped_lock lock(mutex_);
        if (muted_ != muted) {
            muted_ = muted;
            ++capture_epoch_;
        }
    }

    namespace {
        using NativeFrame = std::array<std::array<float, kFramesPer10ms>, kSystemAudioChannels>;

        class EchoControl final : public webrtc::EchoControl {
        public:
            EchoControl(const webrtc::Environment& env,
                        int rate,
                        int render_channels,
                        int capture_channels,
                        webrtc::NeuralResidualEchoEstimator* estimator,
                        std::shared_ptr<EchoReference> reference,
                        bool respect_mute)
                : env_(env)
                , rate_(rate)
                , render_channels_(render_channels)
                , capture_channels_(capture_channels)
                , estimator_(estimator)
                , reference_(std::move(reference))
                , respect_mute_(respect_mute) {
                assert(rate <= kSampleRateHz && render_channels >= 1 && render_channels <= 2 && capture_channels >= 1 &&
                       capture_channels <= 2);
                recreate();
            }

            void AnalyzeRender(webrtc::AudioBuffer* render) override {
                if (render->num_frames() != static_cast<size_t>(rate_ / 100) ||
                    render->num_channels() != static_cast<size_t>(render_channels_))
                    return;
                std::scoped_lock lock(native_mutex_);
                native_frames_->emplace([&](NativeFrame& frame) {
                    for (size_t ch = 0; ch < render->num_channels(); ++ch)
                        std::copy_n(render->channels_const()[ch], render->num_frames(), frame[ch].data());
                });
            }

            void AnalyzeCapture(webrtc::AudioBuffer* capture) override {
                reference_->read(snapshot_);
                const auto& external = snapshot_;
                if (respect_mute_ && external.capture_epoch != capture_epoch_) {
                    capture_epoch_ = external.capture_epoch;
                    capture_delay_ = {};
                }
                capture_muted_ = respect_mute_ && external.muted;
                // Muted speech must never enter the delay queue or the asynchronous send path.
                if (capture_muted_)
                    for (size_t ch = 0; ch < capture->num_channels(); ++ch)
                        std::fill_n(capture->channels()[ch], capture->num_frames(), 0.0f);
                const Source source = !reference_->enabled() ? Source::Off
                                      : external.available   ? Source::Loopback
                                                             : Source::Native;
                if (source != source_ || external.epoch != epoch_) {
                    if (external.epoch != epoch_ || source == Source::Off)
                        capture_delay_ = {};
                    source_ = source;
                    epoch_ = external.epoch;
                    recreate();
                    LOG_INFO() << "Echo reference: "
                               << (source == Source::Loopback ? "system output"
                                   : source == Source::Native ? "voice output"
                                                              : "disabled");
                }
                // Drain outside the render lock. A loopback block discards its native fallback.
                {
                    std::scoped_lock lock(native_mutex_);
                    ready_.swap(native_frames_);
                }
                ready_->pop(kEchoReferenceFrames, [&](std::span<const NativeFrame> frames) {
                    if (source != Source::Native)
                        return;
                    for (const auto& frame : frames) {
                        for (int ch = 0; ch < render_channels_; ++ch)
                            std::copy_n(frame[ch].data(), native_->num_frames(), native_->channels()[ch]);
                        analyze(*native_);
                    }
                });
                if (source == Source::Off)
                    return;
                if (source == Source::Loopback) {
                    for (const auto& frame : external.frames) {
                        external_->CopyFrom(frame.data(), webrtc::StreamConfig(kSampleRateHz, kSystemAudioChannels));
                        analyze(*external_);
                    }
                }
                // Keep the capture timeline stable when loopback is late or temporarily unavailable.
                auto& delayed = capture_delay_[delay_index_];
                for (size_t ch = 0; ch < capture->num_channels(); ++ch) {
                    std::swap_ranges(delayed[ch].begin(),
                                     delayed[ch].begin() + capture->num_frames(),
                                     capture->channels()[ch]);
                }
                delay_index_ = (delay_index_ + 1) % capture_delay_.size();
                control_->AnalyzeCapture(capture);
            }

            void ProcessCapture(webrtc::AudioBuffer* capture, bool level_change) override {
                ProcessCapture(capture, nullptr, level_change);
            }
            void ProcessCapture(webrtc::AudioBuffer* capture, webrtc::AudioBuffer* linear, bool level_change) override {
                if (capture_muted_) {
                    if (reference_->enabled()) {
                        control_->ProcessCapture(capture, linear, level_change);
                    }
                    // Keep muted post-AEC output digitally silent (no comfort-noise floor),
                    // allowing downstream post-processing to enter exact-zero bypass cleanly.
                    for (size_t ch = 0; ch < capture->num_channels(); ++ch) {
                        for (size_t band = 0; band < capture->num_bands(); ++band) {
                            std::fill_n(capture->split_bands(ch)[band], capture->num_frames_per_band(), 0.0f);
                        }
                    }
                    if (linear) {
                        for (size_t ch = 0; ch < linear->num_channels(); ++ch) {
                            std::fill_n(linear->channels()[ch], linear->num_frames(), 0.0f);
                        }
                    }
                    return;
                }
                if (reference_->enabled()) {
                    control_->ProcessCapture(capture, linear, level_change);
                } else if (linear) {
                    for (size_t ch = 0; ch < linear->num_channels(); ++ch)
                        std::copy_n(capture->split_bands_const(ch)[0], linear->num_frames(), linear->channels()[ch]);
                }
            }
            Metrics GetMetrics() const override { return control_->GetMetrics(); }
            void SetAudioBufferDelay(int delay) override {
                delay_ms_ = delay;
                control_->SetAudioBufferDelay(source_ == Source::Loopback ? 0 : delay + kEchoCaptureDelayFrames * 10);
            }
            void SetCaptureOutputUsage(bool used) override {
                output_used_ = used;
                control_->SetCaptureOutputUsage(used);
            }
            bool ActiveProcessing() const override { return reference_->enabled() || capture_muted_; }

        private:
            enum class Source
            {
                Off,
                Native,
                Loopback
            };

            void recreate() {
                external_ = std::make_unique<webrtc::AudioBuffer>(kSampleRateHz,
                                                                  kSystemAudioChannels,
                                                                  rate_,
                                                                  render_channels_,
                                                                  rate_,
                                                                  render_channels_);
                native_ = std::make_unique<webrtc::AudioBuffer>(rate_,
                                                                render_channels_,
                                                                rate_,
                                                                render_channels_,
                                                                rate_,
                                                                render_channels_);
                webrtc::EchoCanceller3Config config;
                // Keep the synthetic noise floor below the input meter even after capture gain.
                config.comfort_noise.noise_floor_dbfs = kSilenceDbfs - 20.0f;
                control_ = std::make_unique<webrtc::EchoCanceller3>(env_,
                                                                    config,
                                                                    std::nullopt,
                                                                    estimator_,
                                                                    rate_,
                                                                    render_channels_,
                                                                    capture_channels_);
                control_->SetAudioBufferDelay(source_ == Source::Loopback ? 0
                                                                          : delay_ms_ + kEchoCaptureDelayFrames * 10);
                control_->SetCaptureOutputUsage(output_used_);
            }
            void analyze(webrtc::AudioBuffer& audio) {
                if (audio.num_bands() > 1)
                    audio.SplitIntoFrequencyBands();
                control_->AnalyzeRender(&audio);
            }

            const webrtc::Environment env_;
            const int rate_;
            const int render_channels_;
            const int capture_channels_;
            webrtc::NeuralResidualEchoEstimator* const estimator_;
            const std::shared_ptr<EchoReference> reference_;
            const bool respect_mute_;
            std::unique_ptr<webrtc::AudioBuffer> external_;
            std::unique_ptr<webrtc::AudioBuffer> native_;
            std::unique_ptr<webrtc::EchoControl> control_;
            std::mutex native_mutex_;
            using RenderQueue = sysaudio::PrimedRing<NativeFrame>;
            std::unique_ptr<RenderQueue> native_frames_ =
                std::make_unique<RenderQueue>(kEchoReferenceFrames, kEchoReferenceFrames, 1);
            std::unique_ptr<RenderQueue> ready_ =
                std::make_unique<RenderQueue>(kEchoReferenceFrames, kEchoReferenceFrames, 1);
            std::array<NativeFrame, kEchoCaptureDelayFrames> capture_delay_{};
            size_t delay_index_ = 0;
            EchoReference::Snapshot snapshot_;
            uint64_t epoch_ = 0;
            uint64_t capture_epoch_ = 0;
            Source source_ = Source::Native;
            int delay_ms_ = 0;
            bool output_used_ = true;
            bool capture_muted_ = false;
        };

        class EchoFactory final : public webrtc::EchoControlFactory {
        public:
            EchoFactory(std::shared_ptr<EchoReference> reference, bool respect_mute)
                : reference_(std::move(reference))
                , respect_mute_(respect_mute) {}
            std::unique_ptr<webrtc::EchoControl>
            Create(const webrtc::Environment& env, int rate, int render, int capture) override {
                return Create(env, rate, render, capture, nullptr);
            }
            std::unique_ptr<webrtc::EchoControl> Create(const webrtc::Environment& env,
                                                        int rate,
                                                        int render,
                                                        int capture,
                                                        webrtc::NeuralResidualEchoEstimator* estimator) override {
                return std::make_unique<EchoControl>(env, rate, render, capture, estimator, reference_, respect_mute_);
            }

        private:
            const std::shared_ptr<EchoReference> reference_;
            const bool respect_mute_;
        };
    } // namespace

    std::unique_ptr<webrtc::EchoControlFactory> make_echo_control_factory(std::shared_ptr<EchoReference> reference,
                                                                          bool respect_mute) {
        return std::make_unique<EchoFactory>(std::move(reference), respect_mute);
    }

    EchoReferenceCapture::EchoReferenceCapture(std::shared_ptr<EchoReference> reference,
                                               bool follows_output_changes,
                                               std::function<std::unique_ptr<SystemAudioCapture>()> capture_factory)
        : reference_(std::move(reference))
        , request_(std::make_shared<Request>())
        , follows_output_changes_(follows_output_changes)
        , capture_factory_(std::move(capture_factory)) {}

    EchoReferenceCapture::~EchoReferenceCapture() {
        {
            std::scoped_lock lock(request_->mutex);
            ++request_->serial;
        }
        worker_.run_and_wait([this] { capture_.reset(); });
        worker_.stop();
    }

    void EchoReferenceCapture::update(std::optional<std::string> output_device, bool reopen) {
        if (output_device_ == output_device && (!reopen || !output_device))
            return;
        output_device_ = output_device;
        uint64_t request;
        {
            std::scoped_lock lock(request_->mutex);
            request = ++request_->serial;
            reference_->reset();
        }
        worker_.schedule([this, output_device = std::move(output_device), request] {
            capture_.reset();
            if (output_device)
                open(request, *output_device);
        });
    }

    void EchoReferenceCapture::refresh(std::optional<std::string> output_device) {
        // Core Audio taps follow output changes; reopening would observe their own aggregate device again.
        update(std::move(output_device), !follows_output_changes_);
    }

    void EchoReferenceCapture::open(uint64_t request, const std::string& output_device) {
        {
            std::scoped_lock lock(request_->mutex);
            if (request != request_->serial)
                return;
        }
        auto capture = capture_factory_ ? capture_factory_() : SystemAudioCapture::create();
        if (capture && capture->start(AudioCaptureScope::EchoReference,
                                      output_device,
                                      [reference = reference_, latest = request_, request, has_signal = false](
                                          auto frame) mutable {
                                          std::scoped_lock lock(latest->mutex);
                                          if (latest->serial != request)
                                              return;
                                          if (frame.empty()) {
                                              has_signal = false;
                                              reference->reset();
                                              return;
                                          }
                                          // A tap without permission can deliver continuous digital silence.
                                          // Once it carries audio, keep silent blocks too for AEC timing.
                                          if (!has_signal && std::ranges::all_of(frame, [](auto s) { return s == 0; }))
                                              return;
                                          has_signal = reference->submit(frame);
                                      })) {
            capture_ = std::move(capture);
            LOG_INFO() << "System echo reference started for output " << output_device;
        } else {
            LOG_WARNING() << "System echo reference unavailable for output " << output_device
                          << "; echo cancellation uses voice playback only";
            worker_.schedule_after(kAudioStartRetry, [this, request, output_device] { open(request, output_device); });
        }
    }

} // namespace driscord::media::detail
