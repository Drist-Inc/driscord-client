#pragma once

#include "api/spaces/scene/document.hpp"

namespace driscord::spaces::render {
    struct GridRect {
        int x = 0, y = 0, w = 0, h = 0;
        constexpr int left() const { return x; }
        constexpr int right() const { return x + w - 1; }
        constexpr int top() const { return y; }
        constexpr int bottom() const { return y + h - 1; }
        constexpr int width() const { return w; }
        constexpr int height() const { return h; }
        constexpr Cell topLeft() const { return {x, y}; }
        constexpr Cell bottomRight() const { return {right(), bottom()}; }
        constexpr bool contains(Cell p) const { return p.x >= x && p.x <= right() && p.y >= y && p.y <= bottom(); }
        constexpr bool intersects(GridRect b) const {
            return x <= b.right() && y <= b.bottom() && right() >= b.x && bottom() >= b.y;
        }
        GridRect united(GridRect b) const;
        GridRect intersected(GridRect b) const;
    };
    struct Bounds {
        double x = 0, y = 0, w = 0, h = 0;
        constexpr double left() const { return x; }
        constexpr double right() const { return x + w; }
        constexpr double top() const { return y; }
        constexpr double bottom() const { return y + h; }
        constexpr ScreenPoint topLeft() const { return {x, y}; }
        constexpr bool isEmpty() const { return w <= 0 || h <= 0; }
        constexpr bool contains(ScreenPoint p) const {
            return p.x >= x && p.x <= right() && p.y >= y && p.y <= bottom();
        }
        bool intersects(Bounds b) const;
        Bounds intersected(Bounds b) const;
        bool operator==(const Bounds&) const = default;
    };
} // namespace driscord::spaces::render
