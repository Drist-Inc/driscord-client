#include "api/spaces/session/rosters.hpp"
#include "api/spaces/session/service.hpp"
#include "api/spaces/session/wire_changes.hpp"
#include "api/spaces/session/wire_document.hpp"
#include "fake_api.hpp"
#include "support/space_layout.hpp"

#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <string_view>
#include <utility>

namespace {
    using namespace driscord;
    constexpr handlers::UserId self{1};
    constexpr handlers::ServerId server{2};
    constexpr handlers::ChannelId channel{3};
    constexpr handlers::ChannelId second{4};
    const handlers::ServersChannelsSpaceEnter resume{server, channel, handlers::SpaceEnterRequest{.resume = true}};
    constexpr std::string_view service_image = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

    struct ServiceCache : spaces::ResourceCache {
        void inspect(std::vector<spaces::ResourceImage> images,
                     std::function<void(std::expected<spaces::ResourceFiles, std::string>)> done) override {
            spaces::ResourceFiles files;
            for (const auto& image : images) files.emplace(image.hash, "file:///service-test/" + image.hash);
            done(std::move(files));
        }
        void store(std::vector<spaces::ResourceBytes>,
                   std::function<void(std::expected<spaces::ResourceFiles, std::string>)> done) override {
            done(std::unexpected("Unexpected service fixture download."));
        }
        void pin(std::vector<std::string>) override {}
    };

    handlers::SpaceResourcePack manifest(const test_support::SpaceLayout& layout) {
        handlers::SpaceResourcePack pack;
        pack.revision = layout.revision;
        pack.document = layout.document;
        pack.catalog = "service-test";
        pack.style = "clay";
        pack.styles = {"clay"};
        pack.scale = 2;
        pack.required = {std::string{service_image}};
        pack.images = {{.hash = std::string{service_image}, .bytes = 4}};
        const handlers::SpaceResourceSprite sprite{.hash = std::string{service_image},
                                                   .width = 1,
                                                   .height = 1,
                                                   .pivot_x = 0,
                                                   .pivot_y = 0};
        handlers::SpaceResourceItem chair;
        chair.id = "chair";
        chair.asset = static_cast<int>(spaces::Asset::Chair);
        chair.name = "Chair";
        chair.category = "fixture";
        chair.placement = handlers::SpaceResourceItemPlacement::Floor;
        chair.footprint = {{0, 0}};
        chair.blocks_avatars = true;
        chair.mirrorable = false;
        for (int facing = 0; facing < 4; ++facing)
            for (bool mirrored : {false, true})
                chair.views.push_back(
                    {.variant = "default", .facing = facing, .mirrored = mirrored, .image = sprite, .screens = {}});
        pack.items = {chair};
        for (int terrain = 0; terrain <= static_cast<int>(spaces::Terrain::NeonPink); ++terrain) {
            const auto value = static_cast<spaces::Terrain>(terrain);
            pack.ground.push_back({.id = std::string{spaces::terrain_name(value)},
                                   .terrain = terrain,
                                   .name = std::string{spaces::terrain_name(value)},
                                   .category = "ground",
                                   .thickness = spaces::terrain_appearance(value).thickness,
                                   .pattern = handlers::SpaceResourceGroundPattern::Fixed,
                                   .emissive = spaces::terrain_appearance(value).emissive,
                                   .translucent = spaces::terrain_appearance(value).translucent,
                                   .patterns = {{.id = "plain", .weight = 1, .texture = sprite}},
                                   .preview = sprite});
        }
        return pack;
    }
    handlers::SpaceResourcePack full_catalog(const test_support::SpaceLayout& layout) {
        auto pack = manifest(layout);
        pack.packs.emplace();
        pack.packs->push_back({.id = "preview-version", .name = "Preview version", .available = true});
        pack.selected_pack = "preview-version";
        return pack;
    }

    test_support::SpaceLayout layout(std::int64_t revision = 1) {
        auto scene = spaces::Scene::demonstration();
        auto document = scene.document();
        std::erase_if(document.objects, [](const auto& object) { return object.asset != spaces::Asset::Chair; });
        return {.revision = revision, .document = spaces::encode_document(document)};
    }
    handlers::SpaceOccupancy occupancy(std::int64_t revision, spaces::Cell cell) {
        return {.occupancy_revision = revision,
                .occupants = {{.user_id = self, .cell = {cell.x, cell.y}, .room_id = 0}}};
    }
    void answer_save(test_support::FakeApi& api,
                     const handlers::ServersChannelsSpaceCommands& request,
                     std::int64_t revision = 0) {
        const auto& operation = request.body.operations.front();
        api.answer(request,
                   handlers::SpaceLayoutPatch{.base_revision = request.body.revision,
                                              .revision = revision > 0 ? revision : request.body.revision + 1,
                                              .catalog = request.body.catalog,
                                              .changes = *operation.changes,
                                              .navigation = {}});
    }
    class SpacesServiceTest : public testing::Test {
    protected:
        test_support::FakeApi api;
        ServiceCache cache;
        int layouts = 0;
        int failures = 0;
        std::function<void()> retry;
        std::chrono::milliseconds delay{};
        const handlers::ServersChannelsSpaceOccupancyHeartbeat beat{
            server,
            channel,
            handlers::SpaceHeartbeatRequest{.voice = handlers::VoiceMode::Active}};
        bool refresh_deferred = false;
        int restored = 0;
        std::vector<spaces::Motion> motions;
        std::vector<spaces::Service::LayoutChange> layout_changes;
        spaces::Service service{self,
                                handlers::RestApi{api},
                                {
                                    .changed = [] {},
                                    .layout =
                                        [this](const auto&, auto change) {
                                            ++layouts;
                                            layout_changes.push_back(change);
                                        },
                                    .movement = [this](const auto& motion) { motions.push_back(motion); },
                                    .failed = [this](const auto&) { ++failures; },
                                    .resources = {},
                                    .retry_after =
                                        [this](auto wait, auto task) {
                                            EXPECT_FALSE(retry);
                                            delay = wait;
                                            retry = std::move(task);
                                        },
                                    .refresh_deferred = [this] { return refresh_deferred; },
                                    .restored = [this] { ++restored; },
                                },
                                cache};
        void answer_manifest(handlers::ChannelId target = channel, test_support::SpaceLayout value = layout()) {
            api.answer(handlers::ServersChannelsSpaceManifest{server, target}, manifest(value));
        }
        void join() {
            service.open(server, channel);
            answer_manifest();
            api.answer(handlers::ServersChannelsSpaceEnter{server, channel}, occupancy(1, {2, 7}));
            ASSERT_EQ(service.phase(), spaces::Service::Phase::Ready);
        }
    };
    class CollaborativeSpacesTest : public testing::Test {
    protected:
        test_support::FakeApi api;
        ServiceCache cache;
        spaces::Editor editor;
        spaces::DraftSelection selection;
        bool canvas_open = false;
        spaces::Scene draft = spaces::Scene::demonstration();
        spaces::Service service{self,
                                handlers::RestApi{api},
                                {.changed = [] {},
                                 .layout =
                                     [this](const auto& doc, auto) {
                                         draft = spaces::Scene::from_document(doc).value();
                                         editor.reset(draft);
                                     },
                                 .movement = {},
                                 .failed = [](const auto&) {},
                                 .resources = {},
                                 .reconcile =
                                     [this](const auto& base, const auto& remote, int& room) {
                                         selection.saving_room = room;
                                         auto state = spaces::rebase_draft(editor, draft, base, remote, selection);
                                         room = selection.saving_room;
                                         return state;
                                     },
                                 .draft = [this] { return draft.document(); },
                                 .editing_canvas = [this] { return canvas_open; }},
                                cache};

