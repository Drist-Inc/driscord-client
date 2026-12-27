#include "media/video/codecs/hwvideo_bridge.hpp"

#include "api/make_ref_counted.h"
#include "api/video/encoded_image.h"
#include "api/video/i420_buffer.h"

#if defined(_WIN32)
#include "media/video/gpu/windows/d3d11_device.hpp"
#include "media/video/gpu/windows/d3d11_frame_buffer.hpp"
#include <d3d11.h>
#include <format>
#elif defined(__APPLE__)
#include "media/video/gpu/macos/cv_pixel_frame.hpp"
#elif defined(__linux__) && !defined(__ANDROID__)
#include "media/video/gpu/linux/cuda_frames.hpp"
#include "media/video/gpu/linux/vaapi_frames.hpp"
#endif

#include <cstring>
#include <memory>
#include <utility>

namespace driscord::media::detail {
    namespace {
        EncoderFault to_driscord_fault(const ::hwvideo::EncoderFault& fault) {
            return EncoderFault{fault.message, fault.is_device_lost()};
        }

        // Inheritable so webrtc::make_ref_counted instantiates RefCountedObject<VectorEncodedImageBuffer>.
        class VectorEncodedImageBuffer : public webrtc::EncodedImageBufferInterface {
        public:
            explicit VectorEncodedImageBuffer(std::vector<uint8_t> data)
                : data_(std::move(data)) {}

            const uint8_t* data() const override { return data_.data(); }
            size_t size() const override { return data_.size(); }

        private:
            std::vector<uint8_t> data_;
        };

        EncodedFrame to_encoded_frame(::hwvideo::EncodedPacket&& packet) {
            if (packet.data.empty())
                return EncodedFrame{nullptr, packet.key};
            auto buffer = webrtc::make_ref_counted<VectorEncodedImageBuffer>(std::move(packet.data));
            return EncodedFrame{std::move(buffer), packet.key};
        }

        ::hwvideo::EncoderSettings to_hwvideo_settings(const EncoderSettings& settings) {
            return ::hwvideo::EncoderSettings{
                .codec = to_hwvideo_codec(settings.codec),
                .h264_main = settings.h264_main,
                .width = settings.width,
                .height = settings.height,
                .bitrate = settings.bitrate,
                .fps = settings.fps,
                .colour =
                    {
                        .primaries = settings.colour.primaries,
                        .transfer = settings.colour.transfer,
                        .matrix = settings.colour.matrix,
                        .full_range = settings.colour.full_range,
                    },
                .native = settings.native,
            };
        }

        ::hwvideo::FrameInput probe_frame_input(const webrtc::VideoFrameBuffer& buffer) {
            ::hwvideo::FrameInput input{};
            input.width = buffer.width();
            input.height = buffer.height();
#if defined(_WIN32)
            if (const auto* d3d_frame = D3d11FrameBuffer::from(buffer)) {
                input.native =
                    ::hwvideo::NativeFrameHandle::from_d3d11_texture(const_cast<D3d11FrameBuffer*>(d3d_frame));
            }
#elif defined(__APPLE__)
            if (const auto* cv = CvPixelFrameBuffer::from(buffer); cv && cv->whole()) {
                input.native = ::hwvideo::NativeFrameHandle::from_cv_pixel_buffer(cv->pixel_buffer());
            }
#elif defined(__linux__) && !defined(__ANDROID__)
            if (const auto* cuda = CudaFrameBuffer::from(buffer); cuda && cuda->whole()) {
                const auto& pool = cuda->pool();
                const auto& slot = cuda->slot();
                input.native = ::hwvideo::NativeFrameHandle::from_cuda_nv12(static_cast<uintptr_t>(slot.nv12),
                                                                            static_cast<uint32_t>(slot.pitch),
                                                                            pool->ordinal(),
                                                                            pool->revision(),
                                                                            slot.index);
            } else if (const auto* vaapi = VaapiFrameBuffer::from(buffer); vaapi && vaapi->whole()) {
                input.native = ::hwvideo::NativeFrameHandle::from_dmabuf(vaapi->dmabuf_desc(), vaapi->slot_owner());
            }
#endif
            return input;
        }

        class HwVideoEncoderBridge final : public EncoderBackend {
        public:
            HwVideoEncoderBridge(std::shared_ptr<::hwvideo::EncoderBackend> backend, std::shared_ptr<D3dDevice> d3d)
                : backend_(std::move(backend))
                , d3d_(std::move(d3d)) {}

