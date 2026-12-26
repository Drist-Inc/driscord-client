#include "media/video/sinks.hpp"
#include "media/video/codecs/hybrid_rtp.hpp"
#include "media/video/screen/playout.hpp"

#include "api/video/i420_buffer.h"
#include "api/video/resolution.h"
#include "third_party/libyuv/include/libyuv/convert.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

namespace {
    using namespace driscord;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    constexpr std::string_view kGpuFrameStorage = "Driscord GPU";

    std::chrono::microseconds frame_assembly(const webrtc::RtpPacketInfos& packets) {
        if (packets.size() < 2)
            return {};
        // RTP sequence order differs from receive order after retransmission.
        const auto [first, last] = std::ranges::minmax_element(packets, {}, &webrtc::RtpPacketInfo::receive_time);
        const auto start = first->receive_time();
        const auto end = last->receive_time();
        if (!start.IsFinite() || !end.IsFinite())
            return {};
        return std::chrono::microseconds((end - start).us());
    }

    webrtc::VideoSinkWants rotation_applied_wants() {
        webrtc::VideoSinkWants wants;
        wants.rotation_applied = true;
        return wants;
    }

    std::shared_ptr<const void> retain_buffer(webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer) {
        const auto* raw = buffer.release();
        return std::shared_ptr<const void>(raw, [](const void* ptr) {
            static_cast<const webrtc::VideoFrameBuffer*>(ptr)->Release();
        });
    }

    VideoColor to_video_color(const std::optional<webrtc::ColorSpace>& space) {
        const bool full = space && space->range() == webrtc::ColorSpace::RangeID::kFull;
        const auto matrix = space ? space->matrix() : webrtc::ColorSpace::MatrixID::kBT709;
        switch (matrix) {
            case webrtc::ColorSpace::MatrixID::kSMPTE170M:
            case webrtc::ColorSpace::MatrixID::kBT470BG:
            case webrtc::ColorSpace::MatrixID::kSMPTE240M:
                return full ? VideoColor::Bt601Full : VideoColor::Bt601Limited;
            case webrtc::ColorSpace::MatrixID::kBT2020_NCL:
            case webrtc::ColorSpace::MatrixID::kBT2020_CL:
                return full ? VideoColor::Bt2020Full : VideoColor::Bt2020Limited;
            case webrtc::ColorSpace::MatrixID::kRGB:
            case webrtc::ColorSpace::MatrixID::kBT709:
            case webrtc::ColorSpace::MatrixID::kFCC:
            case webrtc::ColorSpace::MatrixID::kYCOCG:
            case webrtc::ColorSpace::MatrixID::kSMPTE2085:
            case webrtc::ColorSpace::MatrixID::kCDNCLS:
            case webrtc::ColorSpace::MatrixID::kCDCLS:
            case webrtc::ColorSpace::MatrixID::kBT2100_ICTCP:
            case webrtc::ColorSpace::MatrixID::kUnspecified:
                return full ? VideoColor::Bt709Full : VideoColor::Bt709Limited;
        }
        LOG_ERROR() << "to_video_color: no matrix " << static_cast<int>(matrix);
        return VideoColor::Bt709Limited;
    }
} // namespace

namespace driscord::media::detail {

    GpuFrameBuffer::GpuFrameBuffer(std::shared_ptr<const GpuFrame> frame, int width, int height)
        : frame_(std::move(frame))
        , width_(width)
        , height_(height) {}

    const GpuFrameBuffer* GpuFrameBuffer::from(const webrtc::VideoFrameBuffer& buffer) {
        if (buffer.type() != Type::kNative || buffer.storage_representation() != kGpuFrameStorage)
            return nullptr;
        return static_cast<const GpuFrameBuffer*>(&buffer);
    }

    const std::shared_ptr<const GpuFrame>& GpuFrameBuffer::frame() const { return frame_; }

    webrtc::VideoFrameBuffer::Type GpuFrameBuffer::type() const { return Type::kNative; }

    int GpuFrameBuffer::width() const { return width_; }

    int GpuFrameBuffer::height() const { return height_; }

