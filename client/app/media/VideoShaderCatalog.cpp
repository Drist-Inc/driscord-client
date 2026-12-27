#include "media/VideoShaderCatalog.h"

#include <QResource>
#include <algorithm>
#include <mutex>

namespace {
    constexpr VideoColorCoeffs makeYuvCoeffs(double kr, double kb, bool fullRange, bool tenBit) {
        const double kg = 1.0 - kr - kb;
        const double yOffset = fullRange ? 0.0 : (tenBit ? (4096.0 / 65535.0) : (16.0 / 255.0));
        const double yScale =
            fullRange ? (tenBit ? (65535.0 / 65472.0) : 1.0) : (tenBit ? (65535.0 / 56064.0) : (255.0 / 219.0));
        const double uvOffset = tenBit ? (32768.0 / 65535.0) : (128.0 / 255.0);
        const double uvScale =
            fullRange ? (tenBit ? (65535.0 / 65472.0) : 1.0) : (tenBit ? (65535.0 / 57344.0) : (255.0 / 224.0));

        return VideoColorCoeffs{
            .yOffset = static_cast<float>(yOffset),
            .yScale = static_cast<float>(yScale),
            .uvOffset = static_cast<float>(uvOffset),
            .vrCoeff = static_cast<float>((2.0 * (1.0 - kr)) * uvScale),
            .ugCoeff = static_cast<float>((-2.0 * kb * (1.0 - kb) / kg) * uvScale),
            .vgCoeff = static_cast<float>((-2.0 * kr * (1.0 - kr) / kg) * uvScale),
            .ubCoeff = static_cast<float>((2.0 * (1.0 - kb)) * uvScale),
        };
    }

    constexpr double kBt709Kr = 0.2126;
    constexpr double kBt709Kb = 0.0722;
    constexpr double kBt601Kr = 0.2990;
    constexpr double kBt601Kb = 0.1140;
    constexpr double kBt2020Kr = 0.2627;
    constexpr double kBt2020Kb = 0.0593;

    bool isSingleChannel8Bit(QRhiTexture::Format fmt) noexcept {
        return fmt == QRhiTexture::UnknownFormat || fmt == QRhiTexture::R8;
    }

    bool isTwoChannel8Bit(QRhiTexture::Format fmt) noexcept {
        return fmt == QRhiTexture::UnknownFormat || fmt == QRhiTexture::RG8;
    }

    bool isSingleChannel16Bit(QRhiTexture::Format fmt) noexcept {
        return fmt == QRhiTexture::UnknownFormat || fmt == QRhiTexture::R16;
    }

    bool isTwoChannel16Bit(QRhiTexture::Format fmt) noexcept {
        return fmt == QRhiTexture::UnknownFormat || fmt == QRhiTexture::RG16;
    }
} // namespace

void ensureVideoShadersInitialized() {
    static std::once_flag once;
    std::call_once(once, [] { Q_INIT_RESOURCE(driscord_video_shaders); });
}

const std::array<VideoShaderVariant, 20>& allVideoShaderVariants() noexcept {
    static constexpr std::array<VideoShaderVariant, 20> kAll = {
        VideoShaderVariant::Nv12Bt709Limited,
        VideoShaderVariant::Nv12Bt709Full,
        VideoShaderVariant::Nv12Bt601Limited,
        VideoShaderVariant::Nv12Bt601Full,
        VideoShaderVariant::Nv12Bt2020Limited,
        VideoShaderVariant::Nv12Bt2020Full,
        VideoShaderVariant::P010Bt709Limited,
        VideoShaderVariant::P010Bt709Full,
        VideoShaderVariant::P010Bt2020Limited,
        VideoShaderVariant::P010Bt2020Full,
        VideoShaderVariant::I420Bt709Limited,
        VideoShaderVariant::I420Bt709Full,
        VideoShaderVariant::I420Bt601Limited,
        VideoShaderVariant::I420Bt601Full,
        VideoShaderVariant::I420Bt2020Limited,
        VideoShaderVariant::I420Bt2020Full,
        VideoShaderVariant::Bgra,
        VideoShaderVariant::Bgrx,
        VideoShaderVariant::Rgba,
        VideoShaderVariant::Rgbx,
    };
    return kAll;
}

