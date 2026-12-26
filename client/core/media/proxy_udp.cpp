#include "media/proxy_udp.hpp"

#include "media/proxy_tcp.hpp"

#include "api/async_dns_resolver.h"
#include "api/task_queue/pending_task_safety_flag.h"
#include "p2p/base/basic_packet_socket_factory.h"
#include "rtc_base/async_packet_socket.h"
#include "rtc_base/network/received_packet.h"
#include "rtc_base/thread.h"

#include <cerrno>
#include <cstring>
#include <string>
#include <utility>

namespace driscord::media::detail {
    namespace {
        using webrtc::AsyncPacketSocket;
        using webrtc::AsyncSocketPacketOptions;
        using webrtc::ReceivedIpPacket;
        using webrtc::Socket;
        using webrtc::SocketAddress;

        // RFC 1928 section 7. WebRTC delivers and expects resolved endpoints for ICE.
        constexpr std::size_t kIpv4Header = 10;
        constexpr std::size_t kIpv6Header = 22;
        constexpr std::size_t kMaxUdpPayload = 65'507;

        class ProxyUdpSocket final : public AsyncPacketSocket {
        public:
            ProxyUdpSocket(std::unique_ptr<AsyncPacketSocket> udp,
                           std::unique_ptr<Socket> control,
                           SocketAddress local,
                           int relay_family)
                : udp_(std::move(udp))
                , control_(std::move(control))
                , local_(std::move(local))
                , relay_family_(relay_family) {
                udp_->RegisterReceivedPacketCallback(
                    [this](AsyncPacketSocket*, const ReceivedIpPacket& packet) { receive(packet); });
                udp_->SubscribeSentPacket(this, [this](AsyncPacketSocket*, const webrtc::SentPacketInfo& info) {
                    NotifySentPacket(this, info);
                });
                udp_->SubscribeReadyToSend(this, [this](AsyncPacketSocket*) {
                    if (state_ == STATE_BOUND)
                        NotifyReadyToSend(this);
                });
                udp_->SubscribeCloseEvent(this, [this](AsyncPacketSocket*, int error) { fail(error); });

                control_->SubscribeConnectEvent(this, [this](Socket*) { associated(); });
                control_->SubscribeCloseEvent(this, [this](Socket*, int error) { fail(error); });
                // A UDP association lives exactly as long as its idle TCP control channel.
                control_->SubscribeReadEvent(this, [this](Socket*) { fail(ECONNABORTED); });

                auto* network = webrtc::Thread::Current();
                network->PostDelayedTask(webrtc::SafeTask(safety_.flag(),
                                                          [this] {
                                                              if (state_ == STATE_BINDING)
                                                                  fail(ETIMEDOUT);
                                                          }),
                                         webrtc::TimeDelta::Seconds(10));
                network->PostTask(webrtc::SafeTask(safety_.flag(), [this] {
                    if (control_->Connect(SocketAddress(webrtc::GetAnyIP(relay_family_), 0)) < 0 &&
                        !webrtc::IsBlockingError(control_->GetError()))
                        fail(control_->GetError());
                }));
            }

            ~ProxyUdpSocket() override { Close(); }

            SocketAddress GetLocalAddress() const override { return local_; }
            SocketAddress GetRemoteAddress() const override { return {}; }
            State GetState() const override { return state_; }
            int GetOption(Socket::Option option, int* value) override { return udp_->GetOption(option, value); }
            int SetOption(Socket::Option option, int value) override { return udp_->SetOption(option, value); }
            int GetError() const override { return udp_->GetError(); }
            void SetError(int error) override { udp_->SetError(error); }

            int Close() override {
                if (state_ == STATE_CLOSED)
                    return 0;
                state_ = STATE_CLOSED;
                safety_.flag()->SetNotAlive();
                resolver_.reset();
                control_->Close();
                return udp_->Close();
            }

            int Send(const void*, std::size_t, const AsyncSocketPacketOptions&) override {
                SetError(ENOTCONN);
                return -1;
            }

            int SendTo(const void* data,
                       std::size_t size,
                       const SocketAddress& address,
                       const AsyncSocketPacketOptions& options) override {
                if (state_ != STATE_BOUND) {
                    SetError(state_ == STATE_BINDING ? EWOULDBLOCK : ENOTCONN);
                    return -1;
                }
                if (!address.IsComplete() || address.family() != local_.family() || address.scope_id() != 0) {
                    SetError(EADDRNOTAVAIL);
                    return -1;
                }
                const bool ipv4 = address.family() == AF_INET;
                const auto header = ipv4 ? kIpv4Header : kIpv6Header;
                if (size > kMaxUdpPayload - header) {
                    SetError(EMSGSIZE);
                    return -1;
                }

                frame_.assign(3, '\0');
                if (!append_socks_address(frame_, address)) {
                    SetError(EADDRNOTAVAIL);
                    return -1;
                }
                if (size > 0)
                    frame_.append(static_cast<const char*>(data), size);

                const int sent = udp_->SendTo(frame_.data(), frame_.size(), relay_, options);
                return sent == static_cast<int>(header + size) ? static_cast<int>(size) : -1;
            }

