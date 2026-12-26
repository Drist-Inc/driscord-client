#include "media/FusedVideoOutput.h"

#include "media/FusedVideoMaterial.h"
#include "third_party/libyuv/include/libyuv/convert_argb.h"
#include <QImage>
#include <QMetaObject>
#include <QQuickWindow>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGImageNode>
#include <QSGTexture>
#include <QScopeGuard>
#include <QtMultimedia/private/qvideotexturehelper_p.h>
#include <algorithm>
#include <optional>
#include <rhi/qrhi.h>

namespace {
    QImage softwareImage(QVideoFrame& frame) {
        // Qt can run toImage() through llvmpipe even on a software scene graph.
        const auto format = frame.surfaceFormat();
        const bool nv12 = frame.pixelFormat() == QVideoFrameFormat::Format_NV12;
        if ((!nv12 && frame.pixelFormat() != QVideoFrameFormat::Format_YUV420P) ||
            frame.handleType() != QVideoFrame::NoHandle || format.isMirrored() ||
            format.rotation() != QtVideo::Rotation::None)
            return frame.toImage();

        const bool full = format.colorRange() == QVideoFrameFormat::ColorRange_Full;
        const libyuv::YuvConstants* matrix = nullptr;
        switch (format.colorSpace()) {
            case QVideoFrameFormat::ColorSpace_BT709:
                matrix = full ? &libyuv::kYuvF709Constants : &libyuv::kYuvH709Constants;
                break;
            case QVideoFrameFormat::ColorSpace_BT601:
                matrix = full ? &libyuv::kYuvJPEGConstants : &libyuv::kYuvI601Constants;
                break;
            case QVideoFrameFormat::ColorSpace_BT2020:
                matrix = full ? &libyuv::kYuvV2020Constants : &libyuv::kYuv2020Constants;
                break;
            default:
                return frame.toImage();
        }

        if (!frame.map(QVideoFrame::ReadOnly))
            return {};
        const auto unmap = qScopeGuard([&frame] { frame.unmap(); });
        QImage image(frame.size(), QImage::Format_RGB32);
        if (image.isNull())
            return {};
        const int stride = static_cast<int>(image.bytesPerLine());
        const int rc = nv12 ? libyuv::NV12ToARGBMatrix(frame.bits(0),
                                                       frame.bytesPerLine(0),
                                                       frame.bits(1),
                                                       frame.bytesPerLine(1),
                                                       image.bits(),
                                                       stride,
                                                       matrix,
                                                       frame.width(),
                                                       frame.height())
                            : libyuv::I420ToARGBMatrix(frame.bits(0),
                                                       frame.bytesPerLine(0),
                                                       frame.bits(1),
                                                       frame.bytesPerLine(1),
                                                       frame.bits(2),
                                                       frame.bytesPerLine(2),
                                                       image.bits(),
                                                       stride,
                                                       matrix,
                                                       frame.width(),
                                                       frame.height());
        if (rc != 0)
            return {};
        return image;
    }

    class FusedVideoNode final : public QSGGeometryNode {
    public:
        explicit FusedVideoNode(VideoShaderVariant variant)
            : m_geometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4) {
            setGeometry(&m_geometry);
            setMaterial(new FusedVideoMaterial(variant));
            setFlag(QSGNode::OwnsMaterial, true);
        }

        [[nodiscard]] FusedVideoMaterial* videoMaterial() const noexcept {
            return static_cast<FusedVideoMaterial*>(material());
        }

        void switchVariant(VideoShaderVariant variant) {
            auto* previous = videoMaterial();
            QVideoFrameTexturesUPtr recycled = previous ? previous->takeTextures() : nullptr;
            auto* next = new FusedVideoMaterial(variant);
            if (recycled)
                next->adoptTextures(std::move(recycled));
            setMaterial(next);
            markDirty(QSGNode::DirtyMaterial);
        }

        void updateQuad(const QRectF& rect) {
            if (m_lastRect == rect)
                return;
            m_lastRect = rect;
            QSGGeometry::updateTexturedRectGeometry(&m_geometry, rect, QRectF(0.0, 0.0, 1.0, 1.0));
            markDirty(QSGNode::DirtyGeometry);
        }