VideoShaderVariant selectVideoShaderVariant(const QVideoFrameFormat& format,
                                            QRhiTexture::Format plane0Format,
                                            QRhiTexture::Format plane1Format,
                                            QRhiTexture::Format plane2Format) noexcept {
    const bool full = format.colorRange() == QVideoFrameFormat::ColorRange_Full;
    const auto colorSpace = format.colorSpace();

    switch (format.pixelFormat()) {
        case QVideoFrameFormat::Format_NV12:
            if (!isSingleChannel8Bit(plane0Format) || !isTwoChannel8Bit(plane1Format))
                return VideoShaderVariant::Unsupported;
            switch (colorSpace) {
                case QVideoFrameFormat::ColorSpace_BT601:
                    return full ? VideoShaderVariant::Nv12Bt601Full : VideoShaderVariant::Nv12Bt601Limited;
                case QVideoFrameFormat::ColorSpace_BT2020:
                    return full ? VideoShaderVariant::Nv12Bt2020Full : VideoShaderVariant::Nv12Bt2020Limited;
                case QVideoFrameFormat::ColorSpace_BT709:
                case QVideoFrameFormat::ColorSpace_AdobeRgb:
                case QVideoFrameFormat::ColorSpace_Undefined:
                    return full ? VideoShaderVariant::Nv12Bt709Full : VideoShaderVariant::Nv12Bt709Limited;
            }
            return VideoShaderVariant::Unsupported;

        case QVideoFrameFormat::Format_P010:
            if (!isSingleChannel16Bit(plane0Format) || !isTwoChannel16Bit(plane1Format))
                return VideoShaderVariant::Unsupported;
            switch (colorSpace) {
                case QVideoFrameFormat::ColorSpace_BT2020:
                    return full ? VideoShaderVariant::P010Bt2020Full : VideoShaderVariant::P010Bt2020Limited;
                case QVideoFrameFormat::ColorSpace_BT709:
                case QVideoFrameFormat::ColorSpace_BT601:
                case QVideoFrameFormat::ColorSpace_AdobeRgb:
                case QVideoFrameFormat::ColorSpace_Undefined:
                    return full ? VideoShaderVariant::P010Bt709Full : VideoShaderVariant::P010Bt709Limited;
            }
            return VideoShaderVariant::Unsupported;

        case QVideoFrameFormat::Format_YUV420P:
            if (!isSingleChannel8Bit(plane0Format) || !isSingleChannel8Bit(plane1Format) ||
                !isSingleChannel8Bit(plane2Format))
                return VideoShaderVariant::Unsupported;
            switch (colorSpace) {
                case QVideoFrameFormat::ColorSpace_BT601:
                    return full ? VideoShaderVariant::I420Bt601Full : VideoShaderVariant::I420Bt601Limited;
                case QVideoFrameFormat::ColorSpace_BT2020:
                    return full ? VideoShaderVariant::I420Bt2020Full : VideoShaderVariant::I420Bt2020Limited;
                case QVideoFrameFormat::ColorSpace_BT709:
                case QVideoFrameFormat::ColorSpace_AdobeRgb:
                case QVideoFrameFormat::ColorSpace_Undefined:
                    return full ? VideoShaderVariant::I420Bt709Full : VideoShaderVariant::I420Bt709Limited;
            }
            return VideoShaderVariant::Unsupported;

        case QVideoFrameFormat::Format_BGRA8888:
        case QVideoFrameFormat::Format_BGRA8888_Premultiplied:
            // The material supplies the alpha mode for both texture layouts.
            // When RHI uploads into a native BGRA8 texture, the GPU sampler already
            // swizzles B/R to .rgba; only swizzle in the shader when backed by RGBA8.
            return plane0Format == QRhiTexture::RGBA8 ? VideoShaderVariant::Bgra : VideoShaderVariant::Rgba;

        case QVideoFrameFormat::Format_BGRX8888:
            return plane0Format == QRhiTexture::RGBA8 ? VideoShaderVariant::Bgrx : VideoShaderVariant::Rgbx;

        case QVideoFrameFormat::Format_RGBA8888:
            return VideoShaderVariant::Rgba;

        case QVideoFrameFormat::Format_RGBX8888:
            return VideoShaderVariant::Rgbx;

        default:
            return VideoShaderVariant::Unsupported;
    }
}

QString videoVertexShaderPath() { return QStringLiteral(":/driscord/shaders/video.vert.qsb"); }

