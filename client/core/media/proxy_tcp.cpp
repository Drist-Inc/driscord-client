#include "media/proxy_tcp.hpp"

#include "api/task_queue/pending_task_safety_flag.h"
#include "api/task_queue/task_queue_base.h"
#include "api/units/time_delta.h"
#include "rtc_base/async_socket.h"
#include "rtc_base/base64.h"
#include "rtc_base/socket_factory.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <utility>

namespace driscord::media::detail {
    namespace {
        using webrtc::Socket;
        using webrtc::SocketAddress;
        using namespace std::string_literals;
        enum class Command
        {
            Connect,
            Associate
        };
        constexpr size_t kMaxHeaders = 16384;

        bool domain(std::string_view host) {
            return !host.empty() && host.size() <= 255 && std::ranges::all_of(host, [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                       c == '.' || c == '_';
            });
        }

        bool valid_proxy(const CallProxy& proxy, Command command) {
            if (!proxy.port || proxy.host.empty() || proxy.host.find('\0') != std::string::npos ||
                (proxy.username.empty() && !proxy.password.empty()))
                return false;
            switch (proxy.type) {
                case CallProxy::Type::Socks5:
                    return proxy.username.size() <= 255 && proxy.password.size() <= 255 &&
                           proxy.username.empty() == proxy.password.empty();
                case CallProxy::Type::Http:
                    return command == Command::Connect && proxy.username.find(':') == std::string::npos &&
                           proxy.username.size() <= 255 && proxy.password.size() <= 255;
                case CallProxy::Type::System:
                    return false;
            }
            return false;
        }

        std::string http_connect(const SocketAddress& target, const CallProxy& proxy) {
            const auto authority = target.ToString();
            std::string request = "CONNECT " + authority + " HTTP/1.1\r\nHost: " + authority + "\r\n";
            if (!proxy.username.empty()) {
                request += "Proxy-Authorization: Basic " + webrtc::Base64Encode(proxy.username + ":" + proxy.password) +
                           "\r\n";
            }
            return request + "\r\n";
        }

        class ProxySocket final : public webrtc::AsyncSocketAdapter {
        public:
            ProxySocket(std::unique_ptr<Socket> socket,
                        const CallProxy& proxy,
                        SocketAddress endpoint,
                        int family,
                        Command command)
                : AsyncSocketAdapter(socket.release())
                , proxy_(proxy)
                , endpoint_(std::move(endpoint))
                , family_(family)
                , command_(command) {}

            int Bind(const SocketAddress& local) override {
                // ICE validates the logical interface of the candidate. The proxy
                // itself can be on loopback or use a different address family.
                const SocketAddress any(webrtc::GetAnyIP(family_), local.port());
                if (GetSocket()->Bind(any) != 0)
                    return -1;
                local_ = local;
                return 0;
            }

            SocketAddress GetLocalAddress() const override {
                auto actual = GetSocket()->GetLocalAddress();
                if (local_.IsNil() || local_.IsAnyIP())
                    return actual;
                auto result = local_;
                result.SetPort(actual.port());
                return result;
            }

            SocketAddress GetRemoteAddress() const override { return target_; }

            int Connect(const SocketAddress& addr) override {
                if (phase_ != Phase::Idle)
                    return reject(EALREADY);
                if (command_ == Command::Connect && (!addr.port() || (!addr.IsUnresolvedIP() && addr.IsAnyIP())))
                    return reject(EADDRNOTAVAIL);
                if (addr.IsUnresolvedIP() && !domain(addr.hostname()))
                    return reject(EADDRNOTAVAIL);
                // Never interpolate a supplied hostname after it has resolved.
                target_ = addr.IsUnresolvedIP() ? addr : SocketAddress(addr.ipaddr(), addr.port());
                phase_ = Phase::Dialing;
                if (auto* queue = webrtc::TaskQueueBase::Current()) {
                    queue->PostDelayedTask(webrtc::SafeTask(safety_.flag(),
                                                            [this] {
                                                                if (GetState() == CS_CONNECTING)
                                                                    fail(ECONNABORTED);
                                                            }),
                                           webrtc::TimeDelta::Seconds(10));
                }
                if (GetSocket()->Connect(endpoint_) == 0 || GetSocket()->IsBlocking())
                    return 0;
                const int error = GetError();
                Close();
                return reject(error);
            }

            ConnState GetState() const override {
                if (phase_ == Phase::Open)
                    return CS_CONNECTED;
                if (phase_ == Phase::Idle || phase_ == Phase::Closed)
                    return CS_CLOSED;
                return CS_CONNECTING;
            }

            int Send(const void* data, size_t size) override {
                if (phase_ != Phase::Open)
                    return unavailable();
                return GetSocket()->Send(data, size);
            }

            int SendTo(const void* data, size_t size, const SocketAddress& addr) override {
                if (addr != target_)
                    return reject(EADDRNOTAVAIL);
                return Send(data, size);
            }

