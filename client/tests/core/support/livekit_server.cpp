#include "livekit_server.hpp"

#include "wait_helpers.hpp"

#include <openssl/base64.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace test_util {
    namespace {
        using Clock = std::chrono::steady_clock;
        const LiveKitCredentials kTestCredentials{"testkey", "test-secret-at-least-thirty-two-characters"};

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
        bool is_in_progress(int err) { return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS; }
        bool is_would_block(int err) { return err == WSAEWOULDBLOCK; }
        int poll_one(SocketFd fd, short events, int timeout_ms, short& revents) {
            WSAPOLLFD pfd{};
            pfd.fd = fd;
            pfd.events = events;
            const int rc = ::WSAPoll(&pfd, 1, timeout_ms);
            revents = pfd.revents;
            return rc;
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

        bool set_nonblocking(SocketFd fd) {
            const int flags = ::fcntl(fd, F_GETFL, 0);
            return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
        }

        int last_socket_error() { return errno; }
        bool is_in_progress(int err) { return err == EINPROGRESS; }
        bool is_would_block(int err) { return err == EAGAIN || err == EWOULDBLOCK; }
        int poll_one(SocketFd fd, short events, int timeout_ms, short& revents) {
            pollfd pfd{};
            pfd.fd = fd;
            pfd.events = events;
            const int rc = ::poll(&pfd, 1, timeout_ms);
            revents = pfd.revents;
            return rc;
        }
#endif

        std::filesystem::path create_server_directory() {
            std::filesystem::path parent;
#ifndef _WIN32
            std::error_code ec;
            const std::filesystem::path shm("/dev/shm");
            if (std::filesystem::is_directory(shm, ec) && ::access("/dev/shm", W_OK | X_OK) == 0) {
                parent = shm;
            }
#endif
            if (parent.empty()) {
                parent = std::filesystem::temp_directory_path();
            }

            static std::atomic<uint64_t> counter{0};
            std::random_device rd;
            for (int attempt = 0; attempt < 16; ++attempt) {
                const auto name = "driscord-livekit-" + std::to_string(rd()) + "-" + std::to_string(counter++);
                const auto candidate = parent / name;
                std::error_code ec;
                if (std::filesystem::create_directory(candidate, ec)) {
                    return candidate;
                }
            }
            return {};
        }

        std::string json_escape(std::string_view input) {
            std::string out;
            out.reserve(input.size() + 8);
            for (unsigned char c : input) {
                switch (c) {
                    case '"':
                        out += "\\\"";
                        break;
                    case '\\':
                        out += "\\\\";
                        break;
                    case '\b':
                        out += "\\b";
                        break;
                    case '\f':
                        out += "\\f";
                        break;
                    case '\n':
                        out += "\\n";
                        break;
                    case '\r':
                        out += "\\r";
                        break;
                    case '\t':
                        out += "\\t";
                        break;
                    default:
                        if (c < 0x20u) {
                            char buf[8];
                            std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                            out += buf;
                        } else {
                            out.push_back(static_cast<char>(c));
                        }
                        break;
                }
            }
            return out;
        }

        std::string base64url(const uint8_t* data, size_t size) {
            std::string encoded(4 * ((size + 2) / 3), '\0');
            const size_t len = EVP_EncodeBlock(reinterpret_cast<uint8_t*>(encoded.data()), data, size);
            encoded.resize(len);
            for (char& ch : encoded) {
                if (ch == '+') {
                    ch = '-';
                } else if (ch == '/') {
                    ch = '_';
                }
            }
            while (!encoded.empty() && encoded.back() == '=') {
                encoded.pop_back();
            }
            return encoded;
        }

        std::string base64url(std::string_view data) {
            return base64url(reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }

        std::string grants_json(LiveKitRole role, const std::string& room) {
            const std::string escaped_room = json_escape(room);
            switch (role) {
                case LiveKitRole::Participant:
                    return R"({"room":")" + escaped_room +
                           R"(","roomJoin":true,"canPublish":true,"canSubscribe":true,"canPublishData":true,"canUpdateOwnMetadata":true})";
                case LiveKitRole::Admin:
                    return R"({"roomCreate":true,"roomList":true,"roomAdmin":true})";
                case LiveKitRole::Preview:
                    return R"({"room":")" + escaped_room +
                           R"(","roomJoin":true,"canPublish":false,"canSubscribe":false,"canPublishData":true,"canUpdateOwnMetadata":false,"hidden":false})";
            }
            return "{}";
        }

        struct ProbeSocket {
            SocketFd fd = kInvalidSocket;
            uint16_t port = 0;

            ~ProbeSocket() { close(); }
            void close() {
                close_socket(fd);
                fd = kInvalidSocket;
            }
        };

        bool reserve_ephemeral_port(int socktype, ProbeSocket& out) {
            ensure_winsock();
            SocketFd fd = ::socket(AF_INET, socktype, 0);
            if (fd == kInvalidSocket) {
                return false;
            }
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
            addr.sin_port = 0;
            if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
                close_socket(fd);
                return false;
            }
            if (socktype == SOCK_STREAM && ::listen(fd, 1) != 0) {
                close_socket(fd);
                return false;
            }
            socklen_t len = sizeof(addr);
            if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
                close_socket(fd);
                return false;
            }
            out.fd = fd;
            out.port = ntohs(addr.sin_port);
            return out.port != 0;
        }

        bool can_connect_loopback(uint16_t port, int timeout_ms) {
            ensure_winsock();
            SocketFd fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (fd == kInvalidSocket) {
                return false;
            }
            if (!set_nonblocking(fd)) {
                close_socket(fd);
                return false;
            }
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(port);

            const int rc = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
            if (rc == 0) {
                close_socket(fd);
                return true;
            }
            if (!is_in_progress(last_socket_error())) {
                close_socket(fd);
                return false;
            }

            short revents = 0;
            const int ready = poll_one(fd, POLLOUT, timeout_ms, revents);
            bool ok = false;
            if (ready > 0 && (revents & (POLLOUT | POLLERR | POLLHUP))) {
                int so_error = 0;
                socklen_t len = sizeof(so_error);
                ok = ::getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len) == 0 &&
                     so_error == 0;
            }
            close_socket(fd);
            return ok;
        }

        bool check_version_1_13_8(const std::string& binary) {
#ifdef _WIN32
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;
            HANDLE read_pipe = nullptr;
            HANDLE write_pipe = nullptr;
            if (!::CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
                return false;
            }
            ::SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOA si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = write_pipe;
            si.hStdError = write_pipe;
            si.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);

            PROCESS_INFORMATION pi{};
            std::string cmd = "\"" + binary + "\" --version";
            const BOOL ok =
                ::CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
            ::CloseHandle(write_pipe);
            if (!ok) {
                ::CloseHandle(read_pipe);
                return false;
            }

            std::string output;
            const auto deadline = Clock::now() + std::chrono::seconds(120);
            char buf[512];
            bool exited = false;
            auto drain_pipe = [&] {
                while (output.size() < 65536) {
                    DWORD avail = 0;
                    if (!::PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) {
                        break;
                    }
                    const DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
                    DWORD got = 0;
                    if (!::ReadFile(read_pipe, buf, to_read, &got, nullptr) || got == 0) {
                        break;
                    }
                    output.append(buf, got);
                }
            };
            while (Clock::now() < deadline) {
                DWORD avail = 0;
                if (!::PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr)) {
                    break;
                }
                if (avail > 0) {
                    const DWORD to_read = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(buf)));
                    DWORD got = 0;
                    if (!::ReadFile(read_pipe, buf, to_read, &got, nullptr) || got == 0) {
                        break;
                    }
                    if (output.size() < 65536) {
                        output.append(buf, got);
                    }
                    continue;
                }
                const auto remaining =
                    std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
                if (remaining <= 0) {
                    break;
                }
                const DWORD wait_ms = static_cast<DWORD>(std::min<int64_t>(remaining, 25));
                const DWORD waited = ::WaitForSingleObject(pi.hProcess, wait_ms);
                if (waited == WAIT_OBJECT_0) {
                    drain_pipe();
                    exited = true;
                    break;
                }
                if (waited != WAIT_TIMEOUT) {
                    break;
                }
            }
            ::CloseHandle(read_pipe);
            if (!exited) {
                const auto remaining =
                    std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
                const DWORD wait_ms = remaining > 0 ? static_cast<DWORD>(remaining) : 0;
                if (::WaitForSingleObject(pi.hProcess, wait_ms) == WAIT_OBJECT_0) {
                    exited = true;
                } else {
                    ::TerminateProcess(pi.hProcess, 1);
                    ::WaitForSingleObject(pi.hProcess, 5'000);
                }
            }
            DWORD exit_code = 1;
            const bool clean_exit = exited && ::GetExitCodeProcess(pi.hProcess, &exit_code) && exit_code == 0;
            ::CloseHandle(pi.hThread);
            ::CloseHandle(pi.hProcess);
            return clean_exit &&
                   (output.find("1.13.8") != std::string::npos || output.find("1.13.11") != std::string::npos);
#else
            int fds[2]{-1, -1};
            if (::pipe(fds) != 0) {
                return false;
            }
            // Prepare execv arguments before fork() so the child only calls
            // async-signal-safe functions.
            std::string arg0 = binary;
            std::string arg1 = "--version";
            char* const argv[] = {arg0.data(), arg1.data(), nullptr};
            const pid_t pid = ::fork();
            if (pid < 0) {
                ::close(fds[0]);
                ::close(fds[1]);
                return false;
            }
            if (pid == 0) {
                ::close(fds[0]);
                (void) ::dup2(fds[1], STDOUT_FILENO);
                (void) ::dup2(fds[1], STDERR_FILENO);
                ::close(fds[1]);
                ::execv(argv[0], argv);
                _exit(127);
            }
            ::close(fds[1]);
            (void) set_nonblocking(fds[0]);

            std::string output;
            const auto deadline = Clock::now() + std::chrono::seconds(120);
            char buf[512];
            while (true) {
                const auto now = Clock::now();
                if (now >= deadline) {
                    ::kill(pid, SIGKILL);
                    break;
                }
                const int timeout = static_cast<int>(
                    std::min<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count(),
                                      1000));
                short revents = 0;
                const int ready = poll_one(fds[0], POLLIN, timeout, revents);
                if (ready < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    break;
                }
                if (ready == 0) {
                    continue;
                }
                const ssize_t n = ::read(fds[0], buf, sizeof(buf));
                if (n > 0) {
                    if (output.size() < 65536) {
                        const size_t space = 65536 - output.size();
                        output.append(buf, std::min(static_cast<size_t>(n), space));
                    }
                } else if (n == 0) {
                    break;
                } else if (!is_would_block(errno)) {
                    break;
                }
            }
            ::close(fds[0]);

            int status = 0;
            bool reaped = false;
            while (true) {
                const pid_t rc = ::waitpid(pid, &status, WNOHANG);
                if (rc == pid) {
                    reaped = true;
                    break;
                }
                if (rc < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    break;
                }
                if (Clock::now() >= deadline) {
                    ::kill(pid, SIGKILL);
                    const auto kill_deadline = Clock::now() + std::chrono::seconds(5);
                    while (Clock::now() < kill_deadline) {
                        const pid_t killed = ::waitpid(pid, &status, WNOHANG);
                        if (killed == pid || (killed < 0 && errno != EINTR)) {
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return reaped && WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
                   (output.find("1.13.8") != std::string::npos || output.find("1.13.11") != std::string::npos);
#endif
        }

        struct HttpHostPort {
            std::string host;
            std::string host_header;
            uint16_t port = 80;
        };

        std::expected<HttpHostPort, std::string> parse_http_endpoint(std::string_view url) {
            std::string_view rest;
            if (url.starts_with("wss://") || url.starts_with("https://")) {
                return std::unexpected("TLS DeleteRoom requires Qt transport (use livekit_soak_tls)");
            }
            if (url.starts_with("ws://")) {
                rest = url.substr(5);
            } else if (url.starts_with("http://")) {
                rest = url.substr(7);
            } else {
                return std::unexpected("unsupported URL scheme for DeleteRoom");
            }
            const size_t slash = rest.find_first_of("/?");
            const std::string_view authority = slash == std::string_view::npos ? rest : rest.substr(0, slash);
            if (authority.empty()) {
                return std::unexpected("missing host in DeleteRoom URL");
            }

            HttpHostPort result;
            std::string_view host_part;
            std::string_view port_part;
            bool ipv6 = false;
            if (authority.front() == '[') {
                ipv6 = true;
                const size_t close = authority.find(']');
                if (close == std::string_view::npos || close == 1) {
                    return std::unexpected("invalid IPv6 host in DeleteRoom URL");
                }
                host_part = authority.substr(1, close - 1);
                if (close + 1 < authority.size() && authority[close + 1] == ':') {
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
                return std::unexpected("empty host in DeleteRoom URL");
            }
            if (!port_part.empty()) {
                uint32_t value = 0;
                for (char ch : port_part) {
                    if (ch < '0' || ch > '9') {
                        return std::unexpected("invalid port in DeleteRoom URL");
                    }
                    value = value * 10 + static_cast<uint32_t>(ch - '0');
                    if (value > 65535) {
                        return std::unexpected("port out of range in DeleteRoom URL");
                    }
                }
                if (value == 0) {
                    return std::unexpected("port must be non-zero");
                }
                result.port = static_cast<uint16_t>(value);
            }
            result.host = std::string(host_part);
            result.host_header = ipv6 ? ("[" + result.host + "]") : result.host;
            if (result.port != 80) {
                result.host_header += ":" + std::to_string(result.port);
            }
            return result;
        }
    } // namespace

    std::string livekit_token(const LiveKitCredentials& credentials,
                              const std::string& room,
                              const std::string& identity,
                              LiveKitRole role,
                              std::chrono::seconds ttl) {
        const auto now =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        const std::string payload = R"({"iss":")" + json_escape(credentials.key) + R"(","sub":")" +
                                    json_escape(identity) + R"(","nbf":)" + std::to_string(now - 1) + R"(,"exp":)" +
                                    std::to_string(now + static_cast<int64_t>(ttl.count())) + R"(,"video":)" +
                                    grants_json(role, room) + "}";
        const std::string body = base64url(R"({"alg":"HS256","typ":"JWT"})") + '.' + base64url(payload);

        std::array<uint8_t, EVP_MAX_MD_SIZE> mac{};
        unsigned int mac_len = 0;
        (void) HMAC(EVP_sha256(),
                    credentials.secret.data(),
                    static_cast<int>(credentials.secret.size()),
                    reinterpret_cast<const uint8_t*>(body.data()),
                    body.size(),
                    mac.data(),
                    &mac_len);
        return body + '.' + base64url(mac.data(), mac_len);
    }

    std::expected<void, std::string>
    delete_livekit_room(const std::string& url, const LiveKitCredentials& credentials, const std::string& room) {
        const auto endpoint = parse_http_endpoint(url);
        if (!endpoint) {
            return std::unexpected(endpoint.error());
        }

        ensure_winsock();
        struct LoopbackTarget {
            sockaddr_storage addr{};
            socklen_t len = 0;
            int family = AF_UNSPEC;
        };
        auto resolve_loopback = [](std::string_view host,
                                   uint16_t port) -> std::expected<std::vector<LoopbackTarget>, std::string> {
            std::vector<LoopbackTarget> out;
            auto is_localhost = [](std::string_view h) {
                if (h.size() != 9) {
                    return false;
                }
                constexpr std::string_view ref = "localhost";
                for (size_t i = 0; i < ref.size(); ++i) {
                    const char c = h[i];
                    if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != ref[i]) {
                        return false;
                    }
                }
                return true;
            };
            auto add_v4 = [&](in_addr ip) {
                LoopbackTarget t;
                sockaddr_in sa{};
                sa.sin_family = AF_INET;
                sa.sin_addr = ip;
                sa.sin_port = htons(port);
                std::memcpy(&t.addr, &sa, sizeof(sa));
                t.len = sizeof(sa);
                t.family = AF_INET;
                out.push_back(t);
            };
            auto add_v6 = [&](in6_addr ip) {
                LoopbackTarget t;
                sockaddr_in6 sa{};
                sa.sin6_family = AF_INET6;
                sa.sin6_addr = ip;
                sa.sin6_port = htons(port);
                std::memcpy(&t.addr, &sa, sizeof(sa));
                t.len = sizeof(sa);
                t.family = AF_INET6;
                out.push_back(t);
            };

            if (is_localhost(host)) {
                in_addr v4{};
                v4.s_addr = htonl(INADDR_LOOPBACK);
                add_v4(v4);
                in6_addr v6{};
                v6.s6_addr[15] = 1;
                add_v6(v6);
                return out;
            }
            const std::string host_str(host);
            in_addr v4{};
            if (::inet_pton(AF_INET, host_str.c_str(), &v4) == 1) {
                if ((ntohl(v4.s_addr) & 0xFF000000u) != 0x7F000000u) {
                    return std::unexpected("DeleteRoom in Qt-free core tests only supports loopback addresses");
                }
                add_v4(v4);
                return out;
            }
            in6_addr v6{};
            if (::inet_pton(AF_INET6, host_str.c_str(), &v6) == 1) {
                in6_addr loopback{};
                loopback.s6_addr[15] = 1;
                if (std::memcmp(&v6, &loopback, sizeof(v6)) != 0) {
                    return std::unexpected("DeleteRoom in Qt-free core tests only supports loopback addresses");
                }
                add_v6(v6);
                return out;
            }
            return std::unexpected("DeleteRoom in Qt-free core tests only supports loopback addresses");
        };

        const auto targets = resolve_loopback(endpoint->host, endpoint->port);
        if (!targets) {
            return std::unexpected(targets.error());
        }

        const auto deadline = Clock::now() + std::chrono::seconds(10);
        SocketFd fd = kInvalidSocket;
        for (const auto& target : *targets) {
            SocketFd candidate = ::socket(target.family, SOCK_STREAM, IPPROTO_TCP);
            if (candidate == kInvalidSocket) {
                continue;
            }
            if (!set_nonblocking(candidate)) {
                close_socket(candidate);
                continue;
            }
            const int rc = ::connect(candidate, reinterpret_cast<const sockaddr*>(&target.addr), target.len);
            if (rc == 0) {
                fd = candidate;
                break;
            }
            if (is_in_progress(last_socket_error())) {
                const int timeout = static_cast<int>(std::max<int64_t>(
                    0,
                    std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count()));
                short revents = 0;
                if (poll_one(candidate, POLLOUT, timeout, revents) > 0 && (revents & (POLLOUT | POLLERR | POLLHUP))) {
                    int so_error = 0;
                    socklen_t len = sizeof(so_error);
                    if (::getsockopt(candidate, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len) == 0 &&
                        so_error == 0) {
                        fd = candidate;
                        break;
                    }
                }
            }
            close_socket(candidate);
        }

        if (fd == kInvalidSocket) {
            return std::unexpected("DeleteRoom: failed to connect");
        }

        const std::string body = R"({"room":")" + json_escape(room) + R"("})";
        const std::string token =
            livekit_token(credentials, room, "soak-admin", LiveKitRole::Admin, std::chrono::minutes(5));
        const std::string request = "POST /twirp/livekit.RoomService/DeleteRoom HTTP/1.1\r\n"
                                    "Host: " +
                                    endpoint->host_header +
                                    "\r\n"
                                    "Content-Type: application/json\r\n"
                                    "Authorization: Bearer " +
                                    token +
                                    "\r\n"
                                    "Content-Length: " +
                                    std::to_string(body.size()) +
                                    "\r\n"
                                    "Connection: close\r\n\r\n" +
                                    body;

        size_t sent = 0;
        while (sent < request.size()) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (left <= 0) {
                close_socket(fd);
                return std::unexpected("DeleteRoom timed out");
            }
            short revents = 0;
            const int ready = poll_one(fd, POLLOUT, static_cast<int>(left), revents);
            if (ready <= 0) {
#ifndef _WIN32
                if (ready < 0 && errno == EINTR) {
                    continue;
                }
#endif
                close_socket(fd);
                return std::unexpected("DeleteRoom timed out");
            }
#ifdef _WIN32
            const auto n = ::send(fd, request.data() + sent, static_cast<int>(request.size() - sent), 0);
#elif defined(MSG_NOSIGNAL)
            const auto n = ::send(fd, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
#else
            const auto n = ::send(fd, request.data() + sent, request.size() - sent, 0);
#endif
            if (n > 0) {
                sent += static_cast<size_t>(n);
            } else if (n < 0 && !is_would_block(last_socket_error())) {
                close_socket(fd);
                return std::unexpected("DeleteRoom: write failed");
            }
        }

        std::string response;
        char buf[1024];
        while (response.find("\r\n") == std::string::npos && response.size() < 8192) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (left <= 0) {
                close_socket(fd);
                return std::unexpected("DeleteRoom timed out");
            }
            short revents = 0;
            const int ready = poll_one(fd, POLLIN, static_cast<int>(left), revents);
            if (ready <= 0) {
#ifndef _WIN32
                if (ready < 0 && errno == EINTR) {
                    continue;
                }
#endif
                close_socket(fd);
                return std::unexpected("DeleteRoom timed out");
            }
            const auto n = ::recv(fd, buf, sizeof(buf), 0);
            if (n > 0) {
                response.append(buf, static_cast<size_t>(n));
            } else if (n == 0) {
                break;
            } else if (!is_would_block(last_socket_error())) {
                close_socket(fd);
                return std::unexpected("DeleteRoom: read failed");
            }
        }
        close_socket(fd);

        const size_t space = response.find(' ');
        if (!response.starts_with("HTTP/1.") || space == std::string::npos || space + 4 > response.size() ||
            response[space + 1] < '0' || response[space + 1] > '9' || response[space + 2] < '0' ||
            response[space + 2] > '9' || response[space + 3] < '0' || response[space + 3] > '9') {
            return std::unexpected("DeleteRoom: malformed HTTP response");
        }
        const int code =
            (response[space + 1] - '0') * 100 + (response[space + 2] - '0') * 10 + (response[space + 3] - '0');
        if (code < 200 || code >= 300) {
            return std::unexpected("DeleteRoom: HTTP " + std::to_string(code));
        }
        return {};
    }

    LiveKitServer::LiveKitServer()
        : directory_(create_server_directory()) {}

    LiveKitServer::~LiveKitServer() {
        stop_process();
        if (!directory_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(directory_, ec);
        }
    }

    void LiveKitServer::stop_process() {
#ifdef _WIN32
        if (process_ != nullptr) {
            ::TerminateProcess(process_, 1);
            ::WaitForSingleObject(process_, 5'000);
            ::CloseHandle(process_);
            process_ = nullptr;
        }
#else
        if (process_ > 0) {
            ::kill(process_, SIGKILL);
            int status = 0;
            const auto kill_deadline = Clock::now() + std::chrono::seconds(5);
            while (Clock::now() < kill_deadline) {
                const pid_t rc = ::waitpid(process_, &status, WNOHANG);
                if (rc == process_ || (rc < 0 && errno != EINTR)) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            process_ = 0;
        }
#endif
    }

    bool LiveKitServer::process_running() {
#ifdef _WIN32
        if (process_ == nullptr) {
            return false;
        }
        if (::WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) {
            return true;
        }
        ::CloseHandle(process_);
        process_ = nullptr;
        return false;
#else
        if (process_ <= 0) {
            return false;
        }
        int status = 0;
        const pid_t rc = ::waitpid(process_, &status, WNOHANG);
        if (rc == 0) {
            return true;
        }
        process_ = 0;
        return false;
#endif
    }

    bool LiveKitServer::start(const std::string& binary) {
        if (directory_.empty() || !check_version_1_13_8(binary)) {
            return false;
        }
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (launch(binary)) {
                return true;
            }
            stop_process();
        }
        return false;
    }

    bool LiveKitServer::launch(const std::string& binary) {
        ProbeSocket http, tcp, udp;
        if (!reserve_ephemeral_port(SOCK_STREAM, http) || !reserve_ephemeral_port(SOCK_STREAM, tcp) ||
            !reserve_ephemeral_port(SOCK_DGRAM, udp)) {
            return false;
        }
        port_ = http.port;
        const std::string config =
            "port: " + std::to_string(port_) +
            "\nbind_addresses: [127.0.0.1]\nrtc:\n  tcp_port: " + std::to_string(tcp.port) +
            "\n  udp_port: " + std::to_string(udp.port) +
            "\n  use_external_ip: false\n  node_ip: 127.0.0.1\n  ips:\n    includes: [127.0.0.1/32]\n  "
            "enable_loopback_candidate: true\n  "
            "allow_tcp_fallback: true\n  packet_buffer_size_video: 6000\n  packet_buffer_size_audio: 500\n  "
            "congestion_control:\n    allow_pause: true\naudio:\n  active_red_encoding: true\n  "
            "enable_loss_proxying: true\nkeys:\n  " +
            kTestCredentials.key + ": " + kTestCredentials.secret + "\nlogging:\n  level: info\n";

        const auto config_path = directory_ / "livekit.yaml";
        const auto log_path = directory_ / "server.log";
        {
            std::ofstream file(config_path, std::ios::binary | std::ios::trunc);
            file.write(config.data(), static_cast<std::streamsize>(config.size()));
            if (!file.good()) {
                return false;
            }
        }
        http.close();
        tcp.close();
        udp.close();

#ifdef _WIN32
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE log_handle = ::CreateFileA(log_path.string().c_str(),
                                          GENERIC_WRITE,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          &sa,
                                          CREATE_ALWAYS,
                                          FILE_ATTRIBUTE_NORMAL,
                                          nullptr);
        if (log_handle == INVALID_HANDLE_VALUE) {
            return false;
        }
        STARTUPINFOA si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = log_handle;
        si.hStdError = log_handle;
        si.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
        PROCESS_INFORMATION pi{};
        std::string cmd = "\"" + binary + "\" --config \"" + config_path.string() + "\"";
        const BOOL ok = ::CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
        ::CloseHandle(log_handle);
        if (!ok) {
            return false;
        }
        ::CloseHandle(pi.hThread);
        process_ = pi.hProcess;
#else
        const int log_fd = ::open(log_path.c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
        if (log_fd < 0) {
            return false;
        }
        // Prepare execv arguments before fork() so the child only calls
        // async-signal-safe functions.
        std::string arg0 = binary;
        std::string arg1 = "--config";
        std::string arg2 = config_path.string();
        char* const argv[] = {arg0.data(), arg1.data(), arg2.data(), nullptr};
        const pid_t pid = ::fork();
        if (pid < 0) {
            ::close(log_fd);
            return false;
        }
        if (pid == 0) {
            (void) ::dup2(log_fd, STDOUT_FILENO);
            (void) ::dup2(log_fd, STDERR_FILENO);
            ::close(log_fd);
            ::execv(argv[0], argv);
            _exit(127);
        }
        ::close(log_fd);
        process_ = pid;
#endif

        return wait_until(
                   [&] {
                       if (!process_running()) {
                           return true;
                       }
                       return can_connect_loopback(port_, 50);
                   },
                   std::chrono::seconds(30)) &&
               process_running();
    }

    std::string LiveKitServer::url() const { return "ws://127.0.0.1:" + std::to_string(port_); }

    std::string LiveKitServer::token(const std::string& identity, const std::string& room) const {
        return livekit_token(kTestCredentials, room, identity, LiveKitRole::Participant, std::chrono::minutes(5));
    }

    const LiveKitCredentials& LiveKitServer::credentials() const { return kTestCredentials; }

    std::string LiveKitServer::log() const {
        if (directory_.empty()) {
            return {};
        }
        std::ifstream file(directory_ / "server.log", std::ios::binary);
        if (!file.good()) {
            return {};
        }
        file.seekg(0, std::ios::end);
        const auto size = file.tellg();
        if (size <= 0) {
            return {};
        }
        const auto tail = std::min<std::streamoff>(size, 16000);
        file.seekg(size - tail, std::ios::beg);
        std::string content(static_cast<size_t>(tail), '\0');
        file.read(content.data(), tail);
        return content;
    }

} // namespace test_util
