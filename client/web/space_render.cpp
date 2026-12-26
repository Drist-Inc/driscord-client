#include "space_render.hpp"

#include "api/spaces/editor/editor.hpp"
#include "api/spaces/editor/layout.hpp"
#include "api/spaces/render/builtin.hpp"
#include "api/spaces/render/picking.hpp"
#include "api/spaces/render/surfaces.hpp"
#include "api/spaces/scene/movement.hpp"
#include <algorithm>
#include <cmath>
#include <emscripten.h>
#include <emscripten/bind.h>

// Only read the active orientation's coverage maps. Read each bitmap
// once and copy the bytes before growing WASM memory again.
// clang-format off
EM_JS(emscripten::EM_VAL, space_pixels, (emscripten::EM_VAL handle), {
    const url = Emval.toValue(handle);
    return Emval.toHandle((async () => {
        try {
            const image = new Image();
            image.src = url;
            await image.decode();
            const w = image.naturalWidth, h = image.naturalHeight;
            if (!w || !h || w*h > 4194304) return null;
            const canvas = document.createElement('canvas');
            canvas.width = w;
            canvas.height = h;
            const ctx = canvas.getContext('2d');
            ctx.drawImage(image, 0, 0);
            return ctx.getImageData(0, 0, w, h);
        } catch { return null; }
    })());
});
EM_JS(emscripten::EM_VAL, space_css_mask, (int w, int h, emscripten::EM_VAL handle), {
    // Depth masks are binary. Keep a compact hit map and clip the DOM layers
    // directly, without a canvas, PNG encoder or another image decode.
    const pixels = Emval.toValue(handle);
    const bits = new Uint8Array(Math.ceil(w*h/8));
    for (let i=0; i<w*h; i++) if (pixels[i*4+3]) bits[i>>3] |= 1<<(i&7);
    let cached;
    return Emval.toHandle({
        clip(width, height, left=0, top=0) {
            if (cached && cached.width===width && cached.height===height && cached.left===left && cached.top===top)
                return cached.path;
            const sx = width/w, sy = height/h;
            let path = "", start = 0;
            // Combine consecutive equal scanlines into a single band.
            for (let y=1; y<=h; y++) {
                if (y<h) {
                    let x=0;
                    for (; x<w; x++) {
                        const i=y*w+x, j=i-w;
                        if (((bits[i>>3]>>(i&7))&1) !== ((bits[j>>3]>>(j&7))&1)) break;
                    }
                    if (x===w) continue;
                }
                let run = -1;
                for (let x=0; x<=w; x++) {
                    const i=start*w+x;
                    if (x<w && (bits[i>>3] & (1<<(i&7)))) {
                        if (run<0) run=x;
                    } else if (run>=0) {
                        path += 'M'+(left+run*sx)+' '+(top+start*sy)+'H'+(left+x*sx)+'V'+(top+y*sy)+'H'+(left+run*sx)+'Z';
                        run=-1;
                    }
                }
                start=y;
            }
            path = path ? 'path("'+path+'")' : 'inset(100%)';
            cached = {width,height,left,top,path};
            return path;
        },
        contains(u,v) {
            const i = Math.floor(v*h)*w + Math.floor(u*w);
            return u>=0 && v>=0 && u<1 && v<1 && !!(bits[i>>3] & (1<<(i&7)));
        }
    });
});
// clang-format on

namespace driscord::web {
    namespace {
        using emscripten::val;
        using namespace spaces;
        using namespace spaces::render;

        val sampleMotion(val movement, int from, int to, double t, double startZ, double targetZ) {
            const Motion motion{
                0,
                {movement["fromX"].as<int>(), movement["fromY"].as<int>(), movement["fromFloor"].as<int>()},
                {movement["toX"].as<int>(), movement["toY"].as<int>(), movement["toFloor"].as<int>()},
                movement["kind"].as<std::string>() == "jump" ? MoveKind::Jump : MoveKind::Walk};
            const auto pose = motion_pose(motion, from, to, t);
            auto result = val::object();
            result.set("x", pose.x);
            result.set("y", pose.y);
            result.set("floor", pose.floor);
            result.set("depth", pose.depth(startZ, targetZ));
            result.set("lift", pose.lift);
            result.set("finished", t >= 1);
            return result;
        }
        val pickWallEdge(int x, int y, int camera, double dx, double dy) {
            const auto edge = nearestEdge({x, y}, Facing(camera), {dx, dy});
            return val::array(std::vector{edge.cell.x, edge.cell.y, edge.axis});
        }
        val roomSegment(double x, double y, double endX, double endY) {
            const auto points = gridSegment({x, y}, {endX, endY});
            std::vector<double> coordinates;
            coordinates.reserve(points.size() * 2);
            for (const auto& point : points) coordinates.insert(coordinates.end(), {point.x, point.y});
            return val::array(coordinates);
        }
        EMSCRIPTEN_BINDINGS(space_render) {
            emscripten::function("spaceRoomSegment", &roomSegment);
            emscripten::function("sampleSpaceMotion", &sampleMotion);
            emscripten::function("pickSpaceWall", &pickWallEdge);
        }
        int zIndex(int floor, double depth) { return 100000 + int(std::lround((depth - floor * kFloorDepth) * 1000)); }

