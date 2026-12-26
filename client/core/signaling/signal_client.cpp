#include "signaling/signal_client.hpp"
#include "config.hpp"

#include "driscord/version.hpp"
#include "utils/log.hpp"
#include "utils/url.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <utility>

namespace signaling {
    namespace {
        using namespace std::chrono_literals;
        constexpr auto kMaxSignalBytes = driscord::client_config::kMaxSignalBytes;
        constexpr auto kJoinTimeout = driscord::client_config::kRequestTimeout;
        constexpr auto kResumeAttemptTimeout = driscord::client_config::kResumeAttemptTimeout;
        std::atomic<std::uint64_t> next_connection_id{0};

        const char* close_reason(SignalClient::Closed::Reason reason) {
            using Reason = SignalClient::Closed::Reason;
            switch (reason) {
                case Reason::Local:
                    return "local";
                case Reason::Transport:
                    return "transport";
                case Reason::Timeout:
                    return "timeout";
                case Reason::Protocol:
                    return "protocol";
                case Reason::ServerLeave:
                    return "server_leave";
            }
            LOG_ERROR() << "Unknown signaling close reason " << static_cast<int>(reason);
            return "unknown";
        }

        std::expected<std::string, std::string>
        rtc_url(std::string url, const std::optional<std::string>& resume_sid, livekit::ReconnectReason reason) {
            if (url.starts_with("https://")) {
                url.replace(0, 8, "wss://");
            } else if (url.starts_with("http://")) {
                url.replace(0, 7, "ws://");
            }
            if ((!url.starts_with("ws://") && !url.starts_with("wss://")) ||
                url.find_first_of("?#@\\") != std::string::npos ||
                std::ranges::any_of(url, [](unsigned char c) { return c <= 32 || c == 127; })) {
                return std::unexpected("invalid LiveKit base URL");
            }
            const auto authority = url.find("://") + 3;
            if (authority == url.size() || url[authority] == '/') {
                return std::unexpected("LiveKit URL needs a host");
            }
            while (url.back() == '/') {
                url.pop_back();
            }
            if (!url.ends_with("/rtc")) {
                url += "/rtc";
            }
            url += "?auto_subscribe=0&sdk=cpp&version=" + utils::percent_encoded(driscord::kVersionCore) +
                   "&protocol=" + std::to_string(kLiveKitProtocol);
            if (!resume_sid) {
                return url;
            }
            url += "&reconnect=1";
            if (!resume_sid->empty()) {
                url += "&sid=" + utils::percent_encoded(*resume_sid);
            }
            if (reason != livekit::RR_UNKNOWN) {
                url += "&reconnect_reason=" + std::to_string(static_cast<int>(reason));
            }
            return url;
        }
    } // namespace

    std::expected<std::string, std::string> encode_signal(const livekit::SignalRequest& request) {
        if (request.message_case() == livekit::SignalRequest::MESSAGE_NOT_SET ||
            request.ByteSizeLong() > kMaxSignalBytes) {
            return std::unexpected("invalid LiveKit request");
        }
        std::string payload;
        if (!request.SerializeToString(&payload)) {
            return std::unexpected("could not encode LiveKit request");
        }
        return payload;
    }

    std::expected<livekit::SignalResponse, std::string> decode_signal(std::string_view payload) {
        livekit::SignalResponse response;
        if (payload.size() > kMaxSignalBytes ||
            !response.ParseFromArray(payload.data(), static_cast<int>(payload.size()))) {
            return std::unexpected("invalid LiveKit response");
        }
        return response;
    }

    SignalClient::SignalClient(std::shared_ptr<SignalingSocket> socket, Callbacks callbacks)
        : socket_(std::move(socket))
        , callbacks_(std::move(callbacks))
        , inbox_(std::make_shared<utils::WorkerInbox>(worker_)) {
        assert(socket_ && callbacks_.on_response && callbacks_.on_closed);
    }

    SignalClient::~SignalClient() {
        assert(!worker_.on_worker_thread() && !events_.on_worker_thread() && "~SignalClient on its own worker");
        worker_.run_and_wait([this] { leave(); });
        inbox_->close();
        worker_.stop();
        events_.stop();
        socket_->close();
    }

    SignalingSocket::Route SignalClient::connected_route() const { return socket_->connected_route(); }

    void SignalClient::forward(livekit::SignalResponse response) {
        events_.schedule([this, attempt = attempt_, response = std::move(response)]() mutable {
            callbacks_.on_response(attempt, std::move(response));
        });
    }

    void SignalClient::join(std::string url, std::string bearer_token, std::uint64_t attempt) {
        worker_.schedule([this, url = std::move(url), token = std::move(bearer_token), attempt]() mutable {
            url_ = std::move(url);
            token_ = std::move(token);
            connect(State::Joining, {}, attempt);
        });
    }

    void SignalClient::resume(std::string participant_sid, std::uint64_t attempt, livekit::ReconnectReason reason) {
        worker_.schedule([this, participant_sid = std::move(participant_sid), attempt, reason]() mutable {
            reconnect_reason_ = reason;
            connect(State::Resuming, std::move(participant_sid), attempt);
        });
    }