QString videoFragmentShaderPath(VideoShaderVariant variant) {
    switch (variant) {
        case VideoShaderVariant::Nv12Bt709Limited:
            return QStringLiteral(":/driscord/shaders/video_nv12_bt709_limited.frag.qsb");
        case VideoShaderVariant::Nv12Bt709Full:
            return QStringLiteral(":/driscord/shaders/video_nv12_bt709_full.frag.qsb");
        case VideoShaderVariant::Nv12Bt601Limited:
            return QStringLiteral(":/driscord/shaders/video_nv12_bt601_limited.frag.qsb");
        case VideoShaderVariant::Nv12Bt601Full:
            return QStringLiteral(":/driscord/shaders/video_nv12_bt601_full.frag.qsb");
        case VideoShaderVariant::Nv12Bt2020Limited:
            return QStringLiteral(":/driscord/shaders/video_nv12_bt2020_limited.frag.qsb");
        case VideoShaderVariant::Nv12Bt2020Full:
            return QStringLiteral(":/driscord/shaders/video_nv12_bt2020_full.frag.qsb");
        case VideoShaderVariant::P010Bt709Limited:
            return QStringLiteral(":/driscord/shaders/video_p010_bt709_limited.frag.qsb");
        case VideoShaderVariant::P010Bt709Full:
            return QStringLiteral(":/driscord/shaders/video_p010_bt709_full.frag.qsb");
        case VideoShaderVariant::P010Bt2020Limited:
            return QStringLiteral(":/driscord/shaders/video_p010_bt2020_limited.frag.qsb");
        case VideoShaderVariant::P010Bt2020Full:
            return QStringLiteral(":/driscord/shaders/video_p010_bt2020_full.frag.qsb");
        case VideoShaderVariant::I420Bt709Limited:
            return QStringLiteral(":/driscord/shaders/video_i420_bt709_limited.frag.qsb");
        case VideoShaderVariant::I420Bt709Full:
            return QStringLiteral(":/driscord/shaders/video_i420_bt709_full.frag.qsb");
        case VideoShaderVariant::I420Bt601Limited:
            return QStringLiteral(":/driscord/shaders/video_i420_bt601_limited.frag.qsb");
        case VideoShaderVariant::I420Bt601Full:
            return QStringLiteral(":/driscord/shaders/video_i420_bt601_full.frag.qsb");
        case VideoShaderVariant::I420Bt2020Limited:
            return QStringLiteral(":/driscord/shaders/video_i420_bt2020_limited.frag.qsb");
        case VideoShaderVariant::I420Bt2020Full:
            return QStringLiteral(":/driscord/shaders/video_i420_bt2020_full.frag.qsb");
        case VideoShaderVariant::Bgra:
            return QStringLiteral(":/driscord/shaders/video_bgra.frag.qsb");
        case VideoShaderVariant::Bgrx:
            return QStringLiteral(":/driscord/shaders/video_bgrx.frag.qsb");
        case VideoShaderVariant::Rgba:
            return QStringLiteral(":/driscord/shaders/video_rgba.frag.qsb");
        case VideoShaderVariant::Rgbx:
            return QStringLiteral(":/driscord/shaders/video_rgbx.frag.qsb");
        case VideoShaderVariant::Unsupported:
            return {};
    }
    return {};
}

QString cameraGuidedCompositeShaderPath() {
    return QStringLiteral(":/driscord/shaders/camera_guided_composite.frag.qsb");
}

bool supportsCameraGuidedComposite(QRhi* rhi) noexcept {
    return rhi != nullptr && rhi->isTextureFormatSupported(QRhiTexture::R16F);
}

QString videoShaderVariantName(VideoShaderVariant variant) {
    switch (variant) {
        case VideoShaderVariant::Nv12Bt709Limited:
            return QStringLiteral("nv12_bt709_limited");
        case VideoShaderVariant::Nv12Bt709Full:
            return QStringLiteral("nv12_bt709_full");
        case VideoShaderVariant::Nv12Bt601Limited:
            return QStringLiteral("nv12_bt601_limited");
        case VideoShaderVariant::Nv12Bt601Full:
            return QStringLiteral("nv12_bt601_full");
        case VideoShaderVariant::Nv12Bt2020Limited:
            return QStringLiteral("nv12_bt2020_limited");
        case VideoShaderVariant::Nv12Bt2020Full:
            return QStringLiteral("nv12_bt2020_full");
        case VideoShaderVariant::P010Bt709Limited:
            return QStringLiteral("p010_bt709_limited");
        case VideoShaderVariant::P010Bt709Full:
            return QStringLiteral("p010_bt709_full");
        case VideoShaderVariant::P010Bt2020Limited:
            return QStringLiteral("p010_bt2020_limited");
        case VideoShaderVariant::P010Bt2020Full:
            return QStringLiteral("p010_bt2020_full");
        case VideoShaderVariant::I420Bt709Limited:
            return QStringLiteral("i420_bt709_limited");
        case VideoShaderVariant::I420Bt709Full:
            return QStringLiteral("i420_bt709_full");
        case VideoShaderVariant::I420Bt601Limited:
            return QStringLiteral("i420_bt601_limited");
        case VideoShaderVariant::I420Bt601Full:
            return QStringLiteral("i420_bt601_full");
        case VideoShaderVariant::I420Bt2020Limited:
            return QStringLiteral("i420_bt2020_limited");
        case VideoShaderVariant::I420Bt2020Full:
            return QStringLiteral("i420_bt2020_full");
        case VideoShaderVariant::Bgra:
            return QStringLiteral("bgra");
        case VideoShaderVariant::Bgrx:
            return QStringLiteral("bgrx");
        case VideoShaderVariant::Rgba:
            return QStringLiteral("rgba");
        case VideoShaderVariant::Rgbx:
            return QStringLiteral("rgbx");
        case VideoShaderVariant::Unsupported:
            return QStringLiteral("unsupported");
    }
    return QStringLiteral("unsupported");
}

