#include "api/spaces/scene/wall_regions.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <tuple>

namespace driscord::spaces {
    namespace {
        constexpr int kOpeningRatio = 4;
        constexpr int kMinimumCoreCells = 4;
        constexpr std::array<int, 4> kDx{0, 1, 0, -1};
        constexpr std::array<int, 4> kDy{-1, 0, 1, 0};

        struct Opening {
            int direction;
            std::vector<int> cells;
        };
        struct Basin {
            int parent;
            int peak_cell;
            int core_cells = 0;
            std::array<int, 2> spans{};
        };
        struct Connection {
            int first, second;
            int saddle = 0;
        };

        class Segmentation {
        public:
            explicit Segmentation(const WallRegionGrid& grid);
            WallRegionResult run();

        private:
            bool inside(int x, int y) const;
            Cell cell(int index) const;
            GridEdge border(int index, int direction) const;
            int root(int basin);
            void connect_cells();
            void measure_openings();
            void measure_clearance();
            void seed_partitions();
            void watershed();
            std::vector<Connection> connections();
            const std::vector<int>& wide_labels(std::pair<int, int> limits);
            bool wide_path(int first, int second);
            void merge_basins(std::span<const Connection> connections);
            std::vector<bool> corridor_cells(std::span<const Connection> connections);
            WallRegionResult regions(std::vector<bool> corridors);

            const WallRegionGrid& grid_;
            int size_;
            std::vector<std::array<int, 4>> next_;
            std::vector<std::array<int, 4>> seed_next_;
            std::vector<std::array<int, 4>> opening_;
            std::vector<Opening> openings_;
            std::vector<int> clearance_;
            std::vector<int> labels_;
            std::vector<Basin> basins_;
            std::vector<bool> weak_cells_;
            std::vector<bool> protected_cells_;
            std::map<std::pair<int, int>, std::vector<int>> wide_components_;
        };

        Segmentation::Segmentation(const WallRegionGrid& grid)
            : grid_(grid)
            , size_(grid.width * grid.height)
            , next_(size_)
            , opening_(size_)
            , clearance_(size_)
            , labels_(size_, -1) {
            for (auto& value : next_) value.fill(-1);
            for (auto& value : opening_) value.fill(-1);
        }

        bool Segmentation::inside(int x, int y) const {
            return x >= 0 && x < grid_.width && y >= 0 && y < grid_.height;
        }
        Cell Segmentation::cell(int index) const {
            return {grid_.origin.x + index % grid_.width, grid_.origin.y + index / grid_.width, grid_.origin.floor};
        }
        GridEdge Segmentation::border(int index, int direction) const {
            auto from = cell(index), to = from;
            switch (direction) {
                case 0:
                    ++to.x;
                    break;
                case 1:
                    ++from.x;
                    ++to.x;
                    ++to.y;
                    break;
                case 2:
                    ++from.y;
                    ++to.x;
                    ++to.y;
                    break;
                case 3:
                    ++to.y;
                    break;
            }
            return {from, to};
        }
        int Segmentation::root(int basin) {
            if (basins_[basin].parent != basin)
                basins_[basin].parent = root(basins_[basin].parent);
            return basins_[basin].parent;
        }

        void Segmentation::connect_cells() {
            std::set<std::tuple<int, int, int>> barriers;
            for (const auto& edge : grid_.barriers) {
                if (edge.from.floor != grid_.origin.floor || edge.to.floor != grid_.origin.floor)
                    continue;
                const auto dx = static_cast<std::int64_t>(edge.to.x) - edge.from.x;
                const auto dy = static_cast<std::int64_t>(edge.to.y) - edge.from.y;
                if (dy == 0 && (dx == 1 || dx == -1))
                    barriers.emplace(std::min(edge.from.x, edge.to.x), edge.from.y, 0);
                else if (dx == 0 && (dy == 1 || dy == -1))
                    barriers.emplace(edge.from.x, std::min(edge.from.y, edge.to.y), 1);
            }

            for (int i = 0; i < size_; ++i) {
                if (grid_.enclosures[i] <= 0)
                    continue;
                for (int direction = 0; direction < 4; ++direction) {
                    const int x = i % grid_.width + kDx[direction], y = i / grid_.width + kDy[direction];
                    if (!inside(x, y))
                        continue;
                    const int target = y * grid_.width + x;
                    if (grid_.enclosures[target] != grid_.enclosures[i])
                        continue;
                    const auto edge = border(i, direction);
                    const int axis = direction % 2 ? 1 : 0;
                    if (!barriers.contains({edge.from.x, edge.from.y, axis}))
                        next_[i][direction] = target;
                }
            }
        }

