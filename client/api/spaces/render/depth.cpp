#include "api/spaces/render/depth.hpp"
#include "api/spaces/scene/coordinates.hpp"
#include <algorithm>
#include <cmath>
#include <set>

namespace driscord::spaces::render {
    DepthMask DepthMask::groundTop() const {
        if (isNull() || width < 2 || height < width / 2)
            return {};
        const int side = width / 2;
        DepthMask top{side, side, std::vector<std::uint32_t>(std::size_t(side) * side)};
        // A texel centre falls between projected samples. Keep ground
        // under partial wall edges so adjacent tiles meet when scaled.
        for (int v = 0; v < side; ++v)
            for (int u = 0; u < side; ++u) {
                const int x = side + u - v, y = (u + v + 1) * kTileHeight / kTileWidth;
                top.pixels[v * side + u] = std::max(pixels[y * width + x - 1], pixels[y * width + x]);
            }
        return top;
    }

    namespace {
        constexpr int kBinSize = 64;
        constexpr double kDepthPrecision = 1.0 / 16;
        constexpr int kDepthZero = 1 << 21;
        constexpr int kDepthMarker = 0x80;
        constexpr int kDepthMarkerMask = 0xc0;

        // Surface callbacks own their triangles and may also sample alpha or sprites.
        // Share triangle runs only within this block of one mask row, on the calling thread.
        struct MaskScanline;
        thread_local MaskScanline* currentLine = nullptr;
        struct MaskScanline {
            static constexpr int kLength = 64;
            struct Run {
                std::span<const DepthFace> faces;
                std::array<double, kLength> depths;
            };
            Run runs[2];
            ScreenPoint first, point;
            int index, count;
            MaskScanline* previous = currentLine;

            MaskScanline(ScreenPoint start, int length)
                : first(start)
                , count(length) {
                currentLine = this;
            }
            ~MaskScanline() { currentLine = previous; }
        };

        int depthBin(double value) { return static_cast<int>(std::floor(value / kBinSize)); }

        auto rank(double depth, DepthKey key) {
            return std::tuple{std::llround(depth / kDepthPrecision), key.kind, key.id};
        }

        std::optional<DepthKey> screenHost(DepthKey key) {
            if (key.kind != DepthKind::Screen)
                return {};
            return DepthKey{key.floor, DepthKind::Object, key.id / kDepthScreensPerObject};
        }
    } // namespace

    double viewDepth(driscord::spaces::Position position, driscord::spaces::Facing camera) {
        const auto view = driscord::spaces::rotated(position, camera);
        return view.x + view.y + 2.0 * view.z;
    }

    // The projected triangle and its depth gradients are immutable.
    // Compute the edge vectors once, even when a wall moves in front of it.
    DepthFace::DepthFace(DepthPoint origin, DepthPoint b, DepthPoint c)
        : origin_(origin)
        , ab_{{b.pixel.x - origin.pixel.x, b.pixel.y - origin.pixel.y}, b.depth - origin.depth}
        , ac_{{c.pixel.x - origin.pixel.x, c.pixel.y - origin.pixel.y}, c.depth - origin.depth}
        , area_(ab_.pixel.x * ac_.pixel.y - ab_.pixel.y * ac_.pixel.x)
        , inv_area_(area_ == 0 ? 0 : 1.0 / area_) {}

    double DepthFace::at(ScreenPoint point) const {
        if (area_ == 0)
            return kEmptyDepth;
        const double x = point.x - origin_.pixel.x, y = point.y - origin_.pixel.y;
        const double u = (x * ac_.pixel.y - y * ac_.pixel.x) / area_;
        const double v = (ab_.pixel.x * y - ab_.pixel.y * x) / area_;
        if (u < 0 || v < 0 || u + v > 1)
            return kEmptyDepth;
        return origin_.depth + ab_.depth * u + ac_.depth * v;
    }

