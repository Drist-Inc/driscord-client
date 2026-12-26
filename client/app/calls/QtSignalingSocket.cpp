#include "calls/QtSignalingSocket.h"
#include "api/CallProxyRoute.h"
#include "api/ServerRoute.h"
#include "api/client.hpp"
#include "config.hpp"
#include "utils/log.hpp"

#include <QDebug>
#include <QMetaObject>
#include <QNetworkRequest>
#include <QObject>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace {
    std::atomic<std::uint64_t> next_socket_id{0};
} // namespace

struct SignalingThread::State {
    std::shared_ptr<ServerRoute> route;
    std::mutex mutex;
    std::condition_variable started;
    QObject* root = nullptr;
    bool stopping = false;
    std::vector<std::function<void(QObject*)>> tasks;

    bool post(std::function<void(QObject*)> task);
    void push(std::function<void(QObject*)> task);
    void run();
};

namespace {
    thread_local SignalingThread::State* signaling_state = nullptr;
} // namespace

bool SignalingThread::State::post(std::function<void(QObject*)> task) {
    // Work for the signaling thread goes through this queue under the mutex, and the event posted to Qt only
    // wakes the thread and captures nothing: Qt's event queue is invisible to thread sanitizers, so data handed
    // over in a queued call would look unsynchronized to them.
    std::scoped_lock lock(mutex);
    if (stopping)
        return false;
    push(std::move(task));
    return true;
}

void SignalingThread::State::push(std::function<void(QObject*)> task) {
    tasks.push_back(std::move(task));
    if (tasks.size() == 1)
        QMetaObject::invokeMethod(root, [] { signaling_state->run(); }, Qt::QueuedConnection);
}

void SignalingThread::State::run() {
    std::vector<std::function<void(QObject*)>> ready;
    QObject* target = nullptr;
    {
        std::scoped_lock lock(mutex);
        ready.swap(tasks);
        target = root;
    }
    for (auto& task : ready) task(target);
}

struct QtSignalingSocket::Channel {
    Channel(Route route, std::string trace_id, std::string span_id)
        : route(std::move(route))
        , trace_id(std::move(trace_id))
        , span_id(std::move(span_id)) {}

    const Route route;
    const std::string trace_id;
    const std::string span_id;
    std::mutex mutex;
    QObject* worker = nullptr;
    const std::uint64_t id = ++next_socket_id;
    const std::chrono::steady_clock::time_point created_at = std::chrono::steady_clock::now();
    enum class State
    {
        Opening,
        Open,
        Closed,
        Retired
    };
    std::atomic<State> state{State::Opening};
    void closed() {
        auto before = state.load();
        while (before != State::Retired && !state.compare_exchange_weak(before, State::Closed)) {
        }
    }
};

namespace {
    class SocketWorker;

    class SocketWorker final : public QObject {
    public:
        SocketWorker(std::shared_ptr<QtSignalingSocket::Channel> channel,
                     SignalingSocket::Handlers handlers,
                     QObject* parent)
            : QObject(parent)
            , m_channel(std::move(channel))
            , m_handlers(std::move(handlers)) {}

        ~SocketWorker() override {
            {
                std::scoped_lock lock(m_channel->mutex);
                m_channel->worker = nullptr;
            }
            m_channel->closed();
            if (m_socket) {
                m_socket->disconnect(this);
                m_socket->abort();
            }
            reportClosed();
        }

        void start(const QNetworkRequest& request, const std::optional<driscord::media::CallProxy>& callProxy) {
            m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
            connect(m_socket, &QWebSocket::connected, this, &SocketWorker::onConnected);
            connect(m_socket, &QWebSocket::disconnected, this, &SocketWorker::finish);
            connect(m_socket, &QWebSocket::binaryMessageReceived, this, [this](const QByteArray& payload) {
                if (m_closedReported)
                    return;
                ++m_rxFrames;
                m_rxPayloadBytes += static_cast<std::uint64_t>(payload.size());
                if (m_handlers.on_binary)
                    m_handlers.on_binary(payload.toStdString());
            });
            connect(m_socket, &QWebSocket::errorOccurred, this, &SocketWorker::onError);
            if (callProxy) {
                if (!call_proxy::valid(*callProxy) || QHostAddress(request.url().host()).isLoopback() ||
                    request.url().host().compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0) {
                    fail(QStringLiteral("No usable proxy for this call"));
                    return;
                }
                m_socket->setProxy(call_proxy::tunnel(*callProxy));
                m_socket->open(request);
                return;
            }
            const auto proxy = ServerRoute::webSocketProxy(request.url());
            if (!proxy) {
                fail(proxy.error());
                return;
            }
            m_socket->setProxy(*proxy);
            m_socket->open(request);
        }