    webrtc::scoped_refptr<webrtc::I420BufferInterface> GpuFrameBuffer::ToI420() {
        const auto pixels = read_back({.frame = frame_, .width = width_, .height = height_});
        if (!pixels)
            return nullptr;
        auto i420 = webrtc::I420Buffer::Create(width_, height_);
        if (libyuv::NV12ToI420(pixels->y,
                               pixels->y_stride,
                               pixels->u,
                               pixels->u_stride,
                               i420->MutableDataY(),
                               i420->StrideY(),
                               i420->MutableDataU(),
                               i420->StrideU(),
                               i420->MutableDataV(),
                               i420->StrideV(),
                               width_,
                               height_))
            return nullptr;
        return i420;
    }

    std::string GpuFrameBuffer::storage_representation() const { return std::string(kGpuFrameStorage); }

    DecodedVideoSink::DecodedVideoSink(DecodedVideoCallback callback, std::shared_ptr<ScreenPlayout> playout)
        : callback_(std::move(callback))
        , playout_(std::move(playout)) {}

    DecodedVideoSink::~DecodedVideoSink() {
        begin_close();
        wait_idle();
    }

    void DecodedVideoSink::begin_close() {
        std::scoped_lock lock(close_mutex_);
        state_.fetch_or(kClosedBit, std::memory_order_acq_rel);
    }

    void DecodedVideoSink::wait_idle() {
        std::unique_lock lock(close_mutex_);
        if (++waiters_ == 1) {
            state_.fetch_or(kWaitingBit, std::memory_order_acq_rel);
        }
        close_cv_.wait(lock, [this] { return (state_.load(std::memory_order_acquire) & kCountMask) == 0; });
        if (--waiters_ == 0) {
            state_.fetch_and(~kWaitingBit, std::memory_order_release);
        }
    }

    bool DecodedVideoSink::try_enter() noexcept {
        uint64_t current = state_.load(std::memory_order_relaxed);
        while ((current & kClosedBit) == 0) {
            if (state_.compare_exchange_weak(current,
                                             current + 1,
                                             std::memory_order_acquire,
                                             std::memory_order_relaxed)) {
                return true;
            }
        }
        return false;
    }

    void DecodedVideoSink::leave() noexcept {
        uint64_t current = state_.load(std::memory_order_relaxed);
        while ((current & kSlowPathMask) == 0) {
            if (state_.compare_exchange_weak(current,
                                             current - 1,
                                             std::memory_order_release,
                                             std::memory_order_relaxed)) {
                return;
            }
        }
        // Hold close_mutex_ before decrementing the last in-flight count so wait_idle()
        // cannot return and destroy this sink while notify_all() is still executing.
        std::scoped_lock lock(close_mutex_);
        const uint64_t prev = state_.fetch_sub(1, std::memory_order_acq_rel);
        if (((prev - 1) & kCountMask) == 0) {
            close_cv_.notify_all();
        }
    }

