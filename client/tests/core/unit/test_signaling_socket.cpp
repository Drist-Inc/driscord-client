#include "test_signaling_socket.hpp"
#include "livekit_heard.hpp"

#include "wait_helpers.hpp"

#include <gtest/gtest.h>
#include <openssl/base64.h>
#include <openssl/sha.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <latch>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
    using namespace std::chrono_literals;
    using test_util::TestSignalingSocket;

#ifdef _WIN32
    using SocketFd = SOCKET;
    constexpr SocketFd kInvalidSocket = INVALID_SOCKET;

    void ensure_winsock() {
        static const bool initialized = [] {
            WSADATA data{};
            return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        (void) initialized;
    }

    void close_socket(SocketFd fd) {
        if (fd != kInvalidSocket) {
            ::closesocket(fd);
        }
    }

    void shutdown_socket(SocketFd fd) {
        if (fd != kInvalidSocket) {
            ::shutdown(fd, SD_BOTH);
        }
    }

    void shutdown_write(SocketFd fd) {
        if (fd != kInvalidSocket) {
            ::shutdown(fd, SD_SEND);
        }
    }

    std::ptrdiff_t socket_send(SocketFd fd, const void* data, size_t size) {
        return static_cast<std::ptrdiff_t>(::send(fd, static_cast<const char*>(data), static_cast<int>(size), 0));
    }

    std::ptrdiff_t socket_recv(SocketFd fd, void* data, size_t size) {
        return static_cast<std::ptrdiff_t>(::recv(fd, static_cast<char*>(data), static_cast<int>(size), 0));
    }
#else
    using SocketFd = int;
    constexpr SocketFd kInvalidSocket = -1;

    void ensure_winsock() {}

    void close_socket(SocketFd fd) {
        if (fd != kInvalidSocket) {
            ::close(fd);
        }
    }

    void shutdown_socket(SocketFd fd) {
        if (fd != kInvalidSocket) {
            ::shutdown(fd, SHUT_RDWR);
        }
    }

    void shutdown_write(SocketFd fd) {
        if (fd != kInvalidSocket) {
            ::shutdown(fd, SHUT_WR);
        }
    }

    std::ptrdiff_t socket_send(SocketFd fd, const void* data, size_t size) {
#ifdef MSG_NOSIGNAL
        return static_cast<std::ptrdiff_t>(::send(fd, data, size, MSG_NOSIGNAL));
#else
        return static_cast<std::ptrdiff_t>(::send(fd, data, size, 0));
#endif
    }

    std::ptrdiff_t socket_recv(SocketFd fd, void* data, size_t size) {
        return static_cast<std::ptrdiff_t>(::recv(fd, data, size, 0));
    }
#endif

    std::string ws_accept(std::string_view key) {
        const std::string input = std::string(key) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        std::array<uint8_t, SHA_DIGEST_LENGTH> digest{};
        SHA1(reinterpret_cast<const uint8_t*>(input.data()), input.size(), digest.data());
        std::string out(4 * ((digest.size() + 2) / 3), '\0');
        const size_t n = EVP_EncodeBlock(reinterpret_cast<uint8_t*>(out.data()), digest.data(), digest.size());
        out.resize(n);
        return out;
    }

    bool write_all(SocketFd fd, const void* data, size_t size) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        size_t off = 0;
        while (off < size) {
            const std::ptrdiff_t n = socket_send(fd, bytes + off, size - off);
            if (n <= 0) {
                return false;
            }
            off += static_cast<size_t>(n);
        }
        return true;
    }

    bool read_exact(SocketFd fd, void* data, size_t size) {
        auto* bytes = static_cast<uint8_t*>(data);
        size_t off = 0;
        while (off < size) {
            const std::ptrdiff_t n = socket_recv(fd, bytes + off, size - off);
            if (n <= 0) {
                return false;
            }
            off += static_cast<size_t>(n);
        }
        return true;
    }

    std::vector<uint8_t> server_frame(bool fin, uint8_t opcode, std::string_view payload) {
        std::vector<uint8_t> out;
        out.push_back(static_cast<uint8_t>((fin ? 0x80u : 0x00u) | (opcode & 0x0Fu)));
        if (payload.size() < 126) {
            out.push_back(static_cast<uint8_t>(payload.size()));
        } else {
            out.push_back(126u);
            out.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFFu));
            out.push_back(static_cast<uint8_t>(payload.size() & 0xFFu));
        }
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    }

    struct ClientFrame {
        uint8_t opcode = 0;
        std::string payload;
    };

    bool read_client_frame(SocketFd fd, ClientFrame& out) {
        uint8_t hdr[2]{};
        if (!read_exact(fd, hdr, 2)) {
            return false;
        }
        out.opcode = hdr[0] & 0x0Fu;
        if ((hdr[1] & 0x80u) == 0) {
            return false;
        }
        size_t len = hdr[1] & 0x7Fu;
        if (len == 126) {
            uint8_t ext[2]{};
            if (!read_exact(fd, ext, 2)) {
                return false;
            }
            len = (static_cast<size_t>(ext[0]) << 8) | ext[1];
        } else if (len == 127) {
            uint8_t ext[8]{};
            if (!read_exact(fd, ext, 8)) {
                return false;
            }
            len = 0;
            for (uint8_t b : ext) {
                len = (len << 8) | b;
            }
        }
        uint8_t mask[4]{};
        if (!read_exact(fd, mask, 4)) {
            return false;
        }
        out.payload.resize(len);
        if (len > 0 && !read_exact(fd, out.payload.data(), len)) {
            return false;
        }
        for (size_t i = 0; i < len; ++i) {
            out.payload[i] = static_cast<char>(static_cast<uint8_t>(out.payload[i]) ^ mask[i & 3u]);
        }
        return true;
    }

    class LoopbackWsServer {
    public:
        LoopbackWsServer() {
            ensure_winsock();
            listen_fd_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            EXPECT_NE(listen_fd_, kInvalidSocket);
            int one = 1;
            (void) ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = 0;
            EXPECT_EQ(::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
            EXPECT_EQ(::listen(listen_fd_, 8), 0);
            socklen_t len = sizeof(addr);
            EXPECT_EQ(::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len), 0);
            port_ = ntohs(addr.sin_port);
        }

        ~LoopbackWsServer() { stop(); }

        LoopbackWsServer(const LoopbackWsServer&) = delete;
        LoopbackWsServer& operator=(const LoopbackWsServer&) = delete;

        void stop() {
            std::scoped_lock lock(mu_);
            stopped_ = true;
            if (listen_fd_ != kInvalidSocket) {
                shutdown_socket(listen_fd_);
                close_socket(listen_fd_);
                listen_fd_ = kInvalidSocket;
            }
            for (SocketFd fd : active_clients_) {
                shutdown_socket(fd);
            }
        }

        [[nodiscard]] std::string url(const std::string& path = "/rtc") const {
            return "ws://127.0.0.1:" + std::to_string(port_) + path;
        }

        SocketFd accept_client() {
            SocketFd listen_fd = kInvalidSocket;
            {
                std::scoped_lock lock(mu_);
                if (stopped_) {
                    return kInvalidSocket;
                }
                listen_fd = listen_fd_;
            }
            const SocketFd fd = ::accept(listen_fd, nullptr, nullptr);
            if (fd == kInvalidSocket) {
                return kInvalidSocket;
            }
            std::scoped_lock lock(mu_);
            if (stopped_) {
                close_socket(fd);
                return kInvalidSocket;
            }
            active_clients_.push_back(fd);
            return fd;
        }

        void close_client(SocketFd fd) {
            if (fd == kInvalidSocket) {
                return;
            }
            {
                std::scoped_lock lock(mu_);
                std::erase(active_clients_, fd);
            }
            close_socket(fd);
        }

        static std::string read_http_request(SocketFd fd) {
            std::string req;
            char buf[1024];
            while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
                const std::ptrdiff_t n = socket_recv(fd, buf, sizeof(buf));
                if (n <= 0) {
                    break;
                }
                req.append(buf, static_cast<size_t>(n));
            }
            return req;
        }

        static std::string header_value(std::string_view request, std::string_view name) {
            const std::string needle = std::string(name) + ":";
            const size_t pos = request.find(needle);
            if (pos == std::string_view::npos) {
                return {};
            }
            size_t start = pos + needle.size();
            while (start < request.size() && request[start] == ' ') {
                ++start;
            }
            const size_t end = request.find("\r\n", start);
            return std::string(request.substr(start, end - start));
        }

        static std::string handshake_101(std::string_view key, std::string_view extra_headers = {}) {
            return "HTTP/1.1 101 Switching Protocols\r\n"
                   "Upgrade: websocket\r\n"
                   "Connection: Upgrade\r\n"
                   "Sec-WebSocket-Accept: " +
                   ws_accept(key) + "\r\n" + std::string(extra_headers) + "\r\n";
        }

    private:
        std::mutex mu_;
        bool stopped_ = false;
        SocketFd listen_fd_ = kInvalidSocket;
        std::vector<SocketFd> active_clients_;
        uint16_t port_ = 0;
    };

    // Joins the server worker and unblocks any pending accept()/recv() even if
    // a GTest ASSERT_* exits the test early.
    class ScopedServerThread {
    public:
        ScopedServerThread(LoopbackWsServer& server, std::function<void(LoopbackWsServer&)> fn)
            : server_(server)
            , thread_([this, f = std::move(fn)] { f(server_); }) {}

        ~ScopedServerThread() { stop_and_join(); }

        ScopedServerThread(const ScopedServerThread&) = delete;
        ScopedServerThread& operator=(const ScopedServerThread&) = delete;

        void join() {
            if (thread_.joinable()) {
                thread_.join();
            }
        }

        void stop_and_join() {
            server_.stop();
            join();
        }

    private:
        LoopbackWsServer& server_;
        std::thread thread_;
    };

    TEST(TestSignalingSocket, HandlesBinaryFragmentationPingPongAndGracefulClose) {
        LoopbackWsServer server;
        std::string observed_auth;
        std::string observed_pong;
        std::string observed_client_msg;
        uint8_t close_opcode = 0;

        ScopedServerThread srv(server, [&](LoopbackWsServer& s) {
            const SocketFd fd = s.accept_client();
            if (fd == kInvalidSocket) {
                return;
            }
            const std::string req = LoopbackWsServer::read_http_request(fd);
            observed_auth = LoopbackWsServer::header_value(req, "Authorization");
            const std::string key = LoopbackWsServer::header_value(req, "Sec-WebSocket-Key");

            // Send HTTP 101 plus an immediate binary frame in the same write.
            std::string resp = LoopbackWsServer::handshake_101(key);
            const auto immediate = server_frame(true, 0x2, "hello-immediate");
            resp.append(reinterpret_cast<const char*>(immediate.data()), immediate.size());
            if (!write_all(fd, resp.data(), resp.size())) {
                s.close_client(fd);
                return;
            }

            // Send fragmented binary message with an interleaved Ping control frame.
            const auto frag1 = server_frame(false, 0x2, "part1-");
            const auto ping = server_frame(true, 0x9, "ping-body");
            const auto frag2 = server_frame(true, 0x0, "part2");
            (void) write_all(fd, frag1.data(), frag1.size());
            (void) write_all(fd, ping.data(), ping.size());
            (void) write_all(fd, frag2.data(), frag2.size());

            // Read Pong, client binary message, and client Close.
            for (int i = 0; i < 3; ++i) {
                ClientFrame f;
                if (!read_client_frame(fd, f)) {
                    break;
                }
                if (f.opcode == 0xA) {
                    observed_pong = f.payload;
                } else if (f.opcode == 0x2) {
                    observed_client_msg = f.payload;
                } else if (f.opcode == 0x8) {
                    close_opcode = f.opcode;
                    const auto ack = server_frame(true, 0x8, "\x03\xe8");
                    (void) write_all(fd, ack.data(), ack.size());
                    break;
                }
            }
            s.close_client(fd);
        });

        // Declare callback-captured state BEFORE TestSignalingSocket so socket
        // joins its worker before any captured variable is destroyed.
        std::mutex m;
        std::vector<std::string> received;
        std::atomic<bool> opened{false};
        std::atomic<bool> closed{false};
        std::atomic<int> errors{0};
        TestSignalingSocket socket;

        const auto open_res = socket.open(server.url(),
                                          "secret-jwt",
                                          SignalingSocket::Handlers{
                                              .on_open = [&] { opened = true; },
                                              .on_error = [&](std::string) { ++errors; },
                                              .on_rejected = [](int) {},
                                              .on_closed = [&] { closed = true; },
                                              .on_binary =
                                                  [&](std::string payload) {
                                                      std::scoped_lock lock(m);
                                                      received.push_back(std::move(payload));
                                                  },
                                          });
        ASSERT_TRUE(open_res) << open_res.error();

        ASSERT_TRUE(test_util::wait_until([&] { return opened.load(); }, 5s));
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(m);
                return received.size() == 2;
            },
            5s));

        EXPECT_TRUE(socket.send("from-client"));
        socket.close();
        ASSERT_TRUE(test_util::wait_until([&] { return closed.load(); }, 5s));
        srv.join();

        EXPECT_EQ(errors.load(), 0);
        EXPECT_EQ(observed_auth, "Bearer secret-jwt");
        EXPECT_EQ(observed_pong, "ping-body");
        EXPECT_EQ(observed_client_msg, "from-client");
        EXPECT_EQ(close_opcode, 0x8u);
        ASSERT_EQ(received.size(), 2u);
        EXPECT_EQ(received[0], "hello-immediate");
        EXPECT_EQ(received[1], "part1-part2");
    }

    TEST(TestSignalingSocket, ReportsHttpRejectionAndRejectsUnsupportedEndpoints) {
        TestSignalingSocket probe;
        EXPECT_FALSE(probe.open("wss://127.0.0.1:443/rtc", "tok", {}).has_value());
        EXPECT_FALSE(probe.open("ws://example.com:8080/rtc", "tok", {}).has_value());
        EXPECT_FALSE(probe.open("ws://8.8.8.8:8080/rtc", "tok", {}).has_value());

        LoopbackWsServer server;
        ScopedServerThread srv(server, [](LoopbackWsServer& s) {
            const SocketFd fd = s.accept_client();
            if (fd == kInvalidSocket) {
                return;
            }
            (void) LoopbackWsServer::read_http_request(fd);
            const std::string_view resp = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n";
            (void) write_all(fd, resp.data(), resp.size());
            s.close_client(fd);
        });

        std::atomic<int> rejected{0};
        std::atomic<int> errors{0};
        std::atomic<bool> closed{false};
        TestSignalingSocket socket;
        ASSERT_TRUE(socket.open(server.url(),
                                "bad-token",
                                SignalingSocket::Handlers{
                                    .on_open = [] {},
                                    .on_error = [&](std::string) { ++errors; },
                                    .on_rejected = [&](int status) { rejected = status; },
                                    .on_closed = [&] { closed = true; },
                                    .on_binary = [](std::string) {},
                                }));
        ASSERT_TRUE(test_util::wait_until([&] { return closed.load(); }, 5s));
        srv.join();
        EXPECT_EQ(rejected.load(), 401);
        EXPECT_EQ(errors.load(), 1);
    }

    TEST(TestSignalingSocket, RetireFlushesQueuedLeaveMessageBeforeClosing) {
        LoopbackWsServer server;
        std::mutex seen_mu;
        std::vector<std::string> client_payloads;
        std::atomic<bool> got_close{false};

        ScopedServerThread srv(server, [&](LoopbackWsServer& s) {
            const SocketFd fd = s.accept_client();
            if (fd == kInvalidSocket) {
                return;
            }
            const std::string req = LoopbackWsServer::read_http_request(fd);
            const std::string key = LoopbackWsServer::header_value(req, "Sec-WebSocket-Key");
            const std::string resp = LoopbackWsServer::handshake_101(key);
            if (!write_all(fd, resp.data(), resp.size())) {
                s.close_client(fd);
                return;
            }
            for (int i = 0; i < 4; ++i) {
                ClientFrame f;
                if (!read_client_frame(fd, f)) {
                    break;
                }
                if (f.opcode == 0x2) {
                    std::scoped_lock lock(seen_mu);
                    client_payloads.push_back(std::move(f.payload));
                } else if (f.opcode == 0x8) {
                    got_close = true;
                    break;
                }
            }
            s.close_client(fd);
        });

        std::atomic<bool> opened{false};
        {
            TestSignalingSocket socket;
            ASSERT_TRUE(socket.open(server.url(),
                                    "tok",
                                    SignalingSocket::Handlers{
                                        .on_open = [&] { opened = true; },
                                        .on_error = [](std::string) {},
                                        .on_rejected = [](int) {},
                                        .on_closed = [] {},
                                        .on_binary = [](std::string) {},
                                    }));
            ASSERT_TRUE(test_util::wait_until([&] { return opened.load(); }, 5s));
            // Simulate SignalClient sending LeaveRequest right before teardown.
            EXPECT_TRUE(socket.send("leave-request"));
            socket.close();
        }
        srv.join();

        std::scoped_lock lock(seen_mu);
        ASSERT_EQ(client_payloads.size(), 1u);
        EXPECT_EQ(client_payloads[0], "leave-request");
        EXPECT_TRUE(got_close.load());
    }

    TEST(TestSignalingSocket, RejectsMalformedRfc6455ResponsesAndFrames) {
        struct Case {
            const char* name;
            std::string extra_handshake_headers;
            std::vector<uint8_t> raw_frame;
        };

        const std::vector<Case> cases = {
            {"unsolicited-extension", "Sec-WebSocket-Extensions: permessage-deflate\r\n", {}},
            {"unsolicited-extension-shadowed-by-empty",
             "Sec-WebSocket-Extensions: permessage-deflate\r\nSec-WebSocket-Extensions: \r\n",
             {}},
            {"unsolicited-subprotocol", "Sec-WebSocket-Protocol: chat\r\n", {}},
            {"duplicate-accept", "Sec-WebSocket-Accept: duplicate\r\n", {}},
            // Non-minimal 16-bit length encoding (5 bytes encoded with len=126).
            {"non-minimal-len16", {}, {0x82u, 126u, 0x00u, 0x05u, 'h', 'e', 'l', 'l', 'o'}},
            // Close frame with 1-byte payload (RFC 6455 section 5.5.1 forbids 1-byte close).
            {"one-byte-close", {}, {0x88u, 0x01u, 0x03u}},
            // Close frame with prohibited status code 1005 (0x03ED).
            {"prohibited-close-1005", {}, {0x88u, 0x02u, 0x03u, 0xEDu}},
            // Close frame with invalid UTF-8 reason payload.
            {"invalid-utf8-close-reason", {}, {0x88u, 0x03u, 0x03u, 0xE8u, 0xFFu}},
        };

        for (const auto& tc : cases) {
            SCOPED_TRACE(tc.name);
            LoopbackWsServer server;
            ScopedServerThread srv(server, [&](LoopbackWsServer& s) {
                const SocketFd fd = s.accept_client();
                if (fd == kInvalidSocket) {
                    return;
                }
                const std::string req = LoopbackWsServer::read_http_request(fd);
                const std::string key = LoopbackWsServer::header_value(req, "Sec-WebSocket-Key");
                std::string resp = LoopbackWsServer::handshake_101(key, tc.extra_handshake_headers);
                if (!tc.raw_frame.empty()) {
                    resp.append(reinterpret_cast<const char*>(tc.raw_frame.data()), tc.raw_frame.size());
                }
                (void) write_all(fd, resp.data(), resp.size());
                // Wait for client disconnect or close frame.
                ClientFrame f;
                (void) read_client_frame(fd, f);
                s.close_client(fd);
            });

            std::atomic<int> errors{0};
            std::atomic<int> binaries{0};
            std::atomic<bool> closed{false};
            TestSignalingSocket socket;

            ASSERT_TRUE(socket.open(server.url(),
                                    "tok",
                                    SignalingSocket::Handlers{
                                        .on_open = [] {},
                                        .on_error = [&](std::string) { ++errors; },
                                        .on_rejected = [](int) {},
                                        .on_closed = [&] { closed = true; },
                                        .on_binary = [&](std::string) { ++binaries; },
                                    }));
            ASSERT_TRUE(test_util::wait_until([&] { return closed.load(); }, 5s));
            srv.stop_and_join();
            EXPECT_GE(errors.load(), 1);
            EXPECT_EQ(binaries.load(), 0);
        }
    }

    TEST(TestSignalingSocket, HandlesReentrantAndConcurrentOpenCleanly) {
        // 1) Reentrant open() invoked directly from inside on_error callback.
        {
            LoopbackWsServer bad_server;
            LoopbackWsServer good_server;

            ScopedServerThread bad_srv(bad_server, [](LoopbackWsServer& s) {
                const SocketFd fd = s.accept_client();
                if (fd == kInvalidSocket) {
                    return;
                }
                (void) LoopbackWsServer::read_http_request(fd);
                const std::string_view resp = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n\r\n";
                (void) write_all(fd, resp.data(), resp.size());
                s.close_client(fd);
            });

            ScopedServerThread good_srv(good_server, [](LoopbackWsServer& s) {
                const SocketFd fd = s.accept_client();
                if (fd == kInvalidSocket) {
                    return;
                }
                const std::string req = LoopbackWsServer::read_http_request(fd);
                const std::string key = LoopbackWsServer::header_value(req, "Sec-WebSocket-Key");
                std::string resp = LoopbackWsServer::handshake_101(key);
                const auto msg = server_frame(true, 0x2, "recovered");
                resp.append(reinterpret_cast<const char*>(msg.data()), msg.size());
                (void) write_all(fd, resp.data(), resp.size());
                ClientFrame f;
                (void) read_client_frame(fd, f);
                s.close_client(fd);
            });

            std::mutex msg_mu;
            std::string received;
            std::atomic<bool> reopened{false};
            TestSignalingSocket socket;

            const auto open_res = socket.open(bad_server.url(),
                                              "tok",
                                              SignalingSocket::Handlers{
                                                  .on_open = [] {},
                                                  .on_error =
                                                      [&](std::string) {
                                                          if (reopened.exchange(true)) {
                                                              return;
                                                          }
                                                          (void) socket.open(good_server.url(),
                                                                             "tok",
                                                                             SignalingSocket::Handlers{
                                                                                 .on_open = [] {},
                                                                                 .on_error = [](std::string) {},
                                                                                 .on_rejected = [](int) {},
                                                                                 .on_closed = [] {},
                                                                                 .on_binary =
                                                                                     [&](std::string payload) {
                                                                                         std::scoped_lock lock(msg_mu);
                                                                                         received = std::move(payload);
                                                                                     },
                                                                             });
                                                      },
                                                  .on_rejected = [](int) {},
                                                  .on_closed = [] {},
                                                  .on_binary = [](std::string) {},
                                              });
            ASSERT_TRUE(open_res) << open_res.error();
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    std::scoped_lock lock(msg_mu);
                    return received == "recovered";
                },
                5s));
            socket.close();
            bad_srv.stop_and_join();
            good_srv.stop_and_join();
        }

        // 2) Concurrent overlapping open() calls from multiple threads.
        {
            LoopbackWsServer server;
            std::atomic<bool> done{false};
            ScopedServerThread srv(server, [&](LoopbackWsServer& s) {
                while (!done.load()) {
                    const SocketFd fd = s.accept_client();
                    if (fd == kInvalidSocket) {
                        break;
                    }
                    const std::string req = LoopbackWsServer::read_http_request(fd);
                    const std::string key = LoopbackWsServer::header_value(req, "Sec-WebSocket-Key");
                    if (!key.empty()) {
                        const std::string resp = LoopbackWsServer::handshake_101(key);
                        (void) write_all(fd, resp.data(), resp.size());
                    }
                    s.close_client(fd);
                }
            });

            std::atomic<int> opens{0};
            TestSignalingSocket socket;
            std::vector<std::thread> callers;
            callers.reserve(4);
            for (int t = 0; t < 4; ++t) {
                callers.emplace_back([&] {
                    for (int i = 0; i < 4; ++i) {
                        (void) socket.open(server.url(),
                                           "tok",
                                           SignalingSocket::Handlers{
                                               .on_open = [&] { ++opens; },
                                               .on_error = [](std::string) {},
                                               .on_rejected = [](int) {},
                                               .on_closed = [] {},
                                               .on_binary = [](std::string) {},
                                           });
                    }
                });
            }
            for (auto& c : callers) {
                c.join();
            }

            // Confirm the socket remains healthy after contention by opening a
            // controlled final connection and receiving a binary frame.
            LoopbackWsServer final_server;
            ScopedServerThread final_srv(final_server, [](LoopbackWsServer& s) {
                const SocketFd fd = s.accept_client();
                if (fd == kInvalidSocket) {
                    return;
                }
                const std::string req = LoopbackWsServer::read_http_request(fd);
                const std::string key = LoopbackWsServer::header_value(req, "Sec-WebSocket-Key");
                std::string resp = LoopbackWsServer::handshake_101(key);
                const auto msg = server_frame(true, 0x2, "after-contention");
                resp.append(reinterpret_cast<const char*>(msg.data()), msg.size());
                (void) write_all(fd, resp.data(), resp.size());
                ClientFrame f;
                (void) read_client_frame(fd, f);
                s.close_client(fd);
            });

            std::mutex final_mu;
            std::string final_msg;
            std::atomic<bool> final_opened{false};
            ASSERT_TRUE(socket.open(final_server.url(),
                                    "tok",
                                    SignalingSocket::Handlers{
                                        .on_open = [&] { final_opened = true; },
                                        .on_error = [](std::string) {},
                                        .on_rejected = [](int) {},
                                        .on_closed = [] {},
                                        .on_binary =
                                            [&](std::string payload) {
                                                std::scoped_lock lock(final_mu);
                                                final_msg = std::move(payload);
                                            },
                                    }));
            ASSERT_TRUE(test_util::wait_until(
                [&] {
                    std::scoped_lock lock(final_mu);
                    return final_msg == "after-contention";
                },
                5s));
            socket.close();
            done = true;
            srv.stop_and_join();
            final_srv.stop_and_join();
            EXPECT_TRUE(final_opened.load());
        }
    }

    TEST(TestSignalingSocket, PeerHalfCloseFlushesQueuedWritesAndCloseReply) {
        LoopbackWsServer server;
        std::latch sent_close(1);
        std::atomic<bool> closed{false};
        bool close_reply_seen = false;
        int data_frames = 0;

        ScopedServerThread srv(server, [&](LoopbackWsServer& s) {
            const SocketFd fd = s.accept_client();
            if (fd == kInvalidSocket) {
                return;
            }
            const std::string key =
                LoopbackWsServer::header_value(LoopbackWsServer::read_http_request(fd), "Sec-WebSocket-Key");
            const std::string resp = LoopbackWsServer::handshake_101(key);
            if (!write_all(fd, resp.data(), resp.size())) {
                s.close_client(fd);
                return;
            }
            // Send 1012 Service Restart and half-close the server's write side
            // while still reading the client's queued frames and Close echo.
            const auto close = server_frame(true, 0x8, std::string_view("\x03\xF4", 2));
            (void) write_all(fd, close.data(), close.size());
            shutdown_write(fd);
            sent_close.count_down();

            ClientFrame msg;
            while (read_client_frame(fd, msg)) {
                if (msg.opcode == 0x8) {
                    close_reply_seen = true;
                    break;
                }
                if (msg.opcode == 0x2) {
                    ++data_frames;
                }
            }
            s.close_client(fd);
        });

        std::atomic<int> errors{0};
        TestSignalingSocket socket;
        SignalingSocket::Handlers cb;
        cb.on_open = [&] {
            sent_close.wait();
            const std::string chunk(256 * 1024, 'x');
            for (int i = 0; i < 8; ++i) {
                EXPECT_TRUE(socket.send(chunk));
            }
        };
        cb.on_error = [&](std::string) { ++errors; };
        cb.on_closed = [&] { closed = true; };

        ASSERT_TRUE(socket.open(server.url(), "tok", std::move(cb)));
        ASSERT_TRUE(test_util::wait_until([&] { return closed.load(); }, 5s));
        srv.join();

        EXPECT_EQ(errors.load(), 0);
        EXPECT_EQ(data_frames, 8);
        EXPECT_TRUE(close_reply_seen);
    }

    TEST(TestSignalingSocket, RejectsReentrantOpenDuringDestruction) {
        // 1) Destruction starts first while on_error is in flight, then on_error calls open().
        {
            LoopbackWsServer server;
            const std::string url = server.url();
            server.stop();

            std::atomic<bool> in_error{false};
            auto marker = std::make_shared<int>(1);
            std::weak_ptr<int> handlers_alive = marker;
            std::atomic<bool> reopen_accepted{true};
            {
                TestSignalingSocket socket;
                SignalingSocket::Handlers cb;
                cb.on_open = [m = std::move(marker)] { (void) m; };
                cb.on_error = [&](std::string) {
                    in_error = true;
                    (void) test_util::wait_until([&] { return handlers_alive.expired(); }, 5s);
                    const auto res = socket.open(url, "tok", {});
                    reopen_accepted = res.has_value();
                };
                ASSERT_TRUE(socket.open(url, "tok", std::move(cb)));
                ASSERT_TRUE(test_util::wait_until([&] { return in_error.load(); }, 5s));
            }
            EXPECT_FALSE(reopen_accepted.load());
        }

        // 2) Reverse ordering: worker starts reentrant open() (detaching itself)
        // concurrently with socket destruction on the main thread.
        for (int iter = 0; iter < 16; ++iter) {
            LoopbackWsServer bad_server;
            const std::string bad_url = bad_server.url();
            bad_server.stop();

            LoopbackWsServer slow_server;
            ScopedServerThread slow_srv(slow_server, [](LoopbackWsServer& s) {
                const SocketFd fd = s.accept_client();
                if (fd != kInvalidSocket) {
                    s.close_client(fd);
                }
            });

            std::atomic<bool> reopening{false};
            {
                TestSignalingSocket socket;
                SignalingSocket::Handlers cb;
                cb.on_error = [&](std::string) {
                    reopening = true;
                    (void) socket.open(slow_server.url(), "tok", {});
                };
                ASSERT_TRUE(socket.open(bad_url, "tok", std::move(cb)));
                ASSERT_TRUE(test_util::wait_until([&] { return reopening.load(); }, 5s));
            }
            slow_srv.stop_and_join();
        }
    }

    TEST(ObservedSocket, HoldDescriptionsDeliversOutsideMutexWithoutDeadlock) {
        class StubSocket final : public SignalingSocket {
        public:
            std::expected<void, std::string> open(const std::string&, const std::string&, Handlers h) override {
                handlers = std::move(h);
                return {};
            }
            bool send(const std::string&) override { return true; }
            void close() override {}
            Handlers handlers;
        };

        auto stub = std::make_unique<StubSocket>();
        auto* raw_stub = stub.get();
        test_util::ObservedSocket observed(std::move(stub));
        observed.hold_descriptions(true);

        std::vector<std::string> delivered_sdps;
        livekit::SignalResponse offer1;
        offer1.mutable_offer()->set_type("offer");
        offer1.mutable_offer()->set_sdp("sdp-1");
        livekit::SignalResponse offer2;
        offer2.mutable_offer()->set_type("offer");
        offer2.mutable_offer()->set_sdp("sdp-2");
        livekit::SignalResponse offer3;
        offer3.mutable_offer()->set_type("offer");
        offer3.mutable_offer()->set_sdp("sdp-3");

        SignalingSocket::Handlers handlers;
        handlers.on_binary = [&](const std::string& bytes) {
            livekit::SignalResponse parsed;
            ASSERT_TRUE(parsed.ParseFromString(bytes));
            delivered_sdps.push_back(parsed.offer().sdp());
            if (delivered_sdps.size() == 1) {
                // Re-entering ObservedSocket during drain must NOT deadlock, and a fresh SDP
                // arriving mid-drain must queue behind sdp-2 instead of overtaking it.
                EXPECT_EQ(observed.held_descriptions(), 1u);
                raw_stub->handlers.on_binary(offer3.SerializeAsString());
                EXPECT_EQ(observed.held_descriptions(), 2u);
            } else if (delivered_sdps.size() == 2) {
                // Re-enabling hold mid-drain stops draining and keeps sdp-3 queued.
                observed.hold_descriptions(true);
            }
        };
        ASSERT_TRUE(observed.open("ws://127.0.0.1:1/rtc", "tok", std::move(handlers)));

        raw_stub->handlers.on_binary(offer1.SerializeAsString());
        raw_stub->handlers.on_binary(offer2.SerializeAsString());
        EXPECT_EQ(observed.held_descriptions(), 2u);
        EXPECT_TRUE(delivered_sdps.empty());

        observed.hold_descriptions(false);
        EXPECT_EQ(delivered_sdps, (std::vector<std::string>{"sdp-1", "sdp-2"}));
        EXPECT_EQ(observed.held_descriptions(), 1u);

        observed.hold_descriptions(false);
        EXPECT_EQ(delivered_sdps, (std::vector<std::string>{"sdp-1", "sdp-2", "sdp-3"}));
        EXPECT_EQ(observed.held_descriptions(), 0u);

        // Closing during drain clears remaining held descriptions and stops further delivery.
        observed.hold_descriptions(true);
        raw_stub->handlers.on_binary(offer1.SerializeAsString());
        raw_stub->handlers.on_binary(offer2.SerializeAsString());
        EXPECT_EQ(observed.held_descriptions(), 2u);
        delivered_sdps.clear();
        SignalingSocket::Handlers close_handlers;
        close_handlers.on_binary = [&](const std::string& bytes) {
            livekit::SignalResponse parsed;
            ASSERT_TRUE(parsed.ParseFromString(bytes));
            delivered_sdps.push_back(parsed.offer().sdp());
            observed.close();
        };
        ASSERT_TRUE(observed.open("ws://127.0.0.1:1/rtc", "tok", std::move(close_handlers)));
        raw_stub->handlers.on_binary(offer1.SerializeAsString());
        raw_stub->handlers.on_binary(offer2.SerializeAsString());
        observed.hold_descriptions(false);
        EXPECT_EQ(delivered_sdps, (std::vector<std::string>{"sdp-1"}));
        EXPECT_EQ(observed.held_descriptions(), 0u);
    }

} // namespace
