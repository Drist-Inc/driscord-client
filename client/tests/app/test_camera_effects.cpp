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

    QVideoFrame makeYuvFrame(const std::vector<uint8_t>& bgra,
                             int w,
                             int h,
                             QVideoFrameFormat::PixelFormat fmt,
                             QVideoFrameFormat::ColorSpace space,
                             QVideoFrameFormat::ColorRange range,
                             int extraStrideBytes,
                             bool trimFinalRowPadding) {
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
        return makeYuvFrame(bgra, w, h, fmt, space, range, extraStrideBytes, trimFinalRowPadding);
    }

    QVideoFrame portraitFrame(QSize size, QVideoFrameFormat::PixelFormat fmt, int shift = 0) {
        const int w = size.width();
        const int h = size.height();
        auto buf = std::make_shared<CustomPlaneBuffer>();
        auto& pixels = buf->planes[0];
        pixels.resize(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y) {
            auto* row = pixels.data() + static_cast<size_t>(y) * w * 4;
            for (int x = 0; x < w; ++x) {
                const int dx = x - w / 2 - shift;
                const int dy = y - h / 3;
                const bool person = dx * dx + dy * dy < (h / 5) * (h / 5) || (std::abs(dx) < w / 5 && y > h / 3);
                const int stripe = (x & 8) ? 96 : 32;
                const bool rgba = fmt == QVideoFrameFormat::Format_RGBA8888;
                row[4 * x] = person ? (rgba ? 210 : 110) : stripe;
                row[4 * x + 1] = person ? 160 : stripe;
                row[4 * x + 2] = person ? (rgba ? 110 : 210) : stripe;
                row[4 * x + 3] = 255;
            }
        }
        if (fmt != QVideoFrameFormat::Format_RGBA8888 && fmt != QVideoFrameFormat::Format_BGRA8888)
            return makeYuvFrame(pixels,
                                w,
                                h,
                                fmt,
                                QVideoFrameFormat::ColorSpace_BT709,
                                QVideoFrameFormat::ColorRange_Video,
                                11,
                                true);
        buf->format = QVideoFrameFormat(size, fmt);
        buf->strides[0] = w * 4;
        buf->reportedSizes[0] = static_cast<int>(pixels.size());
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

    void blurPreservesPortraitAndSmoothsStripesAcrossResizeAndModeSwitch() {
        CameraEffects effects;
        effects.setMode(QStringLiteral("blur"));
        QVERIFY(waitForReady(effects));
        const auto job = effects.frameJob();
        for (const auto fmt : {QVideoFrameFormat::Format_NV12,
                               QVideoFrameFormat::Format_YUYV,
                               QVideoFrameFormat::Format_YUV420P,
                               QVideoFrameFormat::Format_BGRA8888,
                               QVideoFrameFormat::Format_RGBA8888}) {
            for (const auto size : {QSize(1280, 720), QSize(fmt == QVideoFrameFormat::Format_YUYV ? 640 : 641, 361)}) {
                for (int shift : {0, 2, 4}) {
                    auto frame = portraitFrame(size, fmt, shift);
                    frame.setStartTime(shift * 16000);
                    QVideoFrame out;
                    job(frame, [&](const QVideoFrame& f) { out = f; });
                    QCOMPARE(out.size(), size);
                    QCOMPARE(out.startTime(), frame.startTime());
                    QCOMPARE(out.pixelFormat(), QVideoFrameFormat::Format_RGBA8888);
                    const auto center = sampleCenterRgba(out);
                    QVERIFY(std::abs(center.red() - 210) <= 6 && std::abs(center.green() - 160) <= 6 &&
                            std::abs(center.blue() - 110) <= 6 && center.alpha() == 255);
                    QVERIFY(out.map(QVideoFrame::ReadOnly));
                    const auto* row = out.bits(0) + (size.height() / 2) * out.bytesPerLine(0);
                    int contrast = 0;
                    for (int x = 48; x < 112; ++x) contrast += std::abs(row[4 * x] - row[4 * (x + 8)]);
                    out.unmap();
                    QVERIFY2(contrast < 64 * 16, qPrintable(QVideoFrameFormat::pixelFormatToString(fmt)));
                }
            }
        }

        effects.setMode(QStringLiteral("off"));
        const auto input = portraitFrame({641, 361}, QVideoFrameFormat::Format_RGBA8888);
        job(input, [](const QVideoFrame&) { QFAIL("Stale blur job delivered a frame"); });
        QVideoFrame raw;
        effects.frameJob()(input, [&](const QVideoFrame& f) { raw = f; });
        QCOMPARE(raw, input);
        effects.setMode(QStringLiteral("blur"));
        QVERIFY(waitForReady(effects));
        QVideoFrame resumed;
        effects.frameJob()(input, [&](const QVideoFrame& f) { resumed = f; });
        QVERIFY(resumed.isValid());
        QCOMPARE(resumed.size(), input.size());
    }

    void blurReusesOnlyOneMaskAndRefreshesOnMotionAndCaptureGaps() {
        CameraEffects effects;
        effects.setMode(QStringLiteral("blur"));
        QVERIFY(waitForReady(effects));
        const auto job = effects.frameJob();
        auto check = [&](QVideoFrame frame, qint64 timestamp, int expectedInferences) {
            frame.setStartTime(timestamp);
            QVideoFrame out;
            job(frame, [&](const QVideoFrame& f) { out = f; });
            QVERIFY(out.isValid());
            QCOMPARE(effects.inferenceCount(), expectedInferences);
        };

        const auto still = portraitFrame({1280, 720}, QVideoFrameFormat::Format_RGBA8888);
        const auto moved = portraitFrame({1280, 720}, QVideoFrameFormat::Format_RGBA8888, 8);
        check(still, 0, 1);
        check(still, 16000, 1);
        check(still, 32000, 2);
        check(moved, 48000, 3);
        check(moved, 98001, 4);
        check(moved, 90000, 5);

        // One pixel per motion sample isolates the local and whole-frame thresholds.
        QImage image(128, 72, QImage::Format_RGBA8888);
        image.fill(QColor(80, 80, 80));
        check(QVideoFrame(image), 106000, 6);
        image.fill(QColor(83, 79, 81));
        check(QVideoFrame(image), 122000, 6);
        check(QVideoFrame(image), 138000, 7);
        for (int y = 0; y < 6; ++y) image.setPixelColor(2, y, QColor(101, 79, 81));
        check(QVideoFrame(image), 154000, 8);
        for (int y = 0; y < image.height(); y += 8)
            for (int x = 0; x < image.width(); x += 8) image.setPixelColor(x, y, QColor(83, 97, 81));
        check(QVideoFrame(image), 170000, 9);
    }

    void blurRefreshesAfterMotionAndTemporalReset() {
        CameraEffects effects;
        effects.setMode(QStringLiteral("blur"));
        QVERIFY(waitForReady(effects));
        auto render = [&](int shift, qint64 timestamp) {
            auto input = portraitFrame({640, 360}, QVideoFrameFormat::Format_RGBA8888, shift);
            input.setStartTime(timestamp);
            QVideoFrame output;
            effects.frameJob()(input, [&](const QVideoFrame& f) { output = f; });
            return output.toImage().convertToFormat(QImage::Format_RGBA8888);
        };

        const auto first = render(0, 0);
        QVERIFY(!first.isNull());
        const auto moved = render(96, 33000);
        QVERIFY(!moved.isNull() && moved != first);
        effects.resetTemporalState();
        QCOMPARE(render(0, 66000), first);
        // The same motion with a long capture interval forces fresh inference while retaining the same EMA history.
        QCOMPARE(render(96, 166000), moved);

        effects.resetTemporalState();
        const auto nearby = render(98, 199000);
        QVERIFY(!nearby.isNull());
        effects.setMode(QStringLiteral("off"));
        effects.setMode(QStringLiteral("blur"));
        QVERIFY(waitForReady(effects));
        QCOMPARE(render(98, 199000), nearby);

        const auto slowMotion = render(99, 232000);
        QCOMPARE(effects.inferenceCount(), 1);
        effects.resetTemporalState();
        QCOMPARE(render(98, 265000), nearby);
        const auto fresh = render(99, 365000);
        QCOMPARE(effects.inferenceCount(), 3);
        QCOMPARE(slowMotion.size(), nearby.size());
        QCOMPARE(fresh.size(), nearby.size());
        int error = 0;
        for (int y = 0; y < fresh.height(); ++y) {
            const auto* actual = slowMotion.constScanLine(y);
            const auto* reference = fresh.constScanLine(y);
            for (int i = 0; i < fresh.width() * 4; ++i) error += std::abs(actual[i] - reference[i]);
        }
        const double meanRgbError = static_cast<double>(error) / (fresh.width() * fresh.height() * 3);
        QVERIFY2(meanRgbError <= 3.0, qPrintable(QString::number(meanRgbError)));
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
            QCOMPARE(got.foreground.pixelFormat(), QVideoFrameFormat::Format_RGBA8888);
            QCOMPARE(got.foreground.rotation(), QtVideo::Rotation::None);
            QCOMPARE(got.coeffsSize, QSize(256, 144));
            QVERIFY(got.coeffsAR16f != nullptr && got.coeffsBR16f != nullptr);
            QCOMPARE(got.coeffsAR16f->size(), size_t{256 * 144});
            QCOMPARE(got.coeffsBR16f->size(), size_t{256 * 144});
            QVERIFY(!got.background.isNull());
            QVERIFY(got.background.width() <= 320 && got.background.height() <= 320);

            // Rotated foreground must be normalized to upright RGBA8888 matching coeffs/background UV space.
            QVideoFrame rotated = makeSolidRgbFrame(64, 32, QVideoFrameFormat::Format_BGRA8888, 40, 180, 90);
            rotated.setRotation(QtVideo::Rotation::Clockwise90);
            CameraEffects::GpuCompositeFrame gotRot;
            job(rotated, [&](const CameraEffects::GpuCompositeFrame& delivered) { gotRot = delivered; });
            QVERIFY(gotRot.foreground.isValid());
            QCOMPARE(gotRot.foreground.size(), QSize(32, 64));
            QCOMPARE(gotRot.foreground.pixelFormat(), QVideoFrameFormat::Format_RGBA8888);
            QCOMPARE(gotRot.foreground.rotation(), QtVideo::Rotation::None);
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
            QCOMPARE(got.foreground.pixelFormat(), QVideoFrameFormat::Format_RGBA8888);
            QCOMPARE(got.foreground.rotation(), QtVideo::Rotation::None);
            QCOMPARE(got.coeffsSize, QSize(256, 144));
            QVERIFY(got.coeffsAR16f != nullptr && got.coeffsBR16f != nullptr);
            QCOMPARE(got.coeffsAR16f->size(), size_t{256 * 144});
            QCOMPARE(got.coeffsBR16f->size(), size_t{256 * 144});
            QCOMPARE(got.background.size(), QSize(64, 48));
        }
    }

    void guidedShaderFormulaMatchesCpuCompositor() {
        auto decodeF16 = [](uint16_t h) -> float {
            const uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16;
            const uint32_t exp = (h >> 10) & 0x1Fu;
            const uint32_t mant = h & 0x03FFu;
            uint32_t bits = 0;
            if (exp == 0) {
                if (mant == 0) {
                    bits = sign;
                } else {
                    float v = std::ldexp(static_cast<float>(mant), -24);
                    return sign ? -v : v;
                }
            } else if (exp == 31) {
                bits = sign | 0x7F800000u | (mant << 13);
            } else {
                bits = sign | ((exp + 112u) << 23) | (mant << 13);
            }
            float out = 0.0f;
            std::memcpy(&out, &bits, sizeof(out));
            return out;
        };

        auto sampleR16f = [&](const std::vector<uint16_t>& plane, int w, int h, float u, float v) -> float {
            const float fx = std::clamp(u * static_cast<float>(w) - 0.5f, 0.0f, static_cast<float>(w - 1));
            const float fy = std::clamp(v * static_cast<float>(h) - 0.5f, 0.0f, static_cast<float>(h - 1));
            const int x0 = static_cast<int>(fx);
            const int y0 = static_cast<int>(fy);
            const int x1 = std::min(x0 + 1, w - 1);
            const int y1 = std::min(y0 + 1, h - 1);
            const float wx = fx - static_cast<float>(x0);
            const float wy = fy - static_cast<float>(y0);
            const float v00 = decodeF16(plane[static_cast<size_t>(y0) * w + x0]);
            const float v10 = decodeF16(plane[static_cast<size_t>(y0) * w + x1]);
            const float v01 = decodeF16(plane[static_cast<size_t>(y1) * w + x0]);
            const float v11 = decodeF16(plane[static_cast<size_t>(y1) * w + x1]);
            const float top = v00 + wx * (v10 - v00);
            const float bot = v01 + wx * (v11 - v01);
            return top + wy * (bot - top);
        };

        auto sampleBgRgb = [](const QImage& bg, float u, float v) -> std::array<float, 3> {
            const int w = bg.width();
            const int h = bg.height();
            const float fx = std::clamp(u * static_cast<float>(w) - 0.5f, 0.0f, static_cast<float>(w - 1));
            const float fy = std::clamp(v * static_cast<float>(h) - 0.5f, 0.0f, static_cast<float>(h - 1));
            const int x0 = static_cast<int>(fx);
            const int y0 = static_cast<int>(fy);
            const int x1 = std::min(x0 + 1, w - 1);
            const int y1 = std::min(y0 + 1, h - 1);
            const float wx = fx - static_cast<float>(x0);
            const float wy = fy - static_cast<float>(y0);
            const uchar* r0 = bg.constScanLine(y0);
            const uchar* r1 = bg.constScanLine(y1);
            std::array<float, 3> out{};
            for (int c = 0; c < 3; ++c) {
                const float c00 = r0[x0 * 4 + c] / 255.0f;
                const float c10 = r0[x1 * 4 + c] / 255.0f;
                const float c01 = r1[x0 * 4 + c] / 255.0f;
                const float c11 = r1[x1 * 4 + c] / 255.0f;
                const float top = c00 + wx * (c10 - c00);
                const float bot = c01 + wx * (c11 - c01);
                out[static_cast<size_t>(c)] = top + wy * (bot - top);
            }
            return out;
        };

        // Synthetic portrait frame (head + torso on gradient background).
        constexpr int kW = 160;
        constexpr int kH = 90;
        auto makePortrait = [&]() {
            auto buf = std::make_shared<CustomPlaneBuffer>();
            buf->format = QVideoFrameFormat(QSize(kW, kH), QVideoFrameFormat::Format_RGBA8888);
            buf->planeCount = 1;
            buf->strides[0] = kW * 4;
            buf->planes[0].resize(static_cast<size_t>(kW) * kH * 4);
            buf->reportedSizes[0] = static_cast<int>(buf->planes[0].size());
            for (int y = 0; y < kH; ++y) {
                uchar* row = buf->planes[0].data() + static_cast<size_t>(y) * kW * 4;
                for (int x = 0; x < kW; ++x) {
                    const int dx = x - kW / 2;
                    const int dy = y - kH / 2;
                    const bool fg = (dx * dx + dy * dy < 22 * 22) || (std::abs(dx) < 28 && y > kH / 2);
                    row[x * 4 + 0] = fg ? static_cast<uchar>(210) : static_cast<uchar>(30 + (x & 63));
                    row[x * 4 + 1] = fg ? static_cast<uchar>(160) : static_cast<uchar>(50 + (y & 63));
                    row[x * 4 + 2] = fg ? static_cast<uchar>(130) : static_cast<uchar>(80);
                    row[x * 4 + 3] = 255;
                }
            }
            return QVideoFrame(std::make_unique<RawVideoBuffer>(std::move(buf)));
        };

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString bgPath = temp.filePath(QStringLiteral("bg.png"));
        QImage bgImg(160, 90, QImage::Format_RGBA8888);
        bgImg.fill(QColor(25, 130, 210, 255));
        QVERIFY(bgImg.save(bgPath, "PNG"));

        for (const bool isImage : {false, true}) {
            CameraEffects cpuEffects;
            CameraEffects gpuEffects;
            if (isImage) {
                cpuEffects.setImage(QUrl::fromLocalFile(bgPath));
                gpuEffects.setImage(QUrl::fromLocalFile(bgPath));
            }
            const QString mode = isImage ? QStringLiteral("image") : QStringLiteral("blur");
            cpuEffects.setMode(mode);
            gpuEffects.setMode(mode);
            QVERIFY(waitForReady(cpuEffects));
            QVERIFY(waitForReady(gpuEffects));

            QVideoFrame cpuOut;
            cpuEffects.frameJob()(makePortrait(), [&](const QVideoFrame& f) { cpuOut = f; });
            QVERIFY(cpuOut.isValid());

            CameraEffects::GpuCompositeFrame gpuOut;
            gpuEffects.gpuPreviewJob()(makePortrait(), [&](const CameraEffects::GpuCompositeFrame& f) { gpuOut = f; });
            QVERIFY(gpuOut.foreground.isValid() && gpuOut.coeffsAR16f && gpuOut.coeffsBR16f &&
                    !gpuOut.background.isNull());

            QVERIFY(cpuOut.map(QVideoFrame::ReadOnly));
            QVERIFY(gpuOut.foreground.map(QVideoFrame::ReadOnly));

            double sumAbs = 0.0;
            int maxDiff = 0;
            const int cw = gpuOut.coeffsSize.width();
            const int ch = gpuOut.coeffsSize.height();
            for (int y = 0; y < kH; ++y) {
                const uchar* cpuRow = cpuOut.bits(0) + y * cpuOut.bytesPerLine(0);
                const uchar* fgRow = gpuOut.foreground.bits(0) + y * gpuOut.foreground.bytesPerLine(0);
                const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kH);
                for (int x = 0; x < kW; ++x) {
                    const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kW);
                    const float fgR = fgRow[x * 4 + 0] / 255.0f;
                    const float fgG = fgRow[x * 4 + 1] / 255.0f;
                    const float fgB = fgRow[x * 4 + 2] / 255.0f;
                    const float luma = 0.299f * fgR + 0.587f * fgG + 0.114f * fgB;
                    const float a = sampleR16f(*gpuOut.coeffsAR16f, cw, ch, u, v);
                    const float b = sampleR16f(*gpuOut.coeffsBR16f, cw, ch, u, v);
                    const float alpha = std::clamp(a * luma + b, 0.0f, 1.0f);
                    const auto bgRgb = sampleBgRgb(gpuOut.background, u, v);
                    const std::array<float, 3> fgRgb{fgR, fgG, fgB};
                    for (int c = 0; c < 3; ++c) {
                        const float composed = bgRgb[static_cast<size_t>(c)] +
                                               alpha * (fgRgb[static_cast<size_t>(c)] - bgRgb[static_cast<size_t>(c)]);
                        const int gpuByte = static_cast<int>(std::clamp(composed * 255.0f, 0.0f, 255.0f) + 0.5f);
                        const int diff = std::abs(gpuByte - static_cast<int>(cpuRow[x * 4 + c]));
                        sumAbs += diff;
                        maxDiff = std::max(maxDiff, diff);
                    }
                }
            }
            gpuOut.foreground.unmap();
            cpuOut.unmap();

            const double mae = sumAbs / static_cast<double>(kW * kH * 3);
            QVERIFY2(
                mae <= 1.5 && maxDiff <= 4,
                qPrintable(
                    QStringLiteral("mode=%1 GPU/CPU parity drift: mae=%2 maxDiff=%3").arg(mode).arg(mae).arg(maxDiff)));
        }
    }
};

QTEST_MAIN(TestCameraEffects)
#include "test_camera_effects.moc"
