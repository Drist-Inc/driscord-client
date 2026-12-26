#include "api/spaces/editor/room_save.hpp"
#include "api/spaces/session/service.hpp"
#include "api/spaces/session/wire_changes.hpp"
#include <algorithm>
#include <random>
#include <utility>

namespace driscord::spaces {
    namespace {
        std::string edit_request_id() {
            std::random_device random;
            constexpr char hex[] = "0123456789abcdef";
            std::string result;
            result.reserve(32);
            for (int i = 0; i < 16; ++i) {
                const auto byte = random() & 255;
                result.push_back(hex[byte >> 4]);
                result.push_back(hex[byte & 15]);
            }
            return result;
        }
    } // namespace

    void Service::rotate_draft(SceneDocument document,
                               int object,
                               std::function<void(std::expected<SceneDocument, std::string>)> done) {
        if ((phase_ != Phase::Ready && !editing_during_save()) || conflict() || !document_ || !document.catalog ||
            resources_busy()) {
            done(std::unexpected("Wait for the Space resources before rotating."));
            return;
        }
        const auto generation = generation_, request = ++rotation_request_;
        const auto revision = revision_;
        const auto catalog = document.catalog;
        rest_.servers_channels_space_preview(
            {.server_id = server_,
             .channel_id = channel_,
             .body = {.revision = revision,
                      .catalog = catalog->version,
                      .request_id = edit_request_id(),
                      .operations =
                          {handlers::SpaceEditOperation{.kind = handlers::SpaceEditOperationKind::Changes,
                                                        .changes = encode_changes(difference(*document_, document))},
                           handlers::SpaceEditOperation{.kind = handlers::SpaceEditOperationKind::RotateObject,
                                                        .object_id = object}}}},
            [this, alive = std::weak_ptr(alive_), generation, request, revision, catalog, done = std::move(done)](
                const api::Answer<handlers::ServersChannelsSpacePreview>& reply) {
                if (alive.expired() || generation != generation_ || request != rotation_request_ ||
                    phase_ == Phase::Ended)
                    return;
                if (!reply) {
                    if (reply.error().code == "space_wall_intersection") {
                        done(std::unexpected(std::string(error_text(Error::WallIntersection))));
                        return;
                    }
                    done(std::unexpected(reply.error().status == 409
                                             ? "The Space, catalog or occupied cells changed. Try rotating again."
                                             : "Could not rotate this object. The draft has been kept."));
                    return;
                }
                if (!document_ || revision_ != revision || reply->revision != revision ||
                    reply->catalog != catalog->version || !document_->catalog ||
                    document_->catalog->version != catalog->version) {
                    done(std::unexpected("The Space resources changed. Try rotating again."));
                    return;
                }
                done(apply_wire_changes(*document_, reply->changes));
            });
    }

    bool Service::conflict() const { return layout_state_ == LayoutState::Conflict; }

    void Service::stroke_finished() {
        if (continuation_ && continuation_->stroking) {
            continuation_->stroking = false;
            continue_save();
        }
    }

    bool Service::editing_during_save() const {
        return continuation_ && !continuation_->room && phase_ == Phase::Saving;
    }

    void Service::publish_layout(const SceneDocument* base, LayoutChange change) {
        auto submitted = std::move(submitted_);
        submitted_.reset();
        if (change == LayoutChange::Saved && submitted)
            base = &*submitted;
        if (change != LayoutChange::Reloaded && base && listener_.reconcile) {
            const auto alive = std::weak_ptr(alive_);
            const auto generation = generation_, request = save_request_;
            int room = continuation_ ? continuation_->room.value_or(0) : 0;
            const auto state = listener_.reconcile(*base, *document_, room);
            if (alive.expired() || generation != generation_ || request != save_request_)
                return;
            if (state == DraftState::Conflict) {
                // Keep the draft and its original base isolated until explicit reload.
                continuation_.reset();
                layout_state_ = LayoutState::Conflict;
                problem(conflict_message);
                return;
            }
            if ((state == DraftState::Dirty || state == DraftState::Stroking) && continuation_) {
                continuation_->stroking = state == DraftState::Stroking;
                if (continuation_->room)
                    continuation_->room = room;
                if (change == LayoutChange::Saved) {
                    if (continuation_->room)
                        continuation_.reset();
                    else
                        continuation_->retry = false;
                }
                return;
            }
            continuation_.reset();
            if (state != DraftState::Inactive)
                return;
        }
        continuation_.reset();
        if (listener_.layout)
            listener_.layout(*document_, change);
    }

