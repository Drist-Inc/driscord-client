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

    // LiveKit binds ICE/TCP on every interface. Advertise the monitor port instead
    // so both proxied and direct dials reach it before the real TCP listener.
    class MonitoredIce final : public SignalingSocket {
    public:
        explicit MonitoredIce(std::shared_ptr<QtSignalingSocket> socket)
            : socket_(std::move(socket)) {}

        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override {
            const auto from = " " + qgetenv("DRISCORD_TEST_TCP_ORIGIN") + " typ ";
            const auto to = " " + qgetenv("DRISCORD_TEST_TCP_FRONT") + " typ ";
            handlers.on_binary = [from, to, receive = std::move(handlers.on_binary)](std::string bytes) {
                livekit::SignalResponse response;
                if (response.ParseFromString(bytes)) {
                    const auto redirect = [&](std::string* candidates) {
                        auto text = QByteArray::fromStdString(*candidates);
                        *candidates = text.replace(from, to).toStdString();
                        bytes = response.SerializeAsString();
                    };
                    if (response.has_trickle())
                        redirect(response.mutable_trickle()->mutable_candidateinit());
                    else if (response.has_offer())
                        redirect(response.mutable_offer()->mutable_sdp());
                    else if (response.has_answer())
                        redirect(response.mutable_answer()->mutable_sdp());
                }
                receive(std::move(bytes));
            };
            return socket_->open(url, token, std::move(handlers));
        }

        bool send(const std::string& bytes) override { return socket_->send(bytes); }
        void close() override { socket_->close(); }
        Route connected_route() const override { return socket_->connected_route(); }

    private:
        std::shared_ptr<QtSignalingSocket> socket_;
    };

    std::shared_ptr<SignalingSocket> monitored(const std::shared_ptr<QtSignalingSocket>& socket) {
        if (socket->callProxy() && socket->callProxy()->type == CallProxy::Type::Http)
            return std::make_shared<MonitoredIce>(socket);
        return socket;
    }

    struct Peer {
        Heard heard;
        WebRtcRuntime runtime{livekit_runtime_config()};
        std::shared_ptr<QtSignalingSocket> socket;
        LiveKitClient client;

        explicit Peer(SignalingThread& thread)
            : socket(std::make_shared<QtSignalingSocket>(thread))
            , client(runtime, monitored(socket), heard.callbacks(), LiveKitClient::Mode::Call, socket->callProxy()) {}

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
        CallProxy proxy;
        const auto protocol = qgetenv("DRISCORD_TEST_PROTOCOL");
        const bool link = protocol == "vless" || protocol == "hysteria2";
        if (link) {
            proxy.type = CallProxy::Type::Link;
            proxy.link = qgetenv("DRISCORD_TEST_LINK").toStdString();
        } else {
            QVERIFY(protocol == "socks5" || protocol == "http_connect");
            proxy.type = protocol == "socks5" ? CallProxy::Type::Socks5 : CallProxy::Type::Http;
            proxy.host = "127.0.0.1";
            proxy.port = qgetenv("DRISCORD_TEST_PROXY_PORT").toUShort();
            proxy.username = "test";
            proxy.password = qgetenv("DRISCORD_TEST_PROXY_PASSWORD").toStdString();
            QVERIFY(proxy.port && !proxy.password.empty());
        }
        QVERIFY(manager.apply(proxy));
        if (link) {
            QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 3000);
            QVERIFY(manager.tunnel()->state() == ProxyTunnel::State::Ready);
        } else {
            QVERIFY(!manager.tunnel());
        }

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
        // Redial with the same route while the proxy is unavailable.
        Peer redial(signaling);
        redial.client.connect(url, ticket("redial"));
        const auto ticks = audio.ticks();
        const auto frames = slides.ticks();
        QTest::qWait(400); // Let the receiver drain packets already in its jitter buffers.
        const auto reverseAudioCount = alice.heard.audio.total().frames;
        const auto audioCount = bob.heard.audio.total().frames;
        const auto cameraCount = bob.heard.frame_count(livekit::CAMERA);
        const auto screenCount = bob.heard.frame_count(livekit::SCREEN_SHARE);
        QTest::qWait(500);
        QVERIFY(audio.ticks() > ticks + 20);
        QVERIFY(slides.ticks() > frames + 4);
        QCOMPARE(redial.heard.counts().joins, 0u);
        QCOMPARE(alice.heard.audio.total().frames, reverseAudioCount);
        QCOMPARE(bob.heard.audio.total().frames, audioCount);
        QCOMPARE(bob.heard.frame_count(livekit::CAMERA), cameraCount);
        QCOMPARE(bob.heard.frame_count(livekit::SCREEN_SHARE), screenCount);

        // A dead local helper must also leave a blocked route for the next call.
        const auto processes = QCoreApplication::instance()->findChildren<QProcess*>();
        QCOMPARE(processes.size(), link ? 1 : 0);
        if (link) {
            processes.front()->kill();
            QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 2000);
            Peer retry(signaling);
            QVERIFY(retry.socket->callProxy().has_value());
            retry.client.connect(url, ticket("retry"));
            QTRY_VERIFY_WITH_TIMEOUT(retry.heard.counts().errors || retry.heard.counts().closed, 2000);
            QCOMPARE(retry.heard.counts().joins, 0u);
        } else {
            // Windows retries a refused TCP connection for about four seconds.
            QTRY_VERIFY_WITH_TIMEOUT(redial.heard.counts().errors || redial.heard.counts().closed, 6000);
        }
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
