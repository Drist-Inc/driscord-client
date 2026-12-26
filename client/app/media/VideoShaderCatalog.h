#pragma once

#include <QString>
#include <QVideoFrameFormat>
#include <array>
#include <optional>
#include <rhi/qrhi.h>

enum class VideoShaderVariant
{
    Unsupported = 0,

    Nv12Bt709Limited,
    Nv12Bt709Full,
    Nv12Bt601Limited,
    Nv12Bt601Full,
    Nv12Bt2020Limited,
    Nv12Bt2020Full,

    P010Bt709Limited,
    P010Bt709Full,
    P010Bt2020Limited,
    P010Bt2020Full,

    I420Bt709Limited,
    I420Bt709Full,
    I420Bt601Limited,
    I420Bt601Full,
    I420Bt2020Limited,
    I420Bt2020Full,

    Bgra,
    Bgrx,
    Rgba,
    Rgbx,
};

struct VideoColorCoeffs {
    float yOffset = 0.0f;
    float yScale = 1.0f;
    float uvOffset = 0.0f;
    float vrCoeff = 0.0f;
    float ugCoeff = 0.0f;
    float vgCoeff = 0.0f;
    float ubCoeff = 0.0f;
};

void ensureVideoShadersInitialized();

[[nodiscard]] const std::array<VideoShaderVariant, 20>& allVideoShaderVariants() noexcept;

[[nodiscard]] VideoShaderVariant
selectVideoShaderVariant(const QVideoFrameFormat& format,
                         QRhiTexture::Format plane0Format = QRhiTexture::UnknownFormat,
                         QRhiTexture::Format plane1Format = QRhiTexture::UnknownFormat,
                         QRhiTexture::Format plane2Format = QRhiTexture::UnknownFormat) noexcept;

[[nodiscard]] QString videoVertexShaderPath();
[[nodiscard]] QString videoFragmentShaderPath(VideoShaderVariant variant);
[[nodiscard]] QString cameraGuidedCompositeShaderPath();
[[nodiscard]] bool supportsCameraGuidedComposite(QRhi* rhi) noexcept;
[[nodiscard]] QString videoShaderVariantName(VideoShaderVariant variant);
[[nodiscard]] int videoShaderPlaneCount(VideoShaderVariant variant) noexcept;
[[nodiscard]] std::optional<VideoColorCoeffs> videoColorCoeffs(VideoShaderVariant variant) noexcept;
[[nodiscard]] std::array<float, 3> convertYuvSample(VideoShaderVariant variant, float y, float u, float v) noexcept;