            bool native_input(const webrtc::VideoFrameBuffer& buffer) const override {
#if defined(_WIN32)
                if (const auto* d3d_frame = D3d11FrameBuffer::from(buffer)) {
                    if (!d3d_ || d3d_frame->device() != d3d_->device.Get())
                        return false;
                }
#endif
                return backend_->native_input(probe_frame_input(buffer));
            }

            bool accepts_nv12_input() const override { return true; }

            bool deliver_later(EncodedOutput output) override {
                if (!output)
                    return backend_->deliver_later({});
                return backend_->deliver_later(
                    [cb = std::move(output)](uint32_t ts,
                                             std::expected<::hwvideo::EncodedPacket, ::hwvideo::EncoderFault> res) {
                        if (!res)
                            cb(ts, std::unexpected(to_driscord_fault(res.error())));
                        else
                            cb(ts, to_encoded_frame(std::move(*res)));
                    });
            }

            std::expected<void, EncoderFault> open(const EncoderSettings& settings) override {
                native_ = settings.native;
                width_ = settings.width;
                height_ = settings.height;
                const auto hw_settings = to_hwvideo_settings(settings);
                colour_ = hw_settings.colour;
#if defined(_WIN32)
                d3d_input_.reset();
#endif
                auto res = backend_->open(hw_settings);
                if (!res)
                    return std::unexpected(to_driscord_fault(res.error()));
                return {};
            }

            std::expected<EncodedFrame, EncoderFault>
            encode(const webrtc::VideoFrameBuffer& buffer, uint32_t rtp_timestamp, bool key) override {
                ::hwvideo::FrameInput input{};
                input.width = buffer.width();
                input.height = buffer.height();
                input.colour = colour_;

                // Keep any locally converted I420 buffer alive for the synchronous backend_->encode() call.
                // Direct hwvideo backends (NVENC, MF, VA-API, VideoToolbox) synchronously copy/upload
                // CPU I420 planes before encode() returns; HardwareEncoder retains `buffer` across its
                // deadline worker invocation, so no extra shared_ptr keep_alive wrapper is required here.
                webrtc::scoped_refptr<webrtc::I420BufferInterface> owned_i420;
                if (native_) {
#if defined(_WIN32)
                    const auto* d3d_frame = D3d11FrameBuffer::from(buffer);
                    if (!d3d_frame || !d3d_ || d3d_frame->device() != d3d_->device.Get())
                        return std::unexpected(EncoderFault{"Not a matching Direct3D 11 frame", false});
                    auto shared = d3d_frame->shared_nv12();
                    if (!shared) {
                        const bool removed = FAILED(d3d_->device->GetDeviceRemovedReason());
                        return std::unexpected(EncoderFault{
                            std::format("Shared BGRA to NV12 failed (0x{:08X})", static_cast<uint32_t>(shared.error())),
                            removed});
                    }
                    if (*shared) {
                        const auto& nv12 = **shared;
                        input.native = ::hwvideo::NativeFrameHandle::from_d3d11_texture(nv12.texture.get(),
                                                                                        nv12.pool_revision,
                                                                                        nv12.slot_index,
                                                                                        nv12.texture);
                    } else {
                        if (!d3d_input_) {
                            d3d_input_ = std::make_unique<D3d11EncoderInput>(d3d_, width_, height_);
                            if (auto created = d3d_input_->create(); !created) {
                                const bool removed = FAILED(d3d_->device->GetDeviceRemovedReason());
                                d3d_input_.reset();
                                return std::unexpected(EncoderFault{std::format("NV12 texture ring failed (0x{:08X})",
                                                                                static_cast<uint32_t>(created.error())),
                                                                    removed});
                            }
                        }
                        auto nv12 = d3d_input_->convert(*d3d_frame);
                        if (!nv12) {
                            const bool removed = FAILED(d3d_->device->GetDeviceRemovedReason());
                            return std::unexpected(EncoderFault{
                                std::format("BGRA to NV12 failed (0x{:08X})", static_cast<uint32_t>(nv12.error())),
                                removed});
                        }
                        input.native = ::hwvideo::NativeFrameHandle::from_d3d11_texture(nv12->texture,
                                                                                        kD3dRingPoolRevision,
                                                                                        nv12->index);
                    }
#elif defined(__APPLE__)
                    const auto* cv = CvPixelFrameBuffer::from(buffer);
                    if (!cv || !cv->whole())
                        return std::unexpected(EncoderFault{"Not a whole CVPixelBuffer frame", false});
                    input.native = ::hwvideo::NativeFrameHandle::from_cv_pixel_buffer(cv->pixel_buffer());
#elif defined(__linux__) && !defined(__ANDROID__)
                    if (const auto* cuda = CudaFrameBuffer::from(buffer); cuda && cuda->whole()) {
                        const auto& pool = cuda->pool();
                        const auto& slot = cuda->slot();
                        input.native = ::hwvideo::NativeFrameHandle::from_cuda_nv12(static_cast<uintptr_t>(slot.nv12),
                                                                                    static_cast<uint32_t>(slot.pitch),
                                                                                    pool->ordinal(),
                                                                                    pool->revision(),
                                                                                    slot.index,
                                                                                    pool);
                    } else if (const auto* vaapi = VaapiFrameBuffer::from(buffer); vaapi && vaapi->whole()) {
                        input.native =
                            ::hwvideo::NativeFrameHandle::from_dmabuf(vaapi->dmabuf_desc(), vaapi->slot_owner());
                    } else {
                        return std::unexpected(EncoderFault{"Not a whole CUDA or VA-API NV12 frame", false});
                    }
#else
                    return std::unexpected(EncoderFault{"Native frames unsupported on this platform", false});
#endif
                } else if (buffer.type() == webrtc::VideoFrameBuffer::Type::kNV12) {
                    const auto* nv12 = buffer.GetNV12();
                    if (!nv12)
                        return std::unexpected(EncoderFault{"Invalid NV12 frame buffer", false});
                    input.nv12 = ::hwvideo::Nv12FrameView{
                        .y = nv12->DataY(),
                        .uv = nv12->DataUV(),
                        .y_stride = nv12->StrideY(),
                        .uv_stride = nv12->StrideUV(),
                        .width = nv12->width(),
                        .height = nv12->height(),
                        .keep_alive = {},
                    };
                } else {
                    const webrtc::I420BufferInterface* i420 = nullptr;
                    if (buffer.type() == webrtc::VideoFrameBuffer::Type::kI420) {
                        i420 = buffer.GetI420();
                    } else {
                        owned_i420 = const_cast<webrtc::VideoFrameBuffer&>(buffer).ToI420();
                        i420 = owned_i420.get();
                    }
                    if (!i420)
                        return std::unexpected(EncoderFault{"Cannot convert frame to I420", false});
                    input.i420 = ::hwvideo::I420FrameView{
                        .y = i420->DataY(),
                        .u = i420->DataU(),
                        .v = i420->DataV(),
                        .y_stride = i420->StrideY(),
                        .u_stride = i420->StrideU(),
                        .v_stride = i420->StrideV(),
                        .width = i420->width(),
                        .height = i420->height(),
                        .keep_alive = {},
                    };
                }

                auto res = backend_->encode(input, rtp_timestamp, key);
                if (!res)
                    return std::unexpected(to_driscord_fault(res.error()));
                return to_encoded_frame(std::move(*res));
            }

