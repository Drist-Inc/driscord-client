#include "test_signaling_socket.hpp"

#include <openssl/base64.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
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
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace test_util {
    namespace {
        using Clock = std::chrono::steady_clock;
        using namespace std::chrono_literals;

        constexpr size_t kMaxHandshakeBytes = 64 * 1024;
        constexpr size_t kMaxFrameBytes = 16 * 1024 * 1024;
        constexpr size_t kMaxRxBufferBytes = kMaxFrameBytes + 64 * 1024;
        constexpr size_t kMaxOutboxBytes = 32 * 1024 * 1024;
        constexpr size_t kMaxQueuedPongs = 4;
        constexpr auto kHandshakeTimeout = 10s;
        constexpr auto kCloseFlushTimeout = 2s;
        constexpr auto kRetireFlushTimeout = 200ms;
        constexpr std::string_view kWsMagicGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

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

        bool set_nonblocking(SocketFd fd) {
            u_long mode = 1;
            return ::ioctlsocket(fd, FIONBIO, &mode) == 0;
        }

        int last_socket_error() { return ::WSAGetLastError(); }

        bool is_would_block(int err) { return err == WSAEWOULDBLOCK; }

        bool is_in_progress(int err) { return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS; }

        int poll_fds(WSAPOLLFD* fds, unsigned long count, int timeout_ms) { return ::WSAPoll(fds, count, timeout_ms); }

        using PollFd = WSAPOLLFD;
#else
        using SocketFd = int;
        constexpr SocketFd kInvalidSocket = -1;

        void ensure_winsock() {}

        void close_socket(SocketFd fd) {
            if (fd != kInvalidSocket) {
                ::close(fd);
            }
        }

        bool set_nonblocking(SocketFd fd) {
            const int flags = ::fcntl(fd, F_GETFL, 0);
            return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
        }

        int last_socket_error() { return errno; }

        bool is_would_block(int err) { return err == EAGAIN || err == EWOULDBLOCK; }

        bool is_in_progress(int err) { return err == EINPROGRESS; }

        int poll_fds(pollfd* fds, nfds_t count, int timeout_ms) { return ::poll(fds, count, timeout_ms); }

        using PollFd = pollfd;
#endif

        class WakeSignal {
        public:
            WakeSignal() {
                ensure_winsock();
#ifdef _WIN32
                fd_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
                if (fd_ == kInvalidSocket) {
                    return;
                }
                sockaddr_in addr{};
                addr.sin_family = AF_INET;
                addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                addr.sin_port = 0;
                if (::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
                    close_socket(fd_);
                    fd_ = kInvalidSocket;
                    return;
                }
                int len = sizeof(addr_);
                if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr_), &len) != 0 || !set_nonblocking(fd_)) {
                    close_socket(fd_);
                    fd_ = kInvalidSocket;
                }
#else
                int fds[2]{-1, -1};
                if (::pipe(fds) == 0) {
                    for (int fd : fds) {
                        const int fd_flags = ::fcntl(fd, F_GETFD, 0);
                        if (fd_flags >= 0) {
                            (void) ::fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
                        }
                    }
                    if (set_nonblocking(fds[0]) && set_nonblocking(fds[1])) {
                        read_fd_ = fds[0];
                        write_fd_ = fds[1];
                    } else {
                        ::close(fds[0]);
                        ::close(fds[1]);
                    }
                }
#endif
            }

            ~WakeSignal() {
#ifdef _WIN32
                close_socket(fd_);
#else
                if (read_fd_ >= 0) {
                    ::close(read_fd_);
                }
                if (write_fd_ >= 0) {
                    ::close(write_fd_);
                }
#endif
            }

            WakeSignal(const WakeSignal&) = delete;
            WakeSignal& operator=(const WakeSignal&) = delete;

            [[nodiscard]] bool valid() const {
#ifdef _WIN32
                return fd_ != kInvalidSocket;
#else
                return read_fd_ >= 0 && write_fd_ >= 0;
#endif
            }

            [[nodiscard]] SocketFd poll_fd() const {
#ifdef _WIN32
                return fd_;
#else
                return read_fd_;
#endif
            }

            void notify() {
                const char byte = 1;
#ifdef _WIN32
                if (fd_ != kInvalidSocket) {
                    (void) ::sendto(fd_, &byte, 1, 0, reinterpret_cast<const sockaddr*>(&addr_), sizeof(addr_));
                }
#else
                if (write_fd_ >= 0) {
                    (void) ::write(write_fd_, &byte, 1);
                }
#endif
            }

            void drain() {
                char buf[64];
#ifdef _WIN32
                if (fd_ != kInvalidSocket) {
                    while (::recv(fd_, buf, sizeof(buf), 0) > 0) {
                    }
                }
#else
                if (read_fd_ >= 0) {
                    while (::read(read_fd_, buf, sizeof(buf)) > 0) {
                    }
                }
#endif
            }

        private:
#ifdef _WIN32
            SocketFd fd_ = kInvalidSocket;
            sockaddr_in addr_{};
#else
            int read_fd_ = -1;
            int write_fd_ = -1;
