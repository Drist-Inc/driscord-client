#pragma once
#include <QCameraFormat>
#include <QImage>
#include <QList>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <optional>

#include "media/video/camera/frame.hpp"
#include "media/video/camera/mode.hpp"

namespace camera_frames {

    std::optional<driscord::media::CameraPixelFormat> pixelFormat(QVideoFrameFormat::PixelFormat format);

    std::optional<driscord::media::CameraFrameView> view(const QVideoFrame& mapped);

    std::optional<driscord::media::CameraFrameView> viewOfImage(const QImage& image, QImage& converted);

    driscord::media::CameraModeFormat modeFormat(QVideoFrameFormat::PixelFormat format);

    QCameraFormat pickFormat(const QList<QCameraFormat>& formats);

} // namespace camera_frames
