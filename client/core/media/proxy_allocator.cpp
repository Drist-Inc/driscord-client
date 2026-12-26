#include "media/proxy_allocator.hpp"
#include "media/proxy_tcp.hpp"
#include "media/proxy_udp.hpp"

#include "p2p/base/basic_packet_socket_factory.h"
#include "p2p/client/basic_port_allocator.h"
#include "rtc_base/network.h"

namespace driscord::media::detail {
    namespace {
        // Keep the WebRTC framing and TURN TLS layers above the proxy tunnel.
        class TunnelSockets final : public webrtc::SocketFactory {
        public:
            TunnelSockets(webrtc::SocketFactory& raw, const CallProxy& proxy)
                : raw_(raw)
                , proxy_(proxy) {}

            webrtc::Socket* CreateSocket(int family, int type) override {
                if (type != SOCK_STREAM)
                    return nullptr;
                return proxy_tcp_socket(raw_, family, proxy_).release();
            }

        private:
            webrtc::SocketFactory& raw_;
            const CallProxy& proxy_;
        };

        class ProxyPackets final : public webrtc::BasicPacketSocketFactory {
        public:
            ProxyPackets(TunnelSockets& tunnels, webrtc::SocketFactory& raw, const CallProxy& proxy)
                : BasicPacketSocketFactory(&tunnels)
                , raw_(raw)
                , proxy_(proxy) {}

            std::unique_ptr<webrtc::AsyncPacketSocket> CreateUdpSocket(const webrtc::Environment& env,
                                                                       const webrtc::SocketAddress& address,
                                                                       uint16_t low,
                                                                       uint16_t high) override {
                if (proxy_.type != CallProxy::Type::Socks5)
                    return nullptr;
                return proxy_udp_socket(raw_, env, address, low, high, proxy_);
            }

            std::unique_ptr<webrtc::AsyncListenSocket> CreateServerTcpSocket(const webrtc::Environment&,
                                                                             const webrtc::SocketAddress&,
                                                                             uint16_t,
                                                                             uint16_t,
                                                                             int) override {
                return nullptr;
            }

            std::unique_ptr<webrtc::AsyncPacketSocket>
            CreateClientUdpSocket(const webrtc::Environment&,
                                  const webrtc::SocketAddress&,
                                  const webrtc::SocketAddress&,
                                  uint16_t,
                                  uint16_t,
                                  const webrtc::PacketSocketTcpOptions&) override {
                return nullptr;
            }

        private:
            webrtc::SocketFactory& raw_;
            const CallProxy& proxy_;
        };

        // BasicPortAllocator borrows both dependencies. Construct them first and
        // destroy them after its sessions, even when creation of a peer fails.
        struct ProxyNetwork {
            ProxyNetwork(const webrtc::Environment& env, webrtc::SocketFactory& raw, const CallProxy& settings)
                : proxy(settings)
                , tunnels(raw, proxy)
                , packets(tunnels, raw, proxy)
                , networks(env, &raw) {}

            const CallProxy proxy;
            TunnelSockets tunnels;
            ProxyPackets packets;
            webrtc::BasicNetworkManager networks;
        };

        class ProxyAllocator final
            : private ProxyNetwork
            , public webrtc::BasicPortAllocator {
        public:
            ProxyAllocator(const webrtc::Environment& env, webrtc::SocketFactory& raw, const CallProxy& settings)
                : ProxyNetwork(env, raw, settings)
                , BasicPortAllocator(env, &networks, &packets) {
                auto options = webrtc::PORTALLOCATOR_DISABLE_ADAPTER_ENUMERATION |
                               webrtc::PORTALLOCATOR_DISABLE_DEFAULT_LOCAL_CANDIDATE |
                               webrtc::PORTALLOCATOR_DISABLE_STUN | webrtc::PORTALLOCATOR_DISABLE_UDP_RELAY;
                if (settings.type != CallProxy::Type::Socks5)
                    options |= webrtc::PORTALLOCATOR_DISABLE_UDP;
                set_flags(options);
                set_allow_tcp_listen(false);
            }
        };
    } // namespace

    std::unique_ptr<webrtc::PortAllocator>
    make_proxy_allocator(const webrtc::Environment& env, webrtc::SocketFactory& sockets, const CallProxy& proxy) {
        return std::make_unique<ProxyAllocator>(env, sockets, proxy);
    }
} // namespace driscord::media::detail
