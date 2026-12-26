#include "media/video/video_source.hpp"

#include "api/video/video_frame.h"
#include "libyuv/convert.h"
#include "libyuv/convert_from_argb.h"
#include "libyuv/planar_functions.h"
#include "libyuv/scale.h"
#include "utils/log.hpp"

namespace {
    using namespace driscord::media;

    bool convert(const CameraFrameView& frame, webrtc::I420Buffer& out) {
        const auto& p = frame.planes;
        const auto& s = frame.strides;
        uint8_t* y = out.MutableDataY();
        uint8_t* u = out.MutableDataU();
        uint8_t* v = out.MutableDataV();
        const int sy = out.StrideY();
        const int su = out.StrideU();
        const int sv = out.StrideV();
        const int w = frame.width;
        const int h = frame.height;
        switch (frame.format) {
            case CameraPixelFormat::I420:
                return libyuv::I420Copy(p[0], s[0], p[1], s[1], p[2], s[2], y, sy, u, su, v, sv, w, h) == 0;
            case CameraPixelFormat::Yv12:
                return libyuv::I420Copy(p[0], s[0], p[2], s[2], p[1], s[1], y, sy, u, su, v, sv, w, h) == 0;
            case CameraPixelFormat::Nv12:
                return libyuv::NV12ToI420(p[0], s[0], p[1], s[1], y, sy, u, su, v, sv, w, h) == 0;
            case CameraPixelFormat::Nv21:
                return libyuv::NV21ToI420(p[0], s[0], p[1], s[1], y, sy, u, su, v, sv, w, h) == 0;
            case CameraPixelFormat::Yuy2:
                return libyuv::YUY2ToI420(p[0], s[0], y, sy, u, su, v, sv, w, h) == 0;
            case CameraPixelFormat::Uyvy:
                return libyuv::UYVYToI420(p[0], s[0], y, sy, u, su, v, sv, w, h) == 0;
            case CameraPixelFormat::Bgra:
                return libyuv::ARGBToI420Matrix(p[0], s[0], y, sy, u, su, v, sv, &libyuv::kArgbH709Constants, w, h) ==
                       0;
            case CameraPixelFormat::Rgba:
                return libyuv::ARGBToI420Matrix(p[0], s[0], y, sy, u, su, v, sv, &libyuv::kAbgrH709Constants, w, h) ==
                       0;
            case CameraPixelFormat::Argb:
                return libyuv::ARGBToI420Matrix(p[0], s[0], y, sy, u, su, v, sv, &libyuv::kBgraH709Constants, w, h) ==
                       0;
            case CameraPixelFormat::Abgr:
                return libyuv::ARGBToI420Matrix(p[0], s[0], y, sy, u, su, v, sv, &libyuv::kRgbaH709Constants, w, h) ==
                       0;
            case CameraPixelFormat::Mjpeg:
                return libyuv::MJPGToI420(p[0], frame.plane_sizes[0], y, sy, u, su, v, sv, w, h, w, h) == 0;
        }
        LOG_ERROR() << "Camera: unknown pixel format " << static_cast<int>(frame.format);
        return false;
    }

    webrtc::VideoRotation to_rotation(int degrees) {
        switch (((degrees % 360) + 360) % 360) {
            case 90:
                return webrtc::kVideoRotation_90;
            case 180:
                return webrtc::kVideoRotation_180;
            case 270:
                return webrtc::kVideoRotation_270;
            default:
                return webrtc::kVideoRotation_0;
        }
    }
} // namespace

namespace driscord::media::detail {

    std::optional<webrtc::ColorSpace> VideoSource::output_color_space(CameraPixelFormat format) {
        switch (format) {
            case CameraPixelFormat::Bgra:
            case CameraPixelFormat::Rgba:
            case CameraPixelFormat::Argb:
            case CameraPixelFormat::Abgr:
                return webrtc::ColorSpace(webrtc::ColorSpace::PrimaryID::kBT709,
                                          webrtc::ColorSpace::TransferID::kBT709,
                                          webrtc::ColorSpace::MatrixID::kBT709,
                                          webrtc::ColorSpace::RangeID::kLimited);
            case CameraPixelFormat::I420:
            case CameraPixelFormat::Yv12:
            case CameraPixelFormat::Nv12:
            case CameraPixelFormat::Nv21:
            case CameraPixelFormat::Yuy2:
            case CameraPixelFormat::Uyvy:
            case CameraPixelFormat::Mjpeg:
                return std::nullopt;
        }
        LOG_ERROR() << "output_color_space: no pixel format " << static_cast<int>(format);
        return std::nullopt;
    }

