#include "media/proxy_udp.hpp"

#include "api/environment/environment_factory.h"
#include "p2p/base/basic_packet_socket_factory.h"
#include "rtc_base/async_packet_socket.h"
#include "rtc_base/network/received_packet.h"
#include "rtc_base/thread.h"
#ifdef WEBRTC_WIN
#include "rtc_base/win32_socket_init.h"
#endif

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace std::string_literals;
    using webrtc::AsyncPacketSocket;
    using webrtc::Socket;
    using webrtc::SocketAddress;

    // Run the real TCP handshake and UDP relay on the network sequence. No external
    // service, DNS, or direct connection to an SFU is needed.
    class ProxyUdp : public testing::Test {
    protected:
#ifdef WEBRTC_WIN
        webrtc::WinsockInitializer winsock_;
#endif
        std::unique_ptr<webrtc::Thread> network = webrtc::Thread::CreateWithSocketServer();

        void SetUp() override { ASSERT_TRUE(network->Start()); }
        void TearDown() override { network->Stop(); }
    };

    template<typename Predicate>
    bool until(Predicate ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!ready()) {
            if (std::chrono::steady_clock::now() >= deadline || !webrtc::Thread::Current()->ProcessMessages(5))
                return false;
        }
        return true;
    }

    std::string read_exact(Socket& socket, std::size_t length) {
        std::string bytes(length, '\0');
        std::size_t count = 0;
        until([&] {
            const auto received = socket.Recv(bytes.data() + count, length - count, nullptr);
            if (received <= 0)
                return received == 0 || !socket.IsBlocking();
            count += static_cast<std::size_t>(received);
            return count == length;
        });
        bytes.resize(count);
        return bytes;
    }

    void send(Socket& socket, std::string_view bytes) {
        ASSERT_EQ(socket.Send(bytes.data(), bytes.size()), static_cast<int>(bytes.size()));
    }

    void send_to(AsyncPacketSocket& socket, std::string_view bytes, const SocketAddress& address) {
        ASSERT_EQ(socket.SendTo(bytes.data(), bytes.size(), address, {}), static_cast<int>(bytes.size()));
    }

    void round_trip(int family, bool authenticate) {
        auto& factory = *webrtc::Thread::Current()->socketserver();
        auto listener = factory.Create(AF_INET, SOCK_STREAM);
        const SocketAddress loopback("127.0.0.1", 0);
        ASSERT_NE(listener, nullptr);
        ASSERT_EQ(listener->Bind(loopback), 0);
        ASSERT_EQ(listener->Listen(1), 0);
        const auto env = webrtc::CreateEnvironment();
        webrtc::BasicPacketSocketFactory udp(&factory);
        auto relay = udp.CreateUdpSocket(env, loopback, 0, 0);
        auto stranger = udp.CreateUdpSocket(env, loopback, 0, 0);
        ASSERT_NE(relay, nullptr);
        ASSERT_NE(stranger, nullptr);

        CallProxy proxy;
        proxy.host = "127.0.0.1";
        proxy.port = listener->GetLocalAddress().port();
        if (authenticate) {
            proxy.username = "user";
            proxy.password = "pass";
        }
        const SocketAddress local(webrtc::GetAnyIP(family), 0);
        auto client = detail::proxy_udp_socket(factory, env, local, 0, 0, proxy);
        ASSERT_NE(client, nullptr);
        EXPECT_EQ(client->GetState(), AsyncPacketSocket::STATE_BINDING);
        const SocketAddress peer(family == AF_INET ? "127.0.0.1" : "::1", 7882);
        EXPECT_EQ(client->SendTo("test", 4, peer, {}), -1);

        int ready = 0;
        int closed = 0;
        client->SubscribeAddressReady(&ready, [&](AsyncPacketSocket* socket, const SocketAddress& address) {
            EXPECT_EQ(socket, client.get());
            EXPECT_EQ(address, client->GetLocalAddress());
            EXPECT_EQ(address.family(), family);
            EXPECT_NE(address.port(), 0);
            ++ready;
        });
        client->SubscribeCloseEvent(&closed, [&](AsyncPacketSocket*, int error) {
            EXPECT_NE(error, 0);
            ++closed;
        });

        std::unique_ptr<Socket> control;
        ASSERT_TRUE(until([&] {
            SocketAddress source;
            control.reset(listener->Accept(&source));
            return control != nullptr;
        }));
        ASSERT_EQ(read_exact(*control, 3), authenticate ? "\x05\x01\x02"s : "\x05\x01\x00"s);
        if (authenticate) {
            send(*control, "\x05\x02"s);
            ASSERT_EQ(read_exact(*control, 11), "\x01\x04user\x04pass"s);
            send(*control, "\x01\x00"s);
        } else {
            send(*control, "\x05\x00"s);
        }
        ASSERT_EQ(read_exact(*control, 10), "\x05\x03\x00\x01"s + std::string(6, '\0'));

        const auto port = relay->GetLocalAddress().port();
        auto response = "\x05\x00\x00\x01\x00\x00\x00\x00"s;
        response.push_back(static_cast<char>(port >> 8));
        response.push_back(static_cast<char>(port));
        send(*control, response);
        ASSERT_TRUE(until([&] { return ready == 1; }));
        ASSERT_EQ(client->GetState(), AsyncPacketSocket::STATE_BOUND);

        std::string packet;
        SocketAddress sender;
        relay->RegisterReceivedPacketCallback([&](AsyncPacketSocket*, const webrtc::ReceivedIpPacket& p) {
            sender = p.source_address();
            packet.assign(reinterpret_cast<const char*>(p.payload().data()), p.payload().size());
        });
        const auto payload = "ice\0rtp"s;
        const auto header = family == AF_INET ? "\x00\x00\x00\x01\x7f\x00\x00\x01\x1e\xca"s
                                              : "\x00\x00\x00\x04"s + std::string(15, '\0') + "\x01\x1e\xca"s;
        send_to(*client, payload, peer);
        ASSERT_TRUE(until([&] { return !packet.empty(); }));
        ASSERT_EQ(packet, header + payload);

        std::vector<std::string> received;
        client->RegisterReceivedPacketCallback([&](AsyncPacketSocket*, const webrtc::ReceivedIpPacket& p) {
            EXPECT_EQ(p.source_address(), peer);
            received.emplace_back(reinterpret_cast<const char*>(p.payload().data()), p.payload().size());
        });
        send_to(*stranger, header + "spoof", sender);
        send_to(*relay, header.substr(0, header.size() - 1), sender);
        for (const int index : {0, 1, 2, 3}) {
            auto invalid = header + "invalid";
            invalid[index] = '\x7f';
            send_to(*relay, invalid, sender);
        }
        send_to(*relay, header + payload, sender);
        ASSERT_TRUE(until([&] { return !received.empty(); }));
        EXPECT_EQ(received, std::vector<std::string>{payload});

        control->Close();
        ASSERT_TRUE(until([&] { return closed == 1; }));
        EXPECT_EQ(client->GetState(), AsyncPacketSocket::STATE_CLOSED);
        EXPECT_EQ(client->SendTo("test", 4, peer, {}), -1);
        EXPECT_EQ(client->Close(), 0);
        EXPECT_EQ(ready, 1);
        EXPECT_EQ(closed, 1);
    }

    TEST_F(ProxyUdp, FiltersInvalidAndSpoofedPacketsAndStopsWithTheAssociation) {
        network->BlockingCall([] { round_trip(AF_INET, false); });
    }

    TEST_F(ProxyUdp, AuthenticatesAndTransportsIPv6OverAnIPv4Relay) {
        network->BlockingCall([] { round_trip(AF_INET6, true); });
    }

    TEST_F(ProxyUdp, NeverFallsBackWhenProxyIsInvalidOrClosedBeforeBinding) {
        network->BlockingCall([] {
            auto& factory = *webrtc::Thread::Current()->socketserver();
            const auto env = webrtc::CreateEnvironment();
            const SocketAddress local("127.0.0.1", 0);
            CallProxy proxy;
            proxy.host = "127.0.0.1";
            EXPECT_EQ(detail::proxy_udp_socket(factory, env, local, 0, 0, proxy), nullptr);
            proxy.port = 1080;
            proxy.type = CallProxy::Type::Http;
            EXPECT_EQ(detail::proxy_udp_socket(factory, env, local, 0, 0, proxy), nullptr);
            proxy.type = CallProxy::Type::Socks5;
            auto client = detail::proxy_udp_socket(factory, env, local, 0, 0, proxy);
            ASSERT_NE(client, nullptr);
            ASSERT_EQ(client->Close(), 0);
            EXPECT_EQ(client->SendTo("test", 4, SocketAddress("127.0.0.1", 7882), {}), -1);
            client.reset();
            webrtc::Thread::Current()->ProcessMessages(0);
        });
    }
} // namespace
