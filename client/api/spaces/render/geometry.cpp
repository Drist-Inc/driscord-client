#include "api/spaces/render/geometry.hpp"
#include <algorithm>

namespace driscord::spaces::render {
    GridRect GridRect::united(GridRect b) const {
        if (w <= 0 || h <= 0)
            return b;
        if (b.w <= 0 || b.h <= 0)
            return *this;
        const int l = std::min(x, b.x), t = std::min(y, b.y);
        return {l, t, std::max(right(), b.right()) - l + 1, std::max(bottom(), b.bottom()) - t + 1};
    }
    GridRect GridRect::intersected(GridRect b) const {
        const int l = std::max(x, b.x), t = std::max(y, b.y);
        return {l,
                t,
                std::max(0, std::min(right(), b.right()) - l + 1),
                std::max(0, std::min(bottom(), b.bottom()) - t + 1)};
    }
    Bounds Bounds::intersected(Bounds b) const {
        const double l = std::max(x, b.x), t = std::max(y, b.y);
        return {l, t, std::min(right(), b.right()) - l, std::min(bottom(), b.bottom()) - t};
    }
    bool Bounds::intersects(Bounds b) const { return !intersected(b).isEmpty(); }
} // namespace driscord::spaces::render
