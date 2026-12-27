#include "api/directory/user_cache.hpp"
#include "api/gen/operations.hpp"
#include "api_fixtures.hpp"
#include "fake_api.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <vector>

namespace {

    using namespace driscord;
    using test_support::user;

    handlers::UsersList listing(std::initializer_list<std::int64_t> values) {
        std::vector<handlers::UserId> ids;
        for (const auto value : values) {
            ids.push_back(handlers::UserId{value});
        }
        return handlers::UsersList{.body = {.ids = std::move(ids), .query = std::nullopt, .limit = std::nullopt}};
    }

    class UserCacheTest : public testing::Test {
    protected:
        test_support::FakeApi api;
        std::vector<handlers::UserId> changed;
        directory::UserCache cache{handlers::RestApi{api}, [this](handlers::UserId id) { changed.push_back(id); }};
    };

    TEST_F(UserCacheTest, AUserOfferedIsHeldByIdAndTheNewestVersionWins) {
        EXPECT_TRUE(cache.offer(user(7, "neo", 2, "Neo")));
        EXPECT_FALSE(cache.offer(user(7, "neo", 1, "Old"))) << "an older profile";
        EXPECT_FALSE(cache.offer(user(7, "neo", 2, "Neo"))) << "the same one";
        ASSERT_NE(cache.find(handlers::UserId{7}), nullptr);
        EXPECT_EQ(cache.find(handlers::UserId{7})->display_name, driscord::api::Nullable<std::string>{"Neo"});
        EXPECT_TRUE(cache.offer(user(7, "neo", 3, "The One")));
        EXPECT_EQ(cache.find(handlers::UserId{7})->display_name, driscord::api::Nullable<std::string>{"The One"});
        EXPECT_EQ(changed, (std::vector<handlers::UserId>{handlers::UserId{7}, handlers::UserId{7}}));
        EXPECT_EQ(cache.find(handlers::UserId{8}), nullptr);
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty()) << "nothing is looked up for what was offered";
    }

    TEST_F(UserCacheTest, RestoredProfilesOnlyFillMissingUsersAndCannotChangeLiveVisibility) {
        auto live = user(7, "live", 2);
        live.visibility = handlers::UserVisibility::Online;
        ASSERT_TRUE(cache.offer(live));
        auto saved = user(7, "saved", 3);
        saved.visibility = handlers::UserVisibility::Invisible;
        EXPECT_FALSE(cache.restore(saved));
        EXPECT_EQ(*cache.find(handlers::UserId{7}), live);
        saved.id = handlers::UserId{8};
        EXPECT_TRUE(cache.restore(saved));
        auto duplicate = saved;
        duplicate.display_name = api::Nullable<std::string>{"different"};
        EXPECT_FALSE(cache.restore(duplicate));
        EXPECT_EQ(*cache.find(handlers::UserId{8}), saved);
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(UserCacheTest, TheFirstLiveProfileReplacesEveryRestoredFieldEvenAtAnOlderVersion) {
        auto saved = user(7, "saved", 99, "Saved");
        saved.email = "old@example.test";
        saved.visibility = handlers::UserVisibility::Invisible;
        ASSERT_TRUE(cache.restore(saved));
        const auto live = user(7, "live", 1, "Live");
        EXPECT_TRUE(cache.offer(live));
        ASSERT_NE(cache.find(handlers::UserId{7}), nullptr);
        EXPECT_EQ(*cache.find(handlers::UserId{7}), live);
        EXPECT_FALSE(cache.find(handlers::UserId{7})->email);
        EXPECT_FALSE(cache.find(handlers::UserId{7})->visibility);
        EXPECT_FALSE(cache.offer(user(7, "older", 0))) << "ordinary live version ordering resumes";
        EXPECT_FALSE(cache.restore(saved));
        EXPECT_EQ(*cache.find(handlers::UserId{7}), live);
    }

    TEST_F(UserCacheTest, EndedCachesAndInvalidIdsCannotRestoreProfiles) {
        auto invalid = user(0, "invalid");
        EXPECT_FALSE(cache.restore(invalid));
        invalid.id.reset();
        EXPECT_FALSE(cache.restore(invalid));
        cache.end();
        EXPECT_FALSE(cache.restore(user(7, "saved")));
        EXPECT_TRUE(changed.empty());
    }

    TEST_F(UserCacheTest, RestoredProfilesCanBeRefreshedWithoutCancellingAnExistingBatch) {
        cache.want(handlers::UserId{7});
        EXPECT_TRUE(cache.restore(user(7, "saved", 99)));
        EXPECT_TRUE(cache.restore(user(8, "queued", 99)));
        cache.want(handlers::UserId{7});
        cache.want(handlers::UserId{8});
        EXPECT_EQ(api.asked<handlers::UsersList>(), std::vector{listing({7})});
        const auto live = user(7, "live", 1);
        api.answer(listing({7}), std::vector{live});
        EXPECT_EQ(*cache.find(handlers::UserId{7}), live);
        EXPECT_EQ(api.asked<handlers::UsersList>(), std::vector{listing({8})});
        api.answer(listing({8}), std::vector{user(8, "live", 1)});
        cache.want(handlers::UserId{7});
        cache.want(handlers::UserId{8});
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty());
    }

    TEST_F(UserCacheTest, PausedCachesQueueMissingAndRestoredProfilesUntilPromotion) {
        cache.pause();
        ASSERT_TRUE(cache.restore(user(7, "saved", 99)));
        cache.want(handlers::UserId{7});
        cache.want(handlers::UserId{3});
        cache.want(handlers::UserId{7});
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty());
        cache.resume();
        EXPECT_EQ(api.asked<handlers::UsersList>(), std::vector{listing({3, 7})});
        cache.resume();
        EXPECT_EQ(api.asked<handlers::UsersList>().size(), 1u);
        api.answer(listing({3, 7}), std::vector{user(3, "live", 1), user(7, "live", 1)});
        EXPECT_EQ(cache.find(handlers::UserId{7})->version, 1);
        cache.pause();
        cache.want(handlers::UserId{9});
        cache.end();
        cache.resume();
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty());
        EXPECT_TRUE(cache.ended());
    }

    TEST_F(UserCacheTest, OurEmailIsKeptWhenACopyWithoutItComes) {
        auto own = user(1, "me", 2);
        own.email = "me@example.test";
        cache.offer(own);
        cache.offer(user(1, "me", 3, "Me"));
        EXPECT_EQ(cache.find(handlers::UserId{1})->email, "me@example.test");
        EXPECT_EQ(cache.find(handlers::UserId{1})->version, 3);
    }

    TEST_F(UserCacheTest, ANewProfileClearsTheServerTagAndOldCopiesCannotRestoreIt) {
        auto tagged = user(7, "neo", 2);
        tagged.server_tag =
            api::Nullable<handlers::UserServerTag>{handlers::UserServerTag{.server_id = handlers::ServerId{99},
                                                                           .server_name = "Team",
                                                                           .text = "AbC12",
                                                                           .icon = "star",
                                                                           .color = "#ABCDEF"}};
        ASSERT_TRUE(cache.offer(tagged));
        auto cleared = tagged;
        cleared.version = 3;
        cleared.server_tag = api::Nullable<handlers::UserServerTag>{};
        EXPECT_TRUE(cache.offer(cleared));
        EXPECT_FALSE(cache.offer(tagged));
        ASSERT_NE(cache.find(handlers::UserId{7}), nullptr);
        EXPECT_EQ(cache.find(handlers::UserId{7})->server_tag, cleared.server_tag);
        EXPECT_EQ(cache.newest(tagged).server_tag, cleared.server_tag);
    }

    TEST_F(UserCacheTest, TheNewestOfAUserAndTheHeldOne) {
        cache.offer(user(7, "neo", 2, "Neo"));
        EXPECT_EQ(cache.newest(user(7, "neo", 1)).display_name, driscord::api::Nullable<std::string>{"Neo"});
        EXPECT_EQ(cache.newest(user(7, "neo", 5, "New")).display_name, driscord::api::Nullable<std::string>{"New"});
        EXPECT_EQ(cache.newest(user(9, "trinity", 1)).username, handlers::Username{"trinity"});
    }

    TEST_F(UserCacheTest, VisibilityIsKeptWhenAPublicProfileArrives) {
        auto own = user(1, "me", 2);
        own.visibility = handlers::UserVisibility::Invisible;
        cache.offer(own);
        cache.offer(user(1, "me", 3, "Me"));
        EXPECT_EQ(cache.find(handlers::UserId{1})->visibility, handlers::UserVisibility::Invisible);
        own.version = 4;
        own.visibility = handlers::UserVisibility::Online;
        cache.offer(own);
        EXPECT_EQ(cache.find(handlers::UserId{1})->visibility, handlers::UserVisibility::Online);
        cache.offer(user(2, "other", 1));
        auto self = user(2, "other", 1);
        self.visibility = handlers::UserVisibility::Invisible;
        EXPECT_TRUE(cache.offer(self));
        EXPECT_EQ(cache.find(handlers::UserId{2})->visibility, handlers::UserVisibility::Invisible);
        cache.offer(user(2, "other", 2));
        self.version = 2;
        self.visibility = handlers::UserVisibility::Online;
        EXPECT_TRUE(cache.offer(self)) << "the private copy can arrive after the same public revision";
        EXPECT_EQ(cache.find(handlers::UserId{2})->visibility, handlers::UserVisibility::Online);
    }

    TEST_F(UserCacheTest, StatusChangesDoNotDependOnProfileVersionsOrKnownProfiles) {
        using S = handlers::UserStatus;
        const handlers::UserId id{7};
        EXPECT_EQ(cache.status(id), S::Unknown);
        cache.presence({.user_id = id, .status = S::Online});
        EXPECT_EQ(cache.status(id), S::Online);
        EXPECT_EQ(cache.find(id), nullptr);
        cache.offer(user(7, "neo", 3));
        changed.clear();
        cache.presence({.user_id = id, .status = S::Invisible});
        cache.presence({.user_id = id, .status = S::Invisible});
        EXPECT_EQ(changed, std::vector{id});
        cache.offer(user(7, "neo", 4));
        EXPECT_EQ(cache.status(id), S::Invisible);
        EXPECT_EQ(cache.find(id)->version, 4);
        cache.presence({.user_id = id, .status = S::Offline});
        EXPECT_EQ(cache.status(id), S::Offline);
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(UserCacheTest, SnapshotsReplaceStatusesAndDisconnectClearsThem) {
        using S = handlers::UserStatus;
        cache.replace_presence({{.user_id = handlers::UserId{1}, .status = S::Invisible},
                                {.user_id = handlers::UserId{2}, .status = S::Online}});
        changed.clear();
        cache.replace_presence({{.user_id = handlers::UserId{2}, .status = S::Online},
                                {.user_id = handlers::UserId{3}, .status = S::Online}});
        EXPECT_EQ(cache.status(handlers::UserId{1}), S::Offline);
        EXPECT_EQ(changed, (std::vector{handlers::UserId{1}, handlers::UserId{3}}));
        changed.clear();
        cache.clear_presence();
        EXPECT_EQ(cache.status(handlers::UserId{2}), S::Offline);
        EXPECT_EQ(cache.status(handlers::UserId{3}), S::Offline);
        EXPECT_EQ(changed, (std::vector{handlers::UserId{2}, handlers::UserId{3}}));
        cache.clear_presence();
        EXPECT_EQ(changed.size(), 2u);
    }

    TEST_F(UserCacheTest, LegacySnapshotsDoNotClaimThatAllMembersAreOffline) {
        const handlers::UserId id{7};
        cache.offer(user(7, "neo", 3));
        cache.replace_presence({}, false);
        EXPECT_EQ(cache.status(id), handlers::UserStatus::Unknown);
        changed.clear();
        cache.replace_presence({});
        EXPECT_EQ(cache.status(id), handlers::UserStatus::Offline);
        EXPECT_EQ(changed, std::vector{id});
        changed.clear();
        cache.replace_presence({}, false);
        EXPECT_EQ(cache.status(id), handlers::UserStatus::Unknown);
        EXPECT_EQ(changed, std::vector{id});
        cache.clear_presence();
        EXPECT_EQ(cache.status(id), handlers::UserStatus::Unknown);
        EXPECT_TRUE(api.asked().empty());
    }

    TEST_F(UserCacheTest, ActivityTracksVoiceStreamingAndWatchingIndependently) {
        const handlers::UserId id{7};
        auto voice = test_support::room(10, {user(7, "neo")});
        voice.peers.front().publishing = {handlers::ConnectionId::Screen};
        voice.peers.front().watching = true;
        cache.replace_activity({{voice.channel_id, voice}});
        const auto active = cache.activity(id);
        EXPECT_EQ(active.voice_channel, handlers::ChannelId{10});
        EXPECT_TRUE(active.streaming);
        EXPECT_TRUE(active.watching);
        changed.clear();
        cache.replace_activity({{voice.channel_id, voice}});
        EXPECT_TRUE(changed.empty());
        voice.peers.front().publishing.clear();
        voice.peers.front().watching = false;
        cache.replace_activity({{voice.channel_id, voice}});
        EXPECT_EQ(cache.activity(id).voice_channel, handlers::ChannelId{10});
        EXPECT_FALSE(cache.activity(id).streaming);
        EXPECT_FALSE(cache.activity(id).watching);
        EXPECT_EQ(changed, std::vector{id});
        cache.clear_presence();
        EXPECT_EQ(cache.activity(id), directory::UserCache::Activity{});
    }

    TEST_F(UserCacheTest, RoomUpdatesMatchSnapshotsAcrossOverlapsAndReconnects) {
        std::vector<handlers::UserId> expected;
        directory::UserCache snapshot{handlers::RestApi{api}, [&](auto id) { expected.push_back(id); }};
        const auto alice = user(7, "alice");
        const auto bob = user(8, "bob");
        const auto carol = user(9, "carol");
        auto first = test_support::room(10, {bob, alice});
        auto second = test_support::room(20, {alice, carol, alice});
        second.server_id = handlers::ServerId{2};
        second.peers.back().watching = true;
        first.peers.back().publishing = {handlers::ConnectionId::Screen};
        std::map<handlers::ChannelId, handlers::PresenceRoom> rooms{{second.channel_id, second}};
        cache.replace_activity(rooms);
        snapshot.replace_activity(rooms);

        const auto update = [&](const handlers::PresenceRoom& room) {
            changed.clear();
            expected.clear();
            if (room.peers.empty())
                rooms.erase(room.channel_id);
            else
                rooms.insert_or_assign(room.channel_id, room);
            snapshot.replace_activity(rooms);
            cache.update_room_activity(room);
            EXPECT_EQ(changed, expected);
            for (const auto id : {handlers::UserId{7}, handlers::UserId{8}, handlers::UserId{9}})
                EXPECT_EQ(cache.activity(id), snapshot.activity(id));
        };
        update(first);
        EXPECT_EQ(changed, (std::vector{handlers::UserId{7}, handlers::UserId{8}}));
        const auto active = cache.activity(handlers::UserId{7});
        EXPECT_EQ(active.voice_channel, first.channel_id);
        EXPECT_TRUE(active.streaming);
        EXPECT_TRUE(active.watching);
        update(first);
        EXPECT_TRUE(changed.empty());
        second.peers.front().publishing = {handlers::ConnectionId::Screen};
        update(second);
        EXPECT_TRUE(changed.empty());
        first.peers.back().user.id.reset();
        update(first);
        EXPECT_EQ(cache.activity(handlers::UserId{7}).voice_channel, second.channel_id);
        second.peers.pop_back();
        update(second);
        EXPECT_FALSE(cache.activity(handlers::UserId{7}).watching);
        update(test_support::room(20, {}));
        update(test_support::room(20, {}));
        EXPECT_TRUE(changed.empty());

        cache.clear_presence();
        rooms = {{second.channel_id, second}};
        cache.replace_activity(rooms);
        snapshot.replace_activity(rooms);
        update(first);
        update(test_support::room(20, {}));
        cache.end();
        changed.clear();
        cache.update_room_activity(second);
        EXPECT_TRUE(changed.empty());
        EXPECT_EQ(cache.activity(handlers::UserId{8}), directory::UserCache::Activity{});
    }

    TEST_F(UserCacheTest, EndedCachesIgnorePresenceUpdates) {
        cache.end();
        cache.presence({.user_id = handlers::UserId{7}, .status = handlers::UserStatus::Online});
        cache.replace_presence({{.user_id = handlers::UserId{7}, .status = handlers::UserStatus::Online}});
        EXPECT_EQ(cache.status(handlers::UserId{7}), handlers::UserStatus::Unknown);
        EXPECT_TRUE(changed.empty());
    }

    TEST_F(UserCacheTest, MissesAreAskedInBatchesOneAtATime) {
        cache.want(handlers::UserId{3});
        EXPECT_EQ(api.asked<handlers::UsersList>(), (std::vector{listing({3})}));
        cache.want(handlers::UserId{3});
        cache.want(handlers::UserId{5});
        cache.want(handlers::UserId{4});
        EXPECT_EQ(api.asked<handlers::UsersList>().size(), 1u) << "the rest wait for the batch on its way";

        api.answer(listing({3}), std::vector{user(3, "c")});
        EXPECT_EQ(api.asked<handlers::UsersList>(), (std::vector{listing({4, 5})}));
        api.answer(listing({4, 5}), std::vector{user(4, "d"), user(5, "e")});
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty());
        EXPECT_EQ(cache.find(handlers::UserId{5})->username, handlers::Username{"e"});
        EXPECT_EQ(changed,
                  (std::vector<handlers::UserId>{handlers::UserId{3}, handlers::UserId{4}, handlers::UserId{5}}));

        cache.want(handlers::UserId{5});
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty()) << "held";
    }

    TEST_F(UserCacheTest, ABatchIsAtMostWhatTheApiTakes) {
        cache.want(handlers::UserId{1});
        for (std::int64_t id = 2; id <= 150; ++id) {
            cache.want(handlers::UserId{id});
        }
        api.answer(listing({1}), std::vector<handlers::User>{});
        ASSERT_EQ(api.asked<handlers::UsersList>().size(), 1u);
        const auto asked = api.asked<handlers::UsersList>().front();
        ASSERT_TRUE(asked.body.ids);
        EXPECT_EQ(asked.body.ids->size(), 100u);
        EXPECT_EQ(asked.body.ids->front(), handlers::UserId{2});
        EXPECT_EQ(asked.body.ids->back(), handlers::UserId{101});
    }

    TEST_F(UserCacheTest, AFailedBatchIsDroppedAndWantedAgainLater) {
        cache.want(handlers::UserId{3});
        api.fail(listing({3}));
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty());
        cache.want(handlers::UserId{3});
        EXPECT_EQ(api.asked<handlers::UsersList>(), (std::vector{listing({3})}));
    }

    TEST_F(UserCacheTest, TheEndDropsWhatIsOnItsWay) {
        cache.want(handlers::UserId{3});
        cache.end();
        api.answer(listing({3}), std::vector{user(3, "c")});
        EXPECT_EQ(cache.find(handlers::UserId{3}), nullptr);
        cache.want(handlers::UserId{4});
        EXPECT_TRUE(api.asked<handlers::UsersList>().empty());
    }

    TEST(UserCache, AnAnswerAfterTheCacheIsGoneIsDropped) {
        test_support::FakeApi api;
        auto cache = std::make_unique<directory::UserCache>(handlers::RestApi{api}, [](handlers::UserId) {});
        cache->want(handlers::UserId{3});
        cache.reset();
        api.answer(listing({3}), std::vector{user(3, "c")});
    }

} // namespace