    private:
        QSGGeometry m_geometry;
        QRectF m_lastRect;
    };

    class GuidedCameraNode final : public QSGGeometryNode {
    public:
        GuidedCameraNode()
            : m_geometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4) {
            setGeometry(&m_geometry);
            setMaterial(new GuidedCameraMaterial());
            setFlag(QSGNode::OwnsMaterial, true);
        }

        [[nodiscard]] GuidedCameraMaterial* guidedMaterial() const noexcept {
            return static_cast<GuidedCameraMaterial*>(material());
        }

        void updateQuad(const QRectF& rect) {
            if (m_lastRect == rect)
                return;
            m_lastRect = rect;
            QSGGeometry::updateTexturedRectGeometry(&m_geometry, rect, QRectF(0.0, 0.0, 1.0, 1.0));
            markDirty(QSGNode::DirtyGeometry);
        }

    private:
        QSGGeometry m_geometry;
        QRectF m_lastRect;
    };

    VideoShaderVariant resolveVariantForRhi(const QVideoFrameFormat& format, QRhi* rhi) noexcept {
        if (!rhi)
            return selectVideoShaderVariant(format);

        const auto* desc = QVideoTextureHelper::textureDescription(format.pixelFormat());
        if (!desc)
            return VideoShaderVariant::Unsupported;

        const QRhiTexture::Format p0 = desc->nplanes > 0 ? desc->rhiTextureFormat(0, rhi) : QRhiTexture::UnknownFormat;
        const QRhiTexture::Format p1 = desc->nplanes > 1 ? desc->rhiTextureFormat(1, rhi) : QRhiTexture::UnknownFormat;
        const QRhiTexture::Format p2 = desc->nplanes > 2 ? desc->rhiTextureFormat(2, rhi) : QRhiTexture::UnknownFormat;
        return selectVideoShaderVariant(format, p0, p1, p2);
    }
} // namespace

FusedVideoOutput::FusedVideoOutput(QQuickItem* parent)
    : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
}

FusedVideoOutput::~FusedVideoOutput() = default;

QVideoSink* FusedVideoOutput::videoSink() {
    if (!m_videoSink) {
        m_videoSink = new QVideoSink(this);
        connect(m_videoSink, &QVideoSink::videoFrameChanged, this, &FusedVideoOutput::setVideoFrame);
    }
    return m_videoSink;
}

void FusedVideoOutput::setFillMode(FillMode mode) {
    if (m_fillMode == mode)
        return;
    m_fillMode = mode;
    updateGeometryRects();
    emit fillModeChanged();
    update();
}

QString FusedVideoOutput::activeShaderVariant() const { return videoShaderVariantName(m_activeVariant); }

void FusedVideoOutput::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        updateGeometryRects();
        update();
    }
}

void FusedVideoOutput::setVideoFrame(const QVideoFrame& frame) {
    m_guidedFrame.reset();
    m_frame = frame;
    ++m_frameSerial;

    if (frame.isValid()) {
        const QVideoFrameFormat fmt = frame.surfaceFormat();
        const VideoShaderVariant nextVariant = selectVideoShaderVariant(fmt);
        if (nextVariant != m_activeVariant) {
            m_activeVariant = nextVariant;
            emit activeShaderVariantChanged();
        }
        updateGeometryRects(&fmt);
    } else {
        if (m_activeVariant != VideoShaderVariant::Unsupported) {
            m_activeVariant = VideoShaderVariant::Unsupported;
            emit activeShaderVariantChanged();
        }
        updateGeometryRects(nullptr);
    }

    emit videoFrameChanged();
    update();
}