            std::expected<RateChange, EncoderFault> set_rates(uint32_t bitrate, double fps) override {
                auto res = backend_->set_rates(bitrate, fps);
                if (!res)
                    return std::unexpected(to_driscord_fault(res.error()));
                return *res == ::hwvideo::RateChange::Applied ? RateChange::Applied : RateChange::NeedsReopen;
            }

            void close() override {
#if defined(_WIN32)
                d3d_input_.reset();
#endif
                backend_->close();
            }

            void release_resources() override {
#if defined(_WIN32)
                d3d_input_.reset();
#endif
                backend_->release_resources();
            }

            std::string name() const override { return backend_->name(); }

            bool trusted_rate_control() const override { return backend_->trusted_rate_control(); }

        private:
#if defined(_WIN32)
            static constexpr uint64_t kD3dRingPoolRevision = UINT64_MAX;
            std::unique_ptr<D3d11EncoderInput> d3d_input_;
#endif
            std::shared_ptr<::hwvideo::EncoderBackend> backend_;
            std::shared_ptr<D3dDevice> d3d_;
            bool native_ = false;
            int width_ = 0;
            int height_ = 0;
            ::hwvideo::EncoderColour colour_{};
        };
    } // namespace

    std::shared_ptr<EncoderBackend> wrap_hwvideo_encoder(std::shared_ptr<::hwvideo::EncoderBackend> backend,
                                                         std::shared_ptr<D3dDevice> d3d) {
        if (!backend)
            return nullptr;
        return std::make_shared<HwVideoEncoderBridge>(std::move(backend), std::move(d3d));
    }

} // namespace driscord::media::detail