            int Recv(void* data, size_t size, int64_t* timestamp) override {
                if (phase_ != Phase::Open)
                    return unavailable();
                if (input_.empty())
                    return GetSocket()->Recv(data, size, timestamp);
                const auto length = std::min(size, input_.size());
                if (length == 0)
                    return 0;
                std::memcpy(data, input_.data(), length);
                input_.erase(0, length);
                if (timestamp)
                    *timestamp = -1;
                return static_cast<int>(length);
            }

            int RecvFrom(void* data, size_t size, SocketAddress* addr, int64_t* timestamp) override {
                const int result = Recv(data, size, timestamp);
                if (result >= 0 && addr)
                    *addr = target_;
                return result;
            }

            int Listen(int) override { return reject(SOCKET_EACCES); }
            Socket* Accept(SocketAddress*) override {
                SetError(SOCKET_EACCES);
                return nullptr;
            }

            int Close() override {
                if (phase_ == Phase::Closed)
                    return 0;
                phase_ = Phase::Closed;
                input_.clear();
                output_.clear();
                target_.Clear();
                return GetSocket()->Close();
            }

        private:
            enum class Phase
            {
                Idle,
                Dialing,
                Method,
                Authentication,
                Reply,
                Http,
                Open,
                Closed
            };
            const CallProxy proxy_;
            const SocketAddress endpoint_;
            const int family_;
            const Command command_;
            SocketAddress local_;
            SocketAddress target_;
            Phase phase_ = Phase::Idle;
            std::string input_;
            std::string output_;
            webrtc::ScopedTaskSafety safety_;

            int reject(int error) {
                SetError(error);
                return -1;
            }

            int unavailable() { return reject(GetState() == CS_CONNECTING ? EWOULDBLOCK : ENOTCONN); }

            void fail(int error) {
                if (phase_ == Phase::Closed)
                    return;
                Close();
                SetError(error);
                NotifyCloseEvent(this, error);
            }

            void OnCloseEvent(Socket*, int error) override {
                fail(error == 0 && phase_ != Phase::Open ? ECONNABORTED : error);
            }

            void OnConnectEvent(Socket*) override {
                if (phase_ != Phase::Dialing)
                    return;
                if (proxy_.type == CallProxy::Type::Http) {
                    send_request(Phase::Http, http_connect(target_, proxy_));
                    return;
                }
                send_request(Phase::Method, proxy_.username.empty() ? "\x05\x01\x00"s : "\x05\x01\x02"s);
            }

            void OnWriteEvent(Socket*) override {
                if (phase_ == Phase::Open) {
                    NotifyWriteEvent(this);
                } else {
                    flush();
                }
            }

            void send_request(Phase next, std::string request) {
                phase_ = next;
                input_.clear();
                output_ = std::move(request);
                flush();
            }

            void flush() {
                while (!output_.empty()) {
                    const auto n = GetSocket()->Send(output_.data(), output_.size());
                    if (n < 0 && GetSocket()->IsBlocking())
                        return;
                    if (n <= 0)
                        return fail(n < 0 ? GetError() : ECONNABORTED);
                    output_.erase(0, static_cast<size_t>(n));
                }
            }

            void OnReadEvent(Socket*) override {
                if (phase_ == Phase::Open)
                    return NotifyReadEvent(this);
                if (GetState() != CS_CONNECTING)
                    return;
                std::array<char, 2048> bytes;
                const int n = GetSocket()->Recv(bytes.data(), bytes.size(), nullptr);
                if (n < 0 && GetSocket()->IsBlocking())
                    return;
                if (n <= 0)
                    return fail(n < 0 ? GetError() : ECONNABORTED);
                if (!output_.empty())
                    return fail(ECONNABORTED);
                input_.append(bytes.data(), static_cast<size_t>(n));
                switch (phase_) {
                    case Phase::Method:
                    case Phase::Authentication:
                        return authenticate();
                    case Phase::Reply:
                        return socks_reply();
                    case Phase::Http:
                        return http_reply();
                    case Phase::Idle:
                    case Phase::Dialing:
                    case Phase::Open:
                    case Phase::Closed:
                        return fail(ECONNABORTED);
                }
            }

            void authenticate() {
                if (input_.size() < 2)
                    return;
                const bool password = !proxy_.username.empty();
                const char version = phase_ == Phase::Method ? 5 : 1;
                const char expected = phase_ == Phase::Method && password ? 2 : 0;
                if (input_.size() != 2 || input_[0] != version || input_[1] != expected)
                    return fail(SOCKET_EACCES);
                if (phase_ == Phase::Method && password) {
                    std::string auth(1, 1);
                    auth += static_cast<char>(proxy_.username.size());
                    auth += proxy_.username;
                    auth += static_cast<char>(proxy_.password.size());
                    auth += proxy_.password;
                    return send_request(Phase::Authentication, std::move(auth));
                }
                auto request = command_ == Command::Connect ? "\x05\x01\x00"s : "\x05\x03\x00"s;
                if (!append_socks_address(request, target_))
                    return fail(EADDRNOTAVAIL);
                send_request(Phase::Reply, std::move(request));
            }

