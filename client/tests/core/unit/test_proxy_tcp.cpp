#include "media/proxy_tcp.hpp"
#include "rtc_base/socket_factory.h"

#include <algorithm>
#include <cstring>
#include <gtest/gtest.h>
#include <string>
#include <string_view>

namespace {
    using namespace driscord::media;
    using namespace std::string_literals;
    using webrtc::Socket;
    using webrtc::SocketAddress;

    class Stream final : public Socket {
    public:
        SocketAddress local;
        SocketAddress connected_to;
        std::string sent;
        std::string incoming;
        size_t write_limit = 65536;
        int error = 0;
        ConnState state = CS_CLOSED;

        void connected() {
            state = CS_CONNECTED;
            NotifyConnectEvent(this);
        }

        void receive(std::string_view bytes) {
            incoming.append(bytes);
            NotifyReadEvent(this);
        }

        SocketAddress GetLocalAddress() const override { return local; }
        SocketAddress GetRemoteAddress() const override { return connected_to; }
        int Bind(const SocketAddress& addr) override {
            local = addr;
            return 0;
        }
        int Connect(const SocketAddress& addr) override {
            connected_to = addr;
            state = CS_CONNECTING;
            return 0;
        }
        int Send(const void* data, size_t size) override {
            if (!write_limit) {
                error = EWOULDBLOCK;
                return -1;
            }
            const auto count = std::min(write_limit, size);
            sent.append(static_cast<const char*>(data), count);
            write_limit -= count;
            return static_cast<int>(count);
        }
        int Recv(void* data, size_t size, int64_t*) override {
            if (incoming.empty()) {
                error = EWOULDBLOCK;
                return -1;
            }
            const auto count = std::min(incoming.size(), size);
            std::memcpy(data, incoming.data(), count);
            incoming.erase(0, count);
            return static_cast<int>(count);
        }
        int SendTo(const void*, size_t, const SocketAddress&) override {
            ADD_FAILURE();
            return -1;
        }
        int Listen(int) override {
            ADD_FAILURE();
            return -1;
        }
        Socket* Accept(SocketAddress*) override {
            ADD_FAILURE();
            return nullptr;
        }
        int Close() override {
            state = CS_CLOSED;
            return 0;
        }
        int GetError() const override { return error; }
        void SetError(int value) override { error = value; }
        ConnState GetState() const override { return state; }
        int GetOption(Option, int*) override { return -1; }
        int SetOption(Option, int) override { return -1; }
    };

    class Factory final : public webrtc::SocketFactory {
    public:
        Stream* stream = nullptr;
        int family = 0;
        Socket* CreateSocket(int af, int type) override {
            EXPECT_EQ(type, SOCK_STREAM);
            EXPECT_EQ(stream, nullptr);
            family = af;
            stream = new Stream;
            return stream;
        }
    };

    class ProxyTcp : public testing::Test {
    protected:
        CallProxy proxy{.host = "127.0.0.1", .port = 1080, .username = {}, .password = {}};
        SocketAddress target{"192.0.2.7", 7881};
        Factory factory;
        std::unique_ptr<Socket> socket;
        int connected = 0;
        int readable = 0;
        int closed = 0;

        void observe() {
            socket->SubscribeConnectEvent(this, [this](Socket*) { ++connected; });
            socket->SubscribeReadEvent(this, [this](Socket*) { ++readable; });
            socket->SubscribeCloseEvent(this, [this](Socket*, int) { ++closed; });
        }
    };

    TEST_F(ProxyTcp, SocksPartialWritesSplitRepliesAndCoalescedPayload) {
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        observe();
        const SocketAddress local("192.0.2.1", 12345);
        ASSERT_EQ(socket->Bind(local), 0);
        ASSERT_EQ(socket->Connect(target), 0);
        auto& stream = *factory.stream;
        EXPECT_EQ(stream.connected_to, SocketAddress("127.0.0.1", 1080));
        EXPECT_TRUE(stream.local.IsAnyIP());
        EXPECT_EQ(socket->GetLocalAddress(), local);
        stream.write_limit = 1;
        stream.connected();
        EXPECT_EQ(stream.sent, "\x05"s);
        EXPECT_EQ(socket->GetState(), Socket::CS_CONNECTING);
        EXPECT_EQ(socket->Send("data", 4), -1);
        EXPECT_TRUE(socket->IsBlocking());
        stream.write_limit = 64;
        stream.NotifyWriteEvent(&stream);
        EXPECT_EQ(stream.sent, "\x05\x01\x00"s);
        stream.receive("\x05"s);
        EXPECT_EQ(connected, 0);
        stream.receive("\x00"s);
        EXPECT_EQ(stream.sent, "\x05\x01\x00\x05\x01\x00\x01\xc0\x00\x02\x07\x1e\xc9"s);
        stream.receive("\x05\x00\x00\x04"s + std::string(16, 0));
        EXPECT_EQ(connected, 0);
        EXPECT_EQ(readable, 0);
        stream.receive("\x00\x00"s + "media");
        EXPECT_EQ(connected, 1);
        EXPECT_EQ(readable, 1);
        EXPECT_EQ(socket->GetRemoteAddress(), target);
        EXPECT_EQ(socket->GetState(), Socket::CS_CONNECTED);
        char data[8]{};
        EXPECT_EQ(socket->Recv(data, 2, nullptr), 2);
        EXPECT_EQ(socket->Recv(data + 2, 6, nullptr), 3);
        EXPECT_EQ(std::string_view(data, 5), "media");
        EXPECT_EQ(socket->Send("voice", 5), 5);
        EXPECT_TRUE(stream.sent.ends_with("voice"));
        EXPECT_EQ(socket->SendTo("voice", 5, SocketAddress("192.0.2.8", 7881)), -1);
    }

