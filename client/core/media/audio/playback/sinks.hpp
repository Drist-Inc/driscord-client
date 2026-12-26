#pragma once

#include "media/types.hpp"

#include "api/media_stream_interface.h"
#include "api/scoped_refptr.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

namespace webrtc {
    class Thread;
}

namespace driscord::media::detail {

    using DecodedAudioCallback = std::function<void(DecodedAudioFrameView frame)>;

    class DecodedAudioSink final : public webrtc::AudioTrackSinkInterface {
    public:
        explicit DecodedAudioSink(DecodedAudioCallback callback);
        ~DecodedAudioSink() override;

        void begin_close();
        void wait_idle();

        void OnData(const void* audio_data,
                    int bits_per_sample,
                    int sample_rate,
                    size_t number_of_channels,
                    size_t number_of_frames) override;

    private:
        static constexpr uint64_t kClosedBit = uint64_t{1} << 63;
        static constexpr uint64_t kWaitingBit = uint64_t{1} << 62;
        static constexpr uint64_t kSlowPathMask = kClosedBit | kWaitingBit;
        static constexpr uint64_t kCountMask = kWaitingBit - 1;

        [[nodiscard]] bool try_enter() noexcept;
        void leave() noexcept;

        const DecodedAudioCallback callback_;
        std::atomic<uint64_t> state_{0};
        std::mutex close_mutex_;
        std::condition_variable close_cv_;
        std::size_t waiters_ = 0;
    };

    class RemoteAudioSink final : public std::enable_shared_from_this<RemoteAudioSink> {
    public:
        RemoteAudioSink(webrtc::scoped_refptr<webrtc::AudioTrackInterface> track,
                        DecodedAudioCallback callback,
                        webrtc::Thread* signaling_thread);
        ~RemoteAudioSink();

        RemoteAudioSink(const RemoteAudioSink&) = delete;
        RemoteAudioSink& operator=(const RemoteAudioSink&) = delete;

        void close();
        void set_playback(double volume, bool enabled);

    private:
        const webrtc::scoped_refptr<webrtc::AudioTrackInterface> track_;
        webrtc::Thread* const signaling_thread_;
        const std::unique_ptr<DecodedAudioSink> sink_;
        std::atomic<bool> closed_{false};
        std::atomic<bool> initialized_{false};
        std::atomic<double> volume_{1.0};
        std::atomic<bool> enabled_{true};
    };

} // namespace driscord::media::detail
