#include "api/gateway/client.hpp"

#include "api/gen/operations.hpp"
#include "utils/log.hpp"
#include "utils/match.hpp"
#include "utils/timestamp.hpp"

#include <rfl/visit.hpp>

#include <algorithm>
#include <utility>

namespace driscord::gateway {

    std::string gateway_url(std::string_view api_base) {
        std::string url(api_base);
        if (url.starts_with("https://")) {
            url.replace(0, 5, "wss");
        } else if (url.starts_with("http://")) {
            url.replace(0, 4, "ws");
        }
        while (!url.empty() && url.back() == '/') {
            url.pop_back();
        }
        url += handlers::gateway_get();
        return url;
    }

    GatewayClient::GatewayClient(std::string url,
                                 Socket& socket,
                                 directory::Directory& directory,
                                 directory::UserCache& users,
                                 presence::Rooms& rooms,
                                 Ports ports,
                                 Listener listener)
        : url_(std::move(url))
        , socket_(socket)
        , directory_(directory)
        , users_(users)
        , rooms_(rooms)
        , ports_(std::move(ports))
        , listener_(std::move(listener)) {}

    GatewayClient::~GatewayClient() { socket_.close(); }

    namespace {

        bool socket_open(GatewayClient::Phase phase) {
            switch (phase) {
                case GatewayClient::Phase::Connecting:
                case GatewayClient::Phase::Ready:
                    return true;
                case GatewayClient::Phase::Stopped:
                case GatewayClient::Phase::Waiting:
                case GatewayClient::Phase::Backoff:
                case GatewayClient::Phase::Ended:
                    return false;
            }
            LOG_ERROR() << "Gateway: unknown phase " << static_cast<int>(phase);
            return false;
        }

    } // namespace

    void GatewayClient::start() {
        switch (phase_) {
            case Phase::Stopped:
                return begin();
            case Phase::Waiting:
            case Phase::Connecting:
            case Phase::Ready:
            case Phase::Backoff:
            case Phase::Ended:
                return;
        }
        LOG_ERROR() << "Gateway: unknown phase " << static_cast<int>(phase_);
        return;
    }

    void GatewayClient::begin() {
        attempt_ = 0;
        refused_ = false;
        request(api::Freshness::Fresh);
    }

    void GatewayClient::stop() {
        const bool open = socket_open(phase_);
        disconnected();
        phase_ = Phase::Stopped;
        ++serial_;
        waiting_.reset();
        expires_at_.reset();
        if (open) {
            close();
            return;
        }
        return;
    }

    void GatewayClient::request(api::Freshness freshness) {
        waiting_ = ++last_request_;
        if (phase_ != Phase::Ready) {
            phase_ = Phase::Waiting;
        }
        ports_.token(
            freshness,
            [this, alive = std::weak_ptr(alive_), request = *waiting_](std::optional<std::string> access_token) {
                if (!alive.expired()) {
                    token(request, access_token, ports_.wall_now(), ports_.now());
                }
            });
    }

    void GatewayClient::token(std::uint64_t request,
                              const std::optional<std::string>& access_token,
                              api::WallClock::time_point wall_now,
                              Clock::time_point now) {
        if (waiting_ != request) {
            return;
        }
        waiting_.reset();
        if (!access_token) {
            if (phase_ == Phase::Waiting) {
                if (announced_) {
                    disconnected();
                }
                retry(now);
            }
            return;
        }
        switch (phase_) {
            case Phase::Waiting:
                return connect_token(*access_token, wall_now, now);
            case Phase::Ready:
                return renewed(*access_token, wall_now, now);
            case Phase::Stopped:
            case Phase::Connecting:
            case Phase::Backoff:
            case Phase::Ended:
                return;
        }
        LOG_ERROR() << "Gateway: unknown phase " << static_cast<int>(phase_);
        return;
    }

    void GatewayClient::connect_token(const std::string& access_token,
                                      api::WallClock::time_point wall_now,
                                      Clock::time_point now) {
        phase_ = Phase::Connecting;
        if (const auto expiry = api::token_expiry(access_token)) {
            expires_at_ = now + std::chrono::duration_cast<Clock::duration>(*expiry - wall_now);
        } else {
            expires_at_.reset();
        }
        ++serial_;
        wake(now + client_config::kRequestTimeout);
        open(access_token);
    }

    void GatewayClient::renewed(const std::string& access_token,
                                api::WallClock::time_point wall_now,
                                Clock::time_point now) {
        if (phase_ != Phase::Ready) {
            return;
        }
        const auto expiry = api::token_expiry(access_token);
        const auto expires_at =
            expiry ? std::optional(now + std::chrono::duration_cast<Clock::duration>(*expiry - wall_now))
                   : std::nullopt;
        if (expires_at && expires_at_ && *expires_at <= *expires_at_) {
            return;
        }
        expires_at_ = expires_at;
        socket_.send(api::write(handlers::ClientFrame{handlers::TokenFrame{.access_token = access_token}}));
        renewal(now);
    }

