#include "api/spaces/session/service.hpp"
#include <algorithm>
#include <limits>
#include <set>
#include <utility>

namespace driscord::spaces {
    void Service::occupancy(const handlers::SpaceOccupancy& snapshot, std::optional<MoveStep> accepted) {
        if (snapshot.occupancy_revision < 0 || snapshot.occupancy_revision < occupancy_revision_)
            return;
        std::set<handlers::UserId> users;
        for (const auto& item : snapshot.occupants)
            if (item.user_id.value <= 0 || !users.insert(item.user_id).second || item.cell.size() != 2 ||
                item.cell[0] < -1024 || item.cell[0] > kMaxEdge || item.cell[1] < -1024 || item.cell[1] > kMaxEdge ||
                item.floor.value_or(0) < -kMaxFloor || item.floor.value_or(0) > kMaxFloor || item.room_id < 0 ||
                item.room_id >= std::numeric_limits<int>::max())
                return;
        std::optional<Motion> movement;
        if (snapshot.motion && snapshot.occupancy_revision > occupancy_revision_ &&
            snapshot.motion->layout_revision == revision_) {
            const auto& m = *snapshot.motion;
            if (m.from.size() == 2 && m.to.size() == 2) {
                const Cell from{static_cast<int>(m.from[0]),
                                static_cast<int>(m.from[1]),
                                static_cast<int>(m.from_floor)};
                const Cell to{static_cast<int>(m.to[0]), static_cast<int>(m.to[1]), static_cast<int>(m.to_floor)};
                const auto previous = std::ranges::find(occupants_, m.user_id, &Occupant::user_id);
                const auto current =
                    std::ranges::find(snapshot.occupants, m.user_id, &handlers::SpaceOccupant::user_id);
                std::optional<MoveKind> kind;
                switch (m.kind) {
                    case handlers::SpaceMoveKind::Teleport:
                        kind = MoveKind::Teleport;
                        break;
                    case handlers::SpaceMoveKind::Jump:
                        kind = MoveKind::Jump;
                        break;
                    case handlers::SpaceMoveKind::Walk:
                        kind = MoveKind::Walk;
                        break;
                    case handlers::SpaceMoveKind::Unknown:
                        break;
                }
                const bool confirmed =
                    accepted && kind && m.user_id == self_ && to == accepted->cell && *kind == accepted->kind;
                if ((confirmed || snapshot.occupancy_revision == occupancy_revision_ + 1) && kind &&
                    previous != occupants_.end() && previous->cell == from && current != snapshot.occupants.end() &&
                    current->cell == m.to && current->floor.value_or(0) == m.to_floor && from != to)
                    movement = Motion{m.user_id.value, from, to, *kind, m.layout_revision};
            }
        }
        occupancy_revision_ = snapshot.occupancy_revision;
        occupants_.clear();
        for (const auto& item : snapshot.occupants) {
            occupants_.push_back({item.user_id,
                                  {static_cast<int>(item.cell[0]),
                                   static_cast<int>(item.cell[1]),
                                   static_cast<int>(item.floor.value_or(0))},
                                  static_cast<int>(item.room_id),
                                  item.voice.value_or(handlers::VoiceMode::Active)});
            if (document_ && item.user_id == self_)
                document_->avatar = occupants_.back().cell;
        }
        if ((phase_ == Phase::Ready || phase_ == Phase::Saving) && !users.contains(self_)) {
            snapshot_ = Snapshot::Restore;
            pending_move_.reset();
            navigator_.cancel();
        }
        if (movement && listener_.movement)
            listener_.movement(*movement);
    }

    void Service::apply_occupancy(const handlers::SpaceOccupancy& snapshot) {
        const auto alive = std::weak_ptr(alive_);
        const auto generation = generation_;
        occupancy(snapshot);
        if (alive.expired() || generation != generation_)
            return;
        changed();
        if (!alive.expired() && generation == generation_ && snapshot_ == Snapshot::Restore)
            drain();
    }

    void Service::recover_occupancy() {
        if (recovering_occupancy_ || phase_ == Phase::Closed || phase_ == Phase::Ended)
            return;
        recovering_occupancy_ = true;
        const auto generation = generation_;
        rest_.servers_channels_space_occupancy_get(
            {.server_id = server_, .channel_id = channel_},
            [this, alive = std::weak_ptr(alive_), generation](
                const api::Answer<handlers::ServersChannelsSpaceOccupancyGet>& reply) {
                if (alive.expired() || generation != generation_ || phase_ == Phase::Ended)
                    return;
                recovering_occupancy_ = false;
                if (reply)
                    apply_occupancy(*reply);
            });
    }
    void Service::update(const handlers::SpaceOccupancyFrame& frame) {
        if (phase_ == Phase::Ended || frame.server_id != server_ || frame.channel_id != channel_ ||
            frame.occupancy_revision <= occupancy_revision_)
            return;
        if (!frame.base_revision) {
            apply_occupancy(
                {.motion = frame.motion, .occupancy_revision = frame.occupancy_revision, .occupants = frame.occupants});
            return;
        }
        if (*frame.base_revision != occupancy_revision_ || !frame.removed_user_ids) {
            recover_occupancy();
            return;
        }
        handlers::SpaceOccupancy snapshot{.motion = frame.motion, .occupancy_revision = frame.occupancy_revision};
        for (const auto& o : occupants_)
            snapshot.occupants.push_back({.user_id = o.user_id,
                                          .floor = o.cell.floor,
                                          .cell = {o.cell.x, o.cell.y},
                                          .room_id = o.room_id,
                                          .voice = o.voice});
        std::set<handlers::UserId> seen;
        for (auto id : *frame.removed_user_ids) {
            if (!seen.insert(id).second) {
                recover_occupancy();
                return;
            }
            std::erase_if(snapshot.occupants, [&](const auto& o) { return o.user_id == id; });
        }
        for (const auto& item : frame.occupants) {
            if (!seen.insert(item.user_id).second) {
                recover_occupancy();
                return;
            }
            auto old = std::ranges::find(snapshot.occupants, item.user_id, &handlers::SpaceOccupant::user_id);
            if (old == snapshot.occupants.end())
                snapshot.occupants.push_back(item);
            else
                *old = item;
        }
        if (snapshot.occupants.size() > 128) {
            recover_occupancy();
            return;
        }
        apply_occupancy(snapshot);
    }

