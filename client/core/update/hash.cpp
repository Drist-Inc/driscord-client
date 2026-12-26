#include "update/hash.hpp"

#include <blake2.h>
#include <openssl/sha.h>

namespace driscord::update {

    std::array<std::uint8_t, kBlake2b512Bytes> blake2b_512(std::span<const std::uint8_t> bytes) {
        std::array<std::uint8_t, kBlake2b512Bytes> digest{};
        blake2b(digest.data(), digest.size(), bytes.data(), bytes.size(), nullptr, 0);
        return digest;
    }

    struct Sha256::State {
        SHA256_CTX context{};
    };

    Sha256::Sha256()
        : state_(std::make_unique<State>()) {
        SHA256_Init(&state_->context);
    }

    Sha256::~Sha256() = default;
    Sha256::Sha256(Sha256&& other) noexcept = default;
    Sha256& Sha256::operator=(Sha256&& other) noexcept = default;

    void Sha256::update(std::span<const std::uint8_t> bytes) {
        SHA256_Update(&state_->context, bytes.data(), bytes.size());
    }

    std::string Sha256::hex_digest() {
        std::array<std::uint8_t, SHA256_DIGEST_LENGTH> digest{};
        SHA256_Final(digest.data(), &state_->context);
        SHA256_Init(&state_->context);
        return to_hex(digest);
    }

    std::string to_hex(std::span<const std::uint8_t> bytes) {
        constexpr char kDigits[] = "0123456789abcdef";
        std::string text;
        text.reserve(bytes.size() * 2);
        for (const auto byte : bytes) {
            text.push_back(kDigits[byte >> 4]);
            text.push_back(kDigits[byte & 0x0F]);
        }
        return text;
    }

} // namespace driscord::update
