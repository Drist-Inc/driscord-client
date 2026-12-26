#include "api/spaces/session/service.hpp"
#include "api/retry.hpp"
#include "api/spaces/session/wire_changes.hpp"
#include "api/spaces/session/wire_document.hpp"
#include "utils/log.hpp"
#include <algorithm>
#include <set>
#include <utility>

namespace driscord::spaces {
    Service::Service(handlers::UserId self, handlers::RestApi rest, Listener listener, ResourceCache& cache)
        : self_(self)
        , rest_(rest)
        , resources_(rest_, cache, [this] { changed(); })
        , listener_(std::move(listener)) {}
    Service::~Service() = default;
    Service::Phase Service::phase() const { return phase_; }
    const std::string& Service::error() const { return error_; }
    handlers::ServerId Service::server() const { return server_; }
    handlers::ChannelId Service::channel() const { return channel_; }
    std::int64_t Service::revision() const { return revision_; }
    const std::optional<SceneDocument>& Service::document() const { return document_; }
    const std::vector<Occupant>& Service::occupants() const { return occupants_; }
    bool Service::resources_busy() const {
        return resources_.phase() == Resources::Phase::Manifest || resources_.phase() == Resources::Phase::Cache ||
               resources_.phase() == Resources::Phase::Downloading;
    }
    bool Service::resources_failed() const { return problem_ == Problem::Resources && !error_.empty(); }
    Resources::Phase Service::resource_phase() const { return resources_.phase(); }
    std::size_t Service::resource_completed() const { return resources_.completed(); }
    std::size_t Service::resource_total() const { return resources_.total(); }
    void Service::changed() {
        if (phase_ == Phase::Closed || phase_ == Phase::Ended || phase_ == Phase::Failed) {
            navigator_.cancel();
            movement_scene_.reset();
            pending_move_.reset();
        }
        if (listener_.changed)
            listener_.changed();
    }
    void Service::problem(std::string message, Problem kind) {
        problem_ = kind;
        error_ = message;
        if (listener_.failed)
            listener_.failed(message);
    }
    void Service::hold_failed_save() {
        // The editor still uses this canonical CAS base. A read authorized
        // before the failed save must not discard its draft afterward.
        submitted_.reset();
        continuation_.reset();
        layout_state_ = LayoutState::SaveFailed;
        pending_load_ = pending_load_ || resources_busy();
        resources_.cancel();
        ++load_request_;
        reload_requested_ = false;
        resource_change_ = LayoutChange::Refreshed;
    }

    void Service::enter(handlers::ServerId server, handlers::ChannelId channel) { open(server, channel); }
    void Service::open(handlers::ServerId server,
                       handlers::ChannelId channel,
                       std::optional<handlers::SpaceRoomTarget> target) {
        if (phase_ == Phase::Ended || server.value <= 0 || channel.value <= 0)
            return;
        movement_scene_.reset();
        if (server_ == server && channel_ == channel && phase_ != Phase::Failed) {
            pending_target_ = std::move(target);
            if (pending_target_) {
                ++movement_goal_;
                pending_move_.reset();
                navigator_.cancel();
            }
            drain();
            return;
        }
        pending_target_ = std::move(target);
        reenter_ = phase_ == Phase::Failed && entered_channel_.value > 0;
        ++generation_;
        recovering_occupancy_ = false;
        navigation_.clear();
        resources_.cancel();
        ++load_request_;
        ++save_request_;
        server_ = server;
        channel_ = channel;
        reset_scene_state();
        phase_ = Phase::Loading;
        changed();
        load();
        drain();
    }

    void Service::leave() {
        if (phase_ == Phase::Ended)
            return;
        ++generation_;
        resources_.cancel();
        ++load_request_;
        ++save_request_;
        pending_target_.reset();
        server_ = {};
        channel_ = {};
        reset_scene_state();
        phase_ = Phase::Closed;
        changed();
        drain();
    }