        private:
            void fail(int error) {
                if (state_ == STATE_CLOSED)
                    return;
                Close();
                const int reason = error ? error : ECONNABORTED;
                SetError(reason);
                NotifyClosed(reason);
            }

            void associated() {
                if (state_ != STATE_BINDING)
                    return;
                const auto address = control_->GetRemoteAddress();
                if (!address.IsUnresolvedIP()) {
                    bind_relay(address);
                    return;
                }

                webrtc::BasicPacketSocketFactory sockets(webrtc::Thread::Current()->socketserver());
                resolver_ = sockets.CreateAsyncDnsResolver();
                if (!resolver_) {
                    fail(EHOSTUNREACH);
                    return;
                }
                resolver_->Start(address, relay_family_, [this] {
                    SocketAddress resolved;
                    if (!resolver_->result().GetResolvedAddress(relay_family_, &resolved)) {
                        fail(EHOSTUNREACH);
                        return;
                    }
                    bind_relay(resolved);
                });
            }

            void bind_relay(const SocketAddress& address) {
                if (!address.IsComplete() || address.family() != relay_family_) {
                    fail(EADDRNOTAVAIL);
                    return;
                }
                relay_ = SocketAddress(address.ipaddr(), address.port());
                state_ = STATE_BOUND;
                NotifyAddressReady(this, local_);
            }

            void receive(const ReceivedIpPacket& packet) {
                if (state_ != STATE_BOUND || packet.source_address() != relay_)
                    return;

                const auto bytes = packet.payload();
                const bool ipv4 = local_.family() == AF_INET;
                const auto header = ipv4 ? kIpv4Header : kIpv6Header;
                if (bytes.size() <= header || bytes[0] || bytes[1] || bytes[2] || bytes[3] != (ipv4 ? 1 : 4))
                    return;

                SocketAddress source;
                if (ipv4) {
                    in_addr ip{};
                    std::memcpy(&ip, bytes.data() + 4, sizeof(ip));
                    source.SetIP(webrtc::IPAddress(ip));
                } else {
                    in6_addr ip{};
                    std::memcpy(&ip, bytes.data() + 4, sizeof(ip));
                    source.SetIP(webrtc::IPAddress(ip));
                }
                source.SetPort((bytes[header - 2] << 8) | bytes[header - 1]);
                if (!source.IsComplete())
                    return;
                NotifyPacketReceived(ReceivedIpPacket(bytes.subspan(header),
                                                      source,
                                                      packet.arrival_time(),
                                                      packet.ecn(),
                                                      packet.decryption_info()));
            }

            std::unique_ptr<AsyncPacketSocket> udp_;
            std::unique_ptr<Socket> control_;
            const SocketAddress local_;
            const int relay_family_;
            State state_ = STATE_BINDING;
            SocketAddress relay_;
            std::unique_ptr<webrtc::AsyncDnsResolverInterface> resolver_;
            webrtc::ScopedTaskSafety safety_;
            std::string frame_;
        };
    } // namespace

    std::unique_ptr<webrtc::AsyncPacketSocket> proxy_udp_socket(webrtc::SocketFactory& factory,
                                                                const webrtc::Environment& env,
                                                                const webrtc::SocketAddress& local_address,
                                                                std::uint16_t min_port,
                                                                std::uint16_t max_port,
                                                                const CallProxy& proxy) {
        if (proxy.type != CallProxy::Type::Socks5 || proxy.host.empty() || !proxy.port ||
            (local_address.family() != AF_INET && local_address.family() != AF_INET6) || !webrtc::Thread::Current())
            return nullptr;

        // The proxy transport may be IPv4 even for a logical IPv6 ICE socket, or vice versa.
        const SocketAddress endpoint(proxy.host, proxy.port);
        const int family = endpoint.IsUnresolvedIP() ? local_address.family() : endpoint.family();
        auto control = proxy_udp_control_socket(factory, family, proxy);
        if (!control)
            return nullptr;
        auto bind = local_address;
        if (bind.family() != family)
            bind = SocketAddress(webrtc::GetAnyIP(family), bind.port());

        webrtc::BasicPacketSocketFactory sockets(&factory);
        auto udp = sockets.CreateUdpSocket(env, bind, min_port, max_port);
        if (!udp)
            return nullptr;
        auto local = local_address;
        local.SetPort(udp->GetLocalAddress().port());
        return std::make_unique<ProxyUdpSocket>(std::move(udp), std::move(control), local, family);
    }

} // namespace driscord::media::detail