    void SignalClient::connect(State next, std::string participant_sid, std::uint64_t attempt) {
        if (state_ != State::Closed) {
            finish(Closed::Reason::Local);
        }
        const bool resuming = next == State::Resuming;
        const auto generation = ++generation_;
        attempt_ = attempt;
        connection_id_ = ++next_connection_id;
        connect_started_ = utils::DelayedWorker::Clock::now();
        pings_sent_ = pongs_received_ = 0;
        last_response_type_ = 0;
        last_received_ = {};
        state_ = next;
        LOG_INFO() << "SignalClient connection=" << connection_id_
                   << " event=connect mode=" << (resuming ? "resume" : "join");
        http_status_.reset();
        rtt_ = 0;
        ping_timestamp_ = 0;
        if (!resuming) {
            ping_interval_ = 0s;
            ping_timeout_.reset();
        }
        const auto target = rtc_url(url_, resuming ? std::optional(participant_sid) : std::nullopt, reconnect_reason_);
        if (!target || (resuming && !ping_timeout_) || token_.empty() ||
            std::ranges::any_of(token_, [](unsigned char c) { return c <= 32 || c == 127; })) {
            finish(Closed::Reason::Protocol);
            return;
        }
        const auto post = [this, inbox = inbox_, generation](auto action) {
            return [this, inbox, generation, action](auto... args) {
                inbox->post([this, generation, action, ... args = std::move(args)]() mutable {
                    if (generation == generation_ && state_ != State::Closed) {
                        action(std::move(args)...);
                    }
                });
            };
        };
        SignalingSocket::Handlers handlers{
            .on_open =
                post([this] { LOG_INFO() << "SignalClient connection=" << connection_id_ << " event=socket_open"; }),
            .on_error = post([this](std::string) {
                LOG_WARNING() << "SignalClient connection=" << connection_id_ << " event=socket_error";
                finish(Closed::Reason::Transport);
            }),
            .on_rejected = post([this](int status) {
                http_status_ = status;
                LOG_WARNING() << "SignalClient connection=" << connection_id_
                              << " event=upgrade_rejected http_status=" << status;
            }),
            .on_closed = post([this] {
                LOG_INFO() << "SignalClient connection=" << connection_id_ << " event=socket_closed";
                finish(Closed::Reason::Transport);
            }),
            .on_binary = post([this](std::string payload) { receive(std::move(payload)); }),
        };
        if (!socket_->open(*target, token_, std::move(handlers))) {
            LOG_WARNING() << "SignalClient connection=" << connection_id_ << " event=open_failed";
            finish(Closed::Reason::Transport);
            return;
        }
        worker_.schedule_after(resuming ? kResumeAttemptTimeout : kJoinTimeout, [this, generation] {
            if (generation == generation_ && (state_ == State::Joining || state_ == State::Resuming)) {
                finish(Closed::Reason::Timeout);
            }
        });
    }

    void SignalClient::send(livekit::SignalRequest request) {
        worker_.schedule([this, request = std::move(request)] {
            if (state_ != State::Connected) {
                return;
            }
            if (write(request) && request.has_leave()) {
                finish(Closed::Reason::Local);
            }
        });
    }

    void SignalClient::disconnect() {
        worker_.schedule([this] { leave(); });
    }

    void SignalClient::leave() {
        if (state_ == State::Connected) {
            livekit::SignalRequest request;
            request.mutable_leave()->set_reason(livekit::CLIENT_INITIATED);
            request.mutable_leave()->set_action(livekit::LeaveRequest::DISCONNECT);
            if (!write(request)) {
                return;
            }
        }
        finish(Closed::Reason::Local);
    }

    bool SignalClient::write(const livekit::SignalRequest& request) {
        const auto encoded = encode_signal(request);
        if (!encoded) {
            LOG_WARNING() << "SignalClient connection=" << connection_id_
                          << " event=encode_failed type=" << static_cast<int>(request.message_case());
            finish(Closed::Reason::Protocol);
            return false;
        }
        if (socket_->send(*encoded)) {
            return true;
        }
        LOG_WARNING() << "SignalClient connection=" << connection_id_
                      << " event=send_failed type=" << static_cast<int>(request.message_case())
                      << " bytes=" << encoded->size();
        finish(Closed::Reason::Transport);
        return false;
    }

    void SignalClient::finish(Closed::Reason reason) {
        if (state_ == State::Closed) {
            return;
        }
        const auto now = utils::DelayedWorker::Clock::now();
        const auto age_ms = [](auto age) { return std::chrono::duration_cast<std::chrono::milliseconds>(age).count(); };
        const auto write_summary = [&](auto& log) {
            log << "SignalClient connection=" << connection_id_ << " event=closed reason=" << close_reason(reason)
                << " state=" << state_name() << " attempt_lifetime_ms=" << age_ms(now - connect_started_)
                << " http_status=" << http_status_.value_or(0) << " last_rx_age_ms="
                << (last_received_ == utils::DelayedWorker::Clock::time_point{} ? -1 : age_ms(now - last_received_))
                << " last_rx_type=" << last_response_type_ << " pings=" << pings_sent_ << " pongs=" << pongs_received_
                << " last_ping_age_ms=" << (ping_timestamp_ == 0 ? -1 : age_ms(now - ping_sent_)) << " rtt_ms=" << rtt_;
        };
        if (reason == Closed::Reason::Local || reason == Closed::Reason::ServerLeave) {
            auto log = LOG_INFO();
            write_summary(log);
        } else {
            auto log = LOG_WARNING();
            write_summary(log);
        }
        state_ = State::Closed;
        ++generation_;
        socket_->close();
        events_.schedule([this, attempt = attempt_, closed = Closed{reason, http_status_}] {
            callbacks_.on_closed(attempt, closed);
        });
    }