        val painting(const WallPlan& plan, const WallPiece& piece) {
            const bool ghost = piece.part == WallPart::Leaf;
            const auto bounds = ghost ? plan.ghost : plan.bounds;
            const auto paint = wallPainting(plan.profile, plan.fixture, bounds, ghost);
            auto result = val::object();
            result.set("width", bounds.w);
            result.set("height", bounds.h);
            result.set("transform", val::array(paint.transform.begin(), paint.transform.end()));
            const auto rect = [&](const char* key, GridRect r) {
                if (r.w)
                    result.set(key, val::array(std::vector{r.x, r.y, r.w, r.h}));
            };
            rect("face", paint.face);
            rect("hole", paint.hole);
            rect("leaf", paint.leaf);
            const auto polygons = [&](const char* key, const auto& quads) {
                auto items = val::array();
                for (const auto& quad : quads) {
                    auto points = val::array();
                    for (auto p : quad) points.call<void>("push", p.x, p.y);
                    items.call<void>("push", points);
                }
                result.set(key, items);
            };
            polygons("top", paint.top);
            polygons("edges", paint.edges);
            polygons("end", paint.end);
            if (!ghost && plan.corner) {
                const auto crop = plan.crop;
                result.set("crop", val::array(std::vector{crop.x - bounds.x, crop.y - bounds.y, crop.w, crop.h}));
                result.set("tip", piece.part == WallPart::Tip);
            }
            return result;
        }
    }

    struct SpaceRender::Frame {
        Scene scene;
        SceneDocument document;
        std::map<int, double> offsets;
        GroupLayout groups;
        SpaceProjection view;
        WallCutaways cutaways;
        SpaceDepth depth;
        bool spritesReady = false;
        std::map<int, BuiltinSprite> builtins;
        std::map<int, val> walls;
        mutable std::map<DepthKey, val> masks;

        Frame(const Scene& source, Facing camera, const ImageSource& load)
            : scene(source)
            , document(scene.document())
            , groups(scene.catalog() ? tileGroups(scene, camera) : GroupLayout{})
            , view(scene, offsets, camera, 0, &groups.floors)
            , depth(
                  [this](DepthKey a, DepthKey b) { return groupConflict(scene, view.camera(), groups, depth, a, b); }) {
            if (scene.catalog())
                addSceneSurfaces(depth, view, groups, load, [](int) { return true; });
            else {
                const auto objects = scene.draw_objects(camera);
                auto sprites = builtinSprites(view, objects);
                for (size_t i = 0; i < objects.size(); ++i) builtins.emplace(objects[i].id, std::move(sprites[i]));
            }
        }

        bool matches(const Scene& source, Facing camera) const {
            if (view.camera() != camera || scene.catalog() != source.catalog())
                return false;
            auto next = source.document();
            next.avatar = document.avatar;
            return document == next;
        }