        void Segmentation::measure_openings() {
            // A perpendicular wall touching a seam terminates an aperture too. Looking at
            // both sides of the seam makes partitions affect width even inside one enclosure.
            for (const int direction : {0, 3}) {
                const int across = direction == 0 ? 1 : 2;
                for (int i = 0; i < size_; ++i) {
                    if (next_[i][direction] < 0 || opening_[i][direction] >= 0)
                        continue;
                    Opening opening{direction, {}};
                    int current = i;
                    while (current >= 0) {
                        const int other = next_[current][direction];
                        if (other < 0 || opening_[current][direction] >= 0)
                            break;
                        const int id = static_cast<int>(openings_.size());
                        opening_[current][direction] = id;
                        opening_[other][(direction + 2) % 4] = id;
                        opening.cells.push_back(current);
                        const int following = next_[current][across];
                        if (following < 0 || next_[other][across] != next_[following][direction])
                            break;
                        current = following;
                    }
                    openings_.push_back(std::move(opening));
                }
            }
        }

        void Segmentation::measure_clearance() {
            std::queue<int> queue;
            for (int i = 0; i < size_; ++i)
                if (grid_.enclosures[i] > 0 && std::ranges::find(next_[i], -1) != next_[i].end()) {
                    clearance_[i] = 1;
                    queue.push(i);
                }
            while (!queue.empty()) {
                const int current = queue.front();
                queue.pop();
                for (const int target : next_[current])
                    if (target >= 0 && !clearance_[target]) {
                        clearance_[target] = clearance_[current] + 2;
                        queue.push(target);
                    }
            }
        }

        void Segmentation::seed_partitions() {
            seed_next_ = next_;
            std::vector<std::array<int, 2>> local_spans(size_);
            for (int i = 0; i < size_; ++i)
                for (int direction = 0; direction < 4; ++direction)
                    if (const int id = opening_[i][direction]; id >= 0) {
                        auto& span = local_spans[i][direction % 2 ? 0 : 1];
                        span = std::max(span, static_cast<int>(openings_[id].cells.size()));
                    }

            std::vector<std::array<bool, 4>> cuts(size_);
            for (int i = 0; i < size_; ++i)
                for (const int direction : {1, 2}) {
                    const int target = next_[i][direction];
                    if (target < 0)
                        continue;
                    const int axis = direction % 2 ? 0 : 1;
                    const int width = static_cast<int>(openings_[opening_[i][direction]].cells.size());
                    if (width * kOpeningRatio <= std::max(local_spans[i][axis], local_spans[target][axis])) {
                        cuts[i][direction] = true;
                        cuts[target][(direction + 2) % 4] = true;
                    }
                }

            std::vector<int> components(size_, -1);
            std::vector<Basin> coarse;
            for (int start = 0; start < size_; ++start) {
                if (grid_.enclosures[start] <= 0 || components[start] >= 0)
                    continue;
                const int id = static_cast<int>(coarse.size());
                Basin component{id, start};
                std::queue<int> queue;
                components[start] = id;
                queue.push(start);
                while (!queue.empty()) {
                    const int current = queue.front();
                    queue.pop();
                    if (clearance_[current] >= 3)
                        ++component.core_cells;
                    for (int axis = 0; axis < 2; ++axis)
                        component.spans[axis] = std::max(component.spans[axis], local_spans[current][axis]);
                    for (int direction = 0; direction < 4; ++direction) {
                        const int target = next_[current][direction];
                        if (target >= 0 && !cuts[current][direction] && components[target] < 0) {
                            components[target] = id;
                            queue.push(target);
                        }
                    }
                }
                coarse.push_back(component);
            }

            // A shallow wide chamber can have its clearance maximum inside the opening.
            // Preserve an abrupt proportional partition as an additional seed boundary,
            // provided both sides really contain a substantial wide chamber. Thin tunnel
            // and dead-end components are left to the ordinary clearance watershed.
            for (int i = 0; i < size_; ++i)
                for (const int direction : {1, 2}) {
                    const int target = next_[i][direction];
                    if (target < 0 || !cuts[i][direction] || components[i] == components[target])
                        continue;
                    const auto& first = coarse[components[i]];
                    const auto& second = coarse[components[target]];
                    const int axis = direction % 2 ? 0 : 1;
                    const int width = static_cast<int>(openings_[opening_[i][direction]].cells.size());
                    if (first.core_cells >= kMinimumCoreCells && second.core_cells >= kMinimumCoreCells &&
                        width * kOpeningRatio <= std::min(first.spans[axis], second.spans[axis])) {
                        seed_next_[i][direction] = -1;
                        seed_next_[target][(direction + 2) % 4] = -1;
                    }
                }
        }