void FusedVideoOutput::setGuidedCameraFrame(const GuidedCameraFrame& frame) {
    if (frame.effect == GuidedCameraFrame::Effect::Off) {
        setVideoFrame(frame.foreground);
        return;
    }
    // Never expose raw uncomposited foreground if guided payload is incomplete or QRhi R16F is unavailable.
    if (!frame.coeffsAR16f || !frame.coeffsBR16f || frame.background.isNull() ||
        !m_rhiSupportsGuided.load(std::memory_order_acquire)) {
        return;
    }
    m_guidedFrame = frame;
    m_frame = frame.foreground;
    ++m_frameSerial;

    if (m_frame.isValid()) {
        const QVideoFrameFormat fmt = m_frame.surfaceFormat();
        const VideoShaderVariant nextVariant = selectVideoShaderVariant(fmt);
        if (nextVariant != m_activeVariant) {
            m_activeVariant = nextVariant;
            emit activeShaderVariantChanged();
        }
        updateGeometryRects(&fmt);
    } else {
        m_guidedFrame.reset();
        if (m_activeVariant != VideoShaderVariant::Unsupported) {
            m_activeVariant = VideoShaderVariant::Unsupported;
            emit activeShaderVariantChanged();
        }
        updateGeometryRects(nullptr);
    }

    emit videoFrameChanged();
    update();
}

bool FusedVideoOutput::supportsGuidedCamera() const noexcept {
    return m_rhiSupportsGuided.load(std::memory_order_acquire);
}

void FusedVideoOutput::setGuidedSupportListener(std::function<void()> onChanged) {
    m_guidedSupportListener = std::move(onChanged);
}

void FusedVideoOutput::updateGeometryRects(const QVideoFrameFormat* cachedFormat) {
    QRectF nextSource;
    if (m_frame.isValid()) {
        std::optional<QVideoFrameFormat> ownedFmt;
        if (!cachedFormat)
            ownedFmt.emplace(m_frame.surfaceFormat());
        const QVideoFrameFormat& fmt = cachedFormat ? *cachedFormat : *ownedFmt;
        const QRect viewport = fmt.viewport();
        if (viewport.isValid() && !viewport.isEmpty())
            nextSource = QRectF(viewport);
        else
            nextSource = QRectF(QPointF(0.0, 0.0), QSizeF(m_frame.size()));
    }

    const QSizeF itemSize(width(), height());
    if (nextSource == m_sourceRect && itemSize == m_lastItemSize && m_fillMode == m_lastFillMode)
        return;

    m_lastItemSize = itemSize;
    m_lastFillMode = m_fillMode;

    QRectF nextContent;
    if (!nextSource.isEmpty() && itemSize.width() > 0.0 && itemSize.height() > 0.0) {
        if (m_fillMode == Stretch) {
            nextContent = QRectF(QPointF(0.0, 0.0), itemSize);
        } else {
            const Qt::AspectRatioMode aspectMode =
                m_fillMode == PreserveAspectCrop ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
            const QSizeF scaled = nextSource.size().scaled(itemSize, aspectMode);
            const qreal x = (itemSize.width() - scaled.width()) * 0.5;
            const qreal y = (itemSize.height() - scaled.height()) * 0.5;
            nextContent = QRectF(x, y, scaled.width(), scaled.height());
        }
    }

    const QSize nextVideoSize = nextSource.isEmpty() ? QSize() : nextSource.size().toSize();
    const bool hadFrame = hasFrame();
    if (nextVideoSize != m_videoSize) {
        m_videoSize = nextVideoSize;
        emit videoSizeChanged();
    }
    if (hasFrame() != hadFrame)
        emit hasFrameChanged();

    if (nextSource != m_sourceRect) {
        m_sourceRect = nextSource;
        emit sourceRectChanged();
    }
    if (nextContent != m_contentRect) {
        m_contentRect = nextContent;
        emit contentRectChanged();
    }
}