    void Service::continue_save() {
        if (!continuation_ || continuation_->stroking || phase_ != Phase::Ready || resources_busy() || pending_load_ ||
            revision_ < wanted_revision_ || !listener_.draft)
            return;
        const auto intent = *std::exchange(continuation_, std::nullopt);
        const auto alive = std::weak_ptr(alive_);
        const auto generation = generation_, request = save_request_;
        auto draft = listener_.draft();
        if (!alive.expired() && generation == generation_ && request == save_request_ && draft)
            submit(std::move(*draft), intent);
    }

    void Service::save_changes(SceneDocument draft, SaveIntent intent) {
        auto changes = encode_changes(difference(*document_, draft));
        const auto catalog = draft.catalog->version;
        if (listener_.reconcile && listener_.draft) {
            continuation_ = intent;
            submitted_ = std::move(draft);
        }
        const auto generation = generation_, request = ++save_request_;
        const auto revision = revision_;
        const auto alive = std::weak_ptr(alive_);
        error_.clear();
        phase_ = Phase::Saving;
        changed();
        if (alive.expired() || generation != generation_ || phase_ != Phase::Saving)
            return;
        rest_.servers_channels_space_commands(
            {.server_id = server_,
             .channel_id = channel_,
             .body = {.revision = revision,
                      .catalog = catalog,
                      .request_id = edit_request_id(),
                      .operations = {handlers::SpaceEditOperation{.kind = handlers::SpaceEditOperationKind::Changes,
                                                                  .changes = std::move(changes)}}}},
            [this, alive = std::weak_ptr(alive_), generation, request, revision](
                const api::Answer<handlers::ServersChannelsSpaceCommands>& reply) {
                if (alive.expired() || generation != generation_ || request != save_request_ || phase_ != Phase::Saving)
                    return;
                phase_ = Phase::Ready;
                if (!reply) {
                    if (reply.error().status == 409 && continuation_ && !continuation_->retry && !reload_requested_) {
                        submitted_.reset();
                        layout_state_ = LayoutState::Current;
                        continuation_->retry = true;
                        load();
                        return;
                    }
                    hold_failed_save();
                    if (reply.error().code == "space_wall_intersection")
                        problem(std::string(error_text(Error::WallIntersection)));
                    else
                        problem(reply.error().status == 409 ? conflict_message : "Could not save this Space.");
                } else if (reply->base_revision != revision || reply->revision < revision ||
                           reply->catalog != document_->catalog->version) {
                    hold_failed_save();
                    problem("The server returned an invalid Space layout.");
                } else {
                    auto updated = apply_wire_changes(*document_, reply->changes);
                    if (!updated) {
                        hold_failed_save();
                        problem(updated.error());
                    } else if (updated->style != document_->style) {
                        layout_state_ = LayoutState::Current;
                        wanted_revision_ = std::max(wanted_revision_, reply->revision);
                        resource_change_ = LayoutChange::Saved;
                        pending_load_ = false;
                        load_resources(false);
                        return;
                    } else {
                        layout_state_ = LayoutState::Current;
                        revision_ = reply->revision;
                        document_ = std::move(*updated);
                        set_navigation(reply->navigation);
                        movement_scene_.reset();
                        navigator_.invalidate_route();
                        for (const auto& occupant : occupants_)
                            if (occupant.user_id == self_)
                                document_->avatar = occupant.cell;
                        publish_layout(nullptr, LayoutChange::Saved);
                    }
                }
                if (alive.expired() || generation != generation_ || request != save_request_ || phase_ != Phase::Ready)
                    return;
                changed();
                if (alive.expired() || generation != generation_ || request != save_request_ || phase_ != Phase::Ready)
                    return;
                if (!conflict() && (pending_load_ || wanted_revision_ > revision_))
                    load();
                else
                    continue_save();
                if (!alive.expired() && generation == generation_ && request == save_request_)
                    drain();
            });
    }

    void Service::save(SceneDocument document, std::optional<int> room) {
        if (!continuation_)
            submit(std::move(document), {.room = room});
    }

    void Service::submit(SceneDocument document, SaveIntent intent) {
        if (phase_ != Phase::Ready || !document_)
            return;
        if (conflict()) {
            problem(conflict_message);
            return;
        }
        if (intent.room) {
            auto scoped = prepare_room_save(*document_, document, *intent.room);
            if (!scoped)
                return;
            document = std::move(*scoped);
        }
        auto checked = Scene::from_document(*document_);
        if (!checked || !checked->restore_document(std::move(document))) {
            problem("The edited Space is invalid; it was not saved.");
            return;
        }
        document = checked->document();
        if (!document.catalog || !document_->catalog || document.catalog->version != document_->catalog->version) {
            problem("Wait for the current Space resources before saving.", Problem::Resources);
            return;
        }
        save_changes(std::move(document), intent);
    }
} // namespace driscord::spaces