            void socks_reply() {
                if (input_.size() < 5)
                    return;
                if (input_[0] != 5 || input_[1] != 0 || input_[2] != 0)
                    return fail(ECONNREFUSED);
                const auto type = input_[3];
                const size_t start = type == 3 ? 5 : 4;
                size_t length;
                switch (type) {
                    case 1:
                        length = 4;
                        break;
                    case 4:
                        length = 16;
                        break;
                    case 3:
                        length = static_cast<unsigned char>(input_[4]);
                        break;
                    default:
                        return fail(EADDRNOTAVAIL);
                }
                const auto end = start + length;
                if (!length)
                    return fail(EADDRNOTAVAIL);
                if (input_.size() < end + 2)
                    return;
                if (command_ == Command::Associate) {
                    const auto port =
                        static_cast<unsigned char>(input_[end]) * 256 + static_cast<unsigned char>(input_[end + 1]);
                    if (!port)
                        return fail(EADDRNOTAVAIL);
                    if (type == 3) {
                        auto host = input_.substr(start, length);
                        if (!domain(host))
                            return fail(EADDRNOTAVAIL);
                        target_ = SocketAddress(host, port);
                    } else {
                        if (type == 1) {
                            in_addr ip;
                            std::memcpy(&ip, input_.data() + start, sizeof(ip));
                            target_ = SocketAddress(webrtc::IPAddress(ip), port);
                        } else {
                            in6_addr ip;
                            std::memcpy(&ip, input_.data() + start, sizeof(ip));
                            target_ = SocketAddress(webrtc::IPAddress(ip), port);
                        }
                        if (target_.IsAnyIP()) {
                            target_ = GetSocket()->GetRemoteAddress();
                            target_.SetPort(port);
                        }
                    }
                }
                ready(end + 2);
            }

            void http_reply() {
                const auto end = input_.find("\r\n\r\n");
                if (end == std::string::npos) {
                    if (input_.size() >= kMaxHeaders)
                        fail(EMSGSIZE);
                    return;
                }
                const auto status = std::string_view(input_).substr(0, input_.find("\r\n"));
                if (end + 4 > kMaxHeaders || !(status.starts_with("HTTP/1.1 ") || status.starts_with("HTTP/1.0 ")) ||
                    status.size() < 12 || status[9] != '2' || status[10] < '0' || status[10] > '9' ||
                    status[11] < '0' || status[11] > '9' || (status.size() > 12 && status[12] != ' '))
                    return fail(ECONNREFUSED);
                ready(end + 4);
            }

            void ready(size_t consumed) {
                input_.erase(0, consumed);
                phase_ = Phase::Open;
                auto safety = safety_.flag();
                NotifyConnectEvent(this);
                if (safety->alive() && phase_ == Phase::Open && !input_.empty())
                    NotifyReadEvent(this);
            }
        };

        std::unique_ptr<Socket>
        make_socket(webrtc::SocketFactory& factory, int family, const CallProxy& proxy, Command command) {
            if (!valid_proxy(proxy, command))
                return nullptr;
            const SocketAddress endpoint(proxy.host, proxy.port);
            if (endpoint.IsUnresolvedIP()) {
                if (!domain(proxy.host))
                    return nullptr;
            } else {
                if (endpoint.IsAnyIP())
                    return nullptr;
                family = endpoint.family();
            }
            if (family != AF_INET && family != AF_INET6)
                return nullptr;
            auto socket = factory.Create(family, SOCK_STREAM);
            if (!socket)
                return nullptr;
            return std::make_unique<ProxySocket>(std::move(socket), proxy, endpoint, family, command);
        }
    } // namespace

    bool append_socks_address(std::string& bytes, const webrtc::SocketAddress& address) {
        if (address.IsUnresolvedIP()) {
            const auto& host = address.hostname();
            if (!domain(host))
                return false;
            bytes += '\x03';
            bytes += static_cast<char>(host.size());
            bytes += host;
        } else if (address.family() == AF_INET) {
            const auto ip = address.ipaddr().ipv4_address();
            bytes += '\x01';
            bytes.append(reinterpret_cast<const char*>(&ip), sizeof(ip));
        } else if (address.family() == AF_INET6) {
            const auto ip = address.ipaddr().ipv6_address();
            bytes += '\x04';
            bytes.append(reinterpret_cast<const char*>(&ip), sizeof(ip));
        } else {
            return false;
        }
        bytes += static_cast<char>(address.port() >> 8);
        bytes += static_cast<char>(address.port() & 255);
        return true;
    }

    std::unique_ptr<webrtc::Socket>
    proxy_tcp_socket(webrtc::SocketFactory& factory, int family, const CallProxy& proxy) {
        return make_socket(factory, family, proxy, Command::Connect);
    }

    std::unique_ptr<webrtc::Socket>
    proxy_udp_control_socket(webrtc::SocketFactory& factory, int family, const CallProxy& proxy) {
        return make_socket(factory, family, proxy, Command::Associate);
    }
} // namespace driscord::media::detail
