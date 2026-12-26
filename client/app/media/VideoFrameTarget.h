#pragma once

#include "media/GuidedCameraFrame.h"
#include <QObject>
#include <QVideoFrame>
#include <functional>

class VideoFrameTarget {
public:
    virtual ~VideoFrameTarget() = default;
    virtual void setVideoFrame(const QVideoFrame& frame) = 0;
    virtual void setGuidedCameraFrame(const GuidedCameraFrame& frame) {
        if (frame.effect == GuidedCameraFrame::Effect::Off)
            setVideoFrame(frame.foreground);
    }
    [[nodiscard]] virtual bool supportsGuidedCamera() const noexcept { return false; }
    virtual void setGuidedSupportListener(std::function<void()> /*onChanged*/) {}
};

#define DRISCORD_VIDEO_FRAME_TARGET_IID "org.driscord.client.VideoFrameTarget/1.0"
Q_DECLARE_INTERFACE(VideoFrameTarget, DRISCORD_VIDEO_FRAME_TARGET_IID)
