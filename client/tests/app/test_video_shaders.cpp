#include "media/FusedVideoMaterial.h"
#include "media/FusedVideoOutput.h"
#include "media/VideoShaderCatalog.h"
#include "media/VideoSinks.h"

#include "third_party/libyuv/include/libyuv/convert_argb.h"
#include "third_party/libyuv/include/libyuv/row.h"

#include <QColor>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMatrix4x4>
#include <QPainter>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSet>
#include <QSignalSpy>
#include <QTest>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoSink>
#include <QtMultimedia/private/qvideotexturehelper_p.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <rhi/qshader.h>
#include <vector>

namespace {
    QShader loadShader(const QString& path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return QShader::fromSerialized(file.readAll());
    }

    int roundToByte(float value) noexcept { return std::clamp(static_cast<int>(std::lround(value * 255.0f)), 0, 255); }

    struct EquivalenceResult {
        int maxErr = 0;
        int maxErrRG = 0;
        double meanErr = 0.0;
        int samples = 0;
    };

    EquivalenceResult checkAgainstQtMultimediaMatrix(VideoShaderVariant variant,
                                                     QVideoFrameFormat::PixelFormat pixelFormat,
                                                     QVideoFrameFormat::ColorSpace colorSpace,
                                                     QVideoFrameFormat::ColorRange colorRange) {
        QVideoFrameFormat fmt(QSize(1920, 1080), pixelFormat);
        fmt.setColorSpace(colorSpace);
        fmt.setColorRange(colorRange);

        QByteArray ubuf(sizeof(QVideoTextureHelper::UniformData), '\0');
        QVideoTextureHelper::updateUniformData(&ubuf, nullptr, fmt, QVideoFrame(), QMatrix4x4(), 1.0f);
        QVideoTextureHelper::UniformData data{};
        std::memcpy(&data, ubuf.constData(), sizeof(data));
        // QMatrix4x4 stores column-major float[4][4] (data.colorMatrix[col][row]).
        QMatrix4x4 qtMat(data.colorMatrix[0][0],
                         data.colorMatrix[1][0],
                         data.colorMatrix[2][0],
                         data.colorMatrix[3][0],
                         data.colorMatrix[0][1],
                         data.colorMatrix[1][1],
                         data.colorMatrix[2][1],
                         data.colorMatrix[3][1],
                         data.colorMatrix[0][2],
                         data.colorMatrix[1][2],
                         data.colorMatrix[2][2],
                         data.colorMatrix[3][2],
                         data.colorMatrix[0][3],
                         data.colorMatrix[1][3],
                         data.colorMatrix[2][3],
                         data.colorMatrix[3][3]);

        const bool fullRange = colorRange == QVideoFrameFormat::ColorRange_Full;
        const int yMin = fullRange ? 0 : 16;
        const int yMax = fullRange ? 255 : 235;
        const int uvMin = fullRange ? 0 : 16;
        const int uvMax = fullRange ? 255 : 240;

        EquivalenceResult res;
        double errSum = 0.0;
        for (int yi = 0; yi < 32; ++yi) {
            const float y = (yMin + ((yMax - yMin) * yi) / 31.0f) / 255.0f;
            for (int ui = 0; ui < 16; ++ui) {
                const float u = (uvMin + ((uvMax - uvMin) * ui) / 15.0f) / 255.0f;
                for (int vi = 0; vi < 16; ++vi) {
                    const float v = (uvMin + ((uvMax - uvMin) * vi) / 15.0f) / 255.0f;
                    const auto ours = convertYuvSample(variant, y, u, v);
                    const QVector4D qtRgb = qtMat.map(QVector4D(y, u, v, 1.0f));
                    const int eR = std::abs(roundToByte(ours[0]) - roundToByte(std::clamp(qtRgb.x(), 0.0f, 1.0f)));
                    const int eG = std::abs(roundToByte(ours[1]) - roundToByte(std::clamp(qtRgb.y(), 0.0f, 1.0f)));
                    const int eB = std::abs(roundToByte(ours[2]) - roundToByte(std::clamp(qtRgb.z(), 0.0f, 1.0f)));
                    res.maxErr = std::max({res.maxErr, eR, eG, eB});
                    res.maxErrRG = std::max({res.maxErrRG, eR, eG});
                    errSum += static_cast<double>(eR + eG + eB);
                    res.samples += 3;
                }
            }
        }
        res.meanErr = errSum / static_cast<double>(res.samples);
        return res;
    }

    EquivalenceResult
    checkNv12AgainstLibyuv(VideoShaderVariant variant, const libyuv::YuvConstants* yuvConstants, bool fullRange) {
        // 256x64 image (even dimensions for 4:2:0) covering full luma ramp,
        // full chroma grid, primaries, neutral gray, and clamping corners.
        constexpr int kW = 256;
        constexpr int kH = 64;
        std::vector<uint8_t> yPlane(static_cast<size_t>(kW) * kH);
        std::vector<uint8_t> uvPlane(static_cast<size_t>(kW) * (kH / 2));
        std::vector<uint8_t> argb(static_cast<size_t>(kW) * kH * 4);

        const int yMin = fullRange ? 0 : 16;
        const int yMax = fullRange ? 255 : 235;
        const int uvMin = fullRange ? 0 : 16;
        const int uvMax = fullRange ? 255 : 240;

        for (int row = 0; row < kH; ++row) {
            for (int col = 0; col < kW; ++col) {
                const int yVal = yMin + ((yMax - yMin) * col) / (kW - 1);
                yPlane[static_cast<size_t>(row) * kW + col] = static_cast<uint8_t>(yVal);
            }
        }
        for (int row = 0; row < kH / 2; ++row) {
            for (int col = 0; col < kW / 2; ++col) {
                const int uVal = uvMin + ((uvMax - uvMin) * row) / (kH / 2 - 1);
                const int vVal = uvMin + ((uvMax - uvMin) * col) / (kW / 2 - 1);
                const size_t idx = static_cast<size_t>(row) * kW + static_cast<size_t>(col) * 2;
                uvPlane[idx] = static_cast<uint8_t>(uVal);
                uvPlane[idx + 1] = static_cast<uint8_t>(vVal);
            }
        }

        // Inject extreme edge & clamping corners in the first 2x2 blocks.
        yPlane[0] = 0;
        yPlane[1] = 255;
        uvPlane[0] = 0;
        uvPlane[1] = 255;
        yPlane[2] = 16;
        yPlane[3] = 235;
        uvPlane[2] = 128;
        uvPlane[3] = 128;

        const int rc =
            libyuv::NV12ToARGBMatrix(yPlane.data(), kW, uvPlane.data(), kW, argb.data(), kW * 4, yuvConstants, kW, kH);
        Q_ASSERT(rc == 0);

        EquivalenceResult res;
        double errSum = 0.0;
        for (int row = 0; row < kH; ++row) {
            for (int col = 0; col < kW; ++col) {
                const uint8_t yByte = yPlane[static_cast<size_t>(row) * kW + col];
                const size_t uvIdx = static_cast<size_t>(row / 2) * kW + static_cast<size_t>(col / 2) * 2;
                const uint8_t uByte = uvPlane[uvIdx];
                const uint8_t vByte = uvPlane[uvIdx + 1];

                const auto rgb = convertYuvSample(variant, yByte / 255.0f, uByte / 255.0f, vByte / 255.0f);
                const int r = roundToByte(rgb[0]);
                const int g = roundToByte(rgb[1]);
                const int b = roundToByte(rgb[2]);

                // libyuv ARGB on little-endian stores bytes in B, G, R, A order.
                const size_t px = (static_cast<size_t>(row) * kW + col) * 4;
                const int refB = argb[px + 0];
                const int refG = argb[px + 1];
                const int refR = argb[px + 2];

                const int eR = std::abs(r - refR);
                const int eG = std::abs(g - refG);
                const int eB = std::abs(b - refB);
                res.maxErr = std::max({res.maxErr, eR, eG, eB});
                res.maxErrRG = std::max({res.maxErrRG, eR, eG});
                errSum += static_cast<double>(eR + eG + eB);
                res.samples += 3;
            }
        }
        res.meanErr = errSum / static_cast<double>(res.samples);
        return res;
    }