        void Segmentation::watershed() {
            std::vector<int> order;
            for (int i = 0; i < size_; ++i)
                if (grid_.enclosures[i] > 0)
                    order.push_back(i);
            std::ranges::sort(order, [&](int first, int second) {
                return std::pair{-clearance_[first], first} < std::pair{-clearance_[second], second};
            });

            std::vector<bool> visited(size_);
            for (const int start : order) {
                if (visited[start])
                    continue;
                std::vector<int> plateau{start};
                visited[start] = true;
                for (std::size_t cursor = 0; cursor < plateau.size(); ++cursor)
                    for (const int target : seed_next_[plateau[cursor]])
                        if (target >= 0 && !visited[target] && clearance_[target] == clearance_[start]) {
                            visited[target] = true;
                            plateau.push_back(target);
                        }

                // Seed all higher fronts together, then flood the entire equal-height plateau.
                // This prevents scan order from creating maxima or choosing a taper step.
                std::vector<std::pair<int, int>> seeds;
                for (const int current : plateau)
                    for (const int target : seed_next_[current])
                        if (target >= 0 && clearance_[target] > clearance_[current])
                            seeds.emplace_back(labels_[target], current);
                std::ranges::sort(seeds);
                std::queue<int> queue;
                for (const auto& [basin, current] : seeds)
                    if (labels_[current] < 0) {
                        labels_[current] = basin;
                        queue.push(current);
                    }
                if (queue.empty()) {
                    const int basin = static_cast<int>(basins_.size());
                    basins_.push_back({basin, start});
                    labels_[start] = basin;
                    queue.push(start);
                }
                while (!queue.empty()) {
                    const int current = queue.front();
                    queue.pop();
                    for (const int target : seed_next_[current])
                        if (target >= 0 && clearance_[target] == clearance_[start] && labels_[target] < 0) {
                            labels_[target] = labels_[current];
                            queue.push(target);
                        }
                }
            }

            for (int i = 0; i < size_; ++i) {
                if (labels_[i] < 0)
                    continue;
                auto& basin = basins_[labels_[i]];
                if (clearance_[i] >= 3)
                    ++basin.core_cells;
                for (int direction = 0; direction < 4; ++direction)
                    if (const int id = opening_[i][direction]; id >= 0)
                        basin.spans[direction % 2 ? 0 : 1] =
                            std::max(basin.spans[direction % 2 ? 0 : 1], static_cast<int>(openings_[id].cells.size()));
            }
        }