    void SignalClient::start_heartbeat() {
        last_received_ = utils::DelayedWorker::Clock::now();
        next_ping_ = last_received_ + ping_interval_;
        LOG_INFO() << "SignalClient connection=" << connection_id_ << " event=connected state=" << state_name()
                   << " ping_interval_s=" << ping_interval_.count()
                   << " ping_timeout_s=" << (ping_timeout_ ? ping_timeout_->count() : 0);
        if (ping_interval_ > 0s) {
            worker_.schedule_after(std::min(ping_interval_, *ping_timeout_),
                                   [this, generation = generation_] { tick(generation); });
        }
    }

    void SignalClient::tick(std::uint64_t generation) {
        if (generation != generation_ || state_ != State::Connected) {
            return;
        }
        const auto now = utils::DelayedWorker::Clock::now();
        if (now - last_received_ >= *ping_timeout_) {
            finish(Closed::Reason::Timeout);
            return;
        }
        if (now >= next_ping_) {
            livekit::SignalRequest request;
            ping_timestamp_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count();
            ping_sent_ = now;
            request.mutable_ping_req()->set_timestamp(ping_timestamp_);
            request.mutable_ping_req()->set_rtt(rtt_);
            if (!write(request)) {
                return;
            }
            ++pings_sent_;
            next_ping_ = now + ping_interval_;
        }
        worker_.schedule_after(std::min(next_ping_, last_received_ + *ping_timeout_) - now,
                               [this, generation] { tick(generation); });
    }

    void SignalClient::receive(std::string payload) {
        auto response = decode_signal(payload);
        if (!response) {
            LOG_WARNING() << "SignalClient connection=" << connection_id_
                          << " event=decode_failed bytes=" << payload.size();
            finish(Closed::Reason::Protocol);
            return;
        }
        last_response_type_ = static_cast<int>(response->message_case());
        if (response->has_leave()) {
            LOG_INFO() << "SignalClient connection=" << connection_id_
                       << " event=server_leave reason=" << static_cast<int>(response->leave().reason())
                       << " action=" << static_cast<int>(response->leave().action());
            // The old room still serves control traffic until the replacement takes over.
            if (state_ != State::Connected || response->leave().reason() != livekit::MIGRATION ||
                response->leave().action() != livekit::LeaveRequest::RECONNECT) {
                forward(std::move(*response));
                finish(Closed::Reason::ServerLeave);
                return;
            }
        }
        if (state_ == State::Joining && response->has_join()) {
            const auto& join = response->join();
            if (join.ping_interval() < 0 || join.ping_timeout() < 0 ||
                ((join.ping_interval() == 0) != (join.ping_timeout() == 0))) {
                finish(Closed::Reason::Protocol);
                return;
            }
            ping_interval_ = std::chrono::seconds(join.ping_interval());
            ping_timeout_ = std::chrono::seconds(join.ping_timeout());
            state_ = State::Connected;
            start_heartbeat();
            forward(std::move(*response));
            return;
        }
        if (state_ == State::Resuming && response->has_reconnect()) {
            state_ = State::Connected;
            start_heartbeat();
            forward(std::move(*response));
            return;
        }
        if (state_ != State::Connected) {
            return;
        }
        last_received_ = utils::DelayedWorker::Clock::now();
        if (response->has_pong_resp()) {
            if (ping_timestamp_ != 0 && response->pong_resp().last_ping_timestamp() == ping_timestamp_) {
                rtt_ = std::chrono::duration_cast<std::chrono::milliseconds>(last_received_ - ping_sent_).count();
            }
            ++pongs_received_;
            return;
        }
        if (response->has_refresh_token()) {
            token_ = response->refresh_token();
            if (callbacks_.on_token_refreshed)
                events_.schedule(
                    [this, attempt = attempt_, token = token_] { callbacks_.on_token_refreshed(attempt, token); });
            return;
        }
        if (response->has_join() || response->has_reconnect() || response->has_pong() ||
            response->message_case() == livekit::SignalResponse::MESSAGE_NOT_SET) {
            return;
        }
        forward(std::move(*response));
    }

    const char* SignalClient::state_name() const {
        switch (state_) {
            case State::Closed:
                return "closed";
            case State::Joining:
                return "joining";
            case State::Resuming:
                return "resuming";
            case State::Connected:
                return "connected";
        }
        LOG_ERROR() << "Unknown signaling state " << static_cast<int>(state_);
        return "unknown";
    }

} // namespace signaling
