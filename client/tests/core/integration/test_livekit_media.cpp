#include "call/controller.hpp"
#include "call/detached_preview.hpp"
#include "call/session/roster.hpp"
#include "call/session/session.hpp"
#include "camera_feed.hpp"
#include "config.hpp"
#include "decoded_probes.hpp"
#include "livekit_heard.hpp"
#include "livekit_server.hpp"
#include "media/context.hpp"
#include "media/livekit_client.hpp"
#include "media/livekit_client_internal.hpp"
#include "media/media_config.hpp"
#include "media/sandboxed_image_decoder.hpp"
#include "media/video/camera/capture.hpp"
#include "media/video/screen/capture.hpp"
#include "media_generators.hpp"
#include "media_metrics.hpp"
#include "paced_feed.hpp"
#include "screen_content.hpp"
#include "test_jpeg.hpp"
#include "test_signaling_socket.hpp"
#include "utils/delayed_worker.hpp"
#include "video_quality.hpp"
#include "wait_helpers.hpp"

#include "api/video_codecs/builtin_video_encoder_factory.h"
#include "api/video_codecs/video_encoder.h"
#include "api/video_codecs/video_encoder_factory.h"
#include "media/engine/internal_encoder_factory.h"
#include "media/engine/simulcast_encoder_adapter.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include <arpa/inet.h>
#include <charconv>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <future>
#include <map>
#include <mutex>
#include <numbers>
#include <set>
#include <string_view>
#include <thread>

namespace driscord::media::detail {
    struct LiveKitClientTestAccess {
        static void retry_screen_with_h264(LiveKitClient& client, const std::string& sid) {
            client.impl_->post(&LiveKitClient::Impl::retry_screen_with_h264, sid);
        }
    };
} // namespace driscord::media::detail

namespace {
    using namespace driscord::media;
    using namespace std::chrono_literals;
    using test_util::Heard;
    using test_util::LiveKitServer;
    using test_util::ObservedSocket;
    using test_util::TestSignalingSocket;

    std::string env_var(const char* name) {
        const char* value = std::getenv(name);
        return value ? std::string(value) : std::string();
    }

    std::optional<driscord::media::DecodedRgbaImage> decode_preview_jpeg(std::string_view jpeg) {
        if (jpeg.size() < 2 || jpeg.size() > kRemotePreviewJpegMaxBytes ||
            static_cast<unsigned char>(jpeg[0]) != 0xFFu || static_cast<unsigned char>(jpeg[1]) != 0xD8u) {
            return std::nullopt;
        }
        const driscord::media::DecodeLimits limits{
            .max_input_bytes = kRemotePreviewJpegMaxBytes,
            .max_width = static_cast<uint32_t>(kRemotePreviewMaxWidth),
            .max_height = static_cast<uint32_t>(kRemotePreviewMaxHeight),
            .max_pixels =
                static_cast<uint32_t>(kRemotePreviewMaxWidth) * static_cast<uint32_t>(kRemotePreviewMaxHeight),
            .max_memory_bytes = 16u * 1024u * 1024u,
            .required_format = driscord::media::ImageFormat::Jpeg,
            .apply_exif_orientation = false,
        };
        const auto decoded = driscord::media::decode_image_sandboxed(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(jpeg.data()), jpeg.size()),
            limits);
        if (!decoded) {
            return std::nullopt;
        }
        return *decoded;
    }

    class UnacknowledgedPublisherSocket final : public SignalingSocket {
    public:
        UnacknowledgedPublisherSocket() = default;
        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override {
            return socket.open(url, token, std::move(handlers));
        }
        bool send(const std::string& bytes) override {
            livekit::SignalRequest request;
            if (request.ParseFromString(bytes) && request.has_add_track()) {
                ++publications;
                return true;
            }
            return socket.send(bytes);
        }
        void close() override { socket.close(); }

        ObservedSocket socket;
        std::atomic<unsigned> publications{0};
    };

    struct EncoderLifecycle {
        std::atomic<size_t> encoding{0};
        std::atomic<size_t> encode_calls{0};
        std::atomic<size_t> releases{0};
        std::mutex mutex;
        std::map<std::pair<int, int>, size_t> frames_by_size;

        size_t frames(int width, int height) {
            std::scoped_lock lock(mutex);
            const auto found = frames_by_size.find({width, height});
            return found == frames_by_size.end() ? 0 : found->second;
        }

        std::set<std::pair<int, int>> sizes() {
            std::scoped_lock lock(mutex);
            std::set<std::pair<int, int>> result;
            for (const auto& [size, count] : frames_by_size)
                if (count)
                    result.insert(size);
            return result;
        }
    };

    struct EncoderLifecycles {
        EncoderLifecycle av1;
        EncoderLifecycle h264;
    };

    class ObservedEncoder final : public webrtc::VideoEncoder {
    public:
        ObservedEncoder(std::unique_ptr<webrtc::VideoEncoder> encoder, EncoderLifecycle& lifecycle)
            : encoder_(std::move(encoder))
            , lifecycle_(lifecycle) {}

        ~ObservedEncoder() override { Release(); }

        int InitEncode(const webrtc::VideoCodec* codec, const Settings& settings) override {
            const int result = encoder_->InitEncode(codec, settings);
            if (result == 0 && !initialized_) {
                initialized_ = true;
            }
            return result;
        }

        int32_t Release() override {
            const int32_t result = encoder_->Release();
            if (initialized_) {
                initialized_ = false;
                ++lifecycle_.releases;
            }
            if (encoded_) {
                encoded_ = false;
                --lifecycle_.encoding;
            }
            return result;
        }

        int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* callback) override {
            return encoder_->RegisterEncodeCompleteCallback(callback);
        }

        int32_t Encode(const webrtc::VideoFrame& frame, const std::vector<webrtc::VideoFrameType>* types) override {
            ++lifecycle_.encode_calls;
            {
                std::scoped_lock lock(lifecycle_.mutex);
                ++lifecycle_.frames_by_size[{frame.width(), frame.height()}];
            }
            if (!encoded_) {
                encoded_ = true;
                ++lifecycle_.encoding;
            }
            return encoder_->Encode(frame, types);
        }

        void SetRates(const RateControlParameters& rates) override { encoder_->SetRates(rates); }
        EncoderInfo GetEncoderInfo() const override { return encoder_->GetEncoderInfo(); }
        void SetFecControllerOverride(webrtc::FecControllerOverride* controller) override {
            encoder_->SetFecControllerOverride(controller);
        }
        void OnPacketLossRateUpdate(float loss) override { encoder_->OnPacketLossRateUpdate(loss); }
        void OnRttUpdate(int64_t rtt) override { encoder_->OnRttUpdate(rtt); }

    private:
        std::unique_ptr<webrtc::VideoEncoder> encoder_;
        EncoderLifecycle& lifecycle_;
        bool initialized_ = false;
        bool encoded_ = false;
    };

    class ObservedChildEncoderFactory final : public webrtc::VideoEncoderFactory {
    public:
        explicit ObservedChildEncoderFactory(EncoderLifecycles& lifecycles)
            : factory_(std::make_unique<webrtc::InternalEncoderFactory>())
            , lifecycles_(lifecycles) {}

        std::vector<webrtc::SdpVideoFormat> GetSupportedFormats() const override {
            return factory_->GetSupportedFormats();
        }
        std::vector<webrtc::SdpVideoFormat> GetImplementations() const override {
            return factory_->GetImplementations();
        }
        CodecSupport QueryCodecSupport(const webrtc::SdpVideoFormat& format,
                                       std::optional<std::string> scalability,
                                       std::optional<webrtc::Resolution> resolution) const override {
            return factory_->QueryCodecSupport(format, std::move(scalability), resolution);
        }
        std::unique_ptr<webrtc::VideoEncoder> Create(const webrtc::Environment& environment,
                                                     const webrtc::SdpVideoFormat& format) override {
            auto encoder = factory_->Create(environment, format);
            if (!encoder || (format.name != "AV1" && format.name != "H264"))
                return encoder;
            auto& lifecycle = format.name == "AV1" ? lifecycles_.av1 : lifecycles_.h264;
            return std::make_unique<ObservedEncoder>(std::move(encoder), lifecycle);
        }

    private:
        std::unique_ptr<webrtc::VideoEncoderFactory> factory_;
        EncoderLifecycles& lifecycles_;
    };

    class ObservedEncoderFactory final : public webrtc::VideoEncoderFactory {
    public:
        explicit ObservedEncoderFactory(EncoderLifecycles& lifecycles)
            : children_(lifecycles) {}

        std::vector<webrtc::SdpVideoFormat> GetSupportedFormats() const override {
            return children_.GetSupportedFormats();
        }
        std::vector<webrtc::SdpVideoFormat> GetImplementations() const override {
            return children_.GetImplementations();
        }
        CodecSupport QueryCodecSupport(const webrtc::SdpVideoFormat& format,
                                       std::optional<std::string> scalability,
                                       std::optional<webrtc::Resolution> resolution) const override {
            return children_.QueryCodecSupport(format, std::move(scalability), resolution);
        }
        std::unique_ptr<webrtc::VideoEncoder> Create(const webrtc::Environment& environment,
                                                     const webrtc::SdpVideoFormat& format) override {
            if (!format.IsCodecInList(GetSupportedFormats()))
                return nullptr;
            // Match the builtin factory's adapter, observing its actual child
            // encoders rather than the original unscaled adapter input.
            return std::make_unique<webrtc::SimulcastEncoderAdapter>(environment, &children_, nullptr, format);
        }

    private:
        ObservedChildEncoderFactory children_;
    };

    class ObservedPublisherSocket final : public SignalingSocket {
    public:
        ObservedPublisherSocket() = default;

        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override {
            const auto receive = handlers.on_binary;
            {
                std::scoped_lock lock(mutex_);
                receive_ = receive;
            }
            handlers.on_binary = [this, receive](std::string bytes) {
                livekit::SignalResponse response;
                if (response.ParseFromString(bytes)) {
                    if (response.has_answer())
                        ++answers;
                    if (response.has_subscribed_quality_update()) {
                        std::scoped_lock lock(mutex_);
                        quality_update_ = bytes;
                    }
                }
                receive(std::move(bytes));
            };
            return socket_.open(url, token, std::move(handlers));
        }
        bool send(const std::string& bytes) override {
            livekit::SignalRequest request;
            if (request.ParseFromString(bytes) && request.has_offer()) {
                ++offers;
                std::scoped_lock lock(mutex_);
                offer_ = request.offer().sdp();
            }
            return socket_.send(bytes);
        }
        void close() override { socket_.close(); }

        bool repeat_quality_update() {
            std::function<void(std::string)> receive;
            std::string bytes;
            {
                std::scoped_lock lock(mutex_);
                receive = receive_;
                bytes = quality_update_;
            }
            if (!receive || bytes.empty())
                return false;
            receive(std::move(bytes));
            return true;
        }

        std::string quality_states() {
            std::scoped_lock lock(mutex_);
            livekit::SignalResponse response;
            if (!response.ParseFromString(quality_update_) || !response.has_subscribed_quality_update())
                return "no quality update received";
            std::string result;
            for (const auto& codec : response.subscribed_quality_update().subscribed_codecs()) {
                result += codec.codec() + ":";
                for (const auto& quality : codec.qualities())
                    result +=
                        std::to_string(static_cast<int>(quality.quality())) + "=" + (quality.enabled() ? "1," : "0,");
                result += "; ";
            }
            return result;
        }

        std::string offer_simulcast() {
            std::scoped_lock lock(mutex_);
            constexpr std::string_view prefix = "a=simulcast:send ";
            const auto start = offer_.find(prefix);
            if (start == std::string::npos)
                return {};
            const auto value = start + prefix.size();
            return offer_.substr(value, offer_.find_first_of("\r\n", value) - value);
        }

        std::atomic<size_t> offers{0};
        std::atomic<size_t> answers{0};

    private:
        std::mutex mutex_;
        std::function<void(std::string)> receive_;
        std::string quality_update_;
        std::string offer_;
        // Destroy the socket first so late worker callbacks cannot access the
        // mutex or strings above.
        TestSignalingSocket socket_;
    };

    LiveKitClient::Stats stats(LiveKitClient& client) {
        auto value = test_util::try_stats(client, 5s);
        if (!value) {
            ADD_FAILURE() << "stats timed out";
            return {};
        }
        return std::move(*value);
    }

    class LegacyAv1Socket final : public SignalingSocket {
    public:
        LegacyAv1Socket() = default;

        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override {
            return socket_.open(url, token, std::move(handlers));
        }

        bool send(const std::string& bytes) override {
            livekit::SignalRequest request;
            if (!request.ParseFromString(bytes) || !request.has_add_track() ||
                request.add_track().source() != livekit::SCREEN_SHARE || !request.add_track().sid().empty())
                return socket_.send(bytes);
            auto* codecs = request.mutable_add_track()->mutable_simulcast_codecs();
            for (int i = codecs->size() - 1; i >= 0; --i) {
                if (codecs->Get(i).codec() == "H264") {
                    codecs->DeleteSubrange(i, 1);
                    removed_backup = true;
                }
            }
            // Only the legacy AddTrack advertisement changes. Both native
            // PeerConnections and their SDP negotiation remain production code.
            return socket_.send(request.SerializeAsString());
        }

        void close() override { socket_.close(); }

        std::atomic<bool> removed_backup{false};

    private:
        TestSignalingSocket socket_;
    };

    std::map<std::string, uint32_t> encoded_screen_frames(const LiveKitClient::Stats& sample, std::string_view codec) {
        std::map<std::string, uint32_t> frames;
        for (const auto& stream : sample.publisher.outbound) {
            const auto binding = sample.published.find(stream.mid);
            const auto* video = stream.video();
            if (video && stream.codec == codec && binding != sample.published.end() &&
                binding->second == livekit::SCREEN_SHARE)
                frames.emplace(stream.mid + "/" + stream.rid + "/" + stream.id, video->frames_encoded);
        }
        return frames;
    }

    bool decoded_screen(const LiveKitClient::Stats& sample, const std::string& sid, std::string_view codec) {
        size_t screens = 0;
        bool decoded = false;
        for (const auto& [mid, track] : sample.received) {
            if (track.info.source() != livekit::SCREEN_SHARE)
                continue;
            ++screens;
            if (track.info.sid() != sid)
                return false;
            const auto* stream = sample.subscriber.find_inbound(mid);
            decoded = stream && stream->codec == codec && stream->video() && stream->video()->frames_decoded > 0;
        }
        return screens == 1 && decoded;
    }

    void verify_single_full_screen_encoding(bool wait_for_idle) {
        SCOPED_TRACE(wait_for_idle ? "first viewer after idle" : "first viewer during full-resolution startup");
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard sent, received;
        EncoderLifecycles lifecycles;
        auto publisher_config = test_util::livekit_runtime_config();
        publisher_config.create_video_encoder_factory = [&] {
            return std::make_unique<ObservedEncoderFactory>(lifecycles);
        };
        WebRtcRuntime publisher_runtime(std::move(publisher_config));
        WebRtcRuntime receiver_runtime(test_util::livekit_runtime_config());
        auto publisher_socket = std::make_shared<ObservedPublisherSocket>();
        LiveKitClient publisher(publisher_runtime, publisher_socket, sent.callbacks());
        LiveKitClient receiver(receiver_runtime, std::make_shared<TestSignalingSocket>(), received.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        receiver.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && received.counts().joins; }))
            << sent.errors() << received.errors() << server.log();

        constexpr int width = 3840, height = 2160;
        ScreenCapture capture(publisher_runtime, {}, 5);
        publisher.publish_screen(capture, VideoCodec::Av1);
        std::jthread frames([&](std::stop_token stop) {
            const auto frame = test_util::make_bgra_frame(width, height, 70, 0);
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto now = std::chrono::steady_clock::now();
                (void) capture.submit_bgra_frame(
                    frame,
                    width,
                    height,
                    width * 4,
                    std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count());
                std::this_thread::sleep_until(start + (i + 1) * 200ms);
            }
        });
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return !sent.sid(livekit::SCREEN_SHARE).empty() && publisher_socket->answers > 0 &&
                       lifecycles.av1.frames(width, height) >= 2;
            },
            8s))
            << "The single full-resolution encoder must send real RTP after the publisher answer\n"
            << sent.errors() << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        EXPECT_TRUE(publisher_socket->offer_simulcast().empty());
        EXPECT_EQ(lifecycles.av1.encoding.load(), 1);
        EXPECT_EQ(lifecycles.av1.frames(1920, 1080), 0U);
        EXPECT_EQ(lifecycles.av1.frames(2560, 1440), 0U);
        EXPECT_EQ(lifecycles.av1.sizes(), (std::set<std::pair<int, int>>{{width, height}}));
        EXPECT_EQ(encoded_screen_frames(stats(publisher), "video/AV1").size(), 1U);
        EXPECT_EQ(lifecycles.h264.encode_calls.load(), 0U);

        if (wait_for_idle) {
            ASSERT_TRUE(test_util::wait_until([&] { return lifecycles.av1.encoding == 0; }, 20s))
                << "With no viewers the SFU must disable the single full-resolution encoder\n"
                << publisher_socket->quality_states() << "\n"
                << sent.errors() << server.log();
            EXPECT_EQ(lifecycles.av1.frames(1920, 1080), 0U);
            EXPECT_EQ(lifecycles.av1.frames(2560, 1440), 0U);
            EXPECT_GT(lifecycles.av1.releases.load(), 0U);
            const auto calls = lifecycles.av1.encode_calls.load();
            const auto idle_at = std::chrono::steady_clock::now();
            ASSERT_TRUE(test_util::wait_until([&] { return std::chrono::steady_clock::now() - idle_at >= 750ms; }, 2s));
            EXPECT_EQ(lifecycles.av1.encode_calls.load(), calls);
        }

        livekit::UpdateTrackSettings setting;
        setting.add_track_sids(sid);
        setting.set_quality(livekit::HIGH);
        setting.set_width(1920);
        setting.set_height(1080);
        setting.set_priority(1);
        const auto watch_at = std::chrono::steady_clock::now();
        receiver.watch("alice", true);
        receiver.update_track_settings(setting);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return received.size(livekit::SCREEN_SHARE, width, height) &&
                       received.frame_count(livekit::SCREEN_SHARE) >= 3;
            },
            8s))
            << "An FHD viewport must receive real 4K frames without waiting for the initial ten-second dynacast timer\n"
            << publisher_socket->quality_states() << "\n"
            << sent.errors() << received.errors() << server.log();
        EXPECT_LT(std::chrono::steady_clock::now() - watch_at, 8s);
        EXPECT_GT(lifecycles.av1.frames(width, height), 0U);
        EXPECT_TRUE(decoded_screen(stats(receiver), sid, "video/AV1"));
        const auto full_resolution_frames = received.frame_count(livekit::SCREEN_SHARE);
        setting.set_width(width);
        setting.set_height(height);
        receiver.update_track_settings(setting);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return received.size(livekit::SCREEN_SHARE, width, height) &&
                       received.frame_count(livekit::SCREEN_SHARE) >= full_resolution_frames + 3;
            },
            8s))
            << "A viewport change must retain the same full-resolution stream\n"
            << sent.errors() << received.errors() << server.log();
        EXPECT_EQ(lifecycles.av1.encoding.load(), 1);
        EXPECT_EQ(lifecycles.av1.frames(1920, 1080), 0U);
        EXPECT_EQ(lifecycles.av1.frames(2560, 1440), 0U);
        EXPECT_EQ(lifecycles.av1.sizes(), (std::set<std::pair<int, int>>{{width, height}}));
        EXPECT_EQ(encoded_screen_frames(stats(publisher), "video/AV1").size(), 1U);
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(received.errors().empty()) << received.errors();
        frames.request_stop();
        frames.join();
        publisher.disconnect();
        receiver.disconnect();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !publisher_runtime.sessions_open() && !receiver_runtime.sessions_open(); }));
    }

#if defined(__linux__) && !defined(__ANDROID__)
    // Signaling uses TestSignalingSocket directly. Only ICE-TCP can reach this listener.
    class IceConnectRelay {
    public:
        std::atomic<size_t> uploaded{0};
        std::atomic<size_t> downloaded{0};

        ~IceConnectRelay() {
            if (acceptor_.joinable()) {
                acceptor_.request_stop();
                acceptor_.join();
            }
            if (listener_ >= 0)
                ::close(listener_);
        }

        uint16_t start() {
            listener_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            socklen_t size = sizeof(address);
            if (listener_ < 0 || ::bind(listener_, reinterpret_cast<sockaddr*>(&address), size) ||
                ::getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &size) || ::listen(listener_, 8))
                return 0;
            acceptor_ = std::jthread([this](std::stop_token stop) {
                std::vector<std::jthread> tunnels;
                pollfd listener{listener_, POLLIN, 0};
                while (!stop.stop_requested()) {
                    if (::poll(&listener, 1, 50) <= 0)
                        continue;
                    const int client = ::accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC);
                    if (client < 0)
                        continue;
                    tunnels.emplace_back([this, client](std::stop_token done) {
                        const int server = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
                        if (server >= 0) {
                            relay(client, server, done);
                            ::close(server);
                        }
                        ::close(client);
                    });
                }
            });
            return ntohs(address.sin_port);
        }

    private:
        static bool write_all(int fd, std::string_view data) {
            while (!data.empty()) {
                const auto n = ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
                if (n <= 0)
                    return false;
                data.remove_prefix(static_cast<size_t>(n));
            }
            return true;
        }

        void relay(int client, int server, std::stop_token stop) {
            const timeval timeout{2, 0};
            for (const int fd : {client, server}) {
                ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
                ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
            }
            std::string request;
            while (!request.ends_with("\r\n\r\n")) {
                char byte;
                if (stop.stop_requested() || request.size() >= 4096 || ::recv(client, &byte, 1, 0) != 1)
                    return;
                request += byte;
            }
            constexpr std::string_view prefix = "CONNECT 127.0.0.1:";
            if (!request.starts_with(prefix))
                return;
            uint16_t port = 0;
            const auto [end, error] =
                std::from_chars(request.data() + prefix.size(), request.data() + request.size(), port);
            if (error != std::errc{} || port < 1024 || !std::string_view(end).starts_with(" HTTP/1.1\r\n"))
                return;
            sockaddr_in target{};
            target.sin_family = AF_INET;
            target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            target.sin_port = htons(port);
            if (::connect(server, reinterpret_cast<sockaddr*>(&target), sizeof(target)) ||
                !write_all(client, "HTTP/1.1 200 Connection established\r\n\r\n"))
                return;

            pollfd pair[] = {{client, POLLIN, 0}, {server, POLLIN, 0}};
            std::array<char, 8192> data;
            while (!stop.stop_requested()) {
                if (::poll(pair, 2, 50) <= 0)
                    continue;
                for (int i = 0; i < 2; ++i) {
                    if (!pair[i].revents)
                        continue;
                    const auto n = ::recv(pair[i].fd, data.data(), data.size(), 0);
                    if (n <= 0 || !write_all(pair[1 - i].fd, {data.data(), static_cast<size_t>(n)}))
                        return;
                    (i == 0 ? uploaded : downloaded) += static_cast<size_t>(n);
                }
            }
        }

        int listener_ = -1;
        std::jthread acceptor_;
    };

    TEST(LiveKitIntegration, HttpConnectCarriesIceAndMicrophoneAudio) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        IceConnectRelay relay;
        const auto port = relay.start();
        ASSERT_NE(port, 0);
        const CallProxy proxy{.type = CallProxy::Type::Http,
                              .host = "127.0.0.1",
                              .port = port,
                              .username = {},
                              .password = {}};

        Heard sent, received;
        std::atomic<bool> ready{false};
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config()),
            receiver_runtime(test_util::livekit_runtime_config());
        auto callbacks = received.callbacks();
        callbacks.on_ready = [&] { ready = true; };
        LiveKitClient receiver(receiver_runtime,
                               std::make_shared<TestSignalingSocket>(),
                               std::move(callbacks),
                               LiveKitClient::Mode::Call,
                               proxy);
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        receiver.connect(server.url(), server.token("listener"));
        ASSERT_TRUE(test_util::wait_until([&] { return ready.load(); }, 15s)) << received.errors() << server.log();
        ASSERT_GT(relay.uploaded.load(), 0u);
        const auto before = relay.downloaded.load();
        publisher.connect(server.url(), server.token("speaker"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins == 1; })) << sent.errors();
        publisher.set_audio_processing({false, NoiseSuppression::Off, false});
        publisher.publish_microphone();
        test_util::PacedFeed tones(10ms, [&](size_t i) {
            (void) publisher_runtime.submit_recorded_audio_10ms(test_util::make_tone_frame(440, i));
        });
        ASSERT_TRUE(received.audio.wait_for_frames(75, 15s)) << sent.errors() << received.errors() << server.log();
        EXPECT_NEAR(received.audio.total().estimated_frequency_hz(), 440, 35);
        EXPECT_GT(relay.downloaded.load(), before + 1024);
    }
