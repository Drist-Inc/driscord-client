#include "socket.hpp"

#include <emscripten.h>

#include <map>
#include <utility>

namespace {

    std::map<unsigned, driscord::gateway::Socket::Handlers> sockets;
    unsigned next_socket = 0;

    // clang-format off
    EM_JS(void, open_socket, (unsigned id, const char* url, const char* token), {
        const connections = Module.driscordGatewaySockets ||= new Map();
        try {
            const socket = new WebSocket(UTF8ToString(url), ['driscord', 'driscord.bearer.' + UTF8ToString(token)]);
            connections.set(id, socket);
            socket.onopen = () => {
                if (connections.get(id) === socket)
                    _driscord_web_gateway_opened(id);
            };
            socket.onmessage = event => {
                if (connections.get(id) !== socket || typeof event.data !== 'string')
                    return;
                const bytes = lengthBytesUTF8(event.data) + 1;
                const ptr = _malloc(bytes);
                try {
                    stringToUTF8(event.data, ptr, bytes);
                    _driscord_web_gateway_message(id, ptr);
                } finally {
                    _free(ptr);
                }
            };
            socket.onclose = event => {
                if (connections.get(id) !== socket)
                    return;
                connections.delete(id);
                _driscord_web_gateway_closed(id, event.code);
            };
            socket.onerror = () => {};
        } catch (_) {
            queueMicrotask(() => _driscord_web_gateway_closed(id, 0));
        }
    });

    EM_JS(void, send_socket, (unsigned id, const char* text), {
        const socket = Module.driscordGatewaySockets?.get(id);
        if (socket?.readyState === WebSocket.OPEN)
            socket.send(UTF8ToString(text));
    });

    EM_JS(void, close_socket, (unsigned id), {
        const connections = Module.driscordGatewaySockets;
        const socket = connections?.get(id);
        if (!socket)
            return;
        connections.delete(id);
        socket.onopen = socket.onmessage = socket.onclose = socket.onerror = null;
        socket.close();
    });
    // clang-format on

    EM_JS_DEPS(web_gateway_runtime, "$UTF8ToString,$lengthBytesUTF8,$stringToUTF8,malloc,free");

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE void driscord_web_gateway_opened(unsigned id) {
    const auto found = sockets.find(id);
    if (found != sockets.end()) {
        const auto opened = found->second.on_open;
        if (opened)
            opened();
    }
}

EMSCRIPTEN_KEEPALIVE void driscord_web_gateway_message(unsigned id, const char* text) {
    const auto found = sockets.find(id);
    if (found != sockets.end()) {
        const auto message = found->second.on_message;
        if (message)
            message(text);
    }
}

EMSCRIPTEN_KEEPALIVE void driscord_web_gateway_closed(unsigned id, int code) {
    auto found = sockets.extract(id);
    if (!found.empty() && found.mapped().on_closed)
        found.mapped().on_closed({.code = code == 0 ? std::nullopt : std::optional(code), .http_status = {}});
}

} // extern "C"

namespace driscord::web {

    BrowserSocket::BrowserSocket() = default;

    BrowserSocket::~BrowserSocket() { close(); }

    void BrowserSocket::open(const std::string& url, const std::string& bearer_token, Handlers handlers) {
        close();
        handle_ = ++next_socket;
        sockets.emplace(handle_, std::move(handlers));
        open_socket(handle_, url.c_str(), bearer_token.c_str());
    }

    void BrowserSocket::send(const std::string& text) { send_socket(handle_, text.c_str()); }

    void BrowserSocket::close() {
        if (handle_ == 0)
            return;
        sockets.erase(handle_);
        close_socket(std::exchange(handle_, 0));
    }

} // namespace driscord::web