    void Service::reset_scene_state() {
        error_.clear();
        document_.reset();
        submitted_.reset();
        continuation_.reset();
        occupants_.clear();
        pending_move_.reset();
        navigator_.cancel();
        snapshot_ = Snapshot::None;
        retry_attempt_ = 0;
        retry_pending_ = false;
        pending_heartbeat_ = false;
        pending_load_ = false;
        reload_requested_ = false;
        resource_change_ = LayoutChange::Refreshed;
        layout_state_ = LayoutState::Current;
        revision_ = occupancy_revision_ = wanted_revision_ = 0;
        movement_reload_ = movement_snapshot_ = false;
        movement_retries_ = 0;
    }
    void Service::end() {
        if (phase_ == Phase::Ended)
            return;
        leave();
        phase_ = Phase::Ended;
        changed();
    }
    void Service::refresh() {
        if (phase_ == Phase::Closed || phase_ == Phase::Ended || channel_.value <= 0)
            return;
        // Automatic refresh must never take ownership from another visit.
        if (phase_ == Phase::Failed)
            return;
        if (snapshot_ == Snapshot::None && entered_server_ == server_ && entered_channel_ == channel_)
            snapshot_ = Snapshot::Refresh;
        load();
        drain();
    }

    void Service::reload() {
        if (phase_ == Phase::Closed || phase_ == Phase::Ended || channel_.value <= 0)
            return;
        if (phase_ == Phase::Failed) {
            open(server_, channel_);
            return;
        }
        if (snapshot_ == Snapshot::None && entered_server_ == server_ && entered_channel_ == channel_)
            snapshot_ = Snapshot::Refresh;
        load(true);
        drain();
    }

    void Service::load(bool reload) {
        if (channel_.value <= 0 || phase_ == Phase::Ended || phase_ == Phase::Failed)
            return;
        reload_requested_ = reload_requested_ || reload;
        if (phase_ == Phase::Saving) {
            pending_load_ = true;
            return;
        }
        pending_load_ = false;
        load_resources(reload);
    }