    void GatewayClient::ready(Clock::time_point now) {
        switch (phase_) {
            case Phase::Connecting:
                return connected_ready(now);
            case Phase::Ready:
                return;
            case Phase::Stopped:
            case Phase::Waiting:
            case Phase::Backoff:
            case Phase::Ended:
                return;
        }
        LOG_ERROR() << "Gateway: unknown phase " << static_cast<int>(phase_);
        return;
    }

    void GatewayClient::connected_ready(Clock::time_point now) {
        ++serial_;
        phase_ = Phase::Ready;
        attempt_ = 0;
        refused_ = false;
        if (!announced_ && listener_.connected) {
            listener_.connected(true);
        }
        announced_ = true;
        if (listener_.transport_ready)
            listener_.transport_ready(true);
        selected_subscription();
        renewal(now);
    }

    void GatewayClient::disconnected() {
        if (announced_ && listener_.connected) {
            listener_.connected(false);
        }
        announced_ = false;
        users_.clear_presence();
        rooms_.replace({});
        if (listener_.activities)
            listener_.activities({});
    }

    void GatewayClient::selected_subscription() {
        if (selected_ || !subscriptions_.empty()) {
            subscription();
        }
    }

    void GatewayClient::closed(Closed closed, Clock::time_point now) {
        if (!socket_open(phase_)) {
            return;
        }
        if (listener_.transport_ready)
            listener_.transport_ready(false);
        if (phase_ != Phase::Ready || closed.code != kRestarting) {
            disconnected();
        }
        waiting_.reset();
        expires_at_.reset();
        if (closed.code == kRevoked) {
            phase_ = Phase::Ended;
            ++serial_;
            signed_out();
            return;
        }
        if (closed.code == kExpired || closed.http_status == 401) {
            if (!refused_) {
                refused_ = true;
                phase_ = Phase::Waiting;
                return request(api::Freshness::Renewed);
            }
            return retry(now);
        }
        if (closed.code == kRestarting) {
            return backoff(kRestartDelay, now);
        }
        return retry(now);
    }

    void GatewayClient::revoked() {
        if (!socket_open(phase_)) {
            return;
        }
        disconnected();
        phase_ = Phase::Ended;
        ++serial_;
        waiting_.reset();
        close();
        signed_out();
    }

    void GatewayClient::watch_space(std::optional<handlers::ChannelId> channel) {
        if (space_channel_ == channel)
            return;
        space_channel_ = channel;
        if (phase_ == Phase::Ready)
            subscription();
    }
    void GatewayClient::subscribe(std::optional<handlers::ServerId> server) {
        const bool selection_changed = selected_ != server;
        selected_ = server;
        const bool membership_changed = phase_ == Phase::Ready && refresh_subscriptions();
        if (phase_ != Phase::Ready || (!selection_changed && !membership_changed)) {
            return;
        }
        subscription();
        return;
    }

    void GatewayClient::timer(std::uint64_t serial) {
        if (serial != serial_ || (phase_ == Phase::Ready && waiting_)) {
            return;
        }
        switch (phase_) {
            case Phase::Backoff:
            case Phase::Ready:
                return request(api::Freshness::Fresh);
            case Phase::Connecting:
                LOG_WARNING() << "Gateway: ready frame timed out";
                close();
                disconnected();
                return retry(ports_.now());
            case Phase::Stopped:
            case Phase::Waiting:
            case Phase::Ended:
                return;
        }
        LOG_ERROR() << "Gateway: unknown phase " << static_cast<int>(phase_);
        return;
    }

    void GatewayClient::retry(Clock::time_point now) { return backoff(api::backoff_delay(attempt_++), now); }

    void GatewayClient::backoff(std::chrono::milliseconds delay, Clock::time_point now) {
        phase_ = Phase::Backoff;
        waiting_.reset();
        ++serial_;
        wake(now + delay);
    }

    void GatewayClient::renewal(Clock::time_point now) {
        if (!expires_at_) {
            return;
        }
        ++serial_;
        wake(std::max(now, *expires_at_ - kRenewBefore));
    }

    bool GatewayClient::refresh_subscriptions() {
        std::set<handlers::ServerId> authorized;
        for (const auto& server : directory_.servers())
            if (server.id.value > 0)
                authorized.insert(server.id);
        const bool membership_changed = authorized != subscriptions_;
        const bool selection_removed =
            selected_ && subscriptions_.contains(*selected_) && !authorized.contains(*selected_);
        subscriptions_ = std::move(authorized);
        if (selection_removed)
            selected_.reset();
        return membership_changed || selection_removed;
    }