QRectF FusedVideoOutput::computeTextureRect() const noexcept {
    if (!m_frame.isValid())
        return QRectF(0.0, 0.0, 1.0, 1.0);

    const QSize frameSize = m_frame.size();
    if (frameSize.isEmpty())
        return QRectF(0.0, 0.0, 1.0, 1.0);

    const QVideoFrameFormat fmt = m_frame.surfaceFormat();
    QRectF vp = fmt.viewport().isValid() && !fmt.viewport().isEmpty() ? QRectF(fmt.viewport())
                                                                      : QRectF(QPointF(0.0, 0.0), QSizeF(frameSize));

    qreal u0 = vp.x() / static_cast<qreal>(frameSize.width());
    qreal v0 = vp.y() / static_cast<qreal>(frameSize.height());
    qreal uScale = vp.width() / static_cast<qreal>(frameSize.width());
    qreal vScale = vp.height() / static_cast<qreal>(frameSize.height());

    if (m_fillMode == PreserveAspectCrop && width() > 0.0 && height() > 0.0 && vp.width() > 0.0 && vp.height() > 0.0) {
        const qreal itemAspect = width() / height();
        const qreal videoAspect = vp.width() / vp.height();
        if (videoAspect > itemAspect) {
            const qreal visibleFraction = itemAspect / videoAspect;
            u0 += uScale * (1.0 - visibleFraction) * 0.5;
            uScale *= visibleFraction;
        } else if (videoAspect < itemAspect) {
            const qreal visibleFraction = videoAspect / itemAspect;
            v0 += vScale * (1.0 - visibleFraction) * 0.5;
            vScale *= visibleFraction;
        }
    }

    if (fmt.scanLineDirection() == QVideoFrameFormat::BottomToTop) {
        v0 += vScale;
        vScale = -vScale;
    }

    return QRectF(u0, v0, uScale, vScale);
}

QRectF FusedVideoOutput::computeSoftwareSourceRect(const QSize& imageSize) const noexcept {
    if (!m_frame.isValid() || imageSize.isEmpty())
        return {};

    const QVideoFrameFormat fmt = m_frame.surfaceFormat();
    QRectF vp = fmt.viewport().isValid() && !fmt.viewport().isEmpty() ? QRectF(fmt.viewport())
                                                                      : QRectF(QPointF(0.0, 0.0), QSizeF(imageSize));

    if (m_fillMode == PreserveAspectCrop && width() > 0.0 && height() > 0.0 && vp.width() > 0.0 && vp.height() > 0.0) {
        const qreal itemAspect = width() / height();
        const qreal videoAspect = vp.width() / vp.height();
        if (videoAspect > itemAspect) {
            const qreal visibleWidth = vp.width() * (itemAspect / videoAspect);
            vp.setX(vp.x() + (vp.width() - visibleWidth) * 0.5);
            vp.setWidth(visibleWidth);
        } else if (videoAspect < itemAspect) {
            const qreal visibleHeight = vp.height() * (videoAspect / itemAspect);
            vp.setY(vp.y() + (vp.height() - visibleHeight) * 0.5);
            vp.setHeight(visibleHeight);
        }
    }

    return vp;
}

QSGNode* FusedVideoOutput::updateSoftwarePaintNode(QSGNode* oldNode) {
    if (m_paintNodeKind != PaintNodeKind::Software) {
        delete oldNode;
        oldNode = nullptr;
        m_paintNodeKind = PaintNodeKind::None;
        m_preparedSerial = 0;
        m_softwareImageSize = {};
    }

    auto* node = static_cast<QSGImageNode*>(oldNode);
    if (!node || m_preparedSerial != m_frameSerial) {
        const QImage image = window()->rhi() ? m_frame.toImage() : softwareImage(m_frame);
        if (image.isNull()) {
            delete node;
            m_paintNodeKind = PaintNodeKind::None;
            m_preparedSerial = 0;
            m_softwareImageSize = {};
            return nullptr;
        }

        QSGTexture* texture = window()->createTextureFromImage(image);
        if (!texture) {
            delete node;
            m_paintNodeKind = PaintNodeKind::None;
            m_preparedSerial = 0;
            m_softwareImageSize = {};
            return nullptr;
        }

        if (!node) {
            node = window()->createImageNode();
            if (!node) {
                delete texture;
                m_paintNodeKind = PaintNodeKind::None;
                m_preparedSerial = 0;
                m_softwareImageSize = {};
                return nullptr;
            }
            node->setOwnsTexture(true);
            node->setFiltering(QSGTexture::Linear);
        }

        node->setTexture(texture);
        m_preparedSerial = m_frameSerial;
        m_softwareImageSize = image.size();
    }

    const bool bottomToTop = m_frame.surfaceFormat().scanLineDirection() == QVideoFrameFormat::BottomToTop;
    node->setRect(m_fillMode == PreserveAspectCrop ? boundingRect() : m_contentRect);
    node->setSourceRect(computeSoftwareSourceRect(m_softwareImageSize));
    node->setTextureCoordinatesTransform(bottomToTop ? QSGImageNode::MirrorVertically : QSGImageNode::NoTransform);
    m_paintNodeKind = PaintNodeKind::Software;
    return node;
}

