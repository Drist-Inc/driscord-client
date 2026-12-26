#pragma once

#include "media/VideoFrameTarget.h"
#include "media/VideoSinks.h"

#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QSize>
#include <QString>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoSink>
#include <algorithm>
#include <cstring>

class MockVideoSinks final : public QObject {
    Q_OBJECT

public:
    Q_INVOKABLE void registerSink(const QString& id, QObject* sink) {
        if (sink != nullptr &&
            (qobject_cast<VideoFrameTarget*>(sink) != nullptr || qobject_cast<QVideoSink*>(sink) != nullptr)) {
            sinks_[id].append(sink);
        }
        emit sinksChanged();
    }
    Q_INVOKABLE void unregisterSink(const QString& id, QObject* sink) {
        sinks_[id].removeAll(sink);
        deliver(sink, QVideoFrame());
        emit sinksChanged();
    }
    Q_INVOKABLE int sinkCount(const QString& id) {
        auto& sinks = sinks_[id];
        sinks.removeAll(nullptr);
        return static_cast<int>(sinks.size());
    }
    Q_INVOKABLE bool pushFrame(const QString& id, int width, int height, int luma = 235) {
        QVideoFrameFormat format(QSize(width, height), QVideoFrameFormat::Format_YUV420P);
        format.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        format.setColorTransfer(QVideoFrameFormat::ColorTransfer_BT709);
        format.setColorRange(QVideoFrameFormat::ColorRange_Video);
        QVideoFrame frame(format);
        if (!frame.map(QVideoFrame::WriteOnly))
            return false;
        std::memset(frame.bits(0), std::clamp(luma, 0, 255), frame.mappedBytes(0));
        std::memset(frame.bits(1), 128, frame.mappedBytes(1));
        std::memset(frame.bits(2), 128, frame.mappedBytes(2));
        frame.unmap();
        for (const auto& sink : sinks_.value(id)) {
            if (sink)
                deliver(sink.data(), frame);
        }
        return true;
    }

    Q_INVOKABLE bool pushBgraFrame(const QString& id, int width, int height, const QColor& color) {
        auto image = std::make_shared<QImage>(width, height, QImage::Format_RGB32);
        image->fill(color);
        const auto frame =
            VideoSinks::wrap(driscord::media::BgraVideoFrameView{.data = image->constBits(),
                                                                 .stride = static_cast<int>(image->bytesPerLine()),
                                                                 .width = width,
                                                                 .height = height,
                                                                 .keep_alive = image});
        for (const auto& sink : sinks_.value(id)) {
            if (sink)
                deliver(sink.data(), frame);
        }
        return frame.isValid();
    }

    Q_INVOKABLE bool recaptureFrame(const QString& id, QQuickItem* item) {
        const auto grab = item->grabToImage();
        if (!grab)
            return false;
        QObject::connect(
            grab.data(),
            &QQuickItemGrabResult::ready,
            this,
            [this, id, grab] {
                auto image = std::make_shared<QImage>(grab->image().convertToFormat(QImage::Format_RGB32));
                const auto frame = VideoSinks::wrap(
                    driscord::media::BgraVideoFrameView{.data = image->constBits(),
                                                        .stride = static_cast<int>(image->bytesPerLine()),
                                                        .width = image->width(),
                                                        .height = image->height(),
                                                        .keep_alive = image});
                for (const auto& sink : sinks_.value(id)) {
                    if (sink)
                        deliver(sink.data(), frame);
                }
                emit frameRecaptured();
            },
            Qt::SingleShotConnection);
        return true;
    }

    void reset() {
        sinks_.clear();
        emit sinksChanged();
    }

signals:
    void sinksChanged();
    void frameRecaptured();

private:
    static void deliver(QObject* target, const QVideoFrame& frame) {
        if (auto* direct = qobject_cast<VideoFrameTarget*>(target))
            direct->setVideoFrame(frame);
        else if (auto* videoSink = qobject_cast<QVideoSink*>(target))
            videoSink->setVideoFrame(frame);
    }

    QHash<QString, QList<QPointer<QObject>>> sinks_;
};
