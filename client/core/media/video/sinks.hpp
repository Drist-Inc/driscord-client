#pragma once

#include "media/types.hpp"

#include "api/media_stream_interface.h"
#include "api/scoped_refptr.h"
#include "api/video/video_frame.h"
#include "api/video/video_frame_buffer.h"
#include "api/video/video_sink_interface.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace driscord::media::detail {
    class ScreenPlayout;

    using DecodedVideoCallback = std::function<void(VideoFrameView frame)>;

    class GpuFrameBuffer : public webrtc::VideoFrameBuffer {
    public:
        GpuFrameBuffer(std::shared_ptr<const GpuFrame> frame, int width, int height);

        [[nodiscard]] static const GpuFrameBuffer* from(const webrtc::VideoFrameBuffer& buffer);
        [[nodiscard]] const std::shared_ptr<const GpuFrame>& frame() const;

        Type type() const override;
        int width() const override;
        int height() const override;
        webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override;
        std::string storage_representation() const override;

    private:
        const std::shared_ptr<const GpuFrame> frame_;
        const int width_;
        const int height_;
    };

    class DecodedVideoSink final : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
    public:
        explicit DecodedVideoSink(DecodedVideoCallback callback, std::shared_ptr<ScreenPlayout> playout = {});
        ~DecodedVideoSink() override;

        void begin_close();
        void wait_idle();

        void OnFrame(const webrtc::VideoFrame& frame) override;

    private:
        static constexpr uint64_t kClosedBit = uint64_t{1} << 63;
        static constexpr uint64_t kWaitingBit = uint64_t{1} << 62;
        static constexpr uint64_t kSlowPathMask = kClosedBit | kWaitingBit;
        static constexpr uint64_t kCountMask = kWaitingBit - 1;

        [[nodiscard]] bool try_enter() noexcept;
        void leave() noexcept;

        const DecodedVideoCallback callback_;
        const std::shared_ptr<ScreenPlayout> playout_;
        std::atomic<uint64_t> state_{0};
        std::mutex close_mutex_;
        std::condition_variable close_cv_;
        std::size_t waiters_ = 0;
    };

    class RemoteVideoSink final {
    public:
        RemoteVideoSink(webrtc::scoped_refptr<webrtc::VideoTrackInterface> track,
                        DecodedVideoCallback callback,
                        std::shared_ptr<ScreenPlayout> playout);
        ~RemoteVideoSink();

        RemoteVideoSink(const RemoteVideoSink&) = delete;
        RemoteVideoSink& operator=(const RemoteVideoSink&) = delete;

        void close();

    private:
        const webrtc::scoped_refptr<webrtc::VideoTrackInterface> track_;
        DecodedVideoSink sink_;
        std::atomic<bool> closed_{false};
    };

} // namespace driscord::media::detail