    VideoSource::VideoSource()
        : webrtc::AdaptedVideoTrackSource(2) {}

    webrtc::MediaSourceInterface::SourceState VideoSource::state() const { return webrtc::MediaSourceInterface::kLive; }

    bool VideoSource::remote() const { return false; }

    webrtc::scoped_refptr<webrtc::I420Buffer> VideoSource::convert_frame(const CameraFrameView& frame,
                                                                         FrameFailure* failure) {
        auto input = convert_pool_.CreateI420Buffer(frame.width, frame.height);
        if (!input) {
            if (failure)
                *failure = FrameFailure::NoBuffer;
            return nullptr;
        }
        if (!convert(frame, *input)) {
            if (failure)
                *failure = FrameFailure::Conversion;
            return nullptr;
        }
        return input;
    }

    webrtc::scoped_refptr<webrtc::VideoFrameBuffer> VideoSource::convert_camera_frame(const CameraFrameView& frame,
                                                                                      const Adaptation& adaptation) {
        const bool needs_adapt = adaptation.crop_x != 0 || adaptation.crop_y != 0 ||
                                 adaptation.crop_width != frame.width || adaptation.crop_height != frame.height ||
                                 adaptation.width != frame.width || adaptation.height != frame.height;
        if (frame.format == CameraPixelFormat::I420 || frame.format == CameraPixelFormat::Yv12) {
            if (!needs_adapt) {
                return convert_frame(frame);
            }
            if (adaptation.width <= 0 || adaptation.height <= 0 || adaptation.crop_width <= 0 ||
                adaptation.crop_height <= 0 || adaptation.crop_x < 0 || adaptation.crop_y < 0 ||
                adaptation.crop_x + adaptation.crop_width > frame.width ||
                adaptation.crop_y + adaptation.crop_height > frame.height) {
                return nullptr;
            }
            auto adapted = adapt_pool_.CreateI420Buffer(adaptation.width, adaptation.height);
            if (!adapted) {
                return nullptr;
            }
            const bool yv12 = frame.format == CameraPixelFormat::Yv12;
            const uint8_t* u_plane = yv12 ? frame.planes[2] : frame.planes[1];
            const uint8_t* v_plane = yv12 ? frame.planes[1] : frame.planes[2];
            const int u_stride = yv12 ? frame.strides[2] : frame.strides[1];
            const int v_stride = yv12 ? frame.strides[1] : frame.strides[2];
            const int crop_x = (adaptation.crop_x / 2) * 2;
            const int crop_y = (adaptation.crop_y / 2) * 2;
            const uint8_t* src_y = frame.planes[0] +
                                   static_cast<size_t>(crop_y) * static_cast<size_t>(frame.strides[0]) +
                                   static_cast<size_t>(crop_x);
            const uint8_t* src_u = u_plane + static_cast<size_t>(crop_y / 2) * static_cast<size_t>(u_stride) +
                                   static_cast<size_t>(crop_x / 2);
            const uint8_t* src_v = v_plane + static_cast<size_t>(crop_y / 2) * static_cast<size_t>(v_stride) +
                                   static_cast<size_t>(crop_x / 2);
            if (libyuv::I420Scale(src_y,
                                  frame.strides[0],
                                  src_u,
                                  u_stride,
                                  src_v,
                                  v_stride,
                                  adaptation.crop_width,
                                  adaptation.crop_height,
                                  adapted->MutableDataY(),
                                  adapted->StrideY(),
                                  adapted->MutableDataU(),
                                  adapted->StrideU(),
                                  adapted->MutableDataV(),
                                  adapted->StrideV(),
                                  adaptation.width,
                                  adaptation.height,
                                  libyuv::kFilterBox) != 0) {
                return nullptr;
            }
            return adapted;
        }
        if (frame.format != CameraPixelFormat::Nv12) {
            return convert_frame(frame);
        }
        if (!needs_adapt) {
            auto input = nv12_convert_pool_.CreateNV12Buffer(frame.width, frame.height);
            if (!input || libyuv::NV12Copy(frame.planes[0],
                                           frame.strides[0],
                                           frame.planes[1],
                                           frame.strides[1],
                                           input->MutableDataY(),
                                           input->StrideY(),
                                           input->MutableDataUV(),
                                           input->StrideUV(),
                                           frame.width,
                                           frame.height) != 0) {
                return nullptr;
            }
            return input;
        }
        if (adaptation.width <= 0 || adaptation.height <= 0 || adaptation.crop_width <= 0 ||
            adaptation.crop_height <= 0 || adaptation.crop_x < 0 || adaptation.crop_y < 0 ||
            adaptation.crop_x + adaptation.crop_width > frame.width ||
            adaptation.crop_y + adaptation.crop_height > frame.height) {
            return nullptr;
        }
        auto adapted = nv12_adapt_pool_.CreateNV12Buffer(adaptation.width, adaptation.height);
        if (!adapted) {
            return nullptr;
        }
        const int crop_x = (adaptation.crop_x / 2) * 2;
        const int crop_y = (adaptation.crop_y / 2) * 2;
        const uint8_t* src_y = frame.planes[0] + static_cast<size_t>(crop_y) * static_cast<size_t>(frame.strides[0]) +
                               static_cast<size_t>(crop_x);
        const uint8_t* src_uv = frame.planes[1] +
                                static_cast<size_t>(crop_y / 2) * static_cast<size_t>(frame.strides[1]) +
                                static_cast<size_t>(crop_x);
        if (libyuv::NV12Scale(src_y,
                              frame.strides[0],
                              src_uv,
                              frame.strides[1],
                              adaptation.crop_width,
                              adaptation.crop_height,
                              adapted->MutableDataY(),
                              adapted->StrideY(),
                              adapted->MutableDataUV(),
                              adapted->StrideUV(),
                              adaptation.width,
                              adaptation.height,
                              libyuv::kFilterBox) != 0) {
            return nullptr;
        }
        return adapted;
    }