        std::vector<Connection> Segmentation::connections() {
            std::map<std::pair<int, int>, Connection> result;
            for (int i = 0; i < size_; ++i)
                for (const int direction : {1, 2}) {
                    const int target = next_[i][direction];
                    if (target < 0 || labels_[target] == labels_[i])
                        continue;
                    const auto pair = std::minmax(labels_[i], labels_[target]);
                    auto position = result.try_emplace(pair, Connection{pair.first, pair.second}).first;
                    auto& value = position->second;
                    const int saddle = std::min(clearance_[i], clearance_[target]);
                    value.saddle = std::max(value.saddle, saddle);
                }

            std::vector<Connection> ordered;
            for (const auto& [pair, connection] : result) ordered.push_back(connection);
            std::ranges::sort(ordered, [](const auto& first, const auto& second) {
                return std::tuple{-first.saddle, first.first, first.second} <
                       std::tuple{-second.saddle, second.first, second.second};
            });
            return ordered;
        }

        const std::vector<int>& Segmentation::wide_labels(std::pair<int, int> limits) {
            auto found = wide_components_.find(limits);
            if (found == wide_components_.end()) {
                std::vector<int> components(size_, -1);
                int id = 0;
                for (int start = 0; start < size_; ++start) {
                    if (labels_[start] < 0 || components[start] >= 0)
                        continue;
                    std::queue<int> queue;
                    components[start] = id;
                    queue.push(start);
                    while (!queue.empty()) {
                        const int current = queue.front();
                        queue.pop();
                        for (int direction = 0; direction < 4; ++direction) {
                            const int target = next_[current][direction];
                            if (target < 0 || components[target] >= 0)
                                continue;
                            const int width = static_cast<int>(openings_[opening_[current][direction]].cells.size());
                            if (width <= (direction % 2 ? limits.first : limits.second))
                                continue;
                            components[target] = id;
                            queue.push(target);
                        }
                    }
                    ++id;
                }
                found = wide_components_.emplace(limits, std::move(components)).first;
            }
            return found->second;
        }

        bool Segmentation::wide_path(int first, int second) {
            const auto& components = wide_labels({
                std::min(basins_[first].spans[0], basins_[second].spans[0]) / kOpeningRatio,
                std::min(basins_[first].spans[1], basins_[second].spans[1]) / kOpeningRatio,
            });
            return components[basins_[first].peak_cell] == components[basins_[second].peak_cell];
        }