int videoShaderPlaneCount(VideoShaderVariant variant) noexcept {
    switch (variant) {
        case VideoShaderVariant::Nv12Bt709Limited:
        case VideoShaderVariant::Nv12Bt709Full:
        case VideoShaderVariant::Nv12Bt601Limited:
        case VideoShaderVariant::Nv12Bt601Full:
        case VideoShaderVariant::Nv12Bt2020Limited:
        case VideoShaderVariant::Nv12Bt2020Full:
        case VideoShaderVariant::P010Bt709Limited:
        case VideoShaderVariant::P010Bt709Full:
        case VideoShaderVariant::P010Bt2020Limited:
        case VideoShaderVariant::P010Bt2020Full:
            return 2;

        case VideoShaderVariant::I420Bt709Limited:
        case VideoShaderVariant::I420Bt709Full:
        case VideoShaderVariant::I420Bt601Limited:
        case VideoShaderVariant::I420Bt601Full:
        case VideoShaderVariant::I420Bt2020Limited:
        case VideoShaderVariant::I420Bt2020Full:
            return 3;

        case VideoShaderVariant::Bgra:
        case VideoShaderVariant::Bgrx:
        case VideoShaderVariant::Rgba:
        case VideoShaderVariant::Rgbx:
            return 1;

        case VideoShaderVariant::Unsupported:
            return 0;
    }
    return 0;
}

std::optional<VideoColorCoeffs> videoColorCoeffs(VideoShaderVariant variant) noexcept {
    switch (variant) {
        case VideoShaderVariant::Nv12Bt709Limited:
        case VideoShaderVariant::I420Bt709Limited:
            return makeYuvCoeffs(kBt709Kr, kBt709Kb, false, false);
        case VideoShaderVariant::Nv12Bt709Full:
        case VideoShaderVariant::I420Bt709Full:
            return makeYuvCoeffs(kBt709Kr, kBt709Kb, true, false);
        case VideoShaderVariant::Nv12Bt601Limited:
        case VideoShaderVariant::I420Bt601Limited:
            return makeYuvCoeffs(kBt601Kr, kBt601Kb, false, false);
        case VideoShaderVariant::Nv12Bt601Full:
        case VideoShaderVariant::I420Bt601Full:
            return makeYuvCoeffs(kBt601Kr, kBt601Kb, true, false);
        case VideoShaderVariant::Nv12Bt2020Limited:
        case VideoShaderVariant::I420Bt2020Limited:
            return makeYuvCoeffs(kBt2020Kr, kBt2020Kb, false, false);
        case VideoShaderVariant::Nv12Bt2020Full:
        case VideoShaderVariant::I420Bt2020Full:
            return makeYuvCoeffs(kBt2020Kr, kBt2020Kb, true, false);
        case VideoShaderVariant::P010Bt709Limited:
            return makeYuvCoeffs(kBt709Kr, kBt709Kb, false, true);
        case VideoShaderVariant::P010Bt709Full:
            return makeYuvCoeffs(kBt709Kr, kBt709Kb, true, true);
        case VideoShaderVariant::P010Bt2020Limited:
            return makeYuvCoeffs(kBt2020Kr, kBt2020Kb, false, true);
        case VideoShaderVariant::P010Bt2020Full:
            return makeYuvCoeffs(kBt2020Kr, kBt2020Kb, true, true);
        case VideoShaderVariant::Bgra:
        case VideoShaderVariant::Bgrx:
        case VideoShaderVariant::Rgba:
        case VideoShaderVariant::Rgbx:
        case VideoShaderVariant::Unsupported:
            return std::nullopt;
    }
    return std::nullopt;
}

std::array<float, 3> convertYuvSample(VideoShaderVariant variant, float yRaw, float uRaw, float vRaw) noexcept {
    const auto coeffs = videoColorCoeffs(variant);
    if (!coeffs)
        return {0.0f, 0.0f, 0.0f};

    const float y = (yRaw - coeffs->yOffset) * coeffs->yScale;
    const float u = uRaw - coeffs->uvOffset;
    const float v = vRaw - coeffs->uvOffset;

    return {
        std::clamp(y + coeffs->vrCoeff * v, 0.0f, 1.0f),
        std::clamp(y + coeffs->ugCoeff * u + coeffs->vgCoeff * v, 0.0f, 1.0f),
        std::clamp(y + coeffs->ubCoeff * u, 0.0f, 1.0f),
    };
}