    EquivalenceResult
    checkI420AgainstLibyuv(VideoShaderVariant variant, const libyuv::YuvConstants* yuvConstants, bool fullRange) {
        constexpr int kW = 128;
        constexpr int kH = 64;
        std::vector<uint8_t> yPlane(static_cast<size_t>(kW) * kH);
        std::vector<uint8_t> uPlane(static_cast<size_t>(kW / 2) * (kH / 2));
        std::vector<uint8_t> vPlane(static_cast<size_t>(kW / 2) * (kH / 2));
        std::vector<uint8_t> argb(static_cast<size_t>(kW) * kH * 4);

        const int yMin = fullRange ? 0 : 16;
        const int yMax = fullRange ? 255 : 235;
        const int uvMin = fullRange ? 0 : 16;
        const int uvMax = fullRange ? 255 : 240;

        for (int row = 0; row < kH; ++row) {
            for (int col = 0; col < kW; ++col) {
                yPlane[static_cast<size_t>(row) * kW + col] =
                    static_cast<uint8_t>(yMin + ((yMax - yMin) * col) / (kW - 1));
            }
        }
        for (int row = 0; row < kH / 2; ++row) {
            for (int col = 0; col < kW / 2; ++col) {
                const size_t idx = static_cast<size_t>(row) * (kW / 2) + col;
                uPlane[idx] = static_cast<uint8_t>(uvMin + ((uvMax - uvMin) * row) / (kH / 2 - 1));
                vPlane[idx] = static_cast<uint8_t>(uvMin + ((uvMax - uvMin) * col) / (kW / 2 - 1));
            }
        }

        const int rc = libyuv::I420ToARGBMatrix(yPlane.data(),
                                                kW,
                                                uPlane.data(),
                                                kW / 2,
                                                vPlane.data(),
                                                kW / 2,
                                                argb.data(),
                                                kW * 4,
                                                yuvConstants,
                                                kW,
                                                kH);
        Q_ASSERT(rc == 0);

        EquivalenceResult res;
        double errSum = 0.0;
        for (int row = 0; row < kH; ++row) {
            for (int col = 0; col < kW; ++col) {
                const uint8_t yByte = yPlane[static_cast<size_t>(row) * kW + col];
                const size_t uvIdx = static_cast<size_t>(row / 2) * (kW / 2) + static_cast<size_t>(col / 2);
                const uint8_t uByte = uPlane[uvIdx];
                const uint8_t vByte = vPlane[uvIdx];

                const auto rgb = convertYuvSample(variant, yByte / 255.0f, uByte / 255.0f, vByte / 255.0f);
                const size_t px = (static_cast<size_t>(row) * kW + col) * 4;
                const int eB = std::abs(roundToByte(rgb[2]) - static_cast<int>(argb[px + 0]));
                const int eG = std::abs(roundToByte(rgb[1]) - static_cast<int>(argb[px + 1]));
                const int eR = std::abs(roundToByte(rgb[0]) - static_cast<int>(argb[px + 2]));
                res.maxErr = std::max({res.maxErr, eR, eG, eB});
                res.maxErrRG = std::max({res.maxErrRG, eR, eG});
                errSum += static_cast<double>(eR + eG + eB);
                res.samples += 3;
            }
        }
        res.meanErr = errSum / static_cast<double>(res.samples);
        return res;
    }
} // namespace