    void Service::load_resources(bool reload) {
        if (channel_.value <= 0 || phase_ == Phase::Ended || phase_ == Phase::Failed)
            return;
        reload_requested_ = reload_requested_ || reload;
        // An open editor also needs unplaced styles after a global style
        // change, a catalog refresh or a remote edit introducing new assets.
        if (document_ && document_->catalog && listener_.editing_canvas && listener_.editing_canvas()) {
            auto pack = document_->catalog->editor_pack(requested_pack_);
            if (!pack.empty()) {
                requested_pack_ = std::move(pack);
                request_resources(ResourceLoad::EditorLayout);
                return;
            }
        }
        request_resources(ResourceLoad::Layout);
    }
    void Service::download_catalog(std::string pack) {
        if (resources_busy() || phase_ != Phase::Ready || !document_ || layout_state_ != LayoutState::Current)
            return;
        error_.clear();
        requested_pack_ = std::move(pack);
        request_resources(ResourceLoad::Catalog);
    }
    void Service::request_resources(ResourceLoad kind) {
        const auto generation = generation_, request = ++load_request_;
        resources_.retain(document_ ? document_->catalog.get() : nullptr);
        resources_.load(
            server_,
            channel_,
            kind != ResourceLoad::Layout,
            [this, alive = std::weak_ptr(alive_), generation, request, kind](auto reply) {
                if (alive.expired() || generation != generation_ || request != load_request_ ||
                    phase_ == Phase::Ended || phase_ == Phase::Failed)
                    return;
                accept_resources(kind, std::move(reply));
            },
            requested_pack_);
    }
    void Service::accept_resources(ResourceLoad kind, std::expected<ResourceSnapshot, std::string> reply) {
        const auto generation = generation_, request = load_request_;
        const auto alive = std::weak_ptr(alive_);
        const auto current = [this, alive, generation, request] {
            return !alive.expired() && generation == generation_ && request == load_request_;
        };
        if (phase_ == Phase::Saving) {
            pending_load_ = true;
            return;
        }
        if (kind == ResourceLoad::EditorLayout && !reply) {
            // A pack may have been withdrawn or edit access revoked.
            request_resources(ResourceLoad::Layout);
            return;
        }
        const bool layout = kind != ResourceLoad::Catalog;
        const bool reload = layout && std::exchange(reload_requested_, false);
        if (layout_state_ != LayoutState::Current && !reload) {
            if (reply)
                wanted_revision_ = std::max(wanted_revision_, reply->revision);
            return;
        }
        const auto fail = [this, current](const std::string& error) {
            continuation_.reset();
            if (movement_reload_) {
                navigator_.cancel();
                movement_reload_ = movement_snapshot_ = false;
            }
            if (!document_)
                phase_ = Phase::Failed;
            problem(error, Problem::Resources);
            if (current())
                changed();
        };
        if (!reply) {
            fail(reply.error());
            return;
        }
        if (!layout && (!document_ || reply->revision != revision_ || reply->catalog->style != document_->style)) {
            load_resources(false);
            return;
        }
        if (reply->revision < revision_)
            return;
        if (reply->revision < wanted_revision_) {
            reload_requested_ = reload_requested_ || reload;
            load_resources(false);
            return;
        }
        const auto change = reload ? LayoutChange::Reloaded : resource_change_;
        const bool replace = layout && (!document_ || reply->revision > revision_ || reload ||
                                        change == LayoutChange::Saved || !document_->catalog);
        const bool same_catalog = document_ && document_->catalog &&
                                  document_->catalog->version == reply->catalog->version &&
                                  document_->catalog->style == reply->catalog->style;
        std::optional<SceneDocument> previous;
        if (replace || !same_catalog) {
            auto document = decode_document(replace ? reply->document : encode_document(*document_), reply->catalog);
            if (!document) {
                fail(document.error());
                return;
            }
            if (!replace)
                document->avatar = document_->avatar;
            if (replace)
                previous = std::move(document_);
            document_ = std::move(*document);
        } else {
            document_->catalog = reply->catalog;
        }
        if (layout) {
            resource_change_ = LayoutChange::Refreshed;
            revision_ = reply->revision;
            movement_reload_ = false;
        }
        set_navigation(reply->navigation);
        resources_.retain(document_->catalog.get());
        layout_state_ = LayoutState::Current;
        if (replace || !layout)
            error_.clear();
        for (const auto& occupant : occupants_)
            if (occupant.user_id == self_)
                document_->avatar = occupant.cell;
        if (replace)
            publish_layout(previous ? &*previous : nullptr, change);
        else if (continuation_ && continuation_->retry) {
            // HTTP 409 can also mean occupied cells or an outdated catalog.
            continuation_.reset();
            layout_state_ = LayoutState::SaveFailed;
            problem(conflict_message);
        } else if (listener_.resources)
            listener_.resources(document_->catalog);
        if (!current() || phase_ == Phase::Ended || phase_ == Phase::Failed)
            return;
        if (phase_ != Phase::Saving && entered_server_ == server_ && entered_channel_ == channel_ && !mutation_request_)
            phase_ = Phase::Ready;
        continue_save();
        if (!current())
            return;
        changed();
        if (current())
            drain();
    }