        void Segmentation::merge_basins(std::span<const Connection> connections) {
            std::vector<std::vector<std::pair<int, int>>> neighbors(basins_.size());
            for (const auto& connection : connections) {
                neighbors[connection.first].emplace_back(connection.second, connection.saddle);
                neighbors[connection.second].emplace_back(connection.first, connection.saddle);
            }

            // A small local maximum in a connector belongs to one chamber front. Joining
            // it to every neighbor would silently bridge two substantial chambers.
            std::vector<int> owners(basins_.size(), -1), capacity(basins_.size(), -1);
            std::vector<int> distance(basins_.size(), std::numeric_limits<int>::max());
            std::priority_queue<std::tuple<int, int, int, int>> fronts;
            for (int i = 0; i < static_cast<int>(basins_.size()); ++i)
                if (basins_[i].core_cells >= kMinimumCoreCells) {
                    owners[i] = i;
                    capacity[i] = std::numeric_limits<int>::max();
                    distance[i] = 0;
                    fronts.emplace(capacity[i], 0, -i, i);
                }
            while (!fronts.empty()) {
                const auto [width, negative_distance, negative_owner, current] = fronts.top();
                fronts.pop();
                const int owner = -negative_owner, steps = -negative_distance;
                if (width != capacity[current] || steps != distance[current] || owner != owners[current])
                    continue;
                for (const auto& [target, saddle] : neighbors[current]) {
                    if (basins_[target].core_cells >= kMinimumCoreCells)
                        continue;
                    const int next_width = std::min(width, saddle), next_distance = steps + 1;
                    if (std::tuple{-next_width, next_distance, owner} >=
                        std::tuple{-capacity[target], distance[target], owners[target]})
                        continue;
                    owners[target] = owner;
                    capacity[target] = next_width;
                    distance[target] = next_distance;
                    fronts.emplace(next_width, -next_distance, -owner, target);
                }
            }
            for (int i = 0; i < static_cast<int>(basins_.size()); ++i)
                if (owners[i] >= 0)
                    basins_[i].parent = owners[i];
            weak_cells_.assign(size_, false);
            for (int i = 0; i < size_; ++i)
                if (labels_[i] >= 0)
                    weak_cells_[i] = basins_[labels_[i]].core_cells < kMinimumCoreCells;

            // Decide against immutable local basins before joining any of them. Otherwise
            // a merge can inflate a chamber span and change an identical later opening.
            std::set<std::pair<int, int>> adjacent;
            for (const auto& connection : connections) {
                const int first = root(connection.first), second = root(connection.second);
                if (first != second)
                    adjacent.insert(std::minmax(first, second));
            }
            // Ownership chooses labels only. Every substantial neighbor of a weak pocket
            // still needs comparison with its other neighbors, including a wide bypass
            // that does not pass through the pocket's chosen owner's narrow entrance.
            std::vector<bool> visited(basins_.size());
            for (int start = 0; start < static_cast<int>(basins_.size()); ++start) {
                if (visited[start] || basins_[start].core_cells >= kMinimumCoreCells)
                    continue;
                std::set<int> boundary;
                std::vector<int> component{start};
                visited[start] = true;
                for (std::size_t cursor = 0; cursor < component.size(); ++cursor)
                    for (const auto& neighbor : neighbors[component[cursor]]) {
                        const int target = neighbor.first;
                        if (basins_[target].core_cells >= kMinimumCoreCells)
                            boundary.insert(target);
                        else if (!visited[target]) {
                            visited[target] = true;
                            component.push_back(target);
                        }
                    }
                for (auto first = boundary.begin(); first != boundary.end(); ++first)
                    for (auto second = std::next(first); second != boundary.end(); ++second)
                        adjacent.emplace(*first, *second);
            }
            std::vector<std::pair<int, int>> broad;
            for (const auto& [first, second] : adjacent) {
                const auto& a = basins_[first];
                const auto& b = basins_[second];
                // Check the entire enclosure, rather than one watershed border: a second,
                // wider opening must keep the chambers joined even at a lower saddle.
                if (a.core_cells >= kMinimumCoreCells && b.core_cells >= kMinimumCoreCells && !wide_path(first, second))
                    continue;
                broad.emplace_back(first, second);
            }
            for (const auto& [a, b] : broad) {
                const int first = root(a), second = root(b);
                if (first == second)
                    continue;
                const int retained = std::min(first, second), removed = std::max(first, second);
                basins_[removed].parent = retained;
            }
            // A weak junction that belongs to a broad route between strong chambers must
            // remain on that route. Only neutral weak pockets may fill narrow connectors.
            std::vector<int> affinity(size_, -1);
            protected_cells_.assign(size_, false);
            for (int basin = 0; basin < static_cast<int>(basins_.size()); ++basin) {
                if (basins_[basin].core_cells < kMinimumCoreCells)
                    continue;
                const auto& components = wide_labels({
                    basins_[basin].spans[0] / kOpeningRatio,
                    basins_[basin].spans[1] / kOpeningRatio,
                });
                for (int i = 0; i < size_; ++i) {
                    if (!weak_cells_[i] || components[i] != components[basins_[basin].peak_cell])
                        continue;
                    if (affinity[i] >= 0) {
                        const int first = root(affinity[i]), second = root(basin);
                        basins_[std::max(first, second)].parent = std::min(first, second);
                    }
                    affinity[i] = basin;
                }
            }
            for (int i = 0; i < size_; ++i)
                if (labels_[i] >= 0) {
                    if (affinity[i] >= 0) {
                        labels_[i] = root(affinity[i]);
                        weak_cells_[i] = false;
                        protected_cells_[i] = true;
                    } else
                        labels_[i] = root(labels_[i]);
                }
        }