class TestVideoShaders : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { ensureVideoShadersInitialized(); }

    void allShadersLoadAndContainCrossPlatformTargets() {
        const QShader vert = loadShader(videoVertexShaderPath());
        QVERIFY2(vert.isValid(), qPrintable("Missing vertex shader: " + videoVertexShaderPath()));
        QCOMPARE(vert.stage(), QShader::VertexStage);

        auto hasTarget = [](const QShader& shader, QShader::Source source) {
            const auto keys = shader.availableShaders();
            return std::any_of(keys.cbegin(), keys.cend(), [source](const QShaderKey& key) {
                return key.source() == source;
            });
        };

        QVERIFY(hasTarget(vert, QShader::SpirvShader));
        QVERIFY(hasTarget(vert, QShader::GlslShader));
#if !defined(Q_OS_WASM)
        QVERIFY(hasTarget(vert, QShader::HlslShader));
        QVERIFY(hasTarget(vert, QShader::MslShader));
#endif

        QSet<QString> seenPaths;
        for (const VideoShaderVariant variant : allVideoShaderVariants()) {
            const QString path = videoFragmentShaderPath(variant);
            QVERIFY2(!path.isEmpty(), qPrintable(videoShaderVariantName(variant)));
            QVERIFY2(!seenPaths.contains(path), qPrintable("Duplicate shader path: " + path));
            seenPaths.insert(path);

            const QShader frag = loadShader(path);
            QVERIFY2(frag.isValid(), qPrintable("Failed to load shader: " + path));
            QCOMPARE(frag.stage(), QShader::FragmentStage);
            QVERIFY2(hasTarget(frag, QShader::SpirvShader), qPrintable("Missing SPIR-V: " + path));
            QVERIFY2(hasTarget(frag, QShader::GlslShader), qPrintable("Missing GLSL: " + path));
#if !defined(Q_OS_WASM)
            QVERIFY2(hasTarget(frag, QShader::HlslShader), qPrintable("Missing HLSL: " + path));
            QVERIFY2(hasTarget(frag, QShader::MslShader), qPrintable("Missing MSL: " + path));
#endif

            const auto blocks = frag.description().uniformBlocks();
            QCOMPARE(blocks.size(), 1);
            const auto& block = blocks.front();
            QCOMPARE(block.binding, 0);
            QCOMPARE(block.size, int(sizeof(VideoUniformBlock)));
            QCOMPARE(block.members.size(), 7);
            QCOMPARE(block.members[2].offset, int(offsetof(VideoUniformBlock, qtOpacity)));
            QCOMPARE(block.members[3].offset, int(offsetof(VideoUniformBlock, cornerRadius)));
            QCOMPARE(block.members[4].offset, int(offsetof(VideoUniformBlock, itemSize)));
            QCOMPARE(block.members[5].offset, int(offsetof(VideoUniformBlock, premultiplied)));
            QCOMPARE(block.members[6].offset, int(offsetof(VideoUniformBlock, texToItem)));

            // Only the uniform radius may branch. Format and color conversion stay specialized.
            const QShaderCode glsl150 = frag.shader(QShaderKey(QShader::GlslShader, QShaderVersion(150)));
            QVERIFY2(!glsl150.shader().isEmpty(), qPrintable("Missing GLSL 150 code: " + path));
            const QByteArray code = glsl150.shader();
            QCOMPARE(code.count("if (") + code.count("if("), 1);
            QVERIFY(code.contains("cornerRadius"));
            QVERIFY2(!code.contains("switch"), qPrintable("Unexpected switch in " + path));
        }

        // Verify camera guided-filter GPU compositor shader (4 samplers: fgTex, coeffsATex, coeffsBTex, bgTex).
        const QString guidedPath = cameraGuidedCompositeShaderPath();
        const QShader guided = loadShader(guidedPath);
        QVERIFY2(guided.isValid(), qPrintable("Failed to load shader: " + guidedPath));
        QCOMPARE(guided.stage(), QShader::FragmentStage);
        QVERIFY(hasTarget(guided, QShader::SpirvShader));
        QVERIFY(hasTarget(guided, QShader::GlslShader));
#if !defined(Q_OS_WASM)
        QVERIFY(hasTarget(guided, QShader::HlslShader));
        QVERIFY(hasTarget(guided, QShader::MslShader));
#endif
        QCOMPARE(guided.description().combinedImageSamplers().size(), 4);
        QVERIFY(!supportsCameraGuidedComposite(nullptr));
    }

    void shaderSelectionCoversAllSupportedFormats() {
        auto makeFmt = [](QVideoFrameFormat::PixelFormat pf,
                          QVideoFrameFormat::ColorSpace cs = QVideoFrameFormat::ColorSpace_BT709,
                          QVideoFrameFormat::ColorRange cr = QVideoFrameFormat::ColorRange_Video) {
            QVideoFrameFormat fmt(QSize(1920, 1080), pf);
            fmt.setColorSpace(cs);
            fmt.setColorRange(cr);
            return fmt;
        };

        // NV12
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_NV12,
                                                  QVideoFrameFormat::ColorSpace_BT709,
                                                  QVideoFrameFormat::ColorRange_Video),
                                          QRhiTexture::R8,
                                          QRhiTexture::RG8),
                 VideoShaderVariant::Nv12Bt709Limited);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_NV12,
                                                  QVideoFrameFormat::ColorSpace_BT709,
                                                  QVideoFrameFormat::ColorRange_Full),
                                          QRhiTexture::R8,
                                          QRhiTexture::RG8),
                 VideoShaderVariant::Nv12Bt709Full);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_NV12,
                                                  QVideoFrameFormat::ColorSpace_BT601,
                                                  QVideoFrameFormat::ColorRange_Video),
                                          QRhiTexture::R8,
                                          QRhiTexture::RG8),
                 VideoShaderVariant::Nv12Bt601Limited);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_NV12,
                                                  QVideoFrameFormat::ColorSpace_BT601,
                                                  QVideoFrameFormat::ColorRange_Full),
                                          QRhiTexture::R8,
                                          QRhiTexture::RG8),
                 VideoShaderVariant::Nv12Bt601Full);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_NV12,
                                                  QVideoFrameFormat::ColorSpace_BT2020,
                                                  QVideoFrameFormat::ColorRange_Video),
                                          QRhiTexture::R8,
                                          QRhiTexture::RG8),
                 VideoShaderVariant::Nv12Bt2020Limited);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_NV12,
                                                  QVideoFrameFormat::ColorSpace_BT2020,
                                                  QVideoFrameFormat::ColorRange_Full),
                                          QRhiTexture::R8,
                                          QRhiTexture::RG8),
                 VideoShaderVariant::Nv12Bt2020Full);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_NV12,
                                                  QVideoFrameFormat::ColorSpace_Undefined,
                                                  QVideoFrameFormat::ColorRange_Unknown)),
                 VideoShaderVariant::Nv12Bt709Limited);

        // I420 (YUV420P)
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_YUV420P,
                                                  QVideoFrameFormat::ColorSpace_BT709,
                                                  QVideoFrameFormat::ColorRange_Video),
                                          QRhiTexture::R8,
                                          QRhiTexture::R8,
                                          QRhiTexture::R8),
                 VideoShaderVariant::I420Bt709Limited);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_YUV420P,
                                                  QVideoFrameFormat::ColorSpace_BT709,
                                                  QVideoFrameFormat::ColorRange_Full)),
                 VideoShaderVariant::I420Bt709Full);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_YUV420P,
                                                  QVideoFrameFormat::ColorSpace_BT601,
                                                  QVideoFrameFormat::ColorRange_Video)),
                 VideoShaderVariant::I420Bt601Limited);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_YUV420P,
                                                  QVideoFrameFormat::ColorSpace_BT601,
                                                  QVideoFrameFormat::ColorRange_Full)),
                 VideoShaderVariant::I420Bt601Full);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_YUV420P,
                                                  QVideoFrameFormat::ColorSpace_BT2020,
                                                  QVideoFrameFormat::ColorRange_Video)),
                 VideoShaderVariant::I420Bt2020Limited);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_YUV420P,
                                                  QVideoFrameFormat::ColorSpace_BT2020,
                                                  QVideoFrameFormat::ColorRange_Full)),
                 VideoShaderVariant::I420Bt2020Full);

        // P010
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_P010,
                                                  QVideoFrameFormat::ColorSpace_BT709,
                                                  QVideoFrameFormat::ColorRange_Video),
                                          QRhiTexture::R16,
                                          QRhiTexture::RG16),
                 VideoShaderVariant::P010Bt709Limited);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_P010,
                                                  QVideoFrameFormat::ColorSpace_BT709,
                                                  QVideoFrameFormat::ColorRange_Full),
                                          QRhiTexture::R16,
                                          QRhiTexture::RG16),
                 VideoShaderVariant::P010Bt709Full);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_P010,
                                                  QVideoFrameFormat::ColorSpace_BT2020,
                                                  QVideoFrameFormat::ColorRange_Video),
                                          QRhiTexture::R16,
                                          QRhiTexture::RG16),
                 VideoShaderVariant::P010Bt2020Limited);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_P010,
                                                  QVideoFrameFormat::ColorSpace_BT2020,
                                                  QVideoFrameFormat::ColorRange_Full),
                                          QRhiTexture::R16,
                                          QRhiTexture::RG16),
                 VideoShaderVariant::P010Bt2020Full);

        // BGRA / BGRX hardware vs RGBA8 fallback swizzle
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_BGRA8888), QRhiTexture::BGRA8),
                 VideoShaderVariant::Rgba);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_BGRA8888), QRhiTexture::RGBA8),
                 VideoShaderVariant::Bgra);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_BGRX8888), QRhiTexture::BGRA8),
                 VideoShaderVariant::Rgbx);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_BGRX8888), QRhiTexture::RGBA8),
                 VideoShaderVariant::Bgrx);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_RGBA8888), QRhiTexture::RGBA8),
                 VideoShaderVariant::Rgba);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_RGBX8888), QRhiTexture::RGBA8),
                 VideoShaderVariant::Rgbx);

        // Unsupported format & incompatible packed fallback texture
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_UYVY)), VideoShaderVariant::Unsupported);
        QCOMPARE(selectVideoShaderVariant(makeFmt(QVideoFrameFormat::Format_NV12), QRhiTexture::R8, QRhiTexture::RGBA8),
                 VideoShaderVariant::Unsupported);

        // Plane counts
        QCOMPARE(videoShaderPlaneCount(VideoShaderVariant::Nv12Bt709Limited), 2);
        QCOMPARE(videoShaderPlaneCount(VideoShaderVariant::P010Bt709Limited), 2);
        QCOMPARE(videoShaderPlaneCount(VideoShaderVariant::I420Bt709Limited), 3);
        QCOMPARE(videoShaderPlaneCount(VideoShaderVariant::Bgrx), 1);
    }

    void bgraAlphaModeTracksEachFrame() {
        const QVideoFrame straight(QVideoFrameFormat({16, 16}, QVideoFrameFormat::Format_BGRA8888));
        const QVideoFrame premultiplied(QVideoFrameFormat({16, 16}, QVideoFrameFormat::Format_BGRA8888_Premultiplied));
        for (auto texture : {QRhiTexture::BGRA8, QRhiTexture::RGBA8}) {
            const auto variant = selectVideoShaderVariant(premultiplied.surfaceFormat(), texture);
            QCOMPARE(variant, selectVideoShaderVariant(straight.surfaceFormat(), texture));
            FusedVideoMaterial material(variant);
            material.setFrame(premultiplied, 1, QRectF(0, 0, 1, 1));
            QCOMPARE(material.uniforms().premultiplied, 1.f);
            QVERIFY(material.flags().testFlag(QSGMaterial::Blending));
            material.setFrame(straight, 2, QRectF(0, 0, 1, 1));
            QCOMPARE(material.uniforms().premultiplied, 0.f);
        }
    }

    void colorConversionMatchesLibyuvReference() {
        const auto nv12Bt709Lim =
            checkNv12AgainstLibyuv(VideoShaderVariant::Nv12Bt709Limited, &libyuv::kYuvH709Constants, false);
        const auto nv12Bt709Full =
            checkNv12AgainstLibyuv(VideoShaderVariant::Nv12Bt709Full, &libyuv::kYuvF709Constants, true);
        const auto nv12Bt601Lim =
            checkNv12AgainstLibyuv(VideoShaderVariant::Nv12Bt601Limited, &libyuv::kYuvI601Constants, false);
        const auto nv12Bt601Full =
            checkNv12AgainstLibyuv(VideoShaderVariant::Nv12Bt601Full, &libyuv::kYuvJPEGConstants, true);
        const auto nv12Bt2020Lim =
            checkNv12AgainstLibyuv(VideoShaderVariant::Nv12Bt2020Limited, &libyuv::kYuv2020Constants, false);
        const auto i420Bt709Lim =
            checkI420AgainstLibyuv(VideoShaderVariant::I420Bt709Limited, &libyuv::kYuvH709Constants, false);
        const auto i420Bt601Lim =
            checkI420AgainstLibyuv(VideoShaderVariant::I420Bt601Limited, &libyuv::kYuvI601Constants, false);

        qInfo("Equivalence vs libyuv (max LSB / mean LSB): "
              "NV12-709L=%d/%.3f NV12-709F=%d/%.3f NV12-601L=%d/%.3f NV12-601F=%d/%.3f "
              "NV12-2020L=%d/%.3f I420-709L=%d/%.3f I420-601L=%d/%.3f",
              nv12Bt709Lim.maxErr,
              nv12Bt709Lim.meanErr,
              nv12Bt709Full.maxErr,
              nv12Bt709Full.meanErr,
              nv12Bt601Lim.maxErr,
              nv12Bt601Lim.meanErr,
              nv12Bt601Full.maxErr,
              nv12Bt601Full.meanErr,
              nv12Bt2020Lim.maxErr,
              nv12Bt2020Lim.meanErr,
              i420Bt709Lim.maxErr,
              i420Bt709Lim.meanErr,
              i420Bt601Lim.maxErr,
              i420Bt601Lim.meanErr);

        // 1. Exact equivalence vs existing QtMultimedia GPU colorMatrix across all 6 (matrix x range) combos.
        const auto qt709L = checkAgainstQtMultimediaMatrix(VideoShaderVariant::Nv12Bt709Limited,
                                                           QVideoFrameFormat::Format_NV12,
                                                           QVideoFrameFormat::ColorSpace_BT709,
                                                           QVideoFrameFormat::ColorRange_Video);
        const auto qt709F = checkAgainstQtMultimediaMatrix(VideoShaderVariant::Nv12Bt709Full,
                                                           QVideoFrameFormat::Format_NV12,
                                                           QVideoFrameFormat::ColorSpace_BT709,
                                                           QVideoFrameFormat::ColorRange_Full);
        const auto qt601L = checkAgainstQtMultimediaMatrix(VideoShaderVariant::Nv12Bt601Limited,
                                                           QVideoFrameFormat::Format_NV12,
                                                           QVideoFrameFormat::ColorSpace_BT601,
                                                           QVideoFrameFormat::ColorRange_Video);
        const auto qt601F = checkAgainstQtMultimediaMatrix(VideoShaderVariant::Nv12Bt601Full,
                                                           QVideoFrameFormat::Format_NV12,
                                                           QVideoFrameFormat::ColorSpace_BT601,
                                                           QVideoFrameFormat::ColorRange_Full);
        const auto qt2020L = checkAgainstQtMultimediaMatrix(VideoShaderVariant::Nv12Bt2020Limited,
                                                            QVideoFrameFormat::Format_NV12,
                                                            QVideoFrameFormat::ColorSpace_BT2020,
                                                            QVideoFrameFormat::ColorRange_Video);
        const auto qt2020F = checkAgainstQtMultimediaMatrix(VideoShaderVariant::Nv12Bt2020Full,
                                                            QVideoFrameFormat::Format_NV12,
                                                            QVideoFrameFormat::ColorSpace_BT2020,
                                                            QVideoFrameFormat::ColorRange_Full);
        qInfo("Equivalence vs QtMultimedia GPU colorMatrix (max/mean LSB): "
              "709L=%d/%.4f 709F=%d/%.4f 601L=%d/%.4f 601F=%d/%.4f 2020L=%d/%.4f 2020F=%d/%.4f",
              qt709L.maxErr,
              qt709L.meanErr,
              qt709F.maxErr,
              qt709F.meanErr,
              qt601L.maxErr,
              qt601L.meanErr,
              qt601F.maxErr,
              qt601F.meanErr,
              qt2020L.maxErr,
              qt2020L.meanErr,
              qt2020F.maxErr,
              qt2020F.meanErr);
        QVERIFY(qt709L.maxErr <= 1);
        QVERIFY(qt709F.maxErr <= 1);
        QVERIFY(qt601L.maxErr <= 2);
        QVERIFY(qt2020L.maxErr <= 1);
        QVERIFY(qt2020F.maxErr <= 1);

        // 2. Equivalence vs libyuv reference.
        // Note: libyuv's 8-bit Q7 SIMD kUVToB saturates at 255/128 = 1.9922, whereas exact ITU-R
        // BT.709 Limited requires UB = 2.1124 and BT.2020 Limited requires UB = 2.1418.
        // Our float32 GPU shader implements the exact ITU-R formula (matching QtMultimedia to <=1 LSB)
        // and matches libyuv within <=2 LSB on all non-saturated channels.
        QVERIFY2(nv12Bt709Lim.maxErrRG <= 2,
                 qPrintable(QString("NV12 BT.709 limited RG max err %1").arg(nv12Bt709Lim.maxErrRG)));
        QVERIFY2(nv12Bt709Full.maxErr <= 2,
                 qPrintable(QString("NV12 BT.709 full max err %1").arg(nv12Bt709Full.maxErr)));
        QVERIFY2(nv12Bt601Lim.maxErr <= 2,
                 qPrintable(QString("NV12 BT.601 limited max err %1").arg(nv12Bt601Lim.maxErr)));
        QVERIFY2(nv12Bt601Full.maxErr <= 2,
                 qPrintable(QString("NV12 BT.601 full max err %1").arg(nv12Bt601Full.maxErr)));
        QVERIFY2(nv12Bt2020Lim.maxErrRG <= 2,
                 qPrintable(QString("NV12 BT.2020 limited RG max err %1").arg(nv12Bt2020Lim.maxErrRG)));
        QVERIFY2(i420Bt709Lim.maxErrRG <= 2,
                 qPrintable(QString("I420 BT.709 limited RG max err %1").arg(i420Bt709Lim.maxErrRG)));
        QVERIFY2(i420Bt601Lim.maxErr <= 2,
                 qPrintable(QString("I420 BT.601 limited max err %1").arg(i420Bt601Lim.maxErr)));

        // Verify 10-bit P010 exact black/white/neutral endpoints (MSB-aligned in 16-bit UNORM).
        const auto p010Black = convertYuvSample(VideoShaderVariant::P010Bt709Limited,
                                                4096.0f / 65535.0f,
                                                32768.0f / 65535.0f,
                                                32768.0f / 65535.0f);
        const auto p010White = convertYuvSample(VideoShaderVariant::P010Bt709Limited,
                                                60160.0f / 65535.0f,
                                                32768.0f / 65535.0f,
                                                32768.0f / 65535.0f);
        for (int c = 0; c < 3; ++c) {
            QVERIFY(std::abs(p010Black[c] - 0.0f) < 1e-4f);
            QVERIFY(std::abs(p010White[c] - 1.0f) < 1e-4f);
        }
    }

    void roundedCornersTrackRadiusAndTextureViewport() {
        FusedVideoOutput output;
        QSignalSpy changes(&output, &FusedVideoOutput::cornerRadiusChanged);
        QCOMPARE(output.cornerRadius(), 0.0);
        output.setCornerRadius(-1);
        QCOMPARE(changes.count(), 0);
        QVERIFY(output.setProperty("cornerRadius", 12.5));
        output.setCornerRadius(12.5);
        QCOMPARE(output.cornerRadius(), 12.5);
        QCOMPARE(changes.count(), 1);

        for (auto variant : allVideoShaderVariants()) {
            FusedVideoMaterial material(variant);
            const bool hasAlpha = variant == VideoShaderVariant::Bgra || variant == VideoShaderVariant::Rgba;
            QCOMPARE(material.flags().testFlag(QSGMaterial::Blending), hasAlpha);
            material.setFrame({}, 1, QRectF(0.25, 1, 0.5, -1));
            const QSizeF size(160, 120);
            const QRectF quad(0, 15, 160, 90);
            material.setCorners(size, quad, output.cornerRadius());
            QVERIFY(material.flags().testFlag(QSGMaterial::Blending));
            const auto& data = material.uniforms();
            QCOMPARE(data.cornerRadius, 12.5f);
            QCOMPARE(data.itemSize[0], 160.f);
            QCOMPARE(data.itemSize[1], 120.f);
            QCOMPARE(data.texToItem[0], 320.f);
            QCOMPARE(data.texToItem[1], -90.f);
            QCOMPARE(data.texToItem[2], -80.f);
            QCOMPARE(data.texToItem[3], 105.f);
            material.setCorners(size, quad, 200);
            QCOMPARE(data.cornerRadius, 60.f);
            material.setCorners(size, quad, 0);
            QCOMPARE(material.flags().testFlag(QSGMaterial::Blending), hasAlpha);
            QCOMPARE(data.cornerRadius, 0.f);
        }
        output.setCornerRadius(-5);
        QCOMPARE(output.cornerRadius(), 0.0);
        QCOMPARE(changes.count(), 2);
    }

    void fusedVideoOutputTracksSinkAndGeometry() {
        FusedVideoOutput output;
        output.setSize(QSizeF(640.0, 480.0));
        QVERIFY(output.videoSink() != nullptr);
        QCOMPARE(output.fillMode(), FusedVideoOutput::PreserveAspectFit);

        std::vector<uint8_t> y(1920 * 1080, 128);
        std::vector<uint8_t> uv(1920 * 540, 128);
        const QVideoFrame nv12Frame = VideoSinks::wrap(driscord::media::DecodedVideoFrameView{
            .y = y.data(),
            .u = uv.data(),
            .y_stride = 1920,
            .u_stride = 1920,
            .width = 1920,
            .height = 1080,
            .color = driscord::media::VideoColor::Bt709Limited,
            .format = driscord::media::DecodedVideoFormat::Nv12,
            .keep_alive = {},
        });
        output.videoSink()->setVideoFrame(nv12Frame);

        QCOMPARE(output.sourceRect(), QRectF(0.0, 0.0, 1920.0, 1080.0));
        QCOMPARE(output.contentRect(), QRectF(0.0, 60.0, 640.0, 360.0));
        QCOMPARE(output.activeShaderVariant(), QStringLiteral("nv12_bt709_limited"));

        output.setSize(QSizeF(640.0, 450.0));
        output.setFillMode(FusedVideoOutput::PreserveAspectCrop);
        QCOMPARE(output.contentRect(), QRectF(-80.0, 0.0, 800.0, 450.0));

        output.setSize(QSizeF(640.0, 320.0));
        QCOMPARE(output.contentRect(), QRectF(0.0, -20.0, 640.0, 360.0));

        output.setFillMode(FusedVideoOutput::Stretch);
        QCOMPARE(output.contentRect(), QRectF(0.0, 0.0, 640.0, 320.0));

        std::vector<uint8_t> u(320 * 180, 128);
        std::vector<uint8_t> v(320 * 180, 128);
        std::vector<uint8_t> ySmall(640 * 360, 128);
        const QVideoFrame i420Frame = VideoSinks::wrap(driscord::media::DecodedVideoFrameView{
            .y = ySmall.data(),
            .u = u.data(),
            .v = v.data(),
            .y_stride = 640,
            .u_stride = 320,
            .v_stride = 320,
            .width = 640,
            .height = 360,
            .color = driscord::media::VideoColor::Bt601Full,
            .format = driscord::media::DecodedVideoFormat::I420,
            .keep_alive = {},
        });
        output.videoSink()->setVideoFrame(i420Frame);
        QCOMPARE(output.activeShaderVariant(), QStringLiteral("i420_bt601_full"));
    }

    void benchmark4k60CpuConversionVsShaderSelection() {
        constexpr int kW = 3840;
        constexpr int kH = 2160;
        constexpr int kFrames = 15;
        std::vector<uint8_t> y(static_cast<size_t>(kW) * kH, 128);
        std::vector<uint8_t> uv(static_cast<size_t>(kW) * (kH / 2), 128);
        std::vector<uint8_t> argb(static_cast<size_t>(kW) * kH * 4);

        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < kFrames; ++i) {
            QCOMPARE(libyuv::NV12ToARGBMatrix(y.data(),
                                              kW,
                                              uv.data(),
                                              kW,
                                              argb.data(),
                                              kW * 4,
                                              &libyuv::kYuvH709Constants,
                                              kW,
                                              kH),
                     0);
        }
        const double cpuMsPerFrame = static_cast<double>(timer.nsecsElapsed()) / (1e6 * kFrames);

        QVideoFrameFormat fmt(QSize(kW, kH), QVideoFrameFormat::Format_NV12);
        fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        fmt.setColorRange(QVideoFrameFormat::ColorRange_Video);
        timer.restart();
        volatile int sink = 0;
        for (int i = 0; i < 100000; ++i)
            sink += static_cast<int>(selectVideoShaderVariant(fmt, QRhiTexture::R8, QRhiTexture::RG8));
        const double dispatchNs = static_cast<double>(timer.nsecsElapsed()) / 100000.0;

        qInfo("4K (3840x2160) NV12->ARGB CPU libyuv: %.2f ms/frame (%.1f%% of 16.67ms 60fps budget); "
              "specialized GPU shader selection: %.1f ns/frame (sink=%d)",
              cpuMsPerFrame,
              (cpuMsPerFrame / 16.667) * 100.0,
              dispatchNs,
              static_cast<int>(sink));
        QVERIFY(cpuMsPerFrame > 0.0);
    }

    void compareSpecializedVsQtMultimediaStockShaders() {
        auto countSpirvInstructions = [](const QByteArray& spvBytes) -> std::pair<int, int> {
            // SPIR-V header is 5 32-bit words; each instruction starts with (wordCount << 16) | opcode.
            // OpBranchConditional = 250, OpSwitch = 251, OpSelectionMerge = 247.
            if (spvBytes.size() < 20 || (spvBytes.size() % 4) != 0)
                return {0, 0};
            const auto* words = reinterpret_cast<const uint32_t*>(spvBytes.constData());
            const size_t totalWords = static_cast<size_t>(spvBytes.size()) / 4;
            int instCount = 0;
            int branchCount = 0;
            size_t pos = 5;
            while (pos < totalWords) {
                const uint32_t word = words[pos];
                const uint32_t wc = word >> 16;
                const uint32_t op = word & 0xFFFFu;
                if (wc == 0 || pos + wc > totalWords)
                    break;
                ++instCount;
                if (op == 250u || op == 251u)
                    ++branchCount;
                pos += wc;
            }
            return {instCount, branchCount};
        };

        auto inspect = [&](const QString& label, const QString& path) {
            const QShader shader = loadShader(path);
            QVERIFY2(shader.isValid(), qPrintable("Failed to load " + path));
            const QShaderCode spv = shader.shader(QShaderKey(QShader::SpirvShader, QShaderVersion(100)));
            const QShaderCode glsl = shader.shader(QShaderKey(QShader::GlslShader, QShaderVersion(150)));
            const QByteArray glslCode = glsl.shader();
            const int branches = glslCode.count("if (") + glslCode.count("if(") + glslCode.count("switch");
            const auto [spirvInsts, spirvBranches] = countSpirvInstructions(spv.shader());
            const auto ublocks = shader.description().uniformBlocks();
            const int uboBytes = ublocks.isEmpty() ? 0 : ublocks.first().size;
            qInfo("Shader [%s]: path=%s spirv_bytes=%lld spirv_insts=%d spirv_branches=%d "
                  "ubo_bytes=%d glsl_branches=%d glsl_lines=%d",
                  qPrintable(label),
                  qPrintable(path),
                  static_cast<long long>(spv.shader().size()),
                  spirvInsts,
                  spirvBranches,
                  uboBytes,
                  branches,
                  static_cast<int>(glslCode.count('\n')));
        };

        QVideoFrameFormat nv12Fmt(QSize(3840, 2160), QVideoFrameFormat::Format_NV12);
        nv12Fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        nv12Fmt.setColorRange(QVideoFrameFormat::ColorRange_Video);
        QVideoFrameFormat i420Fmt(QSize(3840, 2160), QVideoFrameFormat::Format_YUV420P);
        i420Fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        i420Fmt.setColorRange(QVideoFrameFormat::ColorRange_Video);
        QVideoFrameFormat p010Fmt(QSize(3840, 2160), QVideoFrameFormat::Format_P010);
        p010Fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        p010Fmt.setColorRange(QVideoFrameFormat::ColorRange_Video);

        inspect("QtMultimedia stock NV12", QVideoTextureHelper::fragmentShaderFileName(nv12Fmt, nullptr));
        inspect("Driscord fused NV12 BT.709L", videoFragmentShaderPath(VideoShaderVariant::Nv12Bt709Limited));
        inspect("QtMultimedia stock P010", QVideoTextureHelper::fragmentShaderFileName(p010Fmt, nullptr));
        inspect("Driscord fused P010 BT.709L", videoFragmentShaderPath(VideoShaderVariant::P010Bt709Limited));
        inspect("QtMultimedia stock I420", QVideoTextureHelper::fragmentShaderFileName(i420Fmt, nullptr));
        inspect("Driscord fused I420 BT.709L", videoFragmentShaderPath(VideoShaderVariant::I420Bt709Limited));
    }

    void fusedVideoOutputReceivesDirectFramesWithoutVideoSink() {
        VideoSinks sinks;
        FusedVideoOutput output;
        output.setSize(QSizeF(640.0, 360.0));

        QSignalSpy frameSpy(&output, &FusedVideoOutput::videoFrameChanged);
        QSignalSpy sizeSpy(&output, &FusedVideoOutput::videoSizeChanged);
        QSignalSpy hasFrameSpy(&output, &FusedVideoOutput::hasFrameChanged);

        QVERIFY(!output.hasFrame());
        QVERIFY(!output.videoSize().isValid());

        sinks.registerSink(QStringLiteral("stream:direct"), &output);

        std::vector<uint8_t> y(1280 * 720, 180);
        std::vector<uint8_t> uv(1280 * 360, 128);
        sinks.show(QStringLiteral("stream:direct"),
                   driscord::media::DecodedVideoFrameView{
                       .y = y.data(),
                       .u = uv.data(),
                       .y_stride = 1280,
                       .u_stride = 1280,
                       .width = 1280,
                       .height = 720,
                       .color = driscord::media::VideoColor::Bt709Limited,
                       .format = driscord::media::DecodedVideoFormat::Nv12,
                       .keep_alive = {},
                   });

        QVERIFY(output.hasFrame());
        QCOMPARE(output.videoSize(), QSize(1280, 720));
        QCOMPARE(output.sourceRect(), QRectF(0.0, 0.0, 1280.0, 720.0));
        QCOMPARE(output.contentRect(), QRectF(0.0, 0.0, 640.0, 360.0));
        QCOMPARE(frameSpy.count(), 1);
        QCOMPARE(sizeSpy.count(), 1);
        QCOMPARE(hasFrameSpy.count(), 1);

        sinks.unregisterSink(QStringLiteral("stream:direct"), &output);
        QVERIFY(!output.hasFrame());
        QVERIFY(!output.videoSize().isValid());
        QCOMPARE(hasFrameSpy.count(), 2);
    }

    void sinkChangesDuringDelivery_data() {
        QTest::addColumn<bool>("wrapped");
        QTest::addColumn<QString>("action");
        for (const auto* action : {"unsubscribe", "destroy", "hold"}) {
            QTest::addRow("view-%s", action) << false << QString::fromLatin1(action);
            QTest::addRow("frame-%s", action) << true << QString::fromLatin1(action);
        }
    }

    void sinkChangesDuringDelivery() {
        QFETCH(bool, wrapped);
        QFETCH(QString, action);
        const auto id = QStringLiteral("stream:shared");
        VideoSinks sinks;
        FusedVideoOutput first;
        auto second = std::make_unique<QVideoSink>();
        sinks.registerSink(id, &first);
        sinks.registerSink(id, second.get());
        QList<int> received;
        connect(second.get(), &QVideoSink::videoFrameChanged, this, [&](const QVideoFrame& frame) {
            if (frame.isValid())
                received.append(frame.width());
        });
        QImage source(4, 2, QImage::Format_RGB32);
        source.fill(Qt::blue);
        const driscord::media::BgraVideoFrameView incoming{.data = source.constBits(),
                                                           .stride = 16,
                                                           .width = 4,
                                                           .height = 2,
                                                           .keep_alive = {}};
        connect(
            &first,
            &FusedVideoOutput::videoFrameChanged,
            this,
            [&] {
                if (action == "unsubscribe")
                    sinks.unregisterSink(id, second.get());
                else if (action == "destroy")
                    second.reset();
                else {
                    auto held = incoming;
                    held.width = 2;
                    sinks.hold(id, held);
                }
            },
            Qt::SingleShotConnection);
        if (wrapped)
            sinks.show(id, VideoSinks::wrap(incoming));
        else
            sinks.show(id, incoming);
        QVERIFY(first.hasFrame());
        if (action == "hold") {
            QCOMPARE(first.videoSize(), QSize(2, 2));
            QCOMPARE(received, QList<int>{2});
        } else {
            QVERIFY(received.isEmpty());
            sinks.unregisterSink(id, &first);
            QVERIFY(!sinks.hasSink(id));
        }
    }

    void softwareBufferReusesStorage() {
        SoftwareVideoBuffer buffer;
        for (auto format : {QVideoFrameFormat::Format_NV12, QVideoFrameFormat::Format_YUV420P}) {
            QVideoFrameFormat fmt(QSize(320, 180), format);
            fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
            fmt.setColorRange(QVideoFrameFormat::ColorRange_Video);
            QVideoFrame frame(fmt);
            for (const QSize size : {QSize(160, 90), fmt.frameSize()}) {
                const uchar* pixels = nullptr;
                const char* scaled = nullptr;
                for (int luma : {16, 235}) {
                    QVERIFY(frame.map(QVideoFrame::WriteOnly));
                    for (int i = 0; i < frame.planeCount(); ++i)
                        std::memset(frame.bits(i), i ? 128 : luma, frame.mappedBytes(i));
                    frame.unmap();
                    QVERIFY(buffer.prepare(frame, size));
                    QCOMPARE(buffer.image.size(), size);
                    QCOMPARE(buffer.scaled.isEmpty(), size == fmt.frameSize());
                    QCOMPARE(buffer.image.pixelColor(0, 0), QColor(luma == 16 ? Qt::black : Qt::white));
                    if (pixels) {
                        QVERIFY(buffer.image.constBits() == pixels);
                        QVERIFY(buffer.scaled.constData() == scaled);
                    }
                    pixels = buffer.image.constBits();
                    scaled = buffer.scaled.constData();
                }
            }
        }
    }

    void softwareBufferDetachesFromRetainedFrame() {
        QVideoFrameFormat fmt(QSize(64, 36), QVideoFrameFormat::Format_NV12);
        fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
        fmt.setColorRange(QVideoFrameFormat::ColorRange_Video);
        QVideoFrame frame(fmt);
        SoftwareVideoBuffer buffer;
        QVERIFY(frame.map(QVideoFrame::WriteOnly));
        std::memset(frame.bits(0), 16, frame.mappedBytes(0));
        std::memset(frame.bits(1), 128, frame.mappedBytes(1));
        frame.unmap();
        QVERIFY(buffer.prepare(frame, fmt.frameSize()));
        const QImage retained = buffer.image;
        QVERIFY(retained.constBits() == buffer.image.constBits());

        QVERIFY(frame.map(QVideoFrame::WriteOnly));
        std::memset(frame.bits(0), 235, frame.mappedBytes(0));
        std::memset(frame.bits(1), 128, frame.mappedBytes(1));
        frame.unmap();
        QVERIFY(buffer.prepare(frame, fmt.frameSize()));
        QVERIFY(buffer.image.isDetached());
        QVERIFY(retained.constBits() != buffer.image.constBits());
        QCOMPARE(retained.pixelColor(0, 0), QColor(Qt::black));
        QCOMPARE(buffer.image.pixelColor(0, 0), QColor(Qt::white));
    }

    void softwareTileFiltersFineDetail_data() {
        QTest::addColumn<bool>("nv12");
        QTest::newRow("NV12") << true;
        QTest::newRow("I420") << false;
    }

    void softwareTileFiltersFineDetail() {
        QFETCH(bool, nv12);
        if (QQuickWindow::sceneGraphBackend() != QLatin1String("software"))
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        QQuickWindow window;
        window.resize(160, 90);
        FusedVideoOutput output(window.contentItem());
        output.setSize(window.size());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto size = window.grabWindow().size() * 8;
        const int w = size.width();
        const int h = size.height();
        QVERIFY(w > 0 && h > 0);
        // Two bright columns per eight should average to Y=120, without flicker or colour shifts.
        std::vector<uint8_t> y(w * h, 80);
        for (int x = 3; x < w * h; x += 8) y[x] = y[x + 1] = 240;
        std::vector<uint8_t> u(w * h / 2, 96);
        std::vector<uint8_t> v(w * h / 4, 176);
        if (nv12)
            for (size_t x = 1; x < u.size(); x += 2) u[x] = 176;
        output.setVideoFrame(VideoSinks::wrap(driscord::media::DecodedVideoFrameView{
            .y = y.data(),
            .u = u.data(),
            .v = nv12 ? nullptr : v.data(),
            .y_stride = w,
            .u_stride = nv12 ? w : w / 2,
            .v_stride = nv12 ? 0 : w / 2,
            .width = w,
            .height = h,
            .color = driscord::media::VideoColor::Bt601Full,
            .format = nv12 ? driscord::media::DecodedVideoFormat::Nv12 : driscord::media::DecodedVideoFormat::I420,
            .keep_alive = {},
        }));
        const auto tile = window.grabWindow();
        const auto center = tile.pixelColor(tile.width() / 2, tile.height() / 2);
        // BT.601 full range conversion of YUV (120, 96, 176), allowing fixed-point rounding.
        QVERIFY2(std::abs(center.red() - 187) <= 2 && std::abs(center.green() - 97) <= 2 &&
                     std::abs(center.blue() - 63) <= 2,
                 qPrintable(center.name()));
        QCOMPARE(output.videoSize(), size);

        // A paused screen share zooms using a transform without changing the item size.
        output.setTransformOrigin(QQuickItem::TopLeft);
        output.setScale(4);
        output.setProperty("softwareZoom", 4.0);
        const auto zoomed = window.grabWindow();
        // Each output pixel covers a pair of source columns at 4x zoom.
        QVERIFY(zoomed.pixelColor(0, 10).green() < 70);
        QVERIFY(zoomed.pixelColor(1, 10).green() > 115);
        output.setScale(1);
        output.setProperty("softwareZoom", 1.0);
        QCOMPARE(window.grabWindow(), tile);

        // Growing a paused tile must restore source detail without receiving another frame.
        output.setSize(QSizeF(window.size()) * 8);
        const auto enlarged = window.grabWindow();
        QVERIFY(enlarged.pixelColor(3, 10).green() > 200);
        QVERIFY(enlarged.pixelColor(1, 10).green() < 70);
    }

    void smallScreenSharePreservesTextCoverage() {
        if (QQuickWindow::sceneGraphBackend() != QLatin1String("software"))
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        QQuickWindow window;
        window.resize(320, 180);
        FusedVideoOutput output(window.contentItem());
        output.setSize(window.size());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto tile = window.grabWindow().size();
        QVERIFY(!tile.isEmpty());
        QImage document(tile * 6, QImage::Format_Grayscale8);
        document.fill(Qt::white);
        QPainter painter(&document);
        auto font = painter.font();
        font.setPixelSize(42);
        painter.setFont(font);
        for (int line = 60; line < document.height(); line += 60)
            painter.drawText(30, line, QStringLiteral("Driscord  Shared screen   1920 x 1080   60 fps"));
        painter.end();

        const std::vector<uint8_t> uv(document.width() * document.height() / 2, 128);
        output.setVideoFrame(VideoSinks::wrap(driscord::media::DecodedVideoFrameView{
            .y = document.constBits(),
            .u = uv.data(),
            .y_stride = int(document.bytesPerLine()),
            .u_stride = document.width(),
            .width = document.width(),
            .height = document.height(),
            .color = driscord::media::VideoColor::Bt709Full,
            .format = driscord::media::DecodedVideoFormat::Nv12,
            .keep_alive = {},
        }));
        const auto actual = window.grabWindow();
        const auto reference = document.scaled(tile, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QCOMPARE(actual.size(), reference.size());
        int error = 0, ink = 0;
        for (int row = 0; row < tile.height(); ++row) {
            for (int col = 0; col < tile.width(); ++col) {
                const int expected = qRed(reference.pixel(col, row));
                if (expected < 250) {
                    ++ink;
                    error += std::abs(qRed(actual.pixel(col, row)) - expected);
                }
            }
        }
        QVERIFY(ink > 0);
        const double meanError = double(error) / ink;
        qInfo() << "Shared text mean luma error" << meanError;
        QVERIFY(meanError < 6);
    }

    void fusedVideoOutputRendersInSoftwareBackend() {
        if (QQuickWindow::sceneGraphBackend() != QLatin1String("software"))
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);

        QQuickWindow window;
        window.setColor(Qt::black);
        window.resize(160, 120);

        FusedVideoOutput output(window.contentItem());
        output.setSize(QSizeF(160.0, 120.0));
        output.setFillMode(FusedVideoOutput::PreserveAspectFit);

        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        VideoSinks sinks;
        sinks.registerSink(QStringLiteral("stream:sw"), &output);

        // 16:9 green I420 frame inside 4:3 window -> 160x90 centered at y=[15, 105].
        constexpr int kW = 160;
        constexpr int kH = 90;
        std::vector<uint8_t> y(kW * kH, 173);
        std::vector<uint8_t> u((kW / 2) * (kH / 2), 42);
        std::vector<uint8_t> v((kW / 2) * (kH / 2), 26);
        sinks.show(QStringLiteral("stream:sw"),
                   driscord::media::DecodedVideoFrameView{
                       .y = y.data(),
                       .u = u.data(),
                       .v = v.data(),
                       .y_stride = kW,
                       .u_stride = kW / 2,
                       .v_stride = kW / 2,
                       .width = kW,
                       .height = kH,
                       .color = driscord::media::VideoColor::Bt709Limited,
                       .format = driscord::media::DecodedVideoFormat::I420,
                       .keep_alive = {},
                   });

        QImage fitGrab = window.grabWindow();
        QCOMPARE(window.rendererInterface()->graphicsApi(), QSGRendererInterface::Software);
        QVERIFY(window.rhi() == nullptr);
        QVERIFY(!fitGrab.isNull());
        const auto firstSerial = output.preparedSerial();
        QVERIFY(firstSerial != 0);
        const QColor fitCenter = fitGrab.pixelColor(80, 60);
        // Match the fixed-point BT.709 matrix, including libyuv's saturated blue coefficient.
        QRgb reference{};
        QCOMPARE(libyuv::I420ToARGBMatrix(y.data(),
                                          kW,
                                          u.data(),
                                          kW / 2,
                                          v.data(),
                                          kW / 2,
                                          reinterpret_cast<uint8_t*>(&reference),
                                          4,
                                          &libyuv::kYuvH709Constants,
                                          1,
                                          1),
                 0);
        QCOMPARE(fitCenter.rgb(), reference);
        const QColor fitTopBar = fitGrab.pixelColor(80, 5);
        QVERIFY2(fitCenter.green() > 150 && fitCenter.green() > fitCenter.red() + 40 &&
                     fitCenter.green() > fitCenter.blue() + 40,
                 qPrintable(QStringLiteral("Expected green center pixel, got %1").arg(fitCenter.name())));
        QVERIFY2(fitTopBar.red() < 10 && fitTopBar.green() < 10 && fitTopBar.blue() < 10,
                 qPrintable(QStringLiteral("Expected black letterbox bar, got %1").arg(fitTopBar.name())));

        // PreserveAspectCrop fills the entire 160x120 item including y=5.
        output.setFillMode(FusedVideoOutput::PreserveAspectCrop);
        QImage cropGrab = window.grabWindow();
        QCOMPARE(output.preparedSerial(), firstSerial);
        const QColor cropTop = cropGrab.pixelColor(80, 5);
        QVERIFY2(cropTop.green() > 150 && cropTop.green() > cropTop.red() + 40,
                 qPrintable(QStringLiteral("Expected green cropped top pixel, got %1").arg(cropTop.name())));

        output.setCornerRadius(24);
        const auto rounded = window.grabWindow();
        QCOMPARE(rounded.pixelColor(0, 0), QColor(Qt::black));
        QCOMPARE(rounded.pixelColor(80, 60), fitCenter);
        QCOMPARE(output.preparedSerial(), firstSerial);
        output.setCornerRadius(0);
        QCOMPARE(window.grabWindow(), cropGrab);

        // Full-range NV12 must keep dark grey above the limited-range black level.
        std::fill(y.begin(), y.end(), 16);
        std::vector<uint8_t> uv(kW * kH / 2, 128);
        sinks.show(QStringLiteral("stream:sw"),
                   driscord::media::DecodedVideoFrameView{
                       .y = y.data(),
                       .u = uv.data(),
                       .y_stride = kW,
                       .u_stride = kW,
                       .width = kW,
                       .height = kH,
                       .color = driscord::media::VideoColor::Bt601Full,
                       .format = driscord::media::DecodedVideoFormat::Nv12,
                       .keep_alive = {},
                   });
        QCOMPARE(window.grabWindow().pixelColor(80, 60), QColor(16, 16, 16));

        // BGRA frame replaces the previous software texture.
        QImage redImage(kW, kH, QImage::Format_RGB32);
        redImage.fill(QColor(220, 20, 20));
        sinks.show(QStringLiteral("stream:sw"),
                   driscord::media::BgraVideoFrameView{
                       .data = redImage.constBits(),
                       .stride = static_cast<int>(redImage.bytesPerLine()),
                       .width = kW,
                       .height = kH,
                       .keep_alive = {},
                   });
        QImage bgraGrab = window.grabWindow();
        QVERIFY(output.preparedSerial() > firstSerial);
        const QColor bgraCenter = bgraGrab.pixelColor(80, 60);
        QVERIFY2(bgraCenter.red() > 180 && bgraCenter.green() < 40 && bgraCenter.blue() < 40,
                 qPrintable(QStringLiteral("Expected red BGRA pixel, got %1").arg(bgraCenter.name())));

        // Unregistering clears the rendered frame back to the black background.
        sinks.unregisterSink(QStringLiteral("stream:sw"), &output);
        QImage clearedGrab = window.grabWindow();
        QCOMPARE(output.preparedSerial(), 0u);
        const QColor clearedCenter = clearedGrab.pixelColor(80, 60);
        QVERIFY2(clearedCenter.red() < 10 && clearedCenter.green() < 10 && clearedCenter.blue() < 10,
                 qPrintable(QStringLiteral("Expected black cleared pixel, got %1").arg(clearedCenter.name())));
    }

    void softwareRendererHandlesAlternatingColorsAndResizes() {
        if (QQuickWindow::sceneGraphBackend() != QLatin1String("software"))
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);

        QQuickWindow window;
        window.setColor(Qt::black);
        window.resize(160, 120);

        FusedVideoOutput output(window.contentItem());
        output.setSize(QSizeF(160.0, 120.0));
        output.setFillMode(FusedVideoOutput::PreserveAspectFit);

        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        VideoSinks sinks;
        sinks.registerSink(QStringLiteral("stream:alt"), &output);

        // Alternate bright red and bright blue NV12 frames across 10 iterations to exercise buffer reuse.
        std::vector<QImage> grabs;
        for (int iter = 0; iter < 10; ++iter) {
            const int w = iter < 6 ? 160 : 128;
            const int h = iter < 6 ? 90 : 72;
            const bool red = (iter % 2) == 0;
            std::vector<uint8_t> y(static_cast<size_t>(w) * h, red ? 63 : 32);
            std::vector<uint8_t> uv(static_cast<size_t>(w) * (h / 2));
            for (size_t i = 0; i < uv.size(); i += 2) {
                uv[i + 0] = red ? 102 : 240;
                uv[i + 1] = red ? 240 : 118;
            }
            sinks.show(QStringLiteral("stream:alt"),
                       driscord::media::DecodedVideoFrameView{
                           .y = y.data(),
                           .u = uv.data(),
                           .y_stride = w,
                           .u_stride = w,
                           .width = w,
                           .height = h,
                           .color = driscord::media::VideoColor::Bt709Limited,
                           .format = driscord::media::DecodedVideoFormat::Nv12,
                           .keep_alive = {},
                       });
            QImage grabbed = window.grabWindow();
            QVERIFY(!grabbed.isNull());
            const QColor c = grabbed.pixelColor(80, 60);
            if (red) {
                QVERIFY2(c.red() > 180 && c.blue() < 50, qPrintable(c.name()));
            } else {
                QVERIFY2(c.blue() > 180 && c.red() < 50, qPrintable(c.name()));
            }
            grabs.push_back(grabbed);
        }
        sinks.unregisterSink(QStringLiteral("stream:alt"), &output);
    }

    void videoSinksWrapValidatesGeometryAndCopiesTightOrPaddedFrames() {
        // Odd-width padded I420 unowned copy must preserve pixels independently of source lifetime.
        constexpr int w = 13;
        constexpr int h = 9;
        constexpr int cw = (w + 1) / 2;
        constexpr int ch = (h + 1) / 2;
        constexpr int yStride = w + 7;
        constexpr int uStride = cw + 5;
        constexpr int vStride = cw + 3;

        std::vector<uint8_t> y(static_cast<size_t>(yStride) * h, 0xEE);
        std::vector<uint8_t> u(static_cast<size_t>(uStride) * ch, 0xDD);
        std::vector<uint8_t> v(static_cast<size_t>(vStride) * ch, 0xCC);
        for (int row = 0; row < h; ++row) std::memset(y.data() + static_cast<size_t>(row) * yStride, 20 + row, w);
        for (int row = 0; row < ch; ++row) {
            std::memset(u.data() + static_cast<size_t>(row) * uStride, 80 + row, cw);
            std::memset(v.data() + static_cast<size_t>(row) * vStride, 160 + row, cw);
        }

        QVideoFrame wrapped = VideoSinks::wrap(driscord::media::DecodedVideoFrameView{
            .y = y.data(),
            .u = u.data(),
            .v = v.data(),
            .y_stride = yStride,
            .u_stride = uStride,
            .v_stride = vStride,
            .width = w,
            .height = h,
            .color = driscord::media::VideoColor::Bt709Limited,
            .format = driscord::media::DecodedVideoFormat::I420,
            .keep_alive = {},
        });
        QVERIFY(wrapped.isValid());
        std::fill(y.begin(), y.end(), 0);
        std::fill(u.begin(), u.end(), 0);
        std::fill(v.begin(), v.end(), 0);

        QVERIFY(wrapped.map(QVideoFrame::ReadOnly));
        QCOMPARE(wrapped.bits(0)[0], uchar(20));
        QCOMPARE(wrapped.bits(0)[(h - 1) * wrapped.bytesPerLine(0) + (w - 1)], uchar(20 + h - 1));
        QCOMPARE(wrapped.bits(1)[(ch - 1) * wrapped.bytesPerLine(1) + (cw - 1)], uchar(80 + ch - 1));
        QCOMPARE(wrapped.bits(2)[(ch - 1) * wrapped.bytesPerLine(2) + (cw - 1)], uchar(160 + ch - 1));
        wrapped.unmap();

        // Tight BGRA unowned copy preserves distinct row bytes after source mutation.
        std::vector<uint8_t> bgra(static_cast<size_t>(16 * 4) * 6);
        for (int row = 0; row < 6; ++row) std::memset(bgra.data() + static_cast<size_t>(row) * 64, 40 + row, 64);
        QVideoFrame bgraWrapped = VideoSinks::wrap(driscord::media::BgraVideoFrameView{
            .data = bgra.data(),
            .stride = 64,
            .width = 16,
            .height = 6,
            .keep_alive = {},
        });
        QVERIFY(bgraWrapped.isValid());
        std::fill(bgra.begin(), bgra.end(), 0);
        QVERIFY(bgraWrapped.map(QVideoFrame::ReadOnly));
        QCOMPARE(bgraWrapped.bits(0)[0], uchar(40));
        QCOMPARE(bgraWrapped.bits(0)[5 * bgraWrapped.bytesPerLine(0) + 63], uchar(45));
        bgraWrapped.unmap();

        // Invalid dimensions, null planes, short strides, and overflowing strides return invalid QVideoFrame.
        QVERIFY(!VideoSinks::wrap(driscord::media::DecodedVideoFrameView{
                                      .y = nullptr,
                                      .u = u.data(),
                                      .v = v.data(),
                                      .y_stride = w,
                                      .u_stride = cw,
                                      .v_stride = cw,
                                      .width = w,
                                      .height = h,
                                      .color = driscord::media::VideoColor::Bt709Limited,
                                      .format = driscord::media::DecodedVideoFormat::I420,
                                      .keep_alive = {},
                                  })
                     .isValid());
        QVERIFY(!VideoSinks::wrap(driscord::media::DecodedVideoFrameView{
                                      .y = y.data(),
                                      .u = u.data(),
                                      .v = v.data(),
                                      .y_stride = w - 1,
                                      .u_stride = cw,
                                      .v_stride = cw,
                                      .width = w,
                                      .height = h,
                                      .color = driscord::media::VideoColor::Bt709Limited,
                                      .format = driscord::media::DecodedVideoFormat::I420,
                                      .keep_alive = {},
                                  })
                     .isValid());
        QVERIFY(!VideoSinks::wrap(driscord::media::BgraVideoFrameView{
                                      .data = bgra.data(),
                                      .stride = 60,
                                      .width = 16,
                                      .height = 6,
                                      .keep_alive = {},
                                  })
                     .isValid());
        QVERIFY(!VideoSinks::wrap(driscord::media::BgraVideoFrameView{
                                      .data = bgra.data(),
                                      .stride = std::numeric_limits<int>::max(),
                                      .width = 16,
                                      .height = 6,
                                      .keep_alive = {},
                                  })
                     .isValid());
    }
};

QTEST_MAIN(TestVideoShaders)
#include "test_video_shaders.moc"