#endif
        };

        struct ParsedUrl {
            int family = AF_INET;
            sockaddr_storage addr{};
            socklen_t addr_len = 0;
            std::string host_header;
            uint16_t port = 80;
            std::string target;
        };

        bool has_control_chars(std::string_view value) {
            return std::ranges::any_of(value, [](unsigned char c) { return c <= 0x1F || c == 0x7F; });
        }

        std::string to_lower_ascii(std::string_view s) {
            std::string out;
            out.reserve(s.size());
            for (unsigned char c : s) {
                out.push_back(static_cast<char>(std::tolower(c)));
            }
            return out;
        }

        bool is_loopback_v4(const in_addr& addr) { return (ntohl(addr.s_addr) >> 24) == 127u; }

        bool is_loopback_v6(const in6_addr& addr) {
            for (int i = 0; i < 15; ++i) {
                if (addr.s6_addr[i] != 0) {
                    return false;
                }
            }
            return addr.s6_addr[15] == 1;
        }

        std::expected<ParsedUrl, std::string> parse_ws_url(std::string_view url) {
            if (url.starts_with("wss://")) {
                return std::unexpected("wss:// is not supported by loopback TestSignalingSocket; use ws://");
            }
            if (!url.starts_with("ws://") || has_control_chars(url)) {
                return std::unexpected("invalid ws:// URL");
            }

            const std::string_view rest = url.substr(5);
            const size_t path_pos = rest.find_first_of("/?");
            const std::string_view authority = path_pos == std::string_view::npos ? rest : rest.substr(0, path_pos);
            if (authority.empty()) {
                return std::unexpected("WebSocket URL missing host");
            }

            ParsedUrl parsed;
            if (path_pos == std::string_view::npos) {
                parsed.target = "/";
            } else if (rest[path_pos] == '?') {
                parsed.target = "/" + std::string(rest.substr(path_pos));
            } else {
                parsed.target = std::string(rest.substr(path_pos));
            }

            std::string_view host_part;
            std::string_view port_part;
            bool is_ipv6_literal = false;
            if (authority.front() == '[') {
                is_ipv6_literal = true;
                const size_t close = authority.find(']');
                if (close == std::string_view::npos || close == 1) {
                    return std::unexpected("invalid IPv6 host in WebSocket URL");
                }
                host_part = authority.substr(1, close - 1);
                if (close + 1 < authority.size()) {
                    if (authority[close + 1] != ':') {
                        return std::unexpected("invalid port separator after IPv6 host");
                    }
                    port_part = authority.substr(close + 2);
                }
            } else {
                const size_t colon = authority.rfind(':');
                if (colon != std::string_view::npos) {
                    host_part = authority.substr(0, colon);
                    port_part = authority.substr(colon + 1);
                } else {
                    host_part = authority;
                }
            }

            if (host_part.empty()) {
                return std::unexpected("empty host in WebSocket URL");
            }

            if (!port_part.empty()) {
                uint32_t value = 0;
                for (char ch : port_part) {
                    if (ch < '0' || ch > '9') {
                        return std::unexpected("invalid port in WebSocket URL");
                    }
                    value = value * 10 + static_cast<uint32_t>(ch - '0');
                    if (value > 65535) {
                        return std::unexpected("port out of range in WebSocket URL");
                    }
                }
                if (value == 0) {
                    return std::unexpected("port must be non-zero");
                }
                parsed.port = static_cast<uint16_t>(value);
            }

            const std::string host_str(host_part);
            if (is_ipv6_literal) {
                sockaddr_in6 sin6{};
                sin6.sin6_family = AF_INET6;
                sin6.sin6_port = htons(parsed.port);
                if (::inet_pton(AF_INET6, host_str.c_str(), &sin6.sin6_addr) != 1 || !is_loopback_v6(sin6.sin6_addr)) {
                    return std::unexpected("TestSignalingSocket only supports loopback IPv6 ([::1])");
                }
                parsed.family = AF_INET6;
                std::memcpy(&parsed.addr, &sin6, sizeof(sin6));
                parsed.addr_len = sizeof(sin6);
            } else {
                sockaddr_in sin{};
                sin.sin_family = AF_INET;
                sin.sin_port = htons(parsed.port);
                if (to_lower_ascii(host_str) == "localhost") {
                    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                } else if (::inet_pton(AF_INET, host_str.c_str(), &sin.sin_addr) != 1 ||
                           !is_loopback_v4(sin.sin_addr)) {
                    return std::unexpected(
                        "TestSignalingSocket only supports loopback addresses (127.x.x.x, localhost, [::1])");
                }
                parsed.family = AF_INET;
                std::memcpy(&parsed.addr, &sin, sizeof(sin));
                parsed.addr_len = sizeof(sin);
            }

            parsed.host_header = is_ipv6_literal ? ("[" + host_str + "]") : host_str;
            if (parsed.port != 80) {
                parsed.host_header += ":" + std::to_string(parsed.port);
            }
            return parsed;
        }

        std::string base64_encode(const uint8_t* data, size_t size) {
            std::string out(4 * ((size + 2) / 3), '\0');
            const size_t written = EVP_EncodeBlock(reinterpret_cast<uint8_t*>(out.data()), data, size);
            out.resize(written);
            return out;
        }

        std::string ws_accept_value(std::string_view key) {
            std::string input;
            input.reserve(key.size() + kWsMagicGuid.size());
            input.append(key);
            input.append(kWsMagicGuid);

            std::array<uint8_t, SHA_DIGEST_LENGTH> digest{};
            SHA1(reinterpret_cast<const uint8_t*>(input.data()), input.size(), digest.data());
            return base64_encode(digest.data(), digest.size());
        }

        std::string trim_ascii(std::string_view s) {
            size_t start = 0;
            while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
                ++start;
            }
            size_t end = s.size();
            while (end > start &&
                   (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
                --end;
            }
            return std::string(s.substr(start, end - start));
        }

        bool header_contains_token(std::string_view header, std::string_view token) {
            const std::string lower_token = to_lower_ascii(token);
            size_t pos = 0;
            while (pos <= header.size()) {
                const size_t comma = header.find(',', pos);
                const std::string_view part =
                    comma == std::string_view::npos ? header.substr(pos) : header.substr(pos, comma - pos);
                if (to_lower_ascii(trim_ascii(part)) == lower_token) {
                    return true;
                }
                if (comma == std::string_view::npos) {
                    break;
                }
                pos = comma + 1;
            }
            return false;
        }

        bool is_valid_wire_close_code(uint16_t code) {
            // RFC 6455 section 7.4.1: valid codes on the wire exclude 1004, 1005, 1006, 1015, <1000, >=5000.
            if (code >= 1000 && code <= 1003) {
                return true;
            }
            if (code >= 1007 && code <= 1014) {
                return true;
            }
            return code >= 3000 && code <= 4999;
        }

        bool is_valid_utf8(std::string_view text) {
            size_t i = 0;
            while (i < text.size()) {
                const uint8_t b0 = static_cast<uint8_t>(text[i]);
                if (b0 <= 0x7Fu) {
                    ++i;
                    continue;
                }
                if (b0 >= 0xC2u && b0 <= 0xDFu) {
                    if (i + 1 >= text.size()) {
                        return false;
                    }
                    const uint8_t b1 = static_cast<uint8_t>(text[i + 1]);
                    if ((b1 & 0xC0u) != 0x80u) {
                        return false;
                    }
                    i += 2;
                    continue;
                }
                if (b0 >= 0xE0u && b0 <= 0xEFu) {
                    if (i + 2 >= text.size()) {
                        return false;
                    }
                    const uint8_t b1 = static_cast<uint8_t>(text[i + 1]);
                    const uint8_t b2 = static_cast<uint8_t>(text[i + 2]);
                    if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) {
                        return false;
                    }
                    if ((b0 == 0xE0u && b1 < 0xA0u) || (b0 == 0xEDu && b1 >= 0xA0u)) {
                        return false;
                    }
                    i += 3;
                    continue;
                }
                if (b0 >= 0xF0u && b0 <= 0xF4u) {
                    if (i + 3 >= text.size()) {
                        return false;
                    }
                    const uint8_t b1 = static_cast<uint8_t>(text[i + 1]);
                    const uint8_t b2 = static_cast<uint8_t>(text[i + 2]);
                    const uint8_t b3 = static_cast<uint8_t>(text[i + 3]);
                    if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) {
                        return false;
                    }
                    if ((b0 == 0xF0u && b1 < 0x90u) || (b0 == 0xF4u && b1 >= 0x90u)) {
                        return false;
                    }
                    i += 4;
                    continue;
                }
                return false;
            }
            return true;
        }

        std::vector<uint8_t> encode_client_frame(uint8_t opcode, std::string_view payload) {
            std::vector<uint8_t> frame;
            frame.reserve(14 + payload.size());
            frame.push_back(static_cast<uint8_t>(0x80u | (opcode & 0x0Fu)));

            const size_t len = payload.size();
            if (len < 126) {
                frame.push_back(static_cast<uint8_t>(0x80u | len));
            } else if (len <= 0xFFFFu) {
                frame.push_back(static_cast<uint8_t>(0x80u | 126u));
                frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
                frame.push_back(static_cast<uint8_t>(len & 0xFFu));
            } else {
                frame.push_back(static_cast<uint8_t>(0x80u | 127u));
                const uint64_t len64 = static_cast<uint64_t>(len);
                for (int shift = 56; shift >= 0; shift -= 8) {
                    frame.push_back(static_cast<uint8_t>((len64 >> shift) & 0xFFu));
                }
            }

            std::array<uint8_t, 4> mask{};
            if (RAND_bytes(mask.data(), mask.size()) != 1) {
                mask = {0x37, 0xFA, 0x21, 0x3D};
            }
            frame.insert(frame.end(), mask.begin(), mask.end());

            for (size_t i = 0; i < len; ++i) {
                frame.push_back(static_cast<uint8_t>(static_cast<uint8_t>(payload[i]) ^ mask[i & 3u]));
            }
            return frame;
        }

        std::vector<uint8_t> encode_close_frame(std::optional<uint16_t> code) {
            if (!code) {
                return encode_client_frame(0x8u, {});
            }
            const std::array<char, 2> body{
                static_cast<char>((*code >> 8) & 0xFFu),
                static_cast<char>(*code & 0xFFu),
            };
            return encode_client_frame(0x8u, std::string_view(body.data(), body.size()));
        }

        std::ptrdiff_t send_nonblocking(SocketFd fd, const uint8_t* data, size_t len) {
#ifdef _WIN32
            const int chunk = static_cast<int>(std::min<size_t>(len, 1u << 20));
            return static_cast<std::ptrdiff_t>(::send(fd, reinterpret_cast<const char*>(data), chunk, 0));
#elif defined(MSG_NOSIGNAL)
            return static_cast<std::ptrdiff_t>(::send(fd, data, len, MSG_NOSIGNAL));
#else
            return static_cast<std::ptrdiff_t>(::send(fd, data, len, 0));
#endif
        }

        std::ptrdiff_t recv_nonblocking(SocketFd fd, uint8_t* data, size_t len) {
#ifdef _WIN32
            const int chunk = static_cast<int>(std::min<size_t>(len, 1u << 20));
            return static_cast<std::ptrdiff_t>(::recv(fd, reinterpret_cast<char*>(data), chunk, 0));
#else
            return static_cast<std::ptrdiff_t>(::recv(fd, data, len, 0));
#endif
        }

        void shutdown_write(SocketFd fd) {
#ifdef _WIN32
            (void) ::shutdown(fd, SD_SEND);
#else
            (void) ::shutdown(fd, SHUT_WR);
#endif
        }

        void configure_connected_socket(SocketFd fd) {
            const int one = 1;
            (void) ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
#ifdef SO_NOSIGPIPE
            (void) ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&one), sizeof(one));
