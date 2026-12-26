#include "media/CameraEffects.h"

#include "third_party/libyuv/include/libyuv/convert.h"
#include "third_party/libyuv/include/libyuv/convert_from.h"
#include "third_party/libyuv/include/libyuv/convert_from_argb.h"

#include <QAbstractVideoBuffer>
#include <QColor>
#include <QFile>
#include <QImage>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoFrameFormat>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace {

    struct CustomPlaneBuffer {
        QVideoFrameFormat format;
        int planeCount = 1;
        std::array<std::vector<uint8_t>, 3> planes;
        std::array<int, 3> strides{};
        std::array<int, 3> reportedSizes{};
    };

    class RawVideoBuffer final : public QAbstractVideoBuffer {
    public:
        explicit RawVideoBuffer(std::shared_ptr<CustomPlaneBuffer> data)
            : m_data(std::move(data)) {}

        MapData map(QVideoFrame::MapMode mode) override {
            if (mode != QVideoFrame::ReadOnly)
                return {};
            MapData d;
            d.planeCount = m_data->planeCount;
            for (int i = 0; i < m_data->planeCount; ++i) {
                d.data[i] = m_data->planes[static_cast<size_t>(i)].data();
                d.bytesPerLine[i] = m_data->strides[static_cast<size_t>(i)];
                d.dataSize[i] = m_data->reportedSizes[static_cast<size_t>(i)];
            }
            return d;
        }

        QVideoFrameFormat format() const override { return m_data->format; }

    private:
        std::shared_ptr<CustomPlaneBuffer> m_data;
    };

    QVideoFrame makeSolidRgbFrame(int w,
                                  int h,
                                  QVideoFrameFormat::PixelFormat fmt,
                                  uint8_t r,
                                  uint8_t g,
                                  uint8_t b,
                                  uint8_t a = 255,
                                  int extraStrideBytes = 0) {
        auto buf = std::make_shared<CustomPlaneBuffer>();
        buf->format = QVideoFrameFormat(QSize(w, h), fmt);
        buf->planeCount = 1;
        const int stride = w * 4 + extraStrideBytes;
        buf->strides[0] = stride;
        buf->planes[0].assign(static_cast<size_t>(stride) * h, 0xCC);
        buf->reportedSizes[0] = static_cast<int>(buf->planes[0].size());

        std::array<uint8_t, 4> px{};
        switch (fmt) {
            case QVideoFrameFormat::Format_RGBA8888:
            case QVideoFrameFormat::Format_RGBX8888:
                px = {r, g, b, a};
                break;
            case QVideoFrameFormat::Format_BGRA8888:
            case QVideoFrameFormat::Format_BGRX8888:
                px = {b, g, r, a};
                break;
            case QVideoFrameFormat::Format_ARGB8888:
            case QVideoFrameFormat::Format_XRGB8888:
                px = {a, r, g, b};
                break;
            case QVideoFrameFormat::Format_ABGR8888:
            case QVideoFrameFormat::Format_XBGR8888:
                px = {a, b, g, r};
                break;
            default:
                return {};
        }

        for (int y = 0; y < h; ++y) {
            uint8_t* row = buf->planes[0].data() + static_cast<size_t>(y) * stride;
            for (int x = 0; x < w; ++x) std::memcpy(row + x * 4, px.data(), 4);
        }
        return QVideoFrame(std::make_unique<RawVideoBuffer>(std::move(buf)));
    }

    QVideoFrame makeSolidYuvFrame(int w,
                                  int h,
                                  QVideoFrameFormat::PixelFormat fmt,
                                  uint8_t r,
                                  uint8_t g,
                                  uint8_t b,
                                  QVideoFrameFormat::ColorSpace space,
                                  QVideoFrameFormat::ColorRange range,
                                  int extraStrideBytes = 0,
                                  bool trimFinalRowPadding = false) {
        std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
        for (size_t i = 0; i < bgra.size(); i += 4) {
            bgra[i + 0] = b;
            bgra[i + 1] = g;
            bgra[i + 2] = r;
            bgra[i + 3] = 255;
        }
        const int cw = (w + 1) / 2;
        const int ch = (h + 1) / 2;
        std::vector<uint8_t> y(static_cast<size_t>(w) * h);
        std::vector<uint8_t> u(static_cast<size_t>(cw) * ch);
        std::vector<uint8_t> v(static_cast<size_t>(cw) * ch);

        const bool full = range == QVideoFrameFormat::ColorRange_Full;
        const auto* mat = [&]() -> const libyuv::ArgbConstants* {
            QVideoFrameFormat::ColorSpace effective = space;
            if (effective == QVideoFrameFormat::ColorSpace_Undefined)
                effective = h > 576 ? QVideoFrameFormat::ColorSpace_BT709 : QVideoFrameFormat::ColorSpace_BT601;
            switch (effective) {
                case QVideoFrameFormat::ColorSpace_BT709:
                    return full ? &libyuv::kArgbF709Constants : &libyuv::kArgbH709Constants;
                case QVideoFrameFormat::ColorSpace_AdobeRgb:
                    return &libyuv::kArgbJPEGConstants;
                case QVideoFrameFormat::ColorSpace_BT2020:
                    return full ? &libyuv::kArgbV2020Constants : &libyuv::kArgbU2020Constants;
                case QVideoFrameFormat::ColorSpace_BT601:
                case QVideoFrameFormat::ColorSpace_Undefined:
                default:
                    return full ? &libyuv::kArgbJPEGConstants : &libyuv::kArgbI601Constants;
            }
        }();
        libyuv::ARGBToI420Matrix(bgra.data(), w * 4, y.data(), w, u.data(), cw, v.data(), cw, mat, w, h);

        auto buf = std::make_shared<CustomPlaneBuffer>();
        buf->format = QVideoFrameFormat(QSize(w, h), fmt);
        buf->format.setColorSpace(space);
        buf->format.setColorRange(range);

        auto packPlane = [trimFinalRowPadding](const uint8_t* src,
                                               int rowBytes,
                                               int rows,
                                               int pad,
                                               std::vector<uint8_t>& dst,
                                               int& stride) {
            stride = rowBytes + pad;
            const size_t exactBytes =
                trimFinalRowPadding && rows > 0
                    ? static_cast<size_t>(rows - 1) * static_cast<size_t>(stride) + static_cast<size_t>(rowBytes)
                    : static_cast<size_t>(stride) * static_cast<size_t>(rows);
            dst.assign(exactBytes, 0xA5);
            for (int row = 0; row < rows; ++row)
                std::memcpy(dst.data() + static_cast<size_t>(row) * stride,
                            src + static_cast<size_t>(row) * rowBytes,
                            static_cast<size_t>(rowBytes));
        };

        if (fmt == QVideoFrameFormat::Format_YUV420P || fmt == QVideoFrameFormat::Format_YV12) {
            buf->planeCount = 3;
            const bool yv12 = fmt == QVideoFrameFormat::Format_YV12;
            packPlane(y.data(), w, h, extraStrideBytes, buf->planes[0], buf->strides[0]);
            packPlane((yv12 ? v : u).data(), cw, ch, extraStrideBytes, buf->planes[1], buf->strides[1]);
            packPlane((yv12 ? u : v).data(), cw, ch, extraStrideBytes, buf->planes[2], buf->strides[2]);
        } else if (fmt == QVideoFrameFormat::Format_NV12 || fmt == QVideoFrameFormat::Format_NV21) {
            buf->planeCount = 2;
            std::vector<uint8_t> uv(static_cast<size_t>(cw) * 2 * ch);
            const bool nv21 = fmt == QVideoFrameFormat::Format_NV21;
            for (size_t i = 0; i < static_cast<size_t>(cw) * ch; ++i) {
                uv[i * 2 + 0] = nv21 ? v[i] : u[i];
                uv[i * 2 + 1] = nv21 ? u[i] : v[i];
            }
            packPlane(y.data(), w, h, extraStrideBytes, buf->planes[0], buf->strides[0]);
            packPlane(uv.data(), cw * 2, ch, extraStrideBytes, buf->planes[1], buf->strides[1]);
        } else if (fmt == QVideoFrameFormat::Format_YUYV || fmt == QVideoFrameFormat::Format_UYVY) {
            buf->planeCount = 1;
            std::vector<uint8_t> packed(static_cast<size_t>(cw) * 4 * h);
            if (fmt == QVideoFrameFormat::Format_YUYV)
                libyuv::I420ToYUY2(y.data(), w, u.data(), cw, v.data(), cw, packed.data(), cw * 4, w, h);
            else
                libyuv::I420ToUYVY(y.data(), w, u.data(), cw, v.data(), cw, packed.data(), cw * 4, w, h);
            packPlane(packed.data(), cw * 4, h, extraStrideBytes, buf->planes[0], buf->strides[0]);
        }

        for (int i = 0; i < buf->planeCount; ++i)
            buf->reportedSizes[static_cast<size_t>(i)] = static_cast<int>(buf->planes[static_cast<size_t>(i)].size());

        return QVideoFrame(std::make_unique<RawVideoBuffer>(std::move(buf)));
    }

    QColor sampleCenterRgba(QVideoFrame& frame) {
        if (!frame.map(QVideoFrame::ReadOnly))
            return {};
        const int x = frame.width() / 2;
        const int y = frame.height() / 2;
        const uchar* px = frame.bits(0) + y * frame.bytesPerLine(0) + x * 4;
        const QColor color(px[0], px[1], px[2], px[3]);
        frame.unmap();
        return color;
    }

    bool waitForReady(CameraEffects& effects) {
        return QTest::qWaitFor([&] { return !effects.loading(); }, 10000) && effects.error().isEmpty();
    }

} // namespace

