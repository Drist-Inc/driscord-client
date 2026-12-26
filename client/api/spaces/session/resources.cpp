#include "api/spaces/session/resources.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace driscord::spaces {
    namespace {
        bool cell_offsets(const std::vector<std::vector<std::int64_t>>& cells, std::vector<Cell>& result) {
            if (cells.size() > 64)
                return false;
            result.reserve(cells.size());
            for (const auto& cell : cells) {
                if (cell.size() != 2 || cell[0] < -8 || cell[0] > 8 || cell[1] < -8 || cell[1] > 8)
                    return false;
                const Cell offset{static_cast<int>(cell[0]), static_cast<int>(cell[1])};
                if (std::ranges::find(result, offset) != result.end())
                    return false;
                result.push_back(offset);
            }
            return true;
        }

        bool hash_valid(std::string_view hash) {
            return hash.size() == 64 &&
                   std::ranges::all_of(hash, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
        }
        struct ImageBatch {
            std::vector<ResourceBytes> images;
            std::vector<std::string> missing;
        };
        std::expected<ImageBatch, std::string> batch(std::string_view bytes,
                                                     const std::map<std::string, std::size_t>& expected) {
            if (!bytes.starts_with("DSI1"))
                return std::unexpected("Invalid Space resource stream.");
            bytes.remove_prefix(4);
            ImageBatch result;
            std::set<std::string> seen;
            constexpr char digits[] = "0123456789abcdef";
            while (!bytes.empty()) {
                if (bytes.size() < 36)
                    return std::unexpected("Incomplete Space resource stream.");
                std::string hash;
                hash.reserve(64);
                for (int i = 0; i < 32; ++i) {
                    const auto c = static_cast<unsigned char>(bytes[i]);
                    hash += digits[c >> 4];
                    hash += digits[c & 15];
                }
                std::uint32_t size = 0;
                for (int i = 32; i < 36; ++i) size = (size << 8) | static_cast<unsigned char>(bytes[i]);
                bytes.remove_prefix(36);
                const auto found = expected.find(hash);
                if (found == expected.end() || !seen.insert(hash).second || size == 0 || size > 1048576 ||
                    size != found->second || bytes.size() < size)
                    return std::unexpected(
                        "A required Space resource is missing or invalid. Retry fetching the Space.");
                result.images.push_back({{hash, size}, std::string(bytes.substr(0, size))});
                bytes.remove_prefix(size);
            }
            for (const auto& entry : expected)
                if (!seen.contains(entry.first))
                    result.missing.push_back(entry.first);
            return result;
        }
        CatalogSprite sprite(const handlers::SpaceResourceSprite& value, const ResourceFiles& files) {
            const auto found = files.find(value.hash);
            return {value.hash,
                    found == files.end() ? std::string{} : found->second,
                    static_cast<int>(value.width),
                    static_cast<int>(value.height),
                    value.pivot_x,
                    value.pivot_y};
        }
        std::expected<std::shared_ptr<Catalog>, std::string> decode(const handlers::SpaceResourcePack& pack,
                                                                    const ResourceFiles& files) {
            auto catalog = std::make_shared<Catalog>();
            catalog->version = pack.catalog;
            catalog->style = pack.style;
            catalog->styles = pack.styles;
            catalog->scale = static_cast<int>(pack.scale);
            catalog->selected_pack = pack.selected_pack.value_or("");
            if (pack.packs)
                for (const auto& entry : *pack.packs) catalog->packs.push_back({entry.id, entry.name, entry.available});
            if (catalog->scale != 2 || catalog->styles.empty())
                return std::unexpected("Unsupported Space resource format.");
            std::set<std::string> ids;
            for (const auto& raw : pack.items) {
                CatalogItem item;
                item.id = raw.id;
                item.name = raw.name;
                item.pack_id = raw.pack_id.value_or("preview-version");
                if (raw.wall_kind) {
                    switch (*raw.wall_kind) {
                        case handlers::SpaceResourceItemWallKind::Decoration:
                            item.wall_kind = "decoration";
                            break;
                        case handlers::SpaceResourceItemWallKind::Window:
                            item.wall_kind = "window";
                            break;
                        case handlers::SpaceResourceItemWallKind::Door:
                            item.wall_kind = "door";
                            break;
                        case handlers::SpaceResourceItemWallKind::Unknown:
                            return std::unexpected("Unsupported catalog wall kind.");
                    }
                } else {
                    item.wall_kind = "decoration";
                }
                item.span = static_cast<int>(raw.span.value_or(1));
                item.wall_min_height = static_cast<int>(raw.wall_min_height.value_or(0));
                item.wall_max_height = static_cast<int>(raw.wall_max_height.value_or(0));
                if (raw.placement == handlers::SpaceResourceItemPlacement::Wall &&
                    (item.span != 1 ||
                     (item.wall_kind != "decoration" && item.wall_kind != "door" && item.wall_kind != "window") ||
                     item.wall_min_height < 0 || item.wall_min_height > item.wall_max_height ||
                     item.wall_max_height > kWallHeight))
                    return std::unexpected("Invalid catalog wall placement.");
                if (raw.placement == handlers::SpaceResourceItemPlacement::Wall && item.wall_kind != "decoration") {
                    if (!raw.wall_aperture || raw.wall_aperture->size() != 4)
                        return std::unexpected("Invalid catalog wall opening.");
                    for (int i = 0; i < 4; ++i) item.wall_aperture[i] = static_cast<int>((*raw.wall_aperture)[i]);
                    const auto& a = item.wall_aperture;
                    if (a[0] < 0 || a[0] >= a[2] || a[2] > kSubcells || a[1] < 0 || a[1] >= a[3] || a[3] > kWallHeight)
                        return std::unexpected("Invalid catalog wall opening.");
                    if (item.wall_kind == "door" && a[1] != 0)
                        return std::unexpected("Invalid catalog wall opening.");
                }
                item.category = raw.category;
                item.category_name = raw.category_name.value_or(raw.category);
                item.asset = static_cast<Asset>(raw.asset);
                switch (raw.placement) {
                    case handlers::SpaceResourceItemPlacement::Floor:
                        item.placement = "floor";
                        break;
                    case handlers::SpaceResourceItemPlacement::Attachment:
                        item.placement = "attachment";
                        break;
                    case handlers::SpaceResourceItemPlacement::Wall:
                        item.placement = "wall";
                        break;
                    case handlers::SpaceResourceItemPlacement::Unknown:
                        return std::unexpected("Unsupported catalog placement.");
                }
                item.blocks_avatars = raw.blocks_avatars;
                item.mirrorable = raw.mirrorable;
                item.fits = raw.fits;
                item.monitor_width = static_cast<int>(raw.monitor_width);
                item.monitor_diagonal = raw.monitor_diagonal;
                if (!cell_offsets(raw.footprint, item.footprint) ||
                    (raw.wall_clearance &&
                     (item.placement != "floor" || !cell_offsets(*raw.wall_clearance, item.wall_clearance))))
                    return std::unexpected("Invalid catalog footprint.");
                if (raw.render_coverage &&
                    (item.placement != "floor" || !cell_offsets(*raw.render_coverage, item.render_coverage)))
                    return std::unexpected("Invalid catalog render coverage.");
                for (const auto& s : raw.supports) {
                    if (s.at.size() != 3)
                        return std::unexpected("Invalid catalog support.");
                    item.supports.push_back({s.id,
                                             {static_cast<int>(std::lround(s.at[0])),
                                              static_cast<int>(std::lround(s.at[1])),
                                              static_cast<int>(std::lround(s.at[2]))},
                                             s.kind == "computer",
                                             s.kind});
                    if (s.render_coverage && (item.placement != "floor" ||
                                              !cell_offsets(*s.render_coverage, item.supports.back().render_coverage)))
                        return std::unexpected("Invalid slot render coverage.");
                }
                const auto decodeViews = [&](const auto& source, auto& target) -> std::expected<void, std::string> {
                    std::set<std::tuple<std::string, int, bool>> views;
                    for (const auto& v : source) {
                        if (!views.emplace(v.variant, static_cast<int>(v.facing), v.mirrored).second)
                            return std::unexpected("Duplicate catalog view.");
                        CatalogView view{v.variant,
                                         static_cast<Facing>(v.facing),
                                         v.mirrored,
                                         sprite(v.image, files),
                                         {},
                                         {}};
                        if (v.shadow)
                            view.shadow = sprite(*v.shadow, files);
                        if (v.coverage) {
                            if (v.coverage->width != v.image.width || v.coverage->height != v.image.height ||
                                v.coverage->pivot_x != v.image.pivot_x || v.coverage->pivot_y != v.image.pivot_y)
                                return std::unexpected("Invalid catalog geometry coverage.");
                            view.coverage = sprite(*v.coverage, files);
                        }
                        for (const auto& s : v.screens) {
                            if (s.quad.size() != 4)
                                return std::unexpected("Invalid screen surface.");
                            CatalogScreen screen;
                            screen.id = s.id;
                            if (s.depth) {
                                if (s.depth->size() != screen.quad.size())
                                    return std::unexpected("Invalid screen surface.");
                                std::array<double, 4> depths;
                                std::ranges::copy(*s.depth, depths.begin());
                                screen.depth = depths;
                            }
                            for (int i = 0; i < 4; ++i) {
                                if (s.quad[i].size() != 2)
                                    return std::unexpected("Invalid screen surface.");
                                screen.quad[i] = {s.quad[i][0], s.quad[i][1]};
                            }
                            view.screens.push_back(std::move(screen));
                        }
                        target.push_back(std::move(view));
                    }
                    return {};
                };
                if (auto decoded = decodeViews(raw.views, item.views); !decoded)
                    return std::unexpected(decoded.error());
                if (raw.style_views)
                    for (const auto& group : *raw.style_views) {
                        if (group.style == pack.style ||
                            std::ranges::find(pack.styles, group.style) == pack.styles.end() ||
                            item.style_views.contains(group.style))
                            return std::unexpected("Invalid object style.");
                        if (auto decoded = decodeViews(group.views, item.style_views[group.style]); !decoded)
                            return std::unexpected(decoded.error());
                    }
                if (!ids.insert(item.id).second || !catalog->items.emplace(item.asset, std::move(item)).second)
                    return std::unexpected("Duplicate catalog item.");
            }
            for (const auto& raw : pack.ground) {
                CatalogGround ground;
                ground.id = raw.id;
                ground.name = raw.name;
                ground.pack_id = raw.pack_id.value_or("preview-version");
                ground.wall_finish = raw.wall_finish.value_or(false);
                ground.category = raw.category;
                ground.category_name = raw.category_name.value_or(raw.category);
                ground.terrain = static_cast<Terrain>(raw.terrain);
                PatternMode mode = PatternMode::Fixed;
                switch (raw.pattern) {
                    case handlers::SpaceResourceGroundPattern::Fixed:
                        mode = PatternMode::Fixed;
                        break;
                    case handlers::SpaceResourceGroundPattern::Cycle:
                        mode = PatternMode::Cycle;
                        break;
                    case handlers::SpaceResourceGroundPattern::Random:
                        mode = PatternMode::Random;
                        break;
                    case handlers::SpaceResourceGroundPattern::Unknown:
                        return std::unexpected("Unsupported ground pattern.");
                }
                ground.appearance = {static_cast<int>(raw.thickness), mode, raw.emissive, raw.translucent};
                for (const auto& p : raw.patterns)
                    ground.patterns.push_back({p.id, static_cast<int>(p.weight), sprite(p.texture, files)});
                if (raw.style_patterns)
                    for (const auto& group : *raw.style_patterns) {
                        if (group.style == pack.style ||
                            std::ranges::find(pack.styles, group.style) == pack.styles.end() ||
                            ground.style_patterns.contains(group.style) || group.patterns.size() != raw.patterns.size())
                            return std::unexpected("Invalid ground style.");
                        auto& target = ground.style_patterns[group.style];
                        for (const auto& p : group.patterns)
                            target.push_back({p.id, static_cast<int>(p.weight), sprite(p.texture, files)});
                    }
                ground.preview = sprite(raw.preview, files);
                if (ground.patterns.empty() || !catalog->ground.emplace(ground.terrain, std::move(ground)).second)
                    return std::unexpected("Invalid ground catalog.");
            }
            return catalog;
        }

        bool same_text(const Catalog& previous, const Catalog& next) {
            // One catalog version is served in every interface language, so a
            // language switch changes only these texts.
            const auto text = [](const auto& entry) {
                return std::tie(entry.second.id, entry.second.name, entry.second.category_name);
            };
            const auto items = [&](const auto& e) { return std::pair{text(e), e.second.style_views.size()}; };
            const auto grounds = [&](const auto& e) { return std::pair{text(e), e.second.style_patterns.size()}; };
            return std::ranges::equal(previous.items, next.items, {}, items, items) &&
                   std::ranges::equal(previous.ground, next.ground, {}, grounds, grounds);
        }
    } // namespace
    Resources::Resources(handlers::RestApi rest, ResourceCache& cache, std::function<void()> changed)
        : rest_(rest)
        , cache_(cache)
        , changed_(std::move(changed)) {}
    Resources::Phase Resources::phase() const { return phase_; }
    std::size_t Resources::completed() const { return completed_; }
    std::size_t Resources::total() const { return total_; }
    void Resources::retain(const Catalog* catalog) {
        accepted_.clear();
        const auto keep = [this](const CatalogSprite& sprite) {
            if (!sprite.source.empty())
                accepted_.push_back(sprite.hash);
        };
        if (catalog) {
            const auto keepViews = [&](const auto& views) {
                for (const auto& view : views) {
                    keep(view.image);
                    if (view.shadow)
                        keep(*view.shadow);
                    if (view.coverage)
                        keep(*view.coverage);
                }
            };
            for (const auto& [asset, item] : catalog->items) {
                keepViews(item.views);
                for (const auto& [style, views] : item.style_views) keepViews(views);
            }
            for (const auto& [terrain, ground] : catalog->ground) {
                keep(ground.preview);
                for (const auto& [style, patterns] : ground.style_patterns)
                    for (const auto& pattern : patterns) keep(pattern.texture);
                for (const auto& pattern : ground.patterns) keep(pattern.texture);
            }
        }
        pin();
    }
    void Resources::pin() {
        auto pins = pack_.required;
        pins.insert(pins.end(), retained_.begin(), retained_.end());
        pins.insert(pins.end(), accepted_.begin(), accepted_.end());
        std::ranges::sort(pins);
        pins.erase(std::unique(pins.begin(), pins.end()), pins.end());
        cache_.pin(std::move(pins));
    }
    void Resources::cancel() {
        ++generation_;
        done_ = {};
        phase_ = Phase::Idle;
        missing_.clear();
    }
    void Resources::load(handlers::ServerId server,
                         handlers::ChannelId channel,
                         bool full,
                         std::function<void(std::expected<ResourceSnapshot, std::string>)> done,
                         std::string pack) {
        cancel();
        if (server != server_ || channel != channel_) {
            available_.reset();
            available_files_.clear();
            server_ = server;
            channel_ = channel;
        }
        done_ = std::move(done);
        full_request_ = full;
        requested_pack_ = full ? pack : std::string{};
        phase_ = Phase::Manifest;
        completed_ = total_ = 0;
        const auto generation = generation_;
        const auto alive = std::weak_ptr(alive_);
        changed_();
        if (alive.expired() || generation != generation_)
            return;
        const auto answer = [this, alive = std::weak_ptr(alive_), generation](const auto& reply) {
            if (alive.expired() || generation != generation_)
                return;
            if (!reply) {
                fail("Could not load this Space's manifest. Try again.");
                return;
            }
            manifest(*reply);
        };
        if (full)
            rest_.servers_channels_space_catalog({.server_id = server, .channel_id = channel, .pack = std::move(pack)},
                                                 answer);
        else
            rest_.servers_channels_space_manifest({.server_id = server, .channel_id = channel}, answer);
    }
    void Resources::manifest(handlers::SpaceResourcePack pack) {
        if (full_request_ && (pack.selected_pack.value_or("") != requested_pack_ || !pack.packs ||
                              !std::ranges::any_of(*pack.packs, [this](const auto& entry) {
                                  return entry.id == requested_pack_ && entry.available;
                              }))) {
            fail("The server returned a different or unavailable Space resource pack.");
            return;
        }
        pack_ = std::move(pack);
        images_.clear();
        files_.clear();
        missing_.clear();
        std::vector<ResourceImage> images;
        if (pack_.document.style.value_or("clay") != pack_.style ||
            std::ranges::find(pack_.styles, pack_.style) == pack_.styles.end()) {
            fail("The Space manifest has an inconsistent style.");
            return;
        }
        for (const auto& image : pack_.images) {
            if (!hash_valid(image.hash) || image.bytes < 1 || image.bytes > 1048576 ||
                !images_.emplace(image.hash, static_cast<std::size_t>(image.bytes)).second) {
                fail("Invalid Space resource list.");
                return;
            }
            images.push_back({image.hash, static_cast<std::size_t>(image.bytes)});
        }
        std::set<std::string> required;
        for (const auto& hash : pack_.required)
            if (!images_.contains(hash) || !required.insert(hash).second) {
                fail("Invalid Space resource dependencies.");
                return;
            }
        // A saved layout does not include objects placed in an unsaved draft.
        // Refresh previously downloaded palette entries too, without fetching
        // the remainder of a pack the user has not requested.
        if (available_ && available_->style == pack_.style && available_->version != pack_.catalog) {
            for (const auto& item : pack_.items) {
                const auto* previous = available_->item(item.id);
                if (!previous || !available_->downloaded(previous->asset))
                    continue;
                for (const auto& view : item.views) {
                    required.insert(view.image.hash);
                    if (view.shadow)
                        required.insert(view.shadow->hash);
                    if (view.coverage)
                        required.insert(view.coverage->hash);
                }
            }
            for (const auto& ground : pack_.ground) {
                const auto previous = std::ranges::find_if(available_->ground, [&](const auto& entry) {
                    return entry.second.id == ground.id;
                });
                if (previous == available_->ground.end() || !available_->downloaded(previous->first))
                    continue;
                required.insert(ground.preview.hash);
                for (const auto& pattern : ground.patterns) required.insert(pattern.texture.hash);
            }
            for (const auto& hash : required)
                if (!images_.contains(hash)) {
                    fail("Invalid Space resource dependencies.");
                    return;
                }
            pack_.required.assign(required.begin(), required.end());
        }
        total_ = required.size();
        for (auto& image : images) image.required = required.contains(image.hash);
        batch_limit_ = 64;
        request_attempts_ = 0;
        request_limit_ = std::max<std::size_t>(1, total_) * 7;
        phase_ = Phase::Cache;
        const auto generation = generation_;
        const auto alive = std::weak_ptr(alive_);
        changed_();
        if (alive.expired() || generation != generation_)
            return;
        cache_.inspect(std::move(images), [this, alive = std::weak_ptr(alive_), generation](auto result) {
            if (alive.expired() || generation != generation_)
                return;
            if (!result) {
                fail(result.error());
                return;
            }
            files_ = std::move(*result);
            for (const auto& hash : pack_.required)
                if (!files_.contains(hash))
                    missing_.push_back(hash);
            completed_ = total_ - missing_.size();
            pin();
            download();
        });
    }
    void Resources::download() {
        if (missing_.empty()) {
            finish();
            return;
        }
        if (request_attempts_ >= request_limit_) {
            fail("The Space resource batch is incomplete. Retry fetching this Space.");
            return;
        }
        phase_ = Phase::Downloading;
        const auto generation = generation_;
        const auto alive = std::weak_ptr(alive_);
        changed_();
        if (alive.expired() || generation != generation_)
            return;
        std::vector<std::string> hashes;
        std::map<std::string, std::size_t> expected;
        std::size_t bytes = 0;
        for (const auto& hash : missing_) {
            if (hashes.size() == batch_limit_ || (!hashes.empty() && bytes + images_.at(hash) > 8 * 1024 * 1024))
                break;
            hashes.push_back(hash);
            expected.emplace(hash, images_.at(hash));
            bytes += images_.at(hash);
        }
        ++request_attempts_;
        rest_.gateway_spaces_images_batch(
            {.body = {.hashes = hashes}},
            [this,
             alive = std::weak_ptr(alive_),
             generation,
             batch_size = hashes.size(),
             expected = std::move(expected)](const api::Answer<handlers::GatewaySpacesImagesBatch>& reply) {
                if (alive.expired() || generation != generation_)
                    return;
                if (!reply) {
                    fail("Could not download Space resources. Try again.");
                    return;
                }
                auto parsed = batch(reply->bytes, expected);
                if (!parsed) {
                    fail(parsed.error());
                    return;
                }
                if (parsed->images.empty()) {
                    if (batch_size <= 1) {
                        fail("The Space resource batch is incomplete. Retry fetching this Space.");
                        return;
                    }
                    batch_limit_ = std::max<std::size_t>(1, batch_size / 2);
                    download();
                    return;
                }
                // The server can hit its read deadline after sending complete records.
                // Keep later requests within the size that made progress in time.
                if (!parsed->missing.empty())
                    batch_limit_ = std::min(batch_limit_, std::max<std::size_t>(1, parsed->images.size() / 2));
                cache_.store(std::move(parsed->images), [this, alive, generation](auto stored) {
                    if (alive.expired() || generation != generation_)
                        return;
                    if (!stored) {
                        fail(stored.error());
                        return;
                    }
                    for (auto& [hash, url] : *stored) {
                        files_[hash] = std::move(url);
                        std::erase(missing_, hash);
                    }
                    completed_ = total_ - missing_.size();
                    download();
                });
            });
    }
    void Resources::finish() {
        auto catalog = decode(pack_, files_);
        if (!catalog) {
            fail(catalog.error());
            return;
        }
        // Layout refreshes omit unused styles. Keep already loaded editor artwork
        // for the same immutable catalog, including pending local overrides.
        if (available_ && available_->version == pack_.catalog && available_->style == pack_.style) {
            for (auto& [key, item] : (*catalog)->items)
                if (auto old = available_->items.find(key); old != available_->items.end())
                    for (const auto& [name, views] : old->second.style_views) item.style_views.try_emplace(name, views);
            for (auto& [key, ground] : (*catalog)->ground)
                if (auto old = available_->ground.find(key); old != available_->ground.end())
                    for (const auto& [name, patterns] : old->second.style_patterns)
                        ground.style_patterns.try_emplace(name, patterns);
        }
        std::shared_ptr<const Catalog> resolved = *catalog;
        if (available_ && available_->version == pack_.catalog && available_->style == pack_.style &&
            available_files_ == files_ && available_->selected_pack == (*catalog)->selected_pack &&
            available_->packs == (*catalog)->packs && same_text(*available_, **catalog))
            resolved = available_;
        phase_ = Phase::Ready;
        auto callback = std::move(done_);
        retained_.clear();
        for (const auto& [hash, source] : files_) retained_.push_back(hash);
        available_ = resolved;
        available_files_ = files_;
        auto snapshot = ResourceSnapshot{pack_.revision,
                                         std::move(pack_.document),
                                         std::move(resolved),
                                         pack_.navigation.value_or(std::vector<handlers::SpaceNavigationFloor>{})};
        pin();
        const auto generation = generation_;
        const auto alive = std::weak_ptr(alive_);
        changed_();
        if (alive.expired() || generation != generation_)
            return;
        if (callback)
            callback(std::move(snapshot));
    }
    void Resources::fail(std::string message) {
        phase_ = Phase::Failed;
        auto callback = std::move(done_);
        const auto generation = generation_;
        const auto alive = std::weak_ptr(alive_);
        changed_();
        if (alive.expired() || generation != generation_)
            return;
        if (callback)
            callback(std::unexpected(std::move(message)));
    }
} // namespace driscord::spaces