        void SetUp() override {
            service.open(server, channel);
            api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, manifest(layout()));
            api.answer(handlers::ServersChannelsSpaceEnter{server, channel}, occupancy(1, {2, 7}));
            ASSERT_EQ(service.phase(), spaces::Service::Phase::Ready);
        }
        void paint(int x) {
            editor.begin_stroke(draft, {.terrain = spaces::Terrain::Wood});
            ASSERT_TRUE(editor.sample(draft, {x, 0}));
            editor.end_stroke(draft);
        }
        auto writes() const { return api.asked<handlers::ServersChannelsSpaceCommands>(); }
        void snapshot(const spaces::SceneDocument& remote, int revision = 2) {
            api.answer(handlers::ServersChannelsSpaceManifest{server, channel},
                       manifest({.revision = revision, .document = spaces::encode_document(remote)}));
        }
    };

    TEST_F(CollaborativeSpacesTest, OpenEditorRefreshesFullCatalogWhenTheSpaceChangesStyle) {
        canvas_open = true;
        service.download_catalog();
        const handlers::ServersChannelsSpaceCatalog catalog{server, channel, "preview-version"};
        api.answer(catalog, full_catalog(layout()));
        service.reload();
        auto next = full_catalog(layout(2));
        next.style = "paper";
        next.styles = {"clay", "paper"};
        next.document.style = "paper";
        api.answer(catalog, next);
        EXPECT_EQ(draft.style(), "paper");
        EXPECT_EQ(draft.catalog()->selected_pack, "preview-version");
    }

    TEST_F(CollaborativeSpacesTest, SaveCoalescesChangesAndWaitsForTheLastStroke) {
        paint(0);
        service.save(draft.document());
        ASSERT_TRUE(service.editing_during_save());
        paint(1);
        editor.begin_stroke(draft, {.action = spaces::BrushAction::Raise});
        ASSERT_TRUE(editor.sample(draft, {3, 0}));
        ASSERT_EQ(writes().size(), 1u);
        answer_save(api, writes().front());
        EXPECT_TRUE(writes().empty());
        ASSERT_TRUE(editor.stroking());
        ASSERT_TRUE(editor.sample(draft, {4, 0}));
        ASSERT_TRUE(editor.sample(draft, {3, 0}));
        editor.end_stroke(draft);
        service.stroke_finished();
        const auto follow = writes();
        ASSERT_EQ(follow.size(), 1u);
        EXPECT_EQ(follow.front().body.revision, 2);
        EXPECT_EQ(follow.front().body.operations.front().changes->tiles.size(), 3u);
        answer_save(api, follow.front());
        EXPECT_TRUE(writes().empty());
        EXPECT_EQ(service.document()->tiles[3].elevation, 1);
        EXPECT_EQ(service.document()->tiles[4].elevation, 1);
        EXPECT_FALSE(editor.can_undo());
    }

    TEST_F(CollaborativeSpacesTest, NewerGatewayRevisionIsMergedBeforeFollowUp) {
        paint(0);
        service.save(draft.document());
        auto remote = draft.document();
        remote.tiles[3].terrain = spaces::Terrain::Stone;
        paint(1);
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 3});
        answer_save(api, writes().front(), 2);
        ASSERT_TRUE(writes().empty());
        snapshot(remote, 3);
        const auto pending = writes();
        ASSERT_EQ(pending.size(), 1u);
        EXPECT_EQ(pending[0].body.revision, 3);
        ASSERT_EQ(pending[0].body.operations.front().changes->tiles.size(), 1u);
        answer_save(api, pending[0]);
        EXPECT_EQ(draft.terrain({1, 0}), spaces::Terrain::Wood);
        EXPECT_EQ(draft.terrain({3, 0}), spaces::Terrain::Stone);
        EXPECT_TRUE(writes().empty());
    }

    TEST_F(CollaborativeSpacesTest, ScopedRetryNeverPublishesOtherChanges) {
        paint(0);
        auto room = *draft.default_room();
        room.name = "New title";
        ASSERT_TRUE(draft.update_room(room));
        service.save(draft.document(), room.id);
        ASSERT_EQ(writes().size(), 1u);
        EXPECT_FALSE(service.editing_during_save());
        api.fail(writes().front(), 409);
        auto remote = *service.document();
        remote.tiles[1].terrain = spaces::Terrain::Stone;
        snapshot(remote);
        const auto retry = writes();
        ASSERT_EQ(retry.size(), 1u);
        EXPECT_TRUE(retry.front().body.operations.front().changes->tiles.empty());
        answer_save(api, retry.front());
        EXPECT_TRUE(writes().empty());
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Grass);
        EXPECT_EQ(draft.terrain({0, 0}), spaces::Terrain::Wood);
        EXPECT_EQ(draft.terrain({1, 0}), spaces::Terrain::Stone);
        EXPECT_EQ(draft.default_room()->name, "New title");
    }

    TEST_F(CollaborativeSpacesTest, RetryUsesLatestDraftAndNeverPostsTheRemoteEdit) {
        paint(0);
        service.save(draft.document());
        ASSERT_EQ(writes().size(), 1u);
        api.fail(writes().front(), 500);
        service.save(draft.document());
        ASSERT_EQ(writes().size(), 1u);
        const auto stale = writes().front();
        paint(1);
        api.fail(stale, 409);
        auto remote = *service.document();
        remote.tiles[3].terrain = spaces::Terrain::Stone;
        snapshot(remote);
        const auto follow = writes();
        ASSERT_EQ(follow.size(), 1u);
        EXPECT_NE(follow.front().body.request_id, stale.body.request_id);
        EXPECT_EQ(follow.front().body.revision, 2);
        EXPECT_EQ(follow.front().body.operations.front().changes->tiles.size(), 2u);
        answer_save(api, follow.front());
        EXPECT_EQ(service.document()->tiles[3].terrain, spaces::Terrain::Stone);
        EXPECT_TRUE(writes().empty());
    }

    TEST_F(CollaborativeSpacesTest, NoRetryWithoutRevisionProgressOrAfterSecondRejection) {
        paint(0);
        service.save(draft.document());
        api.fail(writes().front(), 409);
        snapshot(*service.document(), 1);
        EXPECT_TRUE(writes().empty());
        EXPECT_FALSE(service.error().empty());
        service.save(draft.document());
        ASSERT_EQ(writes().size(), 1u);
        api.fail(writes().front(), 409);
        snapshot(*service.document());
        ASSERT_EQ(writes().size(), 1u);
        api.fail(writes().front(), 409);
        EXPECT_TRUE(writes().empty());
        EXPECT_FALSE(service.error().empty());
        EXPECT_EQ(draft.document().tiles[0].terrain, spaces::Terrain::Wood);
    }

    TEST_F(CollaborativeSpacesTest, OverlappingChangesKeepDraftUntilExplicitReload) {
        paint(0);
        service.save(draft.document());
        api.fail(writes().front(), 409);
        auto remote = *service.document();
        remote.tiles[0].terrain = spaces::Terrain::Stone;
        snapshot(remote);
        ASSERT_TRUE(service.conflict());
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 3});
        service.save(draft.document());
        EXPECT_TRUE(writes().empty());
        EXPECT_EQ(draft.document().tiles[0].terrain, spaces::Terrain::Wood);
        EXPECT_TRUE(editor.can_undo());
        service.reload();
        snapshot(remote, 3);
        EXPECT_FALSE(service.conflict());
        EXPECT_EQ(draft.document().tiles[0].terrain, spaces::Terrain::Stone);
    }

    TEST_F(CollaborativeSpacesTest, IncomingPatchKeepsOnlyLocalEditsInUndoHistory) {
        paint(0);
        auto remote = *service.document();
        remote.tiles[1].terrain = spaces::Terrain::Stone;
        service.invalidate({.server_id = server,
                            .channel_id = channel,
                            .revision = 2,
                            .patch = handlers::SpaceLayoutPatch{
                                .base_revision = 1,
                                .revision = 2,
                                .catalog = "service-test",
                                .changes = spaces::encode_changes(spaces::difference(*service.document(), remote)),
                                .navigation = {}}});
        ASSERT_EQ(service.revision(), 2);
        EXPECT_EQ(draft.document().tiles[0].terrain, spaces::Terrain::Wood);
        EXPECT_EQ(draft.document().tiles[1].terrain, spaces::Terrain::Stone);
        ASSERT_TRUE(editor.undo(draft));
        EXPECT_EQ(draft.document().tiles[0].terrain, spaces::Terrain::Grass);
        EXPECT_EQ(draft.document().tiles[1].terrain, spaces::Terrain::Stone);
        EXPECT_TRUE(writes().empty());
    }

    class SpacesResourceListenerTest : public testing::Test {
    protected:
        test_support::FakeApi api;
        ServiceCache cache;
        int changes = 0;
        std::function<void()> onChanged, onFailed, onResources;
        std::unique_ptr<spaces::Service> service;
        void SetUp() override {
            service = std::make_unique<spaces::Service>(self,
                                                        handlers::RestApi{api},
                                                        spaces::Service::Listener{
                                                            .changed =
                                                                [this] {
                                                                    ++changes;
                                                                    if (onChanged)
                                                                        onChanged();
                                                                },
                                                            .layout = [](const auto&, auto) {},
                                                            .failed =
                                                                [this](const auto&) {
                                                                    if (onFailed)
                                                                        onFailed();
                                                                },
                                                            .resources =
                                                                [this](const auto&) {
                                                                    if (onResources)
                                                                        onResources();
                                                                },
                                                        },
                                                        cache);
        }
        void join() {
            service->open(server, channel);
            api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, manifest(layout()));
            api.answer(handlers::ServersChannelsSpaceEnter{server, channel}, occupancy(1, {2, 7}));
            ASSERT_EQ(service->phase(), spaces::Service::Phase::Ready);
        }
    };
    TEST_F(SpacesResourceListenerTest, RemovalNotificationCanDestroyTheServiceBeforeRecovery) {
        join();
        onChanged = [this] { service.reset(); };
        service->update({.server_id = server, .channel_id = channel, .occupancy_revision = 2, .occupants = {}});
        EXPECT_FALSE(service);
        EXPECT_TRUE(api.asked().empty());
    }
    TEST_F(SpacesResourceListenerTest, PresenceFailureCanDestroyTheService) {
        join();
        onFailed = [this] { service.reset(); };
        service->heartbeat();
        api.fail(api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>().at(0), 403);
        EXPECT_FALSE(service);
    }
    TEST_F(SpacesResourceListenerTest, FailedResourceListenerCanDestroyTheService) {
        service->open(server, channel);
        const auto before = changes;
        onFailed = [this] { service.reset(); };
        api.fail(handlers::ServersChannelsSpaceManifest{server, channel}, 500);
        EXPECT_FALSE(service);
        EXPECT_EQ(changes, before + 1);
    }
    TEST_F(SpacesResourceListenerTest, FailedResourceListenerCanStartANewLoadWithoutAnOldNotification) {
        service->open(server, channel);
        int afterNewLoad = -1;
        onFailed = [this, &afterNewLoad] {
            service->open(server, second);
            afterNewLoad = changes;
        };
        api.fail(handlers::ServersChannelsSpaceManifest{server, channel}, 500);
        ASSERT_GE(afterNewLoad, 0);
        EXPECT_EQ(changes, afterNewLoad);
        EXPECT_EQ(service->channel(), second);
        EXPECT_EQ(service->phase(), spaces::Service::Phase::Loading);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, second}), 1u);
        api.answer(handlers::ServersChannelsSpaceManifest{server, second}, manifest(layout(2)));
        api.answer(handlers::ServersChannelsSpaceEnter{server, second}, occupancy(1, {2, 7}));
        EXPECT_EQ(service->phase(), spaces::Service::Phase::Ready);
        EXPECT_EQ(service->revision(), 2);
    }
    TEST_F(SpacesResourceListenerTest, ChangedResourceListenerCanDestroyTheServiceAfterAcceptance) {
        join();
        service->refresh();
        api.answer(resume, occupancy(2, {2, 7}));
        onChanged = [this] {
            if (service->revision() == 2)
                service.reset();
        };
        api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, manifest(layout(2)));
        EXPECT_FALSE(service);
    }
    TEST_F(SpacesResourceListenerTest, ChangedResourceListenerCanRequestAnotherLoadAfterAcceptance) {
        join();
        service->refresh();
        api.answer(resume, occupancy(2, {2, 7}));
        bool requested = false;
        onChanged = [this, &requested] {
            if (service->revision() == 2 && !std::exchange(requested, true))
                service->reload();
        };
        api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, manifest(layout(2)));
        EXPECT_TRUE(requested);
        EXPECT_TRUE(service->resources_busy());
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 1u);
        api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, manifest(layout(3)));
        api.answer(resume, occupancy(3, {2, 7}));
        EXPECT_EQ(service->phase(), spaces::Service::Phase::Ready);
        EXPECT_EQ(service->revision(), 3);
    }
    TEST_F(SpacesResourceListenerTest, CatalogResourceListenerCanStartANewLoadWithoutAnOldNotification) {
        join();
        int afterNewLoad = -1;
        onResources = [this, &afterNewLoad] {
            service->refresh();
            afterNewLoad = changes;
        };
        service->download_catalog();
        api.answer(handlers::ServersChannelsSpaceCatalog{server, channel, "preview-version"}, full_catalog(layout()));
        ASSERT_GE(afterNewLoad, 0);
        EXPECT_EQ(changes, afterNewLoad);
        EXPECT_TRUE(service->resources_busy());
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 1u);
    }
    TEST(SpacesMonitorsWire, IrrelevantMonitorConfigurationIsNormalized) {
        const auto original = spaces::Scene::demonstration().document();
        auto wire = spaces::encode_document(original);
        for (auto& object : wire.objects) {
            object.monitor_width = 0;
            object.monitor_diagonal = true;
        }
        const auto decoded = spaces::decode_document(wire);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded->objects, original.objects);
    }
    TEST(SpacesDefaultWire, LegacyNormalizationAndGlobalSettingsRoundTrip) {
        auto wire = spaces::encode_document(spaces::Scene::demonstration().document());
        wire.rooms.clear();
        handlers::SpaceRoom legacy;
        legacy.id = 1;
        legacy.name = "Legacy room";
        legacy.voice = false;
        legacy.subrooms = legacy.building = 0;
        legacy.polygon = {{0, 0}, {2, 0}, {2, 2}, {0, 2}};
        legacy.color = 0x5865f2;
        wire.rooms.push_back(legacy);
        const auto decoded = spaces::decode_document(wire);
        ASSERT_TRUE(decoded);
        ASSERT_EQ(decoded->rooms.size(), 2u);
        EXPECT_TRUE(decoded->rooms.front().global);
        EXPECT_EQ(decoded->rooms.front().id, 2);
        auto configured = *decoded;
        configured.rooms.front().name = "Shared lounge";
        configured.rooms.front().voice = false;
        configured.rooms.front().voice_channel_id = 1202;
        const auto again = spaces::decode_document(spaces::encode_document(configured));
        ASSERT_TRUE(again);
        EXPECT_EQ(again->rooms, configured.rooms);
    }
    TEST(SpacesDefaultWire, MaximumOrdinaryRoomsAndGlobalRoomRoundTrip) {
        auto document = spaces::Scene::demonstration().document();
        document.width = document.height = 64;
        document.tiles.assign(64 * 64, spaces::Tile{spaces::Terrain::Grass, true, 0});
        const auto global = document.rooms.front();
        for (int i = 0; i < 256; ++i) {
            auto room = global;
            room.id = i + 2;
            room.name = "Room " + std::to_string(room.id);
            room.global = false;
            const int x = (i % 16) * 4, y = (i / 16) * 4;
            room.polygon = {{x, y}, {x + 4, y}, {x + 4, y + 4}, {x, y + 4}};
            document.rooms.push_back(std::move(room));
        }
        const auto wire = spaces::encode_document(document);
        const auto decoded = spaces::decode_document(wire);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded->rooms, document.rooms);
        auto tooMany = wire;
        auto extra = tooMany.rooms.back();
        extra.id = 258;
        tooMany.rooms.push_back(std::move(extra));
        EXPECT_FALSE(spaces::decode_document(tooMany));
        auto missingGlobal = tooMany;
        missingGlobal.rooms.erase(missingGlobal.rooms.begin());
        EXPECT_FALSE(spaces::decode_document(missingGlobal));
    }
    TEST_F(SpacesServiceTest, LegacySavePreservesDefaultSettingsAndExplicitScopeChangesFail) {
        service.open(server, channel);
        auto current = layout();
        auto currentDocument = spaces::decode_document(current.document).value();
        currentDocument.rooms.front().name = "Shared lounge";
        currentDocument.rooms.front().voice = false;
        current.document = spaces::encode_document(currentDocument);
        answer_manifest(channel, current);
        api.answer(handlers::ServersChannelsSpaceEnter{server, channel}, occupancy(1, {2, 7}));
        ASSERT_EQ(service.phase(), spaces::Service::Phase::Ready);
        auto invalid = *service.document();
        invalid.rooms.front().global = false;
        service.save(invalid);
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceCommands>().empty());
        auto legacy = *service.document();
        std::erase_if(legacy.rooms, [](const auto& room) { return room.global; });
        service.save(legacy);
        const auto pending = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(pending.size(), 1u);
        const auto submitted =
            spaces::apply_wire_changes(*service.document(), *pending.front().body.operations.front().changes);
        ASSERT_TRUE(submitted);
        EXPECT_EQ(submitted->rooms.front(), service.document()->rooms.front());
    }

    TEST(SpacesMonitorsWire, GeometryAndCrossFloorBindingsRoundTrip) {
        auto document = spaces::Scene::demonstration().document();
        document.objects.clear();
        auto scene = spaces::Scene::from_document(document);
        ASSERT_TRUE(scene);
        ASSERT_TRUE(scene->add_floor(1));
        const auto monitor = scene->place(spaces::Asset::Monitor, {0, 0, 1});
        const auto room = scene->add_room("Video", {{0, 0}, {4, 0}, {4, 4}, {0, 4}});
        ASSERT_TRUE(monitor);
        ASSERT_TRUE(room);
        ASSERT_TRUE(scene->set_monitor_properties(*monitor, 6, true));
        const auto connection = scene->add_video_connection(*room, spaces::VideoConnectionSource::UserBroadcast, 42);
        ASSERT_TRUE(connection);
        ASSERT_TRUE(scene->set_video_connection_monitor(*room, *connection, *monitor, true));
        const auto wire = spaces::encode_document(scene->document());
        const auto decoded = spaces::decode_document(wire);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded->objects, scene->document().objects);
        EXPECT_EQ(decoded->rooms, scene->document().rooms);
        auto unknown = wire;
        std::ranges::find(unknown.rooms, *room, &handlers::SpaceRoom::id)->connections->front().source =
            handlers::SpaceRoomConnectionSource::Unknown;
        EXPECT_FALSE(spaces::decode_document(unknown));
    }

    TEST(SpacesFloorsWire, FloorsAndPlacementsRoundTrip) {
        auto scene = spaces::Scene::demonstration();
        ASSERT_TRUE(scene.add_floor(1));
        ASSERT_TRUE(scene.place(spaces::Asset::Desk, {0, 0, 1}));
        ASSERT_TRUE(scene.add_room("Upper", {{0, 0}, {3, 0}, {3, 3}, {0, 3}}, 0x5865f2, 1));
        auto document = scene.document();
        document.spawn = {2, 7, 1};
        document.avatar = document.spawn;
        const auto decoded = spaces::decode_document(spaces::encode_document(document));
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded->spawn.floor, 1);
        EXPECT_EQ(decoded->floors.size(), 1u);
        EXPECT_EQ(decoded->rooms.back().floor, 1);
        EXPECT_EQ(std::get<spaces::GroundPlacement>(decoded->objects.back().placement).cell.floor, 1);
    }
    TEST(SpacesFloorsWire, IndependentBoundsAndPartialBoundsRejection) {
        auto scene = spaces::Scene::demonstration();
        ASSERT_TRUE(scene.add_floor(-1));
        ASSERT_TRUE(scene.resize_floor_bounds(-1, {{-5, 3}, 3, 2}));
        auto wire = spaces::encode_document(scene.document());
        auto decoded = spaces::decode_document(wire);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded->floors[0].bounds, scene.document().floors[0].bounds);
        wire.floors->front().height.reset();
        EXPECT_FALSE(spaces::decode_document(wire));
    }
    TEST(SpacesMaterialWire, NewMaterialsRoundTripAndUnknownIsRejected) {
        auto document = spaces::Scene::demonstration().document();
        for (int material = 0; material <= 5; ++material) {
            document.tiles[0].terrain = static_cast<spaces::Terrain>(material);
            auto decoded = spaces::decode_document(spaces::encode_document(document));
            ASSERT_TRUE(decoded);
            EXPECT_EQ(decoded->tiles[0].terrain, document.tiles[0].terrain);
        }
        auto wire = spaces::encode_document(document);
        wire.tiles[0].terrain = 6;
        EXPECT_FALSE(spaces::decode_document(wire));
    }
    TEST_F(SpacesServiceTest, EnterOnlyAfterValidAuthoritativeLayout) {
        service.open(server, channel);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, channel}), 0u);
        answer_manifest();
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, channel}), 1u);
        EXPECT_EQ(layouts, 1);
        api.answer(handlers::ServersChannelsSpaceEnter{server, channel}, occupancy(1, {1, 8}));
        ASSERT_TRUE(service.document());
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{1, 8}));
        EXPECT_EQ(service.occupants().size(), 1u);
    }
    TEST_F(SpacesServiceTest, SwitchingDuringEnterLeavesBeforeEnteringNextSpace) {
        service.open(server, channel);
        answer_manifest();
        service.open(server, second);
        answer_manifest(second);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, second}), 0u);
        api.answer(handlers::ServersChannelsSpaceEnter{server, channel}, occupancy(1, {2, 7}));
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}), 1u);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, second}), 0u);
        api.answer(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}, occupancy(2, {2, 7}));
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, second}), 1u);
    }
    TEST_F(SpacesServiceTest, LeavingWhileEnterPendingReleasesLateOccupancy) {
        service.open(server, channel);
        answer_manifest();
        service.leave();
        api.answer(handlers::ServersChannelsSpaceEnter{server, channel}, occupancy(1, {2, 7}));
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}), 1u);
        EXPECT_FALSE(service.document());
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Closed);
    }
    TEST_F(SpacesServiceTest, OccupancyGatewayRevisionWinsOverSlowMovementReply) {
        join();
        service.set_movement_mode(spaces::MovementMode::Teleport);
        service.move({1, 1});
        service.update({.server_id = server,
                        .channel_id = channel,
                        .occupancy_revision = 3,
                        .occupants = occupancy(3, {3, 1}).occupants});
        api.answer(handlers::ServersChannelsSpaceMove{server, channel, {.cell = {1, 1}}}, occupancy(2, {1, 1}));
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{3, 1}));
    }
    TEST_F(SpacesServiceTest, MovementCoalescesWhileRequestIsPending) {
        join();
        service.set_movement_mode(spaces::MovementMode::Teleport);
        service.move({1, 1});
        service.move({2, 1});
        service.move({3, 1});
        EXPECT_EQ(api.asked<handlers::ServersChannelsSpaceMove>().size(), 1u);
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{2, 7}));
        api.answer(handlers::ServersChannelsSpaceMove{server, channel, {.cell = {1, 1}}}, occupancy(2, {1, 1}));
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceMove{server, channel, {.cell = {3, 1}}}), 1u);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceMove{server, channel, {.cell = {2, 1}}}), 0u);
    }
    TEST_F(SpacesServiceTest, DirectMovementDefaultsToJump) {
        join();
        service.move({1, 1});
        const auto requests = api.asked<handlers::ServersChannelsSpaceMove>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests[0].body.movement, handlers::SpaceMoveKind::Jump);
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{2, 7}));
        api.answer(requests[0], occupancy(2, {1, 1}));
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{1, 1}));
    }
    TEST_F(SpacesServiceTest, SaveUsesCurrentRevisionAndConflictPreservesAuthority) {
        join();
        auto edited = *service.document();
        edited.tiles[0].terrain = spaces::Terrain::Wood;
        service.save(edited);
        auto asked = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(asked.size(), 1u);
        EXPECT_EQ(asked[0].body.revision, 1);
        api.fail(asked[0], 409);
        EXPECT_EQ(failures, 1);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Grass);
    }
    TEST_F(SpacesServiceTest, LayoutInvalidationRefetchesAndOldServerRepliesAreIgnored) {
        join();
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 2});
        service.open(server, second);
        answer_manifest(channel, layout(2));
        EXPECT_FALSE(service.document());
        answer_manifest(second, layout(3));
        EXPECT_EQ(service.revision(), 3);
    }
    TEST_F(SpacesServiceTest, EndFencesPendingLayoutAndDoesNotReenter) {
        service.open(server, channel);
        service.end();
        answer_manifest();
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ended);
        EXPECT_FALSE(service.document());
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, channel}), 0u);
    }
    TEST_F(SpacesServiceTest, SavedLayoutNeverPersistsVisitorPosition) {
        auto document = spaces::Scene::demonstration().document();
        document.avatar = {1, 8};
        const auto wire = spaces::encode_document(document);
        ASSERT_EQ(wire.avatar.size(), 2u);
        EXPECT_EQ(wire.avatar[0], document.spawn.x);
        EXPECT_EQ(wire.avatar[1], document.spawn.y);
        auto restored = spaces::decode_document(wire);
        ASSERT_TRUE(restored);
        EXPECT_EQ(restored->avatar, document.spawn);
        EXPECT_EQ(restored->objects.size(), document.objects.size());
        auto malformed = wire;
        malformed.objects.front().cell = std::vector<std::int64_t>{std::numeric_limits<std::int64_t>::max(), 0};
        EXPECT_FALSE(spaces::decode_document(malformed));
    }
    TEST_F(SpacesServiceTest, ObjectPropertiesRoundTripAndLegacyDefaultsRemainSolid) {
        auto scene = spaces::Scene::demonstration();
        const auto plant = scene.place(spaces::Asset::Planter, {0, 0});
        ASSERT_TRUE(plant);
        ASSERT_TRUE(scene.set_properties(*plant, false, true));
        auto wire = spaces::encode_document(scene.document());
        auto decoded = spaces::decode_document(wire);
        ASSERT_TRUE(decoded);
        auto restored = spaces::Scene::from_document(*decoded);
        ASSERT_TRUE(restored);
        EXPECT_FALSE(restored->object(*plant)->blocks_avatars);
        EXPECT_TRUE(restored->object(*plant)->mirrored);
        for (auto& object : wire.objects) {
            object.blocks_avatars.reset();
            object.mirrored.reset();
        }
        decoded = spaces::decode_document(wire);
        ASSERT_TRUE(decoded);
        for (const auto& object : decoded->objects) {
            EXPECT_TRUE(object.blocks_avatars);
            EXPECT_FALSE(object.mirrored);
        }
    }
    TEST_F(SpacesServiceTest, LostHeartbeatRetriesWithoutDroppingPresenceOrReentering) {
        join();
        service.heartbeat();
        api.fail(beat);
        ASSERT_TRUE(retry);
        EXPECT_EQ(delay, std::chrono::seconds(1));
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_TRUE(service.self_room_id());
        service.heartbeat();
        service.set_voice(handlers::VoiceMode::Muted);
        EXPECT_TRUE(api.asked().empty());
        std::exchange(retry, {})();
        auto muted = beat;
        muted.body.voice = handlers::VoiceMode::Muted;
        api.fail(muted, 503, 4);
        ASSERT_TRUE(retry);
        EXPECT_EQ(delay, std::chrono::seconds(4));
        std::exchange(retry, {})();
        api.done(muted);
        EXPECT_TRUE(api.asked().empty());
        EXPECT_EQ(failures, 0);
        service.heartbeat();
        api.fail(muted, 429);
        EXPECT_EQ(delay, std::chrono::seconds(1));
    }

    TEST_F(SpacesServiceTest, UnauthorizedHeartbeatRetriesOnlyWhileAccountRefreshIsDeferred) {
        join();
        service.heartbeat();
        refresh_deferred = true;
        api.fail(beat, 401);
        ASSERT_TRUE(retry);
        refresh_deferred = false;
        std::exchange(retry, {})();
        api.done(beat);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        service.heartbeat();
        api.fail(beat, 401);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Failed);
        EXPECT_FALSE(retry);
    }

    TEST_F(SpacesServiceTest, ExpiredHeartbeatReentersWithoutResettingTheScene) {
        join();
        service.heartbeat();
        api.fail(beat, 404);
        api.fail(resume, 502);
        ASSERT_TRUE(retry);
        std::exchange(retry, {})();
        api.answer(resume, occupancy(3, {1, 8}));
        EXPECT_EQ(restored, 1);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{1, 8}));
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(failures, 0);
        service.heartbeat();
        api.done(beat);
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(SpacesServiceTest, NewerGatewayExpiryOutranksOldRefreshResponse) {
        join();
        service.refresh();
        service.update({.server_id = server, .channel_id = channel, .occupancy_revision = 3, .occupants = {}});
        api.answer(resume, occupancy(2, {2, 7}));
        ASSERT_TRUE(retry);
        EXPECT_FALSE(service.self_room_id());
        std::exchange(retry, {})();
        api.answer(resume, occupancy(4, {1, 8}));
        EXPECT_EQ(restored, 1);
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{1, 8}));
        EXPECT_EQ(failures, 0);
    }

    TEST_F(SpacesServiceTest, LateMoveRecoveryCannotRestoreThePreviousSpace) {
        join();
        service.move({1, 1});
        api.fail(api.asked<handlers::ServersChannelsSpaceMove>().at(0), 404);
        service.open(server, second);
        api.answer(resume, occupancy(2, {1, 8}));
        EXPECT_EQ(restored, 0);
        EXPECT_EQ(service.channel(), second);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}), 1u);
    }

    TEST_F(SpacesServiceTest, AutomaticRefreshDoesNotRetryAFailedInitialVisit) {
        service.open(server, channel);
        answer_manifest();
        api.fail(handlers::ServersChannelsSpaceEnter{server, channel}, 403);
        service.refresh();
        EXPECT_TRUE(api.asked().empty());
        service.reload();
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 1u);
    }

    TEST_F(SpacesServiceTest, AnotherSessionOwningTheAvatarCannotBeDisplacedByRecovery) {
        join();
        service.heartbeat();
        api.fail(beat, 404);
        api.fail(resume, 404);
        service.refresh();
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Failed);
        EXPECT_TRUE(api.asked().empty());
        EXPECT_FALSE(retry);
    }

    TEST_F(SpacesServiceTest, LeavingWhileOfflineCancelsRecoveryEvenAfterReopening) {
        join();
        service.heartbeat();
        api.fail(beat);
        ASSERT_TRUE(retry);
        service.leave();
        api.answer(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}, occupancy(2, {2, 7}));
        join();
        std::exchange(retry, {})();
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(SpacesServiceTest, DeniedHeartbeatCanBeRetriedByExplicitReopen) {
        join();
        service.heartbeat();
        api.fail(handlers::ServersChannelsSpaceOccupancyHeartbeat{server,
                                                                  channel,
                                                                  handlers::SpaceHeartbeatRequest{
                                                                      .voice = handlers::VoiceMode::Active}},
                 403);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Failed);
        EXPECT_FALSE(retry);
        service.open(server, channel);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}), 1u);
        answer_manifest();
        api.answer(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}, occupancy(2, {2, 7}));
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, channel}), 1u);
        api.answer(handlers::ServersChannelsSpaceEnter{server, channel}, occupancy(3, {2, 7}));
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
    }
    TEST_F(SpacesServiceTest, GatewayExpiryReentersDuringSaveAndOnlyEntryRestoresPresence) {
        join();
        service.save(*service.document());
        const auto requests = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(requests.size(), 1u);
        service.update({.server_id = server, .channel_id = channel, .occupancy_revision = 2, .occupants = {}});
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Saving);
        EXPECT_EQ(api.count(resume), 1u);
        answer_save(api, requests[0], 2);
        EXPECT_FALSE(service.self_room_id());
        api.answer(resume, occupancy(3, {1, 8}));
        EXPECT_EQ(restored, 1);
        EXPECT_TRUE(service.self_room_id());
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_EQ(service.revision(), 2);
        EXPECT_EQ(failures, 0);
    }
    TEST_F(SpacesServiceTest, RefreshRepairsMissedGatewayOccupancyWithoutMovingAvatarToSpawn) {
        join();
        service.refresh();
        EXPECT_EQ(api.count(resume), 1u);
        api.answer(resume, occupancy(5, {1, 8}));
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{1, 8}));
        answer_manifest();
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{1, 8}));
    }
    TEST_F(SpacesServiceTest, VoiceChangesUseLeaseHeartbeatAndGatewaySnapshot) {
        join();
        service.set_voice(handlers::VoiceMode::Deafened);
        const handlers::ServersChannelsSpaceOccupancyHeartbeat heartbeat{
            .server_id = server,
            .channel_id = channel,
            .body = handlers::SpaceHeartbeatRequest{.voice = handlers::VoiceMode::Deafened}};
        EXPECT_EQ(api.count(heartbeat), 1u);
        api.done(heartbeat);
        service.update(
            {.server_id = server,
             .channel_id = channel,
             .occupancy_revision = 2,
             .occupants = {{.user_id = self, .cell = {2, 7}, .room_id = 0, .voice = handlers::VoiceMode::Deafened}}});
        ASSERT_EQ(service.occupants().size(), 1u);
        EXPECT_EQ(service.occupants()[0].voice, handlers::VoiceMode::Deafened);
    }
    TEST_F(SpacesServiceTest, UnchangedRefreshKeepsTheLayoutAndRecoverableSaveError) {
        join();
        auto edited = *service.document();
        edited.tiles[0].terrain = spaces::Terrain::Wood;
        service.save(edited);
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        api.fail(writes[0], 409);
        const auto error = service.error();
        ASSERT_FALSE(error.empty());

        service.refresh();
        answer_manifest();
        api.answer(resume, occupancy(2, {1, 8}));
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.error(), error);
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{1, 8}));

        service.reload();
        answer_manifest();
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Reloaded);
        EXPECT_TRUE(service.error().empty());
    }
    TEST_F(SpacesServiceTest, FailedExplicitReloadDoesNotReplaceTheLayoutOrForceABackgroundRefresh) {
        join();
        service.reload();
        api.fail(handlers::ServersChannelsSpaceManifest{server, channel}, 503);
        ASSERT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_EQ(layouts, 1);
        const auto error = service.error();
        ASSERT_FALSE(error.empty());
        api.answer(resume, occupancy(2, {2, 7}));

        service.refresh();
        answer_manifest();
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.error(), error);
        api.answer(resume, occupancy(3, {2, 7}));

        service.reload();
        answer_manifest();
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Reloaded);
        EXPECT_TRUE(service.error().empty());
    }
    TEST_F(SpacesServiceTest, ANewerBackgroundLayoutStillPublishesARefresh) {
        join();
        service.refresh();
        auto updated = layout(2);
        updated.document.tiles[0].terrain = static_cast<int>(spaces::Terrain::Wood);
        answer_manifest(channel, updated);
        ASSERT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Refreshed);
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Wood);
    }
    TEST_F(SpacesServiceTest, SavingRenewsPresenceBeforeQueuedMoves) {
        join();
        service.set_movement_mode(spaces::MovementMode::Teleport);
        service.move({1, 1});
        service.move({2, 1});
        service.save(*service.document());
        service.heartbeat();
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>().empty());
        api.answer(handlers::ServersChannelsSpaceMove{server, channel, {.cell = {1, 1}}}, occupancy(2, {1, 1}));
        const auto heartbeats = api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>();
        ASSERT_EQ(heartbeats.size(), 1u);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceMove{server, channel, {.cell = {2, 1}}}), 0u);
        api.done(heartbeats[0]);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Saving);

        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        answer_save(api, writes[0], 2);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceMove{server, channel, {.cell = {2, 1}}}), 1u);
    }
    TEST_F(SpacesServiceTest, HeartbeatsRunWhileTheSaveReplyIsPending) {
        join();
        service.save(*service.document());
        service.heartbeat();
        const auto first = api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>();
        ASSERT_EQ(first.size(), 1u);
        api.done(first[0]);
        service.set_voice(handlers::VoiceMode::Muted);
        const auto second_heartbeat = api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>();
        ASSERT_EQ(second_heartbeat.size(), 1u);
        EXPECT_EQ(second_heartbeat[0].body.voice, handlers::VoiceMode::Muted);
        api.done(second_heartbeat[0]);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Saving);
        EXPECT_EQ(api.asked<handlers::ServersChannelsSpaceCommands>().size(), 1u);
    }
    TEST_F(SpacesServiceTest, FailedHeartbeatDuringSaveCannotBeRevivedByTheWriteReply) {
        join();
        service.save(*service.document());
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        service.heartbeat();
        const auto heartbeats = api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>();
        ASSERT_EQ(heartbeats.size(), 1u);
        api.fail(heartbeats[0], 403);
        ASSERT_EQ(service.phase(), spaces::Service::Phase::Failed);
        const auto error = service.error();
        answer_save(api, writes[0], 2);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Failed);
        EXPECT_EQ(service.error(), error);
        EXPECT_EQ(layouts, 1);
    }
    TEST_F(SpacesServiceTest, LateLayoutCannotReviveExpiredPresence) {
        join();
        service.refresh();
        api.answer(resume, occupancy(2, {2, 7}));
        service.update({.server_id = server, .channel_id = channel, .occupancy_revision = 3, .occupants = {}});
        api.fail(resume, 404);
        ASSERT_EQ(service.phase(), spaces::Service::Phase::Failed);
        const auto error = service.error();
        answer_manifest(channel, layout(2));
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Failed);
        EXPECT_TRUE(service.occupants().empty());
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.error(), error);
        EXPECT_EQ(layouts, 1);
    }
    TEST_F(SpacesServiceTest, FirstGatewayRevisionReusesPendingManifest) {
        service.open(server, channel);
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 1});
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 1u);
        answer_manifest();
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 0u);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, channel}), 1u);
    }
    TEST_F(SpacesServiceTest, NewerGatewayRevisionDuringOpenRefetchesBeforeEntry) {
        service.open(server, channel);
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 3});
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 2});
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 1u);
        answer_manifest();
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, channel}), 0u);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 1u);
        answer_manifest(channel, layout(3));
        EXPECT_EQ(service.revision(), 3);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceEnter{server, channel}), 1u);
    }
    TEST_F(SpacesServiceTest, SaveInvalidationDoesNotRefetchAnAcknowledgedRevision) {
        join();
        auto edited = *service.document();
        edited.tiles[0].terrain = spaces::Terrain::Wood;
        service.save(edited);
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 2});
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 0u);
        const test_support::SpaceLayout saved{.revision = 2, .document = spaces::encode_document(edited)};
        answer_save(api, writes[0], saved.revision);
        ASSERT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Saved);
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Wood);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 0u);
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Saved);
    }
    TEST_F(SpacesServiceTest, InvalidationAfterTheWriteDoesNotReplaceTheSavedLayout) {
        join();
        service.save(*service.document());
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        answer_save(api, writes[0], 2);
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 2});
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Saved);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 0u);
    }
    TEST_F(SpacesServiceTest, ALayoutReadStartedBeforeSavingWaitsForTheWriteReply) {
        join();
        service.refresh();
        api.answer(resume, occupancy(2, {2, 7}));
        service.save(*service.document());
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Saving);
        answer_save(api, writes[0], 2);
        ASSERT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Saved);
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 2);
    }
    TEST_F(SpacesServiceTest, DeferredRefreshAfterFailedSavePreservesItsErrorAndLayout) {
        join();
        service.save(*service.document());
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        service.refresh();
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 0u);
        api.fail(writes[0], 422);
        const auto error = service.error();
        ASSERT_FALSE(error.empty());
        answer_manifest();
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.error(), error);
    }
    TEST_F(SpacesServiceTest, ConflictRefreshPreservesTheCanonicalBaseAndPresenceUntilExplicitReload) {
        join();
        const auto catalog = service.document()->catalog;
        auto edited = *service.document();
        edited.tiles[0].terrain = spaces::Terrain::Wood;
        service.save(edited);
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 2});
        api.fail(writes.front(), 409);
        const auto error = service.error();
        ASSERT_NE(error.find("draft is kept"), std::string::npos);
        auto remote = manifest(layout(2));
        remote.catalog = "newer-catalog";
        remote.document.tiles[1].terrain = static_cast<int>(spaces::Terrain::Stone);
        api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, remote);
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.document()->catalog, catalog);
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Grass);
        EXPECT_EQ(service.error(), error);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        service.set_voice(handlers::VoiceMode::Muted);
        const auto heartbeats = api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>();
        ASSERT_EQ(heartbeats.size(), 1u);
        EXPECT_EQ(heartbeats.front().body.voice, handlers::VoiceMode::Muted);
        api.done(heartbeats.front());
        service.update({.server_id = server,
                        .channel_id = channel,
                        .occupancy_revision = 2,
                        .occupants = occupancy(2, {3, 7}).occupants});
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{3, 7}));
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_EQ(service.error(), error);
        service.download_catalog();
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceCatalog>().empty());
        service.reload();
        api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, remote);
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Reloaded);
        EXPECT_EQ(service.revision(), 2);
        EXPECT_EQ(service.document()->catalog->version, "newer-catalog");
        EXPECT_TRUE(service.error().empty());
    }
    TEST_F(SpacesServiceTest, ConflictedDraftCannotBeReplacedByALaterLayoutPatch) {
        join();
        service.save(*service.document());
        api.fail(api.asked<handlers::ServersChannelsSpaceCommands>().front(), 409);
        const auto error = service.error();
        auto updated = *service.document();
        updated.tiles[0].terrain = spaces::Terrain::Wood;
        const handlers::SpaceLayoutPatch patch{
            .base_revision = 1,
            .revision = 2,
            .catalog = updated.catalog->version,
            .changes = spaces::encode_changes(spaces::difference(*service.document(), updated)),
            .navigation = {}};
        handlers::SpaceUpdatedFrame frame;
        frame.server_id = server;
        frame.channel_id = channel;
        frame.revision = 2;
        frame.patch = patch;
        service.invalidate(frame);
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Grass);
        EXPECT_EQ(service.error(), error);
    }
    TEST_F(SpacesServiceTest, FailedSaveFencesAnInFlightCatalogAndItsReplacementManifest) {
        join();
        const auto catalog = service.document()->catalog;
        service.download_catalog();
        service.save(*service.document());
        api.fail(api.asked<handlers::ServersChannelsSpaceCommands>().front(), 422);
        const auto error = service.error();
        auto remote = manifest(layout(2));
        remote.catalog = "newer-catalog";
        auto remoteCatalog = full_catalog(layout(2));
        remoteCatalog.catalog = "newer-catalog";
        api.answer(handlers::ServersChannelsSpaceCatalog{server, channel, "preview-version"}, remoteCatalog);
        api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, remote);
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.document()->catalog, catalog);
        EXPECT_EQ(service.error(), error);
    }
    TEST_F(SpacesServiceTest, ReloadStartedBeforeAFailedSaveDoesNotDiscardThatSaveDraft) {
        join();
        service.reload();
        api.answer(resume, occupancy(2, {2, 7}));
        service.save(*service.document());
        api.fail(api.asked<handlers::ServersChannelsSpaceCommands>().front(), 409);
        const auto error = service.error();
        ASSERT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 2u);
        answer_manifest(channel, layout(2));
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.error(), error);
        service.reload();
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Reloaded);
        EXPECT_EQ(service.revision(), 2);
    }
    TEST_F(SpacesServiceTest, FailedExplicitReloadKeepsTheFailedSaveBaseProtected) {
        join();
        const auto catalog = service.document()->catalog;
        service.save(*service.document());
        api.fail(api.asked<handlers::ServersChannelsSpaceCommands>().front(), 409);
        service.reload();
        api.fail(handlers::ServersChannelsSpaceManifest{server, channel}, 503);
        const auto error = service.error();
        ASSERT_FALSE(error.empty());
        service.refresh();
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.document()->catalog, catalog);
        EXPECT_EQ(service.error(), error);
        service.reload();
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(service.revision(), 2);
        EXPECT_TRUE(service.error().empty());
    }
    TEST_F(SpacesServiceTest, SuccessfulRetryReleasesTheFailedSaveBase) {
        join();
        auto edited = *service.document();
        edited.tiles[0].terrain = spaces::Terrain::Wood;
        service.save(edited);
        api.fail(api.asked<handlers::ServersChannelsSpaceCommands>().front(), 422);
        service.save(edited);
        answer_save(api, api.asked<handlers::ServersChannelsSpaceCommands>().front(), 2);
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Saved);
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Wood);
        EXPECT_TRUE(service.error().empty());
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 3});
        answer_manifest(channel, layout(3));
        EXPECT_EQ(layouts, 3);
        EXPECT_EQ(service.revision(), 3);
    }
    TEST_F(SpacesServiceTest, SuccessfulNoOpRetryReleasesTheFailedSaveBase) {
        join();
        service.save(*service.document());
        api.fail(api.asked<handlers::ServersChannelsSpaceCommands>().front(), 422);
        service.save(*service.document());
        answer_save(api, api.asked<handlers::ServersChannelsSpaceCommands>().front(), 1);
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Saved);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_TRUE(service.error().empty());
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 2});
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 3);
        EXPECT_EQ(service.revision(), 2);
    }
    TEST_F(SpacesServiceTest, InvalidSaveAcknowledgmentAlsoProtectsTheDraftBase) {
        join();
        service.save(*service.document());
        const auto write = api.asked<handlers::ServersChannelsSpaceCommands>().front();
        api.answer(write,
                   handlers::SpaceLayoutPatch{.base_revision = 1,
                                              .revision = 2,
                                              .catalog = "wrong-catalog",
                                              .changes = {},
                                              .navigation = {}});
        const auto error = service.error();
        ASSERT_FALSE(error.empty());
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 2});
        answer_manifest(channel, layout(2));
        EXPECT_EQ(layouts, 1);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.error(), error);
    }
    TEST_F(SpacesServiceTest, CatalogReplyDuringSaveWaitsForTheWriteAndRefreshesTheSavedRevision) {
        join();
        const auto originalCatalog = service.document()->catalog;
        service.download_catalog();
        auto edited = *service.document();
        edited.tiles[0].terrain = spaces::Terrain::Wood;
        service.save(edited);
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        auto downloaded = full_catalog(layout());
        downloaded.catalog = "service-test-new";
        api.answer(handlers::ServersChannelsSpaceCatalog{server, channel, "preview-version"}, downloaded);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Saving);
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(service.document()->catalog, originalCatalog);
        EXPECT_EQ(layouts, 1);
        answer_save(api, writes.front(), 2);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 1u);
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Wood);
        downloaded.revision = 2;
        downloaded.document = spaces::encode_document(edited);
        api.answer(handlers::ServersChannelsSpaceManifest{server, channel}, downloaded);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_EQ(service.revision(), 2);
        EXPECT_EQ(service.document()->catalog->version, "service-test-new");
        EXPECT_EQ(service.document()->tiles[0].terrain, spaces::Terrain::Wood);
        EXPECT_EQ(layouts, 2);
    }
    TEST_F(SpacesServiceTest, CatalogRefreshAdoptsItsNavigationMasksWithoutALayoutRevisionChange) {
        join();
        service.download_catalog();
        auto downloaded = full_catalog(layout());
        downloaded.catalog = "service-test-new";
        const auto& document = downloaded.document;
        const int count = static_cast<int>(document.width * document.height);
        std::vector<unsigned char> bytes((count + 7) / 8, 0xff);
        const int blocked = static_cast<int>((8 - document.origin[1]) * document.width + 2 - document.origin[0]);
        bytes[blocked / 8] &= static_cast<unsigned char>(~(1u << (blocked % 8)));
        std::vector<unsigned char> connections(count);
        const auto free = [&](int index) { return (bytes[index / 8] & (1u << (index % 8))) != 0; };
        constexpr std::array<std::array<int, 3>, 4> directions{{{0, -1, 0}, {1, 0, 1}, {0, 1, 2}, {-1, 0, 3}}};
        for (int y = 0; y < document.height; ++y) {
            for (int x = 0; x < document.width; ++x) {
                const int index = y * document.width + x;
                if (!free(index))
                    continue;
                for (const auto& direction : directions) {
                    const int nextX = x + direction[0], nextY = y + direction[1];
                    if (nextX < 0 || nextY < 0 || nextX >= document.width || nextY >= document.height)
                        continue;
                    if (free(nextY * document.width + nextX))
                        connections[index] |= static_cast<unsigned char>(1u << direction[2]);
                }
            }
        }
        constexpr char digits[] = "0123456789abcdef";
        std::string mask;
        for (const auto byte : bytes) {
            mask += digits[byte >> 4];
            mask += digits[byte & 15];
        }
        std::string connectionMask;
        for (const auto byte : connections) {
            connectionMask += digits[byte >> 4];
            connectionMask += digits[byte & 15];
        }
        downloaded.navigation = std::vector<handlers::SpaceNavigationFloor>{{.level = 0,
                                                                             .origin = document.origin,
                                                                             .width = document.width,
                                                                             .height = document.height,
                                                                             .free = mask,
                                                                             .connections = connectionMask}};
        api.answer(handlers::ServersChannelsSpaceCatalog{server, channel, "preview-version"}, downloaded);
        ASSERT_EQ(service.document()->catalog->version, "service-test-new");
        EXPECT_EQ(service.revision(), 1);
        EXPECT_EQ(layouts, 1);
        service.set_movement_mode(spaces::MovementMode::Pathfinding);
        service.move({2, 9});
        const auto moves = api.asked<handlers::ServersChannelsSpaceMove>();
        ASSERT_EQ(moves.size(), 1u);
        EXPECT_NE(moves.front().body.cell, (std::vector<std::int64_t>{2, 8}));
        EXPECT_EQ(moves.front().body.movement, handlers::SpaceMoveKind::Walk);
    }
    TEST_F(SpacesServiceTest, LeavingFencesDeferredRefreshAndSaveReplies) {
        join();
        service.save(*service.document());
        const auto writes = api.asked<handlers::ServersChannelsSpaceCommands>();
        ASSERT_EQ(writes.size(), 1u);
        service.refresh();
        service.open(server, second);
        answer_save(api, writes[0], 2);
        EXPECT_FALSE(service.document());
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 0u);
        api.answer(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}, occupancy(2, {2, 7}));
        answer_manifest(second, layout(3));
        api.answer(handlers::ServersChannelsSpaceEnter{server, second}, occupancy(1, {2, 7}));
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_EQ(service.channel(), second);
        EXPECT_EQ(service.revision(), 3);
        EXPECT_EQ(layouts, 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Refreshed);
    }
} // namespace
namespace {
    TEST(SpaceRosters, BootstrapBeforeJoiningRevisionOrderAndEmptyReplacement) {
        driscord::spaces::Rosters cache;
        handlers::SpaceRoster roster{
            .channel_id = channel,
            .layout_revision = 2,
            .occupancy_revision = 4,
            .rooms = {{.room_id = 1, .floor = 0, .name = "Hall", .count = 4, .preview_user_ids = {{1}, {2}, {3}}}},
            .other_count = 2};
        EXPECT_TRUE(cache.apply({.server_id = server, .spaces = {roster}}));
        ASSERT_EQ(cache.entries().size(), 1u);
        EXPECT_EQ(cache.entries().begin()->second.rooms[0].count, 4);
        auto old = roster;
        old.layout_revision = 1;
        old.occupancy_revision = 5;
        EXPECT_FALSE(cache.apply({.server_id = server, .spaces = {old}}));
        old = roster;
        old.layout_revision = 3;
        old.occupancy_revision = 3;
        EXPECT_FALSE(cache.apply({.server_id = server, .spaces = {old}}));
        roster.occupancy_revision = 5;
        roster.rooms.clear();
        roster.other_count = 0;
        EXPECT_TRUE(cache.apply({.server_id = server, .spaces = {roster}}));
        EXPECT_TRUE(cache.entries().begin()->second.rooms.empty());
        cache.prune(server, {});
        EXPECT_TRUE(cache.entries().empty());
        EXPECT_TRUE(cache.apply({.server_id = server,
                                 .spaces = {{.channel_id = channel,
                                             .layout_revision = 0,
                                             .occupancy_revision = 0,
                                             .rooms = {},
                                             .other_count = 0}}}));
        cache.clear();
        EXPECT_TRUE(cache.entries().empty());
    }
    TEST(SpaceRosters, RejectsDuplicatePreviewsAndExcessOccupancy) {
        driscord::spaces::Rosters cache;
        handlers::SpaceRoster roster{
            .channel_id = channel,
            .layout_revision = 1,
            .occupancy_revision = 1,
            .rooms = {{.room_id = 1, .floor = 0, .name = "Hall", .count = 4, .preview_user_ids = {{1}, {1}}}},
            .other_count = 0};
        EXPECT_FALSE(cache.apply({.server_id = server, .spaces = {roster}}));
        roster.rooms[0].preview_user_ids = {{1}};
        roster.other_count = 128;
        EXPECT_FALSE(cache.apply({.server_id = server, .spaces = {roster}}));
    }
    TEST_F(SpacesServiceTest, RoomOverrideEntersAlreadyJoinedSpaceWithoutLeaving) {
        join();
        service.open(server, channel, handlers::SpaceRoomTarget{.room_id = 7, .floor = 1});
        const auto entries = api.asked<handlers::ServersChannelsSpaceEnter>();
        ASSERT_EQ(entries.size(), 1u);
        ASSERT_TRUE(entries.back().body.target);
        EXPECT_EQ(entries.back().body.target->room_id, 7);
        EXPECT_EQ(entries.back().body.target->floor, 1);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}), 0u);
        api.answer(entries.back(), occupancy(2, {3, 3}));
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
    }
} // namespace
namespace {
    TEST_F(SpacesServiceTest, FailedRoomOverrideKeepsLeaseAndLaterSuccessClearsError) {
        join();
        service.open(server, channel, handlers::SpaceRoomTarget{.room_id = 7, .floor = 0});
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        auto entries = api.asked<handlers::ServersChannelsSpaceEnter>();
        api.fail(entries.back(), 409);
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_FALSE(service.error().empty());
        service.heartbeat();
        api.done(api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>().front());
        service.open(server, channel, handlers::SpaceRoomTarget{.room_id = 8, .floor = 0});
        entries = api.asked<handlers::ServersChannelsSpaceEnter>();
        api.answer(entries.back(), occupancy(3, {4, 4}));
        EXPECT_TRUE(service.error().empty());
        service.leave();
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceOccupancyDelete{server, channel}), 1u);
    }
    TEST_F(SpacesServiceTest, RoomOverrideWaitsForSaveButAllowsHeartbeats) {
        join();
        service.save(*service.document());
        service.open(server, channel, handlers::SpaceRoomTarget{.room_id = 7, .floor = 0});
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Saving);
        EXPECT_EQ(api.asked<handlers::ServersChannelsSpaceEnter>().size(), 0u);
        service.heartbeat();
        EXPECT_EQ(api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>().size(), 1u);
        api.done(api.asked<handlers::ServersChannelsSpaceOccupancyHeartbeat>().front());
        auto saves = api.asked<handlers::ServersChannelsSpaceCommands>();
        answer_save(api, saves.back(), 2);
        EXPECT_EQ(service.revision(), 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Saved);
        EXPECT_EQ(api.asked<handlers::ServersChannelsSpaceEnter>().size(), 1u);
    }
} // namespace
namespace {
    TEST_F(SpacesServiceTest, NewestRoomTargetRunsAfterInitialTargetFails) {
        service.open(server, channel, handlers::SpaceRoomTarget{.room_id = 1, .floor = 0});
        answer_manifest();
        auto entries = api.asked<handlers::ServersChannelsSpaceEnter>();
        ASSERT_EQ(entries.size(), 1u);
        service.open(server, channel, handlers::SpaceRoomTarget{.room_id = 2, .floor = 0});
        api.fail(entries.front(), 409);
        entries = api.asked<handlers::ServersChannelsSpaceEnter>();
        ASSERT_EQ(entries.size(), 1u);
        EXPECT_EQ(entries.back().body.target->room_id, 2);
        api.answer(entries.back(), occupancy(1, {4, 4}));
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Ready);
        EXPECT_TRUE(service.error().empty());
    }
    TEST_F(SpacesServiceTest, SaveDuringRoomOverrideRetainsItsAcknowledgement) {
        join();
        service.open(server, channel, handlers::SpaceRoomTarget{.room_id = 1, .floor = 0});
        service.save(*service.document());
        auto entries = api.asked<handlers::ServersChannelsSpaceEnter>();
        api.answer(entries.back(), occupancy(2, {4, 4}));
        EXPECT_EQ(service.phase(), spaces::Service::Phase::Saving);
        auto saves = api.asked<handlers::ServersChannelsSpaceCommands>();
        answer_save(api, saves.back(), 2);
        EXPECT_EQ(service.revision(), 2);
        EXPECT_EQ(layout_changes.back(), spaces::Service::LayoutChange::Saved);
    }
} // namespace