class TestCameraEffects : public QObject {
    Q_OBJECT

private slots:
    void directConversionPreservesColorAcrossAllSupportedFormats() {
        CameraEffects effects;
        effects.setMode(QStringLiteral("blur"));
        QVERIFY(waitForReady(effects));
        auto job = effects.frameJob();

        // Solid asymmetric color (strong red, moderate green, low blue) survives blur unchanged everywhere.
        constexpr uint8_t kR = 220;
        constexpr uint8_t kG = 90;
        constexpr uint8_t kB = 30;

        for (const auto fmt : {QVideoFrameFormat::Format_RGBA8888,
                               QVideoFrameFormat::Format_RGBX8888,
                               QVideoFrameFormat::Format_BGRA8888,
                               QVideoFrameFormat::Format_BGRX8888,
                               QVideoFrameFormat::Format_ARGB8888,
                               QVideoFrameFormat::Format_XRGB8888,
                               QVideoFrameFormat::Format_ABGR8888,
                               QVideoFrameFormat::Format_XBGR8888}) {
            // Pass alpha=0 to verify X-channel bytes never leak into output alpha.
            QVideoFrame in = makeSolidRgbFrame(64, 48, fmt, kR, kG, kB, 0, 16);
            QVideoFrame out;
            job(in, [&](const QVideoFrame& delivered) { out = delivered; });
            QVERIFY2(out.isValid(), qPrintable(QVideoFrameFormat::pixelFormatToString(fmt)));
            QCOMPARE(out.pixelFormat(), QVideoFrameFormat::Format_RGBA8888);
            const QColor c = sampleCenterRgba(out);
            QVERIFY2(std::abs(c.red() - kR) <= 4 && std::abs(c.green() - kG) <= 4 && std::abs(c.blue() - kB) <= 4 &&
                         c.alpha() == 255,
                     qPrintable(QStringLiteral("%1 -> (%2,%3,%4,%5)")
                                    .arg(QVideoFrameFormat::pixelFormatToString(fmt))
                                    .arg(c.red())
                                    .arg(c.green())
                                    .arg(c.blue())
                                    .arg(c.alpha())));
        }

        for (const auto fmt : {QVideoFrameFormat::Format_NV12,
                               QVideoFrameFormat::Format_NV21,
                               QVideoFrameFormat::Format_YUV420P,
                               QVideoFrameFormat::Format_YV12,
                               QVideoFrameFormat::Format_YUYV,
                               QVideoFrameFormat::Format_UYVY}) {
            for (const auto space : {QVideoFrameFormat::ColorSpace_BT709,
                                     QVideoFrameFormat::ColorSpace_BT601,
                                     QVideoFrameFormat::ColorSpace_BT2020}) {
                for (const auto range : {QVideoFrameFormat::ColorRange_Video, QVideoFrameFormat::ColorRange_Full}) {
                    QVideoFrame in = makeSolidYuvFrame(64, 48, fmt, kR, kG, kB, space, range, 16);
                    QVideoFrame out;
                    job(in, [&](const QVideoFrame& delivered) { out = delivered; });
                    QVERIFY2(out.isValid(), qPrintable(QVideoFrameFormat::pixelFormatToString(fmt)));
                    QCOMPARE(out.pixelFormat(), QVideoFrameFormat::Format_RGBA8888);
                    const QColor c = sampleCenterRgba(out);
                    // libyuv's 8-bit fixed-point BT.2020 limited round-trip has up to ~8 LSB blue quantization error.
                    const int tol =
                        (space == QVideoFrameFormat::ColorSpace_BT2020 && range == QVideoFrameFormat::ColorRange_Video)
                            ? 10
                            : 6;
                    QVERIFY2(std::abs(c.red() - kR) <= tol && std::abs(c.green() - kG) <= tol &&
                                 std::abs(c.blue() - kB) <= tol && c.alpha() == 255,
                             qPrintable(QStringLiteral("%1 space=%2 range=%3 -> (%4,%5,%6,%7)")
                                            .arg(QVideoFrameFormat::pixelFormatToString(fmt))
                                            .arg(static_cast<int>(space))
                                            .arg(static_cast<int>(range))
                                            .arg(c.red())
                                            .arg(c.green())
                                            .arg(c.blue())
                                            .arg(c.alpha())));
                }
            }
        }

        // AdobeRgb with ColorRange_Unknown (as produced by V4L2_COLORSPACE_JPEG) must decode as full-range JPEG YUV,
        // not limited BT.601 (which would push near-black/bright asymmetric chroma out of tolerance).
        for (const auto fmt : {QVideoFrameFormat::Format_NV12, QVideoFrameFormat::Format_YUYV}) {
            QVideoFrame in = makeSolidYuvFrame(64,
                                               48,
                                               fmt,
                                               18,
                                               235,
                                               20,
                                               QVideoFrameFormat::ColorSpace_AdobeRgb,
                                               QVideoFrameFormat::ColorRange_Unknown,
                                               0);
            QVideoFrame out;
            job(in, [&](const QVideoFrame& delivered) { out = delivered; });
            QVERIFY(out.isValid());
            const QColor c = sampleCenterRgba(out);
            QVERIFY2(std::abs(c.red() - 18) <= 6 && std::abs(c.green() - 235) <= 6 && std::abs(c.blue() - 20) <= 6 &&
                         c.alpha() == 255,
                     qPrintable(QStringLiteral("AdobeRgb %1 -> (%2,%3,%4,%5)")
                                    .arg(QVideoFrameFormat::pixelFormatToString(fmt))
                                    .arg(c.red())
                                    .arg(c.green())
                                    .arg(c.blue())
                                    .arg(c.alpha())));
        }

        // Undefined color space selects BT.601 at height <= 576 and BT.709 at height > 576.
        for (const int h : {576, 577}) {
            QVideoFrame in = makeSolidYuvFrame(64,
                                               h,
                                               QVideoFrameFormat::Format_NV12,
                                               kR,
                                               kG,
                                               kB,
                                               QVideoFrameFormat::ColorSpace_Undefined,
                                               QVideoFrameFormat::ColorRange_Unknown,
                                               0);
            QVideoFrame out;
            job(in, [&](const QVideoFrame& delivered) { out = delivered; });
            QVERIFY(out.isValid());
            const QColor c = sampleCenterRgba(out);
            QVERIFY2(
                std::abs(c.red() - kR) <= 6 && std::abs(c.green() - kG) <= 6 && std::abs(c.blue() - kB) <= 6,
                qPrintable(
                    QStringLiteral("Undefined h=%1 -> (%2,%3,%4)").arg(h).arg(c.red()).arg(c.green()).arg(c.blue())));
        }

        // Odd NV12 & I420 dimensions with padded strides and exact final-row size (no trailing padding on last row).
        for (const auto fmt : {QVideoFrameFormat::Format_NV12, QVideoFrameFormat::Format_YUV420P}) {
            constexpr int oddW = 63;
            constexpr int oddH = 47;
            QVideoFrame in = makeSolidYuvFrame(oddW,
                                               oddH,
                                               fmt,
                                               kR,
                                               kG,
                                               kB,
                                               QVideoFrameFormat::ColorSpace_BT709,
                                               QVideoFrameFormat::ColorRange_Video,
                                               11,
                                               true);
            QVideoFrame out;
            job(in, [&](const QVideoFrame& delivered) { out = delivered; });
            QVERIFY(out.isValid());
            QCOMPARE(out.size(), QSize(oddW, oddH));
            const QColor c = sampleCenterRgba(out);
            QVERIFY2(std::abs(c.red() - kR) <= 6 && std::abs(c.green() - kG) <= 6 && std::abs(c.blue() - kB) <= 6,
                     qPrintable(QStringLiteral("Odd %1 -> (%2,%3,%4)")
                                    .arg(QVideoFrameFormat::pixelFormatToString(fmt))
                                    .arg(c.red())
                                    .arg(c.green())
                                    .arg(c.blue())));
        }
    }

