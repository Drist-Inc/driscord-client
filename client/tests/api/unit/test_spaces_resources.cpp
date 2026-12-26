#include "api/spaces/session/resources.hpp"
#include "api/spaces/session/service.hpp"
#include "api/spaces/session/wire_changes.hpp"
#include "fake_api.hpp"
#include <gtest/gtest.h>

namespace {
    using namespace driscord;
    using namespace driscord::spaces;
    const std::string first(64, 'a'), second(64, 'b');
    handlers::SpaceResourcePack pack() {
        handlers::SpaceResourceSprite sprite{.hash = first, .width = 1, .height = 1, .pivot_x = 0, .pivot_y = 0};
        handlers::SpaceResourcePack value;
        value.revision = 1;
        value.catalog = "test";
        value.style = "clay";
        value.styles = {"clay"};
        value.scale = 2;
        value.required = {first};
        value.images = {{.hash = first, .bytes = 4}, {.hash = second, .bytes = 4}};
        value.document = {.id = "3",
                          .origin = {0, 0},
                          .width = 1,
                          .height = 1,
                          .avatar = {0, 0},
                          .spawn = {0, 0},
                          .tiles = {{.terrain = 0, .active = true, .elevation = 0}},
                          .objects = {},
                          .rooms = {}};
        value.ground = {{.id = "grass",
                         .terrain = 0,
                         .name = "Grass",
                         .category = "ground",
                         .thickness = 8,
                         .pattern = handlers::SpaceResourceGroundPattern::Fixed,
                         .emissive = false,
                         .translucent = false,
                         .patterns = {{.id = "plain", .weight = 1, .texture = sprite}},
                         .preview = sprite}};
        return value;
    }
    handlers::SpaceResourcePack full_pack() {
        auto value = pack();
        value.packs.emplace();
        value.packs->push_back({.id = "preview-version", .name = "Preview version", .available = true});
        value.selected_pack = "preview-version";
        return value;
    }
    handlers::SpaceResourcePack coverage_pack() {
        auto value = pack();
        handlers::SpaceResourceItem item;
        item.id = "chair";
        item.asset = static_cast<int>(Asset::Chair);
        item.placement = handlers::SpaceResourceItemPlacement::Floor;
        item.footprint = {{0, 0}};
        item.wall_clearance = std::vector<std::vector<std::int64_t>>{{1, 0}};
        item.render_coverage = std::vector<std::vector<std::int64_t>>{{-1, 0}};
        item.supports.push_back({.id = "edge",
                                 .kind = "decoration",
                                 .at = {0, 3, 12},
                                 .render_coverage = std::vector<std::vector<std::int64_t>>{{0, 1}}});
        for (int facing = 0; facing < 4; ++facing)
            for (const bool mirrored : {false, true}) {
                handlers::SpaceResourceView view;
                view.variant = "default";
                view.facing = facing;
                view.mirrored = mirrored;
                view.image = value.ground.front().preview;
                view.coverage = view.image;
                view.coverage->hash = second;
                item.views.push_back(view);
            }
        value.items.push_back(item);
        value.required.push_back(second);
        return value;
    }
    std::string stream(unsigned char hash = 0xaa, std::string data = "data") {
        std::string bytes = "DSI1";
        bytes += std::string(32, static_cast<char>(hash));
        for (int shift : {24, 16, 8, 0}) bytes += static_cast<char>((data.size() >> shift) & 255);
        return bytes + data;
    }
    struct Cache : ResourceCache {
        std::function<void(std::expected<ResourceFiles, std::string>)> inspect_done, store_done;
        std::vector<ResourceImage> inspected;
        std::vector<ResourceBytes> stored;
        std::vector<std::string> pinned;
        void inspect(std::vector<ResourceImage> values, decltype(inspect_done) done) override {
            inspected = std::move(values);
            inspect_done = std::move(done);
        }
        void store(std::vector<ResourceBytes> values, decltype(store_done) done) override {
            stored = std::move(values);
            store_done = std::move(done);
        }
        void pin(std::vector<std::string> values) override { pinned = std::move(values); }
    };
    struct Loader : testing::Test {
        test_support::FakeApi api;
        Cache cache;
        int done = 0;
        std::optional<ResourceSnapshot> snapshot;
        std::string error;
        Resources resources{handlers::RestApi{api}, cache, [] {}};
        void load(bool full = false, handlers::ChannelId channel = {3}) {
            resources.load({2}, channel, full, [this](auto reply) {
                ++done;
                if (reply)
                    snapshot = std::move(*reply);
                else
                    error = reply.error();
            });
        }
        void manifest() { api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, pack()); }
        void inspect(ResourceFiles files = {}) {
            auto done = std::move(cache.inspect_done);
            ASSERT_TRUE(done);
            done(std::move(files));
        }
    };
    TEST_F(Loader, FetchesOnlyMissingRequiredHashesAndPublishesAfterAtomicCacheWrite) {
        load();
        EXPECT_EQ(resources.phase(), Resources::Phase::Manifest);
        manifest();
        ASSERT_EQ(cache.inspected.size(), 2u);
        EXPECT_TRUE(cache.inspected[0].required);
        EXPECT_FALSE(cache.inspected[1].required);
        EXPECT_EQ(done, 0);
        inspect();
        const auto requests = api.asked<handlers::GatewaySpacesImagesBatch>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().body.hashes, std::vector<std::string>{first});
        EXPECT_EQ(resources.phase(), Resources::Phase::Downloading);
        api.answer(requests.front(), api::Binary{stream()});
        ASSERT_EQ(cache.stored.size(), 1u);
        EXPECT_EQ(done, 0);
        auto stored = std::move(cache.store_done);
        stored(ResourceFiles{{first, "file:///cache/a.png"}});
        ASSERT_EQ(done, 1);
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(resources.completed(), 1u);
        EXPECT_EQ(snapshot->catalog->ground.at(Terrain::Grass).patterns[0].texture.source, "file:///cache/a.png");
    }
    TEST_F(Loader, PartialBatchStoresValidImagesAndRetriesOnlyMissingHashes) {
        auto value = pack();
        value.required = {first, second};
        load();
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, value);
        inspect();

        const auto requests = api.asked<handlers::GatewaySpacesImagesBatch>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().body.hashes, (std::vector<std::string>{first, second}));
        api.answer(requests.front(), api::Binary{stream()});
        ASSERT_EQ(cache.stored.size(), 1u);
        EXPECT_EQ(cache.stored.front().image.hash, first);
        auto stored = std::move(cache.store_done);
        stored(ResourceFiles{{first, "file:///cache/first.png"}});

        const auto retry = api.asked<handlers::GatewaySpacesImagesBatch>();
        ASSERT_EQ(retry.size(), 1u);
        EXPECT_EQ(retry.front().body.hashes, std::vector<std::string>{second});
        api.answer(retry.front(), api::Binary{stream(0xbb)});
        ASSERT_TRUE(cache.store_done);
        stored = std::move(cache.store_done);
        stored(ResourceFiles{{second, "file:///cache/second.png"}});

        EXPECT_TRUE(api.asked<handlers::GatewaySpacesImagesBatch>().empty());
        ASSERT_EQ(done, 1);
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(resources.phase(), Resources::Phase::Ready);
        EXPECT_EQ(resources.completed(), 2u);
    }
    TEST_F(Loader, SplitsAZeroProgressBatchAndStopsWhenOneHashStillFails) {
        auto value = pack();
        value.required = {first, second};
        load();
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, value);
        inspect();

        const auto requests = api.asked<handlers::GatewaySpacesImagesBatch>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().body.hashes, (std::vector<std::string>{first, second}));
        api.answer(requests.front(), api::Binary{"DSI1"});
        const auto retry = api.asked<handlers::GatewaySpacesImagesBatch>();
        ASSERT_EQ(retry.size(), 1u);
        EXPECT_EQ(retry.front().body.hashes, std::vector<std::string>{first});

        api.answer(retry.front(), api::Binary{"DSI1"});
        EXPECT_TRUE(api.asked<handlers::GatewaySpacesImagesBatch>().empty());
        EXPECT_EQ(resources.phase(), Resources::Phase::Failed);
        EXPECT_EQ(done, 1);
        EXPECT_EQ(error, "The Space resource batch is incomplete. Retry fetching this Space.");
        EXPECT_FALSE(cache.store_done);
    }
    TEST_F(Loader, MixedStylesResolvePerElementAndShareCachedFiles) {
        auto value = coverage_pack();
        value.styles.push_back("paper");
        auto& item = value.items.front();
        auto& ground = value.ground.front();
        item.style_views.emplace().push_back({.style = "paper", .views = item.views});
        for (auto& view : item.style_views->front().views) view.image.hash = second;
        ground.style_patterns.emplace().push_back({.style = "paper", .patterns = ground.patterns});
        ground.style_patterns->front().patterns.front().texture.hash = second;
        load();
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, value);
        inspect({{first, "clay.png"}, {second, "paper.png"}});
        ASSERT_TRUE(snapshot) << error;
        const auto& catalog = *snapshot->catalog;
        ASSERT_TRUE(catalog.downloaded(Asset::Chair, "paper"));
        EXPECT_EQ(catalog.view(Asset::Chair, Facing::NorthEast, true, "paper")->image.source, "paper.png");
        EXPECT_EQ(catalog.view(Asset::Chair, Facing::NorthEast, true)->image.source, "clay.png");
        ASSERT_TRUE(catalog.downloaded(Terrain::Grass, "paper"));
        EXPECT_EQ(catalog.pattern(Terrain::Grass, {}, "paper")->texture.source, "paper.png");
        EXPECT_EQ(catalog.pattern(Terrain::Grass, {}, "clay")->texture.source, "clay.png");
        EXPECT_FALSE(catalog.downloaded(Terrain::Grass, "missing"));
        EXPECT_TRUE(api.asked<handlers::GatewaySpacesImagesBatch>().empty());
    }
    TEST_F(Loader, GeometryCoverageMustBeDownloadedBeforeItsItemIsAvailable) {
        load();
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, coverage_pack());
        inspect({{first, "file:///art.png"}});
        EXPECT_EQ(done, 0);
        const auto requests = api.asked<handlers::GatewaySpacesImagesBatch>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().body.hashes, std::vector<std::string>{second});
        api.answer(requests.front(), api::Binary{stream(0xbb)});
        ASSERT_TRUE(cache.store_done);
        auto stored = std::move(cache.store_done);
        stored(ResourceFiles{{second, "file:///coverage.png"}});
        ASSERT_TRUE(snapshot);
        EXPECT_TRUE(snapshot->catalog->downloaded(Asset::Chair));
        EXPECT_EQ(snapshot->catalog->items.at(Asset::Chair).wall_clearance, (std::vector<Cell>{{1, 0}}));
        const auto& item = snapshot->catalog->items.at(Asset::Chair);
        EXPECT_EQ(item.render_coverage, (std::vector<Cell>{{-1, 0}}));
        ASSERT_EQ(item.supports.size(), 1u);
        EXPECT_EQ(item.supports.front().render_coverage, (std::vector<Cell>{{0, 1}}));
        const auto* view = snapshot->catalog->view(Asset::Chair, Facing::NorthEast, false);
        ASSERT_NE(view, nullptr);
        ASSERT_TRUE(view->coverage);
        EXPECT_EQ(view->hit_image().source, "file:///coverage.png");
        resources.retain(snapshot->catalog.get());
        EXPECT_NE(std::ranges::find(cache.pinned, second), cache.pinned.end());
    }
    TEST_F(Loader, CoverageRefreshFetchesTheNewMaskAndPinsTheAcceptedOneUntilAdoption) {
        load();
        auto original = coverage_pack();
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, original);
        inspect({{first, "file:///art.png"}, {second, "file:///old-coverage.png"}});
        ASSERT_TRUE(snapshot);
        resources.retain(snapshot->catalog.get());
        const std::string third(64, 'c');
        auto newer = original;
        newer.catalog = "new-mask";
        newer.required = {first};
        newer.images = {{.hash = first, .bytes = 4}, {.hash = third, .bytes = 4}};
        for (auto& view : newer.items.front().views) view.coverage->hash = third;
        load();
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, newer);
        inspect({{first, "file:///art.png"}});
        const auto requests = api.asked<handlers::GatewaySpacesImagesBatch>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().body.hashes, std::vector<std::string>{third});
        api.answer(requests.front(), api::Binary{stream(0xcc)});
        auto stored = std::move(cache.store_done);
        stored(ResourceFiles{{third, "file:///new-coverage.png"}});
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->catalog->version, "new-mask");
        EXPECT_NE(std::ranges::find(cache.pinned, second), cache.pinned.end());
        resources.retain(snapshot->catalog.get());
        EXPECT_EQ(cache.pinned, (std::vector<std::string>{first, third}));
    }
    TEST_F(Loader, RejectsCoverageThatDoesNotMatchTheVisualImageGeometry) {
        for (int field = 0; field < 4; ++field) {
            load();
            auto invalid = coverage_pack();
            auto& mask = *invalid.items.front().views.front().coverage;
            if (field == 0)
                ++mask.width;
            else if (field == 1)
                ++mask.height;
            else if (field == 2)
                ++mask.pivot_x;
            else
                ++mask.pivot_y;
            api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, invalid);
            inspect({{first, "file:///art.png"}, {second, "file:///coverage.png"}});
            EXPECT_EQ(resources.phase(), Resources::Phase::Failed);
            EXPECT_EQ(error, "Invalid catalog geometry coverage.");
        }
    }
    TEST_F(Loader, WarmCacheDoesNotDownloadAndCancelledCacheCallbackCannotPublish) {
        load();
        manifest();
        inspect({{first, "file:///cached.png"}});
        EXPECT_EQ(done, 1);
        EXPECT_TRUE(api.asked<handlers::GatewaySpacesImagesBatch>().empty());
        load();
        manifest();
        auto stale = std::move(cache.inspect_done);
        resources.cancel();
        stale(ResourceFiles{{first, "file:///stale.png"}});
        EXPECT_EQ(done, 1);
        EXPECT_EQ(resources.phase(), Resources::Phase::Idle);
    }
    TEST_F(Loader, ServerNamesAndCategoryLabelsReachTheCatalog) {
        load();
        auto value = coverage_pack();
        value.ground.front().name = "Трава";
        value.ground.front().category_name = "Земля";
        value.items.front().name = "Стул";
        value.items.front().category = "seating";
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, value);
        inspect({{first, "file:///first.png"}, {second, "file:///second.png"}});
        ASSERT_EQ(done, 1);
        ASSERT_TRUE(snapshot);
        const auto& ground = snapshot->catalog->ground.at(Terrain::Grass);
        EXPECT_EQ(ground.name, "Трава");
        EXPECT_EQ(ground.category_name, "Земля");
        const auto* item = snapshot->catalog->item("chair");
        ASSERT_NE(item, nullptr);
        EXPECT_EQ(item->name, "Стул");
        EXPECT_EQ(item->category_name, "seating");
    }
    TEST_F(Loader, NamesInAnotherLanguageReplaceTheUnchangedCatalog) {
        load();
        manifest();
        inspect({{first, "file:///cached.png"}});
        ASSERT_TRUE(snapshot);
        const auto catalog = snapshot->catalog;

        load();
        auto translated = pack();
        translated.ground.front().name = "Трава";
        translated.ground.front().category_name = "Земля";
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, translated);
        inspect({{first, "file:///cached.png"}});
        ASSERT_TRUE(snapshot);
        EXPECT_NE(snapshot->catalog, catalog);
        EXPECT_EQ(snapshot->catalog->version, catalog->version);
        EXPECT_EQ(snapshot->catalog->ground.at(Terrain::Grass).name, "Трава");
        EXPECT_EQ(snapshot->catalog->ground.at(Terrain::Grass).category_name, "Земля");
    }
    TEST_F(Loader, StaleManifestCannotReplaceNewSpace) {
        load();
        load(false, {4});
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, pack());
        EXPECT_FALSE(cache.inspect_done);
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {4}}, pack());
        inspect({{first, "file:///current.png"}});
        EXPECT_EQ(done, 1);
    }
    TEST_F(Loader, UnchangedArtworkReusesTheCatalogAcrossLayoutRevisions) {
        load();
        manifest();
        inspect({{first, "file:///cached.png"}});
        ASSERT_TRUE(snapshot);
        const auto catalog = snapshot->catalog;
        load();
        auto newer = pack();
        newer.revision = 2;
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, newer);
        inspect({{first, "file:///cached.png"}});
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->revision, 2);
        EXPECT_EQ(snapshot->catalog, catalog);
        load();
        manifest();
        inspect({{first, "file:///relocated.png"}});
        ASSERT_TRUE(snapshot);
        EXPECT_NE(snapshot->catalog, catalog);
        EXPECT_EQ(snapshot->catalog->ground.at(Terrain::Grass).patterns[0].texture.source, "file:///relocated.png");
    }
    TEST_F(Loader, ReusingAWarmCatalogStillRejectsMalformedMetadata) {
        load();
        manifest();
        inspect({{first, "file:///cached.png"}});
        ASSERT_TRUE(snapshot);
        load();
        auto malformed = pack();
        malformed.ground.push_back(malformed.ground.front());
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, malformed);
        inspect({{first, "file:///cached.png"}});
        EXPECT_EQ(resources.phase(), Resources::Phase::Failed);
        EXPECT_FALSE(error.empty());
    }
    TEST_F(Loader, AcceptedArtworkRemainsPinnedUntilAReplacementIsAccepted) {
        load();
        manifest();
        inspect({{first, "file:///accepted.png"}});
        ASSERT_TRUE(snapshot);
        resources.retain(snapshot->catalog.get());
        load();
        auto replacement = pack();
        replacement.catalog = "new-art";
        replacement.images = {{.hash = second, .bytes = 4}};
        replacement.required = {second};
        replacement.ground.front().preview.hash = second;
        replacement.ground.front().patterns.front().texture.hash = second;
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, replacement);
        inspect({{second, "file:///candidate.png"}});
        ASSERT_TRUE(snapshot);
        EXPECT_NE(std::ranges::find(cache.pinned, first), cache.pinned.end());
        EXPECT_NE(std::ranges::find(cache.pinned, second), cache.pinned.end());
        resources.retain(snapshot->catalog.get());
        EXPECT_EQ(cache.pinned, std::vector<std::string>{second});
    }
    TEST_F(Loader, RejectsTruncatedMissingDuplicateAndUnexpectedImages) {
        for (const auto& bytes : std::vector<std::string>{"DSI1",
                                                          stream().substr(0, 39),
                                                          stream(0xbb),
                                                          stream() + stream().substr(4),
                                                          stream(0xaa, "")}) {
            load();
            manifest();
            inspect();
            const auto requests = api.asked<handlers::GatewaySpacesImagesBatch>();
            ASSERT_EQ(requests.size(), 1u);
            api.answer(requests.front(), api::Binary{bytes});
            EXPECT_EQ(resources.phase(), Resources::Phase::Failed);
            EXPECT_FALSE(cache.store_done);
            EXPECT_FALSE(error.empty());
        }
    }
    TEST_F(Loader, DiskFailurePreservesPreviouslyCompletedSnapshotAndAllowsRetry) {
        load();
        manifest();
        inspect({{first, "file:///old.png"}});
        ASSERT_TRUE(snapshot);
        load();
        auto newer = pack();
        newer.revision = 2;
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, newer);
        inspect();
        const auto requests = api.asked<handlers::GatewaySpacesImagesBatch>();
        api.answer(requests.front(), api::Binary{stream()});
        auto stored = std::move(cache.store_done);
        stored(std::unexpected("disk full"));
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->revision, 1);
        EXPECT_EQ(error, "disk full");
        load();
        manifest();
        inspect({{first, "file:///retry.png"}});
        EXPECT_EQ(resources.phase(), Resources::Phase::Ready);
    }
    TEST_F(Loader, FullPackUsesDedicatedAuthorizedEndpoint) {
        load(true);
        EXPECT_EQ(api.asked<handlers::ServersChannelsSpaceCatalog>().size(), 1u);
        api.answer(handlers::ServersChannelsSpaceCatalog{{2}, {3}, "preview-version"}, full_pack());
        inspect({{first, "file:///full.png"}});
        EXPECT_EQ(done, 1);
        ASSERT_TRUE(snapshot);
        EXPECT_EQ(snapshot->catalog->selected_pack, "preview-version");
        ASSERT_EQ(snapshot->catalog->packs.size(), 1u);
        EXPECT_EQ(snapshot->catalog->packs.front().id, "preview-version");
    }
    TEST_F(Loader, FullPackMustBeTheRequestedAvailableCollection) {
        for (int invalid = 0; invalid < 5; ++invalid) {
            load(true);
            auto value = full_pack();
            if (invalid == 0)
                value.selected_pack.reset();
            else if (invalid == 1)
                value.selected_pack = "another-pack";
            else if (invalid == 2)
                value.packs->front().available = false;
            else if (invalid == 3)
                value.packs->clear();
            else
                value.packs.reset();
            api.answer(handlers::ServersChannelsSpaceCatalog{{2}, {3}, "preview-version"}, std::move(value));
            EXPECT_EQ(resources.phase(), Resources::Phase::Failed);
            EXPECT_EQ(done, invalid + 1);
            EXPECT_FALSE(snapshot);
        }
    }
    TEST_F(Loader, PublicationRefreshesDownloadedPaletteArtBeforePublishingTheSnapshot) {
        auto original = full_pack();
        auto optional = original.ground.front();
        optional.id = "stone";
        optional.terrain = 1;
        optional.preview.hash = optional.patterns.front().texture.hash = second;
        original.ground.push_back(optional);
        original.required.push_back(second);
        handlers::SpaceResourceItem chair;
        chair.id = "chair";
        chair.asset = 1;
        chair.placement = handlers::SpaceResourceItemPlacement::Floor;
        chair.footprint = {{0, 0}};
        for (int facing = 0; facing < 4; ++facing)
            for (bool mirrored : {false, true}) {
                handlers::SpaceResourceView view;
                view.variant = "default";
                view.facing = facing;
                view.mirrored = mirrored;
                view.image = optional.preview;
                view.shadow = optional.preview;
                chair.views.push_back(view);
            }
        original.items.push_back(chair);
        load(true);
        api.answer(handlers::ServersChannelsSpaceCatalog{{2}, {3}, "preview-version"}, original);
        inspect({{first, "file:///grass.png"}, {second, "file:///old-stone.png"}});
        ASSERT_TRUE(snapshot);
        ASSERT_TRUE(snapshot->catalog->downloaded(Terrain::Stone));
        ASSERT_TRUE(snapshot->catalog->downloaded(Asset::Chair));

        auto newer = original;
        newer.catalog = "new-art";
        newer.required = {first};
        const std::string third(64, 'c'), fourth(64, 'd');
        newer.images = {{.hash = first, .bytes = 4}, {.hash = third, .bytes = 4}, {.hash = fourth, .bytes = 4}};
        newer.ground.back().preview.hash = newer.ground.back().patterns.front().texture.hash = third;
        for (auto& view : newer.items.front().views) view.image.hash = view.shadow->hash = third;
        auto unrequested = newer.ground.back();
        unrequested.id = "new-ground";
        unrequested.terrain = 2;
        unrequested.preview.hash = unrequested.patterns.front().texture.hash = fourth;
        newer.ground.push_back(unrequested);
        load();
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, newer);
        inspect({{first, "file:///grass.png"}});
        const auto requests = api.asked<handlers::GatewaySpacesImagesBatch>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests.front().body.hashes, std::vector<std::string>{third});
        EXPECT_EQ(snapshot->catalog->version, "test");
        api.answer(requests.front(), api::Binary{stream(0xcc)});
        auto stored = std::move(cache.store_done);
        ASSERT_TRUE(stored);
        stored(ResourceFiles{{third, "file:///new-stone.png"}});
        EXPECT_EQ(snapshot->catalog->version, "new-art");
        EXPECT_TRUE(snapshot->catalog->downloaded(Terrain::Stone));
        EXPECT_TRUE(snapshot->catalog->downloaded(Asset::Chair));
        EXPECT_FALSE(snapshot->catalog->downloaded(Terrain::Wood));
        EXPECT_EQ(cache.pinned, (std::vector<std::string>{first, third}));
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceCatalog>().empty());
    }
    TEST(SpaceCommandService, SparseSaveAcknowledgesCanonicalStateAndFailureKeepsAuthority) {
        test_support::FakeApi api;
        Cache cache;
        int layouts = 0;
        Service service{{1}, handlers::RestApi{api}, {.layout = [&](const auto&, auto) { ++layouts; }}, cache};
        service.open({2}, {3});
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, pack());
        ASSERT_TRUE(cache.inspect_done);
        auto inspect = std::move(cache.inspect_done);
        inspect(ResourceFiles{{first, "/cache/a.png"}});
        api.answer(handlers::ServersChannelsSpaceEnter{{2}, {3}},
                   handlers::SpaceOccupancy{.occupancy_revision = 1,
                                            .occupants = {{.user_id = {1}, .cell = {0, 0}, .room_id = 1}}});
        ASSERT_EQ(service.phase(), Service::Phase::Ready);
        ASSERT_TRUE(service.document()->catalog);
        auto draft = *service.document();
        draft.rooms.front().name = "Changed";
        service.save(draft);
        auto requests = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_TRUE(requests.front().body.operations.front().changes->tiles.empty());
        EXPECT_EQ(requests.front().body.operations.front().changes->rooms.size(), 1u);
        const auto failed_id = requests.front().body.request_id;
        api.fail(requests.front(), 409);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_NE(service.document()->rooms.front().name, "Changed");
        EXPECT_FALSE(service.error().empty());
        service.save(draft);
        requests = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_NE(requests.front().body.request_id, failed_id);
        api.answer(requests.front(),
                   handlers::SpaceLayoutPatch{.base_revision = 1,
                                              .revision = 2,
                                              .catalog = "test",
                                              .changes = *requests.front().body.operations.front().changes,
                                              .navigation = {}});
        EXPECT_EQ(service.revision(), 2);
        EXPECT_EQ(service.document()->rooms.front().name, "Changed");
        EXPECT_TRUE(service.error().empty());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceManifest>().empty());
        EXPECT_EQ(layouts, 2);
    }
    TEST(SpaceCommandService, OccupancyDeltaGapFetchesOneBaselineWithoutEntryOrMovement) {
        test_support::FakeApi api;
        Cache cache;
        Service service{{1}, handlers::RestApi{api}, {}, cache};
        service.open({2}, {3});
        api.answer(handlers::ServersChannelsSpaceManifest{{2}, {3}}, pack());
        ASSERT_TRUE(cache.inspect_done);
        auto inspect = std::move(cache.inspect_done);
        inspect(ResourceFiles{{first, "file:///grass.png"}});
        api.answer(handlers::ServersChannelsSpaceEnter{{2}, {3}},
                   handlers::SpaceOccupancy{.occupancy_revision = 1,
                                            .occupants = {{.user_id = {1}, .cell = {0, 0}, .room_id = 1}}});
        handlers::SpaceOccupancyFrame delta;
        delta.server_id = {2};
        delta.channel_id = {3};
        delta.occupancy_revision = 2;
        delta.base_revision = 1;
        delta.removed_user_ids = std::vector<handlers::UserId>{};
        delta.occupants = {{.user_id = {2}, .cell = {1, 1}, .room_id = 1}};
        service.update(delta);
        ASSERT_EQ(service.occupants().size(), 2u);
        delta.occupancy_revision = 3;
        delta.base_revision = 2;
        delta.removed_user_ids = std::vector<handlers::UserId>{{2}};
        delta.occupants.clear();
        service.update(delta);
        ASSERT_EQ(service.occupants().size(), 1u);
        delta.occupancy_revision = 5;
        delta.base_revision = 4;
        service.update(delta);
        delta.occupancy_revision = 6;
        delta.base_revision = 5;
        service.update(delta);
        EXPECT_EQ(api.asked<handlers::ServersChannelsSpaceOccupancyGet>().size(), 1u);
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceEnter>().empty());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceMove>().empty());
        api.answer(handlers::ServersChannelsSpaceOccupancyGet{{2}, {3}},
                   handlers::SpaceOccupancy{.occupancy_revision = 6,
                                            .occupants = {{.user_id = {1}, .cell = {0, 0}, .room_id = 1}}});
        EXPECT_EQ(service.occupants().size(), 1u);
        EXPECT_EQ(service.document()->avatar, (Cell{0, 0}));
    }
} // namespace