#endif
        }

        int remaining_ms(Clock::time_point deadline) {
            const auto now = Clock::now();
            if (now >= deadline) {
                return 0;
            }
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            return static_cast<int>(std::min<int64_t>(ms, 60'000));
        }

    } // namespace

    struct TestSignalingSocket::Connection {
        enum class State
        {
            Opening,
            Open,
            Closing,
            Closed,
        };

        Connection(ParsedUrl parsed_url, std::string token, Handlers cb)
            : url(std::move(parsed_url))
            , bearer_token(std::move(token))
            , handlers(std::move(cb)) {}

        ParsedUrl url;
        std::string bearer_token;
        WakeSignal wake;

        // Held by open() across thread creation and active_ publication so the worker
        // never fires callbacks or observes itself before thread is assigned.
        std::mutex start_mutex;

        std::mutex mutex;
        Handlers handlers;
        struct OutboxEntry {
            std::shared_ptr<const std::vector<uint8_t>> data;
            bool is_pong = false;
        };

        State state = State::Opening;
        bool close_requested = false;
        bool retired = false;
        std::deque<OutboxEntry> outbox;
        size_t outbox_offset = 0;
        size_t outbox_bytes = 0;
        size_t queued_pongs = 0;

        std::thread thread;

        void run();
        void queue_frame_locked(std::vector<uint8_t> frame, bool is_pong = false);

    private:
        [[nodiscard]] bool should_abort_handshake();
        [[nodiscard]] bool is_retired();
        void emit_open();
        void emit_binary(std::string payload);
        void emit_rejected(int status);
        void emit_error(std::string error);
        void emit_closed();

        std::expected<SocketFd, std::string> connect_tcp(Clock::time_point deadline);
        bool send_all(SocketFd fd, const uint8_t* data, size_t size, Clock::time_point deadline, std::string& error);
        std::expected<void, std::string> perform_handshake(SocketFd fd,
                                                           Clock::time_point deadline,
                                                           std::vector<uint8_t>& rx_buf,
                                                           std::optional<int>& rejected_status);
        bool flush_outbox(SocketFd fd, std::optional<Clock::time_point> deadline, bool& has_more, std::string& error);

        bool closed_reported_ = false;
    };

    bool TestSignalingSocket::Connection::should_abort_handshake() {
        std::scoped_lock lock(mutex);
        return retired || close_requested;
    }

    bool TestSignalingSocket::Connection::is_retired() {
        std::scoped_lock lock(mutex);
        return retired;
    }

    void TestSignalingSocket::Connection::emit_open() {
        std::function<void()> cb;
        {
            std::scoped_lock lock(mutex);
            if (retired) {
                return;
            }
            cb = handlers.on_open;
        }
        if (cb) {
            cb();
        }
    }

    void TestSignalingSocket::Connection::emit_binary(std::string payload) {
        std::function<void(std::string)> cb;
        {
            std::scoped_lock lock(mutex);
            if (retired) {
                return;
            }
            cb = handlers.on_binary;
        }
        if (cb) {
            cb(std::move(payload));
        }
    }

    void TestSignalingSocket::Connection::emit_rejected(int status) {
        std::function<void(int)> cb;
        {
            std::scoped_lock lock(mutex);
            if (retired) {
                return;
            }
            cb = handlers.on_rejected;
        }
        if (cb) {
            cb(status);
        }
    }

    void TestSignalingSocket::Connection::emit_error(std::string error) {
        std::function<void(std::string)> cb;
        {
            std::scoped_lock lock(mutex);
            if (retired) {
                return;
            }
            cb = handlers.on_error;
        }
        if (cb) {
            cb(std::move(error));
        }
    }

    void TestSignalingSocket::Connection::emit_closed() {
        if (closed_reported_) {
            return;
        }
        closed_reported_ = true;

        std::function<void()> cb;
        {
            std::scoped_lock lock(mutex);
            state = State::Closed;
            if (retired) {
                return;
            }
            cb = handlers.on_closed;
        }
        if (cb) {
            cb();
        }
    }

    std::expected<SocketFd, std::string> TestSignalingSocket::Connection::connect_tcp(Clock::time_point deadline) {
        ensure_winsock();

        if (should_abort_handshake()) {
            return std::unexpected("connection cancelled");
        }

        SocketFd fd = ::socket(url.family, SOCK_STREAM, IPPROTO_TCP);
        if (fd == kInvalidSocket) {
            return std::unexpected("failed to create socket");
        }
        if (!set_nonblocking(fd)) {
            close_socket(fd);
            return std::unexpected("failed to set socket non-blocking");
        }

        const int rc = ::connect(fd, reinterpret_cast<const sockaddr*>(&url.addr), url.addr_len);
        if (rc == 0) {
            configure_connected_socket(fd);
            return fd;
        }

        const int err = last_socket_error();
        if (!is_in_progress(err)) {
            close_socket(fd);
            return std::unexpected("connect failed with error " + std::to_string(err));
        }

        std::string last_error = "TCP connect timed out";
        bool ok = false;
        while (!should_abort_handshake()) {
            const int timeout = remaining_ms(deadline);
            if (timeout <= 0) {
                last_error = "TCP connect timed out";
                break;
            }

            PollFd fds[2]{};
            fds[0].fd = wake.poll_fd();
            fds[0].events = POLLIN;
            fds[1].fd = fd;
            fds[1].events = POLLOUT;

            const int ready = poll_fds(fds, 2, timeout);
            if (ready < 0) {
#ifndef _WIN32
                if (errno == EINTR) {
                    continue;
                }
#endif
                last_error = "poll during connect failed";
                break;
            }
            if (ready == 0) {
                last_error = "TCP connect timed out";
                break;
            }
            if (fds[0].revents & POLLIN) {
                wake.drain();
                if (should_abort_handshake()) {
                    last_error = "connection cancelled";
                    break;
                }
            }
            if (fds[1].revents & (POLLOUT | POLLERR | POLLHUP)) {
                int so_error = 0;
                socklen_t len = sizeof(so_error);
                if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len) == 0 &&
                    so_error == 0) {
                    ok = true;
                } else {
                    last_error = "TCP connect rejected with error " + std::to_string(so_error);
                }
                break;
            }
        }

        if (!ok) {
            close_socket(fd);
            return std::unexpected(last_error);
        }
        configure_connected_socket(fd);
        return fd;
    }

    bool TestSignalingSocket::Connection::send_all(SocketFd fd,
                                                   const uint8_t* data,
                                                   size_t size,
                                                   Clock::time_point deadline,
                                                   std::string& error) {
        size_t sent = 0;
        while (sent < size) {
            if (should_abort_handshake()) {
                error = "connection cancelled";
                return false;
            }
            const auto n = send_nonblocking(fd, data + sent, size - sent);
            if (n > 0) {
                sent += static_cast<size_t>(n);
                continue;
            }
            const int err = last_socket_error();
            if (n < 0 && is_would_block(err)) {
                const int timeout = remaining_ms(deadline);
                if (timeout <= 0) {
                    error = "WebSocket handshake write timed out";
                    return false;
                }
                PollFd fds[2]{};
                fds[0].fd = wake.poll_fd();
                fds[0].events = POLLIN;
                fds[1].fd = fd;
                fds[1].events = POLLOUT;
                const int ready = poll_fds(fds, 2, timeout);
                if (ready <= 0) {
#ifndef _WIN32
                    if (ready < 0 && errno == EINTR) {
                        continue;
                    }
#endif
                    error = "WebSocket handshake write timed out";
                    return false;
                }
                if (fds[0].revents & POLLIN) {
                    wake.drain();
                }
                continue;
            }
            error = "WebSocket handshake write failed";
            return false;
        }
        return true;
    }

    std::expected<void, std::string>
    TestSignalingSocket::Connection::perform_handshake(SocketFd fd,
                                                       Clock::time_point deadline,
                                                       std::vector<uint8_t>& rx_buf,
                                                       std::optional<int>& rejected_status) {
        std::array<uint8_t, 16> nonce{};
        if (RAND_bytes(nonce.data(), nonce.size()) != 1) {
            return std::unexpected("failed to generate WebSocket key");
        }
        const std::string ws_key = base64_encode(nonce.data(), nonce.size());
        const std::string expected_accept = ws_accept_value(ws_key);

        std::string request;
        request.reserve(256 + url.target.size() + bearer_token.size());
        request += "GET " + url.target + " HTTP/1.1\r\n";
        request += "Host: " + url.host_header + "\r\n";
        request += "Upgrade: websocket\r\n";
        request += "Connection: Upgrade\r\n";
        request += "Sec-WebSocket-Key: " + ws_key + "\r\n";
        request += "Sec-WebSocket-Version: 13\r\n";
        if (!bearer_token.empty()) {
            request += "Authorization: Bearer " + bearer_token + "\r\n";
        }
        request += "\r\n";

        std::string write_error;
        if (!send_all(fd, reinterpret_cast<const uint8_t*>(request.data()), request.size(), deadline, write_error)) {
            return std::unexpected(write_error);
        }

        std::string header_buf;
        size_t header_end = std::string::npos;
        std::array<uint8_t, 4096> chunk{};

        while (header_end == std::string::npos) {
            if (should_abort_handshake()) {
                return std::unexpected("connection cancelled");
            }
            const int timeout = remaining_ms(deadline);
            if (timeout <= 0) {
                return std::unexpected("WebSocket handshake timed out");
            }

            PollFd fds[2]{};
            fds[0].fd = wake.poll_fd();
            fds[0].events = POLLIN;
            fds[1].fd = fd;
            fds[1].events = POLLIN;

            const int ready = poll_fds(fds, 2, timeout);
            if (ready < 0) {
#ifndef _WIN32
                if (errno == EINTR) {
                    continue;
                }
#endif
                return std::unexpected("poll during handshake failed");
            }
            if (ready == 0) {
                return std::unexpected("WebSocket handshake timed out");
            }
            if (fds[0].revents & POLLIN) {
                wake.drain();
                if (should_abort_handshake()) {
                    return std::unexpected("connection cancelled");
                }
            }
            if (!(fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
                continue;
            }

            const auto n = recv_nonblocking(fd, chunk.data(), chunk.size());
            if (n > 0) {
                header_buf.append(reinterpret_cast<const char*>(chunk.data()), static_cast<size_t>(n));
                header_end = header_buf.find("\r\n\r\n");
                if (header_end == std::string::npos && header_buf.size() > kMaxHandshakeBytes) {
                    return std::unexpected("WebSocket handshake response too large");
                }
            } else if (n == 0) {
                return std::unexpected("connection closed during WebSocket handshake");
            } else {
                const int err = last_socket_error();
                if (!is_would_block(err)) {
                    return std::unexpected("recv failed during WebSocket handshake");
                }
            }
        }

        const std::string_view headers_view(header_buf.data(), header_end);
        const size_t first_crlf = headers_view.find("\r\n");
        const std::string_view status_line =
            first_crlf == std::string_view::npos ? headers_view : headers_view.substr(0, first_crlf);

        if (!status_line.starts_with("HTTP/1.")) {
            return std::unexpected("invalid HTTP status line");
        }
        const size_t space1 = status_line.find(' ');
        if (space1 == std::string_view::npos || space1 + 4 > status_line.size()) {
            return std::unexpected("malformed HTTP status line");
        }
        int status_code = 0;
        for (size_t i = 0; i < 3; ++i) {
            const char c = status_line[space1 + 1 + i];
            if (c < '0' || c > '9') {
                return std::unexpected("non-numeric HTTP status code");
            }
            status_code = status_code * 10 + (c - '0');
        }
        if (status_code != 101) {
            rejected_status = status_code;
            return std::unexpected("WebSocket upgrade rejected with HTTP status " + std::to_string(status_code));
        }

        std::string upgrade_header;
        std::string connection_header;
        std::string accept_header;
        bool seen_accept = false;

        size_t pos = first_crlf == std::string_view::npos ? headers_view.size() : first_crlf + 2;
        while (pos < headers_view.size()) {
            const size_t next = headers_view.find("\r\n", pos);
            const std::string_view line =
                next == std::string_view::npos ? headers_view.substr(pos) : headers_view.substr(pos, next - pos);
            const size_t colon = line.find(':');
            if (colon != std::string_view::npos) {
                const std::string name = to_lower_ascii(trim_ascii(line.substr(0, colon)));
                const std::string val = trim_ascii(line.substr(colon + 1));
                if (name == "upgrade") {
                    upgrade_header = val;
                } else if (name == "connection") {
                    if (!connection_header.empty()) {
                        connection_header += ", ";
                    }
                    connection_header += val;
                } else if (name == "sec-websocket-accept") {
                    if (seen_accept) {
                        return std::unexpected("duplicate Sec-WebSocket-Accept header");
                    }
                    seen_accept = true;
                    accept_header = val;
                } else if (name == "sec-websocket-extensions") {
                    if (!val.empty()) {
                        return std::unexpected("unsolicited Sec-WebSocket-Extensions header");
                    }
                } else if (name == "sec-websocket-protocol") {
                    if (!val.empty()) {
                        return std::unexpected("unsolicited Sec-WebSocket-Protocol header");
                    }
                }
            }
            if (next == std::string_view::npos) {
                break;
            }
            pos = next + 2;
        }

        if (to_lower_ascii(upgrade_header) != "websocket") {
            return std::unexpected("missing Upgrade: websocket header");
        }
        if (!header_contains_token(connection_header, "upgrade")) {
            return std::unexpected("missing Connection: Upgrade header");
        }
        if (!seen_accept || accept_header != expected_accept) {
            return std::unexpected("mismatched Sec-WebSocket-Accept header");
        }

        const size_t body_start = header_end + 4;
        if (body_start < header_buf.size()) {
            const auto* begin = reinterpret_cast<const uint8_t*>(header_buf.data() + body_start);
            rx_buf.insert(rx_buf.end(), begin, begin + (header_buf.size() - body_start));
        }
        return {};
    }

    void TestSignalingSocket::Connection::queue_frame_locked(std::vector<uint8_t> frame, bool is_pong) {
        const size_t frame_size = frame.size();
        if (is_pong && (queued_pongs >= kMaxQueuedPongs || outbox_bytes + frame_size > kMaxOutboxBytes)) {
            return;
        }
        outbox_bytes += frame_size;
        if (is_pong) {
            ++queued_pongs;
        }
        outbox.push_back(OutboxEntry{std::make_shared<const std::vector<uint8_t>>(std::move(frame)), is_pong});
    }

    bool TestSignalingSocket::Connection::flush_outbox(SocketFd fd,
                                                       std::optional<Clock::time_point> deadline,
                                                       bool& has_more,
                                                       std::string& error) {
        while (true) {
            std::shared_ptr<const std::vector<uint8_t>> chunk;
            size_t offset = 0;
            {
                std::scoped_lock lock(mutex);
                if (outbox.empty()) {
                    has_more = false;
                    return true;
                }
                chunk = outbox.front().data;
                offset = outbox_offset;
            }
            if (deadline && Clock::now() >= *deadline) {
                has_more = true;
                return true;
            }

            const auto n = send_nonblocking(fd, chunk->data() + offset, chunk->size() - offset);
            if (n > 0) {
                std::scoped_lock lock(mutex);
                if (!outbox.empty() && outbox.front().data == chunk) {
                    outbox_offset += static_cast<size_t>(n);
                    if (outbox_offset >= outbox.front().data->size()) {
                        outbox_bytes -= outbox.front().data->size();
                        if (outbox.front().is_pong && queued_pongs > 0) {
                            --queued_pongs;
                        }
                        outbox.pop_front();
                        outbox_offset = 0;
                    }
                }
                continue;
            }
            if (n < 0 && is_would_block(last_socket_error())) {
                has_more = true;
                return true;
            }
            error = "WebSocket write failed";
            return false;
        }
    }

    void TestSignalingSocket::Connection::run() {
        if (!wake.valid()) {
            emit_error("failed to initialize signaling wake signal");
            emit_closed();
            return;
        }

        const auto handshake_deadline = Clock::now() + kHandshakeTimeout;
        const auto fd_result = connect_tcp(handshake_deadline);
        if (!fd_result) {
            if (!should_abort_handshake()) {
                emit_error(fd_result.error());
            }
            emit_closed();
            return;
        }

        const SocketFd fd = *fd_result;
        std::vector<uint8_t> rx_buf;
        size_t rx_offset = 0;
        std::optional<int> rejected_status;

        const auto handshake = perform_handshake(fd, handshake_deadline, rx_buf, rejected_status);
        if (!handshake) {
            close_socket(fd);
            if (!should_abort_handshake()) {
                if (rejected_status) {
                    emit_rejected(*rejected_status);
                }
                emit_error(handshake.error());
            }
            emit_closed();
            return;
        }

        bool aborted_on_open = false;
        {
            std::scoped_lock lock(mutex);
            if (retired || close_requested) {
                state = State::Closed;
                aborted_on_open = true;
            } else {
                state = State::Open;
            }
        }
        if (aborted_on_open) {
            close_socket(fd);
            emit_closed();
            return;
        }
        emit_open();

        bool close_frame_queued = false;
        bool peer_close_received = false;
        bool peer_eof = false;
        bool write_half_shutdown = false;
        Clock::time_point close_deadline{};
        Clock::time_point retire_deadline{};
        bool retire_deadline_set = false;

        bool in_fragment = false;
        uint8_t fragment_opcode = 0;
        std::string fragment_buf;

        auto process_rx = [&](std::string& proto_error) -> bool {
            while (true) {
                if (is_retired()) {
                    return true;
                }
                const size_t avail = rx_buf.size() - rx_offset;
                if (avail < 2) {
                    break;
                }
                const uint8_t* p = rx_buf.data() + rx_offset;
                const bool fin = (p[0] & 0x80u) != 0;
                const uint8_t rsv = p[0] & 0x70u;
                const uint8_t opcode = p[0] & 0x0Fu;
                const bool masked = (p[1] & 0x80u) != 0;
                const uint8_t len7 = p[1] & 0x7Fu;
                uint64_t payload_len = len7;
                size_t header_len = 2;

                if (rsv != 0) {
                    proto_error = "WebSocket frame has non-zero RSV bits";
                    return false;
                }
                if (masked) {
                    proto_error = "server WebSocket frame must not be masked";
                    return false;
                }
                if (len7 == 126) {
                    if (avail < 4) {
                        break;
                    }
                    payload_len = (static_cast<uint64_t>(p[2]) << 8) | static_cast<uint64_t>(p[3]);
                    if (payload_len < 126) {
                        proto_error = "non-minimal 16-bit WebSocket frame length";
                        return false;
                    }
                    header_len = 4;
                } else if (len7 == 127) {
                    if (avail < 10) {
                        break;
                    }
                    payload_len = 0;
                    for (int i = 0; i < 8; ++i) {
                        payload_len = (payload_len << 8) | static_cast<uint64_t>(p[2 + i]);
                    }
                    if ((payload_len >> 63) != 0) {
                        proto_error = "invalid 64-bit WebSocket frame length";
                        return false;
                    }
                    if (payload_len <= 0xFFFFu) {
                        proto_error = "non-minimal 64-bit WebSocket frame length";
                        return false;
                    }
                    header_len = 10;
                }

                if (payload_len > kMaxFrameBytes) {
                    proto_error = "WebSocket frame exceeds maximum allowed size";
                    return false;
                }
                if (avail < header_len + static_cast<size_t>(payload_len)) {
                    break;
                }

                const std::string_view payload(reinterpret_cast<const char*>(p + header_len),
                                               static_cast<size_t>(payload_len));
                rx_offset += header_len + static_cast<size_t>(payload_len);

                if (opcode >= 0x8u) {
                    if (!fin || payload_len > 125) {
                        proto_error = "invalid WebSocket control frame";
                        return false;
                    }
                    if (opcode == 0x9u) {
                        std::scoped_lock lock(mutex);
                        if (state == State::Open && !close_requested && !retired) {
                            queue_frame_locked(encode_client_frame(0xAu, payload), true);
                        }
                    } else if (opcode == 0xAu) {
                        // Pong: nothing to do.
                    } else if (opcode == 0x8u) {
                        if (payload.size() == 1) {
                            proto_error = "invalid 1-byte WebSocket Close payload";
                            return false;
                        }
                        std::optional<uint16_t> reply_code;
                        if (payload.size() >= 2) {
                            const uint16_t code = static_cast<uint16_t>((static_cast<uint8_t>(payload[0]) << 8) |
                                                                        static_cast<uint8_t>(payload[1]));
                            if (!is_valid_wire_close_code(code)) {
                                proto_error = "invalid WebSocket Close status code " + std::to_string(code);
                                return false;
                            }
                            if (!is_valid_utf8(payload.substr(2))) {
                                proto_error = "invalid UTF-8 in WebSocket Close reason";
                                return false;
                            }
                            reply_code = code;
                        }
                        peer_close_received = true;
                        if (!close_frame_queued) {
                            std::scoped_lock lock(mutex);
                            state = State::Closing;
                            queue_frame_locked(encode_close_frame(reply_code));
                            close_frame_queued = true;
                            close_deadline = Clock::now() + kCloseFlushTimeout;
                        }
                        break;
                    } else {
                        proto_error = "unknown WebSocket control opcode";
                        return false;
                    }
                    continue;
                }

                if (opcode == 0x1u || opcode == 0x2u) {
                    if (in_fragment) {
                        proto_error = "new WebSocket data frame while fragmented message is open";
                        return false;
                    }
                    if (fin) {
                        if (opcode == 0x2u) {
                            emit_binary(std::string(payload));
                        }
                    } else {
                        in_fragment = true;
                        fragment_opcode = opcode;
                        fragment_buf.assign(payload.data(), payload.size());
                    }
                } else if (opcode == 0x0u) {
                    if (!in_fragment) {
                        proto_error = "unexpected WebSocket continuation frame";
                        return false;
                    }
                    if (fragment_buf.size() + payload.size() > kMaxFrameBytes) {
                        proto_error = "fragmented WebSocket message exceeds maximum size";
                        return false;
                    }
                    fragment_buf.append(payload.data(), payload.size());
                    if (fin) {
                        const uint8_t msg_opcode = fragment_opcode;
                        std::string completed = std::move(fragment_buf);
                        fragment_buf.clear();
                        in_fragment = false;
                        fragment_opcode = 0;
                        if (msg_opcode == 0x2u) {
                            emit_binary(std::move(completed));
                        }
                    }
                } else {
                    proto_error = "unknown WebSocket data opcode";
                    return false;
                }
            }

            if (rx_offset == rx_buf.size()) {
                rx_buf.clear();
                rx_offset = 0;
            } else if (rx_offset >= 64 * 1024) {
                rx_buf.erase(rx_buf.begin(), rx_buf.begin() + static_cast<std::ptrdiff_t>(rx_offset));
                rx_offset = 0;
            }
            return true;
        };

        std::string fatal_error;

        // Process any WebSocket frames that arrived in the same TCP segment as the HTTP 101 response.
        if (!rx_buf.empty()) {
            if (!process_rx(fatal_error)) {
                close_socket(fd);
                emit_error(fatal_error);
                emit_closed();
                return;
            }
        }

        std::array<uint8_t, 16 * 1024> read_chunk{};
        while (true) {
            bool retired_now = false;
            bool want_write = false;
            {
                std::scoped_lock lock(mutex);
                retired_now = retired;
                if (close_requested && !close_frame_queued) {
                    state = State::Closing;
                    queue_frame_locked(encode_close_frame(1000));
                    close_frame_queued = true;
                    close_deadline = Clock::now() + kCloseFlushTimeout;
                }
                want_write = !outbox.empty();
            }

            if (retired_now) {
                if (!retire_deadline_set) {
                    retire_deadline = Clock::now() + kRetireFlushTimeout;
                    retire_deadline_set = true;
                }
                if (!want_write || Clock::now() >= retire_deadline) {
                    break;
                }
            }

            if (want_write) {
                std::optional<Clock::time_point> flush_deadline;
                if (retired_now) {
                    flush_deadline = retire_deadline;
                } else if (close_frame_queued) {
                    flush_deadline = close_deadline;
                }
                bool still_more = false;
                std::string write_err;
                if (!flush_outbox(fd, flush_deadline, still_more, write_err)) {
                    if (!close_frame_queued && !is_retired()) {
                        fatal_error = std::move(write_err);
                    }
                    break;
                }
                want_write = still_more;
            }

            if (retired_now && !want_write) {
                break;
            }

            if (close_frame_queued && !want_write) {
                if (!write_half_shutdown) {
                    shutdown_write(fd);
                    write_half_shutdown = true;
                }
                if (peer_close_received || peer_eof || Clock::now() >= close_deadline) {
                    break;
                }
            }

            int timeout_ms = -1;
            if (retired_now) {
                timeout_ms = remaining_ms(retire_deadline);
                if (timeout_ms <= 0) {
                    break;
                }
            } else if (close_frame_queued) {
                timeout_ms = remaining_ms(close_deadline);
                if (timeout_ms <= 0) {
                    break;
                }
            }

            PollFd fds[2]{};
            fds[0].fd = wake.poll_fd();
            fds[0].events = POLLIN;
            fds[1].fd = fd;
            fds[1].events = static_cast<short>(((retired_now || peer_eof) ? 0 : POLLIN) | (want_write ? POLLOUT : 0));

            const int ready = poll_fds(fds, 2, timeout_ms);
            if (ready < 0) {
#ifndef _WIN32
                if (errno == EINTR) {
                    continue;
                }
#endif
                if (!close_frame_queued && !is_retired()) {
                    fatal_error = "poll failed";
                }
                break;
            }
            if (ready == 0) {
                if (retired_now && Clock::now() >= retire_deadline) {
                    break;
                }
                if (close_frame_queued && Clock::now() >= close_deadline) {
                    break;
                }
                continue;
            }

            if (fds[0].revents & POLLIN) {
                wake.drain();
            }

            if (fds[1].revents & POLLOUT) {
                std::optional<Clock::time_point> flush_deadline;
                if (retired_now) {
                    flush_deadline = retire_deadline;
                } else if (close_frame_queued) {
                    flush_deadline = close_deadline;
                }
                bool still_more = false;
                std::string write_err;
                if (!flush_outbox(fd, flush_deadline, still_more, write_err)) {
                    if (!close_frame_queued && !is_retired()) {
                        fatal_error = std::move(write_err);
                    }
                    break;
                }
            }

            if (!retired_now && !peer_eof && (fds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
                const auto n = recv_nonblocking(fd, read_chunk.data(), read_chunk.size());
                if (n > 0) {
                    if ((rx_buf.size() - rx_offset) + static_cast<size_t>(n) > kMaxRxBufferBytes) {
                        fatal_error = "WebSocket receive buffer exceeded maximum size";
                        break;
                    }
                    rx_buf.insert(rx_buf.end(), read_chunk.data(), read_chunk.data() + n);
                    if (!process_rx(fatal_error)) {
                        break;
                    }
                } else if (n == 0) {
                    peer_eof = true;
                    bool still_pending = false;
                    {
                        std::scoped_lock lock(mutex);
                        still_pending = !outbox.empty();
                    }
                    if (!(close_frame_queued && still_pending)) {
                        break;
                    }
                } else if (!is_would_block(last_socket_error())) {
                    if (!close_frame_queued && !is_retired()) {
                        fatal_error = "WebSocket read failed";
                    }
                    break;
                }
            }
        }

        close_socket(fd);
        if (!fatal_error.empty() && !is_retired()) {
            emit_error(std::move(fatal_error));
        }
        emit_closed();
    }

    void TestSignalingSocket::retire_connection(std::shared_ptr<Connection> conn) {
        if (!conn) {
            return;
        }
        {
            std::scoped_lock lock(conn->mutex);
            conn->retired = true;
            conn->close_requested = true;
            conn->handlers = {};
            if (conn->state == Connection::State::Opening) {
                conn->outbox.clear();
                conn->outbox_offset = 0;
                conn->outbox_bytes = 0;
                conn->queued_pongs = 0;
            }
        }
        conn->wake.notify();
        if (conn->thread.joinable()) {
            if (conn->thread.get_id() != std::this_thread::get_id()) {
                conn->thread.join();
            } else {
                conn->thread.detach();
            }
        }
    }

    TestSignalingSocket::~TestSignalingSocket() {
        while (true) {
            std::shared_ptr<Connection> conn;
            {
                std::unique_lock lock(mutex_);
                destroyed_ = true;
                conn = std::exchange(active_, {});
                if (!conn) {
                    if (in_flight_opens_ == 0) {
                        break;
                    }
                    cv_.wait(lock, [&] { return active_ != nullptr || in_flight_opens_ == 0; });
                    continue;
                }
            }
            retire_connection(std::move(conn));
        }
    }

    std::expected<void, std::string>
    TestSignalingSocket::open(const std::string& url, const std::string& bearer_token, Handlers handlers) {
        const auto parsed = parse_ws_url(url);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        if (has_control_chars(bearer_token)) {
            return std::unexpected("invalid characters in bearer token");
        }

        std::shared_ptr<Connection> previous;
        {
            std::scoped_lock lock(mutex_);
            if (destroyed_) {
                return std::unexpected("signaling socket is shutting down");
            }
            ++in_flight_opens_;
            previous = std::exchange(active_, {});
        }
        struct InFlightGuard {
            TestSignalingSocket* self;
            ~InFlightGuard() {
                std::scoped_lock lock(self->mutex_);
                --self->in_flight_opens_;
                self->cv_.notify_all();
            }
        } in_flight{this};

        retire_connection(std::move(previous));

        auto conn = std::make_shared<Connection>(*parsed, bearer_token, std::move(handlers));
        std::shared_ptr<Connection> raced;
        bool aborted_by_destroy = false;
        {
            // Keep worker paused on start_mutex until conn->thread is assigned and active_ is published.
            std::scoped_lock start_lock(conn->start_mutex);
            conn->thread = std::thread([conn] {
                {
                    std::scoped_lock wait_start(conn->start_mutex);
                }
                conn->run();
            });
            std::scoped_lock lock(mutex_);
            if (destroyed_) {
                aborted_by_destroy = true;
            } else {
                raced = std::exchange(active_, conn);
            }
        }
        if (aborted_by_destroy) {
            retire_connection(std::move(conn));
            return std::unexpected("signaling socket is shutting down");
        }
        retire_connection(std::move(raced));
        return {};
    }

    bool TestSignalingSocket::send(const std::string& payload) {
        std::shared_ptr<Connection> conn;
        {
            std::scoped_lock lock(mutex_);
            conn = active_;
        }
        if (!conn) {
            return false;
        }
        {
            std::scoped_lock lock(conn->mutex);
            if (conn->retired || conn->close_requested || conn->state != Connection::State::Open) {
                return false;
            }
            auto frame = encode_client_frame(0x2u, payload);
            if (conn->outbox_bytes + frame.size() > kMaxOutboxBytes) {
                return false;
            }
            conn->queue_frame_locked(std::move(frame));
        }
        conn->wake.notify();
        return true;
    }

    void TestSignalingSocket::close() {
        std::shared_ptr<Connection> conn;
        {
            std::scoped_lock lock(mutex_);
            conn = active_;
        }
        if (!conn) {
            return;
        }
        {
            std::scoped_lock lock(conn->mutex);
            conn->close_requested = true;
        }
        conn->wake.notify();
    }

} // namespace test_util