        bool update(int mode, std::span<const Cell> observers) {
            if (!cutaways.update(view, static_cast<WallMode>(mode), observers))
                return false;
            const auto& low = cutaways.shortened();
            const auto spans = wallSpans(scene, low);
            walls.clear();
            std::vector<DepthSurface> surfaces;
            std::vector<std::pair<DepthKey, val>> wall_masks;
            for (const auto& wall : scene.walls()) {
                const auto plan = planWall(view, wall, spans);
                auto parts = val::array();
                for (const auto& piece : wallPieces(view, wall, plan)) {
                    auto item = val::object();
                    const bool ghost = piece.part == WallPart::Leaf;
                    const auto bounds = ghost ? plan.ghost : plan.bounds;
                    item.set("x", plan.origin.x + bounds.x);
                    item.set("y", plan.origin.y + bounds.y);
                    item.set("side", int(plan.profile.positiveSide));
                    item.set("short", low.contains(wall.id));
                    item.set("kind", ghost ? "leaf" : piece.part == WallPart::Tip ? "tip" : "face");
                    item.set("z", zIndex(wall.cell.floor, piece.layer));
                    item.set("shape", painting(plan, piece));
                    if (const auto catalog = scene.catalog()) {
                        if (const auto* face =
                                catalog->wall_texture(plan.profile.positiveSide ? wall.finish_b : wall.finish_a,
                                                      wall.style))
                            item.set("faceSource", face->source);
                        if (const auto* door = plan.fixture.doorId ? scene.object(plan.fixture.doorId) : nullptr)
                            if (const auto* leaf = catalog->wall_texture("wall-planks", door->style))
                                item.set("doorSource", leaf->source);
                        surfaces.push_back(wallDepthSurface(wall, plan, piece));
                        wall_masks.emplace_back(piece.key, item);
                    } else if (!builtins.empty()) {
                        item.set("mask", cssMask(panelMask(builtins, wall.id, piece.bounds, piece.layer)));
                    }
                    parts.call<void>("push", item);
                }
                walls.emplace(wall.id, parts);
            }
            const auto dirty =
                depth.updateCutaways(surfaces, [&](int id) { return !low.contains(attachedWall(scene, id)); });
            for (auto key : dirty) masks.erase(key);
            for (auto& [key, part] : wall_masks) part.set("mask", mask(key));
            return true;
        }

        val mask(DepthKey key) const {
            if (const auto it = masks.find(key); it != masks.end())
                return it->second;
            return masks.emplace(key, cssMask(depth.visibilityMask(key))).first->second;
        }
        static val cssMask(const DepthMask& mask) {
            auto result = val::undefined();
            if (!mask.isNull()) {
                val bytes(emscripten::typed_memory_view(mask.pixels.size() * 4,
                                                        reinterpret_cast<const unsigned char*>(mask.pixels.data())));
                result = val::take_ownership(space_css_mask(mask.width, mask.height, bytes.as_handle()));
            }
            return result;
        }
    };

    SpaceRender::SpaceRender() = default;
    SpaceRender::~SpaceRender() = default;

    void SpaceRender::clear() {
        request_.reset();
        frame_.reset();
        images_.clear();
    }

    val SpaceRender::decode(std::weak_ptr<int> request, std::vector<std::string> urls, std::function<void()> changed) {
        for (const auto& url : urls) {
            const auto image = co_await val::take_ownership(space_pixels(val(url).as_handle()));
            if (request.expired())
                co_return val::undefined();
            auto& target = images_[url];
            if (image.isNull())
                continue;
            const int w = image["width"].as<int>(), h = image["height"].as<int>();
            auto pixels = std::make_shared<std::vector<std::uint32_t>>(w * h);
            val bytes(
                emscripten::typed_memory_view(pixels->size() * 4, reinterpret_cast<unsigned char*>(pixels->data())));
            bytes.call<void>("set", image["data"]);
            target = {w, h, [pixels, w](int x, int y) {
                          const auto rgba = (*pixels)[y * w + x];
                          return (rgba & 0xff00ff00u) | ((rgba & 255u) << 16) | ((rgba >> 16) & 255u);
                      }};
        }
        request_.reset();
        frame_.reset();
        changed();
        co_return val::undefined();
    }

    unsigned SpaceRender::prepare(const Scene& scene,
                                  Facing camera,
                                  int mode,
                                  std::span<const Cell> observers,
                                  std::function<void()> changed) {
        const bool rebuild = !frame_ || !frame_->matches(scene, camera);
        if (rebuild) {
            request_.reset();
            frame_.reset();
            std::set<std::string> needed;
            if (const auto catalog = scene.catalog()) {
                for (const auto& object : scene.draw_objects(camera)) {
                    if (const auto* view = catalog->view(object.asset, object.facing, object.mirrored, object.style))
                        needed.insert(view->hit_image().source);
                }
            }
            std::erase_if(images_, [&](const auto& entry) { return !needed.contains(entry.first); });
            std::vector<std::string> pending;
            for (const auto& url : needed)
                if (!url.empty() && !images_.contains(url))
                    pending.push_back(url);
            if (!pending.empty()) {
                request_ = std::make_shared<int>(0);
                decode(request_, std::move(pending), std::move(changed));
            }
            frame_ = std::make_unique<Frame>(scene, camera, [&](std::string_view key) {
                const auto it = images_.find(key);
                return it == images_.end() ? Pixels{} : it->second;
            });
            frame_->spritesReady = scene.catalog() && !request_ && std::ranges::all_of(images_, [](const auto& entry) {
                                       return bool(entry.second.sample);
                                   });
        }
        if (frame_->update(mode, observers))
            ++revision_;
        return revision_;
    }

