#include "api/activities/service.hpp"

#include "api/activities/protocol.hpp"
#include "api/tokens.hpp"
#include "config.hpp"
#include "driscord/version.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace driscord::activities {

    const std::string& display_name(const std::string& name, const std::optional<std::string>& name_ru, bool russian) {
        return russian && name_ru && !name_ru->empty() ? *name_ru : name;
    }

    const std::string& preview_title(const handlers::ActivitySummary& summary, bool russian) {
        if (summary.preview && summary.preview->title != summary.app_name)
            return summary.preview->title;
        return display_name(summary.app_name, summary.name_ru, russian);
    }

    namespace {
        std::string socket_url(std::string url, const std::string& activity) {
            if (url.starts_with("https://"))
                url.replace(0, 5, "wss");
            else if (url.starts_with("http://"))
                url.replace(0, 4, "ws");
            while (!url.empty() && url.back() == '/') url.pop_back();
            return url + handlers::activity_socket(
                             activity,
                             {.client_version = std::string(kVersionCore), .client_beta = !kReleaseVersion});
        }
    } // namespace

    ActivityService::ActivityService(handlers::RestApi rest,
                                     gateway::Socket& socket,
                                     std::string api_url,
                                     Ports ports,
                                     Listener listener)
        : rest_(rest)
        , socket_(socket)
        , api_url_(std::move(api_url))
        , ports_(std::move(ports))
        , listener_(std::move(listener)) {}

    ActivityService::~ActivityService() {
        ++connection_;
        socket_.close();
    }

    void ActivityService::changed() {
        if (listener_.changed)
            listener_.changed();
    }

    bool ActivityService::voice_ready() const { return !ports_.voice_ready || ports_.voice_ready(); }

    std::expected<void, std::string> ActivityService::request_resource(std::uint64_t generation,
                                                                       handlers::ActivityResourceRequest request,
                                                                       ResourceDone done) {
        if (generation != generation_ || phase_ != Phase::Ready || !launch_ || !voice_ready())
            return std::unexpected("not_ready");
        if (participation_ != Participation::Participant)
            return std::unexpected("not_participating");
        if (!bounded_object(api::write(request.payload), activity_config::kResourceBytes) ||
            api::write(request).size() > activity_config::kResourceBytes)
            return std::unexpected("invalid_resource");
        const auto activity = launch_->activity_id;
        ports_.token(api::Freshness::Fresh,
                     [this,
                      alive = std::weak_ptr(alive_),
                      generation,
                      activity,
                      request = std::move(request),
                      done = std::move(done)](auto token) mutable {
                         if (alive.expired() || generation != generation_ || phase_ != Phase::Ready || !launch_ ||
                             launch_->activity_id != activity || participation_ != Participation::Participant)
                             return;
                         if (!token || token->empty())
                             return done(std::unexpected("unauthorized"));
                         rest_.post_activity_resource(
                             {.activity_id = activity, .body = std::move(request)},
                             [this, alive, generation, activity, done = std::move(done)](
                                 const api::Answer<handlers::PostActivityResource>& reply) {
                                 if (alive.expired() || generation != generation_ || !launch_ ||
                                     launch_->activity_id != activity)
                                     return;
                                 if (!reply)
                                     return done(std::unexpected("resource_failed"));
                                 if (!bounded_object(api::write(*reply), activity_config::kResourceBytes))
                                     return done(std::unexpected("invalid_resource_result"));
                                 done(*reply);
                             },
                             {.bearer_token = *token});
                     });
        return {};
    }

    void ActivityService::set_call(std::uint64_t call, handlers::ServerId server, handlers::ChannelId channel) {
        if (phase_ == Phase::Ended || call == 0 || server.value <= 0 || channel.value <= 0)
            return;
        if (call_ == call && server_ == server && channel_ == channel)
            return;
        stop(true);
        call_ = call;
        server_ = server;
        channel_ = channel;
        apps_.clear();
        phase_ = Phase::Idle;
        changed();
    }

    void ActivityService::clear_call() {
        if (phase_ == Phase::Ended)
            return;
        stop(true);
        call_ = 0;
        apps_.clear();
        phase_ = Phase::Unavailable;
        changed();
    }

    void ActivityService::list_apps() {
        if (list_generation_ == generation_)
            return;

        switch (phase_) {
            case Phase::Idle:
                if (apps_.empty())
                    phase_ = Phase::Listing;
                break;
            case Phase::Connecting:
            case Phase::Ready:
            case Phase::Reconnecting:
                if (!launch_)
                    return;
                break;
            case Phase::Unavailable:
            case Phase::Listing:
            case Phase::Joining:
            case Phase::Ended:
                return;
        }

        list_generation_ = generation_;
        const auto generation = generation_;
        const auto revision = availability_revision_;
        changed();
        rest_.list_activities({.server_id = server_,
                               .channel_id = channel_,
                               .client_version = std::string(kVersionCore),
                               .client_beta = !kReleaseVersion},
                              [this, alive = std::weak_ptr(alive_), generation, revision](
                                  const api::Answer<handlers::ListActivities>& reply) {
                                  if (alive.expired() || generation != generation_)
                                      return;
                                  list_generation_.reset();
                                  if (phase_ == Phase::Listing)
                                      phase_ = Phase::Idle;

                                  if (reply) {
                                      apps_ = reply->apps;
                                      // A gateway update received during the refresh takes precedence.
                                      if (revision == availability_revision_)
                                          update_availability({.server_id = server_,
                                                               .channel_id = channel_,
                                                               .activity = reply->activity,
                                                               .activities = reply->activities});
                                  } else {
                                      const auto& error = reply.error();
                                      if (!apps_.empty() &&
                                          (error.fault == api::Fault::Offline ||
                                           error.fault == api::Fault::ServerFailed || error.status == 429))
                                          return;
                                      apps_.clear();
                                      problem("list_failed", "Could not load activities.");
                                  }
                                  changed();
                              });
    }

    void ActivityService::set_apps(const std::vector<handlers::ActivityApp>& apps) {
        if (phase_ == Phase::Ended)
            return;
        apps_ = apps;
    }

    void ActivityService::join(std::string app_id) {
        if (phase_ != Phase::Idle || app_id.empty() || !voice_ready())
            return;
        if (std::ranges::none_of(apps_, [&app_id](const auto& app) { return app.app_id == app_id; })) {
            problem("unknown_app", "This activity is no longer available.");
            return;
        }
        attempt_ = 0;
        phase_ = Phase::Joining;
        participation_ = Participation::Participant;
        joining_app_ = std::move(app_id);
        joining_activity_.reset();
        ++generation_;
        ++join_intent_;
        changed();
        drain_mutations();
    }

    void ActivityService::join_available(std::string app_id, Participation participation) {
        if (!call_)
            return;
        if (!joining_app_.empty() && joining_app_ == app_id) {
            if (participation == Participation::Participant)
                set_participation(participation);
            return;
        }
        if (phase_ != Phase::Idle && phase_ != Phase::Listing)
            return;
        const auto* running = availability(server_, channel_, app_id);
        if (!running || running->app_id != app_id)
            return;
        attempt_ = 0;
        phase_ = Phase::Joining;
        participation_ = participation;
        joining_app_ = std::move(app_id);
        joining_activity_ = running->activity_id;
        ++generation_;
        ++join_intent_;
        changed();
        drain_mutations();
    }

    void ActivityService::set_participation(Participation participation) {
        if ((!launch_ && joining_app_.empty()) || phase_ == Phase::Ended || participation_ == participation)
            return;
        participation_ = participation;
        if (launch_) {
            joining_app_ = launch_->app_id;
            joining_activity_ = launch_->activity_id;
        }
        ++join_intent_;
        changed();
        drain_mutations();
    }

    void ActivityService::drain_mutations() {
        if (mutation_request_ || phase_ == Phase::Ended)
            return;
        if (!leaving_ && (joining_app_.empty() || !call_ || !voice_ready()))
            return;
        const auto generation = generation_;
        const auto intent = join_intent_;
        const auto request = mutation_request_ = ++mutation_serial_;
        ports_.token(api::Freshness::Fresh,
                     [this, alive = std::weak_ptr(alive_), request, generation, intent](auto token) {
                         if (alive.expired() || mutation_request_ != request || phase_ == Phase::Ended)
                             return;
                         if (generation != generation_ || intent != join_intent_) {
                             mutation_request_ = 0;
                             drain_mutations();
                             return;
                         }
                         if (!token || token->empty()) {
                             mutation_request_ = 0;
                             leaving_.reset();
                             stop(false);
                             phase_ = call_ ? Phase::Idle : Phase::Unavailable;
                             problem("unauthorized", "Sign in again to use activities.");
                             changed();
                             return;
                         }
                         dispatch_mutation(request, *token);
                     });
    }

    void ActivityService::dispatch_mutation(std::uint64_t request, const std::string& token) {
        if (mutation_request_ != request || phase_ == Phase::Ended)
            return;
        if (leaving_) {
            const auto target = std::exchange(leaving_, std::nullopt).value();
            rest_.leave_activity(
                {.server_id = target.server, .channel_id = target.channel, .activity_id = target.activity},
                [this, alive = std::weak_ptr(alive_), request, target](
                    const api::Answer<handlers::LeaveActivity>& reply) {
                    if (alive.expired() || mutation_request_ != request)
                        return;
                    mutation_request_ = 0;
                    if (phase_ == Phase::Ended)
                        return;
                    if (!reply && reply.error().status != 401 && reply.error().status != 403 &&
                        reply.error().status != 404) {
                        leaving_ = target;
                        problem("leave_failed", "Could not leave the previous activity. Try again.");
                        if (launch_ && !joining_app_.empty()) {
                            phase_ = Phase::Reconnecting;
                            retry_join();
                        } else {
                            joining_app_.clear();
                            joining_activity_.reset();
                            phase_ = call_ ? Phase::Idle : Phase::Unavailable;
                        }
                        changed();
                        return;
                    }
                    drain_mutations();
                },
                {.bearer_token = token});
            return;
        }
        if (joining_app_.empty() || !call_ || !voice_ready()) {
            mutation_request_ = 0;
            return;
        }
        const auto generation = generation_;
        const auto intent = join_intent_;
        const auto server = server_;
        const auto channel = channel_;
        const auto app = joining_app_;
        const auto voice_proof = voice_proof_serial_;
        const bool retain_player = launch_ && phase_ != Phase::Reconnecting;
        LOG_INFO() << "[activity] join request call=" << call_ << " channel=" << channel.value
                   << " listener=" << (participation_ == Participation::Listener)
                   << " phase=" << static_cast<int>(phase_);
        rest_.join_activity(
            {.server_id = server,
             .channel_id = channel,
             .body = {.app_id = app,
                      .listener = participation_ == Participation::Listener,
                      .expected_activity_id = joining_activity_,
                      .client_version = std::string(kVersionCore),
                      .client_beta = !kReleaseVersion}},
            [this,
             alive = std::weak_ptr(alive_),
             request,
             generation,
             intent,
             server,
             channel,
             app,
             voice_proof,
             retain_player](const api::Answer<handlers::JoinActivity>& reply) mutable {
                if (alive.expired() || mutation_request_ != request)
                    return;
                LOG_INFO() << "[activity] join result call=" << call_ << " channel=" << channel.value
                           << " status=" << (reply ? 200 : reply.error().status.value_or(0))
                           << " current=" << (generation == generation_ && intent == join_intent_);
                mutation_request_ = 0;
                if (phase_ == Phase::Ended)
                    return;
                if (generation != generation_ || intent != join_intent_ || server != server_ || channel != channel_) {
                    const bool same_proof = voice_proof == voice_proof_serial_;
                    const bool same_target = same_proof && generation == generation_ && server == server_ &&
                                             channel == channel_ && joining_app_ == app && joining_activity_ && reply &&
                                             *joining_activity_ == reply->activity_id;
                    if (reply && !same_target &&
                        (!same_proof || !retain_player || !launch_ || launch_->activity_id != reply->activity_id ||
                         server != server_ || channel != channel_))
                        leaving_ = LeaveTarget{server, channel, reply->activity_id};
                    drain_mutations();
                    return;
                }
                if (!reply) {
                    // Local voice readiness can precede server confirmation of the participant.
                    if (!launch_ && attempt_ < activity_config::kVoiceVerificationRetries &&
                        reply.error().status == 403 && reply.error().code == "voice_participation_required") {
                        phase_ = Phase::Reconnecting;
                        retry_join();
                        changed();
                        return;
                    }
                    if (reply.error().status == 409) {
                        stop(false);
                        phase_ = call_ ? Phase::Idle : Phase::Unavailable;
                        problem("activity_busy",
                                "This activity has changed. Open it again to join the current instance.");
                        changed();
                        return;
                    }
                    problem("join_failed", "Could not join the activity. Check the voice connection and try again.");
                    if (reply.error().status == 401 || reply.error().status == 403 || reply.error().status == 404) {
                        stop(false);
                        phase_ = call_ ? Phase::Idle : Phase::Unavailable;
                        changed();
                        return;
                    }
                    if (launch_ || phase_ == Phase::Reconnecting) {
                        phase_ = Phase::Reconnecting;
                        retry_join();
                    } else {
                        joining_app_.clear();
                        joining_activity_.reset();
                        phase_ = Phase::Idle;
                    }
                    changed();
                    return;
                }
                if (reply->app_id != app || reply->activity_id.empty() ||
                    reply->sdk_version != activity_config::kSdkVersion) {
                    leaving_ = LeaveTarget{server, channel, reply->activity_id};
                    joining_app_.clear();
                    joining_activity_.reset();
                    launch_.reset();
                    snapshot_.reset();
                    phase_ = Phase::Idle;
                    problem("unsupported_app", "The activity requires a supported application SDK.");
                    changed();
                    drain_mutations();
                    return;
                }
                if (!voice_ready()) {
                    leaving_ = LeaveTarget{server, channel, reply->activity_id};
                    phase_ = Phase::Reconnecting;
                    drain_mutations();
                    changed();
                    return;
                }
                if (retain_player && launch_ && launch_->activity_id == reply->activity_id &&
                    launch_->app_id == reply->app_id && launch_->origin == reply->origin) {
                    joining_app_.clear();
                    joining_activity_.reset();
                    changed();
                    drain_mutations();
                    return;
                }
                renewal_media_until_.reset();
                if (launch_ && (launch_->activity_id != reply->activity_id || launch_->app_id != reply->app_id ||
                                launch_->url != reply->url || launch_->origin != reply->origin)) {
                    ++generation_;
                    snapshot_.reset();
                }
                const bool reconnecting = launch_.has_value();
                launch_ = *reply;
                remember_joined_summary();
                joining_app_.clear();
                joining_activity_.reset();
                phase_ = reconnecting ? Phase::Reconnecting : Phase::Connecting;
                attempt_ = 0;
                command_count_ = 0;
                const auto accepted_generation = generation_;
                changed();
                if (accepted_generation == generation_ && intent == join_intent_ && launch_ && voice_ready())
                    request_token(api::Freshness::Fresh);
            },
            {.bearer_token = token});
    }

    void ActivityService::retry_join() {
        if (joining_app_.empty() || !call_ || phase_ == Phase::Ended)
            return;
        const auto generation = generation_;
        const auto intent = join_intent_;
        const auto serial = ++reconnect_serial_;
        const auto delay = api::backoff_delay(attempt_++);
        LOG_INFO() << "[activity] schedule join reconnect call=" << call_ << " delay_ms=" << delay.count();
        ports_.wake(ports_.now() + delay, [this, alive = std::weak_ptr(alive_), generation, intent, serial] {
            if (!alive.expired() && generation == generation_ && intent == join_intent_ &&
                serial == reconnect_serial_ && phase_ == Phase::Reconnecting)
                drain_mutations();
        });
    }

    void ActivityService::stop(bool notify_server) {
        ++generation_;
        ++connection_;
        ++token_request_;
        ++reconnect_serial_;
        ++renewal_serial_;
        ++join_intent_;
        socket_.close();
        fail_pending("closed", "The activity was left.");
        const auto previous = std::exchange(launch_, std::nullopt);
        joined_summary_.reset();
        snapshot_.reset();
        renewal_media_until_.reset();
        joining_app_.clear();
        joining_activity_.reset();
        if (notify_server && previous) {
            leaving_ = LeaveTarget{server_, channel_, previous->activity_id};
            drain_mutations();
        }
    }

    void ActivityService::leave() {
        if (phase_ == Phase::Ended)
            return;
        stop(true);
        phase_ = call_ ? Phase::Idle : Phase::Unavailable;
        changed();
    }

    void ActivityService::end() {
        if (phase_ == Phase::Ended)
            return;
        const auto alive = std::weak_ptr(alive_);
        phase_ = Phase::Ended;
        stop(false);
        leaving_.reset();
        call_ = 0;
        apps_.clear();
        availability_.clear();
        phase_ = Phase::Ended;
        changed();
        if (!alive.expired() && listener_.availability)
            listener_.availability();
    }

    void ActivityService::request_token(api::Freshness freshness) {
        if (!launch_ || !call_ || phase_ == Phase::Ended || !voice_ready())
            return;
        const auto generation = generation_;
        const auto request = ++token_request_;
        ports_.token(freshness, [this, alive = std::weak_ptr(alive_), generation, request](auto token) {
            if (!alive.expired())
                open(generation, request, token);
        });
    }

    void
    ActivityService::open(std::uint64_t generation, std::uint64_t request, const std::optional<std::string>& token) {
        if (generation != generation_ || request != token_request_ || !launch_ || !call_ || !voice_ready())
            return;
        if (!token) {
            reconnect();
            return;
        }
        const auto connection = ++connection_;
        socket_.close();
        if (phase_ != Phase::Reconnecting)
            phase_ = Phase::Connecting;
        const auto current = [this, alive = std::weak_ptr(alive_), generation, connection] {
            return !alive.expired() && generation == generation_ && connection == connection_ && launch_ && call_ &&
                   voice_ready();
        };
        socket_.open(socket_url(api_url_, launch_->activity_id),
                     *token,
                     {.on_open = [] {},
                      .on_message =
                          [this, current, connection](const std::string& text) {
                              if (current())
                                  receive(connection, text);
                          },
                      .on_closed =
                          [this, current, connection](gateway::Closed close) {
                              if (current())
                                  closed(connection, close);
                          }});
        renew_at(*token);
        ports_.wake(ports_.now() + activity_config::kSnapshotTimeout,
                    [this, alive = std::weak_ptr(alive_), generation, connection] {
                        if (!alive.expired() && generation == generation_ && connection == connection_ &&
                            phase_ != Phase::Ready && launch_)
                            reconnect();
                    });
        changed();
    }

    void ActivityService::receive(std::uint64_t connection, const std::string& text) {
        if (connection != connection_ || !launch_ || !call_)
            return;
        if (!bounded_object(text, activity_config::kFrameBytes)) {
            problem("invalid_frame", "The activity server sent an invalid message.");
            reconnect();
            return;
        }
        const auto frame = api::parse<handlers::ActivityServerFrame>(text);
        if (!frame) {
            problem("invalid_frame", "The activity server sent an invalid message.");
            reconnect();
            return;
        }
        std::visit(
            [this](const auto& value) {
                using T = std::remove_cvref_t<decltype(value)>;
                if constexpr (std::is_same_v<T, handlers::ActivitySnapshotFrame>)
                    snapshot_received(value);
                else if constexpr (std::is_same_v<T, handlers::ActivityAckFrame>)
                    ack_received(value);
                else if constexpr (std::is_same_v<T, handlers::ActivityErrorFrame>)
                    error_received(value);
            },
            *frame);
    }

    void ActivityService::snapshot_received(const handlers::ActivitySnapshotFrame& frame) {
        if (!launch_ || frame.activity_id != launch_->activity_id || frame.app_id != launch_->app_id ||
            frame.revision < 1 || (snapshot_ && frame.revision < snapshot_->revision) ||
            !bounded_object(api::write(frame.state), activity_config::kFrameBytes))
            return;
        snapshot_ = frame;
        renewal_media_until_.reset();
        phase_ = Phase::Ready;
        attempt_ = 0;
        ++reconnect_serial_;
        if (listener_.snapshot)
            listener_.snapshot(frame);
        changed();
    }

    void ActivityService::ack_received(const handlers::ActivityAckFrame& frame) {
        if (phase_ != Phase::Ready || pending_.erase(frame.request_id) == 0)
            return;
        if (listener_.ack)
            listener_.ack(frame);
    }

    void ActivityService::error_received(const handlers::ActivityErrorFrame& frame) {
        if (frame.request_id && pending_.erase(*frame.request_id) == 0)
            return;
        if (listener_.error)
            listener_.error(frame);
    }

    void ActivityService::closed(std::uint64_t connection, gateway::Closed close) {
        if (connection != connection_ || !launch_)
            return;
        if (close.code == 4003 || close.code == 4004 || close.http_status == 403 || close.http_status == 404) {
            const bool denied = close.code == 4003 || close.http_status == 403;
            stop(false);
            phase_ = call_ ? Phase::Idle : Phase::Unavailable;
            problem(denied ? "access_revoked" : "activity_closed",
                    denied ? "You can no longer use this activity." : "This activity has closed.");
            changed();
            return;
        }
        if (close.code == 4001 || close.http_status == 401) {
            ++connection_;
            socket_.close();
            fail_pending("disconnected", "The activity is reconnecting. The command was not replayed.");
            phase_ = Phase::Reconnecting;
            changed();
            request_token(api::Freshness::Renewed);
            return;
        }
        reconnect();
    }

    void ActivityService::reconnect() {
        if (!launch_ || !call_)
            return;
        if (!voice_ready()) {
            suspend();
            return;
        }
        ++connection_;
        ++token_request_;
        ++renewal_serial_;
        socket_.close();
        fail_pending("disconnected", "The activity is reconnecting. The command was not replayed.");
        phase_ = Phase::Reconnecting;
        const auto delay = api::backoff_delay(attempt_++);
        const auto serial = ++reconnect_serial_;
        const auto generation = generation_;
        ports_.wake(ports_.now() + delay, [this, alive = std::weak_ptr(alive_), generation, serial] {
            if (!alive.expired() && generation == generation_ && serial == reconnect_serial_ && launch_)
                request_token(api::Freshness::Fresh);
        });
        changed();
    }

    void ActivityService::renew_at(const std::string& token) {
        const auto serial = ++renewal_serial_;
        const auto expiry = api::token_expiry(token);
        if (!expiry)
            return;
        const auto generation = generation_;
        const auto now = ports_.now();
        const auto expires = now + std::chrono::duration_cast<Clock::duration>(*expiry - ports_.wall_now());
        const auto at = std::max(expires - client_config::kGatewayRenewBefore, now);
        ports_.wake(at, [this, alive = std::weak_ptr(alive_), generation, serial, expires] {
            if (alive.expired() || generation != generation_ || serial != renewal_serial_ || !launch_)
                return;
            if (phase_ == Phase::Ready && ports_.now() < expires) {
                // The accepted socket can authorize existing playback until its token expires.
                renewal_media_until_ = expires;
                ports_.wake(expires, [this, alive, generation, expires] {
                    if (!alive.expired() && generation == generation_ && renewal_media_until_ == expires) {
                        renewal_media_until_.reset();
                        changed();
                    }
                });
            }
            reconnect();
        });
    }

    std::expected<void, std::string>
    ActivityService::send_command(std::uint64_t generation, std::string request_id, const rfl::Generic& payload) {
        if (generation != generation_ || phase_ != Phase::Ready || !launch_ || !call_ || !voice_ready())
            return std::unexpected("not_ready");
        if (!valid_request_id(request_id) || pending_.contains(request_id))
            return std::unexpected("invalid_request_id");
        const auto frame =
            api::write(handlers::ActivityCommandFrame{.type = handlers::ActivityCommandFrameType::AppMessage,
                                                      .request_id = request_id,
                                                      .payload = payload});
        if (!bounded_object(frame, activity_config::kCommandBytes))
            return std::unexpected("message_too_large");
        if (pending_.size() >= activity_config::kPendingCommands)
            return std::unexpected("too_many_commands");
        const auto now = ports_.now();
        if (now - command_window_ >= std::chrono::seconds(1) || command_count_ == 0) {
            command_window_ = now;
            command_count_ = 0;
        }
        if (command_count_ >= activity_config::kCommandsPerSecond)
            return std::unexpected("rate_limited");
        ++command_count_;
        const auto deadline = now + activity_config::kCommandTimeout;
        pending_.emplace(request_id, deadline);
        socket_.send(frame);
        ports_.wake(deadline, [this, alive = std::weak_ptr(alive_), generation, request_id, deadline] {
            if (!alive.expired())
                command_timeout(generation, request_id, deadline);
        });
        return {};
    }

    void ActivityService::command_timeout(std::uint64_t generation, std::string request, Clock::time_point deadline) {
        const auto found = pending_.find(request);
        if (generation != generation_ || found == pending_.end() || found->second != deadline)
            return;
        pending_.erase(found);
        problem("command_timeout", "The server did not acknowledge this command.", std::move(request));
    }

    void ActivityService::problem(std::string_view code, std::string_view message, std::optional<std::string> request) {
        if (listener_.error)
            listener_.error(
                {.request_id = std::move(request), .code = std::string(code), .message = std::string(message)});
    }

    void ActivityService::fail_pending(std::string_view code, std::string_view message) {
        const auto pending = std::exchange(pending_, {});
        for (const auto& [request, deadline] : pending) {
            (void) deadline;
            problem(code, message, request);
        }
    }

    void ActivityService::suspend() {
        if ((!launch_ && joining_app_.empty()) || !call_ || phase_ == Phase::Ended)
            return;
        ++voice_proof_serial_;
        if (!launch_) {
            stop(false);
            phase_ = Phase::Idle;
            changed();
            return;
        }
        ++connection_;
        ++token_request_;
        ++reconnect_serial_;
        ++renewal_serial_;
        ++join_intent_;
        renewal_media_until_.reset();
        socket_.close();
        fail_pending("voice_reconnecting", "The voice channel is reconnecting. The command was not replayed.");
        phase_ = Phase::Reconnecting;
        changed();
    }

    void ActivityService::refresh() {
        if ((!launch_ && joining_app_.empty()) || !call_ || phase_ == Phase::Ended || !voice_ready())
            return;
        ++voice_proof_serial_;
        if (launch_) {
            joining_app_ = launch_->app_id;
            joining_activity_ = launch_->activity_id;
        }
        ++connection_;
        ++token_request_;
        ++reconnect_serial_;
        ++renewal_serial_;
        ++join_intent_;
        renewal_media_until_.reset();
        socket_.close();
        fail_pending("disconnected", "The activity is reconnecting. The command was not replayed.");
        phase_ = Phase::Reconnecting;
        changed();
        drain_mutations();
    }

    void ActivityService::cancel_commands(std::string_view code, std::string_view message) {
        fail_pending(code, message);
    }

    void ActivityService::replace_availability(const std::vector<handlers::ActivityUpdateFrame>& entries) {
        if (phase_ == Phase::Ended)
            return;
        ++availability_revision_;
        availability_.clear();
        for (const auto& entry : entries) {
            auto summaries = entry.activities.value_or(entry.activity ? std::vector{*entry.activity}
                                                                      : std::vector<handlers::ActivitySummary>{});
            if (!summaries.empty())
                availability_.insert_or_assign({entry.server_id, entry.channel_id}, std::move(summaries));
        }
        remember_joined_summary();
        if (listener_.availability)
            listener_.availability();
    }

    std::vector<ActivityService::Popup>
    ActivityService::update_availability(const handlers::ActivityUpdateFrame& entry) {
        if (phase_ == Phase::Ended)
            return {};
        if (entry.server_id == server_ && entry.channel_id == channel_)
            ++availability_revision_;
        const auto key = std::pair(entry.server_id, entry.channel_id);
        auto summaries = entry.activities.value_or(entry.activity ? std::vector{*entry.activity}
                                                                  : std::vector<handlers::ActivitySummary>{});
        std::vector<Popup> popups;
        for (const auto& summary : summaries) {
            if (!summary.preview || !summary.preview->popups)
                continue;
            const auto* previous = availability(entry.server_id, entry.channel_id, summary.app_id);
            std::int64_t last = 0;
            if (previous && previous->activity_id == summary.activity_id && previous->preview &&
                previous->preview->popups)
                for (const auto& p : *previous->preview->popups) last = std::max(last, p.sequence);
            const auto now =
                std::chrono::duration_cast<std::chrono::milliseconds>(ports_.wall_now().time_since_epoch()).count();
            for (const auto& p : *summary.preview->popups) {
                if (p.sequence <= last || p.created_ms <= now - 5000 || p.created_ms > now + 5000 ||
                    std::ranges::find(summary.participant_user_ids, p.user_id) == summary.participant_user_ids.end())
                    continue;
                popups.push_back({summary.activity_id,
                                  p.user_id,
                                  p.marks,
                                  static_cast<int>(5000 - std::max<std::int64_t>(0, now - p.created_ms))});
            }
        }
        if (summaries.empty())
            availability_.erase(key);
        else
            availability_.insert_or_assign(key, std::move(summaries));
        remember_joined_summary();
        if (listener_.availability)
            listener_.availability();
        return popups;
    }

    const handlers::ActivitySummary*
    ActivityService::availability(handlers::ServerId server, handlers::ChannelId channel, std::string_view app) const {
        const auto found = availability_.find({server, channel});
        if (found == availability_.end() || found->second.empty())
            return nullptr;
        if (app.empty())
            return &found->second.front();
        const auto summary = std::ranges::find(found->second, app, &handlers::ActivitySummary::app_id);
        return summary == found->second.end() ? nullptr : &*summary;
    }

    const std::map<std::pair<handlers::ServerId, handlers::ChannelId>, std::vector<handlers::ActivitySummary>>&
    ActivityService::availability() const {
        return availability_;
    }

    void ActivityService::remember_joined_summary() {
        if (!launch_) {
            joined_summary_.reset();
            return;
        }
        if (joined_summary_ && joined_summary_->activity_id != launch_->activity_id)
            joined_summary_.reset();
        const auto* summary = availability(server_, channel_, launch_->app_id);
        // Discovery has no revision. A delayed projection must not revoke accepted membership or its media.
        if (summary && summary->activity_id == launch_->activity_id)
            joined_summary_ = *summary;
    }

    const handlers::ActivitySummary* ActivityService::joined_summary() const {
        return launch_ && joined_summary_ && joined_summary_->activity_id == launch_->activity_id ? &*joined_summary_
                                                                                                  : nullptr;
    }

    ActivityService::Phase ActivityService::phase() const { return phase_; }
    bool ActivityService::media_authorized() const {
        return launch_ && voice_ready() &&
               (phase_ == Phase::Ready ||
                (phase_ == Phase::Reconnecting && renewal_media_until_ && ports_.now() < *renewal_media_until_));
    }
    ActivityService::Participation ActivityService::participation() const { return participation_; }
    std::uint64_t ActivityService::generation() const { return generation_; }
    std::uint64_t ActivityService::call() const { return call_; }
    handlers::ServerId ActivityService::server() const { return server_; }
    handlers::ChannelId ActivityService::channel() const { return channel_; }
    const std::vector<handlers::ActivityApp>& ActivityService::apps() const { return apps_; }
    const std::optional<handlers::ActivityLaunch>& ActivityService::launch() const { return launch_; }
    const std::optional<handlers::ActivitySnapshotFrame>& ActivityService::snapshot() const { return snapshot_; }

} // namespace driscord::activities