    void DepthFace::scanline(ScreenPoint first, std::span<double> depths) const {
        const double x = first.x - origin_.pixel.x, y = first.y - origin_.pixel.y;
        constexpr double step = 1.0 / kDepthSamplesPerPixel;
        if (area_ == 0 || y < std::min({0., ab_.pixel.y, ac_.pixel.y}) ||
            y > std::max({0., ab_.pixel.y, ac_.pixel.y}) || x > std::max({0., ab_.pixel.x, ac_.pixel.x}) ||
            x + depths.size() * step < std::min({0., ab_.pixel.x, ac_.pixel.x}))
            return;
        if (std::abs(inv_area_) > 1e3) {
            for (std::size_t i = 0; i < depths.size(); ++i)
                depths[i] = std::max(depths[i], at({first.x + i * step, first.y}));
            return;
        }
        const double du = ac_.pixel.y * step * inv_area_, dv = -ab_.pixel.y * step * inv_area_;
        double u = (x * ac_.pixel.y - y * ac_.pixel.x) * inv_area_;
        double v = (ab_.pixel.x * y - ab_.pixel.y * x) * inv_area_;
        constexpr double epsilon = 1e-6;
        constexpr double rankEpsilon = 1e-3;
        for (std::size_t i = 0; i < depths.size(); ++i, u += du, v += dv) {
            if (u < -epsilon || v < -epsilon || u + v > 1 + epsilon)
                continue;
            double depth = origin_.depth + ab_.depth * u + ac_.depth * v;
            // Keep the scalar inclusion and rounding rules at shared edges and half ranks.
            const double scaled = depth / kDepthPrecision;
            if (u < epsilon || v < epsilon || u + v > 1 - epsilon ||
                std::abs(scaled - std::nearbyint(scaled)) > .5 - rankEpsilon)
                depth = at({first.x + i * step, first.y});
            depths[i] = std::max(depths[i], depth);
        }
    }

    void appendDepthQuad(std::vector<DepthFace>& faces, const std::array<DepthPoint, 4>& q) {
        faces.emplace_back(q[0], q[1], q[2]);
        faces.emplace_back(q[0], q[2], q[3]);
    }

    double faceDepth(std::span<const DepthFace> faces, ScreenPoint point) {
        if (auto* line = currentLine; line && !faces.empty() && point.x == line->point.x && point.y == line->point.y) {
            for (auto& run : line->runs) {
                if (run.faces.empty()) {
                    run.faces = faces;
                    auto depths = std::span(run.depths).first(line->count);
                    std::ranges::fill(depths, kEmptyDepth);
                    for (const auto& face : faces) face.scanline(line->first, depths);
                }
                if (run.faces.data() == faces.data() && run.faces.size() == faces.size())
                    return run.depths[line->index];
            }
        }
        double depth = kEmptyDepth;
        for (const auto& face : faces) depth = std::max(depth, face.at(point));
        return depth;
    }

    double spritePixelDepth(std::uint32_t pixel, double anchor, double fallback) {
        if (!(pixel >> 24))
            return kEmptyDepth;
        if (((pixel & 255) & kDepthMarkerMask) != kDepthMarker)
            return fallback;
        const int sample =
            (((pixel & 255) & ~kDepthMarkerMask) << 16) | (((pixel >> 16) & 255) << 8) | ((pixel >> 8) & 255);
        return anchor + (sample - kDepthZero) * kDepthPrecision;
    }

    std::size_t SpaceDepth::Hash::operator()(DepthKey key) const noexcept {
        return std::hash<std::int64_t>{}(key.id) ^ (std::size_t(key.floor) * 73856093u) ^
               (std::size_t(key.kind) * 19349663u);
    }

    std::size_t SpaceDepth::Hash::operator()(Bin bin) const noexcept {
        const auto [floor, x, y] = bin;
        return (std::size_t(floor) * 73856093u) ^ (std::size_t(x) * 19349663u) ^ (std::size_t(y) * 83492791u);
    }

    SpaceDepth::SpaceDepth(ConflictPolicy conflicts)
        : m_conflicts(std::move(conflicts)) {}

    void SpaceDepth::add(DepthSurface surface) {
        if (surface.bounds.isEmpty())
            return;
        const auto key = surface.key;
        const auto bounds = surface.bounds;
        m_surfaces.emplace(key, std::move(surface));
        for (int y = depthBin(bounds.top()); y <= depthBin(bounds.bottom()); ++y)
            for (int x = depthBin(bounds.left()); x <= depthBin(bounds.right()); ++x)
                m_bins[{key.floor, x, y}].push_back(key);
    }

