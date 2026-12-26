#include "update/manifest.hpp"
#include "update/version.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace {

    using driscord::update::parse_manifest;
    using driscord::update::Version;

    std::string live_manifest() {
        std::ifstream file(std::string(DRISCORD_UPDATE_FIXTURES_DIR) + "/latest.json", std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    std::string manifest_json(std::string_view from = {}, std::string_view to = {}) {
        std::string base = "{\n"
                           "  \"channel\": \"stable\",\n"
                           "  \"commit\": \"0000000000000000000000000000000000000000\",\n"
                           "  \"files\": [\n"
                           "    {\n"
                           "      \"name\": \"driscord-client-1.2.3-linux-x86_64.tar.gz\",\n"
                           "      \"sha256\": \"ec15d9429fe853a0cab70503431f204cf8b197036a7a52b714a877ea9f282d4f\",\n"
                           "      \"size\": 1024,\n"
                           "      \"url\": \"1.2.3/driscord-client-1.2.3-linux-x86_64.tar.gz\"\n"
                           "    }\n"
                           "  ],\n"
                           "  \"project\": \"driscord\",\n"
                           "  \"published_at\": \"2026-01-01T00:00:00Z\",\n"
                           "  \"schema\": 1,\n"
                           "  \"source\": \"https://example.invalid\",\n"
                           "  \"tag\": \"v1.2.3\",\n"
                           "  \"target\": \"linux/amd64\",\n"
                           "  \"version\": \"1.2.3\"\n"
                           "}";
        if (from.empty()) {
            return base;
        }
        EXPECT_NE(base.find(from), std::string::npos) << from;
        for (auto at = base.find(from); at != std::string::npos; at = base.find(from, at + to.size())) {
            base.replace(at, from.size(), to);
        }
        return base;
    }

    Version v(std::string_view text) {
        const auto version = Version::parse(text);
        EXPECT_TRUE(version.has_value()) << text;
        return version.value_or(Version{});
    }

    TEST(UpdateVersion, ParsesSemverWithPrereleases) {
        const auto version = Version::parse("0.0.12");
        ASSERT_TRUE(version.has_value());
        EXPECT_EQ(version->to_string(), "0.0.12");
        EXPECT_FALSE(version->is_prerelease());

        const auto beta = Version::parse("0.0.15-rc.1");
        ASSERT_TRUE(beta.has_value());
        EXPECT_TRUE(beta->is_prerelease());
        EXPECT_EQ(beta->to_string(), "0.0.15-rc.1");

        EXPECT_FALSE(Version::parse("1.2"));
        EXPECT_FALSE(Version::parse("v1.2.3"));
        EXPECT_FALSE(Version::parse("1.2.3-"));
        EXPECT_FALSE(Version::parse("1.2.3-rc..1"));
        EXPECT_FALSE(Version::parse("1.2.3-rc.01"));
        EXPECT_FALSE(Version::parse("1.2.3+g123"));
        EXPECT_FALSE(Version::parse("01.2.3"));
        EXPECT_FALSE(Version::parse(""));
    }

    TEST(UpdateVersion, RefusesOversizedNumbersAndText) {
        EXPECT_TRUE(Version::parse("999999999.0.0"));
        EXPECT_FALSE(Version::parse("1000000000.0.0"));
        EXPECT_FALSE(Version::parse("1.0.0-1234567890"));
        EXPECT_TRUE(Version::parse("1.0.0-a1234567890"));
        EXPECT_FALSE(Version::parse("1.0.0-" + std::string(60, 'a')));
    }

    TEST(UpdateVersion, OrdersAsSemver) {
        EXPECT_GT(v("0.0.12"), v("0.0.9"));
        EXPECT_GT(v("1.0.0"), v("0.9.9"));
        EXPECT_EQ(v("1.2.3"), v("1.2.3"));
        EXPECT_LT(v("0.0.15-rc.1"), v("0.0.15"));
        EXPECT_LT(v("0.0.15-rc.1"), v("0.0.15-rc.2"));
        EXPECT_LT(v("0.0.15-rc.2"), v("0.0.15-rc.10"));
        EXPECT_LT(v("0.0.15-rc.1"), v("0.0.15-rc.1.1"));
        EXPECT_LT(v("0.0.15-1"), v("0.0.15-rc"));
        EXPECT_LT(v("0.0.15"), v("0.0.16-rc.1"));
        EXPECT_GT(v("0.0.22"), v("0.0.15-rc.1"));
    }

    TEST(UpdateManifest, ParsesTheLiveManifestShape) {
        const auto bytes = live_manifest();
        ASSERT_FALSE(bytes.empty());
        const auto result = parse_manifest(bytes, "stable", "linux/amd64", ".tar.gz");
        ASSERT_TRUE(result.has_value()) << result.error();
        EXPECT_EQ(result->version.to_string(), "0.0.12");
        EXPECT_EQ(result->file.url, "0.0.12/driscord-client-0.0.12-linux-x86_64.tar.gz");
        EXPECT_EQ(result->file.size, 61429070);
    }

    TEST(UpdateManifest, AcceptsTheSyntheticManifest) {
        const auto result = parse_manifest(manifest_json(), "stable", "linux/amd64", ".tar.gz");
        ASSERT_TRUE(result.has_value()) << result.error();
        EXPECT_EQ(result->channel, "stable");
        EXPECT_EQ(result->target, "linux/amd64");
        EXPECT_EQ(result->file.name, "driscord-client-1.2.3-linux-x86_64.tar.gz");
        EXPECT_EQ(result->file.size, 1024);
    }

    TEST(UpdateManifest, RequiresTheExpectedReleaseProject) {
        const auto testing = manifest_json("\"driscord\"", "\"driscord-testing\"");
        EXPECT_TRUE(parse_manifest(testing, "stable", "linux/amd64", ".tar.gz", "driscord-testing"));
        EXPECT_FALSE(parse_manifest(testing, "stable", "linux/amd64", ".tar.gz", "driscord"));
        EXPECT_FALSE(parse_manifest(manifest_json(), "stable", "linux/amd64", ".tar.gz", "driscord-testing"));
    }

    TEST(UpdateManifest, ParsesWindowsSetupInstallerManifest) {
        const std::string windows_manifest =
            "{\n"
            "  \"channel\": \"stable\",\n"
            "  \"files\": [\n"
            "    {\n"
            "      \"name\": \"driscord-client-1.2.3-windows-x86_64-setup.exe\",\n"
            "      \"sha256\": \"ec15d9429fe853a0cab70503431f204cf8b197036a7a52b714a877ea9f282d4f\",\n"
            "      \"size\": 4096,\n"
            "      \"url\": \"1.2.3/driscord-client-1.2.3-windows-x86_64-setup.exe\"\n"
            "    }\n"
            "  ],\n"
            "  \"project\": \"driscord-windows-setup\",\n"
            "  \"schema\": 1,\n"
            "  \"target\": \"windows/amd64\",\n"
            "  \"version\": \"1.2.3\"\n"
            "}";
        const auto result =
            parse_manifest(windows_manifest, "stable", "windows/amd64", "-setup.exe", "driscord-windows-setup");
        ASSERT_TRUE(result.has_value()) << result.error();
        EXPECT_EQ(result->file.name, "driscord-client-1.2.3-windows-x86_64-setup.exe");
        EXPECT_EQ(result->file.url, "1.2.3/driscord-client-1.2.3-windows-x86_64-setup.exe");
        EXPECT_FALSE(parse_manifest(windows_manifest, "stable", "windows/amd64", ".zip", "driscord-windows-setup"));
    }

    TEST(UpdateManifest, CarriesTheReleaseNotesWhenPublished) {
        const auto without = parse_manifest(manifest_json(), "stable", "linux/amd64", ".tar.gz");
        ASSERT_TRUE(without.has_value()) << without.error();
        EXPECT_TRUE(without->notes.empty());

        const auto with =
            parse_manifest(manifest_json("\"schema\": 1,", "\"notes\": \"- one\\n- two\",\n  \"schema\": 1,"),
                           "stable",
                           "linux/amd64",
                           ".tar.gz");
        ASSERT_TRUE(with.has_value()) << with.error();
        EXPECT_EQ(with->notes, "- one\n- two");

        const auto not_text = parse_manifest(manifest_json("\"schema\": 1,", "\"notes\": [1],\n  \"schema\": 1,"),
                                             "stable",
                                             "linux/amd64",
                                             ".tar.gz");
        ASSERT_TRUE(not_text.has_value()) << not_text.error();
        EXPECT_TRUE(not_text->notes.empty());
    }

    struct ForeignManifest {
        const char* name;
        std::string_view from;
        std::string_view to;
    };

    class RejectsForeignManifests : public testing::TestWithParam<ForeignManifest> {};

    TEST_P(RejectsForeignManifests, WithAReason) {
        const auto& patch = GetParam();
        const auto result = parse_manifest(manifest_json(patch.from, patch.to), "stable", "linux/amd64", ".tar.gz");
        ASSERT_FALSE(result.has_value());
        EXPECT_FALSE(result.error().empty());
    }

    INSTANTIATE_TEST_SUITE_P(
        UpdateManifest,
        RejectsForeignManifests,
        testing::Values(ForeignManifest{"schema", "\"schema\": 1", "\"schema\": 2"},
                        ForeignManifest{"project", "\"driscord\"", "\"other\""},
                        ForeignManifest{"channel", "\"stable\"", "\"beta\""},
                        ForeignManifest{"target", "linux/amd64", "windows/amd64"},
                        ForeignManifest{"version", "\"version\": \"1.2.3\"", "\"version\": \"v1.2.3\""},
                        ForeignManifest{"build_metadata", "\"version\": \"1.2.3\"", "\"version\": \"1.2.3+g1\""},
                        ForeignManifest{"sha256", "ec15d9429f", "ZZ15d9429f"},
                        ForeignManifest{"size", "\"size\": 1024", "\"size\": 0"},
                        ForeignManifest{"absolute_url", "\"url\": \"1.2.3/", "\"url\": \"/1.2.3/"},
                        ForeignManifest{"scheme_url", "\"url\": \"1.2.3/", "\"url\": \"https://evil.invalid/"},
                        ForeignManifest{"dotdot_url", "\"url\": \"1.2.3/", "\"url\": \"../1.2.3/"},
                        ForeignManifest{"name_with_dir", "\"name\": \"driscord", "\"name\": \"sub/driscord"},
                        ForeignManifest{"name_leaving_staging", "\"name\": \"driscord", "\"name\": \"..\\\\driscord"},
                        ForeignManifest{"hidden_name", "\"name\": \"driscord", "\"name\": \".driscord"},
                        ForeignManifest{"suffix", "linux-x86_64.tar.gz\"", "linux-x86_64.zip\""},
                        ForeignManifest{"size_as_text", "\"size\": 1024", "\"size\": \"1024\""},
                        ForeignManifest{"oversized", "\"size\": 1024", "\"size\": 1073741825"}),
        [](const testing::TestParamInfo<ForeignManifest>& info) { return std::string(info.param.name); });

    TEST(UpdateManifest, RejectsNonJson) {
        EXPECT_FALSE(parse_manifest("not json", "stable", "linux/amd64", ".tar.gz").has_value());
        EXPECT_FALSE(parse_manifest("[1, 2]", "stable", "linux/amd64", ".tar.gz").has_value());
    }

} // namespace
