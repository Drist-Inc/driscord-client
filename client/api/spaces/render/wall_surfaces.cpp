#include "api/spaces/render/walls.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace driscord::spaces::render {
    namespace {
        std::vector<DepthFace> wallFaces(const Wall& wall, const WallPlan& plan, bool ghost) {
            const auto& profile = plan.profile;
            const auto& fixture = plan.fixture;
            const int base = plan.base;
            std::vector<DepthFace> faces;
            const int near = profile.visibleFace(), far = -near, height = profile.height;
            const auto point = [&](int u, int n, int z) {
                const auto p = profile.point(u, n, z);
                return DepthPoint{{plan.origin.x + p.x, plan.origin.y + p.y},
                                  viewDepth(wallPosition(wall, u, n, base + z), profile.camera)};
            };
            const auto face = [&](int start, int end, int bottom, int top) {
                if (start < end && bottom < top)
                    appendDepthQuad(faces,
                                    {point(start, near, bottom),
                                     point(end, near, bottom),
                                     point(end, near, top),
                                     point(start, near, top)});
            };
            const auto section = [&](int along, int bottom, int top) {
                if (bottom < top)
                    appendDepthQuad(faces,
                                    {point(along, far, bottom),
                                     point(along, near, bottom),
                                     point(along, near, top),
                                     point(along, far, top)});
            };
            const auto& opening = fixture.aperture;
            if (ghost) {
                face(opening.left, opening.right, kWallStubHeight, opening.top);
                return faces;
            }
            const int start = profile.start.at(near), end = profile.end.at(near);
            const int low = std::min(height, opening.bottom), high = std::min(height, opening.top);
            if (fixture.cutsOpening() && low < high && !fixture.closedDoor()) {
                face(start, opening.left, 0, height);
                face(opening.right, end, 0, height);
                face(opening.left, opening.right, 0, low);
                face(opening.left, opening.right, high, height);
            } else {
                face(start, end, 0, height);
            }
            if (profile.foregroundEnd().exposed)
                section(profile.foregroundEnd().at(near), 0, height);
            if (fixture.cutsOpening() && !fixture.closedDoor()) {
                section(profile.nearEnd ? opening.left : opening.right, low, high);
                if (height >= opening.top)
                    appendDepthQuad(faces,
                                    {point(opening.left, far, opening.top),
                                     point(opening.right, far, opening.top),
                                     point(opening.right, near, opening.top),
                                     point(opening.left, near, opening.top)});
            }
            const auto cap = [&](int nearStart, int nearEnd, int farStart, int farEnd) {
                appendDepthQuad(faces,
                                {point(farStart, far, height),
                                 point(farEnd, far, height),
                                 point(nearEnd, near, height),
                                 point(nearStart, near, height)});
            };
            const int farStart = profile.start.at(far), farEnd = profile.end.at(far);
            if (fixture.cutsOpening() && !fixture.closedDoor() && low < height && height < opening.top) {
                cap(start, std::clamp(opening.left, start, end), farStart, std::clamp(opening.left, farStart, farEnd));
                cap(std::clamp(opening.right, start, end), end, std::clamp(opening.right, farStart, farEnd), farEnd);
            } else {
                cap(start, end, farStart, farEnd);
            }
            return faces;
        }

        DepthSurface wallSurface(DepthKey key,
                                 int wall,
                                 Bounds bounds,
                                 double layer,
                                 bool opaque,
                                 std::vector<DepthFace> faces,
                                 Pixels pixels,
                                 std::string profile) {
            return {key,
                    bounds,
                    layer,
                    opaque,
                    [bounds,
                     scaleX = pixels.width / bounds.w,
                     scaleY = pixels.height / bounds.h,
                     pixels = std::move(pixels),
                     faces = std::move(faces)](ScreenPoint point) {
                        if (pixels.sample) {
                            const int x = int(std::floor((point.x - bounds.x) * scaleX)),
                                      y = int(std::floor((point.y - bounds.y) * scaleY));
                            if (!(pixels.pixel(x, y) >> 24))
                                return kEmptyDepth;
                        }
                        return faceDepth(faces, point);
                    },
                    wall,
                    std::move(profile)};
        }
    } // namespace

    DepthSurface wallDepthSurface(const Wall& wall,
                                  const WallPlan& plan,
                                  const WallPiece& piece,
                                  Pixels raster,
                                  std::string profile) {
        const bool ghost = piece.part == WallPart::Leaf;
        if (!raster.sample && piece.part == WallPart::Face && plan.corner) {
            // A vector backend exposes no alpha raster. Exclude the tip here,
            // since it is drawn on the next tile as its own surface.
            auto crop = plan.crop;
            crop.x -= plan.bounds.x;
            crop.y -= plan.bounds.y;
            raster = {int(plan.bounds.w * kDepthSamplesPerPixel),
                      int(plan.bounds.h * kDepthSamplesPerPixel),
                      [crop](int x, int y) {
                          return crop.contains({(x + .5) / kDepthSamplesPerPixel, (y + .5) / kDepthSamplesPerPixel})
                                     ? 0u
                                     : 0xffffffffu;
                      }};
        }
        if (profile.empty()) {
            // In a fixed scene and camera only joins and height can change.
            const auto& p = plan.profile;
            for (int v : {p.height,
                          p.start.offset,
                          p.start.slope,
                          int(p.start.exposed),
                          p.end.offset,
                          p.end.slope,
                          int(p.end.exposed),
                          int(plan.corner.has_value())})
                profile += std::to_string(v) + ",";
        }
        return wallSurface(piece.key,
                           wall.id,
                           piece.bounds,
                           piece.layer,
                           !ghost,
                           wallFaces(wall, plan, ghost),
                           std::move(raster),
                           std::move(profile));
    }

    WallPainting wallPainting(const WallProfile& wall, const WallFixture& fixture, Bounds bounds, bool ghost) {
        WallPainting result{};
        const auto at = [&](int along, int across, int z) {
            auto p = wall.point(along, across, z);
            return ScreenPoint{p.x - bounds.x, p.y - bounds.y};
        };
        constexpr auto r = kWallHalfThickness;
        const auto section = [&](int along, int low, int high) {
            return WallPainting::Quad{at(along, -r, low), at(along, r, low), at(along, r, high), at(along, -r, high)};
        };
        const auto cap = [&](int a, int b, int c, int d, int z) {
            return WallPainting::Quad{at(a, -r, z), at(c, -r, z), at(d, r, z), at(b, r, z)};
        };
        const auto side = wall.visibleFace();
        const auto origin = at(0, side, 0), step = at(1, side, 0), up = at(0, side, 1);
        result.transform = {step.x - origin.x, step.y - origin.y, up.x - origin.x, up.y - origin.y, origin.x, origin.y};
        const auto [left, bottom, right, top] = fixture.aperture;
        const auto height = wall.height;
        if (ghost) {
            result.leaf = {left, height, right - left, top - height};
            return result;
        }
        const auto first = wall.start.at(side);
        result.face = {first, 0, wall.end.at(side) - first, height};
        if (wall.foregroundEnd().exposed)
            result.end.push_back(section(wall.foregroundEnd().at(side), 0, height));
        const auto a = wall.start.at(-r), b = wall.start.at(r), c = wall.end.at(-r), d = wall.end.at(r);
        if (fixture.cutsOpening() && !fixture.closedDoor() && bottom < height && height < top) {
            result.top.push_back(cap(a, b, std::clamp(left, a, c), std::clamp(left, b, d), height));
            result.top.push_back(cap(std::clamp(right, a, c), std::clamp(right, b, d), c, d, height));
        } else
            result.top.push_back(cap(a, b, c, d, height));
        if (fixture.cutsOpening()) {
            result.hole = {left, bottom, right - left, top - bottom};
            if (bottom < std::min(height, top))
                result.edges.push_back(section(wall.nearEnd ? left : right, bottom, std::min(height, top)));
            if (height >= top)
                result.edges.push_back(cap(left, left, right, right, top));
            if (fixture.closedDoor())
                result.leaf = {left, 0, right - left, std::min(height, top)};
        }
        return result;
    }
} // namespace driscord::spaces::render