    std::set<DepthKey> SpaceDepth::updateCutaways(std::span<const DepthSurface> walls,
                                                  const std::function<bool(int)>& objectOpaque) {
        // A cutaway only changes wall profiles and mounted objects' opacity.
        // Visit both the old and new bounds, including removed door leaves.
        std::set<DepthKey> dirty;
        const auto affected = [&](const DepthSurface& blocker, bool remove) {
            const auto& bounds = blocker.bounds;
            for (int y = depthBin(bounds.top()); y <= depthBin(bounds.bottom()); ++y)
                for (int x = depthBin(bounds.left()); x <= depthBin(bounds.right()); ++x) {
                    const auto bin = m_bins.find({blocker.key.floor, x, y});
                    if (bin == m_bins.end())
                        continue;
                    for (const auto key : bin->second) {
                        const auto& target = m_surfaces.at(key);
                        if (target.layer >= blocker.layer && bounds.intersects(target.bounds) &&
                            (!m_conflicts || m_conflicts(key, blocker.key)))
                            dirty.insert(key);
                    }
                    if (remove) {
                        std::erase(bin->second, blocker.key);
                        if (bin->second.empty())
                            m_bins.erase(bin);
                    }
                }
        };
        std::map<DepthKey, const DepthSurface*> pending;
        for (const auto& wall : walls) pending.emplace(wall.key, &wall);
        for (auto it = m_surfaces.begin(); it != m_surfaces.end();) {
            auto& [key, surface] = *it;
            if (key.kind == DepthKind::Wall) {
                const auto next = pending.find(key);
                if (next != pending.end() && !surface.wallProfile.empty() &&
                    next->second->wallProfile == surface.wallProfile && next->second->bounds == surface.bounds &&
                    next->second->layer == surface.layer) {
                    pending.erase(next);
                } else {
                    dirty.insert(key);
                    affected(surface, true);
                    it = m_surfaces.erase(it);
                    continue;
                }
            } else if (key.kind == DepthKind::Object) {
                const bool opaque = objectOpaque(static_cast<int>(key.id));
                if (surface.opaque != opaque) {
                    affected(surface, false);
                    surface.opaque = opaque;
                }
            }
            ++it;
        }
        for (const auto& [key, wall] : pending) {
            add(*wall);
            dirty.insert(key);
            affected(*wall, false);
        }
        return dirty;
    }

    const DepthSurface* SpaceDepth::surface(DepthKey key) const {
        const auto found = m_surfaces.find(key);
        return found == m_surfaces.end() ? nullptr : &found->second;
    }

    std::optional<DepthKey>
    SpaceDepth::hit(int floor, ScreenPoint point, HitMode mode, std::optional<DepthKey> excluded) const {
        if (!std::isfinite(point.x) || !std::isfinite(point.y))
            return {};
        const auto bin = m_bins.find({floor, depthBin(point.x), depthBin(point.y)});
        if (bin == m_bins.end())
            return {};
        double nearest = kEmptyDepth;
        std::optional<DepthKey> winner;
        for (const auto key : bin->second) {
            if (key == excluded)
                continue;
            const auto& candidate = m_surfaces.at(key);
            const bool selectable =
                mode == HitMode::Selection && (key.kind == DepthKind::Object || key.kind == DepthKind::Wall);
            if ((!candidate.opaque && !selectable) || !candidate.bounds.contains(point))
                continue;
            const double depth = candidate.sample(point);
            if (!std::isfinite(depth))
                continue;
            if (m_conflicts && std::ranges::any_of(bin->second, [&](DepthKey blocker) {
                    const auto& other = m_surfaces.at(blocker);
                    if (blocker == key || blocker == excluded || !other.opaque || other.layer > candidate.layer ||
                        !other.bounds.contains(point) || !m_conflicts(key, blocker))
                        return false;
                    const double sample = other.sample(point);
                    return std::isfinite(sample) && rank(sample, blocker) > rank(depth, key);
                }))
                continue;
            if (!winner ||
                (m_conflicts ? std::pair{candidate.layer, key} > std::pair{m_surfaces.at(*winner).layer, *winner}
                             : rank(depth, key) > rank(nearest, *winner))) {
                nearest = depth;
                winner = key;
            }
        }
        return winner;
    }

    bool SpaceDepth::objectOccludes(int floor, ScreenPoint point, double layer) const {
        if (!std::isfinite(point.x) || !std::isfinite(point.y))
            return false;
        const auto bin = m_bins.find({floor, depthBin(point.x), depthBin(point.y)});
        if (bin == m_bins.end())
            return false;
        return std::ranges::any_of(bin->second, [&](DepthKey key) {
            if (key.kind != DepthKind::Object)
                return false;
            const auto& object = m_surfaces.at(key);
            return object.opaque && object.layer > layer && visible(key, point);
        });
    }