        void send(const QByteArray& payload) {
            if (!m_socket || m_socket->state() != QAbstractSocket::ConnectedState) {
                ++m_txRejectedFrames;
                return;
            }
            const auto accepted = m_socket->sendBinaryMessage(payload);
            ++m_txFrames;
            m_txPayloadBytes += static_cast<std::uint64_t>(payload.size());
            if (accepted != payload.size()) {
                LOG_WARNING() << "RTC socket id=" << m_channel->id << " binary send accepted=" << accepted
                              << " payload_bytes=" << payload.size() << " queued_bytes=" << m_socket->bytesToWrite();
            }
        }

        void closeSocket() {
            if (!m_socket)
                return;
            if (m_socket->state() == QAbstractSocket::ConnectedState) {
                m_socket->close();
                return;
            }
            m_socket->abort();
            finish();
        }

        void retire() {
            m_handlers = {};
            if (m_socket && m_socket->state() == QAbstractSocket::ConnectedState) {
                m_socket->close();
            }
            if (!m_socket || m_socket->state() != QAbstractSocket::ClosingState) {
                deleteLater();
                return;
            }
            connect(m_socket, &QWebSocket::disconnected, this, &QObject::deleteLater);
            QTimer::singleShot(driscord::client_config::kSocketRetireTimeout, this, &QObject::deleteLater);
        }

    private:
        void onConnected() {
            auto before = QtSignalingSocket::Channel::State::Opening;
            if (!m_channel->state.compare_exchange_strong(before, QtSignalingSocket::Channel::State::Open))
                return;
            if (!m_closedReported && m_handlers.on_open)
                m_handlers.on_open();
            LOG_INFO() << "RTC socket id=" << m_channel->id << " trace_id=" << m_channel->trace_id
                       << " span_id=" << m_channel->span_id << " connected after_ms="
                       << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                                m_channel->created_at)
                              .count();
        }

        void onError(QAbstractSocket::SocketError error) {
            LOG_WARNING() << "RTC socket id=" << m_channel->id << " trace_id=" << m_channel->trace_id
                          << " span_id=" << m_channel->span_id << " socket_error=" << static_cast<int>(error)
                          << " state=" << static_cast<int>(m_socket->state())
                          << " close_code=" << static_cast<int>(m_socket->closeCode());
            if (error == QAbstractSocket::RemoteHostClosedError &&
                m_channel->state == QtSignalingSocket::Channel::State::Open) {
                return;
            }
            if (m_channel->state != QtSignalingSocket::Channel::State::Open) {
                if (const auto status = refusedStatus(m_socket->errorString());
                    status && !m_closedReported && m_handlers.on_rejected)
                    m_handlers.on_rejected(*status);
            }
            fail(m_socket->errorString());
        }

        static std::optional<int> refusedStatus(const QString& error) {
            // Qt's HTTP 401 path reports translated authentication diagnostics
            // instead of the numeric status, including when no challenge is sent.
            if (error ==
                    QWebSocket::tr(
                        "QWebSocketPrivate::processHandshake: Unsupported WWW-Authenticate challenge encountered.") ||
                error ==
                    QWebSocket::tr(
                        "QWebSocketPrivate::processHandshake: Unsupported WWW-Authenticate challenges encountered.") ||
                error == QWebSocket::tr("QWebSocket::processHandshake: Host requires authentication"))
                return 401;

            const QRegularExpression status(QStringLiteral("status code:\\s*(\\d{3})\\b"));
            const auto match = status.match(error);
            if (!match.hasMatch())
                return std::nullopt;
            return match.captured(1).toInt();
        }