    void GatewayClient::subscription() {
        handlers::SubscribeFrame frame;
        frame.server_id = api::Nullable<handlers::ServerId>{selected_};
        frame.server_ids = std::vector(subscriptions_.begin(), subscriptions_.end());
        frame.space_channel_ids = space_channel_ ? std::vector{*space_channel_} : std::vector<handlers::ChannelId>{};
        socket_.send(api::write(handlers::ClientFrame{std::move(frame)}));
    }

    const char* to_string(GatewayClient::Phase phase) {
        switch (phase) {
            case GatewayClient::Phase::Stopped:
                return "stopped";
            case GatewayClient::Phase::Waiting:
                return "waiting";
            case GatewayClient::Phase::Connecting:
                return "connecting";
            case GatewayClient::Phase::Ready:
                return "ready";
            case GatewayClient::Phase::Backoff:
                return "backoff";
            case GatewayClient::Phase::Ended:
                return "ended";
        }
        LOG_ERROR() << "Gateway: unknown phase " << static_cast<int>(phase);
        return "unknown";
    }

    void GatewayClient::close() {
        if (listener_.transport_ready)
            listener_.transport_ready(false);
        ++connection_;
        socket_.close();
    }
    void GatewayClient::signed_out() {
        LOG_INFO() << "Gateway: the session was revoked";
        if (listener_.signed_out) {
            listener_.signed_out();
        }
    }
    void GatewayClient::wake(Clock::time_point at) {
        ports_.wake(at, [this, alive = std::weak_ptr(alive_), serial = serial_] {
            if (!alive.expired()) {
                timer(serial);
            }
        });
    }
    void GatewayClient::renewed(const std::string& access_token) {
        renewed(access_token, ports_.wall_now(), ports_.now());
    }

    void GatewayClient::open(const std::string& access_token) {
        const auto connection = ++connection_;
        const auto current = [this, alive = std::weak_ptr(alive_), connection] {
            return !alive.expired() && connection == connection_;
        };
        socket_.open(url_,
                     access_token,
                     Socket::Handlers{
                         .on_open = [] {},
                         .on_message =
                             [this, current](const std::string& text) {
                                 if (current()) {
                                     receive(text);
                                 }
                             },
                         .on_closed =
                             [this, current](Closed closed) {
                                 if (!current()) {
                                     return;
                                 }
                                 LOG_INFO() << "Gateway: closed, code " << closed.code.value_or(0) << ", status "
                                            << closed.http_status.value_or(0);
                                 this->closed(closed, ports_.now());
                             },
                         .on_frame =
                             [this, current](const handlers::ServerFrame& frame) {
                                 if (current())
                                     dispatch(frame);
                             },
                     });
    }

    void GatewayClient::receive(const std::string& text) {
        auto frame = api::parse<handlers::ServerFrame>(text);
        if (!frame) {
            LOG_WARNING() << "Gateway: unreadable frame: " << frame.error();
            return;
        }
        dispatch(*frame);
    }

