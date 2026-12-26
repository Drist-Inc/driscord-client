#include "rooms.hpp"

#include "api/spaces/editor/editor.hpp"
#include "api/spaces/editor/layout.hpp"
#include "api/spaces/editor/objects.hpp"
#include "api/spaces/render/floor_layout.hpp"
#include "api/spaces/scene/scene.hpp"
#include "api/spaces/scene/video_router.hpp"
#include "api/spaces/scene/wall_rooms.hpp"
#include "api/spaces/session/resources.hpp"
#include "bridge.hpp"
#include "socket.hpp"
#include "space_render.hpp"

#include <emscripten.h>
#include <emscripten/val.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <sstream>
#include <utility>
#include <vector>

namespace driscord::web {
    namespace {
        using Clock = std::chrono::steady_clock;
        using emscripten::val;

        void wake_at(Clock::time_point at, std::function<void()> wake) {
            auto* callback = new std::function<void()>(std::move(wake));
            const auto delay = std::chrono::duration<double, std::milli>(at - Clock::now()).count();
            emscripten_async_call(
                [](void* data) {
                    std::unique_ptr<std::function<void()>> callback(static_cast<std::function<void()>*>(data));
                    (*callback)();
                },
                callback,
                delay > 0 ? static_cast<int>(delay) : 0);
        }

        std::optional<std::int64_t> integer(std::string_view text) {
            std::int64_t value = 0;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size())
                return {};
            return value;
        }

        std::vector<std::string_view> split(std::string_view text, char delimiter) {
            std::vector<std::string_view> parts;
            std::size_t start = 0;
            while (start <= text.size()) {
                const auto end = text.find(delimiter, start);
                parts.push_back(text.substr(start, end == std::string_view::npos ? text.size() - start : end - start));
                if (end == std::string_view::npos)
                    break;
                start = end + 1;
            }
            return parts;
        }

        std::optional<spaces::Cell> cell(std::string_view column, std::string_view row, std::string_view level) {
            const auto x = integer(column), y = integer(row), floor = integer(level);
            if (!x || !y || !floor || *x < -1024 || *x > spaces::kMaxEdge || *y < -1024 || *y > spaces::kMaxEdge ||
                *floor < -4 || *floor > 4)
                return {};
            return spaces::Cell{static_cast<int>(*x), static_cast<int>(*y), static_cast<int>(*floor)};
        }

        std::optional<spaces::Cell> cell(std::string_view text) {
            const auto parts = split(text, ',');
            if (parts.size() != 3)
                return {};
            return cell(parts[0], parts[1], parts[2]);
        }

        const char* phase_name(activities::ActivityService::Phase phase) {
            using Phase = activities::ActivityService::Phase;
            switch (phase) {
                case Phase::Unavailable:
                    return "unavailable";
                case Phase::Idle:
                    return "idle";
                case Phase::Listing:
                    return "listing";
                case Phase::Joining:
                    return "joining";
                case Phase::Connecting:
                    return "connecting";
                case Phase::Ready:
                    return "ready";
                case Phase::Reconnecting:
                    return "reconnecting";
                case Phase::Ended:
                    return "ended";
            }
            return "unavailable";
        }

        // SpaceCanvas::roomTileOverlays assigns a shared border to the frontmost
        // tile at that elevation. A tile's tint alone loses overlapping rooms.
        using TileKey = std::array<int, 3>;
        std::map<TileKey, val> room_edges(const spaces::Scene& scene, int orientation) {
            struct Border {
                TileKey tile;
                int depth = std::numeric_limits<int>::min();
                int side = 0;
                std::vector<int> rooms;
            };
            std::map<std::array<int, 6>, Border> borders;
            for (const auto& room : scene.rooms()) {
                if (room.global)
                    continue;
                for (const auto& [a, b] : spaces::room_grid(room.polygon).border) {
                    const bool horizontal = a.y == b.y;
                    const int x = std::min(a.x, b.x), y = std::min(a.y, b.y);
                    const int side = horizontal ? (a.x < b.x ? 0 : 2) : (a.y < b.y ? 1 : 3);
                    const spaces::Cell tile{x - (side == 1), y - (side == 2), room.floor};
                    auto& edge =
                        borders[{room.floor, scene.elevation(tile), x, y, std::max(a.x, b.x), std::max(a.y, b.y)}];
                    edge.rooms.push_back(room.id);
                    const int depth =
                        std::array{tile.x + tile.y, tile.x - tile.y, -tile.x - tile.y, tile.y - tile.x}[orientation];
                    if (depth > edge.depth) {
                        edge.tile = {room.floor, tile.x, tile.y};
                        edge.depth = depth;
                        edge.side = side;
                    }
                }
            }
            std::map<TileKey, val> result;
            for (auto& [key, edge] : borders) {
                std::ranges::sort(edge.rooms);
                edge.rooms.erase(std::unique(edge.rooms.begin(), edge.rooms.end()), edge.rooms.end());
                auto record = val::object();
                record.set("side", edge.side);
                record.set("roomIds", val::array(edge.rooms));
                auto it = result.find(edge.tile);
                if (it == result.end())
                    it = result.emplace(edge.tile, val::array()).first;
                it->second.call<void>("push", record);
            }
            return result;
        }

        const char* phase_name(spaces::Service::Phase phase) {
            using Phase = spaces::Service::Phase;
            switch (phase) {
                case Phase::Closed:
                    return "closed";
                case Phase::Loading:
                    return "loading";
                case Phase::Entering:
                    return "entering";
                case Phase::Ready:
                    return "ready";
                case Phase::Saving:
                    return "saving";
                case Phase::Failed:
                    return "failed";
                case Phase::Ended:
                    return "ended";
            }
            return "closed";
        }

        // clang-format off
        EM_JS(bool, russian_activity_ui, (), {
            return globalThis.document?.documentElement?.lang === "ru";
        });
        EM_JS(emscripten::EM_VAL, cached_space_images, (emscripten::EM_VAL requests), {
            const images = Emval.toValue(requests);
            return Emval.toHandle(import('./space.js').then(space => space.cachedSpaceImages(images)).catch(() => ({})));
        });
        EM_JS(void, store_space_images, (emscripten::EM_VAL entries), {
            const images = Emval.toValue(entries);
            import('./space.js').then(space => space.storeSpaceImages(images)).catch(() => {});
        });
        // clang-format on

        class BrowserResourceCache final : public spaces::ResourceCache {
            using Completion = std::function<void(std::expected<spaces::ResourceFiles, std::string>)>;

        public:
            ~BrowserResourceCache() override {
                for (const auto& [hash, url] : urls_) {
                    (void) hash;
                    revoke(url);
                }
            }

            void inspect(std::vector<spaces::ResourceImage> images, Completion done) override {
                spaces::ResourceFiles found;
                auto requested = val::object();
                bool missing = false;
                for (const auto& image : images) {
                    if (const auto item = urls_.find(image.hash); item != urls_.end()) {
                        found.emplace(item->first, item->second);
                    } else if (image.required) {
                        missing = true;
                        requested.set(image.hash, static_cast<unsigned>(image.bytes));
                    }
                }
                if (!missing)
                    return done(std::move(found));
                probe_ = std::make_shared<int>(0);
                restore(probe_, std::move(requested), std::move(found), std::move(done));
            }
            void store(std::vector<spaces::ResourceBytes> images, Completion done) override {
                auto blobs = val::object();
                spaces::ResourceFiles stored;
                for (const auto& image : images) {
                    auto blob = png(image.bytes);
                    blobs.set(image.image.hash, blob);
                    stored.emplace(image.image.hash, source(image.image.hash, blob));
                }
                // Object URLs are ready immediately. Persisting them must not delay entry.
                store_space_images(blobs.as_handle());
                done(std::move(stored));
            }
            void pin(std::vector<std::string> hashes) override {
                probe_.reset();
                std::ranges::sort(hashes);
                for (auto it = urls_.begin(); it != urls_.end();) {
                    if (std::ranges::binary_search(hashes, it->first)) {
                        ++it;
                        continue;
                    }
                    revoke(it->second);
                    it = urls_.erase(it);
                }
            }

        private:
            val restore(std::weak_ptr<int> probe, val requested, spaces::ResourceFiles found, Completion done) {
                auto blobs = co_await val::take_ownership(cached_space_images(requested.as_handle()));
                // Navigation can cancel the request or destroy the session during the read.
                if (probe.expired())
                    co_return val::undefined();
                const auto keys = val::global("Object").call<val>("keys", blobs);
                const auto count = keys["length"].as<unsigned>();
                for (unsigned i = 0; i < count; ++i) {
                    const auto hash = keys[i].as<std::string>();
                    found.emplace(hash, source(hash, blobs[hash]));
                }
                done(std::move(found));
                co_return val::undefined();
            }
            static void revoke(const std::string& url) { val::global("URL").call<void>("revokeObjectURL", val(url)); }

            static val png(const std::string& bytes) {
                auto parts = val::array();
                parts.call<void>(
                    "push",
                    val(emscripten::typed_memory_view(bytes.size(),
                                                      reinterpret_cast<const unsigned char*>(bytes.data()))));
                auto options = val::object();
                options.set("type", "image/png");
                return val::global("Blob").new_(parts, options);
            }

            const std::string& source(const std::string& hash, const val& blob) {
                if (const auto found = urls_.find(hash); found != urls_.end())
                    return found->second;
                auto url = val::global("URL").call<std::string>("createObjectURL", blob);
                return urls_.emplace(hash, std::move(url)).first->second;
            }