    TEST_F(ProxyTcp, SocksCredentialsAndProxySideNameResolution) {
        proxy.username = "user";
        proxy.password = "pass";
        proxy.host = "::1";
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        EXPECT_EQ(factory.family, AF_INET6);
        observe();
        target = SocketAddress("sfu.example", 443);
        ASSERT_EQ(socket->Connect(target), 0);
        auto& stream = *factory.stream;
        stream.connected();
        EXPECT_EQ(stream.sent, "\x05\x01\x02"s);
        stream.sent.clear();
        stream.receive("\x05\x02"s);
        EXPECT_EQ(stream.sent, "\x01\x04user\x04pass"s);
        stream.sent.clear();
        stream.receive("\x01\x00"s);
        EXPECT_EQ(stream.sent, "\x05\x01\x00\x03\x0bsfu.example\x01\xbb"s);
        stream.receive("\x05\x00\x00\x03\x03xyz\x01\xbb"s);
        EXPECT_EQ(connected, 1);
    }

    TEST_F(ProxyTcp, RejectedSocksAuthenticationIsTerminal) {
        proxy.username = "user";
        proxy.password = "pass";
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        observe();
        ASSERT_EQ(socket->Connect(target), 0);
        auto& stream = *factory.stream;
        stream.connected();
        stream.receive("\x05\x02"s);
        stream.receive("\x01\x01"s);
        EXPECT_EQ(connected, 0);
        EXPECT_EQ(closed, 1);
        EXPECT_EQ(socket->GetState(), Socket::CS_CLOSED);
        EXPECT_EQ(stream.state, Socket::CS_CLOSED);
        EXPECT_EQ(socket->Send("data", 4), -1);
        stream.NotifyCloseEvent(&stream, ECONNABORTED);
        EXPECT_EQ(closed, 1);
    }

    TEST_F(ProxyTcp, HttpConnectIPv6AndBasicAuthentication) {
        proxy.type = CallProxy::Type::Http;
        proxy.username = "user";
        proxy.password = "pass";
        socket = detail::proxy_tcp_socket(factory, AF_INET6, proxy);
        ASSERT_TRUE(socket);
        observe();
        ASSERT_EQ(socket->Connect(SocketAddress("2001:db8::1", 443)), 0);
        auto& stream = *factory.stream;
        stream.connected();
        EXPECT_EQ(stream.sent,
                  "CONNECT [2001:db8::1]:443 HTTP/1.1\r\nHost: [2001:db8::1]:443\r\n"
                  "Proxy-Authorization: Basic dXNlcjpwYXNz\r\n\r\n");
        stream.receive("HTTP/1.1 200 Connection established\r\nX-Header: 1\r\n");
        EXPECT_EQ(connected, 0);
        stream.receive("\r\npayload");
        EXPECT_EQ(connected, 1);
        char data[7];
        ASSERT_EQ(socket->Recv(data, sizeof(data), nullptr), 7);
        EXPECT_EQ(std::string_view(data, 7), "payload");
    }

    TEST_F(ProxyTcp, HttpBasicCredentialsAreNotBoundBySocksByteLengths) {
        proxy.type = CallProxy::Type::Http;
        proxy.username.assign(256, 'u');
        proxy.password.assign(300, 'p');
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        observe();
        ASSERT_EQ(socket->Connect(target), 0);
        auto& stream = *factory.stream;
        stream.connected();
        const auto header = stream.sent.find("Proxy-Authorization: Basic ");
        ASSERT_NE(header, std::string::npos);
        const auto start = header + std::string_view("Proxy-Authorization: Basic ").size();
        EXPECT_EQ(stream.sent.find("\r\n", start) - start, 4 * ((256 + 1 + 300 + 2) / 3));
        stream.receive("HTTP/1.1 200 OK\r\n\r\n");
        EXPECT_EQ(connected, 1);
    }