    std::optional<VideoSource::Adaptation> VideoSource::adapt_frame(int width, int height, int64_t timestamp_us) {
        Adaptation adaptation;
        if (!AdaptFrame(width,
                        height,
                        timestamp_us,
                        &adaptation.width,
                        &adaptation.height,
                        &adaptation.crop_width,
                        &adaptation.crop_height,
                        &adaptation.crop_x,
                        &adaptation.crop_y)) {
            return std::nullopt;
        }
        return adaptation;
    }

    bool VideoSource::publish_frame(const webrtc::scoped_refptr<webrtc::VideoFrameBuffer>& input,
                                    const Adaptation& adaptation,
                                    int64_t timestamp_us,
                                    int rotation,
                                    const std::optional<webrtc::ColorSpace>& color_space,
                                    FrameFailure* failure) {
        if (failure)
            *failure = FrameFailure::Conversion;
        webrtc::scoped_refptr<webrtc::VideoFrameBuffer> output = input;
        if (adaptation.crop_x != 0 || adaptation.crop_y != 0 || adaptation.crop_width != input->width() ||
            adaptation.crop_height != input->height() || adaptation.width != input->width() ||
            adaptation.height != input->height()) {
            if (input->type() == webrtc::VideoFrameBuffer::Type::kNative) {
                output = input->CropAndScale(adaptation.crop_x,
                                             adaptation.crop_y,
                                             adaptation.crop_width,
                                             adaptation.crop_height,
                                             adaptation.width,
                                             adaptation.height);
                if (!output) {
                    return false;
                }
            } else if (input->type() == webrtc::VideoFrameBuffer::Type::kNV12) {
                const auto* nv12 = input->GetNV12();
                auto adapted = nv12 ? nv12_adapt_pool_.CreateNV12Buffer(adaptation.width, adaptation.height) : nullptr;
                if (!adapted) {
                    if (failure && nv12)
                        *failure = FrameFailure::NoBuffer;
                    return false;
                }
                adapted->CropAndScaleFrom(*nv12,
                                          adaptation.crop_x,
                                          adaptation.crop_y,
                                          adaptation.crop_width,
                                          adaptation.crop_height);
                output = std::move(adapted);
            } else {
                const auto* i420 = input->GetI420();
                auto adapted = i420 ? adapt_pool_.CreateI420Buffer(adaptation.width, adaptation.height) : nullptr;
                if (!adapted) {
                    if (failure && i420)
                        *failure = FrameFailure::NoBuffer;
                    return false;
                }
                adapted->CropAndScaleFrom(*i420,
                                          adaptation.crop_x,
                                          adaptation.crop_y,
                                          adaptation.crop_width,
                                          adaptation.crop_height);
                output = std::move(adapted);
            }
        }

        OnFrame(webrtc::VideoFrame::Builder()
                    .set_video_frame_buffer(output)
                    .set_timestamp_us(timestamp_us)
                    .set_rotation(to_rotation(rotation))
                    .set_color_space(color_space)
                    .set_content_type(is_screencast() ? webrtc::VideoContentType::SCREENSHARE
                                                      : webrtc::VideoContentType::UNSPECIFIED)
                    .build());
        return true;
    }

} // namespace driscord::media::detail
