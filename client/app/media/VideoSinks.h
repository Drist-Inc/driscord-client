#pragma once
#include "media/GuidedCameraFrame.h"
#include "media/types.hpp"
#include <QMutex>
#include <QObject>
#include <QString>
#include <QVideoFrame>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <variant>

class QRhi;

class VideoSinks : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(VideoSinks)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(bool webPictureInPictureAvailable READ webPictureInPictureAvailable CONSTANT)
public:
    static inline const QString kSelfCamera = QStringLiteral("cam:self");
    [[nodiscard]] static QString cameraId(const QString& key);

    explicit VideoSinks(QObject* parent = nullptr);
    ~VideoSinks() override;

    Q_INVOKABLE void registerSink(const QString& id, QObject* sink);
    Q_INVOKABLE void unregisterSink(const QString& id, QObject* sink);
    [[nodiscard]] bool webPictureInPictureAvailable() const;
    Q_INVOKABLE bool openWebPictureInPicture(const QString& id);
    [[nodiscard]] bool hasSink(const QString& id);

    [[nodiscard]] static QVideoFrame wrap(const driscord::media::DecodedVideoFrameView& frame);
    [[nodiscard]] static QVideoFrame wrap(const driscord::media::BgraVideoFrameView& frame);
    [[nodiscard]] static QVideoFrame wrap(const driscord::media::GpuVideoFrameView& frame);
    [[nodiscard]] static std::optional<int64_t> renderAdapter(QRhi& rhi);
    void show(const QString& id, const driscord::media::DecodedVideoFrameView& frame);
    void show(const QString& id, const driscord::media::BgraVideoFrameView& frame);
    void show(const QString& id, const driscord::media::GpuVideoFrameView& frame);
    void show(const QString& id, const driscord::media::VideoFrameView& frame);
    void show(const QString& id, const QVideoFrame& frame);
    void show(const QString& id, const GuidedCameraFrame& frame);
    [[nodiscard]] bool supportsGuidedCamera(const QString& id) const noexcept;
    [[nodiscard]] std::shared_ptr<const std::atomic<bool>> selfCameraGuidedFlag() const noexcept;
    void clear(const QString& id);
    void hold(const QString& id, const driscord::media::BgraVideoFrameView& frame);
    void forget(const QString& id);
    void reset();

private:
    using PendingFrame = std::variant<driscord::media::VideoFrameView, QVideoFrame, GuidedCameraFrame>;
    template<typename View>
    void showView(const QString& id, const View& view);
    void enqueue(const QString& id, PendingFrame frame);
    void deliverPending();
    template<typename Prepare>
    void deliver(const QString& id, Prepare prepare, bool local, bool discardPending);
    void deliverGuided(const QString& id, const GuidedCameraFrame& frame, bool discardPending);
    void updateSelfCameraGuidedLocked();
    void refreshSelfCameraGuided();
    void onSinkDestroyed(QObject* sink);

    QMutex m_mutex;
    std::shared_ptr<std::atomic<bool>> m_selfCameraGuided = std::make_shared<std::atomic<bool>>(false);
    struct Frames;
    std::unique_ptr<Frames> m_frames;
};
