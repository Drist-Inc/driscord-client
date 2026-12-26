#pragma once

#include "media/VideoShaderCatalog.h"
#include <QRectF>
#include <QSGMaterial>
#include <QSGTexture>
#include <QVideoFrame>
#include <QtMultimedia/private/qhwvideobuffer_p.h>
#include <array>
#include <cstdint>

class QRhi;
class QRhiResourceUpdateBatch;
class QRhiTexture;

class RhiPlaneTexture final : public QSGTexture {
public:
    RhiPlaneTexture();

    void setRhiTexture(QRhiTexture* texture) noexcept;

    qint64 comparisonKey() const override;
    QRhiTexture* rhiTexture() const override;
    QSize textureSize() const override;
    bool hasAlphaChannel() const override;
    bool hasMipmaps() const override;

private:
    QRhiTexture* m_texture = nullptr;
};

class FusedVideoMaterial final : public QSGMaterial {
public:
    explicit FusedVideoMaterial(VideoShaderVariant variant);
    ~FusedVideoMaterial() override;

    QSGMaterialType* type() const override;
    QSGMaterialShader* createShader(QSGRendererInterface::RenderMode renderMode) const override;
    int compare(const QSGMaterial* other) const override;

    [[nodiscard]] VideoShaderVariant variant() const noexcept { return m_variant; }
    [[nodiscard]] QRectF texRect() const noexcept { return m_texRect; }

    void setFrame(const QVideoFrame& frame, uint64_t frameSerial, const QRectF& texRect);
    void adoptTextures(QVideoFrameTexturesUPtr textures);
    [[nodiscard]] QVideoFrameTexturesUPtr takeTextures();

    bool ensureTexturesUploaded(QRhi* rhi, QRhiResourceUpdateBatch* rub);
    [[nodiscard]] QSGTexture* planeTexture(int plane) noexcept;

private:
    VideoShaderVariant m_variant = VideoShaderVariant::Unsupported;
    QVideoFrame m_frame;
    uint64_t m_frameSerial = 0;
    uint64_t m_uploadedSerial = 0;
    QRectF m_texRect{0.0, 0.0, 1.0, 1.0};
    QVideoFrameTexturesUPtr m_textures;
    std::array<RhiPlaneTexture, 3> m_planeWrappers;
};