    TEST_F(ProxyTcp, HttpRejectionCannotFallBackToDirect) {
        proxy.type = CallProxy::Type::Http;
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        observe();
        ASSERT_EQ(socket->Connect(target), 0);
        auto& stream = *factory.stream;
        stream.connected();
        stream.receive("HTTP/1.1 407 Proxy Authentication Required\r\n\r\n");
        EXPECT_EQ(stream.connected_to, SocketAddress(proxy.host, proxy.port));
        EXPECT_EQ(connected, 0);
        EXPECT_EQ(closed, 1);
        EXPECT_EQ(socket->GetState(), Socket::CS_CLOSED);
        EXPECT_EQ(socket->Listen(1), -1);
        EXPECT_EQ(socket->Accept(nullptr), nullptr);
    }

    TEST_F(ProxyTcp, RejectsMalformedConfigurationAndTargetBeforeDial) {
        proxy.type = CallProxy::Type::System;
        EXPECT_FALSE(detail::proxy_tcp_socket(factory, AF_INET, proxy));
        proxy.type = CallProxy::Type::Socks5;
        proxy.username.assign(256, 'x');
        proxy.password = "p";
        EXPECT_FALSE(detail::proxy_tcp_socket(factory, AF_INET, proxy));
        proxy.type = CallProxy::Type::Http;
        proxy.username = "a:b";
        EXPECT_FALSE(detail::proxy_tcp_socket(factory, AF_INET, proxy));
        proxy.username.clear();
        proxy.password.clear();
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        EXPECT_EQ(socket->Connect(SocketAddress("sfu.example\r\nX-Injected: yes", 443)), -1);
        EXPECT_TRUE(factory.stream->connected_to.IsNil());
    }

    TEST_F(ProxyTcp, SocksRejectsAuthenticationDowngradeBeforeRevealingDestination) {
        proxy.username = "user";
        proxy.password = "pass";
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        observe();
        ASSERT_EQ(socket->Connect(target), 0);
        auto& stream = *factory.stream;
        stream.connected();
        stream.receive("\x05\x00"s);
        EXPECT_EQ(closed, 1);
        EXPECT_EQ(connected, 0);
        EXPECT_EQ(stream.sent, "\x05\x01\x02"s);
    }

    TEST_F(ProxyTcp, ClosingDuringHandshakeIgnoresLateCallbacks) {
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        observe();
        ASSERT_EQ(socket->Connect(target), 0);
        auto& stream = *factory.stream;
        stream.connected();
        stream.receive("\x05"s);
        EXPECT_EQ(socket->Close(), 0);
        stream.receive("\x00"s);
        stream.NotifyWriteEvent(&stream);
        stream.NotifyCloseEvent(&stream, ECONNABORTED);
        EXPECT_EQ(socket->GetState(), Socket::CS_CLOSED);
        EXPECT_EQ(stream.sent, "\x05\x01\x00"s);
        EXPECT_EQ(connected, 0);
        EXPECT_EQ(closed, 0);
    }

    TEST_F(ProxyTcp, HttpRejectsUnboundedHeaders) {
        proxy.type = CallProxy::Type::Http;
        socket = detail::proxy_tcp_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        observe();
        ASSERT_EQ(socket->Connect(target), 0);
        auto& stream = *factory.stream;
        stream.connected();
        stream.receive("HTTP/1.1 200 OK\r\nX-Long: ");
        for (int i = 0; i < 16; ++i) stream.receive(std::string(1024, 'x'));
        EXPECT_EQ(connected, 0);
        EXPECT_EQ(closed, 1);
        EXPECT_EQ(stream.state, Socket::CS_CLOSED);
    }

    TEST_F(ProxyTcp, UdpAssociationUsesBoundAddressAndKeepsControlStreamOpen) {
        socket = detail::proxy_udp_control_socket(factory, AF_INET, proxy);
        ASSERT_TRUE(socket);
        observe();
        ASSERT_EQ(socket->Connect(SocketAddress("0.0.0.0", 0)), 0);
        auto& stream = *factory.stream;
        stream.connected();
        stream.sent.clear();
        stream.receive("\x05\x00"s);
        EXPECT_EQ(stream.sent, "\x05\x03\x00\x01"s + std::string(6, 0));
        stream.receive("\x05\x00\x00\x01\x00\x00\x00\x00\x12\x34"s);
        EXPECT_EQ(socket->GetRemoteAddress(), SocketAddress(proxy.host, 0x1234));
        EXPECT_EQ(stream.state, Socket::CS_CONNECTED);
        EXPECT_EQ(connected, 1);
        stream.NotifyCloseEvent(&stream, ECONNABORTED);
        EXPECT_EQ(closed, 1);
    }
} // namespace
