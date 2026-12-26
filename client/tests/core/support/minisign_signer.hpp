#pragma once

#include "update/hash.hpp"

#include <openssl/base64.h>
#include <openssl/curve25519.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace test_support {

    inline std::string base64(std::span<const std::uint8_t> bytes) {
        std::size_t length = 0;
        EVP_EncodedLength(&length, bytes.size());
        std::string text(length, '\0');
        text.resize(EVP_EncodeBlock(reinterpret_cast<std::uint8_t*>(text.data()), bytes.data(), bytes.size()));
        return text;
    }

    inline std::span<const std::uint8_t> bytes_of(std::string_view text) {
        return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    }

    inline std::string sha256_of(std::string_view bytes) {
        driscord::update::Sha256 hash;
        hash.update(bytes_of(bytes));
        return hash.hex_digest();
    }

    inline std::string update_manifest(const std::string& version,
                                       const std::string& name,
                                       std::string_view archive,
                                       const std::string& channel = "stable",
                                       bool served_from_version_dir = false,
                                       const std::string& target = "linux/amd64",
                                       const std::string& project = "driscord") {
        const auto url = served_from_version_dir ? name : version + "/" + name;
        return R"({"schema":1,"project":")" + project + R"(","channel":")" + channel + R"(","target":")" + target +
               R"(","version":")" + version + R"(","tag":"v)" + version +
               R"(","commit":"0","source":"test","published_at":"2026-01-01T00:00:00Z","files":[{"name":")" + name +
               R"(","sha256":")" + sha256_of(archive) + R"(","size":)" + std::to_string(archive.size()) +
               R"(,"url":")" + url + R"("}]})";
    }

    struct MinisignKeyPair {
        std::array<std::uint8_t, 8> key_id{};
        std::array<std::uint8_t, 32> public_key{};
        std::array<std::uint8_t, 64> private_key{};

        static MinisignKeyPair generate(std::array<std::uint8_t, 8> key_id = {1, 2, 3, 4, 5, 6, 7, 8}) {
            MinisignKeyPair pair;
            pair.key_id = key_id;
            ED25519_keypair(pair.public_key.data(), pair.private_key.data());
            return pair;
        }

        std::string public_key_line() const {
            std::vector<std::uint8_t> raw{'E', 'd'};
            raw.insert(raw.end(), key_id.begin(), key_id.end());
            raw.insert(raw.end(), public_key.begin(), public_key.end());
            return base64(raw);
        }

        std::string sign_content(std::string_view content,
                                 std::string_view trusted_comment = "timestamp:0\tfile:latest.json") const {
            const auto prehash = driscord::update::blake2b_512(bytes_of(content));
            std::array<std::uint8_t, 64> signature{};
            ED25519_sign(signature.data(), prehash.data(), prehash.size(), private_key.data());

            std::vector<std::uint8_t> global_message(signature.begin(), signature.end());
            global_message.insert(global_message.end(), trusted_comment.begin(), trusted_comment.end());
            std::array<std::uint8_t, 64> global_signature{};
            ED25519_sign(global_signature.data(), global_message.data(), global_message.size(), private_key.data());

            std::vector<std::uint8_t> signature_block{'E', 'D'};
            signature_block.insert(signature_block.end(), key_id.begin(), key_id.end());
            signature_block.insert(signature_block.end(), signature.begin(), signature.end());
            return "untrusted comment: test signature\n" + base64(signature_block) +
                   "\ntrusted comment: " + std::string(trusted_comment) + "\n" + base64(global_signature) + "\n";
        }
    };

} // namespace test_support