#endif

    TEST(LiveKitIntegration, SubscriberReadinessNeedsNeitherRemoteSpeechNorAPublisherConnection) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        for (const bool publish : {false, true}) {
            SCOPED_TRACE(publish);
            WebRtcRuntime runtime(test_util::livekit_runtime_config());
            auto socket = std::make_shared<UnacknowledgedPublisherSocket>();
            socket->socket.hold_descriptions(true);
            Heard heard;
            std::atomic<unsigned> ready{0};
            auto callbacks = heard.callbacks();
            callbacks.on_ready = [&] { ++ready; };
            LiveKitClient client(runtime, socket, std::move(callbacks));
            if (publish)
                client.publish_microphone();
            client.connect(server.url(), server.token(publish ? "publisher" : "listener"));
            ASSERT_TRUE(test_util::wait_until([&] {
                return heard.counts().joins == 1 && socket->socket.held_descriptions() > 0 &&
                       (!publish || socket->publications > 0);
            })) << heard.errors()
                << server.log();
            EXPECT_EQ(ready.load(), 0u);
            socket->socket.hold_descriptions(false);
            ASSERT_TRUE(test_util::wait_until([&] { return ready == 1; }, 10s)) << heard.errors() << server.log();
            EXPECT_EQ(heard.counts().published, 0u);
            EXPECT_EQ(heard.audio.total().frames, 0u);
            EXPECT_EQ(heard.counts().leaves, 0u);
            client.disconnect();
        }
    }

    TEST(LiveKitIntegration, SingleFullResolutionScreenReachesAnEarlyFhdViewerWithoutExtraEncoders) {
        verify_single_full_screen_encoding(false);
    }

    TEST(LiveKitIntegration, SingleFullResolutionScreenStopsWithoutViewersAndResumesForAnFhdViewport) {
        verify_single_full_screen_encoding(true);
    }

    class PreviewSocket final : public SignalingSocket {
    public:
        PreviewSocket() = default;
        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override {
            ++opens;
            return socket_.open(url, token, std::move(handlers));
        }
        bool send(const std::string& bytes) override {
            livekit::SignalRequest request;
            if (request.ParseFromString(bytes) &&
                (request.has_add_track() || request.has_subscription() || request.has_update_metadata()))
                ++media_requests;
            return socket_.send(bytes);
        }
        void close() override { socket_.close(); }
        std::atomic<unsigned> media_requests{0};
        std::atomic<unsigned> opens{0};

    private:
        TestSignalingSocket socket_;
    };

    void verify_preview_video(PublicationProfile profile) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        WebRtcRuntime source_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime viewer_runtime(test_util::livekit_runtime_config());
        Heard source, viewer;
        auto viewer_callbacks = viewer.callbacks();
        std::atomic<unsigned> jpeg_frames{0};
        viewer_callbacks.on_preview_frame = [&](const auto&, const auto&, const auto&) { ++jpeg_frames; };
        auto socket = std::make_shared<ObservedPublisherSocket>();
        LiveKitClient publisher(source_runtime, socket, source.callbacks(), LiveKitClient::Mode::PreviewOnly);
        LiveKitClient receiver(viewer_runtime,
                               std::make_shared<TestSignalingSocket>(),
                               std::move(viewer_callbacks),
                               LiveKitClient::Mode::PreviewOnly);
        publisher.set_auxiliary_mode();
        receiver.set_auxiliary_mode();
        publisher.connect(server.url(), server.token("42", "preview-video"));
        receiver.watch_video("42", true);
        receiver.connect(server.url(),
                         server.token("preview:PA_source:0123456789abcdef0123456789abcdef", "preview-video"));
        ASSERT_TRUE(test_util::wait_until([&] { return source.counts().joins && viewer.counts().joins; }, 10s))
            << source.errors() << viewer.errors() << server.log();
        const bool screen = profile == PublicationProfile::ScreenPreview;
        CameraCapture camera(
            {
                .ready = [] { return true; },
            },
            screen ? kRemotePreviewMaxWidth * kRemotePreviewMaxHeight : kActivityVideoMaxPixels,
            screen ? kRemotePreviewMaxFps : kActivityVideoMaxFps);
        camera.request_start();
        ASSERT_TRUE(test_util::wait_until([&] { return camera.active(); }, 3s));
        publisher.publish_camera(camera, profile);
        if (screen) {
            test_util::CameraFeed frames([&](const auto& frame) { (void) camera.submit_frame(frame); },
                                         70,
                                         960,
                                         540,
                                         15);
            ASSERT_TRUE(test_util::wait_until([&] { return viewer.size(livekit::CAMERA, 960, 540); }, 10s))
                << source.errors() << viewer.errors() << server.log();
            const auto before = viewer.frame_count(livekit::CAMERA);
            ASSERT_TRUE(test_util::wait_until([&] { return viewer.frame_count(livekit::CAMERA) >= before + 24; }, 2s))
                << source.errors() << viewer.errors();
            EXPECT_TRUE(socket->offer_simulcast().empty());
            const auto sent = stats(publisher);
            ASSERT_EQ(sent.publisher.outbound.size(), 1u);
            const auto& stream = sent.publisher.outbound.front();
            EXPECT_EQ(stream.codec, "video/VP8");
            EXPECT_TRUE(stream.rid.empty());
            EXPECT_EQ(stream.max_bitrate_bps, kRemotePreviewMaxBitrateBps);
        } else {
            {
                test_util::CameraFeed frames([&](const auto& frame) { (void) camera.submit_frame(frame); },
                                             70,
                                             1920,
                                             1080);
                ASSERT_TRUE(test_util::wait_until([&] { return viewer.size(livekit::CAMERA, 1920, 1080); }, 20s))
                    << source.errors() << viewer.errors() << server.log();
            }
            test_util::CameraFeed frames([&](const auto& frame) { (void) camera.submit_frame(frame); },
                                         70,
                                         320,
                                         180,
                                         60);
            ASSERT_TRUE(test_util::wait_until([&] { return viewer.size(livekit::CAMERA, 320, 180); }, 10s));
            const auto before = viewer.frame_count(livekit::CAMERA);
            ASSERT_TRUE(test_util::wait_until([&] { return viewer.frame_count(livekit::CAMERA) >= before + 80; }, 2s))
                << "Activity preview remains capped below source cadence" << source.errors() << viewer.errors();
        }
        EXPECT_EQ(jpeg_frames, 0U);
        EXPECT_FALSE(source_runtime.sessions_open());
        EXPECT_FALSE(viewer_runtime.sessions_open());
    }

    TEST(LiveKitIntegration, PreviewVideoPublishesVp8InItsOwnRoom) {
        verify_preview_video(PublicationProfile::Standard);
    }

    TEST(LiveKitIntegration, ScreenPreviewSendsOneCappedVp8Stream) {
        verify_preview_video(PublicationProfile::ScreenPreview);
    }

    TEST(LiveKitIntegration, DetachedScreenSnapshotsReachOnlyWaitingDataOnlyViewers) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        WebRtcRuntime source_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime viewer_runtime(test_util::livekit_runtime_config());
        Heard source, regular, first, second;
        std::atomic<bool> demand{false};
        std::atomic<unsigned> requests{0};
        auto callbacks = source.callbacks();
        callbacks.on_preview_demand = [&](bool enabled) { demand = enabled; };
        callbacks.on_preview_snapshot_requested = [&] { ++requests; };
        LiveKitClient publisher(source_runtime, std::make_shared<TestSignalingSocket>(), std::move(callbacks));
        publisher.connect(server.url(), server.token("42"));
        ASSERT_TRUE(test_util::wait_until([&] { return source.counts().joins; })) << source.errors();
        ScreenCapture capture(source_runtime, {});
        publisher.publish_screen(capture, VideoCodec::Av1);
        test_util::PacedFeed frames(50ms, [&](size_t i) {
            const auto frame = test_util::make_bgra_frame(320, 180, 70, i);
            (void) capture.submit_bgra_frame(frame, 320, 180, 320 * 4, (i + 1) * 50'000);
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !source.sid(livekit::SCREEN_SHARE).empty(); }))
            << source.errors() << server.log();
        std::string source_sid;
        {
            std::scoped_lock lock(source.mutex);
            source_sid = source.joins.front().participant().sid();
        }
        const auto viewer = [&](Heard& heard, const std::string& token) {
            auto client = std::make_unique<LiveKitClient>(viewer_runtime,
                                                          std::make_shared<TestSignalingSocket>(),
                                                          heard.callbacks(),
                                                          LiveKitClient::Mode::PreviewOnly);
            client->connect(server.url(), token);
            if (test_util::wait_until([&] { return heard.counts().joins; }))
                client->preview("42", true);
            return client;
        };
        const auto detached = [&](Heard& heard, char nonce) {
            const auto identity = "preview:" + source_sid + ":" + std::string(32, nonce);
            return viewer(
                heard,
                test_util::livekit_token(server.credentials(), "p2b", identity, test_util::LiveKitRole::Preview, 60s));
        };
        auto member = viewer(regular, server.token("member"));
        ASSERT_TRUE(test_util::wait_until([&] { return demand.load(); })) << regular.errors() << server.log();
        EXPECT_EQ(requests.load(), 0U);
        auto one = detached(first, 'a');
        ASSERT_TRUE(test_util::wait_until([&] { return requests.load() == 1; })) << first.errors() << server.log();
        const std::string snapshot(kRemotePreviewChunkBytes + 1, 'a');
        publisher.submit_preview_snapshot(snapshot);
        publisher.submit_preview_snapshot("duplicate");
        ASSERT_TRUE(test_util::wait_until([&] { return first.counts().previews; })) << first.errors();
        const auto started = std::chrono::steady_clock::now();
        auto two = detached(second, 'b');
        ASSERT_TRUE(test_util::wait_until([&] { return requests.load() == 2; })) << second.errors() << server.log();
        const auto pixels = test_util::make_bgra_frame(384, 216, 70, 1);
        const auto jpeg =
            test_util::encode_test_jpeg({.data = pixels.data(), .stride = 384 * 4, .width = 384, .height = 216});
        publisher.submit_preview_snapshot(jpeg);
        ASSERT_TRUE(test_util::wait_until([&] { return second.counts().previews; })) << second.errors();
        {
            std::scoped_lock lock(second.mutex);
            ASSERT_TRUE(decode_preview_jpeg(second.previews.front().jpeg));
        }
        const auto elapsed = std::chrono::steady_clock::now() - started;
        RecordProperty("preview_first_frame_ms",
                       std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
        EXPECT_LT(elapsed, 3s);

        // A normal preview is an ordered barrier on the same reliable data channel.
        publisher.submit_preview("stream");
        ASSERT_TRUE(test_util::wait_until([&] {
            return regular.counts().previews >= 1 && first.counts().previews >= 2 && second.counts().previews >= 2;
        })) << server.log();
        std::scoped_lock lock(regular.mutex, first.mutex, second.mutex);
        ASSERT_EQ(regular.previews.size(), 1U);
        EXPECT_EQ(regular.previews.front().jpeg, "stream");
        ASSERT_EQ(first.previews.size(), 2U);
        EXPECT_EQ(first.previews.front().jpeg, snapshot);
        EXPECT_EQ(first.previews.front().participant_sid, source_sid);
        EXPECT_EQ(first.previews.back().jpeg, "stream");
        ASSERT_EQ(second.previews.size(), 2U);
        EXPECT_EQ(second.previews.front().jpeg, jpeg);
        EXPECT_EQ(second.previews.back().jpeg, "stream");
    }

    TEST(LiveKitIntegration, ScreenWatchPresenceTracksEachViewer) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard alice_heard, bob_heard, carol_heard;
        driscord::ParticipantRoster roster;
        std::mutex mutex;
        auto callbacks = alice_heard.callbacks();
        std::atomic<bool> preview_demand{false};
        std::atomic<bool> activity_demand{false};
        std::atomic<unsigned> activity_frames{0};
        callbacks.on_preview_demand = [&](bool enabled) { preview_demand = enabled; };
        callbacks.on_activity_preview_demand = [&](const auto& activity, bool enabled) {
            EXPECT_EQ(activity, "activity_a");
            activity_demand = enabled;
        };
        auto bob_callbacks = bob_heard.callbacks();
        bob_callbacks.on_activity_preview_frame =
            [&](const auto& identity, const auto&, const auto& activity, const auto& jpeg) {
                EXPECT_EQ(identity, "alice");
                EXPECT_EQ(activity, "activity_a");
                EXPECT_EQ(jpeg, "activity jpeg");
                ++activity_frames;
            };
        callbacks.on_joined = [&, observe = callbacks.on_joined](const livekit::JoinResponse& join) {
            observe(join);
            std::scoped_lock lock(mutex);
            roster.reset(join);
        };
        callbacks.on_participants = [&, observe = callbacks.on_participants](const livekit::ParticipantUpdate& update) {
            observe(update);
            std::scoped_lock lock(mutex);
            for (const auto& participant : update.participants()) roster.update(participant);
        };
        WebRtcRuntime alice_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime bob_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime carol_runtime(test_util::livekit_runtime_config());
        LiveKitClient alice(alice_runtime, std::make_shared<TestSignalingSocket>(), callbacks);
        LiveKitClient bob(bob_runtime, std::make_shared<TestSignalingSocket>(), bob_callbacks);
        LiveKitClient carol(carol_runtime, std::make_shared<TestSignalingSocket>(), carol_heard.callbacks());
        alice.connect(server.url(), server.token("alice"));
        alice.set_activity_preview_sources({"activity_a"});
        bob.connect(server.url(), server.token("bob"));
        carol.connect(server.url(), server.token("carol"));
        ASSERT_TRUE(test_util::wait_until([&] {
            return alice_heard.counts().joins && bob_heard.counts().joins && carol_heard.counts().joins;
        })) << alice_heard.errors()
            << bob_heard.errors() << carol_heard.errors() << server.log();
        ScreenCapture capture(alice_runtime, {});
        alice.publish_screen(capture, VideoCodec::Av1);
        std::jthread frames([&](std::stop_token stop) {
            auto next_frame = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(1280, 720, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, 1280, 720, 1280 * 4, us);
                if (activity_demand)
                    alice.submit_activity_preview("activity_a", "activity jpeg");
                if (preview_demand) {
                    const auto small =
                        test_util::make_bgra_frame(kRemotePreviewMaxWidth, kRemotePreviewMaxHeight, 70, i);
                    alice.submit_preview(test_util::encode_test_jpeg({.data = small.data(),
                                                                      .stride = kRemotePreviewMaxWidth * 4,
                                                                      .width = kRemotePreviewMaxWidth,
                                                                      .height = kRemotePreviewMaxHeight,
                                                                      .keep_alive = {}}));
                }
                next_frame += std::chrono::microseconds(1000000 / kRemotePreviewMaxFps);
                std::this_thread::sleep_until(next_frame);
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !alice_heard.sid(livekit::SCREEN_SHARE).empty(); }))
            << alice_heard.errors() << server.log();
        const auto viewers = [&] {
            std::scoped_lock lock(mutex);
            return roster.screen_viewers("alice");
        };
        bob.preview("alice", true);
        bob.activity_preview("alice", "activity_a", true);
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.counts().previews >= 5; }))
            << bob_heard.errors() << server.log();
        ASSERT_TRUE(test_util::wait_until([&] { return activity_frames >= 8; }))
            << "Screen and activity from one participant must progress their ACK windows independently" << server.log();
        EXPECT_EQ(bob_heard.frame_count(livekit::SCREEN_SHARE), 0U);
        const auto preview_frames_before = bob_heard.counts().previews;
        const auto preview_window_started = std::chrono::steady_clock::now();
        ASSERT_TRUE(
            test_util::wait_until([&] { return std::chrono::steady_clock::now() - preview_window_started >= 3s; }, 5s));
        const auto preview_frames_delivered = bob_heard.counts().previews - preview_frames_before;
        EXPECT_GE(preview_frames_delivered, 36U);
        EXPECT_LE(preview_frames_delivered, 47U);
        const auto preview_stats = stats(bob);
        for (const auto& [mid, track] : preview_stats.received) EXPECT_NE(track.info.source(), livekit::SCREEN_SHARE);
        {
            std::scoped_lock lock(bob_heard.mutex);
            for (const auto& preview : bob_heard.previews) {
                EXPECT_EQ(preview.identity, "alice");
                EXPECT_LE(preview.jpeg.size(), static_cast<size_t>(kRemotePreviewJpegMaxBytes));
                const auto decoded = decode_preview_jpeg(preview.jpeg);
                ASSERT_TRUE(decoded);
                EXPECT_GT(decoded->width, 0);
                EXPECT_LE(decoded->width, kRemotePreviewMaxWidth);
                EXPECT_GT(decoded->height, 0);
                EXPECT_LE(decoded->height, kRemotePreviewMaxHeight);
                EXPECT_NEAR(static_cast<double>(decoded->width) / decoded->height,
                            static_cast<double>(kRemotePreviewMaxWidth) / kRemotePreviewMaxHeight,
                            0.02);
            }
        }
        EXPECT_TRUE(viewers().empty());
        bob.watch("alice", true);
        bob.preview("alice", false);
        const auto activity_before_screen_stop = activity_frames.load();
        ASSERT_TRUE(test_util::wait_until([&] { return activity_frames >= activity_before_screen_stop + 4; }));
        bob.activity_preview("alice", "activity_a", false);
        ASSERT_TRUE(test_util::wait_until([&] { return !activity_demand; }));
        ASSERT_TRUE(test_util::wait_until([&] { return viewers() == std::set<std::string>{"p:bob"}; })) << server.log();
        const auto watched_frames = bob_heard.frame_count(livekit::SCREEN_SHARE);
        ASSERT_TRUE(test_util::wait_until([&] {
            return bob_heard.frame_count(livekit::SCREEN_SHARE) >= watched_frames + 5;
        })) << bob_heard.errors()
            << server.log();
        EXPECT_EQ(viewers(), std::set<std::string>{"p:bob"});
        carol.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until([&] { return viewers() == std::set<std::string>{"p:bob", "p:carol"}; }))
            << server.log();
        bob.watch("alice", false);
        ASSERT_TRUE(test_util::wait_until([&] { return viewers() == std::set<std::string>{"p:carol"}; }))
            << server.log();
        carol.disconnect();
        ASSERT_TRUE(test_util::wait_until([&] { return viewers().empty(); })) << server.log();
    }

    TEST(LiveKitIntegration, H264ScreenShareIsDecodedBySubscriber) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard alice_heard, bob_heard;
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; })) {
            GTEST_SKIP() << "SDK built without H.264";
        }
        WebRtcRuntime alice_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime bob_runtime(test_util::livekit_runtime_config());
        LiveKitClient alice(alice_runtime, std::make_shared<TestSignalingSocket>(), alice_heard.callbacks());
        LiveKitClient bob(bob_runtime, std::make_shared<TestSignalingSocket>(), bob_heard.callbacks());
        alice.connect(server.url(), server.token("alice"));
        bob.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return alice_heard.counts().joins && bob_heard.counts().joins; }))
            << server.log();
        ScreenCapture capture(alice_runtime, {});
        alice.publish_screen(capture, VideoCodec::H264);
        std::jthread frames([&](std::stop_token stop) {
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(1280, 720, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, 1280, 720, 1280 * 4, us);
                std::this_thread::sleep_for(50ms);
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !alice_heard.sid(livekit::SCREEN_SHARE).empty(); }))
            << alice_heard.errors() << server.log();
        bob.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return bob_heard.size(livekit::SCREEN_SHARE, 1280, 720) &&
                       bob_heard.frame_count(livekit::SCREEN_SHARE) >= 30;
            },
            30s))
            << alice_heard.errors() << bob_heard.errors() << server.log();
        const auto sent = stats(alice);
        bool published_h264 = false;
        for (const auto& stream : sent.publisher.outbound)
            published_h264 = published_h264 || (stream.is_video() && stream.codec == "video/H264");
        EXPECT_TRUE(published_h264);
        const auto received = stats(bob);
        bool decoded_h264 = false;
        for (const auto& stream : received.subscriber.inbound)
            decoded_h264 = decoded_h264 || (stream.video() && stream.codec == "video/H264");
        EXPECT_TRUE(decoded_h264);
        EXPECT_TRUE(alice_heard.errors().empty()) << alice_heard.errors();
        EXPECT_TRUE(bob_heard.errors().empty()) << bob_heard.errors();
        alice.disconnect();
        bob.disconnect();
        ASSERT_TRUE(
            test_util::wait_until([&] { return !alice_runtime.sessions_open() && !bob_runtime.sessions_open(); }));
    }

    TEST(LiveKitIntegration, Av1ScreenServesBothCodecsOnOneTrackAndPausesTheUnusedBackup) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard sent, av1_heard, h264_heard;
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime av1_runtime(test_util::livekit_runtime_config());
        auto h264_config = test_util::livekit_runtime_config();
        h264_config.preferred_receive_codec = VideoCodec::H264;
        WebRtcRuntime h264_runtime(std::move(h264_config));
        auto publisher_socket = std::make_shared<ObservedSocket>();
        LiveKitClient publisher(publisher_runtime, publisher_socket, sent.callbacks());
        LiveKitClient av1_viewer(av1_runtime, std::make_shared<TestSignalingSocket>(), av1_heard.callbacks());
        LiveKitClient h264_viewer(h264_runtime, std::make_shared<TestSignalingSocket>(), h264_heard.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        av1_viewer.connect(server.url(), server.token("bob"));
        h264_viewer.connect(server.url(), server.token("carol"));
        ASSERT_TRUE(test_util::wait_until([&] {
            return sent.counts().joins && av1_heard.counts().joins && h264_heard.counts().joins;
        })) << server.log();
        constexpr int width = 1280, height = 720, fps = 15;
        const auto check_screen_budgets = [&](const LiveKitClient::Stats& sample, bool backup_active) {
            int total_bitrate = 0;
            size_t av1_streams = 0, h264_streams = 0;
            for (const auto& stream : sample.publisher.outbound) {
                const auto binding = sample.published.find(stream.mid);
                if (!stream.is_video() || binding == sample.published.end() || binding->second != livekit::SCREEN_SHARE)
                    continue;
                if (stream.codec == "video/AV1") {
                    ++av1_streams;
                    EXPECT_EQ(stream.max_bitrate_bps, max_screen_bitrate_bps(width, height, fps, VideoCodec::Av1));
                } else if (stream.codec == "video/H264") {
                    ++h264_streams;
                    if (backup_active)
                        EXPECT_EQ(stream.max_bitrate_bps, max_screen_bitrate_bps(width, height, fps, VideoCodec::H264));
                    else
                        EXPECT_FALSE(stream.max_bitrate_bps.has_value());
                }
                total_bitrate += stream.max_bitrate_bps.value_or(0);
            }
            EXPECT_EQ(av1_streams, 1U);
            if (backup_active)
                EXPECT_EQ(h264_streams, 1U);
            EXPECT_LE(total_bitrate,
                      backup_active ? stream_defaults::kMaxDualCodecScreenBitrateBps
                                    : stream_defaults::kMaxScreenBitrateBps);
        };
        ScreenCapture capture(publisher_runtime, {}, fps);
        publisher.publish_screen(capture, VideoCodec::Av1);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(width, height, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, width, height, width * 4, us);
                std::this_thread::sleep_until(start + (i + 1) * 66'667us);
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); })) << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        av1_viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return av1_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       decoded_screen(stats(av1_viewer), sid, "video/AV1");
            },
            30s))
            << sent.errors() << av1_heard.errors() << server.log();
        EXPECT_TRUE(encoded_screen_frames(stats(publisher), "video/H264").empty())
            << "The backup must be created only when a viewer requests H.264";
        const auto av1_before_backup = av1_heard.frame_count(livekit::SCREEN_SHARE);
        h264_viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return h264_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       av1_heard.frame_count(livekit::SCREEN_SHARE) >= av1_before_backup + 5 &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264") &&
                       decoded_screen(stats(av1_viewer), sid, "video/AV1");
            },
            30s))
            << sent.errors() << av1_heard.errors() << h264_heard.errors() << server.log();
        const auto both = stats(publisher);
        EXPECT_EQ(encoded_screen_frames(both, "video/AV1").size(), 1U);
        EXPECT_EQ(encoded_screen_frames(both, "video/H264").size(), 1U);
        check_screen_budgets(both, true);
        std::set<std::string> av1_mids, h264_mids;
        for (const auto& stream : both.publisher.outbound) {
            if (!stream.video() || !stream.video()->frames_encoded)
                continue;
            if (stream.codec == "video/AV1")
                av1_mids.insert(stream.mid);
            if (stream.codec == "video/H264")
                h264_mids.insert(stream.mid);
        }
        ASSERT_EQ(av1_mids.size(), 1U);
        ASSERT_EQ(h264_mids.size(), 1U);
        EXPECT_NE(*av1_mids.begin(), *h264_mids.begin());
        for (const auto& mid : {*av1_mids.begin(), *h264_mids.begin()}) {
            ASSERT_TRUE(both.published.contains(mid));
            EXPECT_EQ(both.published.at(mid), livekit::SCREEN_SHARE);
        }
        {
            std::scoped_lock lock(sent.mutex);
            std::set<std::string> published_sids;
            for (const auto& track : sent.published)
                if (track.source() == livekit::SCREEN_SHARE)
                    published_sids.insert(track.sid());
            EXPECT_EQ(published_sids, std::set<std::string>{sid});
        }
        livekit::UpdateTrackSettings setting;
        setting.add_track_sids(sid);
        setting.set_quality(livekit::HIGH);
        setting.set_priority(1);
        for (const auto requested_width : {640, 1280}) {
            SCOPED_TRACE(requested_width);
            const auto before = h264_heard.frame_count(livekit::SCREEN_SHARE);
            setting.set_width(requested_width);
            setting.set_height(requested_width * height / width);
            h264_viewer.update_track_settings(setting);
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    return h264_heard.size(livekit::SCREEN_SHARE, width, height) &&
                           h264_heard.frame_count(livekit::SCREEN_SHARE) >= before + 5 &&
                           av1_heard.size(livekit::SCREEN_SHARE, width, height);
                },
                30s))
                << sent.errors() << h264_heard.errors() << server.log();
        }
        const auto removed_before = h264_heard.counts().removed;
        h264_viewer.watch("alice", false);
        ASSERT_TRUE(test_util::wait_until([&] { return h264_heard.counts().removed > removed_before; }, 20s))
            << server.log();
        auto previous = stats(publisher);
        auto unchanged_since = std::chrono::steady_clock::now();
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                const auto current = stats(publisher);
                const auto backup_before = encoded_screen_frames(previous, "video/H264");
                const auto backup_now = encoded_screen_frames(current, "video/H264");
                if (backup_now.empty() || backup_now != backup_before)
                    unchanged_since = std::chrono::steady_clock::now();
                const bool primary_advances =
                    encoded_screen_frames(current, "video/AV1") != encoded_screen_frames(previous, "video/AV1");
                previous = current;
                return primary_advances && std::chrono::steady_clock::now() - unchanged_since >= 1500ms;
            },
            25s,
            250ms))
            << "H.264 encoding did not stop after the last H.264 viewer left\n"
            << server.log();
        check_screen_budgets(previous, false);
        const auto h264_returned_at = h264_heard.frame_count(livekit::SCREEN_SHARE);
        h264_viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return h264_heard.frame_count(livekit::SCREEN_SHARE) >= h264_returned_at + 5 &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264");
            },
            30s))
            << sent.errors() << h264_heard.errors() << server.log();
        check_screen_budgets(stats(publisher), true);
        const auto closed_before = sent.counts().closed;
        publisher_socket->close();
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().closed > closed_before; })) << server.log();
        publisher.resume();
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().resumed > 0; }, 20s))
            << sent.errors() << server.log();
        const auto h264_resumed_at = h264_heard.frame_count(livekit::SCREEN_SHARE);
        const auto av1_resumed_at = av1_heard.frame_count(livekit::SCREEN_SHARE);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return h264_heard.frame_count(livekit::SCREEN_SHARE) >= h264_resumed_at + 5 &&
                       av1_heard.frame_count(livekit::SCREEN_SHARE) >= av1_resumed_at + 5 &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264") &&
                       decoded_screen(stats(av1_viewer), sid, "video/AV1");
            },
            30s))
            << sent.errors() << server.log();
        check_screen_budgets(stats(publisher), true);
        h264_viewer.disconnect();
        LiveKitClient h264_rejoined(h264_runtime, std::make_shared<TestSignalingSocket>(), h264_heard.callbacks());
        h264_rejoined.watch("alice", true);
        h264_rejoined.connect(server.url(), server.token("carol"));
        ASSERT_TRUE(test_util::wait_until([&] { return h264_heard.counts().joins == 2; }, 20s))
            << h264_heard.errors() << server.log();
        const auto rejoined_at = h264_heard.frame_count(livekit::SCREEN_SHARE);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return h264_heard.frame_count(livekit::SCREEN_SHARE) >= rejoined_at + 5 &&
                       decoded_screen(stats(h264_rejoined), sid, "video/H264");
            },
            30s))
            << sent.errors() << h264_heard.errors() << server.log();
        check_screen_budgets(stats(publisher), true);
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(av1_heard.errors().empty()) << av1_heard.errors();
        EXPECT_TRUE(h264_heard.errors().empty()) << h264_heard.errors();
        frames.request_stop();
        frames.join();
        publisher.disconnect();
        av1_viewer.disconnect();
        h264_rejoined.disconnect();
        ASSERT_TRUE(test_util::wait_until([&] {
            return !publisher_runtime.sessions_open() && !av1_runtime.sessions_open() && !h264_runtime.sessions_open();
        }));
    }

    TEST(LiveKitIntegration, DisabledScreenCodecsReleaseTheirEncodersAndResumeWithoutRenegotiating) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard sent, av1_heard, h264_heard;
        EncoderLifecycles lifecycles;
        auto publisher_config = test_util::livekit_runtime_config();
        publisher_config.create_video_encoder_factory = [&] {
            return std::make_unique<ObservedEncoderFactory>(lifecycles);
        };
        WebRtcRuntime publisher_runtime(std::move(publisher_config));
        WebRtcRuntime av1_runtime(test_util::livekit_runtime_config());
        auto h264_config = test_util::livekit_runtime_config();
        h264_config.preferred_receive_codec = VideoCodec::H264;
        WebRtcRuntime h264_runtime(std::move(h264_config));
        auto publisher_socket = std::make_shared<ObservedPublisherSocket>();
        LiveKitClient publisher(publisher_runtime, publisher_socket, sent.callbacks());
        LiveKitClient av1_viewer(av1_runtime, std::make_shared<TestSignalingSocket>(), av1_heard.callbacks());
        LiveKitClient h264_viewer(h264_runtime, std::make_shared<TestSignalingSocket>(), h264_heard.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        av1_viewer.connect(server.url(), server.token("bob"));
        h264_viewer.connect(server.url(), server.token("carol"));
        ASSERT_TRUE(test_util::wait_until([&] {
            return sent.counts().joins && av1_heard.counts().joins && h264_heard.counts().joins;
        })) << server.log();
        constexpr int width = 1280, height = 720;
        ScreenCapture capture(publisher_runtime, {}, 15);
        publisher.publish_screen(capture, VideoCodec::Av1);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(width, height, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, width, height, width * 4, us);
                std::this_thread::sleep_until(start + (i + 1) * 66'667us);
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); })) << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        av1_viewer.watch("alice", true);
        h264_viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return av1_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       h264_heard.frame_count(livekit::SCREEN_SHARE) >= 5 && lifecycles.av1.encoding > 0 &&
                       lifecycles.h264.encoding > 0 && decoded_screen(stats(av1_viewer), sid, "video/AV1") &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264");
            },
            30s))
            << sent.errors() << av1_heard.errors() << h264_heard.errors() << server.log();

        const auto before = stats(publisher);
        const auto offers_before = publisher_socket->offers.load();
        const auto av1_streams = encoded_screen_frames(before, "video/AV1");
        const auto h264_streams = encoded_screen_frames(before, "video/H264");
        ASSERT_FALSE(av1_streams.empty());
        ASSERT_FALSE(h264_streams.empty());
        const auto av1_releases = lifecycles.av1.releases.load();
        const auto h264_releases = lifecycles.h264.releases.load();
        const auto av1_removed = av1_heard.counts().removed;
        const auto h264_removed = h264_heard.counts().removed;
        livekit::UpdateTrackSettings setting;
        setting.add_track_sids(sid);
        setting.set_width(width);
        setting.set_height(height);
        setting.set_priority(1);
        setting.set_disabled(true);
        h264_viewer.update_track_settings(setting);
        av1_viewer.update_track_settings(setting);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return lifecycles.av1.encoding == 0 && lifecycles.h264.encoding == 0 &&
                       lifecycles.av1.releases > av1_releases && lifecycles.h264.releases > h264_releases;
            },
            20s))
            << "Every entirely disabled codec must release its initialized encoders\n"
            << "Latest server quality: " << publisher_socket->quality_states() << "\n"
            << sent.errors() << server.log();
        const auto hidden = stats(publisher);
        const auto stopped_av1 = encoded_screen_frames(hidden, "video/AV1");
        const auto stopped = encoded_screen_frames(hidden, "video/H264");
        ASSERT_EQ(stopped_av1.size(), av1_streams.size());
        ASSERT_EQ(stopped.size(), h264_streams.size());
        const auto av1_releases_while_hidden = lifecycles.av1.releases.load();
        const auto av1_calls_while_hidden = lifecycles.av1.encode_calls.load();
        const auto releases_while_hidden = lifecycles.h264.releases.load();
        const auto calls_while_hidden = lifecycles.h264.encode_calls.load();
        auto stable_since = std::chrono::steady_clock::now();
        ASSERT_TRUE(
            test_util::wait_until([&] { return std::chrono::steady_clock::now() - stable_since >= 1500ms; }, 3s));
        const auto still_hidden = stats(publisher);
        EXPECT_EQ(encoded_screen_frames(still_hidden, "video/AV1"), stopped_av1);
        EXPECT_EQ(encoded_screen_frames(still_hidden, "video/H264"), stopped);
        EXPECT_EQ(lifecycles.h264.encoding.load(), 0U);
        EXPECT_EQ(lifecycles.h264.encode_calls.load(), calls_while_hidden);
        EXPECT_EQ(lifecycles.av1.encoding.load(), 0U);
        EXPECT_EQ(lifecycles.av1.encode_calls.load(), av1_calls_while_hidden);
        EXPECT_EQ(av1_heard.counts().removed, av1_removed);
        EXPECT_EQ(h264_heard.counts().removed, h264_removed);
        ASSERT_TRUE(publisher_socket->repeat_quality_update());
        ASSERT_TRUE(test_util::wait_until([&] { return std::chrono::steady_clock::now() - stable_since >= 2s; }, 2s));
        EXPECT_EQ(lifecycles.av1.releases.load(), av1_releases_while_hidden);
        EXPECT_EQ(lifecycles.av1.encode_calls.load(), av1_calls_while_hidden);
        EXPECT_EQ(lifecycles.h264.releases.load(), releases_while_hidden);
        EXPECT_EQ(lifecycles.h264.encode_calls.load(), calls_while_hidden);
        EXPECT_EQ(publisher_socket->offers.load(), offers_before);

        const auto av1_resumed_at = av1_heard.frame_count(livekit::SCREEN_SHARE);
        const auto resumed_at = h264_heard.frame_count(livekit::SCREEN_SHARE);
        setting.set_disabled(false);
        h264_viewer.update_track_settings(setting);
        av1_viewer.update_track_settings(setting);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return lifecycles.h264.encoding > 0 && lifecycles.av1.encoding > 0 &&
                       av1_heard.frame_count(livekit::SCREEN_SHARE) >= av1_resumed_at + 5 &&
                       h264_heard.frame_count(livekit::SCREEN_SHARE) >= resumed_at + 5 &&
                       decoded_screen(stats(av1_viewer), sid, "video/AV1") &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264");
            },
            25s))
            << sent.errors() << av1_heard.errors() << h264_heard.errors() << server.log();
        const auto resumed_stats = stats(publisher);
        const auto resumed_av1 = encoded_screen_frames(resumed_stats, "video/AV1");
        const auto resumed = encoded_screen_frames(resumed_stats, "video/H264");
        ASSERT_EQ(resumed_av1.size(), stopped_av1.size());
        ASSERT_EQ(resumed.size(), stopped.size());
        bool av1_advancing = false;
        for (const auto& [identity, encoded_frames] : stopped_av1) {
            ASSERT_TRUE(resumed_av1.contains(identity)) << "AV1 MID/RID/RTC stats identity changed after resume";
            EXPECT_GE(resumed_av1.at(identity), encoded_frames);
            av1_advancing |= resumed_av1.at(identity) > encoded_frames;
        }
        EXPECT_TRUE(av1_advancing);
        bool advancing = false;
        for (const auto& [identity, encoded_frames] : stopped) {
            ASSERT_TRUE(resumed.contains(identity)) << "MID/RID/RTC stats identity changed after resume";
            EXPECT_GE(resumed.at(identity), encoded_frames);
            advancing |= resumed.at(identity) > encoded_frames;
        }
        EXPECT_TRUE(advancing);
        EXPECT_EQ(publisher_socket->offers.load(), offers_before);

        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(av1_heard.errors().empty()) << av1_heard.errors();
        EXPECT_TRUE(h264_heard.errors().empty()) << h264_heard.errors();
        frames.request_stop();
        frames.join();
        publisher.disconnect();
        av1_viewer.disconnect();
        h264_viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until([&] {
            return !publisher_runtime.sessions_open() && !av1_runtime.sessions_open() && !h264_runtime.sessions_open();
        }));
    }

    TEST(LiveKitIntegration, UnpublishingAScreenReleasesBothCodecsWhileItsViewersRemainWatching) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard sent, av1_heard, h264_heard;
        EncoderLifecycles lifecycles;
        auto publisher_config = test_util::livekit_runtime_config();
        publisher_config.create_video_encoder_factory = [&] {
            return std::make_unique<ObservedEncoderFactory>(lifecycles);
        };
        WebRtcRuntime publisher_runtime(std::move(publisher_config));
        WebRtcRuntime av1_runtime(test_util::livekit_runtime_config());
        auto h264_config = test_util::livekit_runtime_config();
        h264_config.preferred_receive_codec = VideoCodec::H264;
        WebRtcRuntime h264_runtime(std::move(h264_config));
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient av1_viewer(av1_runtime, std::make_shared<TestSignalingSocket>(), av1_heard.callbacks());
        LiveKitClient h264_viewer(h264_runtime, std::make_shared<TestSignalingSocket>(), h264_heard.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        av1_viewer.connect(server.url(), server.token("bob"));
        h264_viewer.connect(server.url(), server.token("carol"));
        ASSERT_TRUE(test_util::wait_until([&] {
            return sent.counts().joins && av1_heard.counts().joins && h264_heard.counts().joins;
        })) << server.log();
        constexpr int width = 1280, height = 720;
        ScreenCapture capture(publisher_runtime, {}, 15);
        publisher.publish_screen(capture, VideoCodec::Av1);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(width, height, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, width, height, width * 4, us);
                std::this_thread::sleep_until(start + (i + 1) * 66'667us);
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); })) << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        av1_viewer.watch("alice", true);
        h264_viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return lifecycles.av1.encoding > 0 && lifecycles.h264.encoding > 0 &&
                       av1_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       h264_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       decoded_screen(stats(av1_viewer), sid, "video/AV1") &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264");
            },
            30s))
            << sent.errors() << av1_heard.errors() << h264_heard.errors() << server.log();

        const auto av1_releases = lifecycles.av1.releases.load();
        const auto h264_releases = lifecycles.h264.releases.load();
        // Capture and both viewer subscriptions stay active. Unpublish itself
        // must release the send encoders without relying on a later SFU OFF.
        publisher.unpublish(livekit::SCREEN_SHARE);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return lifecycles.av1.encoding == 0 && lifecycles.h264.encoding == 0 &&
                       lifecycles.av1.releases > av1_releases && lifecycles.h264.releases > h264_releases;
            },
            10s))
            << "Unpublish must release every initialized video codec before the room disconnects\n"
            << sent.errors() << server.log();
        ASSERT_TRUE(test_util::wait_until([&] {
            const auto after = stats(publisher);
            return std::ranges::none_of(after.published,
                                        [](const auto& entry) { return entry.second == livekit::SCREEN_SHARE; });
        })) << "Screen bindings must disappear after the removal negotiation finishes\n"
            << sent.errors() << server.log();
        const auto av1_calls = lifecycles.av1.encode_calls.load();
        const auto h264_calls = lifecycles.h264.encode_calls.load();
        const auto stopped_av1_releases = lifecycles.av1.releases.load();
        const auto stopped_h264_releases = lifecycles.h264.releases.load();
        publisher.unpublish(livekit::SCREEN_SHARE);
        const auto stable_since = std::chrono::steady_clock::now();
        ASSERT_TRUE(
            test_util::wait_until([&] { return std::chrono::steady_clock::now() - stable_since >= 1500ms; }, 3s));
        EXPECT_EQ(lifecycles.av1.encoding.load(), 0U);
        EXPECT_EQ(lifecycles.h264.encoding.load(), 0U);
        EXPECT_EQ(lifecycles.av1.encode_calls.load(), av1_calls);
        EXPECT_EQ(lifecycles.h264.encode_calls.load(), h264_calls);
        EXPECT_EQ(lifecycles.av1.releases.load(), stopped_av1_releases);
        EXPECT_EQ(lifecycles.h264.releases.load(), stopped_h264_releases);
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(av1_heard.errors().empty()) << av1_heard.errors();
        EXPECT_TRUE(h264_heard.errors().empty()) << h264_heard.errors();
        frames.request_stop();
        frames.join();
        publisher.disconnect();
        av1_viewer.disconnect();
        h264_viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until([&] {
            return !publisher_runtime.sessions_open() && !av1_runtime.sessions_open() && !h264_runtime.sessions_open();
        }));
    }

    TEST(LiveKitIntegration, H264ViewerKeepsItsCodecWhenAnAv1ViewerJoinsAndAudioIsRed) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard sent, av1_heard, h264_heard;
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime av1_runtime(test_util::livekit_runtime_config());
        auto h264_config = test_util::livekit_runtime_config();
        h264_config.preferred_receive_codec = VideoCodec::H264;
        WebRtcRuntime h264_runtime(std::move(h264_config));
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient av1_viewer(av1_runtime, std::make_shared<TestSignalingSocket>(), av1_heard.callbacks());
        LiveKitClient h264_viewer(h264_runtime, std::make_shared<TestSignalingSocket>(), h264_heard.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        av1_viewer.connect(server.url(), server.token("bob"));
        h264_viewer.connect(server.url(), server.token("carol"));
        ASSERT_TRUE(test_util::wait_until([&] {
            return sent.counts().joins && av1_heard.counts().joins && h264_heard.counts().joins;
        })) << server.log();
        h264_viewer.watch("alice", true);
        publisher.set_audio_processing({false, NoiseSuppression::Off, false});
        h264_viewer.set_audio_processing({false, NoiseSuppression::Off, false});
        publisher.publish_microphone();
        h264_viewer.publish_microphone();
        ScreenCapture capture(publisher_runtime, {}, 15);
        publisher.publish_screen(capture, VideoCodec::Av1);
        publisher.publish_screen_audio();
        test_util::PacedFeed tones(10ms, [&](size_t i) {
            (void) publisher_runtime.submit_recorded_audio_10ms(test_util::make_tone_frame(440, i));
            (void) h264_runtime.submit_recorded_audio_10ms(test_util::make_tone_frame(660, i));
            publisher_runtime.submit_system_audio_10ms(
                test_util::interleave_stereo(test_util::make_tone_frame(880, i), test_util::make_tone_frame(1320, i)));
        });
        std::jthread frames([&](std::stop_token stop) {
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(640, 360, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, 640, 360, 640 * 4, us);
                std::this_thread::sleep_for(66ms);
            }
        });
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                const auto sid = sent.sid(livekit::SCREEN_SHARE);
                return !sid.empty() && h264_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264");
            },
            30s))
            << sent.errors() << h264_heard.errors() << server.log();
        ASSERT_TRUE(h264_heard.audio.wait_for_active_mids(2, 100, 20s))
            << sent.errors() << h264_heard.errors() << server.log();
        ASSERT_TRUE(sent.audio.wait_for_frames(100, 20s)) << sent.errors() << h264_heard.errors() << server.log();
        const auto audio = h264_heard.audio.by_mid();
        ASSERT_TRUE(audio.contains(std::to_string(livekit::MICROPHONE)));
        ASSERT_TRUE(audio.contains(std::to_string(livekit::SCREEN_SHARE_AUDIO)));
        EXPECT_NEAR(audio.at(std::to_string(livekit::MICROPHONE)).estimated_frequency_hz(), 440, 35);
        EXPECT_NEAR(audio.at(std::to_string(livekit::SCREEN_SHARE_AUDIO)).estimated_frequency_hz(), 880, 65);
        EXPECT_EQ(audio.at(std::to_string(livekit::SCREEN_SHARE_AUDIO)).channels, 2U);
        EXPECT_NEAR(sent.audio.total().estimated_frequency_hz(), 660, 35);
