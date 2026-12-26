#include "media/audio/track_source.hpp"

#include "api/audio/audio_frame.h"
#include "utils/log.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <utility>

namespace driscord::media::detail {

    namespace {
        class MicrophoneRouter final : public webrtc::AudioFrameProcessor {
        public:
            explicit MicrophoneRouter(webrtc::scoped_refptr<AudioTrackSource> source);
            void Process(std::unique_ptr<webrtc::AudioFrame> frame) override;
            void SetSink(OnAudioFrameCallback callback) override;

        private:
            const webrtc::scoped_refptr<AudioTrackSource> source_;
            std::atomic_uint64_t observed_format_{0};
        };

        MicrophoneRouter::MicrophoneRouter(webrtc::scoped_refptr<AudioTrackSource> source)
            : source_(std::move(source)) {}

        void MicrophoneRouter::Process(std::unique_ptr<webrtc::AudioFrame> frame) {
            const auto format = (std::uint64_t(static_cast<std::uint32_t>(frame->sample_rate_hz_)) << 32) |
                                static_cast<std::uint32_t>(frame->num_channels_);
            if (format != observed_format_.load(std::memory_order_relaxed) &&
                observed_format_.exchange(format, std::memory_order_relaxed) != format) {
                LOG_INFO() << "[audio-format] context=main-call direction=input stage=post-apm-to-track rate="
                           << frame->sample_rate_hz_ << " channels=" << frame->num_channels_
                           << " bits_per_sample=16 endpoint_format_unknown=1";
            }
            source_->deliver(frame->data(), frame->sample_rate_hz_, frame->num_channels_, frame->samples_per_channel_);
        }

        void MicrophoneRouter::SetSink(OnAudioFrameCallback) {}
    } // namespace

    webrtc::MediaSourceInterface::SourceState AudioTrackSource::state() const { return kLive; }

    bool AudioTrackSource::remote() const { return false; }

    void AudioTrackSource::AddSink(webrtc::AudioTrackSinkInterface* sink) {
        std::scoped_lock lock(mutex_);
        if (std::ranges::find(sinks_, sink) == sinks_.end()) {
            sinks_.push_back(sink);
        }
    }

    void AudioTrackSource::RemoveSink(webrtc::AudioTrackSinkInterface* sink) {
        std::scoped_lock lock(mutex_);
        std::erase(sinks_, sink);
    }

    void AudioTrackSource::deliver(const int16_t* data, int sample_rate_hz, size_t channels, size_t frames) {
        std::scoped_lock lock(mutex_);
        for (auto* sink : sinks_) {
            sink->OnData(data, 16, sample_rate_hz, channels, frames);
        }
    }

    std::unique_ptr<webrtc::AudioFrameProcessor> route_microphone(webrtc::scoped_refptr<AudioTrackSource> source) {
        return std::make_unique<MicrophoneRouter>(std::move(source));
    }
} // namespace driscord::media::detail