    void Service::set_navigation(const std::vector<handlers::SpaceNavigationFloor>& masks) {
        navigation_.clear();
        if (!document_)
            return;
        std::set<int> levels;
        for (const auto& mask : masks) {
            const int floor = static_cast<int>(mask.level);
            auto bounds = FloorBounds{document_->origin, document_->width, document_->height};
            if (floor != 0) {
                const auto entry = std::ranges::find(document_->floors, floor, &FloorDocument::level);
                if (entry == document_->floors.end()) {
                    navigation_.clear();
                    return;
                }
                bounds = entry->bounds.value_or(bounds);
            }
            if (mask.level < -kMaxFloor || mask.level > kMaxFloor || !levels.insert(floor).second ||
                mask.origin.size() != 2 || mask.width != bounds.width || mask.height != bounds.height ||
                mask.origin[0] != bounds.origin.x || mask.origin[1] != bounds.origin.y) {
                navigation_.clear();
                return;
            }
            const int count = static_cast<int>(mask.width * mask.height);
            if (mask.free.size() != static_cast<std::size_t>(((count + 7) / 8) * 2)) {
                navigation_.clear();
                return;
            }
            NavigationFloor decoded{floor, bounds, std::vector<bool>(static_cast<std::size_t>(count)), {}};
            for (std::size_t i = 0; i < mask.free.size(); i += 2) {
                const auto nibble = [](char c) -> int {
                    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                };
                const int high = nibble(mask.free[i]), low = nibble(mask.free[i + 1]);
                if (high < 0 || low < 0) {
                    navigation_.clear();
                    return;
                }
                const int byte = high * 16 + low;
                for (int bit = 0; bit < 8; ++bit) {
                    const int index = static_cast<int>(i / 2) * 8 + bit;
                    if (index < count)
                        decoded.free[static_cast<std::size_t>(index)] = (byte & (1 << bit)) != 0;
                }
            }
            if (mask.connections.size() != static_cast<std::size_t>(count) * 2) {
                navigation_.clear();
                return;
            }
            for (std::size_t i = 0; i < mask.connections.size(); i += 2) {
                const auto digit = [](char c) {
                    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                };
                const int high = digit(mask.connections[i]), low = digit(mask.connections[i + 1]);
                if (high != 0 || low < 0) {
                    navigation_.clear();
                    return;
                }
                decoded.connections.push_back(static_cast<std::uint8_t>(low));
            }
            navigation_.push_back(std::move(decoded));
        }
    }
    void Service::move(Cell cell) {
        if ((phase_ != Phase::Ready && phase_ != Phase::Saving) || !document_)
            return;
        ++movement_goal_;
        movement_retries_ = 0;
        navigator_.start(cell);
        if (layout_state_ == LayoutState::Current)
            error_.clear();
        advance_movement();
        changed();
    }
    void Service::set_movement_mode(MovementMode mode) {
        if (navigator_.mode() == mode)
            return;
        ++movement_goal_;
        navigator_.set_mode(mode);
        pending_move_.reset();
        navigator_.cancel();
        changed();
    }
    void Service::stop_movement() {
        if (!navigator_.moving() && !pending_move_)
            return;
        ++movement_goal_;
        navigator_.cancel();
        pending_move_.reset();
        changed();
    }
    bool Service::moving() const { return navigator_.moving(); }
    std::optional<int> Service::self_room_id() const {
        const auto self = std::ranges::find(occupants_, self_, &Occupant::user_id);
        return self == occupants_.end() ? std::nullopt : std::optional{self->room_id};
    }

    void Service::advance_movement(MovementClock::time_point now) {
        if (retry_pending_ || snapshot_ == Snapshot::Restore || !navigator_.ready(now) || !document_ ||
            phase_ != Phase::Ready || mutation_request_ || pending_move_ || wanted_revision_ > revision_ ||
            pending_target_ || movement_reload_ || movement_snapshot_)
            return;
        if (!movement_scene_ || movement_revision_ != revision_ || movement_scene_->catalog() != document_->catalog) {
            auto scene = Scene::from_document(*document_);
            if (!scene) {
                navigator_.cancel();
                changed();
                return;
            }
            movement_scene_ = std::move(*scene);
            movement_revision_ = revision_;
            navigator_.invalidate_route();
        } else if (movement_scene_->avatar() != document_->avatar && !movement_scene_->teleport(document_->avatar)) {
            navigator_.cancel();
            changed();
            return;
        }
        std::vector<Cell> occupied;
        for (const auto& occupant : occupants_)
            if (occupant.user_id != self_)
                occupied.push_back(occupant.cell);
        auto step = navigator_.next(*movement_scene_, occupied, now, navigation_);
        if (!step) {
            if (step.error() == Error::Unreachable)
                problem(std::string(error_text(Error::Unreachable)));
            else
                problem(step.error() == Error::Occupied ? "That tile is blocked or occupied."
                                                        : "That destination is no longer available.");
            changed();
            return;
        }
        if (!*step) {
            if (!navigator_.moving())
                changed();
            return;
        }
        pending_move_ = (**step).cell;
        pending_kind_ = (**step).kind;
        drain();
    }
} // namespace driscord::spaces
