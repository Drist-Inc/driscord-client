#include "media/PreviewImages.h"
#include "media/media_config.hpp"
#include <QBuffer>
#include <QImage>
#include <QPainter>
#include <QTest>
#include <array>
#include <random>
#include <string_view>

namespace {
    driscord::media::BgraVideoFrameView view(const QImage& image) {
        return {.data = image.constBits(),
                .stride = static_cast<int>(image.bytesPerLine()),
                .width = image.width(),
                .height = image.height()};
    }

    QByteArray jpeg(const QImage& image) {
        QByteArray bytes;
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "JPEG", 1);
        return bytes;
    }

    void desktopText(QImage& image, int x, int y, std::string_view text) {
        constexpr std::array<std::array<uint8_t, 7>, 8> glyphs{{
            {14, 17, 17, 31, 17, 17, 17},
            {31, 16, 16, 30, 16, 16, 31},
            {31, 16, 16, 30, 16, 16, 16},
            {17, 17, 17, 31, 17, 17, 17},
            {14, 4, 4, 4, 4, 4, 14},
            {16, 16, 16, 16, 16, 16, 31},
            {14, 17, 17, 17, 17, 17, 14},
            {17, 17, 17, 17, 17, 17, 14},
        }};
        for (const char character : text) {
            if (character != ' ') {
                const auto& glyph = glyphs[static_cast<unsigned char>(character) % glyphs.size()];
                for (int row = 0; row < 7; ++row)
                    for (int column = 0; column < 5; ++column)
                        if ((glyph[row] & (1 << (4 - column))) != 0)
                            image.setPixelColor(x + column, y + row, QColor(214, 220, 227));
            }
            x += 7;
        }
    }

    QImage busyDesktop() {
        QImage source(driscord::media::kRemotePreviewMaxWidth,
                      driscord::media::kRemotePreviewMaxHeight,
                      QImage::Format_RGB32);
        const int panelColumns = source.width() / 300;
        const int panelRows = (source.height() - 40) / 155;
        const int meterLeft = 14 + panelColumns * 195;
        const int meterCount = (source.width() - meterLeft - 20) / 18;
        const int meterHeight = source.height() - 152;
        source.fill(QColor(25, 28, 33));
        {
            QPainter painter(&source);
            painter.fillRect(0, 0, source.width(), 29, QColor(52, 56, 63));
            for (int panel = 0; panel < panelColumns * panelRows; ++panel) {
                const int x = 8 + panel % panelColumns * 195;
                const int y = 39 + panel / panelColumns * 155;
                painter.fillRect(x, y, 185, 144, QColor(34, 38, 44));
                painter.setPen(QColor(65, 70, 77));
                for (int line = 0; line < 7; ++line)
                    painter.drawLine(x, y + 29 + line * 16, x + 184, y + 29 + line * 16);
                for (int line = 0; line < 9; ++line) painter.drawLine(x + line * 22, y + 29, x + line * 22, y + 140);
                painter.setPen(QColor(173, 186, 202));
                for (int point = 1; point < 182; ++point) {
                    const int previous = ((point - 1) * 37 + panel * 19) % 71;
                    const int current = (point * 37 + panel * 19) % 71;
                    painter.drawLine(x + point - 1, y + 65 + previous, x + point, y + 65 + current);
                }
            }
            painter.fillRect(meterLeft - 6,
                             39,
                             source.width() - meterLeft - 2,
                             source.height() - 52,
                             QColor(36, 40, 47));
            for (int meter = 0; meter < meterCount; ++meter) {
                const int x = meterLeft + meter * 18;
                painter.fillRect(x, 77, 12, meterHeight, QColor(18, 21, 26));
                const int level = 35 + meter * 53 % (meterHeight - 37);
                for (int segment = 0; segment < level; segment += 5)
                    painter.fillRect(x,
                                     73 + meterHeight - segment,
                                     12,
                                     3,
                                     QColor(51 + meter * 8, 202 - segment / 3, 78 + meter * 8));
                painter.fillRect(x, source.height() - 60 + meter % 3 * 8, 12, 5, QColor(219, 97, 181));
            }
        }
        desktopText(source, 8, 10, "AUDIO FILE CHANNEL EFFECT LEVEL METER FILTER OUTPUT");
        for (int panel = 0; panel < panelColumns * panelRows; ++panel) {
            const int x = 13 + panel % panelColumns * 195;
            const int y = 44 + panel / panelColumns * 155;
            desktopText(source, x, y, "CHANNEL FILTER LEVEL");
            desktopText(source, x, y + 14, "FREQUENCY GAIN OUTPUT");
        }
        for (int row = 0; row < 3; ++row) desktopText(source, meterLeft, 44 + row * 11, "OUTPUT LEVEL AUDIO METER");
        for (int row = 0; row < 3; ++row)
            desktopText(source, meterLeft, source.height() - 41 + row * 10, "CHANNEL LEVEL FILTER");
        return source;
    }
} // namespace

