#include "media/FusedVideoMaterial.h"

#include <QSGMaterialShader>
#include <QtMultimedia/private/qvideotexturehelper_p.h>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <rhi/qrhi.h>

namespace {
    static_assert(offsetof(VideoUniformBlock, qtOpacity) == 80);
    static_assert(offsetof(VideoUniformBlock, cornerRadius) == 84);
    static_assert(offsetof(VideoUniformBlock, itemSize) == 88);
    static_assert(offsetof(VideoUniformBlock, premultiplied) == 96);
    static_assert(offsetof(VideoUniformBlock, texToItem) == 112);
    static_assert(sizeof(VideoUniformBlock) == 128);

    bool carriesAlpha(VideoShaderVariant variant) noexcept {
        return variant == VideoShaderVariant::Bgra || variant == VideoShaderVariant::Rgba;
    }

    QSGMaterialType* materialTypeForVariant(VideoShaderVariant variant) noexcept {
        static std::array<QSGMaterialType, 21> kTypes;
        const auto index = static_cast<size_t>(variant);
        return index < kTypes.size() ? &kTypes[index] : &kTypes[0];
    }

    class FusedVideoMaterialShader final : public QSGMaterialShader {
    public:
        explicit FusedVideoMaterialShader(VideoShaderVariant variant)
            : m_planeCount(videoShaderPlaneCount(variant)) {
            ensureVideoShadersInitialized();
            setShaderFileName(VertexStage, videoVertexShaderPath());
            setShaderFileName(FragmentStage, videoFragmentShaderPath(variant));
        }

        bool updateUniformData(RenderState& state, QSGMaterial* newMaterial, QSGMaterial*) override {
            const auto* mat = static_cast<FusedVideoMaterial*>(newMaterial);
            QByteArray* buf = state.uniformData();
            Q_ASSERT(buf->size() >= static_cast<qsizetype>(sizeof(VideoUniformBlock)));
            auto data = mat->uniforms();
            std::memcpy(data.qtMatrix, state.combinedMatrix().constData(), sizeof(data.qtMatrix));
            data.qtOpacity = state.opacity();
            std::memcpy(buf->data(), &data, sizeof(data));
            return true;
        }

        void updateSampledImage(RenderState& state,
                                int binding,
                                QSGTexture** texture,
                                QSGMaterial* newMaterial,
                                QSGMaterial* /*oldMaterial*/) override {
            auto* mat = static_cast<FusedVideoMaterial*>(newMaterial);
            const int plane = binding - 1;
            if (plane < 0 || plane >= m_planeCount)
                return;

            if (!mat->ensureTexturesUploaded(state.rhi(), state.resourceUpdateBatch()))
                return;

            if (QSGTexture* planeTex = mat->planeTexture(plane))
                *texture = planeTex;
        }

    private:
        int m_planeCount = 0;
    };
} // namespace

RhiPlaneTexture::RhiPlaneTexture() {
    setFiltering(QSGTexture::Linear);
    setHorizontalWrapMode(QSGTexture::ClampToEdge);
    setVerticalWrapMode(QSGTexture::ClampToEdge);
}

void RhiPlaneTexture::setRhiTexture(QRhiTexture* texture) noexcept { m_texture = texture; }

qint64 RhiPlaneTexture::comparisonKey() const { return reinterpret_cast<qintptr>(m_texture); }

QRhiTexture* RhiPlaneTexture::rhiTexture() const { return m_texture; }

QSize RhiPlaneTexture::textureSize() const { return m_texture ? m_texture->pixelSize() : QSize{}; }

bool RhiPlaneTexture::hasAlphaChannel() const { return false; }

bool RhiPlaneTexture::hasMipmaps() const { return false; }

FusedVideoMaterial::FusedVideoMaterial(VideoShaderVariant variant)
    : m_variant(variant) {
    setFlag(Blending, carriesAlpha(variant));
}

FusedVideoMaterial::~FusedVideoMaterial() = default;

QSGMaterialType* FusedVideoMaterial::type() const { return materialTypeForVariant(m_variant); }

QSGMaterialShader* FusedVideoMaterial::createShader(QSGRendererInterface::RenderMode /*renderMode*/) const {
    return new FusedVideoMaterialShader(m_variant);
}

bool FusedVideoMaterial::setCorners(QSizeF itemSize, const QRectF& quad, qreal radius) {
    if (radius <= 0 && m_uniforms.cornerRadius == 0)
        return false;

    const auto r = static_cast<float>(std::min({radius, itemSize.width() / 2, itemSize.height() / 2}));
    setFlag(Blending, r > 0 || carriesAlpha(m_variant));
    m_uniforms.cornerRadius = r;
    m_uniforms.itemSize[0] = static_cast<float>(itemSize.width());
    m_uniforms.itemSize[1] = static_cast<float>(itemSize.height());
    // Undo viewport cropping and bottom-up sampling, then map the drawn quad into the tile.
    const qreal sx = quad.width() / m_texRect.width();
    const qreal sy = quad.height() / m_texRect.height();
    m_uniforms.texToItem[0] = static_cast<float>(sx);
    m_uniforms.texToItem[1] = static_cast<float>(sy);
    m_uniforms.texToItem[2] = static_cast<float>(quad.x() - m_texRect.x() * sx);
    m_uniforms.texToItem[3] = static_cast<float>(quad.y() - m_texRect.y() * sy);
    return true;
}

