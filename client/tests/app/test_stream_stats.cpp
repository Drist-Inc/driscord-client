#include "calls/StreamStats.h"
#include "calls/StreamStatsSource.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStringList>
#include <QTest>
#include <QVariantMap>

#include <memory>

using driscord::media::ScreenStreamStats;

namespace {

    class FakeCall final
        : public QObject
        , public StreamStatsSource {
        Q_OBJECT
        Q_INTERFACES(StreamStatsSource)
    public:
        ScreenStreamStats value;
        mutable QStringList asked;

        ScreenStreamStats screenStats(const QString& key) const override {
            asked << key;
            return value;
        }
    };

    ScreenStreamStats measured() {
        ScreenStreamStats stats;
        stats.measured_kbps = 1200;
        stats.video = {
            .packets_per_second = 210.0,
            .packets_lost_per_second = 2.5,
            .frames_decoded_per_second = 30.0,
            .frames_received_per_second = 60.0,
            .frames_dropped_per_second = 0.5,
            .key_frames_per_second = 0.2,
            .decoder = "libdav1d",
            .decoder_hardware = false,
            .delays = {.actual_ms = 70.0, .target_ms = 40.0},
            .width = 1920,
            .height = 1080,
            .decode_ms = 5.0,
        };
        stats.audio = {
            .packets_per_second = 50.0,
            .packets_lost_per_second = 1.0,
            .concealed_samples_per_second = 480.0,
            .delays = {.actual_ms = 60.0, .target_ms = std::nullopt},
        };
        stats.history = {
            {.video = {.actual_ms = 65.0, .target_ms = 40.0}, .audio = {}},
            {.video = stats.video.delays, .audio = stats.audio.delays},
        };
        return stats;
    }

} // namespace

