#include "update/minisign.hpp"

#include "update/hash.hpp"
#include "update/version.hpp"

#include <openssl/base64.h>
#include <openssl/curve25519.h>

#include <algorithm>
#include <vector>

namespace {
    constexpr std::size_t kSignatureBytes = 64;
    constexpr std::string_view kSignatureAlgorithm = "ED";
    constexpr std::string_view kKeyAlgorithm = "Ed";
    constexpr std::string_view kTrustedCommentPrefix = "trusted comment: ";
    constexpr std::string_view kUntrustedCommentPrefix = "untrusted comment:";
    using namespace driscord;
    using namespace driscord::update;
    using namespace driscord::update::minisign;

    std::span<const std::uint8_t> bytes_of(std::string_view text) {
        return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    }

    std::optional<std::vector<std::uint8_t>> decode_base64(std::string_view text) {
        std::size_t capacity = 0;
        if (!EVP_DecodedLength(&capacity, text.size())) {
            return std::nullopt;
        }
        std::vector<std::uint8_t> decoded(capacity);
        std::size_t length = 0;
        if (!EVP_DecodeBase64(decoded.data(), &length, decoded.size(), bytes_of(text).data(), text.size())) {
            return std::nullopt;
        }
        decoded.resize(length);
        return decoded;
    }

    bool starts_with(std::span<const std::uint8_t> bytes, std::string_view prefix) {
        return bytes.size() >= prefix.size() && std::ranges::equal(bytes.first(prefix.size()), bytes_of(prefix));
    }

    std::string_view trimmed(std::string_view text) {
        constexpr std::string_view kSpace = " \t\n\v\f\r";
        const auto first = text.find_first_not_of(kSpace);
        if (first == std::string_view::npos) {
            return {};
        }
        return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
    }

    bool ed25519_verify(std::span<const std::uint8_t> message,
                        std::span<const std::uint8_t> signature,
                        const std::array<std::uint8_t, kPublicKeyBytes>& key) {
        return signature.size() == kSignatureBytes &&
               ED25519_verify(message.data(), message.size(), signature.data(), key.data()) == 1;
    }

    std::unexpected<std::string> rejected(std::string reason) { return std::unexpected(std::move(reason)); }
} // namespace

namespace driscord::update::minisign {

    std::optional<PublicKey> parse_public_key(std::string_view text) {
        std::string_view key_line;
        for (const auto line : split(text, '\n')) {
            const auto content = trimmed(line);
            if (content.empty() || content.starts_with(kUntrustedCommentPrefix)) {
                continue;
            }
            if (!key_line.empty()) {
                return std::nullopt;
            }
            key_line = content;
        }
        const auto raw = decode_base64(key_line);
        if (!raw || raw->size() != kKeyAlgorithm.size() + kKeyIdBytes + kPublicKeyBytes ||
            !starts_with(*raw, kKeyAlgorithm)) {
            return std::nullopt;
        }
        const std::span<const std::uint8_t> bytes = *raw;
        PublicKey key;
        std::ranges::copy(bytes.subspan(kKeyAlgorithm.size(), kKeyIdBytes), key.key_id.begin());
        std::ranges::copy(bytes.subspan(kKeyAlgorithm.size() + kKeyIdBytes), key.key.begin());
        return key;
    }

    std::expected<void, std::string> verify_detached(std::span<const std::uint8_t> content,
                                                     std::string_view signature_text,
                                                     std::span<const PublicKey> trusted_keys) {
        auto lines = split(signature_text, '\n');
        while (!lines.empty() && lines.back().empty()) {
            lines.pop_back();
        }
        if (lines.size() != 4 || !lines[2].starts_with(kTrustedCommentPrefix)) {
            return rejected("malformed signature file");
        }

        const auto raw = decode_base64(lines[1]);
        if (!raw || raw->size() != kSignatureAlgorithm.size() + kKeyIdBytes + kSignatureBytes ||
            !starts_with(*raw, kSignatureAlgorithm)) {
            return rejected("unsupported signature algorithm");
        }
        const std::span<const std::uint8_t> signature_block = *raw;
        const auto key_id = signature_block.subspan(kSignatureAlgorithm.size(), kKeyIdBytes);
        const auto signature = signature_block.subspan(kSignatureAlgorithm.size() + kKeyIdBytes);

        const auto trusted = std::ranges::find_if(trusted_keys, [&](const PublicKey& key) {
            return std::ranges::equal(key.key_id, key_id);
        });
        if (trusted == trusted_keys.end()) {
            return rejected("signature was made with an untrusted key");
        }

        const auto global_signature = decode_base64(lines[3]);
        if (!global_signature || global_signature->size() != kSignatureBytes) {
            return rejected("malformed global signature");
        }
        const auto trusted_comment = lines[2].substr(kTrustedCommentPrefix.size());
        std::vector<std::uint8_t> global_message(signature.begin(), signature.end());
        global_message.insert(global_message.end(), trusted_comment.begin(), trusted_comment.end());
        if (!ed25519_verify(global_message, *global_signature, trusted->key)) {
            return rejected("trusted comment fails verification");
        }

        if (!ed25519_verify(blake2b_512(content), signature, trusted->key)) {
            return rejected("content fails verification");
        }
        return {};
    }

    std::expected<void, std::string> verify_detached(std::string_view content,
                                                     std::string_view signature_text,
                                                     std::span<const PublicKey> trusted_keys) {
        return verify_detached(std::span(reinterpret_cast<const std::uint8_t*>(content.data()), content.size()),
                               signature_text,
                               trusted_keys);
    }
} // namespace driscord::update::minisign