    bool SpaceDepth::visible(DepthKey key, ScreenPoint point) const {
        const auto* target = surface(key);
        if (!target || !target->bounds.contains(point))
            return false;
        const double depth = target->sample(point);
        if (!std::isfinite(depth))
            return false;
        const auto host = screenHost(key);
        if (host) {
            const auto* sprite = surface(*host);
            if (!sprite || !std::isfinite(sprite->sample(point)))
                return false;
        }
        const auto front = hit(key.floor, point, HitMode::Occlusion, host);
        if (!front || *front == key)
            return true;
        if (m_conflicts && !m_conflicts(key, *front))
            return target->layer >= surface(*front)->layer;
        return rank(depth, key) > rank(surface(*front)->sample(point), *front);
    }

    DepthMask SpaceDepth::visibilityMask(DepthKey key) const {
        const auto* target = surface(key);
        if (!target)
            return {};
        const auto bounds = target->bounds;
        const int width = static_cast<int>(std::round(bounds.w * kDepthSamplesPerPixel));
        const int height = static_cast<int>(std::round(bounds.h * kDepthSamplesPerPixel));
        if (width <= 0 || height <= 0)
            return {};
        const auto host = screenHost(key);
        std::vector<DepthKey> neighbors;
        for (int y = depthBin(bounds.top()); y <= depthBin(bounds.bottom()); ++y)
            for (int x = depthBin(bounds.left()); x <= depthBin(bounds.right()); ++x) {
                const auto bin = m_bins.find({key.floor, x, y});
                if (bin == m_bins.end())
                    continue;
                for (const auto other : bin->second) {
                    // Distinct ground footprints already sort by camera-facing grid coordinates.
                    if (other == key || other == host ||
                        (key.kind == DepthKind::Ground && other.kind == DepthKind::Ground))
                        continue;
                    neighbors.push_back(other);
                }
            }
        std::ranges::sort(neighbors);
        neighbors.erase(std::unique(neighbors.begin(), neighbors.end()), neighbors.end());

        DepthMask mask;
        const auto pointAt = [&](int x, int y) {
            return ScreenPoint{bounds.x + (x + .5) / kDepthSamplesPerPixel,
                               bounds.y + (y + .5) / kDepthSamplesPerPixel};
        };
        const auto hide = [&](int x, int y) {
            if (mask.isNull())
                mask = {width, height, std::vector<std::uint32_t>(std::size_t(width) * height, 0xffffffffu)};
            mask.pixels[y * width + x] = 0;
        };
        const auto scan = [&](int left, int top, int right, int bottom, auto&& hidden) {
            for (int y = top; y < bottom; ++y)
                for (int start = left; start < right; start += MaskScanline::kLength) {
                    MaskScanline line(pointAt(start, y), std::min(right - start, MaskScanline::kLength));
                    for (line.index = 0; line.index < line.count; ++line.index) {
                        const int x = start + line.index;
                        if (!mask.isNull() && !mask.pixels[y * width + x])
                            continue;
                        line.point = pointAt(x, y);
                        if (hidden(line.point))
                            hide(x, y);
                    }
                }
        };
        if (host) {
            if (const auto cached = m_screenOutlines.find(key); cached != m_screenOutlines.end()) {
                mask = cached->second;
            } else if (const auto* sprite = surface(*host)) {
                scan(0, 0, width, height, [&](ScreenPoint point) {
                    return std::isfinite(target->sample(point)) && !std::isfinite(sprite->sample(point));
                });
                m_screenOutlines.emplace(key, mask);
            }
        }
        for (const auto neighbor : neighbors) {
            const auto& blocker = m_surfaces.at(neighbor);
            if (!blocker.opaque || blocker.layer > target->layer)
                continue;
            if (m_conflicts && !m_conflicts(key, neighbor))
                continue;
            const auto overlap = bounds.intersected(blocker.bounds);
            if (overlap.isEmpty())
                continue;

            const int left = std::max(0, int(std::floor((overlap.x - bounds.x) * kDepthSamplesPerPixel)));
            const int top = std::max(0, int(std::floor((overlap.y - bounds.y) * kDepthSamplesPerPixel)));
            const int right = std::min(width, int(std::ceil((overlap.right() - bounds.x) * kDepthSamplesPerPixel)));
            const int bottom = std::min(height, int(std::ceil((overlap.bottom() - bounds.y) * kDepthSamplesPerPixel)));
            scan(left, top, right, bottom, [&](ScreenPoint point) {
                const auto back = target->sample(point);
                if (!std::isfinite(back))
                    return false;
                const auto front = blocker.sample(point);
                if (!std::isfinite(front))
                    return false;
                if (std::abs(front - back) > kDepthPrecision)
                    return front > back;
                return rank(front, neighbor) > rank(back, key);
            });
        }
        return mask;
    }
} // namespace driscord::spaces::render
