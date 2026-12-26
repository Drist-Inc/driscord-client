#include "update/hash.hpp"
#include "update/minisign.hpp"
#include "update/trusted_keys.hpp"

#include "minisign_signer.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

    namespace minisign = driscord::update::minisign;
    using test_support::MinisignKeyPair;

    constexpr std::string_view kProductionKeyLine = "RWQRKanqjc6QBQqzMopoiyl0ZJ0I7X5dwnEx1JSOO9gjgEyo4EIWboYw";

    std::string read_fixture(std::string_view name) {
        std::ifstream file(std::string(DRISCORD_UPDATE_FIXTURES_DIR) + "/" + std::string(name), std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    minisign::PublicKey key_of(const MinisignKeyPair& pair) {
        const auto key = minisign::parse_public_key(pair.public_key_line());
        EXPECT_TRUE(key.has_value());
        return key.value_or(minisign::PublicKey{});
    }

    TEST(Minisign, ParsesTheProductionKeyLine) {
        const auto key = minisign::parse_public_key(kProductionKeyLine);
        ASSERT_TRUE(key.has_value());
        EXPECT_EQ(driscord::update::to_hex(key->key_id), "1129a9ea8dce9005");
        EXPECT_EQ(key->key.size(), 32u);
    }

    TEST(Minisign, ParsesAFullPubFile) {
        const auto key = minisign::parse_public_key("untrusted comment: minisign public key\n" +
                                                    std::string(kProductionKeyLine) + "\n");
        EXPECT_TRUE(key.has_value());
    }

    TEST(Minisign, RejectsForeignKeyMaterial) {
        EXPECT_FALSE(minisign::parse_public_key("not base64!"));
        EXPECT_FALSE(minisign::parse_public_key("dG9vIHNob3J0"));
        EXPECT_FALSE(
            minisign::parse_public_key(std::string(kProductionKeyLine) + "\n" + std::string(kProductionKeyLine)));
        EXPECT_FALSE(minisign::parse_public_key(""));
    }

    TEST(Minisign, TheCompiledInKeysAllParse) {
        for (const auto line : driscord::update::kTrustedUpdateKeys) EXPECT_TRUE(minisign::parse_public_key(line));
    }

    TEST(Minisign, VerifiesTheChannelFixtureSignature) {
        const auto manifest = read_fixture("latest.json");
        ASSERT_FALSE(manifest.empty());
        const auto pair = MinisignKeyPair::generate();
        const std::vector<minisign::PublicKey> trusted{key_of(pair)};

        const auto signature = pair.sign_content(manifest, "timestamp:1787859783\tfile:latest.json");
        const auto result = minisign::verify_detached(manifest, signature, trusted);
        ASSERT_TRUE(result.has_value()) << result.error();
    }

    TEST(Minisign, RoundTripsWithTheTestSigner) {
        const auto pair = MinisignKeyPair::generate();
        const std::vector<minisign::PublicKey> trusted{key_of(pair)};

        const std::string content = "{\"schema\": 1}\n";
        const auto result = minisign::verify_detached(content, pair.sign_content(content), trusted);
        ASSERT_TRUE(result.has_value()) << result.error();
    }

    TEST(Minisign, RejectsTamperedContent) {
        const auto pair = MinisignKeyPair::generate();
        const std::vector<minisign::PublicKey> trusted{key_of(pair)};
        const auto result = minisign::verify_detached("tampered", pair.sign_content("original"), trusted);
        EXPECT_FALSE(result.has_value());
    }

    TEST(Minisign, RejectsATamperedTrustedComment) {
        const auto pair = MinisignKeyPair::generate();
        const std::vector<minisign::PublicKey> trusted{key_of(pair)};
        const std::string content = "content";
        auto signature = pair.sign_content(content);
        signature.replace(signature.find("timestamp:0"), 11, "timestamp:9");
        EXPECT_FALSE(minisign::verify_detached(content, signature, trusted).has_value());
    }

    TEST(Minisign, RejectsAnUntrustedKeyId) {
        const auto signer = MinisignKeyPair::generate();
        const auto other = MinisignKeyPair::generate({9, 9, 9, 9, 9, 9, 9, 9});
        const std::vector<minisign::PublicKey> trusted{key_of(other)};
        const std::string content = "content";
        const auto result = minisign::verify_detached(content, signer.sign_content(content), trusted);
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(result.error().find("untrusted key"), std::string::npos);
    }

    TEST(Minisign, FindsTheKeyAnywhereInTheTrustList) {
        const auto old_key = MinisignKeyPair::generate({9, 9, 9, 9, 9, 9, 9, 9});
        const auto new_key = MinisignKeyPair::generate();
        const std::vector<minisign::PublicKey> trusted{key_of(old_key), key_of(new_key)};
        const std::string content = "content";
        const auto result = minisign::verify_detached(content, new_key.sign_content(content), trusted);
        EXPECT_TRUE(result.has_value()) << result.error();
    }

    TEST(Minisign, RejectsMalformedSignatureFiles) {
        const auto pair = MinisignKeyPair::generate();
        const std::vector<minisign::PublicKey> trusted{key_of(pair)};
        const std::string content = "content";

        EXPECT_FALSE(minisign::verify_detached(content, "", trusted).has_value());
        EXPECT_FALSE(minisign::verify_detached(content, "just\ntwo lines", trusted).has_value());

        auto signature = pair.sign_content(content);
        const auto first = signature.find('\n') + 1;
        signature.replace(first, signature.find('\n', first) - first, "!!!not base64!!!");
        EXPECT_FALSE(minisign::verify_detached(content, signature, trusted).has_value());
    }

} // namespace
