#pragma once

#include "media/call_proxy.hpp"
#include "rtc_base/socket.h"

#include <memory>
#include <string>

namespace webrtc {
    class SocketFactory;
}

namespace driscord::media::detail {
    bool append_socks_address(std::string& bytes, const webrtc::SocketAddress& address);

    std::unique_ptr<webrtc::Socket>
    proxy_tcp_socket(webrtc::SocketFactory& factory, int family, const CallProxy& proxy);

    // Connect specifies the client UDP endpoint. On success GetRemoteAddress
    // returns the relay, and this control socket must outlive the association.
    std::unique_ptr<webrtc::Socket>
    proxy_udp_control_socket(webrtc::SocketFactory& factory, int family, const CallProxy& proxy);
} // namespace driscord::media::detail
