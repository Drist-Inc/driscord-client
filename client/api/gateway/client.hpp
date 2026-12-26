#pragma once

#include "api/directory/directory.hpp"
#include "api/directory/user_cache.hpp"
#include "api/gateway/socket.hpp"
#include "api/gen/schemas.hpp"
#include "api/presence/rooms.hpp"
#include "api/retry.hpp"
#include "api/tokens.hpp"
#include "config.hpp"
#include <chrono>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace driscord::gateway {

    [[nodiscard]] std::string gateway_url(std::string_view api_base);

    class GatewayClient {
    public:
        using Clock = std::chrono::steady_clock;
        static constexpr std::chrono::milliseconds kRestartDelay{client_config::kGatewayRestartDelay};
        static constexpr std::chrono::seconds kRenewBefore{client_config::kGatewayRenewBefore};

        static constexpr int kExpired = 4001;
        static constexpr int kRevoked = 4003;
        static constexpr int kRestarting = 1012;

        enum class Phase
        {
            Stopped,
            Waiting,
            Connecting,
            Ready,
            Backoff,
            Ended,
        };

        using TokenDone = std::function<void(std::optional<std::string> access_token)>;

        struct Ports {
            std::function<void(api::Freshness, TokenDone)> token;
            std::function<void(Clock::time_point at, std::function<void()> wake)> wake;
            std::function<Clock::time_point()> now = Clock::now;
            std::function<api::WallClock::time_point()> wall_now = api::WallClock::now;
        };

        struct Listener {
            std::function<void(const handlers::User&)> self;
            std::function<void()> signed_out;
            std::function<void(bool)> connected;
            std::function<void(const std::vector<handlers::ActivityUpdateFrame>&)> activities{};
            std::function<void(const handlers::ActivityUpdateFrame&)> activity{};
            std::function<void(const std::vector<handlers::DirectConversation>&)> directs{};
            std::function<void(handlers::ServerId, const std::vector<handlers::ChannelRead>&)> reads{};
            std::function<void(const std::vector<handlers::ServerId>&)> unread_servers{};
            std::function<void(const handlers::Message&)> message{};
            std::function<void(handlers::MessageId)> message_deleted{};
            std::function<void(const handlers::TypingFrame&)> typing{};
            std::function<void()> resync_messages{};
            std::function<void(const handlers::UserPokedFrame&)> poked{};
            std::function<void(const handlers::SoundboardPlayedFrame&)> soundboard{};
            std::function<void(const std::vector<handlers::PrivateConversation>&)> conversations{};
            std::function<void(const handlers::PrivateConversation&)> conversation{};
            std::function<void(handlers::ConversationId, std::int64_t)> conversation_removed{};
            std::function<void(const std::vector<handlers::PrivateCall>&)> calls{};
            std::function<void(const handlers::PrivateCall&)> call{};
            std::function<void(const handlers::SpaceOccupancyFrame&)> space_occupancy{};
            std::function<void(const handlers::SpaceUpdatedFrame&)> space_updated{};
            std::function<void()> space_catalog_updated{};
            std::function<void(const handlers::SpaceRosterFrame&)> space_roster{};
            std::function<void(bool)> transport_ready{};
            std::function<void(const handlers::MessageReadFrame&)> message_read{};
        };

        GatewayClient(std::string url,
                      Socket& socket,
                      directory::Directory& directory,
                      directory::UserCache& users,
                      presence::Rooms& rooms,
                      Ports ports,
                      Listener listener);
        ~GatewayClient();
        GatewayClient(const GatewayClient&) = delete;
        GatewayClient& operator=(const GatewayClient&) = delete;

        void start();
        void stop();
        void watch_space(std::optional<handlers::ChannelId> channel);
        void subscribe(std::optional<handlers::ServerId> server);
        void renewed(const std::string& access_token);
        void receive(const std::string& text);

        [[nodiscard]] Phase phase() const noexcept;
        [[nodiscard]] unsigned attempt() const noexcept;

    private:
        void begin();
        void request(api::Freshness freshness);
        void connect_token(const std::string& access_token, api::WallClock::time_point wall_now, Clock::time_point now);
        void connected_ready(Clock::time_point now);
        void disconnected();
        void selected_subscription();
        void token(std::uint64_t request,
                   const std::optional<std::string>& access_token,
                   api::WallClock::time_point wall_now,
                   Clock::time_point now);
        void ready(Clock::time_point now);
        void renewed(const std::string& access_token, api::WallClock::time_point wall_now, Clock::time_point now);
        void closed(Closed closed, Clock::time_point now);
        void revoked();
        void timer(std::uint64_t serial);
        void backoff(std::chrono::milliseconds delay, Clock::time_point now);
        void retry(Clock::time_point now);
        void renewal(Clock::time_point now);
        [[nodiscard]] bool refresh_subscriptions();
        void subscription();
        void wake(Clock::time_point at);
        void close();
        void signed_out();
        void open(const std::string& access_token);
        void dispatch(const handlers::ServerFrame& frame);
        void ready(const handlers::ReadyFrame& ready);
        void offer_rooms(const std::vector<handlers::PresenceRoom>& rooms);
        void poked(const handlers::UserPokedFrame& frame);

        const std::string url_;
        Socket& socket_;
        directory::Directory& directory_;
        directory::UserCache& users_;
        presence::Rooms& rooms_;
        const Ports ports_;
        const Listener listener_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        Phase phase_ = Phase::Stopped;
        std::uint64_t serial_ = 0;
        std::uint64_t last_request_ = 0;
        std::optional<std::uint64_t> waiting_;
        unsigned attempt_ = 0;
        bool refused_ = false;
        bool announced_ = false;
        std::optional<handlers::ChannelId> space_channel_;
        std::optional<handlers::ServerId> selected_;
        std::set<handlers::ServerId> subscriptions_;
        std::optional<Clock::time_point> expires_at_;
        std::uint64_t connection_ = 0;
        std::optional<handlers::UserId> self_id_;
        std::map<std::string, api::WallClock::time_point> pokes_;
    };

    [[nodiscard]] const char* to_string(GatewayClient::Phase phase);

} // namespace driscord::gateway
