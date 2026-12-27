#pragma once

#include "media/VideoFrameTarget.h"
#include "media/VideoShaderCatalog.h"
#include <QByteArray>
#include <QImage>
#include <QQuickItem>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVideoFrame>
#include <QVideoSink>
#include <QtQml/qqmlregistration.h>
#include <atomic>
#include <cstdint>
#include <optional>

struct SoftwareVideoBuffer {
    QByteArray scaled;
    QImage image;

    bool prepare(QVideoFrame& frame, QSizeF content);
};

class FusedVideoOutput
    : public QQuickItem
    , public VideoFrameTarget {
    Q_OBJECT
    Q_INTERFACES(VideoFrameTarget)
    QML_NAMED_ELEMENT(FusedVideoOutput)
    Q_PROPERTY(QVideoSink* videoSink READ videoSink CONSTANT)
    Q_PROPERTY(QSize videoSize READ videoSize NOTIFY videoSizeChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged)
    Q_PROPERTY(FillMode fillMode READ fillMode WRITE setFillMode NOTIFY fillModeChanged)
    Q_PROPERTY(qreal cornerRadius READ cornerRadius WRITE setCornerRadius NOTIFY cornerRadiusChanged)
    Q_PROPERTY(qreal softwareZoom READ softwareZoom WRITE setSoftwareZoom NOTIFY softwareZoomChanged)
    Q_PROPERTY(QRectF sourceRect READ sourceRect NOTIFY sourceRectChanged)
    Q_PROPERTY(QRectF contentRect READ contentRect NOTIFY contentRectChanged)
    Q_PROPERTY(QString activeShaderVariant READ activeShaderVariant NOTIFY activeShaderVariantChanged)

public:
    enum FillMode
    {
        Stretch = 0,
        PreserveAspectFit = 1,
        PreserveAspectCrop = 2,
    };
    Q_ENUM(FillMode)

    explicit FusedVideoOutput(QQuickItem* parent = nullptr);
    ~FusedVideoOutput() override;

    [[nodiscard]] QVideoSink* videoSink();
    [[nodiscard]] QSize videoSize() const noexcept { return m_videoSize; }
    [[nodiscard]] bool hasFrame() const noexcept { return m_videoSize.width() > 0 && m_videoSize.height() > 0; }
    [[nodiscard]] FillMode fillMode() const noexcept { return m_fillMode; }
    void setFillMode(FillMode mode);
    [[nodiscard]] qreal cornerRadius() const noexcept { return m_cornerRadius; }
    void setCornerRadius(qreal radius);
    [[nodiscard]] qreal softwareZoom() const noexcept { return m_softwareZoom; }
    void setSoftwareZoom(qreal zoom);
    void setVideoFrame(const QVideoFrame& frame) override;
    void setGuidedCameraFrame(const GuidedCameraFrame& frame) override;
    [[nodiscard]] bool supportsGuidedCamera() const noexcept override;
    void setGuidedSupportListener(std::function<void()> onChanged) override;

    [[nodiscard]] QRectF sourceRect() const noexcept { return m_sourceRect; }
    [[nodiscard]] QRectF contentRect() const noexcept { return m_contentRect; }
    [[nodiscard]] QString activeShaderVariant() const;
    // Render thread only, after scene graph synchronization.
    [[nodiscard]] uint64_t preparedSerial() const noexcept { return m_preparedSerial; }

signals:
    void videoSizeChanged();
    void hasFrameChanged();
    void videoFrameChanged();
    void fillModeChanged();
    void cornerRadiusChanged();
    void softwareZoomChanged();
    void sourceRectChanged();
    void contentRectChanged();
    void activeShaderVariantChanged();
    void guidedCameraSupportChanged(bool supported);

protected:
    void itemChange(ItemChange change, const ItemChangeData& data) override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* updatePaintNodeData) override;

private:
    enum class PaintNodeKind
    {
        None,
        Fused,
        GuidedCamera,
        Software,
        Image,
    };

    void updateGeometryRects(const QVideoFrameFormat* cachedFormat = nullptr);
    [[nodiscard]] QRectF cornerBounds() const;
    [[nodiscard]] QRectF computeTextureRect() const noexcept;
    [[nodiscard]] QRectF computeSoftwareSourceRect(const QSize& imageSize) const noexcept;
    QSGNode* updateSoftwarePaintNode(QSGNode* oldNode, const QRectF& quad);
    QSGNode* updateImageNode(QSGNode* oldNode, const QRectF& quad);

    QVideoSink* m_videoSink = nullptr;
    QVideoFrame m_frame;
    std::optional<GuidedCameraFrame> m_guidedFrame;
    std::atomic<bool> m_rhiSupportsGuided{false};
    std::function<void()> m_guidedSupportListener;
    uint64_t m_frameSerial = 0;
    uint64_t m_preparedSerial = 0;
    qreal m_cornerRadius = 0;
    qreal m_softwareZoom = 1;
    PaintNodeKind m_paintNodeKind = PaintNodeKind::None;
    FillMode m_fillMode = PreserveAspectFit;
    QSize m_videoSize;
    QRectF m_sourceRect;
    QRectF m_contentRect;
    QSizeF m_lastItemSize;
    FillMode m_lastFillMode = PreserveAspectFit;
    VideoShaderVariant m_activeVariant = VideoShaderVariant::Unsupported;
};