    void Service::invalidate(const handlers::SpaceUpdatedFrame& frame) {
        if (phase_ == Phase::Ended || frame.server_id != server_ || frame.channel_id != channel_ ||
            frame.revision <= revision_)
            return;
        wanted_revision_ = std::max(wanted_revision_, frame.revision);
        // The gateway can announce the current revision while the initial
        // manifest or its images are in flight. accept_resources checks
        // wanted_revision_ and refetches only if that snapshot is stale.
        if (phase_ == Phase::Saving || (phase_ == Phase::Loading && resources_busy()))
            return;
        if (conflict())
            return;
        if (layout_state_ == LayoutState::SaveFailed) {
            refresh();
            return;
        }
        if (phase_ == Phase::Ready && frame.patch && document_ && document_->catalog && !resources_busy()) {
            const auto& patch = *frame.patch;
            if (patch.base_revision == revision_ && patch.revision == frame.revision &&
                patch.catalog == document_->catalog->version) {
                auto updated = apply_wire_changes(*document_, patch.changes);
                if (updated && updated->style == document_->style) {
                    auto previous = std::move(*document_);
                    document_ = std::move(*updated);
                    revision_ = patch.revision;
                    set_navigation(patch.navigation);
                    movement_scene_.reset();
                    navigator_.invalidate_route();
                    const auto alive = std::weak_ptr(alive_);
                    const auto generation = generation_;
                    publish_layout(&previous, LayoutChange::Refreshed);
                    if (!alive.expired() && generation == generation_)
                        changed();
                    return;
                }
            }
        }
        refresh();
    }

    void Service::set_voice(handlers::VoiceMode voice) {
        if (voice == handlers::VoiceMode::Unknown || voice_ == voice)
            return;
        voice_ = voice;
        heartbeat();
    }
    void Service::heartbeat() {
        if (phase_ != Phase::Ready && phase_ != Phase::Saving)
            return;
        pending_heartbeat_ = true;
        drain();
    }

    void Service::drain() {
        if (mutation_request_)
            return;
        if (entered_channel_.value > 0 &&
            (entered_server_ != server_ || entered_channel_ != channel_ || phase_ == Phase::Ended || reenter_)) {
            request_leave();
            return;
        }
        if (phase_ == Phase::Ended || phase_ == Phase::Closed || phase_ == Phase::Failed || !document_)
            return;
        if (retry_pending_)
            return;
        if (snapshot_ == Snapshot::Restore)
            return request_occupancy_snapshot();
        if (entered_channel_.value == 0 || (pending_target_ && phase_ != Phase::Saving)) {
            request_entry();
            return;
        }
        if (phase_ != Phase::Ready && phase_ != Phase::Saving)
            return;
        if (pending_heartbeat_) {
            request_heartbeat();
            return;
        }
        if (phase_ != Phase::Ready)
            return;
        if (snapshot_ == Snapshot::Refresh) {
            request_occupancy_snapshot();
            return;
        }
        if (pending_move_) {
            request_move();
            return;
        }
        advance_movement();
    }

    void Service::request_leave() {
        const auto server = entered_server_;
        const auto channel = entered_channel_;
        const auto request = mutation_request_ = ++mutation_serial_;
        rest_.servers_channels_space_occupancy_delete(
            {.server_id = server, .channel_id = channel},
            [this, alive = std::weak_ptr(alive_), request](
                const api::Answer<handlers::ServersChannelsSpaceOccupancyDelete>& reply) {
                if (alive.expired() || mutation_request_ != request)
                    return;
                mutation_request_ = 0;
                if (!reply && reply.error().status != 401 && reply.error().status != 403 &&
                    reply.error().status != 404) {
                    if (phase_ != Phase::Ended && channel_.value > 0)
                        phase_ = Phase::Failed;
                    problem("Could not leave the previous Space. Try again.");
                    changed();
                    return;
                }
                entered_server_ = {};
                entered_channel_ = {};
                reenter_ = false;
                drain();
            });
    }