#ifdef DRISCORD_WEBRTC_OPUS_DRED
        const bool short_opus_packets = env_var("DRISCORD_OPUS_PACKET_MS") == "10";
#else
        constexpr bool short_opus_packets = false;
#endif
        const double packet_duration_seconds = short_opus_packets ? 0.01 : 0.02;
        size_t red_audio = 0;
        const auto published_audio = stats(publisher);
        for (const auto& stream : published_audio.publisher.outbound) {
            const auto binding = published_audio.published.find(stream.mid);
            if (stream.is_video() || !stream.packets_sent || binding == published_audio.published.end())
                continue;
            const double opus_frame_bytes =
                (binding->second == livekit::SCREEN_SHARE_AUDIO ? stream_defaults::kSystemAudioBitrateBps
                                                                : stream_defaults::kVoiceBitrateBps) *
                packet_duration_seconds / 8;
            const double bytes_per_packet = double(stream.bytes_sent) / stream.packets_sent;
            EXPECT_GT(bytes_per_packet, 2.5 * opus_frame_bytes)
                << "RED should carry two redundant frames on mid " << stream.mid;
            if (short_opus_packets)
                EXPECT_LT(bytes_per_packet, 4.0 * opus_frame_bytes)
                    << "Expected 10 ms Opus packets on mid " << stream.mid;
            ++red_audio;
        }
        EXPECT_EQ(red_audio, 2U);
        EXPECT_EQ(av1_heard.frame_count(livekit::SCREEN_SHARE), 0U);
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        const auto backup_before = h264_heard.frame_count(livekit::SCREEN_SHARE);
        av1_viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return av1_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       h264_heard.frame_count(livekit::SCREEN_SHARE) >= backup_before + 5 &&
                       decoded_screen(stats(av1_viewer), sid, "video/AV1") &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264");
            },
            30s))
            << sent.errors() << av1_heard.errors() << h264_heard.errors() << server.log();
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(av1_heard.errors().empty()) << av1_heard.errors();
        EXPECT_TRUE(h264_heard.errors().empty()) << h264_heard.errors();
        for (auto* heard : {&sent, &av1_heard, &h264_heard}) {
            const auto counts = heard->counts();
            EXPECT_EQ(counts.joins, 1U);
            EXPECT_EQ(counts.resumed, 0U);
            EXPECT_EQ(counts.closed, 0U);
            EXPECT_EQ(counts.ice_failed, 0U);
        }
        frames.request_stop();
        frames.join();
        tones.stop();
        publisher.disconnect();
        av1_viewer.disconnect();
        h264_viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until([&] {
            return !publisher_runtime.sessions_open() && !av1_runtime.sessions_open() && !h264_runtime.sessions_open();
        }));
    }

    TEST(LiveKitIntegration, H264ViewerStillDecodesALegacyAv1OnlyScreen) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard sent, received;
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        auto receiver_config = test_util::livekit_runtime_config();
        receiver_config.preferred_receive_codec = VideoCodec::H264;
        WebRtcRuntime receiver_runtime(std::move(receiver_config));
        auto legacy_socket = std::make_shared<LegacyAv1Socket>();
        LiveKitClient publisher(publisher_runtime, legacy_socket, sent.callbacks());
        LiveKitClient receiver(receiver_runtime, std::make_shared<TestSignalingSocket>(), received.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        receiver.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && received.counts().joins; }))
            << server.log();
        ScreenCapture capture(publisher_runtime, {}, 15);
        publisher.publish_screen(capture, VideoCodec::Av1);
        std::jthread frames([&](std::stop_token stop) {
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(640, 360, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, 640, 360, 640 * 4, us);
                std::this_thread::sleep_for(66ms);
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); })) << server.log();
        receiver.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return received.size(livekit::SCREEN_SHARE, 640, 360) &&
                       received.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       decoded_screen(stats(receiver), sent.sid(livekit::SCREEN_SHARE), "video/AV1");
            },
            30s))
            << sent.errors() << received.errors() << server.log();
        EXPECT_TRUE(legacy_socket->removed_backup);
        EXPECT_TRUE(encoded_screen_frames(stats(publisher), "video/H264").empty());
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(received.errors().empty()) << received.errors();
        frames.request_stop();
        frames.join();
        publisher.disconnect();
        receiver.disconnect();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !publisher_runtime.sessions_open() && !receiver_runtime.sessions_open(); }));
    }

    TEST(LiveKitIntegration, FourKScreenKeepsFullTransportResolutionAcrossViewerMonitorSizes) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        Heard sent, received;
        auto publisher_config = test_util::livekit_runtime_config();
        publisher_config.video_encoder = "nvenc";
        WebRtcRuntime publisher_runtime(std::move(publisher_config));
        auto discovered = std::make_shared<std::promise<std::vector<VideoEncoderInfo>>>();
        auto discovery = discovered->get_future();
        publisher_runtime.list_video_encoders(
            [discovered](auto options) { discovered->set_value(std::move(options)); });
        ASSERT_EQ(discovery.wait_for(kHardwareInitDeadline * 4 + 2s), std::future_status::ready)
            << "GPU discovery timed out";
        const auto options = discovery.get();
        const auto nvenc = std::ranges::find_if(options, [](const auto& option) {
            return option.available && option.id.starts_with("nvenc:");
        });
        if (nvenc == options.end())
            GTEST_SKIP() << "NVENC GPU unavailable: no NVIDIA encoder";
        publisher_runtime.set_video_encoder(nvenc->id);
        if (publisher_runtime.screen_codec() != VideoCodec::Av1)
            GTEST_SKIP() << "NVENC GPU unavailable: no AV1 encoder";

        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        WebRtcRuntime receiver_runtime(test_util::livekit_runtime_config());
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient receiver(receiver_runtime, std::make_shared<TestSignalingSocket>(), received.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        receiver.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && received.counts().joins; }))
            << sent.errors() << received.errors() << server.log();

        // Preserve the captured window's aspect ratio, including a 4K window
        // that is shorter than the monitor. Check decoded frames, not metadata.
        constexpr int width = 3840;
        constexpr int height = 2088;
        constexpr int fps = 15;
        ScreenCapture screen(publisher_runtime, {}, fps);
        publisher.publish_screen(screen, VideoCodec::Av1);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(width, height, 70, i);
                const auto now = std::chrono::steady_clock::now();
                (void) screen.submit_bgra_frame(
                    frame,
                    width,
                    height,
                    width * 4,
                    std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count());
                std::this_thread::sleep_until(start + (i + 1) * 66'667us);
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); }))
            << sent.errors() << server.log();
        livekit::UpdateTrackSettings setting;
        setting.add_track_sids(sent.sid(livekit::SCREEN_SHARE));
        setting.set_quality(livekit::HIGH);
        setting.set_priority(1);
        receiver.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until([&] { return received.frame_count(livekit::SCREEN_SHARE) > 0; }, 30s))
            << sent.errors() << received.errors() << server.log();
        // This CPU receiver decodes the original compressed dimensions. NVDEC's
        // display scaling is covered by the native decoder tests.
        constexpr std::array sizes{std::pair{1920, 1080},
                                   std::pair{2560, 1440},
                                   std::pair{3840, 2160},
                                   std::pair{1920, 1080}};
        for (const auto [monitor_width, monitor_height] : sizes) {
            SCOPED_TRACE(std::to_string(monitor_width) + "x" + std::to_string(monitor_height));
            const auto before = received.frame_count(livekit::SCREEN_SHARE);
            setting.set_width(monitor_width);
            setting.set_height(monitor_height);
            receiver.update_track_settings(setting);
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    return received.size(livekit::SCREEN_SHARE, width, height) &&
                           received.frame_count(livekit::SCREEN_SHARE) >= before + 5;
                },
                30s))
                << sent.errors() << received.errors() << server.log();
            const auto sample = stats(publisher);
            ASSERT_TRUE(std::ranges::any_of(sample.publisher.outbound, [&](const auto& stream) {
                const auto* video = stream.video();
                return video && stream.codec == "video/AV1" && video->frame_width == static_cast<uint32_t>(width) &&
                       video->frame_height == static_cast<uint32_t>(height) && video->frames_encoded > 0 &&
                       video->power_efficient_encoder && video->encoder_implementation.contains("NVENC");
            })) << "The single full-resolution screen encoder did not use NVENC";
        }
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(received.errors().empty()) << received.errors();
        frames.request_stop();
        frames.join();
        publisher.disconnect();
        receiver.disconnect();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !publisher_runtime.sessions_open() && !receiver_runtime.sessions_open(); }));
    }

    void measure_screen_cadence(int fps) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard sent, received;
        using Clock = std::chrono::steady_clock;
        std::mutex arrivals_mutex;
        std::vector<Clock::time_point> arrivals;
        auto callbacks = received.callbacks();
        callbacks.on_video = [&, observe = std::move(callbacks.on_video)](const auto& track, auto frame) {
            if (track.info.source() == livekit::SCREEN_SHARE) {
                std::scoped_lock lock(arrivals_mutex);
                arrivals.push_back(Clock::now());
            }
            observe(track, std::move(frame));
        };
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime receiver_runtime(test_util::livekit_runtime_config());
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient receiver(receiver_runtime, std::make_shared<TestSignalingSocket>(), std::move(callbacks));
        publisher.connect(server.url(), server.token("alice"));
        receiver.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && received.counts().joins; }))
            << server.log();
        ScreenCapture screen(publisher_runtime, {}, fps);
        // OpenH264 itself clamps input to 60 FPS. AV1 exercises WebRTC's
        // sender limit without that independent codec restriction.
        publisher.publish_screen(screen, VideoCodec::Av1);
        receiver.watch("alice", true);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(640, 360, 70, i);
                const auto now = std::chrono::steady_clock::now();
                (void) screen.submit_bgra_frame(
                    frame,
                    640,
                    360,
                    640 * 4,
                    std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count());
                std::this_thread::sleep_until(start + std::chrono::nanoseconds((i + 1) * 1'000'000'000LL / fps));
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return received.frame_count(livekit::SCREEN_SHARE) >= 120; }, 20s))
            << sent.errors() << received.errors() << server.log();
        for (const auto mode : {VideoBitrateMode::Static, VideoBitrateMode::Adaptive, VideoBitrateMode::Static}) {
            SCOPED_TRACE(static_cast<int>(mode));
            publisher.set_video_bitrate_mode(mode);
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    const auto sample = stats(publisher);
                    return std::ranges::any_of(sample.publisher.outbound, [](const auto& stream) {
                        const auto* video = stream.video();
                        return video && video->frame_width == 640 && video->frame_height == 360 &&
                               video->frames_per_second > 80;
                    });
                },
                10s))
                << "WebRTC sender is limited to 60 FPS";
            (void) stats(receiver);
            {
                std::scoped_lock lock(arrivals_mutex);
                arrivals.clear();
            }
            const auto before = received.frame_count(livekit::SCREEN_SHARE);
            std::this_thread::sleep_for(3s);
            const auto count = received.frame_count(livekit::SCREEN_SHARE) - before;
            std::vector<double> gaps;
            {
                std::scoped_lock lock(arrivals_mutex);
                for (size_t i = 1; i < arrivals.size(); ++i)
                    gaps.push_back(std::chrono::duration<double, std::milli>(arrivals[i] - arrivals[i - 1]).count());
            }
            ASSERT_FALSE(gaps.empty());
            std::printf("cadence target=%d fps=%.2f p50_ms=%.3f p95_ms=%.3f p99_ms=%.3f\n",
                        fps,
                        count / 3.0,
                        test_util::percentile(gaps, 50),
                        test_util::percentile(gaps, 95),
                        test_util::percentile(gaps, 99));
            // Exercise the same subscriber feedback loop as a running call at high FPS.
            const auto reception = stats(receiver);
            EXPECT_TRUE(std::ranges::any_of(reception.subscriber.inbound, [](const auto& stream) {
                const auto* video = stream.video();
                return video && video->screen_playout_minimum >= kScreenPlayoutStableMin &&
                       video->screen_playout_minimum <= kScreenPlayoutUnstableMax;
            }));
            test_util::gate_ge("livekit.screen.decoded_fps", count / 3.0, 80);
            EXPECT_GT(count, 240u) << "Decoded " << count << " frames in 3 seconds";
        }
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(received.errors().empty()) << received.errors();
    }

    TEST(LiveKitIntegration, ScreenShareSendsAndDecodesAboveSixtyFpsAfterBitrateChanges) {
        measure_screen_cadence(120);
    }

    TEST(LiveKitIntegration, DISABLED_ScreenShareHighRefreshRates) {
        for (const int fps : {144, 240}) measure_screen_cadence(fps);
    }

    TEST(LiveKitIntegration, SystemAudioNeverEntersTheSilentMicrophoneTrack) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        Heard sent, received;
        test_util::DecodedLevelProbe levels;
        std::mutex sample_mutex;
        std::vector<int16_t> reference_probe;
        std::atomic<bool> measure_reference{false};
        auto callbacks = received.callbacks();
        callbacks.on_audio = [&](const auto& track, const auto& frame) {
            const auto source = std::to_string(track.info.source());
            received.audio.observe(source, frame);
            levels.observe(source, frame);
            if (track.info.source() == livekit::MICROPHONE && measure_reference) {
                std::scoped_lock lock(sample_mutex);
                for (size_t i = 0; i < frame.samples.size(); i += frame.channels)
                    reference_probe.push_back(frame.samples[i]);
            }
        };
        auto config = test_util::livekit_runtime_config();
        config.microphone_gate = true;
        // Capture begins after negotiation. Bound startup tone backlog below the 500 ms silence settle.
        config.injected_audio_device->max_buffered_frames = 10;
        WebRtcRuntime publisher_runtime(config), receiver_runtime(test_util::livekit_runtime_config());
        publisher_runtime.set_input_sensitivity(-100.0f);
        // Isolation must hold without relying on the gate or noise suppression to hide a mixed-in signal.
        publisher_runtime.set_rnnoise(false);
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient receiver(receiver_runtime, std::make_shared<TestSignalingSocket>(), std::move(callbacks));
        publisher.set_audio_processing({false, NoiseSuppression::Off, false});
        publisher.set_channel_media({.voice_bitrate = 384, .stream_audio_bitrate = 384});
        publisher.connect(server.url(), server.token("alice"));
        receiver.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && received.counts().joins; }))
            << server.log();
        publisher.publish_microphone();
        std::atomic<bool> microphone_tone{true};
        std::atomic<bool> echo_reference{false};
        std::atomic<size_t> accepted_reference_frames{0};
        std::jthread tones([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            const std::array<int16_t, kFramesPer10ms> silence{};
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                if (microphone_tone) {
                    (void) publisher_runtime.submit_recorded_audio_10ms(test_util::make_tone_frame(440, i));
                } else {
                    (void) publisher_runtime.submit_recorded_audio_10ms(silence);
                }
                publisher_runtime.submit_system_audio_10ms(
                    test_util::interleave_stereo(test_util::make_tone_frame(880, i),
                                                 test_util::make_tone_frame(1320, i)));
                if (echo_reference && publisher_runtime.submit_echo_reference_10ms(
                                          test_util::interleave_stereo(test_util::make_tone_frame(660, i),
                                                                       test_util::make_tone_frame(1980, i))))
                    ++accepted_reference_frames;
                std::this_thread::sleep_until(start + (i + 1) * 10ms);
            }
        });
        const auto microphone = std::to_string(livekit::MICROPHONE);
        const auto system = std::to_string(livekit::SCREEN_SHARE_AUDIO);
        ASSERT_TRUE(received.audio.wait_for_frames(50, 15s)) << sent.errors() << received.errors() << server.log();
        EXPECT_NEAR(received.audio.by_mid().at(microphone).estimated_frequency_hz(), 440, 35);
        EXPECT_GT(levels.rms_dbfs(microphone), -30);

        microphone_tone = false;
        std::this_thread::sleep_for(500ms);
        levels.reset();
        std::this_thread::sleep_for(1s);
        EXPECT_LT(levels.rms_dbfs(microphone), -75) << "Unpublished system audio must not leak into voice";
        EXPECT_FALSE(received.audio.by_mid().contains(system));

        publisher.publish_screen_audio();
        receiver.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until([&] { return levels.audible_frames(system) >= 50; }, 15s))
            << sent.errors() << received.errors() << server.log();
        levels.reset();
        ASSERT_TRUE(test_util::wait_until([&] { return levels.audible_frames(system) >= 50; }, 5s));
        EXPECT_GT(levels.rms_dbfs(system), -30);
        EXPECT_NEAR(received.audio.by_mid().at(system).estimated_frequency_hz(), 880, 65);
        EXPECT_LT(levels.rms_dbfs(microphone), -75) << "Published system audio must stay in its own track";

        publisher.set_audio_processing({true, NoiseSuppression::Off, false});
        echo_reference = true;
        ASSERT_TRUE(test_util::wait_until([&] { return accepted_reference_frames.load() > 0; }, 5s));
        measure_reference = true;
        levels.reset();
        ASSERT_TRUE(test_util::wait_until([&] { return levels.audible_frames(system) >= 50; }, 5s));
        measure_reference = false;
        // Opus/AEC may generate comfort noise; the reference tones themselves must stay absent.
        EXPECT_LT(levels.rms_dbfs(microphone), -60);
        {
            std::scoped_lock lock(sample_mutex);
            ASSERT_GE(reference_probe.size(), static_cast<size_t>(kSampleRateHz / 4));
            for (const double frequency : {660.0, 1980.0}) {
                double sine = 0, cosine = 0;
                for (size_t i = 0; i < reference_probe.size(); ++i) {
                    const double phase = 2.0 * std::numbers::pi * frequency * i / kSampleRateHz;
                    sine += reference_probe[i] * std::sin(phase);
                    cosine += reference_probe[i] * std::cos(phase);
                }
                EXPECT_LT(2.0 * std::hypot(sine, cosine) / reference_probe.size(), 12.0)
                    << "An echo reference must never be transmitted as microphone audio: " << frequency;
            }
        }

        const auto microphone_before = received.audio.by_mid().at(microphone);
        microphone_tone = true;
        levels.reset();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return levels.audible_frames(microphone) >= 50 && levels.audible_frames(system) >= 50; },
            5s));
        EXPECT_GT(levels.rms_dbfs(microphone), -30);
        EXPECT_GT(levels.rms_dbfs(system), -30);
        const auto audio = received.audio.by_mid();
        const auto& microphone_after = audio.at(microphone);
        ASSERT_GT(microphone_after.analyzed_samples, microphone_before.analyzed_samples);
        EXPECT_NEAR(static_cast<double>(microphone_after.positive_crossings - microphone_before.positive_crossings) *
                        microphone_after.sample_rate_hz /
                        (microphone_after.analyzed_samples - microphone_before.analyzed_samples),
                    440,
                    35);
        EXPECT_NEAR(audio.at(system).estimated_frequency_hz(), 880, 65);
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(received.errors().empty()) << received.errors();
        tones.request_stop();
        tones.join();
        publisher.disconnect();
        receiver.disconnect();
    }

    TEST(LiveKitIntegration, VoiceScreenCameraQualityWatchPauseAndReconnect) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty()) {
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        }
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        auto alice_socket = std::make_shared<ObservedSocket>();
        auto bob_socket = std::make_shared<TestSignalingSocket>();
        Heard alice_heard, bob_heard;
        test_util::DecodedLevelProbe playout;
        test_util::DecodedToneProbe mixed_voice;
        auto bob_config = test_util::livekit_runtime_config();
        bob_config.injected_audio_device->on_rendered_audio = [&](auto samples, int rate, size_t channels) {
            playout.observe("mixed", {samples, rate, channels, samples.size() / channels});
            mixed_voice.observe("mixed", {samples, rate, channels, samples.size() / channels});
        };
        WebRtcRuntime alice_runtime(test_util::livekit_runtime_config()), bob_runtime(bob_config);
        LiveKitClient alice(alice_runtime, alice_socket, alice_heard.callbacks());
        LiveKitClient bob(bob_runtime, bob_socket, bob_heard.callbacks());
        // Check the full screen budget, camera layer caps and bandwidth suspension.
        alice.set_video_bitrate_mode(VideoBitrateMode::Adaptive);
        alice.connect(server.url(), server.token("alice"));
        bob.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return alice_heard.counts().joins && bob_heard.counts().joins; }))
            << server.log();
        alice.set_audio_processing({false, NoiseSuppression::Off, false});
        alice.publish_microphone();
        test_util::PacedFeed tones(10ms, [&](size_t i) {
            (void) alice_runtime.submit_recorded_audio_10ms(test_util::make_tone_frame(440, i));
            alice_runtime.submit_system_audio_10ms(
                test_util::interleave_stereo(test_util::make_tone_frame(880, i), test_util::make_tone_frame(1320, i)));
        });
        ASSERT_TRUE(bob_heard.audio.wait_for_frames(100, 20s))
            << alice_heard.errors() << bob_heard.errors() << server.log();
        EXPECT_NEAR(bob_heard.audio.total().estimated_frequency_hz(), 440, 35);
        auto level = [&] {
            std::this_thread::sleep_for(300ms);
            playout.reset();
            std::this_thread::sleep_for(1s);
            return playout.rms_dbfs("mixed");
        };
        const auto full_volume = level();
        EXPECT_GT(full_volume, -40);
        bob.set_sound("alice", Kind::Voice, 0.25f, false);
        EXPECT_NEAR(level(), full_volume - 12.04, 3);
        bob.set_sound("alice", Kind::Voice, 0.25f, true);
        EXPECT_LT(level(), -60);
        bob.set_sound("alice", Kind::Voice, 1.0f, false);
        alice.set_voice_mode(handlers::VoiceMode::Muted);
        EXPECT_LT(level(), -60);
        alice.set_voice_mode(handlers::VoiceMode::Active);
        EXPECT_GT(level(), -40);

        ScreenCapture screen(alice_runtime, {});
        CameraCapture::Callbacks camera_callbacks;
        camera_callbacks.ready = [] { return true; };
        CameraCapture camera(std::move(camera_callbacks));
        camera.request_start();
        ASSERT_TRUE(test_util::wait_until([&] { return camera.active(); }));
        alice.publish_screen(screen, VideoCodec::Av1);
        alice.publish_screen_audio();
        alice.publish_camera(camera);
        std::jthread screen_frames([&](std::stop_token stop) {
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                auto frame = test_util::make_bgra_frame(2560, 1440, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) screen.submit_bgra_frame(frame, 2560, 1440, 2560 * 4, us);
                std::this_thread::sleep_for(66ms);
            }
        });
        test_util::CameraFeed camera_frames([&](const auto& frame) { (void) camera.submit_frame(frame); },
                                            50,
                                            1280,
                                            720);
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.frame_count(livekit::CAMERA) > 10; }, 25s))
            << alice_heard.errors() << bob_heard.errors() << server.log();
        EXPECT_EQ(bob_heard.frame_count(livekit::SCREEN_SHARE), 0u);
        EXPECT_EQ(bob_heard.audio.by_mid().count(std::to_string(livekit::SCREEN_SHARE_AUDIO)), 0u);
        bob.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.size(livekit::SCREEN_SHARE, 2560, 1440); }, 30s))
            << alice_heard.errors() << bob_heard.errors() << server.log();
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                const auto tracks = bob_heard.audio.by_mid();
                const auto it = tracks.find(std::to_string(livekit::SCREEN_SHARE_AUDIO));
                return it != tracks.end() && it->second.frames > 100;
            },
            20s))
            << server.log();
        const auto audio = bob_heard.audio.by_mid();
        EXPECT_NEAR(audio.at(std::to_string(livekit::MICROPHONE)).estimated_frequency_hz(), 440, 35);
        EXPECT_NEAR(audio.at(std::to_string(livekit::SCREEN_SHARE_AUDIO)).estimated_frequency_hz(), 880, 65);
        EXPECT_EQ(audio.at(std::to_string(livekit::SCREEN_SHARE_AUDIO)).channels, 2u);

        const auto screen_sid = alice_heard.sid(livekit::SCREEN_SHARE);
        ASSERT_FALSE(screen_sid.empty());
        livekit::UpdateTrackSettings setting;
        setting.add_track_sids(screen_sid);
        setting.set_quality(livekit::LOW);
        setting.set_width(1280);
        setting.set_height(720);
        setting.set_priority(3);
        const auto viewport_changed_at = bob_heard.frame_count(livekit::SCREEN_SHARE);
        bob.update_track_settings(setting);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return bob_heard.size(livekit::SCREEN_SHARE, 2560, 1440) &&
                       bob_heard.frame_count(livekit::SCREEN_SHARE) >= viewport_changed_at + 5;
            },
            30s))
            << alice_heard.errors() << bob_heard.errors() << server.log();
        const auto measured = stats(alice);
        std::set<std::string> screen_layers;
        std::set<std::string> camera_layers;
        bool camera_sent = false;
        for (const auto& stream : measured.publisher.outbound) {
            if (stream.is_video()) {
                if (stream.codec == "video/AV1" || stream.rid == "f") {
                    EXPECT_EQ(stream.max_bitrate_bps,
                              stream.codec == "video/AV1"
                                  ? max_screen_bitrate_bps(2560, 1440, kDefaultScreenFps, VideoCodec::Av1)
                                  : max_video_bitrate_bps(1280, 720));
                } else {
                    EXPECT_FALSE(stream.max_bitrate_bps.has_value());
                }
            }
            if (stream.codec == "video/AV1" && stream.bytes_sent > 0) {
                screen_layers.insert(stream.rid);
            }
            if (stream.codec == "video/VP8") {
                // Adaptive bandwidth can suspend a negotiated layer before its first packet.
                camera_layers.insert(stream.rid);
                camera_sent |= stream.bytes_sent > 0;
            }
        }
        EXPECT_EQ(screen_layers, (std::set<std::string>{""}));
        EXPECT_TRUE(camera_sent);
        EXPECT_EQ(camera_layers, (std::set<std::string>{"q", "h", "f"}));
        EXPECT_FALSE(stats(bob).subscriber.inbound.empty());
        setting.set_disabled(true);
        bob.update_track_settings(setting);
        std::this_thread::sleep_for(700ms);
        const auto disabled_at = bob_heard.frame_count(livekit::SCREEN_SHARE);
        std::this_thread::sleep_for(300ms);
        EXPECT_EQ(bob_heard.frame_count(livekit::SCREEN_SHARE), disabled_at);
        setting.set_disabled(false);
        setting.set_quality(livekit::HIGH);
        setting.set_width(0);
        setting.set_height(0);
        bob.update_track_settings(setting);
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.size(livekit::SCREEN_SHARE, 2560, 1440); }, 30s))
            << server.log();
        livekit::SignalRequest simulation;
        const auto camera_sid = alice_heard.sid(livekit::CAMERA);
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.stream_state(camera_sid, livekit::ACTIVE); }));
        simulation.mutable_simulate()->set_subscriber_bandwidth(1);
        ASSERT_TRUE(bob_socket->send(simulation.SerializeAsString()));
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.stream_state(camera_sid, livekit::PAUSED); }, 20s))
            << server.log();
        const auto paused_at = bob_heard.frame_count(livekit::CAMERA);
        simulation.mutable_simulate()->set_subscriber_bandwidth(100'000'000);
        ASSERT_TRUE(bob_socket->send(simulation.SerializeAsString()));
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return bob_heard.frame_count(livekit::CAMERA) > paused_at + 5 &&
                       bob_heard.stream_state(camera_sid, livekit::ACTIVE);
            },
            20s))
            << server.log();
        simulation.mutable_simulate()->set_subscriber_bandwidth(0);
        ASSERT_TRUE(bob_socket->send(simulation.SerializeAsString()));

        const auto removed_before = bob_heard.counts().removed;
        bob.watch("alice", false);
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.counts().removed >= removed_before + 2; }));
        const auto stopped_at = bob_heard.frame_count(livekit::SCREEN_SHARE);
        std::this_thread::sleep_for(300ms);
        EXPECT_EQ(bob_heard.frame_count(livekit::SCREEN_SHARE), stopped_at);
        bob.watch("alice", true);
        ASSERT_TRUE(
            test_util::wait_until([&] { return bob_heard.frame_count(livekit::SCREEN_SHARE) > stopped_at + 3; }, 20s))
            << bob_heard.errors() << server.log();
        bob.watch("alice", false);
        bob.watch("alice", true);
        const auto toggled_at = bob_heard.frame_count(livekit::SCREEN_SHARE);
        ASSERT_TRUE(
            test_util::wait_until([&] { return bob_heard.frame_count(livekit::SCREEN_SHARE) > toggled_at + 5; }, 20s))
            << bob_heard.errors() << server.log();

        alice_socket->close();
        ASSERT_TRUE(test_util::wait_until([&] { return alice_heard.counts().closed > 0; }));
        alice_socket->hold_descriptions(true);
        alice.resume();
        ASSERT_TRUE(test_util::wait_until([&] { return alice_socket->held_descriptions() > 0; }, 5s));
        EXPECT_FALSE(test_util::wait_until([&] { return alice_heard.counts().resumed > 0; }, 300ms))
            << "The old connected ICE transport must not complete a resume before its restart SDP";
        alice_socket->hold_descriptions(false);
        ASSERT_TRUE(test_util::wait_until([&] { return alice_heard.counts().resumed > 0; }, 20s)) << server.log();
        const auto check_voice = [&](LiveKitClient& listener) {
            // Screen audio must not mask a silent microphone after a reconnect.
            listener.set_sound("alice", Kind::Screen, 1.0f, true);
            const auto microphone = std::to_string(livekit::MICROPHONE);
            const auto frames = [&] { return bob_heard.audio.by_mid()[microphone].frames; };
            const auto before = frames();
            ASSERT_TRUE(test_util::wait_until([&] { return frames() >= before + 10; }, 10s))
                << bob_heard.errors() << server.log();
            for (int second = 0; second < 3; ++second) {
                SCOPED_TRACE(second);
                playout.reset();
                const auto start = frames();
                const auto initial = mixed_voice.total();
                std::this_thread::sleep_for(1s);
                auto mixed = mixed_voice.total();
                mixed.analyzed_samples -= initial.analyzed_samples;
                mixed.positive_crossings -= initial.positive_crossings;
                EXPECT_NEAR(mixed.estimated_frequency_hz(), 440, 35);
                EXPECT_GE(frames(), start + 50);
                EXPECT_GE(playout.audible_frames("mixed"), 50u);
                EXPECT_GT(playout.rms_dbfs("mixed"), -40);
            }
            listener.set_sound("alice", Kind::Screen, 1.0f, false);
        };
        const auto resumed_at = bob_heard.frame_count(livekit::SCREEN_SHARE);
        ASSERT_TRUE(
            test_util::wait_until([&] { return bob_heard.frame_count(livekit::SCREEN_SHARE) > resumed_at + 5; }, 20s))
            << alice_heard.errors() << server.log();
        alice.unpublish(livekit::CAMERA);
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.removed(alice_heard.sid(livekit::CAMERA)); }, 20s))
            << alice_heard.errors() << server.log();
        check_voice(bob);
        alice.disconnect();
        LiveKitClient alice_rejoined(alice_runtime, std::make_shared<TestSignalingSocket>(), alice_heard.callbacks());
        alice_rejoined.set_video_bitrate_mode(VideoBitrateMode::Adaptive);
        alice_rejoined.set_audio_processing({false, NoiseSuppression::Off, false});
        alice_rejoined.publish_microphone();
        alice_rejoined.publish_screen(screen, VideoCodec::Av1);
        alice_rejoined.publish_screen_audio();
        alice_rejoined.connect(server.url(), server.token("alice"));
        ASSERT_TRUE(test_util::wait_until(
            [&] { return alice_heard.counts().joins == 2 && alice_heard.counts().published == 7; },
            20s))
            << alice_heard.errors() << server.log();
        const auto rejoined_at = bob_heard.frame_count(livekit::SCREEN_SHARE);
        ASSERT_TRUE(
            test_util::wait_until([&] { return bob_heard.frame_count(livekit::SCREEN_SHARE) > rejoined_at + 5; }, 30s))
            << bob_heard.errors() << server.log();
        check_voice(bob);
        bob.disconnect();
        LiveKitClient bob_rejoined(bob_runtime, std::make_shared<TestSignalingSocket>(), bob_heard.callbacks());
        bob_rejoined.watch("alice", true);
        bob_rejoined.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.counts().joins == 2; }, 20s)) << server.log();
        const auto watcher_rejoined_at = bob_heard.frame_count(livekit::SCREEN_SHARE);
        ASSERT_TRUE(test_util::wait_until(
            [&] { return bob_heard.frame_count(livekit::SCREEN_SHARE) > watcher_rejoined_at + 5; },
            30s))
            << bob_heard.errors() << server.log();
        check_voice(bob_rejoined);
        EXPECT_TRUE(alice_heard.errors().empty()) << alice_heard.errors();
        EXPECT_TRUE(bob_heard.errors().empty()) << bob_heard.errors();
        alice_rejoined.disconnect();
        bob_rejoined.disconnect();
        ASSERT_TRUE(
            test_util::wait_until([&] { return !alice_runtime.sessions_open() && !bob_runtime.sessions_open(); }));
    }

    TEST(LiveKitIntegration, SustainedDecodedMediaAndScreenQuality) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        auto publisher_socket = std::make_shared<TestSignalingSocket>();
        auto receiver_socket = std::make_shared<TestSignalingSocket>();
        Heard sent, received;
        std::mutex quality_mutex;
        test_util::ReferenceFrameStore references(240);
        test_util::VideoQualityAccumulator quality(references, 640, 360);
        if (const auto directory = test_util::media_dump_dir())
            quality.enable_dump(*directory, "livekit_screen");
        std::atomic<bool> measuring{false};
        auto callbacks = received.callbacks();
        callbacks.on_video = [&](const auto& track, auto frame) {
            received.video(track, frame);
            const auto* decoded = std::get_if<DecodedVideoFrameView>(&frame);
            if (decoded && measuring && track.info.source() == livekit::SCREEN_SHARE) {
                std::scoped_lock lock(quality_mutex);
                quality.on_decoded(*decoded, std::chrono::steady_clock::now());
            }
        };
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config()),
            receiver_runtime(test_util::livekit_runtime_config());
        LiveKitClient publisher(publisher_runtime, publisher_socket, sent.callbacks());
        LiveKitClient receiver(receiver_runtime, receiver_socket, std::move(callbacks));
        publisher.connect(server.url(), server.token("alice"));
        receiver.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && received.counts().joins; }))
            << server.log();
        publisher.set_audio_processing({false, NoiseSuppression::Off, false});
        publisher.publish_microphone();
        ScreenCapture screen(publisher_runtime, {});
        CameraCapture camera({.ready = [] { return true; }});
        camera.request_start();
        ASSERT_TRUE(test_util::wait_until([&] { return camera.active(); }));
        publisher.publish_screen(screen, VideoCodec::Av1);
        publisher.publish_camera(camera);
        publisher.publish_screen_audio();
        receiver.watch("alice", true);
        std::jthread tones([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                (void) publisher_runtime.submit_recorded_audio_10ms(test_util::make_tone_frame(440, i));
                publisher_runtime.submit_system_audio_10ms(
                    test_util::interleave_stereo(test_util::make_tone_frame(880, i),
                                                 test_util::make_tone_frame(1320, i)));
                std::this_thread::sleep_until(start + (i + 1) * 10ms);
            }
        });
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (uint32_t i = 0; !stop.stop_requested(); ++i) {
                auto bgra = test_util::scrolling_text_frame(640, 360, i);
                test_util::encode_frame_marker(bgra, 640, 360, 640 * 4, i);
                const auto now = std::chrono::steady_clock::now();
                {
                    std::scoped_lock lock(quality_mutex);
                    references.add(i, test_util::bgra_to_i420(bgra, 640, 360, 640 * 4), now);
                }
                (void) screen.submit_bgra_frame(
                    bgra,
                    640,
                    360,
                    640 * 4,
                    std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count());
                std::this_thread::sleep_until(start + (i + 1) * 33333us);
            }
        });
        test_util::CameraFeed camera_frames([&](const auto& frame) { (void) camera.submit_frame(frame); },
                                            50,
                                            640,
                                            360);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return received.frame_count(livekit::SCREEN_SHARE) >= 90 &&
                       received.frame_count(livekit::CAMERA) >= 90 && received.audio.by_mid().size() == 2;
            },
            25s))
            << server.log();
        const auto before = stats(receiver);
        const auto audio_before = received.audio.by_mid();
        const auto publishing = stats(publisher);
        bool fixed_screen = false;
        bool microphone_feedback = false;
        for (const auto& stream : publishing.publisher.outbound) {
            const auto binding = publishing.published.find(stream.mid);
            if (binding != publishing.published.end() && binding->second == livekit::SCREEN_SHARE &&
                stream.packets_sent && stream.max_bitrate_bps) {
                EXPECT_EQ(stream.min_bitrate_bps, stream.max_bitrate_bps);
                fixed_screen = true;
            }
        }
        EXPECT_TRUE(fixed_screen);
        const auto screen_before = received.frame_count(livekit::SCREEN_SHARE);
        const auto camera_before = received.frame_count(livekit::CAMERA);
        measuring = true;
        const auto started = utils::MetricsClock::now();
        for (auto tick = driscord::client_config::kStatsInterval; tick < 10s;
             tick += driscord::client_config::kStatsInterval) {
            std::this_thread::sleep_until(started + tick);
            (void) stats(receiver);
            const auto sent_stats = stats(publisher);
            for (const auto& stream : sent_stats.publisher.outbound) {
                const auto binding = sent_stats.published.find(stream.mid);
                if (binding != sent_stats.published.end() && binding->second == livekit::MICROPHONE)
                    microphone_feedback |=
                        stream.remote_report_time.has_value() && stream.remote_fraction_lost.has_value();
            }
        }
        std::this_thread::sleep_until(started + 10s);
        measuring = false;
        const auto after = stats(receiver);
        EXPECT_TRUE(microphone_feedback);
        EXPECT_TRUE(test_util::gate_ge("livekit.screen.frames_10s",
                                       received.frame_count(livekit::SCREEN_SHARE) - screen_before,
                                       240));
        EXPECT_TRUE(test_util::gate_ge("livekit.camera.frames_10s",
                                       received.frame_count(livekit::CAMERA) - camera_before,
                                       240));
        for (const auto source : {livekit::MICROPHONE, livekit::SCREEN_SHARE_AUDIO}) {
            SCOPED_TRACE(source);
            const auto key = std::to_string(source);
            const auto audio = received.audio.by_mid().at(key);
            EXPECT_GE(audio.frames - audio_before.at(key).frames, 450u);
            EXPECT_NEAR(audio.estimated_frequency_hz(), source == livekit::MICROPHONE ? 440 : 880, 35);
        }
        unsigned video_tracks = 0;
        unsigned audio_tracks = 0;
        for (const auto& stream : after.subscriber.inbound) {
            const auto* previous = before.subscriber.find_inbound(stream.mid);
            ASSERT_NE(previous, nullptr);
            if (const auto* video = stream.video()) {
                ++video_tracks;
                ASSERT_NE(previous->video(), nullptr);
                const auto track = after.received.find(stream.mid);
                ASSERT_NE(track, after.received.end());
                if (track->second.info.source() == livekit::SCREEN_SHARE) {
                    EXPECT_GE(video->screen_playout_minimum, kScreenPlayoutStableMin);
                    EXPECT_LE(video->screen_playout_minimum, kScreenPlayoutUnstableMax);
                } else {
                    EXPECT_EQ(video->screen_playout_minimum, 0ms);
                }
                EXPECT_TRUE(test_util::gate_le("livekit.video.freeze_delta",
                                               video->freeze_count - previous->video()->freeze_count,
                                               0));
                EXPECT_GE(video->frames_decoded - previous->video()->frames_decoded, 240u);
            } else {
                ++audio_tracks;
                const auto& audio = std::get<InboundAudio>(stream.media);
                const auto& old_audio = std::get<InboundAudio>(previous->media);
                EXPECT_GE(audio.total_samples_duration_seconds - old_audio.total_samples_duration_seconds, 9.0);
            }
        }
        EXPECT_EQ(video_tracks, 2u);
        EXPECT_EQ(audio_tracks, 2u);
        {
            std::scoped_lock lock(quality_mutex);
            const auto report = quality.report();
            EXPECT_GE(report.compared_frames, 240u);
            EXPECT_TRUE(test_util::gate_ge("livekit.screen.psnr_mean", report.psnr_mean, 36));
            EXPECT_TRUE(test_util::gate_ge("livekit.screen.content_psnr_min", report.content_psnr_min, 28));
            EXPECT_TRUE(test_util::gate_ge("livekit.screen.ssim_mean", report.ssim_mean, 0.95));
            EXPECT_TRUE(test_util::gate_le("livekit.screen.marker_failure_ratio",
                                           double(report.undecodable_markers) /
                                               std::max(size_t{1}, report.compared_frames + report.undecodable_markers),
                                           0.05));
            EXPECT_TRUE(test_util::gate_le("livekit.screen.dropped_ratio",
                                           double(report.dropped_frames) /
                                               std::max(size_t{1}, report.compared_frames + report.dropped_frames),
                                           0.02));
        }
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();
        EXPECT_TRUE(received.errors().empty()) << received.errors();
    }

    struct CallPeer {
        using Controller = driscord::call::CallController;
        std::mutex mutex;
        std::map<std::string, driscord::call::ParticipantView> rows;
        std::vector<driscord::call::Phase> phases;
        std::map<Kind, size_t> frames;
        driscord::call::CallStatsSnapshot stats;
        test_util::DecodedToneProbe audio;
        std::shared_ptr<ObservedSocket> socket;
        std::unique_ptr<Controller> controller;
        std::atomic<LiveKitClient*> media{nullptr};
        std::atomic<int> camera_active{0};
        std::atomic<int> camera_paused{0};
        driscord::call::CallId id = 0;
        CallPeer(LiveKitServer& server, int identity, driscord::call::CallDelays delays = {.jitter = 0ms})
            : socket(std::make_shared<ObservedSocket>()) {
            Controller::Callbacks callbacks;
            callbacks.on_state_changed = [this](auto, const auto& phase, auto, auto, auto) {
                std::scoped_lock lock(mutex);
                phases.push_back(phase);
            };
            callbacks.on_participant_updated = [this](auto, auto row) {
                std::scoped_lock lock(mutex);
                rows[row.key] = row;
            };
            callbacks.on_participant_left = [this](auto, auto key) {
                std::scoped_lock lock(mutex);
                rows.erase(key);
            };
            callbacks.on_stats_changed = [this](auto, auto value) {
                std::scoped_lock lock(mutex);
                stats = value;
            };
            callbacks.on_token_needed = [this, &server, identity](auto call, auto request, auto) {
                controller->provide_token(
                    call,
                    request,
                    handlers::LiveKitToken{.url = server.url(), .token = server.token(std::to_string(identity))});
            };
            callbacks.media.on_frame = [this](Kind kind, const auto&, const auto&) {
                std::scoped_lock lock(mutex);
                ++frames[kind];
            };
            controller = std::make_unique<Controller>(
                [this](auto& runtime, auto cb) {
                    auto paused = std::move(cb.on_stream_paused);
                    cb.on_stream_paused = [this, paused](const LiveKitTrack& track, bool value) {
                        if (track.info.source() == livekit::CAMERA) {
                            if (value)
                                ++camera_paused;
                            else
                                ++camera_active;
                        }
                        paused(track, value);
                    };
                    auto client = std::make_unique<LiveKitClient>(runtime, socket, std::move(cb));
                    media = client.get();
                    return client;
                },
                std::move(callbacks),
                std::move(delays),
                driscord::call::CallJitter{},
                [this](auto samples, int rate, size_t channels) {
                    audio.observe("mixed", {samples, rate, channels, samples.size() / channels});
                });
            controller->media().audio().update_processing(
                [](auto& settings) { settings = {false, NoiseSuppression::Off, false}; });
            controller->media().audio().set_input_sensitivity(-90);
            id = controller->join(handlers::ServerId{1},
                                  handlers::ChannelId{1},
                                  handlers::User{.id = handlers::UserId{identity}});
        }
        ~CallPeer() { controller->shutdown(); }
        template<class Phase>
        size_t count() {
            std::scoped_lock lock(mutex);
            return std::ranges::count_if(phases,
                                         [](const auto& phase) { return std::holds_alternative<Phase>(phase); });
        }
        driscord::call::ParticipantView row(const std::string& key) {
            std::scoped_lock lock(mutex);
            return rows[key];
        }
        size_t frame_count(Kind kind) {
            std::scoped_lock lock(mutex);
            return frames[kind];
        }
    };

    TEST(LiveKitIntegration, CallControllersVoiceModesWatchPauseResumeAndDuplicateIdentity) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();
        // Make the reconnect transition visible even when loopback resumes before the notice delay.
        const driscord::call::CallDelays reconnect_delays{.jitter = 0ms, .resume_notice = 0ms};
        CallPeer alice(server, 1, reconnect_delays), bob(server, 2);
        ASSERT_TRUE(test_util::wait_until(
            [&] { return alice.count<driscord::call::Connected>() && bob.count<driscord::call::Connected>(); },
            15s))
            << server.log();
        ASSERT_TRUE(test_util::wait_until([&] { return bob.row("u:1").user.id == handlers::UserId{1}; }, 10s));
        test_util::PacedFeed tones(10ms, [&](size_t i) {
            (void) alice.controller->media().runtime().submit_recorded_audio_10ms(test_util::make_tone_frame(440, i));
            (void) bob.controller->media().runtime().submit_recorded_audio_10ms(test_util::make_tone_frame(660, i));
        });
        auto previous_audio = bob.audio.total();
        double voice_frequency = 0;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                const auto current = bob.audio.total();
                if (current.frames < previous_audio.frames + 80)
                    return false;
                auto voice = current;
                voice.positive_crossings -= previous_audio.positive_crossings;
                voice.analyzed_samples -= previous_audio.analyzed_samples;
                voice_frequency = voice.estimated_frequency_hz();
                previous_audio = current;
                return std::abs(voice_frequency - 440) <= 40;
            },
            20s))
            << "Voice frequency: " << voice_frequency << server.log();
        alice.controller->media().audio().toggle_mute();
        ASSERT_TRUE(test_util::wait_until([&] { return bob.row("u:1").voice == handlers::VoiceMode::Muted; }, 10s))
            << server.log();
        alice.controller->media().audio().toggle_deafen();
        ASSERT_TRUE(test_util::wait_until([&] { return bob.row("u:1").voice == handlers::VoiceMode::Deafened; }, 10s))
            << server.log();
        alice.controller->media().audio().toggle_deafen();
        alice.controller->media().audio().toggle_mute();
        ASSERT_TRUE(test_util::wait_until([&] { return bob.row("u:1").voice == handlers::VoiceMode::Active; }, 10s));
        bob.controller->set_viewport(bob.id, {1, driscord::call::TileKind::Participant, "u:1", 640, 360});
        bob.controller->set_viewport(bob.id, {2, driscord::call::TileKind::Stream, "u:1", 640, 360});
        auto& camera = alice.controller->media().camera();
        camera.request_start();
        test_util::CameraFeed camera_frames([&](const auto& frame) { (void) camera.submit_frame(frame); },
                                            20,
                                            640,
                                            360);
        ASSERT_TRUE(test_util::wait_until([&] { return bob.frame_count(Kind::Camera) > 5; }, 25s)) << server.log();
        ScreenCapture screen(alice.controller->media().runtime(), {});
        alice.media.load()->publish_screen(screen, VideoCodec::Av1);
        std::jthread screen_frames([&](std::stop_token stop) {
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                auto frame = test_util::make_bgra_frame(640, 360, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) screen.submit_bgra_frame(frame, 640, 360, 640 * 4, us);
                std::this_thread::sleep_for(66ms);
            }
        });
        ASSERT_TRUE(test_util::wait_until([&] { return driscord::call::streaming(bob.row("u:1").stream); }, 10s));
        EXPECT_EQ(bob.frame_count(Kind::Screen), 0u);
        bob.controller->watch(bob.id, "u:1", driscord::call::WatchChange::Switch);
        ASSERT_TRUE(test_util::wait_until([&] { return bob.frame_count(Kind::Screen) > 5; }, 25s)) << server.log();
        driscord::media::ScreenStreamStats own_stats;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                own_stats = alice.controller->screen_stats("u:1");
                return own_stats.outgoing && own_stats.video.transmitting && own_stats.video.width > 0 &&
                       !own_stats.video.encoder.empty() && own_stats.measured_kbps > 0;
            },
            10s))
            << server.log();
        EXPECT_EQ(own_stats.video.codec, "video/AV1");
        EXPECT_EQ(own_stats.video.source_width, 640U);
        EXPECT_EQ(own_stats.video.source_height, 360U);
        ASSERT_TRUE(
            test_util::wait_until([&] { return alice.controller->screen_stats("u:1").video.width == 640; }, 10s));
        for (const auto [viewport_width, viewport_height] : {std::pair{160, 90}, std::pair{640, 360}}) {
            SCOPED_TRACE(viewport_width);
            const auto before = bob.frame_count(Kind::Screen);
            bob.controller->set_viewport(bob.id,
                                         {2, driscord::call::TileKind::Stream, "u:1", viewport_width, viewport_height});
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    return bob.frame_count(Kind::Screen) >= before + 5 &&
                           alice.controller->screen_stats("u:1").video.width == 640;
                },
                15s))
                << "The screen sender must keep its full resolution while the viewer resizes";
        }
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return bob.camera_active.load() > 0 && bob.frame_count(Kind::Camera) >= 100 &&
                       bob.frame_count(Kind::Screen) >= 60;
            },
            20s))
            << server.log();
        livekit::SignalRequest simulation;
        simulation.mutable_simulate()->set_subscriber_bandwidth(1);
        ASSERT_TRUE(bob.socket->send(simulation.SerializeAsString()));
        ASSERT_TRUE(test_util::wait_until([&] { return bob.row("u:1").camera_paused; }, 20s))
            << "media PAUSED events: " << bob.camera_paused.load() << server.log();
        const auto paused_at = bob.frame_count(Kind::Camera);
        const auto voice_at = bob.audio.total().frames;
        std::this_thread::sleep_for(1s);
        EXPECT_GE(bob.audio.total().frames - voice_at, 40u);
        simulation.mutable_simulate()->set_subscriber_bandwidth(100'000'000);
        ASSERT_TRUE(bob.socket->send(simulation.SerializeAsString()));
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !bob.row("u:1").camera_paused && bob.frame_count(Kind::Camera) > paused_at + 5; },
            20s))
            << server.log();
        simulation.mutable_simulate()->set_subscriber_bandwidth(0);
        ASSERT_TRUE(bob.socket->send(simulation.SerializeAsString()));
        alice.socket->close();
        ASSERT_TRUE(test_util::wait_until([&] { return alice.count<driscord::call::Connected>() >= 2; }, 20s))
            << server.log();
        EXPECT_EQ(alice.socket->joins.load(), 1);
        EXPECT_GE(alice.socket->resumes.load(), 1);
        const auto resumed_at = bob.frame_count(Kind::Screen);
        ASSERT_TRUE(test_util::wait_until([&] { return bob.frame_count(Kind::Screen) > resumed_at + 3; }, 20s));
        bob.socket->fail_resumes = true;
        bob.socket->close();
        ASSERT_TRUE(
            test_util::wait_until([&] { return bob.socket->joins >= 2 && bob.count<driscord::call::Connected>() >= 2; },
                                  25s))
            << "An exhausted resume budget must obtain a new token and rejoin" << server.log();
        EXPECT_GE(bob.socket->resumes.load(), 2);
        const auto rejoined_at = bob.frame_count(Kind::Screen);
        ASSERT_TRUE(test_util::wait_until([&] { return bob.frame_count(Kind::Screen) > rejoined_at + 5; }, 20s))
            << "The full rejoin must preserve the viewer's watch intent" << server.log();
        bob.socket->fail_resumes = false;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(bob.mutex);
                return bob.stats.last_rtt_ms && bob.stats.remote_tracks >= 1;
            },
            20s));
        CallPeer replacement(server, 1);
        ASSERT_TRUE(test_util::wait_until([&] { return alice.count<driscord::call::Ended>(); }, 15s)) << server.log();
        {
            std::scoped_lock lock(alice.mutex);
            EXPECT_EQ(std::get<driscord::call::Ended>(alice.phases.back()).why,
                      driscord::call::EndReason::SessionReplaced);
        }
        ASSERT_TRUE(test_util::wait_until([&] { return replacement.count<driscord::call::Connected>(); }, 15s));
        bob.controller->leave(bob.id);
    }

    struct PlayoutMonitor {
        using Clock = std::chrono::steady_clock;
        using Tone = std::complex<double>;

        std::mutex mutex;
        std::vector<int16_t> buf;
        Clock::time_point last_callback{};
        Clock::time_point longest_silence_end{};
        Clock::duration max_gap{};
        std::chrono::milliseconds silent{}, max_silent{};
        int overlaps = 0;
        int duplicates = 0;
        int repeated_blocks = 0;
        int primary_windows = 0;
        int standby_windows = 0;
        bool measuring = false;
        bool released = false;
        bool primary_interrupted = false;
        std::array<Tone, 2> previous{};

        static Tone tone(std::span<const int16_t> mono, int rate, double hz) {
            const double n = static_cast<double>(mono.size());
            const double w = 2.0 * std::numbers::pi * hz / rate;
            Tone sum{};
            for (size_t i = 0; i < mono.size(); ++i) {
                const double t = static_cast<double>(i);
                const double hann = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * t / n));
                sum += (mono[i] * hann) * std::polar(1.0, -w * t);
            }
            return sum * (4.0 / n); // Peak amplitude after Hann coherent gain.
        }

        static double db(Tone value) {
            return 20.0 * std::log10(std::max(1.0, std::abs(value)) / (32768.0 * std::numbers::sqrt2));
        }

        void
        observe(std::span<const int16_t> samples, int rate, size_t channels, Clock::time_point now = Clock::now()) {
            if (!channels || rate < 100 || samples.empty())
                return;
            std::scoped_lock lock(mutex);
            if (measuring)
                max_gap = std::max(max_gap, now - last_callback);
            last_callback = now;
            const size_t block = static_cast<size_t>(rate / 100);
            for (size_t i = 0; i < samples.size(); i += channels) buf.push_back(samples[i]);
            while (buf.size() >= 2 * block) {
                const std::span<const int16_t> window(buf.data(), 2 * block);
                const auto primary = db(tone(window, rate, 440));
                const auto standby = db(tone(window, rate, 880));
                if (!released)
                    primary_windows = primary > -30 && standby < -40 ? primary_windows + 1 : 0;
                else
                    standby_windows = standby > -30 && primary < -40 ? standby_windows + 1 : 0;
                if (measuring) {
                    if (!released && !primary_windows)
                        primary_interrupted = true;

                    // A clean cut can put both tones in one window, but never in one 10 ms render block.
                    const auto tail = window.last(block);
                    const std::array current{tone(tail, rate, 440), tone(tail, rate, 880)};
                    silent = std::max(db(current[0]), db(current[1])) < -40 ? silent + 10ms : 0ms;
                    if (silent > max_silent) {
                        max_silent = silent;
                        longest_silence_end = now;
                    }
                    if (silent == 0ms && std::ranges::equal(window.first(block), tail))
                        ++repeated_blocks;
                    if (db(current[0]) > -32 && db(current[1]) > -32) {
                        // A phase step during NetEq time scaling spreads energy into the other bin.
                        // Confirm that both tones are present within the same half of this block.
                        const auto mixed = [rate](std::span<const int16_t> half) {
                            return db(tone(half, rate, 440)) > -32 && db(tone(half, rate, 880)) > -32;
                        };
                        if (mixed(tail.first(block / 2)) || mixed(tail.last(block / 2)))
                            ++overlaps;
                    }
                    for (size_t k = 0; k < current.size(); ++k) {
                        // Project onto the phase expected one block later. A coherent copy adds 6 dB
                        // in this bin alone. Also catch a doubled first block against the source peak.
                        const auto expected =
                            previous[k] * std::polar(1.0, 2 * std::numbers::pi * (k ? 880 : 440) / 100);
                        if (std::abs(current[k]) > 1.7 * 12'000 ||
                            (std::abs(current[k]) > 1.4 * 12'000 && db(expected) > -25 &&
                             (current[k] / expected).real() > 1.75))
                            ++duplicates;
                    }
                    previous = current;
                }
                buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(block));
            }
        }
    };

    TEST(MigrationPlayout, SeparatesSilenceStallsCoherentCopiesAndDistinctTones) {
        PlayoutMonitor monitor;
        auto now = PlayoutMonitor::Clock::now();
        monitor.last_callback = now;
        monitor.measuring = true;
        for (size_t i = 0; i < 16; ++i) {
            auto frame = test_util::make_tone_frame(440, i, i >= 5 ? 0 : 9'000);
            if (i == 3 || i == 4) {
                const auto extra = test_util::make_tone_frame(i == 3 ? 440 : 880, i, 9'000);
                for (size_t j = 0; j < frame.size(); ++j) frame[j] += extra[j];
            }
            now += i == 4 ? 101ms : 10ms;
            monitor.observe(frame, 48'000, 1, now);
            if (i == 3) {
                EXPECT_EQ(monitor.duplicates, 1);
                EXPECT_EQ(monitor.overlaps, 0);
            }
        }
        EXPECT_EQ(monitor.max_gap, 101ms);
        EXPECT_EQ(monitor.max_silent, 110ms);
        EXPECT_EQ(monitor.duplicates, 1);
        EXPECT_EQ(monitor.overlaps, 1);

        auto stepped = test_util::make_tone_frame(880, 16);
        for (auto& sample : std::span(stepped).last(stepped.size() / 2)) sample = -sample;
        monitor.observe(stepped, 48'000, 1, now + 10ms);
        EXPECT_EQ(monitor.overlaps, 1);
        const auto repeated = test_util::make_tone_frame(440, 17);
        monitor.observe(repeated, 48'000, 1, now + 20ms);
        monitor.observe(repeated, 48'000, 1, now + 30ms);
        EXPECT_EQ(monitor.repeated_blocks, 1);
    }

    TEST(LiveKitIntegration, MigrationKeepsWatchedScreenUntilStandbyDecodes) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer server, other;
        ASSERT_TRUE(server.start(binary)) << server.log();
        ASSERT_TRUE(other.start(binary)) << other.log();
        Heard sent_a, sent_b;
        WebRtcRuntime runtime_a(test_util::livekit_runtime_config()), runtime_b(test_util::livekit_runtime_config());
        ScreenCapture screen_a(runtime_a, {}), screen_b(runtime_b, {});
        LiveKitClient a(runtime_a, std::make_shared<TestSignalingSocket>(), sent_a.callbacks());
        LiveKitClient b(runtime_b, std::make_shared<TestSignalingSocket>(), sent_b.callbacks());
        a.connect(server.url(), server.token("10", "screen"));
        b.connect(other.url(), other.token("10", "screen"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent_a.counts().joins && sent_b.counts().joins; }))
            << server.log();
        a.publish_screen(screen_a, VideoCodec::Av1);
        b.publish_screen(screen_b, VideoCodec::Av1);
        a.publish_screen_audio();
        b.publish_screen_audio();
        test_util::PacedFeed audio(10ms, [&](size_t i) {
            const auto low = test_util::make_tone_frame(440, i);
            const auto high = test_util::make_tone_frame(880, i);
            runtime_a.submit_system_audio_10ms(test_util::interleave_stereo(low, low));
            runtime_b.submit_system_audio_10ms(test_util::interleave_stereo(high, high));
        });
        std::atomic<bool> send_b{false};
        constexpr auto frame_period = 66ms;
        test_util::PacedFeed video(frame_period, [&](size_t i) {
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
            auto submit = [&](ScreenCapture& capture, int width, int height) {
                const auto frame = test_util::make_bgra_frame(width, height, 70, i);
                (void) capture.submit_bgra_frame(frame, width, height, width * 4, us);
            };
            // Different full resolutions identify which connection supplied each displayed frame.
            submit(screen_a, 640, 360);
            if (send_b)
                submit(screen_b, 320, 180);
        });

        utils::DelayedWorker worker;
        test_util::DecodedToneProbe standby_audio;
        PlayoutMonitor output;
        std::atomic<uint64_t> connected{0};
        std::atomic<bool> streaming{false}, decoded_b{false}, early_switch{false}, removed{false};
        std::atomic<int> frames_a{0}, frames_b{0};
        std::atomic<int64_t> last_a_ms{0}, first_b_ms{0}, last_b_ms{0}, return_a_ms{0};
        driscord::call::Session::Callbacks callbacks;
        callbacks.on_connected = [&](uint64_t attempt, std::optional<int64_t>) {
            if (connected && connected != attempt && !decoded_b)
                early_switch = true;
            connected = attempt;
        };
        callbacks.on_participant_updated = [&](const auto& row) {
            if (row.key == "u:10")
                streaming = driscord::call::streaming(row.stream);
        };
        callbacks.media.on_frame_removed = [&](Kind kind, const auto& key) {
            if (kind == Kind::Screen && key == "u:10")
                removed = true;
        };
        callbacks.media.on_frame = [&](Kind kind, const auto& key, const VideoFrameView& frame) {
            if (kind != Kind::Screen || key != "u:10")
                return;
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
            const auto width = std::visit([](const auto& view) { return view.width; }, frame);
            if (width == 640) {
                if (frames_b && !return_a_ms)
                    return_a_ms = now;
                last_a_ms = now;
                ++frames_a;
            } else if (width == 320) {
                if (!frames_b)
                    first_b_ms = now;
                last_b_ms = now;
                ++frames_b;
            }
        };
        driscord::call::Session viewer(
            worker,
            std::move(callbacks),
            [&](auto samples, auto rate, auto channels) { output.observe(samples, rate, channels); },
            [&](WebRtcRuntime& runtime, LiveKitPort::Callbacks cbs) {
                if (connected) {
                    cbs.on_video = [&, deliver = std::move(cbs.on_video)](const LiveKitTrack& track,
                                                                          VideoFrameView frame) {
                        if (track.identity == "10" && track.info.source() == livekit::SCREEN_SHARE)
                            decoded_b = true;
                        deliver(track, std::move(frame));
                    };
                    cbs.on_audio = [&, deliver = std::move(cbs.on_audio)](const LiveKitTrack& track,
                                                                          DecodedAudioFrameView frame) {
                        standby_audio.observe(track.info.sid(), frame);
                        deliver(track, frame);
                    };
                }
                return std::make_unique<LiveKitClient>(runtime,
                                                       std::make_shared<TestSignalingSocket>(),
                                                       std::move(cbs));
            });
        uint64_t initial = 0, migration = 0;
        worker.run_and_wait([&] {
            viewer.media().audio().load({.notification_volume = 0});
            initial = viewer.connect({.url = server.url(), .token = server.token("20", "screen")}, {});
        });
        ASSERT_TRUE(test_util::wait_until([&] { return connected == initial && streaming; }, 15s)) << server.log();
        worker.run_and_wait([&] {
            viewer.set_viewport({1, driscord::call::TileKind::Stream, "u:10", 640, 360});
            viewer.watch("u:10", driscord::call::WatchChange::Switch);
        });
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(output.mutex);
                return frames_a >= 5 && output.primary_windows >= 25;
            },
            15s))
            << sent_a.errors() << server.log();
        {
            std::scoped_lock lock(output.mutex);
            output.measuring = true;
            output.released = true;
        }
        worker.run_and_wait(
            [&] { migration = viewer.migrate({.url = other.url(), .token = other.token("20", "screen")}, {}); });
        ASSERT_TRUE(standby_audio.wait_for_frames(10, 10s)) << sent_b.errors() << other.log();
        const int before = frames_a;
        ASSERT_TRUE(test_util::wait_until([&] { return frames_a >= before + 8; }, 3s))
            << "Audio is ready but the old screen must keep playing until the new one decodes";
        EXPECT_EQ(connected.load(), initial);
        EXPECT_FALSE(decoded_b);
        send_b = true;
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(output.mutex);
                return connected == migration && frames_b >= 5 && output.standby_windows >= 25;
            },
            10s))
            << sent_b.errors() << server.log();
        EXPECT_FALSE(early_switch);
        EXPECT_FALSE(removed);
        RecordProperty("screen_frame_interval_ms", std::to_string(first_b_ms - last_a_ms));
        EXPECT_GE(first_b_ms - last_a_ms, 0);
        EXPECT_LT(first_b_ms - last_a_ms, 2 * frame_period.count());
        {
            std::scoped_lock lock(output.mutex);
            output.primary_windows = 0;
            output.released = false;
        }
        worker.run_and_wait(
            [&] { migration = viewer.migrate({.url = server.url(), .token = server.token("20", "screen")}, {}); });
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(output.mutex);
                return connected == migration && return_a_ms && output.primary_windows >= 25;
            },
            15s))
            << sent_a.errors() << server.log();
        EXPECT_FALSE(removed);
        RecordProperty("screen_return_interval_ms", std::to_string(return_a_ms - last_b_ms));
        EXPECT_GE(return_a_ms - last_b_ms, 0);
        EXPECT_LT(return_a_ms - last_b_ms, 2 * frame_period.count());
        {
            std::scoped_lock lock(output.mutex);
            RecordProperty("screen_audio_max_silence_ms", std::to_string(output.max_silent.count()));
            EXPECT_EQ(output.max_silent, 0ms);
            EXPECT_EQ(output.overlaps, 0);
            EXPECT_EQ(output.duplicates, 0);
            EXPECT_EQ(output.repeated_blocks, 0);
            EXPECT_LE(output.max_gap, 100ms);
        }
        worker.run_and_wait([&] { viewer.disconnect(); });
    }

    TEST(LiveKitIntegration, MigrationBothParticipantsMoveBetweenTwoServersAndBack) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        LiveKitServer a, b;
        ASSERT_TRUE(a.start(binary)) << a.log();
        ASSERT_TRUE(b.start(binary)) << b.log();
        struct Caller {
            std::string identity;
            utils::DelayedWorker worker;
            PlayoutMonitor output;
            std::atomic<uint64_t> connected{0};
            PlayoutMonitor::Clock::time_point handoff;
            driscord::call::Session session{
                worker,
                {.on_connected =
                     [this](uint64_t id, auto) {
                         std::scoped_lock lock(output.mutex);
                         handoff = PlayoutMonitor::Clock::now();
                         output.primary_windows = 0;
                         connected = id;
                     }},
                [this](auto samples, auto rate, auto channels) { output.observe(samples, rate, channels); },
                [](auto& runtime, auto callbacks) {
                    return std::make_unique<LiveKitClient>(runtime,
                                                           std::make_shared<TestSignalingSocket>(),
                                                           std::move(callbacks));
                }};
            uint64_t expected = 0;

            void join(const LiveKitServer& server) {
                worker.run_and_wait([&] {
                    handlers::LiveKitToken token{.url = server.url(), .token = server.token(identity, "both")};
                    if (!expected) {
                        session.media().audio().load(
                            {.notification_volume = 0, .processing = {false, NoiseSuppression::Off, false}});
                        expected = session.connect(token, {});
                    } else
                        expected = session.migrate(token, {});
                });
            }

            bool receiving() {
                std::scoped_lock lock(output.mutex);
                return connected == expected && output.primary_windows >= 30;
            }
        };
        Caller alice{.identity = "10"}, bob{.identity = "20"};
        test_util::PacedFeed voices(10ms, [&](size_t i) {
            const auto samples = test_util::make_tone_frame(440, i);
            (void) alice.session.media().runtime().submit_recorded_audio_10ms(samples);
            (void) bob.session.media().runtime().submit_recorded_audio_10ms(samples);
        });
        for (auto* server : {&a, &b, &a}) {
            alice.join(*server);
            bob.join(*server);
            ASSERT_TRUE(test_util::wait_until([&] { return alice.receiving() && bob.receiving(); }, 20s))
                << server->log();
            for (auto* caller : {&alice, &bob}) {
                auto& output = caller->output;
                std::scoped_lock lock(output.mutex);
                output.measuring = true;
                RecordProperty("caller_" + caller->identity + "_max_silence_ms",
                               std::to_string(output.max_silent.count()));
                EXPECT_EQ(output.max_silent, 0ms) << "Silence ended relative to handoff at "
                                                  << std::chrono::duration_cast<std::chrono::milliseconds>(
                                                         output.longest_silence_end - caller->handoff);
                EXPECT_EQ(output.duplicates, 0);
                EXPECT_EQ(output.repeated_blocks, 0);
                EXPECT_LE(output.max_gap, 100ms);
            }
        }
        for (auto* caller : {&alice, &bob}) caller->worker.run_and_wait([&] { caller->session.disconnect(); });
    }

    TEST(LiveKitIntegration, MigrationReadinessNoDoubleAudioAndIndependentMaintenance) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty()) {
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8";
        }
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();

        // 1) Independent periodic media maintenance (without ever calling take_stats) +
        //    LiveKitClient::ready_for_handoff tied to actual SDP negotiation on add/remove publication.
        {
            class GatedPublishSocket final : public SignalingSocket {
            public:
                ~GatedPublishSocket() override { inner_.close(); }
                std::expected<void, std::string>
                open(const std::string& url, const std::string& token, Handlers handlers) override {
                    {
                        std::scoped_lock lock(state_->mutex);
                        state_->on_binary = handlers.on_binary;
                    }
                    Handlers wrapped = std::move(handlers);
                    wrapped.on_binary = [state = state_](const std::string& bytes) {
                        livekit::SignalResponse response;
                        if (response.ParseFromString(bytes) && response.has_track_published() &&
                            response.track_published().track().source() == livekit::CAMERA) {
                            std::scoped_lock lock(state->mutex);
                            if (state->hold_camera_ack) {
                                state->held.push_back(bytes);
                                return;
                            }
                        }
                        std::function<void(const std::string&)> deliver;
                        {
                            std::scoped_lock lock(state->mutex);
                            deliver = state->on_binary;
                        }
                        if (deliver)
                            deliver(bytes);
                    };
                    return inner_.open(url, token, std::move(wrapped));
                }
                bool send(const std::string& bytes) override { return inner_.send(bytes); }
                void close() override { inner_.close(); }
                void hold_camera_ack() {
                    std::scoped_lock lock(state_->mutex);
                    state_->hold_camera_ack = true;
                }
                size_t held_count() {
                    std::scoped_lock lock(state_->mutex);
                    return state_->held.size();
                }
                void release() {
                    std::vector<std::string> pending;
                    std::function<void(const std::string&)> deliver;
                    {
                        std::scoped_lock lock(state_->mutex);
                        state_->hold_camera_ack = false;
                        pending.swap(state_->held);
                        deliver = state_->on_binary;
                    }
                    if (deliver) {
                        for (const auto& bytes : pending) deliver(bytes);
                    }
                }

            private:
                struct State {
                    std::mutex mutex;
                    bool hold_camera_ack = false;
                    std::vector<std::string> held;
                    std::function<void(const std::string&)> on_binary;
                };
                std::shared_ptr<State> state_ = std::make_shared<State>();
                TestSignalingSocket inner_;
            };

            Heard alice_heard, bob_heard;
            WebRtcRuntime alice_runtime(test_util::livekit_runtime_config());
            WebRtcRuntime bob_runtime(test_util::livekit_runtime_config());
            auto alice_socket = std::make_shared<GatedPublishSocket>();
            LiveKitClient alice(alice_runtime, alice_socket, alice_heard.callbacks());
            LiveKitClient bob(bob_runtime, std::make_shared<TestSignalingSocket>(), bob_heard.callbacks());
            alice.connect(server.url(), server.token("alice", "maint-room"));
            bob.connect(server.url(), server.token("bob", "maint-room"));
            ASSERT_TRUE(test_util::wait_until([&] { return alice_heard.counts().joins && bob_heard.counts().joins; }))
                << server.log();

            alice.publish_microphone();
            ASSERT_TRUE(test_util::wait_until([&] { return alice.ready_for_handoff({livekit::MICROPHONE}); }, 15s))
                << server.log();

            CameraCapture::Callbacks camera_cbs;
            camera_cbs.ready = [] { return true; };
            CameraCapture camera(std::move(camera_cbs));
            camera.request_start();
            ASSERT_TRUE(test_util::wait_until([&] { return camera.active(); }));
            test_util::CameraFeed cam_feed([&](const CameraFrameView& frame) { camera.submit_frame(frame); },
                                           42,
                                           320,
                                           180,
                                           30);

            // Adding camera publication invalidates handoff readiness deterministically until SDP completes.
            alice_socket->hold_camera_ack();
            alice.publish_camera(camera);
            ASSERT_TRUE(test_util::wait_until([&] { return alice_socket->held_count() >= 1; }, 15s)) << server.log();
            EXPECT_FALSE(alice.ready_for_handoff({livekit::MICROPHONE, livekit::CAMERA}));
            EXPECT_FALSE(alice.ready_for_handoff({livekit::MICROPHONE}));
            alice_socket->release();
            ASSERT_TRUE(
                test_util::wait_until([&] { return alice.ready_for_handoff({livekit::MICROPHONE, livekit::CAMERA}); },
                                      15s))
                << server.log();

            // Removing camera publication completes renegotiation cleanly before handoff is ready again.
            alice.unpublish(livekit::CAMERA);
            ASSERT_TRUE(test_util::wait_until([&] { return alice.ready_for_handoff({livekit::MICROPHONE}); }, 15s))
                << server.log();
            cam_feed.stop();
            camera.request_stop();

            // Screen share + viewer without EVER calling bob.take_stats():
            // background schedule_maintenance() must adapt screen_playout on its own,
            // observed via read-only get_stats() with bounded waits and RAII PacedFeed.
            ScreenCapture screen(alice_runtime, {});
            alice.publish_screen(screen, VideoCodec::Av1);
            test_util::PacedFeed screen_feed(33ms, [&](size_t i) {
                auto frame = test_util::make_bgra_frame(640, 360, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) screen.submit_bgra_frame(frame, 640, 360, 640 * 4, us);
            });
            bob.watch("alice", true);
            ASSERT_TRUE(test_util::wait_until([&] { return bob_heard.frame_count(livekit::SCREEN_SHARE) >= 20; }, 20s))
                << server.log();
            bool playout_adapted = false;
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    auto promise = std::make_shared<std::promise<LiveKitPort::Stats>>();
                    auto future = promise->get_future();
                    bob.get_stats([promise](LiveKitPort::Stats s) { promise->set_value(std::move(s)); });
                    if (future.wait_for(3s) != std::future_status::ready)
                        return false;
                    const auto stats = future.get();
                    for (const auto& stream : stats.subscriber.inbound) {
                        if (const auto* video = std::get_if<InboundVideo>(&stream.media)) {
                            if (video->screen_playout_minimum >= kScreenPlayoutStableMin) {
                                playout_adapted = true;
                                return true;
                            }
                        }
                    }
                    return false;
                },
                15s))
                << "Background maintenance must update screen playout without stats polling";
            EXPECT_TRUE(playout_adapted);

            // Disconnecting must invalidate any cached maintenance snapshot in take_stats().
            alice.disconnect();
            bob.disconnect();
            {
                auto promise = std::make_shared<std::promise<LiveKitPort::Stats>>();
                auto future = promise->get_future();
                alice.take_stats([promise](LiveKitPort::Stats s) { promise->set_value(std::move(s)); });
                ASSERT_EQ(future.wait_for(3s), std::future_status::ready);
                const auto after_close = future.get();
                EXPECT_TRUE(after_close.published.empty());
                EXPECT_TRUE(after_close.publisher.outbound.empty());
                EXPECT_FALSE(after_close.collected_at.has_value());
            }
        }

        // 1b) Standby readiness MUST require subscriber SDP negotiation (not just publisher):
        //     withhold standby subscriber offers while publisher connects and transmits audio to peer_b,
        //     verify Session does NOT promote standby or close primary across the 350ms media fallback,
        //     then release the held offer and verify handoff + primary closure.
        {
            class TrackedCloseSocket final : public SignalingSocket {
            public:
                explicit TrackedCloseSocket(std::atomic<bool>& closed_flag)
                    : closed_(closed_flag) {}
                ~TrackedCloseSocket() override { inner_.close(); }
                std::expected<void, std::string>
                open(const std::string& url, const std::string& token, Handlers handlers) override {
                    return inner_.open(url, token, std::move(handlers));
                }
                bool send(const std::string& bytes) override { return inner_.send(bytes); }
                void close() override {
                    closed_ = true;
                    inner_.close();
                }

            private:
                std::atomic<bool>& closed_;
                TestSignalingSocket inner_;
            };

            class HeldSubscriberOfferSocket final : public SignalingSocket {
            public:
                ~HeldSubscriberOfferSocket() override { inner_.close(); }
                std::expected<void, std::string>
                open(const std::string& url, const std::string& token, Handlers handlers) override {
                    {
                        std::scoped_lock lock(state_->mutex);
                        state_->on_binary = handlers.on_binary;
                    }
                    Handlers wrapped = std::move(handlers);
                    wrapped.on_binary = [state = state_](const std::string& bytes) {
                        livekit::SignalResponse response;
                        if (response.ParseFromString(bytes) && response.has_offer()) {
                            std::scoped_lock lock(state->mutex);
                            if (state->hold_offers) {
                                state->held_offers.push_back(bytes);
                                return;
                            }
                        }
                        std::function<void(const std::string&)> deliver;
                        {
                            std::scoped_lock lock(state->mutex);
                            deliver = state->on_binary;
                        }
                        if (deliver)
                            deliver(bytes);
                    };
                    return inner_.open(url, token, std::move(wrapped));
                }
                bool send(const std::string& bytes) override { return inner_.send(bytes); }
                void close() override { inner_.close(); }
                size_t held_count() {
                    std::scoped_lock lock(state_->mutex);
                    return state_->held_offers.size();
                }
                void release_offers() {
                    std::vector<std::string> pending;
                    std::function<void(const std::string&)> deliver;
                    {
                        std::scoped_lock lock(state_->mutex);
                        state_->hold_offers = false;
                        pending.swap(state_->held_offers);
                        deliver = state_->on_binary;
                    }
                    if (deliver) {
                        for (const auto& bytes : pending) deliver(bytes);
                    }
                }

            private:
                struct State {
                    std::mutex mutex;
                    bool hold_offers = true;
                    std::vector<std::string> held_offers;
                    std::function<void(const std::string&)> on_binary;
                };
                std::shared_ptr<State> state_ = std::make_shared<State>();
                // Declare inner_ last so its destructor joins the reader thread before state_ is destroyed.
                TestSignalingSocket inner_;
            };

            Heard peer_a_heard, peer_b_heard;
            WebRtcRuntime peer_a_rt(test_util::livekit_runtime_config());
            WebRtcRuntime peer_b_rt(test_util::livekit_runtime_config());
            LiveKitClient peer_a(peer_a_rt, std::make_shared<TestSignalingSocket>(), peer_a_heard.callbacks());
            LiveKitClient peer_b(peer_b_rt, std::make_shared<TestSignalingSocket>(), peer_b_heard.callbacks());
            peer_a.connect(server.url(), server.token("30", "hold-a"));
            peer_b.connect(server.url(), server.token("30", "hold-b"));
            ASSERT_TRUE(test_util::wait_until([&] {
                return peer_a_heard.counts().joins && peer_b_heard.counts().joins;
            })) << server.log();
            peer_a.publish_microphone();
            peer_b.publish_microphone();

            utils::DelayedWorker worker;
            std::atomic<uint64_t> connected_attempt{0};
            std::atomic<bool> primary_closed{false};
            std::atomic<int> created{0};
            auto held_socket = std::make_shared<HeldSubscriberOfferSocket>();
            driscord::call::Session::Callbacks session_cbs;
            session_cbs.on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt = attempt; };
            driscord::call::Session session(
                worker,
                std::move(session_cbs),
                [](auto, auto, auto) {},
                [&](WebRtcRuntime& rt, LiveKitPort::Callbacks cbs) {
                    const int idx = created.fetch_add(1);
                    std::shared_ptr<SignalingSocket> sock =
                        idx == 0   ? std::static_pointer_cast<SignalingSocket>(
                                         std::make_shared<TrackedCloseSocket>(primary_closed))
                        : idx == 1 ? std::static_pointer_cast<SignalingSocket>(held_socket)
                                   : std::static_pointer_cast<SignalingSocket>(std::make_shared<TestSignalingSocket>());
                    return std::make_unique<LiveKitClient>(rt, std::move(sock), std::move(cbs));
                });

            test_util::PacedFeed hold_tones(10ms, [&](size_t i) {
                (void) peer_a_rt.submit_recorded_audio_10ms(test_util::make_tone_frame(440, i));
                (void) peer_b_rt.submit_recorded_audio_10ms(test_util::make_tone_frame(880, i));
                (void) session.media().runtime().submit_recorded_audio_10ms(test_util::make_tone_frame(660, i));
            });

            uint64_t initial = 0;
            worker.run_and_wait([&] {
                initial =
                    session.connect(handlers::LiveKitToken{.url = server.url(), .token = server.token("32", "hold-a")},
                                    {});
            });
            ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == initial; }, 20s))
                << server.log();

            uint64_t mig = 0;
            worker.run_and_wait([&] {
                mig =
                    session.migrate(handlers::LiveKitToken{.url = server.url(), .token = server.token("32", "hold-b")},
                                    {});
            });
            // Prove standby publisher is fully negotiated & transmitting RTP audio packets to peer_b
            // while standby's subscriber offer is held.
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    if (held_socket->held_count() < 1)
                        return false;
                    auto promise = std::make_shared<std::promise<LiveKitPort::Stats>>();
                    auto future = promise->get_future();
                    peer_b.get_stats([promise](LiveKitPort::Stats s) { promise->set_value(std::move(s)); });
                    if (future.wait_for(3s) != std::future_status::ready)
                        return false;
                    const auto stats = future.get();
                    return std::ranges::any_of(stats.subscriber.inbound,
                                               [](const auto& stream) { return stream.packets_received > 0; });
                },
                15s))
                << server.log();
            // Even past the 350ms media fallback, standby must NOT promote and primary must remain open!
            EXPECT_FALSE(
                test_util::wait_until([&] { return connected_attempt.load() == mig || primary_closed.load(); }, 700ms));
            EXPECT_EQ(connected_attempt.load(), initial);
            EXPECT_FALSE(primary_closed.load());

            held_socket->release_offers();
            ASSERT_TRUE(
                test_util::wait_until([&] { return connected_attempt.load() == mig && primary_closed.load(); }, 20s))
                << server.log();

            worker.run_and_wait([&] { session.disconnect(); });
            peer_a.disconnect();
            peer_b.disconnect();
        }

        // 2) Real PCM playout during live migration: primary plays 440Hz, standby room has 880Hz.
        //    Hold standby microphone TrackPublishedResponse while standby's subscriber actively receives 880Hz audio,
        //    verifying zero 880Hz leak and continued 440Hz playout pre-promotion, plus zero double-audio
        //    overlap across handoff. Repeat with no standby microphone until after SDP is ready.
        for (const bool delayed : {false, true}) {
            SCOPED_TRACE(delayed ? "delayed microphone" : "held publisher acknowledgement");
            const auto room_a = delayed ? "late-a" : "mig-a";
            const auto room_b = delayed ? "late-b" : "mig-b";

            class HeldCloseSocket final : public SignalingSocket {
            public:
                std::expected<void, std::string>
                open(const std::string& url, const std::string& token, Handlers handlers) override {
                    return inner.open(url, token, std::move(handlers));
                }
                bool send(const std::string& bytes) override { return inner.send(bytes); }
                void close() override {
                    if (!closing.exchange(true))
                        timed_out = release.get_future().wait_for(5s) != std::future_status::ready;
                    inner.close();
                }

                std::promise<void> release;
                std::atomic<bool> closing{false};
                std::atomic<bool> timed_out{false};
                TestSignalingSocket inner;
            };

            class HeldTrackPublishedSocket final : public SignalingSocket {
            public:
                ~HeldTrackPublishedSocket() override { inner_.close(); }
                std::expected<void, std::string>
                open(const std::string& url, const std::string& token, Handlers handlers) override {
                    {
                        std::scoped_lock lock(state_->mutex);
                        state_->on_binary = handlers.on_binary;
                    }
                    Handlers wrapped = std::move(handlers);
                    wrapped.on_binary = [state = state_](const std::string& bytes) {
                        livekit::SignalResponse msg;
                        if (msg.ParseFromString(bytes) &&
                            msg.message_case() == livekit::SignalResponse::kTrackPublished) {
                            std::scoped_lock lock(state->mutex);
                            if (state->hold) {
                                state->held.push_back(bytes);
                                return;
                            }
                        }
                        std::function<void(const std::string&)> deliver;
                        {
                            std::scoped_lock lock(state->mutex);
                            deliver = state->on_binary;
                        }
                        if (deliver)
                            deliver(bytes);
                    };
                    return inner_.open(url, token, std::move(wrapped));
                }
                bool send(const std::string& bytes) override { return inner_.send(bytes); }
                void close() override { inner_.close(); }
                size_t held_count() {
                    std::scoped_lock lock(state_->mutex);
                    return state_->held.size();
                }
                void release() {
                    std::vector<std::string> pending;
                    std::function<void(const std::string&)> deliver;
                    {
                        std::scoped_lock lock(state_->mutex);
                        state_->hold = false;
                        pending.swap(state_->held);
                        deliver = state_->on_binary;
                    }
                    if (deliver) {
                        for (const auto& bytes : pending) deliver(bytes);
                    }
                }

            private:
                struct State {
                    std::mutex mutex;
                    bool hold = true;
                    std::vector<std::string> held;
                    std::function<void(const std::string&)> on_binary;
                };
                std::shared_ptr<State> state_ = std::make_shared<State>();
                // Declare inner_ last so its destructor joins the reader thread before state_ is destroyed.
                TestSignalingSocket inner_;
            };

            Heard alice_a_heard, alice_b_heard;
            WebRtcRuntime alice_a_rt(test_util::livekit_runtime_config());
            WebRtcRuntime alice_b_rt(test_util::livekit_runtime_config());
            LiveKitClient alice_a(alice_a_rt, std::make_shared<TestSignalingSocket>(), alice_a_heard.callbacks());
            LiveKitClient alice_b(alice_b_rt, std::make_shared<TestSignalingSocket>(), alice_b_heard.callbacks());
            alice_a.connect(server.url(), server.token("10", room_a));
            alice_b.connect(server.url(), server.token("10", room_b));
            ASSERT_TRUE(test_util::wait_until([&] {
                return alice_a_heard.counts().joins && alice_b_heard.counts().joins;
            })) << server.log();
            alice_a.set_audio_processing({false, NoiseSuppression::Off, false});
            alice_b.set_audio_processing({false, NoiseSuppression::Off, false});
            alice_a.publish_microphone();
            if (!delayed)
                alice_b.publish_microphone();
            test_util::PacedFeed tones(10ms, [&](size_t i) {
                (void) alice_a_rt.submit_recorded_audio_10ms(test_util::make_tone_frame(440, i));
                (void) alice_b_rt.submit_recorded_audio_10ms(test_util::make_tone_frame(880, i));
            });

            PlayoutMonitor monitor;

            utils::DelayedWorker worker;
            std::atomic<uint64_t> connected_attempt{0};
            std::atomic<int> client_index{0};
            test_util::DecodedToneProbe standby_tone;
            std::atomic<bool> standby_ready{false};
            auto primary_gate = std::make_shared<HeldCloseSocket>();
            auto standby_gate = std::make_shared<HeldTrackPublishedSocket>();
            if (delayed)
                standby_gate->release();
            driscord::call::Session::Callbacks session_cbs;
            session_cbs.on_connected = [&](uint64_t attempt, std::optional<int64_t>) { connected_attempt = attempt; };
            driscord::call::Session bob_session(
                worker,
                std::move(session_cbs),
                [&](std::span<const int16_t> samples, int rate, size_t channels) {
                    monitor.observe(samples, rate, channels);
                },
                [&](WebRtcRuntime& rt, LiveKitPort::Callbacks cbs) {
                    const int idx = client_index.fetch_add(1);
                    if (idx == 0)
                        return std::make_unique<LiveKitClient>(rt, primary_gate, std::move(cbs));
                    if (idx == 1) {
                        cbs.on_ready = [ready = std::move(cbs.on_ready), &standby_ready] {
                            standby_ready = true;
                            if (ready)
                                ready();
                        };
                        auto prev_audio = std::move(cbs.on_audio);
                        cbs.on_audio = [prev_audio = std::move(prev_audio),
                                        &standby_tone](const LiveKitTrack& track, DecodedAudioFrameView frame) {
                            if (track.info.source() == livekit::MICROPHONE)
                                standby_tone.observe(track.info.sid(), frame);
                            if (prev_audio)
                                prev_audio(track, frame);
                        };
                        return std::make_unique<LiveKitClient>(rt, standby_gate, std::move(cbs));
                    }
                    return std::make_unique<LiveKitClient>(rt, std::make_shared<TestSignalingSocket>(), std::move(cbs));
                });

            uint64_t initial = 0;
            worker.run_and_wait([&] {
                // Keep the channel-join chime out of the measured voice spectrum.
                bob_session.media().audio().set_notification_volume(0);
                initial = bob_session.connect(
                    handlers::LiveKitToken{.url = server.url(), .token = server.token("20", room_a)},
                    {});
            });
            ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == initial; }, 20s))
                << server.log();
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    std::scoped_lock lock(monitor.mutex);
                    if (monitor.primary_windows < 29)
                        return false;
                    monitor.measuring = true;
                    return true;
                },
                15s))
                << server.log();

            uint64_t mig = 0;
            worker.run_and_wait([&] {
                mig = bob_session.migrate(
                    handlers::LiveKitToken{.url = server.url(), .token = server.token("20", room_b)},
                    {});
            });
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    if (delayed)
                        return standby_ready.load();
                    return standby_gate->held_count() >= 1 && standby_tone.total().frames >= 25;
                },
                20s))
                << server.log();
            const auto standby_before = standby_tone.total();
            if (!delayed)
                EXPECT_NEAR(standby_before.estimated_frequency_hz(), 880.0, 60.0);
            // Cross the old 350 ms fallback with uninterrupted primary playout.
            {
                std::scoped_lock lock(monitor.mutex);
                monitor.primary_windows = 0;
            }
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    std::scoped_lock lock(monitor.mutex);
                    return monitor.primary_windows >= 59;
                },
                5s))
                << server.log();
            if (delayed)
                EXPECT_EQ(standby_tone.total().frames, 0u);
            else
                EXPECT_GT(standby_tone.total().frames, standby_before.frames);
            EXPECT_EQ(connected_attempt.load(), initial);
            EXPECT_FALSE(primary_gate->closing);
            {
                std::scoped_lock lock(monitor.mutex);
                EXPECT_FALSE(monitor.primary_interrupted);
                monitor.released = true;
            }
            if (delayed)
                alice_b.publish_microphone();
            else
                standby_gate->release();
            ASSERT_TRUE(test_util::wait_until([&] { return primary_gate->closing.load(); }, 15s)) << server.log();
            const bool heard_before_close = test_util::wait_until(
                [&] {
                    std::scoped_lock lock(monitor.mutex);
                    return monitor.standby_windows >= 29;
                },
                2s);
            primary_gate->release.set_value();
            ASSERT_TRUE(heard_before_close) << "New tone must play before old connection teardown finishes";
            ASSERT_FALSE(primary_gate->timed_out);
            ASSERT_TRUE(test_util::wait_until([&] { return connected_attempt.load() == mig; }, 20s)) << server.log();
            if (delayed) {
                {
                    std::scoped_lock lock(monitor.mutex);
                    monitor.released = false;
                    monitor.primary_windows = 0;
                }
                worker.run_and_wait([&] {
                    mig = bob_session.migrate(
                        handlers::LiveKitToken{.url = server.url(), .token = server.token("20", room_a)},
                        {});
                });
                ASSERT_TRUE(test_util::wait_until(
                    [&] {
                        std::scoped_lock lock(monitor.mutex);
                        return connected_attempt.load() == mig && monitor.primary_windows >= 29;
                    },
                    15s))
                    << server.log();
            }
            {
                std::scoped_lock lock(monitor.mutex);
                RecordProperty(delayed ? "delayed_max_silence_ms" : "warm_max_silence_ms",
                               std::to_string(monitor.max_silent.count()));
                EXPECT_LE(monitor.max_gap, 100ms) << "Rendered audio callback stalled";
                EXPECT_EQ(monitor.max_silent, 0ms) << "Both rendered tones went silent";
                EXPECT_EQ(monitor.overlaps, 0) << "Primary and standby played simultaneously";
                EXPECT_EQ(monitor.duplicates, 0) << "Coherent duplicate playout";
                EXPECT_EQ(monitor.repeated_blocks, 0) << "Repeated rendered audio block";
            }

            worker.run_and_wait([&] { bob_session.disconnect(); });
            alice_a.disconnect();
            alice_b.disconnect();
        }
    }

    bool server_advertises_hybrid_tile(const Heard& heard) {
        if (heard.joins.empty())
            return false;
        const auto& codecs = heard.joins.back().enabled_publish_codecs();
        return std::ranges::any_of(codecs, [](const auto& codec) {
            return std::ranges::equal(codec.mime(),
                                      std::string_view("video/hybridtile1"),
                                      [](unsigned char a, unsigned char b) { return std::tolower(a) == b; });
        });
    }

    std::vector<uint8_t> make_static_ui_bgra(int width, int height) {
        std::vector<uint8_t> bgra(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 255u);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                uint8_t* px =
                    bgra.data() + (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
                // Crisp high-contrast UI panel in top-left quadrant (128x128) with 1px lines and solid blocks
                if (x < 256 && y < 256) {
                    const bool border = (x % 32 == 0) || (y % 16 == 0);
                    const bool glyph = ((x / 4 + y / 4) % 2 == 0) && (x >= 32 && x < 160 && y >= 32 && y < 160);
                    px[0] = border ? 0x18u : (glyph ? 0xE8u : 0x20u); // B
                    px[1] = border ? 0xC0u : (glyph ? 0xF0u : 0x24u); // G
                    px[2] = border ? 0x40u : (glyph ? 0xF8u : 0x28u); // R
                    px[3] = 0xFFu;                                    // A
                } else {
                    px[0] = 0x30u;
                    px[1] = 0x28u;
                    px[2] = 0x20u;
                    px[3] = 0xFFu;
                }
            }
        }
        return bgra;
    }

    bool bgra_region_byte_exact(const std::vector<uint8_t>& expected,
                                int expected_stride,
                                const std::vector<uint8_t>& actual,
                                int actual_stride,
                                int rx,
                                int ry,
                                int rw,
                                int rh) {
        if (actual.empty() || actual_stride < (rx + rw) * 4)
            return false;
        for (int y = ry; y < ry + rh; ++y) {
            const uint8_t* e = expected.data() + static_cast<size_t>(y) * static_cast<size_t>(expected_stride) +
                               static_cast<size_t>(rx) * 4u;
            const uint8_t* a = actual.data() + static_cast<size_t>(y) * static_cast<size_t>(actual_stride) +
                               static_cast<size_t>(rx) * 4u;
            for (int x = 0; x < rw; ++x) {
                if (e[x * 4 + 0] != a[x * 4 + 0] || e[x * 4 + 1] != a[x * 4 + 1] || e[x * 4 + 2] != a[x * 4 + 2])
                    return false;
            }
        }
        return true;
    }

    class StripHybridTileJoinSocket final : public SignalingSocket {
    public:
        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override {
            auto wrapped = std::move(handlers);
            auto inner_message = std::move(wrapped.on_binary);
            wrapped.on_binary = [inner = std::move(inner_message)](std::string bytes) {
                livekit::SignalResponse response;
                if (response.ParseFromString(bytes) && response.has_join()) {
                    auto* join = response.mutable_join();
                    google::protobuf::RepeatedPtrField<livekit::Codec> filtered;
                    for (const auto& codec : join->enabled_publish_codecs()) {
                        const bool is_hybrid =
                            std::ranges::equal(codec.mime(),
                                               std::string_view("video/hybridtile1"),
                                               [](unsigned char a, unsigned char b) { return std::tolower(a) == b; });
                        if (!is_hybrid)
                            *filtered.Add() = codec;
                    }
                    join->mutable_enabled_publish_codecs()->Swap(&filtered);
                    bytes = response.SerializeAsString();
                }
                if (inner)
                    inner(std::move(bytes));
            };
            return socket_.open(url, token, std::move(wrapped));
        }

        bool send(const std::string& bytes) override {
            livekit::SignalRequest request;
            if (request.ParseFromString(bytes) && request.has_add_track()) {
                for (const auto& codec : request.add_track().simulcast_codecs()) {
                    if (std::ranges::equal(codec.codec(),
                                           std::string_view("hybridtile1"),
                                           [](unsigned char a, unsigned char b) { return std::tolower(a) == b; })) {
                        saw_hybrid_add_track = true;
                    }
                }
            }
            return socket_.send(bytes);
        }

        void close() override { socket_.close(); }

        std::atomic<bool> saw_hybrid_add_track{false};

    private:
        TestSignalingSocket socket_;
    };

    TEST(LiveKitIntegration, HybridTileNativeViewerNegotiatesAndMatchesStaticUiByteExact) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();

        Heard sent, viewer_heard;
        std::mutex bgra_mutex;
        std::vector<uint8_t> latest_bgra;
        int latest_stride = 0;
        size_t bgra_frames = 0;

        auto viewer_cb = viewer_heard.callbacks();
        auto base_video = viewer_cb.on_video;
        viewer_cb.on_video = [&](const LiveKitTrack& track, const VideoFrameView& frame) {
            if (base_video)
                base_video(track, frame);
            if (track.info.source() == livekit::SCREEN_SHARE) {
                if (const auto* bgra = std::get_if<BgraVideoFrameView>(&frame)) {
                    std::scoped_lock lock(bgra_mutex);
                    latest_stride = bgra->stride;
                    latest_bgra.assign(bgra->data,
                                       bgra->data +
                                           static_cast<size_t>(bgra->stride) * static_cast<size_t>(bgra->height));
                    ++bgra_frames;
                }
            }
        };

        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime viewer_runtime(test_util::livekit_runtime_config());
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient viewer(viewer_runtime, std::make_shared<TestSignalingSocket>(), std::move(viewer_cb));
        publisher.connect(server.url(), server.token("alice"));
        viewer.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && viewer_heard.counts().joins; }))
            << server.log();
        if (!server_advertises_hybrid_tile(sent)) {
            publisher.disconnect();
            viewer.disconnect();
            GTEST_SKIP() << "LiveKit server does not advertise video/HYBRIDTILE1";
        }

        constexpr int width = 640, height = 360, fps = 15;
        const auto ui_frame = make_static_ui_bgra(width, height);
        ScreenCapture capture(publisher_runtime, {}, fps);
        publisher.publish_screen(capture, VideoCodec::HybridTile);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(ui_frame, width, height, width * 4, us);
                std::this_thread::sleep_until(start + (i + 1) * 66'667us);
            }
        });

        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); })) << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(bgra_mutex);
                return bgra_frames >= 3 && decoded_screen(stats(viewer), sid, "video/HYBRIDTILE1") &&
                       bgra_region_byte_exact(ui_frame, width * 4, latest_bgra, latest_stride, 0, 0, 256, 256);
            },
            30s))
            << sent.errors() << viewer_heard.errors() << server.log();
        EXPECT_TRUE(encoded_screen_frames(stats(publisher), "video/H264").empty())
            << "H.264 backup must remain off when only native HYBRIDTILE1 viewers watch";

        frames.request_stop();
        frames.join();
        publisher.disconnect();
        viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !publisher_runtime.sessions_open() && !viewer_runtime.sessions_open(); }));
    }

    TEST(LiveKitIntegration, HybridTileOverloadedViewerSwitchesOnlyScreenVideoToH264) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();

        Heard sent, received;
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime viewer_runtime(test_util::livekit_runtime_config());
        ScreenCapture capture(publisher_runtime, {}, 20);
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        std::atomic<int> fallback_notified{0};
        auto viewer_callbacks = received.callbacks();
        viewer_callbacks.on_hybrid_tile_fallback = [&] { fallback_notified.fetch_add(1, std::memory_order_relaxed); };
        LiveKitClient viewer(viewer_runtime, std::make_shared<TestSignalingSocket>(), std::move(viewer_callbacks));
        publisher.connect(server.url(), server.token("alice"));
        viewer.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && received.counts().joins; }))
            << sent.errors() << received.errors() << server.log();
        if (!server_advertises_hybrid_tile(sent))
            GTEST_SKIP() << "LiveKit server does not advertise video/HYBRIDTILE1";

        viewer.watch("alice", true);
        publisher.publish_screen(capture, VideoCodec::HybridTile);
        publisher.publish_screen_audio();
        test_util::PacedFeed frames(50ms, [&](size_t i) {
            const auto frame = test_util::make_bgra_frame(640, 360, 70, i);
            (void) capture.submit_bgra_frame(frame, 640, 360, 640 * 4, (i + 1) * 50'000);
        });
        test_util::PacedFeed tones(10ms, [&](size_t i) {
            const auto tone = test_util::make_tone_frame(440, i);
            publisher_runtime.submit_system_audio_10ms(test_util::interleave_stereo(tone, tone));
        });
        ASSERT_TRUE(test_util::wait_until([&] {
            return !sent.sid(livekit::SCREEN_SHARE).empty() && !sent.sid(livekit::SCREEN_SHARE_AUDIO).empty();
        })) << sent.errors()
            << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        const auto audio_sid = sent.sid(livekit::SCREEN_SHARE_AUDIO);
        ASSERT_TRUE(test_util::wait_until([&] { return decoded_screen(stats(viewer), sid, "video/HYBRIDTILE1"); }, 30s))
            << sent.errors() << received.errors() << server.log();
        ASSERT_TRUE(received.audio.wait_for_frames(20, 10s)) << received.errors() << server.log();
        EXPECT_EQ(fallback_notified.load(), 0);

        // Inject the overload decision, keeping both WebRTC peers and all signaling real.
        detail::LiveKitClientTestAccess::retry_screen_with_h264(viewer, sid);
        ASSERT_TRUE(test_util::wait_until([&] { return decoded_screen(stats(viewer), sid, "video/H264"); }, 30s))
            << sent.errors() << received.errors() << server.log();
        EXPECT_TRUE(received.removed(sid));
        const auto switched_at = received.frame_count(livekit::SCREEN_SHARE);
        ASSERT_TRUE(test_util::wait_until([&] {
            return received.frame_count(livekit::SCREEN_SHARE) >= switched_at + 5;
        })) << received.errors()
            << server.log();
        ASSERT_TRUE(test_util::wait_until([&] { return fallback_notified.load() == 1; }, 10s))
            << received.errors() << server.log();
        EXPECT_TRUE(received.audio.wait_for_frames(received.audio.total().frames + 20, 10s));
        EXPECT_FALSE(received.removed(audio_sid));
        EXPECT_EQ(received.counts().joins, 1U);
        EXPECT_EQ(received.counts().resumed, 0U);
        EXPECT_TRUE(received.errors().empty()) << received.errors();
        EXPECT_TRUE(sent.errors().empty()) << sent.errors();

        frames.stop();
        tones.stop();
        publisher.disconnect();
        viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !publisher_runtime.sessions_open() && !viewer_runtime.sessions_open(); }));
    }

    TEST(LiveKitIntegration, HybridTileSetAvoidOnAlreadyNegotiatedViewerSwitchesInPlace) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();

        Heard sent, received;
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime viewer_runtime(test_util::livekit_runtime_config());
        ScreenCapture capture(publisher_runtime, {}, 20);
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient viewer(viewer_runtime, std::make_shared<TestSignalingSocket>(), received.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        viewer.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && received.counts().joins; }))
            << sent.errors() << received.errors() << server.log();
        if (!server_advertises_hybrid_tile(sent))
            GTEST_SKIP() << "LiveKit server does not advertise video/HYBRIDTILE1";

        viewer.watch("alice", true);
        publisher.publish_screen(capture, VideoCodec::HybridTile);
        test_util::PacedFeed frames(50ms, [&](size_t i) {
            const auto frame = test_util::make_bgra_frame(640, 360, 70, i);
            (void) capture.submit_bgra_frame(frame, 640, 360, 640 * 4, (i + 1) * 50'000);
        });
        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); }))
            << sent.errors() << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        ASSERT_TRUE(test_util::wait_until([&] { return decoded_screen(stats(viewer), sid, "video/HYBRIDTILE1"); }, 30s))
            << sent.errors() << received.errors() << server.log();

        // Simulate standby already negotiated on HYBRIDTILE1 receiving set_avoid_hybrid_tile(true) mid-migration.
        viewer.set_avoid_hybrid_tile(true);
        ASSERT_TRUE(test_util::wait_until([&] { return decoded_screen(stats(viewer), sid, "video/H264"); }, 30s))
            << sent.errors() << received.errors() << server.log();
        ASSERT_TRUE(test_util::wait_until([&] { return viewer.ready_for_handoff({}); }, 10s))
            << sent.errors() << received.errors() << server.log();

        frames.stop();
        publisher.disconnect();
        viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !publisher_runtime.sessions_open() && !viewer_runtime.sessions_open(); }));
    }

    TEST(LiveKitIntegration, HybridTileSettledFallbackAlsoReconcilesConcurrentScreen) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();

        Heard sent_a, sent_b, received;
        WebRtcRuntime pub_a_rt(test_util::livekit_runtime_config());
        WebRtcRuntime pub_b_rt(test_util::livekit_runtime_config());
        WebRtcRuntime viewer_rt(test_util::livekit_runtime_config());
        ScreenCapture cap_a(pub_a_rt, {}, 20);
        ScreenCapture cap_b(pub_b_rt, {}, 20);
        LiveKitClient pub_a(pub_a_rt, std::make_shared<TestSignalingSocket>(), sent_a.callbacks());
        LiveKitClient pub_b(pub_b_rt, std::make_shared<TestSignalingSocket>(), sent_b.callbacks());
        LiveKitClient viewer(viewer_rt, std::make_shared<TestSignalingSocket>(), received.callbacks());
        pub_a.connect(server.url(), server.token("alice"));
        pub_b.connect(server.url(), server.token("carol"));
        viewer.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] {
            return sent_a.counts().joins && sent_b.counts().joins && received.counts().joins;
        })) << sent_a.errors()
            << sent_b.errors() << received.errors() << server.log();
        if (!server_advertises_hybrid_tile(sent_a))
            GTEST_SKIP() << "LiveKit server does not advertise video/HYBRIDTILE1";

        viewer.watch("alice", true);
        viewer.watch("carol", true);
        pub_a.publish_screen(cap_a, VideoCodec::HybridTile);
        pub_b.publish_screen(cap_b, VideoCodec::HybridTile);
        test_util::PacedFeed feed_a(50ms, [&](size_t i) {
            const auto frame = test_util::make_bgra_frame(640, 360, 70, i);
            (void) cap_a.submit_bgra_frame(frame, 640, 360, 640 * 4, (i + 1) * 50'000);
        });
        test_util::PacedFeed feed_b(50ms, [&](size_t i) {
            const auto frame = test_util::make_bgra_frame(640, 360, 140, i);
            (void) cap_b.submit_bgra_frame(frame, 640, 360, 640 * 4, (i + 1) * 50'000);
        });
        ASSERT_TRUE(test_util::wait_until([&] {
            return !sent_a.sid(livekit::SCREEN_SHARE).empty() && !sent_b.sid(livekit::SCREEN_SHARE).empty();
        })) << sent_a.errors()
            << sent_b.errors() << server.log();
        const auto sid_a = sent_a.sid(livekit::SCREEN_SHARE);
        const auto sid_b = sent_b.sid(livekit::SCREEN_SHARE);
        const auto decoded_track =
            [](const LiveKitClient::Stats& sample, const std::string& sid, std::string_view codec) {
                for (const auto& [mid, track] : sample.received) {
                    if (track.info.source() != livekit::SCREEN_SHARE || track.info.sid() != sid)
                        continue;
                    const auto* stream = sample.subscriber.find_inbound(mid);
                    return stream && stream->codec == codec && stream->video() && stream->video()->frames_decoded > 0;
                }
                return false;
            };
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                const auto s = stats(viewer);
                return decoded_track(s, sid_a, "video/HYBRIDTILE1") && decoded_track(s, sid_b, "video/HYBRIDTILE1");
            },
            30s))
            << sent_a.errors() << sent_b.errors() << received.errors() << server.log();

        // Trigger overload fallback on screen A only; once A settles on H.264, screen B is also reconciled to H.264.
        detail::LiveKitClientTestAccess::retry_screen_with_h264(viewer, sid_a);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                const auto s = stats(viewer);
                return decoded_track(s, sid_a, "video/H264") && decoded_track(s, sid_b, "video/H264");
            },
            30s))
            << sent_a.errors() << sent_b.errors() << received.errors() << server.log();

        feed_a.stop();
        feed_b.stop();
        pub_a.disconnect();
        pub_b.disconnect();
        viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !pub_a_rt.sessions_open() && !pub_b_rt.sessions_open() && !viewer_rt.sessions_open(); }));
    }

    TEST(LiveKitIntegration, HybridTileH264OnlyViewerTriggersBackupAfterIdle) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();

        Heard sent, h264_heard;
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        auto h264_config = test_util::livekit_runtime_config();
        h264_config.preferred_receive_codec = VideoCodec::H264;
        WebRtcRuntime h264_runtime(std::move(h264_config));
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient h264_viewer(h264_runtime, std::make_shared<TestSignalingSocket>(), h264_heard.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        h264_viewer.connect(server.url(), server.token("carol"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && h264_heard.counts().joins; }))
            << server.log();
        if (!server_advertises_hybrid_tile(sent)) {
            publisher.disconnect();
            h264_viewer.disconnect();
            GTEST_SKIP() << "LiveKit server does not advertise video/HYBRIDTILE1";
        }

        constexpr int width = 640, height = 360, fps = 15;
        ScreenCapture capture(publisher_runtime, {}, fps);
        publisher.publish_screen(capture, VideoCodec::HybridTile);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(width, height, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, width, height, width * 4, us);
                std::this_thread::sleep_until(start + (i + 1) * 66'667us);
            }
        });

        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); })) << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        // A late viewer needs H.264 after dynacast has already paused the primary encoder.
        const auto hybrid_has_bitrate = [&](bool active) {
            return std::ranges::any_of(stats(publisher).publisher.outbound, [&](const auto& stream) {
                return stream.codec == "video/HYBRIDTILE1" && stream.video() && stream.video()->frames_encoded > 0 &&
                       stream.max_bitrate_bps.has_value() == active;
            });
        };
        ASSERT_TRUE(test_util::wait_until([&] { return hybrid_has_bitrate(true); }, 10s, 100ms))
            << sent.errors() << server.log();
        ASSERT_TRUE(test_util::wait_until([&] { return hybrid_has_bitrate(false); }, 20s, 250ms))
            << sent.errors() << server.log();
        h264_viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return h264_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       decoded_screen(stats(h264_viewer), sid, "video/H264");
            },
            30s))
            << sent.errors() << h264_heard.errors() << server.log();

        frames.request_stop();
        frames.join();
        publisher.disconnect();
        h264_viewer.disconnect();
        ASSERT_TRUE(
            test_util::wait_until([&] { return !publisher_runtime.sessions_open() && !h264_runtime.sessions_open(); }));
    }

    TEST(LiveKitIntegration, HybridTileSimultaneousNativeAndH264ViewersBothOrders) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";

        for (const bool native_first : {true, false}) {
            SCOPED_TRACE(native_first ? "native_first" : "h264_first");
            LiveKitServer server;
            ASSERT_TRUE(server.start(binary)) << server.log();

            Heard sent, native_heard, h264_heard;
            WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
            WebRtcRuntime native_runtime(test_util::livekit_runtime_config());
            auto h264_config = test_util::livekit_runtime_config();
            h264_config.preferred_receive_codec = VideoCodec::H264;
            WebRtcRuntime h264_runtime(std::move(h264_config));
            LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
            LiveKitClient native_viewer(native_runtime,
                                        std::make_shared<TestSignalingSocket>(),
                                        native_heard.callbacks());
            LiveKitClient h264_viewer(h264_runtime, std::make_shared<TestSignalingSocket>(), h264_heard.callbacks());
            publisher.connect(server.url(), server.token("alice"));
            native_viewer.connect(server.url(), server.token("bob"));
            h264_viewer.connect(server.url(), server.token("carol"));
            ASSERT_TRUE(test_util::wait_until([&] {
                return sent.counts().joins && native_heard.counts().joins && h264_heard.counts().joins;
            })) << server.log();
            if (!server_advertises_hybrid_tile(sent)) {
                publisher.disconnect();
                native_viewer.disconnect();
                h264_viewer.disconnect();
                GTEST_SKIP() << "LiveKit server does not advertise video/HYBRIDTILE1";
            }

            constexpr int width = 640, height = 360, fps = 15;
            ScreenCapture capture(publisher_runtime, {}, fps);
            publisher.publish_screen(capture, VideoCodec::HybridTile);
            std::jthread frames([&](std::stop_token stop) {
                const auto start = std::chrono::steady_clock::now();
                for (size_t i = 0; !stop.stop_requested(); ++i) {
                    const auto frame = test_util::make_bgra_frame(width, height, 70, i);
                    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count();
                    (void) capture.submit_bgra_frame(frame, width, height, width * 4, us);
                    std::this_thread::sleep_until(start + (i + 1) * 66'667us);
                }
            });

            ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); }))
                << server.log();
            const auto sid = sent.sid(livekit::SCREEN_SHARE);

            if (native_first) {
                native_viewer.watch("alice", true);
                ASSERT_TRUE(test_util::wait_until(
                    [&] {
                        return native_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                               decoded_screen(stats(native_viewer), sid, "video/HYBRIDTILE1");
                    },
                    30s))
                    << sent.errors() << native_heard.errors() << server.log();
                h264_viewer.watch("alice", true);
            } else {
                h264_viewer.watch("alice", true);
                ASSERT_TRUE(test_util::wait_until(
                    [&] {
                        return h264_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                               decoded_screen(stats(h264_viewer), sid, "video/H264");
                    },
                    30s))
                    << sent.errors() << h264_heard.errors() << server.log();
                native_viewer.watch("alice", true);
            }

            const auto native_before = native_heard.frame_count(livekit::SCREEN_SHARE);
            const auto h264_before = h264_heard.frame_count(livekit::SCREEN_SHARE);
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    return native_heard.frame_count(livekit::SCREEN_SHARE) >= native_before + 5 &&
                           h264_heard.frame_count(livekit::SCREEN_SHARE) >= h264_before + 5 &&
                           decoded_screen(stats(native_viewer), sid, "video/HYBRIDTILE1") &&
                           decoded_screen(stats(h264_viewer), sid, "video/H264");
                },
                30s))
                << sent.errors() << native_heard.errors() << h264_heard.errors() << server.log();

            {
                std::scoped_lock lock(sent.mutex);
                std::set<std::string> published_sids;
                for (const auto& track : sent.published)
                    if (track.source() == livekit::SCREEN_SHARE)
                        published_sids.insert(track.sid());
                EXPECT_EQ(published_sids, std::set<std::string>{sid});
            }

            const auto removed_before = h264_heard.counts().removed;
            h264_viewer.watch("alice", false);
            ASSERT_TRUE(test_util::wait_until([&] { return h264_heard.counts().removed > removed_before; }, 20s))
                << server.log();

            auto previous = stats(publisher);
            auto unchanged_since = std::chrono::steady_clock::now();
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    const auto current = stats(publisher);
                    const auto backup_before = encoded_screen_frames(previous, "video/H264");
                    const auto backup_now = encoded_screen_frames(current, "video/H264");
                    if (backup_now.empty() || backup_now != backup_before)
                        unchanged_since = std::chrono::steady_clock::now();
                    const bool primary_advances = encoded_screen_frames(current, "video/HYBRIDTILE1") !=
                                                  encoded_screen_frames(previous, "video/HYBRIDTILE1");
                    previous = current;
                    return primary_advances && std::chrono::steady_clock::now() - unchanged_since >= 1500ms;
                },
                25s,
                250ms))
                << "H.264 backup did not stop after H.264 viewer left\n"
                << server.log();

            frames.request_stop();
            frames.join();
            publisher.disconnect();
            native_viewer.disconnect();
            h264_viewer.disconnect();
            ASSERT_TRUE(test_util::wait_until([&] {
                return !publisher_runtime.sessions_open() && !native_runtime.sessions_open() &&
                       !h264_runtime.sessions_open();
            }));
        }
    }

    TEST(LiveKitIntegration, HybridTileLateJoinStaticDesktopRecoversCrispUi) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server";
        const auto formats = webrtc::CreateBuiltinVideoEncoderFactory()->GetSupportedFormats();
        if (std::ranges::none_of(formats, [](const auto& format) { return format.name == "H264"; }))
            GTEST_SKIP() << "SDK built without H.264";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();

        Heard sent, early_heard, late_heard;
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime early_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime late_runtime(test_util::livekit_runtime_config());
        LiveKitClient publisher(publisher_runtime, std::make_shared<TestSignalingSocket>(), sent.callbacks());
        LiveKitClient early_viewer(early_runtime, std::make_shared<TestSignalingSocket>(), early_heard.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        early_viewer.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && early_heard.counts().joins; }))
            << server.log();
        if (!server_advertises_hybrid_tile(sent)) {
            publisher.disconnect();
            early_viewer.disconnect();
            GTEST_SKIP() << "LiveKit server does not advertise video/HYBRIDTILE1";
        }

        constexpr int width = 640, height = 360, fps = 15;
        const auto ui_frame = make_static_ui_bgra(width, height);
        ScreenCapture capture(publisher_runtime, {}, fps);
        publisher.publish_screen(capture, VideoCodec::HybridTile);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(ui_frame, width, height, width * 4, us);
                std::this_thread::sleep_until(start + (i + 1) * 66'667us);
            }
        });

        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); })) << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        early_viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                return early_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       decoded_screen(stats(early_viewer), sid, "video/HYBRIDTILE1");
            },
            30s))
            << sent.errors() << early_heard.errors() << server.log();

        std::mutex bgra_mutex;
        std::vector<uint8_t> late_bgra;
        int late_stride = 0;
        size_t late_frames = 0;
        auto late_cb = late_heard.callbacks();
        auto base_video = late_cb.on_video;
        late_cb.on_video = [&](const LiveKitTrack& track, const VideoFrameView& frame) {
            if (base_video)
                base_video(track, frame);
            if (track.info.source() == livekit::SCREEN_SHARE) {
                if (const auto* bgra = std::get_if<BgraVideoFrameView>(&frame)) {
                    std::scoped_lock lock(bgra_mutex);
                    late_stride = bgra->stride;
                    late_bgra.assign(bgra->data,
                                     bgra->data +
                                         static_cast<size_t>(bgra->stride) * static_cast<size_t>(bgra->height));
                    ++late_frames;
                }
            }
        };

        LiveKitClient late_viewer(late_runtime, std::make_shared<TestSignalingSocket>(), std::move(late_cb));
        late_viewer.watch("alice", true);
        late_viewer.connect(server.url(), server.token("dave"));
        ASSERT_TRUE(test_util::wait_until([&] { return late_heard.counts().joins > 0; }, 20s)) << server.log();
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(bgra_mutex);
                return late_frames >= 2 && decoded_screen(stats(late_viewer), sid, "video/HYBRIDTILE1") &&
                       bgra_region_byte_exact(ui_frame, width * 4, late_bgra, late_stride, 0, 0, 256, 256);
            },
            30s))
            << sent.errors() << late_heard.errors() << server.log();

        frames.request_stop();
        frames.join();
        publisher.disconnect();
        early_viewer.disconnect();
        late_viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until([&] {
            return !publisher_runtime.sessions_open() && !early_runtime.sessions_open() &&
                   !late_runtime.sessions_open();
        }));
    }

    TEST(LiveKitIntegration, HybridTileFallsBackOnOldServerWithoutEnabledPublishCodec) {
        const auto binary = env_var("DRISCORD_LIVEKIT_SERVER");
        if (binary.empty())
            GTEST_SKIP() << "Set DRISCORD_LIVEKIT_SERVER to livekit-server";
        LiveKitServer server;
        ASSERT_TRUE(server.start(binary)) << server.log();

        Heard sent, viewer_heard;
        WebRtcRuntime publisher_runtime(test_util::livekit_runtime_config());
        WebRtcRuntime viewer_runtime(test_util::livekit_runtime_config());
        auto stripped_socket = std::make_shared<StripHybridTileJoinSocket>();
        LiveKitClient publisher(publisher_runtime, stripped_socket, sent.callbacks());
        LiveKitClient viewer(viewer_runtime, std::make_shared<TestSignalingSocket>(), viewer_heard.callbacks());
        publisher.connect(server.url(), server.token("alice"));
        viewer.connect(server.url(), server.token("bob"));
        ASSERT_TRUE(test_util::wait_until([&] { return sent.counts().joins && viewer_heard.counts().joins; }))
            << server.log();

        constexpr int width = 640, height = 360, fps = 15;
        ScreenCapture capture(publisher_runtime, {}, fps);
        publisher.publish_screen(capture, VideoCodec::HybridTile);
        std::jthread frames([&](std::stop_token stop) {
            const auto start = std::chrono::steady_clock::now();
            for (size_t i = 0; !stop.stop_requested(); ++i) {
                const auto frame = test_util::make_bgra_frame(width, height, 70, i);
                const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
                (void) capture.submit_bgra_frame(frame, width, height, width * 4, us);
                std::this_thread::sleep_until(start + (i + 1) * 66'667us);
            }
        });

        ASSERT_TRUE(test_util::wait_until([&] { return !sent.sid(livekit::SCREEN_SHARE).empty(); })) << server.log();
        const auto sid = sent.sid(livekit::SCREEN_SHARE);
        viewer.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                const auto s = stats(viewer);
                return viewer_heard.frame_count(livekit::SCREEN_SHARE) >= 5 &&
                       (decoded_screen(s, sid, "video/AV1") || decoded_screen(s, sid, "video/H264"));
            },
            30s))
            << sent.errors() << viewer_heard.errors() << server.log();
        EXPECT_FALSE(stripped_socket->saw_hybrid_add_track.load())
            << "Must fall back before AddTrackRequest when server omits video/HYBRIDTILE1";

        frames.request_stop();
        frames.join();
        publisher.disconnect();
        viewer.disconnect();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return !publisher_runtime.sessions_open() && !viewer_runtime.sessions_open(); }));
    }
} // namespace
