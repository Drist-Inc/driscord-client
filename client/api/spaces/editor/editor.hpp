#pragma once
#include "api/spaces/scene/changes.hpp"
#include "api/spaces/scene/scene.hpp"
#include <optional>
#include <set>
#include <tuple>

namespace driscord::spaces {
    enum class BrushAction
    {
        Paint,
        Add,
        Remove,
        Raise,
        Lower,
        Level,
        Style
    };
    struct Brush {
        BrushAction action = BrushAction::Paint;
        Terrain terrain = Terrain::Grass;
        int size = 1;
        int elevation = 0;
        bool touch_objects = false;
        StyleBrush look{};
    };
    [[nodiscard]] std::vector<Cell> brush_cells(const Scene&, Cell center, int size, bool extend = false);
    [[nodiscard]] std::vector<Cell> floor_extension_cells(const Scene&, int floor);
    struct WallStroke {
        Cell last;
        int axis;
    };
    class Editor {
    public:
        void reset(const Scene& scene);
        void reset_history(const Scene& scene);
        void record(const Scene& scene);
        [[nodiscard]] bool can_undo() const;
        [[nodiscard]] bool can_redo() const;
        [[nodiscard]] std::expected<void, Error> undo(Scene& scene, std::span<const Cell> occupied = {});
        [[nodiscard]] std::expected<void, Error> redo(Scene& scene, std::span<const Cell> occupied = {});
        void begin_stroke(Scene& scene, Brush brush);
        [[nodiscard]] bool stroking() const;
        [[nodiscard]] std::expected<int, Error> sample(Scene& scene, Cell center, std::span<const Cell> occupied = {});
        [[nodiscard]] std::optional<WallStroke> wall_stroke() const { return wall_; }
        // Returns the last newly added wall id, or zero when every edge already exists.
        [[nodiscard]] std::expected<int, Error> draw_wall(Scene&, Cell target, int axis, std::string_view finish);
        void end_stroke(Scene& scene);

    private:
        [[nodiscard]] std::expected<void, Error>
        restore(Scene& scene, const Changes& changes, std::span<const Cell> occupied);
        [[nodiscard]] std::expected<int, Error> stamp(Scene& scene, Cell center, std::span<const Cell> occupied);
        std::optional<SceneDocument> current_;
        struct Entry {
            Changes undo, redo;
        };
        std::vector<Entry> undo_, redo_;
        bool stroking_ = false;
        Brush brush_;
        std::optional<Cell> last_;
        std::optional<WallStroke> wall_;
        std::set<std::tuple<int, int, int>> visited_;
    };
} // namespace driscord::spaces