    void Service::request_entry() {
        const bool already_entered = entered_server_ == server_ && entered_channel_ == channel_;
        entered_server_ = server_;
        entered_channel_ = channel_;
        if (!already_entered)
            phase_ = Phase::Entering;
        const auto generation = generation_, request = mutation_request_ = ++mutation_serial_;
        const auto alive = std::weak_ptr(alive_);
        changed();
        if (alive.expired())
            return;
        if (generation != generation_ || (!already_entered && phase_ != Phase::Entering)) {
            mutation_request_ = 0;
            if (!already_entered) {
                entered_server_ = {};
                entered_channel_ = {};
            }
            drain();
            return;
        }
        auto target = std::exchange(pending_target_, std::nullopt);
        if (target && document_) {
            const auto room = std::ranges::find(document_->rooms, static_cast<int>(target->room_id), &Room::id);
            if (room != document_->rooms.end() && room->global)
                target.reset(); // Global voice selection does not override the saved/spawn position.
        }
        handlers::SpaceEnterRequest body{.target = std::move(target)};
        rest_.servers_channels_space_enter(
            {.server_id = server_, .channel_id = channel_, .body = std::move(body)},
            [this, alive, generation, request, already_entered](
                const api::Answer<handlers::ServersChannelsSpaceEnter>& reply) {
                if (alive.expired() || mutation_request_ != request)
                    return;
                mutation_request_ = 0;
                if (!reply) {
                    if (!already_entered) {
                        entered_server_ = {};
                        entered_channel_ = {};
                    }
                    if (generation == generation_ && phase_ != Phase::Ended) {
                        if (!already_entered)
                            phase_ = pending_target_ ? Phase::Loading : Phase::Failed;
                        problem(already_entered ? "Could not enter this room. Your position is unchanged."
                                                : "Could not enter this Space.",
                                Problem::Entry);
                        if (!alive.expired() && generation == generation_)
                            changed();
                    }
                } else if (generation == generation_ && phase_ != Phase::Ended) {
                    occupancy(*reply);
                    if (alive.expired() || generation != generation_)
                        return;
                    if (!self_room_id()) {
                        phase_ = Phase::Failed;
                        problem("The Space did not confirm your presence. Reopen it to try again.");
                    } else {
                        if (!already_entered)
                            phase_ = Phase::Ready;
                        if (problem_ == Problem::Entry)
                            error_.clear();
                        pending_heartbeat_ = voice_ != handlers::VoiceMode::Active;
                    }
                    if (!alive.expired() && generation == generation_)
                        changed();
                }
                if (!alive.expired())
                    drain();
            });
    }

    bool Service::retry_presence(const api::Failure& failure) {
        const auto status = failure.status.value_or(0);
        const bool refreshing = status == 401 && listener_.refresh_deferred && listener_.refresh_deferred();
        const bool transient = failure.fault == api::Fault::Offline || failure.fault == api::Fault::ServerFailed ||
                               api::unreadable(failure.fault) || (!status && failure.code == "client_busy") ||
                               status == 408 || status == 429;
        if (!listener_.retry_after || (!transient && !refreshing))
            return false;

        schedule_retry(status, failure.retry_after.value_or(0));
        return true;
    }

