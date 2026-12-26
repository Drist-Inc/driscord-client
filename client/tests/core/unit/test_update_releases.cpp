#include "update/releases.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

    using driscord::update::ChannelIndex;
    using driscord::update::Track;
    using driscord::update::Version;

    Version v(std::string_view text) {
        const auto version = Version::parse(text);
        EXPECT_TRUE(version.has_value()) << text;
        return version.value_or(Version{});
    }

    std::vector<std::string> texts(const std::vector<Version>& versions) {
        std::vector<std::string> result;
        for (const auto& version : versions) {
            result.push_back(version.to_string());
        }
        return result;
    }

    TEST(UpdateTrack, NamesRoundTrip) {
        EXPECT_EQ(driscord::update::parse_track("stable"), Track::Stable);
        EXPECT_EQ(driscord::update::parse_track("beta"), Track::Beta);
        EXPECT_FALSE(driscord::update::parse_track("nightly"));
        EXPECT_EQ(driscord::update::to_string(Track::Stable), "stable");
        EXPECT_EQ(driscord::update::to_string(Track::Beta), "beta");
    }

    TEST(UpdateTrack, TheBetaTrackReadsBothChannelsStableFirst) {
        using Channels = std::vector<std::string>;
        EXPECT_EQ(driscord::update::track_channels(Track::Stable, "stable", "beta"), Channels{"stable"});
        EXPECT_EQ(driscord::update::track_channels(Track::Beta, "stable", "beta"), (Channels{"stable", "beta"}));
        EXPECT_EQ(driscord::update::track_channels(Track::Beta, "beta", "beta"), Channels{"beta"});
        EXPECT_EQ(driscord::update::track_channels(Track::Beta, "stable", ""), Channels{"stable"});
        EXPECT_EQ(driscord::update::listed_channels("stable", "beta"), (Channels{"stable", "beta"}));
    }

    TEST(ReleaseIndex, ListsTheVersionDirectories) {
        const auto versions = driscord::update::parse_release_index(
            R"(<a href="../">../</a><a href="0.9.0/">0.9.0/</a><a href="1.0.0/">1.0.0/</a>)"
            R"(<a href="1.1.0/">1.1.0/</a><a href="latest.json">latest.json</a>)"
            R"(<a href="1.1.0-rc.1/">x</a><a href="evil/">x</a><a href="1.2.3">no slash</a>)"
            R"(<a href="01.2.3/">x</a><a href="1.2.3/x/">x</a><a href="1.2.4/)");
        EXPECT_EQ(texts(versions), (std::vector<std::string>{"0.9.0", "1.0.0", "1.1.0", "1.1.0-rc.1"}));
    }

    TEST(ReleaseIndex, TheListStopsAtItsLimit) {
        ChannelIndex index{.channel = "stable", .versions = {}};
        for (int patch = 0; patch < 60; ++patch) {
            index.versions.push_back(Version{1, 0, patch, {}});
        }
        const std::vector<ChannelIndex> indexes{index};
        const auto releases = driscord::update::list_releases(indexes, v("0.0.1"));
        ASSERT_EQ(releases.size(), driscord::update::kMaxListedReleases);
        EXPECT_EQ(releases.front().version, v("1.0.59"));
        EXPECT_EQ(driscord::update::list_releases(indexes, v("0.0.1"), 3).size(), 3u);
    }

    TEST(ReleaseListing, ListsOnceEveryChannelHasAnsweredInAnyOrder) {
        driscord::update::ReleaseListing listing;
        const std::vector<std::pair<std::uint64_t, std::string>> requests{{1, "stable"}, {2, "beta"}};
        listing.start(Track::Beta, requests);
        EXPECT_FALSE(listing.answered(7, std::string(R"(<a href="9.0.0/">x</a>)"), v("1.0.0"))) << "not asked";
        EXPECT_FALSE(listing.answered(2, std::string(R"(<a href="1.1.0-rc.1/">x</a>)"), v("1.0.0")));
        const auto releases = listing.answered(1, std::string(R"(<a href="1.0.0/">x</a>)"), v("1.0.0"));
        ASSERT_TRUE(releases);
        ASSERT_EQ(releases->size(), 2u);
        EXPECT_EQ(releases->front().version, v("1.1.0-rc.1"));
        EXPECT_EQ(releases->front().channel, "beta");
        EXPECT_TRUE(releases->back().installed);
        EXPECT_FALSE(listing.answered(1, std::string(R"(<a href="1.0.0/">x</a>)"), v("1.0.0"))) << "already done";
    }

    TEST(ReleaseListing, ListsNothingWhenNoIndexCouldBeReadAndANewListingReplacesTheOld) {
        driscord::update::ReleaseListing listing;
        const std::vector<std::pair<std::uint64_t, std::string>> first{{1, "stable"}, {2, "beta"}};
        listing.start(Track::Beta, first);
        EXPECT_FALSE(listing.answered(1, std::nullopt, v("1.0.0")));
        EXPECT_FALSE(listing.answered(2, std::nullopt, v("1.0.0")));

        listing.start(Track::Beta, first);
        const std::vector<std::pair<std::uint64_t, std::string>> second{{3, "stable"}};
        listing.start(Track::Stable, second);
        EXPECT_FALSE(listing.answered(1, std::string(R"(<a href="1.0.0/">x</a>)"), v("1.0.0"))) << "of the old one";
        const auto releases = listing.answered(3, std::nullopt, v("1.0.0"));
        EXPECT_FALSE(releases) << "its only index failed";
    }

} // namespace