    void GatewayClient::dispatch(const handlers::ServerFrame& frame) {
        if (!socket_open(phase_)) {
            return;
        }
        utils::Match(
            frame,
            [this](const handlers::ReadyFrame& ready) { this->ready(ready); },
            [this](const handlers::ServersFrame& servers) {
                directory_.listed(servers.servers);
                if (refresh_subscriptions() && phase_ == Phase::Ready)
                    subscription();
            },
            [this](const handlers::ServerDocumentFrame& document) {
                directory_.received(document.server);
                if (document.reads && listener_.reads)
                    listener_.reads(document.server.id, *document.reads);
            },
            [this](const handlers::UnreadServersFrame& unread) {
                if (listener_.unread_servers)
                    listener_.unread_servers(unread.server_ids);
            },
            [this](const handlers::ServerDeletedFrame& deleted) {
                directory_.deleted(deleted.server_id);
                const bool membership_changed = refresh_subscriptions();
                const bool selection_removed = selected_ == deleted.server_id;
                if (selection_removed)
                    selected_.reset();
                if ((membership_changed || selection_removed) && phase_ == Phase::Ready)
                    subscription();
            },
            [this](const handlers::UserFrame& user) {
                users_.offer(user.user);
                if (user.user.id && user.user.id == self_id_ && listener_.self) {
                    listener_.self(user.user);
                }
            },
            [this](const handlers::PresenceFrame& presence) {
                for (const auto& peer : presence.room.peers) users_.offer(peer.user);
                rooms_.update(presence.room);
                users_.update_room_activity(presence.room);
            },
            [this](const handlers::UserPresenceFrame& presence) {
                users_.presence({.user_id = presence.user_id, .status = presence.status});
            },
            [this](const handlers::SessionRevokedFrame&) { revoked(); },
            [this](const handlers::ActivityUpdateFrame& activity) {
                if (listener_.activity)
                    listener_.activity(activity);
            },
            [this](const handlers::MessageFrame& frame) {
                if (listener_.message)
                    listener_.message(frame.message);
            },
            [this](const handlers::MessageReadFrame& frame) {
                if (listener_.message_read)
                    listener_.message_read(frame);
            },
            [this](const handlers::TypingFrame& frame) {
                if (listener_.typing)
                    listener_.typing(frame);
            },
            [this](const handlers::UserPokedFrame& frame) { poked(frame); },
            [this](const handlers::SoundboardPlayedFrame& frame) {
                if (phase_ == Phase::Ready && listener_.soundboard)
                    listener_.soundboard(frame);
            },
            [this](const handlers::ConversationFrame& frame) {
                if (listener_.conversation)
                    listener_.conversation(frame.conversation);
            },
            [this](const handlers::ConversationRemovedFrame& frame) {
                if (listener_.conversation_removed)
                    listener_.conversation_removed(frame.conversation_id, frame.version);
            },
            [this](const handlers::CallFrame& frame) {
                if (listener_.call)
                    listener_.call(frame.call);
            },
            [this](const handlers::SpaceOccupancyFrame& frame) {
                if (listener_.space_occupancy)
                    listener_.space_occupancy(frame);
            },
            [this](const handlers::SpaceRosterFrame& frame) {
                if (listener_.space_roster)
                    listener_.space_roster(frame);
            },
            [this](const handlers::SpaceUpdatedFrame& frame) {
                if (listener_.space_updated)
                    listener_.space_updated(frame);
            },
            [this](const handlers::SpaceCatalogUpdatedFrame&) {
                if (listener_.space_catalog_updated)
                    listener_.space_catalog_updated();
            },
            [this](const handlers::MessageDeletedFrame& frame) {
                if (listener_.message_deleted)
                    listener_.message_deleted(frame.message_id);
            });
    }

    void GatewayClient::poked(const handlers::UserPokedFrame& frame) {
        if (phase_ != Phase::Ready || !self_id_ || frame.recipient_id != *self_id_ || frame.user_id == *self_id_ ||
            frame.id.empty())
            return;
        const auto now = ports_.wall_now();
        const auto expiry = utils::parse_rfc3339(frame.expires_at);
        if (!expiry || *expiry <= now)
            return;
        std::erase_if(pokes_, [now](const auto& entry) { return entry.second <= now; });
        if (pokes_.contains(frame.id))
            return;
        if (pokes_.size() >= client_config::kGatewayPokeCache) {
            const auto oldest = std::min_element(pokes_.begin(), pokes_.end(), [](const auto& a, const auto& b) {
                return a.second < b.second;
            });
            pokes_.erase(oldest);
        }
        pokes_.emplace(frame.id, *expiry);
        if (listener_.poked)
            listener_.poked(frame);
    }

    void GatewayClient::ready(const handlers::ReadyFrame& ready) {
        self_id_ = ready.self.id;
        users_.offer(ready.self);
        if (listener_.self) {
            listener_.self(ready.self);
        }
        directory_.listed(ready.servers);
        if (refresh_subscriptions() && phase_ == Phase::Ready)
            subscription();
        offer_rooms(ready.presence);
        rooms_.replace(ready.presence);
        users_.replace_presence(ready.user_presence.value_or(std::vector<handlers::UserPresence>{}),
                                ready.user_presence.has_value());
        users_.replace_activity(rooms_.rooms());
        if (listener_.activities)
            listener_.activities(ready.activities.value_or(std::vector<handlers::ActivityUpdateFrame>{}));
        if (ready.dms && listener_.directs)
            listener_.directs(*ready.dms);
        if (listener_.conversations)
            listener_.conversations(ready.conversations.value_or(std::vector<handlers::PrivateConversation>{}));
        if (listener_.calls)
            listener_.calls(ready.calls.value_or(std::vector<handlers::PrivateCall>{}));
        if (ready.unread_servers && listener_.unread_servers)
            listener_.unread_servers(*ready.unread_servers);
        if (ready.resync_messages.value_or(false) && listener_.resync_messages)
            listener_.resync_messages();
        this->ready(ports_.now());
    }

    void GatewayClient::offer_rooms(const std::vector<handlers::PresenceRoom>& rooms) {
        for (const auto& room : rooms) {
            for (const auto& peer : room.peers) {
                users_.offer(peer.user);
            }
        }
    }

    GatewayClient::Phase GatewayClient::phase() const noexcept { return phase_; }
    unsigned GatewayClient::attempt() const noexcept { return attempt_; }

} // namespace driscord::gateway
