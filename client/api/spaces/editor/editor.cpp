#include "api/spaces/editor/editor.hpp"
#include "api/spaces/scene/catalog.hpp"
#include <algorithm>
#include <cmath>

namespace driscord::spaces {
    namespace {
        SceneDocument layout(const Scene& scene) {
            auto result = scene.document();
            result.avatar = result.spawn;
            return result;
        }

        std::optional<FloorBounds> expanded_bounds(const Scene& scene, Cell center, int size) {
            if (!scene.has_floor(center.floor) || center.x < -kMaxOrigin || center.y < -kMaxOrigin ||
                center.x >= kMaxEdge || center.y >= kMaxEdge)
                return {};
            const auto o = scene.origin(center.floor);
            const int w = scene.width(center.floor), h = scene.height(center.floor);
            const int x = center.x - (size - 1) / 2, y = center.y - (size - 1) / 2;
            auto bounds = FloorBounds::from_edges(std::min(o.x, x),
                                                  std::min(o.y, y),
                                                  std::max(o.x + w, x + size),
                                                  std::max(o.y + h, y + size));
            if (!bounds || (bounds->width == w && bounds->height == h))
                return bounds;

            int total = bounds->width * bounds->height;
            for (const int level : scene.floors())
                if (level != center.floor)
                    total += scene.width(level) * scene.height(level);
            return total <= kMaxTiles ? bounds : std::nullopt;
        }

        void trim_floor(Scene& scene, int level) {
            const auto o = scene.origin(level);
            const int w = scene.width(level), h = scene.height(level);
            int l = o.x + w, t = o.y + h, r = o.x, b = o.y;
            const auto include = [&](int x, int y) {
                l = std::min(l, x);
                t = std::min(t, y);
                r = std::max(r, x);
                b = std::max(b, y);
            };
            for (int y = o.y; y < o.y + h; ++y)
                for (int x = o.x; x < o.x + w; ++x)
                    if (scene.active({x, y, level})) {
                        include(x, y);
                        include(x + 1, y + 1);
                    }
            for (const auto& room : scene.rooms())
                if (room.floor == level)
                    for (const auto vertex : room.polygon) include(vertex.x, vertex.y);

            // An empty upper floor still needs an addressable cell.
            if (l >= r || t >= b) {
                l = o.x;
                t = o.y;
                r = l + 1;
                b = t + 1;
            }
            l = std::min(l, kMaxOrigin);
            t = std::min(t, kMaxOrigin);
            if (r - l != w || b - t != h) {
                // Validation keeps the existing grid if a supported feature would be clipped.
                (void) scene.resize_floor_bounds(level, {{l, t}, r - l, b - t}, false);
            }
        }
    } // namespace

    std::vector<Cell> brush_cells(const Scene& scene, Cell center, int size, bool extend) {
        size = std::clamp(size, 1, 8);
        if (!scene.has_floor(center.floor))
            return {};
        const auto origin = scene.origin(center.floor);
        const int right = origin.x + scene.width(center.floor), bottom = origin.y + scene.height(center.floor);
        if (extend ? !expanded_bounds(scene, center, size)
                   : (center.x < origin.x || center.y < origin.y || center.x >= right || center.y >= bottom))
            return {};

        const int offset = (size - 1) / 2;
        const int left = center.x - offset, top = center.y - offset;
        std::vector<Cell> cells;
        cells.reserve(size * size);
        for (int y = top; y < top + size; ++y)
            for (int x = left; x < left + size; ++x)
                if (extend || (x >= origin.x && y >= origin.y && x < right && y < bottom))
                    cells.push_back({x, y, center.floor});
        return cells;
    }
    std::vector<Cell> floor_extension_cells(const Scene& scene, int floor) {
        if (!scene.has_floor(floor))
            return {};
        const auto origin = scene.origin(floor);
        const int right = origin.x + scene.width(floor), bottom = origin.y + scene.height(floor);
        std::vector<Cell> cells;
        const auto append = [&](int x, int y) {
            const Cell cell{x, y, floor};
            if (expanded_bounds(scene, cell, 1))
                cells.push_back(cell);
        };
        for (int x = origin.x - 1; x <= right; ++x) {
            append(x, origin.y - 1);
            append(x, bottom);
        }
        for (int y = origin.y; y < bottom; ++y) {
            append(origin.x - 1, y);
            append(right, y);
        }
        return cells;
    }