class TestStreamStats : public QObject {
    Q_OBJECT

private slots:
    void reportsBufferOutputSeparatelyFromReceivedAndDecodedFrames() {
        FakeCall call;
        call.value = measured();
        call.value.video.frames_received_per_second = 40.0;
        call.value.video.buffer_output_fps = 60.0;
        call.value.video.frames_decoded_per_second = 58.0;
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("u:received"));
        stats.setActive(true);
        auto* clipboard = QGuiApplication::clipboard();
        QVERIFY(clipboard);
        const auto restore = qScopeGuard([clipboard, previous = clipboard->text()] { clipboard->setText(previous); });
        QCOMPARE(stats.videoFramesReceivedPerSecond(), 40.0);
        QCOMPARE(stats.videoBufferOutputFps(), 60.0);
        stats.copyToClipboard();
        QVERIFY(clipboard->text().contains(QStringLiteral("V buffer out / decode FPS: 60 / 58")));
        call.value.video.buffer_output_fps = 0.0;
        QTRY_COMPARE(stats.videoBufferOutputFps(), 0.0);
        stats.copyToClipboard();
        QVERIFY(clipboard->text().contains(QStringLiteral("V buffer out / decode FPS: 0.0 / 58")));
        call.value.video.buffer_output_fps.reset();
        QTRY_COMPARE(stats.videoBufferOutputFps(), -1.0);
        stats.copyToClipboard();
        QVERIFY(clipboard->text().contains(QStringLiteral("V receive / decode FPS: 40 / 58")));
    }

    void copiesTheReceivedFullResolutionAndTheScaledHardwareDecode() {
        FakeCall call;
        call.value = measured();
        call.value.measured_kbps = 18000;
        call.value.video.width = 3840;
        call.value.video.height = 2160;
        call.value.video.decoded_width = 1920;
        call.value.video.decoded_height = 1080;
        call.value.video.codec = "video/H264";
        call.value.video.decoder = "NVDEC H264";
        call.value.video.decoder_hardware = true;
        call.value.video.frames_received_per_second = 120.0;
        call.value.video.frames_decoded_per_second = 117.6;
        call.value.video.decode_ms = 1.236;
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("u:received"));
        stats.setActive(true);
        auto* clipboard = QGuiApplication::clipboard();
        QVERIFY(clipboard);
        const auto restore = qScopeGuard([clipboard, previous = clipboard->text()] { clipboard->setText(previous); });
        const auto asked = call.asked.size();
        call.value.measured_kbps = 9000;
        stats.copyToClipboard();
        QCOMPARE(call.asked.size(), asked);
        QCOMPARE(clipboard->text(),
                 QStringList({
                                 QStringLiteral("STREAM"),
                                 QStringLiteral("18000 kbps"),
                                 QStringLiteral("V jitter buffer / target: 70 ms / 40 ms"),
                                 QStringLiteral("A jitter buffer / target: 60 ms / --"),
                                 QStringLiteral("V loss / drop - s⁻¹: 2.5 / 0.5"),
                                 QStringLiteral("A conceal / loss - s⁻¹: 480 / 1.0"),
                                 QStringLiteral("Received size: 3840 × 2160"),
                                 QStringLiteral("Decoded size: 1920 × 1080"),
                                 QStringLiteral("V receive / decode FPS: 120 / 118"),
                                 QStringLiteral("V keyframes - s⁻¹: 0.2"),
                                 QStringLiteral("Local decoder: NVDEC H264 (hardware)"),
                                 QStringLiteral("Decode time: 1.24 ms/frame"),
                                 QStringLiteral("V / A packets - s⁻¹: 210 / 50"),
                                 QStringLiteral("Codec: video/H264"),
                             })
                     .join(QLatin1Char('\n')));
    }

    void copiesMissingDecodeMeasurementsWithoutInventingZeros() {
        FakeCall call;
        call.value.video.key_frames_per_second = 2.0;
        StreamStats stats;
        stats.setCall(&call);
        stats.setActive(true);
        auto* clipboard = QGuiApplication::clipboard();
        QVERIFY(clipboard);
        const auto restore = qScopeGuard([clipboard, previous = clipboard->text()] { clipboard->setText(previous); });
        stats.copyToClipboard();
        QCOMPARE(clipboard->text(),
                 QStringList({
                                 QStringLiteral("STREAM"),
                                 QStringLiteral("0 kbps"),
                                 QStringLiteral("V jitter buffer / target: -- / --"),
                                 QStringLiteral("A jitter buffer / target: -- / --"),
                                 QStringLiteral("V loss / drop - s⁻¹: 0.0 / 0.0"),
                                 QStringLiteral("A conceal / loss - s⁻¹: 0.0 / 0.0"),
                                 QStringLiteral("Received size: --"),
                                 QStringLiteral("Decoded size: --"),
                                 QStringLiteral("V receive / decode FPS: -- / --"),
                                 QStringLiteral("V keyframes - s⁻¹: --"),
                                 QStringLiteral("Local decoder: --"),
                                 QStringLiteral("Decode time: --"),
                                 QStringLiteral("V / A packets - s⁻¹: 0.0 / 0.0"),
                                 QStringLiteral("Codec: --"),
                             })
                     .join(QLatin1Char('\n')));
    }

    void copiesTheDisplayedOutgoingDirectionWithoutStats_data() {
        QTest::addColumn<bool>("stale");
        QTest::newRow("before-first-sample") << false;
        QTest::newRow("after-reset") << true;
    }

    void copiesTheDisplayedOutgoingDirectionWithoutStats() {
        QFETCH(bool, stale);
        FakeCall call;
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("own-stream"));
        if (stale) {
            call.value = measured();
            call.value.outgoing = true;
            stats.setActive(true);
            QVERIFY(stats.outgoing());
            call.value = {};
            stats.setKey(QStringLiteral("own-stream-restarted"));
        }
        QVERIFY(!stats.outgoing());
        const auto requests = call.asked;
        auto* clipboard = QGuiApplication::clipboard();
        QVERIFY(clipboard);
        const auto restore = qScopeGuard([clipboard, previous = clipboard->text()] { clipboard->setText(previous); });
        stats.copyToClipboard(true);
        QCOMPARE(clipboard->text(),
                 QStringList({
                                 QStringLiteral("YOUR STREAM"),
                                 QStringLiteral("0 kbps"),
                                 QStringLiteral("V / A packets - s⁻¹: 0.0 / 0.0"),
                                 QStringLiteral("Codec: --"),
                                 QStringLiteral("Encoder: --"),
                                 QStringLiteral("Encoding: --"),
                                 QStringLiteral("Capture / FPS: -- / 0.0"),
                                 QStringLiteral("Encoded size / FPS: -- / 0.0"),
                                 QStringLiteral("Limitation: No video frames sent"),
                                 QStringLiteral("Encoded / sent - s⁻¹: 0.0 / 0.0"),
                                 QStringLiteral("Encoding time: 0.00 ms/frame"),
                                 QStringLiteral("Target bitrate: 0 kbps"),
                             })
                     .join(QLatin1Char('\n')));
        QCOMPARE(call.asked, requests);
        QVERIFY(!stats.outgoing());
        stats.copyToClipboard();
        QVERIFY(clipboard->text().startsWith(QStringLiteral("STREAM\n")));
        QVERIFY(clipboard->text().contains(QStringLiteral("Received size: --")));
    }

    void copiesOutgoingCodecRatesAndTheActualEncoderFallback() {
        FakeCall call;
        call.value = measured();
        call.value.outgoing = true;
        call.value.measured_kbps = 24000;
        call.value.video.codec = "video/AV1 + video/H264";
        call.value.video.encoder = "NVENC AV1 + NVENC H264";
        call.value.video.encoder_hardware = true;
        call.value.video.width = 3840;
        call.value.video.height = 2160;
        call.value.video.fps = 119.2;
        call.value.video.source_width = 3840;
        call.value.video.source_height = 2160;
        call.value.video.source_fps = 120.0;
        call.value.video.transmitting = true;
        call.value.video.frames_encoded_per_second = 119.0;
        call.value.video.frames_sent_per_second = 118.6;
        call.value.video.encode_ms = 0.75;
        call.value.video.target_kbps = 24000.4;
        call.value.video.limitation = driscord::media::QualityLimitation::Bandwidth;
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("u:outgoing"));
        stats.setActive(true);
        auto* clipboard = QGuiApplication::clipboard();
        QVERIFY(clipboard);
        const auto restore = qScopeGuard([clipboard, previous = clipboard->text()] { clipboard->setText(previous); });
        QStringList expected{
            QStringLiteral("YOUR STREAM"),
            QStringLiteral("24000 kbps"),
            QStringLiteral("V / A packets - s⁻¹: 210 / 50"),
            QStringLiteral("Codec: video/AV1 + video/H264"),
            QStringLiteral("Encoder: NVENC AV1 + NVENC H264"),
            QStringLiteral("Encoding: GPU (hardware)"),
            QStringLiteral("Capture / FPS: 3840 × 2160 / 120.0"),
            QStringLiteral("Encoded size / FPS: 3840 × 2160 / 119.2"),
            QStringLiteral("Limitation: Bandwidth"),
            QStringLiteral("Encoded / sent - s⁻¹: 119 / 119"),
            QStringLiteral("Encoding time: 0.75 ms/frame"),
            QStringLiteral("Target bitrate: 24000 kbps"),
        };
        stats.copyToClipboard();
        QCOMPARE(clipboard->text(), expected.join(QLatin1Char('\n')));
        call.value.video.encoder = "libaom";
        call.value.video.encoder_hardware = false;
        stats.setKey(QStringLiteral("u:fallback"));
        expected[4] = QStringLiteral("Encoder: libaom");
        expected[5] = QStringLiteral("Encoding: CPU (software)");
        stats.copyToClipboard();
        QCOMPARE(clipboard->text(), expected.join(QLatin1Char('\n')));
    }

    void showsTheOutgoingCodecAndTheActualGpuToCpuFallback() {
        FakeCall call;
        call.value.outgoing = true;
        call.value.video.codec = "video/AV1";
        call.value.video.encoder = "NVENC AV1";
        call.value.video.encoder_hardware = true;
        call.value.video.width = 1920;
        call.value.video.height = 1080;
        call.value.video.fps = 60;
        call.value.video.source_width = 3840;
        call.value.video.source_height = 2160;
        call.value.video.source_fps = 171;
        call.value.video.transmitting = true;
        call.value.video.limitation = driscord::media::QualityLimitation::Bandwidth;
        call.value.video.encode_ms = 0.75;
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("u:1"));
        stats.setActive(true);
        QVERIFY(stats.outgoing());
        QVERIFY(stats.hardwareEncoder());
        QCOMPARE(stats.videoCodec(), QStringLiteral("video/AV1"));
        QCOMPARE(stats.videoEncoder(), QStringLiteral("NVENC AV1"));
        QCOMPARE(stats.videoResolution(), QStringLiteral("1920 × 1080"));
        QCOMPARE(stats.videoFps(), 60.0);
        QCOMPARE(stats.sourceResolution(), QStringLiteral("3840 × 2160"));
        QCOMPARE(stats.sourceFps(), 171.0);
        QVERIFY(stats.videoSending());
        QCOMPARE(stats.videoLimitation(), QStringLiteral("Bandwidth"));
        QCOMPARE(stats.encodeMs(), 0.75);
        call.value.video.encoder = "libaom";
        call.value.video.encoder_hardware = false;
        QTRY_COMPARE(stats.videoEncoder(), QStringLiteral("libaom"));
        QVERIFY(!stats.hardwareEncoder());
        call.value.video = {};
        QTRY_VERIFY(!stats.videoSending());
        QCOMPARE(stats.sourceResolution(), QStringLiteral("--"));
    }

    void showsWhatTheCoreMeasured() {
        FakeCall call;
        call.value = measured();
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("u:7"));
        QVERIFY(call.asked.isEmpty());

        stats.setActive(true);
        QCOMPARE(call.asked, QStringList{QStringLiteral("u:7")});
        QCOMPARE(stats.measuredKbps(), 1200);
        QCOMPARE(stats.videoActualDelayMs(), 70.0);
        QCOMPARE(stats.videoTargetDelayMs(), 40.0);
        QCOMPARE(stats.audioActualDelayMs(), 60.0);
        QCOMPARE(stats.audioTargetDelayMs(), -1.0);
        QCOMPARE(stats.videoPacketsPerSecond(), 210.0);
        QCOMPARE(stats.videoPacketsLostPerSecond(), 2.5);
        QCOMPARE(stats.videoFramesDecodedPerSecond(), 30.0);
        QCOMPARE(stats.videoFramesReceivedPerSecond(), 60.0);
        QCOMPARE(stats.decodeMs(), 5.0);
        QCOMPARE(stats.videoResolution(), QStringLiteral("1920 × 1080"));
        QCOMPARE(stats.videoFramesDroppedPerSecond(), 0.5);
        QCOMPARE(stats.videoKeyFramesPerSecond(), 0.2);
        QCOMPARE(stats.videoDecoder(), QStringLiteral("libdav1d (software)"));
        call.value.video.decoder = "NVDEC";
        call.value.video.decoder_hardware = true;
        QTRY_COMPARE(stats.videoDecoder(), QStringLiteral("NVDEC (hardware)"));
        call.value.video.decoder.clear();
        QTRY_COMPARE(stats.videoDecoder(), QString{});
        call.value = measured();
        QTRY_COMPARE(stats.videoDecoder(), QStringLiteral("libdav1d (software)"));
        QCOMPARE(stats.audioPacketsPerSecond(), 50.0);
        QCOMPARE(stats.audioPacketsLostPerSecond(), 1.0);
        QCOMPARE(stats.audioConcealedSamplesPerSecond(), 480.0);
        QCOMPARE(stats.historyLength(), static_cast<int>(ScreenStreamStats::kHistory));

        const auto history = stats.history();
        QCOMPARE(history.size(), 2);
        const auto first = history.at(0).toMap();
        QCOMPARE(first.value(QStringLiteral("videoActual")).toDouble(), 65.0);
        QCOMPARE(first.value(QStringLiteral("videoTarget")).toDouble(), 40.0);
        QCOMPARE(first.value(QStringLiteral("audioActual")).toDouble(), -1.0);
        QCOMPARE(first.value(QStringLiteral("audioTarget")).toDouble(), -1.0);
        QCOMPARE(history.at(1).toMap().value(QStringLiteral("audioActual")).toDouble(), 60.0);
    }

    void distinguishesMissingDecodeMeasurementsFromZeroFrames() {
        FakeCall call;
        StreamStats stats;
        stats.setCall(&call);
        stats.setActive(true);
        QCOMPARE(stats.videoFramesReceivedPerSecond(), -1.0);
        QCOMPARE(stats.videoFramesDecodedPerSecond(), -1.0);
        QCOMPARE(stats.decodeMs(), -1.0);
        QCOMPARE(stats.rates(stats.videoFramesReceivedPerSecond(), stats.videoFramesDecodedPerSecond()),
                 QStringLiteral("-- / --"));
        call.value.video.frames_received_per_second = 0.0;
        call.value.video.frames_decoded_per_second = 0.0;
        QTRY_COMPARE(stats.videoFramesReceivedPerSecond(), 0.0);
        QCOMPARE(stats.videoFramesDecodedPerSecond(), 0.0);
        QCOMPARE(stats.decodeMs(), -1.0);
        QCOMPARE(stats.rates(stats.videoFramesReceivedPerSecond(), stats.videoFramesDecodedPerSecond()),
                 QStringLiteral("0.0 / 0.0"));
        call.value.video.frames_received_per_second.reset();
        call.value.video.frames_decoded_per_second = 19.0;
        call.value.video.decode_ms = 5.0;
        QTRY_COMPARE(stats.videoFramesReceivedPerSecond(), -1.0);
        QCOMPARE(stats.videoFramesDecodedPerSecond(), 19.0);
        QCOMPARE(stats.decodeMs(), 5.0);
        QCOMPARE(stats.rates(stats.videoFramesReceivedPerSecond(), stats.videoFramesDecodedPerSecond()),
                 QStringLiteral("-- / 19"));
        call.value.video.frames_received_per_second = 60.0;
        call.value.video.frames_decoded_per_second.reset();
        call.value.video.decode_ms.reset();
        QTRY_COMPARE(stats.videoFramesReceivedPerSecond(), 60.0);
        QCOMPARE(stats.videoFramesDecodedPerSecond(), -1.0);
        QCOMPARE(stats.decodeMs(), -1.0);
        QCOMPARE(stats.rates(stats.videoFramesReceivedPerSecond(), stats.videoFramesDecodedPerSecond()),
                 QStringLiteral("60 / --"));
    }

    void pollsWhileActiveAndSaysOnlyWhatChanged() {
        FakeCall call;
        call.value = measured();
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("u:7"));
        QSignalSpy changed(&stats, &StreamStats::changed);
        stats.setActive(true);
        QCOMPARE(changed.size(), 1);

        QTRY_VERIFY(call.asked.size() >= 2);
        QCOMPARE(changed.size(), 1);

        call.value.measured_kbps = 900;
        QTRY_COMPARE(stats.measuredKbps(), 900);
        QCOMPARE(changed.size(), 2);

        stats.setActive(false);
        QCOMPARE(stats.measuredKbps(), 0);
        QCOMPARE(stats.videoActualDelayMs(), -1.0);
        QVERIFY(stats.history().isEmpty());
        const auto asked = call.asked.size();
        QTest::qWait(StreamStats::kRefreshMs * 2);
        QCOMPARE(call.asked.size(), asked);
    }

    void anotherStreamAsksAtOnce() {
        FakeCall call;
        call.value = measured();
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("u:7"));
        stats.setActive(true);

        call.value = {};
        stats.setKey(QStringLiteral("u:8"));
        QCOMPARE(call.asked.last(), QStringLiteral("u:8"));
        QCOMPARE(stats.measuredKbps(), 0);

        FakeCall other;
        other.value = measured();
        stats.setCall(&other);
        QCOMPARE(other.asked, QStringList{QStringLiteral("u:8")});
        QCOMPARE(stats.measuredKbps(), 1200);
    }

    void aCallThatIsGoneShowsNothing() {
        auto call = std::make_unique<FakeCall>();
        call->value = measured();
        StreamStats stats;
        stats.setCall(call.get());
        stats.setActive(true);
        QCOMPARE(stats.measuredKbps(), 1200);

        call.reset();
        QVERIFY(!stats.call());
        QCOMPARE(stats.measuredKbps(), 0);
    }

    void switchingKeysEmitsOnceAndInvalidCallDoesNotPoll() {
        FakeCall call;
        call.value = measured();
        StreamStats stats;
        stats.setCall(&call);
        stats.setKey(QStringLiteral("u:7"));
        stats.setActive(true);
        QSignalSpy changed(&stats, &StreamStats::changed);

        call.value.measured_kbps = 2400;
        stats.setKey(QStringLiteral("u:8"));
        QCOMPARE(stats.measuredKbps(), 2400);
        QCOMPARE(changed.size(), 1);

        QObject notACall;
        stats.setCall(&notACall);
        QCOMPARE(stats.measuredKbps(), 0);
        auto* timer = stats.findChild<QTimer*>();
        if (timer)
            QVERIFY(!timer->isActive());
    }

    void numbersReadAsTheOverlayShowsThem() {
        const StreamStats stats;
        QCOMPARE(stats.delays(70.4, 39.6), QStringLiteral("70 ms / 40 ms"));
        QCOMPARE(stats.delays(-1.0, 40.0), QStringLiteral("-- / 40 ms"));
        QCOMPARE(stats.rates(12.4, 1.24), QStringLiteral("12 / 1.2"));
        QCOMPARE(stats.rates(0.0, 480.0), QStringLiteral("0.0 / 480"));
    }
};

QTEST_MAIN(TestStreamStats)
#include "test_stream_stats.moc"
