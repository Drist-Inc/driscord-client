#include "api/gifs/provider.hpp"
#include "api/gifs/search.hpp"

#include "config.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

    using namespace driscord;
    using gifs::Search;
    using State = Search::State;

    std::string klipy_item(const std::string& slug, bool with_mp4 = true) {
        const std::string mp4 = with_mp4 ? R"(, "mp4": {"url": "https://static.klipy.com/)" + slug +
                                               R"(/md.mp4", "width": 498, "height": 280, "size": 1})"
                                         : std::string();
        return R"({"id": 8041071659142944, "slug": ")" + slug + R"(", "title": "Hello", "type": "gif", "file": {)" +
               R"("md": {"jpg": {"url": "https://static.klipy.com/)" + slug +
               R"(/md.jpg", "width": 498, "height": 280}, "webp": {"url": "x", "width": 1, "height": 1})" + mp4 +
               R"(}, "sm": {"jpg": {"url": "https://static.klipy.com/)" + slug +
               R"(/sm.jpg", "width": 220, "height": 124})" +
               (with_mp4 ? R"(, "mp4": {"url": "https://static.klipy.com/)" + slug +
                               R"(/sm.mp4", "width": 320, "height": 180})"
                         : std::string()) +
               R"(}}, "blur_preview": "data:"})";
    }

    std::string klipy_page(const std::vector<std::string>& items, bool has_next) {
        std::string data;
        for (const auto& item : items) data += (data.empty() ? "" : ",") + item;
        return R"({"result": true, "data": {"data": [)" + data +
               R"(], "current_page": 1, "per_page": 24, "has_next": )" + (has_next ? "true" : "false") + "}}";
    }

    // A provider that spells the page it is asked for and reads any body as
    // one GIF named by it, or a failure for "bad".
    class FakeProvider final : public gifs::Provider {
    public:
        std::string search_url(std::string_view query, int page) const override {
            return std::string(query) + "#" + std::to_string(page);
        }

        std::expected<gifs::Page, gifs::Failure> read(std::string_view body) const override {
            if (body == "bad")
                return std::unexpected(gifs::Failure{gifs::Fault::Unavailable, "bad"});
            gifs::Media media{.url = "https://static.klipy.com/" + std::string(body) + ".mp4", .width = 2, .height = 1};
            return gifs::Page{
                .found =
                    {gifs::Found{.id = std::string(body), .title = {}, .still = {}, .motion = media, .shared = media}},
                .more = body != "last"};
        }
    };

    struct Harness {
        std::vector<std::pair<std::uint64_t, std::string>> fetches;
        int changes = 0;
        Search search{std::make_unique<FakeProvider>(),
                      [this](std::uint64_t request, std::string url) { fetches.emplace_back(request, std::move(url)); },
                      [this] { ++changes; }};
    };

    TEST(GifKlipy, SpellsASearchWithQueryPageAndLocale) {
        const gifs::Klipy klipy("us");
        EXPECT_EQ(klipy.search_url("cats & dogs", 2), "/users/me/gifs/search?q=cats%20%26%20dogs&page=2&locale=us");
        EXPECT_EQ(gifs::Klipy().search_url("a", 1), "/users/me/gifs/search?q=a&page=1");
    }

    TEST(GifKlipy, ReadsStillsClipsAndTheNextPage) {
        const gifs::Klipy klipy;
        const auto page = klipy.read(klipy_page({klipy_item("one"), klipy_item("two")}, true));
        ASSERT_TRUE(page) << page.error().reason;
        EXPECT_TRUE(page->more);
        ASSERT_EQ(page->found.size(), 2U);
        const auto& first = page->found[0];
        EXPECT_EQ(first.id, "one");
        EXPECT_EQ(first.title, "Hello");
        EXPECT_EQ(first.still, (gifs::Media{"https://static.klipy.com/one/sm.jpg", 220, 124}));
        EXPECT_EQ(first.motion, (gifs::Media{"https://static.klipy.com/one/sm.mp4", 320, 180}));
        EXPECT_EQ(first.shared, (gifs::Media{"https://static.klipy.com/one/md.mp4", 498, 280}));
    }

    TEST(GifKlipy, SkipsAGifWithNothingToPlayAndRefusesAFailedReply) {
        const gifs::Klipy klipy;
        const auto page = klipy.read(klipy_page({klipy_item("still", false), klipy_item("moving")}, false));
        ASSERT_TRUE(page);
        ASSERT_EQ(page->found.size(), 1U);
        EXPECT_EQ(page->found[0].id, "moving");
        EXPECT_FALSE(page->more);
        const auto refused = klipy.read(R"({"result": false, "errors": {"message": ["Unauthorized"]}})");
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().fault, gifs::Fault::Unavailable);
        const auto limited = klipy.read(R"({"result": false, "errors": {"message": ["Rate LIMIT reached"]}})");
        ASSERT_FALSE(limited);
        EXPECT_EQ(limited.error().fault, gifs::Fault::Limited);
        const auto unreadable = klipy.read("<html>maintenance</html>");
        ASSERT_FALSE(unreadable);
        EXPECT_EQ(unreadable.error().fault, gifs::Fault::Unavailable);
    }

    TEST(GifKlipy, OnlyATooManyRequestsReplyOrOneSpeakingOfALimitIsALimit) {
        EXPECT_EQ(gifs::http_failure(429, "").fault, gifs::Fault::Limited);
        EXPECT_EQ(gifs::http_failure(403, R"({"message": "Too many requests"})").fault, gifs::Fault::Limited);
        EXPECT_EQ(gifs::http_failure(403, R"({"message": "Invalid app key"})").fault, gifs::Fault::Unavailable);
        EXPECT_EQ(gifs::http_failure(401, "").fault, gifs::Fault::Unavailable);
        EXPECT_EQ(gifs::http_failure(503, "rate limit").fault, gifs::Fault::Unavailable);
        EXPECT_EQ(gifs::http_failure(0, "Connection refused").fault, gifs::Fault::Unavailable);
        EXPECT_EQ(gifs::http_failure(0, "Connection refused").reason, "Connection refused");
    }

    TEST(GifLinked, ReadsAProviderGifLinkWithItsSize) {
        const auto linked = gifs::linked("  https://static.klipy.com/ii/a/b/MCCBoQlZ.mp4#498x280\n");
        ASSERT_TRUE(linked);
        EXPECT_EQ(*linked,
                  (gifs::Linked{"https://static.klipy.com/ii/a/b/MCCBoQlZ.mp4", gifs::LinkedKind::Movie, 498, 280}));
        EXPECT_EQ(gifs::linked("https://static2.klipy.com/x.GIF"),
                  (gifs::Linked{"https://static2.klipy.com/x.GIF", gifs::LinkedKind::Picture, 0, 0}));
        EXPECT_EQ(gifs::linked("https://static1.klipy.com/x.webp?v=1")->kind, gifs::LinkedKind::Picture);
    }

    TEST(GifLinked, LeavesEverythingElseAsText) {
        for (const char* text : {"",
                                 "look https://static.klipy.com/a.mp4",
                                 "https://static.klipy.com/a.mp4 nice",
                                 "http://static.klipy.com/a.mp4",
                                 "https://evil.example/a.mp4",
                                 "https://static.klipy.com.evil.example/a.mp4",
                                 "https://static.klipy.com/a.mp4.html",
                                 "https://static.klipy.com/a.mp4#0x10",
                                 "https://static.klipy.com/a.mp4#10x99999",
                                 "https://static.klipy.com/a.mp4#wide",
                                 "https://static.klipy.com"})
            EXPECT_FALSE(gifs::linked(text)) << text;
    }

    TEST(GifLinked, ALinkTextReadsBackAsTheSharedClip) {
        const gifs::Found found{.id = "a",
                                .title = {},
                                .still = {},
                                .motion = {},
                                .shared = {"https://static.klipy.com/a/md.mp4", 498, 280}};
        EXPECT_EQ(gifs::link_text(found), "https://static.klipy.com/a/md.mp4#498x280");
        EXPECT_EQ(gifs::linked(gifs::link_text(found)),
                  (gifs::Linked{"https://static.klipy.com/a/md.mp4", gifs::LinkedKind::Movie, 498, 280}));
    }

    TEST(GifLinked, AStillBesideTheClipIsNamedAloneAndOneElsewhereByItsUrl) {
        gifs::Found found{.id = "a",
                          .title = {},
                          .still = {"https://static.klipy.com/ii/h/14/af/uvntdY4w.jpg", 220, 124},
                          .motion = {},
                          .shared = {"https://static.klipy.com/ii/h/14/af/V6da8Awi.mp4", 498, 280}};
        EXPECT_EQ(gifs::link_text(found),
                  "https://static.klipy.com/ii/h/14/af/V6da8Awi.mp4#498x280&still=uvntdY4w.jpg");
        EXPECT_EQ(gifs::linked(gifs::link_text(found)),
                  (gifs::Linked{"https://static.klipy.com/ii/h/14/af/V6da8Awi.mp4",
                                gifs::LinkedKind::Movie,
                                498,
                                280,
                                "https://static.klipy.com/ii/h/14/af/uvntdY4w.jpg"}));

        found.still.url = "https://static1.klipy.com/ii/h/22/b0/x.jpg";
        found.shared.width = 0;
        EXPECT_EQ(gifs::link_text(found),
                  "https://static.klipy.com/ii/h/14/af/V6da8Awi.mp4#still=https://static1.klipy.com/ii/h/22/b0/x.jpg");
        EXPECT_EQ(gifs::linked(gifs::link_text(found))->still, "https://static1.klipy.com/ii/h/22/b0/x.jpg");

        found.still.url = "https://evil.example/x.jpg";
        EXPECT_EQ(gifs::link_text(found), "https://static.klipy.com/ii/h/14/af/V6da8Awi.mp4") << "not the provider's";
    }

    TEST(GifLinked, AStillMustBeAPictureOfTheProvider) {
        const std::string clip = "https://static.klipy.com/a/md.mp4#";
        EXPECT_TRUE(gifs::linked(clip + "still=s.webp&10x20"));
        for (const char* fragment : {"still=../s.jpg",
                                     "still=b/s.jpg",
                                     "still=.jpg",
                                     "still=s.txt",
                                     "still=",
                                     "still=https://evil.example/s.jpg",
                                     "still=s.jpg&still=t.jpg",
                                     "10x20&10x20",
                                     "10x20&other=1"})
            EXPECT_FALSE(gifs::linked(clip + fragment)) << fragment;
    }

    TEST(GifSearch, ASubmittedQueryIsAskedAtOnce) {
        Harness harness;
        harness.search.find(" cat ");
        EXPECT_EQ(harness.search.query(), "cat");
        ASSERT_EQ(harness.fetches.size(), 1U);
        EXPECT_EQ(harness.fetches[0].second, "cat#1");
        EXPECT_EQ(harness.search.state(), State::Loading);

        harness.search.fetched(harness.fetches[0].first, std::string("one"));
        EXPECT_EQ(harness.search.state(), State::Shown);
        ASSERT_EQ(harness.search.found().size(), 1U);
        EXPECT_TRUE(harness.search.more_available());
    }

    TEST(GifSearch, TheSameQueryAgainIsNotAskedTwice) {
        Harness harness;
        harness.search.find("cat");
        harness.search.find("cat");
        EXPECT_EQ(harness.fetches.size(), 1U) << "not while it loads";
        harness.search.fetched(harness.fetches[0].first, std::string("one"));
        const auto changes = harness.changes;
        harness.search.find("cat ");
        EXPECT_EQ(harness.changes, changes);
        EXPECT_EQ(harness.fetches.size(), 1U) << "nor once shown";
    }

    TEST(GifSearch, ScrollingAppendsTheNextPageUntilThereIsNone) {
        Harness harness;
        harness.search.find("cat");
        harness.search.fetched(harness.fetches[0].first, std::string("one"));

        harness.search.more();
        harness.search.more();
        ASSERT_EQ(harness.fetches.size(), 2U);
        EXPECT_EQ(harness.fetches[1].second, "cat#2");
        EXPECT_EQ(harness.search.state(), State::LoadingMore);

        harness.search.fetched(harness.fetches[1].first, std::string("last"));
        EXPECT_EQ(harness.search.found().size(), 2U);
        EXPECT_FALSE(harness.search.more_available());
        harness.search.more();
        EXPECT_EQ(harness.fetches.size(), 2U);
    }

    TEST(GifSearch, AFailedPageCanBeAskedAgain) {
        Harness harness;
        harness.search.find("cat");
        harness.search.fetched(harness.fetches[0].first, std::string("one"));
        harness.search.more();
        harness.search.fetched(harness.fetches[1].first, std::unexpected(gifs::http_failure(429, "")));
        EXPECT_EQ(harness.search.state(), State::Limited);
        EXPECT_TRUE(harness.search.more_available());
        EXPECT_EQ(harness.search.found().size(), 1U);

        // The same query again keeps what was found rather than starting over.
        harness.search.find("cat");
        EXPECT_EQ(harness.search.state(), State::Limited);

        harness.search.more();
        ASSERT_EQ(harness.fetches.size(), 3U);
        EXPECT_EQ(harness.fetches[2].second, "cat#2");
    }

    TEST(GifSearch, AFirstPageCutOffByTheLimitIsLimited) {
        Harness harness;
        harness.search.find("cat");
        harness.search.fetched(harness.fetches[0].first, std::unexpected(gifs::http_failure(429, "")));
        EXPECT_EQ(harness.search.state(), State::Limited);
        EXPECT_TRUE(harness.search.found().empty());
        harness.search.more();
        EXPECT_EQ(harness.fetches.size(), 1U) << "nothing to page after";
    }

    TEST(GifSearch, AFailedSearchIsAskedAgainForTheSameQuery) {
        Harness harness;
        harness.search.find("cat");
        harness.search.fetched(harness.fetches[0].first, std::string("bad"));
        EXPECT_EQ(harness.search.state(), State::Unavailable);
        EXPECT_FALSE(harness.search.more_available());
        EXPECT_TRUE(harness.search.found().empty());

        harness.search.find("cat");
        EXPECT_EQ(harness.search.state(), State::Loading);
        EXPECT_EQ(harness.fetches.size(), 2U);
    }

    TEST(GifSearch, AnAnswerToAnOlderQueryIsDropped) {
        Harness harness;
        harness.search.find("cat");
        const auto stale = harness.fetches[0].first;
        harness.search.find("dog");
        harness.search.fetched(stale, std::string("one"));
        EXPECT_EQ(harness.search.state(), State::Loading);
        EXPECT_TRUE(harness.search.found().empty());
        ASSERT_EQ(harness.fetches.size(), 2U);
        EXPECT_EQ(harness.fetches[1].second, "dog#1");
    }

    TEST(GifSearch, ClearingTheQueryReturnsToSavedGifs) {
        Harness harness;
        harness.search.find("cat");
        harness.search.find("   ");
        EXPECT_EQ(harness.search.state(), State::Empty);
        harness.search.fetched(harness.fetches[0].first, std::string("one"));
        EXPECT_EQ(harness.search.state(), State::Empty);
        EXPECT_TRUE(harness.search.found().empty());
        EXPECT_FALSE(harness.search.more_available());
    }

    TEST(GifSearch, EndingStopsActiveAndEmptySearchesAndDropsLateReplies) {
        Harness active;
        active.search.find("cat");
        const auto request = active.fetches[0].first;
        const auto changes_before_end = active.changes;
        active.search.end();
        EXPECT_EQ(active.changes, changes_before_end);
        EXPECT_EQ(active.search.state(), State::Empty);
        EXPECT_TRUE(active.search.query().empty());
        active.search.fetched(request, std::string("one"));
        active.search.find("dog");
        active.search.more();
        EXPECT_EQ(active.changes, changes_before_end);
        EXPECT_EQ(active.fetches.size(), 1U);
        EXPECT_TRUE(active.search.found().empty());

        // Ending an already-empty search must still block future queries and changes.
        Harness empty;
        empty.search.end();
        empty.search.find("cats");
        empty.search.find("");
        EXPECT_EQ(empty.changes, 0);
        EXPECT_TRUE(empty.fetches.empty());
        EXPECT_EQ(empty.search.state(), State::Empty);
    }

} // namespace