namespace {
    TEST_F(SpacesServiceTest, QueuedRoomSuccessPreservesRecoverableSaveFailure) {
        join();
        service.save(*service.document());
        service.open(server, channel, handlers::SpaceRoomTarget{.room_id = 1, .floor = 0});
        const auto saves = api.asked<handlers::ServersChannelsSpaceCommands>();
        api.fail(saves.front(), 409);
        const auto error = service.error();
        const auto entries = api.asked<handlers::ServersChannelsSpaceEnter>();
        ASSERT_EQ(entries.size(), 1u);
        api.answer(entries.front(), occupancy(3, {4, 4}));
        EXPECT_EQ(service.error(), error);
        EXPECT_FALSE(error.empty());
    }
} // namespace

namespace {
    TEST_F(SpacesServiceTest, BlockedTargetReportsCollisionWithoutSendingMovement) {
        join();
        const auto before = service.document()->avatar;
        const auto target = std::get<spaces::GroundPlacement>(service.document()->objects.front().placement).cell;
        service.move(target);
        EXPECT_FALSE(service.moving());
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceMove>().empty());
        EXPECT_EQ(service.document()->avatar, before);
        EXPECT_EQ(service.error(), "That tile is blocked or occupied.");
    }
    TEST_F(SpacesServiceTest, PathStepsWaitForAcceptanceAndAnimationDeadline) {
        join();
        service.set_movement_mode(spaces::MovementMode::Pathfinding);
        service.move({2, 9});
        auto requests = api.asked<handlers::ServersChannelsSpaceMove>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests[0].body.cell, (std::vector<std::int64_t>{2, 8}));
        EXPECT_EQ(requests[0].body.movement, handlers::SpaceMoveKind::Walk);
        service.advance_movement(spaces::MovementClock::now() + std::chrono::seconds(1));
        EXPECT_EQ(api.asked<handlers::ServersChannelsSpaceMove>().size(), 1u);
        api.answer(requests[0], occupancy(2, {2, 8}));
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceMove>().empty());
        service.advance_movement(spaces::MovementClock::now() + std::chrono::seconds(1));
        requests = api.asked<handlers::ServersChannelsSpaceMove>();
        ASSERT_EQ(requests.size(), 1u);
        EXPECT_EQ(requests[0].body.cell, (std::vector<std::int64_t>{2, 9}));
        api.answer(requests[0], occupancy(3, {2, 9}));
        service.advance_movement(spaces::MovementClock::now() + std::chrono::seconds(2));
        EXPECT_FALSE(service.moving());
    }
    TEST_F(SpacesServiceTest, ReplacedGoalSurvivesFailureOfOlderRequest) {
        join();
        service.move({1, 1});
        auto old = api.asked<handlers::ServersChannelsSpaceMove>().front();
        service.move({3, 1});
        api.fail(old, 409);
        const auto next = api.asked<handlers::ServersChannelsSpaceMove>();
        ASSERT_EQ(next.size(), 1u);
        EXPECT_EQ(next[0].body.cell, (std::vector<std::int64_t>{3, 1}));
        EXPECT_EQ(failures, 0);
    }
    TEST_F(SpacesServiceTest, StopStillAppliesAcceptedInFlightPosition) {
        join();
        service.set_movement_mode(spaces::MovementMode::Pathfinding);
        service.move({2, 9});
        const auto request = api.asked<handlers::ServersChannelsSpaceMove>().front();
        service.stop_movement();
        api.answer(request, occupancy(2, {2, 8}));
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{2, 8}));
        EXPECT_FALSE(service.moving());
        service.advance_movement(spaces::MovementClock::now() + std::chrono::seconds(1));
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceMove>().empty());
    }
    TEST_F(SpacesServiceTest, MotionIsAnimatedOnceAndRequiresContinuousSnapshot) {
        join();
        service.set_movement_mode(spaces::MovementMode::Jump);
        service.move({1, 1});
        const auto request = api.asked<handlers::ServersChannelsSpaceMove>().front();
        auto value = occupancy(2, {1, 1});
        value.motion = handlers::SpaceMotion{.user_id = self,
                                             .from = {2, 7},
                                             .to = {1, 1},
                                             .from_floor = 0,
                                             .to_floor = 0,
                                             .kind = handlers::SpaceMoveKind::Jump,
                                             .layout_revision = 1};
        service.update({.motion = value.motion,
                        .server_id = server,
                        .channel_id = channel,
                        .occupancy_revision = 2,
                        .occupants = value.occupants});
        ASSERT_EQ(motions.size(), 1u);
        api.answer(request, value);
        EXPECT_EQ(motions.size(), 1u);
        auto gap = occupancy(4, {3, 1});
        gap.motion = handlers::SpaceMotion{.user_id = self,
                                           .from = {1, 1},
                                           .to = {3, 1},
                                           .from_floor = 0,
                                           .to_floor = 0,
                                           .kind = handlers::SpaceMoveKind::Jump,
                                           .layout_revision = 1};
        service.update({.motion = gap.motion,
                        .server_id = server,
                        .channel_id = channel,
                        .occupancy_revision = 4,
                        .occupants = gap.occupants});
        EXPECT_EQ(motions.size(), 1u);
        EXPECT_EQ(service.document()->avatar, (spaces::Cell{3, 1}));
    }
    TEST_F(SpacesServiceTest, LayoutInvalidationPausesRouteThenReplansOrStops) {
        join();
        service.set_movement_mode(spaces::MovementMode::Pathfinding);
        service.move({2, 9});
        auto step = api.asked<handlers::ServersChannelsSpaceMove>().front();
        api.answer(step, occupancy(2, {2, 8}));
        service.invalidate({.server_id = server, .channel_id = channel, .revision = 2});
        service.advance_movement(spaces::MovementClock::now() + std::chrono::seconds(1));
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceMove>().empty());
        auto revised = layout(2);
        revised.document.tiles[9 * revised.document.width + 2].active = false;
        answer_manifest(channel, revised);
        api.answer(resume, occupancy(2, {2, 8}));
        service.advance_movement(spaces::MovementClock::now() + std::chrono::seconds(2));
        EXPECT_FALSE(service.moving());
        EXPECT_EQ(failures, 1);
    }
} // namespace

