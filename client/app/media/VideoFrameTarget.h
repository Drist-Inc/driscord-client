#pragma once

#include <QObject>
#include <QVideoFrame>

class VideoFrameTarget {
public:
    virtual ~VideoFrameTarget() = default;
    virtual void setVideoFrame(const QVideoFrame& frame) = 0;
};

#define DRISCORD_VIDEO_FRAME_TARGET_IID "org.driscord.client.VideoFrameTarget/1.0"
Q_DECLARE_INTERFACE(VideoFrameTarget, DRISCORD_VIDEO_FRAME_TARGET_IID)
