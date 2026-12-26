#include "camera_feed.hpp"
#include "livekit_heard.hpp"
#include "livekit_server.hpp"
#include "media/video/camera/capture.hpp"
#include "media/video/screen/capture.hpp"
#include "paced_feed.hpp"

#include "api/ProxyManager.h"
#include "api/ProxyTunnel.h"
#include "api/ServerRoute.h"
#include "calls/QtSignalingSocket.h"

#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QTest>

using namespace driscord::media;
using namespace test_util;
using namespace std::chrono_literals;

namespace {
    std::string ticket(const std::string& identity) {
        return livekit_token({"local", qgetenv("DRISCORD_TEST_SECRET").toStdString()},
                             "e2e",
                             identity,
                             LiveKitRole::Participant,
                             5min);
    }

    struct Peer {
        Heard heard;
        WebRtcRuntime runtime{livekit_runtime_config()};
        std::shared_ptr<QtSignalingSocket> socket;
        LiveKitClient client;

        explicit Peer(SignalingThread& thread)
            : socket(std::make_shared<QtSignalingSocket>(thread))
            , client(runtime, socket, heard.callbacks(), LiveKitClient::Mode::Call, socket->callProxy()) {}

        void microphone() {
            client.set_audio_processing({false, NoiseSuppression::Off, false});
            client.publish_microphone();
        }

        bool heardTone(double hz) {
            const auto audio = heard.audio.total();
            return audio.frames >= 25 && std::abs(audio.estimated_frequency_hz() - hz) < 55;
        }
    };
} // namespace

class ProxyCall final : public QObject {
    Q_OBJECT
private slots:
    void mediaAndOutage() {
        const auto origin = qEnvironmentVariable("DRISCORD_TEST_ORIGIN");
        auto route = std::make_shared<ServerRoute>(QUrl(origin));
        ProxyManager manager(route, nullptr);
        QSignalSpy ready(&manager, &ProxyManager::routeReady);
        CallProxy link;
        link.type = CallProxy::Type::Link;
        link.link = qgetenv("DRISCORD_TEST_LINK").toStdString();
        QVERIFY(manager.apply(link));
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 3000);
        QVERIFY(manager.tunnel()->state() == ProxyTunnel::State::Ready);

        SignalingThread signaling(route);
        Peer alice(signaling), bob(signaling);
        const auto url = origin.toStdString();
        alice.client.connect(url, ticket("alice"));
        bob.client.connect(url, ticket("bob"));
        QVERIFY2(QTest::qWaitFor([&] { return alice.heard.counts().joins && bob.heard.counts().joins; }, 5000),
                 "Both clients must join LiveKit over the proxy");
        alice.microphone();
        bob.microphone();
        ScreenCapture screen(alice.runtime, {});
        CameraCapture::Callbacks cameraCallbacks;
        cameraCallbacks.ready = [] { return true; };
        CameraCapture camera(std::move(cameraCallbacks));
        camera.request_start();
        QTRY_VERIFY_WITH_TIMEOUT(camera.active(), 1500);
        alice.client.publish_camera(camera);
        alice.client.publish_screen(screen, VideoCodec::Av1);
        bob.client.watch("alice", true);
        PacedFeed audio(10ms, [&](size_t i) {
            (void) alice.runtime.submit_recorded_audio_10ms(make_tone_frame(440, i));
            (void) bob.runtime.submit_recorded_audio_10ms(make_tone_frame(660, i));
        });
        CameraFeed cameraFrames([&](const auto& frame) { (void) camera.submit_frame(frame); }, 50, 320, 180);
        PacedFeed slides(50ms, [&](size_t i) {
            const auto frame = make_bgra_frame(640, 360, 90, i);
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            (void) screen.submit_bgra_frame(frame,
                                            640,
                                            360,
                                            640 * 4,
                                            std::chrono::duration_cast<std::chrono::microseconds>(now).count());
        });
        const auto media = QTest::qWaitFor(
            [&] {
                // LiveKit can start the camera at a lower simulcast layer.
                const bool cameraDecoded =
                    bob.heard.size(livekit::CAMERA, 320, 180) || bob.heard.size(livekit::CAMERA, 160, 90);
                return alice.heardTone(660) && bob.heardTone(440) && cameraDecoded &&
                       bob.heard.frame_count(livekit::CAMERA) >= 4 && bob.heard.size(livekit::SCREEN_SHARE, 640, 360) &&
                       bob.heard.frame_count(livekit::SCREEN_SHARE) >= 4;
            },
            8000);
        qInfo() << "Received tones (Hz)" << alice.heard.audio.total().estimated_frequency_hz()
                << bob.heard.audio.total().estimated_frequency_hz() << "camera frames"
                << bob.heard.frame_count(livekit::CAMERA) << "screen frames"
                << bob.heard.frame_count(livekit::SCREEN_SHARE);
        QVERIFY2(media, "Expected two decoded tones and both decoded video tracks");

        // The parent stops only the remote proxy. The SFU and both route monitors stay up.
        QVERIFY(QFile("media-ready").open(QIODevice::WriteOnly));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists("proxy-down"), 2500);
        // Exercise a new connection during the remote outage, before the local engine exits.
        Peer redial(signaling);
        redial.client.connect(url, ticket("redial"));
        const auto ticks = audio.ticks();
        const auto frames = slides.ticks();
        QTest::qWait(400); // Let the receiver drain packets already in its jitter buffers.
        const auto audioCount = bob.heard.audio.total().frames;
        const auto cameraCount = bob.heard.frame_count(livekit::CAMERA);
        const auto screenCount = bob.heard.frame_count(livekit::SCREEN_SHARE);
        QTest::qWait(500);
        QVERIFY(audio.ticks() > ticks + 20);
        QVERIFY(slides.ticks() > frames + 4);
        QCOMPARE(redial.heard.counts().joins, 0u);
        QCOMPARE(bob.heard.audio.total().frames, audioCount);
        QCOMPARE(bob.heard.frame_count(livekit::CAMERA), cameraCount);
        QCOMPARE(bob.heard.frame_count(livekit::SCREEN_SHARE), screenCount);

        // A dead local helper must also leave a blocked route for the next call.
        const auto processes = QCoreApplication::instance()->findChildren<QProcess*>();
        QCOMPARE(processes.size(), 1);
        processes.front()->kill();
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 2000);
        Peer retry(signaling);
        QVERIFY(retry.socket->callProxy().has_value());
        retry.client.connect(url, ticket("retry"));
        QTRY_VERIFY_WITH_TIMEOUT(retry.heard.counts().errors || retry.heard.counts().closed, 2000);
        QCOMPARE(retry.heard.counts().joins, 0u);
        QCOMPARE(redial.heard.counts().joins, 0u);
        redial.client.disconnect();
        slides.stop();
        cameraFrames.stop();
        audio.stop();
        alice.client.disconnect();
        bob.client.disconnect();
    }
};

QTEST_GUILESS_MAIN(ProxyCall)
#include "proxy_call_e2e.moc"
