#pragma once

#include "api/gen/operations.hpp"
#include "api/spaces/editor/rebase.hpp"
#include "api/spaces/scene/movement.hpp"
#include "api/spaces/scene/scene.hpp"
#include "api/spaces/session/resources.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace driscord::spaces {
    struct Occupant {
        handlers::UserId user_id;
        Cell cell;
        int room_id = 0;
        handlers::VoiceMode voice = handlers::VoiceMode::Active;
    };

    class Service {
    public:
        enum class Phase
        {
            Closed,
            Loading,
            Entering,
            Ready,
            Saving,
            Failed,
            Ended
        };
        enum class LayoutChange
        {
            Refreshed,
            Reloaded,
            Saved
        };
        struct Listener {
            std::function<void()> changed;
            std::function<void(const SceneDocument&, LayoutChange)> layout;
            std::function<void(const Motion&)> movement;
            std::function<void(const std::string&)> failed;
            std::function<void(std::shared_ptr<const Catalog>)> resources;
            std::function<DraftState(const SceneDocument&, const SceneDocument&, int&)> reconcile{};
            std::function<std::optional<SceneDocument>()> draft{};
            std::function<bool()> editing_canvas{};
            std::function<void(std::chrono::milliseconds, std::function<void()>)> retry_after{};
            std::function<bool()> refresh_deferred{};
            std::function<void()> restored{};
        };
        Service(handlers::UserId self, handlers::RestApi rest, Listener listener, ResourceCache& cache);
        ~Service();
        Service(const Service&) = delete;
        Service& operator=(const Service&) = delete;
        void open(handlers::ServerId server,
                  handlers::ChannelId channel,
                  std::optional<handlers::SpaceRoomTarget> target = std::nullopt);
        void enter(handlers::ServerId server, handlers::ChannelId channel);
        void leave();
        void refresh();
        void reload();
        void save(SceneDocument document, std::optional<int> room = std::nullopt);
        [[nodiscard]] bool editing_during_save() const;
        [[nodiscard]] bool conflict() const;
        void stroke_finished();
        void rotate_draft(SceneDocument document,
                          int object,
                          std::function<void(std::expected<SceneDocument, std::string>)> done);
        void download_catalog(std::string pack = "preview-version");
        [[nodiscard]] bool resources_busy() const;
        [[nodiscard]] bool resources_failed() const;
        [[nodiscard]] Resources::Phase resource_phase() const;
        [[nodiscard]] std::size_t resource_completed() const;
        [[nodiscard]] std::size_t resource_total() const;
        void move(Cell cell);
        void set_movement_mode(MovementMode mode);
        void stop_movement();
        void advance_movement(MovementClock::time_point now = MovementClock::now());
        [[nodiscard]] bool moving() const;
        [[nodiscard]] std::optional<Cell> movement_target() const { return navigator_.target(); }
        void heartbeat();
        void set_voice(handlers::VoiceMode voice);
        void update(const handlers::SpaceOccupancyFrame& frame);
        void invalidate(const handlers::SpaceUpdatedFrame& frame);
        void end();
        [[nodiscard]] Phase phase() const;
        [[nodiscard]] const std::string& error() const;
        [[nodiscard]] handlers::ServerId server() const;
        [[nodiscard]] handlers::ChannelId channel() const;
        [[nodiscard]] std::int64_t revision() const;
        [[nodiscard]] const std::optional<SceneDocument>& document() const;
        [[nodiscard]] const std::vector<Occupant>& occupants() const;
        [[nodiscard]] std::optional<int> self_room_id() const;

    private:
        enum class Problem
        {
            General,
            Entry,
            Resources
        };
        Problem problem_ = Problem::General;
        enum class LayoutState
        {
            Current,
            SaveFailed,
            Conflict
        };
        LayoutState layout_state_ = LayoutState::Current;
        void changed();
        void reset_scene_state();
        void problem(std::string message, Problem kind = Problem::General);
        void hold_failed_save();
        void drain();
        void request_leave();
        void request_entry();
        void request_heartbeat();
        bool retry_presence(const api::Failure& failure);
        void schedule_retry(int status, int retry_after = 0);
        void presence_lost();
        void request_occupancy_snapshot();
        void request_move();
        void load(bool reload = false);
        static constexpr auto conflict_message =
            "This Space changed while you edited it. Your draft is kept. Reload (discard edits) before saving again.";
        struct SaveIntent {
            std::optional<int> room;
            bool retry = false;
            bool stroking = false;
        };
        void submit(SceneDocument document, SaveIntent intent);
        void save_changes(SceneDocument document, SaveIntent intent);
        void publish_layout(const SceneDocument* base, LayoutChange change);
        void continue_save();
        std::optional<SceneDocument> submitted_;
        std::optional<SaveIntent> continuation_;
        void recover_occupancy();
        void apply_occupancy(const handlers::SpaceOccupancy& snapshot);
        void set_navigation(const std::vector<handlers::SpaceNavigationFloor>& masks);
        void load_resources(bool reload);
        enum class ResourceLoad
        {
            Layout,
            EditorLayout,
            Catalog
        };
        void request_resources(ResourceLoad kind);
        void accept_resources(ResourceLoad kind, std::expected<ResourceSnapshot, std::string> reply);
        void occupancy(const handlers::SpaceOccupancy& snapshot, std::optional<MoveStep> accepted = std::nullopt);
        const handlers::UserId self_;
        handlers::RestApi rest_;
        Resources resources_;
        std::string requested_pack_ = "preview-version";
        LayoutChange resource_change_ = LayoutChange::Refreshed;
        const Listener listener_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        Phase phase_ = Phase::Closed;
        std::string error_;
        handlers::ServerId server_{};
        handlers::ChannelId channel_{};
        handlers::ServerId entered_server_{};
        handlers::ChannelId entered_channel_{};
        std::uint64_t generation_ = 0;
        std::uint64_t load_request_ = 0;
        std::uint64_t mutation_request_ = 0;
        std::uint64_t mutation_serial_ = 0;
        std::uint64_t save_request_ = 0;
        std::uint64_t rotation_request_ = 0;
        std::int64_t revision_ = 0;
        std::int64_t occupancy_revision_ = 0;
        std::optional<SceneDocument> document_;
        std::vector<Occupant> occupants_;
        Navigator navigator_;
        std::vector<NavigationFloor> navigation_;
        bool recovering_occupancy_ = false;
        std::optional<Scene> movement_scene_;
        std::int64_t movement_revision_ = -1;
        std::uint64_t movement_goal_ = 0;
        int movement_retries_ = 0;
        bool movement_reload_ = false;
        bool movement_snapshot_ = false;
        MoveKind pending_kind_ = MoveKind::Teleport;
        std::optional<Cell> pending_move_;
        std::optional<handlers::SpaceRoomTarget> pending_target_;
        std::int64_t wanted_revision_ = 0;
        enum class Snapshot
        {
            None,
            Refresh,
            Restore
        };
        Snapshot snapshot_ = Snapshot::None;
        std::size_t retry_attempt_ = 0;
        bool retry_pending_ = false;
        bool pending_heartbeat_ = false;
        handlers::VoiceMode voice_ = handlers::VoiceMode::Active;
        bool pending_load_ = false;
        bool reload_requested_ = false;
        bool reenter_ = false;
    };
} // namespace driscord::spaces
