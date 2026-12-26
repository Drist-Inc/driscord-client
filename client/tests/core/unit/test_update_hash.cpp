#include "update/download.hpp"
#include "update/hash.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <limits>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

    using driscord::update::blake2b_512;
    using driscord::update::DownloadCheck;
    using driscord::update::FileEntry;
    using driscord::update::Sha256;
    using driscord::update::to_hex;

    std::span<const std::uint8_t> bytes_of(std::string_view text) {
        return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    }

    std::vector<std::uint8_t> counting_bytes(std::size_t length) {
        std::vector<std::uint8_t> bytes(length);
        std::iota(bytes.begin(), bytes.end(), std::uint8_t{0});
        return bytes;
    }

    TEST(Blake2b, UnkeyedFiveTwelveMatchesTheVectors) {
        EXPECT_EQ(to_hex(blake2b_512(bytes_of("abc"))),
                  "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
                  "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923");

        const std::pair<std::size_t, std::string_view> vectors[] = {
            {0,
             "786a02f742015903c6c6fd852552d272912f4740e15847618a86e217f71f5419"
             "d25e1031afee585313896444934eb04b903a685b1448b755d56f701afe9be2ce"},
            {3,
             "40a374727302d9a4769c17b5f409ff32f58aa24ff122d7603e4fda1509e919d4"
             "107a52c57570a6d94e50967aea573b11f86f473f537565c66f7039830a85d186"},
            {127,
             "b6292669ccd38d5f01caae96ba272c76a879a45743afa0725d83b9ebb26665b7"
             "31f1848c52f11972b6644f554c064fa90780dbbbf3a89d4fc31f67df3e5857ef"},
            {128,
             "2319e3789c47e2daa5fe807f61bec2a1a6537fa03f19ff32e87eecbfd64b7e0e"
             "8ccff439ac333b040f19b0c4ddd11a61e24ac1fe0f10a039806c5dcc0da3d115"},
            {129,
             "f59711d44a031d5f97a9413c065d1e614c417ede998590325f49bad2fd444d3e"
             "4418be19aec4e11449ac1a57207898bc57d76a1bcf3566292c20c683a5c4648f"},
            {255,
             "5b21c5fd8868367612474fa2e70e9cfa2201ffeee8fafab5797ad58fefa17c9b"
             "5b107da4a3db6320baaf2c8617d5a51df914ae88da3867c2d41f0cc14fa67928"},
        };
        for (const auto& [length, expected] : vectors) {
            EXPECT_EQ(to_hex(blake2b_512(counting_bytes(length))), expected) << length << " bytes";
        }
    }

    TEST(Sha256, MatchesTheVectors) {
        Sha256 empty;
        EXPECT_EQ(empty.hex_digest(), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

        Sha256 abc;
        abc.update(bytes_of("abc"));
        EXPECT_EQ(abc.hex_digest(), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }

    TEST(Sha256, ChunksHashAsTheWholeAndADigestStartsOver) {
        Sha256 hasher;
        hasher.update(bytes_of("a"));
        hasher.update(bytes_of(""));
        hasher.update(bytes_of("bc"));
        EXPECT_EQ(hasher.hex_digest(), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        EXPECT_EQ(hasher.hex_digest(), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    }

    FileEntry abc_entry() {
        return {
            .name = "abc.tar.gz",
            .sha256 = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            .size = 3,
            .url = "1.0.0/abc.tar.gz",
        };
    }

    TEST(DownloadCheck, AcceptsTheArchiveTheManifestNames) {
        DownloadCheck check(abc_entry());
        EXPECT_EQ(check.progress(), 0.0);
        EXPECT_TRUE(check.add(bytes_of("ab")));
        EXPECT_NEAR(check.progress(), 2.0 / 3.0, 1e-9);
        EXPECT_TRUE(check.add(bytes_of("c")));
        EXPECT_EQ(check.received(), 3);
        const auto verdict = check.finish();
        EXPECT_TRUE(verdict.has_value()) << verdict.error();
    }

    TEST(DownloadCheck, StopsAtTheFirstByteTooMany) {
        DownloadCheck check(abc_entry());
        EXPECT_TRUE(check.add(bytes_of("abc")));
        EXPECT_FALSE(check.add(bytes_of("d")));
    }

    TEST(DownloadCheck, RefusesAShortArchive) {
        DownloadCheck check(abc_entry());
        EXPECT_TRUE(check.add(bytes_of("ab")));
        const auto verdict = check.finish();
        ASSERT_FALSE(verdict.has_value());
        EXPECT_EQ(verdict.error(), "download size mismatch");
    }

    TEST(DownloadCheck, RefusesAnotherArchiveOfTheSameSize) {
        DownloadCheck check(abc_entry());
        EXPECT_TRUE(check.add(bytes_of("abd")));
        const auto verdict = check.finish();
        ASSERT_FALSE(verdict.has_value());
        EXPECT_EQ(verdict.error(), "download sha256 mismatch");
    }

    TEST(DownloadCheck, AnUnknownVolumeIsNotRefused) {
        EXPECT_TRUE(driscord::update::has_room_for(std::filesystem::path("/nonexistent/driscord/staging"), 1));
        EXPECT_FALSE(driscord::update::has_room_for(std::filesystem::temp_directory_path(),
                                                    std::numeric_limits<std::int64_t>::max() / 2));
    }

} // namespace