class TestPreviewImages : public QObject {
    Q_OBJECT

private slots:
    void snapshotFitsHoverCardWithoutUpscaling() {
        const auto desktop = busyDesktop();
        const auto decoded = preview_images::decode(preview_images::encodeSnapshot(view(desktop)));
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->width, 384);
        QCOMPARE(decoded->height, 216);
        QImage small(80, 120, QImage::Format_RGB32);
        small.fill(Qt::blue);
        const auto portrait = preview_images::decode(preview_images::encodeSnapshot(view(small)));
        QVERIFY(portrait.has_value());
        QCOMPARE(portrait->width, 80);
        QCOMPARE(portrait->height, 120);
        QVERIFY(preview_images::encodeSnapshot({}).empty());
    }

    void reducesSourceAndKeepsOwnedPixels() {
        QImage source(1920, 1080, QImage::Format_RGB32);
        source.fill(Qt::red);
        const auto bytes = preview_images::encode(view(source));
        QVERIFY(!bytes.empty());
        QVERIFY(bytes.size() <= driscord::media::kRemotePreviewJpegMaxBytes);
        const auto decoded = preview_images::decode(bytes);
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->width, driscord::media::kRemotePreviewMaxWidth);
        QCOMPARE(decoded->height, driscord::media::kRemotePreviewMaxHeight);
        QVERIFY(decoded->keep_alive);
        const QImage image(decoded->data, decoded->width, decoded->height, decoded->stride, QImage::Format_RGB32);
        const QColor pixel = image.pixelColor(20, 20);
        QVERIFY(pixel.red() > 230 && pixel.green() < 25 && pixel.blue() < 25);
    }

    void detailedFrameKeepsResolutionWithinFrameBudget() {
        QImage source(driscord::media::kRemotePreviewMaxWidth,
                      driscord::media::kRemotePreviewMaxHeight,
                      QImage::Format_RGB32);
        std::mt19937 random(17);
        for (int y = 0; y < source.height(); ++y) {
            auto* line = reinterpret_cast<QRgb*>(source.scanLine(y));
            for (int x = 0; x < source.width(); ++x) line[x] = qRgb(random() % 256, random() % 256, random() % 256);
        }
        const auto bytes = preview_images::encode(view(source));
        QVERIFY(!bytes.empty());
        QVERIFY(bytes.size() <= driscord::media::kRemotePreviewJpegMaxBytes);
        const auto decoded = preview_images::decode(bytes);
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->width, source.width());
        QCOMPARE(decoded->height, source.height());
    }

    void busyDesktopKeepsTextGraphsAndMeterDetail() {
        const QImage source = busyDesktop();
        const auto bytes = preview_images::encode(view(source));
        QVERIFY(!bytes.empty());
        QVERIFY(bytes.size() <= driscord::media::kRemotePreviewJpegMaxBytes);
        const auto decoded = preview_images::decode(bytes);
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->width, source.width());
        QCOMPARE(decoded->height, source.height());
        QVERIFY(bytes.size() > 12 * 1024);
        const QImage image(decoded->data, decoded->width, decoded->height, decoded->stride, QImage::Format_RGB32);
        qint64 error = 0;
        qint64 textError = 0;
        int textPixels = 0;
        for (int y = 0; y < source.height(); ++y)
            for (int x = 0; x < source.width(); ++x) {
                const QRgb expected = source.pixel(x, y);
                const QRgb actual = image.pixel(x, y);
                const int pixelError = qAbs(qRed(expected) - qRed(actual)) + qAbs(qGreen(expected) - qGreen(actual)) +
                                       qAbs(qBlue(expected) - qBlue(actual));
                error += pixelError;
                if (expected == qRgb(214, 220, 227)) {
                    textError += pixelError;
                    ++textPixels;
                }
            }
        QVERIFY(textPixels > 3'000);
        QVERIFY2(static_cast<double>(error) / (source.width() * source.height() * 3) < 8,
                 "Desktop graphs and meters must retain their detail at the full preview resolution");
        QVERIFY2(static_cast<double>(textError) / (textPixels * 3) < 12,
                 "Small desktop text must remain readable without repeated shrinking");
    }

    void keepsFineDesktopDetailAndColors() {
        QImage source(160, 90, QImage::Format_RGB32);
        for (int y = 0; y < source.height(); ++y) {
            auto* line = reinterpret_cast<QRgb*>(source.scanLine(y));
            for (int x = 0; x < source.width(); ++x) {
                const bool detail = y % 24 >= 4 && y % 24 <= 10 && x % 12 >= 2 && x % 12 <= 7;
                line[x] = detail ? qRgb(210, 215, 220) : qRgb(35 + x / 16, 38 + y / 16, 45);
            }
        }
        const auto decoded = preview_images::decode(preview_images::encode(view(source)));
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->width, source.width());
        QCOMPARE(decoded->height, source.height());
        const QImage image(decoded->data, decoded->width, decoded->height, decoded->stride, QImage::Format_RGB32);
        qint64 error = 0;
        for (int y = 0; y < source.height(); ++y)
            for (int x = 0; x < source.width(); ++x) {
                const QRgb expected = source.pixel(x, y);
                const QRgb actual = image.pixel(x, y);
                error += qAbs(qRed(expected) - qRed(actual)) + qAbs(qGreen(expected) - qGreen(actual)) +
                         qAbs(qBlue(expected) - qBlue(actual));
            }
        QVERIFY2(static_cast<double>(error) / (source.width() * source.height() * 3) < 9,
                 "JPEG preview must preserve desktop text edges and color detail");
    }

    void tallFrameKeepsItsAspectRatio() {
        QImage source(720, 1280, QImage::Format_RGB32);
        source.fill(Qt::green);
        const auto decoded = preview_images::decode(preview_images::encode(view(source)));
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->height, driscord::media::kRemotePreviewMaxHeight);
        QVERIFY(decoded->width < driscord::media::kRemotePreviewMaxWidth);
        QVERIFY(qAbs(static_cast<double>(decoded->width) / decoded->height - 720.0 / 1280.0) < 0.01);
    }

    void rejectsOversizedAndInvalidPacketsBeforeDecoding() {
        QVERIFY(!preview_images::decode({}));
        QVERIFY(!preview_images::decode("not an image"));
        const std::string oversized(driscord::media::kRemotePreviewJpegMaxBytes + 1, 'x');
        QVERIFY(!preview_images::decode(oversized));
        QImage wide(driscord::media::kRemotePreviewMaxWidth + 1, 1, QImage::Format_RGB32);
        wide.fill(Qt::black);
        const auto wideJpeg = jpeg(wide);
        QVERIFY(!preview_images::decode({wideJpeg.constData(), static_cast<size_t>(wideJpeg.size())}));
        QImage tall(1, driscord::media::kRemotePreviewMaxHeight + 1, QImage::Format_RGB32);
        tall.fill(Qt::black);
        const auto tallJpeg = jpeg(tall);
        QVERIFY(!preview_images::decode({tallJpeg.constData(), static_cast<size_t>(tallJpeg.size())}));
    }

    void rejectsInvalidSource() {
        QVERIFY(preview_images::encode({}).empty());
        QImage source(16, 16, QImage::Format_RGB32);
        auto invalid = view(source);
        invalid.stride = 4;
        QVERIFY(preview_images::encode(invalid).empty());
        invalid = view(source);
        invalid.width = -1;
        QVERIFY(preview_images::encode(invalid).empty());
    }
};

QTEST_GUILESS_MAIN(TestPreviewImages)
#include "test_preview_images.moc"