namespace {
    TEST_F(SpacesServiceTest, OwnConfirmedJumpAnimatesAcrossUnseenOtherOccupantRevision) {
        join();
        service.set_movement_mode(spaces::MovementMode::Jump);
        service.move({1, 1});
        auto request = api.asked<handlers::ServersChannelsSpaceMove>().front();
        auto reply = occupancy(3, {1, 1});
        reply.motion = handlers::SpaceMotion{.user_id = self,
                                             .from = {2, 7},
                                             .to = {1, 1},
                                             .from_floor = 0,
                                             .to_floor = 0,
                                             .kind = handlers::SpaceMoveKind::Jump,
                                             .layout_revision = 1};
        api.answer(request, reply);
        ASSERT_EQ(motions.size(), 1u);
    }
    TEST_F(SpacesServiceTest, AConflictedPathStepResynchronizesOnceThenReplans) {
        join();
        service.set_movement_mode(spaces::MovementMode::Pathfinding);
        service.move({2, 9});
        auto request = api.asked<handlers::ServersChannelsSpaceMove>().front();
        api.fail(request, 409);
        EXPECT_TRUE(service.moving());
        EXPECT_EQ(failures, 0);
        EXPECT_EQ(api.count(handlers::ServersChannelsSpaceManifest{server, channel}), 1u);
        EXPECT_EQ(api.count(resume), 1u);
        service.advance_movement(spaces::MovementClock::now() + std::chrono::seconds(1));
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceMove>().empty());
        auto revised = layout(2);
        revised.document.tiles[8 * 12 + 2].active = false;
        answer_manifest(channel, revised);
        EXPECT_TRUE(api.asked<handlers::ServersChannelsSpaceMove>().empty());
        api.answer(resume, occupancy(1, {2, 7}));
        auto next = api.asked<handlers::ServersChannelsSpaceMove>();
        ASSERT_EQ(next.size(), 1u);
        EXPECT_NE(next[0].body.cell, (std::vector<std::int64_t>{2, 8}));
        api.fail(next[0], 409);
        EXPECT_FALSE(service.moving());
        EXPECT_EQ(failures, 1);
    }
} // namespace