    void Service::schedule_retry(int status, int retry_after) {
        // A failed request does not establish that the server dropped the lease.
        const auto delay =
            std::max(api::backoff_delay(retry_attempt_++),
                     std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::seconds(retry_after)));
        LOG_WARNING() << "[spaces] presence retry status=" << status << " delay_ms=" << delay.count();
        retry_pending_ = true;
        listener_.retry_after(delay, [this, alive = std::weak_ptr(alive_), generation = generation_] {
            if (alive.expired() || generation != generation_)
                return;
            retry_pending_ = false;
            drain();
        });
    }

    void Service::presence_lost() {
        const auto alive = std::weak_ptr(alive_);
        const auto generation = generation_;
        phase_ = Phase::Failed;
        problem("Space presence expired. Reopen this Space to enter again.");
        if (!alive.expired() && generation == generation_)
            changed();
    }

    void Service::request_heartbeat() {
        pending_heartbeat_ = false;
        const auto generation = generation_, request = mutation_request_ = ++mutation_serial_;
        rest_.servers_channels_space_occupancy_heartbeat(
            {.server_id = server_, .channel_id = channel_, .body = handlers::SpaceHeartbeatRequest{.voice = voice_}},
            [this, alive = std::weak_ptr(alive_), generation, request](
                const api::Answer<handlers::ServersChannelsSpaceOccupancyHeartbeat>& reply) {
                if (alive.expired() || mutation_request_ != request)
                    return;
                mutation_request_ = 0;
                if (generation == generation_ && phase_ != Phase::Ended) {
                    if (reply)
                        retry_attempt_ = 0;
                    else if (reply.error().status == 404)
                        snapshot_ = Snapshot::Restore;
                    else {
                        pending_heartbeat_ = true;
                        if (!retry_presence(reply.error()))
                            return presence_lost();
                        return;
                    }
                }
                drain();
            });
    }

    void Service::request_occupancy_snapshot() {
        const auto generation = generation_, request = mutation_request_ = ++mutation_serial_;
        const auto alive = std::weak_ptr(alive_);
        auto received =
            [this, alive, generation, request](const api::Answer<handlers::ServersChannelsSpaceEnter>& reply) {
                if (alive.expired() || mutation_request_ != request)
                    return;
                mutation_request_ = 0;
                if (generation != generation_ || phase_ == Phase::Ended)
                    return drain();
                if (!reply) {
                    if (!retry_presence(reply.error()))
                        presence_lost();
                    return;
                }

                occupancy(*reply);
                if (alive.expired() || generation != generation_)
                    return;
                if (!self_room_id()) {
                    // A newer gateway removal can overtake a successful POST.
                    if (reply->occupancy_revision < occupancy_revision_ && listener_.retry_after)
                        return schedule_retry(200);
                    return presence_lost();
                }
                const auto recovered = std::exchange(snapshot_, Snapshot::None) == Snapshot::Restore;
                movement_snapshot_ = false;
                retry_attempt_ = 0;
                pending_heartbeat_ = pending_heartbeat_ || voice_ != handlers::VoiceMode::Active;
                changed();
                if (!alive.expired() && generation == generation_ && recovered && listener_.restored)
                    listener_.restored();
                if (!alive.expired())
                    drain();
            };
        rest_.servers_channels_space_enter(
            {.server_id = server_, .channel_id = channel_, .body = handlers::SpaceEnterRequest{.resume = true}},
            std::move(received));
    }

    void Service::request_move() {
        const auto cell = std::exchange(pending_move_, std::nullopt).value();
        const auto kind = pending_kind_;
        const auto goal = movement_goal_;
        const auto generation = generation_, request = mutation_request_ = ++mutation_serial_;
        rest_.servers_channels_space_move(
            {.server_id = server_,
             .channel_id = channel_,
             .body = {.movement = kind == MoveKind::Teleport
                                      ? std::nullopt
                                      : std::optional<handlers::SpaceMoveKind>{kind == MoveKind::Jump
                                                                                   ? handlers::SpaceMoveKind::Jump
                                                                                   : handlers::SpaceMoveKind::Walk},
                      .floor = cell.floor ? std::optional<std::int64_t>{cell.floor} : std::nullopt,
                      .cell = {cell.x, cell.y}}},
            [this, alive = std::weak_ptr(alive_), generation, request, kind, goal, cell](
                const api::Answer<handlers::ServersChannelsSpaceMove>& reply) {
                if (alive.expired() || mutation_request_ != request)
                    return;
                mutation_request_ = 0;
                if (generation == generation_ && phase_ != Phase::Ended) {
                    if (reply) {
                        occupancy(*reply, MoveStep{cell, kind});
                        if (alive.expired() || generation != generation_)
                            return;
                        navigator_.arrived(kind);
                        movement_retries_ = 0;
                    } else if (goal == movement_goal_) {
                        if (reply.error().status == 404) {
                            snapshot_ = Snapshot::Restore;
                            navigator_.cancel();
                        } else if (reply.error().status == 409 && navigator_.mode() == MovementMode::Pathfinding &&
                                   movement_retries_++ == 0) {
                            navigator_.invalidate_route();
                            movement_reload_ = movement_snapshot_ = true;
                            refresh();
                        } else {
                            navigator_.cancel();
                            problem("That destination is no longer available.");
                        }
                    }
                    if (!alive.expired() && generation == generation_)
                        changed();
                }
                if (!alive.expired())
                    drain();
            });
    }
} // namespace driscord::spaces