    void Editor::reset_history(const Scene& scene) {
        current_ = layout(scene);
        undo_.clear();
        redo_.clear();
    }
    void Editor::reset(const Scene& scene) {
        reset_history(scene);
        visited_.clear();
        last_.reset();
        wall_.reset();
        stroking_ = false;
    }
    void Editor::record(const Scene& scene) {
        if (stroking_)
            return;
        auto next = layout(scene);
        if (!current_) {
            current_ = std::move(next);
            return;
        }
        if (*current_ == next)
            return;
        auto forward = difference(*current_, next);
        if (forward.empty()) {
            current_ = std::move(next);
            return;
        }
        undo_.push_back({difference(next, *current_), std::move(forward)});
        if (undo_.size() > 64)
            undo_.erase(undo_.begin());
        current_ = std::move(next);
        redo_.clear();
    }
    bool Editor::can_undo() const { return !stroking_ && !undo_.empty(); }
    bool Editor::can_redo() const { return !stroking_ && !redo_.empty(); }
    std::expected<void, Error> Editor::restore(Scene& scene, const Changes& changes, std::span<const Cell> occupied) {
        auto updated = apply_changes(scene.document(), changes);
        if (!updated)
            return std::unexpected(updated.error());
        auto document = std::move(*updated);
        document.catalog = scene.catalog();
        document.avatar = scene.avatar();
        auto checked = Scene::from_document(document);
        if (!checked)
            return std::unexpected(checked.error());
        for (const auto cell : occupied)
            if (!checked->free_cell(cell))
                return std::unexpected(Error::Occupied);
        return scene.restore_document(std::move(document));
    }
    std::expected<void, Error> Editor::undo(Scene& scene, std::span<const Cell> occupied) {
        if (!can_undo())
            return std::unexpected(Error::InvalidDocument);
        auto result = restore(scene, undo_.back().undo, occupied);
        if (!result)
            return result;
        redo_.push_back(std::move(undo_.back()));
        current_ = layout(scene);
        undo_.pop_back();
        return {};
    }
    std::expected<void, Error> Editor::redo(Scene& scene, std::span<const Cell> occupied) {
        if (!can_redo())
            return std::unexpected(Error::InvalidDocument);
        auto result = restore(scene, redo_.back().redo, occupied);
        if (!result)
            return result;
        undo_.push_back(std::move(redo_.back()));
        current_ = layout(scene);
        redo_.pop_back();
        return {};
    }
    void Editor::begin_stroke(Scene& scene, Brush brush) {
        end_stroke(scene);
        record(scene);
        brush_ = brush;
        brush_.size = std::clamp(brush.size, 1, 8);
        brush_.elevation = std::clamp(brush.elevation, -4, 4);
        stroking_ = true;
        visited_.clear();
        last_.reset();
    }
    bool Editor::stroking() const { return stroking_; }
    void Editor::end_stroke(Scene& scene) {
        if (stroking_ && brush_.action == BrushAction::Remove) {
            std::optional<int> last_floor;
            for (const auto& key : visited_) {
                const int floor = std::get<0>(key);
                if (last_floor != floor && scene.has_floor(floor))
                    trim_floor(scene, floor);
                last_floor = floor;
            }
        }
        stroking_ = false;
        visited_.clear();
        last_.reset();
        wall_.reset();
        record(scene);
    }
    std::expected<int, Error> Editor::draw_wall(Scene& scene, Cell target, int axis, std::string_view finish) {
        if ((axis != 0 && axis != 1) || !scene.has_floor(target.floor))
            return std::unexpected(Error::InvalidDocument);
        const auto origin = scene.origin(target.floor);
        const bool alongX = axis == 0;
        if (target.x < origin.x || target.y < origin.y ||
            target.x > origin.x + scene.width(target.floor) - int(alongX) ||
            target.y > origin.y + scene.height(target.floor) - int(!alongX))
            return std::unexpected(Error::Outside);
        Cell at = target;
        auto& along = alongX ? at.x : at.y;
        const int end = along;
        if (wall_) {
            const auto previous = wall_->last;
            if (axis != wall_->axis || target.floor != previous.floor ||
                (alongX ? target.y != previous.y : target.x != previous.x))
                return std::unexpected(Error::InvalidDocument);
            along = alongX ? previous.x : previous.y;
            if (along == end)
                return 0;
            along += along < end ? 1 : -1;
        }
        if (const auto catalog = scene.catalog();
            catalog && !std::ranges::any_of(catalog->ground, [&](const auto& entry) {
                return entry.second.wall_finish && entry.second.id == finish && catalog->downloaded(entry.first);
            }))
            return std::unexpected(Error::Incompatible);
        if (stroking_)
            wall_ = WallStroke{target, axis};
        int added = 0;
        std::optional<Error> error;
        for (const int step = along <= end ? 1 : -1;; along += step) {
            if (std::ranges::none_of(scene.walls(),
                                     [&](const Wall& wall) { return wall.cell == at && wall.axis == axis; })) {
                const auto result = scene.add_wall(at, axis, std::string(finish));
                if (result)
                    added = *result;
                else
                    error = result.error();
            }
            if (along == end)
                break;
        }
        if (!added && error)
            return std::unexpected(*error);
        return added;
    }
    std::expected<int, Error> Editor::sample(Scene& scene, Cell center, std::span<const Cell> occupied) {
        if (!stroking_)
            return std::unexpected(Error::InvalidDocument);
        const auto origin = scene.origin(center.floor);
        if (brush_.action == BrushAction::Paint || brush_.action == BrushAction::Add) {
            const auto bounds = expanded_bounds(scene, center, brush_.size);
            if (!bounds)
                return std::unexpected(Error::Outside);
            if (!scene.has_terrain(brush_.terrain))
                return std::unexpected(Error::InvalidDocument);
            // Grow once for the complete interpolated segment. Gaps remain inactive.
            if (bounds->width != scene.width(center.floor) || bounds->height != scene.height(center.floor)) {
                if (auto result = scene.resize_floor_bounds(center.floor, *bounds, false); !result)
                    return std::unexpected(result.error());
            }
        } else if (!scene.has_floor(center.floor) || center.x < origin.x || center.y < origin.y ||
                   center.x >= origin.x + scene.width(center.floor) ||
                   center.y >= origin.y + scene.height(center.floor))
            return std::unexpected(Error::Outside);
        const auto from = last_ && last_->floor == center.floor ? *last_ : center;
        last_ = center;
        const int count = std::max(std::abs(center.x - from.x), std::abs(center.y - from.y));
        int changed = 0;
        std::optional<Error> error;
        for (int i = 0; i <= count; ++i) {
            const double t = count ? static_cast<double>(i) / count : 1;
            const Cell at{static_cast<int>(std::round(from.x + (center.x - from.x) * t)),
                          static_cast<int>(std::round(from.y + (center.y - from.y) * t)),
                          center.floor};
            auto result = stamp(scene, at, occupied);
            if (result)
                changed += *result;
            else
                error = result.error();
        }
        if (!changed && error)
            return std::unexpected(*error);
        return changed;
    }
    std::expected<int, Error> Editor::stamp(Scene& scene, Cell center, std::span<const Cell> occupied) {
        std::vector<TileChange> changes;
        const auto origin = scene.origin(center.floor);
        const int width = scene.width(center.floor), height = scene.height(center.floor);
        auto cells = brush_cells(scene, center, brush_.size);
        if (brush_.action == BrushAction::Style)
            return scene.paint_style(cells, brush_.look);
        if (brush_.touch_objects && (brush_.action == BrushAction::Raise || brush_.action == BrushAction::Lower ||
                                     brush_.action == BrushAction::Level)) {
            std::set<std::tuple<int, int, int>> included;
            for (const auto cell : cells) included.insert({cell.floor, cell.x, cell.y});
            for (const auto& object : scene.objects()) {
                const auto footprint = scene.footprint(object);
                if (!std::ranges::any_of(footprint, [&included](Cell cell) {
                        return included.contains({cell.floor, cell.x, cell.y});
                    }))
                    continue;
                for (const auto cell : footprint)
                    if (included.insert({cell.floor, cell.x, cell.y}).second)
                        cells.push_back(cell);
            }
        }
        std::vector<Cell> affected;
        for (const auto cell : cells) {
            const auto key = std::tuple{cell.floor, cell.x, cell.y};
            if (visited_.contains(key) || cell.x < origin.x || cell.y < origin.y || cell.x >= origin.x + width ||
                cell.y >= origin.y + height)
                continue;
            if (!brush_.touch_objects) {
                bool item = false;
                for (const auto& object : scene.objects()) {
                    const auto footprint = scene.footprint(object);
                    if (std::ranges::find(footprint, cell) != footprint.end()) {
                        item = true;
                        break;
                    }
                }
                if (item)
                    continue;
            }
            if (brush_.action == BrushAction::Remove && (cell == scene.avatar() || cell == scene.spawn() ||
                                                         std::ranges::find(occupied, cell) != occupied.end()))
                continue;
            auto tile = scene.tile(cell);
            if (tile.active && brush_.action == BrushAction::Add)
                continue;
            if (!tile.active && brush_.action != BrushAction::Add && brush_.action != BrushAction::Paint)
                continue;
            const auto before = tile;
            switch (brush_.action) {
                case BrushAction::Paint:
                    tile.active = true;
                    tile.terrain = brush_.terrain;
                    break;
                case BrushAction::Add:
                    tile.active = true;
                    tile.terrain = brush_.terrain;
                    break;
                case BrushAction::Style:
                    break;
                case BrushAction::Remove:
                    tile.style.clear();
                    tile.active = false;
                    break;
                case BrushAction::Raise:
                    tile.elevation = std::min(4, tile.elevation + 1);
                    break;
                case BrushAction::Lower:
                    tile.elevation = std::max(-4, tile.elevation - 1);
                    break;
                case BrushAction::Level:
                    tile.elevation = brush_.elevation;
                    break;
            }
            if (tile != before) {
                affected.push_back(cell);
                changes.push_back({cell, tile});
            }
        }
        if (affected.empty())
            return 0;
        // Validate the whole stamp so an object's complete support can move together.
        auto result = scene.apply_tiles(changes, occupied);
        if (!result)
            return std::unexpected(result.error());
        for (const auto cell : affected) visited_.insert({cell.floor, cell.x, cell.y});
        return static_cast<int>(affected.size());
    }
} // namespace driscord::spaces