    void malformedMappedFrameFailsCleanlyWithoutDelivering() {
        auto checkInvalid = [](QVideoFrame badFrame) {
            CameraEffects effects;
            effects.setMode(QStringLiteral("blur"));
            QVERIFY(waitForReady(effects));
            auto job = effects.frameJob();

            bool delivered = false;
            job(badFrame, [&](const QVideoFrame&) { delivered = true; });
            QVERIFY(!delivered);
            QVERIFY(QTest::qWaitFor([&] { return !effects.error().isEmpty(); }, 2000));
        };

        // Truncated Y plane.
        {
            auto bad = std::make_shared<CustomPlaneBuffer>();
            bad->format = QVideoFrameFormat(QSize(64, 48), QVideoFrameFormat::Format_NV12);
            bad->planeCount = 2;
            bad->planes[0].assign(64 * 10, 128);
            bad->planes[1].assign(64 * 24, 128);
            bad->strides[0] = 64;
            bad->strides[1] = 64;
            bad->reportedSizes[0] = static_cast<int>(bad->planes[0].size());
            bad->reportedSizes[1] = static_cast<int>(bad->planes[1].size());
            checkInvalid(QVideoFrame(std::make_unique<RawVideoBuffer>(std::move(bad))));
        }

        // Truncated chroma plane.
        {
            auto bad = std::make_shared<CustomPlaneBuffer>();
            bad->format = QVideoFrameFormat(QSize(64, 48), QVideoFrameFormat::Format_NV12);
            bad->planeCount = 2;
            bad->planes[0].assign(64 * 48, 128);
            bad->planes[1].assign(64 * 12, 128);
            bad->strides[0] = 64;
            bad->strides[1] = 64;
            bad->reportedSizes[0] = static_cast<int>(bad->planes[0].size());
            bad->reportedSizes[1] = static_cast<int>(bad->planes[1].size());
            checkInvalid(QVideoFrame(std::make_unique<RawVideoBuffer>(std::move(bad))));
        }

        // One-row single-plane YUV420P and YV12 (including rotated fallback-eligible frames) must be rejected
        // before QVideoFrame::map() or QVideoFrame::toImage() divides by (height / 2).
        for (const auto fmt : {QVideoFrameFormat::Format_YUV420P, QVideoFrameFormat::Format_YV12}) {
            for (const auto rot : {QtVideo::Rotation::None, QtVideo::Rotation::Clockwise90}) {
                auto oneRow = std::make_shared<CustomPlaneBuffer>();
                oneRow->format = QVideoFrameFormat(QSize(64, 1), fmt);
                oneRow->planeCount = 1;
                oneRow->planes[0].assign(128, 128);
                oneRow->strides[0] = 64;
                oneRow->reportedSizes[0] = static_cast<int>(oneRow->planes[0].size());
                QVideoFrame frame(std::make_unique<RawVideoBuffer>(std::move(oneRow)));
                frame.setRotation(rot);
                checkInvalid(std::move(frame));
            }
        }
    }

