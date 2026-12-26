#include "media/AttachmentMediaPlayer.h"
#include "support/api_harness.h"

#include <QAudioBufferOutput>
#include <QDataStream>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVideoFrame>
#include <QVideoSink>
#include <QtEndian>
#include <algorithm>

namespace {
    using Source = driscord::messages::Messages::AttachmentSource;
    namespace config = driscord::message_config;

    QByteArray wave(quint32 seconds = 60, quint32 sampleRate = 48000, quint16 sampleBits = 16) {
        const auto frameBytes = static_cast<quint16>(2 * sampleBits / 8);
        const auto byteRate = sampleRate * frameBytes;
        const auto bytes = seconds * byteRate;
        QByteArray out;
        QDataStream stream(&out, QIODevice::WriteOnly);
        stream.setByteOrder(QDataStream::LittleEndian);
        stream.writeRawData("RIFF", 4);
        stream << quint32(bytes + 36);
        stream.writeRawData("WAVEfmt ", 8);
        stream << quint32(16) << quint16(1) << quint16(2) << sampleRate << byteRate << frameBytes << sampleBits;
        stream.writeRawData("data", 4);
        stream << bytes;
        out.append(QByteArray(bytes, '\0'));
        return out;
    }

    Source source(const QByteArray& bytes, const std::string& name = "movie.wav") {
        return {.attachment = {.id = {7}, .filename = name, .size = bytes.size()},
                .request = handlers::ChannelAttachmentGet{.server_id = {1}, .channel_id = {2}, .attachment_id = {7}}};
    }

    test_support::HttpResponse rangeReply(const test_support::HttpRequest& request, const QByteArray& bytes) {
        const auto range = request.headers.value("range").mid(6).split('-');
        const auto start = range.value(0).toLongLong();
        const auto end = range.value(1).toLongLong();
        return {.status = 206,
                .body = bytes.mid(start, end - start + 1),
                .contentType = "application/octet-stream",
                .headers = {{"Content-Range",
                             "bytes " + QByteArray::number(start) + "-" + QByteArray::number(end) + "/" +
                                 QByteArray::number(bytes.size())}}};
    }
} // namespace

class TestAttachmentPlayer : public QObject {
    Q_OBJECT
private slots:
    void startsBeforeTheWholeFileAndSeeksToAnUnfetchedRange() {
        test_support::ApiHarness h;
        const auto bytes = wave();
        qint64 sent = 0;
        h.api.setAuthorization([] { return QStringLiteral("session-token"); }, [](auto done) { done(false); });
        h.http.setHandler([&](const auto& request) {
            auto response = rangeReply(request, bytes);
            sent += response.body.size();
            response.delayMs = 5;
            return response;
        });
        QAudioBufferOutput audio;
        AttachmentMediaPlayer player;
        player.setAudioBufferOutput(&audio);
        player.stream(&h.api, source(bytes));
        QTRY_VERIFY_WITH_TIMEOUT(player.position() > 0, 10000);
        QVERIFY(sent < bytes.size() / 2);
        QVERIFY(player.isSeekable());
        player.pause();
        QTRY_COMPARE(player.playbackState(), QMediaPlayer::PausedState);
        QCOMPARE(player.presentationPosition(), player.position());
        const auto before = h.http.requests().size();
        player.setPosition(50000);
        player.play();
        QTRY_VERIFY_WITH_TIMEOUT(player.position() >= 50000, 10000);
        QTRY_VERIFY(h.http.requests().size() > before);
        bool fetchedNearEnd = false;
        for (const auto& request : h.http.requests()) {
            QCOMPARE(request.headers.value("authorization"), QByteArray("Bearer session-token"));
            QCOMPARE(request.path, QByteArray("/servers/1/channels/2/attachments/7"));
            const auto range = request.headers.value("range").mid(6).split('-');
            const auto start = range.value(0).toLongLong();
            const auto length = range.value(1).toLongLong() - start + 1;
            QVERIFY(length <= 1024 * 1024);
            if (start == 0)
                QVERIFY(length <= config::kStreamBlockBytes);
            fetchedNearEnd |= start > bytes.size() * 3 / 4;
        }
        QVERIFY(fetchedNearEnd);
        player.clearSource();
    }