            std::shared_ptr<int> probe_;
            spaces::ResourceFiles urls_;
        };
    } // namespace

    class Rooms::Impl {
    public:
        Impl(handlers::RestApi& api, account::TokenSession& session, std::string origin, Listener listener)
            : api_(api)
            , session_(session)
            , origin_(std::move(origin))
            , listener_(std::move(listener))
            , activity_(api,
                        activity_socket_,
                        origin_,
                        activity_ports(),
                        {
                            .changed = [this] { changed_activity(); },
                            .availability = [this] { sync_activities(); },
                            .snapshot = {},
                            .ack = {},
                            .error =
                                [this](const handlers::ActivityErrorFrame& frame) {
                                    if (!frame.request_id)
                                        activity_error_ = frame.message;
                                    changed_activity();
                                },
                        })
            , space_(*session.identity()->id,
                     api,
                     {
                         .changed = [this] { changed_space(); },
                         .layout = [this](const spaces::SceneDocument& document,
                                          spaces::Service::LayoutChange change) { layout_changed(document, change); },
                         .movement = [this](const spaces::Motion& motion) { changed_space(&motion); },
                         .failed = [](const std::string& message) { emit("error", val(message)); },
                         .resources =
                             [this](std::shared_ptr<const spaces::Catalog> catalog) {
                                 catalog_updated(std::move(catalog));
                             },
                         .reconcile = [this](const auto& base,
                                             const auto& remote,
                                             int& room) { return reconcile(base, remote, room); },
                         .draft = [this]() -> std::optional<spaces::SceneDocument> {
                             if (!editing_ || !draft_ || !(can_edit_space_ || can_manage_rooms_))
                                 return std::nullopt;
                             return draft_->document();
                         },
                         .editing_canvas = [this] { return editing_ && draft_ && can_edit_space_; },
                         .retry_after = [](auto delay, auto retry) { wake_at(Clock::now() + delay, std::move(retry)); },
                         .refresh_deferred = [this] { return session_.refresh_deferred(); },
                     },
                     resource_cache_) {}

        ~Impl() { end(); }

        void action(std::string name, std::string id, std::string text) {
            if (name == "space.edit.roomForm") {
                room_form_changed_ = editing_ && id == "dirty";
                return;
            }
            if (name.starts_with("space.edit.") && !name.starts_with("space.edit.stroke."))
                finish_stroke();

            if (name == "space.edit.start") {
                if (!space_.document() || space_.phase() != spaces::Service::Phase::Ready || space_.resources_busy() ||
                    (!can_edit_space_ && !can_manage_rooms_))
                    return;
                auto decoded = spaces::Scene::from_document(*space_.document());
                if (!decoded)
                    return;
                draft_ = std::move(*decoded);
                editing_ = true;
                reset_edit_state();
                editor_.reset(*draft_);
                if (!can_edit_space_ && can_manage_rooms_) {
                    const auto document = draft_->document();
                    if (!document.rooms.empty())
                        selected_room_ = document.rooms.front().id;
                }
                if (can_edit_space_ && id != "rooms" && draft_->catalog()) {
                    auto pack = draft_->catalog()->editor_pack();
                    if (!pack.empty())
                        space_.download_catalog(std::move(pack));
                }
                changed_space();
            } else if (name == "space.edit.stop" || name == "space.edit.discard") {
                if (space_.phase() == spaces::Service::Phase::Ready) {
                    discard_edit();
                    if (space_.conflict())
                        space_.reload();
                }
            } else if (name == "space.edit.save") {
                save_edit();
            } else if (name == "space.edit.undo") {
                undo_edit(false);
            } else if (name == "space.edit.redo") {
                undo_edit(true);
            } else if (name == "space.edit.stroke.begin" || name == "space.edit.stroke.sample") {
                stroke(id, text, name == "space.edit.stroke.begin");
            } else if (name == "space.edit.stroke.end") {
                finish_stroke();
            } else if (name == "space.edit.selectRoom") {
                if (editing_ && can_manage_rooms_)
                    selected_room_ = static_cast<int>(integer(id).value_or(0));
                changed_space();
            } else if (name == "space.edit.mount") {
                mount_wall_object(id, text);
            } else if (name == "space.edit.pack") {
                if (editing_ && can_edit_space_ && !space_.resources_busy() && !id.empty())
                    space_.download_catalog(std::move(id));
            } else if (name == "space.edit.style") {
                set_style(id);
            } else if (name == "space.edit.place") {
                place_object(id, text);
            } else if (name == "space.edit.moveObject") {
                move_object(id, text);
            } else if (name == "space.edit.rotate" || name == "space.edit.removeObject") {
                mutate_object(id, name == "space.edit.rotate");
            } else if (name == "space.edit.blocks") {
                set_object_blocks(id, text);
            } else if (name == "space.edit.objectStyle") {
                if (const auto key = integer(id); key && *key > 0 && *key <= std::numeric_limits<int>::max())
                    mutate(false,
                           [&](spaces::Scene& scene) { return scene.set_object_style(static_cast<int>(*key), text); });
            } else if (name == "space.edit.priority") {
                set_object_priority(id, text);
            } else if (name == "space.edit.selectObject") {
                select_object(id);
            } else if (name == "space.edit.mirror") {
                set_object_mirrored(id, text);
            } else if (name == "space.edit.door") {
                set_door_open(id, text);
            } else if (name == "space.edit.wallHeight") {
                set_wall_object_height(id, text);
            } else if (name == "space.edit.monitor") {
                set_monitor_properties(id, text);
            } else if (name == "space.edit.decoration") {
                set_decoration(text);
            } else if (name == "space.edit.addFloor") {
                edit_floor(id, true);
            } else if (name == "space.edit.removeFloor") {
                edit_floor(id, false);
            } else if (name == "space.edit.viewFloor") {
                const auto floor = integer(id);
                if (floor && *floor >= -spaces::kMaxFloor && *floor <= spaces::kMaxFloor) {
                    selected_object_id_ = 0;
                    changed_space();
                }
            } else if (name == "space.wallMode") {
                const auto mode = integer(id);
                if (mode && *mode >= 0 && *mode <= 2 && wall_mode_ != *mode) {
                    wall_mode_ = int(*mode);
                    changed_space();
                }
            } else if (name == "space.edit.camera") {
                const auto orientation = integer(id);
                if (orientation && *orientation >= 0 && *orientation < 4) {
                    camera_orientation_ = static_cast<int>(*orientation);
                    changed_space();
                }
            } else if (name == "space.edit.roomGrid") {
                preview_room(text);
            } else if (name == "space.edit.roomAdd") {
                finish_room(id, text, false);
            } else if (name == "space.edit.roomRedraw") {
                room_redraw(id);
            } else if (name == "space.edit.roomRedrawFinish") {
                finish_room(id, text, true);
            } else if (name == "space.edit.roomRedrawCancel") {
                redrawing_room_ = 0;
                edit_tool_ = "selectRoom";
                changed_space();
            } else if (name == "space.edit.roomUpdate") {
                room_update(id, text);
            } else if (name == "space.edit.roomRemove") {
                room_remove(id);
            } else if (name == "space.edit.roomDeletionsSave") {
                save_room(0);
            } else if (name == "space.edit.connectionAdd") {
                room_connection(id, text);
            } else if (name == "space.edit.connectionRemove") {
                room_connection_remove(id);
            } else if (name == "space.edit.connectionMonitor") {
                room_monitor(id, text);
            } else if (name == "space.edit.setSpawn") {
                set_spawn(text);
            } else if (name == "space.edit.tool") {
                if (editing_ && (can_edit_space_ || can_manage_rooms_))
                    edit_tool_ = std::move(text);
                changed_space();
            } else if (name == "space.monitor.open") {
                const auto monitor = integer(id);
                if (!monitor || !space_.document())
                    return;
                const auto source = this->monitor(static_cast<int>(*monitor));
                if (source && !source->activity.empty() && activity_.server() == space_.server() &&
                    activity_.channel() == source->channel)
                    choose_activity(source->app, true);
            } else if (name == "activity.list") {
                activity_error_.clear();
                activity_.list_apps();
            } else if (name == "activity.join") {
                choose_activity(id, false);
            } else if (name == "activity.leave") {
                activity_error_.clear();
                if (auto* app = current_app()) {
                    selected_app_.clear();
                    app->leave();
                    sync_activities();
                }
            } else if (name == "activity.autoListen") {
                auto_listen_ = text == "true";
                auto_listen_failed_.clear();
                sync_activities();
            } else if (name == "activity.hostFailed") {
                if (auto* app = find_app(id); app && app->launch() && app->launch()->activity_id == text) {
                    auto_listen_failed_[id] = text;
                    if (selected_app_ == id)
                        selected_app_.clear();
                    app->leave();
                }
            } else if (name == "activity.present" || name == "activity.toggle") {
                if (auto* app = current_app())
                    app->set_participation(name == "activity.present" ? Participation::Participant
                                                                      : Participation::Listener);
            } else if (name == "space.open") {
                const auto server = integer(id), channel = integer(text);
                if (server && channel && *server > 0 && *channel > 0) {
                    editing_ = false;
                    dirty_ = false;
                    selected_object_id_ = 0;
                    redrawing_room_ = 0;
                    camera_orientation_ = 0;
                    draft_.reset();
                    space_.open(handlers::ServerId{*server}, handlers::ChannelId{*channel});
                }
            } else if (name == "space.leave") {
                editing_ = false;
                dirty_ = false;
                draft_.reset();
                selected_room_ = 0;
                selected_object_id_ = 0;
                redrawing_room_ = 0;
                space_.leave();
            } else if (name == "space.heartbeat") {
                space_.heartbeat();
            } else if (name == "space.advance") {
                space_.advance_movement();
            } else if (name == "space.stop") {
                space_.stop_movement();
            } else if (name == "space.reload") {
                if (editing_ && space_.phase() == spaces::Service::Phase::Ready && !space_.resources_busy())
                    space_.reload();
            } else if (name == "space.refresh") {
                if (space_.phase() == spaces::Service::Phase::Failed)
                    space_.reload();
                else
                    space_.refresh();
            } else if (name == "space.movementMode") {
                if (const auto mode = integer(id); mode && *mode >= 0 && *mode <= 2)
                    space_.set_movement_mode(static_cast<spaces::MovementMode>(*mode));
            } else if (name == "space.moveToRoom") {
                const auto room = integer(id);
                if (!room || editing_ || !space_.document() || space_.phase() != spaces::Service::Phase::Ready)
                    return;
                const auto scene = spaces::Scene::from_document(*space_.document());
                const auto* target = scene ? scene->room(static_cast<int>(*room)) : nullptr;
                if (!target || target->global || !target->voice)
                    return;
                std::vector<spaces::Cell> occupied;
                for (const auto& occupant : space_.occupants())
                    if (occupant.user_id != *session_.identity()->id)
                        occupied.push_back(occupant.cell);
                const auto cell = scene->nearest_room_cell(target->id, occupied);
                if (cell)
                    space_.move(*cell);
                else {
                    space_.stop_movement();
                    changed_space();
                    emit("error", val(std::string(spaces::error_text(cell.error()))));
                }
            } else if (name == "space.move") {
                const auto first = text.find(',');
                const auto last = text.rfind(',');
                if (first != std::string::npos && last != first) {
                    const auto x = integer(std::string_view(text).substr(0, first));
                    const auto y = integer(std::string_view(text).substr(first + 1, last - first - 1));
                    const auto floor = integer(std::string_view(text).substr(last + 1));
                    if (x && y && floor)
                        space_.move({static_cast<int>(*x), static_cast<int>(*y), static_cast<int>(*floor)});
                }
            } else if (name == "space.voice") {
                if (text == "muted")
                    space_.set_voice(handlers::VoiceMode::Muted);
                else if (text == "deafened")
                    space_.set_voice(handlers::VoiceMode::Deafened);
                else
                    space_.set_voice(handlers::VoiceMode::Active);
            } else if (name == "space.room" || name == "space.floor") {
                const auto room = name == "space.room" ? integer(id) : std::optional<std::int64_t>{0};
                const auto floor = integer(text);
                if (room && floor)
                    space_.open(space_.server(),
                                space_.channel(),
                                handlers::SpaceRoomTarget{.room_id = static_cast<int>(*room),
                                                          .floor = static_cast<int>(*floor)});
            }
        }

        void set_call(std::uint64_t call, handlers::ServerId server, handlers::ChannelId channel) {
            if (activity_.call() != call || activity_.server() != server || activity_.channel() != channel) {
                selected_app_.clear();
                auto_listen_failed_.clear();
                for (auto& item : app_sessions_) item.second.service->clear_call();
            }
            activity_error_.clear();
            activity_.set_call(call, server, channel);
            activity_.list_apps();
            sync_activities();
        }
        void clear_call() {
            voice_ready_ = false;
            selected_app_.clear();
            activity_error_.clear();
            activity_.clear_call();
            for (auto& item : app_sessions_) item.second.service->clear_call();
            changed_activity();
        }
        [[nodiscard]] std::optional<std::string> call_path(const std::optional<handlers::SpaceRoomToken>& room) const {
            const auto server = activity_.server();
            const auto channel = activity_.channel();
            if (server.value <= 0 || channel.value <= 0)
                return {};
            auto prefix = "/servers/" + std::to_string(server.value) + "/channels/";
            if (!room)
                return prefix + std::to_string(channel.value);
            if (!space_.document() || server != room->server_id || space_.server() != server ||
                space_.channel() != room->channel_id)
                return {};
            const auto& rooms = space_.document()->rooms;
            const auto found = std::ranges::find(rooms, room->room_id, &spaces::Room::id);
            if (found == rooms.end() || found->voice_channel_id != channel.value)
                return {};
            return prefix + std::to_string(room->channel_id.value) + "/floors/" + std::to_string(found->floor) +
                   "/rooms/" + std::to_string(found->id);
        }

        void set_voice_ready(bool ready) {
            if (voice_ready_ == ready)
                return;
            voice_ready_ = ready;
            // Mirror ActivitySession::setCall. Only the control socket renews
            // participation, so the iframe alone cannot survive a voice reconnect.
            if (ready)
                activity_.refresh();
            else
                activity_.suspend();
            for (auto& item : app_sessions_) {
                if (ready)
                    item.second.service->refresh();
                else
                    item.second.service->suspend();
            }
            sync_activities();
            changed_activity();
        }
        void set_permissions(bool edit_spaces, bool manage_space_rooms) {
            can_edit_space_ = edit_spaces;
            can_manage_rooms_ = manage_space_rooms;
            if (editing_ && !(can_edit_space_ || can_manage_rooms_))
                discard_edit();
            else
                changed_space();
        }

        void replace_activities(const std::vector<handlers::ActivityUpdateFrame>& entries) {
            activity_.replace_availability(entries);
        }
        void update_activity(const handlers::ActivityUpdateFrame& entry) {
            for (const auto& popup : activity_.update_availability(entry)) {
                auto event = val::object();
                event.set("server", std::to_string(entry.server_id.value));
                event.set("channel", std::to_string(entry.channel_id.value));
                event.set("activity", popup.activity);
                event.set("user", std::to_string(popup.actor.value));
                event.set("durationMs", popup.duration_ms);
                auto marks = val::array();
                for (const auto& mark : popup.marks) {
                    auto item = val::object();
                    item.set("label", mark.label);
                    item.set("color", mark.color);
                    item.set("sides", static_cast<int>(mark.sides));
                    item.set("dimmed", mark.dimmed);
                    marks.call<void>("push", item);
                }
                event.set("marks", marks);
                emit("activityPopup", event);
            }
        }
        void space_occupancy(const handlers::SpaceOccupancyFrame& frame) { space_.update(frame); }
        void space_updated(const handlers::SpaceUpdatedFrame& frame) { space_.invalidate(frame); }
        val pick_space(val request) const { return render_.pick(request); }
        void space_catalog_updated() { space_.refresh(); }
        void refresh_monitors() {
            std::optional<spaces::Scene> live_scene;
            const spaces::Scene* active_scene = draft_ ? &*draft_ : nullptr;
            if (!active_scene && space_.document()) {
                auto decoded = spaces::Scene::from_document(*space_.document());
                if (decoded) {
                    live_scene = std::move(*decoded);
                    active_scene = &*live_scene;
                }
            }
            refresh_monitors(active_scene);
        }
        [[nodiscard]] std::optional<Monitor> monitor(int id) const {
            const auto found = monitor_assignments_.find(id);
            if (found == monitor_assignments_.end())
                return {};
            return found->second;
        }

        void end() {
            if (ended_)
                return;
            ended_ = true;
            alive_.reset();
            for (auto& item : app_sessions_) item.second.service->end();
            activity_.end();
            space_.end();
        }

    private:
        bool tools_available() const {
            return space_.phase() == spaces::Service::Phase::Ready || space_.editing_during_save();
        }

        bool writable(bool rooms_only = false) const {
            return editing_ && draft_ && tools_available() && !space_.resources_busy() &&
                   (rooms_only ? can_manage_rooms_ : can_edit_space_);
        }

        std::vector<spaces::Cell> occupied() const {
            std::vector<spaces::Cell> result;
            for (const auto& person : space_.occupants())
                if (person.user_id.value != session_.identity()->id->value)
                    result.push_back(person.cell);
            return result;
        }

        void finish_stroke() {
            if (stroke_tool_.empty())
                return;
            stroke_tool_.clear();
            if (draft_ && editor_.stroking()) {
                editor_.end_stroke(*draft_);
                space_.stroke_finished();
                changed_space();
            }
        }

        void stroke(const std::string& tool, std::string_view text, bool begin) {
            if (!writable() || (!begin && (stroke_tool_ != tool || !editor_.stroking())))
                return;
            const auto fields = split(text, ',');
            if (fields.size() != (tool == "style" ? 9u : 7u))
                return;
            const auto target = cell(fields[0], fields[1], fields[2]);
            if (!target || !draft_->has_floor(target->floor))
                return;
            if (begin)
                finish_stroke();
            if (tool == "draw" || tool == "eraseWall" || tool == "paintWall") {
                const auto axis = integer(fields[3]), side = integer(fields[4]), both = integer(fields[5]);
                if (!axis || (*axis != 0 && *axis != 1) || !side || (*side != 0 && *side != 1) || !both ||
                    (*both != 0 && *both != 1) || (tool != "eraseWall" && fields[6].empty()))
                    return;
                if (begin) {
                    editor_.begin_stroke(*draft_, {});
                    stroke_tool_ = tool;
                }
                if (tool == "draw") {
                    const auto added = editor_.draw_wall(*draft_, *target, static_cast<int>(*axis), fields[6]);
                    if (!added)
                        emit("error", val(std::string(spaces::error_text(added.error()))));
                    if (!added || !*added)
                        return;
                } else {
                    const auto found = std::ranges::find_if(draft_->walls(), [&](const spaces::Wall& wall) {
                        return wall.cell == *target && wall.axis == *axis;
                    });
                    if (found == draft_->walls().end())
                        return;
                    const auto result = tool == "eraseWall" ? draft_->remove_wall(found->id)
                                                            : draft_->paint_wall(found->id,
                                                                                 static_cast<int>(*side),
                                                                                 std::string(fields[6]),
                                                                                 *both == 1);
                    if (!result) {
                        emit("error", val(std::string(spaces::error_text(result.error()))));
                        return;
                    }
                }
            } else {
                if (begin) {
                    const auto brush = ground_brush(tool, fields);
                    if (!brush)
                        return;
                    editor_.begin_stroke(*draft_, *brush);
                    stroke_tool_ = tool;
                }
                const auto result = editor_.sample(*draft_, *target, occupied());
                if (!result) {
                    emit("error", val(std::string(spaces::error_text(result.error()))));
                    return;
                }
                if (!*result)
                    return;
            }
            dirty_ = true;
            changed_space();
        }

        std::optional<spaces::Brush> ground_brush(std::string_view tool,
                                                  std::span<const std::string_view> fields) const {
            const auto level = integer(fields[3]), size = integer(fields[4]), touch = integer(fields[5]);
            if (!level || *level < -4 || *level > 4 || !size || *size < 1 || *size > 8 || !touch ||
                (*touch != 0 && *touch != 1))
                return {};
            spaces::Brush brush;
            brush.size = static_cast<int>(*size);
            brush.elevation = static_cast<int>(*level);
            brush.touch_objects = *touch == 1;
            if (tool == "style") {
                const auto walls = integer(fields[6]), objects = integer(fields[7]);
                if (!walls || !objects || (*walls != 0 && *walls != 1) || (*objects != 0 && *objects != 1))
                    return {};
                brush.action = spaces::BrushAction::Style;
                brush.look = {fields[8] == "~" ? std::string{} : std::string(fields[8]),
                              *touch == 1,
                              *walls == 1,
                              *objects == 1};
            } else if (tool == "paint") {
                const auto asset = integer(fields[6]);
                if (!asset || *asset < 0 || *asset > std::numeric_limits<int>::max())
                    return {};
                brush.terrain = static_cast<spaces::Terrain>(*asset);
                if (draft_->catalog() ? !draft_->catalog()->downloaded(brush.terrain)
                                      : *asset > static_cast<int>(spaces::Terrain::NeonPink))
                    return {};
                brush.action = spaces::BrushAction::Paint;
            } else if (tool == "erase") {
                brush.action = spaces::BrushAction::Remove;
            } else if (tool == "raise") {
                brush.action = spaces::BrushAction::Raise;
            } else if (tool == "lower") {
                brush.action = spaces::BrushAction::Lower;
            } else if (tool == "level") {
                brush.action = spaces::BrushAction::Level;
            } else {
                return {};
            }
            return brush;
        }

        void record_edit() {
            editor_.record(*draft_);
            dirty_ = true;
            changed_space();
        }

        template<class Operation>
        void mutate(bool rooms_only, Operation operation) {
            if (!writable(rooms_only))
                return;
            const auto result = operation(*draft_);
            if (!result) {
                emit("error", val(std::string(spaces::error_text(result.error()))));
                return;
            }
            record_edit();
        }

        void reset_edit_state() {
            room_form_changed_ = false;
            stroke_tool_.clear();
            dirty_ = false;
            selected_room_ = 0;
            selected_object_id_ = 0;
            redrawing_room_ = 0;
            edit_tool_ = can_edit_space_ ? "selectObject" : "selectRoom";
        }

        spaces::DraftState
        reconcile(const spaces::SceneDocument& base, const spaces::SceneDocument& remote, int& room) {
            if (!editing_ || !draft_)
                return spaces::DraftState::Inactive;
            spaces::DraftSelection selection{selected_object_id_,
                                             selected_room_,
                                             0,
                                             redrawing_room_,
                                             room,
                                             room_form_changed_ || redrawing_room_ != 0};
            const auto state = spaces::rebase_draft(editor_, *draft_, base, remote, selection);
            if (state != spaces::DraftState::Conflict) {
                selected_object_id_ = draft_->object(selection.object) ? selection.object : 0;
                selected_room_ = draft_->room(selection.room) ? selection.room : 0;
                redrawing_room_ = selection.outline;
                room = selection.saving_room;
                dirty_ = state == spaces::DraftState::Dirty || state == spaces::DraftState::Stroking;
            }
            return state;
        }

        void layout_changed(const spaces::SceneDocument& document, spaces::Service::LayoutChange) {
            auto scene = spaces::Scene::from_document(document);
            if (!scene) {
                discard_edit();
                return;
            }
            editor_.reset(*scene);
            draft_ = std::move(*scene);
            reset_edit_state();
            editing_ = false;
            changed_space();
        }

        void catalog_updated(std::shared_ptr<const spaces::Catalog> catalog) {
            if (draft_ && catalog) {
                auto document = draft_->document();
                document.catalog = std::move(catalog);
                auto updated = spaces::Scene::from_document(std::move(document));
                if (!updated) {
                    emit("error", val(std::string(spaces::error_text(updated.error()))));
                    changed_space();
                    return;
                }
                draft_ = std::move(*updated);
            }
            changed_space();
        }

        void discard_edit() {
            finish_stroke();
            editing_ = false;
            reset_edit_state();
            if (space_.document()) {
                auto scene = spaces::Scene::from_document(*space_.document());
                if (scene) {
                    draft_ = std::move(*scene);
                    editor_.reset(*draft_);
                } else {
                    draft_.reset();
                }
            } else {
                draft_.reset();
            }
            changed_space();
        }

        void save_edit() {
            if (!editing_ || !dirty_ || space_.phase() != spaces::Service::Phase::Ready || space_.resources_busy() ||
                !draft_)
                return;
            auto document = draft_->document();
            if (can_edit_space_) {
                space_.save(std::move(document));
            } else if (can_manage_rooms_ && selected_room_ >= 0) {
                save_room(selected_room_);
            }
        }

        void undo_edit(bool redo) {
            if (!writable())
                return;
            const auto cells = occupied();
            const auto result = redo ? editor_.redo(*draft_, cells) : editor_.undo(*draft_, cells);
            if (!result) {
                emit("error", val(std::string(spaces::error_text(result.error()))));
                return;
            }
            selected_object_id_ = 0;
            if (!draft_->room(selected_room_))
                selected_room_ = 0;
            redrawing_room_ = 0;
            if (edit_tool_ == "drawRoom")
                edit_tool_ = "selectRoom";
            dirty_ = true;
            changed_space();
        }

        void set_object_blocks(const std::string& object_text, const std::string& value_text) {
            const auto object_id = integer(object_text), value = integer(value_text);
            if (!object_id || *object_id <= 0 || !value || (*value != 0 && *value != 1))
                return;
            mutate(false, [&](spaces::Scene& scene) {
                return spaces::edit_blocking(scene, static_cast<int>(*object_id), *value == 1);
            });
        }

        void set_object_priority(const std::string& object_text, const std::string& value_text) {
            const auto object_id = integer(object_text), value = integer(value_text);
            if (!object_id || *object_id <= 0 || !value || *value < -1 || *value > 1)
                return;
            mutate(false, [&](spaces::Scene& scene) {
                return scene.set_draw_priority(static_cast<int>(*object_id), static_cast<int>(*value));
            });
        }

        void select_object(const std::string& object_text) {
            const auto object_id = integer(object_text);
            if (!writable() || !object_id || *object_id < 0 ||
                (*object_id > 0 && !draft_->object(static_cast<int>(*object_id))))
                return;
            selected_object_id_ = static_cast<int>(*object_id);
            changed_space();
        }

        void set_object_mirrored(const std::string& object_text, const std::string& value_text) {
            const auto object_id = integer(object_text), value = integer(value_text);
            if (!object_id || *object_id <= 0 || !value || (*value != 0 && *value != 1))
                return;
            mutate(false, [&](spaces::Scene& scene) {
                return spaces::edit_mirror(scene, static_cast<int>(*object_id), *value == 1);
            });
        }

        void set_door_open(const std::string& object_text, const std::string& value_text) {
            const auto object_id = integer(object_text), value = integer(value_text);
            if (!object_id || *object_id <= 0 || !value || (*value != 0 && *value != 1))
                return;
            mutate(false, [&](spaces::Scene& scene) {
                return scene.set_door_open(static_cast<int>(*object_id), *value == 1);
            });
        }

        void set_wall_object_height(const std::string& object_text, const std::string& value_text) {
            const auto object_id = integer(object_text), value = integer(value_text);
            if (!object_id || *object_id <= 0 || !value || *value < 0 || *value > spaces::kWallHeight)
                return;
            mutate(false, [&](spaces::Scene& scene) {
                return scene.set_wall_height(static_cast<int>(*object_id), static_cast<int>(*value));
            });
        }

        void set_monitor_properties(const std::string& object_text, const std::string& value_text) {
            const auto object_id = integer(object_text);
            const auto fields = split(value_text, ',');
            if (!object_id || *object_id <= 0 || fields.size() != 2)
                return;
            const auto width = integer(fields[0]), diagonal = integer(fields[1]);
            if (!width || !std::in_range<int>(*width) || !diagonal || (*diagonal != 0 && *diagonal != 1))
                return;
            mutate(false, [&](spaces::Scene& scene) {
                return spaces::edit_monitor(scene,
                                            static_cast<int>(*object_id),
                                            static_cast<int>(*width),
                                            *diagonal == 1,
                                            static_cast<spaces::Facing>(camera_orientation_));
            });
        }

        void set_decoration(const std::string& details) {
            const auto fields = split(details, ',');
            if (fields.size() != 2 || !writable())
                return;
            const auto slot = integer(fields[0]), asset = integer(fields[1]);
            if (!slot || *slot < 0 || !asset || *asset < -1 || *asset > std::numeric_limits<int>::max())
                return;
            const auto result = spaces::edit_decoration(*draft_,
                                                        selected_object_id_,
                                                        static_cast<int>(*slot),
                                                        *asset < 0 ? std::optional<spaces::Asset>{}
                                                                   : static_cast<spaces::Asset>(*asset));
            if (!result) {
                emit("error", val(std::string(spaces::error_text(result.error()))));
                return;
            }
            selected_object_id_ = *result;
            record_edit();
        }

        void finish_placement(std::expected<int, spaces::Error> placed) {
            if (!placed) {
                emit("error", val(std::string(spaces::error_text(placed.error()))));
                return;
            }
            selected_object_id_ = *placed;
            record_edit();
        }

        void mount_wall_object(const std::string& asset_text, const std::string& text) {
            const auto asset = integer(asset_text);
            const auto fields = split(text, ',');
            if (!asset || *asset < 0 || *asset > std::numeric_limits<int>::max() || !writable() || fields.size() != 3 ||
                !draft_->catalog())
                return;
            const auto wall = integer(fields[0]), side = integer(fields[1]), height = integer(fields[2]);
            if (!wall || *wall <= 0 || !side || (*side != 0 && *side != 1) || !height || *height < 0 ||
                *height > spaces::kWallHeight)
                return;
            const auto catalog = draft_->catalog();
            const auto item = catalog->items.find(static_cast<spaces::Asset>(*asset));
            if (item == catalog->items.end() || item->second.placement != "wall" || !catalog->downloaded(item->first))
                return;
            finish_placement(draft_->mount(item->first,
                                           static_cast<int>(*wall),
                                           static_cast<int>(*side),
                                           static_cast<int>(*height)));
        }

        void set_style(const std::string& style) {
            if (!writable() || style.empty() || !draft_->catalog() ||
                std::ranges::find(draft_->catalog()->styles, style) == draft_->catalog()->styles.end() ||
                style == draft_->style())
                return;
            auto document = draft_->document();
            document.style = style;
            mutate(false, [&](spaces::Scene& scene) { return scene.restore_document(std::move(document)); });
        }

        void place_object(const std::string& asset_text, const std::string& cell_text) {
            const auto asset = integer(asset_text);
            const auto target = cell(cell_text);
            if (!asset || *asset < 0 || *asset > std::numeric_limits<int>::max() || !target)
                return;
            if (!writable())
                return;
            finish_placement(spaces::place_object(*draft_,
                                                  static_cast<spaces::Asset>(*asset),
                                                  *target,
                                                  static_cast<spaces::Facing>(camera_orientation_)));
        }

        void move_object(const std::string& object_text, const std::string& cell_text) {
            const auto object = integer(object_text);
            const auto target = cell(cell_text);
            if (!object || *object <= 0 || !target)
                return;
            mutate(false, [&](spaces::Scene& scene) { return scene.move(static_cast<int>(*object), *target); });
        }

        void mutate_object(const std::string& object_text, bool rotate) {
            const auto object = integer(object_text);
            if (!object || *object <= 0)
                return;
            if (rotate) {
                mutate(false, [&](spaces::Scene& scene) { return scene.turn(static_cast<int>(*object)); });
                return;
            }
            if (!writable())
                return;
            const auto result = spaces::remove_object(*draft_, static_cast<int>(*object), selected_object_id_);
            if (!result) {
                emit("error", val(std::string(spaces::error_text(result.error()))));
                return;
            }
            selected_object_id_ = *result;
            record_edit();
        }

        void edit_floor(const std::string& floor_text, bool add) {
            const auto floor = integer(floor_text);
            if (!floor || *floor < -spaces::kMaxFloor || *floor > spaces::kMaxFloor || *floor == 0)
                return;
            mutate(false, [=](spaces::Scene& scene) {
                return add ? scene.add_floor(static_cast<int>(*floor)) : scene.remove_floor(static_cast<int>(*floor));
            });
        }

        static std::optional<spaces::RoomOutline> room_outline(std::string_view text) {
            const auto parts = split(text, ';');
            if (parts.size() < 4 || parts.size() > 65)
                return {};
            const auto floor = integer(parts.front());
            if (!floor || *floor < -spaces::kMaxFloor || *floor > spaces::kMaxFloor)
                return {};
            std::vector<spaces::Cell> points;
            for (std::size_t i = 1; i < parts.size(); ++i) {
                const auto point = split(parts[i], ',');
                if (point.size() != 2)
                    return {};
                const auto x = integer(point[0]), y = integer(point[1]);
                if (!x || !y || *x < -spaces::kMaxOrigin || *x > spaces::kMaxOrigin + spaces::kMaxExtent ||
                    *y < -spaces::kMaxOrigin || *y > spaces::kMaxOrigin + spaces::kMaxExtent)
                    return {};
                points.push_back({static_cast<int>(*x), static_cast<int>(*y)});
            }
            return spaces::RoomOutline{static_cast<int>(*floor), std::move(points)};
        }

        void preview_room(const std::string& text) {
            if (!writable(true))
                return;
            const auto outline = room_outline(text);
            if (!outline)
                return;
            const auto grid = spaces::room_grid(outline->vertices);
            std::vector<int> cells, edges;
            for (const auto& cell : grid.cells) {
                cells.push_back(cell.x);
                cells.push_back(cell.y);
            }
            for (const auto& [a, b] : grid.border) edges.insert(edges.end(), {a.x, a.y, b.x, b.y});
            auto response = val::object();
            response.set("channel", std::to_string(space_.channel().value));
            response.set("outline", text);
            response.set("cells", val::array(cells));
            response.set("edges", val::array(edges));
            emit("spaceRoomGrid", response);
        }

        void finish_room(const std::string& name, const std::string& details, bool redraw) {
            if (!writable(true) || edit_tool_ != "drawRoom" || name.empty() || (redraw && !redrawing_room_))
                return;
            const auto fields = split(details, '|');
            if (fields.size() != 4)
                return;
            auto outline = room_outline(fields.front());
            const auto color = integer(fields[1]), opacity = integer(fields[2]), voice = integer(fields[3]);
            if (!outline || !color || *color < 0 || *color > 0xffffff || !opacity || *opacity < 0 || *opacity > 100 ||
                !voice || (*voice != 0 && *voice != 1))
                return;
            const auto& saved = space_.document();
            const auto result = spaces::edit_room(
                *draft_,
                redraw ? redrawing_room_ : 0,
                {name, *voice == 1, static_cast<std::uint32_t>(*color), static_cast<int>(*opacity)},
                std::move(outline),
                saved ? std::span<const spaces::Room>(saved->rooms) : std::span<const spaces::Room>{});
            if (!result) {
                emit("error", val(std::string(spaces::error_text(result.error()))));
                return;
            }
            const auto id = *result;
            selected_room_ = id;
            redrawing_room_ = 0;
            edit_tool_ = "selectRoom";
            record_edit();
            save_room(id);
        }

        void room_redraw(const std::string& room_text) {
            const auto room = integer(room_text);
            if (!room || *room <= 0 || !writable(true))
                return;
            const auto* selected = draft_->room(static_cast<int>(*room));
            if (!selected || selected->global)
                return;
            selected_room_ = static_cast<int>(*room);
            redrawing_room_ = static_cast<int>(*room);
            edit_tool_ = "drawRoom";
            changed_space();
        }

        void room_update(const std::string& name, const std::string& details) {
            const auto fields = split(details, '|');
            if (name.empty() || !writable(true) || fields.size() != 4)
                return;
            const auto id = integer(fields[0]), voice = integer(fields[1]), color = integer(fields[2]),
                       opacity = integer(fields[3]);
            if (!id || *id != selected_room_ || !voice || (*voice != 0 && *voice != 1) || !color || *color < 0 ||
                *color > 0xffffff || !opacity || *opacity < 0 || *opacity > 100)
                return;
            const auto result =
                spaces::edit_room(*draft_,
                                  selected_room_,
                                  {name, *voice == 1, static_cast<std::uint32_t>(*color), static_cast<int>(*opacity)});
            if (!result) {
                emit("error", val(std::string(spaces::error_text(result.error()))));
                return;
            }
            record_edit();
            save_room(selected_room_);
        }

        void room_remove(const std::string& room_text) {
            const auto id = integer(room_text);
            if (!id || *id <= 0 || !writable(true))
                return;
            if (const auto result = draft_->remove_room(static_cast<int>(*id)); !result) {
                emit("error", val(std::string(spaces::error_text(result.error()))));
                return;
            }
            if (selected_room_ == *id)
                selected_room_ = 0;
            record_edit();
        }

        void room_connection(const std::string& room_text, const std::string& details) {
            const auto room = integer(room_text);
            const auto fields = split(details, ':');
            if (!room || fields.empty() || !writable(true))
                return;
            auto source = spaces::VideoConnectionSource::Any;
            std::int64_t user = 0;
            if (fields[0] == "activity")
                source = spaces::VideoConnectionSource::Activity;
            else if (fields[0] == "user") {
                const auto value = fields.size() > 1 ? integer(fields[1]) : std::nullopt;
                if (!value || *value <= 0)
                    return;
                source = spaces::VideoConnectionSource::UserBroadcast;
                user = *value;
            }
            selected_room_ = static_cast<int>(*room);
            mutate(true, [&](spaces::Scene& scene) {
                return scene.add_video_connection(static_cast<int>(*room), source, user);
            });
        }

        void room_connection_remove(const std::string& connection_text) {
            const auto connection = integer(connection_text);
            if (!connection || *connection <= 0 || !writable(true) || selected_room_ <= 0)
                return;
            mutate(true, [&](spaces::Scene& scene) {
                return scene.remove_video_connection(selected_room_, static_cast<int>(*connection));
            });
        }

        void save_room(int room) {
            if (room < 0 || !writable(true) || !space_.document())
                return;
            space_.save(draft_->document(), room);
        }

        void room_monitor(const std::string& connection_text, const std::string& details) {
            const auto connection = integer(connection_text);
            const auto fields = split(details, ',');
            if (!connection || fields.size() != 3 || !writable(true))
                return;
            const auto room = integer(fields[0]), monitor = integer(fields[1]);
            if (!room || !monitor || *room <= 0 || *monitor <= 0)
                return;
            const bool assigned = fields[2] == "1";
            selected_room_ = static_cast<int>(*room);
            mutate(true, [&](spaces::Scene& scene) {
                return scene.set_video_connection_monitor(static_cast<int>(*room),
                                                          static_cast<int>(*connection),
                                                          static_cast<int>(*monitor),
                                                          assigned);
            });
        }

        void set_spawn(const std::string& text) {
            const auto target = cell(text);
            if (!target || !writable())
                return;
            mutate(false, [&](spaces::Scene& scene) { return spaces::edit_spawn(scene, *target); });
        }

        using Activity = activities::ActivityService;
        using Participation = Activity::Participation;
        struct AppSession {
            BrowserSocket socket;
            std::unique_ptr<Activity> service;
        };

        Activity::Ports activity_ports() {
            return {
                .token =
                    [this, alive = std::weak_ptr(alive_)](api::Freshness freshness,
                                                          activities::ActivityService::TokenDone done) {
                        auto finish = [this, alive, done = std::move(done)](bool ready) mutable {
                            if (alive.expired())
                                return;
                            done(ready ? std::optional(std::string(session_.access_token())) : std::nullopt);
                        };
                        if (freshness == api::Freshness::Fresh)
                            session_.fresh(std::move(finish), api::WallClock::now());
                        else
                            session_.refresh(std::move(finish));
                    },
                .wake = wake_at,
                .voice_ready = [this] { return voice_ready_; },
            };
        }

        Activity* find_app(const std::string& id) {
            const auto it = app_sessions_.find(id);
            return it == app_sessions_.end() ? nullptr : it->second.service.get();
        }

        Activity* current_app() { return find_app(selected_app_); }

        // As in Activities::ensureSession, an app keeps its transport and player when
        // promoted from background listening or when another app is selected.
        Activity& ensure_app(const std::string& id) {
            auto [entry, inserted] = app_sessions_.try_emplace(id);
            auto& app = entry->second;
            if (inserted) {
                app.service = std::make_unique<Activity>(
                    api_,
                    app.socket,
                    origin_,
                    activity_ports(),
                    Activity::Listener{
                        .changed = [this] { changed_activity(); },
                        .availability = {},
                        .snapshot = {},
                        .ack = {},
                        .error =
                            [this, id](const handlers::ActivityErrorFrame& frame) {
                                if (frame.request_id)
                                    return;
                                if (selected_app_ == id)
                                    activity_error_ = frame.message;
                                const auto* summary =
                                    activity_.availability(activity_.server(), activity_.channel(), id);
                                if (summary)
                                    auto_listen_failed_[id] = summary->activity_id;
                                changed_activity();
                            },
                    });
            }
            auto& service = *app.service;
            service.set_call(activity_.call(), activity_.server(), activity_.channel());
            return service;
        }

        void choose_activity(const std::string& id, bool listen) {
            if (!voice_ready_ || id.empty())
                return;
            const auto server = activity_.server();
            const auto channel = activity_.channel();
            const auto* running = activity_.availability(server, channel, id);
            if (!running &&
                (listen || std::ranges::none_of(activity_.apps(), [&id](const auto& app) { return app.app_id == id; })))
                return;
            activity_error_.clear();
            auto_listen_failed_.erase(id);
            auto& app = ensure_app(id);
            selected_app_ = id;
            if (app.phase() != Activity::Phase::Idle) {
                if (!listen)
                    app.set_participation(Participation::Participant);
            } else if (running) {
                app.update_availability({.server_id = server, .channel_id = channel, .activity = *running});
                app.join_available(id, listen ? Participation::Listener : Participation::Participant);
            } else {
                app.set_apps(activity_.apps());
                app.join(id);
            }
            changed_activity();
        }

        void sync_activities() {
            const auto server = activity_.server();
            const auto channel = activity_.channel();
            const auto available = activity_.availability().find({server, channel});
            if (auto_listen_ && voice_ready_ && activity_.call() && available != activity_.availability().end()) {
                for (const auto& item : available->second)
                    if (item.preview && item.preview->audio.value_or(false))
                        ensure_app(item.app_id);
            }
            for (auto& [id, session] : app_sessions_) {
                auto& app = *session.service;
                const auto* summary = activity_.availability(server, channel, id);
                if (summary)
                    app.update_availability({.server_id = server, .channel_id = channel, .activity = *summary});
                else
                    app.replace_availability({});
                // Channel discovery has no revision. Never let a late list evict an explicit participant.
                const bool idle = app.phase() == Activity::Phase::Idle;
                if (!idle && (app.participation() == Participation::Participant || selected_app_ == id))
                    continue;
                const auto failed = auto_listen_failed_.find(id);
                const bool requested = auto_listen_ && summary && summary->preview &&
                                       summary->preview->audio.value_or(false) &&
                                       (failed == auto_listen_failed_.end() || failed->second != summary->activity_id);
                if (!idle && app.call() &&
                    (!requested || (app.launch() && app.launch()->activity_id != summary->activity_id)))
                    app.leave();
                if (requested && voice_ready_ && app.phase() == Activity::Phase::Idle)
                    app.join_available(id, Participation::Listener);
            }
            changed_activity();
        }

        static val project_launch(const Activity& service, bool russian) {
            const auto& launch = *service.launch();
            const auto* summary = service.joined_summary();
            val item = val::object();
            item.set("id", launch.activity_id);
            item.set("appId", launch.app_id);
            item.set("server", std::to_string(service.server().value));
            item.set("channel", std::to_string(service.channel().value));
            item.set("origin", launch.origin);
            item.set("url", launch.url);
            item.set("title", activities::display_name(launch.app_name, launch.name_ru, russian));
            item.set("generation", static_cast<double>(service.generation()));
            item.set("audioAvailable", summary && summary->preview && summary->preview->audio.value_or(false));
            return item;
        }

        void changed_activity() {
            if (ended_)
                return;
            if (listener_.activity_changed)
                listener_.activity_changed();
            const auto* selected = current_app();
            val state = val::object();
            const bool russian = russian_activity_ui();
            state.set("phase",
                      phase_name(selected && activity_.phase() != Activity::Phase::Listing ? selected->phase()
                                                                                           : activity_.phase()));
            state.set("server", std::to_string(activity_.server().value));
            state.set("channel", std::to_string(activity_.channel().value));
            state.set("call", static_cast<double>(activity_.call()));
            state.set("voiceReady", voice_ready_);
            state.set("error", activity_error_);
            val apps = val::array();
            for (const auto& app : activity_.apps()) {
                val item = val::object();
                item.set("id", app.app_id);
                item.set("name", activities::display_name(app.name, app.name_ru, russian));
                item.set("icon", app.icon_url.value_or(""));
                item.set("category", app.category.value_or(""));
                const auto* running = activity_.availability(activity_.server(), activity_.channel(), app.app_id);
                item.set("running", running != nullptr);
                item.set("participants", running ? static_cast<int>(running->participant_count) : 0);
                apps.call<void>("push", item);
            }
            state.set("apps", apps);
            val sessions = val::array();
            for (const auto& [place, summaries] : activity_.availability()) {
                for (const auto& summary : summaries) {
                    val item = val::object();
                    item.set("id", summary.activity_id);
                    item.set("appId", summary.app_id);
                    item.set("name", activities::display_name(summary.app_name, summary.name_ru, russian));
                    item.set("icon", summary.icon_url.value_or(""));
                    item.set("server", std::to_string(place.first.value));
                    item.set("channel", std::to_string(place.second.value));
                    item.set("participants", static_cast<int>(summary.participant_count));
                    auto participant_ids = val::array();
                    for (const auto user : summary.participant_user_ids)
                        participant_ids.call<void>("push", std::to_string(user.value));
                    item.set("participantIds", participant_ids);
                    if (summary.preview) {
                        item.set("previewTitle", activities::preview_title(summary, russian));
                        item.set("previewSubtitle", summary.preview->subtitle.value_or(""));
                        item.set("previewVideo", summary.preview->video.value_or(false));
                        item.set("compact", summary.preview->compact.value_or(false));
                        auto publishers = val::array();
                        for (const auto user : summary.media_user_ids.value_or(summary.participant_user_ids))
                            publishers.call<void>("push", std::to_string(user.value));
                        item.set("publishers", publishers);
                    }
                    const auto* app = find_app(summary.app_id);
                    const bool mine = app && app->launch() && app->launch()->activity_id == summary.activity_id &&
                                      app->participation() == Participation::Participant;
                    item.set("mine", mine);
                    item.set("current", mine && app == selected);
                    sessions.call<void>("push", item);
                }
            }
            state.set("sessions", sessions);
            state.set("launch", selected && selected->launch() ? project_launch(*selected, russian) : val::null());
            val background = val::array();
            for (const auto& [id, app] : app_sessions_)
                if (app.service.get() != selected && app.service->launch())
                    background.call<void>("push", project_launch(*app.service, russian));
            state.set("background", background);
            emit("activity", state);
            if (space_.document())
                refresh_monitors();
        }

        void changed_space(const spaces::Motion* motion = nullptr) {
            if (listener_.space_changed)
                listener_.space_changed();
            val state = val::object();
            state.set("phase", phase_name(space_.phase()));
            state.set("moving", space_.moving());
            state.set("server", std::to_string(space_.server().value));
            state.set("channel", std::to_string(space_.channel().value));
            state.set("error", space_.error());
            state.set("revision", static_cast<double>(space_.revision()));
            val occupants = val::array();
            for (const auto& occupant : space_.occupants()) {
                val item = val::object();
                item.set("id", std::to_string(occupant.user_id.value));
                item.set("x", occupant.cell.x);
                item.set("y", occupant.cell.y);
                item.set("floor", occupant.cell.floor);
                item.set("room", occupant.room_id);
                item.set("voice",
                         occupant.voice == handlers::VoiceMode::Deafened ? "deafened"
                         : occupant.voice == handlers::VoiceMode::Muted  ? "muted"
                                                                         : "active");
                occupants.call<void>("push", item);
            }
            state.set("occupants", occupants);
            if (motion) {
                val movement = val::object();
                movement.set("sample", val::module_property("sampleSpaceMotion"));
                movement.set("id", std::to_string(motion->user_id));
                movement.set("fromX", motion->from.x);
                movement.set("fromY", motion->from.y);
                movement.set("fromFloor", motion->from.floor);
                movement.set("toX", motion->to.x);
                movement.set("toY", motion->to.y);
                movement.set("toFloor", motion->to.floor);
                movement.set("kind",
                             motion->kind == spaces::MoveKind::Jump       ? "jump"
                             : motion->kind == spaces::MoveKind::Teleport ? "teleport"
                                                                          : "walk");
                movement.set("duration", static_cast<int>(spaces::movement_duration(motion->kind).count()));
                state.set("motion", movement);
            } else {
                state.set("motion", val::null());
            }
            val editor = val::object();
            editor.set("selectedObjectId", selected_object_id_);
            editor.set("selectedObject", val::null());
            editor.set("selectedRoomSubrooms", 0);
            editor.set("pendingRoomDeletions", 0);
            val rooms = val::array();
            unsigned render_revision = 0;
            std::optional<spaces::Scene> live_scene;
            const spaces::Scene* active_scene = draft_ ? &*draft_ : nullptr;
            if (!active_scene && space_.document()) {
                auto decoded = spaces::Scene::from_document(*space_.document());
                if (decoded) {
                    live_scene = std::move(*decoded);
                    active_scene = &*live_scene;
                }
            }
            if (active_scene) {
                const auto document = active_scene->document();
                state.set("floor", document.avatar.floor);
                const auto self = session_.identity()->id->value;
                const auto destination = [&](std::int64_t user, spaces::Cell cell) {
                    return motion && motion->user_id == user ? motion->to : cell;
                };
                const auto goal = spaces::render::wallTarget(*active_scene,
                                                             space_.movement_target(),
                                                             destination(self, document.avatar));
                std::vector<spaces::Cell> observers{goal};
                for (const auto& person : space_.occupants()) {
                    if (person.user_id.value != self)
                        observers.push_back(destination(person.user_id.value, person.cell));
                }
                render_revision = render_.prepare(*active_scene,
                                                  static_cast<spaces::Facing>(camera_orientation_),
                                                  wall_mode_,
                                                  observers,
                                                  [this] { changed_space(); });
                state.set("renderRevision", render_revision);
                if (const auto* selected_room = active_scene->room(selected_room_)) {
                    editor.set("selectedRoomSubrooms", static_cast<int>(selected_room->allow_subrooms));
                }
                if (draft_ && dirty_ && space_.document()) {
                    const auto authoritative = spaces::Scene::from_document(*space_.document());
                    if (authoritative) {
                        editor.set(
                            "pendingRoomDeletions",
                            static_cast<int>(std::ranges::count_if(authoritative->rooms(), [&](const auto& room) {
                                return !active_scene->room(room.id);
                            })));
                    }
                }
                for (const auto& room : document.rooms) {
                    val item = val::object();
                    item.set("id", room.id);
                    item.set("name", room.name);
                    item.set("floor", room.floor);
                    item.set("voice", room.voice);
                    item.set("global", room.global);
                    item.set("voiceChannel", room.voice_channel_id > 0 ? std::to_string(room.voice_channel_id) : "");
                    item.set("color", static_cast<double>(room.color));
                    item.set("fillOpacity", room.fill_opacity);
                    item.set("allowSubrooms", static_cast<int>(room.allow_subrooms));
                    item.set("building", static_cast<int>(room.building));
                    rooms.call<void>("push", item);
                }
            }
            if (!active_scene)
                render_.clear();
            state.set("rooms", rooms);
            const auto ownRoom = space_.self_room_id();
            state.set("selfPresent", ownRoom.has_value());
            state.set("selfRoom", ownRoom.value_or(0));
            editor.set("enabled", editing_);
            editor.set("canEdit", can_edit_space_ && tools_available());
            editor.set("editingDuringSave", space_.editing_during_save());
            editor.set("canManageRooms", can_manage_rooms_ && tools_available());
            editor.set("resourcesBusy", space_.resources_busy());
            editor.set("resourcesFailed", space_.resources_failed());
            editor.set("checkingCache", space_.resource_phase() == spaces::Resources::Phase::Cache);
            editor.set("resourcesCompleted", static_cast<double>(space_.resource_completed()));
            editor.set("resourcesTotal", static_cast<double>(space_.resource_total()));
            editor.set("dirty", dirty_);
            editor.set("canUndo", editing_ && editor_.can_undo());
            editor.set("canRedo", editing_ && editor_.can_redo());
            editor.set("selectedRoom", selected_room_);
            editor.set("tool", edit_tool_);
            editor.set("cameraOrientation", camera_orientation_);
            // Presence, voice and intermediate motion updates do not need a
            // fresh copy of the static map across the WASM boundary.
            const bool cacheable = active_scene && !editing_ && !selected_object_id_;
            if (cacheable && cached_revision_ == render_revision && !cached_geometry_.isUndefined()) {
                val::global("Object").call<val>("assign", editor, cached_geometry_);
                state.set("editor", editor);
                emit("space", state);
                refresh_monitors(active_scene);
                return;
            }
            cached_geometry_ = val::undefined();
            val geometry = val::object();
            val floors = val::array();
            val maps = val::array();
            val objects = val::array();
            val walls = val::array();
            val wall_finishes = val::array();
            val assets = val::array();
            val materials = val::array();
            val packs = val::array();
            val styles = val::array();
            val connections = val::array();
            val monitors = val::array();
            val monitor_details = val::array();
            if (active_scene) {
                render_.projection(geometry);
                const auto editor_document = active_scene->document();
                const auto asset_label = [&](spaces::Asset asset) -> std::string {
                    if (const auto& catalog = editor_document.catalog) {
                        const auto found = catalog->items.find(asset);
                        return found != catalog->items.end() ? found->second.name : std::string{};
                    }
                    return std::string(spaces::asset_name(asset));
                };
                const auto edges = room_edges(*active_scene, camera_orientation_);
                const bool show_inactive =
                    editing_ &&
                    (edit_tool_ == "paint" || edit_tool_ == "erase" || edit_tool_ == "raise" || edit_tool_ == "lower" ||
                     edit_tool_ == "level" || edit_tool_ == "style" || edit_tool_ == "spawn");
                const auto offsets = spaces::floor_offsets(*active_scene,
                                                           static_cast<spaces::Facing>(camera_orientation_),
                                                           show_inactive);
                for (const auto floor : active_scene->floors()) {
                    floors.call<void>("push", floor);
                    val map = val::object();
                    const auto origin = active_scene->origin(floor);
                    const int width = active_scene->width(floor);
                    const int height = active_scene->height(floor);
                    map.set("floor", floor);
                    map.set("offset", offsets.at(floor));
                    map.set("width", width);
                    map.set("height", height);
                    map.set("originX", origin.x);
                    map.set("originY", origin.y);
                    val floor_tiles = val::array();
                    for (int y = origin.y; y < origin.y + height; ++y) {
                        for (int x = origin.x; x < origin.x + width; ++x) {
                            const spaces::Cell cell{x, y, floor};
                            if (!spaces::show_ground_cell(*active_scene, cell, show_inactive)) {
                                // Preserve row-major indices for picking, avatars and shadows.
                                floor_tiles.call<void>("push", val::null());
                                continue;
                            }
                            val tile = val::object();
                            render_.tile(tile, cell);
                            tile.set("terrain", static_cast<int>(active_scene->terrain(cell)));
                            tile.set("active", active_scene->active(cell));
                            tile.set("elevation", active_scene->elevation(cell));
                            const auto terrain = active_scene->terrain(cell);
                            const auto appearance = active_scene->terrain_appearance(terrain);
                            tile.set("thickness", appearance.thickness * spaces::kTileHeight / spaces::kSubcells);
                            tile.set("emissive", appearance.emissive);
                            val faces = val::array();
                            for (int facing = 0; facing < 4; ++facing) {
                                const auto sides =
                                    active_scene->ground_sides(cell, static_cast<spaces::Facing>(facing));
                                val side = val::object();
                                val east = val::array(), south = val::array();
                                for (const auto& face : sides.east) {
                                    val item = val::object();
                                    item.set("offset", face.offset * spaces::kTileHeight / spaces::kSubcells);
                                    item.set("height", face.height * spaces::kTileHeight / spaces::kSubcells);
                                    east.call<void>("push", item);
                                }
                                for (const auto& face : sides.south) {
                                    val item = val::object();
                                    item.set("offset", face.offset * spaces::kTileHeight / spaces::kSubcells);
                                    item.set("height", face.height * spaces::kTileHeight / spaces::kSubcells);
                                    south.call<void>("push", item);
                                }
                                side.set("east", east);
                                side.set("south", south);
                                faces.call<void>("push", side);
                            }
                            tile.set("faces", faces);
                            if (const auto edge = edges.find({floor, x, y}); edge != edges.end())
                                tile.set("roomEdges", edge->second);
                            const auto room_id = active_scene->room_at(cell);
                            if (const auto* room = active_scene->room(room_id); room && !room->global) {
                                tile.set("roomTintId", room->id);
                                tile.set("roomTint", static_cast<double>(room->color));
                                tile.set("roomOpacity", room->fill_opacity);
                            }
                            if (const auto catalog = active_scene->catalog())
                                if (const auto* pattern =
                                        catalog->pattern(terrain, cell, active_scene->tile(cell).style))
                                    tile.set("texture", pattern->texture.source);
                            floor_tiles.call<void>("push", tile);
                        }
                    }
                    map.set("tiles", floor_tiles);
                    maps.call<void>("push", map);
                }
                const auto camera = static_cast<spaces::Facing>(camera_orientation_);
                for (const auto& object : active_scene->draw_objects(camera)) {
                    val item = val::object();
                    item.set("id", object.id);
                    item.set("asset", static_cast<int>(object.asset));
                    item.set("name", asset_label(object.asset));
                    item.set("floor", object.floor);
                    const auto position = object.position;
                    const int cell_x =
                        static_cast<int>(std::floor(static_cast<double>(position.x) / spaces::kSubcells));
                    const int cell_y =
                        static_cast<int>(std::floor(static_cast<double>(position.y) / spaces::kSubcells));
                    item.set("x", cell_x);
                    item.set("y", cell_y);
                    const auto anchor =
                        spaces::project({position.x, position.y, 0}, static_cast<spaces::Facing>(camera_orientation_));
                    const auto center = spaces::project({cell_x * spaces::kSubcells + spaces::kSubcells / 2,
                                                         cell_y * spaces::kSubcells + spaces::kSubcells / 2,
                                                         0},
                                                        static_cast<spaces::Facing>(camera_orientation_));
                    item.set("offsetX", anchor.x - center.x);
                    item.set("offsetY", anchor.y - center.y);
                    item.set("facing", (static_cast<int>(object.facing) + 4 - camera_orientation_) % 4);
                    render_.object(item, object);
                    item.set("mirrored", object.mirrored);
                    item.set("height", position.z - object.floor * spaces::kFloorHeight);
                    const bool monitor = active_scene->has_screen(object.id);
                    item.set("monitor", monitor);
                    item.set("selected", object.id == selected_object_id_);
                    const auto appearance = active_scene->asset_appearance(object.asset);
                    item.set("mirrorable", appearance.mirrorable);
                    item.set("frames", appearance.frames);
                    if (const auto catalog = active_scene->catalog()) {
                        const auto* view = catalog->view(object.asset, object.facing, object.mirrored, object.style);
                        if (view && !object.style.empty() && object.style != catalog->style) {
                            const auto sprite = [](const spaces::CatalogSprite& image) {
                                auto data = val::object();
                                data.set("source", image.source);
                                data.set("x", image.pivot_x);
                                data.set("y", image.pivot_y);
                                data.set("width", image.width);
                                data.set("height", image.height);
                                return data;
                            };
                            item.set("styledImage", sprite(view->image));
                            if (view->shadow)
                                item.set("styledShadow", sprite(*view->shadow));
                        }
                        if (view && view->coverage)
                            item.set("hitSource", view->hit_image().source);
                        if (monitor && view) {
                            val surfaces = val::array();
                            for (const auto& surface : view->screens) {
                                val quad = val::array();
                                for (const auto& point : surface.quad) {
                                    val vertex = val::object();
                                    vertex.set("x", point.x / view->image.width);
                                    vertex.set("y", point.y / view->image.height);
                                    quad.call<void>("push", vertex);
                                }
                                surfaces.call<void>("push", quad);
                            }
                            item.set("monitorSurfaces", surfaces);
                        }
                    }
                    if (const auto* source = active_scene->object(object.id)) {
                        item.set("blocksAvatars", source->blocks_avatars);
                        item.set("drawPriority", source->draw_priority);
                        item.set("wallMounted", std::holds_alternative<spaces::WallMount>(source->placement));
                        const auto* shadow_source = source;
                        if (const auto* attachment = std::get_if<spaces::Attachment>(&source->placement))
                            shadow_source = active_scene->object(attachment->parent);
                        const auto* mount =
                            shadow_source ? std::get_if<spaces::WallMount>(&shadow_source->placement) : nullptr;
                        item.set("castsShadow", shadow_source && !mount);
                        if (mount)
                            item.set("wallId", mount->wall);
                        item.set("doorOpen", source->door_open);
                        item.set("monitorWidth", source->monitor_width);
                        item.set("monitorDiagonal", source->monitor_diagonal);
                        item.set("door", false);
                        if (const auto* wall = std::get_if<spaces::WallMount>(&source->placement))
                            item.set("wallHeight", wall->height);
                        else
                            item.set("wallHeight", 0);
                        if (const auto catalog = active_scene->catalog()) {
                            if (const auto definition = catalog->items.find(source->asset);
                                definition != catalog->items.end()) {
                                item.set("door", definition->second.wall_kind == "door");
                                if (const auto& kind = definition->second.wall_kind;
                                    mount && source == shadow_source && !kind.empty() && kind != "decoration") {
                                    val opening = val::array();
                                    for (const int edge : definition->second.wall_aperture)
                                        opening.call<void>("push", edge);
                                    item.set("aperture", opening);
                                }
                                item.set("wallMinHeight", definition->second.wall_min_height);
                                item.set("wallMaxHeight", definition->second.wall_max_height);
                            }
                        }
                    }
                    objects.call<void>("push", item);
                    if (monitor) {
                        monitors.call<void>("push", object.id);
                        val detail = val::object();
                        detail.set("id", object.id);
                        const auto* source = active_scene->object(object.id);
                        detail.set("desktop", source && std::holds_alternative<spaces::Attachment>(source->placement));
                        detail.set("floor", object.floor);
                        monitor_details.call<void>("push", detail);
                    }
                }
                if (const auto* selected = active_scene->object(selected_object_id_)) {
                    const auto* support = spaces::support_object(*active_scene, *selected);
                    const auto catalog = active_scene->catalog();
                    const auto card_info = [&](const spaces::Object& object) {
                        val info = val::object();
                        const auto appearance = active_scene->asset_appearance(object.asset);
                        const auto* selected_view =
                            catalog
                                ? catalog->view(object.asset, spaces::Facing::NorthEast, object.mirrored, object.style)
                                : nullptr;
                        info.set("id", object.id);
                        info.set("supportId", support ? support->id : object.id);
                        info.set("asset", static_cast<int>(object.asset));
                        info.set("name", asset_label(object.asset));
                        info.set("preview", selected_view ? selected_view->image.source : "");
                        info.set("ground", std::holds_alternative<spaces::GroundPlacement>(object.placement));
                        info.set("wallMounted", std::holds_alternative<spaces::WallMount>(object.placement));
                        info.set("blocksAvatars", object.blocks_avatars);
                        info.set("mirrored", object.mirrored);
                        info.set("mirrorable", appearance.mirrorable);
                        info.set("frames",
                                 std::holds_alternative<spaces::WallMount>(object.placement) ? 1 : appearance.frames);
                        info.set("doorOpen", object.door_open);
                        info.set("style", object.style);
                        info.set("drawPriority", object.draw_priority);
                        info.set("monitor", active_scene->has_screen(object.id));
                        info.set("monitorWidth", object.monitor_width);
                        info.set("monitorDiagonal", object.monitor_diagonal);
                        const auto* wall = std::get_if<spaces::WallMount>(&object.placement);
                        info.set("wallHeight", wall ? wall->height : 0);
                        info.set("wallMinHeight", 0);
                        info.set("wallMaxHeight", 0);
                        bool door = false;
                        if (catalog) {
                            if (const auto definition = catalog->items.find(object.asset);
                                definition != catalog->items.end()) {
                                door = definition->second.wall_kind == "door";
                                info.set("wallMinHeight", definition->second.wall_min_height);
                                info.set("wallMaxHeight", definition->second.wall_max_height);
                            }
                        }
                        info.set("door", door);
                        info.set("slots", val::array());
                        info.set("canDecorate", false);
                        return info;
                    };
                    auto info = card_info(support ? *support : *selected);
                    if (support && support != selected)
                        info.set("inspectedId", selected->id);
                    val slots = val::array();
                    const auto available =
                        support ? active_scene->support_slots(support->asset) : std::span<const spaces::Slot>{};
                    const auto decorations = spaces::decoration_slots(*active_scene,
                                                                      support ? *support : *selected,
                                                                      catalog ? std::string_view(catalog->selected_pack)
                                                                              : std::string_view{});
                    for (std::size_t index = 0; index < available.size(); ++index) {
                        const auto* equipped = decorations[index].item;
                        val slot = val::object();
                        slot.set("index", static_cast<int>(index));
                        slot.set("name", available[index].name);
                        slot.set("objectId", equipped ? equipped->id : 0);
                        slot.set("asset", equipped ? static_cast<int>(equipped->asset) : -1);
                        slot.set("itemName", equipped ? asset_label(equipped->asset) : "Empty");
                        if (equipped) {
                            auto item = card_info(*equipped);
                            slot.set("preview", item["preview"]);
                            slot.set("item", item);
                        } else {
                            slot.set("preview", "");
                        }
                        val choices = val::array();
                        for (const auto asset : decorations[index].choices) {
                            const auto* preview =
                                catalog ? catalog->view(asset, spaces::Facing::NorthEast, false) : nullptr;
                            val choice = val::object();
                            choice.set("asset", static_cast<int>(asset));
                            choice.set("name", asset_label(asset));
                            choice.set("preview", preview ? preview->image.source : "");
                            choices.call<void>("push", choice);
                        }
                        slot.set("choices", choices);
                        slots.call<void>("push", slot);
                    }
                    info.set("slots", slots);
                    info.set("canDecorate", !available.empty());
                    editor.set("selectedObject", info);
                } else {
                    selected_object_id_ = 0;
                    editor.set("selectedObjectId", 0);
                }
                for (const auto& room : editor_document.rooms) {
                    for (const auto& connection : room.connections) {
                        val item = val::object();
                        item.set("id", connection.id);
                        item.set("room", room.id);
                        item.set("source",
                                 connection.source == spaces::VideoConnectionSource::Activity        ? "activity"
                                 : connection.source == spaces::VideoConnectionSource::UserBroadcast ? "user"
                                                                                                     : "any");
                        item.set("userId", std::to_string(connection.user_id));
                        val targets = val::array();
                        for (const auto target : connection.monitors) targets.call<void>("push", target);
                        item.set("monitors", targets);
                        connections.call<void>("push", item);
                    }
                }
                for (const auto& wall : active_scene->walls()) {
                    val item = val::object();
                    item.set("id", wall.id);
                    item.set("floor", wall.cell.floor);
                    item.set("x", wall.cell.x);
                    item.set("y", wall.cell.y);
                    item.set("axis", wall.axis);
                    item.set("parts", render_.wall(wall.id));
                    item.set("finishA", wall.finish_a);
                    item.set("finishB", wall.finish_b);
                    walls.call<void>("push", item);
                }
                if (const auto catalog = active_scene->catalog()) {
                    geometry.set("scale", catalog->scale);
                    geometry.set("selectedPack", editing_ ? catalog->editor_pack() : catalog->selected_pack);
                    geometry.set("style", editor_document.style);
                    geometry.set("canEditStyles", catalog->can_edit_styles());
                    for (const auto& style : catalog->styles) styles.call<void>("push", style);
                    for (const auto& pack : catalog->packs) {
                        val item = val::object();
                        item.set("id", pack.id);
                        item.set("name", pack.name);
                        item.set("available", pack.available);
                        packs.call<void>("push", item);
                    }
                    for (const auto& [asset, definition] : catalog->items) {
                        if (!catalog->downloaded(asset))
                            continue;
                        val item = val::object();
                        item.set("asset", static_cast<int>(asset));
                        item.set("name", definition.name);
                        item.set("group", std::string(definition.palette_group()));
                        item.set("category", definition.category);
                        item.set("categoryName", definition.category_name);
                        item.set("pack", definition.pack_id);
                        item.set("placement", definition.placement);
                        if (definition.placement == "wall")
                            item.set("wallKind", definition.wall_kind);
                        item.set("wallMinHeight", definition.wall_min_height);
                        item.set("wallMaxHeight", definition.wall_max_height);
                        const auto* preview = catalog->view(asset, spaces::Facing::NorthEast, false);
                        item.set("preview", preview ? preview->image.source : std::string{});
                        // downloaded() requires all four facings in both orientations.
                        for (const bool mirrored : {false, true}) {
                            val views = val::array(), pivots = val::array();
                            val shadows = val::array();
                            for (int facing = 0; facing < 4; ++facing) {
                                const auto* view = catalog->view(asset, static_cast<spaces::Facing>(facing), mirrored);
                                const auto& image = view->image;
                                views.call<void>("push", image.source);
                                val pivot = val::object();
                                pivot.set("x", image.pivot_x);
                                pivot.set("y", image.pivot_y);
                                pivot.set("width", image.width);
                                pivot.set("height", image.height);
                                pivots.call<void>("push", pivot);
                                if (view->shadow) {
                                    val shadow = val::object();
                                    shadow.set("source", view->shadow->source);
                                    shadow.set("x", view->shadow->pivot_x);
                                    shadow.set("y", view->shadow->pivot_y);
                                    shadow.set("width", view->shadow->width);
                                    shadow.set("height", view->shadow->height);
                                    shadows.call<void>("push", shadow);
                                } else {
                                    shadows.call<void>("push", val::null());
                                }
                            }
                            item.set(mirrored ? "mirroredViews" : "views", views);
                            item.set(mirrored ? "mirroredPivots" : "pivots", pivots);
                            item.set(mirrored ? "mirroredShadows" : "shadows", shadows);
                        }
                        assets.call<void>("push", item);
                    }
                    for (const auto& [terrain, material] : catalog->ground) {
                        if (material.wall_finish || !catalog->downloaded(terrain))
                            continue;
                        val item = val::object();
                        item.set("id", static_cast<int>(terrain));
                        item.set("name", material.name);
                        item.set("category", material.category);
                        item.set("categoryName", material.category_name);
                        item.set("pack", material.pack_id);
                        item.set("preview", material.preview.source);
                        item.set("texture",
                                 material.patterns.empty() ? std::string{} : material.patterns.front().texture.source);
                        materials.call<void>("push", item);
                    }
                    for (const auto& [terrain, finish] : catalog->ground) {
                        if (!finish.wall_finish || !catalog->downloaded(terrain))
                            continue;
                        val item = val::object();
                        item.set("id", finish.id);
                        item.set("name", finish.name);
                        item.set("source",
                                 finish.patterns.empty() ? std::string{} : finish.patterns.front().texture.source);
                        wall_finishes.call<void>("push", item);
                    }
                }
            }
            geometry.set("floors", floors);
            geometry.set("maps", maps);
            geometry.set("objects", objects);
            geometry.set("connections", connections);
            geometry.set("monitors", monitors);
            geometry.set("walls", walls);
            geometry.set("wallFinishes", wall_finishes);
            geometry.set("assets", assets);
            geometry.set("materials", materials);
            geometry.set("packs", packs);
            geometry.set("styles", styles);
            geometry.set("monitorDetails", monitor_details);
            val::global("Object").call<val>("assign", editor, geometry);
            if (cacheable) {
                cached_geometry_ = geometry;
                cached_revision_ = render_revision;
            }
            state.set("editor", editor);
            emit("space", state);
            refresh_monitors(active_scene);
        }

        struct SpacePresenceMember {
            std::int64_t id = 0;
            int room = 0;
            bool camera = false;
            bool screen = false;
            bool operator==(const SpacePresenceMember&) const = default;
        };

        struct SpacePresenceSnapshot {
            std::int64_t server = 0;
            std::int64_t channel = 0;
            std::vector<SpacePresenceMember> members;
            bool operator==(const SpacePresenceSnapshot&) const = default;
        };

        void refresh_space_presence(const spaces::Scene* scene) {
            // The live renderer also caches its decoded layout in draft_.
            if (editing_ || !scene || !space_.document()) {
                if (!last_space_presence_)
                    return;
                auto cleared = *last_space_presence_;
                cleared.members.clear();
                if (cleared != *last_space_presence_)
                    emit_space_presence(cleared);
                last_space_presence_.reset();
                return;
            }

            const auto& document = *space_.document();
            const auto global_room = std::ranges::find(document.rooms, true, &spaces::Room::global);
            SpacePresenceSnapshot snapshot{.server = space_.server().value,
                                           .channel = space_.channel().value,
                                           .members = {}};
            for (const auto& occupant : space_.occupants()) {
                const auto room = std::ranges::find(document.rooms, occupant.room_id, &spaces::Room::id);
                std::vector<handlers::ChannelId> eligible;
                if (room != document.rooms.end() && room->voice_channel_id > 0)
                    eligible.push_back(handlers::ChannelId{room->voice_channel_id});
                if (global_room != document.rooms.end() && global_room->voice_channel_id > 0 &&
                    (room == document.rooms.end() || room->id != global_room->id))
                    eligible.push_back(handlers::ChannelId{global_room->voice_channel_id});
                if (eligible.empty() || !listener_.space_member)
                    continue;
                const auto presence = listener_.space_member(space_.server(), occupant.user_id, eligible);
                if (!presence)
                    continue;
                const int voice_room =
                    global_room != document.rooms.end() && presence->channel.value == global_room->voice_channel_id
                        ? global_room->id
                        : occupant.room_id;
                snapshot.members.push_back({occupant.user_id.value, voice_room, presence->camera, presence->screen});
            }
            std::ranges::sort(snapshot.members, {}, &SpacePresenceMember::id);
            if (last_space_presence_ && *last_space_presence_ == snapshot)
                return;
            last_space_presence_ = snapshot;
            emit_space_presence(snapshot);
        }

        static void emit_space_presence(const SpacePresenceSnapshot& snapshot) {
            auto state = val::object();
            state.set("server", std::to_string(snapshot.server));
            state.set("channel", std::to_string(snapshot.channel));
            auto members = val::array();
            for (const auto& member : snapshot.members) {
                auto item = val::object();
                item.set("id", std::to_string(member.id));
                item.set("room", member.room);
                item.set("camera", member.camera);
                item.set("screen", member.screen);
                members.call<void>("push", item);
            }
            state.set("members", members);
            emit("spacePresence", state);
        }

        void refresh_monitors(const spaces::Scene* scene) {
            refresh_space_presence(scene);
            std::vector<spaces::VideoRoute> routes;
            std::vector<spaces::VideoSource> sources;
            std::map<int, Monitor> monitors;
            std::map<std::string, handlers::UserId> users;
            std::map<std::string, const handlers::ActivitySummary*> activities;
            std::map<std::string, std::vector<handlers::UserId>> producers;
            if (scene) {
                for (const auto& room : scene->rooms()) {
                    if (room.voice_channel_id <= 0)
                        continue;

                    const handlers::ChannelId channel{room.voice_channel_id};
                    std::vector<std::int64_t> screen_users =
                        listener_.screens ? listener_.screens(channel) : std::vector<std::int64_t>{};
                    std::ranges::sort(screen_users);
                    screen_users.erase(std::unique(screen_users.begin(), screen_users.end()), screen_users.end());
                    for (const auto user : screen_users) {
                        if (user <= 0)
                            continue;
                        const auto key = "r:" + std::to_string(room.id) + "/u:" + std::to_string(user);
                        sources.push_back({room.id, key, user, false});
                        users.emplace(key, handlers::UserId{user});
                    }

                    const auto available = activity_.availability().find({space_.server(), channel});
                    if (listener_.present && available != activity_.availability().end()) {
                        for (const auto& summary : available->second) {
                            if (!summary.preview || !summary.preview->video.value_or(false))
                                continue;
                            const auto key = "r:" + std::to_string(room.id) + "/a:" + summary.activity_id;
                            auto& candidates = producers[key];
                            for (const auto user : summary.media_user_ids.value_or(summary.participant_user_ids)) {
                                if (listener_.present(channel, user))
                                    candidates.push_back(user);
                            }
                            if (candidates.empty())
                                continue;
                            sources.push_back({room.id, key, 0, true});
                            users.emplace(key, candidates.front());
                            activities.emplace(key, &summary);
                        }
                    }
                    for (const auto& connection : room.connections) {
                        std::vector<int> assigned;
                        for (const int monitor : connection.monitors) {
                            if (!scene->has_screen(monitor))
                                continue;
                            assigned.push_back(monitor);
                            monitors.insert_or_assign(
                                monitor,
                                Monitor{channel, room.id, room.global ? scene->avatar().floor : room.floor, {}});
                        }
                        if (assigned.empty())
                            continue;

                        routes.push_back({room.id,
                                          connection.id,
                                          connection.source == spaces::VideoConnectionSource::Activity
                                              ? spaces::VideoFilter::Activity
                                          : connection.source == spaces::VideoConnectionSource::UserBroadcast
                                              ? spaces::VideoFilter::User
                                              : spaces::VideoFilter::Any,
                                          connection.user_id,
                                          std::move(assigned)});
                    }
                }
            }

            const auto assignments = monitor_router_.update(routes, sources);
            monitor_assignments_.clear();
            val rows = val::array();
            for (const auto& [id, source] : assignments) {
                const auto monitor = monitors.find(id);
                const auto user = users.find(source);
                if (monitor == monitors.end() || user == users.end())
                    continue;
                auto assigned = monitor->second;
                assigned.user = user->second;
                if (const auto it = activities.find(source); it != activities.end()) {
                    assigned.activity = it->second->activity_id;
                    assigned.app = it->second->app_id;
                    assigned.producers = producers.at(source);
                }
                monitor_assignments_.emplace(id, assigned);

                val row = val::object();
                row.set("monitor", id);
                row.set("channel", std::to_string(assigned.channel.value));
                row.set("room", assigned.room);
                row.set("floor", assigned.floor);
                row.set("user", std::to_string(assigned.user.value));
                if (!assigned.activity.empty()) {
                    row.set("activity", assigned.activity);
                    auto candidates = val::array();
                    for (const auto user_id : assigned.producers)
                        candidates.call<void>("push", std::to_string(user_id.value));
                    row.set("producers", candidates);
                }
                rows.call<void>("push", row);
            }

            val state = val::object();
            state.set("channel", std::to_string(space_.channel().value));
            state.set("assignments", rows);
            emit("spaceMonitors", state);
        }

        handlers::RestApi api_;
        account::TokenSession& session_;
        std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        std::string origin_;
        Listener listener_;
        BrowserSocket activity_socket_;
        activities::ActivityService activity_;
        std::map<std::string, AppSession> app_sessions_;
        std::map<std::string, std::string> auto_listen_failed_;
        std::string selected_app_;
        bool auto_listen_ = false;
        BrowserResourceCache resource_cache_;
        spaces::Service space_;
        spaces::VideoRouter monitor_router_;
        std::map<int, Monitor> monitor_assignments_;
        std::optional<SpacePresenceSnapshot> last_space_presence_;
        bool voice_ready_ = false;
        std::string activity_error_;
        bool can_edit_space_ = false;
        bool can_manage_rooms_ = false;
        bool editing_ = false;
        bool dirty_ = false;
        bool room_form_changed_ = false;
        int selected_room_ = 0;
        int selected_object_id_ = 0;
        int redrawing_room_ = 0;
        SpaceRender render_;
        val cached_geometry_ = val::undefined();
        unsigned cached_revision_ = 0;
        int wall_mode_ = 1;
        int camera_orientation_ = 0;
        std::optional<spaces::Scene> draft_;
        spaces::Editor editor_;
        std::string stroke_tool_;
        std::string edit_tool_ = "selectObject";
        bool ended_ = false;
    };

    Rooms::Rooms(handlers::RestApi& api, account::TokenSession& session, std::string api_origin, Listener listener)
        : impl_(std::make_unique<Impl>(api, session, std::move(api_origin), std::move(listener))) {}
    Rooms::~Rooms() = default;
    void Rooms::action(std::string name, std::string id, std::string text) {
        impl_->action(std::move(name), std::move(id), std::move(text));
    }
    void Rooms::set_call(std::uint64_t call, handlers::ServerId server, handlers::ChannelId channel) {
        impl_->set_call(call, server, channel);
    }
    void Rooms::clear_call() { impl_->clear_call(); }
    std::optional<std::string> Rooms::call_path(const std::optional<handlers::SpaceRoomToken>& room) const {
        return impl_->call_path(room);
    }
    void Rooms::set_voice_ready(bool ready) { impl_->set_voice_ready(ready); }
    void Rooms::set_permissions(bool edit_spaces, bool manage_space_rooms) {
        impl_->set_permissions(edit_spaces, manage_space_rooms);
    }
    void Rooms::replace_activities(const std::vector<handlers::ActivityUpdateFrame>& entries) {
        impl_->replace_activities(entries);
    }
    void Rooms::update_activity(const handlers::ActivityUpdateFrame& entry) { impl_->update_activity(entry); }
    void Rooms::space_occupancy(const handlers::SpaceOccupancyFrame& frame) { impl_->space_occupancy(frame); }
    void Rooms::space_updated(const handlers::SpaceUpdatedFrame& frame) { impl_->space_updated(frame); }
    val Rooms::pick_space(val request) const { return impl_->pick_space(request); }
    void Rooms::space_catalog_updated() { impl_->space_catalog_updated(); }
    void Rooms::refresh_monitors() { impl_->refresh_monitors(); }
    std::optional<Rooms::Monitor> Rooms::monitor(int id) const { return impl_->monitor(id); }
    void Rooms::end() { impl_->end(); }
} // namespace driscord::web
