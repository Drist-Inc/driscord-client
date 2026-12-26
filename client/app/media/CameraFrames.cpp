#include "media/CameraFrames.h"
#include <algorithm>
#include <vector>

namespace camera_frames {

    using driscord::media::CameraFrameView;
    using driscord::media::CameraMode;
    using driscord::media::CameraModeFormat;
    using driscord::media::CameraPixelFormat;

    std::optional<CameraPixelFormat> pixelFormat(QVideoFrameFormat::PixelFormat format) {
        switch (format) {
            case QVideoFrameFormat::Format_YUV420P:
                return CameraPixelFormat::I420;
            case QVideoFrameFormat::Format_YV12:
                return CameraPixelFormat::Yv12;
            case QVideoFrameFormat::Format_NV12:
                return CameraPixelFormat::Nv12;
            case QVideoFrameFormat::Format_NV21:
                return CameraPixelFormat::Nv21;
            case QVideoFrameFormat::Format_YUYV:
                return CameraPixelFormat::Yuy2;
            case QVideoFrameFormat::Format_UYVY:
                return CameraPixelFormat::Uyvy;
            case QVideoFrameFormat::Format_BGRA8888:
            case QVideoFrameFormat::Format_BGRA8888_Premultiplied:
            case QVideoFrameFormat::Format_BGRX8888:
                return CameraPixelFormat::Bgra;
            case QVideoFrameFormat::Format_RGBA8888:
            case QVideoFrameFormat::Format_RGBX8888:
                return CameraPixelFormat::Rgba;
            case QVideoFrameFormat::Format_ARGB8888:
            case QVideoFrameFormat::Format_ARGB8888_Premultiplied:
            case QVideoFrameFormat::Format_XRGB8888:
                return CameraPixelFormat::Argb;
            case QVideoFrameFormat::Format_ABGR8888:
            case QVideoFrameFormat::Format_XBGR8888:
                return CameraPixelFormat::Abgr;
            default:
                return std::nullopt;
        }
    }

    std::optional<CameraFrameView> view(const QVideoFrame& mapped) {
        if (!mapped.isMapped())
            return std::nullopt;
        if (mapped.pixelFormat() == QVideoFrameFormat::Format_Jpeg) {
            CameraFrameView jpeg;
            jpeg.format = CameraPixelFormat::Mjpeg;
            jpeg.width = mapped.width();
            jpeg.height = mapped.height();
            jpeg.planes[0] = mapped.bits(0);
            jpeg.plane_sizes[0] = static_cast<size_t>(std::max(0, mapped.mappedBytes(0)));
            jpeg.rotation = static_cast<int>(mapped.rotation());
            return jpeg;
        }
        const auto format = pixelFormat(mapped.pixelFormat());
        if (!format)
            return std::nullopt;
        CameraFrameView result;
        result.format = *format;
        result.width = mapped.width();
        result.height = mapped.height();
        const int planes = std::min(mapped.planeCount(), static_cast<int>(result.planes.size()));
        for (int plane = 0; plane < planes; ++plane) {
            const auto index = static_cast<size_t>(plane);
            result.planes[index] = mapped.bits(plane);
            result.strides[index] = mapped.bytesPerLine(plane);
            result.plane_sizes[index] = static_cast<size_t>(std::max(0, mapped.mappedBytes(plane)));
        }
        result.rotation = static_cast<int>(mapped.rotation());
        return result;
    }

    std::optional<CameraFrameView> viewOfImage(const QImage& image, QImage& converted) {
        if (image.isNull())
            return std::nullopt;
        CameraFrameView result;
        switch (image.format()) {
            case QImage::Format_RGB32:
            case QImage::Format_ARGB32:
            case QImage::Format_ARGB32_Premultiplied:
                result.format = CameraPixelFormat::Bgra;
                break;
            case QImage::Format_RGBX8888:
            case QImage::Format_RGBA8888:
            case QImage::Format_RGBA8888_Premultiplied:
                result.format = CameraPixelFormat::Rgba;
                break;
            default:
                converted = image.convertToFormat(QImage::Format_RGBA8888);
                result.format = CameraPixelFormat::Rgba;
                break;
        }
        const QImage& source = converted.isNull() ? image : converted;
        result.width = source.width();
        result.height = source.height();
        result.planes[0] = source.constBits();
        result.strides[0] = static_cast<int>(source.bytesPerLine());
        result.plane_sizes[0] = static_cast<size_t>(source.sizeInBytes());
        return result;
    }

    CameraModeFormat modeFormat(QVideoFrameFormat::PixelFormat format) {
        if (pixelFormat(format))
            return CameraModeFormat::Raw;
        return format == QVideoFrameFormat::Format_Jpeg ? CameraModeFormat::Jpeg : CameraModeFormat::Other;
    }

    QCameraFormat pickFormat(const QList<QCameraFormat>& formats) {
        std::vector<CameraMode> modes;
        modes.reserve(static_cast<size_t>(formats.size()));
        for (const auto& format : formats) {
            modes.push_back({
                .format = modeFormat(format.pixelFormat()),
                .width = format.resolution().width(),
                .height = format.resolution().height(),
                .max_fps = format.maxFrameRate(),
            });
        }
        const auto index = driscord::media::pick_camera_mode(modes);
        return index ? formats[static_cast<qsizetype>(*index)] : QCameraFormat();
    }

} // namespace camera_frames