        void fail(const QString& error) {
            m_channel->closed();
            if (!m_closedReported && m_handlers.on_error)
                m_handlers.on_error(error.toStdString());
            if (m_socket->state() != QAbstractSocket::UnconnectedState) {
                m_socket->abort();
            }
            finish();
        }

        void finish() {
            m_channel->closed();
            reportClosed();
        }

        void reportClosed() {
            if (m_closedReported)
                return;
            m_closedReported = true;
            const auto lifetime = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - m_channel->created_at)
                                      .count();
            LOG_INFO() << "RTC socket id=" << m_channel->id << " trace_id=" << m_channel->trace_id
                       << " span_id=" << m_channel->span_id
                       << " closed code=" << (m_socket ? static_cast<int>(m_socket->closeCode()) : 0)
                       << " lifetime_ms=" << lifetime << " tx_frames=" << m_txFrames
                       << " tx_payload_bytes=" << m_txPayloadBytes << " tx_rejected=" << m_txRejectedFrames
                       << " rx_frames=" << m_rxFrames << " rx_payload_bytes=" << m_rxPayloadBytes;
            if (m_handlers.on_closed)
                m_handlers.on_closed();
        }

        std::shared_ptr<QtSignalingSocket::Channel> m_channel;
        SignalingSocket::Handlers m_handlers;
        QWebSocket* m_socket = nullptr;
        bool m_closedReported = false;
        std::uint64_t m_txFrames = 0;
        std::uint64_t m_txPayloadBytes = 0;
        std::uint64_t m_txRejectedFrames = 0;
        std::uint64_t m_rxFrames = 0;
        std::uint64_t m_rxPayloadBytes = 0;
    };

    SocketWorker* worker_of(QtSignalingSocket::Channel& channel) {
        std::scoped_lock lock(channel.mutex);
        return static_cast<SocketWorker*>(channel.worker);
    }
} // namespace

SignalingThread::SignalingThread(std::shared_ptr<ServerRoute> route)
    : m_state(std::make_shared<State>()) {
    m_state->route = std::move(route);
    m_thread.setObjectName(QStringLiteral("signaling"));
    // QThread emits started on the new thread after its event dispatcher exists. Creating the root there and
    // publishing it under the mutex orders every later post to the root, and the dispatcher wakeup it makes,
    // after the dispatcher's creation in a way thread sanitizers can see; Qt's own handover uses atomics they
    // do not. The slot notifies under the mutex, so it is done with its state before the constructor returns,
    // and the connection stays until m_thread is destroyed after stop() has joined the thread.
    QObject::connect(&m_thread, &QThread::started, [state = m_state] {
        signaling_state = state.get();
        std::scoped_lock lock(state->mutex);
        state->root = new QObject;
        state->started.notify_all();
    });
    m_thread.start();
    std::unique_lock lock(m_state->mutex);
    m_state->started.wait(lock, [this] { return m_state->root != nullptr; });
}

SignalingThread::~SignalingThread() { stop(); }

void SignalingThread::stop() {
    // The last task ends the thread, so every task queued before it, such as a socket's retire, still runs: a
    // worker that missed its retire would report closed to handlers whose owners are already gone.
    {
        std::scoped_lock lock(m_state->mutex);
        if (std::exchange(m_state->stopping, true))
            return;
        m_state->push([](QObject* root) {
            root->deleteLater();
            root->thread()->quit();
        });
    }
    m_thread.wait();
    // Qt's join is invisible to thread sanitizers; taking the mutex the finished thread released last orders its
    // final queue run before the state can be destroyed.
    std::scoped_lock lock(m_state->mutex);
}

struct QtSignalingSocket::ProxyRoute {
    std::shared_ptr<ProxyTunnel> tunnel;
    std::optional<driscord::media::CallProxy> proxy;
};

