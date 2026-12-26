#pragma once

#include "api/gateway/socket.hpp"
#include "api/gen/operations.hpp"
#include "api/retry.hpp"
#include "api/tokens.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::activities {

    [[nodiscard]] const std::string&
    display_name(const std::string& name, const std::optional<std::string>& name_ru, bool russian);
    [[nodiscard]] const std::string& preview_title(const handlers::ActivitySummary& summary, bool russian);

    class ActivityService {
    public:
        using Clock = std::chrono::steady_clock;
        using TokenDone = std::function<void(std::optional<std::string>)>;
        using ResourceDone = std::function<void(std::expected<rfl::Generic, std::string>)>;

        enum class Phase
        {
            Unavailable,
            Idle,
            Listing,
            Joining,
            Connecting,
            Ready,
            Reconnecting,
            Ended,
        };

        enum class Participation
        {
            Listener,
            Participant,
        };

        struct Ports {
            std::function<void(api::Freshness, TokenDone)> token;
            std::function<void(Clock::time_point, std::function<void()>)> wake;
            std::function<Clock::time_point()> now = Clock::now;
            std::function<api::WallClock::time_point()> wall_now = api::WallClock::now;
            std::function<bool()> voice_ready;
        };

        struct Listener {
            std::function<void()> changed;
            std::function<void()> availability;
            std::function<void(const handlers::ActivitySnapshotFrame&)> snapshot;
            std::function<void(const handlers::ActivityAckFrame&)> ack;
            std::function<void(const handlers::ActivityErrorFrame&)> error;
        };

        ActivityService(handlers::RestApi rest,
                        gateway::Socket& socket,
                        std::string api_url,
                        Ports ports,
                        Listener listener);
        ~ActivityService();
        ActivityService(const ActivityService&) = delete;
        ActivityService& operator=(const ActivityService&) = delete;

        void set_call(std::uint64_t call, handlers::ServerId server, handlers::ChannelId channel);
        void clear_call();
        void list_apps();
        void set_apps(const std::vector<handlers::ActivityApp>& apps);
        void join(std::string app_id);
        void join_available(std::string app_id, Participation participation = Participation::Participant);
        void set_participation(Participation participation);
        void leave();
        void end();
        void suspend();
        void refresh();
        void cancel_commands(std::string_view code, std::string_view message);
        [[nodiscard]] std::expected<void, std::string>
        send_command(std::uint64_t generation, std::string request_id, const rfl::Generic& payload);
        [[nodiscard]] std::expected<void, std::string>
        request_resource(std::uint64_t generation, handlers::ActivityResourceRequest request, ResourceDone done);

        void replace_availability(const std::vector<handlers::ActivityUpdateFrame>& entries);
        struct Popup {
            std::string activity;
            handlers::UserId actor;
            std::vector<handlers::ActivityMark> marks;
            int duration_ms;
        };
        // Only live updates produce announcements. A roster snapshot seeds deduplication.
        std::vector<Popup> update_availability(const handlers::ActivityUpdateFrame& entry);
        [[nodiscard]] const handlers::ActivitySummary*
        availability(handlers::ServerId server, handlers::ChannelId channel, std::string_view app = {}) const;
        [[nodiscard]] const std::map<std::pair<handlers::ServerId, handlers::ChannelId>,
                                     std::vector<handlers::ActivitySummary>>&
        availability() const;

        [[nodiscard]] Phase phase() const;
        [[nodiscard]] bool media_authorized() const;
        [[nodiscard]] Participation participation() const;
        [[nodiscard]] std::uint64_t generation() const;
        [[nodiscard]] std::uint64_t call() const;
        [[nodiscard]] handlers::ServerId server() const;
        [[nodiscard]] handlers::ChannelId channel() const;
        [[nodiscard]] const std::vector<handlers::ActivityApp>& apps() const;
        [[nodiscard]] const std::optional<handlers::ActivityLaunch>& launch() const;
        [[nodiscard]] const handlers::ActivitySummary* joined_summary() const;
        [[nodiscard]] const std::optional<handlers::ActivitySnapshotFrame>& snapshot() const;

    private:
        void changed();
        bool voice_ready() const;
        void stop(bool notify_server);
        void request_token(api::Freshness freshness);
        void open(std::uint64_t generation, std::uint64_t request, const std::optional<std::string>& token);
        void receive(std::uint64_t connection, const std::string& text);
        void snapshot_received(const handlers::ActivitySnapshotFrame& frame);
        void ack_received(const handlers::ActivityAckFrame& frame);
        void error_received(const handlers::ActivityErrorFrame& frame);
        void closed(std::uint64_t connection, gateway::Closed closed);
        void reconnect();
        void renew_at(const std::string& token);
        void fail_pending(std::string_view code, std::string_view message);
        void problem(std::string_view code, std::string_view message, std::optional<std::string> request = {});
        void command_timeout(std::uint64_t generation, std::string request, Clock::time_point deadline);
        void drain_mutations();
        void dispatch_mutation(std::uint64_t request, const std::string& token);
        void retry_join();
        void remember_joined_summary();

        struct LeaveTarget {
            handlers::ServerId server;
            handlers::ChannelId channel;
            std::string activity;
        };

        handlers::RestApi rest_;
        gateway::Socket& socket_;
        const std::string api_url_;
        const Ports ports_;
        const Listener listener_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        Phase phase_ = Phase::Unavailable;
        Participation participation_ = Participation::Participant;
        std::uint64_t generation_ = 0;
        std::uint64_t call_ = 0;
        handlers::ServerId server_{};
        handlers::ChannelId channel_{};
        std::optional<std::uint64_t> list_generation_;
        std::uint64_t availability_revision_ = 0;
        std::uint64_t token_request_ = 0;
        std::uint64_t connection_ = 0;
        std::uint64_t reconnect_serial_ = 0;
        std::uint64_t renewal_serial_ = 0;
        unsigned attempt_ = 0;
        std::string joining_app_;
        std::optional<std::string> joining_activity_;
        std::uint64_t join_intent_ = 0;
        std::uint64_t voice_proof_serial_ = 0;
        std::uint64_t mutation_request_ = 0;
        std::uint64_t mutation_serial_ = 0;
        std::optional<LeaveTarget> leaving_;
        std::vector<handlers::ActivityApp> apps_;
        std::optional<handlers::ActivityLaunch> launch_;
        std::optional<handlers::ActivitySummary> joined_summary_;
        std::optional<handlers::ActivitySnapshotFrame> snapshot_;
        std::optional<Clock::time_point> renewal_media_until_;
        std::map<std::string, Clock::time_point> pending_;
        Clock::time_point command_window_{};
        unsigned command_count_ = 0;
        std::map<std::pair<handlers::ServerId, handlers::ChannelId>, std::vector<handlers::ActivitySummary>>
            availability_;
    };

} // namespace driscord::activities