    void DecodedVideoSink::OnFrame(const webrtc::VideoFrame& frame) {
        if (!callback_ || !try_enter()) {
            return;
        }
        struct InFlightGuard {
            DecodedVideoSink& sink;
            ~InFlightGuard() { sink.leave(); }
        } guard{*this};

        if (playout_)
            playout_->observe(frame.rtp_timestamp(), utils::MetricsClock::now(), frame_assembly(frame.packet_infos()));

        auto buffer = frame.video_frame_buffer();
        const auto type = buffer->type();
        if (type == webrtc::VideoFrameBuffer::Type::kNative) {
            if (const auto* gpu = GpuFrameBuffer::from(*buffer)) {
                callback_(GpuVideoFrameView{
                    .frame = gpu->frame(),
                    .width = gpu->width(),
                    .height = gpu->height(),
                    .encoded_width = gpu->width(),
                    .encoded_height = gpu->height(),
                    .timestamp_us = frame.timestamp_us(),
                    .color = to_video_color(frame.color_space()),
                });
                return;
            }
            rdp::BgraFrameView bgra;
            if (rdp::getBgraFrameView(*buffer, bgra)) {
                callback_(BgraVideoFrameView{
                    .data = bgra.data,
                    .stride = static_cast<int>(bgra.stride),
                    .width = static_cast<int>(bgra.width),
                    .height = static_cast<int>(bgra.height),
                    .timestamp_us = frame.timestamp_us(),
                    .keep_alive = retain_buffer(std::move(buffer)),
                });
                return;
            }
        }

        const webrtc::Resolution encoded{buffer->width(), buffer->height()};
        if (type == webrtc::VideoFrameBuffer::Type::kNV12) {
            const auto* nv12 = buffer->GetNV12();
            if (!nv12 || nv12->width() <= 0 || nv12->height() <= 0)
                return;
            const auto* y = nv12->DataY();
            const auto* uv = nv12->DataUV();
            const int y_stride = nv12->StrideY();
            const int uv_stride = nv12->StrideUV();
            const int width = nv12->width();
            const int height = nv12->height();
            callback_(DecodedVideoFrameView{
                .y = y,
                .u = uv,
                .y_stride = y_stride,
                .u_stride = uv_stride,
                .width = width,
                .height = height,
                .encoded_width = encoded.width,
                .encoded_height = encoded.height,
                .timestamp_us = frame.timestamp_us(),
                .color = to_video_color(frame.color_space()),
                .format = DecodedVideoFormat::Nv12,
                .keep_alive = retain_buffer(std::move(buffer)),
            });
            return;
        }

        if (type == webrtc::VideoFrameBuffer::Type::kI420) {
            const auto* i420 = buffer->GetI420();
            if (!i420 || i420->width() <= 0 || i420->height() <= 0)
                return;
            const auto* y = i420->DataY();
            const auto* u = i420->DataU();
            const auto* v = i420->DataV();
            const int y_stride = i420->StrideY();
            const int u_stride = i420->StrideU();
            const int v_stride = i420->StrideV();
            const int width = i420->width();
            const int height = i420->height();
            callback_(DecodedVideoFrameView{
                .y = y,
                .u = u,
                .v = v,
                .y_stride = y_stride,
                .u_stride = u_stride,
                .v_stride = v_stride,
                .width = width,
                .height = height,
                .encoded_width = encoded.width,
                .encoded_height = encoded.height,
                .timestamp_us = frame.timestamp_us(),
                .color = to_video_color(frame.color_space()),
                .keep_alive = retain_buffer(std::move(buffer)),
            });
            return;
        }

        auto i420 = buffer->ToI420();
        if (!i420 || i420->width() <= 0 || i420->height() <= 0) {
            return;
        }
        const auto* y = i420->DataY();
        const auto* u = i420->DataU();
        const auto* v = i420->DataV();
        const int y_stride = i420->StrideY();
        const int u_stride = i420->StrideU();
        const int v_stride = i420->StrideV();
        const int width = i420->width();
        const int height = i420->height();
        callback_(DecodedVideoFrameView{
            .y = y,
            .u = u,
            .v = v,
            .y_stride = y_stride,
            .u_stride = u_stride,
            .v_stride = v_stride,
            .width = width,
            .height = height,
            .encoded_width = encoded.width,
            .encoded_height = encoded.height,
            .timestamp_us = frame.timestamp_us(),
            .color = to_video_color(frame.color_space()),
            .keep_alive = retain_buffer(std::move(i420)),
        });
    }

    RemoteVideoSink::RemoteVideoSink(webrtc::scoped_refptr<webrtc::VideoTrackInterface> track,
                                     DecodedVideoCallback callback,
                                     std::shared_ptr<ScreenPlayout> playout)
        : track_(std::move(track))
        , sink_(std::move(callback), std::move(playout)) {
        track_->AddOrUpdateSink(&sink_, rotation_applied_wants());
    }

    RemoteVideoSink::~RemoteVideoSink() { close(); }

    void RemoteVideoSink::close() {
        if (closed_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        sink_.begin_close();
        track_->RemoveSink(&sink_);
        sink_.wait_idle();
    }

} // namespace driscord::media::detail