    void aRealVideoProducesFramesWithoutReadingTheEntireResource() {
        // Generated once: ffmpeg -f lavfi -i color=c=blue:s=32x32:r=2:d=60 -c:v libx264 -pix_fmt yuv420p -g 2 -an stream.mp4
        QFile file(
            qEnvironmentVariable("DRISCORD_TEST_MEDIA_FILE", QStringLiteral(DRISCORD_TEST_MEDIA_DIR "/stream.mp4")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArray bytes = file.readAll();
        // Put the index at the end, past a legal free box which must be skipped with Range.
        constexpr quint32 padding = 8 * 1024 * 1024;
        QByteArray freeBox;
        QDataStream header(&freeBox, QIODevice::WriteOnly);
        header << padding;
        freeBox += "free";
        freeBox.resize(padding);
        const auto index = bytes.lastIndexOf("moov") - 4;
        QVERIFY(index > 0);
        bytes.insert(index, freeBox);
        test_support::ApiHarness h;
        qint64 sent = 0;
        int headerReads = 0;
        h.http.setHandler([&](const auto& request) {
            auto response = rangeReply(request, bytes);
            sent += response.body.size();
            if (request.headers.value("range").startsWith("bytes=0-"))
                ++headerReads;
            return response;
        });
        QVideoSink sink;
        QSignalSpy frames(&sink, &QVideoSink::videoFrameChanged);
        AttachmentMediaPlayer player;
        player.setVideoSink(&sink);
        player.stream(&h.api, source(bytes, "movie.mp4"));
        QTRY_VERIFY_WITH_TIMEOUT(sink.videoFrame().isValid(), 10000);
        QCOMPARE(headerReads, 1);
        QVERIFY(sent < bytes.size() / 2);
        QVERIFY(player.hasVideo());
        QVERIFY(player.isSeekable());
        const auto before = frames.count();
        player.setPosition(45000);
        QTRY_VERIFY(frames.count() > before);
        player.clearSource();
    }

    void sustainedPlaybackKeepsUpWhenByteRangesHaveLatency() {
        test_support::ApiHarness h;
        const auto bytes = wave(12, 192000, 32);
        h.http.setHandler([&](const auto& request) {
            auto response = rangeReply(request, bytes);
            response.delayMs = 300;
            return response;
        });

        QAudioBufferOutput audio;
        AttachmentMediaPlayer player;
        player.setAudioBufferOutput(&audio);
        player.stream(&h.api, source(bytes));
        QTRY_VERIFY_WITH_TIMEOUT(player.position() >= 5000, 8500);
        QVERIFY(h.http.requests().size() > 1);
        player.clearSource();
    }

    void seekingWhileReadingKeepsVideoAndCachedHeader() {
        // Add H.264 filler NALs to the single chunk of the small MP4 fixture so playback
        // crosses several HTTP ranges before reaching the end of the video.
        QFile file(QStringLiteral(DRISCORD_TEST_MEDIA_DIR "/stream.mp4"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto movie = file.readAll();
        const int payload = movie.indexOf("mdat") + 4;
        const int moov = movie.indexOf("moov") - 4;
        QVERIFY(payload > 4 && moov > payload);
        QByteArray index = movie.mid(moov);
        const int sizes = index.indexOf("stsz") + 16;
        QVERIFY(sizes >= 16);
        const auto samples = qFromBigEndian<quint32>(index.constData() + sizes - 4);
        QVERIFY(samples > 0 && sizes + samples * 4 <= index.size());
        QByteArray filler(256 * 1024, '\xff');
        qToBigEndian<quint32>(filler.size() - 4, filler.data());
        filler[4] = 0x0c;
        filler.back() = '\x80';
        QByteArray bytes = movie.left(payload);
        bytes.reserve(movie.size() + samples * filler.size());
        int offset = payload;
        for (quint32 i = 0; i < samples; ++i) {
            char* entry = index.data() + sizes + i * 4;
            const auto length = qFromBigEndian<quint32>(entry);
            QVERIFY(offset + length <= quint32(moov));
            bytes.append(movie.constData() + offset, length);
            bytes += filler;
            qToBigEndian<quint32>(length + filler.size(), entry);
            offset += length;
        }
        QCOMPARE(offset, moov);
        qToBigEndian<quint32>(bytes.size() - payload + 8, bytes.data() + payload - 8);
        bytes += index;

        test_support::ApiHarness h;
        int headerReads = 0;
        bool stalled = false;
        h.http.setHandler([&](const auto& request) {
            const auto range = request.headers.value("range");
            if (range.startsWith("bytes=0-"))
                ++headerReads;
            const auto start = range.mid(6).split('-').first().toLongLong();
            if (!stalled && start >= 20 * 1024 * 1024 && start < 28 * 1024 * 1024) {
                stalled = true;
                return test_support::HttpResponse{.hold = true};
            }
            return rangeReply(request, bytes);
        });
        QVideoSink sink;
        AttachmentMediaPlayer player;
        player.setVideoSink(&sink);
        player.stream(&h.api, source(bytes, "movie.mp4"));
        QTRY_VERIFY_WITH_TIMEOUT(sink.videoFrame().isValid(), 6000);
        player.setPosition(45000);
        QTRY_VERIFY_WITH_TIMEOUT(stalled, 5000);
        QVERIFY(player.isPlaying() && player.hasVideo());
        QPointer<const QIODevice> previous(player.sourceDevice());
        QVERIFY(previous);
        player.seekTo(2000);
        QVERIFY(!previous);
        QVERIFY(player.sourceDevice());
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(player.presentationPosition() - 2000) < 500, 6000);
        QCOMPARE(headerReads, 1);
        player.clearSource();
    }

    void largeVideoPoster_data() {
        QTest::addColumn<bool>("nv12");
        QTest::newRow("I420") << false;
        QTest::newRow("NV12") << true;
    }

    void largeVideoPoster() {
        QFETCH(bool, nv12);
        QVideoFrameFormat fmt(QSize(3840, 2160),
                              nv12 ? QVideoFrameFormat::Format_NV12 : QVideoFrameFormat::Format_YUV420P);
        fmt.setColorRange(QVideoFrameFormat::ColorRange_Video);
        fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT601);
        QVideoFrame frame(fmt);
        QVERIFY(frame.map(QVideoFrame::WriteOnly));
        // Red and blue halves in limited-range BT.601 with a vertical brightness gradient.
        for (int row = 0; row < frame.height(); ++row) {
            auto* y = frame.bits(0) + row * frame.bytesPerLine(0);
            const int brightness = qAbs(row - frame.height() / 2) / 9;
            std::fill_n(y, 1920, 82 + brightness);
            std::fill_n(y + 1920, 1920, 41 + brightness);
        }
        for (int row = 0; row < frame.height() / 2; ++row) {
            auto* u = frame.bits(1) + row * frame.bytesPerLine(1);
            auto* v = nv12 ? u + 1 : frame.bits(2) + row * frame.bytesPerLine(2);
            for (int x = 0; x < 1920; ++x) {
                u[x * (nv12 ? 2 : 1)] = x < 960 ? 90 : 240;
                v[x * (nv12 ? 2 : 1)] = x < 960 ? 240 : 110;
            }
        }
        frame.unmap();
        test_support::ApiHarness h;
        h.http.setHandler([](const auto&) { return test_support::HttpResponse{.hold = true}; });
        AttachmentMediaPlayer player;
        QSignalSpy posters(&player, &AttachmentMediaPlayer::posterReady);
        player.stream(&h.api, source("test", "movie.mp4"), true);
        QVERIFY(player.videoSink());
        player.videoSink()->setVideoFrame(frame);
        QVERIFY(posters.wait(6000));
        const auto url = posters.first().first().toUrl().toEncoded();
        const auto image = QImage::fromData(QByteArray::fromBase64(url.mid(url.indexOf(',') + 1)), "JPEG");
        QCOMPARE(image.size(), QSize(400, 225));
        const auto red = image.pixelColor(100, 110);
        const auto blue = image.pixelColor(300, 110);
        QVERIFY(red.red() > 235 && red.green() < 20 && red.blue() < 20);
        QVERIFY(blue.red() < 20 && blue.green() < 20 && blue.blue() > 235);

        // Compare with the prior Qt conversion order, allowing for JPEG quantization and chroma subsampling.
        const auto reference = frame.toImage().scaled(image.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QCOMPARE(reference.size(), image.size());
        int error = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const auto expected = reference.pixel(x, y);
                const auto actual = image.pixel(x, y);
                error += qAbs(qRed(expected) - qRed(actual)) + qAbs(qGreen(expected) - qGreen(actual)) +
                         qAbs(qBlue(expected) - qBlue(actual));
            }
        }
        const double meanError = double(error) / (3 * image.width() * image.height());
        QVERIFY2(meanError < 5, qPrintable(QString::number(meanError)));
        QVERIFY(!player.sourceDevice());
    }

    void videoPresentationPositionWaitsForTheSeekFrame() {
        QFile file(
            qEnvironmentVariable("DRISCORD_TEST_MEDIA_FILE", QStringLiteral(DRISCORD_TEST_MEDIA_DIR "/stream.mp4")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        test_support::ApiHarness h;
        h.http.setHandler([&](const auto& request) { return rangeReply(request, bytes); });
        QVideoSink sink;
        AttachmentMediaPlayer player;
        player.setVideoSink(&sink);
        player.stream(&h.api, source(bytes, "movie.mp4"));
        QTRY_VERIFY_WITH_TIMEOUT(sink.videoFrame().isValid(), 6000);
        QVERIFY(player.hasVideo());
        player.pause();
        QTRY_COMPARE(player.playbackState(), QMediaPlayer::PausedState);
        const auto before = player.presentationPosition();

        player.seekTo(45000);
        QCOMPARE(player.position(), qint64(45000));
        QCOMPARE(player.presentationPosition(), before);
        QCOMPARE(player.playbackState(), QMediaPlayer::PausedState);
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(player.presentationPosition() - 45000) < 500, 6000);
        QCOMPARE(player.presentationPosition(), sink.videoFrame().startTime() / 1000);

        player.clearSource();
        QCOMPARE(player.presentationPosition(), qint64(0));
    }

    void seekingACompletedVideoResumesPlayback() {
        QFile file(
            qEnvironmentVariable("DRISCORD_TEST_MEDIA_FILE", QStringLiteral(DRISCORD_TEST_MEDIA_DIR "/stream.mp4")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        test_support::ApiHarness h;
        h.http.setHandler([&](const auto& request) { return rangeReply(request, bytes); });
        QVideoSink sink;
        AttachmentMediaPlayer player;
        player.setVideoSink(&sink);
        player.stream(&h.api, source(bytes, "movie.mp4"));
        QTRY_VERIFY_WITH_TIMEOUT(sink.videoFrame().isValid(), 6000);
        player.setPosition(player.duration() - 250);
        QTRY_COMPARE_WITH_TIMEOUT(player.mediaStatus(), QMediaPlayer::EndOfMedia, 4000);
        QCOMPARE(player.playbackState(), QMediaPlayer::StoppedState);

        const auto target = player.duration() / 2;
        player.seekTo(target);
        QTRY_COMPARE(player.playbackState(), QMediaPlayer::PlayingState);
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(player.presentationPosition() - target) < 500, 6000);
        player.clearSource();
    }

    void capturesAVideoPosterAndReleasesTheStream() {
        QFile file(
            qEnvironmentVariable("DRISCORD_TEST_MEDIA_FILE", QStringLiteral(DRISCORD_TEST_MEDIA_DIR "/stream.mp4")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        test_support::ApiHarness h;
        h.http.setHandler([&](const auto& request) { return rangeReply(request, bytes); });
        AttachmentMediaPlayer player;
        QSignalSpy posters(&player, &AttachmentMediaPlayer::posterReady);
        player.stream(&h.api, source(bytes, "movie.mp4"), true);
        QTRY_COMPARE_WITH_TIMEOUT(posters.size(), 1, 6000);
        const auto url = posters.first().first().toUrl().toEncoded();
        const QByteArray prefix("data:image/jpeg;base64,");
        QVERIFY(url.startsWith(prefix));
        const auto image = QImage::fromData(QByteArray::fromBase64(url.mid(prefix.size())), "JPEG");
        QCOMPARE(image.size(), QSize(32, 32));
        QVERIFY(image.pixelColor(16, 16).blue() > 200);
        QVERIFY(player.sourceDevice() == nullptr);
        QVERIFY(player.videoSink() == nullptr);
        QCOMPARE(player.playbackState(), QMediaPlayer::StoppedState);
    }

    void capturesAVideoPosterDirectlyToDiskWithoutBase64RoundTrip() {
        QFile file(
            qEnvironmentVariable("DRISCORD_TEST_MEDIA_FILE", QStringLiteral(DRISCORD_TEST_MEDIA_DIR "/stream.mp4")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString savePath = dir.filePath(QStringLiteral("posters/video-poster-7.jpg"));
        test_support::ApiHarness h;
        h.http.setHandler([&](const auto& request) { return rangeReply(request, bytes); });
        AttachmentMediaPlayer player;
        QSignalSpy posters(&player, &AttachmentMediaPlayer::posterReady);
        player.stream(&h.api, source(bytes, "movie.mp4"), true, savePath);
        QTRY_COMPARE_WITH_TIMEOUT(posters.size(), 1, 6000);
        const QUrl url = posters.first().first().toUrl();
        QVERIFY(url.isLocalFile());
        QCOMPARE(url.toLocalFile(), savePath);
        const QImage image(savePath);
        QCOMPARE(image.size(), QSize(32, 32));
        QVERIFY(image.pixelColor(16, 16).blue() > 200);
        QVERIFY(player.sourceDevice() == nullptr);
        QVERIFY(player.videoSink() == nullptr);
    }

    void closingAndReplacingAStreamInterruptsABlockedRead() {
        test_support::ApiHarness h;
        h.http.setHandler([](const auto&) { return test_support::HttpResponse{.hold = true}; });
        AttachmentMediaPlayer player;
        const auto bytes = wave();
        player.stream(&h.api, source(bytes));
        QTRY_COMPARE(h.http.requests().size(), 1);
        QElapsedTimer timer;
        timer.start();
        player.clearSource();
        QVERIFY(timer.elapsed() < 1000);
        QVERIFY(player.sourceDevice() == nullptr);

        h.http.setHandler([&](const auto& request) { return rangeReply(request, bytes); });
        auto direct = source(bytes);
        direct.request = handlers::DmAttachmentGet{.user_id = {9}, .attachment_id = {7}};
        player.stream(&h.api, direct);
        QTRY_VERIFY_WITH_TIMEOUT(player.position() > 0, 10000);
        QCOMPARE(h.http.requests().last().path, QByteArray("/users/9/dm/attachments/7"));
        player.clearSource();
    }

    void deniedAndIgnoredRangesFailWithoutDownloadingTheResource_data() {
        QTest::addColumn<int>("status");
        QTest::newRow("denied") << 403;
        QTest::newRow("range-ignored") << 200;
    }

    void deniedAndIgnoredRangesFailWithoutDownloadingTheResource() {
        QFETCH(int, status);
        test_support::ApiHarness h;
        h.http.enqueue({.status = status, .body = "not media"});
        AttachmentMediaPlayer player;
        player.stream(&h.api, source(wave()));
        QTRY_COMPARE_WITH_TIMEOUT(player.mediaStatus(), QMediaPlayer::InvalidMedia, 10000);
        QCOMPARE(h.http.requests().size(), 1);
        player.clearSource();
    }
};

QTEST_GUILESS_MAIN(TestAttachmentPlayer)
#include "test_attachment_player.moc"