    void rotationMirroringAndTemporalResetArePreserved() {
        CameraEffects effects;
        effects.setMode(QStringLiteral("blur"));
        QVERIFY(waitForReady(effects));
        auto job = effects.frameJob();

        QVideoFrame rotated = makeSolidRgbFrame(64, 32, QVideoFrameFormat::Format_BGRA8888, 40, 180, 90);
        rotated.setRotation(QtVideo::Rotation::Clockwise90);
        rotated.setMirrored(true);
        rotated.setStartTime(100);
        rotated.setEndTime(200);

        QVideoFrame out;
        job(rotated, [&](const QVideoFrame& delivered) { out = delivered; });
        QVERIFY(out.isValid());
        QCOMPARE(out.width(), 32);
        QCOMPARE(out.height(), 64);
        QCOMPARE(out.rotation(), QtVideo::Rotation::None);
        QCOMPARE(out.mirrored(), true);
        QCOMPARE(out.startTime(), 100);
        QCOMPARE(out.endTime(), 200);

        // Surface-level rotation, mirroring, and BottomToTop scan direction fall back cleanly.
        for (int variant = 0; variant < 3; ++variant) {
            auto buf = std::make_shared<CustomPlaneBuffer>();
            buf->format = QVideoFrameFormat(QSize(64, 48), QVideoFrameFormat::Format_BGRA8888);
            if (variant == 0)
                buf->format.setRotation(QtVideo::Rotation::Clockwise90);
            else if (variant == 1)
                buf->format.setMirrored(true);
            else
                buf->format.setScanLineDirection(QVideoFrameFormat::BottomToTop);
            buf->planeCount = 1;
            buf->strides[0] = 64 * 4;
            buf->planes[0].resize(static_cast<size_t>(buf->strides[0]) * 48);
            for (size_t i = 0; i < buf->planes[0].size(); i += 4) {
                buf->planes[0][i + 0] = 90;
                buf->planes[0][i + 1] = 180;
                buf->planes[0][i + 2] = 40;
                buf->planes[0][i + 3] = 255;
            }
            buf->reportedSizes[0] = static_cast<int>(buf->planes[0].size());
            QVideoFrame fallbackOut;
            job(QVideoFrame(std::make_unique<RawVideoBuffer>(std::move(buf))),
                [&](const QVideoFrame& delivered) { fallbackOut = delivered; });
            QVERIFY(fallbackOut.isValid());
            const QColor c = sampleCenterRgba(fallbackOut);
            QVERIFY2(std::abs(c.red() - 40) <= 5 && std::abs(c.green() - 180) <= 5 && std::abs(c.blue() - 90) <= 5,
                     qPrintable(QStringLiteral("surface fallback variant %1 -> %2").arg(variant).arg(c.name())));
        }

        // Stale temporal generation must drop without invoking deliver.
        effects.resetTemporalState();
        bool staleDelivered = false;
        job(makeSolidRgbFrame(64, 48, QVideoFrameFormat::Format_BGRA8888, 10, 20, 30),
            [&](const QVideoFrame&) { staleDelivered = true; });
        QVERIFY(!staleDelivered);
    }