QtSignalingSocket::QtSignalingSocket(SignalingThread& thread, CallRoute* call)
    : m_thread(thread.m_state)
    , m_proxyRoute(call ? call->lock() : nullptr) {
    // A migration overlaps two sockets. Both must use the live call's tunnel,
    // since the next tunnel can only start once the previous process exits.
    if (m_proxyRoute)
        return;
    auto route = std::make_shared<ProxyRoute>();
    if (m_thread->route) {
        if (auto proxy = m_thread->route->callProxy(&route->tunnel))
            route->proxy = call_proxy::resolve(m_thread->route->origin(), std::move(*proxy));
    }
    m_proxyRoute = std::move(route);
    if (call)
        *call = m_proxyRoute;
}

const std::optional<driscord::media::CallProxy>& QtSignalingSocket::callProxy() const { return m_proxyRoute->proxy; }

QtSignalingSocket::~QtSignalingSocket() { retire(); }

QtSignalingSocket::Route QtSignalingSocket::connected_route() const {
    const auto channel = std::atomic_load(&m_channel);
    return channel && channel->state == Channel::State::Open ? channel->route : Route{};
}

void QtSignalingSocket::retire() {
    const auto channel = std::atomic_exchange(&m_channel, std::shared_ptr<Channel>{});
    if (!channel)
        return;
    std::scoped_lock lock(channel->mutex);
    channel->state = Channel::State::Retired;
    if (channel->worker)
        m_thread->post([channel](QObject*) {
            if (auto* worker = worker_of(*channel))
                worker->retire();
        });
}

std::expected<void, std::string>
QtSignalingSocket::open(const std::string& url, const std::string& bearer_token, Handlers handlers) {
    retire();
    QNetworkRequest request(QUrl(QString::fromStdString(url)));
    Route route;
    if (m_thread->route) {
        auto endpoint = m_thread->route->endpoint();
        auto routed = m_thread->route->requestFor(request, endpoint.address);
        if (routed.url() != request.url())
            route = {endpoint.label.toStdString(), endpoint.region.toStdString(), endpoint.regionIndex};
        request = std::move(routed);
    }
    std::string traceId;
    std::string spanId;
    if (driscord::api::diagnostics_enabled()) {
        traceId = driscord::api::new_trace_id();
        spanId = driscord::api::new_span_id();
        request.setRawHeader("X-YaTraceId", QByteArray::fromStdString(traceId));
        request.setRawHeader("X-YaSpanId", QByteArray::fromStdString(spanId));
    }
    auto channel = std::make_shared<Channel>(std::move(route), std::move(traceId), std::move(spanId));
    LOG_INFO() << "RTC socket id=" << channel->id << " trace_id=" << channel->trace_id
               << " span_id=" << channel->span_id << " opening";
    std::atomic_store(&m_channel, channel);
    if (!bearer_token.empty())
        request.setRawHeader("Authorization", QByteArray("Bearer ") + QByteArray::fromStdString(bearer_token));
    const auto posted = m_thread->post(
        [channel, handlers = std::move(handlers), request = std::move(request), proxy = callProxy()](QObject* root) {
            std::unique_lock channelLock(channel->mutex);
            if (channel->state == Channel::State::Retired)
                return;
            auto* worker = new SocketWorker(channel, handlers, root);
            channel->worker = worker;
            channelLock.unlock();
            worker->start(request, proxy);
        });
    if (!posted)
        return std::unexpected(std::string("the signaling thread has stopped"));
    return {};
}

bool QtSignalingSocket::send(const std::string& payload) {
    const auto channel = std::atomic_load(&m_channel);
    if (!channel || channel->state != Channel::State::Open)
        return false;
    std::scoped_lock lock(channel->mutex);
    if (!channel->worker || channel->state == Channel::State::Retired)
        return false;
    return m_thread->post([channel, message = QByteArray::fromStdString(payload)](QObject*) {
        if (auto* worker = worker_of(*channel))
            worker->send(message);
    });
}

void QtSignalingSocket::close() {
    const auto channel = std::atomic_load(&m_channel);
    if (!channel)
        return;
    std::scoped_lock lock(channel->mutex);
    if (channel->worker)
        m_thread->post([channel](QObject*) {
            if (auto* worker = worker_of(*channel))
                worker->closeSocket();
        });
}