        std::vector<bool> Segmentation::corridor_cells(std::span<const Connection> connections) {
            std::vector<std::array<int, 2>> limits(basins_.size());
            std::vector<std::array<int, 2>> spans(basins_.size());
            for (auto& span : spans) span.fill(std::numeric_limits<int>::max());
            for (int basin = 0; basin < static_cast<int>(basins_.size()); ++basin)
                if (basins_[basin].core_cells >= kMinimumCoreCells)
                    for (int axis = 0; axis < 2; ++axis)
                        spans[root(basin)][axis] = std::min(spans[root(basin)][axis], basins_[basin].spans[axis]);
            for (const auto& connection : connections) {
                const int first = root(connection.first), second = root(connection.second);
                if (first == second)
                    continue;
                for (int axis = 0; axis < 2; ++axis) {
                    const int limit = std::min(spans[first][axis], spans[second][axis]) / kOpeningRatio;
                    limits[first][axis] = std::max(limits[first][axis], limit);
                    limits[second][axis] = std::max(limits[second][axis], limit);
                }
            }

            std::vector<bool> candidates(size_);
            for (int i = 0; i < size_; ++i) {
                if (labels_[i] < 0 || protected_cells_[i])
                    continue;
                if (weak_cells_[i] && (limits[labels_[i]][0] || limits[labels_[i]][1]))
                    candidates[i] = true;
                int open = 0, narrow = 0;
                for (int direction = 0; direction < 4; ++direction)
                    if (const int id = opening_[i][direction]; id >= 0) {
                        ++open;
                        if (static_cast<int>(openings_[id].cells.size()) <= limits[labels_[i]][direction % 2 ? 0 : 1])
                            ++narrow;
                    }
                if (narrow < 2 && !(open == 1 && narrow == 1))
                    continue;

                candidates[i] = true;
                // Include the whole narrow cross-section, including taper shoulders. The
                // cell on the chamber side of a lone mouth edge remains in its chamber.
                for (int direction = 0; direction < 4; ++direction) {
                    const int id = opening_[i][direction];
                    if (id < 0 ||
                        static_cast<int>(openings_[id].cells.size()) > limits[labels_[i]][direction % 2 ? 0 : 1])
                        continue;
                    const auto& opening = openings_[id];
                    for (const int current : opening.cells) {
                        const int target = direction == opening.direction ? current : next_[current][opening.direction];
                        if (labels_[target] == labels_[i] && !protected_cells_[target])
                            candidates[target] = true;
                    }
                }
            }

            std::vector<bool> result(size_), visited(size_);
            for (int start = 0; start < size_; ++start) {
                if (!candidates[start] || visited[start])
                    continue;
                std::set<int> neighbors;
                std::vector<int> component{start};
                visited[start] = true;
                for (std::size_t cursor = 0; cursor < component.size(); ++cursor)
                    for (const int target : next_[component[cursor]]) {
                        if (target < 0)
                            continue;
                        if (!candidates[target])
                            neighbors.insert(labels_[target]);
                        else if (!visited[target]) {
                            visited[target] = true;
                            component.push_back(target);
                        }
                    }
                if (neighbors.size() >= 2)
                    for (const int current : component) result[current] = true;
            }
            return result;
        }