void FusedVideoMaterial::setFrame(const QVideoFrame& frame, uint64_t frameSerial, const QRectF& texRect) {
    m_frame = frame;
    m_frameSerial = frameSerial;
    m_texRect = texRect;
    m_uniforms.premultiplied = frame.pixelFormat() == QVideoFrameFormat::Format_BGRA8888_Premultiplied ? 1.f : 0.f;
    m_uniforms.texRect[0] = static_cast<float>(texRect.x());
    m_uniforms.texRect[1] = static_cast<float>(texRect.y());
    m_uniforms.texRect[2] = static_cast<float>(texRect.width());
    m_uniforms.texRect[3] = static_cast<float>(texRect.height());
}

void FusedVideoMaterial::adoptTextures(QVideoFrameTexturesUPtr textures) {
    m_textures = std::move(textures);
    m_uploadedSerial = 0;
}

QVideoFrameTexturesUPtr FusedVideoMaterial::takeTextures() {
    for (auto& wrapper : m_planeWrappers) wrapper.setRhiTexture(nullptr);
    m_uploadedSerial = 0;
    return std::move(m_textures);
}

bool FusedVideoMaterial::ensureTexturesUploaded(QRhi* rhi, QRhiResourceUpdateBatch* rub) {
    if (!rhi || !rub || !m_frame.isValid())
        return false;

    if (m_uploadedSerial == m_frameSerial && m_textures)
        return true;

    m_textures = QVideoTextureHelper::createTextures(m_frame, *rhi, *rub, m_textures);
    if (!m_textures) {
        for (auto& wrapper : m_planeWrappers) wrapper.setRhiTexture(nullptr);
        return false;
    }

    const int planes = videoShaderPlaneCount(m_variant);
    for (int i = 0; i < planes; ++i) m_planeWrappers[i].setRhiTexture(m_textures->texture(static_cast<uint>(i)));
    for (int i = planes; i < 3; ++i) m_planeWrappers[i].setRhiTexture(nullptr);

    m_uploadedSerial = m_frameSerial;
    return true;
}

QSGTexture* FusedVideoMaterial::planeTexture(int plane) noexcept {
    if (plane < 0 || plane >= 3)
        return nullptr;
    return m_planeWrappers[plane].rhiTexture() ? &m_planeWrappers[plane] : nullptr;
}

namespace {
    QSGMaterialType* guidedCameraMaterialType() noexcept {
        static QSGMaterialType kType;
        return &kType;
    }

    class GuidedCameraMaterialShader final : public QSGMaterialShader {
    public:
        GuidedCameraMaterialShader() {
            ensureVideoShadersInitialized();
            setShaderFileName(VertexStage, videoVertexShaderPath());
            setShaderFileName(FragmentStage, cameraGuidedCompositeShaderPath());
        }

        bool updateUniformData(RenderState& state, QSGMaterial* newMaterial, QSGMaterial* oldMaterial) override {
            auto* mat = static_cast<GuidedCameraMaterial*>(newMaterial);
            auto* prev = static_cast<GuidedCameraMaterial*>(oldMaterial);
            QByteArray* buf = state.uniformData();
            Q_ASSERT(buf->size() >= static_cast<qsizetype>(offsetof(VideoUniformBlock, cornerRadius)));

            bool changed = false;
            if (state.isMatrixDirty()) {
                const QMatrix4x4 matrix = state.combinedMatrix();
                std::memcpy(buf->data(), matrix.constData(), 64);
                changed = true;
            }
            if (!prev || prev->texRect() != mat->texRect()) {
                const QRectF r = mat->texRect();
                const float rectData[4] = {
                    static_cast<float>(r.x()),
                    static_cast<float>(r.y()),
                    static_cast<float>(r.width()),
                    static_cast<float>(r.height()),
                };
                std::memcpy(buf->data() + 64, rectData, 16);
                changed = true;
            }
            if (state.isOpacityDirty()) {
                const float opacity = state.opacity();
                std::memcpy(buf->data() + 80, &opacity, 4);
                changed = true;
            }
            return changed;
        }

        void updateSampledImage(RenderState& state,
                                int binding,
                                QSGTexture** texture,
                                QSGMaterial* newMaterial,
                                QSGMaterial* /*oldMaterial*/) override {
            auto* mat = static_cast<GuidedCameraMaterial*>(newMaterial);
            if (!mat->ensureTexturesUploaded(state.rhi(), state.resourceUpdateBatch()))
                return;
            if (QSGTexture* bound = mat->bindingTexture(binding))
                *texture = bound;
        }
    };

