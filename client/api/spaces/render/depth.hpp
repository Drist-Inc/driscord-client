#pragma once

#include "api/spaces/render/geometry.hpp"
#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>

namespace driscord::spaces::render {
    inline constexpr double kEmptyDepth = -std::numeric_limits<double>::infinity();
    inline constexpr int kDepthSamplesPerPixel = 2;
    inline constexpr int kDepthScreensPerObject = 4;

    // Empty pixels mean the whole surface is visible. Nonempty masks are
    // row-major, premultiplied white or transparent ARGB32.
    struct DepthMask {
        int width = 0, height = 0;
        std::vector<std::uint32_t> pixels;
        constexpr bool isNull() const { return pixels.empty(); }
        DepthMask groundTop() const;
    };

    enum class DepthKind
    {
        Ground,
        Wall,
        Object,
        Screen
    };
    struct DepthKey {
        int floor;
        DepthKind kind;
        std::int64_t id;
        auto operator<=>(const DepthKey&) const = default;
    };
    constexpr DepthKey screenDepthKey(int floor, int object, int index) {
        return {floor, DepthKind::Screen, std::int64_t(object) * kDepthScreensPerObject + index};
    }
    struct DepthSurface {
        DepthKey key;
        Bounds bounds;
        double layer;
        bool opaque;
        std::function<double(ScreenPoint)> sample;
        int wall = 0;
        std::string wallProfile{};
    };
    struct DepthPoint {
        ScreenPoint pixel;
        double depth;
    };
    struct DepthFace {
        DepthFace(DepthPoint origin, DepthPoint b, DepthPoint c);
        double at(ScreenPoint point) const;
        void scanline(ScreenPoint first, std::span<double> depths) const;

    private:
        DepthPoint origin_, ab_, ac_;
        double area_, inv_area_;
    };

    double viewDepth(driscord::spaces::Position position, driscord::spaces::Facing camera);
    void appendDepthQuad(std::vector<DepthFace>& faces, const std::array<DepthPoint, 4>& quad);
    double faceDepth(std::span<const DepthFace> faces, ScreenPoint point);
    double spritePixelDepth(std::uint32_t pixel, double anchor, double fallback);

    // Sparse bins limit work to projected overlaps. For opaque geometry the
    // masks produce the same winning fragment as a conventional depth buffer.
    class SpaceDepth {
    public:
        using ConflictPolicy = std::function<bool(DepthKey, DepthKey)>;
        enum class HitMode
        {
            Occlusion,
            Selection
        };
        explicit SpaceDepth(ConflictPolicy conflicts = {});
        void add(DepthSurface surface);
        std::set<DepthKey> updateCutaways(std::span<const DepthSurface> walls,
                                          const std::function<bool(int)>& objectOpaque);
        const DepthSurface* surface(DepthKey key) const;
        std::optional<DepthKey> hit(int floor,
                                    ScreenPoint point,
                                    HitMode mode = HitMode::Occlusion,
                                    std::optional<DepthKey> excluded = {}) const;
        bool visible(DepthKey key, ScreenPoint point) const;
        bool objectOccludes(int floor, ScreenPoint point, double layer) const;
        DepthMask visibilityMask(DepthKey key) const;

    private:
        using Bin = std::tuple<int, int, int>;
        struct Hash {
            std::size_t operator()(DepthKey key) const noexcept;
            std::size_t operator()(Bin bin) const noexcept;
        };
        std::unordered_map<DepthKey, DepthSurface, Hash> m_surfaces;
        std::unordered_map<Bin, std::vector<DepthKey>, Hash> m_bins;
        // A wall cutaway can invalidate the final video mask, but never
        // changes the screen outline or its host artwork.
        mutable std::map<DepthKey, DepthMask> m_screenOutlines;
        ConflictPolicy m_conflicts;
    };
} // namespace driscord::spaces::render