        WallRegionResult Segmentation::regions(std::vector<bool> corridors) {
            // A narrow terminal sliver left beside a connector belongs to that connector,
            // rather than becoming an extra chamber with no two-dimensional interior.
            std::vector<bool> visited(size_);
            for (int start = 0; start < size_; ++start) {
                if (labels_[start] < 0 || corridors[start] || visited[start])
                    continue;
                int core_cells = 0;
                bool touches_corridor = false;
                std::vector<int> component{start};
                visited[start] = true;
                for (std::size_t cursor = 0; cursor < component.size(); ++cursor) {
                    const int current = component[cursor];
                    if (clearance_[current] >= 3)
                        ++core_cells;
                    for (const int target : next_[current]) {
                        if (target < 0)
                            continue;
                        touches_corridor = touches_corridor || corridors[target];
                        if (!corridors[target] && !visited[target] && labels_[target] == labels_[start]) {
                            visited[target] = true;
                            component.push_back(target);
                        }
                    }
                }
                if (core_cells < kMinimumCoreCells && touches_corridor)
                    for (const int current : component) corridors[current] = true;
            }

            WallRegionResult result;
            result.labels.assign(size_, 0);
            for (int start = 0; start < size_; ++start) {
                if (labels_[start] < 0 || result.labels[start])
                    continue;
                const int id = static_cast<int>(result.regions.size()) + 1;
                WallRegion region{id, corridors[start] ? WallRegionKind::Corridor : WallRegionKind::Chamber, {}};
                std::queue<int> queue;
                result.labels[start] = id;
                queue.push(start);
                while (!queue.empty()) {
                    const int current = queue.front();
                    queue.pop();
                    region.cells.push_back(cell(current));
                    for (const int target : next_[current])
                        if (target >= 0 && !result.labels[target] && corridors[target] == corridors[start] &&
                            (corridors[start] || labels_[target] == labels_[start])) {
                            result.labels[target] = id;
                            queue.push(target);
                        }
                }
                std::ranges::sort(region.cells, {}, [](Cell value) { return std::pair{value.y, value.x}; });
                result.regions.push_back(std::move(region));
            }

            std::map<std::pair<int, int>, std::vector<GridEdge>> portals;
            for (int i = 0; i < size_; ++i)
                for (const int direction : {1, 2}) {
                    const int target = next_[i][direction];
                    if (target >= 0 && result.labels[i] != result.labels[target])
                        portals[std::minmax(result.labels[i], result.labels[target])].push_back(border(i, direction));
                }
            for (auto& [pair, edges] : portals) {
                std::map<std::pair<int, int>, std::vector<int>> vertices;
                for (int i = 0; i < static_cast<int>(edges.size()); ++i) {
                    vertices[{edges[i].from.x, edges[i].from.y}].push_back(i);
                    vertices[{edges[i].to.x, edges[i].to.y}].push_back(i);
                }
                std::vector<bool> visited_edges(edges.size());
                for (int start = 0; start < static_cast<int>(edges.size()); ++start) {
                    if (visited_edges[start])
                        continue;
                    WallRegionPortal portal{{pair.first, pair.second}, {}};
                    std::queue<int> queue;
                    visited_edges[start] = true;
                    queue.push(start);
                    while (!queue.empty()) {
                        const int current = queue.front();
                        queue.pop();
                        portal.edges.push_back(edges[current]);
                        for (const auto vertex : {edges[current].from, edges[current].to})
                            for (const int target : vertices[{vertex.x, vertex.y}])
                                if (!visited_edges[target]) {
                                    visited_edges[target] = true;
                                    queue.push(target);
                                }
                    }
                    result.portals.push_back(std::move(portal));
                }
            }
            return result;
        }

        WallRegionResult Segmentation::run() {
            connect_cells();
            measure_openings();
            measure_clearance();
            seed_partitions();
            watershed();
            const auto adjacent = connections();
            merge_basins(adjacent);
            return regions(corridor_cells(adjacent));
        }
    } // namespace

    WallRegionResult segment_wall_regions(const WallRegionGrid& grid) {
        if (grid.width <= 0 || grid.height <= 0 || static_cast<std::int64_t>(grid.width) * grid.height > 66 * 66 ||
            static_cast<std::size_t>(grid.width * grid.height) != grid.enclosures.size() ||
            static_cast<std::int64_t>(grid.origin.x) + grid.width > std::numeric_limits<int>::max() ||
            static_cast<std::int64_t>(grid.origin.y) + grid.height > std::numeric_limits<int>::max())
            return {};
        return Segmentation(grid).run();
    }
} // namespace driscord::spaces
