#pragma once

#include <memory>

namespace webrtc {
    class Environment;
    class PortAllocator;
    class SocketFactory;
} // namespace webrtc

namespace driscord::media {
    struct CallProxy;
    namespace detail {
        std::unique_ptr<webrtc::PortAllocator>
        make_proxy_allocator(const webrtc::Environment& env, webrtc::SocketFactory& sockets, const CallProxy& proxy);
    }
} // namespace driscord::media