QSGNode* FusedVideoOutput::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* /*updatePaintNodeData*/) {
    if (!oldNode) {
        m_paintNodeKind = PaintNodeKind::None;
        m_preparedSerial = 0;
        m_softwareImageSize = {};
    }

    QQuickWindow* win = window();
    if (!win || !m_frame.isValid() || m_contentRect.isEmpty()) {
        delete oldNode;
        m_paintNodeKind = PaintNodeKind::None;
        m_preparedSerial = 0;
        m_softwareImageSize = {};
        return nullptr;
    }

    QRhi* rhi = win->rhi();
    const bool guidedSupported = rhi != nullptr && supportsCameraGuidedComposite(rhi);
    const bool prevSupported = m_rhiSupportsGuided.exchange(guidedSupported, std::memory_order_acq_rel);
    if (prevSupported != guidedSupported) {
        QMetaObject::invokeMethod(
            this,
            [this, guidedSupported] {
                if (m_guidedSupportListener)
                    m_guidedSupportListener();
                emit guidedCameraSupportChanged(guidedSupported);
            },
            Qt::QueuedConnection);
    }

    if (m_guidedFrame && m_guidedFrame->effect != GuidedCameraFrame::Effect::Off) {
        // Privacy guard: if QRhi R16F became unavailable, keep the last composed node rather than
        // revealing the raw uncomposited foreground; the next frame will use the CPU compositor.
        if (!guidedSupported)
            return oldNode;

        if (m_paintNodeKind != PaintNodeKind::GuidedCamera) {
            delete oldNode;
            oldNode = nullptr;
            m_paintNodeKind = PaintNodeKind::None;
            m_preparedSerial = 0;
            m_softwareImageSize = {};
        }

        auto* node = static_cast<GuidedCameraNode*>(oldNode);
        bool materialUpdated = false;
        if (!node) {
            node = new GuidedCameraNode();
            materialUpdated = true;
        }
        node->updateQuad(m_fillMode == PreserveAspectCrop ? boundingRect() : m_contentRect);
        const QRectF texRect = computeTextureRect();
        if (materialUpdated || m_preparedSerial != m_frameSerial || node->guidedMaterial()->texRect() != texRect) {
            node->guidedMaterial()->setGuidedFrame(*m_guidedFrame, m_frameSerial, texRect);
            node->markDirty(QSGNode::DirtyMaterial);
            m_preparedSerial = m_frameSerial;
        }
        m_paintNodeKind = PaintNodeKind::GuidedCamera;
        return node;
    }

    const VideoShaderVariant variant =
        rhi ? resolveVariantForRhi(m_frame.surfaceFormat(), rhi) : VideoShaderVariant::Unsupported;
    if (!rhi || variant == VideoShaderVariant::Unsupported)
        return updateSoftwarePaintNode(oldNode);

    if (m_paintNodeKind != PaintNodeKind::Fused) {
        delete oldNode;
        oldNode = nullptr;
        m_paintNodeKind = PaintNodeKind::None;
        m_preparedSerial = 0;
        m_softwareImageSize = {};
    }

    auto* node = static_cast<FusedVideoNode*>(oldNode);
    bool materialUpdated = false;
    if (!node) {
        node = new FusedVideoNode(variant);
        materialUpdated = true;
    } else if (node->videoMaterial()->variant() != variant) {
        node->switchVariant(variant);
        materialUpdated = true;
    }

    node->updateQuad(m_fillMode == PreserveAspectCrop ? boundingRect() : m_contentRect);
    const QRectF texRect = computeTextureRect();
    if (materialUpdated || m_preparedSerial != m_frameSerial || node->videoMaterial()->texRect() != texRect) {
        node->videoMaterial()->setFrame(m_frame, m_frameSerial, texRect);
        node->markDirty(QSGNode::DirtyMaterial);
        m_preparedSerial = m_frameSerial;
    }
    m_paintNodeKind = PaintNodeKind::Fused;
    return node;
}
