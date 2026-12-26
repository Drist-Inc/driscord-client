#pragma once

#include "api/audio/audio_frame_processor.h"
#include "api/media_stream_interface.h"
#include "api/notifier.h"
#include "api/scoped_refptr.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace driscord::media::detail {

    class AudioTrackSource : public webrtc::Notifier<webrtc::AudioSourceInterface> {
    public:
        SourceState state() const override;
        bool remote() const override;
        void AddSink(webrtc::AudioTrackSinkInterface* sink) override;
        void RemoveSink(webrtc::AudioTrackSinkInterface* sink) override;
        void deliver(const int16_t* data, int sample_rate_hz, size_t channels, size_t frames);

    private:
        std::mutex mutex_;
        std::vector<webrtc::AudioTrackSinkInterface*> sinks_;
    };

    std::unique_ptr<webrtc::AudioFrameProcessor> route_microphone(webrtc::scoped_refptr<AudioTrackSource> source);

} // namespace driscord::media::detail
