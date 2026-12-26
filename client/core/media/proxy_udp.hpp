#pragma once

#include "media/call_proxy.hpp"

#include <cstdint>
#include <memory>

namespace webrtc {
    class AsyncPacketSocket;
    class Environment;
    class SocketAddress;
    class SocketFactory;
} // namespace webrtc

namespace driscord::media::detail {

    std::unique_ptr<webrtc::AsyncPacketSocket> proxy_udp_socket(webrtc::SocketFactory& factory,
                                                                const webrtc::Environment& env,
                                                                const webrtc::SocketAddress& local_address,
                                                                std::uint16_t min_port,
                                                                std::uint16_t max_port,
                                                                const CallProxy& proxy);

} // namespace driscord::media::detail