    void pooledOutputFramesStayIndependentAcrossOverflowResizeModeChangeAndDestruction() {
        std::vector<QVideoFrame> retained;
        const std::array<QColor, 5> colors{
            QColor(220, 30, 30),
            QColor(30, 220, 30),
            QColor(30, 30, 220),
            QColor(220, 220, 30),
            QColor(30, 220, 220),
        };

        {
            CameraEffects effects;
            effects.setMode(QStringLiteral("blur"));
            QVERIFY(waitForReady(effects));
            auto job = effects.frameJob();

            // Retain 5 frames (> 3 pool slots), forcing both slot reuse check and temporary overflow allocation.
            for (const auto& color : colors) {
                QVideoFrame in = makeSolidRgbFrame(64,
                                                   48,
                                                   QVideoFrameFormat::Format_BGRA8888,
                                                   static_cast<uint8_t>(color.red()),
                                                   static_cast<uint8_t>(color.green()),
                                                   static_cast<uint8_t>(color.blue()));
                QVideoFrame out;
                job(in, [&](const QVideoFrame& delivered) { out = delivered; });
                QVERIFY(out.isValid());
                retained.push_back(out);
            }

            // Process a resized frame and switch mode to off before destroying CameraEffects.
            QVideoFrame resizedOut;
            job(makeSolidRgbFrame(96, 64, QVideoFrameFormat::Format_BGRA8888, 120, 120, 120),
                [&](const QVideoFrame& delivered) { resizedOut = delivered; });
            QVERIFY(resizedOut.isValid());
            QCOMPARE(resizedOut.size(), QSize(96, 64));

            effects.setMode(QStringLiteral("off"));
        }

        // Verify every retained frame preserved its exact color after Processor destruction.
        for (size_t i = 0; i < colors.size(); ++i) {
            const QColor got = sampleCenterRgba(retained[i]);
            QVERIFY2(
                std::abs(got.red() - colors[i].red()) <= 5 && std::abs(got.green() - colors[i].green()) <= 5 &&
                    std::abs(got.blue() - colors[i].blue()) <= 5 && got.alpha() == 255,
                qPrintable(QStringLiteral("frame %1 expected %2 got %3").arg(i).arg(colors[i].name()).arg(got.name())));
        }

        // Final release on a separate thread must complete cleanly.
        std::thread releaser([frames = std::move(retained)]() mutable { frames.clear(); });
        releaser.join();
    }

