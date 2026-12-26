#pragma once

#include "media/call_proxy.hpp"
#include "signaling/socket.hpp"

#include <optional>

#include <QThread>

#include <memory>

class ServerRoute;
class ProxyTunnel;

class SignalingThread final {
public:
    explicit SignalingThread(std::shared_ptr<ServerRoute> route = {});
    ~SignalingThread();

    SignalingThread(const SignalingThread&) = delete;
    SignalingThread& operator=(const SignalingThread&) = delete;

    void stop();

    struct State;

private:
    friend class QtSignalingSocket;
    std::shared_ptr<State> m_state;
    QThread m_thread;
};

class QtSignalingSocket final : public SignalingSocket {
public:
    explicit QtSignalingSocket(SignalingThread& thread);
    ~QtSignalingSocket() override;
    const std::optional<driscord::media::CallProxy>& callProxy() const;
    std::expected<void, std::string>
    open(const std::string& url, const std::string& bearer_token, Handlers handlers) override;
    bool send(const std::string& payload) override;
    void close() override;
    [[nodiscard]] Route connected_route() const override;
    struct Channel;

private:
    void retire();
    const std::shared_ptr<SignalingThread::State> m_thread;
    std::shared_ptr<ProxyTunnel> m_tunnel;
    std::optional<driscord::media::CallProxy> m_proxy;
    std::shared_ptr<Channel> m_channel;
};