    bool uploadR16fPlane(QRhi* rhi,
                         QRhiResourceUpdateBatch* rub,
                         std::unique_ptr<QRhiTexture>& tex,
                         const QSize& size,
                         const std::vector<uint16_t>& data) {
        if (!size.isValid() || data.size() < static_cast<size_t>(size.width()) * static_cast<size_t>(size.height()))
            return false;
        if (!tex || tex->pixelSize() != size || tex->format() != QRhiTexture::R16F) {
            tex.reset(rhi->newTexture(QRhiTexture::R16F, size));
            if (!tex || !tex->create()) {
                tex.reset();
                return false;
            }
        }
        const qsizetype byteCount = static_cast<qsizetype>(data.size() * sizeof(uint16_t));
        QRhiTextureSubresourceUploadDescription sub(data.data(), byteCount);
        sub.setDataStride(static_cast<quint32>(size.width() * sizeof(uint16_t)));
        rub->uploadTexture(tex.get(), QRhiTextureUploadDescription({0, 0, sub}));
        return true;
    }
} // namespace

GuidedCameraMaterial::GuidedCameraMaterial() = default;

GuidedCameraMaterial::~GuidedCameraMaterial() = default;

QSGMaterialType* GuidedCameraMaterial::type() const { return guidedCameraMaterialType(); }

QSGMaterialShader* GuidedCameraMaterial::createShader(QSGRendererInterface::RenderMode /*renderMode*/) const {
    return new GuidedCameraMaterialShader();
}

int GuidedCameraMaterial::compare(const QSGMaterial* other) const {
    const auto* rhs = static_cast<const GuidedCameraMaterial*>(other);
    if (m_frameSerial != rhs->m_frameSerial)
        return m_frameSerial < rhs->m_frameSerial ? -1 : 1;
    if (m_texRect != rhs->m_texRect)
        return -1;
    return 0;
}

void GuidedCameraMaterial::setGuidedFrame(const GuidedCameraFrame& frame, uint64_t frameSerial, const QRectF& texRect) {
    m_frame = frame;
    m_frameSerial = frameSerial;
    m_texRect = texRect;
}

bool GuidedCameraMaterial::ensureTexturesUploaded(QRhi* rhi, QRhiResourceUpdateBatch* rub) {
    if (!rhi || !rub || !m_frame.foreground.isValid() || !m_frame.coeffsAR16f || !m_frame.coeffsBR16f ||
        m_frame.background.isNull() || !supportsCameraGuidedComposite(rhi)) {
        return false;
    }
    if (m_uploadedSerial == m_frameSerial && m_fgTextures && m_coeffsATex && m_coeffsBTex && m_bgTex)
        return true;

    m_fgTextures = QVideoTextureHelper::createTextures(m_frame.foreground, *rhi, *rub, m_fgTextures);
    if (!m_fgTextures || !m_fgTextures->texture(0)) {
        m_fgWrapper.setRhiTexture(nullptr);
        return false;
    }
    if (!uploadR16fPlane(rhi, rub, m_coeffsATex, m_frame.coeffsSize, *m_frame.coeffsAR16f) ||
        !uploadR16fPlane(rhi, rub, m_coeffsBTex, m_frame.coeffsSize, *m_frame.coeffsBR16f)) {
        return false;
    }

    const QImage bg = m_frame.background.format() == QImage::Format_RGBA8888
                          ? m_frame.background
                          : m_frame.background.convertToFormat(QImage::Format_RGBA8888);
    if (bg.isNull())
        return false;
    const bool needBgRecreate = !m_bgTex || m_bgTex->pixelSize() != bg.size();
    if (needBgRecreate) {
        m_bgTex.reset(rhi->newTexture(QRhiTexture::RGBA8, bg.size()));
        if (!m_bgTex || !m_bgTex->create()) {
            m_bgTex.reset();
            return false;
        }
    }
    if (needBgRecreate || m_uploadedBgSerial != m_frame.backgroundSerial || m_frame.backgroundSerial == 0) {
        QRhiTextureSubresourceUploadDescription sub(bg.constBits(), static_cast<qsizetype>(bg.sizeInBytes()));
        sub.setDataStride(static_cast<quint32>(bg.bytesPerLine()));
        rub->uploadTexture(m_bgTex.get(), QRhiTextureUploadDescription({0, 0, sub}));
        m_uploadedBgSerial = m_frame.backgroundSerial;
    }

    m_fgWrapper.setRhiTexture(m_fgTextures->texture(0));
    m_coeffsAWrapper.setRhiTexture(m_coeffsATex.get());
    m_coeffsBWrapper.setRhiTexture(m_coeffsBTex.get());
    m_bgWrapper.setRhiTexture(m_bgTex.get());
    m_uploadedSerial = m_frameSerial;
    return true;
}

QSGTexture* GuidedCameraMaterial::bindingTexture(int binding) noexcept {
    switch (binding) {
        case 1:
            return m_fgWrapper.rhiTexture() ? &m_fgWrapper : nullptr;
        case 2:
            return m_coeffsAWrapper.rhiTexture() ? &m_coeffsAWrapper : nullptr;
        case 3:
            return m_coeffsBWrapper.rhiTexture() ? &m_coeffsBWrapper : nullptr;
        case 4:
            return m_bgWrapper.rhiTexture() ? &m_bgWrapper : nullptr;
        default:
            return nullptr;
    }
}