    void sandboxedBackgroundImageLoadsScalesAndRejectsInvalidData() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());

        const QString validPath = temp.filePath(QStringLiteral("bg.png"));
        QImage validImg(64, 48, QImage::Format_RGBA8888);
        validImg.fill(QColor(20, 140, 210, 255));
        QVERIFY(validImg.save(validPath, "PNG"));

        const QString largePath = temp.filePath(QStringLiteral("large.png"));
        QImage largeImg(2400, 1200, QImage::Format_RGBA8888);
        largeImg.fill(QColor(50, 180, 90, 255));
        QVERIFY(largeImg.save(largePath, "PNG"));

        const QString badPath = temp.filePath(QStringLiteral("corrupt.png"));
        {
            QFile file(badPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("not a valid image payload");
        }

        CameraEffects effects;
        effects.setImage(QUrl::fromLocalFile(validPath));
        effects.setMode(QStringLiteral("image"));
        QVERIFY(waitForReady(effects));

        auto job = effects.frameJob();
        QVideoFrame out;
        job(makeSolidRgbFrame(64, 48, QVideoFrameFormat::Format_BGRA8888, 220, 90, 30),
            [&](const QVideoFrame& delivered) { out = delivered; });
        QVERIFY(out.isValid());
        QCOMPARE(out.pixelFormat(), QVideoFrameFormat::Format_RGBA8888);

        effects.setImage(QUrl::fromLocalFile(largePath));
        QVERIFY(waitForReady(effects));

        effects.setImage(QUrl::fromLocalFile(badPath));
        QVERIFY(QTest::qWaitFor([&] { return !effects.loading(); }, 10000));
        QVERIFY(!effects.error().isEmpty());
    }

    void gpuPreviewProducesGuidedCoeffsForBlurAndImage() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());

        const QString bgPath = temp.filePath(QStringLiteral("bg.png"));
        QImage bgImg(128, 128, QImage::Format_RGBA8888);
        bgImg.fill(QColor(30, 110, 200, 255));
        QVERIFY(bgImg.save(bgPath, "PNG"));

        {
            CameraEffects effects;
            effects.setMode(QStringLiteral("blur"));
            QVERIFY(waitForReady(effects));
            auto job = effects.gpuPreviewJob();

            CameraEffects::GpuCompositeFrame got;
            job(makeSolidRgbFrame(64, 48, QVideoFrameFormat::Format_RGBA8888, 220, 90, 30),
                [&](const CameraEffects::GpuCompositeFrame& delivered) { got = delivered; });
            QCOMPARE(got.effect, CameraEffects::GpuEffect::Blur);
            QVERIFY(got.foreground.isValid());
            QVERIFY(!got.foreground.isMapped());
            QCOMPARE(got.coeffsSize, QSize(256, 144));
            QVERIFY(got.coeffsRg16f != nullptr);
            QCOMPARE(got.coeffsRg16f->size(), size_t{256 * 144 * 2});
            QVERIFY(!got.background.isNull());
            QVERIFY(got.background.width() <= 320 && got.background.height() <= 320);
        }

        {
            CameraEffects effects;
            effects.setImage(QUrl::fromLocalFile(bgPath));
            effects.setMode(QStringLiteral("image"));
            QVERIFY(waitForReady(effects));
            auto job = effects.gpuPreviewJob();

            CameraEffects::GpuCompositeFrame got;
            job(makeSolidYuvFrame(64,
                                  48,
                                  QVideoFrameFormat::Format_NV12,
                                  220,
                                  90,
                                  30,
                                  QVideoFrameFormat::ColorSpace_BT709,
                                  QVideoFrameFormat::ColorRange_Video),
                [&](const CameraEffects::GpuCompositeFrame& delivered) { got = delivered; });
            QCOMPARE(got.effect, CameraEffects::GpuEffect::Image);
            QVERIFY(got.foreground.isValid());
            QCOMPARE(got.coeffsSize, QSize(256, 144));
            QVERIFY(got.coeffsRg16f != nullptr);
            QCOMPARE(got.coeffsRg16f->size(), size_t{256 * 144 * 2});
            QCOMPARE(got.background.size(), QSize(64, 48));
        }
    }
};

QTEST_MAIN(TestCameraEffects)
#include "test_camera_effects.moc"
