#include "media/CameraFrames.h"
#include <QBuffer>
#include <QColor>
#include <QImage>
#include <QTest>
#include <QVideoFrame>
#include <array>
#include <cstring>

using driscord::media::CameraModeFormat;
using driscord::media::CameraPixelFormat;

namespace {

    QVideoFrame redFrame(QVideoFrameFormat::PixelFormat format) {
        const auto core = camera_frames::pixelFormat(format);
        std::array<uchar, 4> pixel{};
        switch (*core) {
            case CameraPixelFormat::Bgra:
                pixel = {0, 0, 255, 255};
                break;
            case CameraPixelFormat::Rgba:
                pixel = {255, 0, 0, 255};
                break;
            case CameraPixelFormat::Argb:
                pixel = {255, 255, 0, 0};
                break;
            case CameraPixelFormat::Abgr:
                pixel = {255, 0, 0, 255};
                break;
            default:
                break;
        }
        QVideoFrame frame(QVideoFrameFormat(QSize(8, 8), format));
        if (!frame.map(QVideoFrame::WriteOnly))
            return {};
        for (int row = 0; row < 8; ++row) {
            uchar* line = frame.bits(0) + row * frame.bytesPerLine(0);
            for (int x = 0; x < 8; ++x) std::memcpy(line + x * 4, pixel.data(), pixel.size());
        }
        frame.unmap();
        return frame;
    }

} // namespace

class TestCameraFrames : public QObject {
    Q_OBJECT

private slots:
    void rgbLayoutsMatchQt_data() {
        QTest::addColumn<QVideoFrameFormat::PixelFormat>("format");
        for (const auto format : {QVideoFrameFormat::Format_BGRA8888,
                                  QVideoFrameFormat::Format_BGRX8888,
                                  QVideoFrameFormat::Format_RGBA8888,
                                  QVideoFrameFormat::Format_RGBX8888,
                                  QVideoFrameFormat::Format_ARGB8888,
                                  QVideoFrameFormat::Format_XRGB8888,
                                  QVideoFrameFormat::Format_ABGR8888,
                                  QVideoFrameFormat::Format_XBGR8888}) {
            QTest::newRow(qPrintable(QVideoFrameFormat::pixelFormatToString(format))) << format;
        }
    }

    void rgbLayoutsMatchQt() {
        QFETCH(QVideoFrameFormat::PixelFormat, format);
        const auto image = redFrame(format).toImage();
        QVERIFY(!image.isNull());
        const QColor color = image.pixelColor(4, 4);
        QVERIFY2(color.red() > 240 && color.green() < 16 && color.blue() < 16, qPrintable(color.name()));
    }

    void layoutsTheCoreCannotTakeGoThroughQt() {
        QVERIFY(!camera_frames::pixelFormat(QVideoFrameFormat::Format_Jpeg));
        QVERIFY(!camera_frames::pixelFormat(QVideoFrameFormat::Format_P010));
        QVERIFY(!camera_frames::pixelFormat(QVideoFrameFormat::Format_Y8));
        QCOMPARE(*camera_frames::pixelFormat(QVideoFrameFormat::Format_YUYV), CameraPixelFormat::Yuy2);
        QCOMPARE(*camera_frames::pixelFormat(QVideoFrameFormat::Format_NV12), CameraPixelFormat::Nv12);
    }

    void aMappedFrameLendsItsPlanes() {
        QVideoFrame frame(QVideoFrameFormat(QSize(64, 48), QVideoFrameFormat::Format_YUV420P));
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        const auto view = camera_frames::view(frame);
        QVERIFY(view.has_value());
        QCOMPARE(view->format, CameraPixelFormat::I420);
        QCOMPARE(view->width, 64);
        QCOMPARE(view->height, 48);
        for (int plane = 0; plane < 3; ++plane) {
            const auto index = static_cast<size_t>(plane);
            QCOMPARE(view->planes[index], frame.bits(plane));
            QCOMPARE(view->strides[index], frame.bytesPerLine(plane));
            QCOMPARE(view->plane_sizes[index], static_cast<size_t>(frame.mappedBytes(plane)));
        }
        frame.unmap();
        QVERIFY(!camera_frames::view(frame));
    }

    void aJpegFrameIsSentCompressed() {
        QImage image(16, 8, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray bytes;
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        QVERIFY(image.save(&buffer, "JPEG"));
        QVideoFrameFormat format(QSize(16, 8), QVideoFrameFormat::Format_Jpeg);
        QVideoFrame frame(format);
        QVERIFY(frame.map(QVideoFrame::WriteOnly));
        if (frame.mappedBytes(0) < bytes.size()) {
            frame.unmap();
            QSKIP("backend gives no writable Jpeg buffer");
        }
        std::memcpy(frame.bits(0), bytes.constData(), static_cast<size_t>(bytes.size()));
        frame.unmap();
        QVERIFY(frame.map(QVideoFrame::ReadOnly));
        const auto view = camera_frames::view(frame);
        QVERIFY(view.has_value());
        QCOMPARE(view->format, CameraPixelFormat::Mjpeg);
        QCOMPARE(view->width, 16);
        QCOMPARE(view->planes[0][0], uchar(0xff));
        QCOMPARE(view->planes[0][1], uchar(0xd8));
        QVERIFY(view->plane_sizes[0] > 0);
        frame.unmap();
    }

    void anImageIsSentAsRgba() {
        QImage image(16, 8, QImage::Format_RGB32);
        image.fill(Qt::red);
        QImage rgba;
        const auto view = camera_frames::viewOfImage(image, rgba);
        QVERIFY(view.has_value());
        QCOMPARE(view->format, CameraPixelFormat::Bgra);
        QCOMPARE(view->width, 16);
        QVERIFY(rgba.isNull());
        QCOMPARE(view->planes[0], image.constBits());
        QImage gray(16, 8, QImage::Format_Grayscale8);
        gray.fill(255);
        const auto converted = camera_frames::viewOfImage(gray, rgba);
        QVERIFY(converted.has_value());
        QCOMPARE(converted->format, CameraPixelFormat::Rgba);
        QCOMPARE(converted->planes[0][0], uchar(255));
        QVERIFY(!camera_frames::viewOfImage(QImage(), rgba));
    }

    void aModeIsRawJpegOrNeither() {
        QCOMPARE(camera_frames::modeFormat(QVideoFrameFormat::Format_YUYV), CameraModeFormat::Raw);
        QCOMPARE(camera_frames::modeFormat(QVideoFrameFormat::Format_NV12), CameraModeFormat::Raw);
        QCOMPARE(camera_frames::modeFormat(QVideoFrameFormat::Format_XRGB8888), CameraModeFormat::Raw);
        QCOMPARE(camera_frames::modeFormat(QVideoFrameFormat::Format_Jpeg), CameraModeFormat::Jpeg);
        QCOMPARE(camera_frames::modeFormat(QVideoFrameFormat::Format_P010), CameraModeFormat::Other);
        QCOMPARE(camera_frames::modeFormat(QVideoFrameFormat::Format_Invalid), CameraModeFormat::Other);
        QVERIFY(camera_frames::pickFormat({}).isNull());
    }
};

QTEST_MAIN(TestCameraFrames)
#include "test_camera_frames.moc"