    void SpaceRender::projection(val geometry) const {
        geometry.set("pick", val::module_property("pickSpace"));
        geometry.set("roomSegment", val::module_property("spaceRoomSegment"));
        const auto camera = frame_->view.camera();
        const auto x = project({kSubcells, 0, 0}, camera), y = project({0, kSubcells, 0}, camera);
        geometry.set("basis", val::array(std::vector{x.x, x.y, y.x, y.y}));
        geometry.set("wallSides", val::array(std::vector{visibleWallSide(0, camera), visibleWallSide(1, camera)}));
        geometry.set("wallEdge", val::module_property("pickSpaceWall"));
    }
    val SpaceRender::pick(val request) const {
        if (!frame_ || request["revision"].as<unsigned>() != revision_)
            return val::undefined();
        const auto& f = *frame_;
        const int floor = request["floor"].as<int>();
        if (!f.scene.has_floor(floor))
            return val::undefined();
        const auto kind = request["kind"].as<std::string>();
        if (kind == "extension") {
            std::vector<int> cells;
            for (const auto cell : floor_extension_cells(f.scene, floor))
                cells.insert(cells.end(), {cell.x, cell.y, 0});
            return val::array(cells);
        }
        if (kind == "brush") {
            std::vector<int> cells;
            const Cell center{request["column"].as<int>(), request["row"].as<int>(), floor};
            for (const auto cell :
                 brush_cells(f.scene, center, request["size"].as<int>(), request["extend"].as<bool>()))
                cells.insert(cells.end(), {cell.x, cell.y, f.scene.elevation(cell)});
            return val::array(cells);
        }
        const ScreenPoint point{request["x"].as<double>(), request["y"].as<double>()};
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || std::abs(point.x) > 1000000 ||
            std::abs(point.y) > 1000000)
            return val::undefined();
        if (kind == "tile" || kind == "brushTarget") {
            const SpaceProjection view(f.scene, f.offsets, f.view.camera(), floor, &f.groups.floors);
            const auto cell = kind == "tile" ? tileAt(view, point, false) : brushAt(view, point);
            return cell ? val::array(std::vector{cell->x, cell->y}) : val::undefined();
        }
        if (kind == "wallStroke") {
            const auto edge = request["edge"];
            const Cell start{edge[0].as<int>(), edge[1].as<int>(), floor};
            const int axis = edge[2].as<int>();
            if ((axis != 0 && axis != 1) || start.x < -kMaxOrigin || start.x > kMaxOrigin + kMaxExtent ||
                start.y < -kMaxOrigin || start.y > kMaxOrigin + kMaxExtent)
                return val::undefined();
            const auto end = wallStrokeTarget(f.view, start, axis, point.x);
            return val::array(std::vector{end.x, end.y, axis});
        }
        if (kind == "mount") {
            const auto* wall = f.scene.wall(request["wall"].as<int>());
            if (!wall || wall->cell.floor != floor)
                return val::undefined();
            return val(wallMountHeight(f.view,
                                       wall->id,
                                       visibleWallSide(wall->axis, f.view.camera()),
                                       static_cast<Asset>(request["asset"].as<int>()),
                                       point));
        }
        if (kind == "vertex") {
            const auto v = gridVertex(point, f.view.camera());
            if (!room_vertex_inside(f.scene, floor, v))
                return val::undefined();
            const auto corners = request["corners"];
            const auto count = corners["length"].as<unsigned>();
            const auto corner = [&](unsigned index) {
                if (!count)
                    return Cell{};
                const auto p = corners[index];
                return Cell{p["x"].as<int>(), p["y"].as<int>()};
            };
            const Cell pointCell{static_cast<int>(v.x), static_cast<int>(v.y)};
            const auto action = room_corner(count, corner(0), corner(count ? count - 1 : 0), pointCell);
            auto vertex = val::object();
            vertex.set("x", pointCell.x);
            vertex.set("y", pointCell.y);
            vertex.set("floor", floor);
            vertex.set("action",
                       std::string(action == CornerAction::Append  ? "append"
                                   : action == CornerAction::Close ? "close"
                                                                   : "ignore"));
            return vertex;
        }
        const auto catalog = f.scene.catalog();
        const bool ready = f.spritesReady;
        if (kind == "object") {
            if (!ready)
                return val::null();
            return val(catalogObjectAt(f.view, f.depth, floor, point));
        }
        if (kind != "occlusion")
            return val::undefined();
        // The DOM stacks floors separately and rounds layers to integer z-indices.
        const double layer = floor * kFloorDepth + (request["z"].as<double>() - 100000 + .5) / 1000;
        auto result = val::object();
        auto pixels = val::array();
        const bool blocked = (ready && f.depth.objectOccludes(floor, point, layer)) ||
                             groundOccludes(f.view, point, floor, layer, [&](const GroundHit& hit) {
                                 if (!catalog)
                                     return true;
                                 const DepthKey key{floor, DepthKind::Ground, groundIndex(f.scene, hit.cell)};
                                 if (!f.depth.visible(key, point))
                                     return false;
                                 const auto terrain = f.scene.terrain(hit.cell);
                                 if (!f.scene.terrain_appearance(terrain).translucent)
                                     return true;
                                 const auto* pattern =
                                     catalog->pattern(terrain, hit.cell, f.scene.tile(hit.cell).style);
                                 if (!pattern || pattern->texture.width <= 0 || pattern->texture.height <= 0)
                                     return true;
                                 const auto& texture = pattern->texture;
                                 const auto [x, y] = hit.pixel(texture.width, texture.height);
                                 auto sample = val::array();
                                 sample.call<void>("push", texture.source, x, y);
                                 pixels.call<void>("push", sample);
                                 return false;
                             });
        result.set("blocked", blocked);
        result.set("pixels", pixels);
        result.set("checkSprites", !ready);
        return result;
    }

    void SpaceRender::tile(val item, Cell cell) const {
        const auto& f = *frame_;
        item.set("z", zIndex(cell.floor, f.view.cellDepth(cell)));
        item.set("avatarZ", zIndex(cell.floor, f.view.contentDepth(cell)));
        const DepthKey key{cell.floor, DepthKind::Ground, groundIndex(f.scene, cell)};
        if (const auto* tile = f.depth.surface(key)) {
            item.set("mask", f.mask(key));
            item.set("maskHeight", tile->bounds.h);
        }
    }
    void SpaceRender::object(val item, const DrawObject& object) const {
        const auto& f = *frame_;
        const DepthKey key{object.floor, DepthKind::Object, object.id};
        if (const auto found = f.builtins.find(object.id); found != f.builtins.end()) {
            const auto& sprite = found->second;
            const auto b = sprite.bounds;
            item.set("bounds", val::array(std::vector{b.x, b.y, b.w, b.h}));
            item.set("z", zIndex(object.floor, sprite.layer));
            if (const auto wall = attachedWall(f.scene, object.id))
                item.set("mask", Frame::cssMask(panelMask(f.builtins, wall, b, sprite.layer)));
            if (const auto& panel = sprite.panel) {
                const auto vertex = [](ScreenPoint p) {
                    auto point = val::object();
                    point.set("x", p.x);
                    point.set("y", p.y);
                    return point;
                };
                auto casing = val::object();
                auto quad = val::array();
                for (auto p : panel->quad) quad.call<void>("push", vertex(p));
                casing.set("quad", quad);
                casing.set("width", b.w);
                casing.set("height", b.h);
                casing.set("front", panel->front);
                casing.set("standBase", vertex(panel->standBase));
                item.set("casing", casing);
            }
            return;
        }
        const auto* surface = f.depth.surface(key);
        const auto layer =
            surface ? surface->layer : object.floor * kFloorDepth + object.depth - f.view.depthOrigin() + 1;
        item.set("z", zIndex(object.floor, layer));
        if (!surface)
            return;
        const auto bounds = surface->bounds;
        item.set("bounds", val::array(std::vector{bounds.x, bounds.y, bounds.w, bounds.h}));
        item.set("mask", f.mask(key));
        auto screens = val::array();
        for (int i = 0; i < kDepthScreensPerObject; ++i) {
            const auto screen = screenDepthKey(object.floor, object.id, i);
            if (!f.depth.surface(screen))
                break;
            screens.call<void>("push", f.mask(screen));
        }
        item.set("screenMasks", screens);
    }
    val SpaceRender::wall(int id) const { return frame_->walls.at(id); }
}
